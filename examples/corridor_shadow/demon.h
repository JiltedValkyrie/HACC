/*
 * HACC Example: the demon of the corridor demo, drawn as lit meshes (stage 2 and later).
 *
 * File: examples/corridor_shadow/demon.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * The demon is three visible parts: the body, the hood and the lantern frame. Each part keeps
 * one vertex stream in RAM for the whole run. The stream
 * holds the part's positions, normals and texture coordinates in the layout the KOSMOS Maths
 * lit kernel reads (ksma_mesh_ram_lit.h). Every frame each part is placed in the corridor,
 * lit by the lantern on the SH-4, and sent to the tile accelerator inside the opaque list,
 * after the corridor. This is the first send.
 *
 * The body and the hood get a second send in the translucent list, after the corridor's own
 * translucent layer. It sends the same strips with a bump texture, one draw for each light
 * group, and multiplies them onto the picture. Then come the lamp glass and the red eye, added.
 *
 * Use, in this order:
 *   1. After pvr_init: demon_init(&d). It uploads the textures to video memory, compiles the
 *      headers, and builds the vertex streams.
 *   2. Each frame, before any list is opened: demon_prepare(&d, &frame). It does CPU work only.
 *   3. Inside pvr_list_begin(PVR_LIST_OP_POLY), after the corridor: demon_draw_opaque(&d, &view).
 *   4. Inside pvr_list_begin(PVR_LIST_TR_POLY), after corridor_scene_draw_translucent:
 *      demon_draw_translucent(&d, &view).
 *   5. At exit: demon_shutdown(&d).
 *
 * The lit kernel does no clipping. A part whose bounding sphere lies wholly behind the camera
 * or outside the view is not sent and is not counted. A part whose sphere crosses the near
 * plane, or reaches past the guard band, is not sent for that frame and is counted in
 * stats.clipped. The second send follows the first: a part whose first send was left out is
 * not sent again.
 */

#ifndef HACC_EXAMPLE_CORRIDOR_DEMON_H
#define HACC_EXAMPLE_CORRIDOR_DEMON_H

#if defined(CORRIDOR_STAGE) && CORRIDOR_STAGE >= 2

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <kos.h>
#include <sh4zam/shz_sh4zam.h>
#include "ksma_mesh.h"
#include "ksma_mesh_ram.h"
#include "ksma_mesh_ram_lit.h"
#ifdef DEMON_FLAT_BUMP_SEND
/* The bump send reads the first send's lit stream: no second copy of the vertices. */
#include "ksma_mesh_ram_lit_flat.h"
/*
 * The first send goes out in the two-volume intensity format, so the shadow volumes darken the
 * demon too: inside a volume the PVR uses each vertex's second intensity (the ambient).
 */
#define DEMON_SELF_SHADOW
#include "ksma_mesh_ram_lit_tpcm.h"
#endif
#include "sh4der_sqsend.h"
#include "hacc/core/types.h"
#include "hacc/math/layer_depth.h"
#include "hacc/math/trig_bump.h"
#include "hacc/hybrid/bump_light_word.h"
#include "corridor_assets.h"
#include "corridor_scene.h"

/* ---- Constants ----------------------------------------------------------------------------- */

/* Floats in a position, a normal or a colour triple. */
#define DEMON_VEC3              3u
/* Words in one baked vertex record: flags, x, y, z, u, v, colour, offset colour. */
#define DEMON_RECORD_WORDS      8u
#define DEMON_RECORD_FLAG_WORD  0u
#define DEMON_RECORD_X_WORD     1u
#define DEMON_RECORD_U_WORD     4u
#define DEMON_RECORD_V_WORD     5u
/* Words in one group table entry: group number, first vertex, vertex count. */
#define DEMON_GROUP_WORDS       3u
#define DEMON_GROUP_FIRST_WORD  1u
#define DEMON_GROUP_COUNT_WORD  2u
/* Flags word of the last vertex of a strip. */
#define DEMON_LAST_FLAG         0xf0000000u
/* Vertex streams and texture uploads sit on 32 bytes. */
#define DEMON_ALIGN             32u
#define DEMON_ALIGN_MASK        (DEMON_ALIGN - 1u)
/* The diffuse strength at the lantern's distance is DEMON_LIGHT_KD, then the falloff applies. */
#define DEMON_LIGHT_KD          1.0f
/* The light every part gets from all sides, with no lantern. */
#define DEMON_AMBIENT           0.08f
/*
 * Inside a shadow volume the demon is drawn at the corridor stone's shadow level in plain
 * white light (face1), so he darkens as the walls do and does not turn flat black.
 */
#define DEMON_SHADOW_LEVEL      CORRIDOR_STONE_AMBIENT_LEVEL
#define DEMON_SHADOW_FACE       1.0f
/* Falloff: 1 / (1 + d^2 / DEMON_FALLOFF_RADIUS2), never below DEMON_FALLOFF_FLOOR. */
#define DEMON_FALLOFF_RADIUS2   36.0f
#define DEMON_FALLOFF_FLOOR     0.35f
/* Every matrix is a turn and a move, so the sphere test needs no stretch factor. */
#define DEMON_MATRIX_SCALE      1.0f
/* Columns of a 4 x 4 matrix. */
#define DEMON_MAT_COLS          4u
/* Diffuse wrap of the bump light word. 0.92 gives the same 0.08 ambient as DEMON_AMBIENT. */
#define DEMON_BUMP_WRAP         0.92f
/*
 * With skip_unlit_groups set, a light group whose average normal points away from the lantern
 * (cosine below this) gets no bump send. It keeps the first send's shading there.
 */
#define DEMON_BUMP_FACING_MIN   0.0f
/*
 * Vertex colour of the bump send. The bump header uses decal mode, and trig_bump.h wants a
 * black vertex colour there, as the corridor's bump layer has.
 */
#define DEMON_BUMP_ARGB         HACC_COL_BLACK
/* Most light groups a part has: the body has six. */
#define DEMON_BUMP_GROUPS_MAX   CORRIDOR_PART_BODY_GROUPS
/* Smallest UV determinant that still gives a tangent. Smaller triangles are skipped. */
#define DEMON_TANGENT_EPS       1e-12f
/* Word offsets of the carried words in a ram-layout block (ksma_mesh_ram.h). */
#define DEMON_ATTR_ARGB         2u
#define DEMON_ATTR_OARGB        3u
/* The glass grey level: the flicker, clamped to 0..1, as a byte. */
#define DEMON_BYTE_MAX          255.0f
#define DEMON_BYTE_ROUND        0.5f
/* A grey byte times this is the same byte in red, green and blue. */
#define DEMON_GREY_STEP         0x010101u
#define DEMON_ALPHA_OPAQUE      0xff000000u
/* The depth bias of the bump send is HACC_LAYER_DEPTH_FORMAT_MIX_BIAS (layer_depth.h). Scaling
   the whole view-model matrix by its inverse keeps x / w and y / w and raises 1 / w by the
   bias, so the layer lands a hair nearer than the first send. */
