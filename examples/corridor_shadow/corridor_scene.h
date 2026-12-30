/*
 * Corridor scene for the stencil shadow demo: the stone corridor with its ribs, pillars,
 * metal bands and door frame, drawn in two passes that share one screen-space vertex array.
 *
 * File: examples/corridor_shadow/corridor_scene.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * What it draws
 *   Pass 1, the opaque list: every surface as a two-parameter polygon. Where no shadow volume
 *   covers a pixel, the first parameter set shows the bump texture lit by a light word (the
 *   lantern's diffuse word, softer and dimmer on metal). Where a volume covers it,
 *   the second set shows the same bump texture lit by the material's ambient word.
 *   Pass 4, the translucent list: the same triangles again with the stone or metal colour
 *   texture, multiplied by a per-vertex tint. The tint carries the lantern's colour, its
 *   falloff with distance, its roof and base factor and the flicker.
 *
 * How the two passes match
 *   Once a frame, every corridor vertex is moved into view space and projected. Both passes
 *   read those screen positions and depths, so a pixel of pass 4 lands on the same depth as
 *   pass 1 by construction. The near plane and the guard band are handled once, on that same
 *   array: a quad that is wholly outside a plane is dropped, a quad that crosses one is cut
 *   in view space and its pieces become triangles that both passes send. A quad inside every
 *   plane is sent as part of a strip of quads in its row.
 *   This file does not use pbr_material.h. Its mesh senders need the whole mesh inside the
 *   near plane and the guard band (ksma_mesh_classify FAST), and the corridor walls cross the
 *   near plane whenever the camera stands inside the corridor. The corridor's two-parameter
 *   headers are compiled here, because pbr_material.h has no two-parameter layer.
 *
 * Use, in this order
 *   1. Once, after pvr_init: corridor_scene_init(&scene, &assets). It uploads the textures and
 *      builds the geometry. Turn the cheap shadow bit off first, as probe 07 does.
 *   2. Each frame, before any list is opened: corridor_scene_update(&scene, &frame).
 *   3. Inside pvr_list_begin(PVR_LIST_OP_POLY): corridor_scene_draw_opaque(&scene).
 *   4. Inside pvr_list_begin(PVR_LIST_TR_POLY), after the opaque list: corridor_scene_draw_
 *      translucent(&scene). The translucent list must keep the order it is sent in, so set
 *      autosort_disabled in pvr_init_params_t.
 *   5. At exit: corridor_scene_shutdown(&scene).
 *
 * Geometry constants follow the layout export (corridor_layout.json): model units, y up,
 * the corridor from z = 0 to z = 36, the camera looks along +z in view space.
 */

#ifndef HACC_EXAMPLE_CORRIDOR_SCENE_H
#define HACC_EXAMPLE_CORRIDOR_SCENE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <kos.h>
#include <sh4zam/shz_mem.h>
#include <sh4zam/shz_sh4zam.h>
#include "ksma_mesh.h"
#include "sh4der_sqsend.h"
#include "hacc/core/types.h"
#include "hacc/math/layer_depth.h"
#include "hacc/math/trig_bump.h"
#include "hacc/hybrid/bump_light_word.h"

/* ---- Corridor size and the quad grid --------------------------------------------------- */

#define CORRIDOR_HALF_WIDTH        3.0f   /* walls at x = -3 and x = +3 */
#define CORRIDOR_HEIGHT            5.0f   /* floor at y = 0, ceiling at y = 5 */
#define CORRIDOR_LENGTH            36.0f  /* end walls at z = 0 and z = 36 */
#define CORRIDOR_SEGMENTS          6u     /* segments of 6 units along z */
#define CORRIDOR_SEGMENT_LEN       6.0f
#define CORRIDOR_QUADS_PER_SEG     4u     /* 6 units / 1.5 units a quad */
#define CORRIDOR_QUAD_Z            1.5f   /* quad size along z */
#define CORRIDOR_QUAD_X            1.5f   /* quad size across x on floor and ceiling */
#define CORRIDOR_ACROSS_QUADS      4u     /* 6 units / 1.5 units a quad */
#define CORRIDOR_WALL_ROWS         4u     /* 5 units up each wall, in four rows */
#define CORRIDOR_WALL_ROW_Y        1.25f  /* 5 units / 4 rows */
#define CORRIDOR_END_ROWS          4u     /* rows of quads on each end wall */

/* ---- Ribs: a band that runs round the corridor at three points in each segment --------- */

#define CORRIDOR_RIB_PER_SEG       3u
#define CORRIDOR_RIB_OFFSET_1      1.5f   /* distance from the segment's start joint */
#define CORRIDOR_RIB_OFFSET_2      3.0f
#define CORRIDOR_RIB_OFFSET_3      4.5f
#define CORRIDOR_RIB_HALF_Z        0.125f /* band is 0.25 wide along z */
#define CORRIDOR_RIB_WALL_DEPTH    0.12f  /* how far it stands out of the walls */
#define CORRIDOR_RIB_CEIL_DEPTH    0.12f  /* ... of the ceiling */
#define CORRIDOR_RIB_FLOOR_DEPTH   0.04f  /* ... of the floor */

/* ---- Pillars and metal bands ----------------------------------------------------------- */

#define CORRIDOR_PILLAR_HALF_Z     0.3f   /* columns are 0.6 deep, centred on each joint */
#define CORRIDOR_PILLAR_INNER_X    1.6f   /* inner face of a column, from the centre line */
#define CORRIDOR_PILLAR_OUTER_X    2.2f   /* outer face: a clear gap of 0.8 to the wall */
#define CORRIDOR_BAND_COUNT        3u     /* metal bands on each pillar */
#define CORRIDOR_BAND_Y_0          0.5f   /* bottoms of the three bands */
#define CORRIDOR_BAND_Y_1          2.2f
#define CORRIDOR_BAND_Y_2          4.3f
#define CORRIDOR_BAND_HEIGHT       0.2f
#define CORRIDOR_BAND_PROUD        0.03f  /* how far a band stands out of its column */

/* ---- Door frame at the far end: three boxes, 0.5 deep, 0.02 in front of the wall ------- */

#define CORRIDOR_DOOR_Z_LO         35.48f
#define CORRIDOR_DOOR_Z_HI         35.98f
#define CORRIDOR_DOOR_JAMB_IN_X    1.5f   /* jambs run from |x| = 1.5 to 2.0 */
#define CORRIDOR_DOOR_JAMB_OUT_X   2.0f
#define CORRIDOR_DOOR_TOP_Y        4.0f   /* the opening is 4 high */
#define CORRIDOR_DOOR_LINTEL_Y     4.5f

/* ---- Textures and colours -------------------------------------------------------------- */

/* Texture repeats per unit: stone once a quad, metal once a pillar face. */
#define CORRIDOR_STONE_REPEAT      0.6666667f
#define CORRIDOR_METAL_REPEAT      1.6666667f
/*
 * Wood tiles once a unit: about four grain lines across a 0.6-unit column face. The baked
 * grain lines run along the texture's u, so wood faces put u up the column's height.
 */
#define CORRIDOR_WOOD_REPEAT       1.0f
#define CORRIDOR_STONE_COLOUR      0xE0D8C8u
#define CORRIDOR_METAL_COLOUR      0x60646Au
#define CORRIDOR_BYTE_SCALE        (1.0f / 255.0f)
/*
 * The colour pass sends the opaque pass's triangles in the 32-byte vertex format instead of
 * the 64-byte two-parameter one, so its 1/z is scaled by the mixed-format bias of
 * layer_depth.h to win its "greater or equal" test on its own surface.
 */
#define CORRIDOR_TINT_DEPTH_BIAS   HACC_LAYER_DEPTH_FORMAT_MIX_BIAS

/*
 * The PVR drops back faces. Every band is stored counter-clockwise as seen from the side its
 * normal points to (corridor_add_band turns any band that is not), and the clipped fans keep
 * their quad's winding, so one culling mode covers strips and fans alike. The corridor is its
 * own sender, not ksma_mesh, so the ksma clip path and its SH-4 facing test do not apply.
 */
#define CORRIDOR_CULLING           PVR_CULLING_CW

/* ---- Light -------------------------------------------------------------------------------- */

/*
 * Diffuse words are worked out for quads this close to the lantern and facing it. The diffuse
 * part is full up to CORRIDOR_LIGHT_FULL and fades smoothly to the ambient word at
 * CORRIDOR_LIGHT_RANGE, so a long shadow fades out with the light instead of ending at a line.
 */
#define CORRIDOR_LIGHT_FULL        10.0f
#define CORRIDOR_LIGHT_RANGE       18.0f
#define CORRIDOR_LIGHT_RANGE_SQ    324.0f
/*
 * The ambient light: what a surface shows in shadow and out of the lantern's range. It is the
 * bump texture lit at about 28% (stone) by a constant word with a small direction part, so
 * the stone keeps its texture and joints in shadow. The direction part lights the relief
 * from one fixed side of the texture (Q = 0).
 */
#define CORRIDOR_STONE_AMBIENT_K1  72u
#define CORRIDOR_METAL_AMBIENT_K1  36u
#define CORRIDOR_AMBIENT_RELIEF_K  12u
#define CORRIDOR_AMBIENT_Q         0u
#define CORRIDOR_STONE_AMBIENT_LEVEL ((float)CORRIDOR_STONE_AMBIENT_K1 / 255.0f)
#define CORRIDOR_METAL_AMBIENT_LEVEL ((float)CORRIDOR_METAL_AMBIENT_K1 / 255.0f)
/* Neutral light added to the lantern's colour in the tint, so shadow keeps some green and blue. */
#define CORRIDOR_TINT_NEUTRAL      0.08f
/* Below this total brightness the faded word is the ambient word. */
#define CORRIDOR_FADE_MIN_LEVEL    1e-4f
/* The tint falls as 1 / (1 + d^2 / 36). Its inverse radius squared is 1 / 36. */
#define CORRIDOR_LIGHT_INV_R_SQ    (1.0f / 36.0f)
#define CORRIDOR_TINT_FLOOR        0.35f
/* Added to a squared distance before its inverse root, so a point at the lantern does not
   divide by zero. */
#define CORRIDOR_LIGHT_EPS         1e-6f
/* The roof and base of the lantern block the light: the tint fades from |sin e| = 0.55 to 0.8. */
#define CORRIDOR_ROOF_EDGE_LO      0.55f
#define CORRIDOR_ROOF_EDGE_HI      0.8f
/* The lantern colour 0.42, 0.106, 0.086, scaled so its largest channel is 1. */
#define CORRIDOR_LANTERN_R         1.0f
#define CORRIDOR_LANTERN_G         0.2524f
#define CORRIDOR_LANTERN_B         0.2048f
/*
 * Stone: level = 0.28 + 0.72 N.L, so a lit face turned away from the lantern reads the same
 * as stone in shadow (K1 = 255 * 0.28 = 72).
 */
