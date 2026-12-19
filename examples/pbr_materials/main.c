/*
 * HACC (Holly ACC2): lit surface materials on three turning objects
 *
 * A cube, a sphere and a rounded crate turn under a light that swings from side to side.
 * Each wears one material: brick, dry stone, ground, plain wood, or a painted surface with no
 * albedo texture. A material is a set of tiling textures drawn as layers over the object's
 * own triangles, straight to the screen. The material sets move every material across
 * every object.
 *
 * The light is one far light. Each frame it is brought into each object's own space and one
 * light word is worked out for every triangle on the SH-4; the graphics chip does the rest.
 *
 * Buttons: A shows the next set, B stops and starts the light, START ends the program.
 *
 * File: examples/pbr_materials/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <kos.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_sqsend.h"
#ifdef HACC_NETSHOT_PREFIX
#include "sh4der_netload.h"
#endif
#include <sh4zam/shz_sh4zam.h>
#include "ksma_mesh.h"
#include "ksma_mesh_ram.h"
#include "hacc/core/sq.h"
#include "hacc/effects/material/pbr_material.h"
#include "hacc/hybrid/bump_light_word.h"
#include "hacc/ui/perf_hud.h"
#include "pbr_baked.h"
#include <arch/timer.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/*
 * The size of the brick, stone, ground and wood textures: 128 or 256 texels square. One tile
 * covers about 120 screen pixels here, so 128 shows every texel; 256 takes four times the
 * video memory and its bump texture, which has no smaller copies, is then drawn at half size.
 */
#ifndef PBR_TEX_SIZE
#define PBR_TEX_SIZE        128
#endif

/*
 * Which materials are shown. The paint material comes last in the list of materials, so
 * building with HACC_PBR_NO_PAINT defined leaves it out by showing only the first four: it
 * is then never set up, drawn or named. Each material set puts three materials in a row
 * on the cube, the sphere and the crate, and there is one set for each material shown, so
 * every material shown lands on every object.
 *   MATERIALS_SHOWN  how many materials are shown, from the first
 *   MATERIAL_LAYERS  their layers added up: 2 each for brick, stone, wood and paint, 4 for
 *                    ground
 */
#ifdef HACC_PBR_NO_PAINT
#define MATERIALS_SHOWN     4u
#define MATERIAL_LAYERS     10u
#define SET_TITLE_LIST \
    "1/4 BRICK STONE GROUND", \
    "2/4 STONE GROUND WOOD", \
    "3/4 GROUND WOOD BRICK", \
    "4/4 WOOD BRICK STONE"
#define SET_NAME_LIST \
    "brick-stone-ground", \
    "stone-ground-wood", \
    "ground-wood-brick", \
    "wood-brick-stone"
#else
#define MATERIALS_SHOWN     5u
#define MATERIAL_LAYERS     12u
#define SET_TITLE_LIST \
    "1/5 BRICK STONE GROUND", \
    "2/5 STONE GROUND WOOD", \
    "3/5 GROUND WOOD PAINT", \
    "4/5 WOOD PAINT BRICK", \
    "5/5 PAINT BRICK STONE"
#define SET_NAME_LIST \
    "brick-stone-ground", \
    "stone-ground-wood", \
    "ground-wood-paint", \
    "wood-paint-brick", \
    "paint-brick-stone"
#endif

/* The name of a baked array or constant for the chosen texture size. */
#define PBR_ARRAY_(mat, size, part)        pbr_##mat##_##size##_##part
#define PBR_ARRAY_AT(mat, size, part)      PBR_ARRAY_(mat, size, part)
#define PBR_ARRAY(mat, part)               PBR_ARRAY_AT(mat, PBR_TEX_SIZE, part)
#define PBR_VALUE_(MAT, size, PART, what)  PBR_##MAT##_##size##_##PART##_##what
#define PBR_VALUE_AT(MAT, size, PART, what) PBR_VALUE_(MAT, size, PART, what)
#define PBR_VALUE(MAT, PART, what)         PBR_VALUE_AT(MAT, PBR_TEX_SIZE, PART, what)

/* One sized texture of a material as a texture source, with the given filter. */
#define PBR_SIZED_SRC(mat, MAT, part, PART, filter) { \
    PBR_ARRAY(mat, part), \
    PBR_VALUE(MAT, PART, BYTES), \
    PBR_VALUE(MAT, PART, FMT), \
    PBR_VALUE(MAT, PART, W), \
    PBR_VALUE(MAT, PART, H), \
    (filter), \
    PBR_VALUE(MAT, PART, MIPS) != 0 \
}

/* One texture that comes in a single size as a texture source. */
#define PBR_FIXED_SRC(array, NAME, filter) { \
    (array), \
    NAME##_BYTES, \
    NAME##_FMT, \
    NAME##_W, \
    NAME##_H, \
    (filter), \
    NAME##_MIPS != 0 \
}

#define SCR_W               640.0f
#define SCR_H               480.0f

/* The camera sits at the origin and looks along +z; x is right and y is up. */
#define VIEW_FOCAL          520.0f
#define VIEW_CX             320.0f
#define VIEW_CY             240.0f
#define VIEW_DEPTH_SCALE    1.0f
#define VIEW_NEAR           0.5f
#define VIEW_FAR            200.0f
/* Half the screen over the focal length: the slopes of the view's sides. */
#define VIEW_SLOPE_X        (VIEW_CX / VIEW_FOCAL)
#define VIEW_SLOPE_Y        (VIEW_CY / VIEW_FOCAL)
/* The slope of the band outside the screen in which the chip still clips by itself. */
#define VIEW_GUARD_SLOPE    1.5f
/* The object matrices only turn and move, so they stretch nothing. */
#define VIEW_MATRIX_SCALE   1.0f

/* Where the objects stand, in view space. */
#define OBJECT_Z            6.0f
#define OBJECT_Y            0.1f
#define OBJECT_SPACING      2.3f

