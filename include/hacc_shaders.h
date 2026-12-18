/*
 * HACC (Holly ACC2) - Reusable PowerVR2 (CLX2 / Holly) pixel shader library
 * All shaders execute on internal tile buffers via PVR2 TSP blender passes.
 */

#ifndef HACC_SHADERS_H
#define HACC_SHADERS_H

#include <kos.h>
#include <stdbool.h>
#include <stdint.h>
#include "sh4der_sqsend.h"

#define HACC_SHDR_WHITE      0xffffffffu
#define HACC_SHDR_BLACK      0xff000000u
#define HACC_SHDR_AVG2_W     0xff808080u
#define HACC_CLOUD_OCT0_W    0xff989898u
#define HACC_CLOUD_OCT1_W    0xff6c6c6cu
#define HACC_CLOUD_CUT_LO    0xff464646u
#define HACC_CLOUD_SUN0_W    0xff707070u
#define HACC_CLOUD_SUN1_W    0xff3c3c3cu

typedef struct hacc_vol_cloud {
    pvr_poly_hdr_t hdr_base_op;
    pvr_poly_hdr_t hdr_add_tr;
    pvr_poly_hdr_t hdr_sun_load;
    pvr_poly_hdr_t hdr_sun_add;
    pvr_poly_hdr_t hdr_col_inv;
    pvr_poly_hdr_t hdr_col_add;
    pvr_poly_hdr_t hdr_col_2x;
    pvr_poly_hdr_t hdr_col_add_acc2;
    pvr_poly_hdr_t hdr_col_mul;
} hacc_vol_cloud_t;

typedef struct hacc_cel_ink {
    pvr_poly_hdr_t hdr_scene_op;
    pvr_poly_hdr_t hdr_scene_clamp_op;
    pvr_poly_hdr_t hdr_acc2_load;
    pvr_poly_hdr_t hdr_acc2_add;
    pvr_poly_hdr_t hdr_r1_load;
    pvr_poly_hdr_t hdr_r1_inv;
    pvr_poly_hdr_t hdr_r1_add_col;
    pvr_poly_hdr_t hdr_col_inv;
    pvr_poly_hdr_t hdr_col_add_acc2;
    pvr_poly_hdr_t hdr_col_2x;
    pvr_poly_hdr_t hdr_tex_mul_r0;
} hacc_cel_ink_t;

typedef struct hacc_bloom {
    pvr_poly_hdr_t hdr_scene_op;
    pvr_poly_hdr_t hdr_r1_load;
    pvr_poly_hdr_t hdr_r1_inv;
    pvr_poly_hdr_t hdr_r1_add_col;
    pvr_poly_hdr_t hdr_col_add_acc2;
} hacc_bloom_t;

typedef struct hacc_neon_edge {
    pvr_poly_hdr_t hdr_scene_op;
    pvr_poly_hdr_t hdr_acc2_load;
    pvr_poly_hdr_t hdr_acc2_add;
    pvr_poly_hdr_t hdr_col_inv;
    pvr_poly_hdr_t hdr_col_add_acc2;
    pvr_poly_hdr_t hdr_col_2x;
    pvr_poly_hdr_t hdr_col_mul_acc2;
} hacc_neon_edge_t;

/* Submit one screen-aligned quad through SH-4 store queues. */
static inline void hacc_shdr_send_rect(const pvr_poly_hdr_t *hdr,
                                       float x0,
                                       float y0,
                                       float x1,
                                       float y1,
                                       float z,
                                       float u0,
                                       float v0,
                                       float u1,
                                       float v1,
                                       uint32_t c_top,
                                       uint32_t c_bot) {
    uint32_t sq = sh4der_sqsend_begin();

    sq = sh4der_sqsend_hdr(sq, hdr);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     x0, y0, z, u0, v0, c_top);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     x1, y0, z, u1, v0, c_top);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     x0, y1, z, u0, v1, c_bot);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, x1, y1, z, u1, v1, c_bot);
    sh4der_sqsend_end(sq);
}

