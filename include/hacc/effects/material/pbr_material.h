/*
 * HACC Material: a lit surface material drawn as layers over a mesh's own triangles.
 *
 * A material is a set of tiling textures (128 x 128 or 256 x 256) and a list of layers. Each
 * layer draws the whole mesh once with one polygon header: the first in the opaque list,
 * where it writes depth, and the rest in the translucent list at the same depth, where each
 * one changes only the pixels on which this mesh is the nearest thing. It is never a
 * full-screen pass.
 *
 * How to use it:
 *   1. Load time: fill a hacc_pbr_material_def_t (hacc_pbr_def_surface for wood, stone and
 *      brick, hacc_pbr_def_ground for ground) and call hacc_pbr_material_init, which uploads
 *      the textures and compiles one header per layer.
 *   2. Load time, for each mesh: hacc_pbr_mesh_bake writes one vertex stream per layer.
 *   3. When the light moves: hacc_pbr_mesh_set_word or hacc_pbr_mesh_set_words.
 *   4. Each frame: load the transform matrix, fold the projection into it
 *      (ksma_meshr_xmtrx_apply), and call hacc_pbr_draw_opaque inside the opaque list and
 *      hacc_pbr_draw_layers inside the translucent list.
 *
 * What the program must set up:
 *   - pvr_init_params_t.autosort_disabled = 1, so the translucent list keeps the order the
 *     layers are sent in. KallistiOS has no call that reads this setting back, so it cannot
 *     be checked here. With sorting off the program must also send its other translucent
 *     objects back to front itself.
 *   - A vertex buffer large enough: every layer stores the mesh in it again.
 *
 * The layers built here touch no global chip register: no colour clamp, no palette, no fog.
 *
 * File: include/hacc/effects/material/pbr_material.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_FX_PBR_MATERIAL_H
#define HACC_FX_PBR_MATERIAL_H

#include <stdbool.h>
#include <stdint.h>
#include "../../core/types.h"
#include "../../math/trig_bump.h"

/* Most textures one material holds, and most layers it draws. */
#define HACC_PBR_TEXTURES_MAX 4u
#define HACC_PBR_LAYERS_MAX   12u

/* A layer that uses no texture names this slot. */
#define HACC_PBR_NO_TEXTURE   0xffu

/*
 * Light words for a light that does not move, from the measured table of the bump unit:
 * K1 + K2 sin S + K3 cos S cos(R - q). q is the light's direction round the texture, 256
 * steps to a turn. KEY, DAY, DUSK and NIGHT are diffuse words (light 50, 60, 12 and 35
 * degrees above the surface).
 */
#define HACC_PBR_WORD_KEY(q)   hacc_bump_pack_oargb(102u, 117u, 98u, (q))
#define HACC_PBR_WORD_DAY(q)   hacc_bump_pack_oargb(102u, 133u, 77u, (q))
#define HACC_PBR_WORD_DUSK(q)  hacc_bump_pack_oargb(77u, 37u, 175u, (q))
#define HACC_PBR_WORD_NIGHT(q) hacc_bump_pack_oargb(166u, 51u, 73u, (q))

/*
 * How far the diffuse light wraps round each material, 0 to 1: the level is
 * (1 - wrap) + wrap * N.L. Pass it to the routine that works out a diffuse light word.
 */
#define HACC_PBR_WRAP_WOOD    0.45f
#define HACC_PBR_WRAP_STONE   0.7f
#define HACC_PBR_WRAP_BRICK   0.8f
#define HACC_PBR_WRAP_GROUND  0.4f

/* How often the ground's fine grain and its slow colour drift repeat across one base tile. */
#define HACC_PBR_GROUND_DETAIL_UV 4.0f
#define HACC_PBR_GROUND_MACRO_UV  0.25f

