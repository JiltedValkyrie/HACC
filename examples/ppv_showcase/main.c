/*
 * HACC example: post-process volumes as materials. The camera walks down an avenue of
 * pillars and lamps and passes through five volumes, each a different look:
 *
 *   NIGHT VISION          green phosphor grade, glow on the bright parts, scanlines, grain
 *   CHROMATIC ABERRATION  the red, green and blue pictures drift apart towards the edges
 *   GOLDEN HOUR           a warm grade with letterbox bars, which cross-fades into ...
 *   BLEACH BYPASS         a cold, washed-out grade with film grain, which cross-fades into ...
 *   PRINTED CARTOON       flat colour bands, ink lines on the edges and a halftone dot screen
 *
 * Every pixel effect runs on the graphics chip. A frame is four passes:
 *   1. the world into the scene texture, its palette textures drawn through the volumes' look
 *   2. with the split on: the world again into a second texture through the plain palette
 *   3. the post layers over the scene texture into the post texture
 *   4. the post texture stretched over the screen, with the HUD and labels
 *
 * Buttons:
 *   A       jump to the next volume
 *   B       split the screen: left without the volumes, right with them
 *   X       switch the palette format between ARGB8888 and ARGB4444
 *   START   quit back to the loader
 *
 * The screenshot build (HACC_NETSHOT_PREFIX) stops at each volume, saves a full and a split
 * picture, saves one picture halfway through the golden-to-bleach fade, then quits.
 *
 * File: examples/ppv_showcase/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <kos.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_tilecut.h"
#include "sh4der_sqsend.h"
#include "sh4der_clampblend.h"
#ifdef HACC_NETSHOT_PREFIX
#include "sh4der_netload.h"
#endif
#include <sh4zam/shz_sh4zam.h>
#include "ksma_mesh.h"
#include "hacc/core/sq.h"
#include "hacc/core/pass.h"
#include "hacc/core/palette_format.h"
#include "hacc/math/blend_alu.h"
#include "hacc/math/sample.h"
#include "hacc/math/lut_pal.h"
#include "hacc/effects/post/ppv.h"
#include "hacc/ui/perf_hud.h"
#include "hacc/ui/split_view.h"
#include <arch/timer.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/* The scene, second scene and post textures: 224 x 168 pictures in 256-wide RGB565 targets. */
#define RTT_TEX_W           256u
#define RTT_TEX_H           256u
#define RTT_ALLOC_ROWS      260u
#define RTT_BYTES           (RTT_TEX_W * RTT_ALLOC_ROWS * 2u)
#define RTT_W               224u
#define RTT_H               168u
#define RTT_TW              7u
#define RTT_TH              6u
#define PIC_W               ((float)RTT_W)
#define PIC_H               ((float)RTT_H)
#define U_MAX               ((float)RTT_W / (float)RTT_TEX_W)
#define V_MAX               ((float)RTT_H / (float)RTT_TEX_H)
#define SCR_W               640.0f
#define SCR_H               480.0f
#define SCREEN_W_PX         640u
#define SCREEN_H_PX         480u

/* The camera's projection onto the scene picture. */
#define VIEW_FOCAL          125.0f
#define VIEW_CX             112.0f
#define VIEW_CY             84.0f
#define VIEW_NEAR           0.3f
/* Past about 40 units everything shrinks into a few pixels at the horizon of the picture. */
#define VIEW_FAR            42.0f
#define VIEW_GUARD_SLOPE    1.5f
#define VIEW_DEPTH_SCALE    1.0f
#define VIEW_MATRIX_SCALE   1.0f

/* The camera walks along +z at eye height and cuts back to the start at the end. */
#define CAM_Y               1.5f
#define TRACK_START         0.0f
#define TRACK_END           78.0f
#define TRACK_SPEED         3.0f
#define DT_MAX              0.1f
#define JUMP_AHEAD          0.5f

/* Palette banks: the look owns 0 and 1; the split's plain half draws through bank 2. */
#define BANK_LOOK_A         0u
#define BANK_LOOK_B         1u
#define BANK_PLAIN          2u
#define BANK_COUNT          3u

/* Where the parts of the world palette sit, and the size of each part. */
#define PAL_SKY_FIRST       0u
#define PAL_HUE_FIRST       64u
#define PAL_SWATCH_FIRST    128u
#define PAL_BRIGHT_FIRST    192u
#define PAL_PART_SIZE       64u

/* The three palette textures: sky (row = colour, plus the sun), hue ramp, colour swatches. */
#define SKY_TEX_SIZE        64u
#define HUE_TEX_SIZE        64u
#define SWATCH_TEX_SIZE     8u
#define SUN_X               46
#define SUN_Y               44
#define SUN_RADIUS          6
/* The sky texture's rows reach the horizon at this share of its height. */
#define SKY_HORIZON_V       0.9375f
#define SKY_V_MAX           (SKY_HORIZON_V * PIC_H / VIEW_CY)

/* The swatches the world uses, by number in the 8 x 8 swatch texture. */
enum swatch {
    SW_FLOOR_LIGHT = 0,
    SW_FLOOR_DARK,
    SW_TERRACOTTA,
    SW_TEAL,
    SW_CREAM,
    SW_MOSS,
    SW_LAMP,
    SW_PLUM,
    SW_NAMED
};
#define SW_GREY_STEP        4u

/* The world. */
#define FLOOR_TILE          2.0f
#define FLOOR_COLS          6u
#define FLOOR_HALF_W        6.0f
#define FLOOR_BEHIND        2.0f
/* Rows from just behind the camera out to VIEW_FAR. */
#define FLOOR_ROWS_DRAWN    22
#define FLOOR_PARITIES      2u
#define PILLAR_X            4.0f
#define PILLAR_Z0           3.0f
#define PILLAR_SPACING      6.0f
#define PILLAR_ROWS         16u
#define PILLAR_KINDS        4u
#define PILLAR_HALF_W       0.35f
#define PILLAR_HALF_H       1.8f
#define LAMP_HALF           0.22f
#define SPHERE_SLICES       16u
#define SPHERE_STACKS       12u
#define SPHERE_RADIUS       0.9f
#define SPHERE_Y            1.4f
#define SPHERE_V            0.5f

/* Light baked into the vertex colours: one shade for each face of a box, and the sphere's. */
#define SHADE_FRONT         0.85f
#define SHADE_LEFT          0.95f
#define SHADE_RIGHT         0.62f
#define SHADE_BACK          0.5f
#define SHADE_TOP           1.0f
#define SPHERE_AMBIENT      0.3f
#define SPHERE_DIFFUSE      0.7f
#define LIGHT_X             (-0.453f)
#define LIGHT_Y             0.655f
#define LIGHT_Z             (-0.605f)

/* Mesh storage. A box has five faces (no bottom), each one strip of four vertices. */
#define BOX_FACES           5u
#define QUAD_VERTS          4u
#define BOX_VERTS           (BOX_FACES * QUAD_VERTS)
#define BOX_STRIP_WORDS     (BOX_FACES * (1u + QUAD_VERTS))
#define ROW_VERTS           (FLOOR_COLS * QUAD_VERTS)
#define ROW_STRIP_WORDS     (FLOOR_COLS * (1u + QUAD_VERTS))
#define SPHERE_ROW_VERTS    (SPHERE_SLICES + 1u)
#define SPHERE_SRC_VERTS    (SPHERE_ROW_VERTS * (SPHERE_STACKS + 1u))
#define SPHERE_SEND_VERTS   (SPHERE_STACKS * 2u * SPHERE_ROW_VERTS)
#define SPHERE_STRIP_WORDS  (SPHERE_STACKS * (1u + 2u * SPHERE_ROW_VERTS))
#define BOX_MESHES          (PILLAR_KINDS + 1u)
#define LAMP_MESH           PILLAR_KINDS
#define SCRATCH_CAP         512u
#define SCRATCH_FLOATS      8u
#define VERTEX_BUDGET       30000u

/* The effects the volumes carry for this program to draw (hacc_ppv_fx). */
enum showcase_fx {
    FX_NIGHT = 0,
    FX_FRINGE,
    FX_INK,
    FX_DOTS
};
#define FX_MIN              (1.0f / 64.0f)

/* The looks, by number. Look 0 is the palette unchanged. */
enum showcase_look {
    LOOK_GOLDEN = 1,
    LOOK_BLEACH,
    LOOK_POSTER,
    LOOK_NIGHT
};

/* Volumes: wide boxes across the avenue, fading in over VOL_BLEND units of track. */
#define VOL_HALF_XY         20.0f
#define VOL_BLEND           2.5f
#define EASE_SECONDS        0.4f

/* The post layers, at depths that keep them in order. ppv's own layers sit above them. */
#define Z_FRINGE_RED        2.0f
#define Z_FRINGE_BLUE       3.0f
#define Z_INK_BLUR          4.0f
#define Z_INK_SUB           6.0f
#define Z_INK_GAIN          9.0f
#define Z_INK_FADE          11.0f
#define Z_INK_APPLY         12.0f
#define Z_NIGHT_BLUR        13.0f
#define Z_NIGHT_THRESH      15.0f
#define Z_NIGHT_ADD         18.0f
#define Z_NIGHT_ADD_STEP    0.5f
#define Z_NIGHT_SCAN        20.0f
#define Z_DOTS              21.0f
#define Z_PPV_FIRST         40.0f

/* Chromatic aberration: how far apart the colour pictures are at full strength, per unit of
 * distance from the centre. Red is spread twice as far as green; blue stays put. */
#define FRINGE_MAX          0.015f
#define FRINGE_RED_SCALE    2.0f
#define COL_RED_ONLY        0xffff0000u
#define COL_GREEN_ONLY      0xff00ff00u
#define COL_BLUE_ONLY       0xff0000ffu

/* Ink lines: reach of the edge blur in texels. */
#define INK_TAP_TEXELS      1.5f
#define INK_DU              (INK_TAP_TEXELS / (float)RTT_TEX_W)
#define INK_DV              (INK_TAP_TEXELS / (float)RTT_TEX_H)

/* Night vision: the glow's blur reach, the level a pixel must pass to glow, scanlines. */
#define NIGHT_TAP_TEXELS    3.0f
#define NIGHT_DU            (NIGHT_TAP_TEXELS / (float)RTT_TEX_W)
#define NIGHT_DV            (NIGHT_TAP_TEXELS / (float)RTT_TEX_H)
#define NIGHT_THRESHOLD     0.55f
#define NIGHT_GREEN_R       0.30f
#define NIGHT_GREEN_B       0.40f
#define SCAN_TEX_SIZE       8u
#define SCAN_DARK           0.5f
#define SCAN_PERIOD_PX      3.0f