#define CORRIDOR_STONE_WRAP        0.72f
#define CORRIDOR_STONE_BRIGHT      1.0f
/* Metal bands: K1 = 255 * 0.2 * 0.7 = 36, the same as the metal ambient word. */
#define CORRIDOR_METAL_WRAP        0.8f
#define CORRIDOR_METAL_BRIGHT      0.7f
#define CORRIDOR_STONE_AMBIENT_WORD hacc_bump_pack_oargb(CORRIDOR_STONE_AMBIENT_K1, \
                                                         CORRIDOR_AMBIENT_RELIEF_K, \
                                                         CORRIDOR_AMBIENT_RELIEF_K, \
                                                         CORRIDOR_AMBIENT_Q)
#define CORRIDOR_METAL_AMBIENT_WORD hacc_bump_pack_oargb(CORRIDOR_METAL_AMBIENT_K1, \
                                                         CORRIDOR_AMBIENT_RELIEF_K, \
                                                         CORRIDOR_AMBIENT_RELIEF_K, \
                                                         CORRIDOR_AMBIENT_Q)

/* ---- Sizes ---------------------------------------------------------------------------- */

/* Limits for the geometry. The build counts about 2,610 vertices, 931 quads, 619 bands and
   3,100 band entries; the limits sit above those. */
#define CORRIDOR_VTX_MAX           2900u
#define CORRIDOR_CLIP_VTX_MAX      256u
#define CORRIDOR_QUAD_MAX          1040u
#define CORRIDOR_BAND_MAX          700u
#define CORRIDOR_BAND_ENTRY_MAX    3500u
#define CORRIDOR_RUN_MAX           1040u
#define CORRIDOR_TRI_MAX           256u
#define CORRIDOR_RUN_VERTS_MAX     10u     /* 2 * 4 quads + 2: the most a band run holds */
#define CORRIDOR_CASTER_COUNT      17u
#define CORRIDOR_MATERIALS         3u
#define CORRIDOR_MAT_STONE         0u
#define CORRIDOR_MAT_METAL         1u
#define CORRIDOR_MAT_WOOD          2u
#define CORRIDOR_TEX_ALIGN_MASK    31u

/* Which faces of a box to build. */
#define CORRIDOR_FACE_XLO          (1u << 0)
#define CORRIDOR_FACE_XHI          (1u << 1)
#define CORRIDOR_FACE_YLO          (1u << 2)
#define CORRIDOR_FACE_YHI          (1u << 3)
#define CORRIDOR_FACE_ZLO          (1u << 4)
#define CORRIDOR_FACE_ZHI          (1u << 5)

/* View-space plane bits: a vertex outside a plane gets its bit. */
#define CORRIDOR_PLANE_NEAR        0u
#define CORRIDOR_PLANE_XPOS        1u
#define CORRIDOR_PLANE_XNEG        2u
#define CORRIDOR_PLANE_YPOS        3u
#define CORRIDOR_PLANE_YNEG        4u
#define CORRIDOR_PLANE_COUNT       5u
#define CORRIDOR_PLANE_BIT(p)      ((uint8_t)(1u << (p)))

/* How a quad is sent: all of it, nothing, or cut by a plane first. */
#define CORRIDOR_QUAD_DROP         0u
#define CORRIDOR_QUAD_FULL         1u
#define CORRIDOR_QUAD_CLIP         2u

/* ---- Public data types --------------------------------------------------------------- */

/* An axis-aligned box: its lowest and highest corners, in model units. */
typedef struct corridor_box {
    float lo[3];
    float hi[3];
} corridor_box_t;

/* One texture as the bake tools write it, already twiddled, with the chip's format bits. */
typedef struct corridor_tex {
    const void *data;
    uint32_t    bytes;
    int         fmt;
    uint16_t    w;
    uint16_t    h;
    bool        mipmap;
} corridor_tex_t;

/*
 * The textures the scene uses. The stone and wood bump and albedo textures come from
 * build/pbr_baked.h (pbr_stone_128_* and pbr_wood_128_*). metal_bump and white come from
 * build/corridor_textures.h. Each data pointer must be 32-byte aligned.
 */
typedef struct corridor_assets {
    corridor_tex_t stone_bump;
    corridor_tex_t stone_albedo;
    corridor_tex_t wood_bump;
    corridor_tex_t wood_albedo;
    corridor_tex_t metal_bump;
    corridor_tex_t white;
} corridor_assets_t;

/*
 * What the caller gives each frame.
 *   world_to_view  the view matrix: world space to view space, camera at the origin looking
 *                  along +z, x to the right, y up. SH4ZAM's look-at matrices look along
 *                  -z, so the demo builds this matrix itself from the camera's axes.
 *   view           the projection and clip planes: a ksma_mesh_view_t that has been through
 *                  ksma_mesh_view_set. Only sx, sy, cx, cy, zs, clip.near_z, clip.gkx and
 *                  clip.gky are read.
 *   camera         the camera position in world space (for the metal highlight).
 *   lantern        the lantern's light position in world space, from the swing.
 *   flicker        a global scale on the lantern colour, from the flicker curve. 1 is no
 *                  flicker.
 */
typedef struct corridor_frame {
    const shz_mat4x4_t    *world_to_view;
    const ksma_mesh_view_t *view;
    shz_vec3_t             camera;
    shz_vec3_t             lantern;
    float                  flicker;
} corridor_frame_t;

/* ---- Internal records, kept in the scene ---------------------------------------------- */

/* One corridor vertex in world space, with its texture coordinates and its view-space data. */
typedef struct corridor_vtx {
    shz_vec3_t world;
    shz_vec3_t view;
    float      u;
    float      v;
    uint8_t    planes;
    uint8_t    material;
} corridor_vtx_t;

/* One vertex after projection: screen x and y, depth, texture coordinates and the tint. */
typedef struct corridor_scr {
    float    x;
    float    y;
    float    z;
    float    u;
    float    v;
    uint32_t argb;
} corridor_scr_t;

/* One quad: its centre and frame, for the light word, and the word it shows now. */
typedef struct corridor_quad {
    shz_vec3_t           centre;
    hacc_bump_frame_t    frame;
    uint32_t             word;
} corridor_quad_t;

/*
 * A row of quads that share one band of vertices. The band lists 2 * quad_count + 2 vertex
 * indices, two for each column line, so quad k uses entries 2k to 2k + 3.
 */
typedef struct corridor_band {
    uint16_t vtx_first;
    uint16_t quad_first;
    uint8_t  quad_count;
    uint8_t  material;
    uint8_t  segment;
} corridor_band_t;

/* A strip sent in one go: count vertices of band from position pos. */
typedef struct corridor_run {
    uint16_t band;
    uint16_t pos;
    uint8_t  count;
    uint8_t  material;
} corridor_run_t;

/* A clipped triangle: three screen vertices, and the quad whose light word it carries. */
typedef struct corridor_tri {
    uint16_t v[3];
    uint16_t quad;
    uint8_t  material;
} corridor_tri_t;

/* A vertex being cut by a plane, in both view and world space. */
typedef struct corridor_clip_vtx {
    shz_vec3_t view;
    shz_vec3_t world;
    float      u;
    float      v;
} corridor_clip_vtx_t;

/* The corridor's scene: its buffers, its headers and the lists of the current frame. */
typedef struct corridor_scene {
    pvr_ptr_t           tex_stone_bump;
    pvr_ptr_t           tex_stone_albedo;
    pvr_ptr_t           tex_wood_bump;
    pvr_ptr_t           tex_wood_albedo;
    pvr_ptr_t           tex_metal_bump;
    pvr_ptr_t           tex_white;
    uint32_t            vram_bytes;
    pvr_poly_mod_hdr_t  opaque_hdr[CORRIDOR_MATERIALS];
    pvr_poly_mod_hdr_t  opaque_flat_hdr;
    pvr_poly_hdr_t      tint_hdr[CORRIDOR_MATERIALS];
    corridor_vtx_t      verts[CORRIDOR_VTX_MAX];
    corridor_scr_t      scr[CORRIDOR_VTX_MAX + CORRIDOR_CLIP_VTX_MAX];
    corridor_quad_t     quads[CORRIDOR_QUAD_MAX];
    corridor_band_t     bands[CORRIDOR_BAND_MAX];
    uint16_t            band_entries[CORRIDOR_BAND_ENTRY_MAX];
    uint16_t            seg_bands[CORRIDOR_BAND_MAX];
    uint32_t            seg_first[CORRIDOR_SEGMENTS];
    uint32_t            seg_count[CORRIDOR_SEGMENTS];
    bool                seg_lit[CORRIDOR_SEGMENTS];
    corridor_run_t      runs[CORRIDOR_RUN_MAX];
    corridor_tri_t      tris[CORRIDOR_TRI_MAX];
    uint32_t            vtx_count;
    uint32_t            quad_count;
    uint32_t            band_count;
    uint32_t            entry_count;
    uint32_t            run_count;
    uint32_t            tri_count;
    uint32_t            clip_count;
    uint32_t            dropped;
    bool                built;
} corridor_scene_t;

/*
 * The inner box of the corridor: the walls, floor and ceiling as they bound the air. A volume
 * builder clips its shapes against this box.
 */
static const corridor_box_t CORRIDOR_INNER_BOX __attribute__((unused)) = {
    { -3.0f, 0.0f, 0.0f },
    { 3.0f, 5.0f, 36.0f }
};

/*
 * The shadow casters: 14 free-standing columns, then the three door-frame boxes. Each box is
 * inset 0.02 from the floor, ceiling and end walls, so no caster face lies in the plane of a
 * receiver. These numbers are the layout export's (pillars.shadow_boxes), copied as they are.
 */
