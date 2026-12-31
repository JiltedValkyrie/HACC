/*
 * HACC Example: plain views of the corridor demo's baked data.
 *
 * File: examples/corridor_shadow/corridor_assets.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * Needs corridor_baked.h (made by tools/bake_corridor.py) on the include path. Every view is
 * a struct of counts and pointers into the baked arrays. Nothing is copied or allocated, and
 * a view costs a few words of stack.
 */

#ifndef HACC_EXAMPLE_CORRIDOR_ASSETS_H
#define HACC_EXAMPLE_CORRIDOR_ASSETS_H

#include <stdint.h>
#include "corridor_baked.h"

#if defined(CORRIDOR_STAGE) && CORRIDOR_STAGE > CORRIDOR_BAKED_STAGE
#error "corridor_baked.h holds fewer stages than CORRIDOR_STAGE asks for. Bake it again."
#endif

/*
 * A shadow hull. positions holds three floats a vertex. triangles holds three indices a
 * triangle. edges holds four values an edge: its two vertices, then the two triangles that
 * share it. A silhouette search walks edges and needs no other lookup.
 */
typedef struct corridor_hull {
    uint32_t vertex_count;
    uint32_t tri_count;
    uint32_t edge_count;
    const float *positions;
    const uint16_t *triangles;
    const uint16_t *edges;
} corridor_hull_t;

/* The shadow cage of the lantern: four posts, the roof and the base. */
static inline corridor_hull_t corridor_hull_cage(void) {
    corridor_hull_t hull;

    hull.vertex_count = CORRIDOR_HULL_CAGE_VERTS;
    hull.tri_count = CORRIDOR_HULL_CAGE_TRIS;
    hull.edge_count = CORRIDOR_HULL_CAGE_EDGES;
    hull.positions = corridor_hull_cage_positions;
    hull.triangles = corridor_hull_cage_triangles;
    hull.edges = corridor_hull_cage_edges;
    return hull;
}

/*
 * A visible part: one rigid piece of the model. words holds eight u32 words a vertex: the
 * strip flags (0xe0000000 for a strip vertex, 0xf0000000 for the last of a strip), x, y, z,
 * u, v (f32 bit patterns), the colour, and the offset colour. normals holds three floats a
 * vertex, in the same order. groups holds three u32 a group: group number, first vertex and
 * vertex count. pivot is the point the part turns about, in the body's export frame.
 */
typedef struct corridor_part {
    uint32_t vertex_count;
    uint32_t group_count;
    const uint32_t *words;
    const float *normals;
    const uint32_t *groups;
    const float *pivot;
} corridor_part_t;

/* The lantern's light: where it sits in the body's frame, its colour and its size. */
typedef struct corridor_light {
    const float *position;
    const float *colour;
    float watts;
    float radius;
} corridor_light_t;

/* The lantern's point light, as the manifest gives it. */
static inline corridor_light_t corridor_lantern_light(void) {
    corridor_light_t light;

    light.position = corridor_lantern_light_position;
    light.colour = corridor_lantern_light_colour;
    light.watts = CORRIDOR_LANTERN_LIGHT_WATTS;
    light.radius = CORRIDOR_LANTERN_LIGHT_RADIUS;
    return light;
}

#if CORRIDOR_BAKED_STAGE >= 2

/* A texture as the PVR reads it. data holds the bytes pvr_txr_load copies: for a VQ texture
   the codebook first, then the index bytes. bytes is the length of that copy. */
typedef struct corridor_texture {
    uint32_t width;
    uint32_t height;
    uint32_t fmt;
    uint32_t bytes;
    uint32_t vq;
    const uint16_t *data;
} corridor_texture_t;

