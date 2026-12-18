/*
 * HACC Math: 128-entry hardware fog table piecewise curve evaluator & uploader.
 */

#ifndef HACC_MATH_FOG_RAMP_H
#define HACC_MATH_FOG_RAMP_H

#include <stdint.h>

enum hacc_fog_mode {
    HACC_FOG_LINEAR = 0,
    HACC_FOG_SCURVE,
    HACC_FOG_PULSE
};

/* Fill 128-entry hardware fog density table in [0..1] without <math.h>. */
static inline void hacc_fog_fill_ramp(float tbl[128], uint32_t mode) {
    uint32_t i;

    for (i = 0u; i < 128u; i++) {
        const float t = (float)i * (1.0f / 127.0f);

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

static inline void hacc_fog_upload_ramp(const float tbl[128],
                                        float far_z,
                                        float r,
                                        float g,
                                        float b) {
    pvr_fog_far_depth(far_z);
    pvr_fog_table_color(1.0f, r, g, b);
    pvr_fog_table_custom((float *)tbl);
}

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