#define DEMON_BIAS_MATRIX_SCALE (1.0f / HACC_LAYER_DEPTH_FORMAT_MIX_BIAS)
/* Floats in a face colour: alpha, red, green, blue. */
#define DEMON_FACE_FLOATS       4u
/* The red eye is a flat quad of four vertices. */
#define DEMON_QUAD_VERTS        4u

/* The visible parts, in the order they are drawn. */
enum demon_part_id {
    DEMON_PART_BODY,
    DEMON_PART_HOOD,
    DEMON_PART_LAMP_FRAME,
    DEMON_PART_COUNT
};

/* The colour textures of the first send, one for each part. */
enum demon_texture_id {
    DEMON_TEX_BODY,
    DEMON_TEX_HOOD,
    DEMON_TEX_LAMP_FRAME,
    DEMON_TEX_COUNT
};

/* The bump textures of the second send: one for the body, one for the hood. */
enum demon_bump_texture_id {
    DEMON_BUMP_TEX_BODY,
    DEMON_BUMP_TEX_HOOD,
    DEMON_BUMP_TEX_COUNT
};

/*
 * The culling mode of each part, the same on its first send and its bump send. The body, the
 * hood are closed meshes wound counter-clockwise seen from outside, so the chip drops the
 * faces that point away (CW). The lamp frame is open, so both sides are kept.
 */
static const int DEMON_PART_CULLING[DEMON_PART_COUNT] = {
    [DEMON_PART_BODY] = PVR_CULLING_CW,
    [DEMON_PART_HOOD] = PVR_CULLING_CW,
    [DEMON_PART_LAMP_FRAME] = PVR_CULLING_NONE
};
/* The lamp glass is an open mesh, so both of its sides are kept. */
#define DEMON_GLASS_CULLING     PVR_CULLING_NONE
/* The red eye is a flat quad seen from the front, and both sides are kept. */
#define DEMON_EYE_CULLING       PVR_CULLING_NONE

/* ---- Types --------------------------------------------------------------------------------- */

#ifdef DEMON_SELF_SHADOW
/*
 * The first send's header in the two-volume intensity format: the six words of a two-volume
 * header, two unused, then the face colour outside a shadow volume (face0) and inside one
 * (face1), each alpha, red, green, blue. Each vertex's intensity multiplies its volume's face
 * colour. KallistiOS has no context helper for it, so the first 32 bytes come from
 * pvr_poly_mod_compile and the face colours follow.
 */
typedef struct demon_first_hdr {
    pvr_poly_mod_hdr_t head;
    float              face0[DEMON_FACE_FLOATS];
    float              face1[DEMON_FACE_FLOATS];
} __attribute__((aligned(32))) demon_first_hdr_t;
#else
typedef pvr_poly_hdr_t demon_first_hdr_t;
#endif

/*
 * One light group of the body or the hood. The second send draws it as one strip set with its
 * own light word. stream holds the group's vertices in the ram layout of ksma_mesh_ram.h: its
 * own head block, then one block for each vertex. Only the offset colour word of each block
 * changes from frame to frame.
 */
typedef struct demon_bump_group {
    uint32_t          first;
    uint32_t          count;
    ksma_meshr_blk_t *stream;
    hacc_bump_frame_t frame;
    shz_vec3_t        centre;
    uint32_t          word;
    bool              sent;
} demon_bump_group_t;

/* One visible part: its lit stream, its place and its light for the frame. */
typedef struct demon_part {
    uint32_t                    *stream;
    uint32_t                     vertex_count;
    enum demon_texture_id        texture;
    bool                         on_lamp;
    float                        pivot[DEMON_VEC3];
    ksma_mesh_t                  bound;
    ksma_mesh_light_t            light;
    shz_mat4x4_t                 view_model;
    bool                         first_sent;
    shz_mat4x4_t                 bias_view_model;
    demon_first_hdr_t            header __attribute__((aligned(32)));
    enum demon_bump_texture_id   bump_texture;
    pvr_poly_hdr_t               bump_header __attribute__((aligned(32)));
    uint32_t                     bump_group_count;
    demon_bump_group_t           bump[DEMON_BUMP_GROUPS_MAX];
} demon_part_t;

/* The lamp glass: its panes in the ram layout, drawn with the lamp frame's matrix. */
typedef struct demon_glass {
    ksma_meshr_blk_t *stream;
    uint32_t          vertex_count;
    float             pivot[DEMON_VEC3];
    ksma_mesh_t       bound;
    shz_mat4x4_t      view_model;
} demon_glass_t;

/* The red eye: whether it is on screen this frame, and its four vertices. */
typedef struct demon_eye {
    bool         visible;
    pvr_vertex_t verts[DEMON_QUAD_VERTS] __attribute__((aligned(32)));
} demon_eye_t;

/*
 * How many part draws were sent, and how many were left out, summed over the run. The bump
 * counts are light groups, and prepare_bump_us is the CPU time of the bump send's preparation.
 */
typedef struct demon_stats {
    uint32_t sent;
    uint32_t clipped;
    uint32_t culled;
    uint32_t bump_groups_sent;
    uint32_t bump_groups_skipped;
    uint64_t prepare_bump_us;
} demon_stats_t;

/* The demon's state. Keep one in static storage; it holds the streams and the headers. */
typedef struct demon {
    demon_part_t   parts[DEMON_PART_COUNT];
    pvr_ptr_t      vram[DEMON_TEX_COUNT];
    pvr_ptr_t      bump_vram[DEMON_BUMP_TEX_COUNT];
    demon_glass_t  glass;
    pvr_poly_hdr_t glass_header __attribute__((aligned(32)));
    pvr_ptr_t      glass_vram;
    demon_eye_t    eye;
    pvr_poly_hdr_t eye_header __attribute__((aligned(32)));
    pvr_ptr_t      eye_vram;
    float          tint[DEMON_VEC3];
    uint32_t       vram_bytes;
    uint32_t       stream_bytes;
    bool           skip_unlit_groups;
    demon_stats_t  stats;
} demon_t;

/* What demon_prepare needs for one frame. */
typedef struct demon_frame {
    shz_vec3_t             body;
    shz_vec3_t             hand;
    const shz_mat4x4_t    *lamp_to_world;
    const shz_mat4x4_t    *world_to_view;
    const ksma_mesh_view_t *view;
    shz_vec3_t             light;
    float                  flicker;
} demon_frame_t;

