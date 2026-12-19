/*
 * Probe 12 (Parallax planes): hardware checks for the parallax stage of the surface materials
 * (include/hacc/effects/material/pbr_material.h). The stage cuts the relief into stacked
 * planes: a cut-out in the punch-through list writes depth where a plane is solid, then every
 * material layer is drawn again on every plane with the depth test "equal". Each check below
 * covers one thing the stage relies on that had not been run on the chip. Each prints one
 * result line, and announces itself with "<tag>: sending" before it is sent.
 *
 * 1 TXR             the baker's 4-bit height texture, loaded as the material loads it: does
 *                   the chip find every texel where the baker put it?
 * 2 E4              probe 04's check E4 again: blending by the alpha already in the picture
 *                   (DESTALPHA / INVDESTALPHA), against the measured alpha rounding rule.
 * 3 PT_PAL4         a 4-bit palette texture in the punch-through list, through the banks that
 *                   keep level b and up; and which side of the reference an equal alpha falls.
 * 4 PT_DEPTH_EQUAL  a cut-out writes depth; a translucent layer with the test "equal" and the
 *                   same corners lands only on its kept texels, flat and on a sloped plane.
 * 5 PT_CLIP         the same with the user clip set in the punch-through and translucent lists.
 * 6 TR_STACK        a whole stack as the parallax stage sends it: 7 cut-outs and 41, then 48,
 *                   translucent polygons over the same tiles; and the chip's render time.
 * 7 STACK16         the same at 16 planes with 2 shadows: 15 cut-outs and 35, then 67,
 *                   translucent polygons a tile.
 *
 * File: probes/12_pom_planes/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <kos.h>
#include <sh4zam/shz_mem.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_sqsend.h"
#include "hacc/hacc.h"
#include "hacc/math/chip_model.h"
#include "pbr_baked.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#ifdef HACC_NETSHOT_PREFIX
#include "sh4der_netload.h"
#endif

#define PROBE_NAME       "probe12_pom_planes"

/* The 640 x 480 screen. */
#define FB_W             640u
#define FB_H             480u

/* A read-back copies at most the top 128 rows of the screen, at 4 bytes per pixel. */
#define READ_ROWS_MAX    128u
#define BYTES_PER_PX_32  4u
#define DMA_TIMEOUT_US   2000000u

/* PVR_RENDER_ADDR keeps the framebuffer offset in its low 23 bits. */
#define FB_OFFSET_MASK   0x007fffffu

/* Base of video memory in the 32-bit access area. */
#define VRAM_32_BASE     0x05000000u

/* PVR_FB_CFG_2 pixel format for a 32-bit render output. */
#define CFG2_ARGB8888    0x00000006u

#define VBUF_BYTES       (512u * 1024u)
#define OPB_OVERFLOW     3

/* Check 1: the baker's 128 x 128 height texture, drawn 1:1. */
#define HEIGHT_SIDE      PBR_STONE_128_HEIGHT_W
#define HEIGHT_PX        (HEIGHT_SIDE * HEIGHT_SIDE)

/* Checks 3 to 6: a 64 x 64 texture of 4-bit levels, twiddled, which is 2,048 bytes. */
#define TEX_SIDE         64u
#define TEX_MASK         (TEX_SIDE - 1u)
#define TEX_PX           (TEX_SIDE * TEX_SIDE)
#define TEX_BYTES        (TEX_PX / 2u)
#define TEXEL_UV         (1.0f / 64.0f)

/* Check 2: probe 04's 32 x 32 ARGB4444 texture, alpha rising every two columns. */
#define E4_SIDE          32u
#define E4_PX            (E4_SIDE * E4_SIDE)
#define E4_DEST_GREY     0x88u
#define E4_SRC_ARGB      0xffff0000u
#define E4_TOLERANCE     2u

/* 4-bit levels: 16 of them, one palette entry each. */
#define LEVELS           16u
#define LEVEL_MASK       (LEVELS - 1u)
#define LEVEL_GREY_STEP  17u
#define NIBBLE_BITS      4u

/* Palette banks of this probe; the parallax banks 48 to 63 come from the material code. */
#define GREY_BANK        0u
#define ALPHA_BANK       1u

/* Colour channels of one ARGB8888 pixel. */
#define ALPHA_SHIFT      24u
#define RED_SHIFT        16u
#define GREEN_SHIFT      8u
#define CHANNEL_MASK     0xffu
#define CHANNEL_MAX      255u
#define RGB_MASK         0x00ffffffu
#define GREY_RGB         0x00010101u

/* Check 3: the banks tried, and a reference that an alpha of level 8 (136) meets exactly. */
#define PT_KEEP_TRIES    3u
#define PT_REF_TEST      136u

/* Check 4: the bank the cut-out keeps, and the colours of the three layers. */
#define CUT_KEEP_LEVEL   8u
#define BASE_ARGB        0xff303030u
#define NEAR_ADD_ARGB    0xff500000u
#define DEEP_ADD_ARGB    0xff000050u

/* Depths: a larger value is nearer the camera. */
#define Z_BACK           1.0f
#define Z_CUT            2.0f
#define PLANE_DZ         0.25f

/* Check 4, sloped plane: the depth at the corners of the 64 x 64 quad (a single plane). */
#define SLOPE_Z_TL       2.0f
#define SLOPE_Z_TR       3.0f
#define SLOPE_Z_BL       2.5f
#define SLOPE_Z_BR       3.5f

/* Check 5: the user clip keeps tile column 1 of tile rows 0 and 1. */
#define CLIP_TILE_X      1u
#define CLIP_TILE_Y0     0u
#define CLIP_TILE_Y1     1u
#define TILE             32u

/* Checks 6 and 7: 8 and 16 planes, as the parallax stage draws them at 8 and 16 steps. */
#define PLANES_8         8u
#define PLANES_16        16u
#define SHIFT_U_PER_STEP 2u
#define SHADOW_DU        1u
#define SHADOW_DV        2u
#define EXTRA_LAYERS_MAX 4u
#define OVERLAYS_MAX     3u
#define OVERLAY_ARGB     0x20ffffffu
#define STACK_TOLERANCE  1u

/* Kinds of a later material layer in check 6. */
typedef enum layer_op {
    LAYER_ADD,
    LAYER_MUL
} layer_op_t;

/* One later material layer of check 6: what it does and its colour. */
typedef struct extra_layer {
    layer_op_t op;
    uint32_t   argb;
} extra_layer_t;

/*
 * One stack of checks 6 and 7.
 *   planes         planes of the relief; the deepest is opaque, every other one a cut-out
 *   shadow_planes  how many of the nearest planes draw a shadow
 */
