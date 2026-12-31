/*
 * HACC: a stone corridor lit by a swinging lantern, with hard shadows from modifier volumes.
 *
 * File: examples/corridor_shadow/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * A lantern glides down a corridor in the style of an early first-person shooter. It is the
 * only light. The corridor's pillars and door frame, and the four corner posts of the
 * lantern's cage, cast shadows that move with it and swing with it. This build draws the
 * corridor, the shadows and the lamp glow; the figure that carries the lantern comes later.
 *
 * How a frame is drawn:
 *   1. Opaque list: the corridor as two-parameter polygons. Outside every shadow volume a
 *      pixel shows the bump texture lit by the lantern's light word; inside one it shows a
 *      flat ambient colour (corridor_scene.h). At stage 2 the demon's lit parts follow the
 *      corridor in the same list (demon.h).
 *   2. Opaque modifier list: one closed shadow volume for each pillar, each door-frame box and
 *      the cage. Each is built on the SH-4 from the caster's hull and the light
 *      (hybrid/shadow_volume.h), moved into view space, cut at the near plane and capped
 *      (hybrid/volume_clip_cap.h), and sent through the store queue.
 *   3. Translucent list, in the order sent: the corridor's colour texture times its tint, then
 *      at stage 2 the demon's bump send, the lamp glass and the red eye (demon.h), then the
 *      lamp glow, then the telemetry HUD.
 *
 * The program runs for 60 seconds of demo time (1,800 frames at 30 per second) or until START
 * is pressed, then gives the console back to dcload by itself. The screenshot build saves six
 * pictures through dcload on the way.
 *
 * Coordinates are model units: x across the corridor, y up, z along it. The view space the
 * chip's helpers use has the camera at the origin looking along +z, x to the right, y up.
 */

#include <kos.h>
#include <arch/timer.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_sqsend.h"
#ifdef HACC_NETSHOT_PREFIX
#include "sh4der_netload.h"
#endif
#include <sh4zam/shz_sh4zam.h>
#include "ksma_mesh.h"
#include "hacc/core/impulse.h"
#include "hacc/hybrid/shadow_volume.h"
#include "hacc/hybrid/volume_clip_cap.h"
#include "hacc/effects/volume/lamp_glow.h"
#include "hacc/ui/perf_hud.h"
#include "pbr_baked.h"
#include "corridor_textures.h"
#include "corridor_assets.h"
#include "corridor_scene.h"
#if CORRIDOR_STAGE >= 2
#include "demon.h"
#endif
/* The smoke cloud comes with the demon. CORRIDOR_SMOKE=NONE builds without it, to time it. */
#if CORRIDOR_STAGE >= 2 && defined(CORRIDOR_SMOKE_CLOUD)
#define CORRIDOR_HAS_SMOKE      1
#include "smoke_cloud.h"
#elif CORRIDOR_STAGE >= 2 && defined(CORRIDOR_SMOKE_SPRITES)
#error "The sprite smoke is not built yet: use CORRIDOR_SMOKE=CLOUD or NONE."
#endif
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/* ---- Run length and timing ---------------------------------------------------------------- */

#define DEMO_FPS                30.0f
#define DEMO_FRAMES             1800u
/* At 60 Hz, two vertical blanks make one 30 fps frame. */
#define VBLANKS_PER_FRAME       2u
/* Most vid_waitvbl calls one frame's pacing may make. */
#define PACE_WAITS_MAX          4u
#define FRAME_SECONDS           (1.0f / DEMO_FPS)
/* Frames averaged when the HUD's own GPU cost is measured, after a few to settle. */
#define CAL_FRAMES              12u
#define CAL_WARMUP_FRAMES       4u
#define CAL_TIME                6.0f
/* The measured frame rate is refreshed every 16 frames. */
#define FPS_REFRESH_MASK        15u
/* A progress line every 4 seconds, so a log that stops shows roughly where. */
#define PROGRESS_FRAMES         120u
#define US_PER_SEC_X10          10000000u
#define FPS_X10_LOCKED          300u
#define NS_PER_US               1000u
#define US_PER_MS               1000u

/* ---- Chip set-up ---------------------------------------------------------------------------- */

/*
 * The modifier list gets 32-word bins: a near pillar plus the other volumes can put many
 * volume triangles into one tile. Vertex buffer for one frame. The corridor sends at most
 * about 184 KB of two-parameter vertices and 92 KB of tinted ones; the volumes about 70 KB;
 * the glow and HUD a few KB. From stage 2 the demon's first send adds about 530 KB (8,417
 * vertices of 64 bytes, two-volume format), and its bump send about 245 KB more (the body and
 * hood, 32 bytes a vertex). That puts the busiest frame near 1.3 MB and a screenshot drawn
 * with every bump group sent near 1.6 MB. The buffer is 1792 KB. KOS keeps one vertex buffer
 * for each of its two TA buffer sets, so every KB here costs two of video memory.
 */
/* The demo stops, naming the cause, once a frame uses more than this share of the buffer. */
#define VBUF_LIMIT_PERCENT      95u
#define PERCENT_FULL            100u
#if CORRIDOR_STAGE >= 2
#define VBUF_BYTES              (1792u * 1024u)
#else
#define VBUF_BYTES              (768u * 1024u)
#endif
/* Leave out the demon's bump send on light groups that face away from the lantern. */
#define DEMON_SKIP_UNLIT_GROUPS true

/* The parts of a frame whose CPU time is measured separately, for the end-of-run report. */
enum frame_part {
    PART_PREP_CORRIDOR,
    PART_PREP_HULLS,
    PART_PREP_DEMON,
    PART_SEND_CORRIDOR_OPAQUE,
    PART_SEND_DEMON_OPAQUE,
    PART_SEND_VOLUMES,
    PART_SEND_CORRIDOR_TRANS,
    PART_SEND_DEMON_TRANS,
    PART_SEND_SMOKE,
    PART_SEND_GLOW,
    PART_COUNT
};

static const char *const FRAME_PART_NAMES[PART_COUNT] = {
    [PART_PREP_CORRIDOR] = "prepare corridor and camera",
    [PART_PREP_HULLS] = "prepare cage and body hulls",
    [PART_PREP_DEMON] = "prepare demon",
    [PART_SEND_CORRIDOR_OPAQUE] = "send corridor opaque",
    [PART_SEND_DEMON_OPAQUE] = "send demon first send",
    [PART_SEND_VOLUMES] = "send shadow volumes",
    [PART_SEND_CORRIDOR_TRANS] = "send corridor colour layer",
    [PART_SEND_DEMON_TRANS] = "send demon bump, glass and eye",
    [PART_SEND_SMOKE] = "prepare and send smoke",
    [PART_SEND_GLOW] = "send lamp glow"
};
/* From stage 2 the demon's 17,000 triangles share the opaque list's bins with the corridor,
   so the opaque list also gets 32-word bins. */
#if CORRIDOR_STAGE >= 2
#define OP_BIN_SIZE             PVR_BINSIZE_32
#else
#define OP_BIN_SIZE             PVR_BINSIZE_16
#endif
/*
 * Each overflow block is a spare set of bins for the whole screen, about 115 KB per frame
 * buffer at 640x480. The column volumes reach far past the columns, so many tiles hold more
 * volume entries than one 32-word bin. The debug build also draws every volume in the
 * translucent list, so it gets more.
 */
#ifdef CORRIDOR_DEBUG_VOLUMES
#define OPB_OVERFLOW            8
#else
#define OPB_OVERFLOW            4
#endif
#define AUTOSORT_OFF            1
/* Bits 7 to 0 of PVR_CHEAP_SHADOW hold the scale; bit 8, the enable, is kept off. */
#define SHADOW_SCALE_MASK       0xffu

/* ---- Camera and projection ---------------------------------------------------------------- */

#define SCR_W                   640.0f
#define SCR_H                   480.0f
#define VIEW_FOCAL              400.0f
#define VIEW_CX                 320.0f
#define VIEW_CY                 240.0f
#define VIEW_DEPTH_SCALE        1.0f
#define VIEW_NEAR               0.2f
#define VIEW_FAR                64.0f
#define VIEW_SLOPE_X            (VIEW_CX / VIEW_FOCAL)
#define VIEW_SLOPE_Y            (VIEW_CY / VIEW_FOCAL)
/* The slope of the band outside the screen in which the chip still clips by itself. */
#define VIEW_GUARD_SLOPE        1.5f
#define VIEW_MATRIX_SCALE       1.0f

/* ---- The lantern's path (corridor_layout.json) ------------------------------------------- */

/* The body's pivot starts here and glides along +z. */
#define BODY_START_X            0.0f
#define BODY_START_Y            1.121f
#define BODY_START_Z            2.0f
#define GLIDE_SPEED             0.4f
/* The body bobs up and down by this much, once every BOB_PERIOD seconds. */
#define BOB_HEIGHT              0.1f
#define BOB_PERIOD              3.0f
/* The hand that holds the lantern, in the body's frame. The cage hull's own origin. */
#define HAND_X                  (-0.427f)
#define HAND_Y                  1.376f
#define HAND_Z                  1.297f
/* The lantern swings about the x axis through the hand: 25 degrees each way, 1.5 s period. */
#define SWING_AMPLITUDE         0.4363323f
#define SWING_PERIOD            1.5f

/* ---- Shadow volumes ------------------------------------------------------------------------ */

/*
 * Each caster box is shrunk by this much on every side, so the box's lit faces lie just
 * behind the corridor surfaces they stand for and do not fight them for the same depth.
 */
#define CASTER_INSET            0.02f
/* A column's volume is skipped when the camera is this close to its shadow (see
   camera_in_caster_shadow). */
#define CASTER_CAMERA_MARGIN    0.3f
/* Below this movement along an axis, the lantern-to-camera segment counts as parallel to it. */
#define CASTER_PARALLEL_EPS     1e-6f
/*
 * How far the column and door volumes are pushed from the lantern. The far cap of a column
 * sits at least reach * cos(half the angle the column spans from the lantern) away. The
 * nearest column spans about 130 degrees, so 100 units keeps the cap past 40, beyond the
 * corridor's 37-unit diagonal.
 */
#define CASTER_SHADOW_REACH     100.0f

/*
 * The lantern's light leaves only through its four glass panes. Everything in the corridor is
 * in the lantern's shadow except four beams, one from the light point through each pane. Both
 * go out as one modifier volume: the corridor box, widened by WINDOW_ROOM_MARGIN, and the four
 * beams, each a pyramid from the light point out to its pane corners pushed WINDOW_BEAM_REACH
 * units. A point inside the box and inside a beam crosses the volume's faces an even number of
 * times and is lit; a point inside the box only, an odd number, and is in shadow. The columns
 * and the demon are separate volumes, so they still shadow inside the beams.
 */
