/*
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * Plane over clouds: a twin-engine airliner flies along a landscape inside a layer of
 * volumetric clouds. Game mode: 60 seconds in seven camera shots, then the demo quits.
 *
 * The aeroplane, its two engines and the terrain are drawn with PBR materials (see
 * include/hacc/effects/material/pbr_material.h). One master layer list (albedo, a bump
 * multiply under the diffuse light word, then a bump add under the specular word) is
 * compiled for each texture set. The terrain uses the same list without the sheen.
 * The terrain is cut into tiles at load, so every tile takes the fast path and no mesh
 * needs the clipping path.
 *
 * The cloud layer is the cloud block of the heavenly warrior demo: 32 slices, each one a
 * plane at a fixed world x. The far clouds are drawn into a small picture that is stretched
 * over the screen, and a few slices are drawn in the world with the depth test on.
 *
 * Press START to quit early. The performance HUD sits in the top-left corner.
 *
 * Two modes, picked at build time with PLANE_MODE. GAME (the default) runs the 60 frames a
 * second clock described above. CINEMA runs 24 frames a second shown on a 60 Hz screen with a
 * 3-2 pull-down, adds more cloud slices, refreshes every light word each frame, and adds a
 * bloom glow around the sun, film flicker, scratches and specks, and film grain.
 *
 * File: examples/plane_clouds/main.c
 */

/* Build modes. PLANE_MODE picks one; GAME is the default. */
#define PLANE_MODE_GAME     0
#define PLANE_MODE_CINEMA   1
#ifndef PLANE_MODE
#define PLANE_MODE          PLANE_MODE_GAME
#endif

#include <kos.h>
#include <dc/maple.h>
#include <dc/maple/controller.h>
#include <arch/timer.h>
#include <malloc.h>
#include <sh4zam/shz_sh4zam.h>
#include <ksma_mesh.h>
#include <ksma_mesh_ram.h>
#include <ksma_project.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_tilecut.h"
#include "sh4der_sqsend.h"
#if PLANE_MODE == PLANE_MODE_CINEMA
#include "sh4der_film.h"
#include "sh4der_lens.h"
#endif
#ifdef HACC_NETSHOT_PREFIX
#include "sh4der_netload.h"
#endif
#include "hacc/hacc.h"
#include "hacc/hybrid/bump_light_word.h"
#include "hacc/effects/material/pbr_material.h"
#include "plane_baked.h"

/* Screen and view. */
#define SCR_W               640.0f
#define SCR_H               480.0f
#define HALF_W              320.0f
#define HALF_H              240.0f
#define SCREEN_TW           20u
#define SCREEN_TH           15u
#define TILECUT_TRIES       6u
#define VBUF_BYTES          (1280u * 1024u)
#define OPB_OVERFLOW        8
#define VIEW_FOCAL          520.0f
#define VIEW_NEAR           1.0f
#define VIEW_FAR            4000.0f
#define VIEW_MATRIX_SCALE   1.0f
#define VIEW_GUARD_SLOPE    1.5f
#define HUD_Z               950.0f

/* Timing: 60 frames a second for 60 seconds in GAME, 24 frames a second in CINEMA. */
#if PLANE_MODE == PLANE_MODE_CINEMA
#define FRAME_DT            (1.0f / 24.0f)
#define TOTAL_FRAMES        1440u
#define FPS_X10_START       240u
#else
#define FRAME_DT            (1.0f / 60.0f)
#define TOTAL_FRAMES        3600u
#define FPS_X10_START       600u
#endif
#define FRAME_US_AT_60      16667u
#define US_PER_SEC_X10      10000000u
#define FPS_UPDATE_MASK     15u

/* Flight path, in metres and seconds. */
#define FLIGHT_SPEED        80.0f
#define FLIGHT_X0           (-2600.0f)
#define FLIGHT_Y            420.0f
#define BOB_AMP             5.0f
#define BOB_OMEGA           (SHZ_F_TAU / 7.0f)
#define WEAVE_AMP           120.0f
#define WEAVE_OMEGA         (SHZ_F_TAU / 2800.0f)
#define GRAVITY             9.81f
#define WORLD_UP_Y          1.0f

/* Terrain tiles: the ground is cut into squares of this size, TILE_NX by TILE_NZ of them. */
#define TILE_SIZE           200.0f
#define TILE_INV_SIZE       (1.0f / TILE_SIZE)
#define TILE_NX             29u
#define TILE_NZ             11u
#define TILE_COUNT          (TILE_NX * TILE_NZ)
#define TERRAIN_TRIS        2047u
#define ODD_TRI_VERTS      3u

/* Light: the wrap and brightness of the diffuse word, and the sheen of each part. The sheen
 * is the specular word's strength. PLANE_SHEEN scales all of it, 1 being the full strength. */
#ifndef PLANE_SHEEN
#define PLANE_SHEEN         1.0f
#endif
#define SHEEN_BODY          1.0f
#define SHEEN_ENGINE        0.42f
#define DIFFUSE_WRAP        0.6f
#define TERRAIN_WRAP        0.4f
#define LIGHT_BRIGHTNESS    1.0f
#define WORD_SLICES         8u
/* Sun direction towards the light, in world space. The aeroplane flies along +X with its
 * right wing on +Z, so azimuth 240 degrees (0 ahead, 90 right, clockwise from above) and
 * elevation 28 degrees give right -0.76464, up 0.46947, ahead -0.44147. */
#define SUN_X               (-0.44147f)
#define SUN_Y               0.46947f
#define SUN_Z               (-0.76464f)

/* Clouds: the density block stretches over CLOUD_SPAN_X metres and the slab sits between
 * CLOUD_BOTTOM_Y and CLOUD_TOP_Y. */
#define VOL_W               64u
#define VOL_H               64u
#define VOL_D               32u
#define VOL_SLICE_PIX       (VOL_W * VOL_H)
#define VOL_SLICE_BYTES     (VOL_SLICE_PIX * 2u)
#define VOL_DENS_BYTES      (VOL_W * VOL_H * VOL_D)
#define VOL_LIGHT_X         (-0.55f)
#define VOL_LIGHT_Y         0.62f
#define VOL_LIGHT_Z         (-0.56f)
#define CLOUD_SPAN_X        1200.0f
#define CLOUD_SLICE_X       (CLOUD_SPAN_X / (float)VOL_D)
#define INV_CLOUD_SLICE_X   (1.0f / CLOUD_SLICE_X)
#define INV_CLOUD_SPAN_X    (1.0f / CLOUD_SPAN_X)
/* The cloud layer sits under the aeroplane (y 420 m) and over the terrain (y 0 to 250 m). */
#define CLOUD_BOTTOM_Y      250.0f
#define CLOUD_TOP_Y         360.0f
#define CLOUD_SPAN_Y        (CLOUD_TOP_Y - CLOUD_BOTTOM_Y)
#define INV_CLOUD_SPAN_Y    (1.0f / CLOUD_SPAN_Y)
#define SLAB_LO_A           (CLOUD_BOTTOM_Y + 12.0f)
#define SLAB_LO_B           (CLOUD_BOTTOM_Y + 30.0f)
#define SLAB_HI_A           (CLOUD_TOP_Y - 30.0f)
#define SLAB_HI_B           (CLOUD_TOP_Y - 10.0f)

/* Backdrop picture: its size on the chip, the rays' smallest forward part, and the slices. */
#define RAY_TEX_W           64u
#define RAY_TEX_H           64u
#define RAY_VIEW_W          64.0f
#define RAY_VIEW_H          48.0f
#define RAY_U_MAX           (63.5f / (float)RAY_TEX_W)
#define RAY_V_MAX           (47.5f / (float)RAY_TEX_H)
#define RAY_TW              2u
#define RAY_TH              2u
#define RAY_MIN_X           0.2f
#define BG_STEPS            14u
#define BG_NEAR             60.0f
#define BG_STEP             60.0f
#define BG_FADE_A           40.0f
#define BG_FADE_B           120.0f
#define BG_FADE_C           800.0f
#define BG_FADE_D           900.0f

/* Per-mode counts. GAME refreshes one eighth of the plane's light words each frame and draws
 * 14 backdrop slices with 60 m between them and 2 in-world slices. CINEMA refreshes all of
 * them each frame, draws 32 backdrop slices one cloud slice apart, and draws 2 slices behind
 * and 3 slices ahead of the aeroplane. */
#if PLANE_MODE == PLANE_MODE_CINEMA
#define WORD_SLICES_ACTIVE  1u
#define BG_STEPS_ACTIVE     32u
#define BG_STEP_ACTIVE      CLOUD_SLICE_X
#define IN_BEHIND_COUNT     2u
#define IN_AHEAD_COUNT      3u
#else
#define WORD_SLICES_ACTIVE  WORD_SLICES
#define BG_STEPS_ACTIVE     BG_STEPS
#define BG_STEP_ACTIVE      BG_STEP
#define IN_BEHIND_COUNT     1u
#define IN_AHEAD_COUNT      1u
#endif

/* In-world cloud slices: the screen rows of the band, the planes they sit on, and fades. */
#define IN_ROW_TOP          120.0f
#define IN_ROW_MID_A        180.0f
#define IN_ROW_MID_B        300.0f
#define IN_ROW_BOT          360.0f
#define IN_SLICE_AHEAD      60.0f
#define IN_SLICE_BEHIND     (-30.0f)
#define IN_SLICE_ALPHA      245.0f
#define IN_SLICE_TINT       0x00f6faffu
#define IN_FADE_A           40.0f
#define IN_FADE_B           80.0f
#define IN_FADE_C           400.0f
#define IN_FADE_D           500.0f

/* Sun glow: the disc's radius in screen pixels, and how far in front it has to be. */
#define SUN_GLOW_R          18.0f
#define SUN_MIN_FWD         0.05f
#define SUN_ARGB_CORE       0x38fff0c0u
#define SUN_ARGB_EDGE       0x00ffaa40u
#define DISC_RIM            12u
/* Sky depth (1/w): behind the far plane, so terrain and clouds up to VIEW_FAR pass the
 * GREATER depth test against it. */
#define Z_SKY               (0.5f / VIEW_FAR)
#define COL_WHITE           0xffffffffu
#define COL_BLACK           0xff000000u
#define COL_SKY_TOP         0xff1034acu
#define COL_SKY_MID         0xff266ce6u
#define COL_SKY_HOR         0xff90caffu
/* Below the horizon: pale haze, so the terrain fades into the air. */
#define COL_SEA_BOT         0xffb4d2f2u
#define SKY_MID_FRAC        (175.0f / SCR_H)

/* Shots: seven cuts over the 60 seconds. The shot_def table below gives each one its start,
 * length, camera and move. Cuts are hard: the camera jumps to the next shot's start. */
#define SHOT_COUNT          7u
#define SHOT_LEAD_FRAMES    8u
#define SHOT_AIM_DIST       100.0f
#define SHOT_MOVE_NONE      0u
#define SHOT_MOVE_LINE      1u
#define SHOT_MOVE_ORBIT     2u
#define DEG_TO_RAD          (SHZ_F_TAU / 360.0f)
#define HALF_TO_RAD         (0.5f * DEG_TO_RAD)

/* Calibration of the HUD's own GPU cost. */
#define CAL_FRAMES          16u
#define CAL_WARMUP_FRAMES   4u
#define US_PER_MS_X100      10u

#if PLANE_MODE == PLANE_MODE_CINEMA
/* Film pull-down: each film frame stays up for this many 60 Hz vblanks, 3 then 2. */
#define CINEMA_HOLD_EVEN    3u
#define CINEMA_HOLD_ODD     2u

/* Bloom: the sun's disc is drawn into a 64 x 48 picture, then blurred down three times and
 * merged. The textures are 64 x 64 and 32 x 32, and the picture sits in the top left. */
#define BLOOM_HI_W          64u
#define BLOOM_HI_H          48u
#define BLOOM_HI_TEX        64u
#define BLOOM_HI_TILES      2u
#define BLOOM_SMALL_TILES   1u
#define BLOOM_LAYER_Z       10.0f
#define GRAIN_SEED          SH4DER_LENS_GRAIN_SEED
#define BLOOM_MID_W         32u
#define BLOOM_MID_H         24u
#define BLOOM_LO_W          16u
#define BLOOM_LO_H          12u
#define BLOOM_UL_W          8u
#define BLOOM_UL_H          6u
#define BLOOM_SMALL_TEX     32u
#define BLOOM_THRESHOLD     0xffa49492u
#define BLOOM_BLUR_CENTRE   0x44444242u
#define BLOOM_BLUR_CORNER   0x2f2f2d2du
#define BLOOM_MERGE_MID     0x7264605au
#define BLOOM_MERGE_LO      0x947c7670u
#define BLOOM_MERGE_UL      0xb8948a82u
#define BLOOM_TINT_TOP      0xffffede6u
#define BLOOM_TINT_BOT      0xffffdfd6u
#define BLOOM_Z             40.0f
#define BLOOM_SUN_R         30.0f
#define BLOOM_SUN_CORE      0xffffffffu
#define BLOOM_SUN_EDGE      0x00ffffffu

/* Film: the wear is drawn at FILM_Z. The grain is a layer of GRAIN_AMP strength. */
#define FILM_Z              2.0f
#define GRAIN_Z             100.0f
#define GRAIN_AMP           0.08f
#define GRAIN_NEUTRAL       0
#define FILM_SCRATCH_W      1.0f
#define SPECK_Z             2.0f
#define FILM_ALPHA_SCALE    255.0f
#endif

/*
 * One camera shot. Distances are in metres from the aeroplane's middle, in its heading frame:
 * right of the nose, up, and ahead of it. A negative ahead value puts the camera behind.
 *
 *   start_s, dur_s      when the shot starts in the film, and how long it lasts
 *   eye                 where the camera is at the start of the shot
 *   fov_deg             horizontal field of view at the start (a lens of this width)
 *   fov_end_deg         horizontal field of view at the end; the lens eases between them
 *   move                SHOT_MOVE_NONE (the camera stays put), SHOT_MOVE_LINE (it moves along
 *                       move_dir at move_speed metres a second) or SHOT_MOVE_ORBIT (it turns
 *                       round the aeroplane's up axis at move_speed degrees a second, to
 *                       the decreasing angle)
 *   move_dir            unit direction of a LINE move, in right, up, ahead
 *   aim                 1: the camera turns to face the aeroplane; 0: it looks along the
 *                       heading
 *   pitch_deg           the camera's tilt at the start, positive looking down
 *   pitch_rate          how much the tilt changes each second, positive tilting down
 *   bank_deg            the aeroplane's roll for the shot, positive with the right wing down
 *   bank_rate           how fast that roll builds and falls away, in degrees a second
 *
 * Values are the storyboard's (docs/research/14-plane-storyboard.md) with every distance
 * scaled by 1.78 for the 71.2 m aeroplane. The matching data file is
 * shots.json in the hacc-cortana preview folder.
 */