typedef struct stack_case {
    const char          *tag;
    const char          *shot_name;
    const extra_layer_t *extras;
    uint32_t             extra_count;
    uint32_t             overlays;
    uint32_t             planes;
    uint32_t             shadow_planes;
} stack_case_t;

/* How a picture compares with a model. */
typedef struct match {
    uint32_t err;
    uint32_t max_d;
} match_t;

/* A function that queues one whole scene. */
typedef void (*queue_fn_t)(void);

static uint32_t fb_rows[READ_ROWS_MAX * FB_W] __attribute__((aligned(32)));
static uint32_t got[HEIGHT_PX];
static uint32_t model[HEIGHT_PX];

static uint8_t  ram_idx[TEX_BYTES] __attribute__((aligned(32)));
static uint16_t ram_a4444[E4_PX] __attribute__((aligned(32)));

static pvr_ptr_t vram_height;
static pvr_ptr_t vram_idx;
static pvr_ptr_t vram_a4444;

static pvr_poly_hdr_t hdr_height;
static pvr_poly_hdr_t hdr_backdrop;
static pvr_poly_hdr_t hdr_cut[LEVELS];
static pvr_poly_hdr_t hdr_cut_alpha;
static pvr_poly_hdr_t hdr_cut_clip;
static pvr_poly_hdr_t hdr_add_equal;
static pvr_poly_hdr_t hdr_add_equal_clip;
static pvr_poly_hdr_t hdr_mul_equal;
static pvr_poly_hdr_t hdr_shadow[LEVELS];
static pvr_poly_hdr_t hdr_overlay;
static pvr_poly_hdr_t hdr_dummy_pt;
static pvr_poly_hdr_t hdr_dummy_tr;

/* The banks check 3 tries: a low, a middle and the top level. */
static const uint32_t PT_KEEP_LEVELS[PT_KEEP_TRIES] = { 1u, 8u, 15u };

/* Check 6: the later layers of a ground-like material, after its albedo. */
static const extra_layer_t STACK_EXTRAS[EXTRA_LAYERS_MAX] = {
    { LAYER_MUL, 0xffe0e0e0u },
    { LAYER_ADD, 0xff080808u },
    { LAYER_MUL, 0xfff0d0b0u },
    { LAYER_ADD, 0xff040404u }
};

/*
 * The two stacks: 7 albedo planes, 8 planes of each later layer, 7 shadows and a few overlays.
 * 7 + 3 x 8 + 7 + 3 = 41 and 7 + 4 x 8 + 7 + 2 = 48 translucent polygons in every tile.
 */
static const stack_case_t STACK_CASES[] = {
    { "6 TR_STACK41", "stack41", STACK_EXTRAS, 3u, 3u, PLANES_8, PLANES_8 - 1u },
    { "6 TR_STACK48", "stack48", STACK_EXTRAS, 4u, 2u, PLANES_8, PLANES_8 - 1u }
};

/* Check 7: a brick-like material (one bump multiply) and a ground-like one (three). */
static const extra_layer_t BRICK_EXTRAS[] = {
    { LAYER_MUL, 0xffe0e0e0u }
};

static const extra_layer_t GROUND_EXTRAS[] = {
    { LAYER_MUL, 0xffe0e0e0u },
    { LAYER_MUL, 0xfff0d0b0u },
    { LAYER_MUL, 0xffd8d8d8u }
};

/* The two 16-plane stacks with 2 shadows: 15 + 16 + 2 + 2 = 35 and 15 + 48 + 2 + 2 = 67. */
#define STACK16_SHADOWS 2u
#define STACK16_OVERLAYS 2u

static const stack_case_t STACK16_CASES[] = {
    { "7 STACK16_BRICK", "stack16-brick", BRICK_EXTRAS, 1u, STACK16_OVERLAYS, PLANES_16,
      STACK16_SHADOWS },
    { "7 STACK16_GROUND", "stack16-ground", GROUND_EXTRAS, 3u, STACK16_OVERLAYS, PLANES_16,
      STACK16_SHADOWS }
};

/* The case the stack queue function draws. */
static const stack_case_t *stack_now;

/* Check 3: the bank the plain cut-out keeps; check 4: whether the cut-out plane slopes. */
static uint32_t cut_keep_now;
static bool     slope_now;

/* Changes of user clip the chip library refused; check 5 is then not a valid test. */
static uint32_t clip_refused;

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

/* Print the line that names a scene before it is sent, so a stop is traceable in the log. */
static void announce(const char *tag) {
    printf("%s: sending\n", tag);
    fflush(stdout);
}

static uint32_t abs_diff(uint32_t a, uint32_t b) {
    return (a > b) ? (a - b) : (b - a);
}

static uint32_t channel(uint32_t argb, uint32_t shift) {
    return (argb >> shift) & CHANNEL_MASK;
}

/* Largest difference between the three colour channels of two pixels. */
static uint32_t rgb_max_diff(uint32_t a, uint32_t b) {
    uint32_t shift;
    uint32_t worst = 0u;

    for (shift = 0u; shift <= RED_SHIFT; shift += GREEN_SHIFT) {
        const uint32_t d = abs_diff(channel(a, shift), channel(b, shift));

        if (d > worst) {
            worst = d;
        }
    }
    return worst;
}

/* Compare the first count pixels of got with model: pixels off by more than tol, worst. */
static match_t compare(uint32_t count, uint32_t tol) {
    match_t m = { 0u, 0u };
    uint32_t i;

    for (i = 0u; i < count; i++) {
        const uint32_t d = rgb_max_diff(got[i], model[i]);

        if (d > tol) {
            m.err++;
        }
        if (d > m.max_d) {
            m.max_d = d;
        }
    }
    return m;
}

/* The 4-bit level of texel (x, y) of the 64 x 64 test texture, both wrapped. */
static uint32_t level_at(uint32_t x, uint32_t y) {
    return (((x & TEX_MASK) >> 2) + 3u * ((y & TEX_MASK) >> 3)) & LEVEL_MASK;
}

/* The grey a level shows through the grey-ramp bank: the 4-bit value widened to 8 bits. */
static uint32_t level_grey(uint32_t level) {
    return hacc_chip_expand4(level) * GREY_RGB;
}

/*
 * The index of texel (x, y) in the chip's twiddled order for a square texture of side
 * 1 << bits: bit b of y goes to bit 2b and bit b of x to bit 2b + 1. When swap_xy is set,
 * x and y trade places, which is the order a reader would get wrong.
 */