/* What one layer does. R0 is the colour buffer the screen is made from. */
typedef enum hacc_pbr_layer_kind {
    /* Opaque list. R0 = texture. Writes depth. One textured layer. */
    HACC_PBR_LAYER_ALBEDO = 0,
    /* R0 = R0 * bump level. The level comes from the layer's light word. Textured. */
    HACC_PBR_LAYER_BUMP_MUL,
    /* R0 = R0 * texture, with the layer's own texture coordinate scale. Textured. */
    HACC_PBR_LAYER_TEX_MUL,
    /* R0 = clamp(R0 + bump level). A soft sheen. Textured. */
    HACC_PBR_LAYER_BUMP_ADD,
    /* R0 = R0 * colour. Untextured. */
    HACC_PBR_LAYER_COL_MUL,
    /* R0 = clamp(R0 + colour). Untextured. */
    HACC_PBR_LAYER_COL_ADD,
    /*
     * Tinted lit. R0 = colour * bump level, with the level from the layer's light word.
     * Textured (a bump texture). It gives a lit surface in a flat colour from one translucent
     * layer and no albedo texture: plastic, painted parts, or a colour picked for each mesh.
     * It replaces R0 on the surface's own pixels, so it hides every layer before it; put it
     * straight after the opaque layer. On the console each channel came out within 1 step of
     * 255 of colour * level.
     */
    HACC_PBR_LAYER_BUMP_TINT,
    /*
     * Opaque list. R0 = colour. Writes depth. Untextured. The first layer of a material that
     * has no albedo texture, such as one whose colour comes from a tinted lit layer.
     */
    HACC_PBR_LAYER_COL_BASE
} hacc_pbr_layer_kind_t;

/* Which light word a bump layer shows. Each kind is set for a whole mesh at once. */
typedef enum hacc_pbr_word {
    HACC_PBR_WORD_NONE = 0,
    HACC_PBR_WORD_DIFFUSE,
    HACC_PBR_WORD_SPECULAR,
    HACC_PBR_WORD_RIM
} hacc_pbr_word_t;

/*
 * One texture as the bake tool writes it: ready for the chip, so twiddled or VQ-compressed
 * data is stored that way already, with its mipmap chain if it has one.
 *   data    the texels, on a 32-byte boundary
 *   bytes   size of data, a multiple of 32
 *   fmt     KallistiOS format flags, for example PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED |
 *           PVR_TXRFMT_VQ_ENABLE, or PVR_TXRFMT_BUMP | PVR_TXRFMT_TWIDDLED
 *   w, h    size in texels
 *   filter  KallistiOS texture filter. Give a bump texture PVR_FILTER_NONE unless bilinear
 *           filtering of twiddled bump textures has been proven on the console
 *   mipmap  true when data holds a mipmap chain
 */
typedef struct hacc_pbr_texture_src {
    const void *data;
    uint32_t    bytes;
    int         fmt;
    uint16_t    w;
    uint16_t    h;
    int         filter;
    bool        mipmap;
} hacc_pbr_texture_src_t;

/*
 * One layer of a material definition.
 *   kind      what the layer does
 *   texture   index into the definition's textures, or HACC_PBR_NO_TEXTURE
 *   uv_scale  the mesh's texture coordinates are multiplied by this for the layer
 *   argb      the colour of a colour layer or of a tinted lit layer (its alpha is not used);
 *             ignored by the other kinds
 *   word      which light word a bump layer shows; HACC_PBR_WORD_NONE for the other kinds
 */
typedef struct hacc_pbr_layer_def {
    hacc_pbr_layer_kind_t kind;
    uint8_t               texture;
    float                 uv_scale;
    uint32_t              argb;
    hacc_pbr_word_t       word;
} hacc_pbr_layer_def_t;

/*
 * A material definition: its textures and its layers in drawing order. culling is the
 * KallistiOS culling mode for every textured layer (PVR_CULLING_NONE always draws right;
 * culling the faces that point away saves the chip work on a closed mesh).
 */
typedef struct hacc_pbr_material_def {
    hacc_pbr_texture_src_t textures[HACC_PBR_TEXTURES_MAX];
    uint32_t               texture_count;
    hacc_pbr_layer_def_t   layers[HACC_PBR_LAYERS_MAX];
    uint32_t               layer_count;
    int                    culling;
} hacc_pbr_material_def_t;

/*
 * Add one layer to the end of def. Returns false when the definition is full.
 */
