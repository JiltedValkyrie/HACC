/*
 * Probe 08 (Parallax Shells): hardware checks for stacked punch-through layers that are cut
 * by a height map (docs/research/08-parallax-mapping.md, open points 1 and 3).
 * A: Does vertex alpha times palette alpha give 16 distinct punch-through thresholds?
 * B: Do 16 stacked point-filtered punch-through layers in one tile render correctly, and
 *    what do they cost?
 *
 * File: probes/08_parallax_shells/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <kos.h>
#include <sh4zam/shz_mem.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_sqsend.h"
#ifdef HACC_NETSHOT_PREFIX
#include "sh4der_netload.h"
#endif
#include "hacc/core/sq.h"
#include "hacc/math/lut_pal.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/* Screen width, and the size of the test tile drawn in its top-left corner. */
#define FB_W            640u
#define TILE_W          32u
#define TILE_H          32u
#define TILE_PX         (TILE_W * TILE_H)

/* Bytes read back from the framebuffer: the top TILE_H rows at 4 bytes per pixel. */
#define FB_DL_BYTES     (TILE_H * FB_W * 4u)
#define DMA_TIMEOUT_US  2000000u

/* PVR_RENDER_ADDR keeps the framebuffer offset in its low 23 bits. */
#define FB_OFFSET_MASK  0x007fffffu

/* Base of video memory in the 32-bit access area. */
#define VRAM_32_BASE    0x05000000u

/* PVR_FB_CFG_2 pixel format for a 32-bit render output. */
#define CFG2_ARGB8888   0x00000006u

#define VBUF_BYTES      (512u * 1024u)
#define NS_PER_US_PROBE 1000u

/*
 * Room in the chip's per-tile polygon lists. Each quad is one 4-vertex strip, which takes
 * one entry in the list of every tile it touches, and a list block also needs one entry for
 * its link to the next block. Test B puts 16 punch-through quads in one tile, so that list
 * gets 32-entry blocks: 16 quads and the link fit in the first block and no tile has to
 * take a spare block. The opaque list holds one quad a tile. Three spare-block groups are
 * still allocated, because with none the chip drops polygons without counting an error.
 */
#define OPB_OVERFLOW    3

/* Palette banks: bank 1 holds the alpha ramp of test A, bank 2 the height alphas. */
#define BANK_RAMP       1u
#define BANK_HEIGHT     2u
#define PAL_ENTRIES     256u

/* Each alpha value of the ramp texture covers this many texels. */
#define RAMP_TEXELS     4u
#define RAMP_SHIFT      2u

/* Number of shells, which is also the number of height levels and vertex alpha levels. */
#define SHELL_COUNT     16u
#define ALL_HEIGHTS     0xffffu

/* In the height texture one height level is 2 texels wide and one colour class 2 high. */
#define HEIGHT_SHIFT    1u
#define CLASS_SHIFT     1u
#define CLASS_BITS      4u

/*
 * The punch-through reference, and the palette alpha of each height level. The chip tests
 * the product of palette alpha and vertex alpha against the reference, so the vertex alpha
 * that puts the cut at palette alpha t is about 256 * (reference + 1) / (t + 1). With the
 * reference at 63 the 16 vertex alphas run from 233 down to 65, far enough apart that
 * neighbouring levels cannot share a value. Height level h has palette alpha 75 + 12 * h,
 * and the cut of shell k is aimed at 70 + 12 * k, about half way between levels k - 1 and k.
 */
#define PT_REF          63u
#define HEIGHT_ALPHA_0  75u
#define HEIGHT_ALPHA_UP 12u
#define CUT_ALPHA_0     70u
#define PRODUCT_SHIFT   8u
#define PRODUCT_TARGET  ((PT_REF + 1u) << PRODUCT_SHIFT)

/* Colour channels of one ARGB8888 pixel. */
#define ALPHA_SHIFT     24u
#define RED_SHIFT       16u
#define GREEN_SHIFT     8u
#define CHANNEL_MASK    0xffu
#define RGB_WHITE       0x00ffffffu
#define RGB_RED         0x00ff0000u
#define RGB_GREEN       0x0000ff00u
#define RGB_BLUE        0x000000ffu
#define ARGB_BLACK      0xff000000u

