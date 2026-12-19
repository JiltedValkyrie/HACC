/*
 * Probe 17 (exclusion volume): what a PVR_MODIFIER_EXCLUDE_LAST_POLY volume does to the shadow
 * state of a pixel, and whether the order of the volumes in the modifier list changes the result.
 *
 * The floor is an opaque rectangle over the whole screen, sent as a two-parameter polygon the
 * way probe 07 does it. Parameter set 1, used outside every volume, is bright grey. Parameter
 * set 2, used inside a volume, is dark grey. Each pixel therefore reads as one of two RGB565
 * values.
 *
 * Three closed boxes go in the modifier list. Each box is 12 triangles and straddles the floor:
 * its near face is in front of the floor and its far face is behind it. The boxes are:
 *   I1: an inclusion box at the left middle of the screen.
 *   E:  an exclusion box over the right half of I1 that reaches further right.
 *   I2: an inclusion box over the right part of E that reaches past E's right edge.
 *
 * Scene 1 sends I1, E, I2 in that order. Scene 2 sends E, I1, I2. Scene 3 sends E alone. Each
 * scene runs 300 frames. Every frame reads the pixel of each region, and the probe counts the
 * frames where a region's value differs from the frame before.
 *
 * Two calibration frames come first. The floor alone gives the value of parameter set 1. The
 * floor under a full-screen inclusion box gives the value of parameter set 2. A region's value
 * is printed as "lit" when it equals set 1, "shadow" when it equals set 2, and "other" when it
 * equals neither. No expected values are given: the probe reports what the chip draws.
 *
 * File: probes/17_exclusion_volume/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <kos.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_sqsend.h"
#include "sh4der_netload.h"
#include "hacc/core/types.h"
#include "hacc/core/sq.h"
#include "hacc/core/pass.h"
#include "hacc/core/impulse.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#ifndef HACC_NETSHOT_PREFIX
#error "probe 17 needs HACC_NETSHOT_PREFIX; build it with make probe17"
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

/* Frames drawn for each scene. */
#define SCENE_FRAMES        300u

/* Vertex buffer size and OPB overflow count, as in the other probes. */
#define VBUF_BYTES          (512u * 1024u)
#define OPB_OVERFLOW        3

/* Depths as 1/z. A larger value is nearer the camera. */
#define OPAQUE_INV_Z        0.5f
#define NEAR_INV_Z          1.0f
#define FAR_INV_Z           0.25f
/* The far face is this many pixels smaller on each side, so no side face is edge-on. */
#define FAR_INSET_PX        2.0f

/* The two parameter sets of the floor as ARGB colours: set 1 is bright, set 2 is dark. */
#define SET1_ARGB           0xffc0c0c0u
#define SET2_ARGB           0xff404040u

/* The white texture that both parameter sets multiply their colour by. */
#define FLAT_SIDE           8u
#define FLAT_PX             (FLAT_SIDE * FLAT_SIDE)
#define RGB565_WHITE        0xffffu

/* Bits 7 to 0 of PVR_CHEAP_SHADOW hold the shadow scale. The enable bit is kept off. */
#define SHADOW_SCALE_MASK   0xffu

/* A box is six faces of two triangles. A triangle holds three corners of three floats. */
#define BOX_TRIS            12u
#define TRI_FLOATS          HACC_MODVOL_TRI_FLOATS
#define BOX_FLOATS          (BOX_TRIS * TRI_FLOATS)
#define POINT_FLOATS        3u

/* Box numbers. BOX_FULL is the screen-sized box of the shadow calibration. */
#define BOX_I1              0u
#define BOX_E               1u
#define BOX_I2              2u
#define BOX_FULL            3u
#define BOX_COUNT           4u

/* Regions, each with one read point. The lit calibration reads the first one. */
#define REGION_COUNT        6u
#define CALIB_X             30u
#define CALIB_Y             30u

/* Length of an array whose size the compiler knows. */
#define ARRAY_LEN(a)        (sizeof(a) / sizeof((a)[0]))

/* Whether a volume includes the pixels inside it or excludes them. */
enum volume_mode {
    MODE_INCLUDE = 0,
    MODE_EXCLUDE
};

/* A screen box in pixels, with the 1/z of its near and far faces. */
typedef struct volume_box {
    float x0;
    float y0;
    float x1;
    float y1;
    float near_inv_z;
    float far_inv_z;
} volume_box_t;