#define SPHERE_SLICES       16u
#define SPHERE_STACKS       12u
#define SPHERE_RADIUS       1.0f
/* How often the texture repeats round the sphere and from pole to pole. */
#define SPHERE_U_REPEAT     4.0f
#define SPHERE_V_REPEAT     2.0f
#define SPHERE_SLICE_STEP   (SHZ_F_TAU / (float)SPHERE_SLICES)
#define SPHERE_STACK_STEP   (SHZ_F_PI / (float)SPHERE_STACKS)
#define SPHERE_ROW_VTX      (SPHERE_SLICES + 1u)
#define SPHERE_VTX          (SPHERE_ROW_VTX * (SPHERE_STACKS + 1u))
#define SPHERE_SEND         (SPHERE_STACKS * 2u * SPHERE_ROW_VTX)
#define SPHERE_STRIP_WORDS  (SPHERE_STACKS * (1u + 2u * SPHERE_ROW_VTX))

/* A box has six faces, each a grid of cells by cells squares, one strip for each row. */
#define BOX_FACES           6u
#define BOX_VTX(cells)      (BOX_FACES * ((cells) + 1u) * ((cells) + 1u))
#define BOX_SEND(cells)     (BOX_FACES * (cells) * 2u * ((cells) + 1u))
#define BOX_STRIP_WORDS(cells) (BOX_FACES * (cells) * (1u + 2u * ((cells) + 1u)))

#define CUBE_CELLS          1u
#define CUBE_HALF           0.72f
#define CUBE_ROUND          0.0f
#define CRATE_CELLS         6u
#define CRATE_HALF          0.7f
#define CRATE_ROUND         0.2f

#define CUBE_VTX            BOX_VTX(CUBE_CELLS)
#define CUBE_SEND           BOX_SEND(CUBE_CELLS)
#define CUBE_STRIP_WORDS    BOX_STRIP_WORDS(CUBE_CELLS)
#define CRATE_VTX           BOX_VTX(CRATE_CELLS)
#define CRATE_SEND          BOX_SEND(CRATE_CELLS)
#define CRATE_STRIP_WORDS   BOX_STRIP_WORDS(CRATE_CELLS)

/* The first two vertices of a strip complete no triangle. */
#define STRIP_LEAD_VTX      2u

/*
 * Stream storage. A stream of n vertices takes n + 1 blocks of 32 bytes, and every object
 * keeps one stream for each layer of each material shown.
 */
#define OBJECT_BLOCKS       ((CUBE_SEND + 1u) + (SPHERE_SEND + 1u) + (CRATE_SEND + 1u))
#define STREAM_BLOCKS       (MATERIAL_LAYERS * OBJECT_BLOCKS)

/* How far each object leans towards the camera, and how fast and which way it turns. */
#define TILT_BOX            0.45f
#define TILT_SPHERE         0.2f
#define SPIN_STEP           0.012f
#define SPIN_FORWARD        1.0f
#define SPIN_BACKWARD       (-1.0f)

/*
 * The light stands 35 degrees above the horizon on the camera's side and swings left and
 * right by up to LIGHT_SWING radians.
 */
#define LIGHT_SIN_HEIGHT    0.5736f
#define LIGHT_COS_HEIGHT    0.8192f
#define LIGHT_SWING         1.2f
#define LIGHT_STEP          0.02f
#define LIGHT_BRIGHTNESS    1.0f

/* The painted surface: its colour, how often its bump tile repeats, and its light wrap. */
#define PAINT_ARGB          0xffd24a2cu
#define PAINT_BUMP_REPEAT   4.0f
#define PAINT_WRAP          0.8f

#define MATERIAL_CULLING    PVR_CULLING_NONE

#define CAL_FRAMES          16u
#define FRAMES_PER_SET      420u
#define SHOT_FRAMES         3u
#define SHOT_SPIN           0.6f
#define SHOT_LIGHT_PHASE    0.6f
#define FRAME_BUDGET_US     16667u
#define VBUF_BYTES          (1024u * 1024u)
#define OPB_OVERFLOW        3
#define AUTOSORT_OFF        1

/* Frame rate is carried in tenths of a frame per second. */
#define FPS_X10_LOCKED      600u
#define US_PER_SEC_X10      10000000u
#define FPS_REFRESH_MASK    15u
#define NS_PER_US           1000u

/* Bits returned by read_ctrl_mask. */
#define CTRL_QUIT           1u
#define CTRL_NEXT           2u
#define CTRL_LIGHT          4u
#define TRIGGER_PRESSED     128

#define COL_WHITE           0xffffffffu
#define COL_BLACK           0xff000000u
#define COL_SKY_TOP         0xff0b1228u
#define COL_SKY_BOT         0xff283e72u
#define COL_HUD_BORDER      0xff00e8ffu
#define COL_HUD_TITLE       0xfffff040u
#define COL_HUD_HINT        0xff90f4ffu

/* Depth values of the flat screen pieces. They all pass the depth test and write none. */
#define Z_SKY               0.01f
#define Z_PANEL             10.0f
#define Z_PANEL_BORDER      11.0f
#define Z_TEXT              20.0f
#define Z_HUD               25.0f

/* The title panel, bottom left, and the button panel, bottom right. */
#define PANEL_TOP           444.0f
#define PANEL_BORDER_END    446.0f
#define PANEL_BOTTOM        472.0f
#define PANEL_TEXT_Y        449.0f
#define PANEL_TEXT_INSET    8.0f
#define TITLE_X0            10.0f
#define TITLE_X1            316.0f
#define HINT_X0             330.0f
#define HINT_X1             630.0f

enum material_id {
    MAT_BRICK = 0,
    MAT_STONE,
    MAT_GROUND,
    MAT_WOOD,
    MAT_PAINT,
    MAT_COUNT
};

enum object_id {
    OBJ_CUBE = 0,
    OBJ_SPHERE,
    OBJ_CRATE,
    OBJ_COUNT
};

/* There is one set for each material shown: set s starts the row of objects at material s. */
#define SET_COUNT           MATERIALS_SHOWN

/*
 * One object: its mesh, where it stands, how it turns, and for each vertex it sends the
 * texture directions and the light word of the triangle that vertex completes.
 */
typedef struct scene_object {
    ksma_mesh_t        mesh;
    hacc_bump_frame_t *frames;
    uint32_t          *words;
    float              x;
    float              tilt;
    float              spin_dir;
    /* False in a frame in which the object was left out because it could not go unclipped. */
    bool               drawn;
} scene_object_t;