typedef struct shot_def {
    const char *name;
    float       start_s;
    float       dur_s;
    float       eye[3];
    float       fov_deg;
    float       fov_end_deg;
    uint32_t    move;
    float       move_dir[3];
    float       move_speed;
    uint32_t    aim;
    float       pitch_deg;
    float       pitch_rate;
    float       bank_deg;
    float       bank_rate;
} shot_def_t;

/* The seven shots of the film, in order. Hard cuts between them. */
static const shot_def_t shot_table[SHOT_COUNT] = {
    {
        .name = "shot1",
        .start_s = 0.0f,
        .dur_s = 9.0f,
        .eye = { -160.2f, -14.24f, 53.4f },
        .fov_deg = 40.0f,
        .fov_end_deg = 40.0f,
        .move = SHOT_MOVE_LINE,
        .move_dir = { 1.0f, 0.0f, 0.0f },
        .move_speed = 3.0f,
        .aim = 1u,
        .pitch_deg = 2.0f,
        .pitch_rate = 0.0f,
        .bank_deg = 0.0f,
        .bank_rate = 0.0f,
    },
    {
        .name = "shot2",
        .start_s = 9.0f,
        .dur_s = 7.0f,
        .eye = { 24.92f, -21.36f, -97.9f },
        .fov_deg = 60.0f,
        .fov_end_deg = 60.0f,
        .move = SHOT_MOVE_LINE,
        .move_dir = { 0.6727f, 0.0f, 0.7399f },
        .move_speed = 2.7f,
        .aim = 0u,
        .pitch_deg = 0.0f,
        .pitch_rate = 0.0f,
        .bank_deg = 0.0f,
        .bank_rate = 0.0f,
    },
    {
        .name = "shot3",
        .start_s = 16.0f,
        .dur_s = 9.0f,
        .eye = { -71.2f, 106.8f, -160.2f },
        .fov_deg = 24.0f,
        .fov_end_deg = 24.0f,
        .move = SHOT_MOVE_NONE,
        .move_dir = { 0.0f, 0.0f, 0.0f },
        .move_speed = 0.0f,
        .aim = 1u,
        .pitch_deg = 31.0f,
        .pitch_rate = 0.45f,
        .bank_deg = -12.0f,
        .bank_rate = 1.5f,
    },
    {
        .name = "shot4",
        .start_s = 25.0f,
        .dur_s = 9.0f,
        .eye = { -125.86f, -10.68f, 149.99f },
        .fov_deg = 34.0f,
        .fov_end_deg = 34.0f,
        .move = SHOT_MOVE_ORBIT,
        .move_dir = { 0.0f, 0.0f, 0.0f },
        .move_speed = 10.0f,
        .aim = 1u,
        .pitch_deg = 0.0f,
        .pitch_rate = 0.0f,
        .bank_deg = 0.0f,
        .bank_rate = 0.0f,
    },
    {
        .name = "shot5",
        .start_s = 34.0f,
        .dur_s = 9.0f,
        .eye = { 201.14f, -44.5f, 115.7f },
        .fov_deg = 50.0f,
        .fov_end_deg = 50.0f,
        .move = SHOT_MOVE_LINE,
        .move_dir = { 1.0f, 0.0f, 0.0f },
        .move_speed = 5.3f,
        .aim = 1u,
        .pitch_deg = -14.0f,
        .pitch_rate = 0.0f,
        .bank_deg = 0.0f,
        .bank_rate = 0.0f,
    },
    {
        .name = "shot6",
        .start_s = 43.0f,
        .dur_s = 8.0f,
        .eye = { -10.68f, -10.68f, -80.1f },
        .fov_deg = 50.0f,
        .fov_end_deg = 50.0f,
        .move = SHOT_MOVE_NONE,
        .move_dir = { 0.0f, 0.0f, 0.0f },
        .move_speed = 0.0f,
        .aim = 0u,
        .pitch_deg = 0.0f,
        .pitch_rate = 0.0f,
        .bank_deg = 20.0f,
        .bank_rate = 2.7f,
    },
    {
        .name = "shot7",
        .start_s = 51.0f,
        .dur_s = 9.0f,
        .eye = { -231.4f, 35.6f, 0.0f },
        .fov_deg = 18.0f,
        .fov_end_deg = 40.0f,
        .move = SHOT_MOVE_LINE,
        .move_dir = { 0.0f, 0.0f, -1.0f },
        .move_speed = 7.8f,
        .aim = 1u,
        .pitch_deg = 8.7f,
        .pitch_rate = 0.0f,
        .bank_deg = 0.0f,
        .bank_rate = 0.0f,
    },
};

/* One camera basis: where the camera is and the directions it looks along. */
typedef struct cam_basis {
    shz_vec3_t pos;
    shz_vec3_t right;
    shz_vec3_t up;
    shz_vec3_t fwd;
    float      focal;
} cam_basis_t;

/* What one frame needs from the simulation. Two copies: one for the chip, one for the SH-4. */
typedef struct frame_state {
    uint32_t    frame;
    float       time;
    uint32_t    shot;
    cam_basis_t cam;
    shz_vec3_t  pos;
    shz_vec3_t  mx;
    shz_vec3_t  my;
    shz_vec3_t  mz;
    shz_vec4_t  body_rows[3];
    shz_vec4_t  terrain_rows[3];
    shz_vec3_t  sun_model;
    shz_vec3_t  view_model;
} frame_state_t;

/* One part of the aeroplane (the body or an engine): its mesh, frames, light words and
 * stream, plus the projected matrix it was drawn with, for the translucent layers. */
typedef struct plane_part {
    ksma_mesh_t        mesh;
    hacc_bump_frame_t *frames;
    uint32_t          *diffuse;
    uint32_t          *specular;
    hacc_pbr_mesh_t    dressed;
    shz_mat4x4_t       proj;
    bool               drawn;
} plane_part_t;

/* One terrain tile, with the same parts as a plane part and a bounding sphere. */
typedef struct terrain_tile {
    ksma_mesh_t        mesh;
    hacc_bump_frame_t *frames;
    uint32_t          *words;
    hacc_pbr_mesh_t    dressed;
    bool               usable;
    bool               drawn;
} terrain_tile_t;

/* Timing of one shot, summed over its frames. */
typedef struct shot_stats {
    uint64_t cpu_us;
    uint64_t gpu_us;
    uint32_t frames;
} shot_stats_t;

/* Storage. */
static uint8_t          vol_dens[VOL_DENS_BYTES] __attribute__((aligned(32)));
static uint16_t         vol_slice_ram[VOL_SLICE_PIX] __attribute__((aligned(32)));
static pvr_ptr_t        vram_vol_slices;
static hacc_vreg_t      vr_vol_ray;
static sh4der_tilecut_t g_cut;
static hacc_hud_t       perf_hud;
static bool             rtt_fatal;
static uint32_t         rtt_refused;
static float            rim_cos[DISC_RIM + 1u];
static float            rim_sin[DISC_RIM + 1u];
static frame_state_t    states[2];
static ksma_mesh_view_t view;
static ksma_mesh_hdr_t  unused_mesh_hdr;
static shz_vec3_t       sun_world;
static shz_mat4x4_t     terrain_view;
static pvr_poly_hdr_t   hdr_col_op;
static pvr_poly_hdr_t   hdr_col_add;
static pvr_poly_hdr_t   hdr_vol_bg_op;
static pvr_poly_hdr_t   hdr_vol_slice_rtt[VOL_D];
static pvr_poly_hdr_t   hdr_vol_slice_fg[VOL_D];

static hacc_pbr_material_t body_mat;
static hacc_pbr_material_t engine_mat;
static hacc_pbr_material_t terrain_mat;
static plane_part_t        body_part;
static plane_part_t        engine_left;
static plane_part_t        engine_right;
static terrain_tile_t      tiles[TILE_COUNT];
/* The strip lists of all tiles, held only while the tiles are baked (see build_terrain). */
static uint16_t           *tile_pool;
static uint32_t            tile_base[TILE_COUNT];
static uint32_t            tile_len[TILE_COUNT];
static uint32_t            tile_fill[TILE_COUNT];
/* Header the clipped terrain tiles send: the albedo layer's texture, opaque list, no culling. */
static pvr_poly_hdr_t      hdr_terrain_clip __attribute__((aligned(32)));
/* Work area of the clipping path, sized for the largest terrain tile. */
static ksma_mesh_scratch_t terrain_clip_scratch;
static uint32_t            terrain_clip_cap;
/* No vertex count is kept for the opaque list, so the clipping path gets an unlimited budget. */
#define TERRAIN_CLIP_BUDGET 0xFFFFFFFFu
static float               terrain_min_x;
static float               terrain_min_z;
static shot_stats_t        shot_totals[SHOT_COUNT];
static uint32_t            sent_body;
static uint32_t            sent_engines;
static uint32_t            sent_terrain;
static uint32_t            tiles_culled;
static uint32_t            parts_culled;
/* Mesh draws by the sphere test's class, and the frames they were counted over. */
static uint32_t            draws_fast;
static uint32_t            draws_clipped;
static uint32_t            draws_culled;
static uint32_t            scene_frames;

#if PLANE_MODE == PLANE_MODE_CINEMA
/* Bloom chain: the sun's picture, its three blurs and their merge. */
static hacc_bloom_wide_t   fx_bloom;
static hacc_vreg_t         vr_bloom_hi;
static hacc_vreg_t         vr_bloom_mid;
static hacc_vreg_t         vr_bloom_lo;
static hacc_vreg_t         vr_bloom_ul;
static hacc_vreg_t         vr_bloom_comb;
static bool                bloom_ready;
/* Film wear, the two overlay headers it uses, and the grain layer. */
static sh4der_film_t       film;
static pvr_poly_hdr_t      hdr_film_mul;
static pvr_poly_hdr_t      hdr_film_alpha;
static sh4der_lens_grain_t grain;
#endif

/* ---------------------------------------------------------------------------------------- */
/* Small helpers.                                                                           */
/* ---------------------------------------------------------------------------------------- */

/* Make a vector from a three-float table row. */
static shz_vec3_t vec3_row(const float *row) {
    return shz_vec3_init(row[0], row[1], row[2]);
}

/* The index of the shot that is on screen at film time t. Times past the last shot stay on it. */
static uint32_t shot_at_time(float t) {
    uint32_t s;

    for (s = 0u; s + 1u < SHOT_COUNT; s++) {
        if (t < shot_table[s + 1u].start_s) {
            return s;
        }
    }
    return SHOT_COUNT - 1u;
}

/* The x of the cloud slice plane that holds world x: each slice is CLOUD_SLICE_X metres wide. */
static float slice_snap(float x) {
    return shz_floorf(x * INV_CLOUD_SLICE_X) * CLOUD_SLICE_X;
}

/* The index of the cloud slice that holds world x: the block repeats every VOL_D slices. */
static uint32_t slice_index(float x) {
    const int32_t n = (int32_t)shz_floorf(x * INV_CLOUD_SLICE_X);

    return ((uint32_t)n) & (VOL_D - 1u);
}

/* How far world x is from the slice plane below it, from 0 (on that plane) to just under 1
 * (on the next plane up). Used to share a slice's alpha between the two planes around x. */
static float slice_frac(float x) {
    const float cells = x * INV_CLOUD_SLICE_X;

    return cells - shz_floorf(cells);
}

/* 1 when the cloud at height y is inside the slab, fading out at its two faces. */
static float slab_fade(float y) {
    const float lo = shz_smoothstepf(y, SLAB_LO_A, SLAB_LO_B);
    const float hi = 1.0f - shz_smoothstepf(y, SLAB_HI_A, SLAB_HI_B);

    return lo * hi;
}

/* Load the three rows of a 3x4 view matrix into XMTRX. */
static void load_rows(const shz_vec4_t *rows) {
    shz_xmtrx_load_rows_3x4(&rows[0], &rows[1], &rows[2]);
}

/* Rows of the view matrix of camera c: world to camera space. */
static void view_rows(const cam_basis_t *c, shz_vec4_t *rows) {
    rows[0] = shz_vec3_vec4(c->right, -shz_vec3_dot(c->pos, c->right));
    rows[1] = shz_vec3_vec4(c->up, -shz_vec3_dot(c->pos, c->up));
    rows[2] = shz_vec3_vec4(c->fwd, -shz_vec3_dot(c->pos, c->fwd));
}

/* Build camera c: it looks from pos at tgt, with its horizon level. */
static void build_cam(cam_basis_t *c, shz_vec3_t pos, shz_vec3_t tgt, float focal) {
    const shz_vec3_t world_up = shz_vec3_init(0.0f, WORLD_UP_Y, 0.0f);

    c->pos = pos;
    c->fwd = shz_vec3_normalize_safe(shz_vec3_sub(tgt, pos));
    c->right = shz_vec3_normalize_safe(shz_vec3_cross(c->fwd, world_up));
    c->up = shz_vec3_cross(c->right, c->fwd);
    c->focal = focal;
}

/* ---------------------------------------------------------------------------------------- */
/* The simulation: the flight, the shots, the light and the words.                           */
/* ---------------------------------------------------------------------------------------- */

/* How far a shot's bank has built, from 0 to 1: it rises at the bank rate, and falls away over
 * the same time at the end of the shot. A bank too big for half the shot is cut to half. */
static float bank_ramp(float local, float ramp, float dur) {
    const float inv = shz_invf(ramp);
    const float rise = local * inv;
    const float fall = (dur - local) * inv;
    float k = (rise < fall) ? rise : fall;

    if (k > 1.0f) {
        k = 1.0f;
    }
    if (k < 0.0f) {
        k = 0.0f;
    }
    return k;
}

/* The extra roll the shot gives the aeroplane at film time t, in radians. Positive rolls the
 * right wing down. */
static float shot_bank_rad(float t) {
    const shot_def_t *sh = &shot_table[shot_at_time(t)];
    const float mag = shz_fabsf(sh->bank_deg);
    float ramp;

    if (mag <= 0.0f || sh->bank_rate <= 0.0f) {
        return 0.0f;
    }
    ramp = mag / sh->bank_rate;
    if (ramp > 0.5f * sh->dur_s) {
        ramp = 0.5f * sh->dur_s;
    }
    return sh->bank_deg * bank_ramp(t - sh->start_s, ramp, sh->dur_s) * DEG_TO_RAD;
}