static const corridor_box_t CORRIDOR_CASTERS[CORRIDOR_CASTER_COUNT]
    __attribute__((unused)) = {
    { { -2.2f, 0.02f, 0.02f }, { -1.6f, 4.98f, 0.32f } },
    { { 1.6f, 0.02f, 0.02f }, { 2.2f, 4.98f, 0.32f } },
    { { -2.2f, 0.02f, 5.7f }, { -1.6f, 4.98f, 6.3f } },
    { { 1.6f, 0.02f, 5.7f }, { 2.2f, 4.98f, 6.3f } },
    { { -2.2f, 0.02f, 11.7f }, { -1.6f, 4.98f, 12.3f } },
    { { 1.6f, 0.02f, 11.7f }, { 2.2f, 4.98f, 12.3f } },
    { { -2.2f, 0.02f, 17.7f }, { -1.6f, 4.98f, 18.3f } },
    { { 1.6f, 0.02f, 17.7f }, { 2.2f, 4.98f, 18.3f } },
    { { -2.2f, 0.02f, 23.7f }, { -1.6f, 4.98f, 24.3f } },
    { { 1.6f, 0.02f, 23.7f }, { 2.2f, 4.98f, 24.3f } },
    { { -2.2f, 0.02f, 29.7f }, { -1.6f, 4.98f, 30.3f } },
    { { 1.6f, 0.02f, 29.7f }, { 2.2f, 4.98f, 30.3f } },
    { { -2.2f, 0.02f, 35.68f }, { -1.6f, 4.98f, 35.98f } },
    { { 1.6f, 0.02f, 35.68f }, { 2.2f, 4.98f, 35.98f } },
    { { -2.0f, 0.02f, 35.48f }, { -1.5f, 4.0f, 35.98f } },
    { { 1.5f, 0.02f, 35.48f }, { 2.0f, 4.0f, 35.98f } },
    { { -2.0f, 4.0f, 35.48f }, { 2.0f, 4.5f, 35.98f } }
};

/*
 * Build-time helpers are forced inline so their vector arguments are not copied through
 * a call. They run once, at load.
 */
#define CORRIDOR_BUILD static inline __attribute__((always_inline))

/* ---- Small helpers ---------------------------------------------------------------------- */

/* A colour channel of 0 to 255 as a number from 0 to 1, for the tint maths. */
static inline float corridor_channel(uint32_t argb, uint32_t shift) {
    return (float)((argb >> shift) & 0xffu) * CORRIDOR_BYTE_SCALE;
}

/* A number from 0 to 1 as a colour byte, rounded to the nearest. */
static inline uint32_t corridor_to_byte(float x) {
    return (uint32_t)(shz_clampf(x, 0.0f, 1.0f) * 255.0f + 0.5f);
}

/* The vertex colour's bits for one tint, with alpha full. */
static inline uint32_t corridor_pack_argb(float r, float g, float b) {
    return 0xff000000u | (corridor_to_byte(r) << 16) | (corridor_to_byte(g) << 8) |
           corridor_to_byte(b);
}

/* The surface's texture repeats per unit of world distance. */
static inline float corridor_repeat(uint8_t material) {
    if (material == CORRIDOR_MAT_METAL) {
        return CORRIDOR_METAL_REPEAT;
    }
    if (material == CORRIDOR_MAT_WOOD) {
        return CORRIDOR_WOOD_REPEAT;
    }
    return CORRIDOR_STONE_REPEAT;
}

/* The ambient light word of a material: the level it shows with no lantern light. */
static inline uint32_t corridor_ambient_word(uint8_t material) {
    if (material == CORRIDOR_MAT_METAL) {
        return CORRIDOR_METAL_AMBIENT_WORD;
    }
    return CORRIDOR_STONE_AMBIENT_WORD;
}

/*
 * The lantern light on a point, 0 or more: the falloff with distance, the roof and base
 * factor and the flicker, all as one scale for the lantern colour. A point more than
 * CORRIDOR_LIGHT_RANGE units from the lantern has the floor value: the roof and base factor
 * is 1 there, because a corridor point is never that far away at an elevation of 0.55 of its
 * distance (the corridor is 5 units high). The falloff is already at the floor well before.
 * Cost: one squared length and, within range, one inverse square root and one smoothstep.
 */
static inline float corridor_light_scale(const corridor_frame_t *f, shz_vec3_t world) {
    const shz_vec3_t d = shz_vec3_sub(world, f->lantern);
    const float d2 = shz_vec3_magnitude_sqr(d);
    float falloff;
    float inv_d;
    float sin_e;
    float roof;

    if (d2 >= CORRIDOR_LIGHT_RANGE_SQ) {
        return CORRIDOR_TINT_FLOOR * f->flicker;
    }
    falloff = hacc_bump_point_falloff(d2, CORRIDOR_LIGHT_INV_R_SQ);
    if (falloff < CORRIDOR_TINT_FLOOR) {
        falloff = CORRIDOR_TINT_FLOOR;
    }
    inv_d = shz_inv_sqrtf(d2 + CORRIDOR_LIGHT_EPS);
    sin_e = shz_fabsf(d.y) * inv_d;
    roof = 1.0f - shz_smoothstepf(sin_e, CORRIDOR_ROOF_EDGE_LO, CORRIDOR_ROOF_EDGE_HI);
    return falloff * roof * f->flicker;
}

/*
 * The tint of a vertex, as an ARGB colour: the lantern colour times light_scale, times the
 * material's colour. A tint above 1 is cut at full.
 */
static inline uint32_t corridor_tint_argb(const corridor_frame_t *f, shz_vec3_t world,
                                          uint8_t material) {
    const float k = corridor_light_scale(f, world);
    uint32_t colour = CORRIDOR_STONE_COLOUR;
    float r;
    float g;
    float b;

    if (material == CORRIDOR_MAT_METAL) {
        colour = CORRIDOR_METAL_COLOUR;
    }
    r = (CORRIDOR_LANTERN_R * k + CORRIDOR_TINT_NEUTRAL) * corridor_channel(colour, 16u);
    g = (CORRIDOR_LANTERN_G * k + CORRIDOR_TINT_NEUTRAL) * corridor_channel(colour, 8u);
    b = (CORRIDOR_LANTERN_B * k + CORRIDOR_TINT_NEUTRAL) * corridor_channel(colour, 0u);
    return corridor_pack_argb(r, g, b);
}

/*
 * Project a view-space point to the screen with the camera's focal length and centre, and
 * fill in its depth. Inputs must lie in front of the near plane. Cost: one fast reciprocal
 * and a few multiplies.
 */
static inline corridor_scr_t corridor_project(const corridor_frame_t *f, shz_vec3_t view,
                                              shz_vec3_t world, float u, float v,
                                              uint8_t material) {
    const ksma_mesh_view_t *cam = f->view;
    const float inv_z = shz_invf_fsrra(view.z);
    corridor_scr_t out;

    out.x = cam->cx + view.x * cam->sx * inv_z;
    out.y = cam->cy - view.y * cam->sy * inv_z;
    out.z = cam->zs * inv_z;
    out.u = u;
    out.v = v;
    out.argb = corridor_tint_argb(f, world, material);
    return out;
}

/*
 * The planes a view-space point lies outside of, as bits. Zero means the point is inside all
 * five. The side planes are the guard band: a point beyond them would be off the range the
 * chip is given. Cost: five comparisons.
 */
static inline uint8_t corridor_plane_mask(shz_vec3_t p, const ksma_mesh_view_t *view) {
    const float gx = view->clip.gkx * p.z;
    const float gy = view->clip.gky * p.z;
    uint8_t mask = 0u;

    if (p.z < view->clip.near_z) {
        mask |= CORRIDOR_PLANE_BIT(CORRIDOR_PLANE_NEAR);
    }
    if (p.x > gx) {
        mask |= CORRIDOR_PLANE_BIT(CORRIDOR_PLANE_XPOS);
    }
    if (p.x < -gx) {
        mask |= CORRIDOR_PLANE_BIT(CORRIDOR_PLANE_XNEG);
    }
    if (p.y > gy) {
        mask |= CORRIDOR_PLANE_BIT(CORRIDOR_PLANE_YPOS);
    }
    if (p.y < -gy) {
        mask |= CORRIDOR_PLANE_BIT(CORRIDOR_PLANE_YNEG);
    }
    return mask;
}

/*
 * How far a view-space point is inside one plane: zero or more inside, below zero outside.
 * Every plane is linear in the point, so the cut of an edge is found by a straight line.
 */
static inline float corridor_plane_dist(shz_vec3_t p, const ksma_mesh_view_t *view,
                                        uint32_t plane) {
    const float gx = view->clip.gkx * p.z;
    const float gy = view->clip.gky * p.z;

    switch (plane) {
    case CORRIDOR_PLANE_NEAR:
        return p.z - view->clip.near_z;
    case CORRIDOR_PLANE_XPOS:
        return gx - p.x;
    case CORRIDOR_PLANE_XNEG:
        return gx + p.x;
    case CORRIDOR_PLANE_YPOS:
        return gy - p.y;
    default:
        return gy + p.y;
    }
}

/*
 * Copy a clip vertex field by field. A struct assignment would make the compiler call its
 * block-move helper, so the copy is written out.
 */
static inline void corridor_clip_copy(corridor_clip_vtx_t *dst, const corridor_clip_vtx_t *src) {
    dst->view.x = src->view.x;
    dst->view.y = src->view.y;
    dst->view.z = src->view.z;
    dst->world.x = src->world.x;
    dst->world.y = src->world.y;
    dst->world.z = src->world.z;
    dst->u = src->u;
    dst->v = src->v;
}

/*
 * Write into out the point a fraction t of the way from a to b, in view and world space,
 * with the texture coordinates on the same line. Cost: about a dozen multiplies.
 */
static inline void corridor_clip_lerp(corridor_clip_vtx_t *out, const corridor_clip_vtx_t *a,
                                      const corridor_clip_vtx_t *b, float t) {
    const shz_vec3_t dv = shz_vec3_sub(b->view, a->view);
    const shz_vec3_t dw = shz_vec3_sub(b->world, a->world);

    out->view = shz_vec3_add(a->view, shz_vec3_scale(dv, t));
    out->world = shz_vec3_add(a->world, shz_vec3_scale(dw, t));
    out->u = shz_fmaf(b->u - a->u, t, a->u);
    out->v = shz_fmaf(b->v - a->v, t, a->v);
}

/*
 * Cut a convex polygon by one plane (Sutherland-Hodgman). in holds n points, out receives
 * the kept points and their cuts, and the count is returned. out must hold n + 1 points.
 */
