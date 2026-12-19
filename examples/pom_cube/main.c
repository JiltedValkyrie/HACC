/*
 * HACC (Holly ACC2): one brick cube with parallax occlusion
 *
 * A brick cube turns in the middle of the screen while a point light circles it. The brick
 * texture repeats 3 times across each face. The material has its parallax stage switched
 * on: the relief is cut into 8 steps, so the bricks stand proud of the mortar, and the
 * nearest plane casts one dark shadow layer into the joints below it. Steps whose cut-out
 * would match the one above are not drawn, so brick draws 4 planes. Each frame one light
 * word is worked out for every cube face on the SH-4; the graphics chip does the rest.
 *
 * The cube is dressed twice in the same material: once with the parallax planes and once
 * flat (albedo and bump only). The program runs for 48 seconds and ends by itself, in two
 * rounds of two parts. For 12 seconds the whole cube switches on the clock: 4 seconds with
 * parallax, then 2 without, twice. For the next 12 seconds the screen is split down the
 * middle: the flat cube on the left, the parallax cube on the right, a white line between
 * them and a label under each half (hacc/ui/split_view.h). The motion runs on through every
 * switch. A label under the HUD says which is shown, and the result has one line for each.
 * START ends it sooner.
 *
 * The screenshot build instead holds the cube still at two angles, near head-on and
 * glancing, and saves each with parallax on, off and split, then ends by itself.
 *
 * The cube is closed, so its faces turned away from the camera are never seen: the material
 * culls them (PVR_CULLING_CW drops the triangles that run clockwise in the picture; every
 * face of this cube runs counter-clockwise seen from outside), which halves what the chip
 * bins and shades for the cube.
 *
 * Diagnostic mode (screenshot build only, off by default): built with -DPOM_CUBE_DIAG as
 * well as the screenshot prefix, it saves the four pictures and then times the same frame
 * with one part of the drawing changed at a time, printing one "pom_cube diag:" line for
 * each case (see run_diag).
 *
 * File: examples/pom_cube/main.c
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
#include "hacc/core/palette_format.h"
#include "hacc/core/punch_through.h"
#include "hacc/effects/material/pbr_material.h"
#include "hacc/hybrid/bump_light_word.h"
#include "hacc/ui/perf_hud.h"
#include "hacc/ui/split_view.h"
#include "pbr_baked_mips.h"
#include <arch/timer.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#if defined(POM_CUBE_DIAG) && !defined(HACC_NETSHOT_PREFIX)
#error "The diagnostic mode is part of the screenshot build: define HACC_NETSHOT_PREFIX too."
#endif

/*
 * How the brick looks. The brick texture size is picked at load time by
 * hacc_pbr_pick_texture_set from the widest a face edge can get on screen (brick_face_px):
 * about 280 pixels with the texture repeated 3 times, so the 64 x 64 set is the largest that
 * puts at most one texel on a pixel. The bump and height textures have no mipmaps; the 128
 * set at this size puts more than one texel on a pixel and the chip's texture cache misses
 * far more often. Distances below
 * are given in texels of the 128 set; the 64 set has half as many over the same tile, so the
 * ratios stay the same.
 *   BRICK_TILES          how often the brick texture repeats across one cube face. Set in
 *                        the mesh's texture coordinates, so the flat dressing tiles the same
 *                        way: the parallax tiling setting only applies to the parallax planes
 *   POM_HEIGHT_RATIO     depth of the relief, as a fraction of one texture tile: about 10
 *                        texels, 2.5 times the joint width. The joint floor shows head-on
 *                        and is hidden once a face turns more than about 23 degrees away
 *   POM_STEPS            steps the relief is cut into
 *   POM_SHADOW_LAYERS    dark shadow layers, from the nearest planes
 *   POM_SHADOW_OFFSET    how far a shadow falls, in texture tiles: 2 texels, half a joint
 *   POM_REFERENCE_PLANE  0: the relief stands out of the cube, so the cube keeps its whole
 *                        outline and the bricks stand proud past its edges
 *   POM_TILING           1: the mesh's texture coordinates already carry BRICK_TILES
 */
#define BRICK_TILES         3.0f
#define BRICK_CULLING       PVR_CULLING_CW
#define POM_HEIGHT_RATIO    0.08f
#define POM_STEPS           8u
#define POM_SHADOW_LAYERS   1u
#define POM_SHADOW_OFFSET   0.016f
#define POM_REFERENCE_PLANE 0.0f
#define POM_TILING          1.0f

/* The cube: one square a face, so 6 strips of 4 vertices. */
#define BOX_FACES           6u
#define FACE_VTX            4u
#define CUBE_VTX            (BOX_FACES * FACE_VTX)
#define CUBE_SEND           (BOX_FACES * FACE_VTX)
#define CUBE_STRIP_WORDS    (BOX_FACES * (1u + FACE_VTX))
#define CUBE_HALF           0.95f
#define CUBE_Z              5.2f
#define CUBE_Y              0.0f
#define CUBE_TILT           0.5f
#define SPIN_STEP           0.012f

/* Weight of each of two opposite corners in a face's centre. */
#define HALF                0.5f

/*
 * Stream storage for the cube. With parallax: on each plane one stream for each of the
 * brick's 2 layers, plus a cut-out and a shadow, each of CUBE_SEND + 1 blocks, sized for the
 * most planes the material allows; the bake checks the real need. Flat: one stream for each
 * layer, 2 * 25 blocks of 32 bytes, 1600 bytes.
 */
#define BRICK_LAYERS        2u
/* The bump layer's place in the brick's layers, after the albedo. */
#define BRICK_BUMP_LAYER    1u
#define POM_PLANE_EXTRAS    2u
#define STREAM_BLOCKS       (HACC_PBR_POM_STEPS_MAX * (BRICK_LAYERS + POM_PLANE_EXTRAS) * \
                             (CUBE_SEND + 1u))
#define FLAT_BLOCKS         (BRICK_LAYERS * (CUBE_SEND + 1u))

/*
 * The point light. In the live build it circles the cube's centre, a little above it, in
 * view space.
 *   LIGHT_RADIUS     distance from the cube's centre
 *   LIGHT_HEIGHT     height above the cube's centre
 *   LIGHT_HALF_DIST  distance at which the light falls to half brightness
 *   LIGHT_WRAP       how far the light wraps round the bricks: less than the library's
 *                    brick setting, so brick sides turned from the light stay darker than
 *                    lit tops without going black
 */
#define LIGHT_RADIUS        2.4f
#define LIGHT_HEIGHT        1.2f
#define LIGHT_HALF_DIST     4.0f
#define LIGHT_STEP          0.025f
#define LIGHT_BRIGHTNESS    1.0f
#define LIGHT_WRAP          0.5f

/* The camera sits at the origin and looks along +z; x is right and y is up. */
#define VIEW_FOCAL          520.0f
#define VIEW_CX             320.0f
#define VIEW_CY             240.0f
#define VIEW_DEPTH_SCALE    1.0f
#define VIEW_NEAR           0.5f
#define VIEW_FAR            200.0f
#define VIEW_SLOPE_X        (VIEW_CX / VIEW_FOCAL)
#define VIEW_SLOPE_Y        (VIEW_CY / VIEW_FOCAL)
#define VIEW_GUARD_SLOPE    1.5f
#define VIEW_MATRIX_SCALE   1.0f