/* The directions of one box face: its normal, and the way u and v grow across it. */
typedef struct box_face {
    float normal[3];
    float u_dir[3];
    float v_dir[3];
} box_face_t;

/* The averages one material set measured during calibration, in microseconds. */
typedef struct set_timing {
    uint32_t cpu_us;
    uint32_t gpu_us;
    uint32_t words_us;
} set_timing_t;

/* v runs down the picture, so it grows downwards on the four side faces. */
static const box_face_t box_faces[BOX_FACES] = {
    { {  0.0f,  0.0f, -1.0f }, {  1.0f, 0.0f,  0.0f }, { 0.0f, -1.0f,  0.0f } },
    { {  0.0f,  0.0f,  1.0f }, { -1.0f, 0.0f,  0.0f }, { 0.0f, -1.0f,  0.0f } },
    { {  1.0f,  0.0f,  0.0f }, {  0.0f, 0.0f,  1.0f }, { 0.0f, -1.0f,  0.0f } },
    { { -1.0f,  0.0f,  0.0f }, {  0.0f, 0.0f, -1.0f }, { 0.0f, -1.0f,  0.0f } },
    { {  0.0f,  1.0f,  0.0f }, {  1.0f, 0.0f,  0.0f }, { 0.0f,  0.0f, -1.0f } },
    { {  0.0f, -1.0f,  0.0f }, {  1.0f, 0.0f,  0.0f }, { 0.0f,  0.0f,  1.0f } }
};

static const char *const set_titles[SET_COUNT] = {
    SET_TITLE_LIST
};

static const char *const set_names[SET_COUNT] = {
    SET_NAME_LIST
};

/* How far the diffuse light wraps round each material. */
static const float material_wrap[MAT_COUNT] = {
    HACC_PBR_WRAP_BRICK,
    HACC_PBR_WRAP_STONE,
    HACC_PBR_WRAP_GROUND,
    HACC_PBR_WRAP_WOOD,
    PAINT_WRAP
};

static ksma_mesh_vtx_t cube_vtx[CUBE_VTX];
static ksma_mesh_vtx_t sphere_vtx[SPHERE_VTX];
static ksma_mesh_vtx_t crate_vtx[CRATE_VTX];
static uint16_t cube_strips[CUBE_STRIP_WORDS];
static uint16_t sphere_strips[SPHERE_STRIP_WORDS];
static uint16_t crate_strips[CRATE_STRIP_WORDS];
static hacc_bump_frame_t cube_frames[CUBE_SEND];
static hacc_bump_frame_t sphere_frames[SPHERE_SEND];
static hacc_bump_frame_t crate_frames[CRATE_SEND];
static uint32_t cube_words[CUBE_SEND];
static uint32_t sphere_words[SPHERE_SEND];
static uint32_t crate_words[CRATE_SEND];

/* The meshes are sent through the materials' own headers; this one is only pointed at. */
static ksma_mesh_hdr_t unused_mesh_hdr;

static scene_object_t objects[OBJ_COUNT];
static shz_mat4x4_t object_matrix[OBJ_COUNT];
static hacc_pbr_material_t materials[MAT_COUNT];
static hacc_pbr_mesh_t dressed[MAT_COUNT][OBJ_COUNT];
static ksma_meshr_blk_t stream_pool[STREAM_BLOCKS];
static uint32_t stream_pool_used;

static ksma_mesh_view_t view;
static pvr_poly_hdr_t hdr_sky;
static pvr_poly_hdr_t hdr_panel;
static hacc_hud_t perf_hud;
static set_timing_t timings[SET_COUNT];

/* Microseconds the last frame spent on its light words. */
static uint32_t last_words_us;
/* Object draws left out because the object did not lie wholly inside the guard band. */
static uint32_t skipped_draws;
/* Set when the chip did not finish a frame. Nothing more is rendered after that. */
static bool chip_fatal;

/* The material that object wears in material set set. */
static uint32_t set_material(uint32_t set, uint32_t object) {
    uint32_t m = set + object;

    if (m >= MATERIALS_SHOWN) {
        m -= MATERIALS_SHOWN;
    }
    return m;
}

/* Fill one mesh record: position, texture coordinates and a white colour. */
static void put_vertex(ksma_mesh_vtx_t *dst, shz_vec3_t p, float u, float v) {
    dst->x = p.x;
    dst->y = p.y;
    dst->z = p.z;
    dst->u = u;
    dst->v = v;
    dst->argb = COL_WHITE;
    dst->cmd = 0u;
    dst->spare = 0u;
}

/*
 * Write the strips of a grid of rows by cells squares whose vertices are stored row after
 * row, cells + 1 to a row, starting at record first. Each row of squares is one strip that
 * zigzags between its upper and lower row of vertices. Returns the next free list entry.
 */
static uint16_t *put_grid_strips(uint16_t *list, uint32_t first, uint32_t rows, uint32_t cells) {
    const uint32_t row_vtx = cells + 1u;
    uint32_t row;
    uint32_t i;

    for (row = 0u; row < rows; row++) {
        *list++ = (uint16_t)(2u * row_vtx);
        for (i = 0u; i < row_vtx; i++) {
            *list++ = (uint16_t)(first + row * row_vtx + i);
            *list++ = (uint16_t)(first + (row + 1u) * row_vtx + i);
        }
    }
    return list;
}

/* Build the sphere: rows of vertices from the top pole down, u round it and v down it. */
static void build_sphere(void) {
    uint32_t stack;
    uint32_t slice;

    for (stack = 0u; stack <= SPHERE_STACKS; stack++) {
        const shz_sincos_t down = shz_sincosf((float)stack * SPHERE_STACK_STEP);
        const float v = (float)stack * (SPHERE_V_REPEAT / (float)SPHERE_STACKS);

        for (slice = 0u; slice <= SPHERE_SLICES; slice++) {
            const shz_sincos_t round = shz_sincosf((float)slice * SPHERE_SLICE_STEP);
            const float u = (float)slice * (SPHERE_U_REPEAT / (float)SPHERE_SLICES);
            const shz_vec3_t p = shz_vec3_init(SPHERE_RADIUS * down.sin * round.cos,
                                               SPHERE_RADIUS * down.cos,
                                               SPHERE_RADIUS * down.sin * round.sin);

            put_vertex(&sphere_vtx[stack * SPHERE_ROW_VTX + slice], p, u, v);
        }
    }
    (void)put_grid_strips(sphere_strips, 0u, SPHERE_STACKS, SPHERE_SLICES);
}