static uint32_t twiddle_index(uint32_t x, uint32_t y, uint32_t bits, bool swap_xy) {
    const uint32_t low = swap_xy ? x : y;
    const uint32_t high = swap_xy ? y : x;
    uint32_t idx = 0u;
    uint32_t b;

    for (b = 0u; b < bits; b++) {
        idx |= ((low >> b) & 1u) << (2u * b);
        idx |= ((high >> b) & 1u) << (2u * b + 1u);
    }
    return idx;
}

/*
 * The level the baker stored for texel (x, y) of the height texture. The baker packs two
 * twiddled texels a byte, the first in the low four bits; swap_nibbles reads them the other
 * way round, swap_xy reads x and y the other way round.
 */
static uint32_t baker_level(uint32_t x, uint32_t y, bool swap_nibbles, bool swap_xy) {
    const uint32_t bits = 7u;
    const uint32_t t = twiddle_index(x, y, bits, swap_xy);
    const uint32_t byte = pbr_stone_128_height[t >> 1];
    const bool high = ((t & 1u) != 0u) != swap_nibbles;

    if (high) {
        return byte >> NIBBLE_BITS;
    }
    return byte & LEVEL_MASK;
}

/* Build the 64 x 64 test texture, two texels a byte with the even texel low, and load it. */
static void load_test_texture(void) {
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < TEX_SIDE; y++) {
        for (x = 0u; x < TEX_SIDE; x += 2u) {
            const uint32_t pair = level_at(x, y) | (level_at(x + 1u, y) << NIBBLE_BITS);

            ram_idx[(y * TEX_SIDE + x) / 2u] = (uint8_t)pair;
        }
    }
    pvr_txr_load_ex(ram_idx, vram_idx, TEX_SIDE, TEX_SIDE, PVR_TXRLOAD_4BPP);
}

/* Build probe 04's E4 texture (alpha (x / 2) in 4 bits, grey 8 in each colour) and load it. */
static void load_e4_texture(void) {
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < E4_SIDE; y++) {
        for (x = 0u; x < E4_SIDE; x++) {
            const uint32_t alpha4 = x >> 1;

            ram_a4444[y * E4_SIDE + x] = (uint16_t)((alpha4 << 12) | 0x0888u);
        }
    }
    pvr_txr_load(ram_a4444, vram_a4444, E4_PX * sizeof(uint16_t));
}

/*
 * Write this probe's two palette banks in the frame's palette format: GREY_BANK shows level j
 * as an opaque grey, ALPHA_BANK as the same grey with alpha 17 j. The parallax banks 48 to 63
 * are written by the material code itself. Call only while the chip is idle.
 */
static void write_banks(void) {
    uint32_t j;

    for (j = 0u; j < LEVELS; j++) {
        const uint32_t grey = level_grey(j);
        const uint32_t alpha = hacc_chip_expand4(j) << ALPHA_SHIFT;

        pvr_set_pal_entry(GREY_BANK * LEVELS + j, hacc_palette_pack(0xff000000u | grey));
        pvr_set_pal_entry(ALPHA_BANK * LEVELS + j, hacc_palette_pack(alpha | grey));
    }
    hacc_pbr_pom_write_banks();
}

/* An untextured header of list with the given blend, depth test and user clip. */
static void compile_colour_hdr(pvr_poly_hdr_t *hdr, pvr_list_t list, int src, int dst,
                               int compare_mode, pvr_clip_mode_t clip) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, list);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.clip_mode = clip;
    cxt.depth.comparison = compare_mode;
    if (list != PVR_LIST_OP_POLY) {
        cxt.gen.alpha = PVR_ALPHA_ENABLE;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = src;
        cxt.blend.dst = dst;
    }
    pvr_poly_compile(hdr, &cxt);
}

/*
 * A header that reads the 64 x 64 test texture through 4-bit palette bank bank, set up as the
 * parallax stage sets up its cut-outs (punch-through list, writes depth, test "greater") or
 * its shadows (translucent, black blended by texture alpha times vertex alpha, no depth write).
 */
static void compile_cut_hdr(pvr_poly_hdr_t *hdr, uint32_t bank, bool shadow,
                            pvr_clip_mode_t clip) {
    const int fmt = PVR_TXRFMT_PAL4BPP | PVR_TXRFMT_TWIDDLED | PVR_TXRFMT_4BPP_PAL((int)bank);
    const pvr_list_t list = shadow ? PVR_LIST_TR_POLY : PVR_LIST_PT_POLY;
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, list, fmt, (int)TEX_SIDE, (int)TEX_SIDE, vram_idx, PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.clip_mode = clip;
    cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
    if (shadow) {
        cxt.txr.env = PVR_TXRENV_MODULATEALPHA;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = PVR_BLEND_SRCALPHA;
        cxt.blend.dst = PVR_BLEND_INVSRCALPHA;
    } else {
        cxt.txr.env = PVR_TXRENV_REPLACE;
        cxt.depth.write = PVR_DEPTHWRITE_ENABLE;
    }
    pvr_poly_compile(hdr, &cxt);
}

/* The header of check 1: the baker's height texture, opaque, through the grey-ramp bank. */
static void compile_height_hdr(void) {
    const int fmt = PBR_STONE_128_HEIGHT_FMT | PVR_TXRFMT_4BPP_PAL((int)GREY_BANK);
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, fmt, (int)HEIGHT_SIDE, (int)HEIGHT_SIDE,
                     vram_height, PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    pvr_poly_compile(&hdr_height, &cxt);
}

static void compile_headers(void) {
    uint32_t b;

    compile_height_hdr();
    compile_colour_hdr(&hdr_backdrop, PVR_LIST_OP_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO,
                       PVR_DEPTHCMP_GREATER, PVR_USERCLIP_DISABLE);
    for (b = 0u; b < LEVELS; b++) {
        compile_cut_hdr(&hdr_cut[b], HACC_PBR_POM_BANK_FIRST + b, false, PVR_USERCLIP_DISABLE);
        compile_cut_hdr(&hdr_shadow[b], HACC_PBR_POM_BANK_FIRST + b, true,
                        PVR_USERCLIP_DISABLE);
    }
    compile_cut_hdr(&hdr_cut_alpha, ALPHA_BANK, false, PVR_USERCLIP_DISABLE);
    compile_cut_hdr(&hdr_cut_clip, HACC_PBR_POM_BANK_FIRST + CUT_KEEP_LEVEL, false,
                    PVR_USERCLIP_INSIDE);
    compile_colour_hdr(&hdr_add_equal, PVR_LIST_TR_POLY, PVR_BLEND_ONE, PVR_BLEND_ONE,
                       PVR_DEPTHCMP_EQUAL, PVR_USERCLIP_DISABLE);
    compile_colour_hdr(&hdr_add_equal_clip, PVR_LIST_TR_POLY, PVR_BLEND_ONE, PVR_BLEND_ONE,
                       PVR_DEPTHCMP_EQUAL, PVR_USERCLIP_INSIDE);
    compile_colour_hdr(&hdr_mul_equal, PVR_LIST_TR_POLY, PVR_BLEND_ZERO, PVR_BLEND_DESTCOLOR,
                       PVR_DEPTHCMP_EQUAL, PVR_USERCLIP_DISABLE);
    compile_colour_hdr(&hdr_overlay, PVR_LIST_TR_POLY, PVR_BLEND_SRCALPHA,
                       PVR_BLEND_INVSRCALPHA, PVR_DEPTHCMP_ALWAYS, PVR_USERCLIP_DISABLE);
    compile_colour_hdr(&hdr_dummy_pt, PVR_LIST_PT_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO,
                       PVR_DEPTHCMP_GREATER, PVR_USERCLIP_DISABLE);
    compile_colour_hdr(&hdr_dummy_tr, PVR_LIST_TR_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO,
                       PVR_DEPTHCMP_ALWAYS, PVR_USERCLIP_DISABLE);
}

