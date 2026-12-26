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
 *   later_inv_z_scale           what a later layer multiplies each vertex depth (1/z) by when
 *                               it is sent: 1.0, or HACC_LAYER_DEPTH_FORMAT_MIX_BIAS for a
 *                               later layer sent in another vertex format than the first (see
 *                               hacc_layer_depth_later_inv_z). It is not part of the polygon
 *                               header: the code that writes the vertices applies it
 * Use one of the ready-made values below.
 */
typedef struct hacc_layer_depth {
    int   first_compare;
    int   first_write;
    int   later_compare;
    int   later_write;
    float later_inv_z_scale;
} hacc_layer_depth_t;

/*
 * Depth bias for a later layer sent in a different vertex format from the first layer.
 *
 * Measured on the console: a 64-byte two-parameter vertex (pvr_vertex_tpcm_t) and a 32-byte
 * vertex (pvr_vertex_t) with the very same screen x, y and 1/z do not always get the same
 * depth. On surfaces seen nearly edge-on they differ by a hair, so a later layer with the
 * "greater or equal" test fails on regular diagonal stripes of pixels, like z-fighting.
 * Sending the later layer's 1/z multiplied by 1.001 (0.1 % nearer) removed every stripe, at
 * no cost.
 *
 * Limit: a detail standing less than 0.1 % of its distance in front of a surface behind it
 * also takes that surface's later layer: 0.01 units at z = 10, 0.06 units at z = 60. Keep
 * trim at least that far proud of what lies behind it.
 *
 * Layers sent in the same vertex format with the same triangles land exactly and need no
 * bias (scale 1.0).
 */
#define HACC_LAYER_DEPTH_FORMAT_MIX_BIAS 1.001f

/* The scale of every layer that needs no bias. */
#define HACC_LAYER_DEPTH_NO_BIAS         1.0f

/*
 * Screen layers: full-target rectangles. Every layer passes the depth test and writes no
 * depth; the caller orders the layers by giving each a larger z.
 */
#define HACC_LAYER_DEPTH_SCREEN_INIT \
    { PVR_DEPTHCMP_ALWAYS, PVR_DEPTHWRITE_DISABLE, \
      PVR_DEPTHCMP_ALWAYS, PVR_DEPTHWRITE_DISABLE, \
      HACC_LAYER_DEPTH_NO_BIAS }

/*
 * Surface layers: the triangles of a 3D object, sent once per layer. The first layer is
 * depth-tested and writes depth. Every later layer is drawn at the same depth with the test
 * "nearer or equal" (the chip stores 1 / w, so that is the greater-or-equal compare) and
 * writes none, so it lands only where this surface is the nearest thing. The translucent
 * list must then keep the order the layers are sent in: set autosort_disabled in
 * pvr_init_params_t.
 */
#define HACC_LAYER_DEPTH_SURFACE_INIT \
    { PVR_DEPTHCMP_GREATER, PVR_DEPTHWRITE_ENABLE, \
      PVR_DEPTHCMP_GEQUAL, PVR_DEPTHWRITE_DISABLE, \
      HACC_LAYER_DEPTH_NO_BIAS }

/*
 * Surface layers whose later layers are sent in another vertex format than the first (for
 * example a two-parameter opaque layer and 32-byte translucent layers): as
 * HACC_LAYER_DEPTH_SURFACE_INIT, with the later layers' 1/z raised by
 * HACC_LAYER_DEPTH_FORMAT_MIX_BIAS when they are sent.
 */
#define HACC_LAYER_DEPTH_SURFACE_MIXED_INIT \
    { PVR_DEPTHCMP_GREATER, PVR_DEPTHWRITE_ENABLE, \
      PVR_DEPTHCMP_GEQUAL, PVR_DEPTHWRITE_DISABLE, \
      HACC_LAYER_DEPTH_FORMAT_MIX_BIAS }

/*
 * Step layers: the triangles of one of several stacked planes, as the parallax steps of a
 * surface material draw them. The first layer of a plane writes depth where it is solid;
 * every later layer of that plane uses the test "equal" and writes none, so it lands only on
 * the pixels where this very plane is the nearest thing, not on a deeper plane behind it.
 * The later layers must send exactly the triangles of the first, under the same matrix.
 */
#define HACC_LAYER_DEPTH_STEP_INIT \
    { PVR_DEPTHCMP_GREATER, PVR_DEPTHWRITE_ENABLE, \
      PVR_DEPTHCMP_EQUAL, PVR_DEPTHWRITE_DISABLE, \
      HACC_LAYER_DEPTH_NO_BIAS }

/*
 * The 1/z a later layer of depth sends for a vertex whose first-layer 1/z is inv_z. One
 * multiply; call it when the later layer's vertices are written.
 */
/* kosmos:node
   id: hacc.layer_depth.later_inv_z
   title: Layer depth biased inv Z
   call: hacc_layer_depth_later_inv_z
   stage: pure
   arg: depth runtime
   arg: inv_z float "Inverse Z"
   out: return float "Biased 1/z"
   see: wiki/pbr-materials.md
*/
static inline float hacc_layer_depth_later_inv_z(const hacc_layer_depth_t *depth, float inv_z) {
    return inv_z * depth->later_inv_z_scale;
}

#ifdef _arch_dreamcast
#include <kos.h>

/* Set the depth test of cxt for the first layer of a stack (first true) or a later one. */
/* kosmos:node
   id: hacc.layer_depth.apply
   title: Layer depth apply
   call: hacc_layer_depth_apply
   stage: setup
   arg: cxt runtime
   arg: depth runtime
   arg: first bool "First layer" default=1
   see: wiki/pbr-materials.md
*/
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