/* Where the aeroplane is and how it is turned at time t. Its model's nose is +Z, its top +Y.
 * The heading follows the velocity, and the bank follows the sideways acceleration. */
static void aeroplane_pose(float t, frame_state_t *fs) {
    const float x = FLIGHT_X0 + FLIGHT_SPEED * t;
    const shz_sincos_t weave = shz_sincosf(x * WEAVE_OMEGA);
    const shz_sincos_t bob = shz_sincosf(t * BOB_OMEGA);
    const shz_vec3_t world_up = shz_vec3_init(0.0f, WORLD_UP_Y, 0.0f);
    const shz_vec3_t vel = shz_vec3_init(FLIGHT_SPEED,
                                         BOB_AMP * BOB_OMEGA * bob.cos,
                                         WEAVE_AMP * WEAVE_OMEGA * FLIGHT_SPEED * weave.cos);
    const float side_acc = -WEAVE_AMP * WEAVE_OMEGA * WEAVE_OMEGA * FLIGHT_SPEED *
                           FLIGHT_SPEED * weave.sin;
    const float bank = shz_atan2f(shz_fabsf(side_acc), GRAVITY);
    const float turn_sign = (side_acc >= 0.0f) ? 1.0f : -1.0f;
    /* Signed roll: the turn's bank plus the shot's own roll. Positive rolls the right wing
     * down. right0 below points to the left wing, so the sine enters with a minus sign. */
    const shz_sincos_t roll = shz_sincosf(turn_sign * bank + shot_bank_rad(t));
    shz_vec3_t up0;
    shz_vec3_t right0;
    shz_vec3_t up_b;

    fs->pos = shz_vec3_init(x, FLIGHT_Y + BOB_AMP * bob.sin, WEAVE_AMP * weave.sin);
    fs->mz = shz_vec3_normalize_safe(vel);
    up0 = shz_vec3_normalize_safe(
        shz_vec3_sub(world_up, shz_vec3_scale(fs->mz, shz_vec3_dot(world_up, fs->mz))));
    right0 = shz_vec3_cross(up0, fs->mz);
    up_b = shz_vec3_add(shz_vec3_scale(up0, roll.cos),
                        shz_vec3_scale(right0, -roll.sin));
    fs->my = up_b;
    fs->mx = shz_vec3_cross(up_b, fs->mz);
}

/* Where the camera of shot sh is at local time into the shot, in the heading frame: its start
 * place, moved by the shot's move. */
static shz_vec3_t shot_eye_offset(const shot_def_t *sh, float local) {
    shz_vec3_t eye = vec3_row(sh->eye);

    if (sh->move == SHOT_MOVE_LINE) {
        return shz_vec3_add(eye, shz_vec3_scale(vec3_row(sh->move_dir),
                                                sh->move_speed * local));
    }
    if (sh->move == SHOT_MOVE_ORBIT) {
        /* Turn the place about the up axis by the angle swept so far. The angle decreases,
         * so the place turns clockwise seen from above. */
        const shz_sincos_t sc = shz_sincosf(sh->move_speed * local * DEG_TO_RAD);
        const float r = eye.x * sc.cos - eye.z * sc.sin;
        const float f = eye.z * sc.cos + eye.x * sc.sin;

        eye.x = r;
        eye.z = f;
    }
    return eye;
}

/* The direction the camera looks along, in the heading frame: towards the aeroplane when the
 * shot aims, else straight ahead, then tilted by the shot's pitch at local time. */
static shz_vec3_t shot_look_dir(const shot_def_t *sh, shz_vec3_t eye, float local) {
    const float pitch = (sh->pitch_deg + sh->pitch_rate * local) * DEG_TO_RAD;
    const shz_sincos_t tilt = shz_sincosf(pitch);
    shz_vec3_t flat = shz_vec3_init(0.0f, 0.0f, 1.0f);

    if (sh->aim) {
        flat = shz_vec3_normalize_safe(shz_vec3_init(-eye.x, 0.0f, -eye.z));
    }
    return shz_vec3_init(flat.x * tilt.cos, -tilt.sin, flat.z * tilt.cos);
}

/* The lens width of shot sh at local time: it eases from fov_deg to fov_end_deg over the
 * shot, and the focal length in pixels follows from it. */
static float shot_focal(const shot_def_t *sh, float local) {
    const float ease = shz_smoothstepf(local, 0.0f, sh->dur_s);
    const float fov = sh->fov_deg + (sh->fov_end_deg - sh->fov_deg) * ease;

    return HALF_W * shz_invf(shz_tanf(fov * HALF_TO_RAD));
}

/* A point given in the heading frame (right, up, ahead) as a world point at the aeroplane. */
static shz_vec3_t heading_to_world(const frame_state_t *fs, shz_vec3_t off,
                                   shz_vec3_t right_h, shz_vec3_t fwd_h) {
    const shz_vec3_t world_up = shz_vec3_init(0.0f, WORLD_UP_Y, 0.0f);

    return shz_vec3_add(fs->pos, shz_vec3_add(
        shz_vec3_scale(right_h, off.x),
        shz_vec3_add(shz_vec3_scale(world_up, off.y), shz_vec3_scale(fwd_h, off.z))));
}

/* Set the camera of frame fs at time t. The place and the aim are in the heading frame, which
 * turns with the heading but not the bank, so the horizon stays level. */
static void shot_camera(frame_state_t *fs, float t) {
    const uint32_t s = shot_at_time(t);
    const shot_def_t *sh = &shot_table[s];
    const float local = t - sh->start_s;
    const shz_vec3_t world_up = shz_vec3_init(0.0f, WORLD_UP_Y, 0.0f);
    const shz_vec3_t fwd_h = shz_vec3_normalize_safe(shz_vec3_init(fs->mz.x, 0.0f, fs->mz.z));
    const shz_vec3_t right_h = shz_vec3_normalize_safe(shz_vec3_cross(fwd_h, world_up));
    const shz_vec3_t eye_off = shot_eye_offset(sh, local);
    const shz_vec3_t look = shot_look_dir(sh, eye_off, local);
    const shz_vec3_t tgt_off = shz_vec3_add(eye_off, shz_vec3_scale(look, SHOT_AIM_DIST));

    fs->shot = s;
    build_cam(&fs->cam,
              heading_to_world(fs, eye_off, right_h, fwd_h),
              heading_to_world(fs, tgt_off, right_h, fwd_h),
              shot_focal(sh, local));
}

/* Matrix rows that take the aeroplane's model space to camera space. The model's three axes
 * are seen in the camera frame, and its origin sits at the aeroplane's position. */
static void body_rows(const frame_state_t *fs, shz_vec4_t *rows) {
    const cam_basis_t *c = &fs->cam;
    const shz_vec3_t rel = shz_vec3_sub(fs->pos, c->pos);
    const shz_vec3_t org = shz_vec3_init(shz_vec3_dot(rel, c->right),
                                         shz_vec3_dot(rel, c->up),
                                         shz_vec3_dot(rel, c->fwd));
    const shz_vec3_t ax = shz_vec3_init(shz_vec3_dot(fs->mx, c->right),
                                        shz_vec3_dot(fs->mx, c->up),
                                        shz_vec3_dot(fs->mx, c->fwd));
    const shz_vec3_t ay = shz_vec3_init(shz_vec3_dot(fs->my, c->right),
                                        shz_vec3_dot(fs->my, c->up),
                                        shz_vec3_dot(fs->my, c->fwd));
    const shz_vec3_t az = shz_vec3_init(shz_vec3_dot(fs->mz, c->right),
                                        shz_vec3_dot(fs->mz, c->up),
                                        shz_vec3_dot(fs->mz, c->fwd));

    rows[0] = shz_vec4_init(ax.x, ay.x, az.x, org.x);
    rows[1] = shz_vec4_init(ax.y, ay.y, az.y, org.y);
    rows[2] = shz_vec4_init(ax.z, ay.z, az.z, org.z);
}

/* Light direction, and the view direction, in the aeroplane's own space. */
static void light_in_model(frame_state_t *fs) {
    const shz_vec3_t to_eye = shz_vec3_normalize_safe(shz_vec3_sub(fs->cam.pos, fs->pos));

    fs->sun_model = shz_vec3_init(shz_vec3_dot(sun_world, fs->mx),
                                  shz_vec3_dot(sun_world, fs->my),
                                  shz_vec3_dot(sun_world, fs->mz));
    fs->view_model = shz_vec3_init(shz_vec3_dot(to_eye, fs->mx),
                                   shz_vec3_dot(to_eye, fs->my),
                                   shz_vec3_dot(to_eye, fs->mz));
}

/* Refresh one slice of the light words of a part: the diffuse word and the specular word of
 * each sent vertex in the slice. The slice index comes from the frame. */
static void refresh_part_words(plane_part_t *p,
                               const frame_state_t *fs,
                               uint32_t slice,
                               float sheen) {
    const uint32_t n = p->mesh.send_count;
    const uint32_t from = (slice * n) / WORD_SLICES_ACTIVE;
    const uint32_t to = ((slice + 1u) * n) / WORD_SLICES_ACTIVE;
    uint32_t i;

    for (i = from; i < to; i++) {
        p->diffuse[i] = hacc_bump_diffuse_word(&p->frames[i], fs->sun_model, DIFFUSE_WRAP,
                                               LIGHT_BRIGHTNESS);
        p->specular[i] = hacc_bump_specular_word(&p->frames[i], fs->sun_model,
                                                 fs->view_model, sheen * PLANE_SHEEN);
    }
}

/* Refresh the words of the body and the engines, and hand them to their streams. */
static void refresh_plane_words(const frame_state_t *fs) {
    const uint32_t slice = fs->frame % WORD_SLICES_ACTIVE;

    refresh_part_words(&body_part, fs, slice, SHEEN_BODY);
    refresh_part_words(&engine_left, fs, slice, SHEEN_ENGINE);
    refresh_part_words(&engine_right, fs, slice, SHEEN_ENGINE);
    hacc_pbr_mesh_set_words(&body_part.dressed, &body_mat, HACC_PBR_WORD_DIFFUSE,
                            body_part.diffuse);
    hacc_pbr_mesh_set_words(&body_part.dressed, &body_mat, HACC_PBR_WORD_SPECULAR,
                            body_part.specular);
    hacc_pbr_mesh_set_words(&engine_left.dressed, &engine_mat, HACC_PBR_WORD_DIFFUSE,
                            engine_left.diffuse);
    hacc_pbr_mesh_set_words(&engine_left.dressed, &engine_mat, HACC_PBR_WORD_SPECULAR,
                            engine_left.specular);
    hacc_pbr_mesh_set_words(&engine_right.dressed, &engine_mat, HACC_PBR_WORD_DIFFUSE,
                            engine_right.diffuse);
    hacc_pbr_mesh_set_words(&engine_right.dressed, &engine_mat, HACC_PBR_WORD_SPECULAR,
                            engine_right.specular);
}

/* Simulate frame number frame into fs: the pose, the camera and the light. */
static void sim_frame(frame_state_t *fs, uint32_t frame) {
    const float t = (float)frame * FRAME_DT;

    fs->frame = frame;
    fs->time = t;
    aeroplane_pose(t, fs);
    shot_camera(fs, t);
    body_rows(fs, fs->body_rows);
    view_rows(&fs->cam, fs->terrain_rows);
    light_in_model(fs);
    refresh_plane_words(fs);
}

/* ---------------------------------------------------------------------------------------- */
/* Loading: meshes, frames, tiles and materials.                                            */
/* ---------------------------------------------------------------------------------------- */

/* Build the bump frame of one triangle from its edges and texture coordinates. */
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

    if (du1 * dv2 - du2 * dv1 < 0.0f) {
        u_axis = shz_vec3_neg(u_axis);
        v_axis = shz_vec3_neg(v_axis);
    }
    if (shz_vec3_dot(normal, centre) < 0.0f) {
        normal = shz_vec3_neg(normal);
    }
    return hacc_bump_frame_make(u_axis, v_axis, normal);
}