static inline bool hacc_pbr_def_add_layer(hacc_pbr_material_def_t *def,
                                          hacc_pbr_layer_kind_t kind,
                                          uint8_t texture,
                                          float uv_scale,
                                          uint32_t argb,
                                          hacc_pbr_word_t word) {
    hacc_pbr_layer_def_t *layer;

    if (def->layer_count >= HACC_PBR_LAYERS_MAX) {
        return false;
    }
    layer = &def->layers[def->layer_count];
    layer->kind = kind;
    layer->texture = texture;
    layer->uv_scale = uv_scale;
    layer->argb = argb;
    layer->word = word;
    def->layer_count++;
    return true;
}

/*
 * Fill def with the two-layer surface that wood, dry stone and brick share: the albedo
 * texture, then a multiply by the bump level under the diffuse light word. The materials
 * differ in their textures and in how far the light wraps (HACC_PBR_WRAP_*). 2 textured
 * layers. Further layers (a sheen, a wet look) can be added with hacc_pbr_def_add_layer.
 */
static inline void hacc_pbr_def_surface(hacc_pbr_material_def_t *def,
                                        const hacc_pbr_texture_src_t *albedo,
                                        const hacc_pbr_texture_src_t *bump,
                                        int culling) {
    def->textures[0] = *albedo;
    def->textures[1] = *bump;
    def->texture_count = 2u;
    def->layer_count = 0u;
    def->culling = culling;
    (void)hacc_pbr_def_add_layer(def, HACC_PBR_LAYER_ALBEDO, 0u, 1.0f, HACC_COL_WHITE,
                                 HACC_PBR_WORD_NONE);
    (void)hacc_pbr_def_add_layer(def, HACC_PBR_LAYER_BUMP_MUL, 1u, 1.0f, HACC_COL_BLACK,
                                 HACC_PBR_WORD_DIFFUSE);
}

/*
 * Fill def with the four-layer ground: the base colour, a multiply by a fine grain tile that
 * repeats 4 times across the base, a multiply by a slow colour drift that repeats once
 * every 4 base tiles, then a multiply by the bump level. 4 textured layers.
 */
static inline void hacc_pbr_def_ground(hacc_pbr_material_def_t *def,
                                       const hacc_pbr_texture_src_t *base,
                                       const hacc_pbr_texture_src_t *detail,
                                       const hacc_pbr_texture_src_t *macro,
                                       const hacc_pbr_texture_src_t *bump,
                                       int culling) {
    def->textures[0] = *base;
    def->textures[1] = *detail;
    def->textures[2] = *macro;
    def->textures[3] = *bump;
    def->texture_count = 4u;
    def->layer_count = 0u;
    def->culling = culling;
    (void)hacc_pbr_def_add_layer(def, HACC_PBR_LAYER_ALBEDO, 0u, 1.0f, HACC_COL_WHITE,
                                 HACC_PBR_WORD_NONE);
    (void)hacc_pbr_def_add_layer(def, HACC_PBR_LAYER_TEX_MUL, 1u, HACC_PBR_GROUND_DETAIL_UV,
                                 HACC_COL_WHITE, HACC_PBR_WORD_NONE);
    (void)hacc_pbr_def_add_layer(def, HACC_PBR_LAYER_TEX_MUL, 2u, HACC_PBR_GROUND_MACRO_UV,
                                 HACC_COL_WHITE, HACC_PBR_WORD_NONE);
    (void)hacc_pbr_def_add_layer(def, HACC_PBR_LAYER_BUMP_MUL, 3u, 1.0f, HACC_COL_BLACK,
                                 HACC_PBR_WORD_DIFFUSE);
}

/*
 * Fill def with the two-layer painted surface: a flat opaque base, then a tinted lit layer
 * that replaces it with argb times the bump level under the diffuse light word. It needs one
 * bump texture and no albedo texture. 1 untextured and 1 textured layer.
 *   bump           the bump texture
 *   bump_uv_scale  how often the bump texture repeats across one unit of the mesh's
 *                  texture coordinates
 *   argb           the surface colour
 */
