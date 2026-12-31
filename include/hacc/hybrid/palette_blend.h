/*
 * HACC Hybrid (optional SH-4 helper): S3 3D-bump masked PAL8 palette shading and headers.
 *
 * File: include/hacc/hybrid/palette_blend.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * Pre-bakes a 256-entry PAL8 material codebook into float lookup tables (hacc_pal_lut_t)
 * storing full unit 3D bump normals (nx, ny, nz), albedo RGB, and per-entry metallic mask.
 * Each frame hacc_pal_shade_bank evaluates the real 3D per-entry dot product (n . light_dir)
 * plus masked neutral environment sheen in a single PAL8BPP pass with zero vertex doubling.
 */

#ifndef HACC_HYBRID_PALETTE_BLEND_H
#define HACC_HYBRID_PALETTE_BLEND_H

#include <stddef.h>
#include <stdint.h>
#include <sh4zam/shz_sh4zam.h>
#include "ksma_colour.h"

/* PAL8 bank layout and channel packing constants. */
#define HACC_PAL_ENTRIES        256u
#define HACC_PAL_BANK_COUNT     4u
#define HACC_PAL_BANK_MASK      (HACC_PAL_BANK_COUNT - 1u)
#define HACC_PAL_CHANNEL_MAX    255u
#define HACC_PAL_ALPHA_OPAQUE   0xff000000u
#define HACC_PAL_INV_255        0.0039215686f
#define HACC_PAL_UV_MAX         0.999f

/* S3 3D bump diffuse, environment reflection, and cool-blue bevel rim constants. */
#define HACC_PAL_AMB_BASE       0.36f
#define HACC_PAL_BUMP_DIFF      0.64f
#define HACC_PAL_SHEEN_BASE     0.30f
#define HACC_PAL_SHEEN_SPEC     1.15f
#define HACC_PAL_ENV_SCALE      0.78f
#define HACC_PAL_ENV_CENTER     0.5f
#define HACC_PAL_RIM_GAIN       0.56f
#define HACC_PAL_RIM_R          55.0f
#define HACC_PAL_RIM_G          180.0f
#define HACC_PAL_RIM_B          120.0f

/* 64-entry Fresnel rim LUT and tuned character material defaults. */
#define HACC_PAL_RIM_LUT_SIZE     64u
#define HACC_PAL_RIM_LUT_MASK     (HACC_PAL_RIM_LUT_SIZE - 1u)
#define HACC_PAL_RIM_LUT_SCALE    63.0f
#define HACC_PAL_RIM_LUT_INV      (1.0f / 63.0f)
#define HACC_PAL_INV_127          0.0078740157f
#define HACC_PAL_RIM_LUT_S8_SCALE (HACC_PAL_RIM_LUT_SCALE * HACC_PAL_INV_127)
#define HACC_PAL_VTX_MATTE        1u
#define HACC_PAL_TUNE_REF_MET     0.78f
#define HACC_PAL_TUNE_REF_RIM     0.48f
#define HACC_PAL_TUNE_REF_BMP     0.64f
#define HACC_PAL_TUNE_REF_AMB     0.36f
#define HACC_PAL_DEF_METALLIC     0.35f
#define HACC_PAL_DEF_RIM          0.10f
#define HACC_PAL_DEF_BUMP         0.25f
#define HACC_PAL_DEF_AMBIENT      0.10f
#define HACC_PAL_DEF_VISOR_GOLD   1.00f

/*
 * Environment map and neutral metallic tint parameters for PAL8 palette shading.
 *   env_map   square ARGB8888 environment map of size env_side * env_side (NULL disables env)
 *   env_side  width and height of env_map in texels
 *   tint_r    red multiplier for environment sheen
 *   tint_g    green multiplier for environment sheen
 *   tint_b    blue multiplier for environment sheen
 */
typedef struct hacc_pal_env_cfg {
    const uint32_t *env_map;
    uint32_t env_side;
    float tint_r;
    float tint_g;
    float tint_b;
} hacc_pal_env_cfg_t;

/* Runtime tunable parameters for PAL8 3D-bump, env sheen, and bevel rim shading. */
typedef struct hacc_pal_tune {
    float amb_base;
    float bump_diff;
    float env_gain_scale;
    float rim_gain;
    float rim_r;
    float rim_g;
    float rim_b;
} hacc_pal_tune_t;

/*
 * 64-entry Fresnel silhouette rim lookup table (0x00RRGGBB offset colours).
 * Built once per frame or tuning change; sampled per vertex by PAL TURBO VTX.
 */
typedef struct hacc_pal_rim_lut {
    uint32_t entries[HACC_PAL_RIM_LUT_SIZE];
} __attribute__((aligned(32))) hacc_pal_rim_lut_t;

/* Return the default tuned PAL8 character material parameters. */
static inline hacc_pal_tune_t hacc_pal_tune_default(void) {
    const hacc_pal_tune_t t = {
        HACC_PAL_DEF_AMBIENT,
        HACC_PAL_DEF_BUMP,
        HACC_PAL_DEF_METALLIC * shz_invf(HACC_PAL_TUNE_REF_MET),
        HACC_PAL_DEF_RIM,
        HACC_PAL_RIM_R,
        HACC_PAL_RIM_G,
        HACC_PAL_RIM_B
    };

    return t;
}

/*
 * Pre-baked 256-entry PAL8 LUT for single-pass 3D bump + masked env palette shading.
 * 32-byte aligned for SH-4 operand cache line friendliness.
 */
