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
 * The next three sets show parallax occlusion: one large turning cube in brick, dry stone or
 * ground, split down the middle of the screen. The left half is the plain material; the
 * right half is the same material with its parallax stage switched on, cut into 16 steps with
 * self-shadow. If a parallax set cannot hold 60 frames a second, it is rebuilt with fewer
 * steps at start-up and the change is printed.
 *
 * The comparison sets come last, split the same way, one setting on each side: the brick
 * cube with its bump layer off and on, and the brick cube close up with its bump texture read
 * one texel at a time against bilinear. A label under each half names its setting. Before
 * the show, the bump filter set is timed as two still frames, the whole cube point-filtered
 * and then bilinear, and the cost is printed. The ground's parallax set is also timed at 16
 * steps with its bump texture read as a mipmap chain and as its largest level alone.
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

/*
 * The size of the brick, stone, ground and wood textures: 128 or 256 texels square. One tile
 * covers about 120 screen pixels on the turning objects and up to about 280 on the parallax
 * cube. The colour and bump textures are mipmap chains (pbr_baked_mips.h; the height
 * textures are not), so
 * where a tile is smaller on screen the chip reads a smaller level and the larger size costs
 * video memory, not drawing time. One size serves every set because the parallax sets share
 * the material sets' materials and their upload; a size picked per set would need a second
 * upload of each material.
 */
#ifndef PBR_TEX_SIZE
#define PBR_TEX_SIZE        128
#endif

/*
 * Comparison sets that can be left out of a build.
 *   PBR_SET_SMOOTH       off: the sphere and the crate with one light word for each triangle
 *                        on the left and one for each vertex (hybrid/bump_smooth.h) on the
 *                        right. Probe 15 measured that the chip does not blend the words, so
 *                        the halves look the same; kept for reference
 *   PBR_SET_BUMP_FILTER  on: the brick cube close up, its bump texture read one texel at a
 *                        time on the left and bilinear on the right
 */
#ifndef PBR_SET_SMOOTH
#define PBR_SET_SMOOTH      0
#endif
#ifndef PBR_SET_BUMP_FILTER
#define PBR_SET_BUMP_FILTER 1
#endif

#if PBR_SET_SMOOTH
#include "hacc/hybrid/bump_smooth.h"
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
    "BRICK STONE GROUND", \
    "STONE GROUND WOOD", \
    "GROUND WOOD BRICK", \
    "WOOD BRICK STONE", \
    "POM BRICK", \
    "POM STONE", \
    "POM GROUND"
#define SET_NAME_LIST \
    "brick-stone-ground", \
    "stone-ground-wood", \
    "ground-wood-brick", \
    "wood-brick-stone", \
    "pom-brick", \
    "pom-stone", \
    "pom-ground"
#else
#define MATERIALS_SHOWN     5u
#define MATERIAL_LAYERS     12u
#define SET_TITLE_LIST \
    "BRICK STONE GROUND", \
    "STONE GROUND WOOD", \
    "GROUND WOOD PAINT", \
    "WOOD PAINT BRICK", \
    "PAINT BRICK STONE", \
    "POM BRICK", \
    "POM STONE", \
    "POM GROUND"
#define SET_NAME_LIST \
    "brick-stone-ground", \
    "stone-ground-wood", \
    "ground-wood-paint", \
    "wood-paint-brick", \
    "paint-brick-stone", \
    "pom-brick", \
    "pom-stone", \
    "pom-ground"
#endif

/*
 * The parallax sets: brick, dry stone and ground, each on one large cube. The relief is
 * deep on purpose: HACC_PBR_POM_HEIGHT_RATIO_MAX is 0.5.
 *   POM_HEIGHT_RATIO     depth of the relief, as a fraction of one texture tile
 *   POM_STEPS            planes the relief is cut into, before any cut for frame rate: 16 is
 *                        one plane for each height level
 *   POM_SHADOW_LAYERS    dark layers, from the nearest planes
 *   POM_SHADOW_OFFSET    how far a shadow falls, in texture tiles
 *   POM_REFERENCE_PLANE  0: the relief stands out of the cube, so the cube keeps its whole
 *                        outline and the stones stand proud past its edges. The planes reach
 *                        0.12 of the side further than the mesh; the cube stays well inside
 *                        the view at this distance, so classifying by the mesh is enough.
 */
#define POM_SETS            3u
#define POM_HEIGHT_RATIO    0.12f
#define POM_STEPS           16u
#define POM_SHADOW_LAYERS   1u
#define POM_SHADOW_OFFSET   0.03f
#define POM_REFERENCE_PLANE 0.0f
#define POM_TILING          1.0f
/* Room for a set's on-screen title: "<n>/<count> ", its name, then " <steps> STEPS". */
#define SET_TITLE_CHARS     40u

/* The large cube of the parallax sets: alone in the middle of the screen. */
#define POM_CUBE_HALF       0.95f
#define POM_CUBE_Z          5.2f
#define POM_CUBE_TILT       0.5f

/*
 * The split sets (parallax and comparison) draw one object in two halves of the screen
 * (hacc/ui/split_view.h). The line runs down to the text panels, and the labels sit just
 * above them.
 *   SPLIT_LABEL_ABOVE  how far above the panels the labels start, in pixels
 *   Z_SPLIT            depth of the line and the labels
 */
#define SPLIT_LABEL_ABOVE   22.0f
#define Z_SPLIT             15.0f

/*
 * Where the comparison sets stand. The smooth sets bring the sphere or the crate nearer than
 * in the material sets, so the facets show; the filter set brings the brick cube close, so
 * one bump texel covers several pixels.
 */
#define SMOOTH_Z            3.6f
#define FILTER_Z            3.4f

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

/*
 * The parallax sets keep their own streams for the large cube, dressed twice in the same
 * brick, stone and ground materials: once plain, one stream for each layer (2 + 2 + 4), and
 * once with the planes: the same layers on each of up to POM_STEPS planes, a cut-out on each
 * plane but the deepest, and POM_SHADOW_LAYERS shadows.
 */
#define POM_FLAT_LAYERS     8u
#define POM_DEEP_STREAMS    (POM_STEPS * POM_FLAT_LAYERS + POM_SETS * (POM_STEPS - 1u) + \
                             POM_SETS * POM_SHADOW_LAYERS)
#define POM_BLOCKS          ((POM_FLAT_LAYERS + POM_DEEP_STREAMS) * (CUBE_SEND + 1u))
/*
 * Room for the cells of the parallax sets at POM_STEPS with the default cell settings
 * (hacc_pbr_mesh_bake_cells): stone 2,321 blocks, ground 7,389, brick none.
 */
#define POM_CELL_BLOCKS     10240u
#define STREAM_BLOCKS       (MATERIAL_LAYERS * OBJECT_BLOCKS + POM_BLOCKS + POM_CELL_BLOCKS)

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

