/*
 * Probe 13 (Bump cut): can the bump unit be the height compare of the parallax stage?
 *
 * The idea: store the relief's height in a bump texture's elevation angle S, with the azimuth
 * R fixed and K3 zero, so the bump level of a texel is K1 + K2 sin(S). Probe 09 found that the
 * level lands in the texel's alpha. Drawn in the punch-through list, the texel is then kept
 * where its level reaches the punch-through reference, so K1, which rides in the light word of
 * each polygon, picks the height a plane cuts at: 256 height levels and no palette bank per
 * step. Each check prints one result line and announces itself with "<tag>: sending".
 *
 * 1 LEVEL     the level the chip reaches for every S code, at each K1 tried, read back as grey
 *             from an opaque decal layer with a black base (the known-safe way, probe 09 REF).
 * 2 ALPHA     the same ramp as a translucent layer blended by its own alpha (probe 09's
 *             TINT_SRC_ALPHA): is the alpha the same level as the grey of check 1?
 * 3 PT_BUMP   the ramp as a bump texture in the punch-through list, at each K1: which S codes
 *             are kept, against "level at least the reference" from check 1.
 * 4 BUMP_EQUAL  the bump cut-out writes depth; translucent adds with the test "equal" and the
 *             same corners land only on its kept texels, flat and on a sloped plane.
 *
 * File: probes/13_bump_cut/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <kos.h>
#include <sh4zam/shz_mem.h>
#include <sh4zam/shz_scalar.h>
#include <sh4zam/shz_trig.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_sqsend.h"
#include "hacc/hacc.h"
#include "hacc/math/chip_model.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#ifdef HACC_NETSHOT_PREFIX
#include "sh4der_netload.h"
#endif

#define PROBE_NAME       "probe13_bump_cut"

/* The 640 x 480 screen. */
#define FB_W             640u

/* A read-back copies the top 64 rows of the screen, at 4 bytes per pixel. */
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

/*
 * The ramp: a 64 x 64 twiddled bump texture drawn 1:1. Every S code from 0 to 255 fills one
 * 4 x 4 block, 16 blocks a row, so code s sits at block column s % 16, block row s / 16.
 */
#define RAMP_SIDE        64u
#define RAMP_PX          (RAMP_SIDE * RAMP_SIDE)
#define RAMP_BITS        6u
#define RAMP_BYTES       (RAMP_PX * sizeof(uint16_t))
#define CODE_BLOCK       4u
#define CODES_PER_ROW    16u
#define S_CODES          256u
#define RAMP_AZIMUTH     0u

/* The light word of the ramp: K2 scales the sine, K3 and the direction Q play no part. */
#define RAMP_K2          128u
#define RAMP_K3          0u
#define RAMP_Q           0u

/* The K1 values tried, and the one checks 2 and 4 use. */
#define K1_TRIES         9u
#define K1_MID_INDEX     4u

/* The punch-through reference: a texel is kept where its level is at least this. */
#define CUT_REF          128u

/* Colours of the scenes. */
#define BASE_ARGB        0xff303030u
#define NEAR_ADD_ARGB    0xff500000u
#define DEEP_ADD_ARGB    0xff000050u
#define CUT_VTX_ARGB     0xff000000u

/* Colour channels of one ARGB8888 pixel. */
#define RED_SHIFT        16u
#define GREEN_SHIFT      8u
#define CHANNEL_MASK     0xffu
#define CHANNEL_MAX      255u
#define RGB_MASK         0x00ffffffu
#define GREY_RGB         0x00010101u

/* Check 2: largest difference accepted, as for probe 09's alpha-blended bump layers. */
#define ALPHA_TOLERANCE  1u

/* Depths: a larger value is nearer the camera. */
#define Z_BACK           1.0f
#define Z_CUT            2.0f

/* Check 4, sloped plane: the depth at the corners of the 64 x 64 quad (a single plane). */
#define SLOPE_Z_TL       2.0f
#define SLOPE_Z_TR       3.0f
#define SLOPE_Z_BL       2.5f
#define SLOPE_Z_BR       3.5f

/* The level table printed once: this many codes a line. */
#define TABLE_PER_LINE   16u