/* Body hull: the torso, with the head. One closed hull. */
static inline corridor_hull_t corridor_hull_torso(void) {
    corridor_hull_t hull;

    hull.vertex_count = CORRIDOR_HULL_TORSO_VERTS;
    hull.tri_count = CORRIDOR_HULL_TORSO_TRIS;
    hull.edge_count = CORRIDOR_HULL_TORSO_EDGES;
    hull.positions = corridor_hull_torso_positions;
    hull.triangles = corridor_hull_torso_triangles;
    hull.edges = corridor_hull_torso_edges;
    return hull;
}

#ifdef CORRIDOR_HULL_PROXY_BODY_VERTS
/* The body's shadow proxy: one closed hull inset inside the whole skin, in the body's frame. */
static inline corridor_hull_t corridor_hull_proxy_body(void) {
    corridor_hull_t hull;

    hull.vertex_count = CORRIDOR_HULL_PROXY_BODY_VERTS;
    hull.tri_count = CORRIDOR_HULL_PROXY_BODY_TRIS;
    hull.edge_count = CORRIDOR_HULL_PROXY_BODY_EDGES;
    hull.positions = corridor_hull_proxy_body_positions;
    hull.triangles = corridor_hull_proxy_body_triangles;
    hull.edges = corridor_hull_proxy_body_edges;
    return hull;
}
#endif

/* Body hull: the left half of the hood. */
static inline corridor_hull_t corridor_hull_hood_left(void) {
    corridor_hull_t hull;

    hull.vertex_count = CORRIDOR_HULL_HOOD_LEFT_VERTS;
    hull.tri_count = CORRIDOR_HULL_HOOD_LEFT_TRIS;
    hull.edge_count = CORRIDOR_HULL_HOOD_LEFT_EDGES;
    hull.positions = corridor_hull_hood_left_positions;
    hull.triangles = corridor_hull_hood_left_triangles;
    hull.edges = corridor_hull_hood_left_edges;
    return hull;
}

/* Body hull: the right half of the hood. */
static inline corridor_hull_t corridor_hull_hood_right(void) {
    corridor_hull_t hull;

    hull.vertex_count = CORRIDOR_HULL_HOOD_RIGHT_VERTS;
    hull.tri_count = CORRIDOR_HULL_HOOD_RIGHT_TRIS;
    hull.edge_count = CORRIDOR_HULL_HOOD_RIGHT_EDGES;
    hull.positions = corridor_hull_hood_right_positions;
    hull.triangles = corridor_hull_hood_right_triangles;
    hull.edges = corridor_hull_hood_right_edges;
    return hull;
}

/* Body hull: the arm that holds the lantern, upper half (to the elbow). */
static inline corridor_hull_t corridor_hull_lantern_upper_arm(void) {
    corridor_hull_t hull;

    hull.vertex_count = CORRIDOR_HULL_LANTERN_UPPER_ARM_VERTS;
    hull.tri_count = CORRIDOR_HULL_LANTERN_UPPER_ARM_TRIS;
    hull.edge_count = CORRIDOR_HULL_LANTERN_UPPER_ARM_EDGES;
    hull.positions = corridor_hull_lantern_upper_arm_positions;
    hull.triangles = corridor_hull_lantern_upper_arm_triangles;
    hull.edges = corridor_hull_lantern_upper_arm_edges;
    return hull;
}

/* Body hull: the arm that holds the lantern, forearm and hand. */
static inline corridor_hull_t corridor_hull_lantern_forearm(void) {
    corridor_hull_t hull;

    hull.vertex_count = CORRIDOR_HULL_LANTERN_FOREARM_VERTS;
    hull.tri_count = CORRIDOR_HULL_LANTERN_FOREARM_TRIS;
    hull.edge_count = CORRIDOR_HULL_LANTERN_FOREARM_EDGES;
    hull.positions = corridor_hull_lantern_forearm_positions;
    hull.triangles = corridor_hull_lantern_forearm_triangles;
    hull.edges = corridor_hull_lantern_forearm_edges;
    return hull;
}

