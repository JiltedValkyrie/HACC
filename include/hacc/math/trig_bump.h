/*
 * HACC Math: Holly bump mapping (K1, K2, K3, Q) light word, bump texels and bump headers.
 *
 * File: include/hacc/math/trig_bump.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_MATH_TRIG_BUMP_H
#define HACC_MATH_TRIG_BUMP_H

#include <stdbool.h>
#include <stdint.h>
#include "../core/types.h"
#include "../core/sq.h"
#include "layer_depth.h"

/*
 * Pack the four bump parameters into the offset colour of a bump-mapped polygon. For a
 * texel with elevation S and azimuth R the chip outputs
 * K1 + K2 * sin(S) + K3 * cos(S) * cos(R - Q), where Q (q_dir) is the light direction.
 */
/* kosmos:node
   id: hacc.bump.pack_oargb
   title: Pack bump OARGB
   call: hacc_bump_pack_oargb
   stage: pure
   arg: k1 int "K1" min=0 max=255 default=128
   arg: k2 int "K2" min=0 max=255 default=0
   arg: k3 int "K3" min=0 max=255 default=0
   arg: q_dir int "Azimuth Q" min=0 max=255 default=0
   out: return int "OARGB word"
   see: wiki/pbr-materials.md
*/
static inline uint32_t hacc_bump_pack_oargb(uint8_t k1,
                                            uint8_t k2,
                                            uint8_t k3,
                                            uint8_t q_dir) {
    return ((uint32_t)k1 << 24) | ((uint32_t)k2 << 16) | ((uint32_t)k3 << 8) | (uint32_t)q_dir;
}

/* Pack one 16-bit bump texel: elevation S in the upper byte, azimuth R in the lower byte. */
static inline uint16_t hacc_bump_pack_texel(uint8_t elev_s, uint8_t azim_r) {
    return (uint16_t)(((uint32_t)elev_s << 8) | (uint32_t)azim_r);
}

#ifdef _arch_dreamcast
#include <kos.h>

/* What a translucent bump layer does with the level the chip works out for each pixel. */
typedef enum hacc_bump_blend {
    /* KallistiOS's default blend for the list. */
    HACC_BUMP_BLEND_DEFAULT = 0,
    /* R0 = R0 * level. */
    HACC_BUMP_BLEND_MUL_R0,
    /* R0 = clamp(R0 + level). */
    HACC_BUMP_BLEND_ADD_R0,
    /*
     * R0 = vertex colour * level: the layer replaces what is in R0 with a flat colour lit by
     * the bump texture. The chip takes the level as the layer's alpha here, and on the
     * console the result is within 1 step of 255 of colour * level in each channel.
     */
    HACC_BUMP_BLEND_TINT_LIT,
    /*
     * R0 = clamp(2 * R0 * level): the multiply with the result counted twice, once from each
     * side of the blend. A fully lit texel then shows twice the colour under it, so a light
     * can brighten a surface past its albedo.
     */
    HACC_BUMP_BLEND_MUL2_R0
} hacc_bump_blend_t;

/*
 * The settings hacc_bump_compile_hdr_opts takes besides the texture itself.
 *   twiddled  true when the bump texture is stored twiddled
 *   filter    KallistiOS texture filter. A texture that is not twiddled only takes
 *             PVR_FILTER_NONE
 *   uv_clamp  KallistiOS clamp setting; PVR_UVCLAMP_NONE lets the texture tile
 *   culling   KallistiOS culling mode
 *   depth     the depth settings: screen layers or surface layers (see layer_depth.h).
 *             They apply in the translucent list; an opaque bump layer always keeps
 *             KallistiOS's own test, which is depth-tested and writes depth
 *   blend     what a translucent layer does with the level; ignored in the opaque list
 */
typedef struct hacc_bump_hdr_opts {
    bool               twiddled;
    int                filter;
    int                uv_clamp;
    int                culling;
    hacc_layer_depth_t depth;
    hacc_bump_blend_t  blend;
} hacc_bump_hdr_opts_t;

/*
 * Set how a translucent bump layer blends. The multiplies and the add keep the decal texture
 * mode, in which a black vertex colour leaves the level as the layer's colour. The tinted
 * lit blend uses the modulate mode instead: the layer's colour is then the vertex colour and
 * its alpha is the level, and blending by source alpha gives colour * level.
 */