#define SCR_W               640.0f
#define SCR_H               480.0f
#define Z_SKY               0.01f
#define Z_HUD               25.0f
#define COL_WHITE           0xffffffffu
#define COL_SKY_TOP         0xff0b1228u
#define COL_SKY_BOT         0xff283e72u

/* The mode label sits just under the HUD card. */
#define LABEL_X             HACC_HUD_CARD_X
#define LABEL_Y             (HACC_HUD_CARD_BOTTOM + 4.0f)

/*
 * The split screen: its line runs the screen's full height, its labels sit SPLIT_LABEL_UP
 * pixels above the bottom, and both are drawn at depth Z_SPLIT, under the HUD.
 */
#define SPLIT_LABEL_UP      40.0f
#define Z_SPLIT             15.0f

/*
 * How long the live build runs, and its clock. Each round has two parts of PART_US: first the
 * whole cube switches between parallax and flat (MODE_ON_US on, then the rest of each
 * MODE_CYCLE_US off), then the split screen.
 */
#define RUN_US              48000000u
#define ROUND_US            24000000u
#define PART_US             12000000u
#define MODE_CYCLE_US       6000000u
#define MODE_ON_US          4000000u

/*
 * The screenshot build's two still poses. The light stays at the same place in the cube's
 * own space: up and to the left in front of the face that looks at the camera at spin 0,
 * 58 degrees off that face's normal, so its light rakes across the bricks.
 */
#define SHOT_POSES          2u
#define SHOT_SETTLE_FRAMES  30u
#define SHOT_OFF_FRAMES     2u
#define SHOT_HEAD_SPIN      0.0873f
#define SHOT_GLANCE_SPIN    1.1345f
#define SHOT_TILT           0.0f
#define SHOT_LIGHT_X        (-1.2f)
#define SHOT_LIGHT_Y        1.2f
#define SHOT_LIGHT_Z        (-2.0f)

#define VBUF_BYTES          (1024u * 1024u)
#define OPB_OVERFLOW        3
#define AUTOSORT_OFF        1

/* Frame rate is carried in tenths of a frame per second. */
#define US_PER_SEC_X10      10000000u
#define NS_PER_US           1000u

/*
 * What is drawn: the cube with parallax, the cube flat, or both, one in each half of the
 * screen. The first two are also the indices of the two dressings.
 */
typedef enum draw_mode {
    MODE_POM_ON = 0,
    MODE_POM_OFF,
    MODE_SPLIT,
    MODE_COUNT
} draw_mode_t;

/* The cube's two dressings, indexed by MODE_POM_ON and MODE_POM_OFF. */
#define DRESS_COUNT         2u

/* The time totals of one mode, for the result lines. */
typedef struct run_stats {
    uint32_t frames;
    uint64_t wall_us;
    uint64_t cpu_sum;
    uint64_t gpu_sum;
    uint32_t cpu_worst;
    uint32_t gpu_worst;
} run_stats_t;

/* Where the cube stands and where the light is, for one frame. */
typedef struct cube_pose {
    float      spin;
    float      tilt;
    shz_vec3_t light;
} cube_pose_t;

/* The directions of one box face: its normal, and the way u and v grow across it. */
typedef struct box_face {
    float normal[3];
    float u_dir[3];
    float v_dir[3];
} box_face_t;

/* v runs down the picture, so it grows downwards on the four side faces. */
static const box_face_t box_faces[BOX_FACES] = {
    { {  0.0f,  0.0f, -1.0f }, {  1.0f, 0.0f,  0.0f }, { 0.0f, -1.0f,  0.0f } },
    { {  0.0f,  0.0f,  1.0f }, { -1.0f, 0.0f,  0.0f }, { 0.0f, -1.0f,  0.0f } },
    { {  1.0f,  0.0f,  0.0f }, {  0.0f, 0.0f,  1.0f }, { 0.0f, -1.0f,  0.0f } },
    { { -1.0f,  0.0f,  0.0f }, {  0.0f, 0.0f, -1.0f }, { 0.0f, -1.0f,  0.0f } },
    { {  0.0f,  1.0f,  0.0f }, {  1.0f, 0.0f,  0.0f }, { 0.0f,  0.0f, -1.0f } },
    { {  0.0f, -1.0f,  0.0f }, {  1.0f, 0.0f,  0.0f }, { 0.0f,  0.0f,  1.0f } }
};

static const char *const mode_labels[MODE_COUNT] = {
    "POM ON",
    "POM OFF",
    "SPLIT"
};

static const char *const mode_names[MODE_COUNT] = {
    "on",
    "off",
    "split"
};

/*
 * One baked brick texture, from its array name and its macro prefix in pbr_baked_mips.h. The
 * albedo is filtered; the bump texture is point sampled. Both keep their mipmap chains, so
 * where a face is small on screen the chip reads a smaller level. The height texture is
 * point sampled and has no chain.
 */