static inline void hacc_pbr_def_painted(hacc_pbr_material_def_t *def,
                                        const hacc_pbr_texture_src_t *bump,
                                        float bump_uv_scale,
                                        uint32_t argb,
                                        int culling) {
    def->textures[0] = *bump;
    def->texture_count = 1u;
    def->layer_count = 0u;
    def->culling = culling;
    (void)hacc_pbr_def_add_layer(def, HACC_PBR_LAYER_COL_BASE, HACC_PBR_NO_TEXTURE, 1.0f,
                                 HACC_COL_BLACK, HACC_PBR_WORD_NONE);
    (void)hacc_pbr_def_add_layer(def, HACC_PBR_LAYER_BUMP_TINT, 0u, bump_uv_scale, argb,
                                 HACC_PBR_WORD_DIFFUSE);
}

/* True for the layer kinds that read a bump texture and carry a light word. */
static inline bool hacc_pbr_kind_is_bump(hacc_pbr_layer_kind_t kind) {
    return kind == HACC_PBR_LAYER_BUMP_MUL || kind == HACC_PBR_LAYER_BUMP_ADD ||
           kind == HACC_PBR_LAYER_BUMP_TINT;
}

/* True for the layer kinds that read no texture. */
static inline bool hacc_pbr_kind_is_colour(hacc_pbr_layer_kind_t kind) {
    return kind == HACC_PBR_LAYER_COL_MUL || kind == HACC_PBR_LAYER_COL_ADD ||
           kind == HACC_PBR_LAYER_COL_BASE;
}

/* True for the layer kinds drawn in the opaque list. */
static inline bool hacc_pbr_kind_is_opaque(hacc_pbr_layer_kind_t kind) {
    return kind == HACC_PBR_LAYER_ALBEDO || kind == HACC_PBR_LAYER_COL_BASE;
}

#ifdef _arch_dreamcast
#include <kos.h>
#include <sh4zam/shz_mem.h>
#include "sh4der_sqsend.h"
#include "sh4der_dense.h"
#include "ksma_mesh_ram.h"
#include "../../math/blend_alu.h"
#include "../../math/sample.h"

/* The KallistiOS texture format bits that name the pixel format, and their bump value. */
#define HACC_PBR_FMT_PIXEL_MASK (7 << 27)

/* The alpha byte of a packed colour at its largest. */
#define HACC_PBR_ALPHA_FULL     0xff000000u

/* Texture sources and layer buffers must sit on this boundary, in bytes. */
#define HACC_PBR_ALIGN_MASK     31u

/* Where a vertex's u, v, colour and offset colour sit among its four carried stream words. */
#define HACC_PBR_ATTR_U         0u
#define HACC_PBR_ATTR_V         1u
#define HACC_PBR_ATTR_ARGB      2u
#define HACC_PBR_ATTR_OARGB     3u

/* One compiled layer: its header and what the mesh bake needs to know about it. */
typedef struct hacc_pbr_layer {
    pvr_poly_hdr_t        hdr;
    hacc_pbr_layer_kind_t kind;
    hacc_pbr_word_t       word;
    float                 uv_scale;
    uint32_t              argb;
} hacc_pbr_layer_t;

/* A material ready to draw. Filled by hacc_pbr_material_init; read it, do not write it. */
typedef struct hacc_pbr_material {
    hacc_pbr_layer_t layers[HACC_PBR_LAYERS_MAX];
    pvr_ptr_t        tex[HACC_PBR_TEXTURES_MAX];
    uint32_t         layer_count;
    uint32_t         texture_count;
    /* Video memory the textures take, in bytes. */
    uint32_t         vram_bytes;
} hacc_pbr_material_t;

/*
 * One mesh dressed in one material: a vertex stream for each layer, all holding the same
 * positions in the same order. Filled by hacc_pbr_mesh_bake.
 */
typedef struct hacc_pbr_mesh {
    ksma_meshr_blk_t *streams;
    uint32_t          vtx_count;
    uint32_t          layer_count;
    uint32_t          blocks_per_layer;
} hacc_pbr_mesh_t;

