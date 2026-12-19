/*
 * HACC Math: Reusable texture sampler headers, 2-tap and 3-tap blur, and sun-march depth.
 *
 * File: include/hacc/math/sample.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_MATH_SAMPLE_H
#define HACC_MATH_SAMPLE_H

#include <stdbool.h>
#include <stdint.h>
#include "../core/types.h"
#include "../core/sq.h"
#include "layer_depth.h"

#ifdef _arch_dreamcast
#include <kos.h>

/* Depth step between two layers drawn on top of each other. */
#define HACC_SAMPLE_LAYER_Z_STEP 1.0f

/*
 * Ready-made polygon headers for one texture, one per way of drawing it. R0 is the primary
 * accumulation buffer and R1 (ACC2) is the secondary one. The _op headers go in the opaque
 * list; the rest go in the translucent list.
 */
typedef struct hacc_sampler {
    pvr_poly_hdr_t hdr_op;
    pvr_poly_hdr_t hdr_clamp_op;
    pvr_poly_hdr_t hdr_mod_op;
    pvr_poly_hdr_t hdr_mod_add_r0;
    pvr_poly_hdr_t hdr_mul_r0;
    pvr_poly_hdr_t hdr_mul_inv_r0;
    pvr_poly_hdr_t hdr_acc2_mod_load;
    pvr_poly_hdr_t hdr_acc2_mod_add;
    pvr_poly_hdr_t hdr_r1_load;
} hacc_sampler_t;

/*
 * The settings hacc_sampler_init_opts takes besides the texture itself.
 *   filter    KallistiOS texture filter (PVR_FILTER_NONE, PVR_FILTER_BILINEAR, ...)
 *   uv_clamp  KallistiOS clamp setting; PVR_UVCLAMP_NONE lets the texture tile
 *   culling   KallistiOS culling mode, the same for every header
 *   depth     the depth settings: screen layers or surface layers (see layer_depth.h)
 *   mipmap    true when the texture data holds a mipmap chain
 */
typedef struct hacc_sampler_opts {
    int                filter;
    int                uv_clamp;
    int                culling;
    hacc_layer_depth_t depth;
    bool               mipmap;
} hacc_sampler_opts_t;

/*
 * Compile every header in s for one texture. fmt, tex_w and tex_h are the KallistiOS texture
 * format and size; opts holds the rest. With surface depth the opaque headers test and write
 * depth, and the translucent ones use "nearer or equal" and write none. Call once at load
 * time.
 */
static inline void hacc_sampler_init_opts(hacc_sampler_t *s,
                                          pvr_ptr_t tex,
                                          int fmt,
                                          int tex_w,
                                          int tex_h,
                                          const hacc_sampler_opts_t *opts) {
    pvr_poly_cxt_t cxt;
    const int filter = opts->filter;
    const int uv_clamp = opts->uv_clamp;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, fmt, tex_w, tex_h, tex, filter);
    cxt.gen.culling = opts->culling;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr.uv_clamp = uv_clamp;
    if (opts->mipmap) {
        cxt.txr.mipmap = true;
    }
    hacc_layer_depth_apply(&cxt, &opts->depth, true);
    pvr_poly_compile(&s->hdr_op, &cxt);

    cxt.gen.color_clamp = true;
    pvr_poly_compile(&s->hdr_clamp_op, &cxt);

    cxt.gen.color_clamp = false;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    pvr_poly_compile(&s->hdr_mod_op, &cxt);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, fmt, tex_w, tex_h, tex, filter);
    cxt.gen.culling = opts->culling;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = uv_clamp;
    if (opts->mipmap) {
        cxt.txr.mipmap = true;
    }
    hacc_layer_depth_apply(&cxt, &opts->depth, false);

    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ONE;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&s->hdr_mod_add_r0, &cxt);

    cxt.blend.dst_enable = true;
    pvr_poly_compile(&s->hdr_acc2_mod_add, &cxt);

    cxt.blend.dst = PVR_BLEND_ZERO;
    pvr_poly_compile(&s->hdr_acc2_mod_load, &cxt);

    cxt.txr.env = PVR_TXRENV_REPLACE;
    pvr_poly_compile(&s->hdr_r1_load, &cxt);

    cxt.blend.src = PVR_BLEND_ZERO;
    cxt.blend.dst = PVR_BLEND_DESTCOLOR;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&s->hdr_mul_r0, &cxt);

    cxt.blend.src = PVR_BLEND_INVDESTCOLOR;
    cxt.blend.dst = PVR_BLEND_ZERO;
    pvr_poly_compile(&s->hdr_mul_inv_r0, &cxt);
}

