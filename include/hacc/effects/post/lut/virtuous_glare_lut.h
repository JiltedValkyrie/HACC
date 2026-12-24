/*
 * HACC Effect: 256-entry luminance glare CLUT LUT & hardware-ready bloom/grade solver.
 *
 * File: include/hacc/effects/post/lut/virtuous_glare_lut.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * PURPOSE.
 *   Implements a 256-entry 1D luminance-indexed RGBA32 CLUT glare ramp and an optional
 *   framebuffer contrast/black-level pass in a PVR-072-safe form:
 *     - Builds the 256-entry RGBA32 CLUT ramp from dual linear threshold/gain ramps.
 *     - Solves hardware-ready ACC2 bloom parameters (tint_argb, cutoff_argb, threshold[3])
 *       for HACC's screen bloom (bloom.h) from the per-channel CLUT knee and hinge slope.
 *     - Solves a residual linear RGB transfer fit (gain[3], lift[3]) for sh4der_look_solve()
 *       without double-counting glare emitted by bloom.h.
 *     - Zero PAL8BPP RTT reads and zero mid-frame stalls.
 */

#ifndef HACC_EFFECTS_POST_LUT_VIRTUOUS_GLARE_LUT_H
#define HACC_EFFECTS_POST_LUT_VIRTUOUS_GLARE_LUT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef _arch_dreamcast
#include <sh4zam/shz_scalar.h>
#define hacc_gl_clampf_(x, lo, hi) shz_clampf((x), (lo), (hi))
#define hacc_gl_invf_(x)           shz_invf((x))
#define hacc_gl_fmaf_(a, b, c)     shz_fmaf((a), (b), (c))
#else
static inline float hacc_gl_clampf_(float x, float lo, float hi) {
    if (x < lo) {
        return lo;
    }
    if (x > hi) {
        return hi;
    }
    return x;
}

static inline float hacc_gl_invf_(float x) {
    return 1.0f / x;
}

static inline float hacc_gl_fmaf_(float a, float b, float c) {
    return a * b + c;
}
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define HACC_GLARE_LUT_CLUT_LEN       256u
#define HACC_GLARE_LUT_ALPHA_HALF     0x80000000u
#define HACC_GLARE_LUT_OPAQUE_MASK    0xFF000000u
#define HACC_GLARE_LUT_RGB_MASK       0x00FFFFFFu
#define HACC_GLARE_LUT_FIXED_ONE      256.0f
#define HACC_GLARE_LUT_ALPHA_DIV      128.0f
#define HACC_GLARE_LUT_CONTRAST_MAX   1.9921875f  /* 255 / 128 */
#define HACC_GLARE_LUT_FIT_SAMPLES    15u
#define HACC_GLARE_LUT_FIT_LO         0.15f
#define HACC_GLARE_LUT_FIT_HI         0.85f
#define HACC_GLARE_LUT_GAIN_MIN       0.40f
#define HACC_GLARE_LUT_GAIN_MAX       1.75f
#define HACC_GLARE_LUT_LIFT_MIN       (-0.12f)
#define HACC_GLARE_LUT_LIFT_MAX       0.18f
#define HACC_GLARE_LUT_BLOOM_LO       208u
#define HACC_GLARE_LUT_HW_GAIN_MAX    0.5f
#define HACC_GLARE_LUT_HW_TINT_SCALE  510.0f

/** \brief Dual-ramp glare CLUT parameters (0..255 thresholds, 256.0 = 1.0 gain scale). */
typedef struct hacc_glare_lut_params {
    uint32_t passes;
    float thresh1;
    float gain1[3];
    float thresh2;
    float gain2[3];
    float alpha;
    bool enabled;
} hacc_glare_lut_params_t;

/** \brief Screen contrast/black-level pass: out = (fb - black) * gain. */
typedef struct hacc_glare_contrast_params {
    float black[3];
    float gain;
    bool enabled;
} hacc_glare_contrast_params_t;

/** \brief Hardware-ready ACC2 bloom parameters derived from the 256-entry glare CLUT. */
typedef struct hacc_glare_bloom_params {
    uint32_t tint_argb;
    uint32_t cutoff_argb;
    float threshold[3];
    bool enabled;
} hacc_glare_bloom_params_t;

/** \brief Neutral glare parameters (effect disabled). */
static inline void hacc_glare_lut_init(hacc_glare_lut_params_t *out) {
    if (out == 0) {
        return;
    }
    out->passes = 0u;
    out->thresh1 = 256.0f;
    out->gain1[0] = 0.0f;
    out->gain1[1] = 0.0f;
    out->gain1[2] = 0.0f;
    out->thresh2 = 256.0f;
    out->gain2[0] = 0.0f;
    out->gain2[1] = 0.0f;
    out->gain2[2] = 0.0f;
    out->alpha = 0.0f;
    out->enabled = false;
}