/* Two readings of the S scale for the printed formula: 256 or 255 codes to a quarter turn. */
#define S_QUARTER_256    256.0f
#define S_QUARTER_255    255.0f
#define HALF_ROUND       0.5f

/* A code no boundary reached: printed as "none". */
#define NO_CODE          S_CODES

/* How a picture compares with a model. */
typedef struct match {
    uint32_t err;
    uint32_t max_d;
} match_t;

/* A function that queues one whole scene. */
typedef void (*queue_fn_t)(void);

static uint32_t fb_rows[RAMP_SIDE * FB_W] __attribute__((aligned(32)));
static uint32_t got[RAMP_PX];
static uint32_t model[RAMP_PX];

static uint16_t ram_ramp[RAMP_PX] __attribute__((aligned(32)));
static pvr_ptr_t vram_ramp;

/* The level of every S code at every K1 tried, from check 1. */
static uint8_t level_tab[K1_TRIES][S_CODES];
static bool    level_read[K1_TRIES];

static pvr_poly_hdr_t hdr_level;
static pvr_poly_hdr_t hdr_alpha;
static pvr_poly_hdr_t hdr_cut;
static pvr_poly_hdr_t hdr_backdrop;
static pvr_poly_hdr_t hdr_add_equal;

/* The K1 values tried: from a cut that keeps only the highest texels to one that keeps all. */
static const uint32_t K1_VALUES[K1_TRIES] = { 0u, 16u, 32u, 48u, 64u, 80u, 96u, 112u, 128u };

/* The K1 the queue functions draw with, and whether check 4's planes slope. */
static uint32_t k1_now;
static bool     slope_now;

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
    if (a > b) {
        return a - b;
    }
    return b - a;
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

/* Compare got with model over the ramp: pixels off by more than tol, and the worst. */
static match_t compare(uint32_t tol) {
    match_t m = { 0u, 0u };
    uint32_t i;

    for (i = 0u; i < RAMP_PX; i++) {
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

/* The S code of ramp pixel (x, y). */
static uint32_t code_at(uint32_t x, uint32_t y) {
    return (y / CODE_BLOCK) * CODES_PER_ROW + x / CODE_BLOCK;
}

/* The S code of ramp pixel number i, counted row by row. */
static uint32_t code_of_pixel(uint32_t i) {
    return code_at(i % RAMP_SIDE, i / RAMP_SIDE);
}

/* The light word of the ramp at K1 k1. */
static uint32_t ramp_word(uint32_t k1) {
    return hacc_bump_pack_oargb((uint8_t)k1, RAMP_K2, RAMP_K3, RAMP_Q);
}

/*
 * The index of texel (x, y) in the chip's twiddled order for a square texture of side
 * 1 << bits: bit b of y goes to bit 2b and bit b of x to bit 2b + 1.
 */
static uint32_t twiddle_index(uint32_t x, uint32_t y, uint32_t bits) {
    uint32_t idx = 0u;
    uint32_t b;

    for (b = 0u; b < bits; b++) {
        idx |= ((y >> b) & 1u) << (2u * b);
        idx |= ((x >> b) & 1u) << (2u * b + 1u);
    }
    return idx;
}

/* Build the ramp, every texel elevation S = its code and azimuth 0, twiddled, and load it. */
static void load_ramp(void) {
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < RAMP_SIDE; y++) {
        for (x = 0u; x < RAMP_SIDE; x++) {
            const uint8_t s = (uint8_t)code_at(x, y);

            ram_ramp[twiddle_index(x, y, RAMP_BITS)] = hacc_bump_pack_texel(s, RAMP_AZIMUTH);
        }
    }
    pvr_txr_load(ram_ramp, vram_ramp, RAMP_BYTES);
}

/*
 * A bump header for the ramp in list, with texture mode env: twiddled, point-filtered,
 * offset colour on so each vertex's light word is read.
 */
static void bump_cxt(pvr_poly_cxt_t *cxt, pvr_list_t list, int env) {
    pvr_poly_cxt_txr(cxt, list, PVR_TXRFMT_BUMP | PVR_TXRFMT_TWIDDLED, (int)RAMP_SIDE,
                     (int)RAMP_SIDE, vram_ramp, PVR_FILTER_NONE);
    cxt->gen.culling = PVR_CULLING_NONE;
    cxt->gen.specular = true;
    cxt->txr.env = env;
    cxt->txr.uv_clamp = PVR_UVCLAMP_UV;
}

/* Check 1: opaque decal, which with a black base shows the level as grey. */
static void compile_level_hdr(void) {
    pvr_poly_cxt_t cxt;

    bump_cxt(&cxt, PVR_LIST_OP_POLY, PVR_TXRENV_DECAL);
    pvr_poly_compile(&hdr_level, &cxt);
}

/*
 * Check 2: translucent modulate with the texture's alpha on, blended source alpha over zero:
 * the layer's colour (the white vertex colour times the bump texel's colour) times its level.
 */
static void compile_alpha_hdr(void) {
    pvr_poly_cxt_t cxt;

    bump_cxt(&cxt, PVR_LIST_TR_POLY, PVR_TXRENV_MODULATE);
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_SRCALPHA;
    cxt.blend.dst = PVR_BLEND_ZERO;
    pvr_poly_compile(&hdr_alpha, &cxt);
}

/*
 * Checks 3 and 4: the ramp in the punch-through list, set up as the parallax stage sets up a
 * cut-out (writes depth, test "greater"). Modulate keeps the level as the alpha the reference
 * is compared with, and a black vertex colour makes kept texels black.
 */
static void compile_cut_hdr(void) {
    pvr_poly_cxt_t cxt;

    bump_cxt(&cxt, PVR_LIST_PT_POLY, PVR_TXRENV_MODULATE);
    cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
    cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
    cxt.depth.write = PVR_DEPTHWRITE_ENABLE;
    pvr_poly_compile(&hdr_cut, &cxt);
}

/* An untextured header of list with the given blend and depth test. */
static void compile_colour_hdr(pvr_poly_hdr_t *hdr, pvr_list_t list, int src, int dst,
                               int compare_mode) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, list);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = compare_mode;
    if (list != PVR_LIST_OP_POLY) {
        cxt.gen.alpha = PVR_ALPHA_ENABLE;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = src;
        cxt.blend.dst = dst;
    }
    pvr_poly_compile(hdr, &cxt);
}

