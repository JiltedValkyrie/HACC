/* HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 * Material blend probe: spinning brick cube geometry, PBR setup, sheen lookup, and pose.
 */
#ifndef HACC_PROBE_MATERIAL_BLEND_SCENE_H
#define HACC_PROBE_MATERIAL_BLEND_SCENE_H

#include <kos.h>
#include <sh4zam/shz_sh4zam.h>
#include <stdbool.h>
#include <stdint.h>
#include "sh4der_sqsend.h"
#include "ksma_mesh.h"
#include "ksma_mesh_ram.h"
#include "hacc/effects/material/pbr_material.h"
#include "hacc/hybrid/bump_light_word.h"
#include "blend_baked.h"

#define SCENE_CUBE_HALF 0.68f
#define SCENE_CUBE_Z 4.2f
#define SCENE_FACE_GRID_SIDE 3u
#define SCENE_CUBE_FACE_VERTICES (SCENE_FACE_GRID_SIDE * SCENE_FACE_GRID_SIDE)
#define SCENE_CUBE_FACE_COUNT 6u
#define SCENE_CUBE_VERTEX_COUNT (SCENE_CUBE_FACE_VERTICES * SCENE_CUBE_FACE_COUNT)
#define SCENE_CUBE_STRIPS_PER_FACE 2u
#define SCENE_STRIP_VERTICES 6u
#define SCENE_STRIP_WORDS_PER_ROW (SCENE_STRIP_VERTICES + 1u)
#define SCENE_STRIP_WORDS_PER_FACE (SCENE_CUBE_STRIPS_PER_FACE * SCENE_STRIP_WORDS_PER_ROW)
#define SCENE_CUBE_STRIP_WORDS (SCENE_CUBE_FACE_COUNT * SCENE_STRIP_WORDS_PER_FACE)
#define SCENE_SEND_PER_FACE (SCENE_CUBE_STRIPS_PER_FACE * SCENE_STRIP_VERTICES)
#define SCENE_SEND_COUNT (SCENE_CUBE_FACE_COUNT * SCENE_SEND_PER_FACE)
#define SCENE_BUFFER_BLOCKS (2u * (SCENE_SEND_COUNT + 1u))
#define SCENE_GRID_STEP 0.5f

#define SCENE_VIEW_FOCAL 520.0f
#define SCENE_VIEW_CENTER_X 320.0f
#define SCENE_VIEW_CENTER_Y 240.0f
#define SCENE_VIEW_GUARD_BAND 1.5f
#define SCENE_VIEW_NEAR_Z 0.5f
#define SCENE_VIEW_FAR_Z 100.0f
#define SCENE_WORLD_X (-0.1615f)
#define SCENE_WORLD_Y 0.1212f

#define SCENE_WRAP HACC_PBR_WRAP_BRICK
#define SCENE_LIGHT_X 0.45f
#define SCENE_LIGHT_Y 0.7f
#define SCENE_LIGHT_Z (-0.55f)
#define SCENE_LIGHT_BRIGHTNESS 1.0f
#define SCENE_OBJECT_TILT 0.61f

#define SCENE_SHEEN_UV_CENTER 0.5f
#define SCENE_SHEEN_UV_SCALE 0.495f
#define SCENE_SHEEN_UV_MAX 0.9999f
#define SCENE_SHEEN_SHIFT 2u
#define SCENE_SHEEN_MASK 0x003f3f3fu

/* Tangent-space basis for one cube face in object space. */
typedef struct scene_face_axes {
    float normal[3];
    float u_axis[3];
    float v_axis[3];
} scene_face_axes_t;

static const scene_face_axes_t scene_faces[SCENE_CUBE_FACE_COUNT] = {
    { { 0.0f, 0.0f, -1.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, -1.0f, 0.0f } },
    { { 0.0f, 0.0f, 1.0f }, { -1.0f, 0.0f, 0.0f }, { 0.0f, -1.0f, 0.0f } },
    { { 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, -1.0f, 0.0f } },
    { { -1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, -1.0f }, { 0.0f, -1.0f, 0.0f } },
    { { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, -1.0f } },
    { { 0.0f, -1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } }
};

static const hacc_pbr_texture_src_t scene_brick_albedo = {
    pbr_brick_128_albedo,
    PBR_BRICK_128_ALBEDO_BYTES,
    PBR_BRICK_128_ALBEDO_FMT,
    PBR_BRICK_128_ALBEDO_W,
    PBR_BRICK_128_ALBEDO_H,
    PVR_FILTER_BILINEAR,
    PBR_BRICK_128_ALBEDO_MIPS != 0
};

static const hacc_pbr_texture_src_t scene_brick_bump = {
    pbr_brick_128_bump,
    PBR_BRICK_128_BUMP_BYTES,
    PBR_BRICK_128_BUMP_FMT,
    PBR_BRICK_128_BUMP_W,
    PBR_BRICK_128_BUMP_H,
    PVR_FILTER_NONE,
    PBR_BRICK_128_BUMP_MIPS != 0
};