#define BRICK_ALBEDO(data, PREFIX) \
    { data, PREFIX##_BYTES, PREFIX##_FMT, PREFIX##_W, PREFIX##_H, PVR_FILTER_BILINEAR, \
      PREFIX##_MIPS != 0 }
#define BRICK_BUMP(data, PREFIX) \
    { data, PREFIX##_BYTES, PREFIX##_FMT, PREFIX##_W, PREFIX##_H, PVR_FILTER_NONE, \
      PREFIX##_MIPS != 0 }
#define BRICK_POINT(data, PREFIX) \
    { data, PREFIX##_BYTES, PREFIX##_FMT, PREFIX##_W, PREFIX##_H, PVR_FILTER_NONE, false }

static const hacc_pbr_texture_src_t brick_albedo_128 =
    BRICK_ALBEDO(pbr_brick_128_albedo, PBR_BRICK_128_ALBEDO);
static const hacc_pbr_texture_src_t brick_bump_128 =
    BRICK_BUMP(pbr_brick_128_bump, PBR_BRICK_128_BUMP);
static const hacc_pbr_texture_src_t brick_height_128 =
    BRICK_POINT(pbr_brick_128_height, PBR_BRICK_128_HEIGHT);
static const hacc_pbr_texture_src_t brick_albedo_64 =
    BRICK_ALBEDO(pbr_brick_64_albedo, PBR_BRICK_64_ALBEDO);
static const hacc_pbr_texture_src_t brick_bump_64 =
    BRICK_BUMP(pbr_brick_64_bump, PBR_BRICK_64_BUMP);
static const hacc_pbr_texture_src_t brick_height_64 =
    BRICK_POINT(pbr_brick_64_height, PBR_BRICK_64_HEIGHT);

/*
 * The brick sizes offered to hacc_pbr_pick_texture_set. The baker also writes a 256 set; it
 * is left out because a face never reaches the 768 pixels it would need at 3 tiles, so it
 * could never be picked and would only take RAM.
 */
enum {
    BRICK_SET_128,
    BRICK_SET_64,
    BRICK_SET_COUNT
};
static const hacc_pbr_texture_set_t brick_sets[BRICK_SET_COUNT] = {
    [BRICK_SET_128] = { 128u, &brick_albedo_128, &brick_bump_128, &brick_height_128 },
    [BRICK_SET_64] = { 64u, &brick_albedo_64, &brick_bump_64, &brick_height_64 }
};
/* The size picked at load time (pick_brick_set). */
static const hacc_pbr_texture_set_t *brick_picked = &brick_sets[BRICK_SET_64];
/* The size the material is built from: the picked one, or 128 in one diagnostic set-up. */
static const hacc_pbr_texture_set_t *brick_set = &brick_sets[BRICK_SET_64];

static ksma_mesh_vtx_t cube_vtx[CUBE_VTX];
static uint16_t cube_strips[CUBE_STRIP_WORDS];
static hacc_bump_frame_t cube_frames[CUBE_SEND];
static shz_vec3_t cube_centres[CUBE_SEND];
static uint32_t cube_words[CUBE_SEND];
static ksma_mesh_t cube_mesh;
/* The mesh is sent through the material's own headers; this one is only pointed at. */
static ksma_mesh_hdr_t unused_mesh_hdr;

static hacc_pbr_material_t brick;
/* The cube dressed with the parallax planes, and flat in the same material. */
static hacc_pbr_mesh_t cube_dress[DRESS_COUNT];
static ksma_meshr_blk_t stream_pool[STREAM_BLOCKS];
static ksma_meshr_blk_t flat_pool[FLAT_BLOCKS];
static shz_mat4x4_t cube_matrix;

static ksma_mesh_view_t view;
static pvr_poly_hdr_t hdr_sky;
static hacc_hud_t perf_hud;
/* The split screen of MODE_SPLIT, and the user clip mode the brick's headers hold now. */
static hacc_split_view_t split;
static pvr_clip_mode_t brick_clip_mode = PVR_USERCLIP_DISABLE;

/* How often the brick texture repeats across a face; the diagnostic mode changes it. */
static float brick_tiles = BRICK_TILES;
/* What the HUD adds to the chip's time, measured at start; the result lines include it. */
static uint32_t hud_gpu_us;

/* Frames in which the cube was left out because it could not go unclipped. */
static uint32_t skipped_draws;
/* Set when the chip did not finish a frame. Nothing more is rendered after that. */
static bool chip_fatal;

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
 * Build one cube face: four corners, u and v from 0 to brick_tiles, and its strip of 4
 * vertices.
 */
static uint16_t *build_face(uint32_t f, uint16_t *list) {
    const box_face_t *face = &box_faces[f];
    const shz_vec3_t n = shz_vec3_init(face->normal[0], face->normal[1], face->normal[2]);
    const shz_vec3_t du = shz_vec3_init(face->u_dir[0], face->u_dir[1], face->u_dir[2]);
    const shz_vec3_t dv = shz_vec3_init(face->v_dir[0], face->v_dir[1], face->v_dir[2]);
    const uint32_t first = f * FACE_VTX;
    uint32_t k;

    /* Corners in strip order: top left, bottom left, top right, bottom right. */
    for (k = 0u; k < FACE_VTX; k++) {
        const float u = (float)(k / 2u);
        const float v = (float)(k % 2u);
        const shz_vec3_t across = shz_vec3_scale(du, 2.0f * u - 1.0f);
        const shz_vec3_t down = shz_vec3_scale(dv, 2.0f * v - 1.0f);
        const shz_vec3_t p = shz_vec3_add(n, shz_vec3_add(across, down));

        put_vertex(&cube_vtx[first + k], shz_vec3_scale(p, CUBE_HALF),
                   u * brick_tiles, v * brick_tiles);
    }
    *list++ = (uint16_t)FACE_VTX;
    for (k = 0u; k < FACE_VTX; k++) {
        *list++ = (uint16_t)(first + k);
    }
    return list;
}

/*
 * The texture directions of one triangle, from its positions and texture coordinates, with
 * the normal turned away from the cube's centre.
 */
static hacc_bump_frame_t triangle_frame(const ksma_mesh_vtx_t *a,
                                        const ksma_mesh_vtx_t *b,
                                        const ksma_mesh_vtx_t *c) {
    const shz_vec3_t p0 = shz_vec3_init(a->x, a->y, a->z);
    const shz_vec3_t e1 = shz_vec3_sub(shz_vec3_init(b->x, b->y, b->z), p0);
    const shz_vec3_t e2 = shz_vec3_sub(shz_vec3_init(c->x, c->y, c->z), p0);
    const float du1 = b->u - a->u;
    const float dv1 = b->v - a->v;
    const float du2 = c->u - a->u;
    const float dv2 = c->v - a->v;
    shz_vec3_t u_axis = shz_vec3_sub(shz_vec3_scale(e1, dv2), shz_vec3_scale(e2, dv1));
    shz_vec3_t v_axis = shz_vec3_sub(shz_vec3_scale(e2, du1), shz_vec3_scale(e1, du2));
    shz_vec3_t normal = shz_vec3_cross(e1, e2);

    /* A mirrored texture turns both axes round. */
    if (du1 * dv2 - du2 * dv1 < 0.0f) {
        u_axis = shz_vec3_neg(u_axis);
        v_axis = shz_vec3_neg(v_axis);
    }
    if (shz_vec3_dot(normal, p0) < 0.0f) {
        normal = shz_vec3_neg(normal);
    }
    return hacc_bump_frame_make(u_axis, v_axis, normal);
}

/* The centre of a square face from two opposite corners. */
static shz_vec3_t face_centre(const ksma_mesh_vtx_t *a, const ksma_mesh_vtx_t *d) {
    const shz_vec3_t sum = shz_vec3_init(a->x + d->x, a->y + d->y, a->z + d->z);

    return shz_vec3_scale(sum, HALF);
}

/*
 * For each vertex the cube sends: the frame and centre of its whole face. Both triangles of
 * a face then get the same light word, so the light is even across the face and shows no
 * seam along the diagonal. The first two vertices of a strip complete no triangle; their
 * words are never shown.
 */
static void build_frames(void) {
    const uint16_t *list = cube_strips;
    const uint16_t *const end = list + CUBE_STRIP_WORDS;
    uint32_t sent = 0u;

    while (list < end) {
        const uint32_t n = *list++;
        const ksma_mesh_vtx_t *tl = &cube_vtx[list[0]];
        const ksma_mesh_vtx_t *bl = &cube_vtx[list[1]];
        const ksma_mesh_vtx_t *tr = &cube_vtx[list[2]];
        const ksma_mesh_vtx_t *br = &cube_vtx[list[n - 1u]];
        const hacc_bump_frame_t frame = triangle_frame(tl, bl, tr);
        const shz_vec3_t centre = face_centre(tl, br);
        uint32_t k;

        for (k = 0u; k < n; k++) {
            cube_frames[sent] = frame;
            cube_centres[sent] = centre;
            sent++;
        }
        list += n;
    }
}

/* Build the cube mesh. Returns false when it is refused. */
static bool build_cube(void) {
    uint16_t *list = cube_strips;
    uint32_t f;

    for (f = 0u; f < BOX_FACES; f++) {
        list = build_face(f, list);
    }
    if (ksma_mesh_adopt(&cube_mesh, cube_vtx, CUBE_VTX, cube_strips, CUBE_STRIP_WORDS,
                        &unused_mesh_hdr, NULL) == 0) {
        return false;
    }
    build_frames();
    return true;
}

/*
 * Give the parallax dress its cells in the room left in the stream pool after its planes.
 * When they do not fit, the planes are sent whole. Prints the vertices sent either way.
 */
static void dress_cells(uint32_t used) {
    hacc_pbr_mesh_t *inst = &cube_dress[MODE_POM_ON];
    hacc_pom_cells_t cells;
    uint32_t whole;

    hacc_pom_cells_defaults(&cells);
    if (!hacc_pbr_mesh_bake_cells(inst, &brick, &cube_mesh, &cells, &stream_pool[used],
                                  STREAM_BLOCKS - used)) {
        printf("pom_cube: no room for cells, planes sent whole\n");
    }
    hacc_pbr_mesh_use_cells(inst, false);
    whole = hacc_pbr_mesh_sent_vertices(inst);
    hacc_pbr_mesh_use_cells(inst, true);
    printf("pom_cube: cells=%s sent_vtx=%lu whole=%lu\n", inst->cells_on ? "on" : "none",
           (unsigned long)hacc_pbr_mesh_sent_vertices(inst), (unsigned long)whole);
}

/* Dress the cube in brick twice: with the parallax planes, sent over their cells, and flat. */
static bool dress_cube(void) {
    const uint32_t need = hacc_pbr_mesh_blocks(&brick, cube_mesh.send_count);
    const uint32_t need_flat = hacc_pbr_mesh_blocks_flat(&brick, cube_mesh.send_count);

    if (need > STREAM_BLOCKS || need_flat > FLAT_BLOCKS) {
        return false;
    }
    if (!hacc_pbr_mesh_bake(&cube_dress[MODE_POM_ON], &brick, &cube_mesh, stream_pool,
                            need)) {
        return false;
    }
    dress_cells(need);
    return hacc_pbr_mesh_bake_flat(&cube_dress[MODE_POM_OFF], &brick, &cube_mesh, flat_pool,
                                   need_flat);
}

/*
 * The widest one face edge can get on screen, in pixels: the edge's full length seen square
 * on at the nearest depth any point of the spinning cube reaches (a corner, CUBE_HALF times
 * the square root of 3 in front of the centre). Texels run along an edge, so this bounds the
 * screen size of the texture across a face from above.
 */
static float brick_face_px(void) {
    const float nearest = CUBE_Z - CUBE_HALF * shz_sqrtf(3.0f);

    return shz_divf(VIEW_FOCAL * 2.0f * CUBE_HALF, nearest);
}

/* Pick the brick texture size for the cube, once at load time, and print it. */
static void pick_brick_set(void) {
    const float face_px = brick_face_px();

    brick_picked = hacc_pbr_pick_texture_set(brick_sets, BRICK_SET_COUNT, BRICK_TILES,
                                             face_px);
    brick_set = brick_picked;
    printf("pom_cube: texture side=%u face_px=%lu tiles=%lu\n", (unsigned)brick_picked->side,
           (unsigned long)face_px, (unsigned long)BRICK_TILES);
}

/*
 * Build the brick material with its parallax stage on, and dress the cube in it. The bump
 * layer lights the albedo at twice strength, so a fully lit brick shows brighter than its
 * albedo. culling applies to every header of the material: layers, cut-outs and shadow.
 */
static bool init_brick(int culling) {
    hacc_pbr_material_def_t def;

    hacc_pbr_def_surface(&def, brick_set->albedo, brick_set->bump, culling);
    def.layers[BRICK_BUMP_LAYER].kind = HACC_PBR_LAYER_BUMP_MUL2;
    hacc_pbr_def_enable_pom(&def, brick_set->height);
    def.pom.height_ratio = POM_HEIGHT_RATIO;
    def.pom.steps = POM_STEPS;
    def.pom.reference_plane = POM_REFERENCE_PLANE;
    def.pom.render_shadows = true;
    def.pom.shadow_layers = POM_SHADOW_LAYERS;
    def.pom.shadow_offset = POM_SHADOW_OFFSET;
    def.pom.tiling = POM_TILING;
    if (!hacc_pbr_material_init(&brick, &def)) {
        return false;
    }
    return dress_cube();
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

/*
 * Compile the sky's header (flat colour behind everything) and set up the split screen, whose
 * labels name the flat half and the parallax half.
 */
static void compile_flat_headers(void) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    pvr_poly_compile(&hdr_sky, &cxt);
    hacc_split_init(&split, SCR_H, SCR_H - SPLIT_LABEL_UP, Z_SPLIT);
    hacc_split_set_labels(&split, mode_labels[MODE_POM_OFF], mode_labels[MODE_POM_ON]);
}

/* Where the light is in view space for a point in its circle round the cube. */
static shz_vec3_t light_orbit(float phase) {
    const shz_sincos_t round = shz_sincosf(phase);

    return shz_vec3_init(LIGHT_RADIUS * round.cos, CUBE_Y + LIGHT_HEIGHT,
                         CUBE_Z + LIGHT_RADIUS * round.sin);
}

/*
 * Work out the light word of every cube face for the pose's light (view space) and store it
 * in the dressings mode draws: one, or both for the split screen. The light is first brought
 * into the cube's own space: moved by the cube's position, then turned back through the
 * cube's own turn and tilt.
 */
static void update_light_words(const cube_pose_t *pose, draw_mode_t mode) {
    const shz_vec3_t from_cube = shz_vec3_sub(pose->light, shz_vec3_init(0.0f, CUBE_Y, CUBE_Z));
    const float inv_r_sqr = shz_invf(LIGHT_HALF_DIST * LIGHT_HALF_DIST);
    shz_vec3_t local;
    uint32_t d;

    shz_xmtrx_init_rotation_x(-pose->tilt);
    shz_xmtrx_rotate_y(-pose->spin);
    local = shz_xmtrx_transform_vec3(from_cube);
    hacc_bump_diffuse_words_point(cube_frames, cube_centres, CUBE_SEND, local, inv_r_sqr,
                                  LIGHT_WRAP, LIGHT_BRIGHTNESS, cube_words);
    for (d = 0u; d < DRESS_COUNT; d++) {
        if (mode == MODE_SPLIT || (uint32_t)mode == d) {
            hacc_pbr_mesh_set_words(&cube_dress[d], &brick, HACC_PBR_WORD_DIFFUSE, cube_words);
        }
    }
}

/*
 * Make the brick's headers draw only inside the user clip rectangle (split screen) or
 * everywhere. Patches them only when the mode changes.
 */
static void use_brick_clip(pvr_clip_mode_t mode) {
    if (mode == brick_clip_mode) {
        return;
    }
    hacc_pbr_material_set_clip(&brick, mode);
    brick_clip_mode = mode;
}

/*
 * The parts of the cube that are drawn. Every part is drawn except in the diagnostic mode,
 * which leaves one out at a time to time it.
 */
#define PART_OPAQUE         0x01u
#define PART_PUNCH          0x02u
#define PART_BUMP           0x04u
#define PART_SHADOW         0x08u
#define PART_TRANSLUCENT    0x10u
#define PARTS_ALL           (PART_OPAQUE | PART_PUNCH | PART_BUMP | PART_SHADOW | \
                             PART_TRANSLUCENT)
static uint32_t cube_parts = PARTS_ALL;

/* How many times one frame sends the whole cube mesh into each list. */
typedef struct send_counts {
    uint32_t opaque;
    uint32_t punch;
    uint32_t translucent;
} send_counts_t;

/*
 * The sends of the brick layers in the translucent list for dress: one a drawn plane for each
 * layer (one fewer for the opaque albedo, whose deepest plane is in the opaque list), or one
 * for each non-opaque layer when flat.
 */
static uint32_t layer_sends(const hacc_pbr_mesh_t *dress, uint32_t parts) {
    uint32_t sends = 0u;
    uint32_t layer;

    for (layer = 0u; layer < brick.layer_count; layer++) {
        const bool opaque = hacc_pbr_kind_is_opaque(brick.layers[layer].kind);

        if (!opaque && (parts & PART_BUMP) == 0u) {
            continue;
        }
        if (hacc_pbr_mesh_has_pom(dress)) {
            sends += opaque ? dress->planes - 1u : dress->planes;
        } else if (!opaque) {
            sends++;
        }
    }
    return sends;
}

/* What one frame sends for the cube dressed as dress, with the parts in parts drawn. */
static send_counts_t count_sends(const hacc_pbr_mesh_t *dress, uint32_t parts) {
    send_counts_t c = { 0u, 0u, 0u };

    if ((parts & PART_OPAQUE) != 0u) {
        c.opaque = 1u;
    }
    if ((parts & PART_PUNCH) != 0u && hacc_pbr_mesh_has_pom(dress)) {
        c.punch = dress->planes - 1u;
    }
    if ((parts & PART_TRANSLUCENT) != 0u) {
        c.translucent = layer_sends(dress, parts);
        if ((parts & PART_SHADOW) != 0u) {
            c.translucent += dress->shadows;
        }
    }
    return c;
}

#ifdef POM_CUBE_DIAG
/*
 * The translucent list with some parts left out, for timing only. It calls the material's
 * own per-part send routines so the polygons are the same as in a full draw.
 */
static uint32_t send_translucent_parts(const hacc_pbr_mesh_t *dress, uint32_t sq) {
    hacc_pbr_mesh_t without_shadow = *dress;
    uint32_t layer;

    for (layer = 0u; layer < dress->layer_count; layer++) {
        const hacc_pbr_layer_t *l = &brick.layers[layer];
        const bool opaque = hacc_pbr_kind_is_opaque(l->kind);

        if (!opaque && (cube_parts & PART_BUMP) == 0u) {
            continue;
        }
        if (hacc_pbr_mesh_has_pom(dress)) {
            sq = hacc_pbr_draw_layer_steps_(dress, &brick, layer, sq);
        } else if (!opaque) {
            sq = hacc_pbr_send_(dress, &l->hdr, hacc_pbr_mesh_stream_(dress, layer), sq);
        }
    }
    if ((cube_parts & PART_SHADOW) == 0u) {
        without_shadow.shadows = 0u;
    }
    return hacc_pbr_draw_shadows_(&without_shadow, &brick, sq);
}
#endif

/* Send the cube's translucent layers: all of them, or in the diagnostic mode some. */
static uint32_t send_translucent(const hacc_pbr_mesh_t *dress, uint32_t sq) {
#ifdef POM_CUBE_DIAG
    if (cube_parts != PARTS_ALL) {
        return send_translucent_parts(dress, sq);
    }
#endif
    return hacc_pbr_draw_layers(dress, &brick, sq);
}

/* True when the parts drawn include the cube's part in list. */
static bool list_wanted(pvr_list_t list) {
    if (list == PVR_LIST_OP_POLY) {
        return (cube_parts & PART_OPAQUE) != 0u;
    }
    if (list == PVR_LIST_PT_POLY) {
        return (cube_parts & PART_PUNCH) != 0u;
    }
    return (cube_parts & PART_TRANSLUCENT) != 0u;
}

/* Send the cube's layers into the list that is open: opaque, punch-through or translucent. */
static void send_cube(pvr_list_t list, const hacc_pbr_mesh_t *dress) {
    uint32_t sq;

    if (!list_wanted(list)) {
        return;
    }
    shz_xmtrx_load_4x4(&cube_matrix);
    sq = sh4der_sqsend_begin();
    if (list == PVR_LIST_OP_POLY) {
        sq = hacc_pbr_draw_opaque(dress, &brick, sq);
    } else if (list == PVR_LIST_PT_POLY) {
        sq = hacc_pbr_draw_punch(dress, &brick, sq);
    } else {
        sq = send_translucent(dress, sq);
    }
    sh4der_sqsend_end(sq);
}

/*
 * Send what mode draws into the open list: one dressing over the whole screen, or for the
 * split screen the flat cube clipped to the left half and the parallax cube to the right.
 */
static void send_mode(pvr_list_t list, draw_mode_t mode) {
    uint32_t side;

    if (mode != MODE_SPLIT) {
        send_cube(list, &cube_dress[mode]);
        return;
    }
    for (side = 0u; side < HACC_SPLIT_SIDES; side++) {
        const draw_mode_t shown = side == HACC_SPLIT_LEFT ? MODE_POM_OFF : MODE_POM_ON;
        const hacc_pbr_mesh_t *dress = &cube_dress[shown];

        if (list == PVR_LIST_PT_POLY && !hacc_pbr_mesh_has_pom(dress)) {
            continue;
        }
        if (hacc_split_clip(&split, list, (hacc_split_side_t)side)) {
            send_cube(list, dress);
        }
    }
    if (list == PVR_LIST_TR_POLY) {
        hacc_split_draw_line(&split);
    }
}

/*
 * Build the cube's matrix for this frame and keep it, so every list draws the cube at the
 * same depth. False, counted, when the cube does not lie wholly inside the guard band.
 */
static bool place_cube(const cube_pose_t *pose) {
    shz_xmtrx_init_translation(0.0f, CUBE_Y, CUBE_Z);
    shz_xmtrx_rotate_y(pose->spin);
    shz_xmtrx_rotate_x(pose->tilt);
    if (ksma_mesh_classify(&cube_mesh, &view, VIEW_MATRIX_SCALE) != KSMA_MESH_FAST) {
        skipped_draws++;
        return false;
    }
    ksma_meshr_xmtrx_apply(&view);
    shz_xmtrx_store_4x4(&cube_matrix);
    return true;
}

/* Draw the HUD and, under it, the label of the mode shown. */
static void draw_hud(draw_mode_t mode) {
    hacc_hud_draw(&perf_hud, Z_HUD);
    hacc_hud_draw_text(&perf_hud, LABEL_X, LABEL_Y, Z_HUD, HACC_HUD_COL_TEXT,
                       mode_labels[mode]);
}

/*
 * Render one frame of the cube in pose, drawn as mode. The CPU time reported stops before the
 * HUD and the labels are drawn, so it counts the scene. cpu_us and gpu_us receive the frame's
 * times in microseconds.
 */
static void render_frame(const cube_pose_t *pose, draw_mode_t mode, bool show_hud,
                         uint32_t *cpu_us, uint32_t *gpu_us) {
    const uint64_t t0 = timer_us_gettime64();
    bool drawn;
    uint64_t t1;
    pvr_stats_t st;

    *cpu_us = 0u;
    *gpu_us = 0u;
    if (chip_fatal) {
        return;
    }
    use_brick_clip(mode == MODE_SPLIT ? PVR_USERCLIP_INSIDE : PVR_USERCLIP_DISABLE);
    update_light_words(pose, mode);
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&hdr_sky, 0.0f, 0.0f, SCR_W, SCR_H, Z_SKY,
                 0.0f, 0.0f, 1.0f, 1.0f, COL_SKY_TOP, COL_SKY_BOT);
    drawn = place_cube(pose);
    if (drawn) {
        send_mode(PVR_LIST_OP_POLY, mode);
    }
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_PT_POLY);
    if (drawn) {
        send_mode(PVR_LIST_PT_POLY, mode);
    }
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    if (drawn) {
        send_mode(PVR_LIST_TR_POLY, mode);
    }
    t1 = timer_us_gettime64();
    if (mode == MODE_SPLIT) {
        hacc_split_draw_labels(&split, &perf_hud);
    }
    if (show_hud) {
        draw_hud(mode);
    }
    pvr_list_finish();
    if (sh4der_pvrx_scene_finish() < 0 || sh4der_pvrx_wait_idle() != 0) {
        printf("pom_cube: the chip did not finish a frame, stopping\n");
        chip_fatal = true;
        return;
    }
    *cpu_us = (uint32_t)(t1 - t0);
    if (pvr_get_stats(&st) == 0) {
        *gpu_us = (uint32_t)(st.rnd_last_time / NS_PER_US);
    }
}

