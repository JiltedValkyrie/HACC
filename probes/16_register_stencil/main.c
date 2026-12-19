/*
 * Probe 16 (register stencil): can blending alone count shadow volumes in the second
 * accumulation buffer, ACC2? Holly blending has no subtract, so the count is kept as a power
 * of two. ACC2 starts at 128. Every back face of a volume that lies behind the opaque floor
 * halves it. Every front face behind the floor doubles it. So a pixel ends at 128 >> k, where k
 * is the number of back faces behind the floor minus the number of front faces behind it.
 *
 * Scene 1 ("regions"): a black floor and four boxes, A, B, C and D. Boxes A, B and C straddle
 *   the floor: their near face is in front of it and their far face is behind it. Box D lies
 *   wholly behind the floor, so both its faces are behind it. Its far face halves ACC2 and its
 *   near face doubles it, so the two cancel. Seven regions, one centre pixel each: none, A, B,
 *   AB, ABC, D and AD.
 * Scene 2 ("cam/"): the same, but the near face of box A is not sent, as if the camera were
 *   inside A. The region inside A must still read 64.
 * Cost sweep: N pairs of full-screen halving and doubling layers, for N = 0, 1, 2, 4 and 8.
 *
 * A pixel inside D alone reads 128 when the doubling pass works. Without the doubling it reads
 * 64, so the D region is the check of the x2 pass.
 *
 * File: probes/16_register_stencil/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <kos.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_sqsend.h"
#include "sh4der_netload.h"
#include "hacc/core/types.h"
#include "hacc/core/pass.h"
#include "hacc/core/sq.h"
#include "hacc/math/blend_alu.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#ifndef HACC_NETSHOT_PREFIX
#error "probe 16 needs HACC_NETSHOT_PREFIX; build it with make probe16"
#endif

/* Screen size and the size of one 16-bit pixel. */
#define FB_W                640u
#define FB_H                480u
#define BYTES_PER_PX       2u

/* Video memory through the 32-bit area, and the mask that keeps the frame offset. */
#define VRAM_32_BASE        0x05000000u
#define FB_OFFSET_MASK      0x007fffffu

/* One pixel is read by PVR-DMA of one 32-byte unit, the smallest copy the DMA takes. */
#define DMA_UNIT_BYTES      32u
#define DMA_TIMEOUT_US      2000000u

/* Frame counts for the checks and for each step of the cost sweep. */
#define CHECK_FRAMES        1000u
#define SWEEP_FRAMES        60u
#define SWEEP_COUNT         5u

/* Vertex buffer size and OPB overflow count, the same as the other probes. */
#define VBUF_BYTES          (512u * 1024u)
#define OPB_OVERFLOW        3

/* Depths as 1/z. A larger value is nearer the camera. */
#define OPAQUE_INV_Z        0.5f
#define NEAR_INV_Z          1.0f
#define FAR_INV_Z           0.25f

/* ACC2 starts at 128 in every channel. */
#define ACC2_START_ARGB     0x80808080u

/* Halving multiplies by the source colour, so 128 is one half. */
#define HALVE_ARGB          0xff808080u

/* Doubling multiplies by white, which the chip counts as times one. */
#define DOUBLE_ARGB         HACC_COL_WHITE
#define FLOOR_ARGB          HACC_COL_BLACK

/*
 * Holly's PVR_CULLING_CW keeps the counter-clockwise triangles as the viewer sees the picture
 * and drops the clockwise ones (ksma_mesh.h). The volume faces are wound counter-clockwise
 * from outside. So the near face, which faces the eye, is counter-clockwise, and the far face
 * is clockwise. The halving pass needs the far faces, so it uses PVR_CULLING_CCW, which drops
 * the counter-clockwise near faces. The doubling pass needs the near faces, so it uses
 * PVR_CULLING_CW.
 */
#define HALVE_CULLING       PVR_CULLING_CCW
#define DOUBLE_CULLING      PVR_CULLING_CW