/* End the open scene and wait for the chip. Returns false if the wait fails. */
static bool scene_end(const char *check) {
    if (sh4der_pvrx_scene_finish() < 0 || sh4der_pvrx_wait_idle() != 0) {
        chip_fail(check);
        return false;
    }
    return true;
}

/* Copy the top-left side x side pixels of the screen into got. */
static bool read_corner(const char *check, uint32_t side) {
    const uint32_t sof = PVR_GET(PVR_RENDER_ADDR) & FB_OFFSET_MASK;
    const pvr_ptr_t fb = (pvr_ptr_t)(uintptr_t)(VRAM_32_BASE | sof);
    uint32_t y;

    if (sh4der_pvrx_vram_download(fb_rows, fb, side * FB_W * BYTES_PER_PX_32,
                                  SH4DER_PVRX_AREA_32, SH4DER_PVRX_END_POLL,
                                  DMA_TIMEOUT_US) != 0) {
        chip_fail(check);
        return false;
    }
    for (y = 0u; y < side; y++) {
        shz_memcpy4(&got[y * side], &fb_rows[y * FB_W], side * sizeof(uint32_t));
    }
    return true;
}

/*
 * Announce, queue and render one scene, then read back its top-left side x side pixels.
 * Returns false, with every later check stopped, if the chip did not finish.
 */
static bool run_scene(const char *tag, queue_fn_t queue, uint32_t side) {
    if (!chip_ok) {
        return false;
    }
    announce(tag);
    queue();
    return scene_end(tag) && read_corner(tag, side);
}

#ifdef HACC_NETSHOT_PREFIX
/* Frames drawn before a screenshot, so the shown buffer holds the scene. */
#define SHOT_FRAMES 3u

/* Draw a scene a few more times, then save a screenshot of it. */
static void save_shot(const char *tag, const char *name, queue_fn_t queue) {
    uint32_t i;

    for (i = 0u; i < SHOT_FRAMES && chip_ok; i++) {
        queue();
        if (!scene_end(tag)) {
            return;
        }
    }
    sh4der_netshot(name);
}
#define SAVE_SHOT(tag, name, queue) save_shot((tag), (name), (queue))
#else
#define SAVE_SHOT(tag, name, queue) ((void)(tag), (void)(name), (void)(queue))
#endif

/* A quad of side x side pixels in the top-left corner at one depth, texels du, dv onwards. */
static void flat_quad(const pvr_poly_hdr_t *hdr, uint32_t side, float z, uint32_t du,
                      uint32_t dv, uint32_t argb) {
    const float u0 = (float)du * TEXEL_UV;
    const float v0 = (float)dv * TEXEL_UV;
    const float span = (float)side * TEXEL_UV;

    hacc_sq_rect(hdr, 0.0f, 0.0f, (float)side, (float)side, z, u0, v0, u0 + span, v0 + span,
                 argb, argb);
}

/* The 64 x 64 quad of check 4 on a sloped plane: its depth changes across x and down y. */
static void sloped_quad(const pvr_poly_hdr_t *hdr, uint32_t argb) {
    const float side = (float)TEX_SIDE;
    uint32_t sq = sh4der_sqsend_begin();

    sq = sh4der_sqsend_hdr(sq, hdr);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, 0.0f, 0.0f, SLOPE_Z_TL, 0.0f, 0.0f, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, side, 0.0f, SLOPE_Z_TR, 1.0f, 0.0f, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, 0.0f, side, SLOPE_Z_BL, 0.0f, 1.0f, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, side, side, SLOPE_Z_BR, 1.0f, 1.0f, argb);
    sh4der_sqsend_end(sq);
}

/* ---------------------------------------------------------------------------------------- */
/* 1 TXR                                                                                    */
/* ---------------------------------------------------------------------------------------- */

static void queue_height(void) {
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&hdr_height, 0.0f, 0.0f, (float)HEIGHT_SIDE, (float)HEIGHT_SIDE, Z_BACK,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
    pvr_list_finish();
}

/* Pixels of got that differ from the grey of the baker's level, read one way or another. */
static uint32_t height_errors(bool swap_nibbles, bool swap_xy) {
    uint32_t err = 0u;
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < HEIGHT_SIDE; y++) {
        for (x = 0u; x < HEIGHT_SIDE; x++) {
            const uint32_t want = level_grey(baker_level(x, y, swap_nibbles, swap_xy));

            if ((got[y * HEIGHT_SIDE + x] & RGB_MASK) != want) {
                err++;
            }
        }
    }
    return err;
}

/*
 * 1: the baker's 128 x 128 stone height texture, loaded with pvr_txr_load as the material
 * loads it, drawn 1:1 through a grey ramp. Pass is err=0: every pixel shows the level the
 * baker wrote, so its nibble order (first texel low) and twiddle order are the chip's. The two
 * other counts say which mistake it would be if not.
 */
static void run_1_txr(void) {
    static const char tag[] = "1 TXR";

    if (!run_scene(tag, queue_height, HEIGHT_SIDE)) {
        return;
    }
    printf("%s: err=%lu/%lu nibbles_swapped_err=%lu xy_swapped_err=%lu first=%06lx\n", tag,
           (unsigned long)height_errors(false, false), (unsigned long)HEIGHT_PX,
           (unsigned long)height_errors(true, false), (unsigned long)height_errors(false, true),
           (unsigned long)(got[0] & RGB_MASK));
    SAVE_SHOT(tag, "height", queue_height);
}

/* ---------------------------------------------------------------------------------------- */
/* 2 E4                                                                                     */
/* ---------------------------------------------------------------------------------------- */

