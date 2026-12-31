/*
 * HACC Hybrid (optional SH-4 helper): single-pass fused diffuse + env/specular vertex blend.
 *
 * File: include/hacc/hybrid/fused_blend.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * Evaluates specular + Fresnel glow, sphere-map reflection UVs, environment sampling, and
 * saturated additive blending on the SH-4 using SH4ZAM and KOSMOS Maths. Used for medium-LOD
 * surfaces and locked mirror/chrome slots (such as visors) that combine diffuse and sheen
 * into a single vertex colour pass.
 */

#ifndef HACC_HYBRID_FUSED_BLEND_H
#define HACC_HYBRID_FUSED_BLEND_H

#include <stddef.h>
#include <stdint.h>
#include <sh4zam/shz_sh4zam.h>
#include "ksma_colour.h"

/* Packing and reflection UV constants for fused vertex shading. */
#define HACC_FUSED_ALPHA_OPAQUE 0xff000000u
#define HACC_FUSED_CHANNEL_MAX  255u
#define HACC_FUSED_UV_MAX       0.999f
#define HACC_FUSED_REFL_SCALE   0.49f
#define HACC_FUSED_REFL_CENTER  0.5f
#define HACC_FUSED_SPEC_WEIGHT  0.92f
#define HACC_FUSED_FRES_WEIGHT  0.42f

/*
 * Configuration for single-pass fused environment sheen added onto vertex diffuse colour.
 *   env_map      square ARGB8888 environment map of size env_side * env_side
 *   env_side     width and height of env_map in texels
 *   gain_r       red environment tint multiplier
 *   gain_g       green environment tint multiplier
 *   gain_b       blue environment tint multiplier
 *   base_chrome  minimum sheen floor before specular/Fresnel glow (0..1)
 *   glow_scale   multiplier applied to hacc_fused_spec_glow before clamping to 0..1
 */
typedef struct hacc_fused_cfg {
    const uint32_t *env_map;
    uint32_t env_side;
    float gain_r;
    float gain_g;
    float gain_b;
    float base_chrome;
    float glow_scale;
} hacc_fused_cfg_t;

/* Clamp float RGB channels to 0..255 and pack an opaque ARGB8888 colour. */
static inline uint32_t hacc_fused_pack_rgb_(float r, float g, float b) {
    const uint32_t cr = (uint32_t)(int32_t)shz_clampf(r, 0.0f, 255.0f);
    const uint32_t cg = (uint32_t)(int32_t)shz_clampf(g, 0.0f, 255.0f);
    const uint32_t cb = (uint32_t)(int32_t)shz_clampf(b, 0.0f, 255.0f);

    return HACC_FUSED_ALPHA_OPAQUE | (cr << 16) | (cg << 8) | cb;
}

/*
 * Compute combined Phong (exponent 8) specular and cubic Fresnel glow in 0..1.
 *   normal  unit surface normal in object space
 *   view    unit vector from vertex to camera in object space
 *   light   unit vector from vertex to key light in object space
 *   refl    optional output receiving the normalised reflection vector (may be NULL)
 */
static inline float hacc_fused_spec_glow(shz_vec3_t normal,
                                         shz_vec3_t view,
                                         shz_vec3_t light,
                                         shz_vec3_t *refl) {
    const float ndv = shz_vec3_dot(normal, view);
    const float fres_t = 1.0f - shz_clampf(ndv, 0.0f, 1.0f);
    const float fres = fres_t * fres_t * fres_t;
    shz_vec3_t r = shz_vec3_sub(shz_vec3_scale(normal, 2.0f * ndv), view);
    float spec;

    r = shz_vec3_normalize(r);
    if (refl) {
        *refl = r;
    }
    spec = shz_clampf(shz_vec3_dot(r, light), 0.0f, 1.0f);
    spec = spec * spec;
    spec = spec * spec;
    spec = spec * spec;
    return shz_clampf(shz_fmaf(spec, HACC_FUSED_SPEC_WEIGHT, fres * HACC_FUSED_FRES_WEIGHT),
                      0.0f, 1.0f);
}

/*
 * Project an object-space reflection vector rotated by yaw_sc into sphere-map UVs.
 *   refl    unit reflection vector in object space
 *   yaw_sc  shz_sincosf of the object's world yaw angle
 *   u, v    output texture coordinates in [0.01, 0.99]
 */