/*
 * The floor's depth is 0.5. A face behind the floor has a smaller 1/z, so it passes the test
 * "incoming less than stored".
 */
#define BEHIND_DEPTH        PVR_DEPTHCMP_LESS

/* Boxes in the scene, and the index of box A, the one the second scene opens. */
#define BOX_COUNT           4u
#define BOX_A               0u

/* Box D lies wholly behind the floor: both its faces have 1/z below the floor's 0.5. */
#define BOX_D_NEAR_INV_Z    0.3f
#define BOX_D_FAR_INV_Z     0.2f

/* Regions read in each scene: one centre pixel each. */
#define REGION_COUNT        7u

/* RGB565 layout: red is 5 bits at bit 11, green 6 bits at bit 5, blue 5 bits at bit 0. */
#define RGB565_RED_POS      11u
#define RGB565_GREEN_POS    5u
#define RGB565_5BIT_DROP    3u
#define RGB565_6BIT_DROP    2u

/* A screen box, with the 1/z of its near and far faces. */
typedef struct volume_box {
    float x0;
    float y0;
    float x1;
    float y1;
    float near_inv_z;
    float far_inv_z;
} volume_box_t;

/* A corner of a volume face. */
typedef struct point3 {
    float x;
    float y;
    float z;
} point3_t;

/* One pixel to read: its name, its position and the ACC2 value it must end with. */
typedef struct region {
    const char *name;
    uint32_t    x;
    uint32_t    y;
    uint32_t    acc2;
} region_t;

/* What one scene found for one region. */
typedef struct region_result {
    uint32_t mismatches;
    uint16_t first_bad;
    uint16_t last_got;
    bool     has_bad;
} region_result_t;

/* The polygon headers the frame uses. */
typedef struct probe_headers {
    pvr_poly_hdr_t floor;
    pvr_poly_hdr_t init;
    pvr_poly_hdr_t halve_vol;
    pvr_poly_hdr_t double_vol;
    pvr_poly_hdr_t halve_quad;
    pvr_poly_hdr_t double_quad;
} probe_headers_t;

/*
 * Boxes A and B overlap, and box C overlaps both of them. Box D overlaps the left part of A and
 * sticks out past A's left edge, so its D-only centre lies outside A. No other centre lies in D.
 */
static const volume_box_t BOXES[BOX_COUNT] = {
    { 80.0f, 60.0f, 400.0f, 420.0f, NEAR_INV_Z, FAR_INV_Z },
    { 240.0f, 60.0f, 560.0f, 420.0f, NEAR_INV_Z, FAR_INV_Z },
    { 320.0f, 160.0f, 480.0f, 320.0f, NEAR_INV_Z, FAR_INV_Z },
    { 30.0f, 300.0f, 140.0f, 380.0f, BOX_D_NEAR_INV_Z, BOX_D_FAR_INV_Z },
};

/*
 * acc2 is the ACC2 value after the passes: 128, halved once for each of boxes A, B and C over
 * the pixel. Box D adds nothing, because its halving and doubling cancel.
 */
static const region_t REGIONS[REGION_COUNT] = {
    { "none", 20u, 20u, 128u },
    { "A", 120u, 240u, 64u },
    { "B", 500u, 240u, 64u },
    { "AB", 280u, 100u, 32u },
    { "ABC", 360u, 240u, 16u },
    { "D", 50u, 340u, 128u },
    { "AD", 110u, 340u, 64u },
};

/* The sweep steps: N pairs of full-screen layers each. */
static const uint32_t SWEEP_PAIRS[SWEEP_COUNT] = { 0u, 1u, 2u, 4u, 8u };

static hacc_alu_t g_alu;
static probe_headers_t g_hdr;
static region_result_t g_scene1[REGION_COUNT];
static region_result_t g_scene2[REGION_COUNT];

/* One 32-byte unit of the frame, copied in by PVR-DMA and read as aligned 16-bit values. */
static uint16_t g_unit[DMA_UNIT_BYTES / BYTES_PER_PX] __attribute__((aligned(32)));

