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
#define HACC_PAL_SHEEN_BASE     0.22f
#define HACC_PAL_SHEEN_SPEC     0.78f
#define HACC_PAL_ENV_SCALE      0.45f
#define HACC_PAL_ENV_CENTER     0.5f
#define HACC_PAL_RIM_GAIN       0.48f
#define HACC_PAL_RIM_R          65.0f
#define HACC_PAL_RIM_G          175.0f
#define HACC_PAL_RIM_B          255.0f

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
    const uint32_t cr = (uint32_t)shz_clampf(r, 0.0f, 255.0f);
    const uint32_t cg = (uint32_t)shz_clampf(g, 0.0f, 255.0f);
    const uint32_t cb = (uint32_t)shz_clampf(b, 0.0f, 255.0f);

    return HACC_PAL_ALPHA_OPAQUE | (cr << 16) | (cg << 8) | cb;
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
    uint32_t e;

    if (!lut || !rgb || !normals) {
        return;
    }
    for (e = 0u; e < HACC_PAL_ENTRIES; ++e) {
        const uint32_t col = rgb[e];
        const shz_vec3_t raw = shz_vec3_init(normals[e][0], normals[e][1], normals[e][2]);
        const shz_vec3_t n = shz_vec3_normalize_safe(raw);
        const float ev = shz_fmaf(-HACC_PAL_ENV_SCALE, n.y, HACC_PAL_ENV_CENTER);
        const uint32_t y = (uint32_t)(shz_clampf(ev, 0.0f, HACC_PAL_UV_MAX) * (float)env_side);
        const uint8_t m_byte = mask ? mask[e] : (uint8_t)HACC_PAL_CHANNEL_MAX;
        const float m_f = (float)m_byte * HACC_PAL_INV_255;

        lut->rgb_r[e] = (float)((col >> 16) & HACC_PAL_CHANNEL_MAX);
        lut->rgb_g[e] = (float)((col >> 8) & HACC_PAL_CHANNEL_MAX);
        lut->rgb_b[e] = (float)(col & HACC_PAL_CHANNEL_MAX);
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

/* Shade one PAL8 entry with full 3D (n . light_dir) bump lighting and masked env sheen. */
static inline uint32_t hacc_pal_shade_entry_(const hacc_pal_lut_t *lut,
                                             uint32_t e,
                                             const hacc_pal_env_cfg_t *env_cfg,
                                             shz_vec3_t light_dir,
                                             shz_sincos_t yaw_sc) {
    const shz_vec3_t n = shz_vec3_init(lut->nx[e], lut->ny[e], lut->nz[e]);
    const float ndl = shz_clampf(shz_vec3_dot(n, light_dir), 0.0f, 1.0f);
    const float level = shz_clampf(shz_fmaf(HACC_PAL_BUMP_DIFF, ndl, HACC_PAL_AMB_BASE),
                                   0.0f, 1.0f);
    const uint32_t base = hacc_pal_pack_rgb_(lut->rgb_r[e] * level,
                                             lut->rgb_g[e] * level,
                                             lut->rgb_b[e] * level);
    const float mg = lut->mask_gain[e];
    uint32_t sheen = 0u;

    if (mg > 0.0f && env_cfg && env_cfg->env_map && env_cfg->env_side > 0u) {
        const float spec = mg * shz_fmaf(HACC_PAL_SHEEN_SPEC, ndl * ndl, HACC_PAL_SHEEN_BASE);
        const float graz = 1.0f - shz_clampf(n.z, 0.0f, 1.0f);
        const float rim = graz * graz * mg * HACC_PAL_RIM_GAIN;
        const float eu = shz_fmaf(lut->s0_scale[e], yaw_sc.cos,
                                  shz_fmaf(lut->s1_scale[e], yaw_sc.sin, HACC_PAL_ENV_CENTER));
        const uint32_t x = (uint32_t)(shz_clampf(eu, 0.0f, HACC_PAL_UV_MAX)
                                      * (float)env_cfg->env_side);
        const uint32_t env = env_cfg->env_map[lut->ev_row[e] + x];
        const float er = shz_fmaf((float)((env >> 16) & HACC_PAL_CHANNEL_MAX),
                                  spec * env_cfg->tint_r, rim * HACC_PAL_RIM_R);
        const float eg = shz_fmaf((float)((env >> 8) & HACC_PAL_CHANNEL_MAX),
                                  spec * env_cfg->tint_g, rim * HACC_PAL_RIM_G);
        const float eb = shz_fmaf((float)(env & HACC_PAL_CHANNEL_MAX),
                                  spec * env_cfg->tint_b, rim * HACC_PAL_RIM_B);

        sheen = hacc_pal_pack_rgb_(er, eg, eb);
    }
    return ksma_colour_rgb_add(base, sheen);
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
 * Shade and upload all 256 entries of lut directly into hardware PAL8 bank 0..3.
 * Expects the active frame palette format to be HACC_PALETTE_ARGB8888.
 */
static inline void hacc_pal_shade_bank(uint32_t bank,
                                       const hacc_pal_lut_t *lut,
                                       const hacc_pal_env_cfg_t *env_cfg,
                                       shz_vec3_t light_dir,
                                       shz_sincos_t yaw_sc) {
    const uint32_t base = (bank & HACC_PAL_BANK_MASK) * HACC_PAL_ENTRIES;
    uint32_t e;

    if (!lut) {
        return;
    }
    for (e = 0u; e < HACC_PAL_ENTRIES; ++e) {
        pvr_set_pal_entry(base + e, hacc_pal_shade_entry_(lut, e, env_cfg, light_dir, yaw_sc));
    }
}
#endif

#endif
