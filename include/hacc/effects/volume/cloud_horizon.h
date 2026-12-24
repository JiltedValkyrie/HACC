/*
 * HACC Effect: Volumetric HALO/C-130 Cloud Sea & Concentric Horizon Skirt Blend.
 *
 * File: include/hacc/effects/volume/cloud_horizon.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * PURPOSE.
 *   Pairs with vol_cloud.h (96x64 async RTT, 12 KiB RGB565) and concentric horizon skirt rings
 *   to hide flat cloud/ground deck edges during high-altitude flight and skydives without
 *   blocking the SH-4 mid-frame.
 *
 * OVERLAP.
 *   - The cloud RTT is kicked asynchronously at end-of-render (1 frame retained lag) so the
 *     SH-4 runs next-frame simulation while Holly shades the 96x64 volumetric pass.
 *   - Zero mid-frame synchronous waits; skirt bands draw in the main PVR_LIST_TR_POLY pass.
 *
 * BUDGET.
 *   - VRAM: 12 KiB for a standalone 96x64 RGB565 cloud RTT (128x64 stride = 16 KiB worst case),
 *     or 0 KiB when reusing an existing cloud/mist target.
 *   - Fits inside tight cutscene headroom (507 KiB free C-130 exterior, 797 KiB free skydive).
 */

#ifndef HACC_EFFECTS_CLOUD_HORIZON_H
#define HACC_EFFECTS_CLOUD_HORIZON_H

#include <stdbool.h>
#include <stdint.h>

#ifdef _arch_dreamcast
#include <sh4zam/shz_scalar.h>
#include <sh4zam/shz_trig.h>
#include <dc/pvr.h>
#define hacc_ch_clampf_(x, lo, hi)      shz_clampf((x), (lo), (hi))
#define hacc_ch_fminf_(a, b)            shz_fminf((a), (b))
#define hacc_ch_fmaxf_(a, b)            shz_fmaxf((a), (b))
#define hacc_ch_fabsf_(x)               shz_fabsf((x))
#define hacc_ch_lerpf_(a, b, t)         shz_lerpf((a), (b), (t))
#define hacc_ch_smoothstep_(x, e0, e1)  shz_smoothstepf((x), (e0), (e1))
#define hacc_ch_invf_(x)                shz_invf((x))
#define hacc_ch_fmaf_(a, b, c)          shz_fmaf((a), (b), (c))
#else
static inline float hacc_ch_fminf_(float a, float b) {
    return (a < b) ? a : b;
}

static inline float hacc_ch_fmaxf_(float a, float b) {
    return (a > b) ? a : b;
}

static inline float hacc_ch_fabsf_(float x) {
    return (x < 0.0f) ? -x : x;
}

static inline float hacc_ch_clampf_(float x, float lo, float hi) {
    if (x < lo) {
        return lo;
    }
    if (x > hi) {
        return hi;
    }
    return x;
}

static inline float hacc_ch_lerpf_(float a, float b, float t) {
    return a + (b - a) * t;
}