static void compile_headers(void) {
    compile_level_hdr();
    compile_alpha_hdr();
    compile_cut_hdr();
    compile_colour_hdr(&hdr_backdrop, PVR_LIST_OP_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO,
                       PVR_DEPTHCMP_GREATER);
    compile_colour_hdr(&hdr_add_equal, PVR_LIST_TR_POLY, PVR_BLEND_ONE, PVR_BLEND_ONE,
                       PVR_DEPTHCMP_EQUAL);
}

/* End the open scene and wait for the chip. Returns false if the wait fails. */
static bool scene_end(const char *check) {
    if (sh4der_pvrx_scene_finish() < 0 || sh4der_pvrx_wait_idle() != 0) {
        chip_fail(check);
        return false;
    }
    return true;
}

/* Copy the top-left 64 x 64 pixels of the screen into got. */
static bool read_corner(const char *check) {
    const uint32_t sof = PVR_GET(PVR_RENDER_ADDR) & FB_OFFSET_MASK;
    const pvr_ptr_t fb = (pvr_ptr_t)(uintptr_t)(VRAM_32_BASE | sof);
    uint32_t y;

    if (sh4der_pvrx_vram_download(fb_rows, fb, RAMP_SIDE * FB_W * BYTES_PER_PX_32,
                                  SH4DER_PVRX_AREA_32, SH4DER_PVRX_END_POLL,
                                  DMA_TIMEOUT_US) != 0) {
        chip_fail(check);
        return false;
    }
    for (y = 0u; y < RAMP_SIDE; y++) {
        shz_memcpy4(&got[y * RAMP_SIDE], &fb_rows[y * FB_W], RAMP_SIDE * sizeof(uint32_t));
    }
    return true;
}

/*
 * Announce, queue and render one scene, then read back its top-left 64 x 64 pixels.
 * Returns false, with every later check stopped, if the chip did not finish.
 */
static bool run_scene(const char *tag, queue_fn_t queue) {
    if (!chip_ok) {
        return false;
    }
    announce(tag);
    queue();
    return scene_end(tag) && read_corner(tag);
}