/*
 * A point of a box face pulled in to round the box's edges and corners. q is the point on
 * the sharp box of half-size half. The nearest point of a smaller box, round inside the
 * sharp one, is found first; the result lies round away from it towards q. With round 0
 * the point is q itself.
 */
static shz_vec3_t round_box_point(shz_vec3_t q, float half, float round) {
    const float inner = half - round;
    const shz_vec3_t core = shz_vec3_init(shz_clampf(q.x, -inner, inner),
                                          shz_clampf(q.y, -inner, inner),
                                          shz_clampf(q.z, -inner, inner));
    const shz_vec3_t out = shz_vec3_normalize_safe(shz_vec3_sub(q, core));

    return shz_vec3_add(core, shz_vec3_scale(out, round));
}

/* Build one face of a box as a grid of cells by cells squares, with u and v from 0 to 1. */
static void build_box_face(ksma_mesh_vtx_t *vtx,
                           const box_face_t *face,
                           uint32_t cells,
                           float half,
                           float round) {
    const shz_vec3_t n = shz_vec3_init(face->normal[0], face->normal[1], face->normal[2]);
    const shz_vec3_t du = shz_vec3_init(face->u_dir[0], face->u_dir[1], face->u_dir[2]);
    const shz_vec3_t dv = shz_vec3_init(face->v_dir[0], face->v_dir[1], face->v_dir[2]);
    const float step = shz_invf((float)cells);
    uint32_t row;
    uint32_t col;

    for (row = 0u; row <= cells; row++) {
        const float v = (float)row * step;

        for (col = 0u; col <= cells; col++) {
            const float u = (float)col * step;
            const shz_vec3_t across = shz_vec3_scale(du, 2.0f * u - 1.0f);
            const shz_vec3_t down = shz_vec3_scale(dv, 2.0f * v - 1.0f);
            const shz_vec3_t on_face = shz_vec3_add(n, shz_vec3_add(across, down));
            const shz_vec3_t q = shz_vec3_scale(on_face, half);

            put_vertex(&vtx[row * (cells + 1u) + col], round_box_point(q, half, round), u, v);
        }
    }
}

/* Build a box of six faces. round is the radius of its edges and corners, 0 for sharp. */
static void build_box(ksma_mesh_vtx_t *vtx,
                      uint16_t *strips,
                      uint32_t cells,
                      float half,
                      float round) {
    const uint32_t face_vtx = (cells + 1u) * (cells + 1u);
    uint16_t *list = strips;
    uint32_t f;

    for (f = 0u; f < BOX_FACES; f++) {
        build_box_face(&vtx[f * face_vtx], &box_faces[f], cells, half, round);
        list = put_grid_strips(list, f * face_vtx, cells, cells);
    }
}

/*
 * The texture directions of one triangle. The u axis is the direction along the surface in
 * which u grows and the v axis the one in which v grows, both from the triangle's own
 * positions and texture coordinates. The bump texture stores its angle from +u towards +v,
 * and that is the angle hacc_bump_frame_make measures the light by, so a light on the side
 * where u grows lights the slopes that face that side. The normal is turned to point away
 * from the object's centre; every object here bulges outwards all round its centre.
 * A triangle with no area gives a frame of zeros, which is never seen.
 */
static hacc_bump_frame_t triangle_frame(const ksma_mesh_vtx_t *a,
                                        const ksma_mesh_vtx_t *b,
                                        const ksma_mesh_vtx_t *c) {
    const shz_vec3_t p0 = shz_vec3_init(a->x, a->y, a->z);
    const shz_vec3_t p1 = shz_vec3_init(b->x, b->y, b->z);
    const shz_vec3_t p2 = shz_vec3_init(c->x, c->y, c->z);
    const shz_vec3_t e1 = shz_vec3_sub(p1, p0);
    const shz_vec3_t e2 = shz_vec3_sub(p2, p0);
    const float du1 = b->u - a->u;
    const float dv1 = b->v - a->v;
    const float du2 = c->u - a->u;
    const float dv2 = c->v - a->v;
    const shz_vec3_t centre = shz_vec3_add(p0, shz_vec3_add(p1, p2));
    shz_vec3_t u_axis = shz_vec3_sub(shz_vec3_scale(e1, dv2), shz_vec3_scale(e2, dv1));
    shz_vec3_t v_axis = shz_vec3_sub(shz_vec3_scale(e2, du1), shz_vec3_scale(e1, du2));
    shz_vec3_t normal = shz_vec3_cross(e1, e2);

    /* A mirrored texture turns both axes round. */
    if (du1 * dv2 - du2 * dv1 < 0.0f) {
        u_axis = shz_vec3_neg(u_axis);
        v_axis = shz_vec3_neg(v_axis);
    }
    if (shz_vec3_dot(normal, centre) < 0.0f) {
        normal = shz_vec3_neg(normal);
    }
    return hacc_bump_frame_make(u_axis, v_axis, normal);
}

/*
 * Fill one frame for each vertex a mesh sends: the frame of the triangle that vertex
 * completes. The first two vertices of a strip complete none and get a frame of zeros.
 */
static void build_frames(const ksma_mesh_t *mesh, hacc_bump_frame_t *frames) {
    const ksma_mesh_vtx_t *const vtx = mesh->vtx;
    const uint16_t *list = mesh->strips;
    const uint16_t *const end = list + mesh->strips_len;
    const shz_vec3_t zero = shz_vec3_init(0.0f, 0.0f, 0.0f);
    uint32_t sent = 0u;

    while (list < end) {
        const uint32_t n = *list++;
        uint32_t k;

        for (k = 0u; k < n; k++) {
            if (k < STRIP_LEAD_VTX) {
                frames[sent] = hacc_bump_frame_make(zero, zero, zero);
            } else {
                frames[sent] = triangle_frame(&vtx[list[k - 2u]], &vtx[list[k - 1u]],
                                              &vtx[list[k]]);
            }
            sent++;
        }
        list += n;
    }
}