/** \brief Neutral contrast parameters (effect disabled). */
static inline void hacc_glare_contrast_init(hacc_glare_contrast_params_t *out) {
    if (out == 0) {
        return;
    }
    out->black[0] = 0.0f;
    out->black[1] = 0.0f;
    out->black[2] = 0.0f;
    out->gain = 1.0f;
    out->enabled = false;
}

/** \brief Neutral hardware bloom parameters (effect disabled). */
static inline void hacc_glare_bloom_init(hacc_glare_bloom_params_t *out) {
    if (out == 0) {
        return;
    }
    out->tint_argb = HACC_GLARE_LUT_OPAQUE_MASK;
    out->cutoff_argb = HACC_GLARE_LUT_OPAQUE_MASK;
    out->threshold[0] = 1.0f;
    out->threshold[1] = 1.0f;
    out->threshold[2] = 1.0f;
    out->enabled = false;
}

static inline float hacc_glare_lut_ramp_(float idx, float thresh, float gain) {
    if (!(idx > thresh) || !(thresh < HACC_GLARE_LUT_FIXED_ONE) || gain <= 0.0f) {
        return 0.0f;
    }
    const float span = HACC_GLARE_LUT_FIXED_ONE - thresh;

    return (idx - thresh) * gain * hacc_gl_invf_(span);
}

/** \brief Build the 256-entry RGBA32 CLUT glare lookup table (A = 0x80). */
static inline void hacc_glare_lut_build(const hacc_glare_lut_params_t *p,
                                        uint32_t out_clut[HACC_GLARE_LUT_CLUT_LEN]) {
    uint32_t i;

    if (out_clut == 0) {
        return;
    }
    if (p == 0 || !p->enabled) {
        for (i = 0u; i < HACC_GLARE_LUT_CLUT_LEN; ++i) {
            out_clut[i] = HACC_GLARE_LUT_ALPHA_HALF;
        }
        return;
    }
    for (i = 0u; i < HACC_GLARE_LUT_CLUT_LEN; ++i) {
        const float fi = (float)i;
        uint32_t c_bytes[3];
        uint32_t c;

        for (c = 0u; c < 3u; ++c) {
            const float r1 = hacc_glare_lut_ramp_(fi, p->thresh1, p->gain1[c]);
            const float r2 = hacc_glare_lut_ramp_(fi, p->thresh2, p->gain2[c]);
            const float sum = hacc_gl_clampf_(r1 + r2, 0.0f, 255.0f);

            c_bytes[c] = (uint32_t)(sum + 0.5f);
        }
        out_clut[i] = HACC_GLARE_LUT_ALPHA_HALF
                    | (c_bytes[0] << 16)
                    | (c_bytes[1] << 8)
                    | c_bytes[2];
    }
}

/** \brief Exact ACC2 uniform gain byte for one 8-bit tint byte (hacc_bloom_half). */
static inline uint32_t hacc_glare_lut_tap_sum_(uint32_t tint_u8) {
    return tint_u8 >> 1;
}

/**
 * \brief Solve hardware-ready ACC2 bloom tint, cutoff, and normalized knee threshold per channel
 *        from a 256-entry glare CLUT.
 */