/* One frame per sent vertex: the frame of the triangle that vertex completes. */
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
            if (k < 2u) {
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

/* The first set-up step that failed: the part it belonged to, what it was doing, and the bytes
 * it asked for. Only the first failure is kept. */
static const char *fail_part;
static const char *fail_what;
static uint32_t    fail_bytes;

/* Record one set-up step. When ok is false and no failure is kept yet, this step is kept.
 * Returns ok, so the caller can test the step where it runs. */
static bool step_ok(const char *part, const char *what, uint32_t bytes, bool ok) {
    if (!ok && fail_what == NULL) {
        fail_part = part;
        fail_what = what;
        fail_bytes = bytes;
    }
    return ok;
}

/* Print the first failed set-up step, with its part, what it was doing and its bytes. */
static void print_setup_failure(void) {
    printf("plane_clouds: setup FAILED at %s: %s, asked %u bytes\n",
           fail_part, fail_what, (unsigned)fail_bytes);
}

/* Bytes that hacc_vreg_alloc asks video memory for: the picture and its guard rows. */
static uint32_t vreg_bytes(uint32_t w, uint32_t h) {
    return w * (h + HACC_PVR021_GUARD_ROWS) * HACC_IMPULSE_BYTES_PER_PX;
}

/* Allocate a block of memory on a 32-byte boundary. Returns NULL when it fails. */
static void *alloc32(size_t bytes) {
    return memalign(32u, bytes);
}

/* Build the master layer list of one material and compile it for one texture set. The
 * sheen is the bump add under the specular word, left out for the terrain. */
static void build_master_def(hacc_pbr_material_def_t *def,
                             const hacc_pbr_texture_src_t *albedo,
                             const hacc_pbr_texture_src_t *bump,
                             int culling,
                             bool sheen) {
    def->textures[0] = *albedo;
    def->textures[1] = *bump;
    def->texture_count = 2u;
    def->layer_count = 0u;
    def->culling = culling;
    hacc_pbr_pom_defaults(&def->pom);
    (void)hacc_pbr_def_add_layer(def, HACC_PBR_LAYER_ALBEDO, 0u, 1.0f, COL_WHITE,
                                 HACC_PBR_WORD_NONE);
    (void)hacc_pbr_def_add_layer(def, HACC_PBR_LAYER_BUMP_MUL, 1u, 1.0f, COL_BLACK,
                                 HACC_PBR_WORD_DIFFUSE);
    if (sheen) {
        (void)hacc_pbr_def_add_layer(def, HACC_PBR_LAYER_BUMP_ADD, 1u, 1.0f, COL_BLACK,
                                     HACC_PBR_WORD_SPECULAR);
    }
}

/* The KallistiOS format flags held in a pvrtex control word: VQ (bit 30), pixel format
 * (bits 29 to 27) and not twiddled (bit 26). The word's other bits (the mipmap flag and the
 * size codes) must not reach the polygon header, where the low bits are the texture address. */
#define PLANE_TXR_FMT_MASK  0x7C000000u
#define PLANE_TXR_FMT(ctl)  ((int)((ctl) & PLANE_TXR_FMT_MASK))

/* The textures of each part, as the bake wrote them. */
static const hacc_pbr_texture_src_t body_albedo = {
    plane_body_albedo_data, PLANE_BODY_ALBEDO_BYTES,
    PLANE_TXR_FMT(PLANE_BODY_ALBEDO_CONTROL),
    512u, 512u, PVR_FILTER_BILINEAR, true
};
static const hacc_pbr_texture_src_t body_bump = {
    plane_body_bump_data, PLANE_BODY_BUMP_BYTES,
    PLANE_TXR_FMT(PLANE_BODY_BUMP_CONTROL),
    PLANE_BODY_BUMP, PLANE_BODY_BUMP, PVR_FILTER_NONE, false
};
static const hacc_pbr_texture_src_t engine_albedo = {
    plane_engine_albedo_data, PLANE_ENGINE_ALBEDO_BYTES,
    PLANE_TXR_FMT(PLANE_ENGINE_ALBEDO_CONTROL),
    256u, 256u, PVR_FILTER_BILINEAR, true
};
static const hacc_pbr_texture_src_t engine_bump = {
    plane_engine_bump_data, PLANE_ENGINE_BUMP_BYTES,
    PLANE_TXR_FMT(PLANE_ENGINE_BUMP_CONTROL),
    128u, 128u, PVR_FILTER_NONE, false
};
static const hacc_pbr_texture_src_t terrain_albedo = {
    plane_terrain_albedo_data, PLANE_TERRAIN_ALBEDO_BYTES,
    PLANE_TXR_FMT(PLANE_TERRAIN_ALBEDO_CONTROL),
    512u, 512u, PVR_FILTER_BILINEAR, true
};
static const hacc_pbr_texture_src_t terrain_bump = {
    plane_terrain_bump_data, PLANE_TERRAIN_BUMP_BYTES,
    PLANE_TXR_FMT(PLANE_TERRAIN_BUMP_CONTROL),
    PLANE_TERRAIN_BUMP, PLANE_TERRAIN_BUMP, PVR_FILTER_NONE, false
};

/* Compile the three materials. Returns false when one is refused. The texture uploads happen
 * inside hacc_pbr_material_init, so a refused upload is named by its material and the bytes of
 * all its textures. */
static bool init_materials(void) {
    hacc_pbr_material_def_t def;

    build_master_def(&def, &body_albedo, &body_bump, PVR_CULLING_CW, true);
    if (!step_ok("body material", "hacc_pbr_material_init (textures)",
                 PLANE_BODY_ALBEDO_BYTES + PLANE_BODY_BUMP_BYTES,
                 hacc_pbr_material_init(&body_mat, &def))) {
        return false;
    }
    build_master_def(&def, &engine_albedo, &engine_bump, PVR_CULLING_NONE, true);
    if (!step_ok("engine material", "hacc_pbr_material_init (textures)",
                 PLANE_ENGINE_ALBEDO_BYTES + PLANE_ENGINE_BUMP_BYTES,
                 hacc_pbr_material_init(&engine_mat, &def))) {
        return false;
    }
    build_master_def(&def, &terrain_albedo, &terrain_bump, PVR_CULLING_CW, false);
    return step_ok("terrain material", "hacc_pbr_material_init (textures)",
                   PLANE_TERRAIN_ALBEDO_BYTES + PLANE_TERRAIN_BUMP_BYTES,
                   hacc_pbr_material_init(&terrain_mat, &def));
}

/* Allocate a 32-byte aligned block as one set-up step. */
static void *alloc_step(const char *part, const char *what, size_t bytes) {
    void *block = alloc32(bytes);

    (void)step_ok(part, what, (uint32_t)bytes, block != NULL);
    return block;
}

/* Bytes one strip-form mesh keeps in RAM: its records, its strip list, its frames, its two
 * light word lists and its PBR streams. */
static uint32_t strip_ram_bytes(uint32_t send, uint32_t strips_len, uint32_t blocks) {
    uint32_t bytes = send * (uint32_t)sizeof(ksma_mesh_vtx_t);

    bytes += strips_len * (uint32_t)sizeof(uint16_t);
    bytes += send * (uint32_t)sizeof(hacc_bump_frame_t);
    bytes += 2u * send * (uint32_t)sizeof(uint32_t);
    bytes += blocks * (uint32_t)sizeof(ksma_meshr_blk_t);
    return bytes;
}

/* The source of one mesh: its records and its strip list. */
static ksma_mesh_src_t part_src(const ksma_mesh_vtx_t *vtx,
                                uint32_t nvtx,
                                const uint16_t *strips,
                                uint32_t nstrips) {
    ksma_mesh_src_t src;

    src.vtx = vtx;
    src.vtx_count = nvtx;
    src.strips = strips;
    src.strips_len = nstrips;
    return src;
}

/* Bake src into mesh in the strip form: each sent vertex gets its own record, in the order it
 * is sent, so the send reads the records straight through. The records and the strip list are
 * allocated here and must outlive the mesh. Returns false when a step is refused. */
static bool bake_strip_mesh(ksma_mesh_t *mesh, const ksma_mesh_src_t *src, const char *part) {
    uint32_t vtx_n = 0u;
    uint32_t strips_n = 0u;
    ksma_mesh_vtx_t *vtx;
    uint16_t *strips;

    if (!step_ok(part, "ksma_mesh_bake_size (strip form)", 0u,
                 ksma_mesh_bake_size(src, KSMA_MESH_STRIPS, &vtx_n, &strips_n) != 0)) {
        return false;
    }
    vtx = alloc_step(part, "strip records", vtx_n * sizeof(ksma_mesh_vtx_t));
    strips = alloc_step(part, "strip list", strips_n * sizeof(uint16_t));
    if (!vtx || !strips) {
        return false;
    }
    return step_ok(part, "ksma_mesh_bake (strip form)",
                   vtx_n * (uint32_t)sizeof(ksma_mesh_vtx_t),
                   ksma_mesh_bake(mesh, vtx, vtx_n, strips, strips_n, src, KSMA_MESH_STRIPS,
                                  &unused_mesh_hdr) != 0);
}

/* Bake one plane part (the body or an engine) in the strip form, then make its frames, its
 * light words and its stream. Returns false when a step is refused. */
static bool setup_part(plane_part_t *p,
                       const ksma_mesh_src_t *src,
                       const char *part,
                       const hacc_pbr_material_t *mat) {
    uint32_t send;
    uint32_t blocks;
    ksma_meshr_blk_t *streams;

    if (!bake_strip_mesh(&p->mesh, src, part)) {
        return false;
    }
    send = p->mesh.send_count;
    blocks = hacc_pbr_mesh_blocks(mat, send);
    p->frames = alloc_step(part, "frames", send * sizeof(hacc_bump_frame_t));
    p->diffuse = alloc_step(part, "diffuse light words", send * sizeof(uint32_t));
    p->specular = alloc_step(part, "specular light words", send * sizeof(uint32_t));
    streams = alloc_step(part, "PBR streams", blocks * sizeof(ksma_meshr_blk_t));
    if (!p->frames || !p->diffuse || !p->specular || !streams) {
        return false;
    }
    build_frames(&p->mesh, p->frames);
    p->drawn = false;
    printf("plane_clouds: strip RAM %s: %lu records, %lu strip entries, %lu bytes\n",
           part, (unsigned long)send, (unsigned long)p->mesh.strips_len,
           (unsigned long)strip_ram_bytes(send, p->mesh.strips_len, blocks));
    return step_ok(part, "hacc_pbr_mesh_bake", 0u,
                   hacc_pbr_mesh_bake(&p->dressed, mat, &p->mesh, streams, blocks));
}

/* The tile that the triangle starting at index k of strip s belongs to: the tile of its
 * centroid. */
static uint32_t tile_of_triangle(const uint16_t *s, uint32_t k) {
    const ksma_mesh_vtx_t *a = &plane_terrain_vtx[s[k]];
    const ksma_mesh_vtx_t *b = &plane_terrain_vtx[s[k + 1u]];
    const ksma_mesh_vtx_t *c = &plane_terrain_vtx[s[k + 2u]];
    const float cx = (a->x + b->x + c->x) * (1.0f / 3.0f);
    const float cz = (a->z + b->z + c->z) * (1.0f / 3.0f);
    int32_t ix = (int32_t)shz_floorf((cx - terrain_min_x) * TILE_INV_SIZE);
    int32_t iz = (int32_t)shz_floorf((cz - terrain_min_z) * TILE_INV_SIZE);

    if (ix < 0) {
        ix = 0;
    }
    if (iz < 0) {
        iz = 0;
    }
    if (ix >= (int32_t)TILE_NX) {
        ix = (int32_t)TILE_NX - 1;
    }
    if (iz >= (int32_t)TILE_NZ) {
        iz = (int32_t)TILE_NZ - 1;
    }
    return (uint32_t)iz * TILE_NX + (uint32_t)ix;
}

/* Append one strip of n vertex indices to a tile's list. With write false only the length
 * is counted. */
static void put_strip(uint32_t tile, const uint16_t *v, uint32_t n, bool write) {
    uint32_t at;
    uint32_t i;

    if (!write) {
        tile_len[tile] += 1u + n;
        return;
    }
    at = tile_base[tile] + tile_fill[tile];
    tile_pool[at] = (uint16_t)n;
    for (i = 0u; i < n; i++) {
        tile_pool[at + 1u + i] = v[i];
    }
    tile_fill[tile] += 1u + n;
}

/*
 * Cut one plane strip into runs of triangles that share a tile. A run that starts on an even
 * triangle keeps the source winding as one strip. A run that starts on an odd triangle is
 * sent as one triangle with its first two corners swapped, which is the winding the source
 * gives it, and the run goes on from the next triangle, which is even.
 */
static void cut_strip_runs(const uint16_t *s, uint32_t n, bool write) {
    uint32_t k = 0u;

    while (k + 2u < n) {
        const uint32_t tile = tile_of_triangle(s, k);
        uint32_t end = k;

        if (k & 1u) {
            const uint16_t odd[ODD_TRI_VERTS] = { s[k + 1u], s[k], s[k + 2u] };

            put_strip(tile, odd, ODD_TRI_VERTS, write);
            k++;
            continue;
        }
        while (end + 3u < n && tile_of_triangle(s, end + 1u) == tile) {
            end++;
        }
        put_strip(tile, s + k, end - k + 3u, write);
        k = end + 1u;
    }
}

/* Walk every strip of the terrain and cut it. write false counts, true fills the lists. */
static void cut_terrain(bool write) {
    const uint16_t *p = plane_terrain_strips;
    const uint16_t *const end = plane_terrain_strips + PLANE_TERRAIN_STRIP_LEN;

    while (p < end) {
        const uint32_t n = *p++;

        cut_strip_runs(p, n, write);
        p += n;
    }
}

/* The lowest x and z of the terrain's records, to place the tile grid. */
static void find_terrain_origin(void) {
    uint32_t i;

    terrain_min_x = plane_terrain_vtx[0].x;
    terrain_min_z = plane_terrain_vtx[0].z;
    for (i = 1u; i < PLANE_TERRAIN_VTX_COUNT; i++) {
        if (plane_terrain_vtx[i].x < terrain_min_x) {
            terrain_min_x = plane_terrain_vtx[i].x;
        }
        if (plane_terrain_vtx[i].z < terrain_min_z) {
            terrain_min_z = plane_terrain_vtx[i].z;
        }
    }
}

/* Bytes and records of all terrain tiles in strip form, summed for the set-up print. */
static uint32_t terrain_ram_bytes;
static uint32_t terrain_ram_records;

/* Bake one terrain tile in the strip form, then make its frames, light words and stream.
 * Returns false when a step is refused. */
static bool setup_tile(uint32_t tile) {
    terrain_tile_t *t = &tiles[tile];
    ksma_mesh_src_t src;
    uint32_t send;
    uint32_t blocks;
    ksma_meshr_blk_t *streams;

    t->usable = false;
    if (tile_len[tile] == 0u) {
        return true;
    }
    src = part_src(plane_terrain_vtx, PLANE_TERRAIN_VTX_COUNT,
                   &tile_pool[tile_base[tile]], tile_len[tile]);
    if (!bake_strip_mesh(&t->mesh, &src, "terrain tile")) {
        return false;
    }
    if (!ksma_mesh_set_clip(&t->mesh, &hdr_terrain_clip, 1)) {
        return false;
    }
    if (t->mesh.vtx_count > terrain_clip_cap) {
        terrain_clip_cap = t->mesh.vtx_count;
    }
    send = t->mesh.send_count;
    blocks = hacc_pbr_mesh_blocks(&terrain_mat, send);
    t->frames = alloc_step("terrain tile", "frames", send * sizeof(hacc_bump_frame_t));
    t->words = alloc_step("terrain tile", "diffuse light words", send * sizeof(uint32_t));
    streams = alloc_step("terrain tile", "PBR streams", blocks * sizeof(ksma_meshr_blk_t));
    if (!t->frames || !t->words || !streams) {
        return false;
    }
    build_frames(&t->mesh, t->frames);
    hacc_bump_diffuse_words(t->frames, send, sun_world, TERRAIN_WRAP, LIGHT_BRIGHTNESS,
                            t->words);
    if (!step_ok("terrain tile", "hacc_pbr_mesh_bake", 0u,
                 hacc_pbr_mesh_bake(&t->dressed, &terrain_mat, &t->mesh, streams, blocks))) {
        return false;
    }
    hacc_pbr_mesh_set_words(&t->dressed, &terrain_mat, HACC_PBR_WORD_DIFFUSE, t->words);
    terrain_ram_bytes += strip_ram_bytes(send, t->mesh.strips_len, blocks);
    terrain_ram_records += send;
    t->usable = true;
    t->drawn = false;
    return true;
}

/* Compile the header the clipped terrain tiles send. It takes the albedo layer's texture,
 * format, filter and depth settings, with no culling: the clipping path culls on the CPU. */
static void compile_terrain_clip_hdr(void) {
    hacc_layer_depth_t depth = HACC_LAYER_DEPTH_SURFACE_INIT;
    hacc_sampler_opts_t opts;
    hacc_sampler_t sampler;

    opts.filter = terrain_albedo.filter;
    opts.uv_clamp = PVR_UVCLAMP_NONE;
    opts.culling = PVR_CULLING_NONE;
    opts.depth = depth;
    opts.mipmap = terrain_albedo.mipmap;
    hacc_sampler_init_opts(&sampler, terrain_mat.tex[0], terrain_albedo.fmt,
                           (int)terrain_albedo.w, (int)terrain_albedo.h, &opts);
    shz_memcpy32(&hdr_terrain_clip, &sampler.hdr_op, sizeof(hdr_terrain_clip));
}

/* Allocate the clipping path's work area for the largest terrain tile. Returns false when
 * a step is refused. */
static bool setup_clip_scratch(void) {
    const uint32_t cap = terrain_clip_cap;

    if (cap == 0u) {
        terrain_clip_scratch.cap = 0u;
        return true;
    }
    terrain_clip_scratch.xf = alloc_step("terrain", "clip scratch positions",
                                         cap * 8u * sizeof(float));
    terrain_clip_scratch.codes = alloc_step("terrain", "clip scratch codes",
                                            cap * sizeof(uint8_t));
    terrain_clip_scratch.argb = alloc_step("terrain", "clip scratch colours",
                                           cap * sizeof(uint32_t));
    if (!terrain_clip_scratch.xf || !terrain_clip_scratch.codes || !terrain_clip_scratch.argb) {
        return false;
    }
    terrain_clip_scratch.cap = cap;
    return true;
}

/* Cut the terrain into tiles and bake each one. The strip lists of every tile are cut into
 * one temporary pool, which is freed once the tiles are baked. Returns false when a step is
 * refused. */
static bool build_terrain(void) {
    uint32_t total = 0u;
    uint32_t i;
    bool ok = true;

    compile_terrain_clip_hdr();
    terrain_clip_cap = 0u;
    find_terrain_origin();
    for (i = 0u; i < TILE_COUNT; i++) {
        tile_len[i] = 0u;
        tile_fill[i] = 0u;
    }
    cut_terrain(false);
    for (i = 0u; i < TILE_COUNT; i++) {
        tile_base[i] = total;
        total += tile_len[i];
    }
    tile_pool = (uint16_t *)alloc_step("terrain", "tile strip pool",
                                       total * sizeof(uint16_t));
    if (!tile_pool) {
        return false;
    }
    cut_terrain(true);
    terrain_ram_bytes = 0u;
    terrain_ram_records = 0u;
    for (i = 0u; ok && i < TILE_COUNT; i++) {
        ok = setup_tile(i);
        if (!ok) {
            printf("plane_clouds: terrain tile %u refused\n", (unsigned)i);
        }
    }
    free(tile_pool);
    tile_pool = NULL;
    if (ok) {
        ok = setup_clip_scratch();
    }
    if (ok) {
        printf("plane_clouds: strip RAM terrain: %lu records, %lu bytes\n",
               (unsigned long)terrain_ram_records, (unsigned long)terrain_ram_bytes);
    }
    return ok;
}

/* Bake the body, both engines and the terrain. Returns false when any is refused. */
static bool build_scene(void) {
    ksma_mesh_src_t src;

    sun_world = shz_vec3_normalize_safe(shz_vec3_init(SUN_X, SUN_Y, SUN_Z));
    src = part_src(plane_body_vtx, PLANE_BODY_VTX_COUNT,
                   plane_body_strips, PLANE_BODY_STRIP_LEN);
    if (!setup_part(&body_part, &src, "body", &body_mat)) {
        return false;
    }
    src = part_src(plane_engine_left_vtx, PLANE_ENGINE_LEFT_VTX_COUNT,
                   plane_engine_left_strips, PLANE_ENGINE_LEFT_STRIP_LEN);
    if (!setup_part(&engine_left, &src, "left engine", &engine_mat)) {
        return false;
    }
    src = part_src(plane_engine_right_vtx, PLANE_ENGINE_RIGHT_VTX_COUNT,
                   plane_engine_right_strips, PLANE_ENGINE_RIGHT_STRIP_LEN);
    if (!setup_part(&engine_right, &src, "right engine", &engine_mat)) {
        return false;
    }
    return build_terrain();
}

/* Build the sun glow's disc steps: the sine and cosine of each rim point. */
static void init_rim(void) {
    const float step = SHZ_F_TAU * shz_invf((float)DISC_RIM);
    uint32_t i;

    for (i = 0u; i <= DISC_RIM; i++) {
        const shz_sincos_t sc = shz_sincosf((float)i * step);

        rim_cos[i] = sc.cos;
        rim_sin[i] = sc.sin;
    }
}

/* Build the polygon headers the demo draws with. */
static void compile_headers(void) {
    pvr_poly_cxt_t cxt;
    uint32_t k;

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
    cxt.depth.write = PVR_DEPTHWRITE_ENABLE;
    pvr_poly_compile(&hdr_col_op, &cxt);

    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_SRCALPHA;
    cxt.blend.dst = PVR_BLEND_ONE;
    pvr_poly_compile(&hdr_col_add, &cxt);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY,
                     PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED,
                     (int)RAY_TEX_W, (int)RAY_TEX_H, vr_vol_ray.tex, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
    cxt.depth.write = PVR_DEPTHWRITE_ENABLE;
    pvr_poly_compile(&hdr_vol_bg_op, &cxt);

    for (k = 0u; k < VOL_D; k++) {
        const pvr_ptr_t tex = (pvr_ptr_t)((uint8_t *)vram_vol_slices + k * VOL_SLICE_BYTES);

        pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY,
                         PVR_TXRFMT_ARGB4444 | PVR_TXRFMT_NONTWIDDLED,
                         (int)VOL_W, (int)VOL_H, tex, PVR_FILTER_BILINEAR);
        cxt.gen.culling = PVR_CULLING_NONE;
        cxt.gen.alpha = PVR_ALPHA_ENABLE;
        cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
        cxt.txr.env = PVR_TXRENV_MODULATEALPHA;
        cxt.txr.uv_clamp = PVR_UVCLAMP_V;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = PVR_BLEND_SRCALPHA;
        cxt.blend.dst = PVR_BLEND_INVSRCALPHA;

        cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
        pvr_poly_compile(&hdr_vol_slice_rtt[k], &cxt);

        cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
        pvr_poly_compile(&hdr_vol_slice_fg[k], &cxt);
    }
}