/* Measure what the HUD adds to the chip's time, so its samples can leave it out. */
static void calibrate_hud(void) {
    cube_pose_t pose;
    uint32_t cpu = 0u;
    uint32_t gpu_plain = 0u;
    uint32_t gpu_hud = 0u;

    pose.spin = 0.0f;
    pose.tilt = CUBE_TILT;
    pose.light = light_orbit(0.0f);
    render_frame(&pose, MODE_POM_ON, false, &cpu, &gpu_plain);
    render_frame(&pose, MODE_POM_ON, true, &cpu, &gpu_hud);
    if (gpu_hud > gpu_plain) {
        hud_gpu_us = gpu_hud - gpu_plain;
        hacc_hud_set_gpu_discount(&perf_hud, hud_gpu_us);
    }
}

/* True while START is held on the first controller. */
static bool start_pressed(void) {
    maple_device_t *dev = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
    cont_state_t *st;

    if (!dev) {
        return false;
    }
    st = (cont_state_t *)maple_dev_status(dev);
    return st && (st->buttons & CONT_START) != 0u;
}

/* Add one frame's times to a mode's totals. */
static void add_frame(run_stats_t *stats, uint32_t cpu, uint32_t gpu, uint64_t wall_us) {
    stats->frames++;
    stats->wall_us += wall_us;
    stats->cpu_sum += cpu;
    stats->gpu_sum += gpu;
    if (cpu > stats->cpu_worst) {
        stats->cpu_worst = cpu;
    }
    if (gpu > stats->gpu_worst) {
        stats->gpu_worst = gpu;
    }
}