/* Body hull: the other arm, upper half (to the elbow). */
static inline corridor_hull_t corridor_hull_other_upper_arm(void) {
    corridor_hull_t hull;

    hull.vertex_count = CORRIDOR_HULL_OTHER_UPPER_ARM_VERTS;
    hull.tri_count = CORRIDOR_HULL_OTHER_UPPER_ARM_TRIS;
    hull.edge_count = CORRIDOR_HULL_OTHER_UPPER_ARM_EDGES;
    hull.positions = corridor_hull_other_upper_arm_positions;
    hull.triangles = corridor_hull_other_upper_arm_triangles;
    hull.edges = corridor_hull_other_upper_arm_edges;
    return hull;
}

/* Body hull: the other arm, forearm and hand. */
static inline corridor_hull_t corridor_hull_other_forearm(void) {
    corridor_hull_t hull;

    hull.vertex_count = CORRIDOR_HULL_OTHER_FOREARM_VERTS;
    hull.tri_count = CORRIDOR_HULL_OTHER_FOREARM_TRIS;
    hull.edge_count = CORRIDOR_HULL_OTHER_FOREARM_EDGES;
    hull.positions = corridor_hull_other_forearm_positions;
    hull.triangles = corridor_hull_other_forearm_triangles;
    hull.edges = corridor_hull_other_forearm_edges;
    return hull;
}

/* The body with its hood: vertices, normals, groups and pivot. */
static inline corridor_part_t corridor_part_body_view(void) {
    corridor_part_t part;

    part.vertex_count = CORRIDOR_PART_BODY_VERTS;
    part.group_count = CORRIDOR_PART_BODY_GROUPS;
    part.words = corridor_part_body_words;
    part.normals = corridor_part_body_normals;
    part.groups = corridor_part_body_groups;
    part.pivot = corridor_part_body_pivot;
    return part;
}

/* The hood, drawn with its own texture. */
static inline corridor_part_t corridor_part_hood_view(void) {
    corridor_part_t part;

    part.vertex_count = CORRIDOR_PART_HOOD_VERTS;
    part.group_count = CORRIDOR_PART_HOOD_GROUPS;
    part.words = corridor_part_hood_words;
    part.normals = corridor_part_hood_normals;
    part.groups = corridor_part_hood_groups;
    part.pivot = corridor_part_hood_pivot;
    return part;
}

/* The lantern frame: four corner posts, the roof and the base. */
static inline corridor_part_t corridor_part_lamp_frame_view(void) {
    corridor_part_t part;

    part.vertex_count = CORRIDOR_PART_LAMP_FRAME_VERTS;
    part.group_count = CORRIDOR_PART_LAMP_FRAME_GROUPS;
    part.words = corridor_part_lamp_frame_words;
    part.normals = corridor_part_lamp_frame_normals;
    part.groups = corridor_part_lamp_frame_groups;
    part.pivot = corridor_part_lamp_frame_pivot;
    return part;
}

/* The four lantern panes. */
static inline corridor_part_t corridor_part_lamp_glass_view(void) {
    corridor_part_t part;

    part.vertex_count = CORRIDOR_PART_LAMP_GLASS_VERTS;
    part.group_count = CORRIDOR_PART_LAMP_GLASS_GROUPS;
    part.words = corridor_part_lamp_glass_words;
    part.normals = corridor_part_lamp_glass_normals;
    part.groups = corridor_part_lamp_glass_groups;
    part.pivot = corridor_part_lamp_glass_pivot;
    return part;
}

/* The body's colour texture, 512 x 512, VQ. */
static inline corridor_texture_t corridor_texture_body(void) {
    corridor_texture_t tex;

    tex.width = CORRIDOR_TEX_BODY_W;
    tex.height = CORRIDOR_TEX_BODY_H;
    tex.fmt = CORRIDOR_TEX_BODY_FMT;
    tex.bytes = CORRIDOR_TEX_BODY_BYTES;
    tex.vq = CORRIDOR_TEX_BODY_VQ;
    tex.data = corridor_tex_body;
    return tex;
}