static inline uint32_t corridor_clip_plane(const corridor_clip_vtx_t *in, uint32_t n,
                                           corridor_clip_vtx_t *out,
                                           const ksma_mesh_view_t *view, uint32_t plane) {
    uint32_t i;
    uint32_t m = 0u;

    for (i = 0u; i < n; i++) {
        const uint32_t next = (i + 1u < n) ? (i + 1u) : 0u;
        const corridor_clip_vtx_t *a = &in[i];
        const corridor_clip_vtx_t *b = &in[next];
        const float da = corridor_plane_dist(a->view, view, plane);
        const float db = corridor_plane_dist(b->view, view, plane);
        const bool in_a = da >= 0.0f;
        const bool in_b = db >= 0.0f;

        if (in_a) {
            corridor_clip_copy(&out[m], a);
            m++;
        }
        if (in_a != in_b) {
            const float t = da * shz_invf(da - db);

            corridor_clip_lerp(&out[m], a, b, t);
            m++;
        }
    }
    return m;
}

/* ---- Build: geometry at load -------------------------------------------------------- */

/* Store a vector field by field: a struct assignment would call the block-move helper. */
static inline void corridor_vec3_set(shz_vec3_t *dst, shz_vec3_t src) {
    dst->x = src.x;
    dst->y = src.y;
    dst->z = src.z;
}

/* Store a light frame field by field (see corridor_vec3_set). */
static inline void corridor_frame_set(hacc_bump_frame_t *dst, const hacc_bump_frame_t *src) {
    corridor_vec3_set(&dst->u, src->u);
    corridor_vec3_set(&dst->v, src->v);
    corridor_vec3_set(&dst->n, src->n);
}

/* Add one vertex. Returns its index, or 0 with the capacity overrun left in s->built. */
CORRIDOR_BUILD uint16_t corridor_add_vtx(corridor_scene_t *s, shz_vec3_t p, shz_vec3_t ub,
                                        shz_vec3_t vb, uint8_t material) {
    corridor_vtx_t *v;
    const float rep = corridor_repeat(material);
    uint32_t id = s->vtx_count;

    if (id >= CORRIDOR_VTX_MAX) {
        s->built = false;
        return 0u;
    }
    v = &s->verts[id];
    v->world.x = p.x;
    v->world.y = p.y;
    v->world.z = p.z;
    v->u = shz_vec3_dot(p, ub) * rep;
    v->v = shz_vec3_dot(p, vb) * rep;
    v->planes = 0u;
    v->material = material;
    s->vtx_count++;
    return (uint16_t)id;
}

/*
 * Copy a band's corner indices into the band list, wound for the culling mode. The first
 * strip triangle (a, b, c) must face the side the normal points to. When it does not,
 * every column's pair is swapped, which turns the whole strip round. The caller keeps the
 * unswapped corners for the light frames, so the bump directions stay the same.
 */
CORRIDOR_BUILD void corridor_store_band_entries(uint16_t *dst, const uint16_t *corners,
                                               uint32_t entries, shz_vec3_t normal,
                                               const corridor_vtx_t *a, const corridor_vtx_t *b,
                                               const corridor_vtx_t *c) {
    const shz_vec3_t face = shz_vec3_cross(shz_vec3_sub(b->world, a->world),
                                           shz_vec3_sub(c->world, a->world));
    const bool turn = shz_vec3_dot(face, normal) < 0.0f;
    uint32_t k;

    for (k = 0u; k < entries; k += 2u) {
        const uint32_t first = turn ? 1u : 0u;

        dst[k] = corners[k + first];
        dst[k + 1u] = corners[k + 1u - first];
    }
}

/*
 * Record a band: a row of quads whose vertex indices are in corners (2 * quads + 2 of them,
 * two per column line). Builds each quad's light frame and centre, and its ambient word.
 */
CORRIDOR_BUILD void corridor_add_band(corridor_scene_t *s, const uint16_t *corners,
                                     uint32_t quads, shz_vec3_t normal, uint8_t material,
                                     uint8_t segment) {
    corridor_band_t *band;
    uint32_t entries = 2u * quads + 2u;
    uint32_t k;

    if (s->band_count >= CORRIDOR_BAND_MAX || s->entry_count + entries > CORRIDOR_BAND_ENTRY_MAX
        || s->quad_count + quads > CORRIDOR_QUAD_MAX) {
        s->built = false;
        return;
    }
    band = &s->bands[s->band_count];
    band->vtx_first = (uint16_t)s->entry_count;
    band->quad_first = (uint16_t)s->quad_count;
    band->quad_count = (uint8_t)quads;
    band->material = material;
    band->segment = segment;
    corridor_store_band_entries(&s->band_entries[s->entry_count], corners, entries, normal,
                                &s->verts[corners[0]], &s->verts[corners[1]],
                                &s->verts[corners[2]]);
    s->entry_count += entries;
    for (k = 0u; k < quads; k++) {
        const corridor_vtx_t *a = &s->verts[corners[2u * k]];
        const corridor_vtx_t *b = &s->verts[corners[2u * k + 1u]];
        const corridor_vtx_t *c = &s->verts[corners[2u * k + 2u]];
        const corridor_vtx_t *d = &s->verts[corners[2u * k + 3u]];
        corridor_quad_t *q = &s->quads[s->quad_count];
        shz_vec3_t sum = shz_vec3_add(a->world, b->world);
        const shz_vec3_t centre = shz_vec3_scale(shz_vec3_add(sum, shz_vec3_add(c->world,
                                                                             d->world)), 0.25f);
        const hacc_bump_frame_t frame = hacc_bump_frame_make(shz_vec3_sub(c->world, a->world),
                                                             shz_vec3_sub(b->world, a->world),
                                                             normal);

        corridor_vec3_set(&q->centre, centre);
        corridor_frame_set(&q->frame, &frame);
        q->word = corridor_ambient_word(material);
        s->quad_count++;
    }
    s->band_count++;
}

/*
 * One rectangle: origin, and two edges eu and ev from it. Its four corners go in the order
 * the band expects (origin, origin + ev, origin + eu, origin + eu + ev).
 */
CORRIDOR_BUILD void corridor_add_rect(corridor_scene_t *s, shz_vec3_t origin, shz_vec3_t eu,
                                     shz_vec3_t ev, shz_vec3_t normal, uint8_t material,
                                     uint8_t segment) {
    const shz_vec3_t ub = shz_vec3_normalize_safe(eu);
    const shz_vec3_t vb = shz_vec3_normalize_safe(ev);
    uint16_t corners[4];

    corners[0] = corridor_add_vtx(s, origin, ub, vb, material);
    corners[1] = corridor_add_vtx(s, shz_vec3_add(origin, ev), ub, vb, material);
    corners[2] = corridor_add_vtx(s, shz_vec3_add(origin, eu), ub, vb, material);
    corners[3] = corridor_add_vtx(s, shz_vec3_add(shz_vec3_add(origin, eu), ev), ub, vb,
                                  material);
    corridor_add_band(s, corners, 1u, normal, material, segment);
}

/*
 * A grid of quads on one surface. The grid starts at origin, with step_u and step_v the
 * size of one quad along each direction, cols by rows quads. The grid is cut into bands of
 * seg_quads quads along u; band number i takes segment seg_base + i.
 */
CORRIDOR_BUILD void corridor_add_grid(corridor_scene_t *s, shz_vec3_t origin, shz_vec3_t step_u,
                                     shz_vec3_t step_v, uint32_t cols, uint32_t rows,
                                     uint32_t seg_quads, shz_vec3_t normal, uint8_t material,
                                     uint8_t seg_base) {
    const shz_vec3_t ub = shz_vec3_normalize_safe(step_u);
    const shz_vec3_t vb = shz_vec3_normalize_safe(step_v);
    const uint32_t base = s->vtx_count;
    const uint32_t splits = cols / seg_quads;
    uint16_t corners[2u * CORRIDOR_QUADS_PER_SEG + 2u];
    uint32_t i;
    uint32_t j;
    uint32_t sg;
    uint32_t k;

    for (i = 0u; i <= cols; i++) {
        for (j = 0u; j <= rows; j++) {
            const shz_vec3_t p = shz_vec3_add(origin, shz_vec3_add(
                shz_vec3_scale(step_u, (float)i), shz_vec3_scale(step_v, (float)j)));

            corridor_add_vtx(s, p, ub, vb, material);
        }
    }
    for (j = 0u; j < rows; j++) {
        for (sg = 0u; sg < splits; sg++) {
            for (k = 0u; k <= seg_quads; k++) {
                const uint32_t col = sg * seg_quads + k;

                corners[2u * k] = (uint16_t)(base + col * (rows + 1u) + j);
                corners[2u * k + 1u] = (uint16_t)(base + col * (rows + 1u) + j + 1u);
            }
            corridor_add_band(s, corners, seg_quads, normal, material,
                              (uint8_t)(seg_base + sg));
        }
    }
}

/*
 * The faces of a box with corners lo and hi, chosen by mask. Each face points outwards, away
 * from the box, so the light words see the side the air is on.
 */
CORRIDOR_BUILD void corridor_add_box(corridor_scene_t *s, const float lo[3], const float hi[3],
                                    uint32_t mask, uint8_t material, uint8_t segment) {
    const float dx = hi[0] - lo[0];
    const float dy = hi[1] - lo[1];
    const float dz = hi[2] - lo[2];
    const shz_vec3_t p0 = shz_vec3_init(lo[0], lo[1], lo[2]);
    const shz_vec3_t ex = shz_vec3_init(dx, 0.0f, 0.0f);
    const shz_vec3_t ey = shz_vec3_init(0.0f, dy, 0.0f);
    const shz_vec3_t ez = shz_vec3_init(0.0f, 0.0f, dz);
    const shz_vec3_t nx_neg = shz_vec3_init(-1.0f, 0.0f, 0.0f);
    const shz_vec3_t nx_pos = shz_vec3_init(1.0f, 0.0f, 0.0f);
    const shz_vec3_t ny_neg = shz_vec3_init(0.0f, -1.0f, 0.0f);
    const shz_vec3_t ny_pos = shz_vec3_init(0.0f, 1.0f, 0.0f);
    const shz_vec3_t nz_neg = shz_vec3_init(0.0f, 0.0f, -1.0f);
    const shz_vec3_t nz_pos = shz_vec3_init(0.0f, 0.0f, 1.0f);

    /* Wood's grain runs along u, so its side faces take u up the height and v across. */
    const bool grain_up = (material == CORRIDOR_MAT_WOOD);
    const shz_vec3_t side_u_x = grain_up ? ey : ez;
    const shz_vec3_t side_v_x = grain_up ? ez : ey;
    const shz_vec3_t side_u_z = grain_up ? ey : ex;
    const shz_vec3_t side_v_z = grain_up ? ex : ey;

    if ((mask & CORRIDOR_FACE_XLO) != 0u) {
        corridor_add_rect(s, p0, side_u_x, side_v_x, nx_neg, material, segment);
    }
    if ((mask & CORRIDOR_FACE_XHI) != 0u) {
        corridor_add_rect(s, shz_vec3_add(p0, ex), side_u_x, side_v_x, nx_pos, material,
                          segment);
    }
    if ((mask & CORRIDOR_FACE_YLO) != 0u) {
        corridor_add_rect(s, p0, ex, ez, ny_neg, material, segment);
    }
    if ((mask & CORRIDOR_FACE_YHI) != 0u) {
        corridor_add_rect(s, shz_vec3_add(p0, ey), ex, ez, ny_pos, material, segment);
    }
    if ((mask & CORRIDOR_FACE_ZLO) != 0u) {
        corridor_add_rect(s, p0, side_u_z, side_v_z, nz_neg, material, segment);
    }
    if ((mask & CORRIDOR_FACE_ZHI) != 0u) {
        corridor_add_rect(s, shz_vec3_add(p0, ez), side_u_z, side_v_z, nz_pos, material,
                          segment);
    }
}