static inline float hacc_ch_smoothstep_(float x, float e0, float e1) {
    float span = e1 - e0;
    float t;

    if (span <= 1e-6f) {
        return (x >= e1) ? 1.0f : 0.0f;
    }
    t = hacc_ch_clampf_((x - e0) / span, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static inline float hacc_ch_invf_(float x) {
    return 1.0f / x;
}

static inline float hacc_ch_fmaf_(float a, float b, float c) {
    return a * b + c;
}
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define HACC_CLOUD_HORIZON_RTT_W        96u
#define HACC_CLOUD_HORIZON_RTT_H        64u
#define HACC_CLOUD_HORIZON_STRIDE_W     128u
#define HACC_CLOUD_HORIZON_RTT_BYTES \
    (HACC_CLOUD_HORIZON_STRIDE_W * HACC_CLOUD_HORIZON_RTT_H * 2u)
#define HACC_CLOUD_HORIZON_SKIRT_RINGS  3u
#define HACC_CLOUD_HORIZON_RGB_MASK     0x00FFFFFFu

/** \brief High-altitude atmosphere preset. */
typedef enum hacc_cloud_horizon_preset {
    HACC_CLOUD_HORIZON_C130_NIGHT = 0,
    HACC_CLOUD_HORIZON_SUNRISE,
    HACC_CLOUD_HORIZON_HALO_OVERCAST,
    HACC_CLOUD_HORIZON_PRESET_COUNT
} hacc_cloud_horizon_preset_t;

/** \brief Async RTT and concentric horizon skirt parameters. */
typedef struct hacc_cloud_horizon_cfg {
    uint32_t sky_rgb;
    uint32_t haze_rgb;
    float deck_y_m;
    float fade_inner_m;
    float fade_outer_m;
    float fog_near_m;
    float fog_far_m;
    float skirt_alpha_max;
    float skirt_y_low_m;
    float skirt_y_high_m;
} hacc_cloud_horizon_cfg_t;

/** \brief Overlap and VRAM plan for the cloud horizon pass. */
typedef struct hacc_cloud_horizon_plan {
    uint16_t rtt_w;
    uint16_t rtt_h;
    uint32_t vram_bytes;
    uint8_t skirt_rings;
    bool async_kick;
    bool one_frame_lag;
    bool sync_wait_midframe;
} hacc_cloud_horizon_plan_t;

/** \brief Fill default configuration for a named high-altitude preset. */
static inline void hacc_cloud_horizon_preset_cfg(hacc_cloud_horizon_preset_t preset,
                                                 hacc_cloud_horizon_cfg_t *out) {
    if (out == 0) {
        return;
    }
    switch (preset) {
    case HACC_CLOUD_HORIZON_SUNRISE:
        out->sky_rgb = 0xE6B982u;
        out->haze_rgb = 0xD8B07Cu;
        out->deck_y_m = 20.0f;
        out->fade_inner_m = 120.0f;
        out->fade_outer_m = 260.0f;
        out->fog_near_m = 45.0f;
        out->fog_far_m = 420.0f;
        out->skirt_alpha_max = 0.85f;
        out->skirt_y_low_m = -10.0f;
        out->skirt_y_high_m = 16.0f;
        break;
    case HACC_CLOUD_HORIZON_HALO_OVERCAST:
        out->sky_rgb = 0xB8C2A8u;
        out->haze_rgb = 0xC2CCB4u;
        out->deck_y_m = 36.45f;
        out->fade_inner_m = 80.0f;
        out->fade_outer_m = 210.0f;
        out->fog_near_m = 35.0f;
        out->fog_far_m = 210.0f;
        out->skirt_alpha_max = 0.92f;
        out->skirt_y_low_m = -8.0f;
        out->skirt_y_high_m = 14.0f;
        break;
    case HACC_CLOUD_HORIZON_C130_NIGHT:
    default:
        out->sky_rgb = 0x1F2C36u;
        out->haze_rgb = 0x283640u;
        out->deck_y_m = 12.0f;
        out->fade_inner_m = 90.0f;
        out->fade_outer_m = 220.0f;
        out->fog_near_m = 40.0f;
        out->fog_far_m = 260.0f;
        out->skirt_alpha_max = 0.80f;
        out->skirt_y_low_m = -8.0f;
        out->skirt_y_high_m = 12.0f;
        break;
    }
}

/** \brief Compute the non-blocking RTT plan; returns false if VRAM budget is too small. */
static inline bool hacc_cloud_horizon_make_plan(uint32_t free_vram_bytes,
                                                bool reuse_existing_rtt,
                                                hacc_cloud_horizon_plan_t *out) {
    const uint32_t need = reuse_existing_rtt ? 0u : HACC_CLOUD_HORIZON_RTT_BYTES;

    if (out == 0) {
        return false;
    }
    out->rtt_w = HACC_CLOUD_HORIZON_RTT_W;
    out->rtt_h = HACC_CLOUD_HORIZON_RTT_H;
    out->vram_bytes = need;
    out->skirt_rings = HACC_CLOUD_HORIZON_SKIRT_RINGS;
    out->async_kick = true;
    out->one_frame_lag = true;
    out->sync_wait_midframe = false;
    return free_vram_bytes >= need;
}

/** \brief Smooth radial perimeter alpha (1 inside fade_inner_m, 0 outside fade_outer_m). */
static inline float hacc_cloud_horizon_edge_alpha(const hacc_cloud_horizon_cfg_t *cfg,
                                                  float radial_dist_m) {
    if (cfg == 0) {
        return 0.0f;
    }
    if (radial_dist_m <= cfg->fade_inner_m) {
        return 1.0f;
    }
    if (radial_dist_m >= cfg->fade_outer_m) {
        return 0.0f;
    }
    return 1.0f - hacc_ch_smoothstep_(radial_dist_m, cfg->fade_inner_m, cfg->fade_outer_m);
}

/** \brief Horizon skirt band opacity modulated by camera pitch and altitude over the deck. */
static inline float hacc_cloud_horizon_skirt_alpha(const hacc_cloud_horizon_cfg_t *cfg,
                                                   float cam_eye_y_m,
                                                   float cam_pitch_rad,
                                                   uint32_t ring_index) {
    float level_bias;
    float alt_weight;
    float ring_scale;

    if (cfg == 0 || ring_index >= HACC_CLOUD_HORIZON_SKIRT_RINGS) {
        return 0.0f;
    }
    level_bias = 1.0f - hacc_ch_smoothstep_(hacc_ch_fabsf_(cam_pitch_rad), 0.15f, 1.15f);
    alt_weight = hacc_ch_smoothstep_(cam_eye_y_m - cfg->deck_y_m, -12.0f, 36.0f);
    ring_scale = 0.55f + 0.225f * (float)ring_index;
    return hacc_ch_clampf_(cfg->skirt_alpha_max * (0.35f + 0.65f * level_bias)
                           * (0.45f + 0.55f * alt_weight) * ring_scale,
                           0.0f, 1.0f);
}

/** \brief Pack horizon haze colour with floating-point alpha in [0, 1]. */
static inline uint32_t hacc_cloud_horizon_pack_argb(uint32_t rgb, float alpha) {
    const uint32_t a8 = (uint32_t)hacc_ch_clampf_(hacc_ch_fmaf_(alpha, 255.0f, 0.5f),
                                                  0.0f, 255.0f);

    return (a8 << 24) | (rgb & HACC_CLOUD_HORIZON_RGB_MASK);
}

/** \brief Linear fog mix factor in [0, 1] between cfg->fog_near_m and cfg->fog_far_m. */
static inline float hacc_cloud_horizon_fog_mix(const hacc_cloud_horizon_cfg_t *cfg,
                                               float dist_m) {
    if (cfg == 0 || cfg->fog_far_m <= cfg->fog_near_m) {
        return 0.0f;
    }
    return hacc_ch_smoothstep_(dist_m, cfg->fog_near_m, cfg->fog_far_m);
}

#ifdef _arch_dreamcast
/** \brief Compile a translucent PVR2 header for a vertical-clamped horizon skirt ring. */
static inline void hacc_cloud_horizon_build_cxt(pvr_poly_cxt_t *cxt,
                                                pvr_ptr_t tex_vram,
                                                int tex_w,
                                                int tex_h,
                                                uint32_t pvr_txrfmt) {
    pvr_poly_cxt_txr(cxt, PVR_LIST_TR_POLY, pvr_txrfmt, tex_w, tex_h, tex_vram,
                     PVR_FILTER_BILINEAR);
    cxt->gen.culling = PVR_CULLING_NONE;
    cxt->depth.comparison = PVR_DEPTHCMP_GEQUAL;
    cxt->depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt->blend.src = PVR_BLEND_SRCALPHA;
    cxt->blend.dst = PVR_BLEND_INVSRCALPHA;
    cxt->txr.env = PVR_TXRENV_MODULATEALPHA;
    cxt->txr.uv_clamp = PVR_UVCLAMP_V;
}
#endif

#ifdef __cplusplus
}
#endif

#endif /* HACC_EFFECTS_CLOUD_HORIZON_H */