/*
 * False once a wait or a copy from video memory has failed. Later frames and reads are then
 * skipped, so no more work goes to a chip that did not finish.
 */
static bool chip_ok = true;

/* The RGB565 value of an 8-bit grey level: each channel keeps its top bits. */
static uint16_t grey_565(uint32_t level) {
    const uint32_t five = level >> RGB565_5BIT_DROP;
    const uint32_t six = level >> RGB565_6BIT_DROP;

    return (uint16_t)((five << RGB565_RED_POS) | (six << RGB565_GREEN_POS) | five);
}

/* The byte offset of the frame the chip last drew, in the 32-bit area. */
static uint32_t frame_offset(void) {
    return PVR_GET(PVR_RENDER_ADDR) & FB_OFFSET_MASK;
}

/*
 * Read the 16-bit pixel at (x, y) of the frame the chip last drew. PVR-DMA copies the 32-byte
 * unit that holds the pixel into RAM, and the pixel is then read as an aligned 16-bit value.
 * Returns 0 and clears chip_ok when the copy fails.
 */
static uint16_t read_pixel(uint32_t x, uint32_t y) {
    const uint32_t byte_off = frame_offset() + (y * FB_W + x) * BYTES_PER_PX;
    const uint32_t unit = byte_off & ~(DMA_UNIT_BYTES - 1u);
    const uint32_t index = (byte_off - unit) / BYTES_PER_PX;
    const pvr_ptr_t src = (pvr_ptr_t)(uintptr_t)(VRAM_32_BASE | unit);

    if (sh4der_pvrx_vram_download(g_unit, src, DMA_UNIT_BYTES, SH4DER_PVRX_AREA_32,
                                  SH4DER_PVRX_END_POLL, DMA_TIMEOUT_US) != 0) {
        chip_ok = false;
        return 0u;
    }
    return g_unit[index];
}

/*
 * Build a translucent header that reads or writes ACC2. src_acc2 and dst_acc2 pick ACC2 as
 * the source and the destination. Depth is never written.
 */
static void compile_acc2_hdr(pvr_poly_hdr_t *hdr,
                             pvr_blend_mode_t src,
                             pvr_blend_mode_t dst,
                             bool src_acc2,
                             bool dst_acc2,
                             pvr_depthcmp_mode_t depth,
                             pvr_cull_mode_t culling) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = culling;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.depth.comparison = depth;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = src;
    cxt.blend.dst = dst;
    cxt.blend.src_enable = src_acc2;
    cxt.blend.dst_enable = dst_acc2;
    pvr_poly_compile(hdr, &cxt);
}

/* Build the opaque floor header: normal depth test and depth write, no culling. */
static void compile_floor_hdr(pvr_poly_hdr_t *hdr) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
    cxt.depth.write = PVR_DEPTHWRITE_ENABLE;
    pvr_poly_compile(hdr, &cxt);
}

/* Build every header the frame uses. Call once, after pvr_init. */
static void compile_headers(probe_headers_t *h) {
    compile_floor_hdr(&h->floor);
    /* Write the start value into ACC2. */
    compile_acc2_hdr(&h->init, PVR_BLEND_ONE, PVR_BLEND_ZERO, false, true,
                     PVR_DEPTHCMP_ALWAYS, PVR_CULLING_NONE);
    /* Multiply ACC2 by the source colour (one half), on the volume faces behind the floor. */
    compile_acc2_hdr(&h->halve_vol, PVR_BLEND_ZERO, PVR_BLEND_DESTCOLOR, false, true,
                     BEHIND_DEPTH, HALVE_CULLING);
    /* Add ACC2 to itself (times two), on the volume faces behind the floor. */
    compile_acc2_hdr(&h->double_vol, PVR_BLEND_DESTCOLOR, PVR_BLEND_ONE, false, true,
                     BEHIND_DEPTH, DOUBLE_CULLING);
    /* The same two passes on full-screen layers, with no culling, for the cost sweep. */
    compile_acc2_hdr(&h->halve_quad, PVR_BLEND_ZERO, PVR_BLEND_DESTCOLOR, false, true,
                     BEHIND_DEPTH, PVR_CULLING_NONE);
    compile_acc2_hdr(&h->double_quad, PVR_BLEND_DESTCOLOR, PVR_BLEND_ONE, false, true,
                     BEHIND_DEPTH, PVR_CULLING_NONE);
}