static hacc_alu_t e4_alu;
static pvr_poly_hdr_t hdr_e4_base;

static void compile_e4(void) {
    const int fmt = PVR_TXRFMT_ARGB4444 | PVR_TXRFMT_NONTWIDDLED;
    pvr_poly_cxt_t cxt;

    hacc_alu_init(&e4_alu);
    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, fmt, (int)E4_SIDE, (int)E4_SIDE, vram_a4444,
                     PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    pvr_poly_compile(&hdr_e4_base, &cxt);
}

static void queue_e4(void) {
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&hdr_e4_base, 0.0f, 0.0f, (float)E4_SIDE, (float)E4_SIDE, Z_BACK,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    hacc_math_alpha_lerp_col_r0(&e4_alu, (float)E4_SIDE, (float)E4_SIDE, Z_CUT, E4_SRC_ARGB);
    pvr_list_finish();
}

/*
 * The blend probe 04 used to expect: destination weight 255 minus alpha, promoted. Kept only
 * so its count is on record next to the measured rule.
 */
static uint32_t e4_old_blend(uint32_t s, uint32_t d, uint32_t a) {
    return hacc_chip_mul(s, a) + hacc_chip_mul(d, CHANNEL_MAX - a);
}

/* Fill model with the E4 picture under the measured rule (old false) or the old one. */
static void model_e4(bool old) {
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < E4_SIDE; y++) {
        for (x = 0u; x < E4_SIDE; x++) {
            const uint32_t a = hacc_chip_expand4(x >> 1);
            uint32_t red = hacc_chip_alpha_blend(CHANNEL_MAX, E4_DEST_GREY, a);
            uint32_t rest = hacc_chip_alpha_blend(0u, E4_DEST_GREY, a);

            if (old) {
                red = e4_old_blend(CHANNEL_MAX, E4_DEST_GREY, a);
                rest = e4_old_blend(0u, E4_DEST_GREY, a);
            }
            model[y * E4_SIDE + x] = (red << RED_SHIFT) | (rest << GREEN_SHIFT) | rest;
        }
    }
}

/*
 * 2: probe 04's E4. A first quad leaves alpha (x / 2) x 17 in the picture; a red layer is
 * then blended by that alpha (DESTALPHA / INVDESTALPHA). Pass is rule err=0 max_d=0: the
 * destination-alpha pair rounds as hacc_chip_alpha_blend. old_err is the count under the
 * model probe 04 used before, and tol2_err the count with probe 04's tolerance of 2.
 */
static void run_2_e4(void) {
    static const char tag[] = "2 E4";
    match_t rule;
    match_t rule_tol;
    match_t old;
    uint32_t y;

    compile_e4();
    if (!run_scene(tag, queue_e4, TEX_SIDE)) {
        return;
    }
    /* Pack the 32 x 32 corner to the front of got; row 0 is already in place. */
    for (y = 1u; y < E4_SIDE; y++) {
        shz_memcpy4(&got[y * E4_SIDE], &got[y * TEX_SIDE], E4_SIDE * sizeof(uint32_t));
    }
    model_e4(false);
    rule = compare(E4_PX, 0u);
    rule_tol = compare(E4_PX, E4_TOLERANCE);
    model_e4(true);
    old = compare(E4_PX, 0u);
    printf("%s: rule err=%lu max_d=%lu tol2_err=%lu, old err=%lu max_d=%lu, of %lu; "
           "r@x0=%lu r@x16=%lu r@x31=%lu\n", tag, (unsigned long)rule.err,
           (unsigned long)rule.max_d, (unsigned long)rule_tol.err, (unsigned long)old.err,
           (unsigned long)old.max_d, (unsigned long)E4_PX,
           (unsigned long)channel(got[0], RED_SHIFT), (unsigned long)channel(got[16], RED_SHIFT),
           (unsigned long)channel(got[31], RED_SHIFT));
}

/* ---------------------------------------------------------------------------------------- */
/* 3 PT_PAL4                                                                                */
/* ---------------------------------------------------------------------------------------- */

static void queue_pt_keep(void) {
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    flat_quad(&hdr_backdrop, TEX_SIDE, Z_BACK, 0u, 0u, BASE_ARGB);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_PT_POLY);
    flat_quad(&hdr_cut[cut_keep_now], TEX_SIDE, Z_CUT, 0u, 0u, HACC_COL_WHITE);
    pvr_list_finish();
}

static void queue_pt_ref(void) {
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    flat_quad(&hdr_backdrop, TEX_SIDE, Z_BACK, 0u, 0u, BASE_ARGB);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_PT_POLY);
    flat_quad(&hdr_cut_alpha, TEX_SIDE, Z_CUT, 0u, 0u, HACC_COL_WHITE);
    pvr_list_finish();
}

/* Model of a cut-out through the bank keeping level keep and up: black kept, base cut. */
static void model_cut(uint32_t keep) {
    uint32_t i;

    for (i = 0u; i < TEX_PX; i++) {
        const uint32_t level = level_at(i % TEX_SIDE, i / TEX_SIDE);

        model[i] = (level >= keep) ? 0u : (BASE_ARGB & RGB_MASK);
    }
}

/*
 * Model of the alpha-ramp cut-out: a texel of alpha 17 j shows its grey when it passes the
 * reference, and the base when not. at_least picks "alpha at least the reference" over
 * "alpha above it".
 */
static void model_ref(bool at_least) {
    uint32_t i;

    for (i = 0u; i < TEX_PX; i++) {
        const uint32_t level = level_at(i % TEX_SIDE, i / TEX_SIDE);
        const uint32_t a = hacc_chip_expand4(level);
        const bool pass = at_least ? (a >= PT_REF_TEST) : (a > PT_REF_TEST);

        model[i] = pass ? level_grey(level) : (BASE_ARGB & RGB_MASK);
    }
}

/*
 * 3: a 4-bit palette texture in the punch-through list. KEEP b: through the parallax bank that
 * keeps level b and up, pass is err=0 max_d=0 for each b. REF: through an alpha ramp with the
 * reference at 136, which level 8's alpha meets exactly; exactly one of ge_err and gt_err is 0
 * and says whether an alpha equal to the reference is kept (ge) or cut (gt).
 */