/* Compile all PVR headers needed by the sun-marched volumetric cloud shader. */
static inline void hacc_vol_cloud_init(hacc_vol_cloud_t *s,
                                       pvr_ptr_t noise_tex,
                                       int tex_w,
                                       int tex_h) {
    pvr_poly_cxt_t cxt;
    const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, fmt, tex_w, tex_h,
                     noise_tex, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    pvr_poly_compile(&s->hdr_base_op, &cxt);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, fmt, tex_w, tex_h,
                     noise_tex, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;

    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ONE;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&s->hdr_add_tr, &cxt);

    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ZERO;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = true;
    pvr_poly_compile(&s->hdr_sun_load, &cxt);

    cxt.blend.dst = PVR_BLEND_ONE;
    pvr_poly_compile(&s->hdr_sun_add, &cxt);

    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;

    cxt.blend.src = PVR_BLEND_INVDESTCOLOR;
    cxt.blend.dst = PVR_BLEND_ZERO;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&s->hdr_col_inv, &cxt);

    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ONE;
    pvr_poly_compile(&s->hdr_col_add, &cxt);

    cxt.blend.src = PVR_BLEND_DESTCOLOR;
    cxt.blend.dst = PVR_BLEND_ONE;
    pvr_poly_compile(&s->hdr_col_2x, &cxt);

    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ONE;
    cxt.blend.src_enable = true;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&s->hdr_col_add_acc2, &cxt);

    cxt.blend.src = PVR_BLEND_ZERO;
    cxt.blend.dst = PVR_BLEND_DESTCOLOR;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&s->hdr_col_mul, &cxt);
}

/* Emit a complete OP + TR scene pass for sun-marched volumetric clouds. */
static inline void hacc_vol_cloud_emit(const hacc_vol_cloud_t *s,
                                       float w,
                                       float h,
                                       float wind_u,
                                       float wind_v,
                                       float sun_du,
                                       float sun_dv,
                                       uint32_t sky_col,
                                       uint32_t sun_col) {
    const float u0a = wind_u;
    const float v0a = wind_v;
    const float u1a = 1.0f + wind_u;
    const float v1a = 1.0f + wind_v;
    const float u0b = -1.3f * wind_u;
    const float v0b = 0.9f * wind_v;
    const float u1b = 2.0f + u0b;
    const float v1b = 2.0f + v0b;

    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_shdr_send_rect(&s->hdr_base_op, 0.0f, 0.0f, w, h, 1.0f,
                        u0a, v0a, u1a, v1a,
                        HACC_CLOUD_OCT0_W, HACC_CLOUD_OCT0_W);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    hacc_shdr_send_rect(&s->hdr_add_tr, 0.0f, 0.0f, w, h, 2.0f,
                        u0b, v0b, u1b, v1b,
                        HACC_CLOUD_OCT1_W, HACC_CLOUD_OCT1_W);
    hacc_shdr_send_rect(&s->hdr_col_inv, 0.0f, 0.0f, w, h, 3.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_col_add, 0.0f, 0.0f, w, h, 4.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_CLOUD_CUT_LO, HACC_CLOUD_CUT_LO);
    hacc_shdr_send_rect(&s->hdr_col_inv, 0.0f, 0.0f, w, h, 5.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_col_2x, 0.0f, 0.0f, w, h, 6.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);

    /* Optical depth march toward the sun in ACC2. */
    hacc_shdr_send_rect(&s->hdr_sun_load, 0.0f, 0.0f, w, h, 7.0f,
                        u0a + sun_du, v0a + sun_dv,
                        u1a + sun_du, v1a + sun_dv,
                        HACC_CLOUD_SUN0_W, HACC_CLOUD_SUN0_W);
    hacc_shdr_send_rect(&s->hdr_sun_add, 0.0f, 0.0f, w, h, 8.0f,
                        u0b + 1.5f * sun_du, v0b + 1.5f * sun_dv,
                        u1b + 1.5f * sun_du, v1b + 1.5f * sun_dv,
                        HACC_CLOUD_SUN1_W, HACC_CLOUD_SUN1_W);

    /* Self-shadow attenuation: R0 = max(R0 - ACC2, 0). */
    hacc_shdr_send_rect(&s->hdr_col_inv, 0.0f, 0.0f, w, h, 9.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_col_add_acc2, 0.0f, 0.0f, w, h, 10.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_col_inv, 0.0f, 0.0f, w, h, 11.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);

    hacc_shdr_send_rect(&s->hdr_col_mul, 0.0f, 0.0f, w, h, 12.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        sun_col, sun_col);
    if ((sky_col & 0x00ffffffu) != 0u) {
        hacc_shdr_send_rect(&s->hdr_col_add, 0.0f, 0.0f, w, h, 13.0f,
                            0.0f, 0.0f, 1.0f, 1.0f,
                            sky_col, sky_col);
    }
    pvr_list_finish();
}

