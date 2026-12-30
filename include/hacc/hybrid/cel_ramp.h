/*
 * HACC Hybrid (optional SH-4 helper): coloured toon ramp, looked up at every pixel.
 *
 * File: include/hacc/hybrid/cel_ramp.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * The ramp is a small texture and the light is its u coordinate. The chip blends the light
 * across the triangle, so the toon line runs where the light crosses the threshold and not
 * along triangle edges. It takes one pass and the polygon's one texture, so it suits the
 * plain-coloured parts of a model.
 *
 * Load a ramp with hacc_cel_ramp_bands, _split and _load. Draw with _compile_hdr's header and
 * vertices that carry u = hacc_cel_ramp_u, v = HACC_CEL_RAMP_V and the colours of _tint.
 */

#ifndef HACC_HYBRID_CEL_RAMP_H
#define HACC_HYBRID_CEL_RAMP_H

#include <stdint.h>
#include <sh4zam/shz_sh4zam.h>
#include "../core/types.h"
#include "cel_shade_vtx.h"

/* Size of the ramp texture. The chip's smallest height is 8, so every row is the same. */
#define HACC_CEL_RAMP_WIDTH     64u
#define HACC_CEL_RAMP_HEIGHT    8u
#define HACC_CEL_RAMP_TEXELS    (HACC_CEL_RAMP_WIDTH * HACC_CEL_RAMP_HEIGHT)
#define HACC_CEL_RAMP_BYTES     (HACC_CEL_RAMP_TEXELS * 2u)
#define HACC_CEL_RAMP_ROW_BYTES (HACC_CEL_RAMP_WIDTH * 2u)

/* The v coordinate of every vertex. */
#define HACC_CEL_RAMP_V         0.5f

#define HACC_CEL_RAMP_CHANNELS  3u
#define HACC_CEL_RAMP_CH_BITS   8u
#define HACC_CEL_RAMP_CH_MAX    255u

/* Where red, green and blue lie in a colour and in an RGB565 texel, and a texel's most. */
#define HACC_CEL_RAMP_R_SHIFT   16u
#define HACC_CEL_RAMP_G_SHIFT   8u
#define HACC_CEL_RAMP_B_SHIFT   0u
#define HACC_CEL_RAMP_R565      11u
#define HACC_CEL_RAMP_G565      5u
#define HACC_CEL_RAMP_B565      0u
#define HACC_CEL_RAMP_5BIT_MAX  31u
#define HACC_CEL_RAMP_6BIT_MAX  63u

/* A ramp's darkest value and the way up to its lightest, 0x00RRGGBB. All a tint needs. */
typedef struct hacc_cel_ramp_ends {
    uint32_t low_rgb;
    uint32_t rise_rgb;
} hacc_cel_ramp_ends_t;

/*
 * A ramp split into its texture and its two ends. The texture holds only the way from the
 * lowest to the highest value, at full range, so a dim ramp keeps its steps in RGB565. The
 * texels are free after the load. On the heap, use memalign(32, ...): malloc does not keep
 * the alignment.
 */
typedef struct hacc_cel_ramp {
    uint16_t texels[HACC_CEL_RAMP_TEXELS];
    hacc_cel_ramp_ends_t ends;
} __attribute__((aligned(32))) hacc_cel_ramp_t;

/* The vertex colours for a surface of one colour: pixel = texture * argb + oargb. */
typedef struct hacc_cel_ramp_tint {
    uint32_t argb;
    uint32_t oargb;
} hacc_cel_ramp_tint_t;

/* Blend from colour a to colour b. t runs from 0 to 1. */
static inline uint32_t hacc_cel_ramp_mix_(uint32_t a, uint32_t b, float t) {
    uint32_t out = 0u;
    uint32_t c;

    for (c = 0u; c < HACC_CEL_RAMP_CHANNELS; c++) {
        const uint32_t shift = c * HACC_CEL_RAMP_CH_BITS;
        const float from = (float)((a >> shift) & HACC_CEL_RAMP_CH_MAX);
        const float to = (float)((b >> shift) & HACC_CEL_RAMP_CH_MAX);

        out |= (uint32_t)(shz_lerpf(from, to, t) + 0.5f) << shift;
    }
    return out;
}