/*
 * Compile every header in s for one texture drawn as screen layers, with no culling and no
 * mipmaps. fmt, tex_w, tex_h, filter and uv_clamp are the KallistiOS texture format, size,
 * filter and clamp settings. Call once at load time.
 */
static inline void hacc_sampler_init(hacc_sampler_t *s,
                                     pvr_ptr_t tex,
                                     int fmt,
                                     int tex_w,
                                     int tex_h,
                                     int filter,
                                     int uv_clamp) {
    const hacc_sampler_opts_t opts = {
        filter,
        uv_clamp,
        PVR_CULLING_NONE,
        HACC_LAYER_DEPTH_SCREEN_INIT,
        false
    };

    hacc_sampler_init_opts(s, tex, fmt, tex_w, tex_h, &opts);
}

/*
 * The functions below each draw one layer of w x h pixels from the top-left corner of the
 * screen. The opaque ones draw at depth 1; the translucent ones take their depth z.
 */

/*
 * R0 = texture, in the opaque list, with texture coordinates (u0, v0)..(u1, v1). With
 * use_clamp the result also goes through the colour clamp registers.
 */
static inline void hacc_math_sample_op(const hacc_sampler_t *s,
                                       float w,
                                       float h,
                                       float u0,
                                       float v0,
                                       float u1,
                                       float v1,
                                       bool use_clamp) {
    const pvr_poly_hdr_t *hdr = use_clamp ? &s->hdr_clamp_op : &s->hdr_op;

    hacc_sq_rect(hdr, 0.0f, 0.0f, w, h, 1.0f,
                 u0, v0, u1, v1, HACC_COL_WHITE, HACC_COL_WHITE);
}

/* R0 = texture * weight, in the opaque list. */
static inline void hacc_math_sample_mod_op(const hacc_sampler_t *s,
                                           float w,
                                           float h,
                                           float u0,
                                           float v0,
                                           float u1,
                                           float v1,
                                           uint32_t weight) {
    hacc_sq_rect(&s->hdr_mod_op, 0.0f, 0.0f, w, h, 1.0f,
                 u0, v0, u1, v1, weight, weight);
}

/* R0 = (R0 * k(texture)) >> 8, with texture coordinates (0, 0)..(u1, v1). */
static inline void hacc_math_sample_mul_r0(const hacc_sampler_t *s,
                                           float w,
                                           float h,
                                           float z,
                                           float u1,
                                           float v1) {
    hacc_sq_rect(&s->hdr_mul_r0, 0.0f, 0.0f, w, h, z,
                 0.0f, 0.0f, u1, v1, HACC_COL_WHITE, HACC_COL_WHITE);
}

/*
 * R0 = (texture * k(255 - R0)) >> 8, with texture coordinates (0, 0)..(u1, v1): the texture
 * darkened by what R0 holds. One layer that does the work of hacc_math_inv_r0 followed by
 * hacc_math_sample_mul_r0. The result can differ from that pair by one step, because the
 * pair multiplies 255 - R0 by k(texture) and so darkens a pixel by one step where R0 is 0.
 */
static inline void hacc_math_sample_mul_inv_r0(const hacc_sampler_t *s,
                                               float w,
                                               float h,
                                               float z,
                                               float u1,
                                               float v1) {
    hacc_sq_rect(&s->hdr_mul_inv_r0, 0.0f, 0.0f, w, h, z,
                 0.0f, 0.0f, u1, v1, HACC_COL_WHITE, HACC_COL_WHITE);
}

/* R1 = texture, with texture coordinates (0, 0)..(u1, v1). */
static inline void hacc_math_sample_r1_load(const hacc_sampler_t *s,
                                            float w,
                                            float h,
                                            float z,
                                            float u1,
                                            float v1) {
    hacc_sq_rect(&s->hdr_r1_load, 0.0f, 0.0f, w, h, z,
                 0.0f, 0.0f, u1, v1, HACC_COL_WHITE, HACC_COL_WHITE);
}

/*
 * Two-tap blur into R1: the average of the texture shifted by (-du, -dv) and by (+du, +dv).
 * Uses 2 layers, at z0 and z0 + 1. u_max and v_max are the texture coordinates of the
 * bottom-right corner. Both taps lie on one line, so an edge that runs along that line
 * leaves no difference from the texture; for edge finding use hacc_math_blur3_to_r1.
 */