/* Make one object from its filled arrays. Returns false when the mesh is refused. */
static bool adopt_object(scene_object_t *obj,
                         const ksma_mesh_vtx_t *vtx,
                         uint32_t vtx_count,
                         const uint16_t *strips,
                         uint32_t strips_len,
                         hacc_bump_frame_t *frames,
                         uint32_t *words) {
    if (ksma_mesh_adopt(&obj->mesh, vtx, vtx_count, strips, strips_len,
                        &unused_mesh_hdr, NULL) == 0) {
        return false;
    }
    obj->frames = frames;
    obj->words = words;
    obj->drawn = false;
    build_frames(&obj->mesh, frames);
    return true;
}

/* Say where an object stands and how it turns. */
static void place_object(scene_object_t *obj, float x, float tilt, float spin_dir) {
    obj->x = x;
    obj->tilt = tilt;
    obj->spin_dir = spin_dir;
}

/* Build the three objects. Returns false when a mesh is refused. */
static bool build_objects(void) {
    build_box(cube_vtx, cube_strips, CUBE_CELLS, CUBE_HALF, CUBE_ROUND);
    build_sphere();
    build_box(crate_vtx, crate_strips, CRATE_CELLS, CRATE_HALF, CRATE_ROUND);
    place_object(&objects[OBJ_CUBE], -OBJECT_SPACING, TILT_BOX, SPIN_FORWARD);
    place_object(&objects[OBJ_SPHERE], 0.0f, TILT_SPHERE, SPIN_BACKWARD);
    place_object(&objects[OBJ_CRATE], OBJECT_SPACING, TILT_BOX, SPIN_FORWARD);
    return adopt_object(&objects[OBJ_CUBE], cube_vtx, CUBE_VTX, cube_strips,
                        CUBE_STRIP_WORDS, cube_frames, cube_words) &&
           adopt_object(&objects[OBJ_SPHERE], sphere_vtx, SPHERE_VTX, sphere_strips,
                        SPHERE_STRIP_WORDS, sphere_frames, sphere_words) &&
           adopt_object(&objects[OBJ_CRATE], crate_vtx, CRATE_VTX, crate_strips,
                        CRATE_STRIP_WORDS, crate_frames, crate_words);
}

/*
 * Upload the textures and compile the layers of the materials shown. Colour textures are
 * smoothed; bump textures are read one texel at a time. Returns false when one fails.
 */
static bool init_materials(void) {
    static const hacc_pbr_texture_src_t brick_albedo =
        PBR_SIZED_SRC(brick, BRICK, albedo, ALBEDO, PVR_FILTER_BILINEAR);
    static const hacc_pbr_texture_src_t brick_bump =
        PBR_SIZED_SRC(brick, BRICK, bump, BUMP, PVR_FILTER_NONE);
    static const hacc_pbr_texture_src_t stone_albedo =
        PBR_SIZED_SRC(stone, STONE, albedo, ALBEDO, PVR_FILTER_BILINEAR);
    static const hacc_pbr_texture_src_t stone_bump =
        PBR_SIZED_SRC(stone, STONE, bump, BUMP, PVR_FILTER_NONE);
    static const hacc_pbr_texture_src_t ground_albedo =
        PBR_SIZED_SRC(ground, GROUND, albedo, ALBEDO, PVR_FILTER_BILINEAR);
    static const hacc_pbr_texture_src_t ground_bump =
        PBR_SIZED_SRC(ground, GROUND, bump, BUMP, PVR_FILTER_NONE);
    static const hacc_pbr_texture_src_t ground_detail =
        PBR_FIXED_SRC(pbr_ground_detail, PBR_GROUND_DETAIL, PVR_FILTER_BILINEAR);
    static const hacc_pbr_texture_src_t ground_macro =
        PBR_FIXED_SRC(pbr_ground_macro, PBR_GROUND_MACRO, PVR_FILTER_BILINEAR);
    static const hacc_pbr_texture_src_t wood_albedo =
        PBR_SIZED_SRC(wood, WOOD, albedo, ALBEDO, PVR_FILTER_BILINEAR);
    static const hacc_pbr_texture_src_t wood_bump =
        PBR_SIZED_SRC(wood, WOOD, bump, BUMP, PVR_FILTER_NONE);
    static const hacc_pbr_texture_src_t paint_bump =
        PBR_FIXED_SRC(pbr_dome_bump, PBR_DOME_BUMP, PVR_FILTER_NONE);
    hacc_pbr_material_def_t def;

    hacc_pbr_def_surface(&def, &brick_albedo, &brick_bump, MATERIAL_CULLING);
    if (!hacc_pbr_material_init(&materials[MAT_BRICK], &def)) {
        return false;
    }
    hacc_pbr_def_surface(&def, &stone_albedo, &stone_bump, MATERIAL_CULLING);
    if (!hacc_pbr_material_init(&materials[MAT_STONE], &def)) {
        return false;
    }
    hacc_pbr_def_ground(&def, &ground_albedo, &ground_detail, &ground_macro, &ground_bump,
                        MATERIAL_CULLING);
    if (!hacc_pbr_material_init(&materials[MAT_GROUND], &def)) {
        return false;
    }
    hacc_pbr_def_surface(&def, &wood_albedo, &wood_bump, MATERIAL_CULLING);
    if (!hacc_pbr_material_init(&materials[MAT_WOOD], &def)) {
        return false;
    }
    if ((uint32_t)MAT_PAINT >= MATERIALS_SHOWN) {
        return true;
    }
    hacc_pbr_def_painted(&def, &paint_bump, PAINT_BUMP_REPEAT, PAINT_ARGB, MATERIAL_CULLING);
    return hacc_pbr_material_init(&materials[MAT_PAINT], &def);
}

/*
 * Dress every object in every material: one vertex stream for each layer, taken from the
 * stream pool. Returns false when the pool is too small or a bake is refused.
 */