/* Halftone dots: a 16 x 16 tile holding one dot in the middle and a quarter in each corner. */
#define DOT_TEX_SIZE        16u
#define DOT_CENTRE          8.0f
#define DOT_R_IN            4.0f
#define DOT_R_OUT           5.0f
#define DOT_INK             0.55f
#define DOT_PERIOD_PX       6.0f

/* Film grain: a 64 x 64 tile of noise, moved to a new place each frame. */
#define GRAIN_TEX_SIZE      64u
#define GRAIN_FLOOR         0.55f
#define GRAIN_SPAN          0.45f
#define GRAIN_SHIFT_MASK    63u
#define GRAIN_SHIFT_BITS    8u
#define RNG_MUL             1664525u
#define RNG_ADD             1013904223u
#define RNG_SEED            0x2027u
#define RNG_TOP_SHIFT       16u
#define RNG_TOP_MAX         65535.0f

/* RGB565 packing. */
#define RGB565_R_MAX        31.0f
#define RGB565_G_MAX        63.0f
#define RGB565_R_SHIFT      11u
#define RGB565_G_SHIFT      5u
#define ROUND_HALF          0.5f

/* Screen layout of the panels, labels and HUD. */
#define Z_SKY               0.001f
#define Z_PRESENT           1.0f
#define Z_PANEL             10.0f
#define Z_PANEL_BORDER      11.0f
#define Z_SPLIT             15.0f
#define Z_TEXT              20.0f
#define Z_HUD               25.0f
#define PANEL_TOP           444.0f
#define PANEL_BORDER_END    446.0f
#define PANEL_BOTTOM        472.0f
#define PANEL_TEXT_Y        451.0f
#define PANEL_PAD           8.0f
#define PANEL_LEFT          10.0f
#define PANEL_RIGHT         630.0f
#define SPLIT_LABEL_Y       (PANEL_TOP - 24.0f)
#define TITLE_CHARS         48u
#define COL_WHITE           0xffffffffu
#define COL_BLACK           0xff000000u
#define COL_HUD_BORDER      0xff00e8ffu
#define COL_HUD_TITLE       0xfffff040u
#define COL_HUD_HINT        0xff90f4ffu

/* Frame loop, controller and shots. */
#define FPS_X10_PER_US      10000000u
#define US_TO_S             0.000001f
#define CAL_FRAMES          8u
#define SHOT_SETTLE_FRAMES  10u
#define SHOT_SETTLE_DT      1.0f
#define SHOT_MEASURE_FRAMES 30u
#define SHOT_DT             (1.0f / 60.0f)
#define SHOT_FADE_Z         54.75f
#define STARTUP_DT          1.0f
#define TRIGGER_PRESSED     128
#define CTRL_QUIT           1u
#define CTRL_NEXT           2u
#define CTRL_SPLIT          4u
#define CTRL_PALETTE        8u
#define SCREEN_TW           20u
#define SCREEN_TH           15u
#define TILECUT_TRIES       6u
#define VBUF_BYTES          (1024u * 1024u)
/* The floor rows crowd the horizon tiles of the world pass: large bins and spare blocks. */
#define OPB_OVERFLOW        8

/* The two palette formats the X button switches between. */
enum palette_choice {
    PAL_CHOICE_8888 = 0,
    PAL_CHOICE_4444,
    PAL_CHOICES
};

/* The mesh textures and the two headers each one has: fast path and clipping path. */
enum mesh_tex {
    MESH_TEX_HUE = 0,
    MESH_TEX_SWATCH,
    MESH_TEX_COUNT
};
enum mesh_path {
    PATH_FAST = 0,
    PATH_CLIP,
    PATH_COUNT
};

/* The zones along the track. Zone 0 has no volume; zones 1 to 5 each have one. */
enum zone_id {
    ZONE_PLAIN = 0,
    ZONE_NIGHT,
    ZONE_FRINGE,
    ZONE_GOLDEN,
    ZONE_BLEACH,
    ZONE_CARTOON,
    ZONE_COUNT
};

/*
 * One zone of the track.
 *   name             shown on screen and in the timing lines
 *   z_start, z_end   the volume's box along the track; equal for the plain zone
 *   shot_z           where the screenshot build stops
 *   sphere_x         the sideways place of the zone's sphere
 *   shot_full        name of the full-screen screenshot
 *   shot_split       name of the split-screen screenshot
 */
typedef struct showcase_zone {
    const char *name;
    float       z_start;
    float       z_end;
    float       shot_z;
    float       sphere_x;
    const char *shot_full;
    const char *shot_split;
} showcase_zone_t;

/* What one volume changes: its override mask, priority and settings. */
typedef struct showcase_volume {
    uint32_t            mask;
    int16_t             priority;
    hacc_ppv_settings_t settings;
} showcase_volume_t;

/* One face of a box: its outward normal, and its right and up directions seen from outside. */
typedef struct box_face {
    float n[3];
    float r[3];
    float u[3];
    float shade;
} box_face_t;

/* CPU and GPU time of one frame, in microseconds. */
typedef struct frame_cost {
    uint32_t cpu_us;
    uint32_t gpu_us;
} frame_cost_t;

/* Frames and time summed while the camera stays in one zone. */
typedef struct zone_stats {
    uint32_t frames;
    uint64_t cpu_us;
    uint64_t gpu_us;
} zone_stats_t;

static const showcase_zone_t zones[ZONE_COUNT] = {
    { "PLAIN",                0.0f,  0.0f,  4.0f, -2.2f, "plain-full",   "plain-split"   },
    { "NIGHT VISION",         12.0f, 22.0f, 17.0f, 2.2f, "night-full",   "night-split"   },
    { "CHROMATIC ABERRATION", 28.0f, 38.0f, 33.0f, -2.2f, "fringe-full", "fringe-split"  },
    { "GOLDEN HOUR",          44.0f, 56.0f, 50.0f, 2.2f, "golden-full",  "golden-split"  },
    { "BLEACH BYPASS",        56.0f, 66.0f, 61.0f, -2.2f, "bleach-full", "bleach-split"  },
    { "PRINTED CARTOON",      66.0f, 82.0f, 74.0f, 2.2f, "cartoon-full", "cartoon-split" }
};

/*
 * The volumes of zones 1 to 5. Each look volume overlaps the one before it by its fade, and
 * starts its look from the look the camera already sees: golden is (0 -> 1) at weight 1,
 * bleach is (2 -> 1) at weight 0, cartoon is (2 -> 3) at weight 1. So every crossing of an
 * edge is a smooth cross-fade of two grades.
 */
static const showcase_volume_t volumes[ZONE_COUNT] = {
    [ZONE_NIGHT] = {
        HACC_PPV_SET_LOOK | HACC_PPV_SET_EXPOSURE | HACC_PPV_SET_VIGNETTE |
        HACC_PPV_SET_GRAIN | HACC_PPV_SET_FX, 1,
        { 1.2f, { 1.0f, 1.0f, 1.0f }, { 0.0f, 0.0f, 0.0f }, 1.0f, 0.65f, 0.8f, 0.45f, 0.0f,
          HACC_PPV_LOOK_IDENTITY, LOOK_NIGHT, { 1.0f, 0.0f, 0.0f, 0.0f } }
    },
    [ZONE_FRINGE] = {
        HACC_PPV_SET_VIGNETTE | HACC_PPV_SET_FX, 2,
        { 1.0f, { 1.0f, 1.0f, 1.0f }, { 0.0f, 0.0f, 0.0f }, 0.0f, 0.3f, 0.9f, 0.0f, 0.0f,
          HACC_PPV_LOOK_IDENTITY, HACC_PPV_LOOK_IDENTITY, { 0.0f, 1.0f, 0.0f, 0.0f } }
    },
    [ZONE_GOLDEN] = {
        HACC_PPV_SET_LOOK | HACC_PPV_SET_LETTERBOX | HACC_PPV_SET_VIGNETTE, 3,
        { 1.0f, { 1.0f, 1.0f, 1.0f }, { 0.0f, 0.0f, 0.0f }, 1.0f, 0.35f, 0.95f, 0.0f, 0.11f,
          HACC_PPV_LOOK_IDENTITY, LOOK_GOLDEN, { 0.0f, 0.0f, 0.0f, 0.0f } }
    },
    [ZONE_BLEACH] = {
        HACC_PPV_SET_LOOK | HACC_PPV_SET_GRAIN, 4,
        { 1.0f, { 1.0f, 1.0f, 1.0f }, { 0.0f, 0.0f, 0.0f }, 0.0f, 0.0f, 1.0f, 0.3f, 0.0f,
          LOOK_BLEACH, LOOK_GOLDEN, { 0.0f, 0.0f, 0.0f, 0.0f } }
    },
    [ZONE_CARTOON] = {
        HACC_PPV_SET_LOOK | HACC_PPV_SET_FX, 5,
        { 1.0f, { 1.0f, 1.0f, 1.0f }, { 0.0f, 0.0f, 0.0f }, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f,
          LOOK_BLEACH, LOOK_POSTER, { 0.0f, 0.0f, 1.0f, 1.0f } }
    }
};

/* The five faces of a box, each wound counter-clockwise as seen from outside. */
static const box_face_t box_faces[BOX_FACES] = {
    { {  0.0f, 0.0f, -1.0f }, {  1.0f, 0.0f,  0.0f }, { 0.0f, 1.0f, 0.0f }, SHADE_FRONT },
    { { -1.0f, 0.0f,  0.0f }, {  0.0f, 0.0f, -1.0f }, { 0.0f, 1.0f, 0.0f }, SHADE_LEFT  },
    { {  1.0f, 0.0f,  0.0f }, {  0.0f, 0.0f,  1.0f }, { 0.0f, 1.0f, 0.0f }, SHADE_RIGHT },
    { {  0.0f, 0.0f,  1.0f }, { -1.0f, 0.0f,  0.0f }, { 0.0f, 1.0f, 0.0f }, SHADE_BACK  },
    { {  0.0f, 1.0f,  0.0f }, {  1.0f, 0.0f,  0.0f }, { 0.0f, 0.0f, 1.0f }, SHADE_TOP   }
};

/* The corners of a quad in strip order: top left, bottom left, top right, bottom right. */
static const float quad_r[QUAD_VERTS] = { -1.0f, -1.0f, 1.0f, 1.0f };
static const float quad_u[QUAD_VERTS] = { 1.0f, -1.0f, 1.0f, -1.0f };

