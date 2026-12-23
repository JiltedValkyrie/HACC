/*
 * HACC Effect: Non-Blocking PS2 Post-Process Coordinator (%r0 / ACC2 / %r2..%r5).
 *
 * File: include/hacc/effects/post/ps2_post_chain.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * PURPOSE.
 *   Unifies the MGS3 Dreamcast post-process stack into one VRAM-budgeted, overlap-safe plan
 *   that composes existing HACC modules without duplicating them:
 *     - Async retained bloom (bloom_retained.h, 82.1 KiB VRAM when enabled).
 *     - Hardware ISP depth-gated DoF (dof_depth.h, 0 KiB when sharing bloom RTT).
 *     - Dual-bank PAL8BPP thermal / NVG visor (tac_thermal.h, 8 KiB grain tile).
 *     - Lightweight UV-wobble shimmer / refraction offset evaluator.
 *     - Radial vignette vertex-alpha helper for a single combined overlay quad.
 *     - PVR-072-safe exposure/grade split (gain <= 1 folds into multiply/oargb; gain > 1
 *       emits one untextured boost pass x * (1 + c); zero PAL8BPP LUT reads on raster RTTs).
 *
 * OVERLAP RULE.
 *   Every RTT pass is scheduled in the asynchronous end-of-render phase with 1-frame lag so
 *   the SH-4 never waits synchronously mid-frame (`sync_waits_midframe == 0u`).
 */

#ifndef HACC_EFFECTS_PS2_POST_CHAIN_H
#define HACC_EFFECTS_PS2_POST_CHAIN_H

#include <stdbool.h>
#include <stdint.h>

#ifdef _arch_dreamcast
#include <sh4zam/shz_scalar.h>
#include <sh4zam/shz_trig.h>
#define hacc_pp_clampf_(x, lo, hi)      shz_clampf((x), (lo), (hi))
#define hacc_pp_smoothstep_(x, e0, e1)  shz_smoothstepf((x), (e0), (e1))
#define hacc_pp_sincos_(a, s, c)        do { \
                                            const shz_sincos_t sc_ = shz_sincosf((a)); \
                                            *(s) = sc_.sin; \
                                            *(c) = sc_.cos; \
                                        } while (0)
#define hacc_pp_fmaf_(a, b, c)          shz_fmaf((a), (b), (c))
#else
static inline float hacc_pp_clampf_(float x, float lo, float hi) {
    if (x < lo) {
        return lo;
    }
    if (x > hi) {
        return hi;
    }
    return x;
}