#ifdef HACC_NETSHOT_PREFIX
/* Frames drawn before a screenshot, so the shown buffer holds the scene. */
#define SHOT_FRAMES 3u

/* Draw a scene a few more times, then save a screenshot of it. */
static void save_shot(const char *tag, const char *name, queue_fn_t queue) {
    uint32_t i;

    if (!chip_ok) {
        return;
    }
    for (i = 0u; i < SHOT_FRAMES; i++) {
        queue();
        if (!scene_end(tag)) {
            return;
        }
    }
    vid_waitvbl();
    sh4der_netshot(name);
}
#define SAVE_SHOT(tag, name, queue) save_shot((tag), (name), (queue))
#else
#define SAVE_SHOT(tag, name, queue) ((void)(tag), (void)(name), (void)(queue))
#endif

/* The ramp drawn 1:1 in the top-left corner at depth z, every vertex carrying word. */
static void ramp_flat(const pvr_poly_hdr_t *hdr, float z, uint32_t argb, uint32_t word) {
    hacc_sq_rect_oargb(hdr, 0.0f, 0.0f, (float)RAMP_SIDE, (float)RAMP_SIDE, z,
                       0.0f, 0.0f, 1.0f, 1.0f, argb, word);
}

/* One store-queue vertex record of the sloped ramp. */
static void set_rec(ksma_sqsend_rec_t *rec, uint32_t flags, float x, float y, float z,
                    float u, float v, uint32_t word) {
    rec->flags = flags;
    rec->x = x;
    rec->y = y;
    rec->z = z;
    rec->u = u;
    rec->v = v;
    rec->argb = CUT_VTX_ARGB;
    rec->oargb = word;
}

/* The ramp cut-out of check 4 on a sloped plane: its depth changes across x and down y. */
static void ramp_sloped(const pvr_poly_hdr_t *hdr, uint32_t word) {
    const float side = (float)RAMP_SIDE;
    ksma_sqsend_rec_t rec[4];
    uint32_t sq;
    uint32_t i;

    set_rec(&rec[0], PVR_CMD_VERTEX, 0.0f, 0.0f, SLOPE_Z_TL, 0.0f, 0.0f, word);
    set_rec(&rec[1], PVR_CMD_VERTEX, side, 0.0f, SLOPE_Z_TR, 1.0f, 0.0f, word);
    set_rec(&rec[2], PVR_CMD_VERTEX, 0.0f, side, SLOPE_Z_BL, 0.0f, 1.0f, word);
    set_rec(&rec[3], PVR_CMD_VERTEX_EOL, side, side, SLOPE_Z_BR, 1.0f, 1.0f, word);
    sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, hdr);
    for (i = 0u; i < 4u; i++) {
        sq = sh4der_sqsend_rec_put_c(sq, &rec[i], rec[i].flags);
    }
    sh4der_sqsend_end(sq);
}

/* An untextured quad over the ramp's corner on the same sloped plane as ramp_sloped. */
static void colour_sloped(const pvr_poly_hdr_t *hdr, uint32_t argb) {
    const float side = (float)RAMP_SIDE;
    uint32_t sq = sh4der_sqsend_begin();

    sq = sh4der_sqsend_hdr(sq, hdr);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, 0.0f, 0.0f, SLOPE_Z_TL, 0.0f, 0.0f, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, side, 0.0f, SLOPE_Z_TR, 1.0f, 0.0f, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, 0.0f, side, SLOPE_Z_BL, 0.0f, 1.0f, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, side, side, SLOPE_Z_BR, 1.0f, 1.0f, argb);
    sh4der_sqsend_end(sq);
}

/* An untextured quad over the ramp's corner at depth z. */
static void colour_flat(const pvr_poly_hdr_t *hdr, float z, uint32_t argb) {
    hacc_sq_rect(hdr, 0.0f, 0.0f, (float)RAMP_SIDE, (float)RAMP_SIDE, z, 0.0f, 0.0f, 1.0f,
                 1.0f, argb, argb);
}

/* ---------------------------------------------------------------------------------------- */
/* Models                                                                                   */
/* ---------------------------------------------------------------------------------------- */

/* The level of code s at K1 index k, as check 1 read it. */
static uint32_t level_of(uint32_t k, uint32_t s) {
    return level_tab[k][s];
}