/* ---- Source data ---------------------------------------------------------------------------- */

static inline shz_vec3_t demon_vec3(const float v[DEMON_VEC3]) {
    return shz_vec3_init(v[0], v[1], v[2]);
}

/* The baked part for one visible part. */
static inline corridor_part_t demon_source_part(enum demon_part_id id) {
    switch (id) {
    case DEMON_PART_BODY:
        return corridor_part_body_view();
    case DEMON_PART_HOOD:
        return corridor_part_hood_view();
    default:
        return corridor_part_lamp_frame_view();
    }
}

/* The colour texture a visible part is drawn with. */
static inline enum demon_texture_id demon_part_texture(enum demon_part_id id) {
    switch (id) {
    case DEMON_PART_BODY:
        return DEMON_TEX_BODY;
    case DEMON_PART_HOOD:
        return DEMON_TEX_HOOD;
    default:
        return DEMON_TEX_LAMP_FRAME;
    }
}

/* True for the parts that get the bump send: the body and the hood. */
static inline bool demon_part_has_bump(enum demon_part_id id) {
    return id == DEMON_PART_BODY || id == DEMON_PART_HOOD;
}

/* The bump texture of a part that has one. */
static inline enum demon_bump_texture_id demon_part_bump_texture(enum demon_part_id id) {
    if (id == DEMON_PART_BODY) {
        return DEMON_BUMP_TEX_BODY;
    }
    return DEMON_BUMP_TEX_HOOD;
}

/* The baked colour texture for one slot. */
static inline corridor_texture_t demon_source_texture(enum demon_texture_id id) {
    switch (id) {
    case DEMON_TEX_BODY:
        return corridor_texture_body();
    case DEMON_TEX_HOOD:
        return corridor_texture_hood();
    default:
        return corridor_texture_lamp_frame();
    }
}

/* The baked bump texture for one slot. */
static inline corridor_texture_t demon_bump_source(enum demon_bump_texture_id id) {
    if (id == DEMON_BUMP_TEX_BODY) {
        return corridor_texture_body_normal();
    }
    return corridor_texture_hood_normal();
}

/* Read the position of vertex i of a baked part, as three floats. */
static inline void demon_read_pos(const corridor_part_t *src, uint32_t i,
                                  float out[DEMON_VEC3]) {
    const uint32_t *rec = &src->words[i * DEMON_RECORD_WORDS];

    out[0] = ksma_bits_float(rec[DEMON_RECORD_X_WORD]);
    out[1] = ksma_bits_float(rec[DEMON_RECORD_X_WORD + 1u]);
    out[2] = ksma_bits_float(rec[DEMON_RECORD_X_WORD + 2u]);
}

/* Read the texture coordinates of vertex i of a baked part. */
static inline void demon_read_uv(const corridor_part_t *src, uint32_t i, float *u, float *v) {
    const uint32_t *rec = &src->words[i * DEMON_RECORD_WORDS];

    *u = ksma_bits_float(rec[DEMON_RECORD_U_WORD]);
    *v = ksma_bits_float(rec[DEMON_RECORD_V_WORD]);
}

/* ---- Load time ------------------------------------------------------------------------------ */

/* Copy one texture into video memory. Returns false when it does not fit or is misaligned. */
static inline bool demon_upload(pvr_ptr_t *dst, const corridor_texture_t *tex,
                                uint32_t *vram_bytes) {
    if (((uintptr_t)tex->data & DEMON_ALIGN_MASK) != 0u || tex->bytes == 0u
        || (tex->bytes & DEMON_ALIGN_MASK) != 0u) {
        return false;
    }
    *dst = pvr_mem_malloc(tex->bytes);
    if (*dst == NULL) {
        return false;
    }
    pvr_txr_load(tex->data, *dst, tex->bytes);
    *vram_bytes += tex->bytes;
    return true;
}

/*
 * The opaque header of one texture. The lit kernel's vertices are intensities, so the colour
 * format is PVR_CLRFMT_INTENSITY and the face colour (set in demon_set_face) is the light's.
 * With DEMON_SELF_SHADOW it is the two-volume header, the same texture in both volumes.
 * First-layer depth: compare "greater" and write, as the corridor's surfaces do.
 */
static inline void demon_compile_header(demon_first_hdr_t *hdr, const corridor_texture_t *tex,
                                        pvr_ptr_t vram, int culling) {
    pvr_poly_cxt_t cxt;
    hacc_layer_depth_t depth = HACC_LAYER_DEPTH_SURFACE_INIT;

#ifdef DEMON_SELF_SHADOW
    /* Both volumes draw the same texture; only the intensity changes inside a volume. */
    pvr_poly_cxt_txr_mod(&cxt, PVR_LIST_OP_POLY,
                         (int)tex->fmt, (int)tex->width, (int)tex->height, vram,
                         PVR_FILTER_BILINEAR,
                         (int)tex->fmt, (int)tex->width, (int)tex->height, vram,
                         PVR_FILTER_BILINEAR);
    cxt.txr2.env = PVR_TXRENV_MODULATE;
    cxt.txr2.mipmap = false;
    cxt.txr2.uv_clamp = PVR_UVCLAMP_NONE;
    cxt.gen.specular = PVR_SPECULAR_DISABLE;
#else
    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, tex->fmt, (int)tex->width, (int)tex->height,
                     vram, PVR_FILTER_BILINEAR);
#endif
    cxt.fmt.color = PVR_CLRFMT_INTENSITY;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.mipmap = false;
    cxt.txr.uv_clamp = PVR_UVCLAMP_NONE;
    cxt.gen.culling = culling;
    hacc_layer_depth_apply(&cxt, &depth, true);
#ifdef DEMON_SELF_SHADOW
    pvr_poly_mod_compile(&hdr->head, &cxt);
#else
    pvr_poly_compile(hdr, &cxt);
#endif
}

/*
 * The bump header of one bump texture, for the translucent list. Decal mode, with the
 * multiply counted twice (source and destination both the destination colour), so the result
 * is 2 x source x destination. Depth: "greater or equal" with no depth write, so it lands only
 * on the surface the first send drew. Returns false when the header cannot be made.
 */
static inline bool demon_compile_bump_header(pvr_poly_hdr_t *hdr,
                                             const corridor_texture_t *tex,
                                             pvr_ptr_t vram, int culling) {
    const hacc_bump_hdr_opts_t opts = {
        true,
        PVR_FILTER_NONE,
        PVR_UVCLAMP_NONE,
        culling,
        HACC_LAYER_DEPTH_SURFACE_INIT,
        HACC_BUMP_BLEND_MUL2_R0
    };

    return hacc_bump_compile_hdr_opts(hdr, PVR_LIST_TR_POLY, (int)tex->width,
                                      (int)tex->height, vram, &opts);
}