/* Free every texture of mat and clear it. Safe on a material whose init failed. */
static inline void hacc_pbr_material_shutdown(hacc_pbr_material_t *mat) {
    uint32_t i;

    for (i = 0u; i < HACC_PBR_TEXTURES_MAX; i++) {
        if (mat->tex[i]) {
            pvr_mem_free(mat->tex[i]);
            mat->tex[i] = NULL;
        }
    }
    mat->layer_count = 0u;
    mat->texture_count = 0u;
    mat->vram_bytes = 0u;
}

/* Upload the textures of def into video memory. Returns false when one does not fit. */
static inline bool hacc_pbr_upload_textures_(hacc_pbr_material_t *mat,
                                             const hacc_pbr_material_def_t *def) {
    uint32_t i;

    for (i = 0u; i < def->texture_count; i++) {
        const hacc_pbr_texture_src_t *src = &def->textures[i];

        if (((uintptr_t)src->data & HACC_PBR_ALIGN_MASK) != 0u ||
            (src->bytes & HACC_PBR_ALIGN_MASK) != 0u || src->bytes == 0u) {
            return false;
        }
        mat->tex[i] = pvr_mem_malloc(src->bytes);
        if (!mat->tex[i]) {
            return false;
        }
        pvr_txr_load(src->data, mat->tex[i], src->bytes);
        mat->vram_bytes += src->bytes;
    }
    mat->texture_count = def->texture_count;
    return true;
}

/* Compile the header of a layer that reads a colour texture. */
static inline void hacc_pbr_compile_texture_layer_(hacc_pbr_layer_t *layer,
                                                   const hacc_pbr_texture_src_t *src,
                                                   pvr_ptr_t tex,
                                                   int culling) {
    hacc_sampler_t sampler;
    const hacc_sampler_opts_t opts = {
        src->filter,
        PVR_UVCLAMP_NONE,
        culling,
        HACC_LAYER_DEPTH_SURFACE_INIT,
        src->mipmap
    };

    hacc_sampler_init_opts(&sampler, tex, src->fmt, (int)src->w, (int)src->h, &opts);
    if (layer->kind == HACC_PBR_LAYER_ALBEDO) {
        shz_memcpy32(&layer->hdr, &sampler.hdr_op, sizeof(layer->hdr));
    } else {
        shz_memcpy32(&layer->hdr, &sampler.hdr_mul_r0, sizeof(layer->hdr));
    }
}

/*
 * Compile the header of a layer that reads a bump texture. Returns false when the texture
 * is not a bump texture, or is not twiddled and asks for a filter.
 */
static inline bool hacc_pbr_compile_bump_layer_(hacc_pbr_layer_t *layer,
                                                const hacc_pbr_texture_src_t *src,
                                                pvr_ptr_t tex,
                                                int culling) {
    hacc_bump_hdr_opts_t opts = {
        (src->fmt & PVR_TXRFMT_NONTWIDDLED) == 0,
        src->filter,
        PVR_UVCLAMP_NONE,
        culling,
        HACC_LAYER_DEPTH_SURFACE_INIT,
        HACC_BUMP_BLEND_MUL_R0
    };

    if ((src->fmt & HACC_PBR_FMT_PIXEL_MASK) != PVR_TXRFMT_BUMP) {
        return false;
    }
    if (layer->kind == HACC_PBR_LAYER_BUMP_ADD) {
        opts.blend = HACC_BUMP_BLEND_ADD_R0;
    }
    if (layer->kind == HACC_PBR_LAYER_BUMP_TINT) {
        opts.blend = HACC_BUMP_BLEND_TINT_LIT;
    }
    return hacc_bump_compile_hdr_opts(&layer->hdr, PVR_LIST_TR_POLY, (int)src->w, (int)src->h,
                                      tex, &opts);
}

/* Compile the header of the flat opaque base layer: depth-tested, writes depth. */
static inline void hacc_pbr_compile_base_layer_(hacc_pbr_layer_t *layer, int culling) {
    const hacc_layer_depth_t depth = HACC_LAYER_DEPTH_SURFACE_INIT;
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = culling;
    hacc_layer_depth_apply(&cxt, &depth, true);
    pvr_poly_compile(&layer->hdr, &cxt);
}