/* Frames a second, in tenths, over frames drawn in wall_us. */
static uint32_t fps_tenths(uint32_t frames, uint64_t wall_us) {
    if (wall_us == 0u) {
        return 0u;
    }
    return (uint32_t)(((uint64_t)frames * US_PER_SEC_X10) / wall_us);
}

/*
 * Render one frame, add it to mode's totals and feed the HUD. The HUD's frame rate counts
 * every frame since t_start. False once the chip has failed.
 */
static bool play_frame(const cube_pose_t *pose, draw_mode_t mode, run_stats_t *stats,
                       uint64_t t_start) {
    const uint64_t t0 = timer_us_gettime64();
    uint32_t cpu = 0u;
    uint32_t gpu = 0u;
    uint64_t now;
    uint32_t frames = 0u;
    uint32_t m;

    render_frame(pose, mode, true, &cpu, &gpu);
    if (chip_fatal) {
        return false;
    }
    now = timer_us_gettime64();
    add_frame(&stats[mode], cpu, gpu, now - t0);
    for (m = 0u; m < MODE_COUNT; m++) {
        frames += stats[m].frames;
    }
    hacc_hud_sample(&perf_hud, now, cpu, gpu, fps_tenths(frames, now - t_start));
    return true;
}

#ifdef HACC_NETSHOT_PREFIX
/* One still pose of the screenshot build and the names of its pictures, one for each mode. */
typedef struct shot_pose {
    float       spin;
    const char *name[MODE_COUNT];
} shot_pose_t;