/*
 * The header of a layer that adds light on top of the picture: the lamp glass and the red eye.
 * Translucent list, additive (one times source plus one times destination), "greater or equal"
 * depth with no depth write.
 */
static inline void demon_compile_layer_header(pvr_poly_hdr_t *hdr,
                                              const corridor_texture_t *tex,
                                              pvr_ptr_t vram, int culling) {
    pvr_poly_cxt_t cxt;
    hacc_layer_depth_t depth = HACC_LAYER_DEPTH_SURFACE_INIT;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, (int)tex->fmt, (int)tex->width, (int)tex->height,
                     vram, PVR_FILTER_BILINEAR);
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.gen.culling = culling;
    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ONE;
    hacc_layer_depth_apply(&cxt, &depth, false);
    pvr_poly_compile(hdr, &cxt);
}

/* The lantern's colour, scaled so its largest channel is 1. The face colour is this times
   the flicker. */
static inline void demon_set_tint(float tint[DEMON_VEC3]) {
    const corridor_light_t light = corridor_lantern_light();
    float top = light.colour[0];
    float scale;
    uint32_t k;

    if (light.colour[1] > top) {
        top = light.colour[1];
    }
    if (light.colour[2] > top) {
        top = light.colour[2];
    }
    scale = shz_invf(top);
    for (k = 0u; k < DEMON_VEC3; k++) {
        tint[k] = light.colour[k] * scale;
    }
}

/* The face colour the intensity scales: the tint with the flicker, opaque. */
static inline void demon_set_face(demon_first_hdr_t *hdr, const float tint[DEMON_VEC3],
                                  float flicker) {
#ifdef DEMON_SELF_SHADOW
    uint32_t k;

    hdr->face0[0] = 1.0f;
    hdr->face0[1] = tint[0] * flicker;
    hdr->face0[2] = tint[1] * flicker;
    hdr->face0[3] = tint[2] * flicker;
    for (k = 0u; k < DEMON_FACE_FLOATS; k++) {
        hdr->face1[k] = DEMON_SHADOW_FACE;
    }
#else
    hdr->a = 1.0f;
    hdr->r = tint[0] * flicker;
    hdr->g = tint[1] * flicker;
    hdr->b = tint[2] * flicker;
#endif
}

/*
 * The bounding sphere of a part, in the part's own frame: the middle of its box, and the
 * distance from there to the farthest vertex.
 */
static inline void demon_set_bound(ksma_mesh_t *bound, const corridor_part_t *src) {
    float lo[DEMON_VEC3];
    float hi[DEMON_VEC3];
    float centre[DEMON_VEC3];
    float far_sqr = 0.0f;
    uint32_t i;
    uint32_t k;

    demon_read_pos(src, 0u, lo);
    for (k = 0u; k < DEMON_VEC3; k++) {
        hi[k] = lo[k];
    }
    for (i = 1u; i < src->vertex_count; i++) {
        float p[DEMON_VEC3];

        demon_read_pos(src, i, p);
        for (k = 0u; k < DEMON_VEC3; k++) {
            if (p[k] < lo[k]) {
                lo[k] = p[k];
            }
            if (p[k] > hi[k]) {
                hi[k] = p[k];
            }
        }
    }
    for (k = 0u; k < DEMON_VEC3; k++) {
        centre[k] = 0.5f * (lo[k] + hi[k]);
    }
    for (i = 0u; i < src->vertex_count; i++) {
        float p[DEMON_VEC3];
        shz_vec3_t d;
        float r_sqr;

        demon_read_pos(src, i, p);
        d = shz_vec3_sub(demon_vec3(p), demon_vec3(centre));
        r_sqr = shz_vec3_dot(d, d);
        if (r_sqr > far_sqr) {
            far_sqr = r_sqr;
        }
    }
    for (k = 0u; k < DEMON_VEC3; k++) {
        bound->centre[k] = centre[k];
    }
    bound->radius = shz_sqrtf(far_sqr);
}

/* Write vertex i of a baked part into the lit stream: position, last flag, normal and UV. */
static inline void demon_fill_stream(uint32_t *s, const corridor_part_t *src) {
    uint32_t i;

    for (i = 0u; i < src->vertex_count; i++) {
        const uint32_t *rec = &src->words[i * DEMON_RECORD_WORDS];
        const float *nrm = &src->normals[i * DEMON_VEC3];
        const int last = rec[DEMON_RECORD_FLAG_WORD] == DEMON_LAST_FLAG;
        float pos[DEMON_VEC3];
        float u;
        float v;

        demon_read_pos(src, i, pos);
        u = ksma_bits_float(rec[DEMON_RECORD_U_WORD]);
        v = ksma_bits_float(rec[DEMON_RECORD_V_WORD]);
        ksma_meshr_lit_put(s, i, pos, last, nrm, u, v);
    }
    ksma_meshr_lit_put_pad(s, src->vertex_count);
}

/* Round a byte count up to the alignment of a stream. */
static inline uint32_t demon_round_up(uint32_t bytes) {
    return (bytes + DEMON_ALIGN_MASK) & ~DEMON_ALIGN_MASK;
}

/* Make one part's vertex stream in RAM. Returns false when RAM is short. */
static inline bool demon_build_stream(demon_t *d, demon_part_t *part,
                                      const corridor_part_t *src) {
    const uint32_t words = ksma_meshr_lit_words(src->vertex_count);
    const uint32_t bytes = demon_round_up(words * (uint32_t)sizeof(uint32_t));

    part->stream = memalign(DEMON_ALIGN, bytes);
    if (part->stream == NULL) {
        return false;
    }
    demon_fill_stream(part->stream, src);
    part->vertex_count = src->vertex_count;
    d->stream_bytes += bytes;
    return true;
}

/*
 * Write count vertices of a baked part into a ram-layout stream (ksma_mesh_ram.h), starting
 * at vertex first. Each vertex gets argb as its colour and zero as its offset colour. The
 * stream is one block longer than the vertex count: the head block holds the first two
 * positions, and the pad makes the positions read past the end harmless.
 */