/* Compile the header of a layer that draws a flat colour. */
static inline void hacc_pbr_compile_colour_layer_(hacc_pbr_layer_t *layer,
                                                  const hacc_alu_t *alu,
                                                  int culling) {
    if (layer->kind == HACC_PBR_LAYER_COL_BASE) {
        hacc_pbr_compile_base_layer_(layer, culling);
    } else if (layer->kind == HACC_PBR_LAYER_COL_MUL) {
        shz_memcpy32(&layer->hdr, &alu->hdr_col_mul_r0, sizeof(layer->hdr));
    } else {
        shz_memcpy32(&layer->hdr, &alu->hdr_col_add_r0, sizeof(layer->hdr));
    }
}

/* Compile every layer header of def. Returns false when a layer cannot be built. */
static inline bool hacc_pbr_compile_layers_(hacc_pbr_material_t *mat,
                                            const hacc_pbr_material_def_t *def) {
    const hacc_layer_depth_t depth = HACC_LAYER_DEPTH_SURFACE_INIT;
    hacc_alu_t alu;
    uint32_t i;

    hacc_alu_init_depth(&alu, &depth);
    for (i = 0u; i < def->layer_count; i++) {
        const hacc_pbr_layer_def_t *ld = &def->layers[i];
        hacc_pbr_layer_t *layer = &mat->layers[i];
        const bool textured = !hacc_pbr_kind_is_colour(ld->kind);

        if (textured && ld->texture >= def->texture_count) {
            return false;
        }
        layer->kind = ld->kind;
        layer->word = ld->word;
        layer->uv_scale = ld->uv_scale;
        layer->argb = ld->argb;
        if (!textured) {
            hacc_pbr_compile_colour_layer_(layer, &alu, def->culling);
        } else if (hacc_pbr_kind_is_bump(ld->kind)) {
            if (!hacc_pbr_compile_bump_layer_(layer, &def->textures[ld->texture],
                                              mat->tex[ld->texture], def->culling)) {
                return false;
            }
        } else {
            hacc_pbr_compile_texture_layer_(layer, &def->textures[ld->texture],
                                            mat->tex[ld->texture], def->culling);
        }
        sh4der_dense_strip6(&layer->hdr);
    }
    mat->layer_count = def->layer_count;
    return true;
}

/*
 * Build mat from def: upload its textures and compile one header per layer. Call once at
 * load time, after pvr_init. Returns false, with nothing left allocated, when def has no
 * layer or too many layers or textures, a texture is not on a 32-byte boundary or does not
 * fit in video memory, a layer names a texture that is not there, or a bump layer's texture
 * is not a bump texture or is not twiddled and asks for a filter. mat->vram_bytes holds the
 * video memory taken. Free with hacc_pbr_material_shutdown.
 */
static inline bool hacc_pbr_material_init(hacc_pbr_material_t *mat,
                                          const hacc_pbr_material_def_t *def) {
    uint32_t i;

    for (i = 0u; i < HACC_PBR_TEXTURES_MAX; i++) {
        mat->tex[i] = NULL;
    }
    mat->layer_count = 0u;
    mat->texture_count = 0u;
    mat->vram_bytes = 0u;
    if (def->layer_count == 0u || def->layer_count > HACC_PBR_LAYERS_MAX ||
        def->texture_count > HACC_PBR_TEXTURES_MAX) {
        return false;
    }
    if (!hacc_pbr_upload_textures_(mat, def) || !hacc_pbr_compile_layers_(mat, def)) {
        hacc_pbr_material_shutdown(mat);
        return false;
    }
    return true;
}

/*
 * The number of 32-byte stream blocks hacc_pbr_mesh_bake needs for a mesh that sends
 * send_count vertices: one stream of send_count + 1 blocks for each layer of mat.
 */
static inline uint32_t hacc_pbr_mesh_blocks(const hacc_pbr_material_t *mat, uint32_t send_count) {
    return mat->layer_count * ksma_meshr_blocks(send_count);
}

/* The stream of layer number layer. */
static inline ksma_meshr_blk_t *hacc_pbr_mesh_stream_(const hacc_pbr_mesh_t *inst,
                                                      uint32_t layer) {
    return &inst->streams[layer * inst->blocks_per_layer];
}