static void run_3_pt_pal4(void) {
    uint32_t t;
    match_t m;
    match_t ge;

    if (chip_ok) {
        announce("3 PT_PAL4");
    }
    for (t = 0u; t < PT_KEEP_TRIES && chip_ok; t++) {
        char tag[24];

        cut_keep_now = PT_KEEP_LEVELS[t];
        snprintf(tag, sizeof(tag), "3 PT_PAL4 KEEP %lu", (unsigned long)cut_keep_now);
        if (!run_scene(tag, queue_pt_keep, TEX_SIDE)) {
            return;
        }
        model_cut(cut_keep_now);
        m = compare(TEX_PX, 0u);
        printf("%s: err=%lu/%lu max_d=%lu\n", tag, (unsigned long)m.err, (unsigned long)TEX_PX,
               (unsigned long)m.max_d);
    }
    hacc_punch_ref_set(PT_REF_TEST);
    if (run_scene("3 PT_PAL4 REF", queue_pt_ref, TEX_SIDE)) {
        model_ref(true);
        ge = compare(TEX_PX, 0u);
        model_ref(false);
        m = compare(TEX_PX, 0u);
        printf("3 PT_PAL4 REF: ref=%lu ge_err=%lu gt_err=%lu of %lu\n",
               (unsigned long)PT_REF_TEST, (unsigned long)ge.err, (unsigned long)m.err,
               (unsigned long)TEX_PX);
    }
    if (chip_ok) {
        hacc_punch_ref_set(HACC_PUNCH_REF_DEFAULT);
    }
}

/* ---------------------------------------------------------------------------------------- */
/* 4 PT_DEPTH_EQUAL and 5 PT_CLIP                                                           */
/* ---------------------------------------------------------------------------------------- */

/* The colour of a kept texel (the near add on the black cut-out) and of a cut one. */
static uint32_t kept_rgb(void) {
    return NEAR_ADD_ARGB & RGB_MASK;
}

static uint32_t cut_rgb(void) {
    return (BASE_ARGB + DEEP_ADD_ARGB) & RGB_MASK;
}

/* Set the user clip to tile column 1, rows 0 and 1, in the open list; count a refusal. */
static void set_clip(const pvr_poly_hdr_t *dummy) {
    if (!sh4der_pvrx_clip_set(dummy, CLIP_TILE_X, CLIP_TILE_Y0, CLIP_TILE_X, CLIP_TILE_Y1)) {
        clip_refused++;
    }
}

/*
 * The scene of checks 4 and 5: a flat base, a cut-out nearer than it that keeps level 8 and
 * up, then two adds with the test "equal": one on the cut-out's plane, one on the base's.
 */
static void queue_depth_equal(bool clip) {
    const pvr_poly_hdr_t *cut = clip ? &hdr_cut_clip : &hdr_cut[CUT_KEEP_LEVEL];
    const pvr_poly_hdr_t *add = clip ? &hdr_add_equal_clip : &hdr_add_equal;

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    flat_quad(&hdr_backdrop, TEX_SIDE, Z_BACK, 0u, 0u, BASE_ARGB);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_PT_POLY);
    if (clip) {
        set_clip(&hdr_dummy_pt);
    }
    if (slope_now) {
        sloped_quad(cut, HACC_COL_WHITE);
    } else {
        flat_quad(cut, TEX_SIDE, Z_CUT, 0u, 0u, HACC_COL_WHITE);
    }
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    if (clip) {
        set_clip(&hdr_dummy_tr);
    }
    if (slope_now) {
        sloped_quad(add, NEAR_ADD_ARGB);
    } else {
        flat_quad(add, TEX_SIDE, Z_CUT, 0u, 0u, NEAR_ADD_ARGB);
    }
    flat_quad(add, TEX_SIDE, Z_BACK, 0u, 0u, DEEP_ADD_ARGB);
    pvr_list_finish();
}

static void queue_depth_equal_plain(void) {
    queue_depth_equal(false);
}

static void queue_depth_equal_clip(void) {
    queue_depth_equal(true);
}

/* Model of check 4's flat scene: the near add on kept texels, the deep add on cut ones. */
static void model_depth_equal(bool clip) {
    uint32_t i;

    for (i = 0u; i < TEX_PX; i++) {
        const uint32_t x = i % TEX_SIDE;
        const bool kept = level_at(x, i / TEX_SIDE) >= CUT_KEEP_LEVEL;

        if (clip && x < CLIP_TILE_X * TILE) {
            model[i] = BASE_ARGB & RGB_MASK;
        } else {
            model[i] = kept ? kept_rgb() : cut_rgb();
        }
    }
}

/*
 * 4: a cut-out in the punch-through list writes depth; the translucent adds with the test
 * "equal" use the same corners as the plane they belong to. FLAT pass is err=0 max_d=0: the
 * near add lands exactly on the kept texels and the deep add exactly where the cut-out was
 * cut, as the parallax stage expects (every plane's layers on its own pixels only). SLOPED
 * does the same on a plane whose depth changes across the quad; its texels are not modelled,
 * so pass is other=0: every pixel is either kept (near add) or cut (base plus deep add).
 */
static void run_4_depth_equal(void) {
    uint32_t kept = 0u;
    uint32_t cut = 0u;
    uint32_t other = 0u;
    uint32_t i;
    match_t m;

    slope_now = false;
    if (!run_scene("4 PT_DEPTH_EQUAL FLAT", queue_depth_equal_plain, TEX_SIDE)) {
        return;
    }
    model_depth_equal(false);
    m = compare(TEX_PX, 0u);
    printf("4 PT_DEPTH_EQUAL FLAT: err=%lu/%lu max_d=%lu\n", (unsigned long)m.err,
           (unsigned long)TEX_PX, (unsigned long)m.max_d);
    slope_now = true;
    if (!run_scene("4 PT_DEPTH_EQUAL SLOPED", queue_depth_equal_plain, TEX_SIDE)) {
        return;
    }
    for (i = 0u; i < TEX_PX; i++) {
        const uint32_t px = got[i] & RGB_MASK;

        if (px == kept_rgb()) {
            kept++;
        } else if (px == cut_rgb()) {
            cut++;
        } else {
            other++;
        }
    }
    printf("4 PT_DEPTH_EQUAL SLOPED: kept=%lu cut=%lu other=%lu\n", (unsigned long)kept,
           (unsigned long)cut, (unsigned long)other);
    SAVE_SHOT("4 PT_DEPTH_EQUAL SLOPED", "depth-sloped", queue_depth_equal_plain);
    slope_now = false;
}

/*
 * 5: check 4's flat scene with the user clip set to tile column 1 in the punch-through and
 * the translucent lists, and the cut-out and adds drawn inside it only. Pass is err=0
 * max_d=0: the left tile column is the plain base, so nothing was drawn outside the clip.
 */
static void run_5_clip(void) {
    static const char tag[] = "5 PT_CLIP";
    match_t m;

    slope_now = false;
    if (!run_scene(tag, queue_depth_equal_clip, TEX_SIDE)) {
        return;
    }
    model_depth_equal(true);
    m = compare(TEX_PX, 0u);
    printf("%s: err=%lu/%lu max_d=%lu clip_refused=%lu\n", tag, (unsigned long)m.err,
           (unsigned long)TEX_PX, (unsigned long)m.max_d, (unsigned long)clip_refused);
}