typedef struct hacc_pal_lut {
    float rgb_r[HACC_PAL_ENTRIES];
    float rgb_g[HACC_PAL_ENTRIES];
    float rgb_b[HACC_PAL_ENTRIES];
    float nx[HACC_PAL_ENTRIES];
    float ny[HACC_PAL_ENTRIES];
    float nz[HACC_PAL_ENTRIES];
    float mask_gain[HACC_PAL_ENTRIES];
    float s0_scale[HACC_PAL_ENTRIES];
    float s1_scale[HACC_PAL_ENTRIES];
    uint32_t ev_row[HACC_PAL_ENTRIES];
    uint8_t mask[HACC_PAL_ENTRIES];
} __attribute__((aligned(32))) hacc_pal_lut_t;

/* Clamp a float colour channel to 0..255 and pack an opaque ARGB8888 word. */
static inline uint32_t hacc_pal_pack_rgb_(float r, float g, float b) {
    const uint32_t cr = (uint32_t)(int32_t)shz_clampf(r, 0.0f, 255.0f);
    const uint32_t cg = (uint32_t)(int32_t)shz_clampf(g, 0.0f, 255.0f);
    const uint32_t cb = (uint32_t)(int32_t)shz_clampf(b, 0.0f, 255.0f);

    return HACC_PAL_ALPHA_OPAQUE | (cr << 16) | (cg << 8) | cb;
}

/* Precomputed scalar environment and rim parameters hoisted outside the 256-entry loop. */
typedef struct hacc_pal_shade_ctx_ {
    const uint32_t *env_map;
    float env_side_f;
    float amb_base;
    float bump_diff;
    float env_gain_r;
    float env_gain_g;
    float env_gain_b;
    float rim_r;
    float rim_g;
    float rim_b;
} hacc_pal_shade_ctx_t;

/* Build hoisted per-bank shading scalars from env_cfg and tune once before the 256-entry loop. */
static inline void hacc_pal_shade_ctx_init_(hacc_pal_shade_ctx_t *ctx,
                                            const hacc_pal_env_cfg_t *env_cfg,
                                            const hacc_pal_tune_t *tune) {
    ctx->amb_base = tune->amb_base;
    ctx->bump_diff = tune->bump_diff;
    if (env_cfg && env_cfg->env_map && env_cfg->env_side > 0u) {
        ctx->env_map = env_cfg->env_map;
        ctx->env_side_f = (float)(int32_t)env_cfg->env_side;
        ctx->env_gain_r = tune->env_gain_scale * env_cfg->tint_r;
        ctx->env_gain_g = tune->env_gain_scale * env_cfg->tint_g;
        ctx->env_gain_b = tune->env_gain_scale * env_cfg->tint_b;
        ctx->rim_r = tune->rim_gain * tune->rim_r;
        ctx->rim_g = tune->rim_gain * tune->rim_g;
        ctx->rim_b = tune->rim_gain * tune->rim_b;
    } else {
        ctx->env_map = NULL;
        ctx->env_side_f = 0.0f;
        ctx->env_gain_r = 0.0f;
        ctx->env_gain_g = 0.0f;
        ctx->env_gain_b = 0.0f;
        ctx->rim_r = 0.0f;
        ctx->rim_g = 0.0f;
        ctx->rim_b = 0.0f;
    }
}

/*
 * Build a 256-entry S3 3D-bump palette LUT at load time from baked codebook colours,
 * 3D normals, and an optional per-entry metallic/specular mask (0 = matte, 255 = full sheen).
 *   lut       destination LUT (must not be NULL)
 *   rgb       256 ARGB8888 base codebook colours
 *   normals   256 representative codebook normals [x, y, z]
 *   mask      256 mask bytes, or NULL to treat all entries as 255 (unmasked)
 *   env_gain  material-wide environment sheen gain
 *   env_side  width/height of the square environment map in texels
 */
static inline void hacc_pal_lut_build(hacc_pal_lut_t *lut,
                                      const uint32_t rgb[HACC_PAL_ENTRIES],
                                      const float normals[HACC_PAL_ENTRIES][3],
                                      const uint8_t mask[HACC_PAL_ENTRIES],
                                      float env_gain,
                                      uint32_t env_side) {
    const float side_f = (float)(int32_t)env_side;
    uint32_t e;

    if (!lut || !rgb || !normals) {
        return;
    }
    for (e = 0u; e < HACC_PAL_ENTRIES; ++e) {
        const uint32_t col = rgb[e];
        const shz_vec3_t raw = shz_vec3_init(normals[e][0], normals[e][1], normals[e][2]);
        const shz_vec3_t n = shz_vec3_normalize_safe(raw);
        const float ev = shz_fmaf(-HACC_PAL_ENV_SCALE, n.y, HACC_PAL_ENV_CENTER);
        const uint32_t y = (uint32_t)(int32_t)(shz_clampf(ev, 0.0f, HACC_PAL_UV_MAX) * side_f);
        const uint8_t m_byte = mask ? mask[e] : (uint8_t)HACC_PAL_CHANNEL_MAX;
        const float m_f = (float)(int32_t)m_byte * HACC_PAL_INV_255;

        lut->rgb_r[e] = (float)(int32_t)((col >> 16) & HACC_PAL_CHANNEL_MAX);
        lut->rgb_g[e] = (float)(int32_t)((col >> 8) & HACC_PAL_CHANNEL_MAX);
        lut->rgb_b[e] = (float)(int32_t)(col & HACC_PAL_CHANNEL_MAX);
        lut->nx[e] = n.x;
        lut->ny[e] = n.y;
        lut->nz[e] = n.z;
        lut->mask_gain[e] = env_gain * m_f;
        lut->s0_scale[e] = HACC_PAL_ENV_SCALE * n.x;
        lut->s1_scale[e] = HACC_PAL_ENV_SCALE * n.y;
        lut->ev_row[e] = y * env_side;
        lut->mask[e] = m_byte;
    }
}