/*
 * The colour every vertex of a layer carries. A tinted lit layer carries its colour with an
 * alpha of 255, because the chip multiplies the bump level by the vertex alpha.
 */
static inline uint32_t hacc_pbr_layer_vertex_argb_(const hacc_pbr_layer_t *layer) {
    if (layer->kind == HACC_PBR_LAYER_BUMP_TINT) {
        return layer->argb | HACC_PBR_ALPHA_FULL;
    }
    if (hacc_pbr_kind_is_bump(layer->kind)) {
        return HACC_COL_BLACK;
    }
    if (hacc_pbr_kind_is_colour(layer->kind)) {
        return layer->argb;
    }
    return HACC_COL_WHITE;
}

/* Write the stream of one layer from the mesh's strips, in the order they are sent. */
static inline void hacc_pbr_bake_layer_(ksma_meshr_blk_t *stream,
                                        const hacc_pbr_layer_t *layer,
                                        const ksma_mesh_t *mesh) {
    const uint16_t *list = mesh->strips;
    const uint16_t *const end = list + mesh->strips_len;
    const uint32_t argb = hacc_pbr_layer_vertex_argb_(layer);
    uint32_t i = 0u;

    while (list < end) {
        const uint32_t n = *list++;
        uint32_t k;

        for (k = 0u; k < n; k++) {
            const ksma_mesh_vtx_t *r = &mesh->vtx[list[k]];
            const uint32_t u = ksma_float_bits(r->u * layer->uv_scale);
            const uint32_t v = ksma_float_bits(r->v * layer->uv_scale);

            ksma_meshr_put(stream, i, r->x, r->y, r->z, k + 1u == n, u, v, argb, 0u);
            i++;
        }
        list += n;
    }
    ksma_meshr_put_pad(stream, i);
}

/*
 * Dress mesh in mat: write one vertex stream per layer into storage. Every stream holds the
 * same positions in the same order, so every layer lands on exactly the same pixels at
 * exactly the same depth; the streams differ in texture coordinates, colour and light word.
 * Call once at load time.
 *   mesh     a mesh baked by ksma_mesh_bake or ksma_mesh_adopt
 *   storage  cap blocks on a 32-byte boundary, kept for as long as inst is drawn
 *   cap      at least hacc_pbr_mesh_blocks(mat, mesh->send_count)
 * Returns false and writes nothing when the mesh is empty or cap is too small. The light
 * words start at 0 (black): set them before the first draw.
 * RAM: 32 bytes for each vertex sent, for each layer.
 */
static inline bool hacc_pbr_mesh_bake(hacc_pbr_mesh_t *inst,
                                      const hacc_pbr_material_t *mat,
                                      const ksma_mesh_t *mesh,
                                      ksma_meshr_blk_t *storage,
                                      uint32_t cap) {
    uint32_t layer;

    if (mesh->send_count == 0u || mesh->strip_count == 0u || mat->layer_count == 0u ||
        cap < hacc_pbr_mesh_blocks(mat, mesh->send_count)) {
        return false;
    }
    inst->streams = storage;
    inst->vtx_count = mesh->send_count;
    inst->layer_count = mat->layer_count;
    inst->blocks_per_layer = ksma_meshr_blocks(mesh->send_count);
    for (layer = 0u; layer < mat->layer_count; layer++) {
        hacc_pbr_bake_layer_(hacc_pbr_mesh_stream_(inst, layer), &mat->layers[layer], mesh);
    }
    return true;
}

/*
 * Give every triangle of the mesh the same light word, in every bump layer that shows
 * which. Use it for a small or distant object, or for a light fixed at load. word comes from
 * hacc_bump_pack_oargb, from one of the HACC_PBR_WORD_* presets, or from the optional
 * SH-4 helper that works a word out from a light direction.
 * Cost: one 4-byte store for each vertex of each such layer.
 */
