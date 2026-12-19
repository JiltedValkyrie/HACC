/*
 * HACC Math: How a layer's polygon header tests depth, for screen layers and surface layers.
 *
 * File: include/hacc/math/layer_depth.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_MATH_LAYER_DEPTH_H
#define HACC_MATH_LAYER_DEPTH_H

#include <stdbool.h>

/*
 * The depth settings of a stack of layers, as KallistiOS values.
 *   first_compare, first_write  the depth test of the first layer, drawn in the opaque
 *                               list, and whether it writes depth
 *   later_compare, later_write  the same for every later layer, drawn in the translucent
 *                               list
 * Use one of the two ready-made values below.
 */
typedef struct hacc_layer_depth {
    int first_compare;
    int first_write;
    int later_compare;
    int later_write;
} hacc_layer_depth_t;

/*
 * Screen layers: full-target rectangles. Every layer passes the depth test and writes no
 * depth; the caller orders the layers by giving each a larger z.
 */
#define HACC_LAYER_DEPTH_SCREEN_INIT \
    { PVR_DEPTHCMP_ALWAYS, PVR_DEPTHWRITE_DISABLE, PVR_DEPTHCMP_ALWAYS, PVR_DEPTHWRITE_DISABLE }

/*
 * Surface layers: the triangles of a 3D object, sent once per layer. The first layer is
 * depth-tested and writes depth. Every later layer is drawn at the same depth with the test
 * "nearer or equal" (the chip stores 1 / w, so that is the greater-or-equal compare) and
 * writes none, so it lands only where this surface is the nearest thing. The translucent
 * list must then keep the order the layers are sent in: set autosort_disabled in
 * pvr_init_params_t.
 */
#define HACC_LAYER_DEPTH_SURFACE_INIT \
    { PVR_DEPTHCMP_GREATER, PVR_DEPTHWRITE_ENABLE, PVR_DEPTHCMP_GEQUAL, PVR_DEPTHWRITE_DISABLE }

#ifdef _arch_dreamcast
#include <kos.h>

/* Set the depth test of cxt for the first layer of a stack (first true) or a later one. */
static inline void hacc_layer_depth_apply(pvr_poly_cxt_t *cxt,
                                          const hacc_layer_depth_t *depth,
                                          bool first) {
    if (first) {
        cxt->depth.comparison = depth->first_compare;
        cxt->depth.write = depth->first_write;
    } else {
        cxt->depth.comparison = depth->later_compare;
        cxt->depth.write = depth->later_write;
    }
}
#endif

#endif