static inline void demon_fill_ram_range(ksma_meshr_blk_t *s, const corridor_part_t *src,
                                        uint32_t first, uint32_t count, uint32_t argb) {
    uint32_t i;

    for (i = 0u; i < count; i++) {
        const uint32_t v = first + i;
        const uint32_t *rec = &src->words[v * DEMON_RECORD_WORDS];
        const int last = rec[DEMON_RECORD_FLAG_WORD] == DEMON_LAST_FLAG;
        float pos[DEMON_VEC3];

        demon_read_pos(src, v, pos);
        ksma_meshr_put(s, i, pos[0], pos[1], pos[2], last, rec[DEMON_RECORD_U_WORD],
                       rec[DEMON_RECORD_V_WORD], argb, 0u);
    }
    ksma_meshr_put_pad(s, count);
}

/*
 * Add one triangle's tangent and bitangent to the sums. The tangent follows the texture's
 * u direction across the triangle and the bitangent its v direction, both worked out from the
 * position and UV differences. Each one is made unit length first, so every triangle counts
 * the same, whatever its size.
 */
static inline void demon_add_tangents(const corridor_part_t *src, const uint32_t idx[3],
                                      shz_vec3_t *tangent_sum, shz_vec3_t *bitangent_sum) {
    shz_vec3_t p[3];
    float u[3];
    float v[3];
    shz_vec3_t e1;
    shz_vec3_t e2;
    float du1;
    float dv1;
    float du2;
    float dv2;
    float det;
    float inv;
    uint32_t k;

    for (k = 0u; k < 3u; k++) {
        float pos[DEMON_VEC3];

        demon_read_pos(src, idx[k], pos);
        p[k] = demon_vec3(pos);
        demon_read_uv(src, idx[k], &u[k], &v[k]);
    }
    e1 = shz_vec3_sub(p[1], p[0]);
    e2 = shz_vec3_sub(p[2], p[0]);
    du1 = u[1] - u[0];
    dv1 = v[1] - v[0];
    du2 = u[2] - u[0];
    dv2 = v[2] - v[0];
    det = du1 * dv2 - du2 * dv1;
    if (shz_fabsf(det) < DEMON_TANGENT_EPS) {
        return;
    }
    inv = shz_invf(det);
    *tangent_sum = shz_vec3_add(*tangent_sum, shz_vec3_normalize_safe(
        shz_vec3_scale(shz_vec3_sub(shz_vec3_scale(e1, dv2), shz_vec3_scale(e2, dv1)), inv)));
    *bitangent_sum = shz_vec3_add(*bitangent_sum, shz_vec3_normalize_safe(
        shz_vec3_scale(shz_vec3_sub(shz_vec3_scale(e2, du1), shz_vec3_scale(e1, du2)), inv)));
}

/*
 * The tangent frame and the centre of one light group, worked out once at load. The frame is
 * the average over the group's triangles: the tangent and bitangent, then the averaged normal,
 * with the tangent made square to the normal (hacc_bump_frame_make). Triangles are read from
 * the strips: a group starts and ends on a strip, so each strip's own vertices make its
 * triangles. This is one frame for the whole group, an approximation: a large group bends
 * across its surface, so the light direction differs from place to place inside it.
 */
static inline void demon_group_frame(const corridor_part_t *src, uint32_t first, uint32_t count,
                                     demon_bump_group_t *g) {
    shz_vec3_t centre_sum = shz_vec3_init(0.0f, 0.0f, 0.0f);
    shz_vec3_t normal_sum = shz_vec3_init(0.0f, 0.0f, 0.0f);
    shz_vec3_t tangent_sum = shz_vec3_init(0.0f, 0.0f, 0.0f);
    shz_vec3_t bitangent_sum = shz_vec3_init(0.0f, 0.0f, 0.0f);
    uint32_t run = 0u;
    uint32_t i;

    for (i = 0u; i < count; i++) {
        const uint32_t v = first + i;
        const uint32_t tri[3] = { v - 2u, v - 1u, v };
        float pos[DEMON_VEC3];

        demon_read_pos(src, v, pos);
        centre_sum = shz_vec3_add(centre_sum, demon_vec3(pos));
        normal_sum = shz_vec3_add(normal_sum, demon_vec3(&src->normals[v * DEMON_VEC3]));
        run++;
        if (run >= 3u) {
            demon_add_tangents(src, tri, &tangent_sum, &bitangent_sum);
        }
        if (src->words[v * DEMON_RECORD_WORDS] == DEMON_LAST_FLAG) {
            run = 0u;
        }
    }
    g->centre = shz_vec3_scale(centre_sum, shz_invf((float)count));
    g->frame = hacc_bump_frame_make(tangent_sum, bitangent_sum, normal_sum);
    g->word = 0u;
    g->sent = true;
}

/*
 * Make the light groups of a part from its group table. Each group gets its own stream and its
 * own frame. Returns false when the table has too many groups or RAM is short.
 */
static inline bool demon_build_bump_groups(demon_t *d, demon_part_t *part,
                                           const corridor_part_t *src) {
    uint32_t g;

    if (src->group_count > DEMON_BUMP_GROUPS_MAX) {
        return false;
    }
    part->bump_group_count = src->group_count;
    for (g = 0u; g < src->group_count; g++) {
        const uint32_t *entry = &src->groups[g * DEMON_GROUP_WORDS];
        const uint32_t first = entry[DEMON_GROUP_FIRST_WORD];
        const uint32_t count = entry[DEMON_GROUP_COUNT_WORD];
        const uint32_t bytes = ksma_meshr_blocks(count) * (uint32_t)sizeof(ksma_meshr_blk_t);
        demon_bump_group_t *bg = &part->bump[g];

        bg->first = first;
        bg->count = count;
        demon_group_frame(src, first, count, bg);
#ifdef DEMON_FLAT_BUMP_SEND
        (void)d;
        (void)bytes;
        bg->stream = NULL;
#else
        bg->stream = memalign(DEMON_ALIGN, bytes);
        if (bg->stream == NULL) {
            return false;
        }
        demon_fill_ram_range(bg->stream, src, first, count, DEMON_BUMP_ARGB);
        d->stream_bytes += bytes;
#endif
    }
    return true;
}

/* Upload the body and hood bump textures. Their headers are compiled with their parts. */
static inline bool demon_init_bump(demon_t *d) {
    uint32_t j;

    for (j = 0u; j < DEMON_BUMP_TEX_COUNT; j++) {
        const corridor_texture_t tex = demon_bump_source((enum demon_bump_texture_id)j);

        if (!demon_upload(&d->bump_vram[j], &tex, &d->vram_bytes)) {
            return false;
        }
    }
    return true;
}