static inline void hacc_pbr_mesh_set_word(hacc_pbr_mesh_t *inst,
                                          const hacc_pbr_material_t *mat,
                                          hacc_pbr_word_t which,
                                          uint32_t word) {
    uint32_t layer;
    uint32_t i;

    for (layer = 0u; layer < inst->layer_count; layer++) {
        uint32_t *w;

        if (mat->layers[layer].word != which) {
            continue;
        }
        w = &hacc_pbr_mesh_stream_(inst, layer)->w[0];
        for (i = 0u; i < inst->vtx_count; i++) {
            w[ksma_meshr_attr_at(i) + HACC_PBR_ATTR_OARGB] = word;
        }
    }
}

/*
 * Give each triangle its own light word, in every bump layer that shows which. words holds
 * one word for each vertex in the order the mesh is sent (inst->vtx_count of them). The chip
 * lights a triangle with the word of the last vertex sent for it, so words[i] is the word
 * of the triangle that vertex i completes; the first two words of each strip are not shown.
 * Cost: one 4-byte load and store for each vertex of each such layer.
 */
static inline void hacc_pbr_mesh_set_words(hacc_pbr_mesh_t *inst,
                                           const hacc_pbr_material_t *mat,
                                           hacc_pbr_word_t which,
                                           const uint32_t *words) {
    uint32_t layer;
    uint32_t i;

    for (layer = 0u; layer < inst->layer_count; layer++) {
        uint32_t *w;

        if (mat->layers[layer].word != which) {
            continue;
        }
        w = &hacc_pbr_mesh_stream_(inst, layer)->w[0];
        for (i = 0u; i < inst->vtx_count; i++) {
            w[ksma_meshr_attr_at(i) + HACC_PBR_ATTR_OARGB] = words[i];
        }
    }
}

/* Send the layers of one list: each layer's header, then the mesh through its stream. */
static inline uint32_t hacc_pbr_draw_list_(const hacc_pbr_mesh_t *inst,
                                           const hacc_pbr_material_t *mat,
                                           uint32_t sq,
                                           bool opaque) {
    uint32_t layer;

    for (layer = 0u; layer < inst->layer_count; layer++) {
        const hacc_pbr_layer_t *l = &mat->layers[layer];

        if (hacc_pbr_kind_is_opaque(l->kind) != opaque) {
            continue;
        }
        sq = sh4der_sqsend_hdr32(sq, &l->hdr);
        ksma_meshr_send_ta(hacc_pbr_mesh_stream_(inst, layer), inst->vtx_count, &sq);
    }
    return sq;
}

/*
 * Send the opaque layer of the mesh. Call inside pvr_list_begin(PVR_LIST_OP_POLY), between
 * sh4der_sqsend_begin and sh4der_sqsend_end; sq is the store-queue address and the new one
 * is returned.
 *
 * Before the call the transform matrix (XMTRX) must hold view times world for this mesh
 * with the projection folded in by ksma_meshr_xmtrx_apply, and the mesh must lie wholly in
 * front of the near plane and inside the guard band (ksma_mesh_classify returns
 * KSMA_MESH_FAST): this path does not clip.
 * Cost: the mesh is transformed and sent once, about 12 SH-4 cycles a vertex before the
 * chip's own intake time.
 */
static inline uint32_t hacc_pbr_draw_opaque(const hacc_pbr_mesh_t *inst,
                                            const hacc_pbr_material_t *mat,
                                            uint32_t sq) {
    return hacc_pbr_draw_list_(inst, mat, sq, true);
}

/*
 * Send the translucent layers of the mesh, in order. Call inside
 * pvr_list_begin(PVR_LIST_TR_POLY), between sh4der_sqsend_begin and sh4der_sqsend_end; sq is
 * the store-queue address and the new one is returned.
 *
 * The transform matrix must hold exactly the matrix hacc_pbr_draw_opaque was given for this
 * mesh in this frame, bit for bit: build it with the same calls from the same values, or
 * keep a copy and load it again. Only then do the layers come out at the depth of the
 * opaque layer. The translucent list must keep submission order (autosort_disabled).
 * Cost: the mesh is transformed and sent once for each translucent layer.
 */
static inline uint32_t hacc_pbr_draw_layers(const hacc_pbr_mesh_t *inst,
                                            const hacc_pbr_material_t *mat,
                                            uint32_t sq) {
    return hacc_pbr_draw_list_(inst, mat, sq, false);
}
#endif

#endif