/*
 * One rib at z = zc. It is a ring round the corridor: four faces on the inside, and at each
 * of its two ends a flat ring from the wall line to the inner line, cut into four rectangles.
 */
CORRIDOR_BUILD void corridor_add_rib(corridor_scene_t *s, float zc, uint8_t segment) {
    const float z0 = zc - CORRIDOR_RIB_HALF_Z;
    const float dz = 2.0f * CORRIDOR_RIB_HALF_Z;
    const float x_in = CORRIDOR_HALF_WIDTH - CORRIDOR_RIB_WALL_DEPTH;
    const float y_floor = CORRIDOR_RIB_FLOOR_DEPTH;
    const float y_ceil = CORRIDOR_HEIGHT - CORRIDOR_RIB_CEIL_DEPTH;
    const float span_x = 2.0f * x_in;
    const float span_y = y_ceil - y_floor;
    const shz_vec3_t ez = shz_vec3_init(0.0f, 0.0f, dz);
    const shz_vec3_t ex = shz_vec3_init(span_x, 0.0f, 0.0f);
    const shz_vec3_t ey = shz_vec3_init(0.0f, span_y, 0.0f);
    const shz_vec3_t n_pos_x = shz_vec3_init(1.0f, 0.0f, 0.0f);
    const shz_vec3_t n_neg_x = shz_vec3_init(-1.0f, 0.0f, 0.0f);
    const shz_vec3_t n_pos_y = shz_vec3_init(0.0f, 1.0f, 0.0f);
    const shz_vec3_t n_neg_y = shz_vec3_init(0.0f, -1.0f, 0.0f);
    const float zs[2] = { z0, z0 + dz };
    const shz_vec3_t n_neg_z = shz_vec3_init(0.0f, 0.0f, -1.0f);
    const shz_vec3_t n_pos_z = shz_vec3_init(0.0f, 0.0f, 1.0f);
    const float rim_x = CORRIDOR_HALF_WIDTH - x_in;
    const float rim_top = CORRIDOR_HEIGHT - y_ceil;
    const float rim_bot = y_floor;
    uint32_t side;

    corridor_add_rect(s, shz_vec3_init(-x_in, y_floor, z0), ez, ey, n_pos_x, CORRIDOR_MAT_STONE,
                      segment);
    corridor_add_rect(s, shz_vec3_init(x_in, y_floor, z0), ez, ey, n_neg_x, CORRIDOR_MAT_STONE,
                      segment);
    corridor_add_rect(s, shz_vec3_init(-x_in, y_ceil, z0), ex, ez, n_neg_y, CORRIDOR_MAT_STONE,
                      segment);
    corridor_add_rect(s, shz_vec3_init(-x_in, y_floor, z0), ex, ez, n_pos_y, CORRIDOR_MAT_STONE,
                      segment);
    for (side = 0u; side < 2u; side++) {
        const float zz = zs[side];
        const shz_vec3_t n_face = (side == 0u) ? n_neg_z : n_pos_z;

        corridor_add_rect(s, shz_vec3_init(-CORRIDOR_HALF_WIDTH, 0.0f, zz),
                          shz_vec3_init(rim_x, 0.0f, 0.0f),
                          shz_vec3_init(0.0f, CORRIDOR_HEIGHT, 0.0f), n_face,
                          CORRIDOR_MAT_STONE, segment);
        corridor_add_rect(s, shz_vec3_init(x_in, 0.0f, zz),
                          shz_vec3_init(rim_x, 0.0f, 0.0f),
                          shz_vec3_init(0.0f, CORRIDOR_HEIGHT, 0.0f), n_face,
                          CORRIDOR_MAT_STONE, segment);
        corridor_add_rect(s, shz_vec3_init(-x_in, y_ceil, zz), ex,
                          shz_vec3_init(0.0f, rim_top, 0.0f), n_face,
                          CORRIDOR_MAT_STONE, segment);
        corridor_add_rect(s, shz_vec3_init(-x_in, 0.0f, zz), ex,
                          shz_vec3_init(0.0f, rim_bot, 0.0f), n_face,
                          CORRIDOR_MAT_STONE, segment);
    }
}

/* The faces of a column or band box along z: none that would sit in an end wall. */
CORRIDOR_BUILD uint32_t corridor_column_z_faces(bool at_start, bool at_end) {
    uint32_t mask = 0u;

    if (!at_start) {
        mask |= CORRIDOR_FACE_ZLO;
    }
    if (!at_end) {
        mask |= CORRIDOR_FACE_ZHI;
    }
    return mask;
}

/*
 * One free-standing column on one side, at joint j, floor to ceiling, with its three metal
 * bands wrapped round all four sides. There is a clear gap between the column and the wall
 * behind it. The column's end faces that would sit in an end wall are left out, and so are
 * the bands' faces there.
 */
CORRIDOR_BUILD void corridor_add_pillar(corridor_scene_t *s, uint32_t joint, bool left) {
    const float jz = CORRIDOR_SEGMENT_LEN * (float)joint;
    const bool at_start = (joint == 0u);
    const bool at_end = (joint == CORRIDOR_SEGMENTS);
    const uint8_t seg = (uint8_t)((joint < CORRIDOR_SEGMENTS) ? joint : CORRIDOR_SEGMENTS - 1u);
    const float side = left ? -1.0f : 1.0f;
    const float inner_x = side * CORRIDOR_PILLAR_INNER_X;
    const float outer_x = side * CORRIDOR_PILLAR_OUTER_X;
    const float band_inner_x = side * (CORRIDOR_PILLAR_INNER_X - CORRIDOR_BAND_PROUD);
    const float band_outer_x = side * (CORRIDOR_PILLAR_OUTER_X + CORRIDOR_BAND_PROUD);
    const float pz_lo = at_start ? 0.0f : jz - CORRIDOR_PILLAR_HALF_Z;
    const float pz_hi = at_end ? CORRIDOR_LENGTH : jz + CORRIDOR_PILLAR_HALF_Z;
    const float bz_half = CORRIDOR_PILLAR_HALF_Z + CORRIDOR_BAND_PROUD;
    const float bz_lo = at_start ? 0.0f : jz - bz_half;
    const float bz_hi = at_end ? CORRIDOR_LENGTH : jz + bz_half;
    static const float band_y[CORRIDOR_BAND_COUNT] = {
        CORRIDOR_BAND_Y_0, CORRIDOR_BAND_Y_1, CORRIDOR_BAND_Y_2
    };
    const uint32_t z_faces = corridor_column_z_faces(at_start, at_end);
    const uint32_t pillar_mask = CORRIDOR_FACE_XLO | CORRIDOR_FACE_XHI | z_faces;
    const uint32_t band_mask = pillar_mask | CORRIDOR_FACE_YLO | CORRIDOR_FACE_YHI;
    const float pillar_lo[3] = { shz_fminf(inner_x, outer_x), 0.0f, pz_lo };
    const float pillar_hi[3] = { shz_fmaxf(inner_x, outer_x), CORRIDOR_HEIGHT, pz_hi };
    float band_lo[3];
    float band_hi[3];
    uint32_t b;

    corridor_add_box(s, pillar_lo, pillar_hi, pillar_mask, CORRIDOR_MAT_WOOD, seg);
    for (b = 0u; b < CORRIDOR_BAND_COUNT; b++) {
        band_lo[0] = shz_fminf(band_inner_x, band_outer_x);
        band_lo[1] = band_y[b];
        band_lo[2] = bz_lo;
        band_hi[0] = shz_fmaxf(band_inner_x, band_outer_x);
        band_hi[1] = band_y[b] + CORRIDOR_BAND_HEIGHT;
        band_hi[2] = bz_hi;
        corridor_add_box(s, band_lo, band_hi, band_mask, CORRIDOR_MAT_METAL, seg);
    }
}

/* The three boxes of the door frame, at the far end. */
static inline void corridor_add_door(corridor_scene_t *s) {
    static const float lo_left[3] = { -CORRIDOR_DOOR_JAMB_OUT_X, 0.0f, CORRIDOR_DOOR_Z_LO };
    static const float hi_left[3] = { -CORRIDOR_DOOR_JAMB_IN_X, CORRIDOR_DOOR_TOP_Y,
                                      CORRIDOR_DOOR_Z_HI };
    static const float lo_right[3] = { CORRIDOR_DOOR_JAMB_IN_X, 0.0f, CORRIDOR_DOOR_Z_LO };
    static const float hi_right[3] = { CORRIDOR_DOOR_JAMB_OUT_X, CORRIDOR_DOOR_TOP_Y,
                                       CORRIDOR_DOOR_Z_HI };
    static const float lo_lintel[3] = { -CORRIDOR_DOOR_JAMB_OUT_X, CORRIDOR_DOOR_TOP_Y,
                                        CORRIDOR_DOOR_Z_LO };
    static const float hi_lintel[3] = { CORRIDOR_DOOR_JAMB_OUT_X, CORRIDOR_DOOR_LINTEL_Y,
                                        CORRIDOR_DOOR_Z_HI };
    const uint32_t jamb_mask = CORRIDOR_FACE_ZLO | CORRIDOR_FACE_XLO | CORRIDOR_FACE_XHI;
    const uint32_t lintel_mask = CORRIDOR_FACE_ZLO | CORRIDOR_FACE_YLO;

    corridor_add_box(s, lo_left, hi_left, jamb_mask, CORRIDOR_MAT_METAL, CORRIDOR_SEGMENTS - 1u);
    corridor_add_box(s, lo_right, hi_right, jamb_mask, CORRIDOR_MAT_METAL,
                     CORRIDOR_SEGMENTS - 1u);
    corridor_add_box(s, lo_lintel, hi_lintel, lintel_mask, CORRIDOR_MAT_METAL,
                     CORRIDOR_SEGMENTS - 1u);
}