#define WINDOW_PANES            4u
#define WINDOW_PANE_CORNERS     4u
#define WINDOW_BOX_TRIS         12u
/* Each beam: four side triangles from the light point and two for its far end. */
#define WINDOW_BEAM_TRIS        6u
#define WINDOW_TRIS             (WINDOW_BOX_TRIS + WINDOW_PANES * WINDOW_BEAM_TRIS)
#define WINDOW_ROOM_MARGIN      0.25f
#define WINDOW_BEAM_REACH       100.0f
#define BOX_CORNERS             8u
#define BOX_FACES               6u
#define FACE_CORNERS            4u
/*
 * A column or door box whose nearest point is further than this from the lantern is not sent.
 * Past the light's range the lit and the shadow sets are the same ambient word, so its shadow
 * cannot be seen.
 */
#define CASTER_SEND_RANGE_SQ    CORRIDOR_LIGHT_RANGE_SQ
/*
 * The largest hull sets the scratch size. It is the cage at stage 1, and the torso (214
 * triangles, 321 edges, 109 vertices) from stage 2.
 */
#if CORRIDOR_STAGE >= 2
#define HULL_TRIS_MAX           CORRIDOR_HULL_TORSO_TRIS
#define HULL_EDGES_MAX          CORRIDOR_HULL_TORSO_EDGES
#define HULL_VERTS_MAX          CORRIDOR_HULL_TORSO_VERTS
#else
#define HULL_TRIS_MAX           CORRIDOR_HULL_CAGE_TRIS
#define HULL_EDGES_MAX          CORRIDOR_HULL_CAGE_EDGES
#define HULL_VERTS_MAX          CORRIDOR_HULL_CAGE_VERTS
#endif
/* Room for one volume: two triangles for each triangle and each edge of the largest hull. */
#define VOLUME_TRIS_MAX         (2u * (HULL_TRIS_MAX + HULL_EDGES_MAX))
#define VOLUME_CLIP_TRIS_MAX    (3u * VOLUME_TRIS_MAX)
#define VOLUME_WORK_TRIS        HULL_TRIS_MAX
#define VOLUME_WORK_VERTS       HULL_VERTS_MAX
#define VEC3_FLOATS             3u
/*
 * The four glass panes' corners in the cage's frame (origin at the hand), from the lantern
 * export (glass_panes.json). The light point in that frame is the baked lantern light.
 */
static const float WINDOW_PANE[WINDOW_PANES][WINDOW_PANE_CORNERS][VEC3_FLOATS] = {
    {
        { -0.1876f, -0.62377f, 0.11922f },
        { 0.10086f, -0.62377f, 0.19651f },
        { 0.10086f, -0.32379f, 0.19651f },
        { -0.1876f, -0.32379f, 0.11922f }
    },
    {
        { -0.1128f, -0.62377f, -0.17355f },
        { -0.19009f, -0.62377f, 0.11491f },
        { -0.19009f, -0.32379f, 0.11491f },
        { -0.1128f, -0.32379f, -0.17355f }
    },
    {
        { 0.17998f, -0.62377f, -0.09875f },
        { -0.10848f, -0.62377f, -0.17605f },
        { -0.10848f, -0.32379f, -0.17605f },
        { 0.17998f, -0.32379f, -0.09875f }
    },
    {
        { 0.10518f, -0.62377f, 0.19402f },
        { 0.18247f, -0.62377f, -0.09444f },
        { 0.18247f, -0.32379f, -0.09444f },
        { 0.10518f, -0.32379f, 0.19402f }
    }
};
/* The cage's volume is logged after the 17 boxes. */
#define CAGE_VOLUME_INDEX       CORRIDOR_CASTER_COUNT
#if CORRIDOR_STAGE >= 2
/* The seven body hulls' volumes are logged after the cage. */
#define BODY_HULL_COUNT         7u
#define BODY_VOLUME_INDEX       (CAGE_VOLUME_INDEX + 1u)
#define BODY_HULL_VERTS_TOTAL   (CORRIDOR_HULL_TORSO_VERTS + CORRIDOR_HULL_HOOD_LEFT_VERTS \
                                 + CORRIDOR_HULL_HOOD_RIGHT_VERTS \
                                 + CORRIDOR_HULL_LANTERN_UPPER_ARM_VERTS \
                                 + CORRIDOR_HULL_LANTERN_FOREARM_VERTS \
                                 + CORRIDOR_HULL_OTHER_UPPER_ARM_VERTS \
                                 + CORRIDOR_HULL_OTHER_FOREARM_VERTS)
#ifdef CORRIDOR_HULL_PROXY_BODY_VERTS
/*
 * The baked model has a shadow proxy for the body: one closed hull inset inside the skin. Its
 * volume is sent without caps, from silhouettes baked at load, in place of the seven hulls.
 */
#define BODY_PROXY
/* Silhouettes are baked for this many swing angles, evenly from one end of the swing to the
   other. In the body's frame the light moves only with the swing. */
#define SILHOUETTE_ANGLES       32u
#define SILHOUETTE_LAST         (SILHOUETTE_ANGLES - 1u)
#define SILHOUETTE_PER_RADIAN   ((float)SILHOUETTE_LAST / (2.0f * SWING_AMPLITUDE))
#define SILHOUETTE_ROUND        0.5f
/*
 * The PVR counts a volume's crossings and calls odd counts shadow, one count for each volume.
 * Where the light's ray passes through one closed piece twice the count is even and the shadow
 * gets a lit hole. So each separate closed piece of the proxy (the trunk, each limb) is sent as
 * its own volume. Pieces past this many share the last volume.
 */
#define PROXY_SHELLS_MAX        16u
#define SILHOUETTE_SLOTS        (SILHOUETTE_ANGLES * PROXY_SHELLS_MAX)
/*
 * A piece's volume is skipped when the camera is in its shadow or near it: within the piece's
 * bounding sphere grown by this margin, or behind that sphere as seen from the lantern. With
 * the camera inside a volume its sides fill the screen many times over for no visible shadow.
 */
#define PROXY_CAMERA_MARGIN     0.5f
#endif
#endif
/* Volume counts are printed on frames that are a multiple of this. */
#define LOG_VOLUME_FRAMES       600u

/* ---- Screenshots -------------------------------------------------------------------------- */

#define SHOT_COUNT              6u
/* Frames drawn again at a screenshot's time, so the picture on screen is that frame. */
#define SHOT_REPEAT_FRAMES      2u

/* ---- Depths of the HUD -------------------------------------------------------------------- */

#define Z_HUD                   25.0f

/* ---- The camera path ---------------------------------------------------------------------- */

/*
 * One shot of the camera: from t0 to t1 seconds, the eye and target move in straight lines
 * from their first to their second offsets. Offsets are from the body's pivot, without its
 * bob, so a shot that follows the lantern is still a straight line in the corridor.
 */
typedef struct camera_shot {
    float t0;
    float t1;
    float eye0[3];
    float eye1[3];
    float target0[3];
    float target1[3];
} camera_shot_t;

/*
 * A screenshot set at one demo time, in frames: the same frame with the shadow volumes on
 * and with them off, so the two pictures differ only where a shadow falls; with flat
 * surfaces; and at stage 2 with the demon's bump send on every light group, to compare with
 * the default that skips the groups facing away from the lantern.
 */
typedef struct shot_point {
    const char *name_vol;
    const char *name_novol;
    const char *name_flat;
    const char *name_bump_all;
    uint32_t    frame;
} shot_point_t;

/* The lantern for one moment: where the body is, the swing angle and the light. */
typedef struct lantern_pose {
    shz_vec3_t   body;
    float        swing;
    shz_vec3_t   light;
    shz_mat4x4_t cage_to_world;
} lantern_pose_t;

/* What one frame of the clip helper did, added up over the run. */
typedef struct volume_counts {
    uint32_t front;
    uint32_t cut;
    uint32_t behind;
    uint32_t camera_inside;
    uint32_t overflow;
    uint32_t max_tris;
} volume_counts_t;

static const camera_shot_t CAMERA_SHOTS[] = {
    { 0.0f, 15.0f, { -0.43f, 1.2f, 5.5f }, { -0.43f, 1.1f, 3.8f },
      { -0.25f, 1.0f, 1.0f }, { -0.25f, 1.0f, 1.0f } },
    { 15.0f, 25.0f, { -1.25f, 1.2f, -1.8f }, { -1.25f, 1.2f, -1.8f },
      { 0.6f, 0.6f, 0.9f }, { 0.6f, 0.6f, 0.9f } },
    { 25.0f, 35.0f, { -1.4f, 2.0f, -3.0f }, { -1.4f, 2.0f, -3.0f },
      { 0.3f, 0.2f, 7.0f }, { 0.3f, 0.2f, 7.0f } },
    { 35.0f, 45.0f, { -0.95f, 1.6f, 2.8f }, { -0.87f, 1.5f, 2.6f },
      { -0.25f, 0.55f, 0.9f }, { -0.25f, 0.55f, 0.9f } },
    { 45.0f, 60.0f, { -0.87f, 1.5f, 2.6f }, { 0.6f, 3.18f, 8.0f },
      { -0.25f, 0.55f, 0.9f }, { 0.0f, 0.8f, 0.0f } }
};
#define CAMERA_SHOT_COUNT (sizeof(CAMERA_SHOTS) / sizeof(CAMERA_SHOTS[0]))

#ifdef HACC_NETSHOT_PREFIX
static const shot_point_t SHOT_POINTS[SHOT_COUNT] = {
    { "front-vol", "front-novol", "front-flat", "front-bumpall", 180u },
    { "cage-bars-vol", "cage-bars-novol", "cage-bars-flat", "cage-bars-bumpall", 360u },
    { "pillar-vol", "pillar-novol", "pillar-flat", "pillar-bumpall", 660u },
    { "behind-vol", "behind-novol", "behind-flat", "behind-bumpall", 900u },
    { "smoke-vol", "smoke-novol", "smoke-flat", "smoke-bumpall", 1200u },
    { "pullback-vol", "pullback-novol", "pullback-flat", "pullback-bumpall", 1740u }
};
#endif

static corridor_scene_t     scene;
static hacc_fx_lamp_glow_t  glow;
static hacc_hud_t           perf_hud;
static ksma_mesh_view_t     view;
static shz_mat4x4_t         world_to_view;
static pvr_mod_hdr_t        mod_hdr_other;
static pvr_mod_hdr_t        mod_hdr_last;