/* The hood's colour texture, 256 x 256, VQ. */
static inline corridor_texture_t corridor_texture_hood(void) {
    corridor_texture_t tex;

    tex.width = CORRIDOR_TEX_HOOD_W;
    tex.height = CORRIDOR_TEX_HOOD_H;
    tex.fmt = CORRIDOR_TEX_HOOD_FMT;
    tex.bytes = CORRIDOR_TEX_HOOD_BYTES;
    tex.vq = CORRIDOR_TEX_HOOD_VQ;
    tex.data = corridor_tex_hood;
    return tex;
}

/* The lantern frame's colour texture, 256 x 256, VQ. */
static inline corridor_texture_t corridor_texture_lamp_frame(void) {
    corridor_texture_t tex;

    tex.width = CORRIDOR_TEX_LAMP_FRAME_W;
    tex.height = CORRIDOR_TEX_LAMP_FRAME_H;
    tex.fmt = CORRIDOR_TEX_LAMP_FRAME_FMT;
    tex.bytes = CORRIDOR_TEX_LAMP_FRAME_BYTES;
    tex.vq = CORRIDOR_TEX_LAMP_FRAME_VQ;
    tex.data = corridor_tex_lamp_frame;
    return tex;
}

/* The body's bump texture, for the second send. */
static inline corridor_texture_t corridor_texture_body_normal(void) {
    corridor_texture_t tex;

    tex.width = CORRIDOR_TEX_BODY_NORMAL_W;
    tex.height = CORRIDOR_TEX_BODY_NORMAL_H;
    tex.fmt = CORRIDOR_TEX_BODY_NORMAL_FMT;
    tex.bytes = CORRIDOR_TEX_BODY_NORMAL_BYTES;
    tex.vq = CORRIDOR_TEX_BODY_NORMAL_VQ;
    tex.data = corridor_tex_body_normal;
    return tex;
}

/* The hood's bump texture, 128 x 128, for the second send. */
static inline corridor_texture_t corridor_texture_hood_normal(void) {
    corridor_texture_t tex;

    tex.width = CORRIDOR_TEX_HOOD_NORMAL_W;
    tex.height = CORRIDOR_TEX_HOOD_NORMAL_H;
    tex.fmt = CORRIDOR_TEX_HOOD_NORMAL_FMT;
    tex.bytes = CORRIDOR_TEX_HOOD_NORMAL_BYTES;
    tex.vq = CORRIDOR_TEX_HOOD_NORMAL_VQ;
    tex.data = corridor_tex_hood_normal;
    return tex;
}

/* The lamp glass's colour texture, 64 x 64, ARGB4444 (the glass panes). */
static inline corridor_texture_t corridor_texture_glass_tinted(void) {
    corridor_texture_t tex;

    tex.width = CORRIDOR_TEX_GLASS_TINTED_W;
    tex.height = CORRIDOR_TEX_GLASS_TINTED_H;
    tex.fmt = CORRIDOR_TEX_GLASS_TINTED_FMT;
    tex.bytes = CORRIDOR_TEX_GLASS_TINTED_BYTES;
    tex.vq = CORRIDOR_TEX_GLASS_TINTED_VQ;
    tex.data = corridor_tex_glass_tinted;
    return tex;
}

/* The red eye's texture, 32 x 32, ARGB4444. */
static inline corridor_texture_t corridor_texture_eye_glow(void) {
    corridor_texture_t tex;

    tex.width = CORRIDOR_TEX_EYE_GLOW_W;
    tex.height = CORRIDOR_TEX_EYE_GLOW_H;
    tex.fmt = CORRIDOR_TEX_EYE_GLOW_FMT;
    tex.bytes = CORRIDOR_TEX_EYE_GLOW_BYTES;
    tex.vq = CORRIDOR_TEX_EYE_GLOW_VQ;
    tex.data = corridor_tex_eye_glow;
    return tex;
}

#endif /* CORRIDOR_BAKED_STAGE >= 2 */

#endif /* HACC_EXAMPLE_CORRIDOR_ASSETS_H */