/* Fast matte-only PAL8 shading (mask == 0, zero env-map / sheen / rim work). */
static inline uint32_t hacc_pal_shade_matte_entry_(const hacc_pal_lut_t *lut,
                                                   uint32_t e,
                                                   float amb_base,
                                                   float bump_diff,
                                                   shz_vec3_t light_dir) {
    const shz_vec3_t n = shz_vec3_init(lut->nx[e], lut->ny[e], lut->nz[e]);
    const float ndl = shz_clampf(shz_vec3_dot(n, light_dir), 0.0f, 1.0f);
    const float level = shz_clampf(shz_fmaf(bump_diff, ndl, amb_base), 0.0f, 1.0f);

    return hacc_pal_pack_rgb_(lut->rgb_r[e] * level,
                              lut->rgb_g[e] * level,
                              lut->rgb_b[e] * level);
}

/* Shade one PAL8 entry using pre-hoisted bank context (fast matte exit, zero double casts). */
static inline uint32_t hacc_pal_shade_entry_ctx_(const hacc_pal_lut_t *lut,
                                                 uint32_t e,
                                                 const hacc_pal_shade_ctx_t *ctx,
                                                 shz_vec3_t light_dir,
                                                 shz_sincos_t yaw_sc) {
    const shz_vec3_t n = shz_vec3_init(lut->nx[e], lut->ny[e], lut->nz[e]);
    const float ndl = shz_clampf(shz_vec3_dot(n, light_dir), 0.0f, 1.0f);
    const float level = shz_clampf(shz_fmaf(ctx->bump_diff, ndl, ctx->amb_base), 0.0f, 1.0f);
    const uint32_t base = hacc_pal_pack_rgb_(lut->rgb_r[e] * level,
                                             lut->rgb_g[e] * level,
                                             lut->rgb_b[e] * level);
    const float mg = lut->mask_gain[e];
    float spec_mg;
    float graz;
    float rim_mg;
    float eu;
    uint32_t x;
    uint32_t env;
    float er;
    float eg;
    float eb;

    if (mg <= 0.0f || !ctx->env_map) {
        return base;
    }
    spec_mg = mg * shz_fmaf(HACC_PAL_SHEEN_SPEC, ndl * ndl, HACC_PAL_SHEEN_BASE);
    graz = 1.0f - shz_clampf(n.z, 0.0f, 1.0f);
    rim_mg = graz * graz * mg;
    eu = shz_fmaf(lut->s0_scale[e], yaw_sc.cos,
                  shz_fmaf(lut->s1_scale[e], yaw_sc.sin, HACC_PAL_ENV_CENTER));
    x = (uint32_t)(int32_t)(shz_clampf(eu, 0.0f, HACC_PAL_UV_MAX) * ctx->env_side_f);
    env = ctx->env_map[lut->ev_row[e] + x];
    er = shz_fmaf((float)(int32_t)((env >> 16) & HACC_PAL_CHANNEL_MAX),
                  spec_mg * ctx->env_gain_r, rim_mg * ctx->rim_r);
    eg = shz_fmaf((float)(int32_t)((env >> 8) & HACC_PAL_CHANNEL_MAX),
                  spec_mg * ctx->env_gain_g, rim_mg * ctx->rim_g);
    eb = shz_fmaf((float)(int32_t)(env & HACC_PAL_CHANNEL_MAX),
                  spec_mg * ctx->env_gain_b, rim_mg * ctx->rim_b);
    return ksma_colour_rgb_add(base, hacc_pal_pack_rgb_(er, eg, eb));
}

/* Shade one PAL8 entry with tunable 3D bump, metallic sheen, and bevel rim. */
static inline uint32_t hacc_pal_shade_entry_tuned_(const hacc_pal_lut_t *lut,
                                                   uint32_t e,
                                                   const hacc_pal_env_cfg_t *env_cfg,
                                                   const hacc_pal_tune_t *tune,
                                                   shz_vec3_t light_dir,
                                                   shz_sincos_t yaw_sc) {
    hacc_pal_shade_ctx_t ctx;

    hacc_pal_shade_ctx_init_(&ctx, env_cfg, tune);
    return hacc_pal_shade_entry_ctx_(lut, e, &ctx, light_dir, yaw_sc);
}

/* Prefetch the next 8-entry (32-byte) cache line slice of hacc_pal_lut_t. */
static inline void hacc_pal_lut_prefetch_next_(const hacc_pal_lut_t *lut, uint32_t e) {
    const uint32_t next = e + 8u;

    if ((e & 7u) == 0u && next < HACC_PAL_ENTRIES) {
        SHZ_PREFETCH(&lut->rgb_r[next]);
        SHZ_PREFETCH(&lut->rgb_g[next]);
        SHZ_PREFETCH(&lut->rgb_b[next]);
        SHZ_PREFETCH(&lut->nx[next]);
        SHZ_PREFETCH(&lut->ny[next]);
        SHZ_PREFETCH(&lut->nz[next]);
        SHZ_PREFETCH(&lut->mask_gain[next]);
    }
}