_Alignas(32) static ksma_mesh_vtx_t scene_vertices_data[SCENE_CUBE_VERTEX_COUNT];
static uint16_t scene_strip_data[SCENE_CUBE_STRIP_WORDS];
static ksma_mesh_t scene_mesh;
_Alignas(32) static ksma_mesh_vtx_t ordered_vertices[SCENE_SEND_COUNT];
static uint16_t ordered_strips[SCENE_CUBE_STRIP_WORDS];
static ksma_mesh_view_t scene_view;
static hacc_pbr_material_t scene_material;
static hacc_pbr_mesh_t scene_dressed;
static hacc_bump_frame_t scene_frames[SCENE_SEND_COUNT];
static uint32_t scene_words[SCENE_SEND_COUNT];
_Alignas(32) static ksma_meshr_blk_t scene_streams[SCENE_BUFFER_BLOCKS];
static bool scene_ready;

static inline shz_vec3_t scene_vec3_from_array(const float *v) {
    return shz_vec3_init(v[0], v[1], v[2]);
}

/* Sample the decoded studio reflection map at clamped UVs, scaled to 0.25 intensity. */
static inline uint32_t scene_sheen_color(float u, float v) {
    const float cu = shz_clampf(u, 0.0f, SCENE_SHEEN_UV_MAX);
    const float cv = shz_clampf(v, 0.0f, SCENE_SHEEN_UV_MAX);
    const uint32_t x = (uint32_t)(cu * (float)PBR_STUDIO_128_ALBEDO_W);
    const uint32_t y = (uint32_t)(cv * (float)PBR_STUDIO_128_ALBEDO_H);
    const uint32_t rgb = studio_rgb[y * PBR_STUDIO_128_ALBEDO_W + x];
    return (rgb >> SCENE_SHEEN_SHIFT) & SCENE_SHEEN_MASK;
}

/* Return the normalized fixed directional light in world space. */
static inline shz_vec3_t scene_world_light(void) {
    return shz_vec3_normalize_safe(
        shz_vec3_init(SCENE_LIGHT_X, SCENE_LIGHT_Y, SCENE_LIGHT_Z));
}

/* Bring the fixed world light into the cube's rotated local frame. */
static inline shz_vec3_t scene_local_light(float angle) {
    const shz_vec3_t world = scene_world_light();
    shz_xmtrx_init_rotation_x(-angle * SCENE_OBJECT_TILT);
    shz_xmtrx_rotate_y(-angle);
    return shz_xmtrx_transform_vec3(world);
}

static inline void scene_put_vertex(ksma_mesh_vtx_t *dst,
                                    shz_vec3_t pos,
                                    float u,
                                    float v) {
    dst->x = pos.x;
    dst->y = pos.y;
    dst->z = pos.z;
    dst->u = u;
    dst->v = v;
    dst->argb = HACC_COL_WHITE;
    dst->cmd = 0u;
    dst->spare = 0u;
}

/* Populate the 3x3 vertex grid for one cube face. */
static inline void scene_build_face_vertices(uint32_t face) {
    const scene_face_axes_t *axes = &scene_faces[face];
    const shz_vec3_t n = scene_vec3_from_array(axes->normal);
    const shz_vec3_t u_axis = scene_vec3_from_array(axes->u_axis);
    const shz_vec3_t v_axis = scene_vec3_from_array(axes->v_axis);
    const uint32_t base = face * SCENE_CUBE_FACE_VERTICES;

    for (uint32_t row = 0u; row < SCENE_FACE_GRID_SIDE; ++row) {
        const float v = (float)row * SCENE_GRID_STEP;
        const float down = 2.0f * v - 1.0f;
        const shz_vec3_t row_pos = shz_vec3_add(n, shz_vec3_scale(v_axis, down));
        for (uint32_t col = 0u; col < SCENE_FACE_GRID_SIDE; ++col) {
            const float u = (float)col * SCENE_GRID_STEP;
            const float across = 2.0f * u - 1.0f;
            const shz_vec3_t pos = shz_vec3_scale(
                shz_vec3_add(row_pos, shz_vec3_scale(u_axis, across)),
                SCENE_CUBE_HALF);
            const uint32_t at = base + row * SCENE_FACE_GRID_SIDE + col;
            scene_put_vertex(&scene_vertices_data[at], pos, u, v);
        }
    }
}

