/*
 * Probe 06 (Shadow Map): hardware checks for the ramp-compare sun shadow map described in
 * docs/research/01-shadow-map.md. Each check prints one result line.
 * S1: a shadow map drawn through a grey ramp texture into a 256 x 256 RGB565 target
 * S2: twelve translucent redraws of a slanted receiver over its own opaque prepass
 * S3: the depth compare in a half-size mask, and the mask multiplied over a scene
 * S4: the cost of one layer at three sizes, doubling in ACC2, and the inverted clamp step
 *
 * File: probes/06_shadow_map/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <kos.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_sqsend.h"
#include "sh4der_tilecut.h"
#include "hacc/hacc.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#ifdef HACC_NETSHOT_PREFIX
#include "sh4der_netload.h"
#endif

/* Screen width, and the 32 x 32 test tile in its top-left corner. */
#define FB_W             640u
#define TILE_W           32u
#define TILE_H           32u
#define TILE_PX          (TILE_W * TILE_H)

/* Most screen rows one read-back copies, at 4 bytes per pixel. */
#define FB_READ_ROWS     128u
#define DMA_TIMEOUT_US   2000000u

/* PVR_RENDER_ADDR keeps the framebuffer offset in its low 23 bits. */
#define FB_OFFSET_MASK   0x007fffffu

/* Base of video memory in the 32-bit access area. */
#define VRAM_32_BASE     0x05000000u

/* PVR_FB_CFG_2 pixel format for a 32-bit render output. */
#define CFG2_ARGB8888    0x00000006u

#define VBUF_BYTES       (512u * 1024u)
#define OPB_OVERFLOW     3

/* Tile area the tile cut can shrink: the whole 640 x 480 screen. */
#define SCREEN_TILES_X   20u
#define SCREEN_TILES_Y   15u
#define TILECUT_TRIES    4
#define TILE_ROUND       31u
#define TILE_SHIFT       5u

#define TXR_FMT_565      (PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED)
#define BYTES_PER_PX_565 2u

/* A depth code is one step of the grey ramp: 6 bits, kept whole in the green channel. */
#define CODE_COUNT       64u
#define CODE_FAR         63u
#define RAMP_ROWS        8u
#define RAMP_V           0.5f

/* Texture coordinate of the centre of the ramp texel that holds a depth code. */
#define CODE_U(code)     (((float)(code) + 0.5f) * (1.0f / (float)CODE_COUNT))

/* Bit fields of one RGB565 pixel. */
#define RED_SHIFT        11u
#define GREEN_SHIFT      5u
#define FIELD5_MASK      31u
#define FIELD6_MASK      63u
#define CHANNEL_MASK     0xffu

/* Fields at or above these values count as lit when a mask pixel is classified. */
#define LIT_MIN_5        16u
#define LIT_MIN_6        32u

/* Most differing pixels a check prints before it only counts them. */
#define DIFF_PRINT_MAX   4u

/* S1: the shadow map. One depth code is MAP_W / CODE_COUNT = 4 pixels wide on the slope. */
#define MAP_W            256u
#define MAP_H            256u
#define MAP_CODE_SHIFT   2u
#define SLOPE_H          128u
#define SLOPE_PX         (MAP_W * SLOPE_H)

/*
 * S1 depths, as the 1/w value sent to the chip (larger is nearer). The slope spans only a
 * thousandth of its depth, because the chip corrects texture coordinates for perspective
 * with the same value: a wider span would bend the ramp between the vertices.
 */
#define Z_BACKGROUND     0.25f
#define Z_SLOPE_NEAR     1.0f
#define Z_SLOPE_FAR      0.999f
#define Z_BOX_FAR        1.5f
#define Z_BOX_NEAR       2.0f

/* S1: two boxes, each a near face and a far face with opposite winding. */
#define BOX_Y0           144u
#define BOX_Y1           240u
#define BOX_L_X0         16u
#define BOX_L_X1         112u
#define BOX_R_X0         144u
#define BOX_R_X1         240u
#define CODE_BOX_NEAR    10u
#define CODE_BOX_FAR     30u

/* S2: 1/w at the four corners of the slanted receiver, and of the flat occluder. */
#define S2_Z_TL          0.50f
#define S2_Z_TR          0.25f
#define S2_Z_BL          0.40f
#define S2_Z_BR          0.20f
#define S2_Z_OCCLUDER    1.0f
#define S2_OCCLUDER_X    24u

/* S2: layer 1 loads ACC2, layers 2 to 11 each add to R0, layer 12 adds ACC2 to R0. */
#define S2_LAYERS        12u
#define S2_ADD_LAYERS    10u
#define S2_ACC2_ARGB     0xff303030u
#define S2_ADD_ARGB      0xff101010u
#define S2_OCCL_ARGB     0xff000040u
#define S2_WANT          0xd0u
#define S2_WANT_OCCL     0x40u

_Static_assert(S2_LAYERS == S2_ADD_LAYERS + 2u, "one load, the adds, and one final add");
_Static_assert(S2_WANT == 0x30u + S2_ADD_LAYERS * 0x10u, "S2_WANT is the sum of the layers");

/* S2: how much nearer each layer is drawn than the one before, in the pushed variant. */
#define S2_PUSH_STEP     (1.0f / 1024.0f)

/* S3: map and mask size, the caster's square in the map, its depth code, and the bias. */
#define S3_W             64u
#define S3_H             64u
#define S3_PX            (S3_W * S3_H)
#define S3_CASTER_LO     16u
#define S3_CASTER_HI     48u
#define S3_CASTER_CODE   20u
#define S3_BIAS_CODES    2u
#define S3_DOUBLINGS     6u

/* S3: the scene the mask is multiplied over, twice the mask size. */
#define S3_SCENE_W       128u
#define S3_SCENE_H       128u
#define S3_SCENE_PX      (S3_SCENE_W * S3_SCENE_H)
#define S3_SCENE_ARGB    0xffc8a078u
#define S3_LIT_X         8u
#define S3_LIT_Y         8u
#define S3_SHADOW_X      80u
#define S3_SHADOW_Y      64u

/* S4: one render target wide enough for all three sizes, and the layer counts timed. */
#define COST_STRIDE      512u
#define COST_MAX_H       240u
#define COST_RUNS        4u
#define COST_LAYERS_LO   4u
#define COST_LAYERS_HI   12u
#define COST_ADD_ARGB    0xff101010u

/* S4: the tile ramp is 0 in its first columns, then rises to 255. */
#define TILE_RAMP_ZERO_W 8u
#define TILE_RAMP_SPAN   (TILE_W - TILE_RAMP_ZERO_W - 1u)

/* S4: inverted colour clamp, low above high. Inputs above 2 give 2, the rest give 255. */
#define STEP_LO          255u
#define STEP_HI          2u
#define STEP_LO_RGB      0x00ffffffu
#define STEP_HI_RGB      0x00020202u

/* Frames the summary picture is drawn before it is saved, so it is on screen. */
#define SHOT_FRAMES      3u

/* One corner of a quad: screen position, 1/w, and texture coordinates. */
typedef struct quad_corner {
    float x;
    float y;
    float z;
    float u;
    float v;
} quad_corner_t;

/* What the S1 slope rows hold, compared with one depth code every four pixels. */
typedef struct slope_stats {
    uint32_t exact;
    uint32_t off_by_one;
    uint32_t worse;
    uint32_t red_blue_err;
    uint32_t not_rising;
    uint32_t dither;
} slope_stats_t;

/* How the S3 mask differs from the reference model. */
typedef struct mask_stats {
    uint32_t green_err;
    uint32_t red_blue_err;
    uint32_t wrong_far;
    uint32_t fringe_got;
    uint32_t fringe_want;
} mask_stats_t;

static uint32_t fb_rows[FB_READ_ROWS * FB_W] __attribute__((aligned(32)));
static uint16_t rtt_ram[MAP_W * (MAP_H + HACC_PVR021_GUARD_ROWS)] __attribute__((aligned(32)));
static uint16_t mask_ram[S3_W * (S3_H + HACC_PVR021_GUARD_ROWS)] __attribute__((aligned(32)));

