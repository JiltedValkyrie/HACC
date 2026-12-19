/*
 * HACC Effect (Material Function): Inverted Color-Clamp Thermal Contours + Bloom.
 *
 * File: include/hacc/effects/post/thermal.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_EFFECTS_THERMAL_H
#define HACC_EFFECTS_THERMAL_H

#include <stdint.h>
#include "../../math/blend_alu.h"
#include "../../math/compare.h"
#include "../../math/sample.h"

#ifdef _arch_dreamcast
/* State of the thermal pass: the blend headers and a sampler on the scene texture. */
typedef struct hacc_fx_thermal {
    hacc_alu_t     alu;
    hacc_sampler_t samp;
} hacc_fx_thermal_t;

/*
 * Set the pass up on scene_tex, an RGB565 non-twiddled texture of tex_w by tex_h that
 * holds the rendered scene. Call at load time.
 */
static inline void hacc_fx_thermal_init(hacc_fx_thermal_t *fx,
                                        pvr_ptr_t scene_tex,
                                        int tex_w,
                                        int tex_h) {
    const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;

    hacc_alu_init(&fx->alu);
    hacc_sampler_init(&fx->samp, scene_tex, fmt, tex_w, tex_h,
                      PVR_FILTER_BILINEAR, PVR_UVCLAMP_UV);
}

/*
 * Draw the scene in negative with hard colour steps, like a heat camera, plus a glow on
 * its bright parts, as a w by h rectangle. Call inside an open scene; it opens and closes
 * the opaque and the translucent list itself.
 *   u_max, v_max        texture coordinates of the far corner of the scene picture
 *   clamp_lo, clamp_hi  colour clamp limits; setting lo above hi makes the hard steps
 *   bloom_thr           ARGB level that a pixel must pass to glow
 * This sets the chip's colour clamp and leaves it set. The chip reads the clamp when it
 * renders the scene, not when the polygons are queued, so the clamp must stay set until that
 * render has finished. Call hacc_fx_thermal_end after it (after hacc_rtt_end, for example).
 */
static inline void hacc_fx_thermal_emit(const hacc_fx_thermal_t *fx,
                                        float w,
                                        float h,
                                        float u_max,
                                        float v_max,
                                        uint32_t clamp_lo,
                                        uint32_t clamp_hi,
                                        uint32_t bloom_thr) {
    hacc_clamp_step_set(clamp_lo, clamp_hi);

    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_math_sample_op(&fx->samp, w, h, 0.0f, 0.0f, u_max, v_max, 1);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    hacc_math_sample_r1_load(&fx->samp, w, h, 2.0f, u_max, v_max);
    hacc_math_thresh_r1(&fx->alu, w, h, 3.0f, bloom_thr);
    hacc_math_add_r1_to_r0(&fx->alu, w, h, 6.0f);
    pvr_list_finish();
}

/*
 * Open the colour clamp again so later scenes are not clamped. Call it once the scene that
 * holds the thermal pass has finished rendering, and before the next scene is rendered.
 */
static inline void hacc_fx_thermal_end(void) {
    hacc_clamp_open();
}
#endif

#endif