/*
 * Every object here (cube, sphere, crate, parallax cube) is closed, and its strips are stored
 * the way the parallax cube demo stores its cube, so the chip drops the faces turned away
 * from the camera: PVR_CULLING_CW. An open or two-sided mesh would need PVR_CULLING_NONE.
 */
#define MATERIAL_CULLING    PVR_CULLING_CW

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

/* A comparison set's object that is not one of the three: the parallax sets' large cube. */
#define OBJ_POM_CUBE        OBJ_COUNT

/* What a comparison set changes between its two halves. */
typedef enum compare_kind {
    COMPARE_BUMP = 0,
    COMPARE_SMOOTH,
    COMPARE_FILTER
} compare_kind_t;

/*
 * One comparison set: its title and screenshot name, the labels of its two halves, what it
 * changes, the material, the object (OBJ_SPHERE, OBJ_CRATE or OBJ_POM_CUBE) and how far away
 * the object stands. On the large cube the material is brick, stone or ground, whose plain
 * dressing of that cube the parallax sets already keep.
 */
typedef struct compare_set {
    const char    *title;
    const char    *name;
    const char    *left;
    const char    *right;
    compare_kind_t kind;
    uint32_t       material;
    uint32_t       object;
    float          z;
} compare_set_t;

/* How many comparison sets the build shows: bump off and on, then the switched ones. */
#define COMPARE_SETS        (1u + 2u * (PBR_SET_SMOOTH != 0) + (PBR_SET_BUMP_FILTER != 0))

/*
 * There is one set for each material shown, in which set s starts the row of objects at
 * material s, then the parallax sets, then the comparison sets.
 */
#define POM_FIRST_SET       MATERIALS_SHOWN
#define COMPARE_FIRST_SET   (POM_FIRST_SET + POM_SETS)
#define SET_COUNT           (COMPARE_FIRST_SET + COMPARE_SETS)

/*
 * One object: its mesh, where it stands, how it turns, and for each vertex it sends the
 * texture directions and the light word of the triangle that vertex completes. An object
 * with smooth lighting also keeps a frame and a word for each vertex it sends, from normals
 * averaged round each point; the others leave those NULL.
 */
typedef struct scene_object {
    ksma_mesh_t        mesh;
    hacc_bump_frame_t *frames;
    uint32_t          *words;
    hacc_bump_frame_t *smooth_frames;
    uint32_t          *smooth_words;
    float              x;
    float              z;
    float              tilt;
    float              spin_dir;
    /* False in a frame in which the object was left out because it could not go unclipped. */
    bool               drawn;
} scene_object_t;

/* What one half of a split set draws, and whether its translucent layers are sent. */
typedef struct split_half_draw {
    const hacc_pbr_mesh_t *mesh;
    hacc_pbr_material_t   *mat;
    bool                   layers;
} split_half_draw_t;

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

/* The titles and screenshot names of the material and parallax sets. */
static const char *const set_titles[COMPARE_FIRST_SET] = {
    SET_TITLE_LIST
};

static const char *const set_names[COMPARE_FIRST_SET] = {
    SET_NAME_LIST
};

static const compare_set_t compare_sets[COMPARE_SETS] = {
    { "BUMP OFF ON", "split-bump", "BUMP OFF", "BUMP ON",
      COMPARE_BUMP, MAT_BRICK, OBJ_POM_CUBE, POM_CUBE_Z },
#if PBR_SET_SMOOTH
    { "SMOOTH SPHERE", "split-smooth-sphere", "FLAT", "SMOOTH",
      COMPARE_SMOOTH, MAT_STONE, OBJ_SPHERE, SMOOTH_Z },
    { "SMOOTH CRATE", "split-smooth-crate", "FLAT", "SMOOTH",
      COMPARE_SMOOTH, MAT_WOOD, OBJ_CRATE, SMOOTH_Z },
#endif
#if PBR_SET_BUMP_FILTER
    { "BUMP FILTER", "split-bump-filter", "POINT", "BILINEAR",
      COMPARE_FILTER, MAT_BRICK, OBJ_POM_CUBE, FILTER_Z },
#endif
};

/* The labels of the two halves of every parallax set. */
static const char *const pom_split_labels[HACC_SPLIT_SIDES] = {
    "POM OFF",
    "POM ON"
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
/* Bump filter changes the material refused. */
static uint32_t filter_refused;

/*
 * The timed still frames of a comparison set draw the whole object with one half's setting:
 * still_forced says so, still_setting is the half whose setting both halves take, and
 * still_no_layers leaves out the translucent layers too, to time the opaque base alone.
 */
static bool still_forced;
static hacc_split_side_t still_setting;
static bool still_no_layers;

/*
 * The parallax sets. One cube, dressed twice in the set's material (brick, stone or ground,
 * the same material the other sets show): plain (pom_flat_mesh) on the left half of the
 * screen and with its parallax planes (pom_deep_mesh) on the right.
 */
static ksma_mesh_vtx_t pom_cube_vtx[CUBE_VTX];
static uint16_t pom_cube_strips[CUBE_STRIP_WORDS];
static hacc_bump_frame_t pom_cube_frames[CUBE_SEND];
static uint32_t pom_cube_words[CUBE_SEND];
static scene_object_t pom_cube;
static hacc_pbr_mesh_t pom_flat_mesh[POM_SETS];
static hacc_pbr_mesh_t pom_deep_mesh[POM_SETS];
/* Where each parallax mesh's streams start in the pool, and how many blocks it may use. */
static uint32_t pom_deep_first[POM_SETS];
static uint32_t pom_deep_cap[POM_SETS];
/* Each parallax mesh's cell storage, sized for POM_STEPS planes, and its size in blocks. */
static ksma_meshr_blk_t *pom_cell_store[POM_SETS];
static uint32_t pom_cell_cap[POM_SETS];
/* The steps each parallax set draws: POM_STEPS, or fewer after a cut for frame rate. */
static uint32_t pom_steps[POM_SETS];
/* Each set's on-screen title, numbered, with the step count for a parallax set. Load time. */
static char set_labels[SET_COUNT][SET_TITLE_CHARS];

/* The split screen of the parallax and comparison sets. */
static hacc_split_view_t split;
/* The user clip mode every material's headers hold now. */
static pvr_clip_mode_t material_clip_mode = PVR_USERCLIP_DISABLE;
/* The set whose labels the split shows now; SET_COUNT before the first. */
static uint32_t split_labels_set = SET_COUNT;
/* The split object's matrix this frame, and whether it is drawn. */
static shz_mat4x4_t split_matrix;
static bool split_drawn;

#if PBR_SET_SMOOTH
/*
 * Smooth lighting for the sphere and the crate: a frame and a word for each vertex sent, the
 * scratch hacc_bump_smooth_frames uses at load time, and one flag byte for each mesh record
 * for hacc_bump_smooth_unwrap.
 */
#define SMOOTH_MAX_VTX      (SPHERE_VTX > CRATE_VTX ? SPHERE_VTX : CRATE_VTX)
#define SMOOTH_SCRATCH_WORDS \
    ((SMOOTH_MAX_VTX * HACC_BUMP_SMOOTH_SCRATCH_BYTES_PER_VTX + 3u) / 4u)
static hacc_bump_frame_t sphere_smooth_frames[SPHERE_SEND];
static hacc_bump_frame_t crate_smooth_frames[CRATE_SEND];
static uint32_t sphere_smooth_words[SPHERE_SEND];
static uint32_t crate_smooth_words[CRATE_SEND];
static uint32_t smooth_scratch[SMOOTH_SCRATCH_WORDS];
static uint8_t smooth_flags[SMOOTH_MAX_VTX];
#endif

/* True for the parallax sets, which come after the material sets. */
static bool is_pom_set(uint32_t set) {
    return set >= POM_FIRST_SET && set < COMPARE_FIRST_SET;
}

/* True for the comparison sets, which come last. */
static bool is_compare_set(uint32_t set) {
    return set >= COMPARE_FIRST_SET;
}

/* True for the sets drawn split down the middle: the parallax and comparison sets. */
static bool is_split_set(uint32_t set) {
    return set >= POM_FIRST_SET;
}

/* Which parallax set, 0 to POM_SETS - 1, a parallax set is. */
static uint32_t pom_index(uint32_t set) {
    return set - POM_FIRST_SET;
}

/* The comparison a comparison set shows. */
static const compare_set_t *compare_of(uint32_t set) {
    return &compare_sets[set - COMPARE_FIRST_SET];
}

/* The screenshot and log name of set set. */
static const char *set_name(uint32_t set) {
    if (is_compare_set(set)) {
        return compare_of(set)->name;
    }
    return set_names[set];
}

/*
 * The material of parallax set p. The sets follow the material ids (brick, stone, ground),
 * so it is the material the other sets show.
 */
static hacc_pbr_material_t *pom_material(uint32_t p) {
    return &materials[p];
}

/* The title shown for set set, written at load time. */
static const char *set_title(uint32_t set) {
    return set_labels[set];
}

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
    obj->smooth_frames = NULL;
    obj->smooth_words = NULL;
    obj->drawn = false;
    build_frames(&obj->mesh, frames);
    return true;
}

