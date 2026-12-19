/*
 * HACC Effect (Material Function): Anime Cel-Ink Outline + Bright-Pass Aura Glow.
 * Composed cleanly from hacc/math/blend_alu.h and hacc/math/sample.h.
 *
 * File: include/hacc/effects/post/cel_ink.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_EFFECTS_CEL_INK_H
#define HACC_EFFECTS_CEL_INK_H

#include <stdint.h>
#include "../../math/blend_alu.h"
#include "../../math/sample.h"

#ifdef _arch_dreamcast
/* The red, green and blue bits of an ARGB colour. */
#define HACC_CEL_INK_RGB_MASK 0x00ffffffu

/*
 * How much the difference at an edge is amplified before it becomes ink. Each doubling is
 * one more full layer of chip time; the value is the number of doubling layers.
 */
typedef enum hacc_cel_ink_gain {
    /* One doubling: lines half as dark, one layer cheaper. */
    HACC_CEL_INK_GAIN_2X = 1,
    /* Two doublings: the full-strength line. */
    HACC_CEL_INK_GAIN_4X = 2
} hacc_cel_ink_gain_t;

/*
 * How the ink is put over the scene. The two forms can differ by one colour step: the
 * two-layer form darkens every pixel without ink by one step, and the one-layer form leaves
 * such a pixel as the scene has it, one step brighter.
 */
typedef enum hacc_cel_ink_multiply {
    /* Two layers: invert the ink, then multiply by the scene. */
    HACC_CEL_INK_MULTIPLY_TWO_LAYER = 0,
    /* One layer that does both (hacc_math_sample_mul_inv_r0): one layer cheaper. */
    HACC_CEL_INK_MULTIPLY_ONE_LAYER = 1
} hacc_cel_ink_multiply_t;

/* State of the ink-outline pass: the blend headers and a sampler on the scene texture. */
typedef struct hacc_fx_cel_ink {
    hacc_alu_t     alu;
    hacc_sampler_t samp;
} hacc_fx_cel_ink_t;

/*
 * Set the pass up on scene_tex, an RGB565 non-twiddled texture of tex_w by tex_h that
 * holds the rendered scene. Call at load time.
 */
static inline void hacc_fx_cel_ink_init(hacc_fx_cel_ink_t *fx,
                                        pvr_ptr_t scene_tex,
                                        int tex_w,
                                        int tex_h) {
    const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;

    hacc_alu_init(&fx->alu);
    hacc_sampler_init(&fx->samp, scene_tex, fmt, tex_w, tex_h,
                      PVR_FILTER_BILINEAR, PVR_UVCLAMP_UV);
}

/*
 * Draw the scene with dark ink lines on its edges and a glow on its bright parts, as a
 * w by h rectangle. Call inside an open scene; it opens and closes the opaque and the
 * translucent list itself.
 *   u_max, v_max  texture coordinates of the far corner of the scene picture
 *   du, dv        reach of the blur, across and down, in texture coordinates. The three
 *                 blur taps sit 1.5 times that far from the pixel and 120 degrees apart,
 *                 so edges at every angle get a line; a larger reach gives thicker lines
 *   gain          how dark the lines are, and how many layers that costs
 *   multiply      whether the ink goes over the scene in two layers or in one
 *   bloom_thr     ARGB level that a pixel must pass to glow. With red, green and blue all
 *                 at 255 nothing can pass, so the five glow layers are not drawn
 *   impact_invert true draws the frame in negative, for a hit flash
 * The depth values order the blend layers, each drawn on top of the last.
 */
static inline void hacc_fx_cel_ink_emit(const hacc_fx_cel_ink_t *fx,
                                        float w,
                                        float h,
                                        float u_max,
                                        float v_max,
                                        float du,
                                        float dv,
                                        hacc_cel_ink_gain_t gain,
                                        hacc_cel_ink_multiply_t multiply,
                                        uint32_t bloom_thr,
                                        bool impact_invert) {
    uint32_t doubling;

    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_math_sample_op(&fx->samp, w, h, 0.0f, 0.0f, u_max, v_max, impact_invert);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    hacc_math_blur3_to_r1(&fx->samp, w, h, 2.0f, u_max, v_max, du, dv);
    hacc_math_sub_r1_from_r0(&fx->alu, w, h, 4.0f);
    for (doubling = 0u; doubling < (uint32_t)gain; doubling++) {
        hacc_math_shl1_r0(&fx->alu, w, h, 7.0f + (float)doubling);
    }
    if (multiply == HACC_CEL_INK_MULTIPLY_ONE_LAYER) {
        hacc_math_sample_mul_inv_r0(&fx->samp, w, h, 9.0f, u_max, v_max);
    } else {
        hacc_math_inv_r0(&fx->alu, w, h, 9.0f);
        hacc_math_sample_mul_r0(&fx->samp, w, h, 10.0f, u_max, v_max);
    }

    if ((bloom_thr & HACC_CEL_INK_RGB_MASK) != HACC_CEL_INK_RGB_MASK) {
        hacc_math_sample_r1_load(&fx->samp, w, h, 11.0f, u_max, v_max);
        hacc_math_thresh_r1(&fx->alu, w, h, 12.0f, bloom_thr);
        hacc_math_add_r1_to_r0(&fx->alu, w, h, 15.0f);
    }
    if (impact_invert) {
        hacc_math_inv_r0(&fx->alu, w, h, 16.0f);
    }
    pvr_list_finish();
}
#endif

#endif