static bool dress_objects(void) {
    uint32_t m;
    uint32_t o;

    for (m = 0u; m < MATERIALS_SHOWN; m++) {
        for (o = 0u; o < (uint32_t)OBJ_COUNT; o++) {
            const ksma_mesh_t *mesh = &objects[o].mesh;
            const uint32_t need = hacc_pbr_mesh_blocks(&materials[m], mesh->send_count);

            if (stream_pool_used + need > STREAM_BLOCKS) {
                return false;
            }
            if (!hacc_pbr_mesh_bake(&dressed[m][o], &materials[m], mesh,
                                    &stream_pool[stream_pool_used], need)) {
                return false;
            }
            stream_pool_used += need;
        }
    }
    return true;
}

/* Set up the camera: a 640 x 480 screen seen from the origin. */
static void init_view(void) {
    view.sx = VIEW_FOCAL;
    view.sy = VIEW_FOCAL;
    view.cx = VIEW_CX;
    view.cy = VIEW_CY;
    view.zs = VIEW_DEPTH_SCALE;
    view.oargb = 0u;
    view.clip.kx = VIEW_SLOPE_X;
    view.clip.ky = VIEW_SLOPE_Y;
    view.clip.gkx = VIEW_GUARD_SLOPE;
    view.clip.gky = VIEW_GUARD_SLOPE;
    view.clip.near_z = VIEW_NEAR;
    view.clip.far_z = VIEW_FAR;
    view.scale = VIEW_MATRIX_SCALE;
    ksma_mesh_view_set(&view);
}

/* Compile the headers of the sky and of the text panels: flat colour, always on top. */
static void compile_flat_headers(void) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    pvr_poly_compile(&hdr_sky, &cxt);
    pvr_poly_compile(&hdr_panel, &cxt);
}

/* The direction towards the light in view space, a unit vector, for a point in its swing. */
static shz_vec3_t light_direction(float phase) {
    const float swing = LIGHT_SWING * shz_sincosf(phase).sin;
    const shz_sincos_t side = shz_sincosf(swing);

    return shz_vec3_init(LIGHT_COS_HEIGHT * side.sin, LIGHT_SIN_HEIGHT,
                         -LIGHT_COS_HEIGHT * side.cos);
}

/* The angle an object has turned to when the scene's turn is spin. */
static float object_angle(const scene_object_t *obj, float spin) {
    return spin * obj->spin_dir;
}

/* Load the matrix that turns and places an object in view space. */
static void load_object_matrix(const scene_object_t *obj, float spin) {
    shz_xmtrx_init_translation(obj->x, OBJECT_Y, OBJECT_Z);
    shz_xmtrx_rotate_y(object_angle(obj, spin));
    shz_xmtrx_rotate_x(obj->tilt);
}

/*
 * Work out the light word of every triangle of the three objects on show and store the
 * words in their bump layers. The light is turned back through each object's own turn
 * first, so the frames built at load time can be used as they are.
 */
static void update_light_words(uint32_t set, float spin, shz_vec3_t light) {
    uint32_t o;

    for (o = 0u; o < (uint32_t)OBJ_COUNT; o++) {
        const scene_object_t *obj = &objects[o];
        const uint32_t m = set_material(set, o);
        shz_vec3_t local;

        shz_xmtrx_init_rotation_x(-obj->tilt);
        shz_xmtrx_rotate_y(-object_angle(obj, spin));
        local = shz_xmtrx_transform_vec3(light);
        hacc_bump_diffuse_words(obj->frames, obj->mesh.send_count, local, material_wrap[m],
                                LIGHT_BRIGHTNESS, obj->words);
        hacc_pbr_mesh_set_words(&dressed[m][o], &materials[m], HACC_PBR_WORD_DIFFUSE,
                                obj->words);
    }
}

/*
 * Send the opaque layer of each object and keep its finished matrix for the later layers.
 * An object that does not lie wholly inside the guard band is left out of the frame,
 * because the material path does not clip.
 */
static void draw_opaque_layers(uint32_t set, float spin) {
    uint32_t o;

    for (o = 0u; o < (uint32_t)OBJ_COUNT; o++) {
        scene_object_t *obj = &objects[o];
        const uint32_t m = set_material(set, o);
        uint32_t sq;

        load_object_matrix(obj, spin);
        obj->drawn = ksma_mesh_classify(&obj->mesh, &view, VIEW_MATRIX_SCALE) == KSMA_MESH_FAST;
        if (!obj->drawn) {
            skipped_draws++;
            continue;
        }
        ksma_meshr_xmtrx_apply(&view);
        shz_xmtrx_store_4x4(&object_matrix[o]);
        sq = sh4der_sqsend_begin();
        sq = hacc_pbr_draw_opaque(&dressed[m][o], &materials[m], sq);
        sh4der_sqsend_end(sq);
    }
}

/* Send the translucent layers of each object under the matrix its opaque layer used. */
static void draw_later_layers(uint32_t set) {
    uint32_t o;

    for (o = 0u; o < (uint32_t)OBJ_COUNT; o++) {
        const uint32_t m = set_material(set, o);
        uint32_t sq;

        if (!objects[o].drawn) {
            continue;
        }
        shz_xmtrx_load_4x4(&object_matrix[o]);
        sq = sh4der_sqsend_begin();
        sq = hacc_pbr_draw_layers(&dressed[m][o], &materials[m], sq);
        sh4der_sqsend_end(sq);
    }
}

/* Draw one text panel from x0 to x1: a border line above a black bar. */
static void draw_panel(float x0, float x1) {
    hacc_sq_rect(&hdr_panel, x0, PANEL_TOP, x1, PANEL_BORDER_END, Z_PANEL_BORDER,
                 0.0f, 0.0f, 1.0f, 1.0f, COL_HUD_BORDER, COL_HUD_BORDER);
    hacc_sq_rect(&hdr_panel, x0, PANEL_BORDER_END, x1, PANEL_BOTTOM, Z_PANEL,
                 0.0f, 0.0f, 1.0f, 1.0f, COL_BLACK, COL_BLACK);
}

/* Store the frame's CPU time and the chip's render time, in microseconds. */
static void record_frame_stats(uint64_t t0, uint64_t t1, uint32_t *cpu_us, uint32_t *gpu_us) {
    pvr_stats_t st;

    if (cpu_us) {
        *cpu_us = (uint32_t)(t1 - t0);
    }
    if (gpu_us && pvr_get_stats(&st) == 0) {
        *gpu_us = (uint32_t)(st.rnd_last_time / NS_PER_US);
    }
}