/* Whether code s is kept by the cut at K1 index k: "level at least the reference" or above. */
static bool kept_by_level(uint32_t k, uint32_t s, bool at_least) {
    if (at_least) {
        return level_of(k, s) >= CUT_REF;
    }
    return level_of(k, s) > CUT_REF;
}

/* The first code whose level reaches the reference at K1 index k, or NO_CODE. */
static uint32_t level_boundary(uint32_t k) {
    uint32_t s;

    for (s = 0u; s < S_CODES; s++) {
        if (kept_by_level(k, s, true)) {
            return s;
        }
    }
    return NO_CODE;
}

/*
 * The level the formula K1 + K2 sin(S) gives for code s, rounded and clamped, with quarter
 * codes to a quarter turn (256 or 255).
 */
static uint32_t formula_level(uint32_t k1, uint32_t s, float quarter) {
    const float angle = (float)s * (SHZ_F_PI * HALF_ROUND) * shz_invf(quarter);
    const float level = (float)k1 + (float)RAMP_K2 * shz_sinf(angle) + HALF_ROUND;

    if (level >= (float)CHANNEL_MAX) {
        return CHANNEL_MAX;
    }
    return (uint32_t)level;
}

/* Largest difference between check 1's levels at K1 index k and the formula. */
static uint32_t formula_max_d(uint32_t k, float quarter) {
    uint32_t worst = 0u;
    uint32_t s;

    for (s = 0u; s < S_CODES; s++) {
        const uint32_t d = abs_diff(level_of(k, s), formula_level(K1_VALUES[k], s, quarter));

        if (d > worst) {
            worst = d;
        }
    }
    return worst;
}

/* The first code whose formula level (256 codes to a quarter turn) reaches the reference. */
static uint32_t formula_boundary(uint32_t k) {
    uint32_t s;

    for (s = 0u; s < S_CODES; s++) {
        if (formula_level(K1_VALUES[k], s, S_QUARTER_256) >= CUT_REF) {
            return s;
        }
    }
    return NO_CODE;
}

/* ---------------------------------------------------------------------------------------- */
/* 1 LEVEL                                                                                  */
/* ---------------------------------------------------------------------------------------- */

static void queue_level(void) {
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    ramp_flat(&hdr_level, Z_BACK, CUT_VTX_ARGB, ramp_word(k1_now));
    pvr_list_finish();
}

/*
 * Keep the level of each code at K1 index k from got. The level is the blue of the block's
 * first pixel; uneven counts the pixels whose three channels differ or that differ from the
 * rest of their block.
 */
static uint32_t keep_levels(uint32_t k) {
    uint32_t uneven = 0u;
    uint32_t i;

    for (i = 0u; i < S_CODES; i++) {
        const uint32_t x = (i % CODES_PER_ROW) * CODE_BLOCK;
        const uint32_t y = (i / CODES_PER_ROW) * CODE_BLOCK;

        level_tab[k][i] = (uint8_t)(got[y * RAMP_SIDE + x] & CHANNEL_MASK);
    }
    for (i = 0u; i < RAMP_PX; i++) {
        const uint32_t want = level_of(k, code_of_pixel(i)) * GREY_RGB;

        if ((got[i] & RGB_MASK) != want) {
            uneven++;
        }
    }
    level_read[k] = true;
    return uneven;
}

/* Codes whose level is below the level of the code before: the ramp should never fall. */
static uint32_t level_falls(uint32_t k) {
    uint32_t falls = 0u;
    uint32_t s;

    for (s = 1u; s < S_CODES; s++) {
        if (level_of(k, s) < level_of(k, s - 1u)) {
            falls++;
        }
    }
    return falls;
}

/* Print the level of every code at K1 index k, 16 codes a line. */
static void print_level_table(uint32_t k) {
    uint32_t s;

    for (s = 0u; s < S_CODES; s++) {
        if (s % TABLE_PER_LINE == 0u) {
            printf("  1 LEVEL K1=%lu table S=%3lu:", (unsigned long)K1_VALUES[k],
                   (unsigned long)s);
        }
        printf(" %02lx", (unsigned long)level_of(k, s));
        if (s % TABLE_PER_LINE == TABLE_PER_LINE - 1u) {
            printf("\n");
        }
    }
}