/* Upload the lamp glass and red eye textures, and compile their headers. */
static inline bool demon_init_glass_eye(demon_t *d) {
    const corridor_texture_t glass_tex = corridor_texture_glass_tinted();
    const corridor_texture_t eye_tex = corridor_texture_eye_glow();

    if (!demon_upload(&d->glass_vram, &glass_tex, &d->vram_bytes)) {
        return false;
    }
    demon_compile_layer_header(&d->glass_header, &glass_tex, d->glass_vram, DEMON_GLASS_CULLING);
    if (!demon_upload(&d->eye_vram, &eye_tex, &d->vram_bytes)) {
        return false;
    }
    demon_compile_layer_header(&d->eye_header, &eye_tex, d->eye_vram, DEMON_EYE_CULLING);
    return true;
}

/* Make the lamp glass stream, with its bound and pivot. Returns false when RAM is short. */
static inline bool demon_build_glass(demon_t *d) {
    const corridor_part_t src = corridor_part_lamp_glass_view();
    const uint32_t bytes = ksma_meshr_blocks(src.vertex_count)
                           * (uint32_t)sizeof(ksma_meshr_blk_t);
    uint32_t k;

    d->glass.stream = memalign(DEMON_ALIGN, bytes);
    if (d->glass.stream == NULL) {
        return false;
    }
    demon_fill_ram_range(d->glass.stream, &src, 0u, src.vertex_count, HACC_COL_WHITE);
    d->glass.vertex_count = src.vertex_count;
    for (k = 0u; k < DEMON_VEC3; k++) {
        d->glass.pivot[k] = src.pivot[k];
    }
    demon_set_bound(&d->glass.bound, &src);
    d->stream_bytes += bytes;
    return true;
}

/*
 * Upload the textures, compile the headers and build every part's stream. Returns false when
 * one step fails. On failure, call demon_shutdown.
 */
static inline bool demon_init(demon_t *d) {
    uint32_t i;

    demon_set_tint(d->tint);
    for (i = 0u; i < DEMON_TEX_COUNT; i++) {
        const corridor_texture_t tex = demon_source_texture((enum demon_texture_id)i);

        if (!demon_upload(&d->vram[i], &tex, &d->vram_bytes)) {
            return false;
        }
    }
    if (!demon_init_bump(d) || !demon_init_glass_eye(d)) {
        return false;
    }
    for (i = 0u; i < DEMON_PART_COUNT; i++) {
        const corridor_part_t src = demon_source_part((enum demon_part_id)i);
        const corridor_texture_t tex = demon_source_texture(demon_part_texture(
            (enum demon_part_id)i));
        demon_part_t *part = &d->parts[i];
        uint32_t k;

        part->texture = demon_part_texture((enum demon_part_id)i);
        part->on_lamp = (i == DEMON_PART_LAMP_FRAME);
        for (k = 0u; k < DEMON_VEC3; k++) {
            part->pivot[k] = src.pivot[k];
        }
        demon_set_bound(&part->bound, &src);
        if (!demon_build_stream(d, part, &src)) {
            return false;
        }
        demon_compile_header(&part->header, &tex, d->vram[part->texture],
                             DEMON_PART_CULLING[i]);
        demon_set_face(&part->header, d->tint, 1.0f);
        if (demon_part_has_bump((enum demon_part_id)i)) {
            const enum demon_bump_texture_id bump = demon_part_bump_texture(
                (enum demon_part_id)i);
            const corridor_texture_t bump_tex = demon_bump_source(bump);

            part->bump_texture = bump;
            if (!demon_compile_bump_header(&part->bump_header, &bump_tex, d->bump_vram[bump],
                                           DEMON_PART_CULLING[i])) {
                return false;
            }
            if (!demon_build_bump_groups(d, part, &src)) {
                return false;
            }
        }
    }
    return demon_build_glass(d);
}

/* ---- Each frame ----------------------------------------------------------------------------- */

/* Falloff with distance, from the squared distance to the light. */
static inline float demon_falloff(float dist2) {
    const float f = shz_invf(1.0f + dist2 * (1.0f / DEMON_FALLOFF_RADIUS2));

    if (f < DEMON_FALLOFF_FLOOR) {
        return DEMON_FALLOFF_FLOOR;
    }
    return f;
}

/*
 * The model matrix of a part, from its own frame to the corridor's world. The body and hood
 * sit at the body's pivot plus their own pivot, so their matrix is a move only. The lantern
 * frame and the glass turn with the cage: the cage's matrix runs from the hand, so the pivot is
 * moved by its offset from the hand.
 */
static inline void demon_place_model(bool on_lamp, const float pivot[DEMON_VEC3],
                                     const demon_frame_t *frame, shz_mat4x4_t *model) {
    shz_vec3_t place;
    shz_mat4x4_t offset;

    if (on_lamp) {
        place = shz_vec3_sub(demon_vec3(pivot), frame->hand);
        shz_mat4x4_init_translation(&offset, place.x, place.y, place.z);
        shz_mat4x4_mult(model, frame->lamp_to_world, &offset);
        return;
    }
    place = shz_vec3_add(frame->body, demon_vec3(pivot));
    shz_mat4x4_init_translation(model, place.x, place.y, place.z);
}

/* Every element of in times k, into out: the matrix scaled by a constant. */
static inline void demon_scale_matrix(shz_mat4x4_t *out, const shz_mat4x4_t *in, float k) {
    uint32_t c;

    for (c = 0u; c < DEMON_MAT_COLS; c++) {
        out->col[c] = shz_vec4_scale(in->col[c], k);
    }
}

/* The CPU work of one part for this frame: its view x model matrix and its light. */
static inline void demon_prepare_part(demon_part_t *part, const demon_frame_t *frame) {
    shz_mat4x4_t model;
    const shz_vec3_t centre = demon_vec3(part->bound.centre);
    shz_vec3_t to_light;
    shz_vec3_t dir_world;
    shz_vec3_t dir_part;
    float dir[DEMON_VEC3];

    demon_place_model(part->on_lamp, part->pivot, frame, &model);
    shz_mat4x4_mult(&part->view_model, frame->world_to_view, &model);
    to_light = shz_vec3_sub(frame->light, shz_mat4x4_transform_point3(&model, centre));
    dir_world = shz_vec3_normalize_safe(to_light);
    dir_part = shz_mat4x4_transform_vec3_transpose(&model, dir_world);
    dir[0] = dir_part.x;
    dir[1] = dir_part.y;
    dir[2] = dir_part.z;
    ksma_mesh_light_make(&part->light, dir,
                         DEMON_LIGHT_KD * demon_falloff(shz_vec3_dot(to_light, to_light)),
                         DEMON_AMBIENT);
}

/*
 * Set one carried word of every vertex of a ram-layout stream: DEMON_ATTR_ARGB or
 * DEMON_ATTR_OARGB. Each vertex is one block, so this writes count words.
 */