static inline void hacc_glare_lut_solve_bloom(const hacc_glare_lut_params_t *glare,
                                              hacc_glare_bloom_params_t *out_bloom) {
    uint32_t clut[HACC_GLARE_LUT_CLUT_LEN];
    uint32_t tint_argb = HACC_GLARE_LUT_OPAQUE_MASK;
    uint32_t cutoff_argb = HACC_GLARE_LUT_OPAQUE_MASK;
    uint32_t c;

    if (out_bloom == 0) {
        return;
    }
    hacc_glare_bloom_init(out_bloom);
    if (glare == 0 || !glare->enabled || glare->alpha <= 0.0f) {
        return;
    }
    hacc_glare_lut_build(glare, clut);
    const float inv_255 = hacc_gl_invf_(255.0f);
    const float alpha_scale = hacc_gl_clampf_(
        glare->alpha * hacc_gl_invf_(HACC_GLARE_LUT_ALPHA_DIV), 0.0f, 1.0f);

    for (c = 0u; c < 3u; ++c) {
        const uint32_t shift = (2u - c) * 8u;
        uint32_t i_start = HACC_GLARE_LUT_CLUT_LEN;
        uint32_t i;

        for (i = 0u; i < HACC_GLARE_LUT_CLUT_LEN; ++i) {
            if (((clut[i] >> shift) & 0xFFu) != 0u) {
                i_start = i;
                break;
            }
        }
        if (i_start >= HACC_GLARE_LUT_CLUT_LEN) {
            out_bloom->threshold[c] = 1.0f;
            continue;
        }
        const float x0 = (i_start > 0u) ? ((float)(i_start - 1u) * inv_255) : 0.0f;
        float num = 0.0f;
        float den = 0.0f;

        for (i = i_start; i < HACC_GLARE_LUT_CLUT_LEN; ++i) {
            const float dx = (float)i * inv_255 - x0;
            const float lut_norm = (float)((clut[i] >> shift) & 0xFFu) * inv_255;
            const float fc = alpha_scale * lut_norm;

            num = hacc_gl_fmaf_(dx, fc, num);
            den = hacc_gl_fmaf_(dx, dx, den);
        }
        const float slope = (den > 1e-6f) ? (num * hacc_gl_invf_(den)) : 0.0f;
        const float gain_hw = hacc_gl_clampf_(slope, 0.0f, HACC_GLARE_LUT_HW_GAIN_MAX);
        const uint32_t tint_u8 = (uint32_t)hacc_gl_clampf_(
            hacc_gl_fmaf_(gain_hw, HACC_GLARE_LUT_HW_TINT_SCALE, 0.5f), 0.0f, 255.0f);
        const uint32_t tap_sum = hacc_glare_lut_tap_sum_(tint_u8);
        const uint32_t cutoff_u8 = (uint32_t)hacc_gl_clampf_(
            hacc_gl_fmaf_((float)tap_sum, x0, 0.5f), 0.0f, (float)tap_sum);

        out_bloom->threshold[c] = x0;
        tint_argb |= (tint_u8 << shift);
        cutoff_argb |= (cutoff_u8 << shift);
    }
    out_bloom->tint_argb = tint_argb;
    out_bloom->cutoff_argb = cutoff_argb;
    out_bloom->enabled = ((tint_argb & HACC_GLARE_LUT_RGB_MASK) != 0u);
}

/**
 * \brief Scale hardware bloom tint by fade [0..1] while preserving each channel's exact
 *        normalized cutoff knee ratio (cutoff / tap_sum).
 */
static inline void hacc_glare_lut_scale_bloom(const hacc_glare_bloom_params_t *base,
                                              float fade,
                                              uint32_t *out_tint,
                                              uint32_t *out_cutoff) {
    const float f = hacc_gl_clampf_(fade, 0.0f, 1.0f);
    uint32_t tint_argb = HACC_GLARE_LUT_OPAQUE_MASK;
    uint32_t cutoff_argb = HACC_GLARE_LUT_OPAQUE_MASK;
    uint32_t c;

    if (base != 0 && base->enabled && f > 0.0f) {
        for (c = 0u; c < 3u; ++c) {
            const uint32_t shift = (2u - c) * 8u;
            const uint32_t base_t = (base->tint_argb >> shift) & 0xFFu;
            const uint32_t scaled_t = (uint32_t)hacc_gl_clampf_(
                hacc_gl_fmaf_((float)base_t, f, 0.5f), 0.0f, 255.0f);
            const uint32_t tap_sum = hacc_glare_lut_tap_sum_(scaled_t);
            const uint32_t scaled_c = (uint32_t)hacc_gl_clampf_(
                hacc_gl_fmaf_((float)tap_sum, base->threshold[c], 0.5f), 0.0f, (float)tap_sum);

            tint_argb |= (scaled_t << shift);
            cutoff_argb |= (scaled_c << shift);
        }
    }
    if (out_tint != 0) {
        *out_tint = tint_argb;
    }
    if (out_cutoff != 0) {
        *out_cutoff = cutoff_argb;
    }
}