static const shot_pose_t shot_poses[SHOT_POSES] = {
    { SHOT_HEAD_SPIN,   { "head-on",   "head-off",   "head-split" } },
    { SHOT_GLANCE_SPIN, { "glance-on", "glance-off", "glance-split" } }
};

/* Draw pose as mode for `frames` frames, then save its picture. False once the chip fails. */
static bool shoot(const cube_pose_t *pose, const shot_pose_t *shot, draw_mode_t mode,
                  uint32_t frames, run_stats_t *stats, uint64_t t_start) {
    uint32_t f;

    for (f = 0u; f < frames; f++) {
        if (!play_frame(pose, mode, stats, t_start)) {
            return false;
        }
    }
    vid_waitvbl();
    sh4der_netshot(shot->name[mode]);
    return true;
}

/*
 * The view-space place of a light given in the cube's own space, for a cube turned by spin
 * and tilt.
 */
static shz_vec3_t light_from_cube(float spin, float tilt, shz_vec3_t local) {
    shz_xmtrx_init_rotation_y(spin);
    shz_xmtrx_rotate_x(tilt);
    return shz_vec3_add(shz_xmtrx_transform_vec3(local), shz_vec3_init(0.0f, CUBE_Y, CUBE_Z));
}

#ifdef POM_CUBE_DIAG
static void print_sends(const char *tag, const hacc_pbr_mesh_t *dress, uint32_t parts);

/*
 * The diagnostic mode. Each case draws the same still frame, without the HUD, with some
 * parts of the cube left out, DIAG_FRAMES times, and prints the least and the median chip
 * time. The cases run at two poses (near head-on with no tilt, and a three-face view like
 * the live build's) and under several set-ups: culling on and off, fewer steps, the 128 x 128
 * textures in place of the picked ones, and the brick texture once across a face instead of
 * BRICK_TILES times.
 */
#define DIAG_FRAMES         8u
#define DIAG_POSES          2u
#define DIAG_LIVE_SPIN      0.6f
#define DIAG_STEPS_FEW      2u
#define DIAG_STEPS_SOME     4u
#define DIAG_TILES_ONE      1.0f

typedef struct diag_case {
    const char *name;
    draw_mode_t mode;
    uint32_t    parts;
} diag_case_t;

static const diag_case_t diag_cases[] = {
    { "sky",          MODE_POM_OFF, 0u },
    { "flat",         MODE_POM_OFF, PARTS_ALL },
    { "pom",          MODE_POM_ON,  PARTS_ALL },
    { "pom-noshadow", MODE_POM_ON,  PARTS_ALL & ~PART_SHADOW },
    { "pom-nobump",   MODE_POM_ON,  PARTS_ALL & ~PART_BUMP },
    { "pom-cutonly",  MODE_POM_ON,  PART_OPAQUE | PART_PUNCH },
    { "pom-oponly",   MODE_POM_ON,  PART_OPAQUE }
};
#define DIAG_CASES          (sizeof(diag_cases) / sizeof(diag_cases[0]))
/* The cases a set-up other than the first runs: flat and full parallax. */
#define DIAG_SHORT_CASES    3u