/*
 * Group the bands by segment: seg_bands lists the bands of segment 0, then 1, and so on,
 * and seg_first and seg_count say where each segment's bands sit in that list.
 */
static inline void corridor_index_segments(corridor_scene_t *s) {
    uint32_t seg;
    uint32_t b;
    uint32_t cursor[CORRIDOR_SEGMENTS];
    uint32_t at = 0u;

    for (seg = 0u; seg < CORRIDOR_SEGMENTS; seg++) {
        s->seg_count[seg] = 0u;
    }
    for (b = 0u; b < s->band_count; b++) {
        s->seg_count[s->bands[b].segment]++;
    }
    for (seg = 0u; seg < CORRIDOR_SEGMENTS; seg++) {
        s->seg_first[seg] = at;
        cursor[seg] = at;
        at += s->seg_count[seg];
    }
    for (b = 0u; b < s->band_count; b++) {
        const uint8_t seg_of = s->bands[b].segment;

        s->seg_bands[cursor[seg_of]] = (uint16_t)b;
        cursor[seg_of]++;
    }
}

/* Build the whole corridor into s. Returns false if a buffer would overflow. */
static inline bool corridor_build_geometry(corridor_scene_t *s) {
    const shz_vec3_t origin = shz_vec3_init(-CORRIDOR_HALF_WIDTH, 0.0f, 0.0f);
    const shz_vec3_t z_step = shz_vec3_init(0.0f, 0.0f, CORRIDOR_QUAD_Z);
    const shz_vec3_t y_step = shz_vec3_init(0.0f, CORRIDOR_WALL_ROW_Y, 0.0f);
    const shz_vec3_t x_step = shz_vec3_init(CORRIDOR_QUAD_X, 0.0f, 0.0f);
    const shz_vec3_t across_z = shz_vec3_init(0.0f, 0.0f, CORRIDOR_LENGTH);
    const uint32_t cols = CORRIDOR_SEGMENTS * CORRIDOR_QUADS_PER_SEG;
    uint32_t joint;
    uint32_t rib;
    uint32_t seg;

    s->built = true;
    s->vtx_count = 0u;
    s->quad_count = 0u;
    s->band_count = 0u;
    s->entry_count = 0u;
    for (seg = 0u; seg < CORRIDOR_SEGMENTS; seg++) {
        s->seg_lit[seg] = false;
    }
    corridor_add_grid(s, origin, z_step, y_step, cols, CORRIDOR_WALL_ROWS,
                      CORRIDOR_QUADS_PER_SEG, shz_vec3_init(1.0f, 0.0f, 0.0f),
                      CORRIDOR_MAT_STONE, 0u);
    corridor_add_grid(s, shz_vec3_init(CORRIDOR_HALF_WIDTH, 0.0f, 0.0f), z_step, y_step, cols,
                      CORRIDOR_WALL_ROWS, CORRIDOR_QUADS_PER_SEG,
                      shz_vec3_init(-1.0f, 0.0f, 0.0f), CORRIDOR_MAT_STONE, 0u);
    corridor_add_grid(s, origin, z_step, x_step, cols, CORRIDOR_ACROSS_QUADS,
                      CORRIDOR_QUADS_PER_SEG, shz_vec3_init(0.0f, 1.0f, 0.0f),
                      CORRIDOR_MAT_STONE, 0u);
    corridor_add_grid(s, shz_vec3_init(-CORRIDOR_HALF_WIDTH, CORRIDOR_HEIGHT, 0.0f), z_step,
                      x_step, cols, CORRIDOR_ACROSS_QUADS, CORRIDOR_QUADS_PER_SEG,
                      shz_vec3_init(0.0f, -1.0f, 0.0f), CORRIDOR_MAT_STONE, 0u);
    corridor_add_grid(s, origin, x_step, y_step, CORRIDOR_ACROSS_QUADS, CORRIDOR_END_ROWS,
                      CORRIDOR_ACROSS_QUADS, shz_vec3_init(0.0f, 0.0f, 1.0f),
                      CORRIDOR_MAT_STONE, 0u);
    corridor_add_grid(s, shz_vec3_add(origin, across_z), x_step, y_step,
                      CORRIDOR_ACROSS_QUADS, CORRIDOR_END_ROWS, CORRIDOR_ACROSS_QUADS,
                      shz_vec3_init(0.0f, 0.0f, -1.0f), CORRIDOR_MAT_STONE,
                      CORRIDOR_SEGMENTS - 1u);
    for (seg = 0u; seg < CORRIDOR_SEGMENTS; seg++) {
        for (rib = 0u; rib < CORRIDOR_RIB_PER_SEG; rib++) {
            static const float offsets[CORRIDOR_RIB_PER_SEG] = {
                CORRIDOR_RIB_OFFSET_1, CORRIDOR_RIB_OFFSET_2, CORRIDOR_RIB_OFFSET_3
            };
            const float zc = CORRIDOR_SEGMENT_LEN * (float)seg + offsets[rib];

            corridor_add_rib(s, zc, (uint8_t)seg);
        }
    }
    for (joint = 0u; joint <= CORRIDOR_SEGMENTS; joint++) {
        corridor_add_pillar(s, joint, true);
        corridor_add_pillar(s, joint, false);
    }
    corridor_add_door(s);
    corridor_index_segments(s);
    return s->built;
}

/* ---- Load-time upload and headers ---------------------------------------------------- */

/* Copy one texture into video memory. Returns false when it does not fit or is misaligned. */
static inline bool corridor_upload(pvr_ptr_t *dst, const corridor_tex_t *src, uint32_t *vram) {
    if (((uintptr_t)src->data & CORRIDOR_TEX_ALIGN_MASK) != 0u || src->bytes == 0u ||
        (src->bytes & CORRIDOR_TEX_ALIGN_MASK) != 0u) {
        return false;
    }
    *dst = pvr_mem_malloc(src->bytes);
    if (*dst == NULL) {
        return false;
    }
    pvr_txr_load(src->data, *dst, src->bytes);
    *vram += src->bytes;
    return true;
}

/*
 * The two-parameter header of one surface: the bump texture in both sets. The first set is
 * shown outside a shadow volume and carries the lantern's light word; the second is shown
 * inside one and carries the material's ambient word, so a surface in shadow keeps its relief.
 */
static inline void corridor_compile_opaque(pvr_poly_mod_hdr_t *hdr, const corridor_tex_t *bump,
                                           pvr_ptr_t bump_vram) {
    pvr_poly_cxt_t cxt;
    hacc_layer_depth_t depth = HACC_LAYER_DEPTH_SURFACE_INIT;

    pvr_poly_cxt_txr_mod(&cxt, PVR_LIST_OP_POLY,
                         bump->fmt, (int)bump->w, (int)bump->h, bump_vram, PVR_FILTER_NONE,
                         bump->fmt, (int)bump->w, (int)bump->h, bump_vram, PVR_FILTER_NONE);
    cxt.txr.env = PVR_TXRENV_DECAL;
    cxt.txr2.env = PVR_TXRENV_DECAL;
    cxt.txr.uv_clamp = PVR_UVCLAMP_NONE;
    cxt.txr2.uv_clamp = PVR_UVCLAMP_NONE;
    cxt.gen.culling = CORRIDOR_CULLING;
    cxt.gen.specular = true;
    hacc_layer_depth_apply(&cxt, &depth, true);
    pvr_poly_mod_compile(hdr, &cxt);
}

/*
 * The translucent header of one surface: its colour texture multiplied by the vertex colour,
 * then multiplied onto the colour buffer twice over: source times destination, plus
 * destination times source, so the result is 2 * src * dst. The doubling costs no extra
 * layer. It draws only where this surface is the nearest thing, and writes no depth.
 */
static inline void corridor_compile_tint(pvr_poly_hdr_t *hdr, const corridor_tex_t *tex,
                                         pvr_ptr_t vram) {
    pvr_poly_cxt_t cxt;
    hacc_layer_depth_t depth = HACC_LAYER_DEPTH_SURFACE_INIT;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, tex->fmt, (int)tex->w, (int)tex->h, vram,
                     PVR_FILTER_BILINEAR);
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.mipmap = tex->mipmap;
    cxt.txr.uv_clamp = PVR_UVCLAMP_NONE;
    cxt.gen.culling = CORRIDOR_CULLING;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = false;
    cxt.blend.src = PVR_BLEND_DESTCOLOR;
    cxt.blend.dst = PVR_BLEND_DESTCOLOR;
    hacc_layer_depth_apply(&cxt, &depth, false);
    pvr_poly_compile(hdr, &cxt);
}

/*
 * Set up the scene at load time, after pvr_init: upload the textures, build the geometry and
 * compile the four headers. Returns false when a texture does not fit, a buffer is too small
 * for the geometry, or a texture is misaligned. On failure, call corridor_scene_shutdown.
 * RAM: sizeof(corridor_scene_t), see the report. VRAM: s->vram_bytes.
 */
static inline bool corridor_scene_init(corridor_scene_t *s, const corridor_assets_t *a) {
    s->vram_bytes = 0u;
    s->tex_stone_bump = NULL;
    s->tex_stone_albedo = NULL;
    s->tex_wood_bump = NULL;
    s->tex_wood_albedo = NULL;
    s->tex_metal_bump = NULL;
    s->tex_white = NULL;
    if (!corridor_upload(&s->tex_stone_bump, &a->stone_bump, &s->vram_bytes) ||
        !corridor_upload(&s->tex_stone_albedo, &a->stone_albedo, &s->vram_bytes) ||
        !corridor_upload(&s->tex_wood_bump, &a->wood_bump, &s->vram_bytes) ||
        !corridor_upload(&s->tex_wood_albedo, &a->wood_albedo, &s->vram_bytes) ||
        !corridor_upload(&s->tex_metal_bump, &a->metal_bump, &s->vram_bytes) ||
        !corridor_upload(&s->tex_white, &a->white, &s->vram_bytes)) {
        return false;
    }
    if (!corridor_build_geometry(s)) {
        return false;
    }
    corridor_compile_opaque(&s->opaque_hdr[CORRIDOR_MAT_STONE], &a->stone_bump,
                            s->tex_stone_bump);
    corridor_compile_opaque(&s->opaque_hdr[CORRIDOR_MAT_METAL], &a->metal_bump,
                            s->tex_metal_bump);
    corridor_compile_opaque(&s->opaque_hdr[CORRIDOR_MAT_WOOD], &a->wood_bump,
                            s->tex_wood_bump);
    corridor_compile_opaque(&s->opaque_flat_hdr, &a->white, s->tex_white);
    corridor_compile_tint(&s->tint_hdr[CORRIDOR_MAT_STONE], &a->stone_albedo, s->tex_stone_albedo);
    corridor_compile_tint(&s->tint_hdr[CORRIDOR_MAT_METAL], &a->white, s->tex_white);
    corridor_compile_tint(&s->tint_hdr[CORRIDOR_MAT_WOOD], &a->wood_albedo, s->tex_wood_albedo);
    return true;
}