static inline void hacc_math_blur2_to_r1(const hacc_sampler_t *s,
                                         float w,
                                         float h,
                                         float z0,
                                         float u_max,
                                         float v_max,
                                         float du,
                                         float dv) {
    hacc_sq_rect(&s->hdr_acc2_mod_load, 0.0f, 0.0f, w, h, z0,
                 -du, -dv, u_max - du, v_max - dv, HACC_COL_HALF, HACC_COL_HALF);
    hacc_sq_rect(&s->hdr_acc2_mod_add, 0.0f, 0.0f, w, h, z0 + HACC_SAMPLE_LAYER_Z_STEP,
                 du, dv, u_max + du, v_max + dv, HACC_COL_HALF, HACC_COL_HALF);
}

/*
 * Weights of the three taps of the three-tap blur. A third is not a whole number of steps,
 * so the tap above the pixel carries one step more than the two below it, and the three add
 * up to exactly 0x100, the same total as the two-tap blur.
 */
#define HACC_SAMPLE_BLUR3_WEIGHT_UP   0xff565656u
#define HACC_SAMPLE_BLUR3_WEIGHT_SIDE 0xff555555u
/* Depth step between the three taps, so all three fit in the two depth slots blur2 uses. */
#define HACC_SAMPLE_BLUR3_Z_STEP      0.5f
/*
 * How far the taps sit from the pixel, as a multiple of (du, dv). One tap carries a third
 * of the weight where a tap of the two-tap blur carries a half, so the taps sit half as far
 * out again. An edge then leaves as much difference in total, summed across its width, as
 * it does with two taps at (du, dv) when the edge is horizontal or vertical.
 */
#define HACC_SAMPLE_BLUR3_RADIUS      1.5f
/*
 * The three taps sit 120 degrees apart around the pixel: one straight up, and two below it
 * to the right and to the left. These are the tap offsets as multiples of (du, dv).
 */
#define HACC_SAMPLE_BLUR3_UP_V        (-HACC_SAMPLE_BLUR3_RADIUS)
#define HACC_SAMPLE_BLUR3_SIDE_U      (0.8660254f * HACC_SAMPLE_BLUR3_RADIUS)
#define HACC_SAMPLE_BLUR3_SIDE_V      (0.5f * HACC_SAMPLE_BLUR3_RADIUS)

_Static_assert((HACC_SAMPLE_BLUR3_WEIGHT_UP & 0xffu) +
               2u * (HACC_SAMPLE_BLUR3_WEIGHT_SIDE & 0xffu) == 0x100u,
               "the three taps of the blur must add up to full brightness");

/*
 * Three-tap blur into R1: the average of the texture shifted to three points 120 degrees
 * apart around the pixel, at (0, -1.5 dv), (+1.3 du, +0.75 dv) and (-1.3 du, +0.75 dv). The
 * pixel lies inside the triangle the taps make and no two taps are opposite each other, so
 * a straight edge at any angle that passes close to the pixel puts at least one tap on its
 * far side. The two-tap blur above misses an edge that runs along its one diagonal. Uses 3
 * layers, at z0, z0 + 0.5 and z0 + 1. u_max and v_max are the texture coordinates of the
 * bottom-right corner. Each tap is rounded by itself, so a flat area can come out up to 3
 * steps darker than the texture.
 */
static inline void hacc_math_blur3_to_r1(const hacc_sampler_t *s,
                                         float w,
                                         float h,
                                         float z0,
                                         float u_max,
                                         float v_max,
                                         float du,
                                         float dv) {
    const uint32_t k_up = HACC_SAMPLE_BLUR3_WEIGHT_UP;
    const uint32_t k_side = HACC_SAMPLE_BLUR3_WEIGHT_SIDE;
    const float zs = HACC_SAMPLE_BLUR3_Z_STEP;
    const float up_v = HACC_SAMPLE_BLUR3_UP_V * dv;
    const float side_u = HACC_SAMPLE_BLUR3_SIDE_U * du;
    const float side_v = HACC_SAMPLE_BLUR3_SIDE_V * dv;

    hacc_sq_rect(&s->hdr_acc2_mod_load, 0.0f, 0.0f, w, h, z0,
                 0.0f, up_v, u_max, v_max + up_v, k_up, k_up);
    hacc_sq_rect(&s->hdr_acc2_mod_add, 0.0f, 0.0f, w, h, z0 + zs,
                 side_u, side_v, u_max + side_u, v_max + side_v, k_side, k_side);
    hacc_sq_rect(&s->hdr_acc2_mod_add, 0.0f, 0.0f, w, h, z0 + 2.0f * zs,
                 -side_u, side_v, u_max - side_u, v_max + side_v, k_side, k_side);
}
#endif

#endif