static const char *const diag_pose_names[DIAG_POSES] = {
    "head",
    "three-face"
};

/* Sort a few values in place, smallest first. */
static void sort_small(uint32_t *v, uint32_t n) {
    uint32_t i;

    for (i = 1u; i < n; i++) {
        const uint32_t x = v[i];
        uint32_t j = i;

        while (j > 0u && v[j - 1u] > x) {
            v[j] = v[j - 1u];
            j--;
        }
        v[j] = x;
    }
}

/* The still pose number p of the diagnostic mode, with the shots' light. */
static cube_pose_t diag_pose(uint32_t p) {
    const shz_vec3_t light_local = shz_vec3_init(SHOT_LIGHT_X, SHOT_LIGHT_Y, SHOT_LIGHT_Z);
    cube_pose_t pose;

    pose.spin = SHOT_HEAD_SPIN;
    pose.tilt = SHOT_TILT;
    if (p != 0u) {
        pose.spin = DIAG_LIVE_SPIN;
        pose.tilt = CUBE_TILT;
    }
    pose.light = light_from_cube(pose.spin, pose.tilt, light_local);
    return pose;
}

/* Time one case at one pose and print its line. False once the chip has failed. */
static bool diag_time(const char *setup, const diag_case_t *dc, uint32_t p) {
    const cube_pose_t pose = diag_pose(p);
    uint32_t gpu[DIAG_FRAMES];
    uint32_t cpu = 0u;
    uint32_t f;

    cube_parts = dc->parts;
    for (f = 0u; f < DIAG_FRAMES; f++) {
        gpu[f] = 0u;
        render_frame(&pose, dc->mode, false, &cpu, &gpu[f]);
    }
    cube_parts = PARTS_ALL;
    if (chip_fatal) {
        return false;
    }
    sort_small(gpu, DIAG_FRAMES);
    printf("pom_cube diag: setup=%s pose=%s case=%s planes=%lu gpu_min_us=%lu gpu_med_us=%lu",
           setup, diag_pose_names[p], dc->name, (unsigned long)cube_dress[dc->mode].planes,
           (unsigned long)gpu[0], (unsigned long)gpu[DIAG_FRAMES / 2u]);
    print_sends("", &cube_dress[dc->mode], dc->parts);
    printf("\n");
    return true;
}

/* Print a progress line at once, so a freeze can be placed between two steps. */
static void diag_announce(const char *what, const char *name) {
    printf("pom_cube diag: %s %s sending\n", what, name);
    fflush(stdout);
}

/* Time the first `cases` cases at both poses under one set-up. */
static bool diag_setup(const char *setup, uint32_t cases) {
    uint32_t c;
    uint32_t p;

    diag_announce("setup", setup);
    for (p = 0u; p < DIAG_POSES; p++) {
        for (c = 0u; c < cases; c++) {
            if (!diag_time(setup, &diag_cases[c], p)) {
                return false;
            }
        }
    }
    return true;
}

/*
 * Build the brick material again with another culling mode or texture size (brick_set), and
 * dress the cube in it. name says which, for the progress line.
 */
static bool diag_rebuild(const char *name, int culling) {
    diag_announce("rebuild", name);
    if (sh4der_pvrx_wait_idle() != 0) {
        chip_fatal = true;
        return false;
    }
    hacc_pbr_material_shutdown(&brick);
    if (!init_brick(culling)) {
        printf("pom_cube diag: material rebuild FAILED\n");
        return false;
    }
    return true;
}

/* Cut the relief into another number of steps and dress the cube again. */
static bool diag_steps(uint32_t steps) {
    printf("pom_cube diag: steps %lu sending\n", (unsigned long)steps);
    fflush(stdout);
    if (!hacc_pbr_material_set_steps(&brick, steps) || !dress_cube()) {
        printf("pom_cube diag: step change FAILED\n");
        return false;
    }
    return true;
}

/* Time every set-up in turn. Stops at the first failure; the program then ends as usual. */
static void run_diag(void) {
    if (!diag_setup("cull-cw", DIAG_CASES)) {
        return;
    }
    if (!diag_rebuild("cull-none", PVR_CULLING_NONE) || !diag_setup("cull-none", DIAG_CASES)) {
        return;
    }
    if (!diag_rebuild("cull-cw", BRICK_CULLING)) {
        return;
    }
    if (!diag_steps(DIAG_STEPS_FEW) || !diag_setup("steps2", DIAG_SHORT_CASES)) {
        return;
    }
    if (!diag_steps(DIAG_STEPS_SOME) || !diag_setup("steps4", DIAG_SHORT_CASES)) {
        return;
    }
    if (!diag_steps(POM_STEPS)) {
        return;
    }
    brick_set = &brick_sets[BRICK_SET_128];
    if (!diag_rebuild("tex128", BRICK_CULLING) || !diag_setup("tex128", DIAG_SHORT_CASES)) {
        return;
    }
    brick_set = brick_picked;
    if (!diag_rebuild("texpicked", BRICK_CULLING) || !diag_setup("mips", DIAG_SHORT_CASES)) {
        return;
    }
    diag_announce("bump", "nomips");
    if (!hacc_pbr_material_set_bump_mipmap(&brick, false)) {
        printf("pom_cube diag: bump mipmap switch FAILED\n");
        return;
    }
    if (!diag_setup("nomips", DIAG_SHORT_CASES)) {
        return;
    }
    (void)hacc_pbr_material_set_bump_mipmap(&brick, true);
    diag_announce("tiling", "tiles1");
    brick_tiles = DIAG_TILES_ONE;
    if (!build_cube() || !dress_cube()) {
        printf("pom_cube diag: tiling change FAILED\n");
        return;
    }
    (void)diag_setup("tiles1", DIAG_SHORT_CASES);
}
#endif

/*
 * Hold the cube still at each shot pose: settle for a few frames with parallax, save a
 * picture, then draw the same pose flat and split and save each. The screen shows a new frame
 * only from the next vblank, so each later picture draws its pose twice first. Ends early on
 * START. In the diagnostic mode the timed cases follow.
 */
static void run(run_stats_t *stats) {
    const shz_vec3_t light_local = shz_vec3_init(SHOT_LIGHT_X, SHOT_LIGHT_Y, SHOT_LIGHT_Z);
    const uint64_t t_start = timer_us_gettime64();
    uint32_t p;

    for (p = 0u; p < SHOT_POSES && !start_pressed(); p++) {
        const shot_pose_t *shot = &shot_poses[p];
        cube_pose_t pose;

        pose.spin = shot->spin;
        pose.tilt = SHOT_TILT;
        pose.light = light_from_cube(pose.spin, pose.tilt, light_local);
        if (!shoot(&pose, shot, MODE_POM_ON, SHOT_SETTLE_FRAMES, stats, t_start) ||
            !shoot(&pose, shot, MODE_POM_OFF, SHOT_OFF_FRAMES, stats, t_start) ||
            !shoot(&pose, shot, MODE_SPLIT, SHOT_OFF_FRAMES, stats, t_start)) {
            return;
        }
    }
#ifdef POM_CUBE_DIAG
    run_diag();
#endif
}
#else
/* An angle kept inside one full turn. */
static float wrap_turn(float angle) {
    if (angle >= SHZ_F_TAU) {
        return angle - SHZ_F_TAU;
    }
    return angle;
}