static const uint8_t pillar_swatch[PILLAR_KINDS] = {
    SW_TERRACOTTA,
    SW_TEAL,
    SW_CREAM,
    SW_PLUM
};

static const char *const palette_choice_name[PAL_CHOICES] = {
    "PAL 8888",
    "PAL 4444"
};

static const hacc_palette_format_t palette_choice_format[PAL_CHOICES] = {
    HACC_PALETTE_ARGB8888,
    HACC_PALETTE_ARGB4444
};

static const char *const hint_text = "A NEXT  B SPLIT  X PAL  START EXIT";

/* Chip memory. */
static pvr_ptr_t rtt_scene;
static pvr_ptr_t rtt_plain;
static pvr_ptr_t rtt_post;
static pvr_ptr_t tex_sky;
static pvr_ptr_t tex_hue;
static pvr_ptr_t tex_swatch;
static pvr_ptr_t tex_dots;
static pvr_ptr_t tex_scan;
static pvr_ptr_t tex_grain;

/* Texture data built at load time, kept for the upload. */
static uint8_t  sky_texels[SKY_TEX_SIZE * SKY_TEX_SIZE] __attribute__((aligned(32)));
static uint8_t  hue_texels[HUE_TEX_SIZE * HUE_TEX_SIZE] __attribute__((aligned(32)));
static uint8_t  swatch_texels[SWATCH_TEX_SIZE * SWATCH_TEX_SIZE] __attribute__((aligned(32)));
static uint16_t dot_texels[DOT_TEX_SIZE * DOT_TEX_SIZE] __attribute__((aligned(32)));
static uint16_t scan_texels[SCAN_TEX_SIZE * SCAN_TEX_SIZE] __attribute__((aligned(32)));
static uint16_t grain_texels[GRAIN_TEX_SIZE * GRAIN_TEX_SIZE] __attribute__((aligned(32)));
static uint32_t world_palette[HACC_LUT_SIZE];

/* Headers. The meshes point at the live headers, which take the bank of each pass. */
static pvr_poly_hdr_t  sky_hdr[BANK_COUNT];
static pvr_poly_hdr_t  mesh_hdr[BANK_COUNT][MESH_TEX_COUNT][PATH_COUNT];
static ksma_mesh_hdr_t live_hdr[MESH_TEX_COUNT][PATH_COUNT];
static pvr_poly_hdr_t  hdr_plain_present;
static pvr_poly_hdr_t  hdr_panel;
static pvr_poly_hdr_t  hdr_dots;
static pvr_poly_hdr_t  hdr_scan;
static hacc_sampler_t  scene_samp;
static hacc_alu_t      alu;

/* Meshes and the clipping path's work area. */
static ksma_mesh_vtx_t src_vtx[SPHERE_SRC_VERTS];
static uint16_t        src_strips[SPHERE_STRIP_WORDS];
static ksma_mesh_vtx_t box_vtx[BOX_MESHES][BOX_VERTS];
static uint16_t        box_strips[BOX_MESHES][BOX_STRIP_WORDS];
static ksma_mesh_vtx_t row_vtx[FLOOR_PARITIES][ROW_VERTS];
static uint16_t        row_strips[FLOOR_PARITIES][ROW_STRIP_WORDS];
static ksma_mesh_vtx_t sphere_vtx[SPHERE_SEND_VERTS];
static uint16_t        sphere_strips[SPHERE_STRIP_WORDS];
static ksma_mesh_t     box_mesh[BOX_MESHES];
static ksma_mesh_t     row_mesh[FLOOR_PARITIES];
static ksma_mesh_t     sphere_mesh;
static float           scratch_xf[SCRATCH_CAP * SCRATCH_FLOATS] __attribute__((aligned(32)));
static uint8_t         scratch_codes[SCRATCH_CAP];
static uint32_t        scratch_argb[SCRATCH_CAP];
static ksma_mesh_scratch_t scratch;
static ksma_mesh_view_t    view;

/* Effects, UI and run state. */
static hacc_ppv_t        ppv __attribute__((aligned(32)));
static hacc_hud_t        perf_hud;
static hacc_split_view_t split;
static sh4der_tilecut_t  cut;
static char              zone_title[ZONE_COUNT][PAL_CHOICES][TITLE_CHARS];
static float             title_panel_x1[ZONE_COUNT][PAL_CHOICES];
static float             hint_panel_x0;
static float             cam_z;
static bool              split_on;
static uint32_t          palette_choice;
static uint32_t          rng_state = RNG_SEED;
static uint32_t          mesh_refused;
static uint32_t          rtt_refused;
static bool              rtt_fatal;

/* ---- colours and palette ------------------------------------------------------------------ */

/* An opaque colour from red, green and blue in 0..1, each clamped. */
static uint32_t pack_rgb(float r, float g, float b) {
    return sh4der_clampblend_argb(1.0f, r, g, b);
}

/* An opaque grey of level v in 0..1. */
static uint32_t grey(float v) {
    return pack_rgb(v, v, v);
}

/* One channel of an ARGB8888 colour as 0..1. */
static float channel(uint32_t argb, uint32_t shift) {
    return (float)((argb >> shift) & HACC_LUT_CHANNEL_MAX) * (1.0f / 255.0f);
}

/* Blend two ARGB8888 colours channel by channel: a at t = 0, b at t = 1. */
static uint32_t lerp_rgb(uint32_t a, uint32_t b, float t) {
    return pack_rgb(shz_lerpf(channel(a, HACC_PPV_RED_SHIFT), channel(b, HACC_PPV_RED_SHIFT), t),
                    shz_lerpf(channel(a, HACC_PPV_GREEN_SHIFT),
                              channel(b, HACC_PPV_GREEN_SHIFT), t),
                    shz_lerpf(channel(a, 0u), channel(b, 0u), t));
}

/* Fill count palette entries from first with an even ramp through key_count key colours. */
static void fill_ramp(uint32_t first, uint32_t count, const uint32_t *keys, uint32_t key_count) {
    const float steps = (float)(key_count - 1u) * shz_invf((float)(count - 1u));
    uint32_t i;

    for (i = 0u; i < count; i++) {
        const float t = (float)i * steps;
        uint32_t seg = (uint32_t)t;

        if (seg >= key_count - 1u) {
            seg = key_count - 2u;
        }
        world_palette[first + i] = lerp_rgb(keys[seg], keys[seg + 1u], t - (float)seg);
    }
}

/* The 256 colours the world's palette textures draw with, before any look. */
static void build_world_palette(void) {
    static const uint32_t sky_keys[] = {
        0xff0e1638u, 0xff241f52u, 0xff3c2c6au, 0xff8a4078u, 0xffc0587au, 0xfff09a5au,
        0xffffd8a0u
    };
    static const uint32_t hue_keys[] = {
        0xffff3030u, 0xffffb020u, 0xffe8e830u, 0xff40d060u, 0xff30c0e0u, 0xff4060ffu,
        0xffc040e0u, 0xffff3030u
    };
    static const uint32_t bright_keys[] = { 0xffffb060u, 0xfffff0c0u, 0xffffffffu };
    static const uint32_t swatch_named[SW_NAMED] = {
        0xff9a9282u, 0xff4e4a46u, 0xffb8603eu, 0xff2e8c8au, 0xffe2d4b4u, 0xff6e8e3cu,
        0xfffff6d8u, 0xff7a3e78u
    };
    uint32_t i;

    fill_ramp(PAL_SKY_FIRST, PAL_PART_SIZE, sky_keys, sizeof(sky_keys) / sizeof(sky_keys[0]));
    fill_ramp(PAL_HUE_FIRST, PAL_PART_SIZE, hue_keys, sizeof(hue_keys) / sizeof(hue_keys[0]));
    fill_ramp(PAL_BRIGHT_FIRST, PAL_PART_SIZE, bright_keys,
              sizeof(bright_keys) / sizeof(bright_keys[0]));
    for (i = 0u; i < PAL_PART_SIZE; i++) {
        uint32_t c = hacc_lut_pack_gray_(i * SW_GREY_STEP);

        if (i < SW_NAMED) {
            c = swatch_named[i];
        }
        world_palette[PAL_SWATCH_FIRST + i] = c;
    }
}

/* ---- the looks: grade functions run once at load time ------------------------------------- */

/* Luma of red, green and blue (Rec. 601 weights). */
static float luma(float r, float g, float b) {
    return shz_fmaf(0.299f, r, shz_fmaf(0.587f, g, 0.114f * b));
}

/* Push a channel away from luma l by sat (1 leaves it). */
static float saturate_from(float c, float l, float sat) {
    return shz_fmaf(c - l, sat, l);
}

/* Warm late-afternoon light: red and green lifted, blue pulled down, a little more colour. */
static uint32_t grade_golden(uint32_t argb, void *user) {
    const float r = channel(argb, HACC_PPV_RED_SHIFT);
    const float g = channel(argb, HACC_PPV_GREEN_SHIFT);
    const float b = channel(argb, 0u);
    const float l = luma(r, g, b);

    (void)user;
    return pack_rgb(shz_fmaf(saturate_from(r, l, 1.15f), 1.08f, 0.05f),
                    shz_fmaf(saturate_from(g, l, 1.15f), 0.97f, 0.02f),
                    saturate_from(b, l, 1.15f) * 0.72f);
}

/* Bleach bypass: most of the colour taken out, contrast up, a cold cast. */
static uint32_t grade_bleach(uint32_t argb, void *user) {
    const float r = channel(argb, HACC_PPV_RED_SHIFT);
    const float g = channel(argb, HACC_PPV_GREEN_SHIFT);
    const float b = channel(argb, 0u);
    const float l = luma(r, g, b);
    const float rr = shz_fmaf(saturate_from(r, l, 0.4f) - 0.5f, 1.35f, 0.5f);
    const float gg = shz_fmaf(saturate_from(g, l, 0.4f) - 0.5f, 1.35f, 0.5f);
    const float bb = shz_fmaf(saturate_from(b, l, 0.4f) - 0.5f, 1.35f, 0.5f);

    (void)user;
    return pack_rgb(rr * 0.94f, gg, bb * 1.06f);
}

/* One channel cut to four flat levels: 0, 1/3, 2/3 and 1. */
static float poster_level(float c) {
    const float levels = 4.0f;
    const float step = shz_floorf(shz_clampf(c, 0.0f, 0.999f) * levels);

    return step * (1.0f / 3.0f);
}