static inline void hacc_bump_apply_blend_(pvr_poly_cxt_t *cxt, hacc_bump_blend_t blend) {
    cxt->blend.src_enable = false;
    cxt->blend.dst_enable = false;
    switch (blend) {
    case HACC_BUMP_BLEND_MUL_R0:
        cxt->blend.src = PVR_BLEND_ZERO;
        cxt->blend.dst = PVR_BLEND_DESTCOLOR;
        break;
    case HACC_BUMP_BLEND_ADD_R0:
        cxt->blend.src = PVR_BLEND_ONE;
        cxt->blend.dst = PVR_BLEND_ONE;
        break;
    case HACC_BUMP_BLEND_MUL2_R0:
        /* Source weighted by R0 plus R0 weighted by the source: 2 * level * R0. */
        cxt->blend.src = PVR_BLEND_DESTCOLOR;
        cxt->blend.dst = PVR_BLEND_DESTCOLOR;
        break;
    case HACC_BUMP_BLEND_TINT_LIT:
        cxt->txr.env = PVR_TXRENV_MODULATE;
        cxt->gen.alpha = PVR_ALPHA_ENABLE;
        cxt->txr.alpha = PVR_TXRALPHA_ENABLE;
        cxt->blend.src = PVR_BLEND_SRCALPHA;
        cxt->blend.dst = PVR_BLEND_ZERO;
        break;
    default:
        break;
    }
}

/*
 * Compile a header for the bump texture bump_tex (tw x th) in list. The header sets the
 * offset bit, so every vertex drawn with it must carry a light word from
 * hacc_bump_pack_oargb in its offset colour. Its colour must be black, except under
 * HACC_BUMP_BLEND_TINT_LIT, where it is the layer's colour with an alpha of 255.
 *
 * Returns false and compiles nothing when the texture is not twiddled and filter is not
 * PVR_FILTER_NONE: that combination hangs Holly 2.42.
 */
/* kosmos:node
   id: hacc.bump.compile_hdr_opts
   title: Compile bump header
   call: hacc_bump_compile_hdr_opts
   stage: setup
   arg: hdr runtime
   arg: list runtime
   arg: tw int "Width" min=8 max=1024 default=128 unit=px
   arg: th int "Height" min=8 max=1024 default=128 unit=px
   arg: bump_tex runtime
   arg: opts runtime
   out: return bool "OK"
   see: wiki/pbr-materials.md
*/
static inline bool hacc_bump_compile_hdr_opts(pvr_poly_hdr_t *hdr,
                                              pvr_list_t list,
                                              int tw,
                                              int th,
                                              pvr_ptr_t bump_tex,
                                              const hacc_bump_hdr_opts_t *opts) {
    pvr_poly_cxt_t cxt;
    int fmt = PVR_TXRFMT_BUMP | PVR_TXRFMT_TWIDDLED;

    if (!opts->twiddled) {
        if (opts->filter != PVR_FILTER_NONE) {
            return false;
        }
        fmt = PVR_TXRFMT_BUMP | PVR_TXRFMT_NONTWIDDLED;
    }
    pvr_poly_cxt_txr(&cxt, list, fmt, tw, th, bump_tex, opts->filter);
    cxt.gen.culling = opts->culling;
    cxt.gen.specular = true;
    cxt.txr.env = PVR_TXRENV_DECAL;
    cxt.txr.uv_clamp = opts->uv_clamp;
    if (list == PVR_LIST_TR_POLY) {
        hacc_layer_depth_apply(&cxt, &opts->depth, false);
    }
    if (list == PVR_LIST_TR_POLY && opts->blend != HACC_BUMP_BLEND_DEFAULT) {
        hacc_bump_apply_blend_(&cxt, opts->blend);
    }
    pvr_poly_compile(hdr, &cxt);
    return true;
}

/*
 * Compile a screen-layer header for the non-twiddled bump texture bump_tex (tw x th).
 * Filtering is always off: a non-twiddled bump texture with bilinear filtering hangs
 * Holly 2.42.
 */
static inline void hacc_bump_compile_hdr(pvr_poly_hdr_t *hdr,
                                         pvr_list_t list,
                                         int tw,
                                         int th,
                                         pvr_ptr_t bump_tex) {
    const hacc_bump_hdr_opts_t opts = {
        false,
        PVR_FILTER_NONE,
        PVR_UVCLAMP_UV,
        PVR_CULLING_NONE,
        HACC_LAYER_DEPTH_SCREEN_INIT,
        HACC_BUMP_BLEND_DEFAULT
    };

    (void)hacc_bump_compile_hdr_opts(hdr, list, tw, th, bump_tex, &opts);
}

/*
 * Draw one bump-mapped layer of w x h pixels at depth z. k123q comes from
 * hacc_bump_pack_oargb.
 */
static inline void hacc_bump_emit_rect(const pvr_poly_hdr_t *hdr,
                                       float w,
                                       float h,
                                       float z,
                                       uint32_t k123q) {
    hacc_sq_rect_oargb(hdr, 0.0f, 0.0f, w, h, z,
                       0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_BLACK, k123q);
}
#endif

#endif