/* How far x has gone through a step of width soft centred on thr, from 0 to 1. */
static inline float hacc_cel_ramp_step_(float x, float thr, float soft_inv) {
    return shz_saturatef(shz_fmaf(x - thr, soft_inv, 0.5f));
}

/*
 * Fill a ramp from the three bands of a toon palette. The rim is not used. soft is the width
 * of each line as a part of the whole ramp; anything under one texel gives the sharpest line.
 * Thresholds are light values from 0 to 1. Keep each at least half a line away from 0 and 1,
 * or the ramp ends inside the line and never reaches the shadow or lit colour.
 */
static inline void hacc_cel_ramp_bands(uint32_t colours[HACC_CEL_RAMP_WIDTH],
                                       const hacc_cel_palette_t *pal,
                                       float soft) {
    const float texel = shz_invf((float)HACC_CEL_RAMP_WIDTH);
    const float soft_inv = shz_invf(shz_fmaxf(soft, texel));
    uint32_t i;

    for (i = 0u; i < HACC_CEL_RAMP_WIDTH; i++) {
        const float light = ((float)i + 0.5f) * texel;
        const float to_mid = hacc_cel_ramp_step_(light, pal->mid_thr, soft_inv);
        const float to_lit = hacc_cel_ramp_step_(light, pal->lit_thr, soft_inv);
        const uint32_t dark = hacc_cel_ramp_mix_(pal->shadow_rgb, pal->mid_rgb, to_mid);

        colours[i] = hacc_cel_ramp_mix_(dark, pal->lit_rgb, to_lit);
    }
}

/* The lowest and highest value of one channel along the ramp. */
static inline void hacc_cel_ramp_ends_(const uint32_t colours[HACC_CEL_RAMP_WIDTH],
                                       uint32_t shift,
                                       uint32_t *low,
                                       uint32_t *high) {
    uint32_t i;

    *low = HACC_CEL_RAMP_CH_MAX;
    *high = 0u;
    for (i = 0u; i < HACC_CEL_RAMP_WIDTH; i++) {
        const uint32_t value = (colours[i] >> shift) & HACC_CEL_RAMP_CH_MAX;

        if (value < *low) {
            *low = value;
        }
        if (value > *high) {
            *high = value;
        }
    }
}

/* Write one channel of the first row, stretched so low is 0 and high is the channel's most. */
static inline void hacc_cel_ramp_channel_(hacc_cel_ramp_t *ramp,
                                          const uint32_t colours[HACC_CEL_RAMP_WIDTH],
                                          uint32_t shift,
                                          uint32_t texel_shift,
                                          uint32_t texel_max) {
    uint32_t low;
    uint32_t high;
    uint32_t i;

    hacc_cel_ramp_ends_(colours, shift, &low, &high);
    ramp->ends.low_rgb |= low << shift;
    ramp->ends.rise_rgb |= (high - low) << shift;
    if (high == low) {
        return;
    }
    for (i = 0u; i < HACC_CEL_RAMP_WIDTH; i++) {
        const uint32_t above = ((colours[i] >> shift) & HACC_CEL_RAMP_CH_MAX) - low;
        const uint32_t level = (above * texel_max + (high - low) / 2u) / (high - low);

        ramp->texels[i] |= (uint16_t)(level << texel_shift);
    }
}

/*
 * Split a ramp of 0x00RRGGBB colours into its texture and its two ends. colours[i] is the
 * colour at light (i + 0.5) / HACC_CEL_RAMP_WIDTH. Call when the ramp changes.
 */