/* ---------------------------------------------------------------------------------------- */
/* 6 TR_STACK                                                                               */
/* ---------------------------------------------------------------------------------------- */

/* Depth of plane k of a stack of planes: the deepest at the back, each nearer one PLANE_DZ. */
static float plane_z(uint32_t planes, uint32_t k) {
    return Z_BACK + PLANE_DZ * (float)(planes - 1u - k);
}

/* Texture shift of plane k in texels: each step above the deepest moves it further in u. */
static uint32_t plane_du(uint32_t planes, uint32_t k) {
    return SHIFT_U_PER_STEP * (planes - 1u - k);
}

/* The colour plane k's albedo layer adds onto its black cut-out; red rises, blue falls. */
static uint32_t plane_albedo(uint32_t planes, uint32_t k) {
    const uint32_t red = 0x20u + (0xc0u * k) / planes;
    const uint32_t blue = 0x80u - (0x60u * k) / planes;

    return 0xff000000u | (red << RED_SHIFT) | (0x40u << GREEN_SHIFT) | blue;
}

/*
 * The bank of plane k's cut-out and shadow: the lowest level it keeps, ceil(15 (n - 1 - k) / n)
 * for n planes. At 8 planes it comes from the material code; at 16 it is worked out here, so
 * the check does not depend on the material code's step limit.
 */
static uint32_t plane_keep(uint32_t planes, uint32_t k) {
    if (planes == PLANES_8) {
        return hacc_pbr_pom_step_level(planes, k);
    }
    return (LEVEL_MASK * (planes - 1u - k) + planes - 1u) / planes;
}

static void queue_stack(void) {
    const stack_case_t *c = stack_now;
    const uint32_t n = c->planes;
    const uint32_t deepest = n - 1u;
    uint32_t k;
    uint32_t j;

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    flat_quad(&hdr_backdrop, TEX_SIDE, plane_z(n, deepest), 0u, 0u, BASE_ARGB);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_PT_POLY);
    for (k = 0u; k < deepest; k++) {
        flat_quad(&hdr_cut[plane_keep(n, k)], TEX_SIDE, plane_z(n, k), plane_du(n, k), 0u,
                  HACC_COL_WHITE);
    }
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    for (k = 0u; k < deepest; k++) {
        flat_quad(&hdr_add_equal, TEX_SIDE, plane_z(n, k), 0u, 0u, plane_albedo(n, k));
    }
    for (j = 0u; j < c->extra_count; j++) {
        const pvr_poly_hdr_t *hdr = (c->extras[j].op == LAYER_ADD) ? &hdr_add_equal
                                                                   : &hdr_mul_equal;

        for (k = 0u; k < n; k++) {
            flat_quad(hdr, TEX_SIDE, plane_z(n, k), 0u, 0u, c->extras[j].argb);
        }
    }
    for (k = 0u; k < c->shadow_planes; k++) {
        flat_quad(&hdr_shadow[plane_keep(n, k)], TEX_SIDE, plane_z(n, k),
                  plane_du(n, k) + SHADOW_DU, SHADOW_DV, HACC_PBR_POM_SHADOW_ARGB);
    }
    for (j = 0u; j < c->overlays; j++) {
        flat_quad(&hdr_overlay, TEX_SIDE, plane_z(n, 0u), 0u, 0u, OVERLAY_ARGB);
    }
    pvr_list_finish();
}

/* Each colour channel of d added to s, limited at 255 (blend ONE, ONE). */
static uint32_t add_rgb(uint32_t d, uint32_t s) {
    uint32_t shift;
    uint32_t out = 0u;

    for (shift = 0u; shift <= RED_SHIFT; shift += GREEN_SHIFT) {
        const uint32_t sum = hacc_chip_mul(channel(s, shift), CHANNEL_MAX) +
                             hacc_chip_mul(channel(d, shift), CHANNEL_MAX);

        out |= ((sum > CHANNEL_MAX) ? CHANNEL_MAX : sum) << shift;
    }
    return out;
}

/* Each colour channel of d multiplied by the same channel of s (blend ZERO, source colour). */
static uint32_t mul_rgb(uint32_t d, uint32_t s) {
    uint32_t shift;
    uint32_t out = 0u;

    for (shift = 0u; shift <= RED_SHIFT; shift += GREEN_SHIFT) {
        out |= hacc_chip_mul(channel(d, shift), channel(s, shift)) << shift;
    }
    return out;
}

/* Colour s blended over d by alpha a (blend SRCALPHA, INVSRCALPHA). */
static uint32_t blend_rgb(uint32_t s, uint32_t d, uint32_t a) {
    uint32_t shift;
    uint32_t out = 0u;

    for (shift = 0u; shift <= RED_SHIFT; shift += GREEN_SHIFT) {
        out |= hacc_chip_alpha_blend(channel(s, shift), channel(d, shift), a) << shift;
    }
    return out;
}

/* The nearest of n planes that is solid at pixel (x, y): the first hit of the march. */
static uint32_t winning_plane(uint32_t n, uint32_t x, uint32_t y) {
    uint32_t k;

    for (k = 0u; k + 1u < n; k++) {
        if (level_at(x + plane_du(n, k), y) >= plane_keep(n, k)) {
            return k;
        }
    }
    return n - 1u;
}

/* Model of one stack pixel: its plane's colour and layers, then the shadows and overlays. */
static uint32_t model_stack_px(const stack_case_t *c, uint32_t x, uint32_t y) {
    const uint32_t n = c->planes;
    const uint32_t w = winning_plane(n, x, y);
    const uint32_t shadow_a = hacc_chip_mul(CHANNEL_MAX, HACC_PBR_POM_SHADOW_ALPHA);
    uint32_t px = BASE_ARGB & RGB_MASK;
    uint32_t j;
    uint32_t k;

    if (w != n - 1u) {
        px = add_rgb(0u, plane_albedo(n, w));
    }
    for (j = 0u; j < c->extra_count; j++) {
        if (c->extras[j].op == LAYER_ADD) {
            px = add_rgb(px, c->extras[j].argb);
        } else {
            px = mul_rgb(px, c->extras[j].argb);
        }
    }
    for (k = 0u; k < w && k < c->shadow_planes; k++) {
        if (level_at(x + plane_du(n, k) + SHADOW_DU, y + SHADOW_DV) >= plane_keep(n, k)) {
            px = blend_rgb(0u, px, shadow_a);
        }
    }
    for (j = 0u; j < c->overlays; j++) {
        px = blend_rgb(OVERLAY_ARGB & RGB_MASK, px, OVERLAY_ARGB >> ALPHA_SHIFT);
    }
    return px;
}