/* Send one triangle as its own strip, with header hdr and one vertex colour. */
static void send_tri(const pvr_poly_hdr_t *hdr,
                     const point3_t *a,
                     const point3_t *b,
                     const point3_t *c,
                     uint32_t argb) {
    uint32_t sq = sh4der_sqsend_begin();

    sq = sh4der_sqsend_hdr(sq, hdr);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, a->x, a->y, a->z, 0.0f, 0.0f, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, b->x, b->y, b->z, 0.0f, 0.0f, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, c->x, c->y, c->z, 0.0f, 0.0f, argb);
    sh4der_sqsend_end(sq);
}

/*
 * Send the twelve triangles of one box, as six faces. The near face is wound counter-clockwise
 * as the eye sees it, and the far face clockwise. The four side faces are edge-on: their
 * screen area is zero, so they put no pixel on the picture. They are still sent, so the box is
 * a closed volume. skip_near leaves out the near face, which is how a camera inside the box is
 * simulated.
 */
static void send_box(const pvr_poly_hdr_t *hdr,
                     const volume_box_t *b,
                     uint32_t argb,
                     bool skip_near) {
    const point3_t n00 = { b->x0, b->y0, b->near_inv_z };
    const point3_t n10 = { b->x1, b->y0, b->near_inv_z };
    const point3_t n01 = { b->x0, b->y1, b->near_inv_z };
    const point3_t n11 = { b->x1, b->y1, b->near_inv_z };
    const point3_t f00 = { b->x0, b->y0, b->far_inv_z };
    const point3_t f10 = { b->x1, b->y0, b->far_inv_z };
    const point3_t f01 = { b->x0, b->y1, b->far_inv_z };
    const point3_t f11 = { b->x1, b->y1, b->far_inv_z };

    if (!skip_near) {
        send_tri(hdr, &n00, &n01, &n10, argb);
        send_tri(hdr, &n10, &n01, &n11, argb);
    }
    send_tri(hdr, &f00, &f10, &f01, argb);
    send_tri(hdr, &f10, &f11, &f01, argb);

    /* Left, right, top and bottom side faces, two triangles each. */
    send_tri(hdr, &n00, &n01, &f00, argb);
    send_tri(hdr, &n01, &f01, &f00, argb);
    send_tri(hdr, &n10, &n11, &f10, argb);
    send_tri(hdr, &n11, &f11, &f10, argb);
    send_tri(hdr, &n00, &f00, &n10, argb);
    send_tri(hdr, &f00, &f10, &n10, argb);
    send_tri(hdr, &n01, &f01, &n11, argb);
    send_tri(hdr, &f01, &f11, &n11, argb);
}

/* Send every box with the header hdr. skip_a_near leaves out the near face of box A. */
static void send_volumes(const pvr_poly_hdr_t *hdr, uint32_t argb, bool skip_a_near) {
    uint32_t i;

    for (i = 0u; i < BOX_COUNT; i++) {
        send_box(hdr, &BOXES[i], argb, skip_a_near && (i == BOX_A));
    }
}

/* Send one full-screen quad at depth z with the header hdr and one colour. */
static void send_full_quad(const pvr_poly_hdr_t *hdr, float z, uint32_t argb) {
    hacc_sq_rect(hdr, 0.0f, 0.0f, (float)FB_W, (float)FB_H, z, 0.0f, 0.0f, 1.0f, 1.0f,
                 argb, argb);
}