/* Say where an object stands and how it turns. */
static void place_object(scene_object_t *obj, float x, float z, float tilt, float spin_dir) {
    obj->x = x;
    obj->z = z;
    obj->tilt = tilt;
    obj->spin_dir = spin_dir;
}

#if PBR_SET_SMOOTH
/*
 * Give an object smooth lighting: one frame for each vertex it sends, from normals averaged
 * round each point within the default angle limit, so the crate's flat faces stay flat.
 */
static void add_smooth_frames(scene_object_t *obj, hacc_bump_frame_t *frames, uint32_t *words) {
    hacc_bump_smooth_frames(&obj->mesh, HACC_PBR_SMOOTH_ANGLE_DEFAULT, smooth_scratch, frames);
    obj->smooth_frames = frames;
    obj->smooth_words = words;
}

/* Smooth lighting for the sphere and the crate, used by the smooth comparison sets. */
static void build_smooth_objects(void) {
    add_smooth_frames(&objects[OBJ_SPHERE], sphere_smooth_frames, sphere_smooth_words);
    add_smooth_frames(&objects[OBJ_CRATE], crate_smooth_frames, crate_smooth_words);
}
#endif

/* Build the three objects. Returns false when a mesh is refused. */
static bool build_objects(void) {
    build_box(cube_vtx, cube_strips, CUBE_CELLS, CUBE_HALF, CUBE_ROUND);
    build_sphere();
    build_box(crate_vtx, crate_strips, CRATE_CELLS, CRATE_HALF, CRATE_ROUND);
    build_box(pom_cube_vtx, pom_cube_strips, CUBE_CELLS, POM_CUBE_HALF, CUBE_ROUND);
    place_object(&objects[OBJ_CUBE], -OBJECT_SPACING, OBJECT_Z, TILT_BOX, SPIN_FORWARD);
    place_object(&objects[OBJ_SPHERE], 0.0f, OBJECT_Z, TILT_SPHERE, SPIN_BACKWARD);
    place_object(&objects[OBJ_CRATE], OBJECT_SPACING, OBJECT_Z, TILT_BOX, SPIN_FORWARD);
    place_object(&pom_cube, 0.0f, POM_CUBE_Z, POM_CUBE_TILT, SPIN_FORWARD);
    if (!adopt_object(&objects[OBJ_CUBE], cube_vtx, CUBE_VTX, cube_strips,
                      CUBE_STRIP_WORDS, cube_frames, cube_words) ||
        !adopt_object(&objects[OBJ_SPHERE], sphere_vtx, SPHERE_VTX, sphere_strips,
                      SPHERE_STRIP_WORDS, sphere_frames, sphere_words) ||
        !adopt_object(&objects[OBJ_CRATE], crate_vtx, CRATE_VTX, crate_strips,
                      CRATE_STRIP_WORDS, crate_frames, crate_words) ||
        !adopt_object(&pom_cube, pom_cube_vtx, CUBE_VTX, pom_cube_strips,
                      CUBE_STRIP_WORDS, pom_cube_frames, pom_cube_words)) {
        return false;
    }
#if PBR_SET_SMOOTH
    build_smooth_objects();
#endif
    return true;
}

/*
 * The textures of every material. Colour textures are smoothed; bump and height textures are
 * read one texel at a time.
 */
static const hacc_pbr_texture_src_t brick_albedo =
    PBR_SIZED_SRC(brick, BRICK, albedo, ALBEDO, PVR_FILTER_BILINEAR);
static const hacc_pbr_texture_src_t brick_bump =
    PBR_SIZED_SRC(brick, BRICK, bump, BUMP, PVR_FILTER_NONE);
static const hacc_pbr_texture_src_t brick_height =
    PBR_SIZED_SRC(brick, BRICK, height, HEIGHT, PVR_FILTER_NONE);
static const hacc_pbr_texture_src_t stone_albedo =
    PBR_SIZED_SRC(stone, STONE, albedo, ALBEDO, PVR_FILTER_BILINEAR);
static const hacc_pbr_texture_src_t stone_bump =
    PBR_SIZED_SRC(stone, STONE, bump, BUMP, PVR_FILTER_NONE);
static const hacc_pbr_texture_src_t stone_height =
    PBR_SIZED_SRC(stone, STONE, height, HEIGHT, PVR_FILTER_NONE);
static const hacc_pbr_texture_src_t ground_albedo =
    PBR_SIZED_SRC(ground, GROUND, albedo, ALBEDO, PVR_FILTER_BILINEAR);
static const hacc_pbr_texture_src_t ground_bump =
    PBR_SIZED_SRC(ground, GROUND, bump, BUMP, PVR_FILTER_NONE);