/* Caster hulls: 17 boxes built at load, and the cage moved into the corridor each frame. */
static hacc_hull_t           caster_hulls[CORRIDOR_CASTER_COUNT];
static hacc_hull_box_store_t caster_store[CORRIDOR_CASTER_COUNT];
/* The lantern's light windows as one volume: the corridor box, then the four pane beams. */
static float                 window_tris[WINDOW_TRIS * HACC_SHADOW_TRI_FLOATS];
static hacc_shadow_rule_t    shadow_rule;
static hacc_shadow_rule_t    caster_rule;
#ifdef BODY_PROXY
/*
 * The body's shadow proxy: its baked source, its positions in the corridor this frame, the
 * closed piece each vertex belongs to, and its silhouettes. The silhouette of piece p at angle
 * k is pairs silhouette_first[slot] .. silhouette_first[slot + 1], slot k * PROXY_SHELLS_MAX + p.
 */
static corridor_hull_t       proxy_source;
static float                 proxy_world[CORRIDOR_HULL_PROXY_BODY_VERTS * VEC3_FLOATS];
static hacc_hull_t           proxy_hull;
static hacc_shadow_rule_t    proxy_rule;
static uint8_t               proxy_lit[CORRIDOR_HULL_PROXY_BODY_TRIS];
static uint16_t             *silhouette_pairs;
static uint8_t               proxy_shell[CORRIDOR_HULL_PROXY_BODY_VERTS];
static uint32_t              proxy_shell_count;
static uint32_t              silhouette_first[SILHOUETTE_SLOTS + 1u];
static float                 proxy_swing;
static shz_vec3_t            proxy_camera;
static shz_vec3_t            proxy_body;
/* Each piece's bounding sphere in the body's frame: centre and radius. */
static shz_vec3_t            piece_centre[PROXY_SHELLS_MAX];
static float                 piece_radius[PROXY_SHELLS_MAX];
#elif CORRIDOR_STAGE >= 2
/* The seven body hulls: their baked source, and their positions in the corridor this frame. */
static corridor_hull_t       body_source[BODY_HULL_COUNT];
static float                 body_hull_world[BODY_HULL_VERTS_TOTAL * VEC3_FLOATS];
static hacc_hull_t           body_hulls[BODY_HULL_COUNT];
#endif
#if CORRIDOR_STAGE >= 2
/* The demon: its vertex streams, headers and textures. */
static demon_t               demon;
#endif
#ifdef CORRIDOR_HAS_SMOKE
static smoke_cloud_t         smoke;
static smoke_frame_t         smoke_frame;
#endif

/* Scratch for one volume at a time: built, moved into view space, then clipped and sent. */
static uint8_t  volume_lit[VOLUME_WORK_TRIS];
static float    volume_far[VOLUME_WORK_VERTS * VEC3_FLOATS];
static float    volume_tris[VOLUME_TRIS_MAX * HACC_SHADOW_TRI_FLOATS];
static float    volume_clip[VOLUME_CLIP_TRIS_MAX * HACC_SHADOW_TRI_FLOATS];
static volume_counts_t volume_stats;

/* The glow texture is filled here at load, then uploaded. */
static uint16_t glow_scratch[HACC_LAMP_GLOW_TEXELS] __attribute__((aligned(32)));

/* Set for one frame to print each volume's triangle counts. */
static bool log_volumes;

/* What prepare_frame works out for submit_frame: the frame's time, light and lamp. */
typedef struct prepared_frame {
    float      time;
    shz_vec3_t light;
    float      lamp_view[VEC3_FLOATS];
} prepared_frame_t;

static prepared_frame_t prepared;

/* Cleared only for the second picture of a screenshot set: the frame without shadows. */
static bool volumes_on = true;

/* Set only for the third picture of a screenshot set: white in place of the bump textures. */
static bool flat_surfaces;

#ifdef CORRIDOR_DEBUG_VOLUMES
/* The debug build draws each volume as see-through colour: green for boxes, blue for cage. */
#define DEBUG_CASTER_ARGB       0x4000ff40u
#define DEBUG_CAGE_ARGB         0x400080ffu
static pvr_poly_hdr_t debug_volume_hdr;
#endif

/* Set when the chip did not finish a frame. Nothing more is rendered after that. */
static bool chip_fatal;

/* ---- Small helpers ------------------------------------------------------------------------- */

static shz_vec3_t vec3_from(const float v[3]) {
    return shz_vec3_init(v[0], v[1], v[2]);
}

static shz_vec3_t vec3_lerp(const float a[3], const float b[3], float k) {
    return shz_vec3_lerp(vec3_from(a), vec3_from(b), k);
}

/* ---- Load time ----------------------------------------------------------------------------- */

/* The corridor's textures, from the PBR bake (stone, wood) and the corridor bake (metal). */
static void fill_corridor_assets(corridor_assets_t *a) {
    a->stone_bump.data = pbr_stone_128_bump;
    a->stone_bump.bytes = PBR_STONE_128_BUMP_BYTES;
    a->stone_bump.fmt = PBR_STONE_128_BUMP_FMT;
    a->stone_bump.w = PBR_STONE_128_BUMP_W;
    a->stone_bump.h = PBR_STONE_128_BUMP_H;
    a->stone_bump.mipmap = PBR_STONE_128_BUMP_MIPS != 0;
    a->stone_albedo.data = pbr_stone_128_albedo;
    a->stone_albedo.bytes = PBR_STONE_128_ALBEDO_BYTES;
    a->stone_albedo.fmt = PBR_STONE_128_ALBEDO_FMT;
    a->stone_albedo.w = PBR_STONE_128_ALBEDO_W;
    a->stone_albedo.h = PBR_STONE_128_ALBEDO_H;
    a->stone_albedo.mipmap = PBR_STONE_128_ALBEDO_MIPS != 0;
    a->wood_bump.data = pbr_wood_128_bump;
    a->wood_bump.bytes = PBR_WOOD_128_BUMP_BYTES;
    a->wood_bump.fmt = PBR_WOOD_128_BUMP_FMT;
    a->wood_bump.w = PBR_WOOD_128_BUMP_W;
    a->wood_bump.h = PBR_WOOD_128_BUMP_H;
    a->wood_bump.mipmap = PBR_WOOD_128_BUMP_MIPS != 0;
    a->wood_albedo.data = pbr_wood_128_albedo;
    a->wood_albedo.bytes = PBR_WOOD_128_ALBEDO_BYTES;
    a->wood_albedo.fmt = PBR_WOOD_128_ALBEDO_FMT;
    a->wood_albedo.w = PBR_WOOD_128_ALBEDO_W;
    a->wood_albedo.h = PBR_WOOD_128_ALBEDO_H;
    a->wood_albedo.mipmap = PBR_WOOD_128_ALBEDO_MIPS != 0;
    a->metal_bump.data = corridor_metal_bump;
    a->metal_bump.bytes = CORRIDOR_METAL_BUMP_BYTES;
    a->metal_bump.fmt = CORRIDOR_METAL_BUMP_FMT;
    a->metal_bump.w = CORRIDOR_METAL_BUMP_W;
    a->metal_bump.h = CORRIDOR_METAL_BUMP_H;
    a->metal_bump.mipmap = false;
    a->white.data = corridor_white;
    a->white.bytes = CORRIDOR_WHITE_BYTES;
    a->white.fmt = CORRIDOR_WHITE_FMT;
    a->white.w = CORRIDOR_WHITE_W;
    a->white.h = CORRIDOR_WHITE_H;
    a->white.mipmap = false;
}

/* Build one hull for each pillar and door-frame box, shrunk by CASTER_INSET. */
static void build_caster_hulls(void) {
    uint32_t i;
    uint32_t k;

    for (i = 0u; i < CORRIDOR_CASTER_COUNT; i++) {
        float lo[VEC3_FLOATS];
        float hi[VEC3_FLOATS];

        for (k = 0u; k < VEC3_FLOATS; k++) {
            lo[k] = CORRIDOR_CASTERS[i].lo[k] + CASTER_INSET;
            hi[k] = CORRIDOR_CASTERS[i].hi[k] - CASTER_INSET;
        }
        hacc_hull_box_build(&caster_hulls[i], &caster_store[i], lo, hi);
    }
}

/* Write one triangle's three corners into dst. */
static void put_tri(float *dst, shz_vec3_t a, shz_vec3_t b, shz_vec3_t c) {
    const shz_vec3_t corner[HACC_SHADOW_TRI_CORNERS] = { a, b, c };
    uint32_t i;

    for (i = 0u; i < HACC_SHADOW_TRI_CORNERS; i++) {
        dst[i * VEC3_FLOATS] = corner[i].x;
        dst[i * VEC3_FLOATS + 1u] = corner[i].y;
        dst[i * VEC3_FLOATS + 2u] = corner[i].z;
    }
}

/* One coordinate of a corner of the widened corridor box: bit set picks the high side. */
static float window_box_coord(uint32_t corner, uint32_t bit, uint32_t axis) {
    if ((corner & bit) != 0u) {
        return CORRIDOR_INNER_BOX.hi[axis] + WINDOW_ROOM_MARGIN;
    }
    return CORRIDOR_INNER_BOX.lo[axis] - WINDOW_ROOM_MARGIN;
}

/*
 * The light windows' first twelve triangles: the corridor box, widened by WINDOW_ROOM_MARGIN,
 * two triangles a face. It never moves, so it is written once at load time.
 */
static void build_window_box(void) {
    static const uint8_t face[BOX_FACES][FACE_CORNERS] = {
        { 0u, 1u, 3u, 2u },
        { 4u, 5u, 7u, 6u },
        { 0u, 1u, 5u, 4u },
        { 2u, 3u, 7u, 6u },
        { 0u, 2u, 6u, 4u },
        { 1u, 3u, 7u, 5u }
    };
    shz_vec3_t corner[BOX_CORNERS];
    uint32_t i;

    for (i = 0u; i < BOX_CORNERS; i++) {
        corner[i] = shz_vec3_init(window_box_coord(i, 1u, 0u), window_box_coord(i, 2u, 1u),
                                  window_box_coord(i, 4u, 2u));
    }
    for (i = 0u; i < BOX_FACES; i++) {
        float *dst = &window_tris[2u * i * HACC_SHADOW_TRI_FLOATS];

        put_tri(dst, corner[face[i][0]], corner[face[i][1]], corner[face[i][2]]);
        put_tri(dst + HACC_SHADOW_TRI_FLOATS, corner[face[i][0]], corner[face[i][2]],
                corner[face[i][3]]);
    }
}