/* Shade one PAL8 entry with default 3D (n . light_dir) bump lighting and masked env sheen. */
static inline uint32_t hacc_pal_shade_entry_(const hacc_pal_lut_t *lut,
                                             uint32_t e,
                                             const hacc_pal_env_cfg_t *env_cfg,
                                             shz_vec3_t light_dir,
                                             shz_sincos_t yaw_sc) {
    const hacc_pal_tune_t def = {
        HACC_PAL_AMB_BASE, HACC_PAL_BUMP_DIFF, 1.0f, HACC_PAL_RIM_GAIN,
        HACC_PAL_RIM_R, HACC_PAL_RIM_G, HACC_PAL_RIM_B
    };

    return hacc_pal_shade_entry_tuned_(lut, e, env_cfg, &def, light_dir, yaw_sc);
}

/*
 * Shade all 256 entries of lut into an ARGB8888 output array (usable on host and SH-4).
 *   out        receives 256 shaded ARGB8888 entries
 *   lut        pre-baked palette LUT from hacc_pal_lut_build
 *   env_cfg    environment map and tint configuration (NULL disables env sheen)
 *   light_dir  unit 3D light direction in the codebook normal's space
 *   yaw_sc     shz_sincosf of the object's world yaw angle
 */
static inline void hacc_pal_shade_entries(uint32_t out[HACC_PAL_ENTRIES],
                                          const hacc_pal_lut_t *lut,
                                          const hacc_pal_env_cfg_t *env_cfg,
                                          shz_vec3_t light_dir,
                                          shz_sincos_t yaw_sc) {
    uint32_t e;

    if (!out || !lut) {
        return;
    }
    for (e = 0u; e < HACC_PAL_ENTRIES; ++e) {
        out[e] = hacc_pal_shade_entry_(lut, e, env_cfg, light_dir, yaw_sc);
    }
}

/*
 * Shade all 256 entries of lut using explicit tuning parameters (usable on host and SH-4).
 */
static inline void hacc_pal_shade_entries_tuned(uint32_t out[HACC_PAL_ENTRIES],
                                                const hacc_pal_lut_t *lut,
                                                const hacc_pal_env_cfg_t *env_cfg,
                                                const hacc_pal_tune_t *tune,
                                                shz_vec3_t light_dir,
                                                shz_sincos_t yaw_sc) {
    hacc_pal_shade_ctx_t ctx;
    uint32_t e;

    if (!out || !lut || !tune) {
        return;
    }
    hacc_pal_shade_ctx_init_(&ctx, env_cfg, tune);
    for (e = 0u; e < HACC_PAL_ENTRIES; ++e) {
        hacc_pal_lut_prefetch_next_(lut, e);
        out[e] = hacc_pal_shade_entry_ctx_(lut, e, &ctx, light_dir, yaw_sc);
    }
}

/*
 * Shade all 256 entries of lut with separate tuning for matte (mask == 0) vs metallic entries.
 * Prevents organic skin/matte undersuit texels from crushing under metallic armor tuning.
 */
static inline void hacc_pal_shade_entries_split(uint32_t out[HACC_PAL_ENTRIES],
                                                const hacc_pal_lut_t *lut,
                                                const hacc_pal_env_cfg_t *env_cfg,
                                                const hacc_pal_tune_t *metal_tune,
                                                const hacc_pal_tune_t *matte_tune,
                                                shz_vec3_t light_dir,
                                                shz_sincos_t yaw_sc) {
    hacc_pal_shade_ctx_t metal_ctx;
    hacc_pal_shade_ctx_t matte_ctx;
    uint32_t e;

    if (!out || !lut || !metal_tune || !matte_tune) {
        return;
    }
    hacc_pal_shade_ctx_init_(&metal_ctx, env_cfg, metal_tune);
    hacc_pal_shade_ctx_init_(&matte_ctx, env_cfg, matte_tune);
    for (e = 0u; e < HACC_PAL_ENTRIES; ++e) {
        const hacc_pal_shade_ctx_t *et = (lut->mask[e] == 0u) ? &matte_ctx : &metal_ctx;

        hacc_pal_lut_prefetch_next_(lut, e);
        out[e] = hacc_pal_shade_entry_ctx_(lut, e, et, light_dir, yaw_sc);
    }
}

/*
 * Build a 64-entry cubic Fresnel silhouette rim LUT (0x00RRGGBB) from tune.
 * Index 0 corresponds to grazing silhouette (|N.V| = 0); index 63 to head-on (|N.V| = 1).
 */
static inline void hacc_pal_rim_lut_build(hacc_pal_rim_lut_t *lut,
                                          const hacc_pal_tune_t *tune) {
    float gain;
    float r_max;
    float g_max;
    float b_max;
    uint32_t i;

    if (!lut || !tune) {
        return;
    }
    gain = tune->rim_gain * shz_invf(HACC_PAL_TUNE_REF_RIM);
    r_max = tune->rim_r * gain;
    g_max = tune->rim_g * gain;
    b_max = tune->rim_b * gain;
    for (i = 0u; i < HACC_PAL_RIM_LUT_SIZE; ++i) {
        const float ndv = (float)(int32_t)i * HACC_PAL_RIM_LUT_INV;
        const float fres = 1.0f - ndv;
        const float rim = fres * fres * fres;

        lut->entries[i] = hacc_pal_pack_rgb_(rim * r_max, rim * g_max, rim * b_max)
                          & 0x00ffffffu;
    }
}

/*
 * Sample the 64-entry Fresnel rim LUT for a unit float normal.
 * view_s63 must be pre-scaled by HACC_PAL_RIM_LUT_SCALE (63.0f).
 */