/*
 * A channel at or over this value counts as drawn. A drawn pixel is blended with an alpha
 * of at least the reference, so a full channel reads 63 or more; an untouched one reads 0.
 */
#define ON_MIN          0x10u

/* Depths: the black backdrop is furthest, shell 0 is the deepest shell, shell 15 nearest. */
#define Z_BACKDROP      1.0f
#define Z_SHELL_0       2.0f
#define Z_SHELL_STEP    0.5f

/* Test B draws the stack twice; each render carries some bits of the shell number. */
#define COLOUR_SET_LOW  0u
#define COLOUR_SET_HIGH 1u
#define SHELL_BIT_0     1u
#define SHELL_BIT_1     2u
#define SHELL_BIT_2     4u
#define SHELL_BIT_3     8u

/* What one vertex alpha level of test A drew. */
typedef struct level_result {
    /* Lowest palette alpha that was drawn, or PAL_ENTRIES when nothing was. */
    uint32_t threshold;
    /* Bit h is set when every texel of height level h was drawn. */
    uint32_t height_mask;
    /* Texels that break the rule "drawn exactly when alpha is at or over the threshold". */
    uint32_t holes;
    /* Texels that changed but stayed under ON_MIN. */
    uint32_t faint;
    /* Texels that differ from the SH-4 model. */
    uint32_t model_err;
    /* Green channel read back at the threshold alpha. */
    uint32_t value;
} level_result_t;

static uint32_t fb_rows[TILE_H * FB_W] __attribute__((aligned(32)));
static uint32_t tile_a[TILE_PX];
static uint32_t tile_b[TILE_PX];

static uint8_t ram_ramp8[TILE_PX] __attribute__((aligned(32)));
static uint8_t ram_height8[TILE_PX] __attribute__((aligned(32)));

static uint32_t pal_ramp[PAL_ENTRIES];
static uint32_t pal_height[PAL_ENTRIES];
static uint32_t level_alpha[SHELL_COUNT];

static pvr_ptr_t      vram_ramp8;
static pvr_ptr_t      vram_height8;
static pvr_poly_hdr_t hdr_backdrop;
static pvr_poly_hdr_t hdr_ramp;
static pvr_poly_hdr_t hdr_height;

/* False once a wait for the chip or a read-back has failed; no further test is drawn. */
static bool chip_ok = true;

/* Palette alpha of height level h. */
static uint32_t height_alpha(uint32_t h) {
    return HEIGHT_ALPHA_0 + HEIGHT_ALPHA_UP * h;
}

/*
 * SH-4 model of the punch-through test, the rule SH4DER-PVR fitted to its own runs: a texel
 * with alpha t under vertex alpha a is drawn when ((t + 1) * (a + 1)) >> 8 is over the
 * reference.
 */
static bool model_pass(uint32_t t, uint32_t a) {
    return (((t + 1u) * (a + 1u)) >> PRODUCT_SHIFT) > PT_REF;
}

/* Lowest palette alpha the model draws under vertex alpha a, or PAL_ENTRIES if none. */
static uint32_t model_threshold(uint32_t a) {
    uint32_t t;

    for (t = 0u; t < PAL_ENTRIES; t++) {
        if (model_pass(t, a)) {
            return t;
        }
    }
    return PAL_ENTRIES;
}

/* Height levels the model draws under vertex alpha a, one bit per level. */
static uint32_t model_height_mask(uint32_t a) {
    uint32_t h;
    uint32_t mask = 0u;

    for (h = 0u; h < SHELL_COUNT; h++) {
        if (model_pass(height_alpha(h), a)) {
            mask |= 1u << h;
        }
    }
    return mask;
}

/* Nearest shell the model draws over a texel of palette alpha t, or -1 if none. */
static int32_t model_top_shell(uint32_t t) {
    int32_t k;

    for (k = (int32_t)SHELL_COUNT - 1; k >= 0; k--) {
        if (model_pass(t, level_alpha[k])) {
            return k;
        }
    }
    return -1;
}