/* Printed cartoon: stronger colour cut to four flat levels a channel. */
static uint32_t grade_poster(uint32_t argb, void *user) {
    const float r = channel(argb, HACC_PPV_RED_SHIFT);
    const float g = channel(argb, HACC_PPV_GREEN_SHIFT);
    const float b = channel(argb, 0u);
    const float l = luma(r, g, b);

    (void)user;
    return pack_rgb(poster_level(saturate_from(r, l, 1.4f)),
                    poster_level(saturate_from(g, l, 1.4f)),
                    poster_level(saturate_from(b, l, 1.4f)));
}

/* Night vision: brightness only, lifted in the darks, shown as green phosphor. */
static uint32_t grade_night(uint32_t argb, void *user) {
    const float l = luma(channel(argb, HACC_PPV_RED_SHIFT), channel(argb, HACC_PPV_GREEN_SHIFT),
                         channel(argb, 0u));
    const float lit = shz_sqrtf(l);

    (void)user;
    return pack_rgb(lit * NIGHT_GREEN_R, lit, lit * NIGHT_GREEN_B);
}

/* ---- textures ------------------------------------------------------------------------------ */

/* A grey level in 0..1 as an RGB565 texel. */
static uint16_t texel565(float v) {
    const float c = shz_clampf(v, 0.0f, 1.0f);
    const uint32_t r = (uint32_t)shz_fmaf(c, RGB565_R_MAX, ROUND_HALF);
    const uint32_t g = (uint32_t)shz_fmaf(c, RGB565_G_MAX, ROUND_HALF);

    return (uint16_t)((r << RGB565_R_SHIFT) | (g << RGB565_G_SHIFT) | r);
}

/* The next number of a small generator, 0..1. */
static float next_random(void) {
    rng_state = rng_state * RNG_MUL + RNG_ADD;
    return (float)(rng_state >> RNG_TOP_SHIFT) * (1.0f / RNG_TOP_MAX);
}

/* Sky: each row one colour of the sky ramp, and the sun as a disc of the bright ramp. */
static void build_sky_texels(void) {
    const int32_t r2 = SUN_RADIUS * SUN_RADIUS;
    int32_t y;

    for (y = 0; y < (int32_t)SKY_TEX_SIZE; y++) {
        int32_t x;

        for (x = 0; x < (int32_t)SKY_TEX_SIZE; x++) {
            const int32_t dx = x - SUN_X;
            const int32_t dy = y - SUN_Y;
            const int32_t d2 = dx * dx + dy * dy;
            uint32_t idx = PAL_SKY_FIRST + (uint32_t)y;

            if (d2 < r2) {
                idx = PAL_BRIGHT_FIRST + PAL_PART_SIZE - 1u -
                      (uint32_t)(((PAL_PART_SIZE - 1u) * (uint32_t)d2) / (uint32_t)r2);
            }
            sky_texels[(uint32_t)y * SKY_TEX_SIZE + (uint32_t)x] = (uint8_t)idx;
        }
    }
}

/* Hue ramp across, the same in every row; swatches one palette entry a texel. */
static void build_hue_and_swatch_texels(void) {
    uint32_t i;

    for (i = 0u; i < HUE_TEX_SIZE * HUE_TEX_SIZE; i++) {
        hue_texels[i] = (uint8_t)(PAL_HUE_FIRST + (i % HUE_TEX_SIZE));
    }
    for (i = 0u; i < SWATCH_TEX_SIZE * SWATCH_TEX_SIZE; i++) {
        swatch_texels[i] = (uint8_t)(PAL_SWATCH_FIRST + i);
    }
}

/* Squared distance from texel (x, y) to the nearest dot centre: the middle or a corner. */
static float dot_distance2(uint32_t x, uint32_t y) {
    const float px = (float)x + ROUND_HALF;
    const float py = (float)y + ROUND_HALF;
    const float cx = px - DOT_CENTRE;
    const float cy = py - DOT_CENTRE;
    const float kx = shz_fminf(px, (float)DOT_TEX_SIZE - px);
    const float ky = shz_fminf(py, (float)DOT_TEX_SIZE - py);

    return shz_fminf(cx * cx + cy * cy, kx * kx + ky * ky);
}

/* Halftone dots, scanlines and grain noise, all as RGB565 grey. */
static void build_effect_texels(void) {
    const float r_in2 = DOT_R_IN * DOT_R_IN;
    const float inv_edge = shz_invf(DOT_R_OUT * DOT_R_OUT - r_in2);
    uint32_t y;
    uint32_t i;

    for (y = 0u; y < DOT_TEX_SIZE; y++) {
        uint32_t x;

        for (x = 0u; x < DOT_TEX_SIZE; x++) {
            const float t = shz_clampf((dot_distance2(x, y) - r_in2) * inv_edge, 0.0f, 1.0f);

            dot_texels[y * DOT_TEX_SIZE + x] = texel565(shz_lerpf(DOT_INK, 1.0f, t));
        }
    }
    for (y = 0u; y < SCAN_TEX_SIZE; y++) {
        const float level = (y < SCAN_TEX_SIZE / 2u) ? 1.0f : SCAN_DARK;
        uint32_t x;

        for (x = 0u; x < SCAN_TEX_SIZE; x++) {
            scan_texels[y * SCAN_TEX_SIZE + x] = texel565(level);
        }
    }
    for (i = 0u; i < GRAIN_TEX_SIZE * GRAIN_TEX_SIZE; i++) {
        grain_texels[i] = texel565(shz_fmaf(next_random(), GRAIN_SPAN, GRAIN_FLOOR));
    }
}

/* Allocate one texture and load it twiddled. Returns NULL when video memory is short. */
static pvr_ptr_t upload_texture(const void *texels, uint32_t w, uint32_t h, uint32_t bytes_per,
                                int load_fmt) {
    pvr_ptr_t tex = pvr_mem_malloc(w * h * bytes_per);

    if (tex) {
        pvr_txr_load_ex(texels, tex, w, h, load_fmt);
    }
    return tex;
}

/* Build and upload every texture. Returns false when video memory is short. */
static bool load_textures(void) {
    build_sky_texels();
    build_hue_and_swatch_texels();
    build_effect_texels();
    tex_sky = upload_texture(sky_texels, SKY_TEX_SIZE, SKY_TEX_SIZE, 1u, PVR_TXRLOAD_8BPP);
    tex_hue = upload_texture(hue_texels, HUE_TEX_SIZE, HUE_TEX_SIZE, 1u, PVR_TXRLOAD_8BPP);
    tex_swatch = upload_texture(swatch_texels, SWATCH_TEX_SIZE, SWATCH_TEX_SIZE, 1u,
                                PVR_TXRLOAD_8BPP);
    tex_dots = upload_texture(dot_texels, DOT_TEX_SIZE, DOT_TEX_SIZE, 2u, PVR_TXRLOAD_16BPP);
    tex_scan = upload_texture(scan_texels, SCAN_TEX_SIZE, SCAN_TEX_SIZE, 2u, PVR_TXRLOAD_16BPP);
    tex_grain = upload_texture(grain_texels, GRAIN_TEX_SIZE, GRAIN_TEX_SIZE, 2u,
                               PVR_TXRLOAD_16BPP);
    return tex_sky && tex_hue && tex_swatch && tex_dots && tex_scan && tex_grain;
}

/* Free every texture that was allocated. */
static void free_textures(void) {
    pvr_ptr_t *const all[] = {
        &tex_sky, &tex_hue, &tex_swatch, &tex_dots, &tex_scan, &tex_grain,
        &rtt_scene, &rtt_plain, &rtt_post
    };
    uint32_t i;

    for (i = 0u; i < sizeof(all) / sizeof(all[0]); i++) {
        if (*all[i]) {
            pvr_mem_free(*all[i]);
            *all[i] = NULL;
        }
    }
}

/* ---- headers ------------------------------------------------------------------------------- */

/* The texture format word of a PAL8 twiddled texture read through palette bank bank. */
static int pal8_format(uint32_t bank) {
    return PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_TWIDDLED | PVR_TXRFMT_8BPP_PAL((int)bank);
}

/* The sky: a screen rectangle at the back, drawn without a depth test. */
static void compile_sky_hdr(uint32_t bank) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, pal8_format(bank), (int)SKY_TEX_SIZE,
                     (int)SKY_TEX_SIZE, tex_sky, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_compile(&sky_hdr[bank], &cxt);
}

/*
 * A mesh header: the palette texture modulated by the baked vertex light. The fast path drops
 * back faces with PVR_CULLING_CW; the clipping path culls on the CPU and sends NONE.
 */
static void compile_mesh_hdr(pvr_poly_hdr_t *hdr, uint32_t bank, uint32_t tex_id,
                             uint32_t path) {
    pvr_poly_cxt_t cxt;
    pvr_ptr_t tex = tex_swatch;
    uint32_t size = SWATCH_TEX_SIZE;
    int filter = PVR_FILTER_NONE;
    int uv_clamp = PVR_UVCLAMP_UV;

    if (tex_id == MESH_TEX_HUE) {
        tex = tex_hue;
        size = HUE_TEX_SIZE;
        filter = PVR_FILTER_BILINEAR;
        uv_clamp = PVR_UVCLAMP_NONE;
    }
    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, pal8_format(bank), (int)size, (int)size, tex,
                     filter);
    cxt.gen.shading = PVR_SHADE_GOURAUD;
    cxt.gen.culling = (path == PATH_FAST) ? PVR_CULLING_CW : PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = uv_clamp;
    pvr_poly_compile(hdr, &cxt);
}

/*
 * A multiply layer through a small tiling texture: R0 = R0 x (texture x argb + oargb), so a
 * vertex colour of w and an offset of 1 - w fade the texture's effect in by w.
 */
static void compile_multiply_hdr(pvr_poly_hdr_t *hdr, pvr_ptr_t tex, uint32_t size, int filter) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED,
                     (int)size, (int)size, tex, filter);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.specular = true;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_ZERO;
    cxt.blend.dst = PVR_BLEND_DESTCOLOR;
    pvr_poly_compile(hdr, &cxt);
}

/* The plain half of the split: the second scene texture, drawn only inside the clip. */
static void compile_present_hdrs(void) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED,
                     (int)RTT_TEX_W, (int)RTT_TEX_H, rtt_plain, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.clip_mode = PVR_USERCLIP_INSIDE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_compile(&hdr_plain_present, &cxt);

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    pvr_poly_compile(&hdr_panel, &cxt);
}