static inline uint32_t hacc_pal_rim_sample_f32(const hacc_pal_rim_lut_t *lut,
                                               shz_vec3_t normal,
                                               shz_vec3_t view_s63) {
    uint32_t idx;

    if (!lut) {
        return 0u;
    }
    idx = (uint32_t)(int32_t)shz_fabsf(shz_vec3_dot(normal, view_s63));
    if (idx > HACC_PAL_RIM_LUT_MASK) {
        idx = HACC_PAL_RIM_LUT_MASK;
    }
    return lut->entries[idx];
}

/*
 * Sample the 64-entry Fresnel rim LUT for an int8 quantized normal and mask byte.
 * view_s63_inv127 must be pre-scaled by HACC_PAL_RIM_LUT_S8_SCALE (63.0f / 127.0f).
 * Returns 0 when mask is 0 (unmasked matte surface).
 */
static inline uint32_t hacc_pal_rim_sample_s8(const hacc_pal_rim_lut_t *lut,
                                              int8_t nx,
                                              int8_t ny,
                                              int8_t nz,
                                              uint8_t mask,
                                              shz_vec3_t view_s63_inv127) {
    shz_vec3_t n;
    uint32_t idx;

    if (!lut || mask == 0u) {
        return 0u;
    }
    n = shz_vec3_init((float)nx, (float)ny, (float)nz);
    idx = (uint32_t)(int32_t)shz_fabsf(shz_vec3_dot(n, view_s63_inv127));
    if (idx > HACC_PAL_RIM_LUT_MASK) {
        idx = HACC_PAL_RIM_LUT_MASK;
    }
    return lut->entries[idx];
}

/*
 * Transform an object-space direction vector into a bone's local space using the
 * transpose of the bone's orthonormal 3x3 rotation rows.
 */
static inline shz_vec3_t hacc_pal_bone_inv_rot(shz_vec4_t row0,
                                               shz_vec4_t row1,
                                               shz_vec4_t row2,
                                               shz_vec3_t v) {
    const shz_vec3_t c0 = shz_vec3_init(row0.x, row1.x, row2.x);
    const shz_vec3_t c1 = shz_vec3_init(row0.y, row1.y, row2.y);
    const shz_vec3_t c2 = shz_vec3_init(row0.z, row1.z, row2.z);

    return shz_vec3_dot3(v, c0, c1, c2);
}

#ifdef _arch_dreamcast
#include <kos.h>

/*
 * Compile a PVR polygon header for a twiddled 8-bit palettised texture bound to bank 0..3.
 *   hdr       destination 32-byte-aligned polygon header
 *   list      PVR polygon list (typically PVR_LIST_OP_POLY)
 *   bank      palette bank index 0..3 (higher values wrap)
 *   tw, th    texture dimensions in texels (power of two)
 *   idx_tex   VRAM pointer to twiddled PAL8 index texture
 *   filter    PVR texture filter mode (e.g., PVR_FILTER_BILINEAR)
 *   culling   PVR culling mode (e.g., PVR_CULLING_CCW)
 *   uv_clamp  PVR UV clamp mode (e.g., PVR_UVCLAMP_UV)
 */
static inline void hacc_pal_hdr_compile(pvr_poly_hdr_t *hdr,
                                        pvr_list_t list,
                                        uint32_t bank,
                                        int tw,
                                        int th,
                                        pvr_ptr_t idx_tex,
                                        int filter,
                                        int culling,
                                        int uv_clamp) {
    pvr_poly_cxt_t cxt;
    const int fmt = PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_TWIDDLED
                    | PVR_TXRFMT_8BPP_PAL((int)(bank & HACC_PAL_BANK_MASK));

    pvr_poly_cxt_txr(&cxt, list, fmt, tw, th, idx_tex, filter);
    cxt.gen.culling = culling;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = uv_clamp;
    pvr_poly_compile(hdr, &cxt);
}

/*
 * Compile a PVR polygon header for PAL8 TURBO (LUT or VTX) with hardware offset colour
 * enabled (PVR_SPECULAR_ENABLE) so per-vertex oargb Fresnel rim adds in the TSP at zero
 * extra fill cost when oargb is 0.
 */
static inline void hacc_pal_hdr_compile_turbo(pvr_poly_hdr_t *hdr,
                                              pvr_list_t list,
                                              uint32_t bank,
                                              int tw,
                                              int th,
                                              pvr_ptr_t idx_tex,
                                              int filter,
                                              int culling,
                                              int uv_clamp) {
    pvr_poly_cxt_t cxt;
    const int fmt = PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_TWIDDLED
                    | PVR_TXRFMT_8BPP_PAL((int)(bank & HACC_PAL_BANK_MASK));

    pvr_poly_cxt_txr(&cxt, list, fmt, tw, th, idx_tex, filter);
    cxt.gen.culling = culling;
    cxt.gen.specular = PVR_SPECULAR_ENABLE;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = uv_clamp;
    pvr_poly_compile(hdr, &cxt);
}

#if defined(KSMA_MESH_H) && defined(KSMA_SQSEND_H)
/*
 * PAL TURBO LUT: submit a bone-transformed KSMA_MESH_STRIPS submesh through the
 * scheduled store-queue sender with oargb = 0. Expects XMTRX loaded and mv->oargb == 0.
 */