/*
 * 1: the ramp as an opaque decal layer with a black base, at every K1. Each line gives the
 * level at S = 0 and S = 255, how many codes fall below the code before (0 expected), how many
 * pixels are not an even grey matching their block (0 expected), and how far the formula
 * K1 + K2 sin(S) is from the levels with 256 or 255 codes to a quarter turn. The whole table
 * is printed once, for the middle K1.
 */
static void run_1_level(void) {
    uint32_t k;

    for (k = 0u; k < K1_TRIES && chip_ok; k++) {
        char tag[24];
        uint32_t uneven;

        k1_now = K1_VALUES[k];
        snprintf(tag, sizeof(tag), "1 LEVEL K1=%lu", (unsigned long)k1_now);
        if (!run_scene(tag, queue_level)) {
            return;
        }
        uneven = keep_levels(k);
        printf("%s: s0=%02lx s255=%02lx falls=%lu uneven=%lu formula_max_d q256=%lu "
               "q255=%lu\n", tag, (unsigned long)level_of(k, 0u),
               (unsigned long)level_of(k, S_CODES - 1u), (unsigned long)level_falls(k),
               (unsigned long)uneven, (unsigned long)formula_max_d(k, S_QUARTER_256),
               (unsigned long)formula_max_d(k, S_QUARTER_255));
        if (k == K1_MID_INDEX) {
            print_level_table(k);
            SAVE_SHOT(tag, "level", queue_level);
        }
    }
}

/* ---------------------------------------------------------------------------------------- */
/* 2 ALPHA                                                                                  */
/* ---------------------------------------------------------------------------------------- */

static void queue_alpha(void) {
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    colour_flat(&hdr_backdrop, Z_BACK, CUT_VTX_ARGB);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    ramp_flat(&hdr_alpha, Z_CUT, HACC_COL_WHITE, ramp_word(k1_now));
    pvr_list_finish();
}

/* Model of check 2: the white layer colour (white times white) times check 1's level. */
static void model_alpha(uint32_t k) {
    const uint32_t white = hacc_chip_white_mul(CHANNEL_MAX);
    uint32_t i;

    for (i = 0u; i < RAMP_PX; i++) {
        model[i] = hacc_chip_mul(white, level_of(k, code_of_pixel(i))) * GREY_RGB;
    }
}

/*
 * 2: the ramp at the middle K1 as a translucent layer blended by its own alpha, as probe 09's
 * TINT_SRC_ALPHA. Pass is err=0 (max_d at most 1): the alpha is the level check 1 read as grey,
 * so the punch-through compare of check 3 sees the same number.
 */
static void run_2_alpha(void) {
    static const char tag[] = "2 ALPHA";
    match_t m;

    if (!level_read[K1_MID_INDEX]) {
        return;
    }
    k1_now = K1_VALUES[K1_MID_INDEX];
    if (!run_scene(tag, queue_alpha)) {
        return;
    }
    model_alpha(K1_MID_INDEX);
    m = compare(ALPHA_TOLERANCE);
    printf("%s: K1=%lu err=%lu/%lu max_d=%lu\n", tag, (unsigned long)k1_now,
           (unsigned long)m.err, (unsigned long)RAMP_PX, (unsigned long)m.max_d);
}

/* ---------------------------------------------------------------------------------------- */
/* 3 PT_BUMP                                                                                */
/* ---------------------------------------------------------------------------------------- */

static void queue_cut(void) {
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    colour_flat(&hdr_backdrop, Z_BACK, BASE_ARGB);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_PT_POLY);
    ramp_flat(&hdr_cut, Z_CUT, CUT_VTX_ARGB, ramp_word(k1_now));
    pvr_list_finish();
}

/* Model of a cut at K1 index k: black where the code is kept, the base where it is cut. */
static void model_cut(uint32_t k, bool at_least) {
    uint32_t i;

    for (i = 0u; i < RAMP_PX; i++) {
        if (kept_by_level(k, code_of_pixel(i), at_least)) {
            model[i] = 0u;
        } else {
            model[i] = BASE_ARGB & RGB_MASK;
        }
    }
}