static uint32_t pixel_red(uint32_t argb) {
    return (argb >> RED_SHIFT) & CHANNEL_MASK;
}

static uint32_t pixel_green(uint32_t argb) {
    return (argb >> GREEN_SHIFT) & CHANNEL_MASK;
}

static uint32_t pixel_blue(uint32_t argb) {
    return argb & CHANNEL_MASK;
}

/* Sum of the chip's polygon-list error counts since the program started. */
static uint32_t ta_error_sum(void) {
    sh4der_pvrx_ta_t ta_now;
    uint32_t i;
    uint32_t sum = 0u;

    sh4der_pvrx_ta_errors(&ta_now);
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        sum += ta_now.n[i];
    }
    return sum;
}

/* Copy the top-left tile of the framebuffer into dst. Returns false if the read fails. */
static bool read_fb_tile32(uint32_t *dst) {
    const uint32_t sof = PVR_GET(PVR_RENDER_ADDR) & FB_OFFSET_MASK;
    const pvr_ptr_t fb = (pvr_ptr_t)(uintptr_t)(VRAM_32_BASE | sof);
    uint32_t y;

    if (sh4der_pvrx_vram_download(fb_rows, fb, FB_DL_BYTES, SH4DER_PVRX_AREA_32,
                                  SH4DER_PVRX_END_POLL, DMA_TIMEOUT_US) != 0) {
        chip_ok = false;
        return false;
    }
    for (y = 0u; y < TILE_H; y++) {
        shz_memcpy4(&dst[y * TILE_W], &fb_rows[y * FB_W], TILE_W * sizeof(uint32_t));
    }
    return true;
}

/*
 * End the open scene and wait until the chip has drawn it. gpu_us, if not NULL, receives the
 * chip's render time. Returns false when the wait fails or times out.
 */
static bool finish_scene(uint32_t *gpu_us) {
    pvr_stats_t st;

    sh4der_pvrx_scene_finish();
    if (sh4der_pvrx_wait_idle() != 0) {
        chip_ok = false;
        return false;
    }
    if (gpu_us && pvr_get_stats(&st) == 0) {
        *gpu_us = (uint32_t)(st.rnd_last_time / NS_PER_US_PROBE);
    }
    return true;
}

/* Draw one quad over the test tile at depth z, showing the whole texture in one colour. */
static void tile_rect(const pvr_poly_hdr_t *hdr, float z, uint32_t argb) {
    hacc_sq_rect(hdr, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, z,
                 0.0f, 0.0f, 1.0f, 1.0f, argb, argb);
}

/* Build the header of the opaque black quad that every test draws behind its layers. */
static void compile_backdrop_hdr(void) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    pvr_poly_compile(&hdr_backdrop, &cxt);
}

/*
 * Build a punch-through header for the 8-bit index texture tex read through palette bank.
 * The texture is point-filtered, and its colour and alpha are both multiplied by the vertex
 * colour, so the alpha the chip tests is palette alpha times vertex alpha. The blend is the
 * usual source alpha one: with a plain overwrite the chip also writes the pixels that fail.
 */
static void compile_shell_hdr(pvr_poly_hdr_t *hdr, uint32_t bank, pvr_ptr_t tex) {
    pvr_poly_cxt_t cxt;
    const int fmt = PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_TWIDDLED | PVR_TXRFMT_8BPP_PAL((int)bank);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_PT_POLY, fmt, (int)TILE_W, (int)TILE_H, tex,
                     PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
    cxt.txr.env = PVR_TXRENV_MODULATEALPHA;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.blend.src = PVR_BLEND_SRCALPHA;
    cxt.blend.dst = PVR_BLEND_INVSRCALPHA;
    cxt.depth.comparison = PVR_DEPTHCMP_GEQUAL;
    cxt.depth.write = PVR_DEPTHWRITE_ENABLE;
    pvr_poly_compile(hdr, &cxt);
}