/* Populate two six-vertex triangle strips and matching bump frames for one cube face. */
static inline void scene_build_face_strips(uint32_t face) {
    const scene_face_axes_t *axes = &scene_faces[face];
    const uint32_t base = face * SCENE_CUBE_FACE_VERTICES;
    const hacc_bump_frame_t frame = hacc_bump_frame_make(
        scene_vec3_from_array(axes->u_axis),
        scene_vec3_from_array(axes->v_axis),
        scene_vec3_from_array(axes->normal));
    uint16_t *strip = &scene_strip_data[face * SCENE_STRIP_WORDS_PER_FACE];

    for (uint32_t row_strip = 0u; row_strip < SCENE_CUBE_STRIPS_PER_FACE; ++row_strip) {
        uint16_t *row = &strip[row_strip * SCENE_STRIP_WORDS_PER_ROW];
        const uint32_t top = row_strip * SCENE_FACE_GRID_SIDE;
        const uint32_t bottom = top + SCENE_FACE_GRID_SIDE;
        const uint32_t sent = face * SCENE_SEND_PER_FACE + row_strip * SCENE_STRIP_VERTICES;

        row[0] = (uint16_t)SCENE_STRIP_VERTICES;
        row[1] = (uint16_t)(base + top);
        row[2] = (uint16_t)(base + bottom);
        row[3] = (uint16_t)(base + top + 1u);
        row[4] = (uint16_t)(base + bottom + 1u);
        row[5] = (uint16_t)(base + top + 2u);
        row[6] = (uint16_t)(base + bottom + 2u);
        for (uint32_t vertex = 0u; vertex < SCENE_STRIP_VERTICES; ++vertex) {
            scene_frames[sent + vertex] = frame;
        }
    }
}

/* Build cube strips and bake ksma_mesh_t using the initialized PBR layer 0 header. */
static inline bool scene_build_mesh(void) {
    for (uint32_t face = 0u; face < SCENE_CUBE_FACE_COUNT; ++face) {
        scene_build_face_vertices(face);
        scene_build_face_strips(face);
    }
    const ksma_mesh_src_t source = {
        .vtx = scene_vertices_data,
        .vtx_count = SCENE_CUBE_VERTEX_COUNT,
        .strips = scene_strip_data,
        .strips_len = SCENE_CUBE_STRIP_WORDS
    };
    return ksma_mesh_bake(&scene_mesh, ordered_vertices, SCENE_SEND_COUNT,
                          ordered_strips, SCENE_CUBE_STRIP_WORDS, &source,
                          KSMA_MESH_STRIPS, &scene_material.layers[0].hdr)
           && scene_mesh.send_count == SCENE_SEND_COUNT;
}

static inline bool scene_init_material(void) {
    hacc_pbr_material_def_t def;
    hacc_pbr_def_surface(&def, &scene_brick_albedo, &scene_brick_bump, PVR_CULLING_CW);
    return hacc_pbr_material_init(&scene_material, &def);
}

static inline void scene_set_view(void) {
    scene_view.sx = SCENE_VIEW_FOCAL;
    scene_view.sy = SCENE_VIEW_FOCAL;
    scene_view.cx = SCENE_VIEW_CENTER_X;
    scene_view.cy = SCENE_VIEW_CENTER_Y;
    scene_view.zs = 1.0f;
    scene_view.oargb = 0u;
    scene_view.clip.kx = SCENE_VIEW_CENTER_X / SCENE_VIEW_FOCAL;
    scene_view.clip.ky = SCENE_VIEW_CENTER_Y / SCENE_VIEW_FOCAL;
    scene_view.clip.gkx = SCENE_VIEW_GUARD_BAND;
    scene_view.clip.gky = SCENE_VIEW_GUARD_BAND;
    scene_view.clip.near_z = SCENE_VIEW_NEAR_Z;
    scene_view.clip.far_z = SCENE_VIEW_FAR_Z;
    scene_view.scale = 1.0f;
    ksma_mesh_view_set(&scene_view);
}

/* Upload PBR textures first, bake cube strips with the live header, then dress flat streams. */
static inline bool scene_init(void) {
    scene_ready = false;
    if (!scene_init_material()) {
        return false;
    }
    if (!scene_build_mesh()) {
        hacc_pbr_material_shutdown(&scene_material);
        return false;
    }
    scene_set_view();
    const uint32_t blocks = hacc_pbr_mesh_blocks_flat(&scene_material, scene_mesh.send_count);
    if (!hacc_pbr_mesh_bake_flat(&scene_dressed, &scene_material, &scene_mesh,
                                 scene_streams, blocks)) {
        hacc_pbr_material_shutdown(&scene_material);
        return false;
    }
    scene_ready = true;
    return true;
}

/* Set world transform and the moving bump light word before each pass. */
static inline bool scene_pose(float angle, bool bump) {
    if (bump) {
        hacc_bump_diffuse_words(scene_frames, SCENE_SEND_COUNT, scene_local_light(angle),
                                SCENE_WRAP, SCENE_LIGHT_BRIGHTNESS, scene_words);
        hacc_pbr_mesh_set_words(&scene_dressed, &scene_material, HACC_PBR_WORD_DIFFUSE,
                                scene_words);
    }
    shz_xmtrx_init_translation(SCENE_WORLD_X, SCENE_WORLD_Y, SCENE_CUBE_Z);
    shz_xmtrx_rotate_y(angle);
    shz_xmtrx_rotate_x(angle * SCENE_OBJECT_TILT);
    if (ksma_mesh_classify(&scene_mesh, &scene_view, scene_view.scale) != KSMA_MESH_FAST) {
        return false;
    }
    ksma_meshr_xmtrx_apply(&scene_view);
    return true;
}

/* Release material textures after the caller waits for current PVR use. */
static inline void scene_free(void) {
    if (!scene_ready) {
        return;
    }
    hacc_pbr_material_shutdown(&scene_material);
    scene_ready = false;
}

#endif