static uint16_t ram_ramp_map[CODE_COUNT * RAMP_ROWS] __attribute__((aligned(32)));
static uint16_t ram_ramp_recv[CODE_COUNT * RAMP_ROWS] __attribute__((aligned(32)));
static uint16_t ram_tile_ramp[TILE_PX] __attribute__((aligned(32)));

static pvr_ptr_t        vram_ramp_map;
static pvr_ptr_t        vram_ramp_recv;
static pvr_ptr_t        vram_tile_ramp;
static pvr_ptr_t        vram_cost;
static hacc_vreg_t      vr_map;
static hacc_vreg_t      vr_map3;
static hacc_vreg_t      vr_mask;
static hacc_vreg_t      vr_r2;
static hacc_alu_t       g_alu;
static sh4der_tilecut_t g_cut;

/* An 8-bit channel as the chip reads a 5-bit or a 6-bit texture field. */
static uint32_t expand5(uint32_t c5) {
    return (c5 << 3) | (c5 >> 2);
}

static uint32_t expand6(uint32_t c6) {
    return (c6 << 2) | (c6 >> 4);
}

static uint32_t red5(uint16_t px) {
    return ((uint32_t)px >> RED_SHIFT) & FIELD5_MASK;
}

static uint32_t green6(uint16_t px) {
    return ((uint32_t)px >> GREEN_SHIFT) & FIELD6_MASK;
}

static uint32_t blue5(uint16_t px) {
    return (uint32_t)px & FIELD5_MASK;
}

/* The RGB565 pixel of a depth code: all 6 bits in green, the top 5 in red and blue. */
static uint16_t code_to_565(uint32_t code) {
    const uint32_t c5 = code >> 1;

    return (uint16_t)((c5 << RED_SHIFT) | (code << GREEN_SHIFT) | c5);
}

/*
 * Multiply by full white as the chip does it: (v * 255) >> 8, one step low for every value
 * from 1 to 255. It applies to a texture drawn with a white vertex colour, and to a white
 * polygon weighted by a blend factor, where v is the factor after hacc_kbyte.
 */
static uint32_t white_mul(uint32_t v) {
    return (v * HACC_ALU_CHANNEL_MAX) >> 8;
}

/*
 * A texture channel as it reaches the blend unit under a white vertex colour: unchanged
 * when the header takes the texture alone (replace), times white when it modulates.
 */
static uint32_t txr_channel(uint32_t tex8, bool replace) {
    return replace ? tex8 : white_mul(tex8);
}

/* The RGB565 pixel a render target holds after a ramp texel of this depth code is drawn. */
static uint16_t drawn_code_565(uint32_t code, bool replace) {
    const uint32_t rb = txr_channel(expand5(code >> 1), replace) >> 3;
    const uint32_t g = txr_channel(expand6(code), replace) >> 2;

    return (uint16_t)((rb << RED_SHIFT) | (g << GREEN_SHIFT) | rb);
}

/* One layer that inverts a channel: a white polygon weighted by 255 minus the channel. */
static uint32_t blend_inv(uint32_t d) {
    return white_mul(hacc_kbyte(HACC_ALU_CHANNEL_MAX - d));
}

/* One layer that doubles a channel: the channel plus a white polygon weighted by it. */
static uint32_t blend_double(uint32_t d) {
    return hacc_clamp255(d + white_mul(hacc_kbyte(d)));
}

static uint32_t abs_diff(uint32_t a, uint32_t b) {
    return (a > b) ? (a - b) : (b - a);
}

/* Tiles needed to cover px pixels. */
static uint32_t tiles_for(uint32_t px) {
    return (px + TILE_ROUND) >> TILE_SHIFT;
}

/*
 * False once a wait for the chip or a read-back has failed. Every check then does nothing,
 * so no more scenes are sent to a chip that did not finish.
 */
static bool chip_ok = true;

/* Print which check saw the failure and stop all later checks. */
static void chip_fail(const char *check) {
    printf("%s: chip wait or read-back FAILED\n", check);
    chip_ok = false;
}

/*
 * Print that a render-to-texture pass could not cut the tile area, and stop all later
 * checks. No scene is open then, so the caller must draw nothing for that pass.
 */
static void cut_refused(const char *check) {
    printf("%s: tile cut refused\n", check);
    chip_ok = false;
}

/* End the open scene and wait for the chip. Returns false if the wait fails. */
static bool scene_end(const char *check) {
    sh4der_pvrx_scene_finish();
    if (sh4der_pvrx_wait_idle() != 0) {
        chip_fail(check);
        return false;
    }
    return true;
}

/*
 * End a render-to-texture pass. hacc_rtt_end waits for the chip, restores the tile area and
 * reports whether both worked. Returns false if the chip did not finish or the tile tables
 * were not put back; the printed line says which, and no further pass is sent.
 */
static bool rtt_end(const char *check, hacc_rtt_pass_t *pass, uint32_t *cpu_us,
                    uint32_t *gpu_us) {
    if (hacc_rtt_end(&g_cut, pass, cpu_us, gpu_us)) {
        return true;
    }
    if (pass->fault == HACC_RTT_FAULT_TILE_TABLE) {
        printf("%s: tile tables not restored\n", check);
    }
    chip_fail(check);
    return false;
}

/* Render empty scenes, at most TILECUT_TRIES, until the tile cut has found its tables. */
static bool init_tilecut(void) {
    int i;

    sh4der_tilecut_init(&g_cut, SCREEN_TILES_X, SCREEN_TILES_Y);
    for (i = 0; i < TILECUT_TRIES && g_cut.n < g_cut.need; i++) {
        sh4der_pvrx_scene_begin();
        pvr_list_begin(PVR_LIST_OP_POLY);
        pvr_list_finish();
        if (!scene_end("tilecut")) {
            return false;
        }
        sh4der_tilecut_find(&g_cut);
    }
    printf("tilecut found=%u/%u\n", g_cut.n, g_cut.need);
    return g_cut.n >= g_cut.need;
}

/* Copy the top rows of the framebuffer into fb_rows. Returns false if the read fails. */
static bool read_fb_rows(const char *check, uint32_t rows) {
    const uint32_t sof = PVR_GET(PVR_RENDER_ADDR) & FB_OFFSET_MASK;
    const pvr_ptr_t fb = (pvr_ptr_t)(uintptr_t)(VRAM_32_BASE | sof);

    if (sh4der_pvrx_vram_download(fb_rows, fb, rows * FB_W * sizeof(uint32_t),
                                  SH4DER_PVRX_AREA_32, SH4DER_PVRX_END_POLL,
                                  DMA_TIMEOUT_US) != 0) {
        chip_fail(check);
        return false;
    }
    return true;
}

/* Blue channel of one pixel read with read_fb_rows. */
static uint32_t fb_blue(uint32_t x, uint32_t y) {
    return fb_rows[y * FB_W + x] & CHANNEL_MASK;
}

/*
 * Copy a whole virtual register, guard rows included, from video memory to dst. Returns
 * false if the read fails.
 */
static bool download_vreg(const char *check, uint16_t *dst, const hacc_vreg_t *vr) {
    if (sh4der_pvrx_vram_download(dst, vr->tex, vr->bytes, SH4DER_PVRX_AREA_64,
                                  SH4DER_PVRX_END_POLL, DMA_TIMEOUT_US) != 0) {
        chip_fail(check);
        return false;
    }
    return true;
}

/* Build an untextured header. Blend and depth settings apply to the translucent list only. */
static void compile_col_hdr(pvr_poly_hdr_t *hdr,
                            pvr_list_t list,
                            pvr_blend_mode_t src,
                            pvr_blend_mode_t dst,
                            bool src_acc2,
                            bool dst_acc2,
                            pvr_depthcmp_mode_t depth_cmp) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, list);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_DISABLE;
    if (list == PVR_LIST_TR_POLY) {
        cxt.depth.comparison = depth_cmp;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = src;
        cxt.blend.dst = dst;
        cxt.blend.src_enable = src_acc2 ? PVR_BLEND_ENABLE : PVR_BLEND_DISABLE;
        cxt.blend.dst_enable = dst_acc2 ? PVR_BLEND_ENABLE : PVR_BLEND_DISABLE;
    }
    pvr_poly_compile(hdr, &cxt);
}