static inline void demon_set_stream_word(ksma_meshr_blk_t *s, uint32_t count, uint32_t attr,
                                         uint32_t value) {
    uint32_t *const w = &s[0].w[0];
    uint32_t i;

    for (i = 0u; i < count; i++) {
        w[ksma_meshr_attr_at(i) + attr] = value;
    }
}

/*
 * The CPU work of a part's bump send for this frame: one light word for each group, written
 * into the offset colour of that group's vertices. One word per group is an approximation:
 * the direction from the lantern changes across a group, and the word is one value for all of
 * it. The word is worked out from the centre of the group, in the part's own frame (the body
 * and hood move only, so the lantern's position minus the part's place is its position in
 * that frame). The bias on the view matrix is set here too. A group's vertices are rewritten
 * only when its word changed. When skip_unlit is set, a group facing away from the lantern is
 * marked not to be sent, and its vertices are left as they are.
 */
static inline void demon_prepare_bump(demon_part_t *part, const demon_frame_t *frame,
                                      bool skip_unlit) {
    const shz_vec3_t place = shz_vec3_add(frame->body, demon_vec3(part->pivot));
    const shz_vec3_t light = shz_vec3_sub(frame->light, place);
    uint32_t g;

    demon_scale_matrix(&part->bias_view_model, &part->view_model, DEMON_BIAS_MATRIX_SCALE);
    for (g = 0u; g < part->bump_group_count; g++) {
        demon_bump_group_t *bg = &part->bump[g];
        const shz_vec3_t to_light = shz_vec3_sub(light, bg->centre);
        const shz_vec3_t dir = shz_vec3_normalize_safe(to_light);
        const float brightness = DEMON_LIGHT_KD * demon_falloff(shz_vec3_dot(to_light, to_light));
        const bool facing = shz_vec3_dot(bg->frame.n, dir) >= DEMON_BUMP_FACING_MIN;
        uint32_t word;

        bg->sent = facing || !skip_unlit;
        if (!bg->sent) {
            continue;
        }
        word = hacc_bump_diffuse_word(&bg->frame, dir, DEMON_BUMP_WRAP, brightness);
#ifndef DEMON_FLAT_BUMP_SEND
        if (word != bg->word) {
            demon_set_stream_word(bg->stream, bg->count, DEMON_ATTR_OARGB, word);
        }
#endif
        bg->word = word;
    }
}

/* An opaque ARGB grey from a level, clamped to 0..1: the glass's colour at this flicker. */
static inline uint32_t demon_grey_argb(float level) {
    const float clamped = shz_clampf(level, 0.0f, 1.0f);
    const uint32_t grey = (uint32_t)(clamped * DEMON_BYTE_MAX + DEMON_BYTE_ROUND);

    return DEMON_ALPHA_OPAQUE | (grey * DEMON_GREY_STEP);
}

/* The CPU work of the lamp glass for this frame: its matrix and its colour. */
static inline void demon_prepare_glass(demon_t *d, const demon_frame_t *frame) {
    shz_mat4x4_t model;

    demon_place_model(true, d->glass.pivot, frame, &model);
    shz_mat4x4_mult(&d->glass.view_model, frame->world_to_view, &model);
    demon_set_stream_word(d->glass.stream, d->glass.vertex_count, DEMON_ATTR_ARGB,
                          demon_grey_argb(frame->flicker));
}

/* Set one vertex of the eye's quad. The colour is white, and the offset colour is zero. */
static inline void demon_put_quad_vertex(pvr_vertex_t *v, uint32_t flags, float x, float y,
                                         float z, float u, float tv) {
    v->flags = flags;
    v->x = x;
    v->y = y;
    v->z = z;
    v->u = u;
    v->v = tv;
    v->argb = HACC_COL_WHITE;
    v->oargb = 0u;
}

/*
 * The CPU work of the red eye for this frame. The eye is a flat quad that faces the camera, so
 * its four corners all lie at the eye's depth: the screen rectangle is worked out the same way
 * as the lamp glow's (hacc/effects/volume/lamp_glow.h). The eye centre is in the body's frame,
 * so its world position is the body's position plus the centre.
 */
static inline void demon_prepare_eye(demon_t *d, const demon_frame_t *frame) {
    const shz_vec3_t world = shz_vec3_add(frame->body, demon_vec3(corridor_eye_centre));
    const shz_vec3_t eye = shz_mat4x4_transform_point3(frame->world_to_view, world);
    const ksma_mesh_view_t *view = frame->view;
    float inv_z;
    float centre_x;
    float centre_y;
    float half_x;
    float half_y;
    float depth;

    d->eye.visible = (eye.z >= view->clip.near_z);
    if (!d->eye.visible) {
        return;
    }
    inv_z = shz_invf(eye.z);
    centre_x = view->cx + view->sx * eye.x * inv_z;
    centre_y = view->cy - view->sy * eye.y * inv_z;
    half_x = view->sx * CORRIDOR_EYE_RADIUS * inv_z;
    half_y = view->sy * CORRIDOR_EYE_RADIUS * inv_z;
    depth = view->zs * inv_z;
    demon_put_quad_vertex(&d->eye.verts[0], PVR_CMD_VERTEX,
                          centre_x - half_x, centre_y - half_y, depth, 0.0f, 0.0f);
    demon_put_quad_vertex(&d->eye.verts[1], PVR_CMD_VERTEX,
                          centre_x + half_x, centre_y - half_y, depth, 1.0f, 0.0f);
    demon_put_quad_vertex(&d->eye.verts[2], PVR_CMD_VERTEX,
                          centre_x - half_x, centre_y + half_y, depth, 0.0f, 1.0f);
    demon_put_quad_vertex(&d->eye.verts[3], PVR_CMD_VERTEX_EOL,
                          centre_x + half_x, centre_y + half_y, depth, 1.0f, 1.0f);
}

/* Set every header's face colour for the frame's flicker, and prepare every part. CPU only. */
static inline void demon_prepare(demon_t *d, const demon_frame_t *frame) {
    uint32_t i;

    for (i = 0u; i < DEMON_PART_COUNT; i++) {
        demon_set_face(&d->parts[i].header, d->tint, frame->flicker);
        demon_prepare_part(&d->parts[i], frame);
        if (d->parts[i].bump_group_count > 0u) {
            const uint64_t t0 = timer_us_gettime64();

            demon_prepare_bump(&d->parts[i], frame, d->skip_unlit_groups);
            d->stats.prepare_bump_us += timer_us_gettime64() - t0;
        }
    }
    demon_prepare_glass(d, frame);
    demon_prepare_eye(d, frame);
}