/* Whether code s shows kept (black) in got: its block's first pixel. */
static bool code_kept_in_got(uint32_t s) {
    const uint32_t x = (s % CODES_PER_ROW) * CODE_BLOCK;
    const uint32_t y = (s / CODES_PER_ROW) * CODE_BLOCK;

    return (got[y * RAMP_SIDE + x] & RGB_MASK) == 0u;
}

/* The first code got shows kept, or NO_CODE; holes counts cut codes above that one. */
static uint32_t cut_boundary(uint32_t *holes) {
    uint32_t first = NO_CODE;
    uint32_t s;

    *holes = 0u;
    for (s = 0u; s < S_CODES; s++) {
        const bool kept = code_kept_in_got(s);

        if (kept && first == NO_CODE) {
            first = s;
        }
        if (!kept && first != NO_CODE) {
            (*holes)++;
        }
    }
    return first;
}

/* Pixels of got that are neither black (kept) nor the base (cut). */
static uint32_t count_other(void) {
    uint32_t other = 0u;
    uint32_t i;

    for (i = 0u; i < RAMP_PX; i++) {
        const uint32_t px = got[i] & RGB_MASK;

        if (px != 0u && px != (BASE_ARGB & RGB_MASK)) {
            other++;
        }
    }
    return other;
}

/* Print one K1's cut against check 1's levels and against the formula. */
static void report_cut(const char *tag, uint32_t k) {
    uint32_t holes;
    uint32_t first;
    match_t ge;
    match_t gt;

    model_cut(k, true);
    ge = compare(0u);
    model_cut(k, false);
    gt = compare(0u);
    first = cut_boundary(&holes);
    printf("%s: ge_err=%lu gt_err=%lu other=%lu boundary cut=%lu level=%lu formula=%lu "
           "holes=%lu\n", tag, (unsigned long)ge.err, (unsigned long)gt.err,
           (unsigned long)count_other(), (unsigned long)first,
           (unsigned long)level_boundary(k), (unsigned long)formula_boundary(k),
           (unsigned long)holes);
}

/*
 * 3: the ramp as a bump cut-out in the punch-through list with the reference at 128, at every
 * K1 whose levels check 1 read. Pass is ge_err=0 for every K1 (kept exactly where the level is
 * at least the reference, as probe 12 found for palette alpha), other=0 and holes=0. The
 * boundary line gives the first kept code from the picture, from check 1's levels and from the
 * formula with 256 codes to a quarter turn; 256 means no code was kept.
 */
static void run_3_cut(void) {
    uint32_t k;

    for (k = 0u; k < K1_TRIES && chip_ok; k++) {
        char tag[24];

        if (!level_read[k]) {
            continue;
        }
        k1_now = K1_VALUES[k];
        snprintf(tag, sizeof(tag), "3 PT_BUMP K1=%lu", (unsigned long)k1_now);
        if (!run_scene(tag, queue_cut)) {
            return;
        }
        report_cut(tag, k);
        if (k == K1_MID_INDEX) {
            SAVE_SHOT(tag, "cut", queue_cut);
        }
    }
}

/* ---------------------------------------------------------------------------------------- */
/* 4 BUMP_EQUAL                                                                             */
/* ---------------------------------------------------------------------------------------- */

/*
 * The scene of check 4: a flat base, the bump cut-out nearer than it, then two adds with the
 * test "equal": one on the cut-out's plane (same corners), one on the base's.
 */
static void queue_equal(void) {
    const uint32_t word = ramp_word(k1_now);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    colour_flat(&hdr_backdrop, Z_BACK, BASE_ARGB);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_PT_POLY);
    if (slope_now) {
        ramp_sloped(&hdr_cut, word);
    } else {
        ramp_flat(&hdr_cut, Z_CUT, CUT_VTX_ARGB, word);
    }
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    if (slope_now) {
        colour_sloped(&hdr_add_equal, NEAR_ADD_ARGB);
    } else {
        colour_flat(&hdr_add_equal, Z_CUT, NEAR_ADD_ARGB);
    }
    colour_flat(&hdr_add_equal, Z_BACK, DEEP_ADD_ARGB);
    pvr_list_finish();
}

/* The colour of a kept texel (the near add on the black cut-out) and of a cut one. */
static uint32_t kept_rgb(void) {
    return NEAR_ADD_ARGB & RGB_MASK;
}

