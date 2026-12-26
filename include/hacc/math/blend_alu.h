/*
 * HACC Math: Atomic TSP ALU operations, single-pass oargb FMA, and R0.a/ACC2.a alpha lanes.
 *
 * File: include/hacc/math/blend_alu.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_MATH_BLEND_ALU_H
#define HACC_MATH_BLEND_ALU_H

#include <stdbool.h>
#include <stdint.h>
#include "../core/types.h"
#include "../core/sq.h"
#include "layer_depth.h"

/* Largest value of one 8-bit colour channel. */
#define HACC_ALU_CHANNEL_MAX  255u

/* Depth step between two layers drawn on top of each other. */
#define HACC_ALU_LAYER_Z_STEP 1.0f

/* Clamp a channel sum to 0..255. */
static inline uint32_t hacc_clamp255(uint32_t v) {
    if (v > HACC_ALU_CHANNEL_MAX) {
        return HACC_ALU_CHANNEL_MAX;
    }
    return v;
}

/* Multiply weight as the Holly blender sees it: 255 counts as 256, so 255 means "times 1". */
static inline uint32_t hacc_kbyte(uint32_t x) {
    return x + (x == HACC_ALU_CHANNEL_MAX);
}

/*
 * CPU reference for the one-layer multiply-add on one 8-bit channel:
 * clamp(((tex * k(gain)) >> 8) + bias), where k is hacc_kbyte.
 */
static inline uint32_t hacc_fma_ref_u8(uint8_t tex, uint8_t gain, uint8_t bias) {
    return hacc_clamp255(((uint32_t)tex * hacc_kbyte(gain) >> 8) + (uint32_t)bias);
}

#ifdef _arch_dreamcast
#include <kos.h>

/*
 * Ready-made polygon headers for the untextured blend operations. R0 is the primary
 * accumulation buffer and R1 (ACC2) is the secondary one.
 */
typedef struct hacc_alu {
    pvr_poly_hdr_t hdr_col_inv_r0;
    pvr_poly_hdr_t hdr_col_add_r0;
    pvr_poly_hdr_t hdr_col_mul_r0;
    pvr_poly_hdr_t hdr_col_2x_r0;
    pvr_poly_hdr_t hdr_col_inv_r1;
    pvr_poly_hdr_t hdr_col_add_r1;
    pvr_poly_hdr_t hdr_col_add_r1_to_r0;
    pvr_poly_hdr_t hdr_col_mul_r1_to_r0;
    pvr_poly_hdr_t hdr_alpha_lerp_r0;
    pvr_poly_hdr_t hdr_alpha_acc2_lerp_r0;
} hacc_alu_t;

/*
 * Compile every header in a with the depth settings in depth: screen layers or surface
 * layers (see layer_depth.h). The blend modes are the same either way; only the depth test differs.
 * Call once at load time, after pvr_init.
 */
static inline void hacc_alu_init_depth(hacc_alu_t *a, const hacc_layer_depth_t *depth) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    hacc_layer_depth_apply(&cxt, depth, false);

    cxt.blend.src = PVR_BLEND_INVDESTCOLOR;
    cxt.blend.dst = PVR_BLEND_ZERO;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&a->hdr_col_inv_r0, &cxt);

    cxt.blend.dst_enable = true;
    pvr_poly_compile(&a->hdr_col_inv_r1, &cxt);

    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ONE;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&a->hdr_col_add_r0, &cxt);

    cxt.blend.dst_enable = true;
    pvr_poly_compile(&a->hdr_col_add_r1, &cxt);

    cxt.blend.src = PVR_BLEND_ZERO;
    cxt.blend.dst = PVR_BLEND_DESTCOLOR;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&a->hdr_col_mul_r0, &cxt);

    cxt.blend.src = PVR_BLEND_DESTCOLOR;
    cxt.blend.dst = PVR_BLEND_ONE;
    pvr_poly_compile(&a->hdr_col_2x_r0, &cxt);

    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ONE;
    cxt.blend.src_enable = true;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&a->hdr_col_add_r1_to_r0, &cxt);

    cxt.blend.src = PVR_BLEND_ZERO;
    cxt.blend.dst = PVR_BLEND_DESTCOLOR;
    cxt.blend.src_enable = true;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&a->hdr_col_mul_r1_to_r0, &cxt);

    /* Blend by the alpha stored in R0: out = src * R0.a + R0 * (1 - R0.a). */
    cxt.blend.src = PVR_BLEND_DESTALPHA;
    cxt.blend.dst = PVR_BLEND_INVDESTALPHA;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&a->hdr_alpha_lerp_r0, &cxt);

    /* The same blend with R1 as the source: R0 = R1 * R0.a + R0 * (1 - R0.a). */
    cxt.blend.src_enable = true;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&a->hdr_alpha_acc2_lerp_r0, &cxt);
}