#if CORRIDOR_STAGE >= 2 && !defined(BODY_PROXY)
/* Point each body hull at its baked triangles and edges, and at its share of body_hull_world. */
static void build_body_hulls(void) {
    uint32_t i;
    uint32_t first = 0u;

    body_source[0] = corridor_hull_torso();
    body_source[1] = corridor_hull_hood_left();
    body_source[2] = corridor_hull_hood_right();
    body_source[3] = corridor_hull_lantern_upper_arm();
    body_source[4] = corridor_hull_lantern_forearm();
    body_source[5] = corridor_hull_other_upper_arm();
    body_source[6] = corridor_hull_other_forearm();
    for (i = 0u; i < BODY_HULL_COUNT; i++) {
        const corridor_hull_t *src = &body_source[i];

        body_hulls[i].pos = &body_hull_world[first * VEC3_FLOATS];
        body_hulls[i].vert_count = src->vertex_count;
        body_hulls[i].tri = src->triangles;
        body_hulls[i].tri_count = src->tri_count;
        body_hulls[i].edge = src->edges;
        body_hulls[i].edge_count = src->edge_count;
        first += src->vertex_count;
    }
}
#endif

/*
 * Two extrusion rules.
 * The demon and the cage use the corridor box: each vertex is pushed until its ray leaves the
 * corridor's inside, widened by the helper's margin.
 * The columns and the door frame use a long fixed push. They reach from floor to ceiling, so
 * the rays through their corners leave the box at once through the floor or the ceiling, and
 * a far cap joining those exit points would close the volume right beside the column: the
 * shadow would never reach the wall. Pushed CASTER_SHADOW_REACH units, the far cap lies
 * outside the corridor for every lantern position, as an extrusion to infinity would.
 */
static void build_shadow_rule(void) {
    uint32_t k;

    shadow_rule.mode = HACC_SHADOW_TO_BOX;
    shadow_rule.length = 0.0f;
    for (k = 0u; k < VEC3_FLOATS; k++) {
        shadow_rule.box_lo[k] = CORRIDOR_INNER_BOX.lo[k] - HACC_SHADOW_BOX_MARGIN;
        shadow_rule.box_hi[k] = CORRIDOR_INNER_BOX.hi[k] + HACC_SHADOW_BOX_MARGIN;
    }
    caster_rule = shadow_rule;
    caster_rule.mode = HACC_SHADOW_FIXED_LENGTH;
    caster_rule.length = CASTER_SHADOW_REACH;
#ifdef BODY_PROXY
    /* The proxy lies inside the skin and the far cap outside the room: the sides are enough. */
    proxy_rule = shadow_rule;
    proxy_rule.sides_only = true;
#endif
}

/* The camera's projection: a 640 x 480 screen. */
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

/* The two headers every modifier volume is sent with: one for its body, one for its end. */
static void compile_volume_headers(void) {
    pvr_mod_compile(&mod_hdr_other, PVR_LIST_OP_MOD, PVR_MODIFIER_OTHER_POLY, PVR_CULLING_NONE);
    pvr_mod_compile(&mod_hdr_last, PVR_LIST_OP_MOD, PVR_MODIFIER_INCLUDE_LAST_POLY,
                    PVR_CULLING_NONE);
}

#ifdef CORRIDOR_DEBUG_VOLUMES
/* The debug header: flat see-through colour, tested against depth but not writing it. */
static void compile_debug_header(void) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.depth.comparison = PVR_DEPTHCMP_GEQUAL;
    pvr_poly_compile(&debug_volume_hdr, &cxt);
}
#endif

/* ---- The lantern and the camera ------------------------------------------------------------ */

/* Where the body's pivot is at time t, with or without its bob. */
static shz_vec3_t body_position(float t, bool with_bob) {
    float y = BODY_START_Y;

    if (with_bob) {
        y += BOB_HEIGHT * shz_sinf(SHZ_F_TAU * t * shz_invf(BOB_PERIOD));
    }
    return shz_vec3_init(BODY_START_X, y, BODY_START_Z + GLIDE_SPEED * t);
}

/*
 * The lantern at time t. The cage's own space has its origin at the hand; the cage turns
 * about the x axis through the hand by the swing angle. The light hangs below the hand and
 * swings with it.
 */
static lantern_pose_t lantern_at(float t) {
    const corridor_light_t light = corridor_lantern_light();
    const float swing = SWING_AMPLITUDE * shz_sinf(SHZ_F_TAU * t * shz_invf(SWING_PERIOD));
    const shz_vec3_t hand = shz_vec3_init(HAND_X, HAND_Y, HAND_Z);
    const shz_vec3_t light_in_cage = shz_vec3_sub(vec3_from(light.position), hand);
    lantern_pose_t pose;
    shz_vec3_t grip;

    pose.body = body_position(t, true);
    pose.swing = swing;
    grip = shz_vec3_add(pose.body, hand);
    shz_mat4x4_init_rotation_x(&pose.cage_to_world, swing);
    shz_mat4x4_add_translation(&pose.cage_to_world, grip.x, grip.y, grip.z);
    pose.light = shz_mat4x4_transform_point3(&pose.cage_to_world, light_in_cage);
    return pose;
}

/* The shot that holds time t; the last shot holds every time after it. */
static const camera_shot_t *shot_at(float t) {
    uint32_t i;

    for (i = 0u; i + 1u < CAMERA_SHOT_COUNT; i++) {
        if (t < CAMERA_SHOTS[i].t1) {
            return &CAMERA_SHOTS[i];
        }
    }
    return &CAMERA_SHOTS[CAMERA_SHOT_COUNT - 1u];
}

/*
 * Build the world-to-view matrix for an eye looking at a target, with y up: view x is to the
 * right, y up and z forward, as the chip helpers expect. SH4ZAM's look-at looks along -z, so
 * the matrix is built here from the camera's three axes.
 */
static void build_world_to_view(shz_mat4x4_t *m, shz_vec3_t eye, shz_vec3_t target) {
    const shz_vec3_t world_up = shz_vec3_init(0.0f, 1.0f, 0.0f);
    const shz_vec3_t forward = shz_vec3_normalize_safe(shz_vec3_sub(target, eye));
    const shz_vec3_t right = shz_vec3_normalize_safe(shz_vec3_cross(forward, world_up));
    const shz_vec3_t up = shz_vec3_cross(right, forward);

    m->col[0] = shz_vec4_init(right.x, up.x, forward.x, 0.0f);
    m->col[1] = shz_vec4_init(right.y, up.y, forward.y, 0.0f);
    m->col[2] = shz_vec4_init(right.z, up.z, forward.z, 0.0f);
    m->col[3] = shz_vec4_init(-shz_vec3_dot(right, eye), -shz_vec3_dot(up, eye),
                              -shz_vec3_dot(forward, eye), 1.0f);
}

/* Set world_to_view and return the eye for time t. */
static shz_vec3_t place_camera(float t) {
    const camera_shot_t *shot = shot_at(t);
    const float span = shot->t1 - shot->t0;
    const float k = shz_clampf((t - shot->t0) * shz_invf(span), 0.0f, 1.0f);
    const shz_vec3_t base = body_position(t, false);
    const shz_vec3_t eye = shz_vec3_add(base, vec3_lerp(shot->eye0, shot->eye1, k));
    const shz_vec3_t target = shz_vec3_add(base, vec3_lerp(shot->target0, shot->target1, k));

    build_world_to_view(&world_to_view, eye, target);
    return eye;
}

/*
 * Write the four pane beams for this frame's pose after the box's triangles. Each pane
 * corner is moved into the corridor with the cage's matrix, then pushed from the light point
 * along its direction to WINDOW_BEAM_REACH units away.
 */
static void place_window_beams(const lantern_pose_t *pose) {
    uint32_t pane;
    uint32_t c;

    for (pane = 0u; pane < WINDOW_PANES; pane++) {
        float *dst = &window_tris[(WINDOW_BOX_TRIS + pane * WINDOW_BEAM_TRIS)
                                  * HACC_SHADOW_TRI_FLOATS];
        shz_vec3_t far[WINDOW_PANE_CORNERS];

        for (c = 0u; c < WINDOW_PANE_CORNERS; c++) {
            const shz_vec3_t w = shz_mat4x4_transform_point3(&pose->cage_to_world,
                                                             vec3_from(WINDOW_PANE[pane][c]));
            const shz_vec3_t ray = shz_vec3_sub(w, pose->light);
            const float push = WINDOW_BEAM_REACH * shz_inv_sqrtf(shz_vec3_dot(ray, ray));

            far[c] = shz_vec3_add(pose->light, shz_vec3_scale(ray, push));
        }
        for (c = 0u; c < WINDOW_PANE_CORNERS; c++) {
            put_tri(&dst[c * HACC_SHADOW_TRI_FLOATS], pose->light, far[c],
                    far[(c + 1u) % WINDOW_PANE_CORNERS]);
        }
        put_tri(&dst[WINDOW_PANE_CORNERS * HACC_SHADOW_TRI_FLOATS], far[0], far[1], far[2]);
        put_tri(&dst[(WINDOW_PANE_CORNERS + 1u) * HACC_SHADOW_TRI_FLOATS], far[0], far[2],
                far[3]);
    }
}

#ifdef BODY_PROXY
/* The swing angle that silhouette k was baked for. */
static float silhouette_swing(uint32_t k) {
    return (float)k * shz_invf(SILHOUETTE_PER_RADIAN) - SWING_AMPLITUDE;
}

/* The silhouette baked nearest to a swing angle. */
static uint32_t silhouette_index(float swing) {
    const float step = (swing + SWING_AMPLITUDE) * SILHOUETTE_PER_RADIAN;

    return (uint32_t)(shz_clampf(step, 0.0f, (float)SILHOUETTE_LAST) + SILHOUETTE_ROUND);
}

/* The lantern light in the body's frame for one swing angle, as lantern_at places it. */
static void light_in_body(float swing, float out[VEC3_FLOATS]) {
    const corridor_light_t light = corridor_lantern_light();
    const shz_vec3_t hand = shz_vec3_init(HAND_X, HAND_Y, HAND_Z);
    shz_mat4x4_t turn;
    shz_vec3_t p;

    shz_mat4x4_init_rotation_x(&turn, swing);
    p = shz_mat4x4_transform_point3(&turn, shz_vec3_sub(vec3_from(light.position), hand));
    p = shz_vec3_add(p, hand);
    out[0] = p.x;
    out[1] = p.y;
    out[2] = p.z;
}

static void bound_proxy_pieces(void);

/* The root of vertex v in the union-find forest of parent. */
static uint16_t shell_root(uint16_t *parent, uint16_t v) {
    while (parent[v] != v) {
        parent[v] = parent[parent[v]];
        v = parent[v];
    }
    return v;
}

/*
 * Label each proxy vertex with its closed piece: vertices joined by a triangle share a piece.
 * Pieces are numbered in vertex order; those past PROXY_SHELLS_MAX join the last one.
 */