static uint32_t cut_rgb(void) {
    return (BASE_ARGB + DEEP_ADD_ARGB) & RGB_MASK;
}

/* Model of check 4's flat scene: the near add on kept codes, the deep add on cut ones. */
static void model_equal(uint32_t k) {
    uint32_t i;

    for (i = 0u; i < RAMP_PX; i++) {
        if (kept_by_level(k, code_of_pixel(i), true)) {
            model[i] = kept_rgb();
        } else {
            model[i] = cut_rgb();
        }
    }
}

/* Count the pixels of got that show the kept colour, the cut colour, or neither. */
static void count_equal(uint32_t *kept, uint32_t *cut, uint32_t *other) {
    uint32_t i;

    *kept = 0u;
    *cut = 0u;
    *other = 0u;
    for (i = 0u; i < RAMP_PX; i++) {
        const uint32_t px = got[i] & RGB_MASK;

        if (px == kept_rgb()) {
            (*kept)++;
        } else if (px == cut_rgb()) {
            (*cut)++;
        } else {
            (*other)++;
        }
    }
}

/*
 * 4: the bump cut-out at the middle K1 writes depth; the translucent adds with the test
 * "equal" use the same corners as their plane. FLAT pass is err=0 max_d=0: the near add lands
 * exactly on the kept codes and the deep add exactly where the cut-out was cut. SLOPED does the
 * same on a plane whose depth changes across the quad; pass is other=0 (every pixel kept or
 * cut), with the kept count printed to compare with FLAT.
 */
static void run_4_equal(void) {
    uint32_t kept;
    uint32_t cut;
    uint32_t other;
    match_t m;

    if (!level_read[K1_MID_INDEX]) {
        return;
    }
    k1_now = K1_VALUES[K1_MID_INDEX];
    slope_now = false;
    if (!run_scene("4 BUMP_EQUAL FLAT", queue_equal)) {
        return;
    }
    model_equal(K1_MID_INDEX);
    m = compare(0u);
    printf("4 BUMP_EQUAL FLAT: K1=%lu err=%lu/%lu max_d=%lu\n", (unsigned long)k1_now,
           (unsigned long)m.err, (unsigned long)RAMP_PX, (unsigned long)m.max_d);
    slope_now = true;
    if (!run_scene("4 BUMP_EQUAL SLOPED", queue_equal)) {
        return;
    }
    count_equal(&kept, &cut, &other);
    printf("4 BUMP_EQUAL SLOPED: kept=%lu cut=%lu other=%lu\n", (unsigned long)kept,
           (unsigned long)cut, (unsigned long)other);
    SAVE_SHOT("4 BUMP_EQUAL SLOPED", "equal-sloped", queue_equal);
    slope_now = false;
}

/* ---------------------------------------------------------------------------------------- */

/*
 * Run every check from the known-safe scenes to the new ones. The screen renders in 32-bit
 * colour so read-backs are exact. The punch-through reference is set through its core header;
 * it and the render format are put back only after the chip is known to be idle. No palette
 * is used, so the palette format is left alone.
 */
static void run_checks(void) {
    const uint32_t saved_cfg2 = PVR_GET(PVR_FB_CFG_2);
    const uint32_t saved_ref = hacc_punch_ref_get();

    if (sh4der_pvrx_wait_idle() != 0) {
        chip_fail("start");
        return;
    }
    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);
    hacc_punch_ref_set(CUT_REF);
    load_ramp();
    compile_headers();
    run_1_level();
    run_2_alpha();
    run_3_cut();
    run_4_equal();
    if (sh4der_pvrx_wait_idle() == 0) {
        PVR_SET(PVR_FB_CFG_2, saved_cfg2);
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

    vram_ramp = pvr_mem_malloc(RAMP_BYTES);
    if (vram_ramp) {
        run_checks();
    } else {
        printf(PROBE_NAME ": VRAM alloc FAILED\n");
    }

    sh4der_pvrx_wait_idle();
    print_ta_errors();
    if (vram_ramp) {
        pvr_mem_free(vram_ramp);
    }
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    vid_set_mode(DM_640x480, PM_RGB565);
    printf(PROBE_NAME ": clean exit\n");
    return 0;
}