/* Compile every header in a for screen layers. Call once at load time, after pvr_init. */
/* kosmos:node
   id: hacc.alu.init
   title: ALU blend init
   call: hacc_alu_init
   stage: setup
   arg: a runtime
   see: docs/HACC_SPEC.md
*/
static inline void hacc_alu_init(hacc_alu_t *a) {
    const hacc_layer_depth_t depth = HACC_LAYER_DEPTH_SCREEN_INIT;

    hacc_alu_init_depth(a, &depth);
}

/*
 * Compile a textured header that multiplies and adds in one layer:
 * clamp(tex * argb + oargb). fmt, tw, th, tex and filter are passed to pvr_poly_cxt_txr.
 * Draw with hacc_sq_rect_oargb so each vertex carries the offset colour.
 */
static inline void hacc_fma_compile_hdr(pvr_poly_hdr_t *hdr,
                                        pvr_list_t list,
                                        int fmt,
                                        int tw,
                                        int th,
                                        pvr_ptr_t tex,
                                        int filter) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, list, fmt, tw, th, tex, filter);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.specular = true;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    if (list == PVR_LIST_TR_POLY) {
        cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    }
    pvr_poly_compile(hdr, &cxt);
}

/*
 * The functions below each draw one full-screen layer of w x h pixels at depth z into the
 * open translucent list. Layers blend in depth order, so give each one a larger z than the
 * layer before it.
 */

