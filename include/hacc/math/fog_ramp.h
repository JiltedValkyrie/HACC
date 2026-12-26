/*
 * HACC Math: 128-entry hardware fog table piecewise curve evaluator & uploader.
 *
 * File: include/hacc/math/fog_ramp.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_MATH_FOG_RAMP_H
#define HACC_MATH_FOG_RAMP_H

#include <stdint.h>

/* Number of entries in the hardware fog table. */
#define HACC_FOG_TABLE_SIZE 128u

/* Shape of the fog curve from the near end of the table (t = 0) to the far end (t = 1). */
enum hacc_fog_mode {
    HACC_FOG_LINEAR = 0,
    HACC_FOG_SCURVE,
    HACC_FOG_PULSE
};

/*
 * Fill a fog density table with values in 0..1. mode is a hacc_fog_mode: a straight line,
 * a smooth S curve, or a pulse that is 0 at both ends and 1 in the middle. Any other mode
 * gives the straight line.
 */
/* kosmos:node
   id: hacc.fog.fill_ramp
   title: Fog ramp fill
   call: hacc_fog_fill_ramp
   stage: setup
   arg: tbl runtime
   arg: mode int "Curve mode" min=0 max=2 default=0
*/
static inline void hacc_fog_fill_ramp(float tbl[HACC_FOG_TABLE_SIZE], uint32_t mode) {
    uint32_t i;

    for (i = 0u; i < HACC_FOG_TABLE_SIZE; i++) {
        const float t = (float)i * (1.0f / (float)(HACC_FOG_TABLE_SIZE - 1u));

        if (mode == HACC_FOG_SCURVE) {
            tbl[i] = t * t * (3.0f - 2.0f * t);
        } else if (mode == HACC_FOG_PULSE) {
            const float p = 4.0f * t * (1.0f - t);

            tbl[i] = p * p;
        } else {
            tbl[i] = t;
        }
    }
}

#ifdef _arch_dreamcast
#include <kos.h>

/*
 * Send a fog table to the chip. far_z is the depth where the table ends, and r, g, b are
 * the fog colour in 0..1.
 */
/* kosmos:node
   id: hacc.fog.upload_ramp
   title: Fog ramp upload
   call: hacc_fog_upload_ramp
   stage: setup
   arg: tbl runtime
   arg: far_z float "Far depth" min=1 max=2000 default=150
   arg: r float "Red" min=0 max=1 default=0.5
   arg: g float "Green" min=0 max=1 default=0.5
   arg: b float "Blue" min=0 max=1 default=0.5
*/
static inline void hacc_fog_upload_ramp(const float tbl[HACC_FOG_TABLE_SIZE],
                                        float far_z,
                                        float r,
                                        float g,
                                        float b) {
    pvr_fog_far_depth(far_z);
    pvr_fog_table_color(1.0f, r, g, b);
    /* KallistiOS declares the table non-const but only reads it. */
    pvr_fog_table_custom((float *)tbl);
}

/* Compile an untextured header for list with fog type fog_mode and no culling. */
static inline void hacc_fog_compile_col_hdr(pvr_poly_hdr_t *hdr,
                                            pvr_list_t list,
                                            pvr_fog_type_t fog_mode) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, list);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.fog_type = fog_mode;
    pvr_poly_compile(hdr, &cxt);
}
#endif

#endif