/* Fill the vertex alpha of each shell, so that shell k cuts just under height level k. */
static void init_level_alphas(void) {
    uint32_t k;

    for (k = 0u; k < SHELL_COUNT; k++) {
        const uint32_t cut = CUT_ALPHA_0 + HEIGHT_ALPHA_UP * k;

        level_alpha[k] = (PRODUCT_TARGET + (cut >> 1)) / cut - 1u;
    }
}

/*
 * Build the two index textures and their palettes. The ramp texture holds every index from
 * 0 to 255 on four texels, and its palette gives index i the alpha i. The height texture
 * holds a colour class in the high four bits and a height level in the low four; its
 * palette gives every index the alpha of its height level. Both palettes are white, so the
 * colour read back comes from the vertex colour alone.
 */
static void init_textures(void) {
    uint32_t x;
    uint32_t y;
    uint32_t i;

    for (y = 0u; y < TILE_H; y++) {
        for (x = 0u; x < TILE_W; x++) {
            const uint32_t texel = y * TILE_W + x;
            const uint32_t level = x >> HEIGHT_SHIFT;
            const uint32_t colour_class = y >> CLASS_SHIFT;

            ram_ramp8[texel] = (uint8_t)(texel >> RAMP_SHIFT);
            ram_height8[texel] = (uint8_t)((colour_class << CLASS_BITS) | level);
        }
    }
    pvr_txr_load_ex(ram_ramp8, vram_ramp8, TILE_W, TILE_H, PVR_TXRLOAD_8BPP);
    pvr_txr_load_ex(ram_height8, vram_height8, TILE_W, TILE_H, PVR_TXRLOAD_8BPP);

    for (i = 0u; i < PAL_ENTRIES; i++) {
        const uint32_t level = i & (SHELL_COUNT - 1u);

        pal_ramp[i] = (i << ALPHA_SHIFT) | RGB_WHITE;
        pal_height[i] = (height_alpha(level) << ALPHA_SHIFT) | RGB_WHITE;
    }
    hacc_lut_upload_bank(BANK_RAMP, pal_ramp);
    hacc_lut_upload_bank(BANK_HEIGHT, pal_height);
}

/* Draw the ramp texture once in the punch-through list under vertex alpha a, into tile_a. */
static bool render_ramp_level(uint32_t a) {
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    tile_rect(&hdr_backdrop, Z_BACKDROP, ARGB_BLACK);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_PT_POLY);
    tile_rect(&hdr_ramp, Z_SHELL_0, (a << ALPHA_SHIFT) | RGB_WHITE);
    pvr_list_finish();
    if (!finish_scene(NULL)) {
        return false;
    }
    return read_fb_tile32(tile_a);
}

/*
 * Count, for each palette alpha, how many of its texels were drawn in tile_a. Also counts
 * the faint texels and the texels that differ from the model under vertex alpha a.
 */
static void count_ramp_texels(uint32_t a, uint8_t drawn[PAL_ENTRIES], level_result_t *res) {
    uint32_t i;

    for (i = 0u; i < PAL_ENTRIES; i++) {
        drawn[i] = 0u;
    }
    for (i = 0u; i < TILE_PX; i++) {
        const uint32_t t = ram_ramp8[i];
        const uint32_t g = pixel_green(tile_a[i]);
        const bool on = g >= ON_MIN;

        if (on) {
            drawn[t]++;
        } else if (g != 0u) {
            res->faint++;
        }
        if (on != model_pass(t, a)) {
            res->model_err++;
        }
    }
}

/* Work out the threshold, the holes and the height mask of one level from drawn[]. */
static void summarise_level(const uint8_t drawn[PAL_ENTRIES], level_result_t *res) {
    uint32_t t;
    uint32_t h;

    res->threshold = PAL_ENTRIES;
    for (t = 0u; t < PAL_ENTRIES; t++) {
        if (drawn[t] != 0u) {
            res->threshold = t;
            break;
        }
    }
    for (t = 0u; t < PAL_ENTRIES; t++) {
        if (t < res->threshold) {
            res->holes += drawn[t];
        } else {
            res->holes += RAMP_TEXELS - drawn[t];
        }
    }
    for (h = 0u; h < SHELL_COUNT; h++) {
        if (drawn[height_alpha(h)] == RAMP_TEXELS) {
            res->height_mask |= 1u << h;
        }
    }
    if (res->threshold < PAL_ENTRIES) {
        res->value = pixel_green(tile_a[res->threshold << RAMP_SHIFT]);
    }
}

