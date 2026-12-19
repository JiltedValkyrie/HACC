/*
 * HACC Math: 4-bank 256-entry PAL8BPP LUTs (divide, sqrt, pow2, ACES tonemap, cel ramp).
 *
 * File: include/hacc/math/lut_pal.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_MATH_LUT_PAL_H
#define HACC_MATH_LUT_PAL_H

#include <stdbool.h>
#include <stdint.h>

/* Entries in one palette bank, and the number of banks a PAL8BPP texture can pick from. */
#define HACC_LUT_SIZE        256u
#define HACC_LUT_BANK_COUNT  4u
#define HACC_LUT_BANK_MASK   (HACC_LUT_BANK_COUNT - 1u)

/* Largest value of one 8-bit colour channel. */
#define HACC_LUT_CHANNEL_MAX 255u

/* Opaque alpha in an ARGB8888 palette entry. */
#define HACC_LUT_ALPHA_OPAQUE 0xff000000u

/* Fewest bands a cel ramp can have. */
#define HACC_LUT_CEL_BANDS_MIN 2u

/* Coefficients of the ACES filmic curve fit: x(ax + b) / (x(cx + d) + e). */
#define HACC_LUT_ACES_A 2.51f
#define HACC_LUT_ACES_B 0.03f
#define HACC_LUT_ACES_C 2.43f
#define HACC_LUT_ACES_D 0.59f
#define HACC_LUT_ACES_E 0.14f

static inline uint32_t hacc_lut_clamp255_(uint32_t v) {
    if (v > HACC_LUT_CHANNEL_MAX) {
        return HACC_LUT_CHANNEL_MAX;
    }
    return v;
}

/* Pack v, clamped to 0..255, into an opaque grey ARGB8888 palette entry. */
static inline uint32_t hacc_lut_pack_gray_(uint32_t v) {
    const uint32_t c = hacc_lut_clamp255_(v);

    return HACC_LUT_ALPHA_OPAQUE | (c << 16) | (c << 8) | c;
}

/*
 * Fill a reciprocal table for dividing by a texture: out[b] = clamp(round(num_scale / b)),
 * and out[0] = 255.
 */
static inline void hacc_lut_fill_recip(uint32_t out[HACC_LUT_SIZE], uint32_t num_scale) {
    uint32_t i;

    out[0] = hacc_lut_pack_gray_(HACC_LUT_CHANNEL_MAX);
    for (i = 1u; i < HACC_LUT_SIZE; i++) {
        out[i] = hacc_lut_pack_gray_((num_scale + (i >> 1)) / i);
    }
}

/*
 * Fill a square-root table: out[x] = floor(sqrt(x * 255)), which is sqrt(x / 255) * 255
 * rounded down. Integer only: a binary search finds the largest root whose square fits.
 */
static inline void hacc_lut_fill_sqrt(uint32_t out[HACC_LUT_SIZE]) {
    uint32_t i;

    for (i = 0u; i < HACC_LUT_SIZE; i++) {
        const uint32_t target = i * HACC_LUT_CHANNEL_MAX;
        uint32_t lo = 0u;
        uint32_t hi = HACC_LUT_CHANNEL_MAX;

        while (lo < hi) {
            const uint32_t mid = (lo + hi + 1u) >> 1;

            if (mid * mid <= target) {
                lo = mid;
            } else {
                hi = mid - 1u;
            }
        }
        out[i] = hacc_lut_pack_gray_(lo);
    }
}

/* Fill a square (gamma 2.0) table: out[x] = round(x * x / 255). */
static inline void hacc_lut_fill_pow2(uint32_t out[HACC_LUT_SIZE]) {
    uint32_t i;

    for (i = 0u; i < HACC_LUT_SIZE; i++) {
        out[i] = hacc_lut_pack_gray_((i * i + HACC_LUT_CHANNEL_MAX / 2u) / HACC_LUT_CHANNEL_MAX);
    }
}