/* Every header of the program. Needs the textures. */
static void compile_headers(void) {
    uint32_t bank;

    for (bank = 0u; bank < BANK_COUNT; bank++) {
        uint32_t t;

        compile_sky_hdr(bank);
        for (t = 0u; t < MESH_TEX_COUNT; t++) {
            compile_mesh_hdr(&mesh_hdr[bank][t][PATH_FAST], bank, t, PATH_FAST);
            compile_mesh_hdr(&mesh_hdr[bank][t][PATH_CLIP], bank, t, PATH_CLIP);
        }
    }
    compile_multiply_hdr(&hdr_dots, tex_dots, DOT_TEX_SIZE, PVR_FILTER_BILINEAR);
    compile_multiply_hdr(&hdr_scan, tex_scan, SCAN_TEX_SIZE, PVR_FILTER_BILINEAR);
    compile_present_hdrs();
    hacc_alu_init(&alu);
    hacc_sampler_init(&scene_samp, rtt_scene, PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED,
                      (int)RTT_TEX_W, (int)RTT_TEX_H, PVR_FILTER_BILINEAR, PVR_UVCLAMP_UV);
}

/* Point the meshes' live headers at palette bank bank for the next pass. */
static void select_world_bank(uint32_t bank) {
    uint32_t t;

    for (t = 0u; t < MESH_TEX_COUNT; t++) {
        shz_memcpy32_1(&live_hdr[t][PATH_FAST], &mesh_hdr[bank][t][PATH_FAST]);
        shz_memcpy32_1(&live_hdr[t][PATH_CLIP], &mesh_hdr[bank][t][PATH_CLIP]);
    }
}

/* ---- meshes -------------------------------------------------------------------------------- */

/* Swatch k's texel centre as texture coordinates. */
static void swatch_uv(uint32_t k, float *u, float *v) {
    const float inv = 1.0f / (float)SWATCH_TEX_SIZE;

    *u = ((float)(k % SWATCH_TEX_SIZE) + ROUND_HALF) * inv;
    *v = ((float)(k / SWATCH_TEX_SIZE) + ROUND_HALF) * inv;
}

/* Fill one source record. */
static void set_vtx(ksma_mesh_vtx_t *rec, float x, float y, float z, float u, float v,
                    uint32_t argb) {
    rec->x = x;
    rec->y = y;
    rec->z = z;
    rec->u = u;
    rec->v = v;
    rec->argb = argb;
    rec->cmd = KSMA_MESH_VERTEX;
    rec->spare = 0u;
}

/* Append one strip of count records, numbered from first, to the strip list at *at. */
static void append_strip(uint32_t *at, uint32_t first, uint32_t count) {
    uint32_t k;

    src_strips[(*at)++] = (uint16_t)count;
    for (k = 0u; k < count; k++) {
        src_strips[(*at)++] = (uint16_t)(first + k);
    }
}

/* Bake the source records and strips into a mesh of the strip form. */
static bool bake_mesh(ksma_mesh_t *mesh, ksma_mesh_vtx_t *vtx, uint32_t vtx_cap,
                      uint16_t *strips, uint32_t strips_cap, uint32_t src_count,
                      uint32_t src_words, const ksma_mesh_hdr_t *hdr,
                      const ksma_mesh_hdr_t *hdr_clip) {
    const ksma_mesh_src_t src = { src_vtx, src_count, src_strips, src_words };

    if (!ksma_mesh_bake(mesh, vtx, vtx_cap, strips, strips_cap, &src, KSMA_MESH_STRIPS,
                        hdr->w)) {
        return false;
    }
    return ksma_mesh_set_clip(mesh, hdr_clip->w, 1) != 0;
}

/* A box of half size (hx, hy, hz) in swatch colour k, each face shaded by its own light. */
static bool build_box(ksma_mesh_t *mesh, ksma_mesh_vtx_t *vtx, uint16_t *strips,
                      float hx, float hy, float hz, uint32_t k, bool lit) {
    const float h[3] = { hx, hy, hz };
    float u;
    float v;
    uint32_t at = 0u;
    uint32_t f;

    swatch_uv(k, &u, &v);
    for (f = 0u; f < BOX_FACES; f++) {
        const box_face_t *face = &box_faces[f];
        const uint32_t argb = lit ? grey(face->shade) : COL_WHITE;
        uint32_t c;

        for (c = 0u; c < QUAD_VERTS; c++) {
            float p[3];
            uint32_t a;

            for (a = 0u; a < 3u; a++) {
                p[a] = h[a] * (face->n[a] + face->r[a] * quad_r[c] + face->u[a] * quad_u[c]);
            }
            set_vtx(&src_vtx[f * QUAD_VERTS + c], p[0], p[1], p[2], u, v, argb);
        }
        append_strip(&at, f * QUAD_VERTS, QUAD_VERTS);
    }
    return bake_mesh(mesh, vtx, BOX_VERTS, strips, BOX_STRIP_WORDS, BOX_VERTS, at,
                     &live_hdr[MESH_TEX_SWATCH][PATH_FAST], &live_hdr[MESH_TEX_SWATCH][PATH_CLIP]);
}

/* One row of floor tiles, 2 units deep, checkered; parity picks which tile is light. */
static bool build_floor_row(uint32_t parity) {
    const float x_left = -FLOOR_HALF_W;
    uint32_t at = 0u;
    uint32_t col;

    for (col = 0u; col < FLOOR_COLS; col++) {
        const uint32_t k = ((col + parity) & 1u) ? SW_FLOOR_DARK : SW_FLOOR_LIGHT;
        const float x0 = x_left + (float)col * FLOOR_TILE;
        const float x1 = x0 + FLOOR_TILE;
        const uint32_t first = col * QUAD_VERTS;
        float u;
        float v;

        swatch_uv(k, &u, &v);
        set_vtx(&src_vtx[first + 0u], x0, 0.0f, FLOOR_TILE, u, v, COL_WHITE);
        set_vtx(&src_vtx[first + 1u], x0, 0.0f, 0.0f, u, v, COL_WHITE);
        set_vtx(&src_vtx[first + 2u], x1, 0.0f, FLOOR_TILE, u, v, COL_WHITE);
        set_vtx(&src_vtx[first + 3u], x1, 0.0f, 0.0f, u, v, COL_WHITE);
        append_strip(&at, first, QUAD_VERTS);
    }
    return bake_mesh(&row_mesh[parity], row_vtx[parity], ROW_VERTS, row_strips[parity],
                     ROW_STRIP_WORDS, ROW_VERTS, at, &live_hdr[MESH_TEX_SWATCH][PATH_FAST],
                     &live_hdr[MESH_TEX_SWATCH][PATH_CLIP]);
}

/* The light a sphere point with unit normal (nx, ny, nz) gets, as a grey vertex colour. */
static uint32_t sphere_light(float nx, float ny, float nz) {
    const float d = shz_fmaxf(shz_dot6f(nx, ny, nz, LIGHT_X, LIGHT_Y, LIGHT_Z), 0.0f);

    return grey(shz_fmaf(SPHERE_DIFFUSE, d, SPHERE_AMBIENT));
}

/*
 * The sphere: one strip per stack, the hue ramp running round it. Each strip goes upper row,
 * lower row, slice by slice, which winds counter-clockwise as seen from outside.
 */
static bool build_sphere(void) {
    const float inv_slices = 1.0f / (float)SPHERE_SLICES;
    uint32_t at = 0u;
    uint32_t st;

    for (st = 0u; st <= SPHERE_STACKS; st++) {
        const shz_sincos_t sp = shz_sincosf(SHZ_F_PI * (float)st / (float)SPHERE_STACKS);
        uint32_t sl;

        for (sl = 0u; sl <= SPHERE_SLICES; sl++) {
            const shz_sincos_t th = shz_sincosf(SHZ_F_TAU * (float)sl * inv_slices);
            const float nx = sp.sin * th.cos;
            const float ny = sp.cos;
            const float nz = sp.sin * th.sin;

            set_vtx(&src_vtx[st * SPHERE_ROW_VERTS + sl], SPHERE_RADIUS * nx,
                    SPHERE_RADIUS * ny, SPHERE_RADIUS * nz, (float)sl * inv_slices,
                    SPHERE_V, sphere_light(nx, ny, nz));
        }
    }
    for (st = 0u; st < SPHERE_STACKS; st++) {
        uint32_t sl;

        src_strips[at++] = (uint16_t)(2u * SPHERE_ROW_VERTS);
        for (sl = 0u; sl < SPHERE_ROW_VERTS; sl++) {
            src_strips[at++] = (uint16_t)(st * SPHERE_ROW_VERTS + sl);
            src_strips[at++] = (uint16_t)((st + 1u) * SPHERE_ROW_VERTS + sl);
        }
    }
    return bake_mesh(&sphere_mesh, sphere_vtx, SPHERE_SEND_VERTS, sphere_strips,
                     SPHERE_STRIP_WORDS, SPHERE_SRC_VERTS, at, &live_hdr[MESH_TEX_HUE][PATH_FAST],
                     &live_hdr[MESH_TEX_HUE][PATH_CLIP]);
}

/* Every mesh, the camera's view and the clipping path's work area. */
static bool build_meshes(void) {
    uint32_t k;
    bool ok = true;

    for (k = 0u; k < PILLAR_KINDS; k++) {
        ok = ok && build_box(&box_mesh[k], box_vtx[k], box_strips[k], PILLAR_HALF_W,
                             PILLAR_HALF_H, PILLAR_HALF_W, pillar_swatch[k], true);
    }
    ok = ok && build_box(&box_mesh[LAMP_MESH], box_vtx[LAMP_MESH], box_strips[LAMP_MESH],
                         LAMP_HALF, LAMP_HALF, LAMP_HALF, SW_LAMP, false);
    for (k = 0u; k < FLOOR_PARITIES; k++) {
        ok = ok && build_floor_row(k);
    }
    ok = ok && build_sphere();

    view.sx = VIEW_FOCAL;
    view.sy = VIEW_FOCAL;
    view.cx = VIEW_CX;
    view.cy = VIEW_CY;
    view.zs = VIEW_DEPTH_SCALE;
    view.oargb = 0u;
    view.clip.kx = VIEW_CX / VIEW_FOCAL;
    view.clip.ky = VIEW_CY / VIEW_FOCAL;
    view.clip.gkx = VIEW_GUARD_SLOPE;
    view.clip.gky = VIEW_GUARD_SLOPE;
    view.clip.near_z = VIEW_NEAR;
    view.clip.far_z = VIEW_FAR;
    view.scale = VIEW_MATRIX_SCALE;
    ksma_mesh_view_set(&view);

    scratch.xf = scratch_xf;
    scratch.codes = scratch_codes;
    scratch.argb = scratch_argb;
    scratch.cap = SCRATCH_CAP;
    return ok;
}