static void label_proxy_shells(void) {
    static uint16_t parent[CORRIDOR_HULL_PROXY_BODY_VERTS];
    static uint8_t  label_of_root[CORRIDOR_HULL_PROXY_BODY_VERTS];
    uint32_t i;

    for (i = 0u; i < proxy_source.vertex_count; i++) {
        parent[i] = (uint16_t)i;
        label_of_root[i] = UINT8_MAX;
    }
    for (i = 0u; i < proxy_source.tri_count; i++) {
        const uint16_t *t = &proxy_source.triangles[i * HACC_SHADOW_TRI_CORNERS];

        parent[shell_root(parent, t[1])] = shell_root(parent, t[0]);
        parent[shell_root(parent, t[2])] = shell_root(parent, t[0]);
    }
    proxy_shell_count = 0u;
    for (i = 0u; i < proxy_source.vertex_count; i++) {
        const uint16_t root = shell_root(parent, (uint16_t)i);

        if (label_of_root[root] == UINT8_MAX) {
            const bool room = proxy_shell_count < PROXY_SHELLS_MAX;

            label_of_root[root] = (uint8_t)(room ? proxy_shell_count : PROXY_SHELLS_MAX - 1u);
            proxy_shell_count += room ? 1u : 0u;
        }
        proxy_shell[i] = label_of_root[root];
    }
}

/*
 * Find the silhouette for swing angle k into all_pairs, then count its edges piece by piece
 * into counts, and with fill_pairs set also copy them into the table at their slots.
 */
static void bake_silhouette(const hacc_hull_t *source, uint32_t k, uint16_t *all_pairs,
                            uint16_t *fill_pairs, uint32_t counts[PROXY_SHELLS_MAX]) {
    float light[VEC3_FLOATS];
    uint32_t found;
    uint32_t e;
    uint32_t p;

    light_in_body(silhouette_swing(k), light);
    found = hacc_shadow_silhouette_find(source, light, proxy_lit, all_pairs,
                                        source->edge_count);
    for (p = 0u; p < PROXY_SHELLS_MAX; p++) {
        counts[p] = 0u;
    }
    for (e = 0u; e < found; e++) {
        const uint32_t piece = proxy_shell[all_pairs[2u * e]];

        if (fill_pairs != NULL) {
            const uint32_t at = silhouette_first[k * PROXY_SHELLS_MAX + piece] + counts[piece];

            fill_pairs[2u * at] = all_pairs[2u * e];
            fill_pairs[2u * at + 1u] = all_pairs[2u * e + 1u];
        }
        counts[piece]++;
    }
}

/*
 * Point the proxy hull at its baked triangles and at proxy_world, find its closed pieces, then
 * bake one silhouette for each swing angle and piece. Returns false when a table cannot be
 * allocated, or when one piece's sides would not fit the volume scratch.
 */
static bool build_body_proxy(void) {
    uint32_t counts[PROXY_SHELLS_MAX];
    hacc_hull_t source;
    uint16_t *all_pairs;
    uint32_t total = 0u;
    uint32_t most = 0u;
    uint32_t k;
    uint32_t p;

    proxy_source = corridor_hull_proxy_body();
    proxy_hull.pos = proxy_world;
    proxy_hull.vert_count = proxy_source.vertex_count;
    proxy_hull.tri = proxy_source.triangles;
    proxy_hull.tri_count = proxy_source.tri_count;
    proxy_hull.edge = proxy_source.edges;
    proxy_hull.edge_count = proxy_source.edge_count;
    source = proxy_hull;
    source.pos = proxy_source.positions;
    label_proxy_shells();
    bound_proxy_pieces();
    all_pairs = malloc(proxy_source.edge_count * 2u * sizeof(uint16_t));
    if (all_pairs == NULL) {
        printf("corridor_shadow: body proxy scratch allocation FAILED\n");
        return false;
    }
    for (k = 0u; k < SILHOUETTE_ANGLES; k++) {
        bake_silhouette(&source, k, all_pairs, NULL, counts);
        for (p = 0u; p < PROXY_SHELLS_MAX; p++) {
            silhouette_first[k * PROXY_SHELLS_MAX + p] = total;
            total += counts[p];
            most = (counts[p] > most) ? counts[p] : most;
        }
    }
    silhouette_first[SILHOUETTE_SLOTS] = total;
    printf("corridor_shadow: body proxy tris=%lu pieces=%lu silhouette edges=%lu most=%lu\n",
           (unsigned long)proxy_source.tri_count, (unsigned long)proxy_shell_count,
           (unsigned long)total, (unsigned long)most);
    silhouette_pairs = malloc(total * 2u * sizeof(uint16_t));
    if (2u * most > VOLUME_TRIS_MAX || silhouette_pairs == NULL) {
        printf("corridor_shadow: body proxy silhouette table FAILED\n");
        free(all_pairs);
        return false;
    }
    for (k = 0u; k < SILHOUETTE_ANGLES; k++) {
        bake_silhouette(&source, k, all_pairs, silhouette_pairs, counts);
    }
    free(all_pairs);
    return true;
}

/* The bounding sphere of each piece: the middle of its box, and its farthest vertex. */
static void bound_proxy_pieces(void) {
    float lo[PROXY_SHELLS_MAX][VEC3_FLOATS];
    float hi[PROXY_SHELLS_MAX][VEC3_FLOATS];
    uint32_t p;
    uint32_t v;
    uint32_t k;

    for (p = 0u; p < PROXY_SHELLS_MAX; p++) {
        for (k = 0u; k < VEC3_FLOATS; k++) {
            lo[p][k] = HACC_SHADOW_NO_EXIT;
            hi[p][k] = -HACC_SHADOW_NO_EXIT;
        }
        piece_radius[p] = 0.0f;
    }
    for (v = 0u; v < proxy_source.vertex_count; v++) {
        const float *q = &proxy_source.positions[v * VEC3_FLOATS];

        p = proxy_shell[v];
        for (k = 0u; k < VEC3_FLOATS; k++) {
            lo[p][k] = shz_fminf(lo[p][k], q[k]);
            hi[p][k] = shz_fmaxf(hi[p][k], q[k]);
        }
    }
    for (p = 0u; p < proxy_shell_count; p++) {
        piece_centre[p] = shz_vec3_scale(shz_vec3_add(vec3_from(lo[p]), vec3_from(hi[p])),
                                         0.5f);
    }
    for (v = 0u; v < proxy_source.vertex_count; v++) {
        const shz_vec3_t d = shz_vec3_sub(vec3_from(&proxy_source.positions[v * VEC3_FLOATS]),
                                          piece_centre[proxy_shell[v]]);

        p = proxy_shell[v];
        piece_radius[p] = shz_fmaxf(piece_radius[p], shz_vec3_magnitude(d));
    }
}

/*
 * Whether the camera is in piece p's shadow or near it: within the grown sphere, or on the
 * far side of it from the light with the light-to-camera ray passing through it.
 */
static bool camera_in_piece_shadow(uint32_t p, shz_vec3_t light, shz_vec3_t body) {
    const float reach = piece_radius[p] + PROXY_CAMERA_MARGIN;
    const shz_vec3_t centre = shz_vec3_add(piece_centre[p], body);
    const shz_vec3_t to_camera = shz_vec3_sub(proxy_camera, light);
    const shz_vec3_t to_centre = shz_vec3_sub(centre, light);
    const float along = shz_vec3_dot(to_centre, to_camera);
    const float camera_sqr = shz_vec3_dot(to_camera, to_camera);
    shz_vec3_t nearest;

    if (shz_vec3_distance_sqr(proxy_camera, centre) < reach * reach) {
        return true;
    }
    if (along <= 0.0f || along >= camera_sqr) {
        return false;
    }
    nearest = shz_vec3_add(light, shz_vec3_scale(to_camera, along * shz_invf(camera_sqr)));
    return shz_vec3_distance_sqr(nearest, centre) < reach * reach;
}

/* Move the proxy into the corridor: the body's frame differs from the world by a move only. */
static void place_body_proxy(const lantern_pose_t *pose) {
    uint32_t j;

    for (j = 0u; j < proxy_source.vertex_count; j++) {
        const float *p = &proxy_source.positions[j * VEC3_FLOATS];
        float *dst = &proxy_world[j * VEC3_FLOATS];

        dst[0] = p[0] + pose->body.x;
        dst[1] = p[1] + pose->body.y;
        dst[2] = p[2] + pose->body.z;
    }
    proxy_swing = pose->swing;
    proxy_body = pose->body;
}
#elif CORRIDOR_STAGE >= 2
/* Move the seven body hulls into the corridor with the body's matrix for this frame. */
static void place_body_hulls(const lantern_pose_t *pose) {
    shz_mat4x4_t body_to_world;
    uint32_t first = 0u;
    uint32_t i;
    uint32_t j;

    shz_mat4x4_init_translation(&body_to_world, pose->body.x, pose->body.y, pose->body.z);
    for (i = 0u; i < BODY_HULL_COUNT; i++) {
        const corridor_hull_t *src = &body_source[i];

        for (j = 0u; j < src->vertex_count; j++) {
            const float *p = &src->positions[j * VEC3_FLOATS];
            float *dst = &body_hull_world[(first + j) * VEC3_FLOATS];
            const shz_vec3_t w = shz_mat4x4_transform_point3(&body_to_world,
                                                             shz_vec3_init(p[0], p[1], p[2]));

            dst[0] = w.x;
            dst[1] = w.y;
            dst[2] = w.z;
        }
        first += src->vertex_count;
    }
}
#endif

/* ---- Shadow volumes ----------------------------------------------------------------------- */

/* Move count triangles of world-space points into view space, in place. */
static void tris_to_view(float *tris, uint32_t count) {
    const uint32_t points = count * HACC_SHADOW_TRI_CORNERS;
    uint32_t i;

    for (i = 0u; i < points; i++) {
        float *p = &tris[i * VEC3_FLOATS];
        const shz_vec3_t v = shz_mat4x4_transform_point3(&world_to_view,
                                                         shz_vec3_init(p[0], p[1], p[2]));

        p[0] = v.x;
        p[1] = v.y;
        p[2] = v.z;
    }
}

/* Count what the clip helper did with one volume. */
static void count_volume(enum hacc_vclip_status status, uint32_t tris) {
    if (status == HACC_VCLIP_FRONT) {
        volume_stats.front++;
    } else if (status == HACC_VCLIP_CUT) {
        volume_stats.cut++;
    } else if (status == HACC_VCLIP_BEHIND) {
        volume_stats.behind++;
    } else if (status == HACC_VCLIP_CAMERA_INSIDE) {
        volume_stats.camera_inside++;
    } else {
        volume_stats.overflow++;
    }
    if (tris > volume_stats.max_tris) {
        volume_stats.max_tris = tris;
    }
}