/* One corner of a box face. */
typedef struct point3 {
    float x;
    float y;
    float z;
} point3_t;

/* One volume sent in a scene: which box, and whether it includes or excludes. */
typedef struct volume_step {
    uint32_t box;
    enum volume_mode mode;
} volume_step_t;

/* One scene: the name of its screenshot and the volumes it sends, in order. */
typedef struct scene {
    const char *shot_name;
    const volume_step_t *steps;
    uint32_t step_count;
} scene_t;

/* One pixel to read: its name and its position. */
typedef struct region {
    const char *name;
    uint32_t x;
    uint32_t y;
} region_t;

/* The value a region got last, and how many frames changed it. */
typedef struct region_track {
    uint16_t last_got;
    uint32_t changes;
} region_track_t;

/*
 * The boxes in screen pixels. All of them span rows 120 to 360. I1 covers columns 60 to 300, E
 * covers 220 to 460 and I2 covers 380 to 580. So E overlaps the right half of I1, and I2
 * overlaps only the right part of E. BOX_FULL covers the whole screen for the calibration.
 */
static const volume_box_t BOXES[BOX_COUNT] = {
    { 60.0f, 120.0f, 300.0f, 360.0f, NEAR_INV_Z, FAR_INV_Z },
    { 220.0f, 120.0f, 460.0f, 360.0f, NEAR_INV_Z, FAR_INV_Z },
    { 380.0f, 120.0f, 580.0f, 360.0f, NEAR_INV_Z, FAR_INV_Z },
    { 0.0f, 0.0f, (float)FB_W, (float)FB_H, NEAR_INV_Z, FAR_INV_Z },
};

/* The volumes of each scene, in the order they are sent. */
static const volume_step_t SCENE1_STEPS[] = {
    { BOX_I1, MODE_INCLUDE },
    { BOX_E, MODE_EXCLUDE },
    { BOX_I2, MODE_INCLUDE },
};

static const volume_step_t SCENE2_STEPS[] = {
    { BOX_E, MODE_EXCLUDE },
    { BOX_I1, MODE_INCLUDE },
    { BOX_I2, MODE_INCLUDE },
};

static const volume_step_t SCENE3_STEPS[] = {
    { BOX_E, MODE_EXCLUDE },
};

static const volume_step_t CALIB_STEPS[] = {
    { BOX_FULL, MODE_INCLUDE },
};

static const scene_t SCENES[] = {
    { "scene1", SCENE1_STEPS, (uint32_t)ARRAY_LEN(SCENE1_STEPS) },
    { "scene2", SCENE2_STEPS, (uint32_t)ARRAY_LEN(SCENE2_STEPS) },
    { "scene3", SCENE3_STEPS, (uint32_t)ARRAY_LEN(SCENE3_STEPS) },
};

/*
 * The read points. A name lists the boxes that cover its pixel. The names describe the layout,
 * so in scene 3, where only E is sent, the region I1-only still reads the pixel that I1 covers.
 */
static const region_t REGIONS[REGION_COUNT] = {
    { "none", CALIB_X, CALIB_Y },
    { "I1-only", 140u, 240u },
    { "I1+E", 260u, 240u },
    { "E-only", 340u, 240u },
    { "E+I2", 420u, 240u },
    { "I2-only", 520u, 240u },
};

static pvr_poly_mod_hdr_t g_floor_hdr;
static pvr_mod_hdr_t g_mod_other;
static pvr_mod_hdr_t g_mod_include;
static pvr_mod_hdr_t g_mod_exclude;
static pvr_ptr_t g_vram_flat;
static uint16_t g_ram_flat[FLAT_PX] __attribute__((aligned(32)));

/* One 32-byte unit of the frame, copied in by PVR-DMA and read as aligned 16-bit values. */
static uint16_t g_unit[DMA_UNIT_BYTES / BYTES_PER_PX] __attribute__((aligned(32)));

/* The triangles of each box, computed once at start-up. */
static float g_box_tris[BOX_COUNT][BOX_FLOATS];
static region_track_t g_track[REGION_COUNT];
static uint16_t g_lit_565;
static uint16_t g_shadow_565;

/*
 * False once a wait or a copy from video memory has failed. Later frames and reads are then
 * skipped, so no more work goes to a chip that did not finish.
 */