static inline float hacc_pp_smoothstep_(float x, float e0, float e1) {
    float span = e1 - e0;
    float t;

    if (span <= 1e-6f) {
        return (x >= e1) ? 1.0f : 0.0f;
    }
    t = hacc_pp_clampf_((x - e0) / span, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static inline float hacc_pp_sin_host_(float x) {
    const float pi = 3.1415926535897932f;
    const float two_pi = 6.2831853071795865f;
    float a = x;
    float abs_a;

    while (a > pi) {
        a -= two_pi;
    }
    while (a < -pi) {
        a += two_pi;
    }
    abs_a = (a < 0.0f) ? -a : a;
    return (16.0f * a * (pi - abs_a)) / (5.0f * pi * pi - 4.0f * abs_a * (pi - abs_a));
}

static inline void hacc_pp_sincos_(float a, float *s, float *c) {
    const float half_pi = 1.5707963267948966f;

    *s = hacc_pp_sin_host_(a);
    *c = hacc_pp_sin_host_(a + half_pi);
}

static inline float hacc_pp_fmaf_(float a, float b, float c) {
    return a * b + c;
}
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Estimated VRAM footprints in bytes for optional passes. */
#define HACC_PS2_POST_BLOOM_VRAM_BYTES    84032u
#define HACC_PS2_POST_DOF_OWN_VRAM_BYTES  16384u
#define HACC_PS2_POST_VISOR_VRAM_BYTES     8192u
#define HACC_PS2_POST_SHIMMER_VRAM_BYTES  32768u

/* Pass enable bits for hacc_ps2_post_plan(). */
#define HACC_PS2_POST_FLAG_BLOOM     (1u << 0)
#define HACC_PS2_POST_FLAG_DOF       (1u << 1)
#define HACC_PS2_POST_FLAG_VISOR     (1u << 2)
#define HACC_PS2_POST_FLAG_SHIMMER   (1u << 3)
#define HACC_PS2_POST_FLAG_VIGNETTE  (1u << 4)
#define HACC_PS2_POST_FLAG_GRAIN     (1u << 5)

/** \brief Evaluated non-blocking post-process pass plan and budget summary. */
typedef struct hacc_ps2_post_plan {
    uint32_t active_flags;
    uint32_t vram_bytes;
    uint32_t sync_waits_midframe;
    bool bloom_async_retained;
    bool dof_shares_bloom_rtt;
    bool pal8_rtt_lut_allowed;
} hacc_ps2_post_plan_t;

/** \brief PVR-072-safe exposure split into multiply gain [0..1] and boost factor [0..1]. */
typedef struct hacc_ps2_grade_split {
    float multiply_gain;
    float boost_add;
    bool needs_boost_layer;
} hacc_ps2_grade_split_t;

/** \brief Build a VRAM-gated, strictly non-blocking post-process plan. */
static inline void hacc_ps2_post_plan(uint32_t requested_flags,
                                      uint32_t free_vram_bytes,
                                      uint32_t reserve_vram_bytes,
                                      hacc_ps2_post_plan_t *out) {
    uint32_t usable = 0u;
    uint32_t used = 0u;
    uint32_t active = 0u;

    if (out == 0) {
        return;
    }
    if (free_vram_bytes > reserve_vram_bytes) {
        usable = free_vram_bytes - reserve_vram_bytes;
    }
    out->bloom_async_retained = false;
    out->dof_shares_bloom_rtt = false;
    out->pal8_rtt_lut_allowed = false;
    out->sync_waits_midframe = 0u;

    if ((requested_flags & HACC_PS2_POST_FLAG_BLOOM) != 0u
        && used + HACC_PS2_POST_BLOOM_VRAM_BYTES <= usable) {
        used += HACC_PS2_POST_BLOOM_VRAM_BYTES;
        active |= HACC_PS2_POST_FLAG_BLOOM;
        out->bloom_async_retained = true;
    }
    if ((requested_flags & HACC_PS2_POST_FLAG_DOF) != 0u) {
        if ((active & HACC_PS2_POST_FLAG_BLOOM) != 0u) {
            active |= HACC_PS2_POST_FLAG_DOF;
            out->dof_shares_bloom_rtt = true;
        } else if (used + HACC_PS2_POST_DOF_OWN_VRAM_BYTES <= usable) {
            used += HACC_PS2_POST_DOF_OWN_VRAM_BYTES;
            active |= HACC_PS2_POST_FLAG_DOF;
        }
    }
    if ((requested_flags & HACC_PS2_POST_FLAG_VISOR) != 0u
        && used + HACC_PS2_POST_VISOR_VRAM_BYTES <= usable) {
        used += HACC_PS2_POST_VISOR_VRAM_BYTES;
        active |= HACC_PS2_POST_FLAG_VISOR;
    }
    if ((requested_flags & HACC_PS2_POST_FLAG_SHIMMER) != 0u
        && used + HACC_PS2_POST_SHIMMER_VRAM_BYTES <= usable) {
        used += HACC_PS2_POST_SHIMMER_VRAM_BYTES;
        active |= HACC_PS2_POST_FLAG_SHIMMER;
    }
    if ((requested_flags & HACC_PS2_POST_FLAG_VIGNETTE) != 0u) {
        active |= HACC_PS2_POST_FLAG_VIGNETTE;
    }
    if ((requested_flags & HACC_PS2_POST_FLAG_GRAIN) != 0u) {
        active |= HACC_PS2_POST_FLAG_GRAIN;
    }
    out->active_flags = active;
    out->vram_bytes = used;
}

/** \brief Split exposure [0..2] into PVR2 multiply gain [0..1] + optional boost x*(1+c). */
static inline void hacc_ps2_grade_from_exposure(float exposure, hacc_ps2_grade_split_t *out) {
    float clamped;

    if (out == 0) {
        return;
    }
    clamped = hacc_pp_clampf_(exposure, 0.0f, 2.0f);
    if (clamped <= 1.0f) {
        out->multiply_gain = clamped;
        out->boost_add = 0.0f;
        out->needs_boost_layer = false;
    } else {
        out->multiply_gain = 1.0f;
        out->boost_add = hacc_pp_clampf_(clamped - 1.0f, 0.0f, 1.0f);
        out->needs_boost_layer = out->boost_add > 0.001f;
    }
}

/** \brief Compute UV wobble offset for heat haze, water refraction, or scope shimmer. */
static inline void hacc_ps2_shimmer_uv_offset(float u,
                                              float v,
                                              float time_s,
                                              float amp_uv,
                                              float freq,
                                              float *out_du,
                                              float *out_dv) {
    float su;
    float cu;
    float sv;
    float cv;

    if (out_du == 0 || out_dv == 0) {
        return;
    }
    hacc_pp_sincos_(hacc_pp_fmaf_(v, freq, time_s * 3.1f), &su, &cu);
    hacc_pp_sincos_(hacc_pp_fmaf_(u, freq, time_s * 2.3f), &sv, &cv);
    *out_du = su * amp_uv;
    *out_dv = cv * amp_uv * 0.75f;
}

/** \brief Radial vignette vertex alpha (0 at centre inside inner_r, strength outside outer_r). */
static inline float hacc_ps2_vignette_alpha(float norm_radius,
                                            float inner_r,
                                            float outer_r,
                                            float strength) {
    float t;

    if (strength <= 0.0f) {
        return 0.0f;
    }
    t = hacc_pp_smoothstep_(norm_radius, inner_r, outer_r);
    return hacc_pp_clampf_(t * strength, 0.0f, 1.0f);
}

#ifdef __cplusplus
}
#endif

#endif /* HACC_EFFECTS_PS2_POST_CHAIN_H */