#ifdef CORRIDOR_DEBUG_VOLUMES
/*
 * Draw count screen-space volume triangles as see-through colour, only where they are in
 * front of the corridor. Those are the faces that switch a pixel into shadow. Call inside
 * pvr_list_begin(PVR_LIST_TR_POLY).
 */
static void debug_draw_volume(const float *tris, uint32_t count, uint32_t argb) {
    uint32_t i;
    uint32_t j;

    sh4der_sqsend_bytes_run(&debug_volume_hdr, sizeof(debug_volume_hdr));
    for (i = 0u; i < count; i++) {
        pvr_vertex_t v[HACC_SHADOW_TRI_CORNERS] __attribute__((aligned(32)));

        for (j = 0u; j < HACC_SHADOW_TRI_CORNERS; j++) {
            const float *p = &tris[(i * HACC_SHADOW_TRI_CORNERS + j) * VEC3_FLOATS];

            v[j].flags = PVR_CMD_VERTEX;
            v[j].x = p[0];
            v[j].y = p[1];
            v[j].z = p[2];
            v[j].u = 0.0f;
            v[j].v = 0.0f;
            v[j].argb = argb;
            v[j].oargb = 0u;
        }
        v[HACC_SHADOW_TRI_CORNERS - 1u].flags = PVR_CMD_VERTEX_EOL;
        sh4der_sqsend_bytes_run(v, sizeof(v));
    }
}
#endif

/* Print what one volume built and sent, on the frames that log volumes. */
static void log_volume(uint32_t index, uint32_t built, uint32_t clipped,
                       enum hacc_vclip_status status) {
    if (!log_volumes) {
        return;
    }
    printf("corridor_shadow: volume %lu built=%lu sent=%lu status=%d\n",
           (unsigned long)index, (unsigned long)built, (unsigned long)clipped, (int)status);
}

static void clip_and_send(uint32_t index, uint32_t built, bool as_debug);

/*
 * Build and clip the shadow volume of one hull from a world-space light, then send it as a
 * modifier volume (inside pvr_list_begin(PVR_LIST_OP_MOD)), or, in the debug build with
 * as_debug set, draw it as colour (inside pvr_list_begin(PVR_LIST_TR_POLY)). A hull whose
 * volume does not fit the scratch is left out.
 */
static void send_volume(uint32_t index, const hacc_hull_t *hull, shz_vec3_t light,
                        bool as_debug) {
    const float light_xyz[VEC3_FLOATS] = { light.x, light.y, light.z };
    const hacc_shadow_work_t work = { volume_lit, volume_far };
    const hacc_shadow_rule_t *rule = (index < CORRIDOR_CASTER_COUNT) ? &caster_rule
                                                                     : &shadow_rule;
    uint32_t built = 0u;

    if (!hacc_shadow_build(hull, light_xyz, rule, &work, volume_tris, VOLUME_TRIS_MAX,
                           &built)) {
        volume_stats.overflow++;
        return;
    }
    clip_and_send(index, built, as_debug);
}

/*
 * Move built world-space triangles of volume_tris into view space, clip and cap them at the
 * near plane and send them (or draw them, see send_volume).
 */
static void clip_and_send(uint32_t index, uint32_t built, bool as_debug) {
    enum hacc_vclip_status status;
    uint32_t clipped = 0u;

    tris_to_view(volume_tris, built);
    status = hacc_vclip_volume(&view, volume_tris, built, volume_clip, VOLUME_CLIP_TRIS_MAX,
                               &clipped);
    if (status == HACC_VCLIP_BEHIND || status == HACC_VCLIP_OUT_FULL || clipped == 0u) {
        clipped = 0u;
    }
#ifdef CORRIDOR_DEBUG_VOLUMES
    if (as_debug) {
        const uint32_t argb = (index == CAGE_VOLUME_INDEX) ? DEBUG_CAGE_ARGB : DEBUG_CASTER_ARGB;

        debug_draw_volume(volume_clip, clipped, argb);
        return;
    }
#else
    (void)as_debug;
#endif
    count_volume(status, clipped);
    log_volume(index, built, clipped, status);
    if (clipped > 0u) {
        hacc_vclip_send(&mod_hdr_other, &mod_hdr_last, volume_clip, clipped);
    }
}

/* Whether column or door box i has a point within the light's range. */
static bool caster_in_range(uint32_t i, shz_vec3_t light) {
    const float p[VEC3_FLOATS] = { light.x, light.y, light.z };
    float d2 = 0.0f;
    uint32_t k;

    for (k = 0u; k < VEC3_FLOATS; k++) {
        const float nearest = shz_clampf(p[k], CORRIDOR_CASTERS[i].lo[k],
                                         CORRIDOR_CASTERS[i].hi[k]);
        const float d = p[k] - nearest;

        d2 += d * d;
    }
    return d2 < CASTER_SEND_RANGE_SQ;
}

/* The camera's position this frame, for the volume skip tests. */
static shz_vec3_t shadow_camera;

/*
 * Whether the camera is in column or door box i's shadow or near it: the segment from the
 * light to the camera meets the box grown by CASTER_CAMERA_MARGIN on every side (slab test).
 * That volume would then wrap the camera and fill the screen with layers, so it is skipped.
 */
static bool camera_in_caster_shadow(uint32_t i, shz_vec3_t light) {
    const float from[VEC3_FLOATS] = { light.x, light.y, light.z };
    const float to[VEC3_FLOATS] = { shadow_camera.x, shadow_camera.y, shadow_camera.z };
    float enter = 0.0f;
    float leave = 1.0f;
    uint32_t k;

    for (k = 0u; k < VEC3_FLOATS; k++) {
        const float lo = CORRIDOR_CASTERS[i].lo[k] - CASTER_CAMERA_MARGIN;
        const float hi = CORRIDOR_CASTERS[i].hi[k] + CASTER_CAMERA_MARGIN;
        const float d = to[k] - from[k];

        if (shz_fabsf(d) < CASTER_PARALLEL_EPS) {
            if (from[k] < lo || from[k] > hi) {
                return false;
            }
            continue;
        }
        {
            const float inv = shz_invf(d);
            const float t0 = (lo - from[k]) * inv;
            const float t1 = (hi - from[k]) * inv;

            enter = shz_fmaxf(enter, shz_fminf(t0, t1));
            leave = shz_fminf(leave, shz_fmaxf(t0, t1));
        }
    }
    return enter <= leave;
}

/* Send the lantern's light windows: the box and the four beams, as one volume. */
static void send_window_volume(bool as_debug) {
    shz_memcpy(volume_tris, window_tris, sizeof(window_tris));
    clip_and_send(CAGE_VOLUME_INDEX, WINDOW_TRIS, as_debug);
}

/* CPU time of the body hulls' volumes, summed over the run: part of the volume send time. */
static uint64_t body_volume_us;

#ifdef BODY_PROXY
/*
 * Send the sides of each proxy piece's volume, from the silhouettes baked nearest this frame's
 * swing. Each piece is its own volume (see PROXY_SHELLS_MAX).
 */
static void send_body_proxy(shz_vec3_t light, bool as_debug) {
    const float light_xyz[VEC3_FLOATS] = { light.x, light.y, light.z };
    const uint32_t slot0 = silhouette_index(proxy_swing) * PROXY_SHELLS_MAX;
    uint32_t p;

    for (p = 0u; p < proxy_shell_count; p++) {
        const uint32_t first = silhouette_first[slot0 + p];
        const uint32_t count = silhouette_first[slot0 + p + 1u] - first;
        uint32_t built = 0u;

        if (count == 0u || camera_in_piece_shadow(p, light, proxy_body)) {
            continue;
        }
        if (!hacc_shadow_build_sides(&proxy_hull, &silhouette_pairs[2u * first], count,
                                     light_xyz, &proxy_rule, volume_tris, VOLUME_TRIS_MAX,
                                     &built)) {
            volume_stats.overflow++;
            continue;
        }
        clip_and_send(BODY_VOLUME_INDEX + p, built, as_debug);
    }
}
#endif

/*
 * Send the shadow volumes of every caster: pillars, door frame, then the cage, then at stage 2
 * the seven body hulls of the demon.
 */
static void send_all_volumes(shz_vec3_t light, bool as_debug) {
    uint32_t i;

    for (i = 0u; i < CORRIDOR_CASTER_COUNT; i++) {
        if (caster_in_range(i, light) && !camera_in_caster_shadow(i, light)) {
            send_volume(i, &caster_hulls[i], light, as_debug);
        }
    }
    send_window_volume(as_debug);
#if CORRIDOR_STAGE >= 2
    {
        const uint64_t t0 = timer_us_gettime64();

#ifdef BODY_PROXY
        send_body_proxy(light, as_debug);
#else
        for (i = 0u; i < BODY_HULL_COUNT; i++) {
            send_volume(BODY_VOLUME_INDEX + i, &body_hulls[i], light, as_debug);
        }
#endif
        if (!as_debug) {
            body_volume_us += timer_us_gettime64() - t0;
        }
    }
#endif
}

/* ---- One frame ---------------------------------------------------------------------------- */

/* CPU time of each frame part, summed over the run, and how many frames were timed. */
static uint64_t part_us[PART_COUNT];
static uint32_t prepare_count;
static uint32_t submit_count;

/* Add the time since `since` to part, and return the time now as the next part's start. */
static uint64_t part_mark(enum frame_part part, uint64_t since) {
    const uint64_t now = timer_us_gettime64();

    part_us[part] += now - since;
    return now;
}

/* The chip's render time of the last finished render, in microseconds; 0 if unknown. */
static uint32_t last_render_us(void) {
    pvr_stats_t st;

    if (pvr_get_stats(&st) != 0) {
        return 0u;
    }
    return (uint32_t)(st.rnd_last_time / NS_PER_US);
}

#if CORRIDOR_STAGE >= 2
/* Give the demon this frame's body, hand, lantern and camera. CPU only. */
static void prepare_demon(const lantern_pose_t *pose, float flicker) {
    demon_frame_t frame;

    frame.body = pose->body;
    frame.hand = shz_vec3_init(HAND_X, HAND_Y, HAND_Z);
    frame.lamp_to_world = &pose->cage_to_world;
    frame.world_to_view = &world_to_view;
    frame.view = &view;
    frame.light = pose->light;
    frame.flicker = flicker;
    demon_prepare(&demon, &frame);
}
#endif

/*
 * The CPU half of a frame at demo time t: the lantern, the camera, the corridor's view-space
 * vertices and light words, the cage and the body hulls in the corridor, and the demon's
 * matrices and lights. It touches no chip state, so it runs while the chip renders the frame
 * before. Returns its CPU time in microseconds.
 */