#if PLANE_MODE == PLANE_MODE_CINEMA
/* Compile the two film headers: the multiply for the flicker and the alpha blend for the
 * scratches and specks. */
static void compile_film_headers(void) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_DISABLE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_DESTCOLOR;
    cxt.blend.dst = PVR_BLEND_ZERO;
    pvr_poly_compile(&hdr_film_mul, &cxt);

    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.blend.src = PVR_BLEND_SRCALPHA;
    cxt.blend.dst = PVR_BLEND_INVSRCALPHA;
    pvr_poly_compile(&hdr_film_alpha, &cxt);
}

/* Make the CINEMA pieces: the film settings, the five bloom textures, their headers and the
 * grain. Returns false when a block cannot be had or a setting is refused. */
static bool setup_cinema(void) {
    sh4der_film_init(&film, SCR_W, SCR_H);
    if (!step_ok("cinema", "film settings", 0u, sh4der_film_valid(&film))) {
        return false;
    }
    if (!step_ok("cinema", "bloom hi texture", vreg_bytes(BLOOM_HI_TEX, BLOOM_HI_TEX),
                 hacc_vreg_alloc(&vr_bloom_hi, BLOOM_HI_TEX, BLOOM_HI_TEX)) ||
        !step_ok("cinema", "bloom mid texture",
                 vreg_bytes(BLOOM_SMALL_TEX, BLOOM_SMALL_TEX),
                 hacc_vreg_alloc(&vr_bloom_mid, BLOOM_SMALL_TEX, BLOOM_SMALL_TEX)) ||
        !step_ok("cinema", "bloom low texture",
                 vreg_bytes(BLOOM_SMALL_TEX, BLOOM_SMALL_TEX),
                 hacc_vreg_alloc(&vr_bloom_lo, BLOOM_SMALL_TEX, BLOOM_SMALL_TEX)) ||
        !step_ok("cinema", "bloom ultra-low texture",
                 vreg_bytes(BLOOM_SMALL_TEX, BLOOM_SMALL_TEX),
                 hacc_vreg_alloc(&vr_bloom_ul, BLOOM_SMALL_TEX, BLOOM_SMALL_TEX)) ||
        !step_ok("cinema", "bloom combine texture",
                 vreg_bytes(BLOOM_SMALL_TEX, BLOOM_SMALL_TEX),
                 hacc_vreg_alloc(&vr_bloom_comb, BLOOM_SMALL_TEX, BLOOM_SMALL_TEX))) {
        return false;
    }
    hacc_bloom_wide_init(&fx_bloom,
                         vr_bloom_hi.tex, (int)BLOOM_HI_W, (int)BLOOM_HI_H,
                         (int)BLOOM_HI_TEX, (int)BLOOM_HI_TEX,
                         vr_bloom_mid.tex, (int)BLOOM_MID_W, (int)BLOOM_MID_H,
                         (int)BLOOM_SMALL_TEX, (int)BLOOM_SMALL_TEX,
                         vr_bloom_lo.tex, (int)BLOOM_LO_W, (int)BLOOM_LO_H,
                         (int)BLOOM_SMALL_TEX, (int)BLOOM_SMALL_TEX,
                         vr_bloom_ul.tex, (int)BLOOM_UL_W, (int)BLOOM_UL_H,
                         (int)BLOOM_SMALL_TEX, (int)BLOOM_SMALL_TEX,
                         vr_bloom_comb.tex, (int)BLOOM_MID_W, (int)BLOOM_MID_H,
                         (int)BLOOM_SMALL_TEX, (int)BLOOM_SMALL_TEX);
    compile_film_headers();
    return step_ok("cinema", "lens grain layer", 0u,
                   sh4der_lens_grain_make(&grain, SH4DER_LENS_GRAIN_TILE, 1u, GRAIN_SEED,
                                          SH4DER_LENS_GRAIN_MONO) != 0);
}

/* Make the effects that only the CINEMA mode has. */
static bool setup_mode_effects(void) {
    return setup_cinema();
}
#else
/* GAME has no effects of its own beyond the scene. */
static bool setup_mode_effects(void) {
    return true;
}
#endif

/* Bake the cloud density block and upload its slices to video memory. */
static void bake_volume_clouds(void) {
    const uint64_t t0 = timer_us_gettime64();
    uint32_t iz;

    hacc_fx_vol_cloud_bake_dens3d(vol_dens, VOL_W, VOL_H, VOL_D);
    for (iz = 0u; iz < VOL_D; iz++) {
        const pvr_ptr_t dst = (pvr_ptr_t)((uint8_t *)vram_vol_slices + iz * VOL_SLICE_BYTES);

        hacc_fx_vol_cloud_bake_slice_argb4444(vol_dens, VOL_W, VOL_H, VOL_D, iz,
                                              VOL_LIGHT_X, VOL_LIGHT_Y, VOL_LIGHT_Z,
                                              vol_slice_ram);
        pvr_txr_load(vol_slice_ram, dst, VOL_SLICE_BYTES);
    }
    printf("PLANE CLOUDS BAKE: %ux%ux%u in %lu ms\n", (unsigned)VOL_W, (unsigned)VOL_H,
           (unsigned)VOL_D, (unsigned long)((timer_us_gettime64() - t0) / 1000u));
}

/* The view of the mesh culling test: the same projection the chip uses. */
static void init_view(void) {
    view.sx = VIEW_FOCAL;
    view.sy = VIEW_FOCAL;
    view.cx = HALF_W;
    view.cy = HALF_H;
    view.zs = 1.0f;
    view.oargb = 0u;
    view.clip.kx = HALF_W * shz_invf(VIEW_FOCAL);
    view.clip.ky = HALF_H * shz_invf(VIEW_FOCAL);
    view.clip.gkx = VIEW_GUARD_SLOPE;
    view.clip.gky = VIEW_GUARD_SLOPE;
    view.clip.near_z = VIEW_NEAR;
    view.clip.far_z = VIEW_FAR;
    view.scale = VIEW_MATRIX_SCALE;
    ksma_mesh_view_set(&view);
}

/* Give the mesh view the lens of the frame being drawn, so the sphere test and the clipping
 * path see the same view as the cloud slices. */
static void set_view_focal(float focal) {
    const float inv = shz_invf(focal);

    view.sx = focal;
    view.sy = focal;
    view.clip.kx = HALF_W * inv;
    view.clip.ky = HALF_H * inv;
    ksma_mesh_view_set(&view);
}

/* ---------------------------------------------------------------------------------------- */
/* The cloud layer: the backdrop picture and the slices in the world.                       */
/* ---------------------------------------------------------------------------------------- */

/* Finish a render-to-texture pass. A pass the chip did not finish stops the demo. */
static void end_rtt_pass(hacc_rtt_pass_t *pass,
                         const char *name,
                         uint32_t *cpu_us,
                         uint32_t *gpu_us) {
    if (hacc_rtt_end(&g_cut, pass, cpu_us, gpu_us)) {
        return;
    }
    if (!rtt_fatal) {
        printf("plane_clouds: pass %s FAILED, shutting down\n", name);
    }
    rtt_fatal = true;
}

/* Count a backdrop pass the tile cut refused, and say so the first time it happens. */
static void note_rtt_refused(void) {
    if (rtt_refused == 0u) {
        printf("plane_clouds: tile cut refused, backdrop pass skipped\n");
    }
    rtt_refused++;
}

/* Colour of a cloud slice vertex: a pale white with the given alpha (0 to 255). */
static uint32_t cloud_argb(float alpha) {
    const uint32_t a = (uint32_t)(shz_saturatef(alpha * (1.0f / 255.0f)) * 255.0f);

    return (a << 24) | IN_SLICE_TINT;
}