/* Free the scene's video memory. Safe after a failed init. */
static inline void corridor_scene_shutdown(corridor_scene_t *s) {
    if (s->tex_stone_bump) {
        pvr_mem_free(s->tex_stone_bump);
    }
    if (s->tex_stone_albedo) {
        pvr_mem_free(s->tex_stone_albedo);
    }
    if (s->tex_wood_bump) {
        pvr_mem_free(s->tex_wood_bump);
    }
    if (s->tex_wood_albedo) {
        pvr_mem_free(s->tex_wood_albedo);
    }
    if (s->tex_metal_bump) {
        pvr_mem_free(s->tex_metal_bump);
    }
    if (s->tex_white) {
        pvr_mem_free(s->tex_white);
    }
    s->tex_stone_bump = NULL;
    s->tex_stone_albedo = NULL;
    s->tex_wood_bump = NULL;
    s->tex_wood_albedo = NULL;
    s->tex_metal_bump = NULL;
    s->tex_white = NULL;
    s->vram_bytes = 0u;
}

/* ---- Per frame: projection, clipping, light words and the lists --------------------- */

/* Move every corridor vertex into view space, and project the ones inside every plane. */
static inline void corridor_transform_vertices(corridor_scene_t *s, const corridor_frame_t *f) {
    uint32_t i;

    for (i = 0u; i < s->vtx_count; i++) {
        corridor_vtx_t *v = &s->verts[i];

        v->view = shz_mat4x4_transform_point3(f->world_to_view, v->world);
        v->planes = corridor_plane_mask(v->view, f->view);
        if (v->planes == 0u) {
            s->scr[i] = corridor_project(f, v->view, v->world, v->u, v->v, v->material);
        }
    }
}

/* The quad status from the planes of its four corners (see CORRIDOR_QUAD_*). */
static inline uint32_t corridor_quad_status(const corridor_scene_t *s, const uint16_t *c) {
    const uint8_t p0 = s->verts[c[0]].planes;
    const uint8_t p1 = s->verts[c[1]].planes;
    const uint8_t p2 = s->verts[c[2]].planes;
    const uint8_t p3 = s->verts[c[3]].planes;

    if ((p0 & p1 & p2 & p3) != 0u) {
        return CORRIDOR_QUAD_DROP;
    }
    if ((p0 | p1 | p2 | p3) == 0u) {
        return CORRIDOR_QUAD_FULL;
    }
    return CORRIDOR_QUAD_CLIP;
}

/* Append a screen vertex for a clipped point. Returns its index in scr. */
static inline uint16_t corridor_add_clip_scr(corridor_scene_t *s, const corridor_frame_t *f,
                                             const corridor_clip_vtx_t *p, uint8_t material) {
    const uint32_t id = s->vtx_count + s->clip_count;

    s->scr[id] = corridor_project(f, p->view, p->world, p->u, p->v, material);
    s->clip_count++;
    return (uint16_t)id;
}

/*
 * A quad's four corners are stored in strip order (0, 1, 2, 3 zigzag). The clipper needs them
 * in order round the edge, which is 0, 1, 3, 2. The fan from corner 0 then has the same
 * winding as the strip.
 */
static const uint8_t CORRIDOR_QUAD_LOOP[4] = { 0u, 1u, 3u, 2u };

/*
 * Cut the quad c (four corners, in view space) by the five planes and add its pieces to the
 * triangle list as a fan. A quad that does not fit the buffers is dropped and counted.
 */
static inline void corridor_clip_quad(corridor_scene_t *s, const corridor_frame_t *f,
                                      uint32_t band_index, uint32_t quad, const uint16_t *c) {
    const uint8_t material = s->bands[band_index].material;
    corridor_clip_vtx_t buf_a[12];
    corridor_clip_vtx_t buf_b[12];
    corridor_clip_vtx_t *cur = buf_a;
    corridor_clip_vtx_t *nxt = buf_b;
    corridor_clip_vtx_t *swap;
    uint32_t n = 4u;
    uint32_t plane;
    uint32_t i;
    uint16_t ids[12];

    for (i = 0u; i < 4u; i++) {
        const corridor_vtx_t *src = &s->verts[c[CORRIDOR_QUAD_LOOP[i]]];

        cur[i].view.x = src->view.x;
        cur[i].view.y = src->view.y;
        cur[i].view.z = src->view.z;
        cur[i].world.x = src->world.x;
        cur[i].world.y = src->world.y;
        cur[i].world.z = src->world.z;
        cur[i].u = src->u;
        cur[i].v = src->v;
    }
    for (plane = 0u; plane < CORRIDOR_PLANE_COUNT && n > 0u; plane++) {
        n = corridor_clip_plane(cur, n, nxt, f->view, plane);
        swap = cur;
        cur = nxt;
        nxt = swap;
    }
    if (n < 3u) {
        return;
    }
    if (s->clip_count + n > CORRIDOR_CLIP_VTX_MAX ||
        s->tri_count + (n - 2u) > CORRIDOR_TRI_MAX) {
        s->dropped++;
        return;
    }
    for (i = 0u; i < n; i++) {
        ids[i] = corridor_add_clip_scr(s, f, &cur[i], material);
    }
    for (i = 1u; i + 1u < n; i++) {
        corridor_tri_t *t = &s->tris[s->tri_count];

        t->v[0] = ids[0];
        t->v[1] = ids[i];
        t->v[2] = ids[i + 1u];
        t->quad = (uint16_t)quad;
        t->material = material;
        s->tri_count++;
    }
}

/* Record a run of full quads k0 to k1 of a band as one strip of vertices. */
static inline void corridor_emit_run(corridor_scene_t *s, uint32_t band_index, uint32_t k0,
                                     uint32_t k1) {
    corridor_run_t *r;

    if (s->run_count >= CORRIDOR_RUN_MAX) {
        s->dropped++;
        return;
    }
    r = &s->runs[s->run_count];
    r->band = (uint16_t)band_index;
    r->pos = (uint16_t)(2u * k0);
    r->count = (uint8_t)(2u * (k1 - k0 + 1u) + 2u);
    r->material = s->bands[band_index].material;
    s->run_count++;
}

/*
 * Sort one band's quads into runs of full quads and cut quads. A run is a strip, so runs of
 * neighbouring full quads share their vertices.
 */
static inline void corridor_band_lists(corridor_scene_t *s, const corridor_frame_t *f,
                                       uint32_t band_index) {
    const corridor_band_t *band = &s->bands[band_index];
    const uint32_t quads = band->quad_count;
    bool in_run = false;
    uint32_t run_start = 0u;
    uint32_t k;

    for (k = 0u; k < quads; k++) {
        const uint16_t *c = &s->band_entries[band->vtx_first + 2u * k];
        const uint32_t status = corridor_quad_status(s, c);

        if (status == CORRIDOR_QUAD_FULL) {
            if (!in_run) {
                run_start = k;
                in_run = true;
            }
            continue;
        }
        if (in_run) {
            corridor_emit_run(s, band_index, run_start, k - 1u);
            in_run = false;
        }
        if (status == CORRIDOR_QUAD_CLIP) {
            corridor_clip_quad(s, f, band_index, band->quad_first + k, c);
        }
    }
    if (in_run) {
        corridor_emit_run(s, band_index, run_start, quads - 1u);
    }
}

/* Work out the list of runs and clipped triangles for this frame, for both passes. */
static inline void corridor_build_lists(corridor_scene_t *s, const corridor_frame_t *f) {
    uint32_t b;

    s->run_count = 0u;
    s->tri_count = 0u;
    s->clip_count = 0u;
    s->dropped = 0u;
    for (b = 0u; b < s->band_count; b++) {
        corridor_band_lists(s, f, b);
    }
}

/*
 * A diffuse word faded towards the ambient level. The chip shows (1 - wrap) + wrap * N.L,
 * times brightness. Full, the flat part is (1 - wrap) * bright and the N.L part wrap * bright.
 * Faded by fade (1 full, 0 gone), the flat part moves to the ambient level and the N.L part
 * scales by fade; the wrap and brightness that give those two parts are passed on.
 */
static inline uint32_t corridor_faded_word(const corridor_quad_t *q, shz_vec3_t dir, float wrap,
                                           float bright, float ambient, uint32_t ambient_word,
                                           float fade) {
    const float flat_full = (1.0f - wrap) * bright;
    const float flat = shz_lerpf(ambient, flat_full, fade);
    const float slope = wrap * bright * fade;
    const float total = flat + slope;

    if (total < CORRIDOR_FADE_MIN_LEVEL) {
        return ambient_word;
    }
    return hacc_bump_diffuse_word(&q->frame, dir, slope * shz_invf(total), total);
}

/*
 * The light word of one quad: the diffuse word, with the stone or metal settings, when
 * the quad is within the lantern's range and faces it, faded towards the ambient word
 * between CORRIDOR_LIGHT_FULL and CORRIDOR_LIGHT_RANGE. Otherwise the ambient word.
 */
static inline void corridor_light_quad(const corridor_frame_t *f, corridor_quad_t *q,
                                       uint8_t material) {
    const shz_vec3_t to_light = shz_vec3_sub(f->lantern, q->centre);
    const float d2 = shz_vec3_magnitude_sqr(to_light);
    const bool lit = d2 < CORRIDOR_LIGHT_RANGE_SQ &&
                     shz_vec3_dot(q->frame.n, to_light) > 0.0f;
    float inv_d;
    float fade;
    shz_vec3_t dir;

    if (!lit) {
        q->word = corridor_ambient_word(material);
        return;
    }
    inv_d = shz_inv_sqrtf(d2 + CORRIDOR_LIGHT_EPS);
    dir = shz_vec3_scale(to_light, inv_d);
    fade = 1.0f - shz_smoothstepf(d2 * inv_d, CORRIDOR_LIGHT_FULL, CORRIDOR_LIGHT_RANGE);
    if (material == CORRIDOR_MAT_METAL) {
        q->word = corridor_faded_word(q, dir, CORRIDOR_METAL_WRAP, CORRIDOR_METAL_BRIGHT,
                                      CORRIDOR_METAL_AMBIENT_LEVEL,
                                      CORRIDOR_METAL_AMBIENT_WORD, fade);
        return;
    }
    q->word = corridor_faded_word(q, dir, CORRIDOR_STONE_WRAP, CORRIDOR_STONE_BRIGHT,
                                  CORRIDOR_STONE_AMBIENT_LEVEL,
                                  CORRIDOR_STONE_AMBIENT_WORD, fade);
}