/*
 * Build an opaque, depth-tested header that reads a point-filtered RGB565 texture. replace
 * takes the texture colour alone; otherwise it is multiplied by the vertex colour.
 */
static void compile_txr_op_hdr(pvr_poly_hdr_t *hdr,
                               pvr_ptr_t tex,
                               uint32_t w,
                               uint32_t h,
                               pvr_cull_mode_t culling,
                               bool replace) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, TXR_FMT_565, (int)w, (int)h, tex,
                     PVR_FILTER_NONE);
    cxt.gen.culling = culling;
    cxt.txr.env = replace ? PVR_TXRENV_REPLACE : PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_compile(hdr, &cxt);
}

/*
 * Build a translucent layer header that reads a point-filtered RGB565 texture and always
 * passes the depth test. dst_acc2 sends the result to ACC2, clamp_en puts the texture
 * through the colour clamp, and replace takes the texture colour alone, with no multiply by
 * the vertex colour.
 */
static void compile_txr_layer_hdr(pvr_poly_hdr_t *hdr,
                                  pvr_ptr_t tex,
                                  uint32_t w,
                                  uint32_t h,
                                  pvr_blend_mode_t src,
                                  pvr_blend_mode_t dst,
                                  bool dst_acc2,
                                  bool clamp_en,
                                  bool replace) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, TXR_FMT_565, (int)w, (int)h, tex,
                     PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.color_clamp = clamp_en;
    cxt.txr.env = replace ? PVR_TXRENV_REPLACE : PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = src;
    cxt.blend.dst = dst;
    cxt.blend.src_enable = PVR_BLEND_DISABLE;
    cxt.blend.dst_enable = dst_acc2 ? PVR_BLEND_ENABLE : PVR_BLEND_DISABLE;
    pvr_poly_compile(hdr, &cxt);
}

/* Send one quad as a four-vertex strip, corners in the order given, in one colour. */
static void send_quad(const pvr_poly_hdr_t *hdr, const quad_corner_t corner[4], uint32_t argb) {
    uint32_t sq = sh4der_sqsend_begin();
    uint32_t i;

    sq = sh4der_sqsend_hdr(sq, hdr);
    for (i = 0u; i < 3u; i++) {
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, corner[i].x, corner[i].y, corner[i].z,
                               corner[i].u, corner[i].v, argb);
    }
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, corner[3].x, corner[3].y, corner[3].z,
                           corner[3].u, corner[3].v, argb);
    sh4der_sqsend_end(sq);
}

/* Draw one quad that covers the test tile at depth z, with the whole texture. */
static void tile_rect(const pvr_poly_hdr_t *hdr, float z, uint32_t argb) {
    hacc_sq_rect(hdr, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, z,
                 0.0f, 0.0f, 1.0f, 1.0f, argb, argb);
}

/* Build and upload the two depth ramps and the tile ramp. */
static void init_textures(void) {
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < RAMP_ROWS; y++) {
        for (x = 0u; x < CODE_COUNT; x++) {
            const uint32_t biased = (x > S3_BIAS_CODES) ? (x - S3_BIAS_CODES) : 0u;

            ram_ramp_map[y * CODE_COUNT + x] = code_to_565(x);
            ram_ramp_recv[y * CODE_COUNT + x] = code_to_565(biased);
        }
    }
    for (y = 0u; y < TILE_H; y++) {
        for (x = 0u; x < TILE_W; x++) {
            uint32_t v = 0u;

            if (x >= TILE_RAMP_ZERO_W) {
                v = ((x - TILE_RAMP_ZERO_W) * 255u) / TILE_RAMP_SPAN;
            }
            ram_tile_ramp[y * TILE_W + x] = code_to_565(v >> 2);
        }
    }
    pvr_txr_load(ram_ramp_map, vram_ramp_map, sizeof(ram_ramp_map));
    pvr_txr_load(ram_ramp_recv, vram_ramp_recv, sizeof(ram_ramp_recv));
    pvr_txr_load(ram_tile_ramp, vram_tile_ramp, sizeof(ram_tile_ramp));
}

/* Blue channel the chip reads from column x of the tile ramp. */
static uint32_t tile_ramp_blue(uint32_t x) {
    return expand5(blue5(ram_tile_ramp[x]));
}

/* S1: draw one face of a box at depth z with one depth code, wound either way. */
static void map_box_face(const pvr_poly_hdr_t *hdr,
                         uint32_t x0,
                         uint32_t x1,
                         float z,
                         uint32_t code,
                         bool reversed) {
    const float u = CODE_U(code);
    const float left = reversed ? (float)x1 : (float)x0;
    const float right = reversed ? (float)x0 : (float)x1;
    const quad_corner_t corner[4] = {
        { left,  (float)BOX_Y0, z, u, RAMP_V },
        { right, (float)BOX_Y0, z, u, RAMP_V },
        { left,  (float)BOX_Y1, z, u, RAMP_V },
        { right, (float)BOX_Y1, z, u, RAMP_V }
    };

    send_quad(hdr, corner, HACC_COL_WHITE);
}

/* S1: the scene of the map pass. Farthest code everywhere, a slope, and two boxes. */
static void map_draw_scene(const pvr_poly_hdr_t *h_plain, const pvr_poly_hdr_t *h_cull) {
    const quad_corner_t slope[4] = {
        { 0.0f,         0.0f,           Z_SLOPE_NEAR, 0.0f, RAMP_V },
        { (float)MAP_W, 0.0f,           Z_SLOPE_FAR,  1.0f, RAMP_V },
        { 0.0f,         (float)SLOPE_H, Z_SLOPE_NEAR, 0.0f, RAMP_V },
        { (float)MAP_W, (float)SLOPE_H, Z_SLOPE_FAR,  1.0f, RAMP_V }
    };

    hacc_sq_rect(h_plain, 0.0f, 0.0f, (float)MAP_W, (float)MAP_H, Z_BACKGROUND,
                 CODE_U(CODE_FAR), RAMP_V, CODE_U(CODE_FAR), RAMP_V,
                 HACC_COL_WHITE, HACC_COL_WHITE);
    send_quad(h_plain, slope, HACC_COL_WHITE);

    /* Left box: the near face is wound clockwise on screen, the far face the other way. */
    map_box_face(h_cull, BOX_L_X0, BOX_L_X1, Z_BOX_NEAR, CODE_BOX_NEAR, false);
    map_box_face(h_cull, BOX_L_X0, BOX_L_X1, Z_BOX_FAR, CODE_BOX_FAR, true);

    /* Right box: the windings are swapped. */
    map_box_face(h_cull, BOX_R_X0, BOX_R_X1, Z_BOX_NEAR, CODE_BOX_NEAR, true);
    map_box_face(h_cull, BOX_R_X0, BOX_R_X1, Z_BOX_FAR, CODE_BOX_FAR, false);
}

/* S1: compare the slope rows of the downloaded map with one code every four pixels. */
static void map_check_slope(slope_stats_t *st, bool replace) {
    uint32_t x;
    uint32_t y;

    *st = (slope_stats_t){ 0u, 0u, 0u, 0u, 0u, 0u };
    for (y = 0u; y < SLOPE_H; y++) {
        for (x = 0u; x < MAP_W; x++) {
            const uint16_t px = rtt_ram[y * MAP_W + x];
            const uint16_t want = drawn_code_565(x >> MAP_CODE_SHIFT, replace);
            const uint32_t d = abs_diff(green6(px), green6(want));

            if (d == 0u) {
                st->exact++;
            } else if (d == 1u) {
                st->off_by_one++;
            } else {
                st->worse++;
            }
            if (red5(px) != red5(want) || blue5(px) != blue5(want)) {
                st->red_blue_err++;
            }
            if (x > 0u && green6(px) < green6(rtt_ram[y * MAP_W + x - 1u])) {
                st->not_rising++;
            }
            if (px != rtt_ram[x]) {
                st->dither++;
            }
        }
    }
}