/** \brief Evaluate the single-channel transfer y(x) = residual glare + optional contrast. */
static inline float hacc_glare_lut_eval_channel_(float x,
                                                 const uint32_t clut[HACC_GLARE_LUT_CLUT_LEN],
                                                 uint32_t channel,
                                                 float alpha_scale,
                                                 const hacc_glare_bloom_params_t *hw_bloom,
                                                 const hacc_glare_contrast_params_t *contrast) {
    const float inv_255 = hacc_gl_invf_(255.0f);
    const float fx = hacc_gl_clampf_(x, 0.0f, 1.0f);
    const uint32_t idx = (uint32_t)(fx * 255.0f + 0.5f);
    const uint32_t shift = (2u - channel) * 8u;
    const float lut_norm = (float)((clut[idx] >> shift) & 0xFFu) * inv_255;
    float fc = alpha_scale * lut_norm;

    if (hw_bloom != 0 && hw_bloom->enabled) {
        const uint32_t tint_u8 = (hw_bloom->tint_argb >> shift) & 0xFFu;
        const uint32_t cutoff_u8 = (hw_bloom->cutoff_argb >> shift) & 0xFFu;
        const float tap_norm = (float)hacc_glare_lut_tap_sum_(tint_u8) * inv_255;
        const float cut_norm = (float)cutoff_u8 * inv_255;
        const float h_raw = hacc_gl_fmaf_(tap_norm, fx, -cut_norm);
        const float h_hw = (h_raw > 0.0f) ? h_raw : 0.0f;
        const float resid = fc - h_hw;

        fc = (resid > 0.0f) ? resid : 0.0f;
    }
    float y = hacc_gl_clampf_(fx + fc, 0.0f, 1.0f);

    if (contrast != 0 && contrast->enabled) {
        const float blk = hacc_gl_clampf_(contrast->black[channel] * inv_255, 0.0f, 1.0f);
        const float cg = hacc_gl_clampf_(contrast->gain, 0.0f, HACC_GLARE_LUT_CONTRAST_MAX);

        y = hacc_gl_clampf_((y - blk) * cg, 0.0f, 1.0f);
    }
    return y;
}

/**
 * \brief Solve hardware ACC2 bloom parameters and a PVR2-safe residual linear grade
 *        (out_gain * x + out_lift). When bloom_active is true, glare already emitted by
 *        bloom.h is subtracted before fitting so the grade never double-counts it.
 *        When contrast is disabled and both glare thresholds are positive, the linear fit
 *        is constrained through the origin (lift = 0) so dark shadows are not washed out.
 */
static inline void hacc_glare_lut_solve_grade_split(const hacc_glare_lut_params_t *glare,
                                                    const hacc_glare_contrast_params_t *contrast,
                                                    bool bloom_active,
                                                    float out_gain[3],
                                                    float out_lift[3],
                                                    hacc_glare_bloom_params_t *out_bloom) {
    const bool glare_on = glare != 0 && glare->enabled && glare->alpha > 0.0f;
    const bool contrast_on = contrast != 0 && contrast->enabled;
    hacc_glare_bloom_params_t hw_bloom;
    uint32_t clut[HACC_GLARE_LUT_CLUT_LEN];
    uint32_t c;

    hacc_glare_bloom_init(&hw_bloom);
    if (glare_on) {
        hacc_glare_lut_solve_bloom(glare, &hw_bloom);
    }
    if (out_bloom != 0) {
        *out_bloom = hw_bloom;
    }

    if (!glare_on && !contrast_on) {
        for (c = 0u; c < 3u; ++c) {
            if (out_gain != 0) {
                out_gain[c] = 1.0f;
            }
            if (out_lift != 0) {
                out_lift[c] = 0.0f;
            }
        }
        return;
    }

    hacc_glare_lut_build(glare_on ? glare : 0, clut);
    const float alpha_scale = glare_on
        ? hacc_gl_clampf_(glare->alpha * hacc_gl_invf_(HACC_GLARE_LUT_ALPHA_DIV), 0.0f, 1.0f)
        : 0.0f;
    const hacc_glare_bloom_params_t *const active_hw = (bloom_active && hw_bloom.enabled)
        ? &hw_bloom
        : 0;
    const bool r1_zero_t = glare_on && glare->thresh1 <= 0.0f
        && (glare->gain1[0] > 0.0f || glare->gain1[1] > 0.0f || glare->gain1[2] > 0.0f);
    const bool r2_zero_t = glare_on && glare->thresh2 <= 0.0f
        && (glare->gain2[0] > 0.0f || glare->gain2[1] > 0.0f || glare->gain2[2] > 0.0f);
    const bool force_origin = !contrast_on && glare_on && !r1_zero_t && !r2_zero_t;

    const float inv_n = hacc_gl_invf_((float)HACC_GLARE_LUT_FIT_SAMPLES);
    const float span = HACC_GLARE_LUT_FIT_HI - HACC_GLARE_LUT_FIT_LO;
    const float step = span * hacc_gl_invf_((float)(HACC_GLARE_LUT_FIT_SAMPLES - 1u));

    for (c = 0u; c < 3u; ++c) {
        float sum_x = 0.0f;
        float sum_y = 0.0f;
        float sum_xx = 0.0f;
        float sum_xy = 0.0f;
        uint32_t k;

        for (k = 0u; k < HACC_GLARE_LUT_FIT_SAMPLES; ++k) {
            const float x = hacc_gl_fmaf_((float)k, step, HACC_GLARE_LUT_FIT_LO);
            const float y = hacc_glare_lut_eval_channel_(x, clut, c, alpha_scale,
                                                         active_hw, contrast);

            sum_x += x;
            sum_y += y;
            sum_xx = hacc_gl_fmaf_(x, x, sum_xx);
            sum_xy = hacc_gl_fmaf_(x, y, sum_xy);
        }
        float gain;
        float lift;

        if (force_origin) {
            const float raw_gain = (sum_xx > 1e-6f) ? (sum_xy * hacc_gl_invf_(sum_xx)) : 1.0f;

            gain = hacc_gl_clampf_(raw_gain, HACC_GLARE_LUT_GAIN_MIN, HACC_GLARE_LUT_GAIN_MAX);
            lift = 0.0f;
        } else {
            const float mean_x = sum_x * inv_n;
            const float mean_y = sum_y * inv_n;
            const float var_x = sum_xx * inv_n - mean_x * mean_x;
            const float cov_xy = sum_xy * inv_n - mean_x * mean_y;
            const float raw_gain = (var_x > 1e-6f) ? (cov_xy * hacc_gl_invf_(var_x)) : 1.0f;
            float raw_lift;

            gain = hacc_gl_clampf_(raw_gain, HACC_GLARE_LUT_GAIN_MIN, HACC_GLARE_LUT_GAIN_MAX);
            raw_lift = hacc_gl_fmaf_(-gain, mean_x, mean_y);
            lift = hacc_gl_clampf_(raw_lift, HACC_GLARE_LUT_LIFT_MIN, HACC_GLARE_LUT_LIFT_MAX);
        }
        if (out_gain != 0) {
            out_gain[c] = gain;
        }
        if (out_lift != 0) {
            out_lift[c] = lift;
        }
    }
}

