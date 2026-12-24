/*
 * HACC Effect: Zero-VRAM Canopy Lightshafts & Grounded Fog-Gas / Dust Fade.
 *
 * File: include/hacc/effects/volume/canopy_shafts.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * PURPOSE.
 *   Evaluates animated additive canopy lightshaft ribbons and soft grounded dust/fog-gas
 *   billboards using zero extra VRAM by reusing an existing soft-alpha 64x64 sprite texture.
 *   Designed for dense outdoor stages (v001a..v006a) with strict zero mid-frame stalls.
 *
 * OVERLAP.
 *   - Draws directly inside the main PVR_LIST_TR_POLY list with zero RTT barrier or readback.
 *   - Per-frame ribbon math is a few dozen SH-4 FMA/sincos ops before TA submission.
 *
 * BUDGET.
 *   - VRAM: 0 KiB when sharing a resident 64x64 soft sprite/mist texture.
 *   - Default shaft count: 5 ribbons (20 vertices total).
 */

#ifndef HACC_EFFECTS_CANOPY_SHAFTS_H
#define HACC_EFFECTS_CANOPY_SHAFTS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef _arch_dreamcast
#include <sh4zam/shz_scalar.h>
#include <sh4zam/shz_trig.h>
#include <dc/pvr.h>
#define hacc_cs_clampf_(x, lo, hi)      shz_clampf((x), (lo), (hi))
#define hacc_cs_lerpf_(a, b, t)         shz_lerpf((a), (b), (t))
#define hacc_cs_smoothstep_(x, e0, e1)  shz_smoothstepf((x), (e0), (e1))
#define hacc_cs_sinf_(x)                shz_sinf((x))
#define hacc_cs_invf_(x)                shz_invf((x))
#define hacc_cs_fmaf_(a, b, c)          shz_fmaf((a), (b), (c))
#else
static inline float hacc_cs_clampf_(float x, float lo, float hi) {
    if (x < lo) {
        return lo;
    }
    if (x > hi) {
        return hi;
    }
    return x;
}

static inline float hacc_cs_lerpf_(float a, float b, float t) {
    return a + (b - a) * t;
}