/* Render and measure vertex alpha level k of test A. Returns false if the chip failed. */
static bool measure_level(uint32_t k, level_result_t *res) {
    uint8_t drawn[PAL_ENTRIES];
    const uint32_t a = level_alpha[k];

    res->threshold = PAL_ENTRIES;
    res->height_mask = 0u;
    res->holes = 0u;
    res->faint = 0u;
    res->model_err = 0u;
    res->value = 0u;
    if (!render_ramp_level(a)) {
        return false;
    }
    count_ramp_texels(a, drawn, res);
    summarise_level(drawn, res);
    printf("  A k=%2lu a=%3lu thr=%3lu(model %3lu) heights=%04lx(model %04lx) "
           "holes=%lu faint=%lu v=%02lx\n",
           (unsigned long)k, (unsigned long)a,
           (unsigned long)res->threshold, (unsigned long)model_threshold(a),
           (unsigned long)res->height_mask, (unsigned long)model_height_mask(a),
           (unsigned long)res->holes, (unsigned long)res->faint,
           (unsigned long)res->value);
    return true;
}

/* True when none of the first count thresholds equals value. */
static bool threshold_is_new(const uint32_t *thresholds, uint32_t count, uint32_t value) {
    uint32_t i;

    for (i = 0u; i < count; i++) {
        if (thresholds[i] == value) {
            return false;
        }
    }
    return true;
}

/*
 * A: draw a texture whose palette alpha runs 0..255 in the punch-through list at 16 vertex
 * alphas, and find the lowest palette alpha each one draws. It proves that one palette and
 * 16 vertex alphas give 16 different height cuts. Pass: distinct=16/16 and ideal=16/16
 * (level k draws height levels k and up, and nothing below). model_err counts texels that
 * differ from the fitted product rule; it tells whether that rule holds for 8-bit alpha,
 * and does not decide the pass.
 */
static void run_a_thresholds(void) {
    uint32_t thresholds[SHELL_COUNT];
    level_result_t res;
    uint32_t k;
    uint32_t distinct = 0u;
    uint32_t ideal = 0u;
    uint32_t holes = 0u;
    uint32_t faint = 0u;
    uint32_t model_err = 0u;

    for (k = 0u; k < SHELL_COUNT; k++) {
        if (!measure_level(k, &res)) {
            printf("A PT_THRESHOLDS: chip wait or read-back FAILED at level %lu\n",
                   (unsigned long)k);
            return;
        }
        thresholds[k] = res.threshold;
        if (res.threshold < PAL_ENTRIES && threshold_is_new(thresholds, k, res.threshold)) {
            distinct++;
        }
        if (res.height_mask == ((ALL_HEIGHTS << k) & ALL_HEIGHTS)) {
            ideal++;
        }
        holes += res.holes;
        faint += res.faint;
        model_err += res.model_err;
    }
    printf("A PT_THRESHOLDS: ref=%lu distinct=%lu/16 ideal=%lu/16 model_err=%lu/16384 "
           "holes=%lu faint=%lu\n",
           (unsigned long)PT_REF, (unsigned long)distinct, (unsigned long)ideal,
           (unsigned long)model_err, (unsigned long)holes, (unsigned long)faint);
}

/*
 * Colour of shell k in one of the two renders of test B. The low set puts bits 0, 1 and 2
 * of k in red, green and blue. The high set puts bit 3 in red and always lights green, so a
 * pixel no shell reached can be told from shell 0.
 */