static uint32_t prepare_frame(float t) {
    const uint64_t t0 = timer_us_gettime64();
    const lantern_pose_t pose = lantern_at(t);
    const shz_vec3_t eye = place_camera(t);
    const shz_vec3_t lamp_view = shz_mat4x4_transform_point3(&world_to_view, pose.light);
    corridor_frame_t frame;
    uint64_t mark;

    frame.world_to_view = &world_to_view;
    frame.view = &view;
    frame.camera = eye;
    frame.lantern = pose.light;
    frame.flicker = hacc_fx_lamp_flicker(t);
    corridor_scene_update(&scene, &frame);
    mark = part_mark(PART_PREP_CORRIDOR, t0);
    place_window_beams(&pose);
    shadow_camera = eye;
#ifdef BODY_PROXY
    place_body_proxy(&pose);
    proxy_camera = eye;
#elif CORRIDOR_STAGE >= 2
    place_body_hulls(&pose);
#endif
#if CORRIDOR_STAGE >= 2
    mark = part_mark(PART_PREP_HULLS, mark);
    prepare_demon(&pose, frame.flicker);
    part_mark(PART_PREP_DEMON, mark);
#else
    part_mark(PART_PREP_HULLS, mark);
#endif
#ifdef CORRIDOR_HAS_SMOKE
    smoke_frame.body = pose.body;
    smoke_frame.camera = eye;
    smoke_frame.world_to_view = &world_to_view;
    smoke_frame.view = &view;
    smoke_frame.time = t;
    smoke_frame.flicker = frame.flicker;
#endif
    prepare_count++;
    prepared.time = t;
    prepared.light = pose.light;
    prepared.lamp_view[0] = lamp_view.x;
    prepared.lamp_view[1] = lamp_view.y;
    prepared.lamp_view[2] = lamp_view.z;
    return (uint32_t)(timer_us_gettime64() - t0);
}

/*
 * The chip half of the prepared frame. It first waits until the chip has taken the last
 * frame's lists (that frame may still be rendering: KallistiOS keeps two vertex buffers),
 * then sends the three lists and finishes the scene without waiting for its render. The shadow
 * volumes are built while the modifier list is open. Returns the CPU time spent sending,
 * without the wait and the HUD. Sets chip_fatal when the chip does not finish.
 */
static uint32_t submit_frame(bool show_hud) {
    uint64_t t0;
    uint64_t t1;
    uint64_t mark;

    if (chip_fatal) {
        return 0u;
    }
    if (sh4der_pvrx_wait_ready_poll(SH4DER_PVRX_WAIT_US) != 0) {
        printf("corridor_shadow: the chip did not take a frame, stopping\n");
        chip_fatal = true;
        return 0u;
    }
    t0 = timer_us_gettime64();
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    corridor_scene_draw_opaque(&scene, flat_surfaces);
    mark = part_mark(PART_SEND_CORRIDOR_OPAQUE, t0);
#if CORRIDOR_STAGE >= 2
    demon_draw_opaque(&demon, &view);
    mark = part_mark(PART_SEND_DEMON_OPAQUE, mark);
#endif
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_OP_MOD);
    if (volumes_on) {
        send_all_volumes(prepared.light, false);
    }
    pvr_list_finish();
    log_volumes = false;
    mark = part_mark(PART_SEND_VOLUMES, mark);

    pvr_list_begin(PVR_LIST_TR_POLY);
    corridor_scene_draw_translucent(&scene);
    mark = part_mark(PART_SEND_CORRIDOR_TRANS, mark);
#if CORRIDOR_STAGE >= 2
    demon_draw_translucent(&demon, &view);
    mark = part_mark(PART_SEND_DEMON_TRANS, mark);
#endif
#ifdef CORRIDOR_HAS_SMOKE
    /* After the demon's bump pass, which multiplies what is on screen over the demon. */
    smoke_cloud_prepare(&smoke, &smoke_frame);
    smoke_cloud_draw(&smoke);
    mark = part_mark(PART_SEND_SMOKE, mark);
#endif
#ifdef CORRIDOR_DEBUG_VOLUMES
    send_all_volumes(prepared.light, true);
#endif
    hacc_fx_lamp_glow_draw(&glow, &view, prepared.lamp_view, prepared.time);
    t1 = part_mark(PART_SEND_GLOW, mark);
    submit_count++;
    if (show_hud) {
        hacc_hud_draw(&perf_hud, Z_HUD);
    }
    pvr_list_finish();

    if (sh4der_pvrx_scene_finish() < 0) {
        printf("corridor_shadow: the chip refused a scene, stopping\n");
        chip_fatal = true;
    }
    return (uint32_t)(t1 - t0);
}

/*
 * Stop the demo cleanly, with a message that names the cause, once any frame has used more
 * than VBUF_LIMIT_PERCENT of the vertex buffer. A frame that overflows it loses geometry.
 */
static void stop_if_vertex_buffer_full(void) {
    pvr_stats_t st;

    if (chip_fatal || pvr_get_stats(&st) != 0) {
        return;
    }
    if ((uint64_t)st.vtx_buffer_used_max * PERCENT_FULL
        > (uint64_t)VBUF_BYTES * VBUF_LIMIT_PERCENT) {
        printf("corridor_shadow: vertex buffer over %u%% (%lu of %lu bytes), stopping\n",
               (unsigned int)VBUF_LIMIT_PERCENT, (unsigned long)st.vtx_buffer_used_max,
               (unsigned long)VBUF_BYTES);
        chip_fatal = true;
    }
}

/*
 * Render the frame at demo time t and wait for it, for calibration and screenshots. Returns
 * its render time in microseconds, or 0 when the chip failed.
 */
static uint32_t render_frame_now(float t, bool show_hud) {
    prepare_frame(t);
    submit_frame(show_hud);
    if (chip_fatal) {
        return 0u;
    }
    if (sh4der_pvrx_wait_idle() != 0) {
        printf("corridor_shadow: the chip did not finish a frame, stopping\n");
        chip_fatal = true;
        return 0u;
    }
    return last_render_us();
}

/*
 * Measure how much GPU time the HUD adds, by drawing the same frame with and without it, so
 * the HUD can leave its own cost out of the figures it shows.
 */
static void calibrate_hud(void) {
    uint32_t sum_plain = 0u;
    uint32_t sum_hud = 0u;
    uint32_t discount = 0u;
    uint32_t i;

    for (i = 0u; i < CAL_FRAMES && !chip_fatal; i++) {
        const uint32_t gpu_plain = render_frame_now(CAL_TIME, false);
        const uint32_t gpu_hud = render_frame_now(CAL_TIME, true);

        if (i >= CAL_WARMUP_FRAMES) {
            sum_plain += gpu_plain;
            sum_hud += gpu_hud;
        }
    }
    if (sum_hud > sum_plain) {
        discount = (sum_hud - sum_plain) / (CAL_FRAMES - CAL_WARMUP_FRAMES);
    }
    hacc_hud_set_gpu_discount(&perf_hud, discount);
    printf("corridor_shadow: hud_gpu_discount_us=%lu\n", (unsigned long)discount);
}

/* ---- The run ------------------------------------------------------------------------------- */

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

/* Frame rate in tenths from a frame count and the microseconds they took; 0 for no time. */
static uint32_t measured_fps_x10(uint32_t frames, uint64_t wall_us) {
    if (wall_us == 0u) {
        return 0u;
    }
    return (uint32_t)(((uint64_t)frames * US_PER_SEC_X10) / wall_us);
}

/*
 * Hold the frame to two 60 Hz refreshes: move the target vertical-blank count on by two from
 * the last target, not from when the frame began, and wait until the count reaches it. A
 * frame that ran late starts the next target from now. vid_waitvbl can return at the end of
 * a blank the count has already passed, so the loop checks the count, not the number of
 * calls, and stops after PACE_WAITS_MAX calls so it ends even if the count stalls.
 */
static void pace_frame(int *vbl_target) {
    uint32_t waits;
    int now;

    *vbl_target += (int)VBLANKS_PER_FRAME;
    for (waits = 0u; waits < PACE_WAITS_MAX; waits++) {
        if (pvr_get_vbl_count() - *vbl_target >= 0) {
            break;
        }
        vid_waitvbl();
    }
    now = pvr_get_vbl_count();
    if (now - *vbl_target > 0) {
        *vbl_target = now;
    }
}

#ifdef HACC_NETSHOT_PREFIX
/*
 * Draw the frame at time t again until it is on screen, then save it under name. Returns
 * false when the chip did not finish.
 */
static bool shoot_frame(float t, const char *name, uint32_t frame) {
    uint32_t k;

    uint32_t render_us = 0u;

    for (k = 0u; k < SHOT_REPEAT_FRAMES && !chip_fatal; k++) {
        render_us = render_frame_now(t, true);
    }
    if (chip_fatal) {
        return false;
    }
    vid_waitvbl();
    sh4der_netshot(name);
    printf("corridor_shadow: shot %s at frame %lu render_us=%lu\n", name,
           (unsigned long)frame, (unsigned long)render_us);
    return true;
}

/*
 * Save a screenshot set when frame is one of the shot points: the same frame with the
 * volumes on, then off, then off with flat surfaces, then at stage 2 with the volumes on and
 * the bump send on every light group. Every setting is restored afterwards.
 */
static void maybe_shoot(uint32_t frame, float t) {
    uint32_t i;

    for (i = 0u; i < SHOT_COUNT; i++) {
        if (SHOT_POINTS[i].frame != frame) {
            continue;
        }
        if (!shoot_frame(t, SHOT_POINTS[i].name_vol, frame)) {
            return;
        }
        volumes_on = false;
        shoot_frame(t, SHOT_POINTS[i].name_novol, frame);
        flat_surfaces = true;
        shoot_frame(t, SHOT_POINTS[i].name_flat, frame);
        flat_surfaces = false;
        volumes_on = true;
#if CORRIDOR_STAGE >= 2
        demon.skip_unlit_groups = false;
        shoot_frame(t, SHOT_POINTS[i].name_bump_all, frame);
        demon.skip_unlit_groups = DEMON_SKIP_UNLIT_GROUPS;
#endif
    }
}
#endif

/* Average microseconds a frame: total over count, or 0 when nothing was counted. */
static unsigned long average_us(uint64_t total, uint32_t count) {
    if (count == 0u) {
        return 0ul;
    }
    return (unsigned long)(total / count);
}

/*
 * The chip's render time, gathered in windows of GPU_WINDOW_FRAMES frames: the sum, the
 * largest, the frames counted and the frames over one 30 fps frame.
 */
#define GPU_WINDOW_FRAMES       150u
#define GPU_WINDOW_COUNT        ((DEMO_FRAMES + GPU_WINDOW_FRAMES - 1u) / GPU_WINDOW_FRAMES)
#define GPU_FRAME_BUDGET_US     33333u