/* The sky as three colour bands over a w by h area, down to the horizon row horizon_y. */
static void draw_sky(float w, float h, float horizon_y) {
    const float mid_y = h * SKY_MID_FRAC;
    uint32_t sq = sh4der_sqsend_begin();

    sq = sh4der_sqsend_hdr(sq, &hdr_col_op);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, 0.0f,    Z_SKY, 0.0f, 0.0f, COL_SKY_TOP);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     w,    0.0f,    Z_SKY, 0.0f, 0.0f, COL_SKY_TOP);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, mid_y,   Z_SKY, 0.0f, 0.0f, COL_SKY_MID);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, w,    mid_y,   Z_SKY, 0.0f, 0.0f, COL_SKY_MID);

    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, mid_y,   Z_SKY, 0.0f, 0.0f, COL_SKY_MID);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     w,    mid_y,   Z_SKY, 0.0f, 0.0f, COL_SKY_MID);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, horizon_y, Z_SKY, 0.0f, 0.0f, COL_SKY_HOR);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, w,    horizon_y, Z_SKY, 0.0f, 0.0f, COL_SKY_HOR);

    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, horizon_y, Z_SKY, 0.0f, 0.0f, COL_SKY_HOR);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     w,    horizon_y, Z_SKY, 0.0f, 0.0f, COL_SKY_HOR);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, h,       Z_SKY, 0.0f, 0.0f, COL_SEA_BOT);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, w,    h,       Z_SKY, 0.0f, 0.0f, COL_SEA_BOT);
    sh4der_sqsend_end(sq);
}

/* The screen row of the horizon for camera c, in screen pixels. */
static float horizon_row(const cam_basis_t *c) {
    const shz_vec3_t flat = shz_vec3_normalize_safe(shz_vec3_init(c->fwd.x, 0.0f, c->fwd.z));
    const float along = shz_vec3_dot(flat, c->fwd);
    float row = HALF_H;

    if (along > SUN_MIN_FWD) {
        row = HALF_H - c->focal * shz_vec3_dot(flat, c->up) * shz_invf(along);
    }
    return shz_clampf(row, 0.0f, SCR_H);
}

/* The four view rays through the screen corners, and 1 / (the forward part of each ray). */
static void build_corner_rays(const cam_basis_t *c, shz_vec3_t rd[4], float inv_rdx[4]) {
    const float nx = HALF_W * shz_invf(c->focal);
    const float ny = HALF_H * shz_invf(c->focal);
    const float sx[4] = { -nx, nx, -nx, nx };
    const float sy[4] = { ny, ny, -ny, -ny };
    uint32_t k;

    for (k = 0u; k < 4u; k++) {
        rd[k] = shz_vec3_add(c->fwd, shz_vec3_add(shz_vec3_scale(c->right, sx[k]),
                                                  shz_vec3_scale(c->up, sy[k])));
        inv_rdx[k] = shz_invf(shz_fmaxf(rd[k].x, RAY_MIN_X));
    }
}

/* Draw one cloud slice over the whole w by h target. The slice is the plane at world x =
 * plane_x; each corner's texture coordinates are where its ray meets the plane. */
static void emit_cloud_quad(const pvr_poly_hdr_t *hdr,
                            float w,
                            float h,
                            const cam_basis_t *c,
                            const shz_vec3_t rd[4],
                            const float inv_rdx[4],
                            float plane_x,
                            float alpha) {
    float u[4];
    float v[4];
    float it[4];
    float a[4];
    uint32_t k;
    uint32_t sq;

    for (k = 0u; k < 4u; k++) {
        const float t = (plane_x - c->pos.x) * inv_rdx[k];
        const float hy = shz_fmaf(rd[k].y, t, c->pos.y);
        const float hz = shz_fmaf(rd[k].z, t, c->pos.z);

        u[k] = hz * INV_CLOUD_SPAN_X;
        v[k] = (CLOUD_TOP_Y - hy) * INV_CLOUD_SPAN_Y;
        it[k] = shz_invf(t);
        a[k] = alpha * slab_fade(hy);
    }
    sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, hdr);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, 0.0f, 0.0f, it[0], u[0], v[0], cloud_argb(a[0]));
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, w, 0.0f, it[1], u[1], v[1], cloud_argb(a[1]));
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, 0.0f, h, it[2], u[2], v[2], cloud_argb(a[2]));
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, w, h, it[3], u[3], v[3], cloud_argb(a[3]));
    sh4der_sqsend_end(sq);
}

/* A fade in the distance d: 0 near the camera, 1 across the middle, 0 far away. */
static float range_fade(float d, float a, float b, float c, float e) {
    return shz_smoothstepf(d, a, b) * (1.0f - shz_smoothstepf(d, c, e));
}

/* Where the sun is on screen, in screen pixels. False when it is behind the camera. */
static bool sun_screen(const cam_basis_t *c, float *sx, float *sy) {
    const float fwd = shz_vec3_dot(sun_world, c->fwd);
    float inv = 0.0f;

    if (fwd <= SUN_MIN_FWD) {
        return false;
    }
    inv = shz_invf(fwd);
    *sx = HALF_W + c->focal * shz_vec3_dot(sun_world, c->right) * inv;
    *sy = HALF_H - c->focal * shz_vec3_dot(sun_world, c->up) * inv;
    return true;
}

/* Send a filled oval as DISC_RIM triangles around its centre. The header must be queued. */
static uint32_t send_disc_fan(uint32_t sq,
                              float cx,
                              float cy,
                              float rx,
                              float ry,
                              float z,
                              uint32_t c_mid,
                              uint32_t c_edge) {
    uint32_t i;

    for (i = 0u; i < DISC_RIM; i += 2u) {
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                               shz_fmaf(rim_cos[i], rx, cx),
                               shz_fmaf(rim_sin[i], ry, cy),
                               z, 0.0f, 0.0f, c_edge);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, cx, cy, z, 0.0f, 0.0f, c_mid);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                               shz_fmaf(rim_cos[i + 1u], rx, cx),
                               shz_fmaf(rim_sin[i + 1u], ry, cy),
                               z, 0.0f, 0.0f, c_edge);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL,
                               shz_fmaf(rim_cos[i + 2u], rx, cx),
                               shz_fmaf(rim_sin[i + 2u], ry, cy),
                               z, 0.0f, 0.0f, c_edge);
    }
    return sq;
}

/* Draw the two slice planes that bracket world x, each with the share of alpha it owns.
 * The step slides from one plane to the next as the camera moves, so nothing jumps. */
static void emit_backdrop_pair(const cam_basis_t *c,
                               const shz_vec3_t rd[4],
                               const float inv_rdx[4],
                               float x_world,
                               float alpha) {
    const float lo = slice_snap(x_world);
    const float hi = lo + CLOUD_SLICE_X;
    const float share = slice_frac(x_world);
    const float alpha_lo = alpha * (1.0f - share);
    const float alpha_hi = alpha * share;

    if (alpha_lo > 2.0f) {
        emit_cloud_quad(&hdr_vol_slice_rtt[slice_index(lo)], RAY_VIEW_W, RAY_VIEW_H,
                        c, rd, inv_rdx, lo, alpha_lo);
    }
    if (alpha_hi > 2.0f) {
        emit_cloud_quad(&hdr_vol_slice_rtt[slice_index(hi)], RAY_VIEW_W, RAY_VIEW_H,
                        c, rd, inv_rdx, hi, alpha_hi);
    }
}

/* Draw the cloud backdrop into the small picture: the sky, then the far slices from far to
 * near, then the sun's glow. Adds the pass's CPU and GPU time to the counters. */
static void render_backdrop(const frame_state_t *fs, uint32_t *cpu_us, uint32_t *gpu_us) {
    hacc_rtt_pass_t pass;
    shz_vec3_t rd[4];
    float inv_rdx[4];
    const float scale_y = RAY_VIEW_H / SCR_H;
    const float scale_x = RAY_VIEW_W / SCR_W;
    float sx = 0.0f;
    float sy = 0.0f;
    int32_t step;
    uint32_t sq;

    if (rtt_fatal) {
        return;
    }
    build_corner_rays(&fs->cam, rd, inv_rdx);
    if (!hacc_rtt_begin(&g_cut, &pass, vr_vol_ray.tex, RAY_TEX_W, RAY_TEX_H, RAY_TEX_W,
                        RAY_TW, RAY_TH)) {
        note_rtt_refused();
        hacc_rtt_end(&g_cut, &pass, cpu_us, gpu_us);
        return;
    }

    pvr_list_begin(PVR_LIST_OP_POLY);
    draw_sky(RAY_VIEW_W, RAY_VIEW_H, horizon_row(&fs->cam) * scale_y);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    for (step = (int32_t)BG_STEPS_ACTIVE - 1; step >= 0; step--) {
        const float d = BG_NEAR + (float)step * BG_STEP_ACTIVE;
        const float x_world = fs->cam.pos.x + d;
        const float fade = range_fade(d, BG_FADE_A, BG_FADE_B, BG_FADE_C, BG_FADE_D);
        const float alpha = shz_saturatef(fade) * 255.0f;

        emit_backdrop_pair(&fs->cam, rd, inv_rdx, x_world, alpha);
    }
    if (sun_screen(&fs->cam, &sx, &sy)) {
        sq = sh4der_sqsend_begin();
        sq = sh4der_sqsend_hdr(sq, &hdr_col_add);
        sq = send_disc_fan(sq, sx * scale_x, sy * scale_y, SUN_GLOW_R * scale_x,
                           SUN_GLOW_R * scale_y, 2.0f, SUN_ARGB_CORE, SUN_ARGB_EDGE);
        sh4der_sqsend_end(sq);
    }
    pvr_list_finish();

    end_rtt_pass(&pass, "cloud backdrop", cpu_us, gpu_us);
}

/* Draw one cloud slice in the world as a band across the screen, at the plane x = plane_x.
 * It is depth-tested, so the aeroplane and the terrain can hide it. */
static void emit_cloud_band(const pvr_poly_hdr_t *hdr,
                            const cam_basis_t *c,
                            float plane_x,
                            float alpha) {
    const float ys[4] = { IN_ROW_TOP, IN_ROW_MID_A, IN_ROW_MID_B, IN_ROW_BOT };
    const float row_alpha[4] = { 0.0f, alpha, alpha, 0.0f };
    const float inv_f = shz_invf(c->focal);
    const shz_vec3_t r_nx = shz_vec3_scale(c->right, HALF_W * inv_f);
    uint32_t sq = sh4der_sqsend_begin();
    uint32_t row;

    sq = sh4der_sqsend_hdr(sq, hdr);
    for (row = 0u; row < 4u; row++) {
        const float ny = (HALF_H - ys[row]) * inv_f;
        const shz_vec3_t base = shz_vec3_add(c->fwd, shz_vec3_scale(c->up, ny));
        const shz_vec3_t rd_l = shz_vec3_sub(base, r_nx);
        const shz_vec3_t rd_r = shz_vec3_add(base, r_nx);
        const float t_l = (plane_x - c->pos.x) * shz_invf(shz_fmaxf(rd_l.x, RAY_MIN_X));
        const float t_r = (plane_x - c->pos.x) * shz_invf(shz_fmaxf(rd_r.x, RAY_MIN_X));
        const float hy_l = shz_fmaf(rd_l.y, t_l, c->pos.y);
        const float hy_r = shz_fmaf(rd_r.y, t_r, c->pos.y);
        const float u_l = shz_fmaf(rd_l.z, t_l, c->pos.z) * INV_CLOUD_SPAN_X;
        const float u_r = shz_fmaf(rd_r.z, t_r, c->pos.z) * INV_CLOUD_SPAN_X;
        const float v_l = (CLOUD_TOP_Y - hy_l) * INV_CLOUD_SPAN_Y;
        const float v_r = (CLOUD_TOP_Y - hy_r) * INV_CLOUD_SPAN_Y;
        const uint32_t eol = (row == 3u) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;

        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, 0.0f, ys[row], shz_invf(t_l), u_l, v_l,
                               cloud_argb(row_alpha[row] * slab_fade(hy_l)));
        sq = sh4der_sqsend_vtx(sq, eol, SCR_W, ys[row], shz_invf(t_r), u_r, v_r,
                               cloud_argb(row_alpha[row] * slab_fade(hy_r)));
    }
    sh4der_sqsend_end(sq);
}

static void draw_world_plane(const frame_state_t *fs, float plane_x, float share) {
    const float d = plane_x - fs->cam.pos.x;
    const float fade = range_fade(d, IN_FADE_A, IN_FADE_B, IN_FADE_C, IN_FADE_D);
    const float alpha = shz_saturatef(fade) * IN_SLICE_ALPHA * share;

    if (d > IN_FADE_A && alpha > 2.0f) {
        emit_cloud_band(&hdr_vol_slice_fg[slice_index(plane_x)], &fs->cam, plane_x, alpha);
    }
}

/* Draw the in-world slice at offset from the aeroplane: the two planes around it, sharing
 * the alpha, so the slice does not jump when the aeroplane crosses a plane. */
static void draw_world_slice(const frame_state_t *fs, float offset) {
    const float x_world = fs->pos.x + offset;
    const float share = slice_frac(x_world);
    const float lo = slice_snap(x_world);

    draw_world_plane(fs, lo, 1.0f - share);
    draw_world_plane(fs, lo + CLOUD_SLICE_X, share);
}

/* ---------------------------------------------------------------------------------------- */
/* The scene: the aeroplane, the terrain tiles and the clouds in the world.                  */
/* ---------------------------------------------------------------------------------------- */

/* Add one mesh's sphere-test class to the frame counts. */
static void count_class(int cls) {
    if (cls == KSMA_MESH_FAST) {
        draws_fast++;
    } else if (cls == KSMA_MESH_CLIPPED) {
        draws_clipped++;
    } else {
        draws_culled++;
    }
}

/* Send the opaque layer of one aeroplane part, if it passes the fast path. */
static void draw_part_opaque(plane_part_t *p,
                             const hacc_pbr_material_t *mat,
                             const shz_vec4_t *rows,
                             uint32_t *sent) {
    uint32_t sq;
    int cls;

    load_rows(rows);
    cls = ksma_mesh_classify(&p->mesh, &view, VIEW_MATRIX_SCALE);
    count_class(cls);
    p->drawn = (cls == KSMA_MESH_FAST);
    if (!p->drawn) {
        parts_culled++;
        return;
    }
    ksma_meshr_xmtrx_apply(&view);
    shz_xmtrx_store_4x4(&p->proj);
    sq = sh4der_sqsend_begin();
    sq = hacc_pbr_draw_opaque(&p->dressed, mat, sq);
    sh4der_sqsend_end(sq);
    *sent += p->mesh.send_count;
}

/* Send the translucent layers of one aeroplane part under the matrix its opaque layer used. */
static void draw_part_later(plane_part_t *p, const hacc_pbr_material_t *mat) {
    uint32_t sq;

    if (!p->drawn) {
        return;
    }
    shz_xmtrx_load_4x4(&p->proj);
    sq = sh4der_sqsend_begin();
    sq = hacc_pbr_draw_layers(&p->dressed, mat, sq);
    sh4der_sqsend_end(sq);
}