static inline void hacc_pal_turbo_lut_send(const ksma_mesh_t *mesh,
                                           const ksma_mesh_view_t *mv,
                                           uintptr_t *sq_addr) {
    if (!mesh || !mv || !sq_addr) {
        return;
    }
    ksma_mesh_send(mesh, mv, sq_addr);
}

/* Fast inner-loop Fresnel rim LUT lookup using hoisted table pointer and view scalars. */
static inline uint32_t hacc_pal_rim_fast_(const uint32_t *rim_tbl,
                                          uint32_t spare,
                                          const float n[4],
                                          shz_vec3_t view_s63) {
    uint32_t idx;

    if (!rim_tbl || spare == HACC_PAL_VTX_MATTE) {
        return 0u;
    }
    idx = (uint32_t)(int32_t)shz_fabsf(
        shz_vec3_dot(shz_vec3_init(n[0], n[1], n[2]), view_s63));
    if (idx > HACC_PAL_RIM_LUT_MASK) {
        idx = HACC_PAL_RIM_LUT_MASK;
    }
    return rim_tbl[idx];
}

/* Emit one already-transformed PAL TURBO VTX vertex using hoisted view scalars. */
static inline uint32_t hacc_pal_emit_vtx_(uint32_t sq,
                                          const ksma_mesh_vtx_t *v,
                                          shz_vec3_t p,
                                          float inv,
                                          float sx,
                                          float neg_sy,
                                          float cx,
                                          float cy,
                                          float zs,
                                          uint32_t oargb) {
    return ksma_sqsend_vtx_oargb(sq, v->cmd,
                                 shz_fmaf(p.x * sx, inv, cx),
                                 shz_fmaf(p.y * neg_sy, inv, cy),
                                 inv * zs, v->u, v->v, v->argb, oargb);
}

/*
 * PAL TURBO VTX (strip-order rigid bone): transform each vertex in vtx[0..count-1] by
 * XMTRX, sample the 64-entry Fresnel rim LUT with bone-local view_s63, and emit directly
 * to the store queues via ksma_sqsend_vtx_oargb in a single fused pass.
 * Software-pipelines 2 vertices per iteration with hoisted view scalars to avoid SQ-alias reloads.
 * Expects mesh classified KSMA_MESH_FAST (all vertices strictly in front of near_z).
 */
/* Software-pipelined 2-vertex transform, rim lookup, and SQ submit step. */
static inline uint32_t hacc_pal_emit_pair_(uint32_t sq,
                                           const ksma_mesh_vtx_t *v0,
                                           const ksma_mesh_vtx_t *v1,
                                           const float *n0,
                                           const float *n1,
                                           const uint32_t *rim_tbl,
                                           shz_vec3_t view_s63,
                                           float sx,
                                           float neg_sy,
                                           float cx,
                                           float cy,
                                           float zs) {
    const shz_vec3_t p0 = shz_xmtrx_transform_point3(shz_vec3_init(v0->x, v0->y, v0->z));
    const shz_vec3_t p1 = shz_xmtrx_transform_point3(shz_vec3_init(v1->x, v1->y, v1->z));
    const float inv0 = shz_invf_fsrra(p0.z);
    const uint32_t o0 = hacc_pal_rim_fast_(rim_tbl, v0->spare, n0, view_s63);
    const float inv1 = shz_invf_fsrra(p1.z);
    const uint32_t o1 = hacc_pal_rim_fast_(rim_tbl, v1->spare, n1, view_s63);

    sq = hacc_pal_emit_vtx_(sq, v0, p0, inv0, sx, neg_sy, cx, cy, zs, o0);
    return hacc_pal_emit_vtx_(sq, v1, p1, inv1, sx, neg_sy, cx, cy, zs, o1);
}