static inline void hacc_fused_refl_uv(shz_vec3_t refl,
                                      shz_sincos_t yaw_sc,
                                      float *u,
                                      float *v) {
    const float wx = shz_fmaf(yaw_sc.cos, refl.x, yaw_sc.sin * refl.z);

    if (u) {
        *u = shz_fmaf(HACC_FUSED_REFL_SCALE, wx, HACC_FUSED_REFL_CENTER);
    }
    if (v) {
        *v = shz_fmaf(-HACC_FUSED_REFL_SCALE, refl.y, HACC_FUSED_REFL_CENTER);
    }
}

/*
 * Sample a square ARGB8888 environment map at (u, v) and scale each RGB channel by gain.
 * Returns opaque black when env_map is NULL or env_side is 0.
 */
static inline uint32_t hacc_fused_sample_env(const uint32_t *env_map,
                                             uint32_t env_side,
                                             float u,
                                             float v,
                                             float gain_r,
                                             float gain_g,
                                             float gain_b) {
    const float side_f = (float)(int32_t)env_side;
    uint32_t x;
    uint32_t y;
    uint32_t rgb;
    float er;
    float eg;
    float eb;

    if (!env_map || env_side == 0u) {
        return HACC_FUSED_ALPHA_OPAQUE;
    }
    x = (uint32_t)(int32_t)(shz_clampf(u, 0.0f, HACC_FUSED_UV_MAX) * side_f);
    y = (uint32_t)(int32_t)(shz_clampf(v, 0.0f, HACC_FUSED_UV_MAX) * side_f);
    rgb = env_map[y * env_side + x];
    er = (float)(int32_t)((rgb >> 16) & HACC_FUSED_CHANNEL_MAX) * gain_r;
    eg = (float)(int32_t)((rgb >> 8) & HACC_FUSED_CHANNEL_MAX) * gain_g;
    eb = (float)(int32_t)(rgb & HACC_FUSED_CHANNEL_MAX) * gain_b;
    return hacc_fused_pack_rgb_(er, eg, eb);
}

/*
 * Shade one vertex by adding environment sheen onto its diffuse ARGB8888 colour.
 *   base_argb  diffuse vertex colour (ARGB8888)
 *   normal     unit surface normal in object space
 *   view       unit direction to camera in object space
 *   light      unit direction to key light in object space
 *   yaw_sc     shz_sincosf of the object's world yaw angle
 *   cfg        fused environment configuration (NULL returns base_argb unchanged)
 *   out_ru     optional output for reflection U (may be NULL)
 *   out_rv     optional output for reflection V (may be NULL)
 *   out_glow   optional output for raw specular/Fresnel glow 0..1 (may be NULL)
 * Returns saturated ARGB8888 sum via ksma_colour_rgb_add.
 */
static inline uint32_t hacc_fused_shade_vtx(uint32_t base_argb,
                                            shz_vec3_t normal,
                                            shz_vec3_t view,
                                            shz_vec3_t light,
                                            shz_sincos_t yaw_sc,
                                            const hacc_fused_cfg_t *cfg,
                                            float *out_ru,
                                            float *out_rv,
                                            float *out_glow) {
    shz_vec3_t refl;
    float glow;
    float ru;
    float rv;
    float chrome;
    uint32_t sheen;

    if (!cfg) {
        return base_argb;
    }
    glow = hacc_fused_spec_glow(normal, view, light, &refl);
    hacc_fused_refl_uv(refl, yaw_sc, &ru, &rv);
    if (out_ru) {
        *out_ru = ru;
    }
    if (out_rv) {
        *out_rv = rv;
    }
    if (out_glow) {
        *out_glow = glow;
    }
    chrome = shz_clampf(shz_fmaf(cfg->glow_scale, glow, cfg->base_chrome), 0.0f, 1.0f);
    sheen = hacc_fused_sample_env(cfg->env_map, cfg->env_side, ru, rv,
                                  chrome * cfg->gain_r,
                                  chrome * cfg->gain_g,
                                  chrome * cfg->gain_b);
    return ksma_colour_rgb_add(base_argb, sheen);
}

#endif