/* Fill an ACES filmic tone-map table. Index and result both cover 0..1 as 0..255. */
static inline void hacc_lut_fill_aces(uint32_t out[HACC_LUT_SIZE]) {
    uint32_t i;

    for (i = 0u; i < HACC_LUT_SIZE; i++) {
        const float x = (float)i * (1.0f / (float)HACC_LUT_CHANNEL_MAX);
        const float num = x * (HACC_LUT_ACES_A * x + HACC_LUT_ACES_B);
        const float den = x * (HACC_LUT_ACES_C * x + HACC_LUT_ACES_D) + HACC_LUT_ACES_E;
        const float y = num / den;
        uint32_t q;

        if (y <= 0.0f) {
            q = 0u;
        } else if (y >= 1.0f) {
            q = HACC_LUT_CHANNEL_MAX;
        } else {
            q = (uint32_t)(y * (float)HACC_LUT_CHANNEL_MAX + 0.5f);
        }
        out[i] = hacc_lut_pack_gray_(q);
    }
}

/*
 * Fill a cel-shading ramp that cuts 0..255 into flat bands, from black up to white. Fewer
 * than 2 bands is treated as 2.
 */
static inline void hacc_lut_fill_cel(uint32_t out[HACC_LUT_SIZE], uint32_t bands) {
    uint32_t i;
    uint32_t n = bands;

    if (n < HACC_LUT_CEL_BANDS_MIN) {
        n = HACC_LUT_CEL_BANDS_MIN;
    }
    for (i = 0u; i < HACC_LUT_SIZE; i++) {
        const uint32_t step = (i * n) >> 8;
        const uint32_t val = (step * HACC_LUT_CHANNEL_MAX) / (n - 1u);

        out[i] = hacc_lut_pack_gray_(val);
    }
}

#ifdef _arch_dreamcast
#include <kos.h>
#include "../core/palette_format.h"

/*
 * Write a table of ARGB8888 entries into palette bank 0..3 (higher bank numbers wrap),
 * packed in the palette format the chip holds now. The format is not changed: under the
 * default ARGB4444 each channel of the table keeps its top 4 bits.
 */
static inline void hacc_lut_write_bank(uint32_t bank, const uint32_t tbl[HACC_LUT_SIZE]) {
    uint32_t i;
    const uint32_t base = (bank & HACC_LUT_BANK_MASK) * HACC_LUT_SIZE;
    const hacc_palette_format_t fmt = hacc_palette_format_get();

    for (i = 0u; i < HACC_LUT_SIZE; i++) {
        pvr_set_pal_entry(base + i, hacc_palette_pack_as(fmt, tbl[i]));
    }
}

/*
 * Set the palette format to ARGB8888 for the whole frame (through hacc_palette_format_set),
 * then write a table into palette bank 0..3 with full 8-bit channels. For programs whose
 * lookup tables need 8 bits; call it only while the chip is idle, as the format rule says.
 */
static inline void hacc_lut_upload_bank(uint32_t bank, const uint32_t tbl[HACC_LUT_SIZE]) {
    hacc_palette_format_set(HACC_PALETTE_ARGB8888);
    hacc_lut_write_bank(bank, tbl);
}

/*
 * Compile a header that draws the twiddled 8-bit index texture idx_tex (tw x th) through
 * palette bank 0..3. src and dst are the blend factors; they apply only in the translucent
 * list.
 */
static inline void hacc_lut_compile_hdr(pvr_poly_hdr_t *hdr,
                                        pvr_list_t list,
                                        uint32_t bank,
                                        int tw,
                                        int th,
                                        pvr_ptr_t idx_tex,
                                        pvr_blend_mode_t src,
                                        pvr_blend_mode_t dst) {
    pvr_poly_cxt_t cxt;
    const int fmt = PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_TWIDDLED |
                    PVR_TXRFMT_8BPP_PAL((int)(bank & HACC_LUT_BANK_MASK));

    pvr_poly_cxt_txr(&cxt, list, fmt, tw, th, idx_tex, PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    if (list == PVR_LIST_TR_POLY) {
        cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = src;
        cxt.blend.dst = dst;
    }
    pvr_poly_compile(hdr, &cxt);
}
#endif

#endif