/*
 * Render one frame of material set set straight to the screen. The opaque list holds the
 * sky, each object's first layer and the text panels. The translucent list, which keeps
 * the order it is sent in, holds the objects' later layers, then the text and the HUD.
 * The CPU time reported stops before the text and HUD are drawn, so it counts the scene.
 */
static void render_frame(uint32_t set,
                         float spin,
                         float light_phase,
                         bool show_hud,
                         uint32_t *cpu_us,
                         uint32_t *gpu_us) {
    uint64_t t0;
    uint64_t t_words;
    uint64_t t1;

    if (chip_fatal) {
        return;
    }
    t0 = timer_us_gettime64();
    update_light_words(set, spin, light_direction(light_phase));
    t_words = timer_us_gettime64();
    last_words_us = (uint32_t)(t_words - t0);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&hdr_sky, 0.0f, 0.0f, SCR_W, SCR_H, Z_SKY,
                 0.0f, 0.0f, 1.0f, 1.0f, COL_SKY_TOP, COL_SKY_BOT);
    draw_opaque_layers(set, spin);
    draw_panel(TITLE_X0, TITLE_X1);
    draw_panel(HINT_X0, HINT_X1);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    draw_later_layers(set);
    t1 = timer_us_gettime64();
    hacc_hud_draw_text(&perf_hud, TITLE_X0 + PANEL_TEXT_INSET, PANEL_TEXT_Y, Z_TEXT,
                       COL_HUD_TITLE, set_titles[set]);
    hacc_hud_draw_text(&perf_hud, HINT_X0 + PANEL_TEXT_INSET, PANEL_TEXT_Y, Z_TEXT,
                       COL_HUD_HINT, "A:NEXT B:LIGHT START:END");
    if (show_hud) {
        hacc_hud_draw(&perf_hud, Z_HUD);
    }
    pvr_list_finish();

    if (sh4der_pvrx_scene_finish() < 0 || sh4der_pvrx_wait_idle() != 0) {
        printf("pbr_materials: the chip did not finish a frame, stopping\n");
        chip_fatal = true;
        return;
    }
    record_frame_stats(t0, t1, cpu_us, gpu_us);
}

/* Frame rate, in tenths, that a GPU time of gpu_us a frame allows. Capped at 60.0. */
static uint32_t estimate_fps_x10(uint32_t gpu_us) {
    if (gpu_us <= FRAME_BUDGET_US) {
        return FPS_X10_LOCKED;
    }
    return US_PER_SEC_X10 / gpu_us;
}

/* Time one material set over CAL_FRAMES still frames and print its averages. */
static void calibrate_set(uint32_t set) {
    uint32_t sum_cpu = 0u;
    uint32_t sum_gpu = 0u;
    uint32_t sum_words = 0u;
    uint32_t k;

    for (k = 0u; k < CAL_FRAMES && !chip_fatal; k++) {
        uint32_t cpu = 0u;
        uint32_t gpu = 0u;

        render_frame(set, SHOT_SPIN, SHOT_LIGHT_PHASE, false, &cpu, &gpu);
        sum_cpu += cpu;
        sum_gpu += gpu;
        sum_words += last_words_us;
    }
    timings[set].cpu_us = sum_cpu / CAL_FRAMES;
    timings[set].gpu_us = sum_gpu / CAL_FRAMES;
    timings[set].words_us = sum_words / CAL_FRAMES;
    printf("TIMING %s: cpu_us=%lu gpu_us=%lu light_words_us=%lu\n",
           set_names[set],
           (unsigned long)timings[set].cpu_us,
           (unsigned long)timings[set].gpu_us,
           (unsigned long)timings[set].words_us);
}

/*
 * Time every material set, then measure how much GPU time the HUD itself adds so that
 * later HUD samples can leave it out.
 */
static void calibrate_sets(void) {
    uint32_t gpu_plain = 0u;
    uint32_t gpu_hud = 0u;
    uint32_t discount = 0u;
    uint32_t set;

    for (set = 0u; set < SET_COUNT; set++) {
        calibrate_set(set);
    }
    printf("LIGHT WORDS: %lu a frame, cpu_us is the whole scene with them in it\n",
           (unsigned long)(CUBE_SEND + SPHERE_SEND + CRATE_SEND));
    render_frame(0u, SHOT_SPIN, SHOT_LIGHT_PHASE, false, NULL, &gpu_plain);
    render_frame(0u, SHOT_SPIN, SHOT_LIGHT_PHASE, true, NULL, &gpu_hud);
    if (gpu_hud > gpu_plain) {
        discount = gpu_hud - gpu_plain;
    }
    hacc_hud_set_gpu_discount(&perf_hud, discount);
}

#ifdef HACC_NETSHOT_PREFIX
/*
 * Render one material set for a few still frames, then save a screenshot under its name.
 * The HUD average is restarted first, so the figures in the picture come from this set.
 */
static void snap_set(uint32_t set) {
    const uint32_t fps10 = estimate_fps_x10(timings[set].gpu_us);
    uint32_t cpu = 0u;
    uint32_t gpu = 0u;
    uint32_t i;

    hacc_hud_restart_average(&perf_hud);
    for (i = 0u; i < SHOT_FRAMES && !chip_fatal; i++) {
        render_frame(set, SHOT_SPIN, SHOT_LIGHT_PHASE, true, &cpu, &gpu);
        hacc_hud_sample(&perf_hud, timer_us_gettime64(), cpu, gpu, fps10);
        vid_waitvbl();
    }
    if (chip_fatal) {
        return;
    }
    vid_waitvbl();
    sh4der_netshot(set_names[set]);
}

/* Save one picture of each material set. */
static void run_screenshots(void) {
    uint32_t set;

    for (set = 0u; set < SET_COUNT; set++) {
        snap_set(set);
    }
}
#else
/* Read the first controller: START quits, A or the right trigger is next, B is the light. */
static uint32_t read_ctrl_mask(void) {
    maple_device_t *dev = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
    cont_state_t *st;
    uint32_t mask = 0u;

    if (!dev) {
        return 0u;
    }
    st = (cont_state_t *)maple_dev_status(dev);
    if (!st) {
        return 0u;
    }
    if ((st->buttons & CONT_START) != 0u) {
        mask |= CTRL_QUIT;
    }
    if ((st->buttons & CONT_A) != 0u || st->rtrig > TRIGGER_PRESSED) {
        mask |= CTRL_NEXT;
    }
    if ((st->buttons & CONT_B) != 0u) {
        mask |= CTRL_LIGHT;
    }
    return mask;
}