/* S1: the code the rows below the slope should hold if clockwise quads are culled. */
static uint32_t map_want_lower(uint32_t x, uint32_t y) {
    if (y < BOX_Y0 || y >= BOX_Y1) {
        return CODE_FAR;
    }
    if (x >= BOX_L_X0 && x < BOX_L_X1) {
        return CODE_BOX_FAR;
    }
    if (x >= BOX_R_X0 && x < BOX_R_X1) {
        return CODE_BOX_NEAR;
    }
    return CODE_FAR;
}

/* The green field a render target holds after a ramp texel of this depth code is drawn. */
static uint32_t drawn_green(uint32_t code, bool replace) {
    return green6(drawn_code_565(code, replace));
}

/* S1: count the pixels below the slope that do not hold the expected code. */
static uint32_t map_check_lower(bool replace) {
    uint32_t x;
    uint32_t y;
    uint32_t err = 0u;

    for (y = SLOPE_H; y < MAP_H; y++) {
        for (x = 0u; x < MAP_W; x++) {
            const uint32_t want = drawn_green(map_want_lower(x, y), replace);

            if (green6(rtt_ram[y * MAP_W + x]) != want) {
                err++;
            }
        }
    }
    return err;
}

/*
 * S1: draw a shadow map through the grey ramp into a 256 x 256 target and read it back.
 * The slope proves that the ramp gives one rising depth code every four pixels with no
 * dither: pass is exact=32768, not_rising=0 and dither=0. The boxes prove that culling one
 * winding keeps the other face, so the map can hold back faces: pass is cull_err=0.
 *
 * The case runs twice. With the ramp multiplied by a white vertex colour, every channel
 * comes out one step low, so codes 1 to 15 are stored one code low; the expected values
 * include that. With the texture taken alone (suffix _REPLACE) the expected values are the
 * codes themselves, and exact=32768 there means the map can use the ramp as written.
 */
static void map_case(const char *suffix, bool replace) {
    pvr_poly_hdr_t h_plain;
    pvr_poly_hdr_t h_cull;
    hacc_rtt_pass_t pass;
    slope_stats_t st;
    const uint32_t tw = tiles_for(MAP_W);
    const uint32_t th = hacc_impulse_tile_rows_pvr021(MAP_H);
    const uint32_t mid_y = (BOX_Y0 + BOX_Y1) / 2u;
    uint32_t cpu_us = 0u;
    uint32_t gpu_us = 0u;
    uint32_t cull_err;

    if (!chip_ok) {
        return;
    }
    compile_txr_op_hdr(&h_plain, vram_ramp_map, CODE_COUNT, RAMP_ROWS, PVR_CULLING_NONE,
                       replace);
    compile_txr_op_hdr(&h_cull, vram_ramp_map, CODE_COUNT, RAMP_ROWS, PVR_CULLING_CW,
                       replace);

    if (!hacc_rtt_begin(&g_cut, &pass, vr_map.tex, MAP_W, MAP_H, MAP_W, tw, th)) {
        cut_refused("S1 MAP");
        return;
    }
    pvr_list_begin(PVR_LIST_OP_POLY);
    map_draw_scene(&h_plain, &h_cull);
    pvr_list_finish();
    if (!rtt_end("S1 MAP", &pass, &cpu_us, &gpu_us) ||
        !download_vreg("S1 MAP", rtt_ram, &vr_map)) {
        return;
    }
    map_check_slope(&st, replace);
    cull_err = map_check_lower(replace);

    printf("S1 MAP%s(256x256): cpu_us=%lu gpu_us=%lu tiles=%lux%lu exact=%lu off1=%lu "
           "worse=%lu/%lu rb_err=%lu not_rising=%lu dither=%lu\n",
           suffix, (unsigned long)cpu_us, (unsigned long)gpu_us,
           (unsigned long)tw, (unsigned long)th,
           (unsigned long)st.exact, (unsigned long)st.off_by_one,
           (unsigned long)st.worse, (unsigned long)SLOPE_PX,
           (unsigned long)st.red_blue_err, (unsigned long)st.not_rising,
           (unsigned long)st.dither);
    printf("S1 CULL%s: cull_err=%lu/%lu left=%lu(want %lu) right=%lu(want %lu) "
           "bg=%lu(want %lu), wants hold if PVR_CULLING_CW removes quads wound clockwise\n",
           suffix, (unsigned long)cull_err, (unsigned long)(MAP_W * (MAP_H - SLOPE_H)),
           (unsigned long)green6(rtt_ram[mid_y * MAP_W + (BOX_L_X0 + BOX_L_X1) / 2u]),
           (unsigned long)drawn_green(CODE_BOX_FAR, replace),
           (unsigned long)green6(rtt_ram[mid_y * MAP_W + (BOX_R_X0 + BOX_R_X1) / 2u]),
           (unsigned long)drawn_green(CODE_BOX_NEAR, replace),
           (unsigned long)green6(rtt_ram[mid_y * MAP_W]),
           (unsigned long)drawn_green(CODE_FAR, replace));
}

static void run_s1_map(void) {
    map_case("", false);
    map_case("_REPLACE", true);
}

/* S2: draw the slanted receiver over the tile, with every 1/w multiplied by z_scale. */
static void slanted_receiver(const pvr_poly_hdr_t *hdr, float z_scale, uint32_t argb) {
    const quad_corner_t corner[4] = {
        { 0.0f,          0.0f,          S2_Z_TL * z_scale, 0.0f, 0.0f },
        { (float)TILE_W, 0.0f,          S2_Z_TR * z_scale, 0.0f, 0.0f },
        { 0.0f,          (float)TILE_H, S2_Z_BL * z_scale, 0.0f, 0.0f },
        { (float)TILE_W, (float)TILE_H, S2_Z_BR * z_scale, 0.0f, 0.0f }
    };

    send_quad(hdr, corner, argb);
}

/*
 * S2: render the prepass and the twelve layers. push is the depth step between layers.
 * Returns false if the chip did not finish.
 */
static bool layers_render(float push) {
    pvr_poly_hdr_t h_op;
    pvr_poly_hdr_t h_mov_r1;
    pvr_poly_hdr_t h_add_r0;
    pvr_poly_hdr_t h_add_r1_r0;
    uint32_t layer;

    compile_col_hdr(&h_op, PVR_LIST_OP_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO,
                    false, false, PVR_DEPTHCMP_GEQUAL);
    compile_col_hdr(&h_mov_r1, PVR_LIST_TR_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO,
                    false, true, PVR_DEPTHCMP_GEQUAL);
    compile_col_hdr(&h_add_r0, PVR_LIST_TR_POLY, PVR_BLEND_ONE, PVR_BLEND_ONE,
                    false, false, PVR_DEPTHCMP_GEQUAL);
    compile_col_hdr(&h_add_r1_r0, PVR_LIST_TR_POLY, PVR_BLEND_ONE, PVR_BLEND_ONE,
                    true, false, PVR_DEPTHCMP_GEQUAL);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    slanted_receiver(&h_op, 1.0f, HACC_COL_BLACK);
    hacc_sq_rect(&h_op, (float)S2_OCCLUDER_X, 0.0f, (float)TILE_W, (float)TILE_H,
                 S2_Z_OCCLUDER, 0.0f, 0.0f, 1.0f, 1.0f, S2_OCCL_ARGB, S2_OCCL_ARGB);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    slanted_receiver(&h_mov_r1, 1.0f + push, S2_ACC2_ARGB);
    for (layer = 2u; layer < S2_LAYERS; layer++) {
        slanted_receiver(&h_add_r0, 1.0f + push * (float)layer, S2_ADD_ARGB);
    }
    slanted_receiver(&h_add_r1_r0, 1.0f + push * (float)S2_LAYERS, HACC_COL_WHITE);
    pvr_list_finish();
    return scene_end("S2 LAYERS");
}