/* ---- the world ----------------------------------------------------------------------------- */

/*
 * Draw mesh with its origin at world point (x, y, z), seen from the camera. Kept as one
 * function, not inlined into each caller: the mesh send is large.
 */
static __attribute__((noinline)) void draw_mesh_at(const ksma_mesh_t *mesh, float x, float y,
                                                   float z, uint32_t *sq, uint32_t *budget) {
    int path;

    shz_xmtrx_init_translation(x, y - CAM_Y, z - cam_z);
    path = ksma_mesh_draw(mesh, &view, &scratch, sq, budget);
    if (path == KSMA_MESH_NO_ROOM || path == KSMA_MESH_REFUSED) {
        mesh_refused++;
    }
}

/* The floor rows from just behind the camera to past the far plane. */
static void draw_floor(uint32_t *sq, uint32_t *budget) {
    const int32_t first = (int32_t)shz_floorf((cam_z - FLOOR_BEHIND) * (1.0f / FLOOR_TILE));
    int32_t k;

    for (k = first; k < first + FLOOR_ROWS_DRAWN; k++) {
        draw_mesh_at(&row_mesh[(uint32_t)k & 1u], 0.0f, 0.0f, (float)k * FLOOR_TILE, sq,
                     budget);
    }
}

/* The two rows of pillars, each with a lamp on top. */
static void draw_pillars(uint32_t *sq, uint32_t *budget) {
    const float lamp_y = 2.0f * PILLAR_HALF_H + LAMP_HALF;
    uint32_t p;

    for (p = 0u; p < PILLAR_ROWS; p++) {
        const float z = PILLAR_Z0 + (float)p * PILLAR_SPACING;

        if (z < cam_z - PILLAR_SPACING || z > cam_z + VIEW_FAR) {
            continue;
        }
        draw_mesh_at(&box_mesh[p % PILLAR_KINDS], -PILLAR_X, PILLAR_HALF_H, z, sq, budget);
        draw_mesh_at(&box_mesh[(p + 2u) % PILLAR_KINDS], PILLAR_X, PILLAR_HALF_H, z, sq,
                     budget);
        draw_mesh_at(&box_mesh[LAMP_MESH], -PILLAR_X, lamp_y, z, sq, budget);
        draw_mesh_at(&box_mesh[LAMP_MESH], PILLAR_X, lamp_y, z, sq, budget);
    }
}

/* One sphere in each zone, a little past the zone's shot point. */
static void draw_spheres(uint32_t *sq, uint32_t *budget) {
    uint32_t i;

    for (i = 0u; i < ZONE_COUNT; i++) {
        const float z = zones[i].shot_z + PILLAR_SPACING;

        if (z > cam_z) {
            draw_mesh_at(&sphere_mesh, zones[i].sphere_x, SPHERE_Y, z, sq, budget);
        }
    }
}

/* ---- passes -------------------------------------------------------------------------------- */

/* Store the CPU time between t0 and t1 and the chip's last render time. Either may be null. */
static void record_pass_stats(uint64_t t0, uint64_t t1, uint32_t *cpu_us, uint32_t *gpu_us) {
    pvr_stats_t st;

    if (cpu_us) {
        *cpu_us = (uint32_t)(t1 - t0);
    }
    if (gpu_us && pvr_get_stats(&st) == 0) {
        *gpu_us = (uint32_t)(st.rnd_last_time / HACC_NS_PER_US);
    }
}

/* End a render-to-texture pass; on a fault say so once and stop all rendering. */
static void end_rtt_pass(hacc_rtt_pass_t *pass, const char *name, uint32_t *cpu_us,
                         uint32_t *gpu_us) {
    if (hacc_rtt_end(&cut, pass, cpu_us, gpu_us)) {
        return;
    }
    if (!rtt_fatal) {
        printf("ppv_showcase: pass %s FAILED (%s), shutting down\n", name,
               pass->fault == HACC_RTT_FAULT_WAIT ? "chip wait" : "tile table");
    }
    rtt_fatal = true;
}

/* Begin a render-to-texture pass into target. False when it cannot run. */
static bool begin_rtt_pass(hacc_rtt_pass_t *pass, pvr_ptr_t target) {
    if (rtt_fatal) {
        return false;
    }
    if (hacc_rtt_begin(&cut, pass, target, RTT_W, RTT_H, RTT_TEX_W, RTT_TW, RTT_TH)) {
        return true;
    }
    if (rtt_refused == 0u) {
        printf("ppv_showcase: tile cut refused, render-to-texture pass skipped\n");
    }
    rtt_refused++;
    return false;
}

/* Pass 1 or 2: the sky, floor, pillars and spheres into target, through palette bank bank. */
static void render_world(uint32_t bank, pvr_ptr_t target, uint32_t *cpu_us, uint32_t *gpu_us) {
    hacc_rtt_pass_t pass;
    uint32_t budget = VERTEX_BUDGET;
    uint32_t sq;

    *cpu_us = 0u;
    *gpu_us = 0u;
    if (!begin_rtt_pass(&pass, target)) {
        return;
    }
    select_world_bank(bank);
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&sky_hdr[bank], 0.0f, 0.0f, PIC_W, PIC_H, Z_SKY, 0.0f, 0.0f, 1.0f, SKY_V_MAX,
                 COL_WHITE, COL_WHITE);
    sq = sh4der_sqsend_begin();
    draw_floor(&sq, &budget);
    draw_pillars(&sq, &budget);
    draw_spheres(&sq, &budget);
    sh4der_sqsend_end(sq);
    pvr_list_finish();
    end_rtt_pass(&pass, "world", cpu_us, gpu_us);
}

/* Texture coordinates of the scene picture shrunk by scale about its centre. */
static void scaled_uv(float scale, float uv[4]) {
    const float uc = U_MAX * 0.5f;
    const float vc = V_MAX * 0.5f;

    uv[0] = uc - uc * scale;
    uv[1] = vc - vc * scale;
    uv[2] = uc + uc * scale;
    uv[3] = vc + vc * scale;
}

/* Chromatic aberration, opaque part: R0 = the green of the scene, magnified by 1 / (1 - k). */
static void draw_fringe_base(float strength) {
    float uv[4];

    scaled_uv(1.0f - strength * FRINGE_MAX, uv);
    hacc_math_sample_mod_op(&scene_samp, PIC_W, PIC_H, uv[0], uv[1], uv[2], uv[3],
                            COL_GREEN_ONLY);
}

/* Chromatic aberration, translucent part: red magnified twice as much, blue not at all. */
static void draw_fringe_layers(float strength) {
    float uv[4];

    scaled_uv(1.0f - FRINGE_RED_SCALE * strength * FRINGE_MAX, uv);
    hacc_sq_rect(&scene_samp.hdr_mod_add_r0, 0.0f, 0.0f, PIC_W, PIC_H, Z_FRINGE_RED,
                 uv[0], uv[1], uv[2], uv[3], COL_RED_ONLY, COL_RED_ONLY);
    hacc_sq_rect(&scene_samp.hdr_mod_add_r0, 0.0f, 0.0f, PIC_W, PIC_H, Z_FRINGE_BLUE,
                 0.0f, 0.0f, U_MAX, V_MAX, COL_BLUE_ONLY, COL_BLUE_ONLY);
}

/*
 * Ink lines: R0 = scene - blur (the edges), doubled twice, scaled by strength, then
 * R0 = scene x (1 - R0), so edges go dark.
 */
static void draw_ink(float strength) {
    hacc_math_blur3_to_r1(&scene_samp, PIC_W, PIC_H, Z_INK_BLUR, U_MAX, V_MAX, INK_DU, INK_DV);
    hacc_math_sub_r1_from_r0(&alu, PIC_W, PIC_H, Z_INK_SUB);
    hacc_math_shl1_r0(&alu, PIC_W, PIC_H, Z_INK_GAIN);
    hacc_math_shl1_r0(&alu, PIC_W, PIC_H, Z_INK_GAIN + HACC_ALU_LAYER_Z_STEP);
    hacc_math_mul_col_r0(&alu, PIC_W, PIC_H, Z_INK_FADE, grey(strength));
    hacc_math_sample_mul_inv_r0(&scene_samp, PIC_W, PIC_H, Z_INK_APPLY, U_MAX, V_MAX);
}

/*
 * Night vision: the scene blurred into R1, everything below the threshold taken off, the rest
 * added to R0 twice as a glow, then scanlines multiplied over it.
 */
static void draw_night(float strength) {
    const uint32_t thr = grey(shz_lerpf(1.0f, NIGHT_THRESHOLD, strength));

    hacc_math_blur3_to_r1(&scene_samp, PIC_W, PIC_H, Z_NIGHT_BLUR, U_MAX, V_MAX, NIGHT_DU,
                          NIGHT_DV);
    hacc_math_thresh_r1(&alu, PIC_W, PIC_H, Z_NIGHT_THRESH, thr);
    hacc_math_add_r1_to_r0(&alu, PIC_W, PIC_H, Z_NIGHT_ADD);
    hacc_math_add_r1_to_r0(&alu, PIC_W, PIC_H, Z_NIGHT_ADD + Z_NIGHT_ADD_STEP);
    hacc_sq_rect_oargb(&hdr_scan, 0.0f, 0.0f, PIC_W, PIC_H, Z_NIGHT_SCAN, 0.0f, 0.0f,
                       PIC_W / (float)SCAN_TEX_SIZE, PIC_H / SCAN_PERIOD_PX, grey(strength),
                       grey(1.0f - strength));
}

/* Halftone dots multiplied over the picture, faded in by strength. */
static void draw_dots(float strength) {
    hacc_sq_rect_oargb(&hdr_dots, 0.0f, 0.0f, PIC_W, PIC_H, Z_DOTS, 0.0f, 0.0f,
                       PIC_W / DOT_PERIOD_PX, PIC_H / DOT_PERIOD_PX, grey(strength),
                       grey(1.0f - strength));
}