/* Compile all PVR headers needed by anime cel-ink + bright-pass aura pop. */
static inline void hacc_cel_ink_init(hacc_cel_ink_t *s,
                                     pvr_ptr_t scene_tex,
                                     int tex_w,
                                     int tex_h) {
    pvr_poly_cxt_t cxt;
    const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, fmt, tex_w, tex_h,
                     scene_tex, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    pvr_poly_compile(&s->hdr_scene_op, &cxt);

    cxt.gen.color_clamp = true;
    pvr_poly_compile(&s->hdr_scene_clamp_op, &cxt);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, fmt, tex_w, tex_h,
                     scene_tex, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;

    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ZERO;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = true;
    pvr_poly_compile(&s->hdr_acc2_load, &cxt);

    cxt.blend.dst = PVR_BLEND_ONE;
    pvr_poly_compile(&s->hdr_acc2_add, &cxt);

    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ZERO;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = true;
    pvr_poly_compile(&s->hdr_r1_load, &cxt);

    cxt.blend.src = PVR_BLEND_ZERO;
    cxt.blend.dst = PVR_BLEND_DESTCOLOR;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&s->hdr_tex_mul_r0, &cxt);

    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;

    cxt.blend.src = PVR_BLEND_INVDESTCOLOR;
    cxt.blend.dst = PVR_BLEND_ZERO;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&s->hdr_col_inv, &cxt);

    cxt.blend.dst_enable = true;
    pvr_poly_compile(&s->hdr_r1_inv, &cxt);

    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ONE;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = true;
    pvr_poly_compile(&s->hdr_r1_add_col, &cxt);

    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ONE;
    cxt.blend.src_enable = true;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&s->hdr_col_add_acc2, &cxt);

    cxt.blend.src = PVR_BLEND_DESTCOLOR;
    cxt.blend.dst = PVR_BLEND_ONE;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&s->hdr_col_2x, &cxt);
}