typedef struct gpu_window {
    uint64_t sum_us;
    uint32_t max_us;
    uint32_t count;
    uint32_t over_budget;
} gpu_window_t;

static gpu_window_t gpu_windows[GPU_WINDOW_COUNT];

/* Add one frame's render time to its window. A time of 0 (unknown) is not counted. */
static void gpu_window_add(uint32_t frame, uint32_t gpu_us) {
    gpu_window_t *w = &gpu_windows[frame / GPU_WINDOW_FRAMES];

    if (gpu_us == 0u) {
        return;
    }
    w->sum_us += gpu_us;
    w->count++;
    if (gpu_us > w->max_us) {
        w->max_us = gpu_us;
    }
    if (gpu_us > GPU_FRAME_BUDGET_US) {
        w->over_budget++;
    }
}

/* Print each window's average and largest render time, and its frames over budget. */
static void print_gpu_windows(void) {
    uint32_t i;

    for (i = 0u; i < GPU_WINDOW_COUNT; i++) {
        const gpu_window_t *w = &gpu_windows[i];

        printf("corridor_shadow: gpu frames %lu-%lu avg_us=%lu max_us=%lu over_33ms=%lu\n",
               (unsigned long)(i * GPU_WINDOW_FRAMES),
               (unsigned long)((i + 1u) * GPU_WINDOW_FRAMES - 1u),
               average_us(w->sum_us, w->count), (unsigned long)w->max_us,
               (unsigned long)w->over_budget);
    }
}

/*
 * Play the 60 seconds of the demo, or until START, sampling the HUD every frame. Each frame is
 * sent, then the next one is prepared while the chip renders it. The CPU figure is the
 * prepare and send time of one frame; the GPU figure is the last finished render.
 */
static void run_demo(void) {
    const uint64_t t_start = timer_us_gettime64();
    uint32_t fps_x10 = FPS_X10_LOCKED;
    uint32_t cpu_prepare = prepare_frame(0.0f);
    const int vbl_first = pvr_get_vbl_count();
    int vbl_target = vbl_first;
    uint32_t frame;

    for (frame = 0u; frame < DEMO_FRAMES && !chip_fatal; frame++) {
        uint32_t cpu_submit;
        uint32_t cpu_next = 0u;
        uint32_t gpu_us;

        if (start_pressed()) {
            break;
        }
        if (frame % PROGRESS_FRAMES == 0u) {
            printf("corridor_shadow: frame %lu\n", (unsigned long)frame);
            fflush(stdout);
        }
        log_volumes = (frame % LOG_VOLUME_FRAMES == 0u);
        cpu_submit = submit_frame(true);
        stop_if_vertex_buffer_full();
#ifdef HACC_NETSHOT_PREFIX
        maybe_shoot(frame, (float)frame * FRAME_SECONDS);
#endif
        if (frame + 1u < DEMO_FRAMES) {
            cpu_next = prepare_frame((float)(frame + 1u) * FRAME_SECONDS);
        }
        if ((frame & FPS_REFRESH_MASK) == FPS_REFRESH_MASK) {
            fps_x10 = measured_fps_x10(frame + 1u, timer_us_gettime64() - t_start);
        }
        gpu_us = last_render_us();
        gpu_window_add(frame, gpu_us);
        hacc_hud_sample(&perf_hud, timer_us_gettime64(), cpu_prepare + cpu_submit,
                        gpu_us, fps_x10);
        cpu_prepare = cpu_next;
        pace_frame(&vbl_target);
    }
    printf("corridor_shadow: frames=%lu fps=%lu.%lu cpu_us=%lu gpu_us=%lu\n",
           (unsigned long)frame,
           (unsigned long)(fps_x10 / 10u),
           (unsigned long)(fps_x10 % 10u),
           (unsigned long)perf_hud.last_cpu_us,
           (unsigned long)perf_hud.last_gpu_us);
    printf("corridor_shadow: wall_ms=%lu vblanks=%d\n",
           (unsigned long)((timer_us_gettime64() - t_start) / US_PER_MS),
           pvr_get_vbl_count() - vbl_first);
}

/* ---- Start and end ------------------------------------------------------------------------ */


/* Print the average CPU time of each frame part, prepare parts first, then send parts. */
static void print_part_times(void) {
    uint32_t i;

    for (i = 0u; i < PART_COUNT; i++) {
        const uint32_t count = (i <= PART_PREP_DEMON) ? prepare_count : submit_count;

        printf("corridor_shadow: cpu %s avg_us=%lu\n", FRAME_PART_NAMES[i],
               average_us(part_us[i], count));
    }
#if CORRIDOR_STAGE >= 2
    printf("corridor_shadow: cpu prepare demon bump words avg_us=%lu\n",
           average_us(demon.stats.prepare_bump_us, prepare_count));
    printf("corridor_shadow: cpu send body hull volumes avg_us=%lu\n",
           average_us(body_volume_us, submit_count));
    printf("corridor_shadow: demon bump groups sent=%lu skipped=%lu\n",
           (unsigned long)demon.stats.bump_groups_sent,
           (unsigned long)demon.stats.bump_groups_skipped);
#endif
}

/* Print what the volumes did over the run, and the chip's error counts. */
static void print_end_counts(void) {
    sh4der_pvrx_ta_t ta_now;
    pvr_stats_t pvr_stats;
    uint32_t i;

    print_part_times();
    /* KOS records the largest vertex buffer use of any frame at each list-done interrupt. */
    pvr_get_stats(&pvr_stats);
    printf("corridor_shadow: vertex buffer peak=%lu of %lu bytes\n",
           (unsigned long)pvr_stats.vtx_buffer_used_max,
           (unsigned long)VBUF_BYTES);

    printf("corridor_shadow: volumes front=%lu cut=%lu behind=%lu camera_inside=%lu "
           "overflow=%lu max_tris=%lu\n",
           (unsigned long)volume_stats.front,
           (unsigned long)volume_stats.cut,
           (unsigned long)volume_stats.behind,
           (unsigned long)volume_stats.camera_inside,
           (unsigned long)volume_stats.overflow,
           (unsigned long)volume_stats.max_tris);
    printf("corridor_shadow: corridor clipped=%lu dropped=%lu vram=%lu\n",
           (unsigned long)scene.clip_count,
           (unsigned long)scene.dropped,
           (unsigned long)scene.vram_bytes);
#if CORRIDOR_STAGE >= 2
    printf("corridor_shadow: demon part-frames sent=%lu clipped=%lu culled=%lu\n",
           (unsigned long)demon.stats.sent,
           (unsigned long)demon.stats.clipped,
           (unsigned long)demon.stats.culled);
    printf("corridor_shadow: demon vram=%lu ram=%lu\n",
           (unsigned long)demon.vram_bytes,
           (unsigned long)demon.stream_bytes);
#endif
    sh4der_pvrx_ta_errors(&ta_now);
    printf("corridor_shadow: ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", sh4der_pvrx_ta_opb_switches());
}

/* Load everything. Prints which step failed and returns false if one does. */
static bool load_scene(void) {
    corridor_assets_t assets;

    if (!hacc_hud_init(&perf_hud)) {
        printf("corridor_shadow: HUD setup FAILED\n");
        return false;
    }
    fill_corridor_assets(&assets);
    if (!corridor_scene_init(&scene, &assets)) {
        printf("corridor_shadow: corridor setup FAILED\n");
        return false;
    }
    if (!hacc_fx_lamp_glow_init(&glow, glow_scratch)) {
        printf("corridor_shadow: glow setup FAILED\n");
        return false;
    }
#if CORRIDOR_STAGE >= 2
    if (!demon_init(&demon)) {
        printf("corridor_shadow: demon setup FAILED\n");
        return false;
    }
    demon.skip_unlit_groups = DEMON_SKIP_UNLIT_GROUPS;
#endif
#ifdef CORRIDOR_HAS_SMOKE
    if (!smoke_cloud_init(&smoke)) {
        printf("corridor_shadow: smoke setup FAILED\n");
        return false;
    }
    printf("corridor_shadow: smoke vram=%lu\n", (unsigned long)smoke.vram_bytes);
#endif
    build_caster_hulls();
    build_window_box();
#ifdef BODY_PROXY
    if (!build_body_proxy()) {
        return false;
    }
#elif CORRIDOR_STAGE >= 2
    build_body_hulls();
#endif
    build_shadow_rule();
    init_view();
    compile_volume_headers();
#ifdef CORRIDOR_DEBUG_VOLUMES
    compile_debug_header();
#endif
    return true;
}

int main(void) {
    pvr_init_params_t params = {
        .opb_sizes = { OP_BIN_SIZE, PVR_BINSIZE_32, PVR_BINSIZE_32, PVR_BINSIZE_0,
                       PVR_BINSIZE_0 },
        .vertex_buf_size = VBUF_BYTES,
        .autosort_disabled = AUTOSORT_OFF,
        .opb_overflow_count = OPB_OVERFLOW
    };
    uint32_t saved_shadow;

    sh4der_reset_install();
    if (pvr_init(&params) != 0) {
        printf("corridor_shadow: pvr_init FAILED\n");
        return 1;
    }
    printf("corridor_shadow: vram free after pvr_init=%lu\n",
           (unsigned long)pvr_mem_available());
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(0.0f, 0.0f, 0.0f);
    /* Two-parameter polygons need the cheap shadow mode off for the whole render. */
    saved_shadow = PVR_GET(PVR_CHEAP_SHADOW);
    PVR_SET(PVR_CHEAP_SHADOW,
            hacc_impulse_cheap_shadow_reg(false, (uint8_t)(saved_shadow & SHADOW_SCALE_MASK)));
#ifdef HACC_NETSHOT_PREFIX
    sh4der_netshot_files(HACC_NETSHOT_PREFIX);
#endif

    if (load_scene()) {
        printf("corridor_shadow: vram free after load=%lu\n",
               (unsigned long)pvr_mem_available());
        calibrate_hud();
        run_demo();
    }

    sh4der_pvrx_wait_idle();
    print_end_counts();
    print_gpu_windows();
    PVR_SET(PVR_CHEAP_SHADOW, saved_shadow);
    if (glow.tex) {
        hacc_fx_lamp_glow_shutdown(&glow);
    }
    corridor_scene_shutdown(&scene);
#if CORRIDOR_STAGE >= 2
    demon_shutdown(&demon);
#endif
#ifdef BODY_PROXY
    free(silhouette_pairs);
#endif
#ifdef CORRIDOR_HAS_SMOKE
    smoke_cloud_shutdown(&smoke);
#endif
    hacc_hud_shutdown(&perf_hud);
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    printf("corridor_shadow: clean exit\n");
    return 0;
}