#if defined(__SH4__)
/* Scheduled SH-4 ASM rigid PAL8 strip emitter (zero spills, overlapped ftrv/fsrra/fipr). */
static inline uint32_t hacc_pal_turbo_vtx_send_strip_sh4_(const ksma_mesh_vtx_t *vtx,
                                                          const float (*normals)[4],
                                                          uint32_t count,
                                                          const ksma_mesh_view_t *mv,
                                                          const uint32_t *rim_tbl,
                                                          shz_vec3_t view_s63,
                                                          uint32_t sq) {
    const float vp[8] = {
        mv->sx, -mv->sy, mv->cx, mv->cy, mv->zs, view_s63.x, view_s63.y, view_s63.z
    };
    const float *vp_p = vp;
    const float *zs_p = &vp[4];
    const uint32_t c63 = HACC_PAL_RIM_LUT_MASK;
    uint32_t oargb = 0u;

    asm volatile(
        "fmov.s @%[vp]+, fr4\n\t"  "fmov.s @%[vp]+, fr5\n\t"
        "fmov.s @%[vp]+, fr6\n\t"  "fmov.s @%[vp]+, fr7\n\t"
        "add #4, %[vp]\n\t"
        "fmov.s @%[vp]+, fr8\n\t"  "fmov.s @%[vp]+, fr9\n\t"
        "fmov.s @%[vp]+, fr10\n\t" "fldi0 fr11\n"
        "0:\n\t"
        "fmov.s @%[vtx]+, fr0\n\t" "fmov.s @%[vtx]+, fr1\n\t"
        "fmov.s @%[vtx]+, fr2\n\t" "fldi1 fr3\n\t"
        "ftrv xmtrx, fv0\n\t"
        "fmov.s @%[nrm]+, fr12\n\t" "fmov.s @%[nrm]+, fr13\n\t"
        "fmov.s @%[nrm]+, fr14\n\t" "add #4, %[nrm]\n\t"
        "fldi0 fr15\n\t"           "fipr fv8, fv12\n\t"
        "fmov fr2, fr3\n\t"        "fmul fr3, fr3\n\t"
        "fsrra fr3\n\t"            "fabs fr15\n\t"
        "tst %[rim], %[rim]\n\t"   "bt 2f\n\t"
        "mov.l @(16,%[vtx]), r0\n\t" "cmp/eq #1, r0\n\t" "bt 2f\n\t"
        "ftrc fr15, fpul\n\t"      "sts fpul, r0\n\t"
        "cmp/gt %[c63], r0\n\t"    "bf 1f\n\t"
        "mov #63, r0\n"
        "1:\n\t"
        "shll2 r0\n\t"             "bra 3f\n\t"
        "mov.l @(r0,%[rim]), %[oa]\n"
        "2:\n\t"
        "mov #0, %[oa]\n"
        "3:\n\t"
        "fmov fr0, fr12\n\t"       "fmov fr3, fr0\n\t"
        "fmul fr4, fr12\n\t"       "fmov fr6, fr13\n\t"  "fmac fr0, fr12, fr13\n\t"
        "fmul fr5, fr1\n\t"        "fmov fr7, fr14\n\t"  "fmac fr0, fr1, fr14\n\t"
        "fmov.s @%[zsp], fr15\n\t" "fmul fr0, fr15\n\t"
        "mov #32, r0\n\t"          "xor r0, %[sq]\n\t"
        "mov.l @(12,%[vtx]), r0\n\t" "mov.l r0, @(0,%[sq])\n\t"
        "mov.l @(8,%[vtx]), r0\n\t"  "mov.l r0, @(24,%[sq])\n\t"
        "mov.l %[oa], @(28,%[sq])\n\t"
        "fmov.s @%[vtx]+, fr1\n\t" "fmov.s @%[vtx]+, fr2\n\t"
        "add #12, %[vtx]\n\t"      "pref @%[vtx]\n\t"    "pref @%[nrm]\n\t"
        "mov %[sq], r0\n\t"        "add #24, r0\n\t"
        "fmov.s fr2, @-r0\n\t"     "fmov.s fr1, @-r0\n\t"
        "fmov.s fr15, @-r0\n\t"    "fmov.s fr14, @-r0\n\t"
        "fmov.s fr13, @-r0\n\t"    "pref @%[sq]\n\t"
        "dt %[cnt]\n\t"            "bf 0b\n"
        : [vtx] "+&r" (vtx), [nrm] "+&r" (normals), [cnt] "+&r" (count),
          [sq] "+&r" (sq), [vp] "+&r" (vp_p), [oa] "=&r" (oargb)
        : [rim] "r" (rim_tbl), [zsp] "r" (zs_p), [c63] "r" (c63), "m" (vp)
        : "r0", "fr0", "fr1", "fr2", "fr3", "fr4", "fr5", "fr6", "fr7",
          "fr8", "fr9", "fr10", "fr11", "fr12", "fr13", "fr14", "fr15",
          "fpul", "t", "memory"
    );
    return sq;
}
#endif

static inline uint32_t hacc_pal_turbo_vtx_send_strip(const ksma_mesh_vtx_t *vtx,
                                                     const float (*normals)[4],
                                                     uint32_t count,
                                                     const ksma_mesh_view_t *mv,
                                                     const pvr_poly_hdr_t *hdr,
                                                     const hacc_pal_rim_lut_t *rim_lut,
                                                     shz_vec3_t view_s63,
                                                     uint32_t sq) {
    const uint32_t *rim_tbl = rim_lut ? rim_lut->entries : NULL;

    if (!vtx || !normals || !mv || count == 0u) {
        return sq;
    }
    if (hdr) {
        sq = ksma_sqsend_hdr(sq, hdr);
    }
#if defined(__SH4__)
    return hacc_pal_turbo_vtx_send_strip_sh4_(vtx, normals, count, mv, rim_tbl, view_s63, sq);
#else
    const float sx = mv->sx;
    const float neg_sy = -mv->sy;
    const float cx = mv->cx;
    const float cy = mv->cy;
    const float zs = mv->zs;
    uint32_t k = 0u;
    for (; k + 1u < count; k += 2u) {
        if (k + 3u < count) {
            SHZ_PREFETCH(&vtx[k + 2u]);
            SHZ_PREFETCH(&vtx[k + 3u]);
            SHZ_PREFETCH(&normals[k + 2u]);
        }
        sq = hacc_pal_emit_pair_(sq, &vtx[k], &vtx[k + 1u], normals[k], normals[k + 1u],
                                 rim_tbl, view_s63, sx, neg_sy, cx, cy, zs);
    }
    if (k < count) {
        const shz_vec3_t p0 = shz_xmtrx_transform_point3(
            shz_vec3_init(vtx[k].x, vtx[k].y, vtx[k].z));
        const uint32_t o0 = hacc_pal_rim_fast_(rim_tbl, vtx[k].spare, normals[k], view_s63);
        sq = hacc_pal_emit_vtx_(sq, &vtx[k], p0, shz_invf_fsrra(p0.z),
                                sx, neg_sy, cx, cy, zs, o0);
    }
    return sq;
#endif
}

/*
 * PAL TURBO VTX (indexed strip seam submesh): transform vertices indexed by
 * strips[0..strips_len-1] ([len, v0..v_{len-1}]) by XMTRX and emit directly to the
 * store queues with per-vertex oargb_arr[vi] rim colours in a single fused pass.
 */