/*
 * Draw each stack of cases, read it back, compare it with the model and print the result
 * with the chip's render time. Stops at the first stack the chip does not finish.
 */
static void run_stacks(const stack_case_t *cases, uint32_t count) {
    uint32_t s;

    for (s = 0u; s < count && chip_ok; s++) {
        const stack_case_t *c = &cases[s];
        const uint32_t cuts = c->planes - 1u;
        const uint32_t tr = cuts + c->extra_count * c->planes + c->shadow_planes + c->overlays;
        pvr_stats_t st;
        uint32_t render_us = 0u;
        uint32_t i;
        match_t m;

        stack_now = c;
        if (!run_scene(c->tag, queue_stack, TEX_SIDE)) {
            return;
        }
        if (pvr_get_stats(&st) == 0) {
            render_us = (uint32_t)(st.rnd_last_time / HACC_NS_PER_US);
        }
        for (i = 0u; i < TEX_PX; i++) {
            model[i] = model_stack_px(c, i % TEX_SIDE, i / TEX_SIDE);
        }
        m = compare(TEX_PX, STACK_TOLERANCE);
        printf("%s: tr_polys_per_tile=%lu pt=%lu err=%lu/%lu max_d=%lu render_us=%lu\n",
               c->tag, (unsigned long)tr, (unsigned long)cuts, (unsigned long)m.err,
               (unsigned long)TEX_PX, (unsigned long)m.max_d, (unsigned long)render_us);
        SAVE_SHOT(c->tag, c->shot_name, queue_stack);
    }
}

/*
 * 6: whole stacks over the same four tiles, sent as the parallax stage sends them: the
 * deepest plane opaque, 7 cut-outs in the punch-through list, then in the translucent list
 * the albedo add of 7 planes, each later layer on all 8 planes, 7 shadows and a few overlays,
 * 41 and then 48 translucent polygons in every tile. Pass is a chip that finishes, ta_errs 0
 * on the final line, and err=0: the right plane wins each pixel and every layer lands on its
 * own plane. The shadow alpha (texture alpha times vertex alpha) is modelled as
 * 255 x 0x66 >> 8, not measured, so a match within 1 counts; a wrong plane gives tens.
 */
static void run_6_stacks(void) {
    run_stacks(STACK_CASES, sizeof(STACK_CASES) / sizeof(STACK_CASES[0]));
}

/*
 * 7: the same at 16 planes with shadows from the two nearest planes only: 15 cut-outs, then
 * 15 albedo adds, each later layer on all 16 planes, 2 shadows and 2 overlays. BRICK has one
 * later layer (35 translucent polygons a tile), GROUND three (67). Pass as for check 6.
 */
static void run_7_stacks16(void) {
    run_stacks(STACK16_CASES, sizeof(STACK16_CASES) / sizeof(STACK16_CASES[0]));
}

/* ---------------------------------------------------------------------------------------- */

/*
 * Run every check from the lightest scene to the heaviest. The screen renders in 32-bit
 * colour so read-backs are exact. The frame uses the parallax stage's default palette format
 * (ARGB4444) and punch-through reference, set through their core headers. The render format,
 * palette format and reference are put back only after the chip is known to be idle.
 */
static void run_checks(void) {
    const uint32_t saved_cfg2 = PVR_GET(PVR_FB_CFG_2);
    const hacc_palette_format_t saved_fmt = hacc_palette_format_get();
    const uint32_t saved_ref = hacc_punch_ref_get();

    if (sh4der_pvrx_wait_idle() != 0) {
        chip_fail("start");
        return;
    }
    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);
    hacc_palette_format_set(HACC_PALETTE_FORMAT_DEFAULT);
    hacc_punch_ref_set(HACC_PUNCH_REF_DEFAULT);
    write_banks();
    pvr_txr_load(pbr_stone_128_height, vram_height, PBR_STONE_128_HEIGHT_BYTES);
    load_test_texture();
    load_e4_texture();
    compile_headers();
    run_1_txr();
    run_2_e4();
    run_3_pt_pal4();
    run_4_depth_equal();
    run_5_clip();
    run_6_stacks();
    run_7_stacks16();
    if (sh4der_pvrx_wait_idle() == 0) {
        PVR_SET(PVR_FB_CFG_2, saved_cfg2);
        hacc_palette_format_set(saved_fmt);
        hacc_punch_ref_set(saved_ref);
    }
}

/* Print the chip's error counts for the whole run. */
static void print_ta_errors(void) {
    sh4der_pvrx_ta_t ta_now;
    uint32_t i;

    sh4der_pvrx_ta_errors(&ta_now);
    printf(PROBE_NAME ": ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", sh4der_pvrx_ta_opb_switches());
}

/* Free whichever textures were allocated. */
static void free_textures(void) {
    if (vram_height) {
        pvr_mem_free(vram_height);
    }
    if (vram_idx) {
        pvr_mem_free(vram_idx);
    }
    if (vram_a4444) {
        pvr_mem_free(vram_a4444);
    }
}

int main(void) {
    pvr_init_params_t params = {
        .opb_sizes = { PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_32, PVR_BINSIZE_0,
                       PVR_BINSIZE_32 },
        .vertex_buf_size = VBUF_BYTES,
        .autosort_disabled = 1,
        .opb_overflow_count = OPB_OVERFLOW
    };

    sh4der_reset_install();
    vid_set_mode(DM_640x480, PM_RGB0888);
    if (pvr_init(&params) != 0) {
        printf(PROBE_NAME ": pvr_init FAILED\n");
        vid_set_mode(DM_640x480, PM_RGB565);
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(0.0f, 0.0f, 0.0f);
#ifdef HACC_NETSHOT_PREFIX
    sh4der_netshot_files(HACC_NETSHOT_PREFIX);
#endif

    vram_height = pvr_mem_malloc(PBR_STONE_128_HEIGHT_BYTES);
    vram_idx = pvr_mem_malloc(TEX_BYTES);
    vram_a4444 = pvr_mem_malloc(E4_PX * sizeof(uint16_t));
    if (vram_height && vram_idx && vram_a4444) {
        run_checks();
    } else {
        printf(PROBE_NAME ": VRAM alloc FAILED\n");
    }

    sh4der_pvrx_wait_idle();
    print_ta_errors();
    free_textures();
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    vid_set_mode(DM_640x480, PM_RGB565);
    printf(PROBE_NAME ": clean exit\n");
    return 0;
}