/*
 * The mode shown elapsed_us into the run. In the first part of each round, parallax for the
 * first part of each cycle and flat for the rest; in the second part, the split screen.
 */
static draw_mode_t mode_at(uint64_t elapsed_us) {
    if (elapsed_us % ROUND_US >= PART_US) {
        return MODE_SPLIT;
    }
    if (elapsed_us % MODE_CYCLE_US < MODE_ON_US) {
        return MODE_POM_ON;
    }
    return MODE_POM_OFF;
}

/*
 * Turn the cube and circle the light for RUN_US, or until START, switching between the two
 * dressings on the clock. The motion runs on through each switch.
 */
static void run(run_stats_t *stats) {
    const uint64_t t_start = timer_us_gettime64();
    float spin = 0.0f;
    float light_phase = 0.0f;

    while (!chip_fatal && !start_pressed()) {
        const uint64_t elapsed = timer_us_gettime64() - t_start;
        cube_pose_t pose;

        if (elapsed >= RUN_US) {
            break;
        }
        pose.spin = spin;
        pose.tilt = CUBE_TILT;
        pose.light = light_orbit(light_phase);
        if (!play_frame(&pose, mode_at(elapsed), stats, t_start)) {
            break;
        }
        spin = wrap_turn(spin + SPIN_STEP);
        light_phase = wrap_turn(light_phase + LIGHT_STEP);
    }
}
#endif

/* Triangles in one send of the cube mesh: each strip of n vertices makes n - 2. */
static uint32_t cube_triangles(void) {
    return cube_mesh.send_count - 2u * cube_mesh.strip_count;
}

/*
 * Print what one frame of dress sends for the cube in each list, before the chip culls the
 * faces turned away: strips and triangles. The sky and the HUD are not counted.
 */
static void print_sends(const char *tag, const hacc_pbr_mesh_t *dress, uint32_t parts) {
    const send_counts_t c = count_sends(dress, parts);
    const uint32_t strips = cube_mesh.strip_count;

    printf("%s op_strips=%lu pt_strips=%lu tr_strips=%lu tris=%lu",
           tag,
           (unsigned long)(c.opaque * strips),
           (unsigned long)(c.punch * strips),
           (unsigned long)(c.translucent * strips),
           (unsigned long)((c.opaque + c.punch + c.translucent) * cube_triangles()));
}

/* Print one mode's result line. The chip times include the HUD (hud_gpu_us on the last line). */
static void print_mode(draw_mode_t mode, const run_stats_t *stats) {
    const uint32_t frames = stats->frames ? stats->frames : 1u;
    const uint32_t fps_x10 = fps_tenths(stats->frames, stats->wall_us);

    printf("pom_cube: pom=%s frames=%lu cpu_avg_us=%lu cpu_worst_us=%lu gpu_avg_us=%lu "
           "gpu_worst_us=%lu fps=%lu.%lu",
           mode_names[mode],
           (unsigned long)stats->frames,
           (unsigned long)(stats->cpu_sum / frames),
           (unsigned long)stats->cpu_worst,
           (unsigned long)(stats->gpu_sum / frames),
           (unsigned long)stats->gpu_worst,
           (unsigned long)(fps_x10 / 10u),
           (unsigned long)(fps_x10 % 10u));
    if (mode == MODE_SPLIT) {
        /* Each half sends its whole dressing; the clip keeps it to its half of the screen. */
        print_sends(" left:", &cube_dress[MODE_POM_OFF], PARTS_ALL);
        print_sends(" right:", &cube_dress[MODE_POM_ON], PARTS_ALL);
    } else {
        print_sends("", &cube_dress[mode], PARTS_ALL);
    }
    printf("\n");
}

/* Print a line for each mode, then the material, the chip's error counts and the draws left out. */
static void print_result(const run_stats_t *stats) {
    sh4der_pvrx_ta_t ta_now;
    uint32_t mode;
    uint32_t i;

    for (mode = 0u; mode < MODE_COUNT; mode++) {
        print_mode((draw_mode_t)mode, &stats[mode]);
    }
    printf("pom_cube: steps=%lu planes=%lu cull=%s hud_gpu_us=%lu vram=%lu "
           "flat_stream_bytes=%lu skipped_draws=%lu clip_refused=%lu ta_errs=",
           (unsigned long)brick.pom.steps,
           (unsigned long)brick.planes,
           brick.culling == PVR_CULLING_NONE ? "none" : "cw",
           (unsigned long)hud_gpu_us,
           (unsigned long)brick.vram_bytes,
           (unsigned long)(hacc_pbr_mesh_blocks_flat(&brick, cube_mesh.send_count) *
                           sizeof(ksma_meshr_blk_t)),
           (unsigned long)skipped_draws,
           (unsigned long)split.refused);
    sh4der_pvrx_ta_errors(&ta_now);
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", sh4der_pvrx_ta_opb_switches());
}

/* Load everything the scene needs. Prints which step failed and returns false if one does. */
static bool load_scene(void) {
    if (!hacc_hud_init(&perf_hud)) {
        printf("pom_cube: HUD setup FAILED\n");
        return false;
    }
    if (!build_cube()) {
        printf("pom_cube: mesh setup FAILED\n");
        return false;
    }
    pick_brick_set();
    if (!init_brick(BRICK_CULLING)) {
        printf("pom_cube: material setup FAILED\n");
        return false;
    }
    init_view();
    compile_flat_headers();
    return true;
}

int main(void) {
    pvr_init_params_t params = {
        .opb_sizes = { PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_32, PVR_BINSIZE_0,
                       PVR_BINSIZE_32 },
        .vertex_buf_size = VBUF_BYTES,
        .autosort_disabled = AUTOSORT_OFF,
        .opb_overflow_count = OPB_OVERFLOW
    };

    sh4der_reset_install();
    if (pvr_init(&params) != 0) {
        printf("pom_cube: pvr_init FAILED\n");
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    hacc_palette_format_set(HACC_PALETTE_FORMAT_DEFAULT);
    hacc_punch_ref_set(HACC_PUNCH_REF_DEFAULT);
#ifdef HACC_NETSHOT_PREFIX
    sh4der_netshot_files(HACC_NETSHOT_PREFIX);
#endif

    if (load_scene()) {
        run_stats_t stats[MODE_COUNT] = {
            { 0u, 0u, 0u, 0u, 0u, 0u },
            { 0u, 0u, 0u, 0u, 0u, 0u },
            { 0u, 0u, 0u, 0u, 0u, 0u }
        };

        calibrate_hud();
        run(stats);
        print_result(stats);
    }

    sh4der_pvrx_wait_idle();
    hacc_hud_shutdown(&perf_hud);
    hacc_pbr_material_shutdown(&brick);
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    printf("pom_cube: clean exit\n");
    return 0;
}