static inline uint32_t hacc_pal_turbo_vtx_send_indexed(const ksma_mesh_vtx_t *vtx,
                                                       const uint32_t *oargb_arr,
                                                       const uint16_t *strips,
                                                       uint32_t strips_len,
                                                       const ksma_mesh_view_t *mv,
                                                       const pvr_poly_hdr_t *hdr,
                                                       uint32_t sq) {
    float sx;
    float neg_sy;
    float cx;
    float cy;
    float zs;
    uint32_t at = 0u;

    if (!vtx || !oargb_arr || !strips || !mv || strips_len == 0u) {
        return sq;
    }
    if (hdr) {
        sq = ksma_sqsend_hdr(sq, hdr);
    }
    sx = mv->sx;
    neg_sy = -mv->sy;
    cx = mv->cx;
    cy = mv->cy;
    zs = mv->zs;
    while (at < strips_len) {
        const uint32_t n = strips[at++];
        uint32_t k;

        for (k = 0u; k < n && (at + k) < strips_len; ++k) {
            const uint32_t vi = strips[at + k];
            const ksma_mesh_vtx_t *v = &vtx[vi];
            const shz_vec3_t p = shz_xmtrx_transform_point3(shz_vec3_init(v->x, v->y, v->z));
            const float inv = shz_invf_fsrra(p.z);
            const uint32_t cmd = (k + 1u == n) ? KSMA_SQSEND_CMD_EOL : KSMA_SQSEND_CMD_VTX;

            sq = ksma_sqsend_vtx_oargb(sq, cmd,
                                       shz_fmaf(p.x * sx, inv, cx),
                                       shz_fmaf(p.y * neg_sy, inv, cy),
                                       inv * zs, v->u, v->v,
                                       v->argb, oargb_arr[vi]);
        }
        at += n;
    }
    return sq;
}
#endif

/*
 * Shade and upload all 256 entries of lut directly into hardware PAL8 bank 0..3 using tune.
 */
static inline void hacc_pal_shade_bank_tuned(uint32_t bank,
                                             const hacc_pal_lut_t *lut,
                                             const hacc_pal_env_cfg_t *env_cfg,
                                             const hacc_pal_tune_t *tune,
                                             shz_vec3_t light_dir,
                                             shz_sincos_t yaw_sc) {
    const uint32_t base = (bank & HACC_PAL_BANK_MASK) * HACC_PAL_ENTRIES;
    hacc_pal_shade_ctx_t ctx;
    uint32_t e;

    if (!lut || !tune) {
        return;
    }
    hacc_pal_shade_ctx_init_(&ctx, env_cfg, tune);
    for (e = 0u; e < HACC_PAL_ENTRIES; ++e) {
        hacc_pal_lut_prefetch_next_(lut, e);
        pvr_set_pal_entry(base + e,
                          hacc_pal_shade_entry_ctx_(lut, e, &ctx, light_dir, yaw_sc));
    }
}

/*
 * Shade and upload all 256 entries into hardware PAL8 bank 0..3 using matte_tune for
 * matte entries (mask == 0) and metal_tune for metallic entries (mask > 0).
 */
static inline void hacc_pal_shade_bank_split(uint32_t bank,
                                             const hacc_pal_lut_t *lut,
                                             const hacc_pal_env_cfg_t *env_cfg,
                                             const hacc_pal_tune_t *metal_tune,
                                             const hacc_pal_tune_t *matte_tune,
                                             shz_vec3_t light_dir,
                                             shz_sincos_t yaw_sc) {
    const uint32_t base = (bank & HACC_PAL_BANK_MASK) * HACC_PAL_ENTRIES;
    hacc_pal_shade_ctx_t metal_ctx;
    hacc_pal_shade_ctx_t matte_ctx;
    uint32_t e;

    if (!lut || !metal_tune || !matte_tune) {
        return;
    }
    hacc_pal_shade_ctx_init_(&metal_ctx, env_cfg, metal_tune);
    hacc_pal_shade_ctx_init_(&matte_ctx, env_cfg, matte_tune);
    for (e = 0u; e < HACC_PAL_ENTRIES; ++e) {
        hacc_pal_lut_prefetch_next_(lut, e);
        if (lut->mask[e] == 0u) {
            pvr_set_pal_entry(base + e,
                              hacc_pal_shade_matte_entry_(lut, e, matte_ctx.amb_base,
                                                          matte_ctx.bump_diff, light_dir));
        } else {
            pvr_set_pal_entry(base + e,
                              hacc_pal_shade_entry_ctx_(lut, e, &metal_ctx, light_dir, yaw_sc));
        }
    }
}

/*
 * Shade and upload all 256 entries of lut directly into hardware PAL8 bank 0..3.
 * Expects the active frame palette format to be HACC_PALETTE_ARGB8888.
 */
static inline void hacc_pal_shade_bank(uint32_t bank,
                                       const hacc_pal_lut_t *lut,
                                       const hacc_pal_env_cfg_t *env_cfg,
                                       shz_vec3_t light_dir,
                                       shz_sincos_t yaw_sc) {
    const hacc_pal_tune_t def = {
        HACC_PAL_AMB_BASE, HACC_PAL_BUMP_DIFF, 1.0f, HACC_PAL_RIM_GAIN,
        HACC_PAL_RIM_R, HACC_PAL_RIM_G, HACC_PAL_RIM_B
    };

    hacc_pal_shade_bank_tuned(bank, lut, env_cfg, &def, light_dir, yaw_sc);
}
#endif

#endif