/* A turn or swing kept inside one full turn, so the angle never grows without end. */
static float wrap_turn(float angle) {
    if (angle >= SHZ_F_TAU) {
        return angle - SHZ_F_TAU;
    }
    return angle;
}

/* Frame rate in tenths from a frame count and the microseconds they took; 0 for no time. */
static uint32_t measured_fps_x10(uint32_t frames, uint64_t wall_us) {
    if (wall_us == 0u) {
        return 0u;
    }
    return (uint32_t)(((uint64_t)frames * US_PER_SEC_X10) / wall_us);
}

/* What the live show carries from one frame to the next. */
typedef struct live_state {
    float    spin;
    float    light_phase;
    uint32_t prev_ctrl;
    bool     light_paused;
    bool     quit;
} live_state_t;

/*
 * Show one material set for FRAMES_PER_SET frames and print its measured frame rate. A
 * or the right trigger moves on early, B stops or starts the light, START ends the show.
 */
static void show_set(uint32_t set, live_state_t *live) {
    const uint64_t t_start = timer_us_gettime64();
    uint32_t fps_x10 = estimate_fps_x10(timings[set].gpu_us);
    uint32_t frames = 0u;

    while (frames < FRAMES_PER_SET) {
        const uint32_t ctrl = read_ctrl_mask();
        const uint32_t pressed = ctrl & ~live->prev_ctrl;
        uint32_t cpu = 0u;
        uint32_t gpu = 0u;

        live->prev_ctrl = ctrl;
        if ((ctrl & CTRL_QUIT) != 0u || chip_fatal) {
            live->quit = true;
            break;
        }
        if ((pressed & CTRL_NEXT) != 0u) {
            break;
        }
        if ((pressed & CTRL_LIGHT) != 0u) {
            live->light_paused = !live->light_paused;
        }
        render_frame(set, live->spin, live->light_phase, true, &cpu, &gpu);
        if ((frames & FPS_REFRESH_MASK) == FPS_REFRESH_MASK) {
            fps_x10 = measured_fps_x10(frames + 1u, timer_us_gettime64() - t_start);
        }
        hacc_hud_sample(&perf_hud, timer_us_gettime64(), cpu, gpu, fps_x10);
        live->spin = wrap_turn(live->spin + SPIN_STEP);
        if (!live->light_paused) {
            live->light_phase = wrap_turn(live->light_phase + LIGHT_STEP);
        }
        frames++;
    }
    fps_x10 = measured_fps_x10(frames, timer_us_gettime64() - t_start);
    printf("LIVE %s: frames=%lu fps=%lu.%lu\n",
           set_names[set],
           (unsigned long)frames,
           (unsigned long)(fps_x10 / 10u),
           (unsigned long)(fps_x10 % 10u));
}

/* Show every material set once, in order. */
static void run_live_show(void) {
    live_state_t live = { 0.0f, 0.0f, 0u, false, false };
    uint32_t set;

    for (set = 0u; set < SET_COUNT && !live.quit; set++) {
        show_set(set, &live);
    }
}
#endif

/* Print how much video memory the materials took and how much is left. */
static void print_vram(void) {
    uint32_t used = 0u;
    uint32_t m;

    for (m = 0u; m < (uint32_t)MAT_COUNT; m++) {
        used += materials[m].vram_bytes;
    }
    printf("VRAM: materials=%lu free=%lu texture_size=%d stream_ram=%lu\n",
           (unsigned long)used,
           (unsigned long)pvr_mem_available(),
           PBR_TEX_SIZE,
           (unsigned long)(stream_pool_used * sizeof(ksma_meshr_blk_t)));
}

/* Print the chip's error counts and the draws left out, once, at the end. */
static void print_end_counts(void) {
    sh4der_pvrx_ta_t ta_now;
    uint32_t i;

    sh4der_pvrx_ta_errors(&ta_now);
    printf("pbr_materials: ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu skipped_draws=%lu\n",
           sh4der_pvrx_ta_opb_switches(),
           (unsigned long)skipped_draws);
}

/* Load everything the scene needs. Prints which step failed and returns false if one does. */
static bool load_scene(void) {
    if (!hacc_hud_init(&perf_hud)) {
        printf("pbr_materials: HUD setup FAILED\n");
        return false;
    }
    if (!build_objects()) {
        printf("pbr_materials: mesh setup FAILED\n");
        return false;
    }
    if (!init_materials()) {
        printf("pbr_materials: material setup FAILED\n");
        return false;
    }
    if (!dress_objects()) {
        printf("pbr_materials: stream setup FAILED\n");
        return false;
    }
    init_view();
    compile_flat_headers();
    return true;
}

int main(void) {
    pvr_init_params_t params = {
        .opb_sizes = { PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_32, PVR_BINSIZE_0,
                       PVR_BINSIZE_0 },
        .vertex_buf_size = VBUF_BYTES,
        .autosort_disabled = AUTOSORT_OFF,
        .opb_overflow_count = OPB_OVERFLOW
    };
    uint32_t m;

    sh4der_reset_install();
    if (pvr_init(&params) != 0) {
        printf("pbr_materials: pvr_init FAILED\n");
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(0.05f, 0.07f, 0.14f);
#ifdef HACC_NETSHOT_PREFIX
    sh4der_netshot_files(HACC_NETSHOT_PREFIX);
#endif

    if (load_scene()) {
        print_vram();
        calibrate_sets();
#ifdef HACC_NETSHOT_PREFIX
        run_screenshots();
#else
        run_live_show();
#endif
    }

    sh4der_pvrx_wait_idle();
    print_end_counts();
    hacc_hud_shutdown(&perf_hud);
    for (m = 0u; m < (uint32_t)MAT_COUNT; m++) {
        hacc_pbr_material_shutdown(&materials[m]);
    }
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    printf("pbr_materials: clean exit\n");
    return 0;
}