static uint32_t shell_argb(uint32_t k, uint32_t colour_set) {
    uint32_t argb = level_alpha[k] << ALPHA_SHIFT;

    if (colour_set == COLOUR_SET_HIGH) {
        argb |= RGB_GREEN;
        if (k & SHELL_BIT_3) {
            argb |= RGB_RED;
        }
        return argb;
    }
    if (k & SHELL_BIT_0) {
        argb |= RGB_RED;
    }
    if (k & SHELL_BIT_1) {
        argb |= RGB_GREEN;
    }
    if (k & SHELL_BIT_2) {
        argb |= RGB_BLUE;
    }
    return argb;
}

/*
 * Draw the first shells shells of the stack over the test tile, nearest first, and wait for
 * the chip. Sending the nearest first means a chip that ignored depth would show the
 * deepest shell everywhere. gpu_us receives the render time.
 */
static bool render_shell_stack(uint32_t shells, uint32_t colour_set, uint32_t *gpu_us) {
    uint32_t n;

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    tile_rect(&hdr_backdrop, Z_BACKDROP, ARGB_BLACK);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_PT_POLY);
    for (n = shells; n > 0u; n--) {
        const uint32_t k = n - 1u;

        tile_rect(&hdr_height, Z_SHELL_0 + Z_SHELL_STEP * (float)k, shell_argb(k, colour_set));
    }
    pvr_list_finish();
    return finish_scene(gpu_us);
}

/* Shell number shown at texel i of the two read-backs, or -1 where no shell was drawn. */
static int32_t decode_shell(uint32_t i) {
    int32_t k = 0;

    if (pixel_green(tile_b[i]) < ON_MIN) {
        return -1;
    }
    if (pixel_red(tile_a[i]) >= ON_MIN) {
        k |= (int32_t)SHELL_BIT_0;
    }
    if (pixel_green(tile_a[i]) >= ON_MIN) {
        k |= (int32_t)SHELL_BIT_1;
    }
    if (pixel_blue(tile_a[i]) >= ON_MIN) {
        k |= (int32_t)SHELL_BIT_2;
    }
    if (pixel_red(tile_b[i]) >= ON_MIN) {
        k |= (int32_t)SHELL_BIT_3;
    }
    return k;
}

/*
 * Compare the shell shown on every texel with the model and with the ideal result, where a
 * texel of height level h shows shell h. Prints the first few texels that differ.
 */
static void check_shell_stack(uint32_t *err, uint32_t *ideal, uint32_t *undrawn) {
    uint32_t i;
    uint32_t printed = 0u;

    for (i = 0u; i < TILE_PX; i++) {
        const uint32_t level = ram_height8[i] & (SHELL_COUNT - 1u);
        const int32_t want = model_top_shell(height_alpha(level));
        const int32_t got = decode_shell(i);

        if (got < 0) {
            (*undrawn)++;
        }
        if (got == (int32_t)level) {
            (*ideal)++;
        }
        if (got != want) {
            if (printed < 4u) {
                printf("  B diff (%lu,%lu) got=%ld want=%ld\n",
                       (unsigned long)(i % TILE_W), (unsigned long)(i / TILE_W),
                       (long)got, (long)want);
                printed++;
            }
            (*err)++;
        }
    }
}

/*
 * B: stack all 16 shells on the one tile, point-filtered, and read back which shell each
 * texel shows. It proves that 16 punch-through layers in a tile render without a hang or a
 * dropped polygon, and that the nearest shell that passes the test wins. Pass: ideal=1024,
 * err=0, undrawn=0 and ta_new=0. us16 is the chip's time for a render with 16 shells (two
 * renders), us1 the same scene with one shell; both include drawing the rest of the screen.
 */