static const hacc_pbr_texture_src_t ground_height =
    PBR_SIZED_SRC(ground, GROUND, height, HEIGHT, PVR_FILTER_NONE);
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

/* Switch on def's parallax stage with the demo's settings and the given height texture. */
static void add_pom(hacc_pbr_material_def_t *def, const hacc_pbr_texture_src_t *height) {
    hacc_pbr_def_enable_pom(def, height);
    def->pom.height_ratio = POM_HEIGHT_RATIO;
    def->pom.steps = POM_STEPS;
    def->pom.reference_plane = POM_REFERENCE_PLANE;
    def->pom.render_shadows = true;
    def->pom.shadow_layers = POM_SHADOW_LAYERS;
    def->pom.shadow_offset = POM_SHADOW_OFFSET;
    def->pom.tiling = POM_TILING;
}

/*
 * Upload the textures and compile the layers of the materials shown. Brick, stone and ground
 * have their parallax stage on; the material sets draw them plain. False when one fails.
 */
static bool init_materials(void) {
    hacc_pbr_material_def_t def;

    hacc_pbr_def_surface(&def, &brick_albedo, &brick_bump, MATERIAL_CULLING);
    add_pom(&def, &brick_height);
    if (!hacc_pbr_material_init(&materials[MAT_BRICK], &def)) {
        return false;
    }
    hacc_pbr_def_surface(&def, &stone_albedo, &stone_bump, MATERIAL_CULLING);
    add_pom(&def, &stone_height);
    if (!hacc_pbr_material_init(&materials[MAT_STONE], &def)) {
        return false;
    }
    hacc_pbr_def_ground(&def, &ground_albedo, &ground_detail, &ground_macro, &ground_bump,
                        MATERIAL_CULLING);
    add_pom(&def, &ground_height);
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
            const uint32_t need = hacc_pbr_mesh_blocks_flat(&materials[m], mesh->send_count);

            if (stream_pool_used + need > STREAM_BLOCKS) {
                return false;
            }
            if (!hacc_pbr_mesh_bake_flat(&dressed[m][o], &materials[m], mesh,
                                         &stream_pool[stream_pool_used], need)) {
                return false;
            }
            stream_pool_used += need;
        }
    }
    return true;
}

/*
 * Write the on-screen title of set set: its number out of SET_COUNT and its name, with the
 * step count for a parallax set. Load time, and again when a parallax set loses steps.
 */
static void write_set_title(uint32_t set) {
    const unsigned long number = (unsigned long)set + 1u;
    const unsigned long count = (unsigned long)SET_COUNT;

    if (is_pom_set(set)) {
        snprintf(set_labels[set], SET_TITLE_CHARS, "%lu/%lu %s %lu STEPS", number, count,
                 set_titles[set], (unsigned long)pom_steps[pom_index(set)]);
    } else if (is_compare_set(set)) {
        snprintf(set_labels[set], SET_TITLE_CHARS, "%lu/%lu %s", number, count,
                 compare_of(set)->title);
    } else {
        snprintf(set_labels[set], SET_TITLE_CHARS, "%lu/%lu %s", number, count,
                 set_titles[set]);
    }
}

/* Write the titles of the material and comparison sets; the parallax ones come with their steps. */
static void write_fixed_titles(void) {
    uint32_t set;

    for (set = 0u; set < SET_COUNT; set++) {
        if (!is_pom_set(set)) {
            write_set_title(set);
        }
    }
}

/*
 * Make every material's headers draw only inside the user clip rectangle (for the split sets,
 * which clip each half) or everywhere (for the material sets). Patches the headers only when
 * the mode changes: one store a header, on the CPU, before they are sent.
 */
static void use_material_clip(pvr_clip_mode_t mode) {
    uint32_t m;

    if (mode == material_clip_mode) {
        return;
    }
    for (m = 0u; m < MATERIALS_SHOWN; m++) {
        hacc_pbr_material_set_clip(&materials[m], mode);
    }
    material_clip_mode = mode;
}

/* Take need blocks from the stream pool. NULL when the pool is used up. */
static ksma_meshr_blk_t *take_blocks(uint32_t need) {
    ksma_meshr_blk_t *blocks;

    if (stream_pool_used + need > STREAM_BLOCKS) {
        return NULL;
    }
    blocks = &stream_pool[stream_pool_used];
    stream_pool_used += need;
    return blocks;
}

/* Give parallax set p's mesh its cells in its own storage. False when they do not fit. */
static bool bake_pom_cells(uint32_t p) {
    hacc_pom_cells_t cells;

    hacc_pom_cells_defaults(&cells);
    return hacc_pbr_mesh_bake_cells(&pom_deep_mesh[p], pom_material(p), &pom_cube.mesh, &cells,
                                    pom_cell_store[p], pom_cell_cap[p]);
}

/*
 * Take storage for parallax set p's cells at its current steps and bake them. Prints the
 * vertices the set's parallax mesh sends with its cells and without. False when the pool is
 * too small.
 */
static bool dress_pom_cells(uint32_t p) {
    hacc_pbr_mesh_t *inst = &pom_deep_mesh[p];
    hacc_pom_cells_t cells;
    uint32_t whole;

    hacc_pom_cells_defaults(&cells);
    pom_cell_cap[p] = hacc_pbr_mesh_cell_blocks(inst, pom_material(p), &pom_cube.mesh, &cells);
    pom_cell_store[p] = take_blocks(pom_cell_cap[p]);
    if (!pom_cell_store[p] || !bake_pom_cells(p)) {
        return false;
    }
    hacc_pbr_mesh_use_cells(inst, false);
    whole = hacc_pbr_mesh_sent_vertices(inst);
    hacc_pbr_mesh_use_cells(inst, true);
    printf("CELLS %s: sent_vtx=%lu whole=%lu blocks=%lu\n", set_name(POM_FIRST_SET + p),
           (unsigned long)hacc_pbr_mesh_sent_vertices(inst), (unsigned long)whole,
           (unsigned long)pom_cell_cap[p]);
    return true;
}

/*
 * Dress the parallax cube twice in the material of every parallax set: plain and with its
 * planes, the planes sent over their cells. The parallax mesh keeps the room its POM_STEPS
 * planes need, so a cut in steps bakes again in place. Returns false when the pool is too
 * small or a bake is refused.
 */
static bool dress_pom_cube(void) {
    const ksma_mesh_t *mesh = &pom_cube.mesh;
    uint32_t p;

    for (p = 0u; p < POM_SETS; p++) {
        const hacc_pbr_material_t *mat = pom_material(p);
        const uint32_t flat_need = hacc_pbr_mesh_blocks_flat(mat, mesh->send_count);
        const uint32_t deep_need = hacc_pbr_mesh_blocks(mat, mesh->send_count);
        ksma_meshr_blk_t *flat = take_blocks(flat_need);
        ksma_meshr_blk_t *deep;

        if (!flat || !hacc_pbr_mesh_bake_flat(&pom_flat_mesh[p], mat, mesh, flat, flat_need)) {
            return false;
        }
        pom_deep_first[p] = stream_pool_used;
        pom_deep_cap[p] = deep_need;
        deep = take_blocks(deep_need);
        if (!deep || !hacc_pbr_mesh_bake(&pom_deep_mesh[p], mat, mesh, deep, deep_need)) {
            return false;
        }
        if (!dress_pom_cells(p)) {
            return false;
        }
        pom_steps[p] = mat->pom.steps;
        write_set_title(POM_FIRST_SET + p);
    }
    return true;
}