/* S2: run one variant and print how many pixels differ from the expected sum. */
static void layers_case(const char *tag, float push) {
    uint32_t x;
    uint32_t y;
    uint32_t err = 0u;
    uint32_t low = 0u;
    uint32_t high = 0u;

    if (!chip_ok || !layers_render(push) || !read_fb_rows("S2 LAYERS", TILE_H)) {
        return;
    }
    for (y = 0u; y < TILE_H; y++) {
        for (x = 0u; x < TILE_W; x++) {
            const uint32_t want = (x >= S2_OCCLUDER_X) ? S2_WANT_OCCL : S2_WANT;
            const uint32_t got = fb_blue(x, y);

            if (got < want) {
                low++;
            } else if (got > want) {
                high++;
            }
            if (got != want) {
                if (err < DIFF_PRINT_MAX) {
                    printf("  S2 %s diff (%lu,%lu) got=%02lx want=%02lx\n", tag,
                           (unsigned long)x, (unsigned long)y,
                           (unsigned long)got, (unsigned long)want);
                }
                err++;
            }
        }
    }
    printf("S2 LAYERS(%s): err=%lu/%lu low=%lu high=%lu centre=%02lx(want d0) "
           "occluded=%02lx(want 40)\n",
           tag, (unsigned long)err, (unsigned long)TILE_PX,
           (unsigned long)low, (unsigned long)high,
           (unsigned long)fb_blue(TILE_W / 4u, TILE_H / 2u),
           (unsigned long)fb_blue(TILE_W - 2u, TILE_H / 2u));
}

/*
 * S2: twelve translucent redraws of a slanted receiver over its own opaque prepass, each
 * with the depth test "nearer or equal". Layer 1 loads ACC2, ten layers add to R0, and the
 * last adds ACC2. Every visible receiver pixel must end at d0 and every pixel behind the
 * occluder must stay 40: err=0 means no holes, no doubled pixels, the layers ran in the
 * order sent, and ACC2 kept its value. "same_z" redraws at exactly the prepass depth.
 * "pushed" draws each layer slightly nearer than the one before, the fallback if same_z
 * fails.
 */
static void run_s2_layers(void) {
    layers_case("same_z", 0.0f);
    layers_case("pushed", S2_PUSH_STEP);
}

/* S3: depth code the receiver carries at mask column x, after the bias. */
static uint32_t recv_code(uint32_t x) {
    return (x > S3_BIAS_CODES) ? (x - S3_BIAS_CODES) : 0u;
}

/* S3: depth code the map holds at (x, y). */
static uint32_t map3_code(uint32_t x, uint32_t y) {
    const bool in_x = x >= S3_CASTER_LO && x < S3_CASTER_HI;
    const bool in_y = y >= S3_CASTER_LO && y < S3_CASTER_HI;

    return (in_x && in_y) ? S3_CASTER_CODE : CODE_FAR;
}

/*
 * S3: the compare chain on one 8-bit channel, from the receiver and map values as they
 * reach the blend unit. 255 is lit and 0 is shadowed. Each invert and each doubling is a
 * white polygon weighted by the channel, so each loses a step to the white multiply.
 */
static uint32_t mask_ref_u8(uint32_t recv8, uint32_t map8) {
    uint32_t acc2 = blend_inv(recv8);
    uint32_t r0;
    uint32_t i;

    acc2 = hacc_clamp255(acc2 + map8);
    acc2 = blend_inv(acc2);
    r0 = acc2;
    for (i = 0u; i < S3_DOUBLINGS; i++) {
        r0 = blend_double(r0);
    }
    return blend_inv(r0);
}

/* S3: the RGB565 pixel the mask should hold at (x, y). */
static uint16_t mask_want_565(uint32_t x, uint32_t y, bool replace) {
    const uint32_t rc = recv_code(x);
    const uint16_t map_px = drawn_code_565(map3_code(x, y), replace);
    const uint32_t recv_rb = txr_channel(expand5(rc >> 1), replace);
    const uint32_t recv_g = txr_channel(expand6(rc), replace);
    const uint32_t map_rb = txr_channel(expand5(red5(map_px)), replace);
    const uint32_t map_g = txr_channel(expand6(green6(map_px)), replace);
    const uint32_t rb = mask_ref_u8(recv_rb, map_rb) >> 3;
    const uint32_t g = mask_ref_u8(recv_g, map_g) >> 2;

    return (uint16_t)((rb << RED_SHIFT) | (g << GREEN_SHIFT) | rb);
}

/* True when the green channel and the red channel of a mask pixel disagree on shadow. */
static bool mask_fringed(uint16_t px) {
    return (green6(px) >= LIT_MIN_6) != (red5(px) >= LIT_MIN_5);
}

/*
 * S3: draw the 64 x 64 map: farthest code everywhere and one flat caster square. Returns
 * false if the chip did not finish.
 */
static bool compare_render_map(uint32_t *gpu_us, bool replace) {
    pvr_poly_hdr_t h_ramp;
    hacc_rtt_pass_t pass;

    compile_txr_op_hdr(&h_ramp, vram_ramp_map, CODE_COUNT, RAMP_ROWS, PVR_CULLING_NONE,
                       replace);
    if (!hacc_rtt_begin(&g_cut, &pass, vr_map3.tex, S3_W, S3_H, S3_W,
                        tiles_for(S3_W), hacc_impulse_tile_rows_pvr021(S3_H))) {
        cut_refused("S3 COMPARE");
        return false;
    }
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&h_ramp, 0.0f, 0.0f, (float)S3_W, (float)S3_H, Z_BACKGROUND,
                 CODE_U(CODE_FAR), RAMP_V, CODE_U(CODE_FAR), RAMP_V,
                 HACC_COL_WHITE, HACC_COL_WHITE);
    hacc_sq_rect(&h_ramp, (float)S3_CASTER_LO, (float)S3_CASTER_LO,
                 (float)S3_CASTER_HI, (float)S3_CASTER_HI, Z_SLOPE_NEAR,
                 CODE_U(S3_CASTER_CODE), RAMP_V, CODE_U(S3_CASTER_CODE), RAMP_V,
                 HACC_COL_WHITE, HACC_COL_WHITE);
    pvr_list_finish();
    return rtt_end("S3 COMPARE", &pass, NULL, gpu_us);
}

/*
 * S3: draw the twelve layers of the compare chain into the mask register. Returns false if
 * the chip did not finish.
 */
static bool compare_render_mask(uint32_t *gpu_us, bool replace) {
    pvr_poly_hdr_t h_black;
    pvr_poly_hdr_t h_recv;
    pvr_poly_hdr_t h_map_add;
    hacc_rtt_pass_t pass;
    const float w = (float)S3_W;
    const float h = (float)S3_H;
    float z = 2.0f;
    uint32_t i;

    compile_col_hdr(&h_black, PVR_LIST_OP_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO,
                    false, false, PVR_DEPTHCMP_GEQUAL);
    compile_txr_layer_hdr(&h_recv, vram_ramp_recv, CODE_COUNT, RAMP_ROWS,
                          PVR_BLEND_ONE, PVR_BLEND_ZERO, true, false, replace);
    compile_txr_layer_hdr(&h_map_add, vr_map3.tex, S3_W, S3_H,
                          PVR_BLEND_ONE, PVR_BLEND_ONE, true, false, replace);

    if (!hacc_rtt_begin(&g_cut, &pass, vr_mask.tex, S3_W, S3_H, S3_W,
                        tiles_for(S3_W), hacc_impulse_tile_rows_pvr021(S3_H))) {
        cut_refused("S3 COMPARE");
        return false;
    }
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&h_black, 0.0f, 0.0f, w, h, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f,
                 HACC_COL_BLACK, HACC_COL_BLACK);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    /* Layer 1: ACC2 = receiver depth minus the bias, read from the shifted ramp. */
    hacc_sq_rect(&h_recv, 0.0f, 0.0f, w, h, z, 0.0f, RAMP_V, 1.0f, RAMP_V,
                 HACC_COL_WHITE, HACC_COL_WHITE);
    /* Layers 2 to 4: ACC2 = max(receiver depth - bias - map depth, 0). */
    z += HACC_ALU_LAYER_Z_STEP;
    hacc_math_inv_r1(&g_alu, w, h, z);
    z += HACC_ALU_LAYER_Z_STEP;
    hacc_sq_rect(&h_map_add, 0.0f, 0.0f, w, h, z, 0.0f, 0.0f, 1.0f, 1.0f,
                 HACC_COL_WHITE, HACC_COL_WHITE);
    z += HACC_ALU_LAYER_Z_STEP;
    hacc_math_inv_r1(&g_alu, w, h, z);
    /* Layer 5: R0 = that difference. Layers 6 to 11 double it. Layer 12 inverts it. */
    z += HACC_ALU_LAYER_Z_STEP;
    hacc_math_add_r1_to_r0(&g_alu, w, h, z);
    for (i = 0u; i < S3_DOUBLINGS; i++) {
        z += HACC_ALU_LAYER_Z_STEP;
        hacc_math_shl1_r0(&g_alu, w, h, z);
    }
    z += HACC_ALU_LAYER_Z_STEP;
    hacc_math_inv_r0(&g_alu, w, h, z);
    pvr_list_finish();
    return rtt_end("S3 COMPARE", &pass, NULL, gpu_us);
}