/* Emit anime cel-ink post pass with bright-pass aura pop and optional impact flash. */
static inline void hacc_cel_ink_emit(const hacc_cel_ink_t *s,
                                     float w,
                                     float h,
                                     float u_max,
                                     float v_max,
                                     float du,
                                     float dv,
                                     uint32_t bloom_thr,
                                     int impact_invert) {
    const pvr_poly_hdr_t *op_hdr = impact_invert ? &s->hdr_scene_clamp_op : &s->hdr_scene_op;

    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_shdr_send_rect(op_hdr, 0.0f, 0.0f, w, h, 1.0f,
                        0.0f, 0.0f, u_max, v_max,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    hacc_shdr_send_rect(&s->hdr_acc2_load, 0.0f, 0.0f, w, h, 2.0f,
                        -du, -dv, u_max - du, v_max - dv,
                        HACC_SHDR_AVG2_W, HACC_SHDR_AVG2_W);
    hacc_shdr_send_rect(&s->hdr_acc2_add, 0.0f, 0.0f, w, h, 3.0f,
                         du,  dv, u_max + du, v_max + dv,
                        HACC_SHDR_AVG2_W, HACC_SHDR_AVG2_W);

    hacc_shdr_send_rect(&s->hdr_col_inv, 0.0f, 0.0f, w, h, 4.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_col_add_acc2, 0.0f, 0.0f, w, h, 5.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_col_inv, 0.0f, 0.0f, w, h, 6.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_col_2x, 0.0f, 0.0f, w, h, 7.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_col_2x, 0.0f, 0.0f, w, h, 8.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_col_inv, 0.0f, 0.0f, w, h, 9.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_tex_mul_r0, 0.0f, 0.0f, w, h, 10.0f,
                        0.0f, 0.0f, u_max, v_max,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);

    /* Bright-pass anime aura and flash pop via ACC2. */
    hacc_shdr_send_rect(&s->hdr_r1_load, 0.0f, 0.0f, w, h, 11.0f,
                        0.0f, 0.0f, u_max, v_max,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_r1_inv, 0.0f, 0.0f, w, h, 12.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_r1_add_col, 0.0f, 0.0f, w, h, 13.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        bloom_thr, bloom_thr);
    hacc_shdr_send_rect(&s->hdr_r1_inv, 0.0f, 0.0f, w, h, 14.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_col_add_acc2, 0.0f, 0.0f, w, h, 15.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);

    if (impact_invert) {
        hacc_shdr_send_rect(&s->hdr_col_inv, 0.0f, 0.0f, w, h, 16.0f,
                            0.0f, 0.0f, 1.0f, 1.0f,
                            HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    }
    pvr_list_finish();
}

/* Compile standalone bright-pass bloom shader headers. */
static inline void hacc_bloom_init(hacc_bloom_t *s,
                                   pvr_ptr_t scene_tex,
                                   int tex_w,
                                   int tex_h) {
    pvr_poly_cxt_t cxt;
    const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, fmt, tex_w, tex_h,
                     scene_tex, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    pvr_poly_compile(&s->hdr_scene_op, &cxt);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, fmt, tex_w, tex_h,
                     scene_tex, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ZERO;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = true;
    pvr_poly_compile(&s->hdr_r1_load, &cxt);

    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_INVDESTCOLOR;
    cxt.blend.dst = PVR_BLEND_ZERO;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = true;
    pvr_poly_compile(&s->hdr_r1_inv, &cxt);

    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ONE;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = true;
    pvr_poly_compile(&s->hdr_r1_add_col, &cxt);

    cxt.blend.src_enable = true;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&s->hdr_col_add_acc2, &cxt);
}

static inline void hacc_bloom_emit(const hacc_bloom_t *s,
                                   float w,
                                   float h,
                                   float u_max,
                                   float v_max,
                                   uint32_t bloom_thr) {
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_shdr_send_rect(&s->hdr_scene_op, 0.0f, 0.0f, w, h, 1.0f,
                        0.0f, 0.0f, u_max, v_max,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    hacc_shdr_send_rect(&s->hdr_r1_load, 0.0f, 0.0f, w, h, 2.0f,
                        0.0f, 0.0f, u_max, v_max,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_r1_inv, 0.0f, 0.0f, w, h, 3.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_r1_add_col, 0.0f, 0.0f, w, h, 4.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        bloom_thr, bloom_thr);
    hacc_shdr_send_rect(&s->hdr_r1_inv, 0.0f, 0.0f, w, h, 5.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_col_add_acc2, 0.0f, 0.0f, w, h, 6.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    pvr_list_finish();
}

/* Compile standalone neon edge shader headers. */
static inline void hacc_neon_edge_init(hacc_neon_edge_t *s,
                                       pvr_ptr_t scene_tex,
                                       int tex_w,
                                       int tex_h) {
    pvr_poly_cxt_t cxt;
    const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, fmt, tex_w, tex_h,
                     scene_tex, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    pvr_poly_compile(&s->hdr_scene_op, &cxt);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, fmt, tex_w, tex_h,
                     scene_tex, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ZERO;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = true;
    pvr_poly_compile(&s->hdr_acc2_load, &cxt);

    cxt.blend.dst = PVR_BLEND_ONE;
    pvr_poly_compile(&s->hdr_acc2_add, &cxt);

    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_INVDESTCOLOR;
    cxt.blend.dst = PVR_BLEND_ZERO;
    pvr_poly_compile(&s->hdr_col_inv, &cxt);

    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ONE;
    cxt.blend.src_enable = true;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&s->hdr_col_add_acc2, &cxt);

    cxt.blend.src = PVR_BLEND_DESTCOLOR;
    cxt.blend.dst = PVR_BLEND_ONE;
    cxt.blend.src_enable = false;
    pvr_poly_compile(&s->hdr_col_2x, &cxt);

    cxt.blend.src = PVR_BLEND_ZERO;
    cxt.blend.dst = PVR_BLEND_DESTCOLOR;
    pvr_poly_compile(&s->hdr_col_mul_acc2, &cxt);
}

static inline void hacc_neon_edge_emit(const hacc_neon_edge_t *s,
                                       float w,
                                       float h,
                                       float u_max,
                                       float v_max,
                                       float du,
                                       float dv,
                                       uint32_t tint_col) {
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_shdr_send_rect(&s->hdr_scene_op, 0.0f, 0.0f, w, h, 1.0f,
                        0.0f, 0.0f, u_max, v_max,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    hacc_shdr_send_rect(&s->hdr_acc2_load, 0.0f, 0.0f, w, h, 2.0f,
                        -du, -dv, u_max - du, v_max - dv,
                        HACC_SHDR_AVG2_W, HACC_SHDR_AVG2_W);
    hacc_shdr_send_rect(&s->hdr_acc2_add, 0.0f, 0.0f, w, h, 3.0f,
                         du,  dv, u_max + du, v_max + dv,
                        HACC_SHDR_AVG2_W, HACC_SHDR_AVG2_W);
    hacc_shdr_send_rect(&s->hdr_col_inv, 0.0f, 0.0f, w, h, 4.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_col_add_acc2, 0.0f, 0.0f, w, h, 5.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_col_inv, 0.0f, 0.0f, w, h, 6.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_col_2x, 0.0f, 0.0f, w, h, 7.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_col_2x, 0.0f, 0.0f, w, h, 8.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        HACC_SHDR_WHITE, HACC_SHDR_WHITE);
    hacc_shdr_send_rect(&s->hdr_col_mul_acc2, 0.0f, 0.0f, w, h, 9.0f,
                        0.0f, 0.0f, 1.0f, 1.0f,
                        tint_col, tint_col);
    pvr_list_finish();
}

#endif