/* Draw the opaque floor in its own list. */
static void draw_floor(const probe_headers_t *h) {
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_full_quad(&h->floor, OPAQUE_INV_Z, FLOOR_ARGB);
    pvr_list_finish();
}

/*
 * Draw one checked frame: the floor, then the translucent list. The list holds the start
 * value, the halving faces, the doubling faces and the readout, in that order.
 */
static void draw_check_frame(bool skip_a_near) {
    sh4der_pvrx_scene_begin();
    draw_floor(&g_hdr);
    pvr_list_begin(PVR_LIST_TR_POLY);
    send_full_quad(&g_hdr.init, FAR_INV_Z, ACC2_START_ARGB);
    send_volumes(&g_hdr.halve_vol, HALVE_ARGB, skip_a_near);
    send_volumes(&g_hdr.double_vol, DOUBLE_ARGB, skip_a_near);
    hacc_math_add_r1_to_r0(&g_alu, (float)FB_W, (float)FB_H, FAR_INV_Z);
    pvr_list_finish();
}

/*
 * Draw one sweep frame: the floor, the start value, pairs full-screen halving and doubling
 * layers, and the readout.
 */
static void draw_sweep_frame(uint32_t pairs) {
    uint32_t p;

    sh4der_pvrx_scene_begin();
    draw_floor(&g_hdr);
    pvr_list_begin(PVR_LIST_TR_POLY);
    send_full_quad(&g_hdr.init, FAR_INV_Z, ACC2_START_ARGB);
    for (p = 0u; p < pairs; p++) {
        send_full_quad(&g_hdr.halve_quad, FAR_INV_Z, HALVE_ARGB);
        send_full_quad(&g_hdr.double_quad, FAR_INV_Z, DOUBLE_ARGB);
    }
    hacc_math_add_r1_to_r0(&g_alu, (float)FB_W, (float)FB_H, FAR_INV_Z);
    pvr_list_finish();
}

/* End the open scene and wait until the chip is done. Clears chip_ok when the wait fails. */
static bool finish_frame(void) {
    sh4der_pvrx_scene_finish();
    if (sh4der_pvrx_wait_idle() != 0) {
        chip_ok = false;
    }
    return chip_ok;
}

/* Read every region of the frame just drawn and count the pixels that differ. */
static void check_regions(region_result_t *res) {
    uint32_t r;

    for (r = 0u; r < REGION_COUNT; r++) {
        const uint16_t got = read_pixel(REGIONS[r].x, REGIONS[r].y);
        uint16_t want;

        if (!chip_ok) {
            return;
        }
        want = grey_565(REGIONS[r].acc2);
        res[r].last_got = got;
        if (got != want) {
            res[r].mismatches++;
            if (!res[r].has_bad) {
                res[r].has_bad = true;
                res[r].first_bad = got;
            }
        }
    }
}

/*
 * Draw and check CHECK_FRAMES frames of one scene. skip_a_near opens the camera-inside
 * scene. shot_name, when not NULL, is the screenshot taken after the first frame.
 */
static void run_check_scene(bool skip_a_near, region_result_t *res, const char *shot_name) {
    uint32_t frame;

    for (frame = 0u; frame < CHECK_FRAMES && chip_ok; frame++) {
        draw_check_frame(skip_a_near);
        if (!finish_frame()) {
            break;
        }
        check_regions(res);
        if (frame == 0u && chip_ok && shot_name != NULL) {
            vid_waitvbl();
            sh4der_netshot(shot_name);
        }
    }
}

/* Print one line per region: the expected and the first bad value, and the mismatch count. */
static void print_regions(const char *prefix, const region_result_t *res) {
    uint32_t r;

    for (r = 0u; r < REGION_COUNT; r++) {
        const uint16_t got = res[r].has_bad ? res[r].first_bad : res[r].last_got;

        printf("probe16: region %s%s expected=0x%04x got=0x%04x mismatches=%lu/%lu\n",
               prefix, REGIONS[r].name, (unsigned int)grey_565(REGIONS[r].acc2),
               (unsigned int)got, (unsigned long)res[r].mismatches,
               (unsigned long)CHECK_FRAMES);
    }
}