/* S3: count the pixels of the downloaded 64 x 64 map that do not hold the model's code. */
static uint32_t compare_check_map(bool replace) {
    uint32_t x;
    uint32_t y;
    uint32_t err = 0u;

    for (y = 0u; y < S3_H; y++) {
        for (x = 0u; x < S3_W; x++) {
            if (rtt_ram[y * S3_W + x] != drawn_code_565(map3_code(x, y), replace)) {
                err++;
            }
        }
    }
    return err;
}

/* S3: compare one mask pixel with the model and add what differs to st. */
static void compare_check_pixel(mask_stats_t *st, uint32_t x, uint32_t y, bool replace) {
    const uint16_t got = mask_ram[y * S3_W + x];
    const uint16_t want = mask_want_565(x, y, replace);
    const bool near_edge = abs_diff(recv_code(x), map3_code(x, y)) <= 1u;

    if (mask_fringed(got)) {
        st->fringe_got++;
    }
    if (mask_fringed(want)) {
        st->fringe_want++;
    }
    if (got == want) {
        return;
    }
    if (green6(got) != green6(want)) {
        st->green_err++;
    }
    if (red5(got) != red5(want) || blue5(got) != blue5(want)) {
        st->red_blue_err++;
    }
    if (!near_edge) {
        st->wrong_far++;
    }
    if (st->green_err + st->red_blue_err <= DIFF_PRINT_MAX) {
        printf("  S3 diff%s (%lu,%lu) got=%04x want=%04x\n", replace ? " replace" : "",
               (unsigned long)x, (unsigned long)y, got, want);
    }
}

/*
 * S3: draw the scene colour and multiply the mask over it, stretched to twice its size.
 * Returns false if the chip did not finish.
 */
static bool apply_render(void) {
    pvr_poly_hdr_t h_scene;
    pvr_poly_hdr_t h_mul;

    compile_col_hdr(&h_scene, PVR_LIST_OP_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO,
                    false, false, PVR_DEPTHCMP_GEQUAL);
    hacc_vreg_compile_hdr(&h_mul, &vr_mask, PVR_LIST_TR_POLY,
                          PVR_BLEND_ZERO, PVR_BLEND_DESTCOLOR, false, false);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&h_scene, 0.0f, 0.0f, (float)S3_SCENE_W, (float)S3_SCENE_H, 1.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, S3_SCENE_ARGB, S3_SCENE_ARGB);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    hacc_sq_rect(&h_mul, 0.0f, 0.0f, (float)S3_SCENE_W, (float)S3_SCENE_H, 2.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
    pvr_list_finish();
    return scene_end("S3 APPLY");
}

/* S3: one channel of the scene times one channel of the mask, as the blender does it. */
static uint32_t apply_ref_u8(uint32_t scene8, uint32_t mask8) {
    return (scene8 * hacc_kbyte(mask8)) >> 8;
}

/*
 * S3: the ARGB8888 pixel the applied scene should hold at (x, y), from the read mask. The
 * mask texture is multiplied by a white vertex colour before it weights the scene.
 */
static uint32_t apply_want(uint32_t x, uint32_t y) {
    const uint16_t m = mask_ram[(y >> 1) * S3_W + (x >> 1)];
    const uint32_t mask_r = white_mul(expand5(red5(m)));
    const uint32_t mask_g = white_mul(expand6(green6(m)));
    const uint32_t mask_b = white_mul(expand5(blue5(m)));
    const uint32_t r = apply_ref_u8((S3_SCENE_ARGB >> 16) & CHANNEL_MASK, mask_r);
    const uint32_t g = apply_ref_u8((S3_SCENE_ARGB >> 8) & CHANNEL_MASK, mask_g);
    const uint32_t b = apply_ref_u8(S3_SCENE_ARGB & CHANNEL_MASK, mask_b);

    return (r << 16) | (g << 8) | b;
}

/* Largest difference between the three colour channels of two ARGB8888 pixels. */
static uint32_t rgb_max_diff(uint32_t a, uint32_t b) {
    uint32_t shift;
    uint32_t worst = 0u;

    for (shift = 0u; shift <= 16u; shift += 8u) {
        const uint32_t d = abs_diff((a >> shift) & CHANNEL_MASK, (b >> shift) & CHANNEL_MASK);

        if (d > worst) {
            worst = d;
        }
    }
    return worst;
}

/* S3: multiply the mask over the scene and compare every pixel with the model. */
static void compare_apply(void) {
    uint32_t x;
    uint32_t y;
    uint32_t err = 0u;
    uint32_t max_d = 0u;

    if (!chip_ok || !apply_render() || !read_fb_rows("S3 APPLY", S3_SCENE_H)) {
        return;
    }
    for (y = 0u; y < S3_SCENE_H; y++) {
        for (x = 0u; x < S3_SCENE_W; x++) {
            const uint32_t d = rgb_max_diff(fb_rows[y * FB_W + x], apply_want(x, y));

            if (d != 0u) {
                err++;
            }
            if (d > max_d) {
                max_d = d;
            }
        }
    }
    printf("S3 APPLY(128x128): err=%lu/%lu max_d=%lu lit=%06lx shadow=%06lx\n",
           (unsigned long)err, (unsigned long)S3_SCENE_PX, (unsigned long)max_d,
           (unsigned long)(fb_rows[S3_LIT_Y * FB_W + S3_LIT_X] & 0x00ffffffu),
           (unsigned long)(fb_rows[S3_SHADOW_Y * FB_W + S3_SHADOW_X] & 0x00ffffffu));
}

/*
 * S3: one flat caster in a 64 x 64 map, a receiver whose depth in the light rises by one
 * code per mask column, and the compare chain in a 64 x 64 mask: the ramp read into ACC2,
 * a saturating subtract of the map, six doublings and an invert. Every mask pixel is
 * compared with an integer model of the same steps. Pass is wrong_far=0: any wrong pixel
 * lies within one code of the shadow edge. fringe counts pixels whose green and red
 * channels disagree, which is the tint that the 5-bit red and blue codes cause; the model
 * expects one column of them. The model applies the white multiply at every invert and
 * doubling, which leaves the first shadowed green column at a quarter brightness instead
 * of black. The case runs with the ramps and the map multiplied by a white vertex colour,
 * and again with the textures taken alone (suffix _REPLACE).
 */
static void compare_case(const char *suffix, bool replace) {
    mask_stats_t st = { 0u, 0u, 0u, 0u, 0u };
    uint32_t map_gpu_us = 0u;
    uint32_t mask_gpu_us = 0u;
    uint32_t map_err;
    uint32_t x;
    uint32_t y;

    if (!chip_ok || !compare_render_map(&map_gpu_us, replace) ||
        !compare_render_mask(&mask_gpu_us, replace)) {
        return;
    }
    if (!download_vreg("S3 COMPARE", rtt_ram, &vr_map3) ||
        !download_vreg("S3 COMPARE", mask_ram, &vr_mask)) {
        return;
    }
    map_err = compare_check_map(replace);
    for (y = 0u; y < S3_H; y++) {
        for (x = 0u; x < S3_W; x++) {
            compare_check_pixel(&st, x, y, replace);
        }
    }
    printf("S3 COMPARE%s(64x64 mask, bias=%lu): map_gpu_us=%lu mask_gpu_us=%lu map_err=%lu "
           "g_err=%lu rb_err=%lu/%lu wrong_far=%lu fringe=%lu(model %lu)\n",
           suffix, (unsigned long)S3_BIAS_CODES, (unsigned long)map_gpu_us,
           (unsigned long)mask_gpu_us, (unsigned long)map_err,
           (unsigned long)st.green_err, (unsigned long)st.red_blue_err,
           (unsigned long)S3_PX, (unsigned long)st.wrong_far,
           (unsigned long)st.fringe_got, (unsigned long)st.fringe_want);
}