/* Give every quad of one segment its light word for this frame. */
static inline void corridor_light_segment(corridor_scene_t *s, const corridor_frame_t *f,
                                          uint32_t seg, bool lit) {
    uint32_t i;

    for (i = 0u; i < s->seg_count[seg]; i++) {
        const corridor_band_t *band = &s->bands[s->seg_bands[s->seg_first[seg] + i]];
        uint32_t k;

        for (k = 0u; k < band->quad_count; k++) {
            corridor_quad_t *q = &s->quads[band->quad_first + k];

            if (lit) {
                corridor_light_quad(f, q, band->material);
            } else {
                q->word = corridor_ambient_word(band->material);
            }
        }
    }
}

/*
 * Update the light words. A segment is worked out only while the lantern is within the
 * light range of it. When the lantern leaves a segment, that segment goes back to ambient.
 */
static inline void corridor_update_lights(corridor_scene_t *s, const corridor_frame_t *f) {
    uint32_t seg;

    for (seg = 0u; seg < CORRIDOR_SEGMENTS; seg++) {
        const float z_lo = CORRIDOR_SEGMENT_LEN * (float)seg;
        const float z_hi = z_lo + CORRIDOR_SEGMENT_LEN;
        const float lz = f->lantern.z;
        const bool in_range = (z_hi >= lz - CORRIDOR_LIGHT_RANGE) &&
                              (z_lo <= lz + CORRIDOR_LIGHT_RANGE);

        if (in_range) {
            corridor_light_segment(s, f, seg, true);
        } else if (s->seg_lit[seg]) {
            corridor_light_segment(s, f, seg, false);
        }
        s->seg_lit[seg] = in_range;
    }
}

/*
 * The per-frame work. Call it once a frame, before any list is opened. It fills the shared
 * screen-space array, the light words, and the lists both passes send.
 * Cost: one matrix transform and five plane tests for each corridor vertex; a projection and
 * a tint for each vertex inside the planes; the light word for each quad in range; the
 * clipping of the few quads that cross a plane.
 */
static inline void corridor_scene_update(corridor_scene_t *s, const corridor_frame_t *f) {
    if (!s->built) {
        return;
    }
    corridor_transform_vertices(s, f);
    corridor_update_lights(s, f);
    corridor_build_lists(s, f);
}

/*
 * The vertex of run r at position j: its screen vertex, and the quad whose light word it
 * carries. The word follows the strip's zigzag: a vertex on column c completes the triangles
 * of quad c - 1, and column 0 has no quad to its left, so it takes quad 0.
 */
static inline uint16_t corridor_run_vertex(const corridor_scene_t *s, const corridor_run_t *r,
                                           uint32_t j) {
    const corridor_band_t *band = &s->bands[r->band];

    return s->band_entries[band->vtx_first + r->pos + j];
}

static inline uint32_t corridor_run_word(const corridor_scene_t *s, const corridor_run_t *r,
                                         uint32_t j) {
    const corridor_band_t *band = &s->bands[r->band];
    const uint32_t column = ((uint32_t)r->pos + j) / 2u;
    const uint32_t local = (column >= 1u) ? (column - 1u) : 0u;

    return s->quads[band->quad_first + local].word;
}

/* The flag word of vertex j of a strip of count vertices: the last one ends the strip. */
static inline uint32_t corridor_strip_flags(uint32_t j, uint32_t count) {
    if (j + 1u == count) {
        return PVR_CMD_VERTEX_EOL;
    }
    return PVR_CMD_VERTEX;
}

/* Send one strip of the opaque pass, with its two-parameter vertices. */
static inline void corridor_send_run_opaque(const corridor_scene_t *s, const corridor_run_t *r) {
    pvr_vertex_tpcm_t v[CORRIDOR_RUN_VERTS_MAX] __attribute__((aligned(32)));
    const uint32_t ambient = corridor_ambient_word(r->material);
    uint32_t j;

    for (j = 0u; j < r->count; j++) {
        const corridor_scr_t *p = &s->scr[corridor_run_vertex(s, r, j)];

        v[j].flags = corridor_strip_flags(j, r->count);
        v[j].x = p->x;
        v[j].y = p->y;
        v[j].z = p->z;
        v[j].u0 = p->u;
        v[j].v0 = p->v;
        v[j].argb0 = HACC_COL_BLACK;
        v[j].oargb0 = corridor_run_word(s, r, j);
        v[j].u1 = p->u;
        v[j].v1 = p->v;
        v[j].argb1 = HACC_COL_BLACK;
        v[j].oargb1 = ambient;
        v[j].d1 = 0u;
        v[j].d2 = 0u;
        v[j].d3 = 0u;
        v[j].d4 = 0u;
    }
    sh4der_sqsend_bytes_run(v, (size_t)r->count * sizeof(pvr_vertex_tpcm_t));
}

/* Send one clipped triangle of the opaque pass. */
static inline void corridor_send_tri_opaque(const corridor_scene_t *s, const corridor_tri_t *t) {
    pvr_vertex_tpcm_t v[3] __attribute__((aligned(32)));
    uint32_t j;
    const uint32_t word = s->quads[t->quad].word;
    const uint32_t ambient = corridor_ambient_word(t->material);

    for (j = 0u; j < 3u; j++) {
        const corridor_scr_t *p = &s->scr[t->v[j]];

        v[j].flags = corridor_strip_flags(j, 3u);
        v[j].x = p->x;
        v[j].y = p->y;
        v[j].z = p->z;
        v[j].u0 = p->u;
        v[j].v0 = p->v;
        v[j].argb0 = HACC_COL_BLACK;
        v[j].oargb0 = word;
        v[j].u1 = p->u;
        v[j].v1 = p->v;
        v[j].argb1 = HACC_COL_BLACK;
        v[j].oargb1 = ambient;
        v[j].d1 = 0u;
        v[j].d2 = 0u;
        v[j].d3 = 0u;
        v[j].d4 = 0u;
    }
    sh4der_sqsend_bytes_run(v, sizeof(v));
}

/*
 * Draw the opaque pass: the corridor's surfaces, two-parameter. Call inside
 * pvr_list_begin(PVR_LIST_OP_POLY). For each material it sends one header and then its
 * strips and clipped triangles. With flat set, every surface uses the white texture in place
 * of its bump texture, a check that shows the geometry and the tint without the bump.
 * Cost: the store-queue copy of each sent vertex, 64 bytes each.
 */
static inline void corridor_scene_draw_opaque(const corridor_scene_t *s, bool flat) {
    uint32_t m;
    uint32_t i;

    if (!s->built) {
        return;
    }
    for (m = 0u; m < CORRIDOR_MATERIALS; m++) {
        const pvr_poly_mod_hdr_t *hdr = flat ? &s->opaque_flat_hdr : &s->opaque_hdr[m];

        sh4der_sqsend_bytes_run(hdr, sizeof(*hdr));
        for (i = 0u; i < s->run_count; i++) {
            if (s->runs[i].material == m) {
                corridor_send_run_opaque(s, &s->runs[i]);
            }
        }
        for (i = 0u; i < s->tri_count; i++) {
            if (s->tris[i].material == m) {
                corridor_send_tri_opaque(s, &s->tris[i]);
            }
        }
    }
}

/* Send one strip of the translucent pass: tinted, 32-byte vertices. */
static inline void corridor_send_run_tint(const corridor_scene_t *s, const corridor_run_t *r) {
    pvr_vertex_t v[CORRIDOR_RUN_VERTS_MAX] __attribute__((aligned(32)));
    uint32_t j;

    for (j = 0u; j < r->count; j++) {
        const corridor_scr_t *p = &s->scr[corridor_run_vertex(s, r, j)];

        v[j].flags = corridor_strip_flags(j, r->count);
        v[j].x = p->x;
        v[j].y = p->y;
        v[j].z = p->z * CORRIDOR_TINT_DEPTH_BIAS;
        v[j].u = p->u;
        v[j].v = p->v;
        v[j].argb = p->argb;
        v[j].oargb = 0u;
    }
    sh4der_sqsend_bytes_run(v, (size_t)r->count * sizeof(pvr_vertex_t));
}

/* Send one clipped triangle of the translucent pass. */
static inline void corridor_send_tri_tint(const corridor_scene_t *s, const corridor_tri_t *t) {
    pvr_vertex_t v[3] __attribute__((aligned(32)));
    uint32_t j;

    for (j = 0u; j < 3u; j++) {
        const corridor_scr_t *p = &s->scr[t->v[j]];

        v[j].flags = corridor_strip_flags(j, 3u);
        v[j].x = p->x;
        v[j].y = p->y;
        v[j].z = p->z * CORRIDOR_TINT_DEPTH_BIAS;
        v[j].u = p->u;
        v[j].v = p->v;
        v[j].argb = p->argb;
        v[j].oargb = 0u;
    }
    sh4der_sqsend_bytes_run(v, sizeof(v));
}

/*
 * Draw the translucent pass: the same triangles, multiplied onto the colour buffer by their
 * colour texture and tint. Call inside pvr_list_begin(PVR_LIST_TR_POLY), after the opaque
 * pass, with the list kept in submission order. Cost: the store-queue copy of each sent
 * vertex, 32 bytes each.
 */
static inline void corridor_scene_draw_translucent(const corridor_scene_t *s) {
    uint32_t m;
    uint32_t i;

    if (!s->built) {
        return;
    }
    for (m = 0u; m < CORRIDOR_MATERIALS; m++) {
        sh4der_sqsend_bytes_run(&s->tint_hdr[m], sizeof(s->tint_hdr[m]));
        for (i = 0u; i < s->run_count; i++) {
            if (s->runs[i].material == m) {
                corridor_send_run_tint(s, &s->runs[i]);
            }
        }
        for (i = 0u; i < s->tri_count; i++) {
            if (s->tris[i].material == m) {
                corridor_send_tri_tint(s, &s->tris[i]);
            }
        }
    }
}

#endif /* HACC_EXAMPLE_CORRIDOR_SCENE_H */