static inline float hacc_cs_smoothstep_(float x, float e0, float e1) {
    float span = e1 - e0;
    float t;

    if (span <= 1e-6f) {
        return (x >= e1) ? 1.0f : 0.0f;
    }
    t = hacc_cs_clampf_((x - e0) / span, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static inline float hacc_cs_sinf_(float x) {
    /* Bhaskara-style periodic approximation on [-pi, pi] for host tests only. */
    const float pi = 3.1415926535897932f;
    const float two_pi = 6.2831853071795865f;
    float a = x;
    float abs_a;
    float num;
    float den;

    while (a > pi) {
        a -= two_pi;
    }
    while (a < -pi) {
        a += two_pi;
    }
    abs_a = (a < 0.0f) ? -a : a;
    num = 16.0f * a * (pi - abs_a);
    den = 5.0f * pi * pi - 4.0f * abs_a * (pi - abs_a);
    return num / den;
}

static inline float hacc_cs_invf_(float x) {
    return 1.0f / x;
}

static inline float hacc_cs_fmaf_(float a, float b, float c) {
    return a * b + c;
}
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define HACC_CANOPY_DEFAULT_SHAFTS  5u
#define HACC_CANOPY_RGB_MASK        0x00FFFFFFu

/** \brief Tuning parameters for canopy lightshaft ribbons. */
typedef struct hacc_canopy_shaft_cfg {
    uint32_t count;
    uint32_t rgb;
    float alpha_base;
    float alpha_span;
    float min_vis;
    float scroll_rate;
    float sway_px;
    float slant_px;
    float top_half_w;
    float bot_half_w;
} hacc_canopy_shaft_cfg_t;

/** \brief Evaluated screen-space endpoints and vertex tint for one shaft ribbon. */
typedef struct hacc_canopy_shaft_ribbon {
    float top_x;
    float bot_x;
    float top_y;
    float bot_y;
    float u0;
    float u1;
    uint32_t top_argb;
    uint32_t bot_argb;
} hacc_canopy_shaft_ribbon_t;

/** \brief Fill default canopy lightshaft settings matching outdoor jungle lighting. */
static inline void hacc_canopy_shaft_defaults(hacc_canopy_shaft_cfg_t *out) {
    if (out == 0) {
        return;
    }
    out->count = HACC_CANOPY_DEFAULT_SHAFTS;
    out->rgb = 0xD4E69Eu;
    out->alpha_base = 0.28f;
    out->alpha_span = 0.16f;
    out->min_vis = 0.35f;
    out->scroll_rate = 0.08f;
    out->sway_px = 14.0f;
    out->slant_px = 110.0f;
    out->top_half_w = 24.0f;
    out->bot_half_w = 64.0f;
}

/** \brief Compute sun-alignment visibility multiplier in [min_vis, 1]. */
static inline float hacc_canopy_sun_vis(float sun_dot_fwd, float min_vis) {
    const float clamped_min = hacc_cs_clampf_(min_vis, 0.0f, 1.0f);
    const float t = hacc_cs_clampf_(hacc_cs_fmaf_(sun_dot_fwd, 0.5f, 0.5f), 0.0f, 1.0f);

    return hacc_cs_clampf_(hacc_cs_lerpf_(clamped_min, 1.0f, t), clamped_min, 1.0f);
}

/** \brief Evaluate one additive lightshaft ribbon at `time_s` for a viewport of `w x h`. */
static inline void hacc_canopy_shaft_eval(const hacc_canopy_shaft_cfg_t *cfg,
                                          uint32_t index,
                                          float time_s,
                                          float sun_vis,
                                          float view_w,
                                          float view_h,
                                          hacc_canopy_shaft_ribbon_t *out) {
    float step_x;
    float wave;
    float raw_a;
    uint32_t a8;
    float u0;

    if (cfg == 0 || out == 0 || cfg->count == 0u) {
        return;
    }
    step_x = view_w * hacc_cs_invf_((float)(cfg->count + 1u));
    wave = hacc_cs_sinf_(hacc_cs_fmaf_(time_s, 0.4f, (float)index * 1.3f));
    out->top_x = hacc_cs_fmaf_(step_x, (float)(index + 1u), wave * cfg->sway_px);
    out->bot_x = out->top_x + cfg->slant_px;
    out->top_y = -16.0f;
    out->bot_y = view_h * 0.72f;
    u0 = hacc_cs_fmaf_(time_s, cfg->scroll_rate, (float)index * 0.21f);
    out->u0 = u0;
    out->u1 = u0 + 0.65f;
    raw_a = hacc_cs_fmaf_(cfg->alpha_span, hacc_cs_fmaf_(wave, 0.5f, 0.5f), cfg->alpha_base);
    a8 = (uint32_t)hacc_cs_clampf_(hacc_cs_fmaf_(raw_a * sun_vis, 255.0f, 0.5f), 0.0f, 255.0f);
    out->top_argb = (a8 << 24) | (cfg->rgb & HACC_CANOPY_RGB_MASK);
    out->bot_argb = cfg->rgb & HACC_CANOPY_RGB_MASK;
}

/** \brief Compute soft grounded dust / fog-gas alpha combining distance and near-camera fade. */
static inline float hacc_canopy_gas_fade(float cam_dist_m,
                                         float near_fade_m,
                                         float far_fade_m,
                                         float base_alpha) {
    float near_w;
    float far_w;

    if (base_alpha <= 0.0f || far_fade_m <= near_fade_m) {
        return 0.0f;
    }
    near_w = hacc_cs_smoothstep_(cam_dist_m, 0.25f, near_fade_m);
    far_w = 1.0f - hacc_cs_smoothstep_(cam_dist_m, near_fade_m, far_fade_m);
    return hacc_cs_clampf_(base_alpha * near_w * far_w, 0.0f, 1.0f);
}

/** \brief Compute horizontal shaft slant in pixels from camera-space sun direction. */
static inline float hacc_canopy_shaft_slant_from_sun(float sun_view_x,
                                                     float sun_view_y,
                                                     float base_px) {
    const float mag = (sun_view_x < 0.0f ? -sun_view_x : sun_view_x)
                    + (sun_view_y < 0.0f ? -sun_view_y : sun_view_y);

    if (mag <= 1e-4f) {
        return 0.0f;
    }
    const float sy = (sun_view_y > 0.25f) ? sun_view_y : 0.25f;

    return hacc_cs_clampf_(-sun_view_x * hacc_cs_invf_(sy) * base_px,
                           -2.0f * base_px, 2.0f * base_px);
}

#ifdef _arch_dreamcast
/** \brief Compile an additive PVR2 header for zero-VRAM canopy lightshaft ribbons. */
static inline void hacc_canopy_shaft_build_cxt(pvr_poly_cxt_t *cxt,
                                               pvr_ptr_t shared_tex_vram,
                                               int tex_w,
                                               int tex_h,
                                               uint32_t pvr_txrfmt) {
    pvr_poly_cxt_txr(cxt, PVR_LIST_TR_POLY, pvr_txrfmt, tex_w, tex_h, shared_tex_vram,
                     PVR_FILTER_BILINEAR);
    cxt->gen.culling = PVR_CULLING_NONE;
    cxt->depth.comparison = PVR_DEPTHCMP_GEQUAL;
    cxt->depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt->blend.src = PVR_BLEND_SRCALPHA;
    cxt->blend.dst = PVR_BLEND_ONE;
    cxt->txr.env = PVR_TXRENV_MODULATEALPHA;
    cxt->txr.uv_clamp = PVR_UVCLAMP_V;
}

/** \brief Compile a translucent PVR2 header for grounded fog-gas / dust puffs. */
static inline void hacc_canopy_gas_build_cxt(pvr_poly_cxt_t *cxt,
                                             pvr_ptr_t shared_tex_vram,
                                             int tex_w,
                                             int tex_h,
                                             uint32_t pvr_txrfmt) {
    pvr_poly_cxt_txr(cxt, PVR_LIST_TR_POLY, pvr_txrfmt, tex_w, tex_h, shared_tex_vram,
                     PVR_FILTER_BILINEAR);
    cxt->gen.culling = PVR_CULLING_NONE;
    cxt->depth.comparison = PVR_DEPTHCMP_GEQUAL;
    cxt->depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt->blend.src = PVR_BLEND_SRCALPHA;
    cxt->blend.dst = PVR_BLEND_INVSRCALPHA;
    cxt->txr.env = PVR_TXRENV_MODULATEALPHA;
    cxt->txr.uv_clamp = PVR_UVCLAMP_UV;
}
#endif

#ifdef __cplusplus
}
#endif

#endif /* HACC_EFFECTS_CANOPY_SHAFTS_H */