/*
 * S3: the compare, then the mask multiplied over a 128 x 128 scene and checked against the
 * mask that was read back (pass is err=0), then the compare again in replace mode.
 */
static void run_s3_compare(void) {
    compare_case("", false);
    compare_apply();
    compare_case("_REPLACE", true);
}

/*
 * S4: render a black w x h target with a number of full-size add layers over it,
 * COST_RUNS times, and return the mean render time in microseconds. Returns 0 and renders
 * nothing more once the chip has failed.
 */
static uint32_t cost_pass_us(uint32_t w, uint32_t h, uint32_t layers) {
    pvr_poly_hdr_t h_black;
    hacc_rtt_pass_t pass;
    uint32_t total_us = 0u;
    uint32_t run;
    uint32_t i;

    compile_col_hdr(&h_black, PVR_LIST_OP_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO,
                    false, false, PVR_DEPTHCMP_GEQUAL);
    for (run = 0u; run < COST_RUNS; run++) {
        uint32_t gpu_us = 0u;

        if (!chip_ok) {
            return 0u;
        }
        if (!hacc_rtt_begin(&g_cut, &pass, vram_cost, w, h, COST_STRIDE,
                            tiles_for(w), hacc_impulse_tile_rows_pvr021(h))) {
            cut_refused("S4 COST");
            return 0u;
        }
        pvr_list_begin(PVR_LIST_OP_POLY);
        hacc_sq_rect(&h_black, 0.0f, 0.0f, (float)w, (float)h, 1.0f,
                     0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_BLACK, HACC_COL_BLACK);
        pvr_list_finish();
        pvr_list_begin(PVR_LIST_TR_POLY);
        for (i = 0u; i < layers; i++) {
            hacc_math_add_col_r0(&g_alu, (float)w, (float)h, 2.0f + (float)i, COST_ADD_ARGB);
        }
        pvr_list_finish();
        if (!rtt_end("S4 COST", &pass, NULL, &gpu_us)) {
            return 0u;
        }
        total_us += gpu_us;
    }
    return total_us / COST_RUNS;
}

/* S4: time 4 and 12 layers at one size and print the cost of one layer. */
static void cost_size(uint32_t w, uint32_t h) {
    const uint32_t lo_us = cost_pass_us(w, h, COST_LAYERS_LO);
    const uint32_t hi_us = cost_pass_us(w, h, COST_LAYERS_HI);
    const uint32_t span_us = (hi_us > lo_us) ? (hi_us - lo_us) : 0u;

    if (!chip_ok) {
        return;
    }
    printf("S4 COST(%lux%lu): %lu layers=%lu us, %lu layers=%lu us, one layer=%lu us\n",
           (unsigned long)w, (unsigned long)h,
           (unsigned long)COST_LAYERS_LO, (unsigned long)lo_us,
           (unsigned long)COST_LAYERS_HI, (unsigned long)hi_us,
           (unsigned long)(span_us / (COST_LAYERS_HI - COST_LAYERS_LO)));
}

/* S4: count the tile pixels whose blue channel differs from want(x), and print the line. */
static void tile_compare(const char *label, uint32_t (*want_fn)(uint32_t x)) {
    uint32_t x;
    uint32_t y;
    uint32_t err = 0u;
    uint32_t max_d = 0u;

    if (!read_fb_rows(label, TILE_H)) {
        return;
    }
    for (y = 0u; y < TILE_H; y++) {
        for (x = 0u; x < TILE_W; x++) {
            const uint32_t d = abs_diff(fb_blue(x, y), want_fn(x));

            if (d != 0u) {
                err++;
            }
            if (d > max_d) {
                max_d = d;
            }
        }
    }
    printf("%s: err=%lu/%lu max_d=%lu x0=%02lx x12=%02lx x31=%02lx\n",
           label, (unsigned long)err, (unsigned long)TILE_PX, (unsigned long)max_d,
           (unsigned long)fb_blue(0u, TILE_H / 2u),
           (unsigned long)fb_blue(12u, TILE_H / 2u),
           (unsigned long)fb_blue(TILE_W - 1u, TILE_H / 2u));
}

/* S4: the ramp times a white vertex colour, then doubled in ACC2. */
static uint32_t shl1_want(uint32_t x) {
    return blend_double(white_mul(tile_ramp_blue(x)));
}

/*
 * S4: the ramp drawn into the RGB565 register R2, read back as a texture and put through
 * the inverted clamp. The texture meets the white multiply on both draws unless replace.
 */
static uint32_t step_want_env(uint32_t x, bool replace) {
    const uint32_t stored5 = txr_channel(tile_ramp_blue(x), replace) >> 3;
    const uint32_t read8 = txr_channel(expand5(stored5), replace);

    return hacc_clamp_step_ref_u8((uint8_t)read8, STEP_LO, STEP_HI);
}

static uint32_t step_want(uint32_t x) {
    return step_want_env(x, false);
}

static uint32_t step_want_replace(uint32_t x) {
    return step_want_env(x, true);
}

/*
 * S4: doubling in ACC2. The tile ramp is loaded into ACC2, doubled there in one layer and
 * added to R0. Pass is err=0: the doubling works on ACC2, so the compare chain does not
 * have to move the difference into R0 first.
 */
static void run_s4_shl1_r1(void) {
    pvr_poly_hdr_t h_black;
    pvr_poly_hdr_t h_ramp_r1;
    pvr_poly_hdr_t h_shl1_r1;

    if (!chip_ok) {
        return;
    }
    compile_col_hdr(&h_black, PVR_LIST_OP_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO,
                    false, false, PVR_DEPTHCMP_GEQUAL);
    compile_txr_layer_hdr(&h_ramp_r1, vram_tile_ramp, TILE_W, TILE_H,
                          PVR_BLEND_ONE, PVR_BLEND_ZERO, true, false, false);
    compile_col_hdr(&h_shl1_r1, PVR_LIST_TR_POLY, PVR_BLEND_DESTCOLOR, PVR_BLEND_ONE,
                    false, true, PVR_DEPTHCMP_ALWAYS);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    tile_rect(&h_black, 1.0f, HACC_COL_BLACK);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    tile_rect(&h_ramp_r1, 2.0f, HACC_COL_WHITE);
    tile_rect(&h_shl1_r1, 3.0f, HACC_COL_WHITE);
    hacc_math_add_r1_to_r0(&g_alu, (float)TILE_W, (float)TILE_H, 4.0f);
    pvr_list_finish();
    if (scene_end("S4 SHL1_R1")) {
        tile_compare("S4 SHL1_R1", shl1_want);
    }
}

/*
 * S4: render the tile ramp into register R2, as the difference would be in the design.
 * Returns false if the chip did not finish.
 */
static bool step_fill_r2(bool replace) {
    pvr_poly_hdr_t h_ramp;
    hacc_rtt_pass_t pass;

    compile_txr_op_hdr(&h_ramp, vram_tile_ramp, TILE_W, TILE_H, PVR_CULLING_NONE, replace);
    if (!hacc_rtt_begin(&g_cut, &pass, vr_r2.tex, TILE_W, TILE_H, TILE_W,
                        tiles_for(TILE_W), hacc_impulse_tile_rows_pvr021(TILE_H))) {
        cut_refused("S4 CLAMP_STEP");
        return false;
    }
    pvr_list_begin(PVR_LIST_OP_POLY);
    tile_rect(&h_ramp, 1.0f, HACC_COL_WHITE);
    pvr_list_finish();
    return rtt_end("S4 CLAMP_STEP", &pass, NULL, NULL);
}

/*
 * S4: the inverted colour clamp on a translucent polygon. R2 holds a ramp that is 0 in its
 * first columns. It is drawn once as a translucent layer through the clamp with low 255
 * and high 2. Pass is err=0: zero becomes 255 and everything above 2 becomes 2, so one
 * layer can replace the six doublings and the invert. The clamp registers stay set until
 * the render has finished, because the chip reads them when it renders. With the white
 * multiply, the column that holds one 5-bit step is stored as 0 and comes out 255; in
 * replace mode it keeps its step and comes out 2.
 */
