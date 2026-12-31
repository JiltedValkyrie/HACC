/*
 * The PVR samples a colour ramp using the interpolated light level as the u coordinate.
 * This leaves the band boundaries free to cross triangles. The ramp occupies the polygon's
 * only texture slot, so use it on surfaces with a solid base colour.
 *
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_HYBRID_CEL_RAMP_H
#define HACC_HYBRID_CEL_RAMP_H

#include <stdint.h>
#include <sh4zam/shz_sh4zam.h>
#include "../core/types.h"
#include "cel_shade_vtx.h"

/* The PVR requires at least eight texture rows. Each row holds the same ramp. */
#define HACC_CEL_RAMP_WIDTH     64u
#define HACC_CEL_RAMP_HEIGHT    8u
#define HACC_CEL_RAMP_TEXELS    (HACC_CEL_RAMP_WIDTH * HACC_CEL_RAMP_HEIGHT)
#define HACC_CEL_RAMP_BYTES     (HACC_CEL_RAMP_TEXELS * 2u)
#define HACC_CEL_RAMP_ROW_BYTES (HACC_CEL_RAMP_WIDTH * 2u)

/* Sample the centre of the texture vertically. */
#define HACC_CEL_RAMP_V         0.5f

#define HACC_CEL_RAMP_CHANNELS  3u
#define HACC_CEL_RAMP_CH_BITS   8u
#define HACC_CEL_RAMP_CH_MAX    255u

/* Channel offsets and limits for 0x00RRGGBB colours and RGB565 texels. */
#define HACC_CEL_RAMP_R_SHIFT   16u
#define HACC_CEL_RAMP_G_SHIFT   8u
#define HACC_CEL_RAMP_B_SHIFT   0u
#define HACC_CEL_RAMP_R565      11u
#define HACC_CEL_RAMP_G565      5u
#define HACC_CEL_RAMP_B565      0u
#define HACC_CEL_RAMP_5BIT_MAX  31u
#define HACC_CEL_RAMP_6BIT_MAX  63u

/* Per-channel minimum and range, each packed as 0x00RRGGBB. */
typedef struct hacc_cel_ramp_ends {
    uint32_t low_rgb;
    uint32_t rise_rgb;
} hacc_cel_ramp_ends_t;

/*
 * Each channel spans its full RGB565 range to preserve small differences in dim colours.
 * Use memalign(32, sizeof(hacc_cel_ramp_t)) for heap allocation. After upload, only
 * the channel minima and ranges are needed to calculate new tints.
 */
typedef struct hacc_cel_ramp {
    uint16_t texels[HACC_CEL_RAMP_TEXELS];
    hacc_cel_ramp_ends_t ends;
} __attribute__((aligned(32))) hacc_cel_ramp_t;

/* The PVR multiplies the texture by argb, then adds oargb. */
typedef struct hacc_cel_ramp_tint {
    uint32_t argb;
    uint32_t oargb;
} hacc_cel_ramp_tint_t;

/* Interpolate RGB channels from a to b for t in [0, 1]. */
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

/* Return the blend weight at x. The transition is centred on thr. */
static inline float hacc_cel_ramp_step_(float x, float thr, float soft_inv) {
    return shz_saturatef(shz_fmaf(x - thr, soft_inv, 0.5f));
}

/*
 * Build three colour bands without rim lighting. Thresholds and soft use the [0, 1]
 * light scale. Each transition spans max(soft, 1/64), centred on its threshold.
 * For pure shadow and highlight texels, keep the outer transitions between the
 * first and last texel centres (1/128 and 127/128).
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

/* Find the minimum and maximum of one channel across the ramp. */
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

/* Scale one channel to its RGB565 range. A constant channel uses the offset alone. */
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
 * Convert 0x00RRGGBB samples to RGB565 texels and tint parameters when the ramp changes.
 * Sample i represents the light level (i + 0.5) / HACC_CEL_RAMP_WIDTH.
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

/* Calculate both vertex colours once per surface colour (0x00RRGGBB). */
static inline hacc_cel_ramp_tint_t hacc_cel_ramp_tint(const hacc_cel_ramp_ends_t *ends,
                                                      uint32_t base_rgb) {
    const hacc_cel_ramp_tint_t tint = {
        HACC_COL_BLACK | hacc_cel_mul_rgb_(ends->rise_rgb, base_rgb),
        hacc_cel_mul_rgb_(ends->low_rgb, base_rgb)
    };

    return tint;
}

/*
 * Add a second light to the tint's offset, saturating each channel at 255.
 * The PVR interpolates added_rgb (0x00RRGGBB) without applying the ramp. Multiply
 * the contribution by the surface colour first if the material should tint it.
 */
static inline uint32_t hacc_cel_ramp_add(uint32_t oargb, uint32_t added_rgb) {
    return hacc_cel_add_rgb_(oargb, added_rgb);
}

/*
 * Return the signed light level for two unit vectors in the same coordinate space.
 * The PVR clamps u after interpolation. Clamping negative values at vertices would
 * shift band boundaries on triangles that cross the light terminator.
 */
static inline float hacc_cel_ramp_u(shz_vec3_t normal, shz_vec3_t to_light) {
    return shz_vec3_dot(normal, to_light);
}

#ifdef _arch_dreamcast
#include <kos.h>

/*
 * Upload HACC_CEL_RAMP_BYTES to tex during loading. Wait for the PVR to finish
 * sampling the previous texture before reusing its memory.
 */
static inline void hacc_cel_ramp_load(const hacc_cel_ramp_t *ramp, pvr_ptr_t tex) {
    pvr_txr_load(ramp->texels, tex, HACC_CEL_RAMP_BYTES);
}

/*
 * Compile an opaque, bilinear ramp with clamped UVs and additive vertex colour.
 * Choose a PVR_CULLING_* mode that matches the mesh's strip winding.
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