/* Pass 3: the post layers over the scene texture, into the post texture. */
static void render_post(uint32_t *cpu_us, uint32_t *gpu_us) {
    const float fringe = hacc_ppv_fx(&ppv, FX_FRINGE);
    const float ink = hacc_ppv_fx(&ppv, FX_INK);
    const float night = hacc_ppv_fx(&ppv, FX_NIGHT);
    const float dots = hacc_ppv_fx(&ppv, FX_DOTS);
    const bool use_fringe = fringe > FX_MIN && fringe >= ink;
    const bool use_ink = ink > FX_MIN && !use_fringe;
    hacc_rtt_pass_t pass;

    *cpu_us = 0u;
    *gpu_us = 0u;
    if (!begin_rtt_pass(&pass, rtt_post)) {
        return;
    }
    pvr_list_begin(PVR_LIST_OP_POLY);
    if (use_fringe) {
        draw_fringe_base(fringe);
    } else {
        hacc_math_sample_op(&scene_samp, PIC_W, PIC_H, 0.0f, 0.0f, U_MAX, V_MAX, false);
    }
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    if (use_fringe) {
        draw_fringe_layers(fringe);
    }
    if (use_ink) {
        draw_ink(ink);
    }
    if (night > FX_MIN) {
        draw_night(night);
    }
    if (dots > FX_MIN) {
        draw_dots(dots);
    }
    hacc_ppv_emit_post(&ppv);
    pvr_list_finish();
    end_rtt_pass(&pass, "post", cpu_us, gpu_us);
}

/* The zone the camera is in: the last volume whose box holds it, or the plain zone. */
static uint32_t zone_at(float z) {
    uint32_t found = ZONE_PLAIN;
    uint32_t i;

    for (i = ZONE_NIGHT; i < ZONE_COUNT; i++) {
        if (z >= zones[i].z_start && z < zones[i].z_end) {
            found = i;
        }
    }
    return found;
}

/* A black panel with a bright border line along its top. */
static void draw_panel(float x0, float x1) {
    hacc_sq_rect(&hdr_panel, x0, PANEL_TOP, x1, PANEL_BORDER_END, Z_PANEL_BORDER,
                 0.0f, 0.0f, 1.0f, 1.0f, COL_HUD_BORDER, COL_HUD_BORDER);
    hacc_sq_rect(&hdr_panel, x0, PANEL_BORDER_END, x1, PANEL_BOTTOM, Z_PANEL,
                 0.0f, 0.0f, 1.0f, 1.0f, COL_BLACK, COL_BLACK);
}

/* The picture over the screen: whole, or the plain half left and the volumes' half right. */
static void draw_picture(void) {
    if (!split_on) {
        hacc_ppv_emit_present(&ppv, Z_PRESENT);
        return;
    }
    if (hacc_split_clip(&split, PVR_LIST_OP_POLY, HACC_SPLIT_LEFT)) {
        hacc_sq_rect(&hdr_plain_present, 0.0f, 0.0f, SCR_W, SCR_H, Z_PRESENT,
                     0.0f, 0.0f, U_MAX, V_MAX, COL_WHITE, COL_WHITE);
    }
    if (hacc_split_clip(&split, PVR_LIST_OP_POLY, HACC_SPLIT_RIGHT)) {
        hacc_ppv_emit_present(&ppv, Z_PRESENT);
    }
}

/*
 * Pass 4: the picture over the screen, the zone title, the button hints, the split's line and
 * labels, and the HUD when show_hud is set. The CPU time stops before the text and HUD.
 */
static void render_present(bool show_hud, uint32_t *cpu_us, uint32_t *gpu_us) {
    const uint32_t zone = zone_at(cam_z);
    uint64_t t0;
    uint64_t t1;

    *cpu_us = 0u;
    *gpu_us = 0u;
    if (rtt_fatal) {
        return;
    }
    t0 = timer_us_gettime64();
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    draw_picture();
    draw_panel(PANEL_LEFT, title_panel_x1[zone][palette_choice]);
    draw_panel(hint_panel_x0, PANEL_RIGHT);
    pvr_list_finish();

    t1 = timer_us_gettime64();
    pvr_list_begin(PVR_LIST_TR_POLY);
    hacc_hud_draw_text(&perf_hud, PANEL_LEFT + PANEL_PAD, PANEL_TEXT_Y, Z_TEXT, COL_HUD_TITLE,
                       zone_title[zone][palette_choice]);
    hacc_hud_draw_text(&perf_hud, hint_panel_x0 + PANEL_PAD, PANEL_TEXT_Y, Z_TEXT,
                       COL_HUD_HINT, hint_text);
    if (split_on) {
        hacc_split_draw_line(&split);
        hacc_split_draw_labels(&split, &perf_hud);
    }
    if (show_hud) {
        hacc_hud_draw(&perf_hud, Z_HUD);
    }
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    record_pass_stats(t0, t1, cpu_us, gpu_us);
}

/* Add one pass's times to a frame's. */
static void add_cost(frame_cost_t *cost, uint32_t cpu_us, uint32_t gpu_us) {
    cost->cpu_us += cpu_us;
    cost->gpu_us += gpu_us;
}

/* One frame: the palette write, then the four passes. */
static void render_frame(bool show_hud, frame_cost_t *cost) {
    uint32_t c = 0u;
    uint32_t g = 0u;

    cost->cpu_us = 0u;
    cost->gpu_us = 0u;
    hacc_ppv_emit_scene(&ppv);
    render_world(hacc_ppv_look_bank(&ppv), rtt_scene, &c, &g);
    add_cost(cost, c, g);
    if (split_on) {
        render_world(BANK_PLAIN, rtt_plain, &c, &g);
        add_cost(cost, c, g);
    }
    render_post(&c, &g);
    add_cost(cost, c, g);
    render_present(show_hud, &c, &g);
    add_cost(cost, c, g);
}

/* ---- volumes and controls ------------------------------------------------------------------ */

/* Blend the volumes for the camera, ease them over dt seconds, and move the grain. */
static void step_volumes(float dt) {
    const float camera[3] = { 0.0f, CAM_Y, cam_z };
    const uint32_t r = (uint32_t)(next_random() * RNG_TOP_MAX);

    hacc_ppv_update(&ppv, camera, dt);
    hacc_ppv_grain_shift(&ppv, (float)(r & GRAIN_SHIFT_MASK),
                         (float)((r >> GRAIN_SHIFT_BITS) & GRAIN_SHIFT_MASK));
}

/* Add zone i's volume to ppv. */
static bool add_volume(uint32_t i) {
    hacc_ppv_volume_t vol;

    vol.shape = HACC_PPV_SHAPE_BOX;
    vol.center[0] = 0.0f;
    vol.center[1] = CAM_Y;
    vol.center[2] = (zones[i].z_start + zones[i].z_end) * 0.5f;
    vol.half_size[0] = VOL_HALF_XY;
    vol.half_size[1] = VOL_HALF_XY;
    vol.half_size[2] = (zones[i].z_end - zones[i].z_start) * 0.5f;
    vol.yaw = 0.0f;
    vol.blend_radius = VOL_BLEND;
    vol.weight = 1.0f;
    vol.priority = volumes[i].priority;
    vol.override_mask = volumes[i].mask;
    vol.settings = volumes[i].settings;
    return hacc_ppv_add(&ppv, &vol) >= 0;
}

/*
 * Set the volumes up: ARGB8888 palette for smooth grades, the world palette in the look's
 * banks and the plain bank, the four looks and the five volumes. Chip idle.
 */
static bool setup_ppv(void) {
    const hacc_ppv_settings_t base = HACC_PPV_SETTINGS_NEUTRAL_INIT;
    const hacc_ppv_config_t cfg = {
        rtt_post, RTT_W, RTT_H, RTT_TEX_W, RTT_TEX_H, SCREEN_W_PX, SCREEN_H_PX,
        PVR_LIST_OP_POLY, Z_PPV_FIRST, EASE_SECONDS, world_palette, BANK_LOOK_A, BANK_LOOK_B,
        tex_grain, PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED, GRAIN_TEX_SIZE, GRAIN_TEX_SIZE,
        PVR_FILTER_NONE
    };
    bool ok;
    uint32_t i;

    hacc_palette_format_set(palette_choice_format[palette_choice]);
    if (!hacc_ppv_init(&ppv, &cfg, &base)) {
        return false;
    }
    hacc_lut_write_bank(BANK_PLAIN, world_palette);
    ok = hacc_ppv_look_register(&ppv, LOOK_GOLDEN, grade_golden, NULL);
    ok = ok && hacc_ppv_look_register(&ppv, LOOK_BLEACH, grade_bleach, NULL);
    ok = ok && hacc_ppv_look_register(&ppv, LOOK_POSTER, grade_poster, NULL);
    ok = ok && hacc_ppv_look_register(&ppv, LOOK_NIGHT, grade_night, NULL);
    for (i = ZONE_NIGHT; i < ZONE_COUNT; i++) {
        ok = ok && add_volume(i);
    }
    return ok;
}

/* Make the screen whole or split, and clip the volumes' picture to match. */
static void set_split(bool on) {
    split_on = on;
    hacc_ppv_set_present_clip(&ppv, on ? PVR_USERCLIP_INSIDE : PVR_USERCLIP_DISABLE);
}

/* Build the title of each zone in each palette format, and lay the panels out to fit. */
static void build_titles(void) {
    const float scale = HACC_HUD_TEXT_SCALE_PLAIN;
    const float hint_w = (float)hacc_saira20_measure(hint_text) * scale;
    uint32_t z;

    hint_panel_x0 = PANEL_RIGHT - hint_w - 2.0f * PANEL_PAD;
    for (z = 0u; z < ZONE_COUNT; z++) {
        uint32_t f;

        for (f = 0u; f < PAL_CHOICES; f++) {
            char *p = zone_title[z][f];
            float w;

            p = hacc_hud_put_uint(p, z + 1u);
            p = hacc_hud_put_str(p, "/6 ");
            p = hacc_hud_put_str(p, zones[z].name);
            p = hacc_hud_put_str(p, "  ");
            p = hacc_hud_put_str(p, palette_choice_name[f]);
            *p = '\0';
            w = (float)hacc_saira20_measure(zone_title[z][f]) * scale;
            title_panel_x1[z][f] = PANEL_LEFT + w + 2.0f * PANEL_PAD;
        }
    }
    hacc_split_init(&split, PANEL_TOP, SPLIT_LABEL_Y, Z_SPLIT);
    hacc_split_set_labels(&split, "PPV OFF", "PPV ON");
}