static void run_b_shell_stack(void) {
    const uint32_t ta_before = ta_error_sum();
    uint32_t us_low = 0u;
    uint32_t us_high = 0u;
    uint32_t us_one = 0u;
    uint32_t err = 0u;
    uint32_t ideal = 0u;
    uint32_t undrawn = 0u;

    if (!render_shell_stack(SHELL_COUNT, COLOUR_SET_LOW, &us_low) || !read_fb_tile32(tile_a)) {
        printf("B SHELLS16: chip wait or read-back FAILED in render 1\n");
        return;
    }
#ifdef HACC_NETSHOT_PREFIX
    sh4der_netshot("shells");
#endif
    if (!render_shell_stack(SHELL_COUNT, COLOUR_SET_HIGH, &us_high) ||
        !read_fb_tile32(tile_b)) {
        printf("B SHELLS16: chip wait or read-back FAILED in render 2\n");
        return;
    }
    if (!render_shell_stack(1u, COLOUR_SET_HIGH, &us_one)) {
        printf("B SHELLS16: chip wait FAILED in the one-shell render\n");
        return;
    }
    check_shell_stack(&err, &ideal, &undrawn);
    printf("B SHELLS16: ideal=%lu/1024 err=%lu/1024 undrawn=%lu us16=%lu/%lu us1=%lu "
           "ta_new=%lu\n",
           (unsigned long)ideal, (unsigned long)err, (unsigned long)undrawn,
           (unsigned long)us_low, (unsigned long)us_high, (unsigned long)us_one,
           (unsigned long)(ta_error_sum() - ta_before));
}

/* Set the punch-through reference and print what the register reads back. */
static void set_alpha_ref(void) {
    PVR_SET(PVR_PT_ALPHA_REF, PT_REF);
    printf("probe08_parallax_shells: alpha ref wrote=%02lx read=%02lx\n",
           (unsigned long)PT_REF, (unsigned long)(PVR_GET(PVR_PT_ALPHA_REF) & CHANNEL_MASK));
}

int main(void) {
    pvr_init_params_t params = {
        { PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_0, PVR_BINSIZE_0, PVR_BINSIZE_32 },
        VBUF_BYTES, 0, 0, 0, OPB_OVERFLOW, 0
    };
    sh4der_pvrx_ta_t ta_now;
    uint32_t saved_cfg2;
    uint32_t saved_ref;
    uint32_t i;

    sh4der_reset_install();
    vid_set_mode(DM_640x480, PM_RGB0888);
    if (pvr_init(&params) != 0) {
        printf("probe08_parallax_shells: pvr_init FAILED\n");
        vid_set_mode(DM_640x480, PM_RGB565);
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(0.0f, 0.0f, 0.0f);
#ifdef HACC_NETSHOT_PREFIX
    sh4der_netshot_files(HACC_NETSHOT_PREFIX);
#endif

    vram_ramp8 = pvr_mem_malloc(TILE_PX);
    vram_height8 = pvr_mem_malloc(TILE_PX);
    if (!vram_ramp8 || !vram_height8) {
        printf("probe08_parallax_shells: VRAM alloc FAILED\n");
        goto cleanup;
    }

    saved_cfg2 = PVR_GET(PVR_FB_CFG_2);
    saved_ref = PVR_GET(PVR_PT_ALPHA_REF);
    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);
    set_alpha_ref();
    init_level_alphas();
    init_textures();
    compile_backdrop_hdr();
    compile_shell_hdr(&hdr_ramp, BANK_RAMP, vram_ramp8);
    compile_shell_hdr(&hdr_height, BANK_HEIGHT, vram_height8);

    run_a_thresholds();
    if (chip_ok) {
        run_b_shell_stack();
    }

    /* If this is not the value written, something reset the reference between renders. */
    printf("probe08_parallax_shells: alpha ref after tests=%02lx\n",
           (unsigned long)(PVR_GET(PVR_PT_ALPHA_REF) & CHANNEL_MASK));
    PVR_SET(PVR_PT_ALPHA_REF, saved_ref);
    PVR_SET(PVR_FB_CFG_2, saved_cfg2);

cleanup:
    sh4der_pvrx_wait_idle();
    sh4der_pvrx_ta_errors(&ta_now);
    printf("probe08_parallax_shells: ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", sh4der_pvrx_ta_opb_switches());

    if (vram_height8) {
        pvr_mem_free(vram_height8);
    }
    if (vram_ramp8) {
        pvr_mem_free(vram_ramp8);
    }
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    vid_set_mode(DM_640x480, PM_RGB565);
    printf("probe08_parallax_shells: clean exit\n");
    return 0;
}