/* R0 = 255 - R0. */
static inline void hacc_math_inv_r0(const hacc_alu_t *a, float w, float h, float z) {
    hacc_sq_rect(&a->hdr_col_inv_r0, 0.0f, 0.0f, w, h, z,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
}

/* R0 = clamp(R0 * 2). */
static inline void hacc_math_shl1_r0(const hacc_alu_t *a, float w, float h, float z) {
    hacc_sq_rect(&a->hdr_col_2x_r0, 0.0f, 0.0f, w, h, z,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
}

/* R0 = clamp(R0 + col). */
/* kosmos:node
   id: hacc.alu.add_col_r0
   title: ALU add colour R0
   call: hacc_math_add_col_r0
   stage: frame
   arg: a runtime
   arg: w float "Width" min=1 max=640 default=640 unit=px
   arg: h float "Height" min=1 max=480 default=480 unit=px
   arg: z float "Depth" min=0 default=1
   arg: col int "Colour ARGB"
   see: docs/HACC_SPEC.md
*/
static inline void hacc_math_add_col_r0(const hacc_alu_t *a,
                                        float w,
                                        float h,
                                        float z,
                                        uint32_t col) {
    hacc_sq_rect(&a->hdr_col_add_r0, 0.0f, 0.0f, w, h, z,
                 0.0f, 0.0f, 1.0f, 1.0f, col, col);
}

/* R0 = (R0 * k(col)) >> 8. */
/* kosmos:node
   id: hacc.alu.mul_col_r0
   title: ALU mul colour R0
   call: hacc_math_mul_col_r0
   stage: frame
   arg: a runtime
   arg: w float "Width" min=1 max=640 default=640 unit=px
   arg: h float "Height" min=1 max=480 default=480 unit=px
   arg: z float "Depth" min=0 default=1
   arg: col int "Colour ARGB"
   see: docs/HACC_SPEC.md
*/
static inline void hacc_math_mul_col_r0(const hacc_alu_t *a,
                                        float w,
                                        float h,
                                        float z,
                                        uint32_t col) {
    hacc_sq_rect(&a->hdr_col_mul_r0, 0.0f, 0.0f, w, h, z,
                 0.0f, 0.0f, 1.0f, 1.0f, col, col);
}

/* R1 = 255 - R1. */
static inline void hacc_math_inv_r1(const hacc_alu_t *a, float w, float h, float z) {
    hacc_sq_rect(&a->hdr_col_inv_r1, 0.0f, 0.0f, w, h, z,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
}

/* R1 = clamp(R1 + col). */
static inline void hacc_math_add_col_r1(const hacc_alu_t *a,
                                        float w,
                                        float h,
                                        float z,
                                        uint32_t col) {
    hacc_sq_rect(&a->hdr_col_add_r1, 0.0f, 0.0f, w, h, z,
                 0.0f, 0.0f, 1.0f, 1.0f, col, col);
}

/* R0 = clamp(R0 + R1). */
static inline void hacc_math_add_r1_to_r0(const hacc_alu_t *a, float w, float h, float z) {
    hacc_sq_rect(&a->hdr_col_add_r1_to_r0, 0.0f, 0.0f, w, h, z,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
}

/* R0 = (R0 * k(R1)) >> 8. tint is the vertex colour of the layer. */
static inline void hacc_math_mul_r1_to_r0(const hacc_alu_t *a,
                                          float w,
                                          float h,
                                          float z,
                                          uint32_t tint) {
    hacc_sq_rect(&a->hdr_col_mul_r1_to_r0, 0.0f, 0.0f, w, h, z,
                 0.0f, 0.0f, 1.0f, 1.0f, tint, tint);
}

/* Saturating subtract: R0 = max(R0 - col, 0). Uses 3 layers, at z0, z0 + 1 and z0 + 2. */
static inline void hacc_math_sub_col_r0(const hacc_alu_t *a,
                                        float w,
                                        float h,
                                        float z0,
                                        uint32_t col) {
    hacc_math_inv_r0(a, w, h, z0);
    hacc_math_add_col_r0(a, w, h, z0 + HACC_ALU_LAYER_Z_STEP, col);
    hacc_math_inv_r0(a, w, h, z0 + 2.0f * HACC_ALU_LAYER_Z_STEP);
}

/* Saturating subtract: R0 = max(R0 - R1, 0). Uses 3 layers, at z0, z0 + 1 and z0 + 2. */
static inline void hacc_math_sub_r1_from_r0(const hacc_alu_t *a, float w, float h, float z0) {
    hacc_math_inv_r0(a, w, h, z0);
    hacc_math_add_r1_to_r0(a, w, h, z0 + HACC_ALU_LAYER_Z_STEP);
    hacc_math_inv_r0(a, w, h, z0 + 2.0f * HACC_ALU_LAYER_Z_STEP);
}

/*
 * Keep only what is brighter than thr: R1 = max(R1 - thr, 0). Uses 3 layers, at z0, z0 + 1
 * and z0 + 2.
 */
static inline void hacc_math_thresh_r1(const hacc_alu_t *a,
                                       float w,
                                       float h,
                                       float z0,
                                       uint32_t thr) {
    hacc_math_inv_r1(a, w, h, z0);
    hacc_math_add_col_r1(a, w, h, z0 + HACC_ALU_LAYER_Z_STEP, thr);
    hacc_math_inv_r1(a, w, h, z0 + 2.0f * HACC_ALU_LAYER_Z_STEP);
}

/* Blend by the alpha stored in R0: R0.rgb = col * R0.a + R0.rgb * (1 - R0.a). */
static inline void hacc_math_alpha_lerp_col_r0(const hacc_alu_t *a,
                                               float w,
                                               float h,
                                               float z,
                                               uint32_t col) {
    hacc_sq_rect(&a->hdr_alpha_lerp_r0, 0.0f, 0.0f, w, h, z,
                 0.0f, 0.0f, 1.0f, 1.0f, col, col);
}

/* Blend R1 into R0 by the alpha stored in R0: R0.rgb = R1.rgb * R0.a + R0.rgb * (1 - R0.a). */
static inline void hacc_math_alpha_lerp_acc2_r0(const hacc_alu_t *a, float w, float h, float z) {
    hacc_sq_rect(&a->hdr_alpha_acc2_lerp_r0, 0.0f, 0.0f, w, h, z,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
}
#endif

#endif