/* Send one terrain tile that crosses the near plane or the guard band, on the clipping path.
 * The matrix in XMTRX is still the one the sphere test used (model to view), so nothing is
 * applied here. Only the albedo layer is sent: a clipped tile draws unlit albedo until
 * pbr_material.h has a clipped send, so its bump layer is never drawn. */
static void draw_terrain_clipped(terrain_tile_t *t) {
    uint32_t budget = TERRAIN_CLIP_BUDGET;
    uint32_t sq;

    sq = sh4der_sqsend_begin();
    (void)ksma_mesh_draw(&t->mesh, &view, &terrain_clip_scratch, &sq, &budget);
    sh4der_sqsend_end(sq);
}

/* Send the opaque layer of each terrain tile. A tile that passes the fast path goes out with
 * its PBR layers; a tile that is clipped goes out on the clipping path (albedo only). */
static void draw_terrain_opaque(uint32_t *sent) {
    uint32_t i;

    for (i = 0u; i < TILE_COUNT; i++) {
        terrain_tile_t *t = &tiles[i];
        uint32_t sq;

        t->drawn = false;
        if (!t->usable) {
            continue;
        }
        int cls;

        shz_xmtrx_load_4x4(&terrain_view);
        cls = ksma_mesh_classify(&t->mesh, &view, VIEW_MATRIX_SCALE);
        count_class(cls);
        if (cls == KSMA_MESH_CLIPPED) {
            draw_terrain_clipped(t);
            continue;
        }
        if (cls != KSMA_MESH_FAST) {
            tiles_culled++;
            continue;
        }
        ksma_meshr_xmtrx_apply(&view);
        sq = sh4der_sqsend_begin();
        sq = hacc_pbr_draw_opaque(&t->dressed, &terrain_mat, sq);
        sh4der_sqsend_end(sq);
        t->drawn = true;
        *sent += t->mesh.send_count;
    }
}

/* Send the translucent layers of each drawn terrain tile. */
static void draw_terrain_later(void) {
    uint32_t i;

    for (i = 0u; i < TILE_COUNT; i++) {
        terrain_tile_t *t = &tiles[i];
        uint32_t sq;

        if (!t->drawn) {
            continue;
        }
        shz_xmtrx_load_4x4(&terrain_view);
        ksma_meshr_xmtrx_apply(&view);
        sq = sh4der_sqsend_begin();
        sq = hacc_pbr_draw_layers(&t->dressed, &terrain_mat, sq);
        sh4der_sqsend_end(sq);
    }
}

#if PLANE_MODE == PLANE_MODE_CINEMA
/* ---------------------------------------------------------------------------------------- */
/* CINEMA layers: the bloom glow around the sun, the film wear and the grain.                */
/* ---------------------------------------------------------------------------------------- */

/* Send one flat-coloured rectangle as a strip of four vertices, under the header hdr. */
static void send_flat_rect(const pvr_poly_hdr_t *hdr,
                           float x0,
                           float y0,
                           float x1,
                           float y1,
                           float z,
                           uint32_t argb) {
    uint32_t sq = sh4der_sqsend_begin();

    sq = sh4der_sqsend_hdr(sq, hdr);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, x0, y0, z, 0.0f, 0.0f, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, x1, y0, z, 0.0f, 0.0f, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, x0, y1, z, 0.0f, 0.0f, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, x1, y1, z, 0.0f, 0.0f, argb);
    sh4der_sqsend_end(sq);
}

/* The colour of a film mark: white when light, black when not, with alpha 0 .. 1. */
static uint32_t film_argb(float alpha, int light) {
    const uint32_t a = (uint32_t)(shz_saturatef(alpha) * FILM_ALPHA_SCALE);
    const uint32_t rgb = light ? 0x00ffffffu : 0x00000000u;

    return (a << 24) | rgb;
}

/* Draw the source picture of the bloom: a black base, then the sun's disc, then the extract
 * that keeps only its bright part. The pass's target must already be begun. */
static void draw_bloom_source(const frame_state_t *fs) {
    const float scale_x = (float)BLOOM_HI_W / SCR_W;
    const float scale_y = (float)BLOOM_HI_H / SCR_H;
    float sx = 0.0f;
    float sy = 0.0f;
    uint32_t sq;

    pvr_list_begin(PVR_LIST_OP_POLY);
    send_flat_rect(&hdr_col_op, 0.0f, 0.0f, (float)BLOOM_HI_W, (float)BLOOM_HI_H, Z_SKY,
                   COL_BLACK);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    if (sun_screen(&fs->cam, &sx, &sy)) {
        sq = sh4der_sqsend_begin();
        sq = sh4der_sqsend_hdr(sq, &hdr_col_add);
        sq = send_disc_fan(sq, sx * scale_x, sy * scale_y, BLOOM_SUN_R * scale_x,
                           BLOOM_SUN_R * scale_y, 2.0f, BLOOM_SUN_CORE, BLOOM_SUN_EDGE);
        sh4der_sqsend_end(sq);
    }
    hacc_bloom_wide_extract(&fx_bloom, (float)BLOOM_HI_W, (float)BLOOM_HI_H, BLOOM_LAYER_Z,
                            BLOOM_THRESHOLD, 0u);
    pvr_list_finish();
}

/* Begin a bloom pass on target vr. A pass the tile cut refuses is counted and skipped. */
static bool bloom_begin(hacc_rtt_pass_t *pass,
                        const hacc_vreg_t *vr,
                        uint32_t w,
                        uint32_t h,
                        uint32_t tiles) {
    if (hacc_rtt_begin(&g_cut, pass, vr->tex, w, h, vr->stride_px, tiles, tiles)) {
        return true;
    }
    note_rtt_refused();
    hacc_rtt_end(&g_cut, pass, NULL, NULL);
    return false;
}

/* Finish a bloom pass and add its CPU and GPU times to the frame's totals. */
static void bloom_pass_end(hacc_rtt_pass_t *pass,
                           const char *name,
                           uint32_t *cpu_us,
                           uint32_t *gpu_us) {
    uint32_t c = 0u;
    uint32_t g = 0u;

    end_rtt_pass(pass, name, &c, &g);
    *cpu_us += c;
    *gpu_us += g;
}

/* Render the bloom chain for the frame: the sun's source, three blurs and their merge. Sets
 * bloom_ready only when every pass was drawn. */
static void render_bloom(const frame_state_t *fs, uint32_t *cpu_us, uint32_t *gpu_us) {
    hacc_rtt_pass_t pass;

    bloom_ready = false;
    if (rtt_fatal || !bloom_begin(&pass, &vr_bloom_hi, BLOOM_HI_W, BLOOM_HI_H,
                                  BLOOM_HI_TILES)) {
        return;
    }
    draw_bloom_source(fs);
    bloom_pass_end(&pass, "bloom source", cpu_us, gpu_us);

    if (rtt_fatal || !bloom_begin(&pass, &vr_bloom_mid, BLOOM_MID_W, BLOOM_MID_H,
                                  BLOOM_SMALL_TILES)) {
        return;
    }
    hacc_bloom_wide_blur1(&fx_bloom, (float)BLOOM_MID_W, (float)BLOOM_MID_H,
                          BLOOM_BLUR_CENTRE, BLOOM_BLUR_CORNER);
    bloom_pass_end(&pass, "bloom blur 1", cpu_us, gpu_us);

    if (rtt_fatal || !bloom_begin(&pass, &vr_bloom_lo, BLOOM_LO_W, BLOOM_LO_H,
                                  BLOOM_SMALL_TILES)) {
        return;
    }
    hacc_bloom_wide_blur2(&fx_bloom, (float)BLOOM_LO_W, (float)BLOOM_LO_H,
                          BLOOM_BLUR_CENTRE, BLOOM_BLUR_CORNER);
    bloom_pass_end(&pass, "bloom blur 2", cpu_us, gpu_us);

    if (rtt_fatal || !bloom_begin(&pass, &vr_bloom_ul, BLOOM_UL_W, BLOOM_UL_H,
                                  BLOOM_SMALL_TILES)) {
        return;
    }
    hacc_bloom_wide_blur3(&fx_bloom, (float)BLOOM_UL_W, (float)BLOOM_UL_H,
                          BLOOM_BLUR_CENTRE, BLOOM_BLUR_CORNER);
    bloom_pass_end(&pass, "bloom blur 3", cpu_us, gpu_us);

    if (rtt_fatal || !bloom_begin(&pass, &vr_bloom_comb, BLOOM_MID_W, BLOOM_MID_H,
                                  BLOOM_SMALL_TILES)) {
        return;
    }
    hacc_bloom_wide_combine(&fx_bloom, (float)BLOOM_MID_W, (float)BLOOM_MID_H,
                            BLOOM_MERGE_MID, BLOOM_MERGE_LO, BLOOM_MERGE_UL);
    bloom_pass_end(&pass, "bloom merge", cpu_us, gpu_us);
    bloom_ready = !rtt_fatal;
}

/* Draw the film wear over the frame: the flicker (a full-screen multiply), the scratches and
 * the specks. The gate weave is left out: the picture's projection centre is baked into the
 * meshes and the backdrop, so it cannot be moved without rebuilding them. */
static void draw_film_wear(const frame_state_t *fs) {
    const uint32_t flicker = sh4der_film_exposure_argb(&film, fs->time, NULL, 0.0f);
    sh4der_film_scratch_t line;
    sh4der_film_speck_t specks[SH4DER_FILM_SPECKS_MAX];
    uint32_t slot;
    unsigned n;
    unsigned i;

    send_flat_rect(&hdr_film_mul, 0.0f, 0.0f, SCR_W, SCR_H, FILM_Z, flicker);
    for (slot = 0u; slot < SH4DER_FILM_SCRATCH_SLOTS; slot++) {
        if (sh4der_film_scratch(&film, slot, fs->time, &line)) {
            send_flat_rect(&hdr_film_alpha, line.x, 0.0f, line.x + FILM_SCRATCH_W, SCR_H,
                           FILM_Z, film_argb(line.alpha, line.light));
        }
    }
    n = sh4der_film_specks(&film, fs->time, specks, SH4DER_FILM_SPECKS_MAX);
    for (i = 0u; i < n; i++) {
        const sh4der_film_speck_t *sp = &specks[i];

        send_flat_rect(&hdr_film_alpha, sp->x, sp->y, sp->x + sp->size, sp->y + sp->size,
                       SPECK_Z, film_argb(sp->alpha, sp->light));
    }
}

/* The CINEMA layers over the finished scene, back to front: the bloom glow, the film wear,
 * then the grain. Call inside the open translucent list, before the HUD. */
static void draw_cinema_layers(const frame_state_t *fs) {
    if (bloom_ready) {
        hacc_bloom_wide_composite(&fx_bloom, SCR_W, SCR_H, BLOOM_Z, BLOOM_TINT_TOP,
                                  BLOOM_TINT_BOT);
    }
    draw_film_wear(fs);
    sh4der_lens_grain_draw(&grain, fs->frame, 0.0f, 0.0f, SCR_W, SCR_H, GRAIN_Z, GRAIN_AMP,
                           GRAIN_NEUTRAL);
}
#endif

/* Render the small pictures of a frame: the backdrop, and in CINEMA the bloom chain. Adds
 * their CPU and GPU times to the counters. */
static void render_passes(const frame_state_t *fs, uint32_t *cpu_us, uint32_t *gpu_us) {
    render_backdrop(fs, cpu_us, gpu_us);
#if PLANE_MODE == PLANE_MODE_CINEMA
    render_bloom(fs, cpu_us, gpu_us);
#endif
}

/* The in-world slices' offsets from the aeroplane, behind it and ahead of it. */
#if PLANE_MODE == PLANE_MODE_CINEMA
static const float in_behind_off[IN_BEHIND_COUNT] = { -CLOUD_SLICE_X, -2.0f * CLOUD_SLICE_X };
static const float in_ahead_off[IN_AHEAD_COUNT] = {
    CLOUD_SLICE_X, 2.0f * CLOUD_SLICE_X, 3.0f * CLOUD_SLICE_X
};
#else
static const float in_behind_off[IN_BEHIND_COUNT] = { IN_SLICE_BEHIND };
static const float in_ahead_off[IN_AHEAD_COUNT] = { IN_SLICE_AHEAD };
#endif

/* Draw each in-world slice in the list, at its offset from the aeroplane. */
static void draw_world_slices(const frame_state_t *fs, const float *offsets, uint32_t count) {
    uint32_t i;

    for (i = 0u; i < count; i++) {
        draw_world_slice(fs, offsets[i]);
    }
}

/* Draw one frame: the backdrop and the opaque parts, then the translucent parts with the cloud
 * slices in between, then the HUD. cpu_us gets the scene's CPU time, without the HUD. */
static void submit_scene(const frame_state_t *fs, bool draw_hud, uint32_t *cpu_us) {
    const uint64_t t0 = timer_us_gettime64();
    uint64_t t1;
    uint32_t sent_frame_body = 0u;
    uint32_t sent_frame_eng = 0u;
    uint32_t sent_frame_ter = 0u;

    if (rtt_fatal) {
        return;
    }
    scene_frames++;
    set_view_focal(fs->cam.focal);
    load_rows(fs->terrain_rows);
    shz_xmtrx_store_4x4(&terrain_view);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&hdr_vol_bg_op, 0.0f, 0.0f, SCR_W, SCR_H, Z_SKY,
                 0.0f, 0.0f, RAY_U_MAX, RAY_V_MAX, COL_WHITE, COL_WHITE);
    draw_terrain_opaque(&sent_frame_ter);
    draw_part_opaque(&body_part, &body_mat, fs->body_rows, &sent_frame_body);
    draw_part_opaque(&engine_left, &engine_mat, fs->body_rows, &sent_frame_eng);
    draw_part_opaque(&engine_right, &engine_mat, fs->body_rows, &sent_frame_eng);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    draw_terrain_later();
    draw_world_slices(fs, in_behind_off, IN_BEHIND_COUNT);
    draw_part_later(&body_part, &body_mat);
    draw_part_later(&engine_left, &engine_mat);
    draw_part_later(&engine_right, &engine_mat);
    draw_world_slices(fs, in_ahead_off, IN_AHEAD_COUNT);
#if PLANE_MODE == PLANE_MODE_CINEMA
    draw_cinema_layers(fs);
