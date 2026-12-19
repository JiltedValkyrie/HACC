/*
 * HACC Effect (Material Function): Tinted Neon Edge Detection via ACC2.
 *
 * File: include/hacc/effects/post/neon_edge.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_EFFECTS_NEON_EDGE_H
#define HACC_EFFECTS_NEON_EDGE_H

#include <stdint.h>
#include "../../math/blend_alu.h"
#include "../../math/sample.h"

#ifdef _arch_dreamcast
/* State of the neon-edge pass: the blend headers and a sampler on the scene texture. */
typedef struct hacc_fx_neon_edge {
    hacc_alu_t     alu;
    hacc_sampler_t samp;
} hacc_fx_neon_edge_t;

/*
 * Set the pass up on scene_tex, an RGB565 non-twiddled texture of tex_w by tex_h that
 * holds the rendered scene. Call at load time.
 */
static inline void hacc_fx_neon_edge_init(hacc_fx_neon_edge_t *fx,
                                          pvr_ptr_t scene_tex,
                                          int tex_w,
                                          int tex_h) {
    const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;

    hacc_alu_init(&fx->alu);
    hacc_sampler_init(&fx->samp, scene_tex, fmt, tex_w, tex_h,
                      PVR_FILTER_BILINEAR, PVR_UVCLAMP_UV);
}

/*
 * Draw only the edges of the scene, coloured by tint_col, as a w by h rectangle on black.
 * Call inside an open scene; it opens and closes the opaque and the translucent list
 * itself.
 *   u_max, v_max  texture coordinates of the far corner of the scene picture
 *   du, dv        reach of the blur, across and down, in texture coordinates. The three
 *                 blur taps sit 1.5 times that far from the pixel and 120 degrees apart,
 *                 so edges at every angle show; a larger reach gives thicker edges
 * The depth values order the blend layers, each drawn on top of the last.
 */
static inline void hacc_fx_neon_edge_emit(const hacc_fx_neon_edge_t *fx,
                                          float w,
                                          float h,
                                          float u_max,
                                          float v_max,
                                          float du,
                                          float dv,
                                          uint32_t tint_col) {
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_math_sample_op(&fx->samp, w, h, 0.0f, 0.0f, u_max, v_max, 0);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    hacc_math_blur3_to_r1(&fx->samp, w, h, 2.0f, u_max, v_max, du, dv);
    hacc_math_sub_r1_from_r0(&fx->alu, w, h, 4.0f);
    hacc_math_shl1_r0(&fx->alu, w, h, 7.0f);
    hacc_math_shl1_r0(&fx->alu, w, h, 8.0f);
    hacc_math_mul_col_r0(&fx->alu, w, h, 9.0f, tint_col);
    pvr_list_finish();
}
#endif

#endif