/* Send one part: the header of its texture, then its lit vertices. Inside the opaque list. */
static inline void demon_draw_part(demon_t *d, demon_part_t *part,
                                   const ksma_mesh_view_t *view) {
    uint32_t sq;
    int fate;

    part->first_sent = false;
    shz_xmtrx_load_4x4(&part->view_model);
    fate = ksma_mesh_classify(&part->bound, view, DEMON_MATRIX_SCALE);
    if (fate == KSMA_MESH_CULLED) {
        d->stats.culled++;
        return;
    }
    if (fate != KSMA_MESH_FAST) {
        d->stats.clipped++;
        return;
    }
    ksma_meshr_xmtrx_apply(view);
    sh4der_sqsend_bytes_run(&part->header, sizeof(part->header));
    sq = sh4der_sqsend_begin();
#ifdef DEMON_SELF_SHADOW
    /* Inside a shadow volume every vertex gets the corridor's shadow level. */
    ksma_meshr_lit_send_tpcm_ta(part->stream, 0u, part->vertex_count, &part->light,
                                ksma_float_bits(DEMON_SHADOW_LEVEL), &sq);
#else
    ksma_meshr_lit_send_ta(part->stream, part->vertex_count, &part->light, &sq);
#endif
    sh4der_sqsend_end(sq);
    part->first_sent = true;
    d->stats.sent++;
}

/* Send every part of the demon. Call inside pvr_list_begin(PVR_LIST_OP_POLY). */
static inline void demon_draw_opaque(demon_t *d, const ksma_mesh_view_t *view) {
    uint32_t i;

    for (i = 0u; i < DEMON_PART_COUNT; i++) {
        demon_draw_part(d, &d->parts[i], view);
    }
}

/* Whether any light group of the part is to be sent this frame. */
static inline bool demon_any_group_sent(const demon_part_t *part) {
    uint32_t g;

    for (g = 0u; g < part->bump_group_count; g++) {
        if (part->bump[g].sent) {
            return true;
        }
    }
    return false;
}

/*
 * The bump send of one part: its bump header, then one draw for each light group that is sent.
 * The matrix is the bias-scaled one, so the layer's depth is a hair nearer than the first
 * send's. A part whose first send was left out, or with no group to send, sends nothing.
 */
static inline void demon_draw_bump_part(const demon_part_t *part, const ksma_mesh_view_t *view,
                                        demon_stats_t *stats) {
    uint32_t sq;
    uint32_t g;

    if (!part->first_sent || !demon_any_group_sent(part)) {
        return;
    }
    shz_xmtrx_load_4x4(&part->bias_view_model);
    ksma_meshr_xmtrx_apply(view);
    sh4der_sqsend_bytes_run(&part->bump_header, sizeof(pvr_poly_hdr_t));
    sq = sh4der_sqsend_begin();
    for (g = 0u; g < part->bump_group_count; g++) {
        if (!part->bump[g].sent) {
            stats->bump_groups_skipped++;
            continue;
        }
#ifdef DEMON_FLAT_BUMP_SEND
        ksma_meshr_lit_send_flat_ta(part->stream, part->bump[g].first, part->bump[g].count,
                                    DEMON_BUMP_ARGB, part->bump[g].word, &sq);
#else
        ksma_meshr_send_ta(part->bump[g].stream, part->bump[g].count, &sq);
#endif
        stats->bump_groups_sent++;
    }
    sh4der_sqsend_end(sq);
}

/* The lamp glass: sent when its bound is wholly in view and past the near plane. */
static inline void demon_draw_glass(demon_t *d, const ksma_mesh_view_t *view) {
    uint32_t sq;

    shz_xmtrx_load_4x4(&d->glass.view_model);
    if (ksma_mesh_classify(&d->glass.bound, view, DEMON_MATRIX_SCALE) != KSMA_MESH_FAST) {
        return;
    }
    ksma_meshr_xmtrx_apply(view);
    sh4der_sqsend_bytes_run(&d->glass_header, sizeof(pvr_poly_hdr_t));
    sq = sh4der_sqsend_begin();
    ksma_meshr_send_ta(d->glass.stream, d->glass.vertex_count, &sq);
    sh4der_sqsend_end(sq);
}

/* The red eye: its header, then its four vertices. */
static inline void demon_draw_eye(demon_t *d) {
    if (!d->eye.visible) {
        return;
    }
    sh4der_sqsend_bytes_run(&d->eye_header, sizeof(pvr_poly_hdr_t));
    sh4der_sqsend_bytes_run(d->eye.verts, sizeof(d->eye.verts));
}

/*
 * Send the translucent layers of the demon, in this order: the bump send of the body and the
 * hood, the lamp glass, then the red eye. Call inside pvr_list_begin(PVR_LIST_TR_POLY), after
 * the corridor's translucent layer, with the list kept in submission order.
 */
static inline void demon_draw_translucent(demon_t *d, const ksma_mesh_view_t *view) {
    uint32_t i;

    for (i = 0u; i < DEMON_PART_COUNT; i++) {
        if (d->parts[i].bump_group_count > 0u) {
            demon_draw_bump_part(&d->parts[i], view, &d->stats);
        }
    }
    demon_draw_glass(d, view);
    demon_draw_eye(d);
}

/* Free the streams and the video memory. Safe after a failed demon_init. */
static inline void demon_shutdown(demon_t *d) {
    uint32_t i;
    uint32_t g;

    for (i = 0u; i < DEMON_PART_COUNT; i++) {
        demon_part_t *part = &d->parts[i];

        free(part->stream);
        part->stream = NULL;
        for (g = 0u; g < part->bump_group_count; g++) {
            free(part->bump[g].stream);
            part->bump[g].stream = NULL;
        }
        part->bump_group_count = 0u;
    }
    free(d->glass.stream);
    d->glass.stream = NULL;
    for (i = 0u; i < DEMON_TEX_COUNT; i++) {
        if (d->vram[i] != NULL) {
            pvr_mem_free(d->vram[i]);
        }
        d->vram[i] = NULL;
    }
    for (i = 0u; i < DEMON_BUMP_TEX_COUNT; i++) {
        if (d->bump_vram[i] != NULL) {
            pvr_mem_free(d->bump_vram[i]);
        }
        d->bump_vram[i] = NULL;
    }
    if (d->glass_vram != NULL) {
        pvr_mem_free(d->glass_vram);
    }
    d->glass_vram = NULL;
    if (d->eye_vram != NULL) {
        pvr_mem_free(d->eye_vram);
    }
    d->eye_vram = NULL;
    d->vram_bytes = 0u;
    d->stream_bytes = 0u;
}

#endif /* CORRIDOR_STAGE >= 2 */

#endif /* HACC_EXAMPLE_CORRIDOR_DEMON_H */