/**
 * \brief Legacy combined linear grade + highlight bloom tint/alpha wrapper.
 */
static inline void hacc_glare_lut_solve_grade(const hacc_glare_lut_params_t *glare,
                                              const hacc_glare_contrast_params_t *contrast,
                                              float out_gain[3],
                                              float out_lift[3],
                                              float out_bloom_rgb[3],
                                              float *out_bloom_alpha) {
    const bool glare_on = glare != 0 && glare->enabled && glare->alpha > 0.0f;
    uint32_t clut[HACC_GLARE_LUT_CLUT_LEN];

    hacc_glare_lut_solve_grade_split(glare, contrast, false, out_gain, out_lift, 0);
    if (out_bloom_rgb != 0) {
        if (!glare_on) {
            out_bloom_rgb[0] = 0.0f;
            out_bloom_rgb[1] = 0.0f;
            out_bloom_rgb[2] = 0.0f;
        } else {
            const uint32_t hi_count = HACC_GLARE_LUT_CLUT_LEN - HACC_GLARE_LUT_BLOOM_LO;
            const float inv_hi = hacc_gl_invf_((float)hi_count * 255.0f);
            float acc[3] = { 0.0f, 0.0f, 0.0f };
            uint32_t i;

            hacc_glare_lut_build(glare, clut);
            for (i = HACC_GLARE_LUT_BLOOM_LO; i < HACC_GLARE_LUT_CLUT_LEN; ++i) {
                acc[0] += (float)((clut[i] >> 16) & 0xFFu);
                acc[1] += (float)((clut[i] >> 8) & 0xFFu);
                acc[2] += (float)(clut[i] & 0xFFu);
            }
            out_bloom_rgb[0] = hacc_gl_clampf_(acc[0] * inv_hi, 0.0f, 1.0f);
            out_bloom_rgb[1] = hacc_gl_clampf_(acc[1] * inv_hi, 0.0f, 1.0f);
            out_bloom_rgb[2] = hacc_gl_clampf_(acc[2] * inv_hi, 0.0f, 1.0f);
        }
    }
    if (out_bloom_alpha != 0) {
        *out_bloom_alpha = glare_on
            ? hacc_gl_clampf_(glare->alpha * hacc_gl_invf_(HACC_GLARE_LUT_ALPHA_DIV), 0.0f, 1.0f)
            : 0.0f;
    }
}

#ifdef __cplusplus
}
#endif

#endif /* HACC_EFFECTS_POST_LUT_VIRTUOUS_GLARE_LUT_H */