#endif
    t1 = timer_us_gettime64();
    if (draw_hud) {
        hacc_hud_draw(&perf_hud, HUD_Z);
    }
    pvr_list_finish();
    sh4der_pvrx_scene_finish();

    sent_body += sent_frame_body;
    sent_engines += sent_frame_eng;
    sent_terrain += sent_frame_ter;
    if (cpu_us) {
        *cpu_us = (uint32_t)(t1 - t0);
    }
}

/* Measure what the HUD costs on the chip, so the HUD can take that out of its figure. */
static void calibrate_hud_discount(void) {
    pvr_stats_t st;
    uint64_t off_sum = 0u;
    uint64_t on_sum = 0u;
    uint32_t n = 0u;
    uint32_t i;
    uint32_t overhead = 0u;

    sim_frame(&states[0], 0u);
    for (i = 0u; i < CAL_FRAMES; i++) {
        submit_scene(&states[0], false, NULL);
        sh4der_pvrx_wait_idle();
        if (i >= CAL_WARMUP_FRAMES && pvr_get_stats(&st) == 0) {
            off_sum += st.rnd_last_time / 1000u;
        }
    }
    for (i = 0u; i < CAL_FRAMES; i++) {
        submit_scene(&states[0], true, NULL);
        sh4der_pvrx_wait_idle();
        if (i >= CAL_WARMUP_FRAMES && pvr_get_stats(&st) == 0) {
            on_sum += st.rnd_last_time / 1000u;
            n++;
        }
    }
    if (n > 0u && on_sum > off_sum) {
        overhead = (uint32_t)((on_sum - off_sum) / n);
    }
    hacc_hud_set_gpu_discount(&perf_hud, overhead);
}

/* Add one frame's CPU and GPU time to its shot. */
static void add_shot_time(uint32_t shot, uint32_t cpu_us, uint32_t gpu_us) {
    shot_totals[shot].cpu_us += cpu_us;
    shot_totals[shot].gpu_us += gpu_us;
    shot_totals[shot].frames++;
}

/* Print a sum of microseconds, over frames, as an average in milliseconds with two decimals. */
static void print_ms(uint64_t sum_us, uint32_t frames) {
    uint64_t avg_x100 = 0u;

    if (frames > 0u) {
        avg_x100 = sum_us / frames / US_PER_MS_X100;
    }
    printf("%lu.%02lu", (unsigned long)(avg_x100 / 100u), (unsigned long)(avg_x100 % 100u));
}

/* Print a count over frames as an average with two decimals. */
static void print_avg(uint32_t total, uint32_t frames) {
    uint32_t avg_x100 = 0u;

    if (frames > 0u) {
        avg_x100 = (total * 100u) / frames;
    }
    printf("%lu.%02lu", (unsigned long)(avg_x100 / 100u), (unsigned long)(avg_x100 % 100u));
}

/* Print the averages of each shot, the chip's error counts and the vertices sent. */
static void print_report(void) {
    sh4der_pvrx_ta_t ta_now;
    pvr_stats_t st;
    uint32_t s;
    uint32_t i;
    uint32_t counted;

    /* Largest vertex buffer use of any frame, against the size given to pvr_init. */
    if (pvr_get_stats(&st) == 0) {
        printf("PLANE VBUF peak=%lu of %lu bytes\n", (unsigned long)st.vtx_buffer_used_max,
               (unsigned long)VBUF_BYTES);
    }

    printf("plane_clouds: mesh draws per frame over %lu frames: fast ",
           (unsigned long)scene_frames);
    print_avg(draws_fast, scene_frames);
    printf(" clipped ");
    print_avg(draws_clipped, scene_frames);
    printf(" culled ");
    print_avg(draws_culled, scene_frames);
    printf("\n");
    for (s = 0u; s < SHOT_COUNT; s++) {
        printf("PLANE SHOT %s: frames=%lu cpu_ms=", shot_table[s].name,
               (unsigned long)shot_totals[s].frames);
        print_ms(shot_totals[s].cpu_us, shot_totals[s].frames);
        printf(" gpu_ms=");
        print_ms(shot_totals[s].gpu_us, shot_totals[s].frames);
        printf("\n");
    }
    sh4der_pvrx_ta_errors(&ta_now);
    printf("plane_clouds: ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", (unsigned long)sh4der_pvrx_ta_opb_switches());
    counted = 0u;
    for (s = 0u; s < SHOT_COUNT; s++) {
        counted += shot_totals[s].frames;
    }
    if (counted == 0u) {
        counted = 1u;
    }
    printf("plane_clouds: vertices per frame: body=%lu engines=%lu terrain=%lu\n",
           (unsigned long)(sent_body / counted),
           (unsigned long)(sent_engines / counted),
           (unsigned long)(sent_terrain / counted));
}

#ifndef HACC_NETSHOT_PREFIX
/* True when START is held on the first controller. */
static bool start_pressed(void) {
    maple_device_t *pad = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
    const cont_state_t *cs;

    if (!pad) {
        return false;
    }
    cs = (const cont_state_t *)maple_dev_status(pad);
    return cs && (cs->buttons & CONT_START);
}

#if PLANE_MODE == PLANE_MODE_CINEMA
/* Keep a film frame on the screen for its share of 60 Hz vblanks: 3 for an even frame and 2
 * for an odd one, so 5 vblanks carry 2 frames and the picture runs at 24 frames a second. */
static void hold_film_frame(uint32_t frame) {
    const uint32_t holds = ((frame & 1u) != 0u) ? CINEMA_HOLD_ODD : CINEMA_HOLD_EVEN;
    uint32_t i;

    for (i = 0u; i < holds; i++) {
        vid_waitvbl();
    }
}
#endif

/* Play the demo. While the chip draws one frame, the next one is simulated into the other
 * state. START quits early. */
static void run_demo(void) {
    uint32_t cur = 0u;
    uint32_t frame = 0u;
    uint32_t fps_x10 = FPS_X10_START;
    uint64_t t_start;

    /* The calibration frames above were sent too. Clear their counts so the report covers
     * only the frames that are played. */
    sent_body = 0u;
    sent_engines = 0u;
    sent_terrain = 0u;
    draws_fast = 0u;
    draws_clipped = 0u;
    draws_culled = 0u;
    scene_frames = 0u;
    sim_frame(&states[cur], 0u);
    t_start = timer_us_gettime64();
    while (frame < TOTAL_FRAMES) {
        const uint32_t next = cur ^ 1u;
        uint32_t c_pass = 0u;
        uint32_t g_pass = 0u;
        uint32_t c_main = 0u;
        uint32_t g_main = 0u;
        pvr_stats_t st;

        if (rtt_fatal || start_pressed()) {
            break;
        }
        render_passes(&states[cur], &c_pass, &g_pass);
        submit_scene(&states[cur], true, &c_main);
        if (frame + 1u < TOTAL_FRAMES) {
            sim_frame(&states[next], frame + 1u);
        }
        sh4der_pvrx_wait_idle();
        if (pvr_get_stats(&st) == 0) {
            g_main = (uint32_t)(st.rnd_last_time / 1000u);
        }
        add_shot_time(states[cur].shot, c_pass + c_main, g_pass + g_main);
        if ((frame & FPS_UPDATE_MASK) == FPS_UPDATE_MASK) {
            const uint32_t el = (uint32_t)(timer_us_gettime64() - t_start);

            if (el > 0u) {
                fps_x10 = (uint32_t)(((uint64_t)(frame + 1u) * US_PER_SEC_X10) / el);
            }
        }
        hacc_hud_sample(&perf_hud, timer_us_gettime64(), c_pass + c_main, g_pass + g_main,
                        fps_x10);
#if PLANE_MODE == PLANE_MODE_CINEMA
        hold_film_frame(frame);
#endif
        cur = next;
        frame++;
    }
    printf("plane_clouds: played frames=%lu\n", (unsigned long)frame);
}
#endif

#ifdef HACC_NETSHOT_PREFIX
/* Frames timed after each screenshot, so every shot has real CPU, GPU and HUD figures. */
#define SHOT_TIMED_FRAMES   120u

/* Draw the frames from first to first + count - 1 the way the game does, and add each
 * frame's time to its shot. The HUD is sampled once per frame. */
static void time_frames(uint32_t first, uint32_t count) {
    uint32_t f;
    uint32_t fps_x10 = FPS_X10_START;
    const uint64_t t_start = timer_us_gettime64();

    for (f = first; f < first + count; f++) {
        uint32_t c_pass = 0u;
        uint32_t g_pass = 0u;
        uint32_t c_main = 0u;
        uint32_t g_main = 0u;
        pvr_stats_t st;

        sim_frame(&states[0], f);
        render_passes(&states[0], &c_pass, &g_pass);
        submit_scene(&states[0], true, &c_main);
        sh4der_pvrx_wait_idle();
        if (rtt_fatal) {
            return;
        }
        if (pvr_get_stats(&st) == 0) {
            g_main = (uint32_t)(st.rnd_last_time / 1000u);
        }
        add_shot_time(states[0].shot, c_pass + c_main, g_pass + g_main);
        if ((f & FPS_UPDATE_MASK) == FPS_UPDATE_MASK) {
            const uint32_t el = (uint32_t)(timer_us_gettime64() - t_start);

            if (el > 0u) {
                fps_x10 = (uint32_t)(((uint64_t)(f - first + 1u) * US_PER_SEC_X10) / el);
            }
        }
        hacc_hud_sample(&perf_hud, timer_us_gettime64(), c_pass + c_main, g_pass + g_main,
                        fps_x10);
    }
}

/* Make the screenshot at frame k. The frames before it are drawn first, one by one, so the
 * backdrop of frame k is ready when it is read back. */
static void snap_frame(uint32_t k, const char *name) {
    const uint32_t first = (k > SHOT_LEAD_FRAMES) ? (k - SHOT_LEAD_FRAMES) : 0u;

    time_frames(first, k - first);
    if (rtt_fatal) {
        return;
    }
    sim_frame(&states[0], k);
    {
        uint32_t c_pass = 0u;
        uint32_t g_pass = 0u;
        uint32_t c_main = 0u;

        render_passes(&states[0], &c_pass, &g_pass);
        submit_scene(&states[0], true, &c_main);
    }
    sh4der_pvrx_wait_idle();
    if (rtt_fatal) {
        return;
    }
    /* Let the finished frame flip to the display before it is read back. */
    vid_waitvbl();
    sh4der_netshot(name);
    printf("PLANE SNAP: %s (frame %lu)\n", name, (unsigned long)k);
    time_frames(k + 1u, SHOT_TIMED_FRAMES);
}

/* The frame in the middle of shot s, for the shot's screenshot. */
static uint32_t shot_mid_frame(uint32_t s) {
    const float mid = shot_table[s].start_s + 0.5f * shot_table[s].dur_s;

    return (uint32_t)(mid / FRAME_DT + 0.5f);
}

/* One screenshot in the middle of each of the seven shots. */
static void run_screenshots(void) {
    uint32_t s;

    for (s = 0u; s < SHOT_COUNT; s++) {
        snap_frame(shot_mid_frame(s), shot_table[s].name);
    }
}
#endif

/* Stop the chip, print the report and hand the console back. */
static void shut_down(void) {
    sh4der_pvrx_wait_idle();
    print_report();
    hacc_hud_shutdown(&perf_hud);
    hacc_vreg_free(&vr_vol_ray);
#if PLANE_MODE == PLANE_MODE_CINEMA
    hacc_vreg_free(&vr_bloom_hi);
    hacc_vreg_free(&vr_bloom_mid);
    hacc_vreg_free(&vr_bloom_lo);
    hacc_vreg_free(&vr_bloom_ul);
    hacc_vreg_free(&vr_bloom_comb);
    sh4der_lens_grain_free(&grain);
#endif
    if (vram_vol_slices) {
        pvr_mem_free(vram_vol_slices);
    }
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    printf("plane_clouds: clean exit\n");
}

int main(void) {
    pvr_init_params_t params = {
        .opb_sizes = {
            PVR_BINSIZE_32, PVR_BINSIZE_0, PVR_BINSIZE_32, PVR_BINSIZE_0, PVR_BINSIZE_0
        },
        .vertex_buf_size = VBUF_BYTES,
        .dma_enabled = 0,
        .fsaa_enabled = 0,
        .autosort_disabled = 1,
        .opb_overflow_count = OPB_OVERFLOW,
        .vbuf_doublebuf_disabled = 0
    };
    uint32_t i;

    sh4der_reset_install();
    if (pvr_init(&params) != 0) {
        printf("plane_clouds: pvr_init FAILED\n");
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    printf("plane_clouds: VRAM free after pvr_init %u bytes\n",
           (unsigned)pvr_mem_available());
    pvr_set_bg_color(0.07f, 0.22f, 0.69f);
#ifdef HACC_NETSHOT_PREFIX
    sh4der_netshot_files(HACC_NETSHOT_PREFIX);
#endif

    sh4der_tilecut_init(&g_cut, SCREEN_TW, SCREEN_TH);
    for (i = 0u; i < TILECUT_TRIES && g_cut.n < SH4DER_TILECUT_TABLES; i++) {
        sh4der_pvrx_scene_begin();
        sh4der_pvrx_scene_finish();
        sh4der_pvrx_wait_idle();
        sh4der_tilecut_find(&g_cut);
    }

    vram_vol_slices = pvr_mem_malloc(VOL_D * VOL_SLICE_BYTES);
    if (!step_ok("cloud slices", "pvr_mem_malloc", VOL_D * VOL_SLICE_BYTES,
                 vram_vol_slices != NULL) ||
        !step_ok("backdrop target", "hacc_vreg_alloc (video memory)",
                 vreg_bytes(RAY_TEX_W, RAY_TEX_H),
                 hacc_vreg_alloc(&vr_vol_ray, RAY_TEX_W, RAY_TEX_H)) ||
        !step_ok("HUD", "hacc_hud_init (font atlas)", HACC_HUD_ATLAS_BYTES,
                 hacc_hud_init(&perf_hud)) ||
        !step_ok("terrain cut", "tilecut tables", 0u,
                 g_cut.n >= SH4DER_TILECUT_TABLES) ||
        !init_materials() || !build_scene() || !setup_mode_effects()) {
        print_setup_failure();
        goto cleanup;
    }
    init_view();
    init_rim();
    bake_volume_clouds();
    compile_headers();
    calibrate_hud_discount();
    printf("plane_clouds: VRAM free after setup %u bytes\n",
           (unsigned)pvr_mem_available());

#ifdef HACC_NETSHOT_PREFIX
    run_screenshots();
#else
    run_demo();
#endif

cleanup:
    if (!rtt_fatal) {
        sh4der_tilecut_end(&g_cut);
    }
    shut_down();
    return 0;
}