static void clamp_step_case(const char *label, bool replace, uint32_t (*want_fn)(uint32_t x)) {
    pvr_poly_hdr_t h_black;
    pvr_poly_hdr_t h_step;
    const uint32_t old_min = PVR_GET(PVR_COLOR_CLAMP_MIN);
    const uint32_t old_max = PVR_GET(PVR_COLOR_CLAMP_MAX);
    bool rendered;

    if (!chip_ok || !step_fill_r2(replace)) {
        return;
    }
    compile_col_hdr(&h_black, PVR_LIST_OP_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO,
                    false, false, PVR_DEPTHCMP_GEQUAL);
    compile_txr_layer_hdr(&h_step, vr_r2.tex, TILE_W, TILE_H,
                          PVR_BLEND_ONE, PVR_BLEND_ZERO, false, true, replace);

    hacc_clamp_step_set(STEP_LO_RGB, STEP_HI_RGB);
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    tile_rect(&h_black, 1.0f, HACC_COL_BLACK);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    tile_rect(&h_step, 2.0f, HACC_COL_WHITE);
    pvr_list_finish();
    rendered = scene_end(label);
    hacc_clamp_step_set(old_min, old_max);
    if (rendered) {
        tile_compare(label, want_fn);
    }
}

/*
 * S4: measured costs to replace the estimates. One full-size add layer at 96 x 72,
 * 192 x 144 and 320 x 240, taken from the difference between 4 and 12 layers so the fixed
 * cost of the pass drops out. Then the two shortcuts for the compare chain.
 */
static void run_s4_cost(void) {
    cost_size(96u, 72u);
    cost_size(192u, 144u);
    cost_size(320u, COST_MAX_H);
    run_s4_shl1_r1();
    clamp_step_case("S4 CLAMP_STEP", false, step_want);
    clamp_step_case("S4 CLAMP_STEP_REPLACE", true, step_want_replace);
}

#ifdef HACC_NETSHOT_PREFIX
/*
 * Draw the S1 map, the S3 map and the S3 mask side by side, and the mask over a scene.
 * Returns false if the chip did not finish.
 */
static bool summary_frame(void) {
    pvr_poly_hdr_t h_map;
    pvr_poly_hdr_t h_map3;
    pvr_poly_hdr_t h_mask;
    pvr_poly_hdr_t h_scene;
    pvr_poly_hdr_t h_mul;

    hacc_vreg_compile_hdr(&h_map, &vr_map, PVR_LIST_OP_POLY,
                          PVR_BLEND_ONE, PVR_BLEND_ZERO, false, false);
    hacc_vreg_compile_hdr(&h_map3, &vr_map3, PVR_LIST_OP_POLY,
                          PVR_BLEND_ONE, PVR_BLEND_ZERO, false, false);
    hacc_vreg_compile_hdr(&h_mask, &vr_mask, PVR_LIST_OP_POLY,
                          PVR_BLEND_ONE, PVR_BLEND_ZERO, false, false);
    compile_col_hdr(&h_scene, PVR_LIST_OP_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO,
                    false, false, PVR_DEPTHCMP_GEQUAL);
    hacc_vreg_compile_hdr(&h_mul, &vr_mask, PVR_LIST_TR_POLY,
                          PVR_BLEND_ZERO, PVR_BLEND_DESTCOLOR, false, false);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&h_map, 16.0f, 16.0f, 272.0f, 272.0f, 1.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
    hacc_sq_rect(&h_mask, 304.0f, 16.0f, 560.0f, 272.0f, 1.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
    hacc_sq_rect(&h_map3, 16.0f, 304.0f, 144.0f, 432.0f, 1.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
    hacc_sq_rect(&h_scene, 304.0f, 304.0f, 432.0f, 432.0f, 1.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, S3_SCENE_ARGB, S3_SCENE_ARGB);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    hacc_sq_rect(&h_mul, 304.0f, 304.0f, 432.0f, 432.0f, 2.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
    pvr_list_finish();
    return scene_end("summary");
}

/* Put the summary picture on screen and save it as a screenshot file. */
static void save_summary_shot(void) {
    uint32_t i;

    for (i = 0u; i < SHOT_FRAMES; i++) {
        if (!chip_ok || !summary_frame()) {
            return;
        }
    }
    sh4der_netshot("summary");
}
#endif

/* Allocate every texture and register. Returns false when video memory is full. */
static bool alloc_vram(void) {
    const uint32_t ramp_bytes = CODE_COUNT * RAMP_ROWS * BYTES_PER_PX_565;
    const uint32_t cost_rows = COST_MAX_H + HACC_PVR021_GUARD_ROWS;

    vram_ramp_map = pvr_mem_malloc(ramp_bytes);
    vram_ramp_recv = pvr_mem_malloc(ramp_bytes);
    vram_tile_ramp = pvr_mem_malloc(TILE_PX * BYTES_PER_PX_565);
    vram_cost = pvr_mem_malloc(COST_STRIDE * cost_rows * BYTES_PER_PX_565);
    if (!vram_ramp_map || !vram_ramp_recv || !vram_tile_ramp || !vram_cost) {
        return false;
    }
    return hacc_vreg_alloc(&vr_map, MAP_W, MAP_H) &&
           hacc_vreg_alloc(&vr_map3, S3_W, S3_H) &&
           hacc_vreg_alloc(&vr_mask, S3_W, S3_H) &&
           hacc_vreg_alloc(&vr_r2, TILE_W, TILE_H);
}

static void free_ptr(pvr_ptr_t ptr) {
    if (ptr) {
        pvr_mem_free(ptr);
    }
}

static void free_vram(void) {
    hacc_vreg_free(&vr_r2);
    hacc_vreg_free(&vr_mask);
    hacc_vreg_free(&vr_map3);
    hacc_vreg_free(&vr_map);
    free_ptr(vram_cost);
    free_ptr(vram_tile_ramp);
    free_ptr(vram_ramp_recv);
    free_ptr(vram_ramp_map);
}

/* Run every check. The screen renders in 32-bit colour so read-backs are exact. */
static void run_checks(void) {
    const uint32_t saved_cfg2 = PVR_GET(PVR_FB_CFG_2);

    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);
    init_textures();
    hacc_alu_init(&g_alu);
    if (init_tilecut()) {
        run_s1_map();
        run_s2_layers();
        run_s3_compare();
        run_s4_cost();
#ifdef HACC_NETSHOT_PREFIX
        save_summary_shot();
#endif
    } else if (chip_ok) {
        printf("probe06_shadow_map: tile cut not found, checks skipped\n");
    }
    PVR_SET(PVR_FB_CFG_2, saved_cfg2);
}

/* Print the chip's error counts for the whole run. */
static void print_ta_errors(void) {
    sh4der_pvrx_ta_t ta_now;
    uint32_t i;

    sh4der_pvrx_ta_errors(&ta_now);
    printf("probe06_shadow_map: ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", sh4der_pvrx_ta_opb_switches());
}

int main(void) {
    pvr_init_params_t params = {
        { PVR_BINSIZE_16, PVR_BINSIZE_16, PVR_BINSIZE_16, PVR_BINSIZE_16, PVR_BINSIZE_0 },
        VBUF_BYTES, 0, 0, 0, OPB_OVERFLOW, 0
    };

    sh4der_reset_install();
    vid_set_mode(DM_640x480, PM_RGB0888);
    if (pvr_init(&params) != 0) {
        printf("probe06_shadow_map: pvr_init FAILED\n");
        vid_set_mode(DM_640x480, PM_RGB565);
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(0.0f, 0.0f, 0.0f);
#ifdef HACC_NETSHOT_PREFIX
    sh4der_netshot_files(HACC_NETSHOT_PREFIX);
#endif

    if (alloc_vram()) {
        run_checks();
    } else {
        printf("probe06_shadow_map: VRAM alloc FAILED\n");
    }

    sh4der_pvrx_wait_idle();
    print_ta_errors();
    free_vram();
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    vid_set_mode(DM_640x480, PM_RGB565);
    printf("probe06_shadow_map: clean exit\n");
    return 0;
}