static inline void hacc_cel_ramp_split(hacc_cel_ramp_t *ramp,
                                       const uint32_t colours[HACC_CEL_RAMP_WIDTH]) {
    uint32_t i;

    ramp->ends.low_rgb = 0u;
    ramp->ends.rise_rgb = 0u;
    shz_memset8(ramp->texels, 0u, HACC_CEL_RAMP_ROW_BYTES);
    hacc_cel_ramp_channel_(ramp, colours, HACC_CEL_RAMP_R_SHIFT, HACC_CEL_RAMP_R565,
                           HACC_CEL_RAMP_5BIT_MAX);
    hacc_cel_ramp_channel_(ramp, colours, HACC_CEL_RAMP_G_SHIFT, HACC_CEL_RAMP_G565,
                           HACC_CEL_RAMP_6BIT_MAX);
    hacc_cel_ramp_channel_(ramp, colours, HACC_CEL_RAMP_B_SHIFT, HACC_CEL_RAMP_B565,
                           HACC_CEL_RAMP_5BIT_MAX);
    for (i = 1u; i < HACC_CEL_RAMP_HEIGHT; i++) {
        shz_memcpy128(&ramp->texels[i * HACC_CEL_RAMP_WIDTH], ramp->texels,
                      HACC_CEL_RAMP_ROW_BYTES);
    }
}

/*
 * The vertex colours that draw the ramp on a surface of colour base_rgb (0x00RRGGBB).
 * Work it out once for each colour of the model, not for each vertex.
 */
static inline hacc_cel_ramp_tint_t hacc_cel_ramp_tint(const hacc_cel_ramp_ends_t *ends,
                                                      uint32_t base_rgb) {
    const hacc_cel_ramp_tint_t tint = {
        HACC_COL_BLACK | hacc_cel_mul_rgb_(ends->rise_rgb, base_rgb),
        hacc_cel_mul_rgb_(ends->low_rgb, base_rgb)
    };

    return tint;
}

/*
 * The oargb of a vertex that a second light reaches as well. oargb is the tint's, and
 * added_rgb (0x00RRGGBB) is what that light adds to the finished colour there, so multiply it
 * by the surface colour first if the surface should tint it. It goes on top of the ramp in
 * the same pass. The chip blends it from vertex to vertex, without a line.
 */
static inline uint32_t hacc_cel_ramp_add(uint32_t oargb, uint32_t added_rgb) {
    return hacc_cel_add_rgb_(oargb, added_rgb);
}

/*
 * The u coordinate of a vertex: the light on it. normal and to_light are unit vectors in one
 * space. Leave a value below 0 as it is: the chip blends it across the triangle first and
 * stops at the ramp's end afterwards, so the line stays in its right place.
 */
static inline float hacc_cel_ramp_u(shz_vec3_t normal, shz_vec3_t to_light) {
    return shz_vec3_dot(normal, to_light);
}

#ifdef _arch_dreamcast
#include <kos.h>

/*
 * Copy the ramp's texture to tex, HACC_CEL_RAMP_BYTES of video memory. For loading, not play:
 * never write a texture that a frame still being drawn uses.
 */
static inline void hacc_cel_ramp_load(const hacc_cel_ramp_t *ramp, pvr_ptr_t tex) {
    pvr_txr_load(ramp->texels, tex, HACC_CEL_RAMP_BYTES);
}

/*
 * Build the opaque header that draws the ramp in tex: bilinear, clamped, with the offset.
 * culling is one of the PVR_CULLING_ values, to fit the way round the model's strips go.
 */
static inline void hacc_cel_ramp_compile_hdr(pvr_poly_hdr_t *hdr,
                                             pvr_ptr_t tex,
                                             pvr_cull_mode_t culling) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED,
                     (int)HACC_CEL_RAMP_WIDTH, (int)HACC_CEL_RAMP_HEIGHT, tex,
                     PVR_FILTER_BILINEAR);
    cxt.gen.specular = true;
    cxt.gen.culling = culling;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_compile(hdr, &cxt);
}
#endif

#endif