/*
 * Give parallax set p `steps` planes: change its material's step count (nothing is uploaded)
 * and bake the cube's parallax mesh and its cells again into the same storage. When the cells
 * no longer fit, the planes are sent whole. The plain meshes of the material are left as they
 * are.
 */
static bool rebuild_pom_set(uint32_t p, uint32_t steps) {
    hacc_pbr_material_t *mat = pom_material(p);

    if (!hacc_pbr_material_set_steps(mat, steps)) {
        return false;
    }
    pom_steps[p] = steps;
    write_set_title(POM_FIRST_SET + p);
    if (!hacc_pbr_mesh_bake(&pom_deep_mesh[p], mat, &pom_cube.mesh,
                            &stream_pool[pom_deep_first[p]], pom_deep_cap[p])) {
        return false;
    }
    if (!bake_pom_cells(p)) {
        printf("CELLS %s: no room at %lu steps, planes sent whole\n",
               set_name(POM_FIRST_SET + p), (unsigned long)steps);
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

/*
 * Compile the headers of the sky and the text panels (flat colour, always on top), and set up
 * the split screen: its line runs down to the panels and its labels sit just above them.
 */
static void compile_flat_headers(void) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    pvr_poly_compile(&hdr_sky, &cxt);
    pvr_poly_compile(&hdr_panel, &cxt);
    hacc_split_init(&split, PANEL_TOP, PANEL_TOP - SPLIT_LABEL_ABOVE, Z_SPLIT);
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

/* Load the matrix that turns an object and places it at (x, OBJECT_Y, z) in view space. */
static void load_matrix_at(const scene_object_t *obj, float x, float z, float spin) {
    shz_xmtrx_init_translation(x, OBJECT_Y, z);
    shz_xmtrx_rotate_y(object_angle(obj, spin));
    shz_xmtrx_rotate_x(obj->tilt);
}

/* Load the matrix that turns and places an object where it stands in the material sets. */
static void load_object_matrix(const scene_object_t *obj, float spin) {
    load_matrix_at(obj, obj->x, obj->z, spin);
}

/*
 * The light's direction in an object's own space: turned back through the object's own turn
 * and tilt, so the frames built at load time can be used as they are.
 */
static shz_vec3_t object_light(const scene_object_t *obj, float spin, shz_vec3_t light) {
    shz_xmtrx_init_rotation_x(-obj->tilt);
    shz_xmtrx_rotate_y(-object_angle(obj, spin));
    return shz_xmtrx_transform_vec3(light);
}

/* Work out an object's light word for each triangle, for material m, into obj->words. */
static void make_object_words(const scene_object_t *obj, uint32_t m, shz_vec3_t local) {
    hacc_bump_diffuse_words(obj->frames, obj->mesh.send_count, local, material_wrap[m],
                            LIGHT_BRIGHTNESS, obj->words);
}

/* Work out the light word of every triangle of the three objects on show and store them. */
static void update_light_words(uint32_t set, float spin, shz_vec3_t light) {
    uint32_t o;

    for (o = 0u; o < (uint32_t)OBJ_COUNT; o++) {
        const scene_object_t *obj = &objects[o];
        const uint32_t m = set_material(set, o);

        make_object_words(obj, m, object_light(obj, spin, light));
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

/* Work out the cube's light words for material p (brick, stone or ground), into both meshes. */
static void update_pom_words(uint32_t p, float spin, shz_vec3_t light) {
    make_object_words(&pom_cube, p, object_light(&pom_cube, spin, light));
    hacc_pbr_mesh_set_words(&pom_flat_mesh[p], pom_material(p), HACC_PBR_WORD_DIFFUSE,
                            pom_cube.words);
    hacc_pbr_mesh_set_words(&pom_deep_mesh[p], pom_material(p), HACC_PBR_WORD_DIFFUSE,
                            pom_cube.words);
}

/* The object a split set shows: the large cube, or the sphere or crate of a smooth set. */
static scene_object_t *split_object(uint32_t set) {
    if (is_compare_set(set) && compare_of(set)->object < (uint32_t)OBJ_COUNT) {
        return &objects[compare_of(set)->object];
    }
    return &pom_cube;
}

/* How far away a split set's object stands. */
static float split_z(uint32_t set) {
    if (is_compare_set(set)) {
        return compare_of(set)->z;
    }
    return POM_CUBE_Z;
}

/*
 * What one half of a split set draws. A parallax set: the plain cube on the left, the cube
 * with its planes on the right. A comparison set: the same dressing on both sides, with the
 * bump layer left out on the left of the bump set.
 */
static split_half_draw_t split_half(uint32_t set, hacc_split_side_t side) {
    split_half_draw_t d;
    const compare_set_t *cs;

    if (is_pom_set(set)) {
        const uint32_t p = pom_index(set);

        d.mesh = side == HACC_SPLIT_LEFT ? &pom_flat_mesh[p] : &pom_deep_mesh[p];
        d.mat = pom_material(p);
        d.layers = true;
        return d;
    }
    cs = compare_of(set);
    d.mat = &materials[cs->material];
    d.mesh = &pom_flat_mesh[cs->material];
    if (cs->object < (uint32_t)OBJ_COUNT) {
        d.mesh = &dressed[cs->material][cs->object];
    }
    d.layers = !(cs->kind == COMPARE_BUMP && side == HACC_SPLIT_LEFT);
    if (still_forced && still_no_layers) {
        d.layers = false;
    }
    return d;
}

/* The half whose setting a half draws with: its own, or in a timed still frame the forced one. */
static hacc_split_side_t setting_side(hacc_split_side_t side) {
    if (still_forced) {
        return still_setting;
    }
    return side;
}

#if PBR_SET_SMOOTH
/*
 * Work out both kinds of light word for a smooth set's object: one for each triangle, for the
 * left half, and one for each vertex, unwrapped, for the right.
 */
static void update_smooth_words(const compare_set_t *cs, float spin, shz_vec3_t light) {
    scene_object_t *obj = &objects[cs->object];
    const shz_vec3_t local = object_light(obj, spin, light);

    make_object_words(obj, cs->material, local);
    hacc_bump_diffuse_words(obj->smooth_frames, obj->mesh.send_count, local,
                            material_wrap[cs->material], LIGHT_BRIGHTNESS, obj->smooth_words);
    (void)hacc_bump_smooth_unwrap(&obj->mesh, obj->smooth_words, smooth_flags);
}
#endif

/* Work out the light words a split set shows, for the object it shows. */
static void update_split_words(uint32_t set, float spin, shz_vec3_t light) {
    const compare_set_t *cs;

    if (is_pom_set(set)) {
        update_pom_words(pom_index(set), spin, light);
        return;
    }
    cs = compare_of(set);
#if PBR_SET_SMOOTH
    if (cs->object < (uint32_t)OBJ_COUNT) {
        update_smooth_words(cs, spin, light);
        return;
    }
#endif
    update_pom_words(cs->material, spin, light);
}

#if PBR_SET_BUMP_FILTER
/* Bilinear filtering of a bump texture stops the chip unless the texture is twiddled. */
_Static_assert((PBR_VALUE(BRICK, BUMP, FMT) & PVR_TXRFMT_NONTWIDDLED) == 0,
               "the bump filter set needs a twiddled brick bump texture");

/*
 * Set the filter the bump layers of mat read with. The material refuses bilinear on a bump
 * texture that is not twiddled; the brick's is twiddled (checked above), so it is never
 * refused here. Refusals are counted all the same.
 */
static void use_bump_filter(hacc_pbr_material_t *mat, pvr_filter_mode_t filter) {
    if (!hacc_pbr_material_set_bump_filter(mat, filter)) {
        filter_refused++;
    }
}
#endif

#if PBR_SET_SMOOTH
/*
 * Light one half of a smooth set: on the left one word for each triangle, shown flat; on the
 * right one word for each vertex, blended across each triangle.
 */
static void light_smooth_half(const compare_set_t *cs, hacc_split_side_t side) {
    const scene_object_t *obj = &objects[cs->object];
    hacc_pbr_material_t *mat = &materials[cs->material];
    const bool smooth = side == HACC_SPLIT_RIGHT;
    hacc_pbr_smooth_t setting;

    hacc_pbr_smooth_defaults(&setting);
    setting.enabled = smooth;
    (void)hacc_pbr_material_set_smooth(mat, &setting);
    hacc_pbr_mesh_set_words(&dressed[cs->material][cs->object], mat, HACC_PBR_WORD_DIFFUSE,
                            smooth ? obj->smooth_words : obj->words);
}
#endif

/*
 * Set up the material for one half of a comparison set before its translucent layers are
 * sent: the light words and shading of a smooth set, the bump filter of the filter set. The
 * headers and words are read as they are sent, so the right half can differ from the left.
 */
static void prepare_half(uint32_t set, hacc_split_side_t side) {
    const compare_set_t *cs;

    if (!is_compare_set(set)) {
        return;
    }
    cs = compare_of(set);
#if PBR_SET_SMOOTH
    if (cs->kind == COMPARE_SMOOTH) {
        light_smooth_half(cs, side);
    }
#endif
#if PBR_SET_BUMP_FILTER
    if (cs->kind == COMPARE_FILTER) {
        pvr_filter_mode_t f = PVR_FILTER_NONE;

        if (side == HACC_SPLIT_RIGHT) {
            f = PVR_FILTER_BILINEAR;
        }
        use_bump_filter(&materials[cs->material], f);
    }
#endif
    (void)cs;
    (void)side;
}

/* Put back what prepare_half changed that other sets read: the bump filter. */
static void finish_halves(uint32_t set) {
#if PBR_SET_BUMP_FILTER
    if (is_compare_set(set) && compare_of(set)->kind == COMPARE_FILTER) {
        use_bump_filter(&materials[compare_of(set)->material], PVR_FILTER_NONE);
    }
#endif
    (void)set;
}

/*
 * Place a split set's object for this frame and keep its matrix for every list. False,
 * counted, when the object does not lie wholly inside the guard band: the material path does
 * not clip.
 */
static bool place_split_object(uint32_t set, float spin) {
    const scene_object_t *obj = split_object(set);

    load_matrix_at(obj, 0.0f, split_z(set), spin);
    if (ksma_mesh_classify(&obj->mesh, &view, VIEW_MATRIX_SCALE) != KSMA_MESH_FAST) {
        skipped_draws++;
        return false;
    }
    ksma_meshr_xmtrx_apply(&view);
    shz_xmtrx_store_4x4(&split_matrix);
    return true;
}

/* True when a half has something to send into list. */
static bool half_sends(pvr_list_t list, const split_half_draw_t *d) {
    if (list == PVR_LIST_PT_POLY) {
        return hacc_pbr_mesh_has_pom(d->mesh);
    }
    if (list == PVR_LIST_TR_POLY) {
        return d->layers;
    }
    return true;
}

/* Send one half's layers of list under the split object's matrix. */
static void send_half(pvr_list_t list, const split_half_draw_t *d) {
    uint32_t sq;

    shz_xmtrx_load_4x4(&split_matrix);
    sq = sh4der_sqsend_begin();
    if (list == PVR_LIST_OP_POLY) {
        sq = hacc_pbr_draw_opaque(d->mesh, d->mat, sq);
    } else if (list == PVR_LIST_PT_POLY) {
        sq = hacc_pbr_draw_punch(d->mesh, d->mat, sq);
    } else {
        sq = hacc_pbr_draw_layers(d->mesh, d->mat, sq);
    }
    sh4der_sqsend_end(sq);
}

/*
 * Send a split set's object into the open list `list`: the left half's dressing clipped to the
 * left of the screen, then the right half's clipped to the right. In the translucent list each
 * half is set up first (prepare_half), and the line follows.
 */
static void draw_split_list(uint32_t set, pvr_list_t list) {
    uint32_t side;

    for (side = 0u; side < HACC_SPLIT_SIDES && split_drawn; side++) {
        const hacc_split_side_t setting = setting_side((hacc_split_side_t)side);
        const split_half_draw_t d = split_half(set, setting);

        if (!half_sends(list, &d)) {
            continue;
        }
        if (list == PVR_LIST_TR_POLY) {
            prepare_half(set, setting);
        }
        if (hacc_split_clip(&split, list, (hacc_split_side_t)side)) {
            send_half(list, &d);
        }
    }
    if (list == PVR_LIST_TR_POLY) {
        finish_halves(set);
        hacc_split_draw_line(&split);
    }
}

/* Name the halves of split set set, measuring the labels only when the set changes. */
static void show_split_labels(uint32_t set) {
    if (set == split_labels_set) {
        return;
    }
    if (is_pom_set(set)) {
        hacc_split_set_labels(&split, pom_split_labels[HACC_SPLIT_LEFT],
                              pom_split_labels[HACC_SPLIT_RIGHT]);
    } else {
        hacc_split_set_labels(&split, compare_of(set)->left, compare_of(set)->right);
    }
    split_labels_set = set;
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

/* Work out the frame's light words: for the split set's object, or the three objects. */
static void update_frame_words(uint32_t set, float spin, float light_phase) {
    const shz_vec3_t light = light_direction(light_phase);

    if (is_split_set(set)) {
        update_split_words(set, spin, light);
    } else {
        update_light_words(set, spin, light);
    }
}

/* Send the opaque list's objects: the split set's object in two halves, or the three objects. */
static void draw_frame_opaque(uint32_t set, float spin) {
    if (is_split_set(set)) {
        split_drawn = place_split_object(set, spin);
        draw_split_list(set, PVR_LIST_OP_POLY);
    } else {
        draw_opaque_layers(set, spin);
    }
}

/*
 * Render one frame of set set straight to the screen. The opaque list holds the sky, each
 * object's first layer and the text panels. A parallax set adds its cut-outs in the
 * punch-through list. The translucent list, which keeps the order it is sent in, holds the
 * objects' later layers (and a split set's line), then the text and the HUD. The CPU time
 * reported stops before the text and HUD are drawn, so it counts the scene.
 */
static void render_frame(uint32_t set,
                         float spin,
                         float light_phase,
                         bool show_hud,
                         uint32_t *cpu_us,
                         uint32_t *gpu_us) {
    uint64_t t0;
    uint64_t t1;

    if (chip_fatal) {
        return;
    }
    t0 = timer_us_gettime64();
    use_material_clip(is_split_set(set) ? PVR_USERCLIP_INSIDE : PVR_USERCLIP_DISABLE);
    update_frame_words(set, spin, light_phase);
    last_words_us = (uint32_t)(timer_us_gettime64() - t0);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&hdr_sky, 0.0f, 0.0f, SCR_W, SCR_H, Z_SKY,
                 0.0f, 0.0f, 1.0f, 1.0f, COL_SKY_TOP, COL_SKY_BOT);
    draw_frame_opaque(set, spin);
    draw_panel(TITLE_X0, TITLE_X1);
    draw_panel(HINT_X0, HINT_X1);
    pvr_list_finish();

    if (is_pom_set(set)) {
        pvr_list_begin(PVR_LIST_PT_POLY);
        draw_split_list(set, PVR_LIST_PT_POLY);
        pvr_list_finish();
    }

    pvr_list_begin(PVR_LIST_TR_POLY);
    if (is_split_set(set)) {
        draw_split_list(set, PVR_LIST_TR_POLY);
    } else {
        draw_later_layers(set);
    }
    t1 = timer_us_gettime64();
    if (is_split_set(set)) {
        show_split_labels(set);
        hacc_split_draw_labels(&split, &perf_hud);
    }
    hacc_hud_draw_text(&perf_hud, TITLE_X0 + PANEL_TEXT_INSET, PANEL_TEXT_Y, Z_TEXT,
                       COL_HUD_TITLE, set_title(set));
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
           set_name(set),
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

/*
 * Halve the steps of each parallax set whose frame takes the chip longer than a 60 fps frame,
 * down to the fewest allowed, and time it again. Prints each cut and the steps kept. Returns
 * false when a set cannot be built again.
 */
static bool fit_pom_steps(void) {
    uint32_t p;

    for (p = 0u; p < POM_SETS && !chip_fatal; p++) {
        const uint32_t set = MATERIALS_SHOWN + p;

        while (!chip_fatal && timings[set].gpu_us > FRAME_BUDGET_US &&
               pom_steps[p] / 2u >= HACC_PBR_POM_STEPS_MIN) {
            const uint32_t before = pom_steps[p];

            if (!rebuild_pom_set(p, before / 2u)) {
                printf("pbr_materials: parallax rebuild FAILED for %s\n", set_name(set));
                return false;
            }
            printf("POM CUT %s: steps %lu -> %lu, gpu_us was %lu\n", set_name(set),
                   (unsigned long)before, (unsigned long)pom_steps[p],
                   (unsigned long)timings[set].gpu_us);
            calibrate_set(set);
        }
        printf("POM CUT %s: final steps=%lu gpu_us=%lu clip_refused=%lu\n", set_name(set),
               (unsigned long)pom_steps[p], (unsigned long)timings[set].gpu_us,
               (unsigned long)split.refused);
    }
    return true;
}

/* Still frames timed for each setting; the median is kept. Odd. */
#define TIMED_FRAMES        9u
/* A ratio printed in hundredths. */
#define RATIO_SCALE         100u

/* The median of count values, sorted in place. */
static uint32_t median_of(uint32_t *values, uint32_t count) {
    uint32_t i;
    uint32_t j;

    for (i = 1u; i < count; i++) {
        const uint32_t v = values[i];

        for (j = i; j > 0u && values[j - 1u] > v; j--) {
            values[j] = values[j - 1u];
        }
        values[j] = v;
    }
    return values[count / 2u];
}

/*
 * Render set set as TIMED_FRAMES still frames with the whole object in one half's setting
 * (and without its translucent layers when no_layers), and return the median GPU time in
 * microseconds. Each render starts from a GPU figure of 0, so a frame the chip did not finish
 * counts as 0. Announced first, so a stop names the frame.
 */
static uint32_t timed_still_gpu(uint32_t set,
                                hacc_split_side_t setting,
                                bool no_layers,
                                const char *what) {
    uint32_t gpu[TIMED_FRAMES];
    uint32_t k;

    printf("TIMED %s: %s\n", set_name(set), what);
    still_forced = true;
    still_setting = setting;
    still_no_layers = no_layers;
    for (k = 0u; k < TIMED_FRAMES; k++) {
        gpu[k] = 0u;
        render_frame(set, SHOT_SPIN, SHOT_LIGHT_PHASE, false, NULL, &gpu[k]);
    }
    still_forced = false;
    still_no_layers = false;
    return median_of(gpu, TIMED_FRAMES);
}

/* b over a in hundredths, rounded; 0 when a is 0. */
static uint32_t ratio_x100(uint32_t b, uint32_t a) {
    if (a == 0u) {
        return 0u;
    }
    return (b * RATIO_SCALE + a / 2u) / a;
}

/*
 * Time the ground's parallax set at its full step count, the whole cube in parallax: once
 * with the bump texture read as a mipmap chain, once as its largest level alone, then put
 * the chain back. Runs before the step cut for frame rate. Prints one line, or nothing when
 * the chip failed.
 */
static void time_pom_mips(void) {
    const uint32_t set = POM_FIRST_SET + (uint32_t)MAT_GROUND;
    hacc_pbr_material_t *mat = pom_material((uint32_t)MAT_GROUND);
    uint32_t with_mips;
    uint32_t without;
    uint32_t ratio;

    if (!hacc_pbr_material_set_bump_mipmap(mat, true)) {
        printf("MIPS %s: the bump texture has no mipmap chain\n", set_name(set));
        return;
    }
    with_mips = timed_still_gpu(set, HACC_SPLIT_RIGHT, false, "whole cube mipmapped bump");
    (void)hacc_pbr_material_set_bump_mipmap(mat, false);
    without = timed_still_gpu(set, HACC_SPLIT_RIGHT, false, "whole cube bump top level");
    (void)hacc_pbr_material_set_bump_mipmap(mat, true);
    if (chip_fatal) {
        return;
    }
    ratio = ratio_x100(with_mips, without);
    printf("MIPS %s steps=%lu mips gpu=%lu nomips gpu=%lu ratio=%lu.%02lu frames=%lu\n",
           set_name(set), (unsigned long)pom_steps[MAT_GROUND], (unsigned long)with_mips,
           (unsigned long)without, (unsigned long)(ratio / RATIO_SCALE),
           (unsigned long)(ratio % RATIO_SCALE), (unsigned long)TIMED_FRAMES);
}

/*
 * Render set set as TIMED_FRAMES still frames as the demo shows it, split in two, and return
 * the median GPU time in microseconds. Announced first, so a stop names the frame.
 */
static uint32_t timed_split_gpu(uint32_t set, const char *what) {
    uint32_t gpu[TIMED_FRAMES];
    uint32_t k;

    printf("TIMED %s: %s\n", set_name(set), what);
    for (k = 0u; k < TIMED_FRAMES; k++) {
        gpu[k] = 0u;
        render_frame(set, SHOT_SPIN, SHOT_LIGHT_PHASE, false, NULL, &gpu[k]);
    }
    return median_of(gpu, TIMED_FRAMES);
}

/*
 * Time the ground's parallax set at its full step count with its planes sent over their
 * cells and sent whole: split as the demo shows it, then the whole cube in parallax. Runs
 * before the step cut for frame rate. Prints one line, or nothing when the chip failed.
 */
static void time_pom_cells(void) {
    const uint32_t set = POM_FIRST_SET + (uint32_t)MAT_GROUND;
    hacc_pbr_mesh_t *inst = &pom_deep_mesh[MAT_GROUND];
    uint32_t split_on;
    uint32_t split_off;
    uint32_t whole_on;
    uint32_t whole_off;

    if (!inst->cells_on) {
        printf("CELLS %s: no plane takes cells\n", set_name(set));
        return;
    }
    split_on = timed_split_gpu(set, "split, cells on");
    whole_on = timed_still_gpu(set, HACC_SPLIT_RIGHT, false, "whole cube, cells on");
    hacc_pbr_mesh_use_cells(inst, false);
    split_off = timed_split_gpu(set, "split, cells off");
    whole_off = timed_still_gpu(set, HACC_SPLIT_RIGHT, false, "whole cube, cells off");
    hacc_pbr_mesh_use_cells(inst, true);
    if (chip_fatal) {
        return;
    }
    printf("CELLS ground steps=%lu on=%lu off=%lu whole_on=%lu whole_off=%lu frames=%lu\n",
           (unsigned long)pom_steps[MAT_GROUND], (unsigned long)split_on,
           (unsigned long)split_off, (unsigned long)whole_on, (unsigned long)whole_off,
           (unsigned long)TIMED_FRAMES);
}

#if PBR_SET_BUMP_FILTER
/* The difference a - b, or 0 when b is larger. */
static uint32_t less_or_zero(uint32_t a, uint32_t b) {
    if (b > a) {
        return 0u;
    }
    return a - b;
}

/* The index of the bump filter set among all sets. */
static uint32_t filter_set(void) {
    uint32_t i;

    for (i = 0u; i < COMPARE_SETS; i++) {
        if (compare_sets[i].kind == COMPARE_FILTER) {
            break;
        }
    }
    return COMPARE_FIRST_SET + i;
}

/*
 * Time the bump filter set: the whole cube point-filtered, then bilinear, then with no
 * translucent layer (the opaque base alone). The bump layer's own cost is each figure less
 * the base. Prints one line: whole-frame GPU for each filter and their ratio, then the bump
 * layer's GPU for each and their ratio, and how many filter changes the material refused
 * meanwhile (a refused change would time point filtering as bilinear). Prints nothing when
 * the chip failed.
 */
static void time_bump_filter(void) {
    const uint32_t set = filter_set();
    const uint32_t refused_before = filter_refused;
    const uint32_t point = timed_still_gpu(set, HACC_SPLIT_LEFT, false, "whole cube point");
    const uint32_t bilinear = timed_still_gpu(set, HACC_SPLIT_RIGHT, false,
                                              "whole cube bilinear");
    const uint32_t base = timed_still_gpu(set, HACC_SPLIT_LEFT, true, "whole cube no bump");
    const uint32_t refused = filter_refused - refused_before;
    const uint32_t layer_point = less_or_zero(point, base);
    const uint32_t layer_bilinear = less_or_zero(bilinear, base);
    const uint32_t ratio = ratio_x100(bilinear, point);
    const uint32_t layer_ratio = ratio_x100(layer_bilinear, layer_point);

    if (chip_fatal) {
        return;
    }
    printf("FILTER point gpu=%lu bilinear gpu=%lu ratio=%lu.%02lu base gpu=%lu "
           "bump_layer point=%lu bilinear=%lu layer_ratio=%lu.%02lu refused=%lu frames=%lu\n",
           (unsigned long)point, (unsigned long)bilinear,
           (unsigned long)(ratio / RATIO_SCALE), (unsigned long)(ratio % RATIO_SCALE),
           (unsigned long)base, (unsigned long)layer_point, (unsigned long)layer_bilinear,
           (unsigned long)(layer_ratio / RATIO_SCALE),
           (unsigned long)(layer_ratio % RATIO_SCALE), (unsigned long)refused,
           (unsigned long)TIMED_FRAMES);
}
#endif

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
    sh4der_netshot(set_name(set));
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
           set_name(set),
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
    printf(" opb_sw=%lu skipped_draws=%lu filter_refused=%lu\n",
           sh4der_pvrx_ta_opb_switches(),
           (unsigned long)skipped_draws,
           (unsigned long)filter_refused);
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
    if (!dress_pom_cube()) {
        printf("pbr_materials: parallax stream setup FAILED\n");
        return false;
    }
    write_fixed_titles();
    init_view();
    compile_flat_headers();
    return true;
}

int main(void) {
    pvr_init_params_t params = {
        .opb_sizes = { PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_32, PVR_BINSIZE_0,
                       PVR_BINSIZE_16 },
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
    hacc_palette_format_set(HACC_PALETTE_FORMAT_DEFAULT);
    hacc_punch_ref_set(HACC_PUNCH_REF_DEFAULT);
#ifdef HACC_NETSHOT_PREFIX
    sh4der_netshot_files(HACC_NETSHOT_PREFIX);
#endif

    if (load_scene()) {
        print_vram();
        calibrate_sets();
        if (!chip_fatal) {
            time_pom_cells();
        }
        if (!chip_fatal) {
            time_pom_mips();
        }
        if (!chip_fatal && fit_pom_steps()) {
#if PBR_SET_BUMP_FILTER
            time_bump_filter();
#endif
#ifdef HACC_NETSHOT_PREFIX
            run_screenshots();
#else
            run_live_show();
#endif
        }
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