static bool chip_ok = true;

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

/* Load the white texture into video memory. Start-up only, so pvr_txr_load is allowed. */
static void init_flat_texture(void) {
    uint32_t i;

    for (i = 0u; i < FLAT_PX; i++) {
        g_ram_flat[i] = RGB565_WHITE;
    }
    pvr_txr_load(g_ram_flat, g_vram_flat, FLAT_PX * sizeof(uint16_t));
}

/*
 * Build the two-parameter header of the floor. Both parameter sets use the white texture, so
 * each set shows its vertex colour. Depth is tested and written as for an ordinary opaque poly.
 */
static void compile_floor_hdr(void) {
    pvr_poly_cxt_t cxt;
    const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;

    pvr_poly_cxt_txr_mod(&cxt, PVR_LIST_OP_POLY,
                         fmt, (int)FLAT_SIDE, (int)FLAT_SIDE, g_vram_flat, PVR_FILTER_NONE,
                         fmt, (int)FLAT_SIDE, (int)FLAT_SIDE, g_vram_flat, PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.specular = true;
    cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
    cxt.depth.write = PVR_DEPTHWRITE_ENABLE;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.txr2.env = PVR_TXRENV_MODULATE;
    cxt.txr2.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_mod_compile(&g_floor_hdr, &cxt);
}

/*
 * Build the three modifier headers. The other-polygon header marks the triangles of a volume
 * that are not its last. The two last-polygon headers mark the last triangle as an inclusion or
 * as an exclusion. Culling is off, so every face of a box counts, whichever way it faces.
 */
static void compile_mod_hdrs(void) {
    pvr_mod_compile(&g_mod_other, PVR_LIST_OP_MOD, PVR_MODIFIER_OTHER_POLY,
                    PVR_CULLING_NONE);
    pvr_mod_compile(&g_mod_include, PVR_LIST_OP_MOD, PVR_MODIFIER_INCLUDE_LAST_POLY,
                    PVR_CULLING_NONE);
    pvr_mod_compile(&g_mod_exclude, PVR_LIST_OP_MOD, PVR_MODIFIER_EXCLUDE_LAST_POLY,
                    PVR_CULLING_NONE);
}

/* Write one corner of a triangle: its screen x, its screen y and its depth. */
static void put_corner(float *dst, const point3_t *p) {
    dst[0] = p->x;
    dst[1] = p->y;
    dst[2] = p->z;
}

/*
 * Write one triangle at dst, nine floats in the order pvr_modifier_vol_t uses. Return the place
 * where the next triangle goes.
 */
static float *put_tri(float *dst, const point3_t *a, const point3_t *b, const point3_t *c) {
    put_corner(dst, a);
    put_corner(dst + POINT_FLOATS, b);
    put_corner(dst + 2u * POINT_FLOATS, c);
    return dst + TRI_FLOATS;
}

/*
 * Write the twelve triangles of box b into dst: the near face, the far face and the four side
 * faces, two triangles each. The side faces are edge-on on screen, so they cover no pixel. They
 * are still written, because they close the volume.
 */
static void build_box(const volume_box_t *b, float *dst) {
    const point3_t n00 = { b->x0, b->y0, b->near_inv_z };
    const point3_t n10 = { b->x1, b->y0, b->near_inv_z };
    const point3_t n01 = { b->x0, b->y1, b->near_inv_z };
    const point3_t n11 = { b->x1, b->y1, b->near_inv_z };
    const point3_t f00 = { b->x0 + FAR_INSET_PX, b->y0 + FAR_INSET_PX, b->far_inv_z };
    const point3_t f10 = { b->x1 - FAR_INSET_PX, b->y0 + FAR_INSET_PX, b->far_inv_z };
    const point3_t f01 = { b->x0 + FAR_INSET_PX, b->y1 - FAR_INSET_PX, b->far_inv_z };
    const point3_t f11 = { b->x1 - FAR_INSET_PX, b->y1 - FAR_INSET_PX, b->far_inv_z };
    float *t = dst;

    t = put_tri(t, &n00, &n01, &n10);
    t = put_tri(t, &n10, &n01, &n11);
    t = put_tri(t, &f00, &f10, &f01);
    t = put_tri(t, &f10, &f11, &f01);
    t = put_tri(t, &n00, &n01, &f00);
    t = put_tri(t, &n01, &f01, &f00);
    t = put_tri(t, &n10, &n11, &f10);
    t = put_tri(t, &n11, &f11, &f10);
    t = put_tri(t, &n00, &f00, &n10);
    t = put_tri(t, &f00, &f10, &n10);
    t = put_tri(t, &n01, &f01, &n11);
    t = put_tri(t, &f01, &f11, &n11);
}

/* Work out the triangles of every box once, at start-up, so no frame repeats the work. */
static void build_all_boxes(void) {
    uint32_t i;

    for (i = 0u; i < BOX_COUNT; i++) {
        build_box(&BOXES[i], g_box_tris[i]);
    }
}

/* The last-polygon header of a volume with this mode. */
static const pvr_mod_hdr_t *last_hdr(enum volume_mode mode) {
    if (mode == MODE_EXCLUDE) {
        return &g_mod_exclude;
    }
    return &g_mod_include;
}

/*
 * Send one closed box as a modifier volume. The other-polygon header comes before the first
 * triangle, and the last-polygon header of the box's mode comes before the twelfth. The
 * triangles between them are sent with no header of their own.
 */
static void send_step(const volume_step_t *step) {
    const pvr_mod_hdr_t *last = last_hdr(step->mode);

    hacc_modvol_submit_tris(&g_mod_other, last, g_box_tris[step->box], BOX_TRIS);
}

/*
 * Draw one frame: the floor in the opaque list, then the volumes of steps in the modifier list.
 * A count of 0 draws the floor alone and opens no modifier list.
 */
static void draw_frame(const volume_step_t *steps, uint32_t count) {
    uint32_t i;

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_modvol_sq_rect_tpcm(&g_floor_hdr, 0.0f, 0.0f, (float)FB_W, (float)FB_H,
                             OPAQUE_INV_Z, 0.0f, 0.0f, 1.0f, 1.0f, SET1_ARGB, SET2_ARGB);
    pvr_list_finish();
    if (count == 0u) {
        return;
    }
    pvr_list_begin(PVR_LIST_OP_MOD);
    for (i = 0u; i < count; i++) {
        send_step(&steps[i]);
    }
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

/* Read every region of the frame just drawn and update its track. */
static void read_regions(uint32_t frame) {
    uint32_t r;

    for (r = 0u; r < REGION_COUNT; r++) {
        const uint16_t got = read_pixel(REGIONS[r].x, REGIONS[r].y);

        if (!chip_ok) {
            return;
        }
        if (frame > 0u && got != g_track[r].last_got) {
            g_track[r].changes++;
        }
        g_track[r].last_got = got;
    }
}

/* Name the value a region got: set 1 is "lit", set 2 is "shadow", anything else is "other". */
static const char *class_of(uint16_t got) {
    if (got == g_lit_565) {
        return "lit";
    }
    if (got == g_shadow_565) {
        return "shadow";
    }
    return "other";
}

/* Print one line per region of a scene: its last value, its class and its change count. */
static void print_regions(uint32_t scene_no) {
    uint32_t r;

    for (r = 0u; r < REGION_COUNT; r++) {
        printf("probe17: scene=%lu region=%s got=0x%04x %s changes=%lu/%lu\n",
               (unsigned long)scene_no, REGIONS[r].name, (unsigned int)g_track[r].last_got,
               class_of(g_track[r].last_got), (unsigned long)g_track[r].changes,
               (unsigned long)(SCENE_FRAMES - 1u));
    }
}

/* Clear every region's track before a scene starts. */
static void reset_tracks(void) {
    uint32_t r;

    for (r = 0u; r < REGION_COUNT; r++) {
        g_track[r].last_got = 0u;
        g_track[r].changes = 0u;
    }
}

/*
 * Run one scene for SCENE_FRAMES frames, reading every region in each frame. Then print the
 * regions and take the screenshot. A failed wait stops the scene and prints a line instead.
 */
static void run_scene(uint32_t scene_no, const scene_t *scene) {
    uint32_t frame;

    reset_tracks();
    for (frame = 0u; frame < SCENE_FRAMES && chip_ok; frame++) {
        draw_frame(scene->steps, scene->step_count);
        if (!finish_frame()) {
            break;
        }
        read_regions(frame);
    }
    if (!chip_ok) {
        printf("probe17: scene=%lu chip wait or read-back FAILED\n", (unsigned long)scene_no);
        return;
    }
    print_regions(scene_no);
    vid_waitvbl();
    sh4der_netshot(scene->shot_name);
}

/*
 * Draw one frame with the volumes of steps, then return the value the chip gives the calibration
 * pixel. Returns 0 and clears chip_ok when the wait or the read fails.
 */
static uint16_t calibrate(const volume_step_t *steps, uint32_t count) {
    draw_frame(steps, count);
    if (!finish_frame()) {
        return 0u;
    }
    return read_pixel(CALIB_X, CALIB_Y);
}

/*
 * Load the textures and build the headers and the boxes. Then take the two calibration values,
 * and run the three scenes in order.
 */
static void run_probe(void) {
    uint32_t i;

    init_flat_texture();
    compile_mod_hdrs();
    compile_floor_hdr();
    build_all_boxes();

    g_lit_565 = calibrate(NULL, 0u);
    printf("probe17: calibration lit (set 1) got=0x%04x\n", (unsigned int)g_lit_565);
    g_shadow_565 = calibrate(CALIB_STEPS, (uint32_t)ARRAY_LEN(CALIB_STEPS));
    printf("probe17: calibration shadow (set 2) got=0x%04x\n", (unsigned int)g_shadow_565);
    if (chip_ok && g_lit_565 == g_shadow_565) {
        printf("probe17: calibration values are equal, the two sets cannot be told apart\n");
    }
    for (i = 0u; i < (uint32_t)ARRAY_LEN(SCENES) && chip_ok; i++) {
        run_scene(i + 1u, &SCENES[i]);
    }
    if (!chip_ok) {
        printf("probe17: chip wait or read-back FAILED\n");
    }
}

/* Print the tile accelerator's error counts since start-up. */
static void print_ta_errors(void) {
    sh4der_pvrx_ta_t ta_now;
    uint32_t i;

    sh4der_pvrx_ta_errors(&ta_now);
    printf("probe17_exclusion_volume: ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", (unsigned long)sh4der_pvrx_ta_opb_switches());
}

int main(void) {
    pvr_init_params_t params = {
        .opb_sizes = {
            PVR_BINSIZE_16, PVR_BINSIZE_32, PVR_BINSIZE_32, PVR_BINSIZE_32, PVR_BINSIZE_0
        },
        .vertex_buf_size = VBUF_BYTES,
        .autosort_disabled = 1,
        .opb_overflow_count = OPB_OVERFLOW,
    };
    uint32_t saved_cfg2;
    uint32_t saved_shadow;

    sh4der_reset_install();
    vid_set_mode(DM_640x480, PM_RGB565);
    if (pvr_init(&params) != 0) {
        printf("probe17_exclusion_volume: pvr_init FAILED\n");
        return 1;
    }
    printf("probe17_exclusion_volume: vram free after pvr_init %lu\n",
           (unsigned long)pvr_mem_available());
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(0.0f, 0.0f, 0.0f);
    sh4der_netshot_files(HACC_NETSHOT_PREFIX);

    /* Two-parameter polygons need the cheap shadow off, as in probe 07. The RGB565 output
     * runs without dither, so one colour gives one pixel value at every position. */
    saved_cfg2 = PVR_GET(PVR_FB_CFG_2);
    saved_shadow = PVR_GET(PVR_CHEAP_SHADOW);
    PVR_SET(PVR_FB_CFG_2, HACC_CFG2_565_NODITHER);
    PVR_SET(PVR_CHEAP_SHADOW,
            hacc_impulse_cheap_shadow_reg(false, (uint8_t)(saved_shadow & SHADOW_SCALE_MASK)));

    g_vram_flat = pvr_mem_malloc(FLAT_PX * sizeof(uint16_t));
    if (g_vram_flat) {
        run_probe();
    } else {
        printf("probe17_exclusion_volume: VRAM alloc FAILED\n");
    }

    sh4der_pvrx_wait_idle();
    print_ta_errors();
    PVR_SET(PVR_CHEAP_SHADOW, saved_shadow);
    PVR_SET(PVR_FB_CFG_2, saved_cfg2);
    if (g_vram_flat) {
        pvr_mem_free(g_vram_flat);
    }
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    vid_set_mode(DM_640x480, PM_RGB565);
    printf("probe17_exclusion_volume: clean exit\n");
    return 0;
}