/*
 * The average chip render time, in microseconds, of SWEEP_FRAMES sweep frames with pairs
 * pairs of layers. Returns 0 when the chip fails.
 */
static uint32_t sweep_render_us(uint32_t pairs) {
    uint64_t sum_ns = 0u;
    uint32_t i;

    for (i = 0u; i < SWEEP_FRAMES && chip_ok; i++) {
        pvr_stats_t st;

        draw_sweep_frame(pairs);
        if (!finish_frame()) {
            break;
        }
        if (pvr_get_stats(&st) == 0) {
            sum_ns += st.rnd_last_time;
        }
    }
    return (uint32_t)(sum_ns / SWEEP_FRAMES / HACC_NS_PER_US);
}

/*
 * Time every sweep step and print the cost of one layer pixel. layers counts the pairs, so a
 * pair is two layers. The cost is the extra time over the zero-pair baseline, divided by the
 * pixels of the extra layers.
 */
static void run_sweep(void) {
    uint32_t us[SWEEP_COUNT];
    uint32_t i;

    for (i = 0u; i < SWEEP_COUNT && chip_ok; i++) {
        us[i] = sweep_render_us(SWEEP_PAIRS[i]);
    }
    if (!chip_ok) {
        return;
    }
    for (i = 0u; i < SWEEP_COUNT; i++) {
        const int32_t diff = (int32_t)us[i] - (int32_t)us[0];
        const int32_t layer_px = (int32_t)(2u * SWEEP_PAIRS[i] * FB_W * FB_H);
        int32_t ns_per_px = 0;

        if (SWEEP_PAIRS[i] != 0u) {
            ns_per_px = diff * (int32_t)HACC_NS_PER_US / layer_px;
        }
        printf("probe16: layers=%lu render_us=%lu ns_per_layer_pixel=%ld\n",
               (unsigned long)SWEEP_PAIRS[i], (unsigned long)us[i], (long)ns_per_px);
    }
}

/* Print the tile accelerator's error counts since start-up. */
static void print_ta_errors(void) {
    sh4der_pvrx_ta_t ta_now;
    uint32_t i;

    sh4der_pvrx_ta_errors(&ta_now);
    printf("probe16_register_stencil: ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", (unsigned long)sh4der_pvrx_ta_opb_switches());
}

int main(void) {
    pvr_init_params_t params = {
        .opb_sizes = {
            PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_32, PVR_BINSIZE_0, PVR_BINSIZE_0
        },
        .vertex_buf_size = VBUF_BYTES,
        .autosort_disabled = 1,
        .opb_overflow_count = OPB_OVERFLOW,
    };

    sh4der_reset_install();
    vid_set_mode(DM_640x480, PM_RGB565);
    if (pvr_init(&params) != 0) {
        printf("probe16_register_stencil: pvr_init FAILED\n");
        return 1;
    }
    printf("probe16_register_stencil: vram free after pvr_init %lu\n",
           (unsigned long)pvr_mem_available());
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(0.0f, 0.0f, 0.0f);
    sh4der_netshot_files(HACC_NETSHOT_PREFIX);
    hacc_alu_init(&g_alu);
    compile_headers(&g_hdr);

    run_check_scene(false, g_scene1, "regions");
    run_check_scene(true, g_scene2, NULL);
    if (chip_ok) {
        vid_waitvbl();
        sh4der_netshot("inside");
    }
    print_regions("", g_scene1);
    print_regions("cam/", g_scene2);
    if (chip_ok) {
        run_sweep();
    }
    if (!chip_ok) {
        printf("probe16: chip wait or read-back FAILED\n");
    }

    sh4der_pvrx_wait_idle();
    print_ta_errors();
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    vid_set_mode(DM_640x480, PM_RGB565);
    printf("probe16: clean exit\n");
    return 0;
}
