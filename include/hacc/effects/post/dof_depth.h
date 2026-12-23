/*
 * HACC Effect: Hardware ISP Depth-Gated Depth of Field & Radial Scope Focus Ring.
 *
 * File: include/hacc/effects/post/dof_depth.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * PURPOSE.
 *   Produces cinematic out-of-focus background blur for cutscenes and sniper/binocular scopes
 *   on PowerVR2 with ZERO CPU readback and ZERO separate depth texture:
 *     - Reuses the 128x64 blurred scene RTT from retained bloom (0-16 KB extra VRAM).
 *     - Draws one full-screen translucent quad at `inv_z = 1.0f / focal_far_m` with
 *       `PVR_DEPTHCMP_GREATER` and `PVR_DEPTHWRITE_DISABLE`, letting the ISP hardware Z-test
 *       keep foreground subjects razor sharp while blurring everything behind the focal plane.
 *     - Provides `hacc_dof_scope_ring()` to generate a radial vertex-alpha ring (sharp centre,
 *       blurred periphery) for first-person scopes and binoculars.
 *
 * RECOMMENDED.
 *   - Start with: `focal_far_m = 14.0f` (cutscenes) or `25.0f` (open vistas),
 *     `blur_alpha = 0.65f`, `scope_inner_r = 0.42f`, `scope_outer_r = 0.92f`.
 *   - Do: share the blurred RTT produced by retained bloom and emit the DoF quad inside the
 *     main `PVR_LIST_TR_POLY` list after opaque geometry.
 *   - Do not: enable `PVR_DEPTHWRITE_ENABLE` on the DoF quad or read back the Z-buffer.
 *
 * BUDGET.
 *   - VRAM: 0 KB extra when sharing retained bloom RTT (16 KB standalone 128x64 RGB565).
 *   - Fill-rate: ~2.0-3.5 ms on out-of-focus tiles at 640x480.
 *   - CPU readback: 0 bytes.
 *
 * Wiki page: wiki/dof_depth.md
 */

#ifndef HACC_EFFECTS_DOF_DEPTH_H
#define HACC_EFFECTS_DOF_DEPTH_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Parameters for hardware ISP depth-gated Depth of Field. */
typedef struct hacc_dof_params {
    float focal_far_m;   /**< \brief Distance beyond which background blends into the blur RTT. */
    float blur_alpha;    /**< \brief Peak blend alpha (0..1) for out-of-focus pixels. */
    float scope_inner_r; /**< \brief Normalised sharp centre radius for scope focus ring. */
    float scope_outer_r; /**< \brief Normalised full-blur outer radius for scope focus ring. */
} hacc_dof_params_t;

/** \brief Compute PowerVR2 `inv_z` depth value placed on the full-screen DoF quad. */
static inline float hacc_dof_inv_z(float focal_far_m) {
    if (focal_far_m < 0.25f) {
        focal_far_m = 0.25f;
    }
    return 1.0f / focal_far_m;
}

/** \brief Convert blur alpha (0..1) into a packed white ARGB vertex colour. */
static inline uint32_t hacc_dof_tint_argb(float blur_alpha) {
    uint32_t a;

    if (blur_alpha < 0.0f) {
        blur_alpha = 0.0f;
    } else if (blur_alpha > 1.0f) {
        blur_alpha = 1.0f;
    }
    a = (uint32_t)(blur_alpha * 255.0f + 0.5f);
    return (a << 24) | 0x00FFFFFFu;
}

/** \brief Compute radial scope-ring blur alpha (0 inside inner radius, peak outside outer). */
static inline float hacc_dof_scope_alpha(const hacc_dof_params_t *p, float norm_radius) {
    float t;

    if (norm_radius <= p->scope_inner_r) {
        return 0.0f;
    }
    if (norm_radius >= p->scope_outer_r || p->scope_outer_r <= p->scope_inner_r) {
        return p->blur_alpha;
    }
    t = (norm_radius - p->scope_inner_r) / (p->scope_outer_r - p->scope_inner_r);
    return t * t * (3.0f - 2.0f * t) * p->blur_alpha;
}

#ifdef _arch_dreamcast
#include <dc/pvr.h>

/** \brief Build a PVR translucent header that tests against opaque depth without writing Z. */
static inline void hacc_dof_build_cxt(pvr_poly_cxt_t *cxt,
                                      pvr_ptr_t blur_tex,
                                      int tex_w,
                                      int tex_h) {
    pvr_poly_cxt_txr(cxt, PVR_LIST_TR_POLY, PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED,
                     tex_w, tex_h, blur_tex, PVR_FILTER_BILINEAR);
    cxt->gen.culling = PVR_CULLING_NONE;
    cxt->depth.comparison = PVR_DEPTHCMP_GREATER;
    cxt->depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt->blend.src = PVR_BLEND_SRCALPHA;
    cxt->blend.dst = PVR_BLEND_INVSRCALPHA;
    cxt->txr.env = PVR_TXRENV_MODULATE;
    cxt->txr.uv_clamp = PVR_UVCLAMP_UV;
}
#endif

#ifdef __cplusplus
}
#endif

#endif /* HACC_EFFECTS_DOF_DEPTH_H */