/* Print one timing line for a zone: frames, and the average CPU and GPU time a frame. */
static void print_zone_line(uint32_t zone, const zone_stats_t *s, const char *shot) {
    uint32_t cpu = 0u;
    uint32_t gpu = 0u;

    if (s->frames == 0u) {
        return;
    }
    cpu = (uint32_t)(s->cpu_us / s->frames);
    gpu = (uint32_t)(s->gpu_us / s->frames);
    printf("ZONE %s: frames=%lu cpu_us=%lu gpu_us=%lu split=%d %s shot=%s\n",
           zones[zone].name, (unsigned long)s->frames, (unsigned long)cpu,
           (unsigned long)gpu, split_on ? 1 : 0, palette_choice_name[palette_choice], shot);
}

/* Add one frame's cost to a zone's sums. */
static void add_stats(zone_stats_t *s, const frame_cost_t *cost) {
    s->frames++;
    s->cpu_us += cost->cpu_us;
    s->gpu_us += cost->gpu_us;
}

/* Frame rate in tenths from one frame's length in microseconds. */
static uint32_t fps_x10(uint64_t frame_us) {
    if (frame_us == 0u) {
        return 0u;
    }
    return (uint32_t)(FPS_X10_PER_US / frame_us);
}

/*
 * Measure how much GPU time the HUD adds, so the HUD's own samples leave it out. Renders a
 * few frames first so every texture holds a picture.
 */
static void calibrate_hud(void) {
    frame_cost_t cost;
    uint32_t c = 0u;
    uint32_t g_without = 0u;
    uint32_t g_with = 0u;
    uint32_t i;

    for (i = 0u; i < CAL_FRAMES && !rtt_fatal; i++) {
        step_volumes(SHOT_DT);
        render_frame(false, &cost);
    }
    render_present(false, &c, &g_without);
    render_present(true, &c, &g_with);
    hacc_hud_set_gpu_discount(&perf_hud, g_with > g_without ? g_with - g_without : 0u);
}

/*
 * The start-up scene: two frames with every new path on, announced first so a hang shows
 * where it stopped. Night vision with the split (palette bank switch, the volumes' overlay
 * strip with grain, the clipped halves), then the cartoon look (ink, dots, palette blend).
 */
static void run_startup_scene(void) {
    frame_cost_t cost;

    printf("ppv_showcase: start-up scene: palette-bank world, overlay strip, split clip, "
           "multiply layers\n");
    cam_z = zones[ZONE_NIGHT].shot_z;
    set_split(true);
    step_volumes(STARTUP_DT);
    render_frame(false, &cost);
    cam_z = zones[ZONE_CARTOON].shot_z;
    set_split(false);
    step_volumes(STARTUP_DT);
    render_frame(false, &cost);
    printf("ppv_showcase: start-up scene done, cpu_us=%lu gpu_us=%lu\n",
           (unsigned long)cost.cpu_us, (unsigned long)cost.gpu_us);
    cam_z = TRACK_START;
}

#ifdef HACC_NETSHOT_PREFIX
/*
 * Stop the camera at z, let the volumes settle, time SHOT_MEASURE_FRAMES frames, print the
 * zone's timing line and save a screenshot as name.
 */
static void shoot_at(float z, bool split, const char *name) {
    zone_stats_t stats = { 0u, 0u, 0u };
    frame_cost_t cost;
    uint32_t i;

    cam_z = z;
    set_split(split);
    for (i = 0u; i < SHOT_SETTLE_FRAMES && !rtt_fatal; i++) {
        step_volumes(SHOT_SETTLE_DT);
        render_frame(true, &cost);
    }
    hacc_hud_restart_average(&perf_hud);
    for (i = 0u; i < SHOT_MEASURE_FRAMES && !rtt_fatal; i++) {
        const uint64_t t0 = timer_us_gettime64();
        uint64_t t1;

        step_volumes(SHOT_DT);
        render_frame(true, &cost);
        t1 = timer_us_gettime64();
        add_stats(&stats, &cost);
        hacc_hud_sample(&perf_hud, t1, cost.cpu_us, cost.gpu_us, fps_x10(t1 - t0));
    }
    if (rtt_fatal) {
        return;
    }
    print_zone_line(zone_at(z), &stats, name);
    vid_waitvbl();
    sh4der_netshot(name);
}

/* Every zone full and split, then the golden-to-bleach fade halfway. */
static void run_shots(void) {
    uint32_t i;

    for (i = 0u; i < ZONE_COUNT && !rtt_fatal; i++) {
        shoot_at(zones[i].shot_z, false, zones[i].shot_full);
        shoot_at(zones[i].shot_z, true, zones[i].shot_split);
    }
    shoot_at(SHOT_FADE_Z, false, "golden-to-bleach-full");
}
#else
/* Read the first controller as CTRL_ bits. */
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
        mask |= CTRL_SPLIT;
    }
    if ((st->buttons & CONT_X) != 0u) {
        mask |= CTRL_PALETTE;
    }
    return mask;
}

/* Move the camera to the next zone's shot point, after the last one back to the start. */
static void jump_to_next_zone(void) {
    uint32_t i;

    for (i = 0u; i < ZONE_COUNT; i++) {
        if (zones[i].shot_z > cam_z + JUMP_AHEAD) {
            cam_z = zones[i].shot_z;
            return;
        }
    }
    cam_z = TRACK_START;
}

/* Switch the palette format. Rewrites every bank the world uses; runs while the chip is idle. */
static void toggle_palette_format(void) {
    palette_choice = (palette_choice + 1u) % PAL_CHOICES;
    sh4der_pvrx_wait_idle();
    hacc_palette_format_set(palette_choice_format[palette_choice]);
    hacc_ppv_palette_rewrite(&ppv);
    hacc_lut_write_bank(BANK_PLAIN, world_palette);
}

/* Act on the buttons pressed since the last frame. Returns false on START. */
static bool handle_buttons(uint32_t *held) {
    const uint32_t now = read_ctrl_mask();
    const uint32_t pressed = now & ~*held;

    *held = now;
    if ((now & CTRL_QUIT) != 0u) {
        return false;
    }
    if ((pressed & CTRL_NEXT) != 0u) {
        jump_to_next_zone();
    }
    if ((pressed & CTRL_SPLIT) != 0u) {
        set_split(!split_on);
    }
    if ((pressed & CTRL_PALETTE) != 0u) {
        toggle_palette_format();
    }
    return true;
}

/* Walk the track lap after lap until START, printing a timing line as each zone is left. */
static void run_live(void) {
    zone_stats_t stats = { 0u, 0u, 0u };
    uint64_t last = timer_us_gettime64();
    uint32_t held = read_ctrl_mask();
    uint32_t zone;

    cam_z = TRACK_START;
    set_split(true);
    zone = zone_at(cam_z);
    while (!rtt_fatal && handle_buttons(&held)) {
        const uint64_t now = timer_us_gettime64();
        const float dt = shz_fminf((float)(now - last) * US_TO_S, DT_MAX);
        frame_cost_t cost;
        uint32_t here;

        cam_z += dt * TRACK_SPEED;
        if (cam_z > TRACK_END) {
            cam_z = TRACK_START;
        }
        here = zone_at(cam_z);
        if (here != zone) {
            print_zone_line(zone, &stats, "-");
            stats.frames = 0u;
            stats.cpu_us = 0u;
            stats.gpu_us = 0u;
            zone = here;
        }
        step_volumes(dt);
        render_frame(true, &cost);
        add_stats(&stats, &cost);
        hacc_hud_sample(&perf_hud, timer_us_gettime64(), cost.cpu_us, cost.gpu_us,
                        fps_x10(now - last));
        last = now;
    }
    print_zone_line(zone, &stats, "-");
}
#endif

/* Find the tile tables the render-to-texture passes cut. */
static void find_tile_tables(void) {
    uint32_t i;

    sh4der_tilecut_init(&cut, SCREEN_TW, SCREEN_TH);
    for (i = 0u; i < TILECUT_TRIES && cut.n < SH4DER_TILECUT_TABLES; i++) {
        sh4der_pvrx_scene_begin();
        sh4der_pvrx_scene_finish();
        sh4der_pvrx_wait_idle();
        sh4der_tilecut_find(&cut);
    }
}

/* Everything the showcase needs before its first frame. */
static bool setup(void) {
    rtt_scene = pvr_mem_malloc(RTT_BYTES);
    rtt_plain = pvr_mem_malloc(RTT_BYTES);
    rtt_post = pvr_mem_malloc(RTT_BYTES);
    if (!rtt_scene || !rtt_plain || !rtt_post || cut.n < SH4DER_TILECUT_TABLES) {
        return false;
    }
    if (!hacc_hud_init(&perf_hud) || !load_textures()) {
        return false;
    }
    build_world_palette();
    compile_headers();
    select_world_bank(BANK_PLAIN);
    if (!build_meshes() || !setup_ppv()) {
        return false;
    }
    build_titles();
    return true;
}

int main(void) {
    pvr_init_params_t params = {
        .opb_sizes = { PVR_BINSIZE_32, PVR_BINSIZE_0, PVR_BINSIZE_16, PVR_BINSIZE_0,
                       PVR_BINSIZE_0 },
        .vertex_buf_size = VBUF_BYTES,
        .autosort_disabled = 1,
        .opb_overflow_count = OPB_OVERFLOW
    };
    sh4der_pvrx_ta_t ta_now;
    uint32_t i;

    sh4der_reset_install();
    if (pvr_init(&params) != 0) {
        printf("ppv_showcase: pvr_init FAILED\n");
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(0.0f, 0.0f, 0.0f);
#ifdef HACC_NETSHOT_PREFIX
    sh4der_netshot_files(HACC_NETSHOT_PREFIX);
#endif
    find_tile_tables();
    if (!setup()) {
        printf("ppv_showcase: setup FAILED\n");
        goto cleanup;
    }

    run_startup_scene();
    calibrate_hud();
#ifdef HACC_NETSHOT_PREFIX
    run_shots();
#else
    run_live();
#endif

cleanup:
    if (!rtt_fatal) {
        sh4der_tilecut_end(&cut);
    }
    sh4der_pvrx_wait_idle();
    sh4der_pvrx_ta_errors(&ta_now);
    printf("ppv_showcase: mesh_refused=%lu rtt_refused=%lu split_refused=%lu ta_errs=",
           (unsigned long)mesh_refused, (unsigned long)rtt_refused,
           (unsigned long)split.refused);
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf("\n");
    hacc_hud_shutdown(&perf_hud);
    free_textures();
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    printf("ppv_showcase: clean exit\n");
    return 0;
}
