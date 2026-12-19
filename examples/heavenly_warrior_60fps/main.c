/*
 * HACC (Holly ACC2) - Heavenly Warrior demo (640x480, 60 frames a second)
 *
 * An angel flies through a sky of clouds towards a floating citadel and fights three demons.
 *
 * The clouds are a 64x64x32 block of cloud density, baked once at start-up into 32 ARGB4444
 * textures, one for each depth slice. Every frame the far clouds are drawn as 14 of those
 * slices into a small 64x48 off-screen picture, which is then stretched over the screen as
 * the backdrop. One more slice is drawn in the world with a depth test, so it passes in
 * front of and behind the scenery. The angel, the demons and the citadel are shaded in flat
 * cartoon colour bands with ink outlines. Bright spots get a glow: it is drawn and blurred
 * in two small off-screen passes and added on top of the picture once.
 *
 * Press A to switch the cloud backdrop on and off. Press START to quit.
 *
 * File: examples/heavenly_warrior_60fps/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <kos.h>
#include <dc/maple.h>
#include <dc/maple/controller.h>
#include <arch/timer.h>
#include <sh4zam/shz_sh4zam.h>
#include <ksma_project.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_tilecut.h"
#include "sh4der_sqsend.h"
#include "sh4der_dense.h"
#ifdef HACC_NETSHOT_PREFIX
#include "sh4der_netload.h"
#endif
#include "hacc/hacc.h"
#include "hacc/hybrid/cel_shade_vtx.h"
#include "hacc/hybrid/outline_extrude.h"

#define SCR_W             640.0f
#define SCR_H             480.0f
#define HALF_W            320.0f
#define HALF_H            240.0f
#define SCREEN_TW         20u
#define SCREEN_TH         15u
#define TILECUT_TRIES     6u
#define VBUF_BYTES        (1024u * 1024u)
#define OPB_OVERFLOW      3

#define VOL_W             64u
#define VOL_H             64u
#define VOL_D             32u
#define VOL_SLICE_PIX     (VOL_W * VOL_H)
#define VOL_SLICE_BYTES   (VOL_SLICE_PIX * 2u)
#define VOL_DENS_BYTES    (VOL_W * VOL_H * VOL_D)

#define RAY_TEX_W         64u
#define RAY_TEX_H         64u
#define RAY_VIEW_W        64.0f
#define RAY_VIEW_H        48.0f
#define RAY_U_MAX         (63.5f / (float)RAY_TEX_W)
#define RAY_V_MAX         (47.5f / (float)RAY_TEX_H)
#define RAY_TW            2u
#define RAY_TH            2u

#define VOL_SPAN_X        44.0f
#define VOL_SPAN_Z        44.0f
#define VOL_Y_MIN         -14.0f
#define VOL_Y_MAX         9.5f
#define VOL_INV_SPAN_X    (1.0f / VOL_SPAN_X)
#define VOL_INV_SPAN_Y    (1.0f / (VOL_Y_MAX - VOL_Y_MIN))
#define VOL_BG_STEPS      14u
#define VOL_STEP_DZ       1.80f

#define BLM_W             64u
#define BLM_H             32u
#define BLM_TW            2u
#define BLM_TH            2u

#define TOTAL_FRAMES      1200u
#define CAL_FRAMES        16u
#define CAL_WARMUP_FRAMES 4u
#define CAL_SIM_FRAME     300u
#define SHOT_LEAD_FRAMES  24u
#define DEMO_TAU          6.28318530f
#define ONE_THIRD         0.333333f
#define INV_SCR_W         (1.0f / SCR_W)
#define INV_SCR_H         (1.0f / SCR_H)
#define INV_TOTAL_FRAMES  (1.0f / (float)TOTAL_FRAMES)
/* The last part of the demo, as a share of its length: the camera pulls away. */
#define FINALE_START      0.72f
#define FINALE_INV_SPAN   (1.0f / (1.0f - FINALE_START))
/* Cloud slices to one unit of depth, and backdrop steps to one unit of depth. */
#define VOL_SLICES_PER_Z  ((float)VOL_D / VOL_SPAN_Z)
#define VOL_INV_STEP_DZ   (1.0f / VOL_STEP_DZ)

/* Seconds of demo time in one frame. */
#define FRAME_DT          (1.0f / 60.0f)
/* Distance from the eye to the screen plane, in pixels. */
#define CAM_FOCAL         420.0f
/* Points closer to the eye than this are not drawn. */
#define NEAR_CLIP_Z       0.35f
/* Smallest forward part of a view ray, so a slice plane is always hit in front of the eye. */
#define RAY_MIN_Z         0.22f
/* Ink outlines are pushed this much deeper so the shaded faces cover their inside. */
#define INK_DEPTH_SCALE   0.94f
/* Depth of the telemetry HUD: in front of everything else. */
#define HUD_Z             950.0f

/* Frame rate figures are kept in tenths of a frame a second. */
#define FPS_X10_AT_60     600u
#define FRAME_US_AT_60    16667u
#define US_PER_SEC_X10    10000000u
/* The live frame rate is worked out again every 32 frames. */
#define FPS_UPDATE_MASK   31u

/* Direction of the sun used when the cloud slices are baked. */
#define VOL_LIGHT_X       -0.55f
#define VOL_LIGHT_Y       0.62f
#define VOL_LIGHT_Z       -0.56f

/* Most strip vertices one frame can hold: opaque and translucent. */
#define MAX_OP_VERTS      1536u
#define MAX_TR_VERTS      512u
/* Most sides a ring, cone or cut-off cone can have. */
#define MAX_RING_SEGS     14u
#define BOX_CORNERS       8u
#define BOX_FACES         6u
#define MAX_BLOOM_DISCS   14u
#define MAX_RIBBON_SEG    20u
#define NUM_FEATHERS      12u
#define NUM_SPEED_LINES   14u
#define NUM_DEMONS        3u
#define WING_FEATHERS     10u
#define DISC_RIM          12u
#define RIBBON_INV_SEGS   (1.0f / (float)MAX_RIBBON_SEG)
#define WING_FEATHER_STEP (1.0f / (float)(WING_FEATHERS - 1u))
/* Speed lines: the angle between two lines, and how their start radius steps and wraps. */
#define SPEED_LINE_STEP   (DEMO_TAU / (float)NUM_SPEED_LINES)
#define SPEED_LINE_STRIDE 37u
#define SPEED_LINE_SPREAD 86u

/* Most points handed to the projector in one batch. */
#define PROJ_BATCH_MAX    48u
/* One input record: x, y, z and three carried words the demo does not use. */
#define PROJ_IN_FLOATS    6u
/* One output record of 32 bytes; the pixel position and 1/depth are its last three floats. */
#define PROJ_OUT_FLOATS   8u
#define PROJ_OUT_SX       5u
#define PROJ_OUT_SY       6u
#define PROJ_OUT_IW       7u

#define COL_BLACK         0xff000000u
#define COL_INK_ANGEL     0xff1c264cu
#define COL_INK_DEMON     0xff220c1eu
#define COL_INK_RUIN      0xff2f4270u
#define COL_SKY_TOP       0xff1034acu
#define COL_SKY_MID       0xff266ce6u
#define COL_SKY_HOR       0xff90caffu
#define COL_SEA_BOT       0xff7ca2d8u

/* One screen vertex: pixel position, 1/depth and colour. 16 bytes. */
typedef struct {
    float    x;
    float    y;
    float    iw;
    uint32_t col;
} vtx2d_t;

/*
 * Triangle strips waiting to be sent, one vertex after another. end[i] is 1 on the last
 * vertex of each strip. vtx and end point at storage for cap vertices.
 */
typedef struct {
    vtx2d_t *vtx;
    uint8_t *end;
    uint32_t count;
    uint32_t cap;
} strip_list_t;

typedef struct {
    float    x;
    float    y;
    float    r;
    uint32_t argb;
} bloom_disc_t;

typedef struct {
    shz_vec3_t pos;
    shz_vec3_t right;
    shz_vec3_t up;
    shz_vec3_t fwd;
    float      focal;
} cam_basis_t;

typedef struct {
    cam_basis_t  cam;
    float        fly_z;
    float        wind_x;
    float        sun_sx;
    float        sun_sy;
    float        rift_sx;
    float        rift_sy;
    float        lock_sx;
    float        lock_sy;
    float        lock_sz;
    bool         lock_on;
    float        sea_horiz_y;
    strip_list_t op;
    strip_list_t tr;
    uint32_t     disc_count;
    vtx2d_t      op_vtx[MAX_OP_VERTS];
    vtx2d_t      tr_vtx[MAX_TR_VERTS];
    uint8_t      op_end[MAX_OP_VERTS];
    uint8_t      tr_end[MAX_TR_VERTS];
    bloom_disc_t discs[MAX_BLOOM_DISCS];
    uint32_t     frame_idx;
} frame_buf_t;

static uint8_t          vol_dens[VOL_DENS_BYTES] __attribute__((aligned(32)));
static uint16_t         vol_slice_ram[VOL_SLICE_PIX] __attribute__((aligned(32)));
static frame_buf_t      frame_buf[2];
static hacc_hud_t       perf_hud;
static sh4der_tilecut_t g_cut;

static pvr_ptr_t        vram_vol_slices;
static hacc_vreg_t      vr_vol_ray;
static hacc_vreg_t      vr_bloom_src;
static hacc_vreg_t      vr_bloom_blur;

static hacc_sampler_t   samp_bloom_src;

static pvr_poly_hdr_t   hdr_col_op;
static pvr_poly_hdr_t   hdr_col_tr;
static pvr_poly_hdr_t   hdr_col_add;
static pvr_poly_hdr_t   hdr_vol_bg_op;
static pvr_poly_hdr_t   hdr_vol_slice_rtt[VOL_D];
static pvr_poly_hdr_t   hdr_vol_slice_fg[VOL_D];
static pvr_poly_hdr_t   hdr_bloom_comp;
static pvr_poly_hdr_t   hdr_outline_cw;
static pvr_poly_hdr_t   hdr_geom_op;
static pvr_poly_hdr_t   hdr_geom_tr;

static float            rim_cos[DISC_RIM + 1u];
static float            rim_sin[DISC_RIM + 1u];
static shz_vec3_t       ribbon_pos[MAX_RIBBON_SEG];
static shz_vec3_t       ribbon_tip[MAX_RIBBON_SEG];
static bool             ribbon_init = false;

/* Scratch for the projector: points in, records out, and which points were clipped. */
static float            proj_in[PROJ_BATCH_MAX][PROJ_IN_FLOATS] __attribute__((aligned(32)));
static float            proj_out[PROJ_BATCH_MAX][PROJ_OUT_FLOATS] __attribute__((aligned(32)));
static uint8_t          proj_code[PROJ_BATCH_MAX];
static uint32_t         proj_word[PROJ_BATCH_MAX];
static ksma_view4_t     proj_view;

_Static_assert(2u * (MAX_RING_SEGS + 1u) <= PROJ_BATCH_MAX, "a ring must fit in one batch");
_Static_assert(2u * MAX_RIBBON_SEG <= PROJ_BATCH_MAX, "the sword trail must fit in one batch");
_Static_assert(2u * BOX_CORNERS <= PROJ_BATCH_MAX, "a box and its outline must fit");
_Static_assert(NUM_FEATHERS <= PROJ_BATCH_MAX, "the loose feathers must fit in one batch");
_Static_assert((DISC_RIM & 1u) == 0u, "discs are sent two triangles to a strip");

static const hacc_cel_palette_t g_pal_robe = {
    0x008094c4u, 0x00d8e2f4u, 0x00fffbf2u, 0x00443418u, 0.08f, 0.50f, 0.30f
};
static const hacc_cel_palette_t g_pal_gold = {
    0x009a681cu, 0x00e6b034u, 0x00fff290u, 0x00584414u, 0.06f, 0.46f, 0.30f
};
static const hacc_cel_palette_t g_pal_wing = {
    0x008698c6u, 0x00d8e4f8u, 0x00fffdf8u, 0x004c4228u, 0.02f, 0.42f, 0.35f
};
static const hacc_cel_palette_t g_pal_skin = {
    0x00ba9288u, 0x00f0d6c6u, 0x00ffece0u, 0x002c2018u, 0.05f, 0.48f, 0.24f
};
static const hacc_cel_palette_t g_pal_hair = {
    0x00b0944cu, 0x00e8cc74u, 0x00fff4b0u, 0x00403212u, 0.05f, 0.48f, 0.28f
};
static const hacc_cel_palette_t g_pal_demon = {
    0x00441226u, 0x00a22236u, 0x00f04850u, 0x00481420u, 0.08f, 0.50f, 0.28f
};
static const hacc_cel_palette_t g_pal_marble = {
    0x007c92c4u, 0x00c6d4f0u, 0x00fffaf0u, 0x00222834u, 0.05f, 0.48f, 0.22f
};
static const hacc_cel_palette_t g_pal_rock = {
    0x004c5e88u, 0x007a90b8u, 0x00b0c2dcu, 0x00182032u, 0.05f, 0.52f, 0.16f
};

/* Turn v about the Y axis by ang radians. */
static inline shz_vec3_t rot_y(shz_vec3_t v, float ang) {
    const shz_sincos_t sc = shz_sincosf(ang);

    return shz_vec3_init(shz_fmaf(v.x, sc.cos, v.z * sc.sin),
                         v.y,
                         shz_fmaf(-v.x, sc.sin, v.z * sc.cos));
}

/* Turn v about the X axis by ang radians. */
static inline shz_vec3_t rot_x(shz_vec3_t v, float ang) {
    const shz_sincos_t sc = shz_sincosf(ang);

    return shz_vec3_init(v.x,
                         shz_fmaf(v.y, sc.cos, -v.z * sc.sin),
                         shz_fmaf(v.y, sc.sin, v.z * sc.cos));
}

/* Turn v about the Z axis by ang radians. */
static inline shz_vec3_t rot_z(shz_vec3_t v, float ang) {
    const shz_sincos_t sc = shz_sincosf(ang);

    return shz_vec3_init(shz_fmaf(v.x, sc.cos, -v.y * sc.sin),
                         shz_fmaf(v.x, sc.sin, v.y * sc.cos),
                         v.z);
}

/* Build a camera at pos that looks at tgt. focal is the screen distance in pixels. */
static inline void build_cam(cam_basis_t *c, shz_vec3_t pos, shz_vec3_t tgt, float focal) {
    const shz_vec3_t world_up = shz_vec3_init(0.0f, 1.0f, 0.0f);

    c->pos = pos;
    c->fwd = shz_vec3_normalize_safe(shz_vec3_sub(tgt, pos));
    c->right = shz_vec3_normalize_safe(shz_vec3_cross(world_up, c->fwd));
    c->up = shz_vec3_cross(c->fwd, c->right);
    c->focal = focal;
}

/*
 * Load camera c as the view that proj_run projects through. XMTRX takes a world point to
 * camera space, and proj_view holds the screen centre, the focal length and the near
 * distance. Everything a frame projects must come after this call.
 */
static void load_view(const cam_basis_t *c) {
    const shz_vec4_t row_x = shz_vec3_vec4(c->right, -shz_vec3_dot(c->pos, c->right));
    const shz_vec4_t row_y = shz_vec3_vec4(c->up, -shz_vec3_dot(c->pos, c->up));
    const shz_vec4_t row_z = shz_vec3_vec4(c->fwd, -shz_vec3_dot(c->pos, c->fwd));
    const float inv_focal = shz_invf(c->focal);

    shz_xmtrx_load_rows_3x4(&row_x, &row_y, &row_z);
    proj_view.y_hi = HALF_H * inv_focal;
    proj_view.y_lo = -HALF_H * inv_focal;
    proj_view.x_hi = HALF_W * inv_focal;
    proj_view.x_lo = -HALF_W * inv_focal;
    proj_view.depth_base = 0.0f;
    proj_view.centre_y = HALF_H;
    proj_view.centre_x = HALF_W;
    proj_view.near_z = NEAR_CLIP_Z;
    proj_view.focal = c->focal;
    proj_view.depth_scale = 1.0f;
}

/* Put world point p in slot i of the next batch. i must be below PROJ_BATCH_MAX. */
static inline void proj_set(uint32_t i, shz_vec3_t p) {
    proj_in[i][0] = p.x;
    proj_in[i][1] = p.y;
    proj_in[i][2] = p.z;
}

/*
 * Project the first count slots through the loaded view (KOSMOS Maths'
 * ksma_project_vertices). Afterwards proj_ok says which slots are in front of the near
 * distance, and proj_out holds the pixel position and 1/depth of those.
 */
static inline void proj_run(uint32_t count) {
    ksma_project_vertices(&proj_out[0][0], proj_code, proj_word, proj_in,
                          sizeof(proj_in[0]), count, &proj_view, 1, 0);
}

/* True when slot i is in front of the near distance, so it has a screen position. */
static inline bool proj_ok(uint32_t i) {
    return (proj_code[i] & KSMA_PROJECT_NEAR) == 0u;
}

/*
 * Project world point p by itself. Writes the pixel position and 1/depth, and returns false
 * without writing when the point is too close to the eye or behind it. Uses slot 0, so it
 * must not be called while the slots of a batch are still being read.
 */
static inline bool proj_pt(shz_vec3_t p, float *sx, float *sy, float *iw) {
    proj_set(0u, p);
    proj_run(1u);
    if (!proj_ok(0u)) {
        return false;
    }
    *sx = proj_out[0][PROJ_OUT_SX];
    *sy = proj_out[0][PROJ_OUT_SY];
    *iw = proj_out[0][PROJ_OUT_IW];
    return true;
}

/* Fill screen vertex v. */
static inline void vtx_set(vtx2d_t *v, float x, float y, float iw, uint32_t col) {
    v->x = x;
    v->y = y;
    v->iw = iw;
    v->col = col;
}

/* Copy projected slot i into v with colour col. depth_scale multiplies its 1/depth. */
static inline void vtx_from_slot(vtx2d_t *v, uint32_t i, float depth_scale, uint32_t col) {
    vtx_set(v, proj_out[i][PROJ_OUT_SX], proj_out[i][PROJ_OUT_SY],
            proj_out[i][PROJ_OUT_IW] * depth_scale, col);
}

/*
 * Make room for one strip of n vertices at the end of list and mark its last vertex.
 * Returns the first vertex, or NULL when the list is full; the strip is then left out.
 */
static inline vtx2d_t *strip_add(strip_list_t *list, uint32_t n) {
    const uint32_t first = list->count;
    uint32_t i;

    if (first + n > list->cap) {
        return NULL;
    }
    for (i = 0u; i + 1u < n; i++) {
        list->end[first + i] = 0u;
    }
    list->end[first + n - 1u] = 1u;
    list->count = first + n;
    return &list->vtx[first];
}

/* Add the triangle of projected slots ia, ib, ic in one colour. Left out if one is clipped. */
static inline void strip_tri_slots(strip_list_t *list,
                                   uint32_t ia,
                                   uint32_t ib,
                                   uint32_t ic,
                                   float depth_scale,
                                   uint32_t col) {
    vtx2d_t *v;

    if (!proj_ok(ia) || !proj_ok(ib) || !proj_ok(ic)) {
        return;
    }
    v = strip_add(list, 3u);
    if (!v) {
        return;
    }
    vtx_from_slot(&v[0], ia, depth_scale, col);
    vtx_from_slot(&v[1], ib, depth_scale, col);
    vtx_from_slot(&v[2], ic, depth_scale, col);
}

/*
 * Add the four-cornered face of projected slots ia, ib, ic, id (in order around it) as the
 * triangles (a, b, c) in col_abc and (a, c, d) in col_acd. When all four corners are in
 * view it is one strip of four vertices, sent in the order b, a, c, d. With flat shading
 * each triangle takes one vertex's colour, so b and c carry col_abc and a and d carry
 * col_acd. A triangle with a clipped corner is left out.
 */
static inline void strip_quad_slots(strip_list_t *list,
                                    uint32_t ia,
                                    uint32_t ib,
                                    uint32_t ic,
                                    uint32_t id,
                                    float depth_scale,
                                    uint32_t col_abc,
                                    uint32_t col_acd) {
    const bool ok_abc = proj_ok(ib);
    const bool ok_acd = proj_ok(id);
    vtx2d_t *v;

    if (!proj_ok(ia) || !proj_ok(ic)) {
        return;
    }
    if (ok_abc && ok_acd) {
        v = strip_add(list, 4u);
        if (!v) {
            return;
        }
        vtx_from_slot(&v[0], ib, depth_scale, col_abc);
        vtx_from_slot(&v[1], ia, depth_scale, col_acd);
        vtx_from_slot(&v[2], ic, depth_scale, col_abc);
        vtx_from_slot(&v[3], id, depth_scale, col_acd);
    } else if (ok_abc) {
        strip_tri_slots(list, ia, ib, ic, depth_scale, col_abc);
    } else if (ok_acd) {
        strip_tri_slots(list, ia, ic, id, depth_scale, col_acd);
    }
}

/*
 * Add the four-cornered face of projected slots ia, ib, ic, id (in order around it) as one
 * strip with a colour for each corner, for smooth shading. Left out if a corner is clipped.
 */
static inline void strip_quad_slots_cols(strip_list_t *list,
                                         uint32_t ia,
                                         uint32_t ib,
                                         uint32_t ic,
                                         uint32_t id,
                                         uint32_t col_a,
                                         uint32_t col_b,
                                         uint32_t col_c,
                                         uint32_t col_d) {
    vtx2d_t *v;

    if (!proj_ok(ia) || !proj_ok(ib) || !proj_ok(ic) || !proj_ok(id)) {
        return;
    }
    v = strip_add(list, 4u);
    if (!v) {
        return;
    }
    vtx_from_slot(&v[0], ib, 1.0f, col_b);
    vtx_from_slot(&v[1], ia, 1.0f, col_a);
    vtx_from_slot(&v[2], ic, 1.0f, col_c);
    vtx_from_slot(&v[3], id, 1.0f, col_d);
}

/*
 * Add one translucent triangle to the frame's list. Each corner is a pixel position, 1/depth
 * and a colour. Dropped when the list is full.
 */
static inline void push_tr_tri(frame_buf_t *fb,
                               float x0, float y0, float z0, uint32_t c0,
                               float x1, float y1, float z1, uint32_t c1,
                               float x2, float y2, float z2, uint32_t c2) {
    vtx2d_t *v = strip_add(&fb->tr, 3u);

    if (!v) {
        return;
    }
    vtx_set(&v[0], x0, y0, z0, c0);
    vtx_set(&v[1], x1, y1, z1, c1);
    vtx_set(&v[2], x2, y2, z2, c2);
}

/*
 * Add one glow disc at pixel (x, y) with radius r. The glow pass draws and blurs the discs.
 * Dropped when the list is full.
 */
static inline void push_disc(frame_buf_t *fb, float x, float y, float r, uint32_t argb) {
    bloom_disc_t *d;

    if (fb->disc_count >= MAX_BLOOM_DISCS) {
        return;
    }
    d = &fb->discs[fb->disc_count++];
    d->x = x;
    d->y = y;
    d->r = r;
    d->argb = argb;
}

/*
 * Colour of the world triangle a, b, c in cartoon colour bands. The whole face gets one
 * colour, from its angle to the sun and to the camera. A face seen from behind is lit as if
 * seen from the front.
 */
static inline uint32_t cel_face_col(const cam_basis_t *cam,
                                    shz_vec3_t a,
                                    shz_vec3_t b,
                                    shz_vec3_t c,
                                    const hacc_cel_palette_t *pal,
                                    uint32_t base_rgb) {
    const shz_vec3_t sun_dir = shz_vec3_init(-0.58f, 0.56f, 0.59f);
    const shz_vec3_t n = shz_vec3_normalize_safe(
        shz_vec3_cross(shz_vec3_sub(b, a), shz_vec3_sub(c, a)));
    const shz_vec3_t mid = shz_vec3_scale(shz_vec3_add(shz_vec3_add(a, b), c), ONE_THIRD);
    const shz_vec3_t vdir = shz_vec3_normalize_safe(shz_vec3_sub(cam->pos, mid));
    float ndl = shz_vec3_dot(n, sun_dir);
    float ndv = shz_vec3_dot(n, vdir);

    if (ndv < 0.0f) {
        ndl = -ndl;
        ndv = -ndv;
    }
    return hacc_cel_shade_rgb(pal, ndl, ndv, base_rgb);
}

/* Shade one world triangle in cartoon colour bands and add it to the opaque list. */
static inline void push_3d_tri_cel(frame_buf_t *fb,
                                   const cam_basis_t *cam,
                                   shz_vec3_t a,
                                   shz_vec3_t b,
                                   shz_vec3_t c,
                                   const hacc_cel_palette_t *pal,
                                   uint32_t base_rgb) {
    proj_set(0u, a);
    proj_set(1u, b);
    proj_set(2u, c);
    proj_run(3u);
    if (!proj_ok(0u) || !proj_ok(1u) || !proj_ok(2u)) {
        return;
    }
    strip_tri_slots(&fb->op, 0u, 1u, 2u, 1.0f, cel_face_col(cam, a, b, c, pal, base_rgb));
}

/* Add one world triangle in flat ink colour, pushed slightly deeper than the faces. */
static inline void push_3d_tri_ink(frame_buf_t *fb,
                                   shz_vec3_t a,
                                   shz_vec3_t b,
                                   shz_vec3_t c,
                                   uint32_t ink_col) {
    proj_set(0u, a);
    proj_set(1u, b);
    proj_set(2u, c);
    proj_run(3u);
    strip_tri_slots(&fb->op, 0u, 1u, 2u, INK_DEPTH_SCALE, ink_col);
}

/*
 * Shade a four-cornered face (corners in order around it) as the triangles (a, b, c) and
 * (a, c, d), each with its own band colour, and add it to the opaque list.
 */
static inline void push_3d_quad_cel(frame_buf_t *fb,
                                    const cam_basis_t *cam,
                                    shz_vec3_t a,
                                    shz_vec3_t b,
                                    shz_vec3_t c,
                                    shz_vec3_t d,
                                    const hacc_cel_palette_t *pal,
                                    uint32_t base_rgb) {
    proj_set(0u, a);
    proj_set(1u, b);
    proj_set(2u, c);
    proj_set(3u, d);
    proj_run(4u);
    if (!proj_ok(0u) || !proj_ok(2u)) {
        return;
    }
    strip_quad_slots(&fb->op, 0u, 1u, 2u, 3u, 1.0f,
                     cel_face_col(cam, a, b, c, pal, base_rgb),
                     cel_face_col(cam, a, c, d, pal, base_rgb));
}

/*
 * Fill lo[0..segs] and hi[0..segs] with points on two level circles: radius r_lo about c_lo
 * and radius r_hi about c_hi. Point segs closes the circle on point 0.
 */
static inline void ring_pair(shz_vec3_t c_lo,
                             float r_lo,
                             shz_vec3_t c_hi,
                             float r_hi,
                             uint32_t segs,
                             shz_vec3_t *lo,
                             shz_vec3_t *hi) {
    const float step = DEMO_TAU * shz_invf((float)segs);
    uint32_t i;

    for (i = 0u; i <= segs; i++) {
        const shz_sincos_t sc = shz_sincosf((float)i * step);

        lo[i] = shz_vec3_init(shz_fmaf(sc.cos, r_lo, c_lo.x),
                              c_lo.y,
                              shz_fmaf(sc.sin, r_lo, c_lo.z));
        hi[i] = shz_vec3_init(shz_fmaf(sc.cos, r_hi, c_hi.x),
                              c_hi.y,
                              shz_fmaf(sc.sin, r_hi, c_hi.z));
    }
}

/*
 * Add the band between two rings of segs + 1 points. Face i has the corners lo[i],
 * lo[i + 1], hi[i + 1], hi[i] and is the triangles (lo[i], lo[i + 1], hi[i + 1]) in
 * col_abc[i] and (lo[i], hi[i + 1], hi[i]) in col_acd[i].
 *
 * When every point is in view the band is one strip: hi[0], lo[0], hi[1], lo[1], and so on.
 * With flat shading a triangle takes the colour of its last vertex, so hi[i + 1] carries
 * col_acd[i] and lo[i + 1] carries col_abc[i]. Otherwise each face is added by itself; with
 * whole_faces set a face with any clipped corner is left out, without it only the clipped
 * triangle is.
 */
static void push_ring_strip(strip_list_t *list,
                            const shz_vec3_t *lo,
                            const shz_vec3_t *hi,
                            uint32_t segs,
                            const uint32_t *col_abc,
                            const uint32_t *col_acd,
                            float depth_scale,
                            bool whole_faces) {
    const uint32_t count = 2u * (segs + 1u);
    bool all_ok = true;
    uint32_t i;

    for (i = 0u; i <= segs; i++) {
        proj_set(2u * i, hi[i]);
        proj_set(2u * i + 1u, lo[i]);
    }
    proj_run(count);
    for (i = 0u; i < count; i++) {
        if (!proj_ok(i)) {
            all_ok = false;
        }
    }
    if (all_ok) {
        vtx2d_t *v = strip_add(list, count);

        if (!v) {
            return;
        }
        for (i = 0u; i <= segs; i++) {
            uint32_t face = 0u;

            if (i > 0u) {
                face = i - 1u;
            }
            vtx_from_slot(&v[2u * i], 2u * i, depth_scale, col_acd[face]);
            vtx_from_slot(&v[2u * i + 1u], 2u * i + 1u, depth_scale, col_abc[face]);
        }
        return;
    }
    for (i = 0u; i < segs; i++) {
        const uint32_t ia = 2u * i + 1u;
        const uint32_t ib = 2u * i + 3u;
        const uint32_t ic = 2u * i + 2u;
        const uint32_t id = 2u * i;

        if (whole_faces && (!proj_ok(ib) || !proj_ok(id))) {
            continue;
        }
        strip_quad_slots(list, ia, ib, ic, id, depth_scale, col_abc[i], col_acd[i]);
    }
}

/*
 * Add a cone with its tip cut off, standing between the centres bot and top, with segs
 * sides (at most MAX_RING_SEGS). When outline_t is above zero, a slightly larger ink copy
 * is added as the outline.
 */
static void push_frustum_cel(frame_buf_t *fb,
                             const cam_basis_t *cam,
                             shz_vec3_t bot,
                             shz_vec3_t top,
                             float r_bot,
                             float r_top,
                             uint32_t segs,
                             const hacc_cel_palette_t *pal,
                             uint32_t base_rgb,
                             uint32_t ink_col,
                             float outline_t) {
    shz_vec3_t rb[MAX_RING_SEGS + 1u];
    shz_vec3_t rt[MAX_RING_SEGS + 1u];
    uint32_t col_abc[MAX_RING_SEGS];
    uint32_t col_acd[MAX_RING_SEGS];
    uint32_t i;

    if (segs > MAX_RING_SEGS) {
        segs = MAX_RING_SEGS;
    }
    ring_pair(bot, r_bot, top, r_top, segs, rb, rt);
    for (i = 0u; i < segs; i++) {
        col_abc[i] = cel_face_col(cam, rb[i], rb[i + 1u], rt[i + 1u], pal, base_rgb);
        col_acd[i] = cel_face_col(cam, rb[i], rt[i + 1u], rt[i], pal, base_rgb);
    }
    push_ring_strip(&fb->op, rb, rt, segs, col_abc, col_acd, 1.0f, false);

    if (outline_t > 0.0f) {
        const shz_vec3_t ink_bot = shz_vec3_init(bot.x,
                                                 shz_fmaf(outline_t, -0.4f, bot.y),
                                                 bot.z);
        const shz_vec3_t ink_top = shz_vec3_init(top.x,
                                                 shz_fmaf(outline_t, 0.4f, top.y),
                                                 top.z);

        ring_pair(ink_bot, r_bot + outline_t, ink_top, r_top + outline_t, segs, rb, rt);
        for (i = 0u; i < segs; i++) {
            col_abc[i] = ink_col;
        }
        push_ring_strip(&fb->op, rb, rt, segs, col_abc, col_abc, INK_DEPTH_SCALE, false);
    }
}

/*
 * Add a cone with segs sides (at most MAX_RING_SEGS), from a circle of radius r_base at
 * base up to apex. Two neighbouring sides share one strip of four vertices: rim i,
 * rim i + 1, apex, rim i + 2. With flat shading each side takes one vertex's colour, so
 * the first and third vertex carry the first side's colour and the other two the second's.
 */
static void push_cone_cel(frame_buf_t *fb,
                          const cam_basis_t *cam,
                          shz_vec3_t base,
                          shz_vec3_t apex,
                          float r_base,
                          uint32_t segs,
                          const hacc_cel_palette_t *pal,
                          uint32_t base_rgb) {
    shz_vec3_t rim[MAX_RING_SEGS + 1u];
    uint32_t col[MAX_RING_SEGS];
    uint32_t apex_slot;
    float step;
    uint32_t i;

    if (segs > MAX_RING_SEGS) {
        segs = MAX_RING_SEGS;
    }
    apex_slot = segs + 1u;
    step = DEMO_TAU * shz_invf((float)segs);
    for (i = 0u; i <= segs; i++) {
        const shz_sincos_t sc = shz_sincosf((float)i * step);

        rim[i] = shz_vec3_init(shz_fmaf(sc.cos, r_base, base.x),
                               base.y,
                               shz_fmaf(sc.sin, r_base, base.z));
        proj_set(i, rim[i]);
    }
    for (i = 0u; i < segs; i++) {
        col[i] = cel_face_col(cam, rim[i], rim[i + 1u], apex, pal, base_rgb);
    }
    proj_set(apex_slot, apex);
    proj_run(segs + 2u);

    for (i = 0u; i < segs; i += 2u) {
        const bool has_pair = (i + 1u) < segs;
        vtx2d_t *v;

        if (has_pair && proj_ok(i) && proj_ok(i + 1u) && proj_ok(i + 2u) &&
            proj_ok(apex_slot)) {
            v = strip_add(&fb->op, 4u);
            if (v) {
                vtx_from_slot(&v[0], i, 1.0f, col[i]);
                vtx_from_slot(&v[1], i + 1u, 1.0f, col[i + 1u]);
                vtx_from_slot(&v[2], apex_slot, 1.0f, col[i]);
                vtx_from_slot(&v[3], i + 2u, 1.0f, col[i + 1u]);
            }
            continue;
        }
        strip_tri_slots(&fb->op, i, i + 1u, apex_slot, 1.0f, col[i]);
        if (has_pair) {
            strip_tri_slots(&fb->op, i + 1u, i + 2u, apex_slot, 1.0f, col[i + 1u]);
        }
    }
}

/*
 * Add a box turned by yaw and pitch. half holds half its width, height and depth. When
 * outline_t is above zero, a slightly larger ink copy is added as the outline.
 */
static void push_box_cel(frame_buf_t *fb,
                         const cam_basis_t *cam,
                         shz_vec3_t center,
                         shz_vec3_t half,
                         float yaw,
                         float pitch,
                         const hacc_cel_palette_t *pal,
                         uint32_t base_rgb,
                         uint32_t ink_col,
                         float outline_t) {
    static const uint8_t faces[BOX_FACES][4] = {
        { 0, 1, 2, 3 }, { 5, 4, 7, 6 }, { 4, 0, 3, 7 },
        { 1, 5, 6, 2 }, { 3, 2, 6, 7 }, { 4, 5, 1, 0 }
    };
    const bool outlined = outline_t > 0.0f;
    shz_vec3_t v[BOX_CORNERS];
    uint32_t i;

    for (i = 0u; i < BOX_CORNERS; i++) {
        const float sx = (i & 1u) ? 1.0f : -1.0f;
        const float sy = (i & 2u) ? 1.0f : -1.0f;
        const float sz = (i & 4u) ? 1.0f : -1.0f;
        const shz_vec3_t p = rot_y(
            rot_x(shz_vec3_init(sx * half.x, sy * half.y, sz * half.z), pitch), yaw);

        v[i] = shz_vec3_add(center, p);
        proj_set(i, v[i]);
        if (outlined) {
            const float po_in[3] = { v[i].x, v[i].y, v[i].z };
            const shz_vec3_t rn = shz_vec3_normalize_safe(p);
            const float n_in[3] = { rn.x, rn.y, rn.z };
            float po_out[3];

            hacc_outline_extrude_vtx(po_in, n_in, outline_t, po_out);
            proj_set(BOX_CORNERS + i, shz_vec3_init(po_out[0], po_out[1], po_out[2]));
        }
    }
    if (outlined) {
        proj_run(2u * BOX_CORNERS);
    } else {
        proj_run(BOX_CORNERS);
    }
    for (i = 0u; i < BOX_FACES; i++) {
        const uint8_t *f = faces[i];

        strip_quad_slots(&fb->op, f[0], f[1], f[2], f[3], 1.0f,
                         cel_face_col(cam, v[f[0]], v[f[1]], v[f[2]], pal, base_rgb),
                         cel_face_col(cam, v[f[0]], v[f[2]], v[f[3]], pal, base_rgb));
        if (outlined) {
            strip_quad_slots(&fb->op, BOX_CORNERS + f[0], BOX_CORNERS + f[1],
                             BOX_CORNERS + f[2], BOX_CORNERS + f[3],
                             INK_DEPTH_SCALE, ink_col, ink_col);
        }
    }
}

/*
 * Add a flat ring between radius r_in and r_out with segs sides (at most MAX_RING_SEGS),
 * tilted about X and Z. An additive ring goes to the translucent list, any other ring to
 * the opaque list.
 */
static void push_ring_3d(frame_buf_t *fb,
                         shz_vec3_t center,
                         float r_in,
                         float r_out,
                         float tilt_x,
                         float tilt_z,
                         uint32_t segs,
                         uint32_t col,
                         bool additive) {
    shz_vec3_t inner[MAX_RING_SEGS + 1u];
    shz_vec3_t outer[MAX_RING_SEGS + 1u];
    uint32_t cols[MAX_RING_SEGS];
    strip_list_t *list = &fb->op;
    float step;
    uint32_t i;

    if (segs > MAX_RING_SEGS) {
        segs = MAX_RING_SEGS;
    }
    if (additive) {
        list = &fb->tr;
    }
    step = DEMO_TAU * shz_invf((float)segs);
    for (i = 0u; i <= segs; i++) {
        const shz_sincos_t sc = shz_sincosf((float)i * step);
        const shz_vec3_t a = rot_x(rot_z(shz_vec3_init(sc.cos * r_in, 0.0f, sc.sin * r_in),
                                         tilt_z), tilt_x);
        const shz_vec3_t b = rot_x(rot_z(shz_vec3_init(sc.cos * r_out, 0.0f, sc.sin * r_out),
                                         tilt_z), tilt_x);

        inner[i] = shz_vec3_add(center, a);
        outer[i] = shz_vec3_add(center, b);
    }
    for (i = 0u; i < segs; i++) {
        cols[i] = col;
    }
    push_ring_strip(list, inner, outer, segs, cols, cols, 1.0f, true);
}

/*
 * Add a translucent screen rectangle that fades from c_top to c_bot, as one strip of four
 * vertices. Dropped when the list is full.
 */
static inline void push_tr_quad_2d(frame_buf_t *fb,
                                   float x0, float y0,
                                   float x1, float y1,
                                   float z,
                                   uint32_t c_top,
                                   uint32_t c_bot) {
    vtx2d_t *v = strip_add(&fb->tr, 4u);

    if (!v) {
        return;
    }
    vtx_set(&v[0], x1, y0, z, c_top);
    vtx_set(&v[1], x0, y0, z, c_top);
    vtx_set(&v[2], x1, y1, z, c_bot);
    vtx_set(&v[3], x0, y1, z, c_bot);
}

/* Build the floating citadel and the ruined gate. t is the demo time in seconds. */
static void emit_ruins_citadel(frame_buf_t *fb, const cam_basis_t *cam, float t) {
    const float bob = shz_sinf(t * 0.7f) * 0.16f;
    const shz_vec3_t cp = shz_vec3_init(12.2f, -0.4f + bob, 33.0f);
    const shz_vec3_t lp = shz_vec3_init(-11.8f, -1.8f - bob * 0.7f, 28.0f);
    uint32_t k;

    push_cone_cel(fb, cam, shz_vec3_add(cp, shz_vec3_init(0.0f, -1.0f, 0.0f)),
                  shz_vec3_add(cp, shz_vec3_init(0.0f, -6.2f, 0.0f)), 5.8f, 7u,
                  &g_pal_rock, 0x0092a6ccu);

    push_frustum_cel(fb, cam, shz_vec3_add(cp, shz_vec3_init(0.0f, -1.1f, 0.0f)),
                     shz_vec3_add(cp, shz_vec3_init(0.0f, 0.25f, 0.0f)), 6.0f, 6.2f, 8u,
                     &g_pal_marble, 0x00eef2fcu, COL_INK_RUIN, 0.0f);

    push_frustum_cel(fb, cam, shz_vec3_add(cp, shz_vec3_init(-3.3f, 0.25f, -0.4f)),
                     shz_vec3_add(cp, shz_vec3_init(-3.3f, 4.0f, -0.4f)), 0.95f, 0.85f, 6u,
                     &g_pal_marble, 0x00f4f8ffu, COL_INK_RUIN, 0.0f);
    push_cone_cel(fb, cam, shz_vec3_add(cp, shz_vec3_init(-3.3f, 4.0f, -0.4f)),
                  shz_vec3_add(cp, shz_vec3_init(-3.3f, 6.2f, -0.4f)), 1.05f, 6u,
                  &g_pal_gold, 0x00ffda68u);

    push_frustum_cel(fb, cam, shz_vec3_add(cp, shz_vec3_init(3.3f, 0.25f, 0.5f)),
                     shz_vec3_add(cp, shz_vec3_init(3.3f, 3.6f, 0.5f)), 0.95f, 0.85f, 6u,
                     &g_pal_marble, 0x00f4f8ffu, COL_INK_RUIN, 0.0f);
    push_cone_cel(fb, cam, shz_vec3_add(cp, shz_vec3_init(3.3f, 3.6f, 0.5f)),
                  shz_vec3_add(cp, shz_vec3_init(3.3f, 5.6f, 0.5f)), 1.05f, 6u,
                  &g_pal_gold, 0x00ffda68u);

    push_frustum_cel(fb, cam, shz_vec3_add(cp, shz_vec3_init(0.0f, 0.25f, 0.0f)),
                     shz_vec3_add(cp, shz_vec3_init(0.0f, 5.2f, 0.0f)), 1.85f, 1.65f, 8u,
                     &g_pal_marble, 0x00fcfdffu, COL_INK_RUIN, 0.0f);
    push_frustum_cel(fb, cam, shz_vec3_add(cp, shz_vec3_init(0.0f, 5.2f, 0.0f)),
                     shz_vec3_add(cp, shz_vec3_init(0.0f, 6.5f, 0.0f)), 1.9f, 1.05f, 8u,
                     &g_pal_gold, 0x00ffe070u, COL_INK_RUIN, 0.0f);
    push_cone_cel(fb, cam, shz_vec3_add(cp, shz_vec3_init(0.0f, 6.5f, 0.0f)),
                  shz_vec3_add(cp, shz_vec3_init(0.0f, 9.4f, 0.0f)), 0.72f, 6u,
                  &g_pal_gold, 0x00ffec90u);

    for (k = 0u; k < 2u; k++) {
        const float bx = (k == 0u) ? -1.5f : 1.5f;
        const float sway = shz_sinf(shz_fmaf(t, 2.4f, (float)k)) * 0.14f;

        push_box_cel(fb, cam, shz_vec3_add(cp, shz_vec3_init(bx, -1.6f, -4.4f)),
                     shz_vec3_init(0.45f, 1.3f, 0.06f), sway, 0.0f,
                     &g_pal_robe, 0x002658d0u, COL_INK_RUIN, 0.0f);
    }

    push_ring_3d(fb, shz_vec3_add(cp, shz_vec3_init(0.0f, 10.0f + bob, 0.0f)),
                 2.1f, 2.55f, 0.18f, 0.08f, 14u, 0xc8ffde60u, true);

    push_frustum_cel(fb, cam, shz_vec3_add(lp, shz_vec3_init(-1.4f, -3.6f, 0.0f)),
                     shz_vec3_add(lp, shz_vec3_init(-1.4f, 3.6f, 0.0f)), 0.56f, 0.48f, 6u,
                     &g_pal_marble, 0x00e6eefcu, COL_INK_RUIN, 0.0f);
    push_frustum_cel(fb, cam, shz_vec3_add(lp, shz_vec3_init(1.4f, -3.6f, 0.0f)),
                     shz_vec3_add(lp, shz_vec3_init(1.4f, 3.6f, 0.0f)), 0.56f, 0.48f, 6u,
                     &g_pal_marble, 0x00e6eefcu, COL_INK_RUIN, 0.0f);
    push_box_cel(fb, cam, shz_vec3_add(lp, shz_vec3_init(0.0f, 3.9f, 0.0f)),
                 shz_vec3_init(2.3f, 0.46f, 0.72f), -0.2f, 0.0f,
                 &g_pal_marble, 0x00f6f9ffu, COL_INK_RUIN, 0.0f);
}

/*
 * Build the angel at pos: body, hair, halo, robe, limbs, sword with its light trail, and
 * both wings. bank and pitch tilt her, and swing_ang is the angle of the sword arm.
 */
static void emit_angel_warrior(frame_buf_t *fb,
                               const cam_basis_t *cam,
                               shz_vec3_t pos,
                               float bank,
                               float pitch,
                               float t,
                               float swing_ang) {
    const float flap = shz_sinf(t * 4.2f);
    const float flap_lag = shz_sinf(shz_fmaf(t, 4.2f, -0.6f));
    const float flutter = shz_sinf(t * 6.8f);
    shz_vec3_t rhand;
    shz_vec3_t blade_tip;
    shz_vec3_t halo_p;
    int side;
    uint32_t i;

    #define XF(lx, ly, lz) \
        shz_vec3_add(pos, rot_z(rot_x(shz_vec3_init((lx), (ly), (lz)), pitch), bank))

    push_frustum_cel(fb, cam, XF(0.0f, -0.18f, -0.05f), XF(0.0f, 0.34f, 0.0f),
                     0.30f, 0.22f, 8u, &g_pal_robe, 0x00f8f6f0u, COL_INK_ANGEL, 0.0f);
    push_frustum_cel(fb, cam, XF(0.0f, 0.34f, 0.0f), XF(0.0f, 0.78f, 0.04f),
                     0.22f, 0.36f, 8u, &g_pal_gold, 0x00ffd864u, COL_INK_ANGEL, 0.0f);

    push_frustum_cel(fb, cam, XF(-0.44f, 0.60f, 0.0f), XF(-0.44f, 0.80f, 0.02f),
                     0.18f, 0.12f, 6u, &g_pal_gold, 0x00ffe070u, COL_INK_ANGEL, 0.0f);
    push_frustum_cel(fb, cam, XF(0.44f, 0.60f, 0.0f), XF(0.44f, 0.80f, 0.02f),
                     0.18f, 0.12f, 6u, &g_pal_gold, 0x00ffe070u, COL_INK_ANGEL, 0.0f);

    push_frustum_cel(fb, cam, XF(0.0f, 0.96f, 0.02f), XF(0.0f, 1.38f, 0.06f),
                     0.22f, 0.19f, 8u, &g_pal_skin, 0x00fde4d6u, COL_INK_ANGEL, 0.0f);
    for (i = 0u; i < 6u; i++) {
        const float u = ((float)i - 2.5f) * 0.10f;
        const float wave = shz_sinf(shz_fmaf(t, 6.2f, (float)i * 0.7f)) * 0.14f;

        push_3d_quad_cel(fb, cam,
                         XF(u - 0.10f, 1.36f, -0.04f),
                         XF(u + 0.10f, 1.36f, -0.04f),
                         XF(u + 0.09f + wave, 0.56f, -0.62f - (float)(i & 1u) * 0.12f),
                         XF(u - 0.09f + wave, 0.56f, -0.62f - (float)(i & 1u) * 0.12f),
                         &g_pal_hair, 0x00fbe69cu);
    }

    halo_p = XF(0.0f, 1.66f, 0.02f);
    push_ring_3d(fb, halo_p, 0.42f, 0.56f, 0.24f, bank * 0.6f, 14u, 0xffffea78u, false);
    {
        float hx;
        float hy;
        float hiw;

        if (proj_pt(halo_p, &hx, &hy, &hiw)) {
            push_disc(fb, hx, hy, shz_clampf(0.68f * cam->focal * hiw, 5.0f, 20.0f), 0x80ffd850u);
        }
    }

    push_frustum_cel(fb, cam, XF(flutter * 0.08f, -1.25f, -0.78f),
                     XF(0.0f, -0.14f, -0.05f),
                     0.82f, 0.30f, 10u, &g_pal_robe, 0x00f8f6f2u, COL_INK_ANGEL, 0.0f);
    for (side = -1; side <= 1; side += 2) {
        const float s = (float)side;
        const float rw = shz_sinf(shz_fmaf(t, 7.5f, s)) * 0.24f;

        push_3d_quad_cel(fb, cam,
                         XF(s * 0.22f, -0.16f, -0.22f),
                         XF(s * 0.36f, -0.16f, -0.22f),
                         XF(s * 0.66f + rw, -1.45f, -1.45f),
                         XF(s * 0.48f + rw, -1.45f, -1.45f),
                         &g_pal_gold, 0x00fff0b8u);
    }

    push_frustum_cel(fb, cam, XF(-0.18f, -1.48f, -0.62f), XF(-0.16f, -0.42f, -0.14f),
                     0.11f, 0.14f, 6u, &g_pal_robe, 0x00f0ece4u, COL_INK_ANGEL, 0.0f);
    push_frustum_cel(fb, cam, XF(0.18f, -1.62f, -0.82f), XF(0.16f, -0.42f, -0.14f),
                     0.11f, 0.14f, 6u, &g_pal_gold, 0x00f6cc68u, COL_INK_ANGEL, 0.0f);

    push_frustum_cel(fb, cam, XF(-0.62f, 0.12f, 0.32f), XF(-0.46f, 0.62f, 0.08f),
                     0.09f, 0.11f, 6u, &g_pal_skin, 0x00f8ded0u, COL_INK_ANGEL, 0.0f);
    rhand = XF(shz_fmaf(shz_sinf(swing_ang), 0.36f, 0.72f),
               shz_fmaf(shz_cosf(swing_ang), 0.20f, 0.28f),
               0.42f);
    push_frustum_cel(fb, cam, rhand, XF(0.46f, 0.62f, 0.08f),
                     0.09f, 0.11f, 6u, &g_pal_gold, 0x00ffd860u, COL_INK_ANGEL, 0.0f);

    blade_tip = shz_vec3_add(rhand,
                             rot_z(rot_x(shz_vec3_init(0.85f, -0.32f, 2.35f),
                                         shz_fmaf(shz_sinf(swing_ang), 0.3f, pitch)),
                                   shz_fmaf(swing_ang, 0.25f, bank)));
    {
        const shz_vec3_t side_v = shz_vec3_init(0.11f, 0.04f, 0.0f);
        const shz_vec3_t mid_b = shz_vec3_scale(shz_vec3_add(rhand, blade_tip), 0.5f);
        float bx;
        float by;
        float biw;

        push_3d_quad_cel(fb, cam,
                         shz_vec3_sub(rhand, side_v), shz_vec3_add(rhand, side_v),
                         shz_vec3_add(mid_b, shz_vec3_scale(side_v, 1.15f)),
                         shz_vec3_sub(mid_b, shz_vec3_scale(side_v, 1.15f)),
                         &g_pal_gold, 0x00fff496u);
        push_3d_tri_cel(fb, cam,
                        shz_vec3_sub(mid_b, shz_vec3_scale(side_v, 1.15f)),
                        shz_vec3_add(mid_b, shz_vec3_scale(side_v, 1.15f)),
                        blade_tip,
                        &g_pal_gold, 0x00fffcb8u);

        if (proj_pt(blade_tip, &bx, &by, &biw)) {
            push_disc(fb, bx, by, shz_clampf(0.95f * cam->focal * biw, 6.0f, 24.0f), 0xb0ffda50u);
        }
        if (proj_pt(mid_b, &bx, &by, &biw)) {
            push_disc(fb, bx, by, shz_clampf(0.72f * cam->focal * biw, 5.0f, 18.0f), 0x80ffe678u);
        }
    }

    if (!ribbon_init) {
        for (i = 0u; i < MAX_RIBBON_SEG; i++) {
            ribbon_pos[i] = rhand;
            ribbon_tip[i] = blade_tip;
        }
        ribbon_init = true;
    } else {
        for (i = MAX_RIBBON_SEG - 1u; i > 0u; i--) {
            ribbon_pos[i] = ribbon_pos[i - 1u];
            ribbon_tip[i] = ribbon_tip[i - 1u];
            ribbon_pos[i].z -= 0.14f;
            ribbon_tip[i].z -= 0.14f;
        }
        ribbon_pos[0] = rhand;
        ribbon_tip[0] = blade_tip;
    }
    for (i = 0u; i < MAX_RIBBON_SEG; i++) {
        proj_set(2u * i, ribbon_pos[i]);
        proj_set(2u * i + 1u, ribbon_tip[i]);
    }
    proj_run(2u * MAX_RIBBON_SEG);
    for (i = 0u; i + 1u < MAX_RIBBON_SEG; i++) {
        const float f0 = 1.0f - (float)i * RIBBON_INV_SEGS;
        const float f1 = 1.0f - (float)(i + 1u) * RIBBON_INV_SEGS;
        const uint32_t c0 = ((uint32_t)(f0 * 205.0f) << 24) | 0x00ffe880u;
        const uint32_t c1 = ((uint32_t)(f1 * 205.0f) << 24) | 0x00ffa440u;

        strip_quad_slots_cols(&fb->tr, 2u * i, 2u * i + 1u, 2u * i + 3u, 2u * i + 2u,
                              c0 & 0x38ffffffu, c0, c1, c1 & 0x38ffffffu);
    }

    for (side = -1; side <= 1; side += 2) {
        const float s = (float)side;
        const shz_vec3_t sh = XF(s * 0.24f, 0.62f, -0.18f);
        const shz_vec3_t mid_j = XF(s * shz_fmaf(flap, 0.14f, 1.88f),
                                    shz_fmaf(flap, 0.50f, 1.42f),
                                    shz_fmaf(flap, -0.24f, -0.55f));
        const shz_vec3_t tip_j = XF(s * shz_fmaf(flap_lag, 0.20f, 3.72f),
                                    shz_fmaf(flap_lag, 0.84f, 0.98f),
                                    shz_fmaf(flap_lag, -0.34f, -1.08f));

        push_3d_quad_cel(fb, cam,
                         shz_vec3_add(sh, shz_vec3_init(0.0f, 0.22f, 0.04f)),
                         shz_vec3_add(mid_j, shz_vec3_init(0.0f, 0.24f, 0.04f)),
                         shz_vec3_add(mid_j, shz_vec3_init(0.0f, -0.82f, -0.22f)),
                         shz_vec3_add(sh, shz_vec3_init(0.0f, -0.68f, -0.20f)),
                         &g_pal_wing, 0x00fafcffu);
        push_3d_quad_cel(fb, cam,
                         shz_vec3_add(mid_j, shz_vec3_init(0.0f, 0.24f, 0.04f)),
                         shz_vec3_add(tip_j, shz_vec3_init(0.0f, 0.08f, 0.02f)),
                         shz_vec3_add(tip_j, shz_vec3_init(s * -0.45f, -0.78f, -0.22f)),
                         shz_vec3_add(mid_j, shz_vec3_init(0.0f, -0.82f, -0.22f)),
                         &g_pal_wing, 0x00fffdf8u);

        push_3d_tri_ink(fb,
                        shz_vec3_add(sh, shz_vec3_init(0.0f, 0.30f, -0.18f)),
                        shz_vec3_add(mid_j, shz_vec3_init(0.0f, 0.34f, -0.18f)),
                        shz_vec3_add(mid_j, shz_vec3_init(0.0f, -0.84f, -0.38f)),
                        COL_INK_ANGEL);
        push_3d_tri_ink(fb,
                        shz_vec3_add(mid_j, shz_vec3_init(0.0f, 0.34f, -0.18f)),
                        shz_vec3_add(tip_j, shz_vec3_init(s * 0.10f, 0.16f, -0.20f)),
                        shz_vec3_add(tip_j, shz_vec3_init(s * -0.40f, -0.82f, -0.38f)),
                        COL_INK_ANGEL);

        for (i = 0u; i < WING_FEATHERS; i++) {
            const float u = (float)i * WING_FEATHER_STEP;
            const shz_vec3_t root = (u < 0.48f)
                ? shz_vec3_lerp(sh, mid_j, u * 1.9f)
                : shz_vec3_lerp(mid_j, tip_j, (u - 0.48f) * 1.9f);
            const float flen = shz_fmaf(u, 1.32f, 1.25f) -
                               shz_fmaxf(u - 0.72f, 0.0f) * 1.45f;
            const shz_vec3_t fdir = shz_vec3_normalize_safe(
                shz_vec3_init(s * shz_fmaf(u, 0.88f, 0.28f),
                              shz_fmaf(u, 0.38f, shz_fmaf(flap_lag, 0.16f, -0.88f)),
                              shz_fmaf(u, -0.20f, -0.38f)));
            const shz_vec3_t side_f = shz_vec3_init(s * 0.30f, 0.10f, 0.12f);
            const shz_vec3_t tip = shz_vec3_add(root, shz_vec3_scale(fdir, flen));
            const uint32_t fcol = (i >= WING_FEATHERS - 3u) ? 0x00fffbf0u : 0x00edf2fcu;

            push_3d_tri_cel(fb, cam, shz_vec3_sub(root, side_f), shz_vec3_add(root, side_f),
                            tip, &g_pal_wing, fcol);
        }
    }

    #undef XF
}

/* Build one demon at pos: body, head, horns and two flapping wings. */
static void emit_demon(frame_buf_t *fb,
                       const cam_basis_t *cam,
                       shz_vec3_t pos,
                       float t,
                       float phase,
                       float scale) {
    const float flap = shz_sinf(shz_fmaf(t, 7.5f, phase));
    int side;

    push_frustum_cel(fb, cam,
                     shz_vec3_add(pos, shz_vec3_init(0.0f, -0.52f * scale, 0.0f)),
                     shz_vec3_add(pos, shz_vec3_init(0.0f, 0.46f * scale, 0.0f)),
                     0.26f * scale, 0.38f * scale, 6u,
                     &g_pal_demon, 0x00b02034u, COL_INK_DEMON, 0.03f);
    push_frustum_cel(fb, cam,
                     shz_vec3_add(pos, shz_vec3_init(0.0f, 0.46f * scale, 0.0f)),
                     shz_vec3_add(pos, shz_vec3_init(0.0f, 0.82f * scale, 0.0f)),
                     0.22f * scale, 0.18f * scale, 6u,
                     &g_pal_demon, 0x00c82a40u, COL_INK_DEMON, 0.03f);

    for (side = -1; side <= 1; side += 2) {
        const float s = (float)side;
        const shz_vec3_t sh = shz_vec3_add(pos, shz_vec3_init(s * 0.24f * scale,
                                                              0.34f * scale, 0.0f));
        const shz_vec3_t elbow = shz_vec3_add(pos,
            shz_vec3_init(s * 1.15f * scale,
                          shz_fmaf(flap, 0.45f, 0.75f) * scale,
                          -0.18f * scale));
        const shz_vec3_t tip = shz_vec3_add(pos,
            shz_vec3_init(s * 2.25f * scale,
                          shz_fmaf(flap, 0.90f, 0.55f) * scale,
                          -0.36f * scale));
        const shz_vec3_t lo = shz_vec3_add(pos,
            shz_vec3_init(s * 1.10f * scale,
                          shz_fmaf(flap, 0.28f, -0.42f) * scale,
                          -0.16f * scale));

        push_3d_tri_cel(fb, cam, sh, elbow, lo, &g_pal_demon, 0x006c142au);
        push_3d_tri_cel(fb, cam, elbow, tip, lo, &g_pal_demon, 0x00501022u);
        push_3d_tri_cel(fb, cam,
                        shz_vec3_add(pos, shz_vec3_init(s * 0.12f * scale, 0.78f * scale, 0.0f)),
                        shz_vec3_add(pos, shz_vec3_init(s * 0.26f * scale, 0.78f * scale, 0.0f)),
                        shz_vec3_add(pos, shz_vec3_init(s * 0.46f * scale, 1.24f * scale,
                                                        0.12f * scale)),
                        &g_pal_demon, 0x00320c18u);
    }
}

/* Sideways position of demon i at time t. Each demon weaves along its own path. */
static inline float demon_x(uint32_t i, float t) {
    if (i == 0u) {
        return shz_sinf(t * 1.3f) * 2.0f;
    }
    if (i == 1u) {
        return shz_fmaf(shz_cosf(t * 1.1f), 1.4f, -6.2f);
    }
    return shz_fmaf(shz_sinf(t * 0.9f), 1.6f, 6.0f);
}

/*
 * Work out everything frame frame_idx shows and store it in fb: the camera, the sun and
 * rift positions, and the triangle and glow lists. Nothing is sent to the graphics chip.
 */
static void sim_frame(frame_buf_t *fb, uint32_t frame_idx) {
    const float t = (float)frame_idx * FRAME_DT;
    const float prog = (float)frame_idx * INV_TOTAL_FRAMES;
    shz_vec3_t angel_pos;
    shz_vec3_t cam_pos;
    shz_vec3_t cam_tgt;
    float bank;
    float pitch;
    float swing_ang;
    uint32_t i;

    fb->frame_idx = frame_idx;
    fb->op.vtx = fb->op_vtx;
    fb->op.end = fb->op_end;
    fb->op.count = 0u;
    fb->op.cap = MAX_OP_VERTS;
    fb->tr.vtx = fb->tr_vtx;
    fb->tr.end = fb->tr_end;
    fb->tr.count = 0u;
    fb->tr.cap = MAX_TR_VERTS;
    fb->disc_count = 0u;
    fb->lock_on = false;

    fb->fly_z = t * 6.5f;
    fb->wind_x = t * 1.4f;
    fb->sea_horiz_y = shz_fmaf(shz_sinf(t * 0.42f), 12.0f, 262.0f);

    angel_pos = shz_vec3_init(shz_sinf(t * 0.65f) * 1.0f, shz_sinf(t * 1.15f) * 0.40f, 0.0f);
    bank = shz_cosf(t * 0.65f) * -0.20f;
    pitch = shz_fmaf(shz_cosf(t * 1.15f), 0.07f, 0.22f);
    swing_ang = shz_sinf(t * 2.2f) * 0.72f;

    if (prog < 0.25f) {
        const float u = prog * 4.0f;
        const float ang = shz_fmaf(u, -0.85f, 0.85f);
        const shz_sincos_t sc = shz_sincosf(ang);

        cam_pos = shz_vec3_init(shz_fmaf(sc.sin, 8.2f, angel_pos.x),
                                angel_pos.y + shz_fmaf(u, -0.35f, 0.8f),
                                shz_fmaf(-sc.cos, 8.8f, angel_pos.z));
        cam_tgt = shz_vec3_init(angel_pos.x + 0.4f, angel_pos.y + 0.4f, angel_pos.z + 5.0f);
    } else if (prog < FINALE_START) {
        cam_pos = shz_vec3_init(angel_pos.x + shz_fmaf(shz_sinf(t * 0.9f), 0.8f, -1.2f),
                                angel_pos.y + shz_fmaf(shz_cosf(t * 0.7f), 0.4f, 0.9f),
                                angel_pos.z - 8.6f);
        cam_tgt = shz_vec3_init(shz_fmaf(angel_pos.x, 0.6f, 0.5f),
                                angel_pos.y + 0.35f,
                                angel_pos.z + 10.0f);
    } else {
        const float u = (prog - FINALE_START) * FINALE_INV_SPAN;

        cam_pos = shz_vec3_init(angel_pos.x + shz_fmaf(u, 3.6f, -2.2f),
                                angel_pos.y + shz_fmaf(u, 2.0f, -0.3f),
                                angel_pos.z + shz_fmaf(u, 1.2f, -9.2f));
        cam_tgt = shz_vec3_init(2.8f * u, shz_fmaf(u, 1.2f, 0.8f), 16.0f);
    }
    build_cam(&fb->cam, cam_pos, cam_tgt, CAM_FOCAL);
    load_view(&fb->cam);

    fb->sun_sx = shz_fmaf(shz_sinf(t * 0.3f), 12.0f, 108.0f);
    fb->sun_sy = shz_fmaf(shz_cosf(t * 0.25f), 8.0f, 78.0f);
    push_disc(fb, fb->sun_sx, fb->sun_sy, 68.0f, 0xd8fff4b8u);
    push_disc(fb, fb->sun_sx, fb->sun_sy, 36.0f, 0xfffffff0u);

    fb->rift_sx = shz_fmaf(shz_cosf(t * 0.4f), 16.0f, 335.0f);
    fb->rift_sy = shz_fmaf(shz_sinf(t * 0.35f), 8.0f, 68.0f);
    push_disc(fb, fb->rift_sx, fb->rift_sy, 44.0f, 0x90e01868u);

    emit_ruins_citadel(fb, &fb->cam, t);

    for (i = 0u; i < NUM_DEMONS; i++) {
        const float ph = (float)i * 2.1f;
        const float dx = demon_x(i, t);
        const float dy = shz_fmaf(shz_sinf(shz_fmaf(t, 1.6f, ph)), 0.7f, 2.6f) +
                         ((i == 0u) ? 0.5f : 1.1f);
        const float dz = shz_fmaf((float)i, 4.2f, 17.5f);
        const shz_vec3_t dpos = shz_vec3_init(dx, dy, dz);
        float sx;
        float sy;
        float iw;

        emit_demon(fb, &fb->cam, dpos, t, ph, (i == 0u) ? 1.18f : 0.92f);

        if (i == 0u && proj_pt(dpos, &sx, &sy, &iw)) {
            fb->lock_on = true;
            fb->lock_sx = sx;
            fb->lock_sy = sy;
            fb->lock_sz = shz_clampf(2.1f * fb->cam.focal * iw, 20.0f, 44.0f);

            {
                const float frac = shz_fmaf(shz_sinf(t * 2.6f), 0.5f, 0.5f);
                const shz_vec3_t orb_p = shz_vec3_lerp(dpos, angel_pos, frac);
                float ox;
                float oy;
                float oiw;

                if (proj_pt(orb_p, &ox, &oy, &oiw)) {
                    push_disc(fb, ox, oy, shz_clampf(0.85f * fb->cam.focal * oiw, 6.0f, 20.0f),
                              0xe0ff2450u);
                    push_tr_quad_2d(fb, ox - 5.0f, oy - 5.0f, ox + 5.0f, oy + 5.0f,
                                    oiw + 0.02f, 0xffffe8f0u, 0xffff2050u);
                }
            }
            {
                uint32_t sp;

                for (sp = 0u; sp < 2u; sp++) {
                    const float raw_p = shz_fmaf(t, 2.4f, (float)sp * 0.45f);
                    const float p0 = shz_fractf(raw_p);
                    const float p1 = shz_saturatef(p0 + 0.24f);
                    const shz_vec3_t s_a = shz_vec3_add(angel_pos,
                        shz_vec3_init((sp == 0u ? -0.4f : 0.4f), 0.2f, 1.4f));
                    const shz_vec3_t pa = shz_vec3_lerp(s_a, dpos, p0);
                    const shz_vec3_t pb = shz_vec3_lerp(s_a, dpos, p1);
                    float ax;
                    float ay;
                    float aiw;
                    float bx;
                    float by;
                    float biw;

                    if (proj_pt(pa, &ax, &ay, &aiw) && proj_pt(pb, &bx, &by, &biw)) {
                        push_tr_tri(fb, ax - 3.5f, ay, aiw, 0x30ffca40u,
                                    ax + 3.5f, ay, aiw, 0x30ffca40u,
                                    bx, by, biw, 0xfffffff0u);
                        push_disc(fb, bx, by, 12.0f, 0xb0ffea68u);
                    }
                }
            }
        }
    }

    emit_angel_warrior(fb, &fb->cam, angel_pos, bank, pitch, t, swing_ang);

    for (i = 0u; i < NUM_FEATHERS; i++) {
        const float fi = (float)i;
        const float fz = shz_wrapf(shz_fmaf(fi, 1.9f, 2.0f - t * 6.2f), 0.8f, 18.8f);
        const float fx = shz_sinf(shz_fmaf(fi, 3.1f, t * 0.7f)) * 6.2f;
        const float fy = shz_cosf(shz_fmaf(fi, 2.4f, t * 0.8f)) * 3.0f;

        proj_set(i, shz_vec3_init(fx, fy, fz));
    }
    proj_run(NUM_FEATHERS);
    for (i = 0u; i < NUM_FEATHERS; i++) {
        if (proj_ok(i)) {
            const float sx = proj_out[i][PROJ_OUT_SX];
            const float sy = proj_out[i][PROJ_OUT_SY];
            const float iw = proj_out[i][PROJ_OUT_IW];
            const float sz = shz_clampf(0.22f * fb->cam.focal * iw, 2.5f, 8.0f);

            push_tr_tri(fb, sx - sz, sy - sz * 0.3f, iw, 0xd8fffcf2u,
                        sx + sz, sy + sz * 0.2f, iw, 0xa0dceeffu,
                        sx + sz * 0.2f, sy - sz * 0.6f, iw, 0xf0ffffffu);
        }
    }
}

/*
 * Colour for a cloud slice: alpha a (0..255), with white tinted towards sky blue as fog_t
 * goes from 0 to 1.
 */
static inline uint32_t scale_slice_argb(uint32_t a, float fog_t) {
    const uint32_t r = (uint32_t)shz_lerpf(255.0f, 168.0f, fog_t);
    const uint32_t g = (uint32_t)shz_lerpf(255.0f, 206.0f, fog_t);
    const uint32_t b = (uint32_t)shz_lerpf(255.0f, 250.0f, fog_t);

    return (a << 24) | (r << 16) | (g << 8) | b;
}

/*
 * Draw the sky as three colour bands over a w by h area: top to middle, middle to the
 * horizon at row horiz_y, and horizon to the bottom.
 */
static void draw_sky_gradient(float w, float h, float horiz_y) {
    const float mid_y = h * (175.0f / SCR_H);
    uint32_t sq = sh4der_sqsend_begin();

    sq = sh4der_sqsend_hdr(sq, &hdr_col_op);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, 0.0f,    0.01f, 0.0f, 0.0f, COL_SKY_TOP);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     w,    0.0f,    0.01f, 0.0f, 0.0f, COL_SKY_TOP);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, mid_y,   0.01f, 0.0f, 0.0f, COL_SKY_MID);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, w,    mid_y,   0.01f, 0.0f, 0.0f, COL_SKY_MID);

    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, mid_y,   0.01f, 0.0f, 0.0f, COL_SKY_MID);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     w,    mid_y,   0.01f, 0.0f, 0.0f, COL_SKY_MID);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, horiz_y, 0.01f, 0.0f, 0.0f, COL_SKY_HOR);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, w,    horiz_y, 0.01f, 0.0f, 0.0f, COL_SKY_HOR);

    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, horiz_y, 0.01f, 0.0f, 0.0f, COL_SKY_HOR);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     w,    horiz_y, 0.01f, 0.0f, 0.0f, COL_SKY_HOR);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, h,       0.01f, 0.0f, 0.0f, COL_SEA_BOT);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, w,    h,       0.01f, 0.0f, 0.0f, COL_SEA_BOT);
    sh4der_sqsend_end(sq);
}

/*
 * Draw one cloud slice over the whole w by h target. rd and inv_rdz are the view rays of
 * the four corners, and dz_plane is the distance to the slice. The texture coordinates are
 * where each corner ray meets the slice.
 */
static void emit_vol_slice_quad(const pvr_poly_hdr_t *hdr,
                                float w,
                                float h,
                                const shz_vec3_t cam_pos,
                                float wind_x,
                                const shz_vec3_t rd[4],
                                const float inv_rdz[4],
                                float dz_plane,
                                uint32_t argb) {
    float u[4];
    float v[4];
    float it[4];
    uint32_t c;
    uint32_t sq;

    for (c = 0u; c < 4u; c++) {
        const float t_hit = dz_plane * inv_rdz[c];
        const float hx = shz_fmaf(rd[c].x, t_hit, cam_pos.x + wind_x);
        const float hy = shz_fmaf(rd[c].y, t_hit, cam_pos.y);

        u[c] = hx * VOL_INV_SPAN_X;
        v[c] = (VOL_Y_MAX - hy) * VOL_INV_SPAN_Y;
        it[c] = shz_invf(t_hit);
    }

    sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, hdr);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, 0.0f, it[0], u[0], v[0], argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     w,    0.0f, it[1], u[1], v[1], argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, h,    it[2], u[2], v[2], argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, w,    h,    it[3], u[3], v[3], argb);
    sh4der_sqsend_end(sq);
}

/*
 * Work out the view ray through each screen corner (top-left, top-right, bottom-left,
 * bottom-right) and one over its forward part.
 */
static void build_corner_rays(const cam_basis_t *cam, shz_vec3_t rd[4], float inv_rdz[4]) {
    const float inv_f = shz_invf(cam->focal);
    const float nx = HALF_W * inv_f;
    const float ny = HALF_H * inv_f;
    uint32_t c;

    rd[0] = shz_vec3_add(cam->fwd,
                         shz_vec3_add(shz_vec3_scale(cam->right, -nx),
                                      shz_vec3_scale(cam->up, ny)));
    rd[1] = shz_vec3_add(cam->fwd,
                         shz_vec3_add(shz_vec3_scale(cam->right, nx),
                                      shz_vec3_scale(cam->up, ny)));
    rd[2] = shz_vec3_add(cam->fwd,
                         shz_vec3_add(shz_vec3_scale(cam->right, -nx),
                                      shz_vec3_scale(cam->up, -ny)));
    rd[3] = shz_vec3_add(cam->fwd,
                         shz_vec3_add(shz_vec3_scale(cam->right, nx),
                                      shz_vec3_scale(cam->up, -ny)));
    for (c = 0u; c < 4u; c++) {
        inv_rdz[c] = shz_invf(shz_fmaxf(rd[c].z, RAY_MIN_Z));
    }
}

/*
 * Send a filled oval as DISC_RIM triangles around its centre, two triangles to a strip of
 * four vertices: rim, centre, next rim, the rim after. The colour runs from c_mid at the
 * centre to c_edge at the rim. The header must already be in the store queues.
 */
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

/*
 * Set when a render-to-texture pass did not end cleanly. Nothing more is rendered and the
 * program goes to its shutdown.
 */
static bool rtt_fatal;

/*
 * End a render-to-texture pass. If the chip did not finish it, or the tile tables were not
 * put back, say so the first time, naming the pass, and set rtt_fatal.
 */
static void end_rtt_pass(hacc_rtt_pass_t *pass,
                         const char *name,
                         uint32_t *cpu_us,
                         uint32_t *gpu_us) {
    const char *why = "tile table";

    if (hacc_rtt_end(&g_cut, pass, cpu_us, gpu_us)) {
        return;
    }
    if (pass->fault == HACC_RTT_FAULT_WAIT) {
        why = "chip wait";
    }
    if (!rtt_fatal) {
        printf("heavenly_warrior: pass %s FAILED (%s), shutting down\n", name, why);
    }
    rtt_fatal = true;
}

/* Render-to-texture passes skipped so far because the tile area could not be cut. */
static uint32_t rtt_refused;

/* Count a pass that hacc_rtt_begin refused, and say so the first time it happens. */
static void note_rtt_refused(void) {
    if (rtt_refused == 0u) {
        printf("hacc_heavenly_warrior: tile cut refused, render-to-texture pass skipped\n");
    }
    rtt_refused++;
}

/*
 * Draw the far clouds into the small off-screen backdrop picture: the sky first, then
 * VOL_BG_STEPS cloud slices from far to near. Each slice stays at a fixed place in the world,
 * so the camera flies through the clouds. Adds the pass's CPU and GPU time to the counters.
 */
static void render_vol_raymarch_pass(const frame_buf_t *fb, uint32_t *cpu_us, uint32_t *gpu_us) {
    hacc_rtt_pass_t pass;
    shz_vec3_t rd[4];
    float inv_rdz[4];
    const float z_base = shz_floorf(fb->fly_z * VOL_INV_STEP_DZ) * VOL_STEP_DZ;
    const float ray_hy = fb->sea_horiz_y * (RAY_VIEW_H / SCR_H);
    int32_t step;
    uint32_t sq;

    if (rtt_fatal) {
        return;
    }
    build_corner_rays(&fb->cam, rd, inv_rdz);

    if (!hacc_rtt_begin(&g_cut, &pass, vr_vol_ray.tex, RAY_TEX_W, RAY_TEX_H, RAY_TEX_W,
                        RAY_TW, RAY_TH)) {
        note_rtt_refused();
        hacc_rtt_end(&g_cut, &pass, cpu_us, gpu_us);
        return;
    }

    pvr_list_begin(PVR_LIST_OP_POLY);
    draw_sky_gradient(RAY_VIEW_W, RAY_VIEW_H, ray_hy);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    for (step = (int32_t)VOL_BG_STEPS - 1; step >= 0; step--) {
        const float z_world = shz_fmaf((float)(step + 16), VOL_STEP_DZ, z_base);
        const float dz_plane = z_world - fb->fly_z;
        const uint32_t slice_idx =
            ((uint32_t)(int32_t)shz_floorf(z_world * VOL_SLICES_PER_Z)) & (VOL_D - 1u);
        const float fade_near = shz_smoothstepf(dz_plane, 27.0f, 34.0f);
        const float fade_far = 1.0f - shz_smoothstepf(dz_plane, 44.0f, 54.0f);
        const float fog_t = shz_smoothstepf(dz_plane, 28.0f, 52.0f) * 0.42f;
        const uint32_t a = (uint32_t)(shz_saturatef(fade_near * fade_far) * 255.0f);

        if (a > 2u) {
            emit_vol_slice_quad(&hdr_vol_slice_rtt[slice_idx], RAY_VIEW_W, RAY_VIEW_H,
                                fb->cam.pos, fb->wind_x, rd, inv_rdz, dz_plane,
                                scale_slice_argb(a, fog_t));
        }
    }

    /* Add a soft glow around the sun, so clouds in front of it look lit from behind. */
    sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, &hdr_col_add);
    sq = send_disc_fan(sq, fb->sun_sx * (RAY_VIEW_W / SCR_W), fb->sun_sy * (RAY_VIEW_H / SCR_H),
                       18.0f, 18.0f, 2.0f, 0x38fff0c0u, 0x00ffaa40u);
    sh4der_sqsend_end(sq);
    pvr_list_finish();

    end_rtt_pass(&pass, "cloud backdrop", cpu_us, gpu_us);
}

/*
 * Draw one cloud slice in the world as a band across the screen, between screen rows y0 and
 * y3. The band is fully see-through at y0 and y3 and reaches alpha a_max between y1 and y2.
 * It is depth-tested, so scenery in front of the slice hides it.
 */
static void emit_vol_slice_band(const pvr_poly_hdr_t *hdr,
                                float y0,
                                float y1,
                                float y2,
                                float y3,
                                const cam_basis_t *cam,
                                float wind_x,
                                float dz_plane,
                                float y_bias,
                                uint32_t rgb_tint,
                                uint32_t a_max) {
    const float ys[4] = { y0, y1, y2, y3 };
    const uint32_t rgb = rgb_tint & 0x00ffffffu;
    const uint32_t c_on = (a_max << 24) | rgb;
    const uint32_t cols[4] = { rgb, c_on, c_on, rgb };
    const float inv_f = shz_invf(cam->focal);
    const float nx = HALF_W * inv_f;
    const shz_vec3_t r_nx = shz_vec3_scale(cam->right, nx);
    uint32_t sq = sh4der_sqsend_begin();
    uint32_t row;

    sq = sh4der_sqsend_hdr(sq, hdr);
    for (row = 0u; row < 4u; row++) {
        const float ny = (HALF_H - ys[row]) * inv_f;
        const shz_vec3_t base = shz_vec3_add(cam->fwd, shz_vec3_scale(cam->up, ny));
        const shz_vec3_t rd_l = shz_vec3_sub(base, r_nx);
        const shz_vec3_t rd_r = shz_vec3_add(base, r_nx);
        const float t_l = dz_plane * shz_invf(shz_fmaxf(rd_l.z, RAY_MIN_Z));
        const float t_r = dz_plane * shz_invf(shz_fmaxf(rd_r.z, RAY_MIN_Z));
        const float u_l = shz_fmaf(rd_l.x, t_l, cam->pos.x + wind_x) * VOL_INV_SPAN_X;
        const float v_l = (VOL_Y_MAX - (shz_fmaf(rd_l.y, t_l, cam->pos.y) + y_bias)) *
                          VOL_INV_SPAN_Y;
        const float u_r = shz_fmaf(rd_r.x, t_r, cam->pos.x + wind_x) * VOL_INV_SPAN_X;
        const float v_r = (VOL_Y_MAX - (shz_fmaf(rd_r.y, t_r, cam->pos.y) + y_bias)) *
                          VOL_INV_SPAN_Y;
        const uint32_t eol = (row == 3u) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;

        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, 0.0f,  ys[row], shz_invf(t_l),
                               u_l, v_l, cols[row]);
        sq = sh4der_sqsend_vtx(sq, eol,            SCR_W, ys[row], shz_invf(t_r),
                               u_r, v_r, cols[row]);
    }
    sh4der_sqsend_end(sq);
}

/*
 * Draw the one cloud slice that sits in the middle of the world, between the citadel, the
 * pillars and the demons. It fades in and out with distance as the camera flies past.
 */
static void draw_vol_world_slices(const frame_buf_t *fb) {
    const float wrap_span = 16.0f;
    const float inv_wrap = 1.0f / 16.0f;
    const float z_base = shz_floorf(fb->fly_z * inv_wrap) * wrap_span;
    const float z_world = z_base + 34.0f;
    const float dz_mid = z_world - fb->fly_z;
    const uint32_t slice_idx =
        ((uint32_t)(int32_t)shz_floorf(z_world * VOL_SLICES_PER_Z)) & (VOL_D - 1u);
    const float fade = shz_smoothstepf(dz_mid, 18.0f, 20.5f) *
                       (1.0f - shz_smoothstepf(dz_mid, 31.5f, 34.0f));
    const uint32_t a_max = (uint32_t)(shz_saturatef(fade) * 245.0f);

    if (a_max > 2u) {
        emit_vol_slice_band(&hdr_vol_slice_fg[slice_idx],
                            135.0f, 185.0f, 335.0f, 385.0f,
                            &fb->cam, fb->wind_x, dz_mid, -2.2f, 0x00f6faffu, a_max);
    }
}

/*
 * Add the blurred glow on top of the picture once, over the one rectangle that covers every
 * glow disc. Drawing it once means overlapping discs are not brightened twice.
 */
static void draw_bloom_union(const frame_buf_t *fb) {
    float bx0 = SCR_W;
    float by0 = SCR_H;
    float bx1 = 0.0f;
    float by1 = 0.0f;
    uint32_t i;

    if (fb->disc_count == 0u) {
        return;
    }
    for (i = 0u; i < fb->disc_count; i++) {
        const bloom_disc_t *d = &fb->discs[i];
        const float pad = shz_clampf(d->r * 2.4f, 26.0f, 160.0f);
        const float x0 = shz_clampf(d->x - pad, 0.0f, SCR_W);
        const float y0 = shz_clampf(d->y - pad, 0.0f, SCR_H);
        const float x1 = shz_clampf(d->x + pad, 0.0f, SCR_W);
        const float y1 = shz_clampf(d->y + pad, 0.0f, SCR_H);

        bx0 = shz_fminf(bx0, x0);
        by0 = shz_fminf(by0, y0);
        bx1 = shz_fmaxf(bx1, x1);
        by1 = shz_fmaxf(by1, y1);
    }
    if (bx1 <= bx0 + 1.0f || by1 <= by0 + 1.0f) {
        return;
    }
    hacc_sq_rect(&hdr_bloom_comp, bx0, by0, bx1, by1, 900.0f,
                 bx0 * INV_SCR_W, by0 * INV_SCR_H, bx1 * INV_SCR_W, by1 * INV_SCR_H,
                 0xffd0c8c0u, 0xffd0c8c0u);
}

/*
 * Translucent sky effects: the dark rift in the sky, the glow of the sun, a lens flare and a
 * flickering bolt of lightning across the rift.
 */
static void draw_sky_fx_tr(const frame_buf_t *fb) {
    const float t = (float)fb->frame_idx * FRAME_DT;
    uint32_t sq;

    sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, &hdr_col_tr);
    sq = send_disc_fan(sq, fb->rift_sx, fb->rift_sy, 92.0f, 30.0f, 0.012f,
                       0xb85c0a42u, 0x00180418u);
    sq = send_disc_fan(sq, fb->rift_sx, fb->rift_sy, 40.0f, 14.0f, 0.013f,
                       0xe8ff2868u, 0x0028041cu);
    sh4der_sqsend_end(sq);

    sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, &hdr_col_add);
    sq = send_disc_fan(sq, fb->sun_sx, fb->sun_sy, 86.0f, 86.0f, 0.04f,
                       0xd0fff8d0u, 0x00ffaa40u);
    sq = send_disc_fan(sq, fb->sun_sx + 88.0f, fb->sun_sy + 64.0f, 24.0f, 24.0f, 0.045f,
                       0x2480d8ffu, 0x0080d8ffu);
    {
        const float lx = shz_fmaf(shz_sinf(t * 14.0f), 26.0f, fb->rift_sx);
        const float ly = shz_fmaf(shz_cosf(t * 11.0f), 3.0f, fb->rift_sy);

        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, fb->rift_sx - 64.0f, fb->rift_sy + 2.0f,
                               0.013f, 0.0f, 0.0f, 0xc8ff78b8u);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, lx, ly + 2.5f,
                               0.013f, 0.0f, 0.0f, 0xffffffffu);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, fb->rift_sx + 58.0f, fb->rift_sy - 2.0f,
                               0.013f, 0.0f, 0.0f, 0xc8ff78b8u);
    }
    sh4der_sqsend_end(sq);
}

/*
 * Draw the speed lines that streak outwards from the edge of the screen and, when a demon
 * is targeted, the four corner brackets around it.
 */
static void draw_reticle_and_speedlines(const frame_buf_t *fb) {
    const float t = (float)fb->frame_idx * FRAME_DT;
    uint32_t sq = sh4der_sqsend_begin();
    uint32_t streak = (fb->frame_idx * 9u) % SPEED_LINE_SPREAD;
    uint32_t i;

    sq = sh4der_sqsend_hdr(sq, &hdr_col_add);
    for (i = 0u; i < NUM_SPEED_LINES; i++) {
        const float a = shz_fmaf((float)i, SPEED_LINE_STEP,
                                 shz_sinf(shz_fmaf(t, 2.0f, (float)i)) * 0.04f);
        const shz_sincos_t sc = shz_sincosf(a);
        const float r0 = 248.0f + (float)streak;
        const float r1 = r0 + 124.0f;
        const float px = -sc.sin * 1.8f;
        const float py = sc.cos * 1.8f;

        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                               shz_fmaf(sc.cos, r0, HALF_W),
                               shz_fmaf(sc.sin * r0, 0.78f, HALF_H),
                               800.0f, 0.0f, 0.0f, 0x00ffffffu);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                               shz_fmaf(sc.cos, r1, HALF_W) - px,
                               shz_fmaf(sc.sin * r1, 0.78f, HALF_H) - py,
                               800.0f, 0.0f, 0.0f, 0x38ffffffu);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL,
                               shz_fmaf(sc.cos, r1, HALF_W) + px,
                               shz_fmaf(sc.sin * r1, 0.78f, HALF_H) + py,
                               800.0f, 0.0f, 0.0f, 0x38ffffffu);
        streak += SPEED_LINE_STRIDE;
        if (streak >= SPEED_LINE_SPREAD) {
            streak -= SPEED_LINE_SPREAD;
        }
    }

    if (fb->lock_on) {
        const float cx = fb->lock_sx;
        const float cy = fb->lock_sy;
        const float s = shz_fmaf(shz_sinf(t * 9.0f), 2.5f, fb->lock_sz);
        const float l = 9.0f;
        const float th = 2.0f;
        const uint32_t rc = 0xf0ffe660u;
        const float bx[4] = { cx - s, cx + s - l, cx - s, cx + s - l };
        const float by[4] = { cy - s, cy - s, cy + s - th, cy + s - th };
        const float vx[4] = { cx - s, cx + s - th, cx - s, cx + s - th };
        const float vy[4] = { cy - s, cy - s, cy + s - l, cy + s - l };

        for (i = 0u; i < 4u; i++) {
            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, bx[i], by[i], 850.0f, 0.0f, 0.0f, rc);
            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, bx[i] + l, by[i], 850.0f, 0.0f, 0.0f, rc);
            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, bx[i], by[i] + th, 850.0f, 0.0f, 0.0f, rc);
            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, bx[i] + l, by[i] + th,
                                   850.0f, 0.0f, 0.0f, rc);

            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, vx[i], vy[i], 850.0f, 0.0f, 0.0f, rc);
            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, vx[i] + th, vy[i], 850.0f, 0.0f, 0.0f, rc);
            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, vx[i], vy[i] + l, 850.0f, 0.0f, 0.0f, rc);
            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, vx[i] + th, vy[i] + l,
                                   850.0f, 0.0f, 0.0f, rc);
        }
    }
    sh4der_sqsend_end(sq);
}

/* Fill the table of points on a circle that every disc and fan is drawn from. */
static void init_rim(void) {
    const float step = DEMO_TAU * shz_invf((float)DISC_RIM);
    uint32_t i;

    for (i = 0u; i <= DISC_RIM; i++) {
        const shz_sincos_t sc = shz_sincosf((float)i * step);

        rim_cos[i] = sc.cos;
        rim_sin[i] = sc.sin;
    }
}

/*
 * Bake the cloud density block and upload its VOL_D lit slices to video memory. Runs once
 * at start-up and prints how long it took.
 */
static void bake_volume_clouds(void) {
    const uint64_t t0 = timer_us_gettime64();
    uint32_t iz;

    hacc_fx_vol_cloud_bake_dens3d(vol_dens, VOL_W, VOL_H, VOL_D);
    for (iz = 0u; iz < VOL_D; iz++) {
        const pvr_ptr_t dst = (pvr_ptr_t)((uint8_t *)vram_vol_slices +
                                          iz * VOL_SLICE_BYTES);

        hacc_fx_vol_cloud_bake_slice_argb4444(vol_dens, VOL_W, VOL_H, VOL_D, iz,
                                              VOL_LIGHT_X, VOL_LIGHT_Y, VOL_LIGHT_Z,
                                              vol_slice_ram);
        pvr_txr_load(vol_slice_ram, dst, VOL_SLICE_BYTES);
    }
    printf("HEAVENLY VOL BAKE: %ux%ux%u baked in %lu ms\n",
           (unsigned)VOL_W, (unsigned)VOL_H, (unsigned)VOL_D,
           (unsigned long)((timer_us_gettime64() - t0) / 1000u));
}

/* Build every polygon header the demo draws with. Runs once at start-up. */
static void compile_headers(void) {
    pvr_poly_cxt_t cxt;
    uint32_t k;

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
    cxt.depth.write = PVR_DEPTHWRITE_ENABLE;
    pvr_poly_compile(&hdr_col_op, &cxt);

    /* Shaded faces and ink: one colour a triangle, taken from a vertex, in long strips. */
    cxt.gen.shading = PVR_SHADE_FLAT;
    pvr_poly_compile(&hdr_geom_op, &cxt);
    sh4der_dense_strip6(&hdr_geom_op);

    hacc_outline_compile_hdr(&hdr_outline_cw);

    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_SRCALPHA;
    cxt.blend.dst = PVR_BLEND_INVSRCALPHA;
    pvr_poly_compile(&hdr_col_tr, &cxt);
    pvr_poly_compile(&hdr_geom_tr, &cxt);
    sh4der_dense_strip6(&hdr_geom_tr);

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
        const pvr_ptr_t tex = (pvr_ptr_t)((uint8_t *)vram_vol_slices +
                                          k * VOL_SLICE_BYTES);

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

    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY,
                     PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED,
                     (int)BLM_W, (int)BLM_H, vr_bloom_blur.tex, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ONE;
    pvr_poly_compile(&hdr_bloom_comp, &cxt);

    hacc_sampler_init(&samp_bloom_src, vr_bloom_src.tex,
                      PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED,
                      (int)BLM_W, (int)BLM_H, PVR_FILTER_BILINEAR, PVR_UVCLAMP_UV);
}

/*
 * Draw the glow discs into a small off-screen picture, then blur it into a second one with
 * five offset copies. Adds the CPU and GPU time of both passes to the counters.
 */
static void render_bloom_passes(const frame_buf_t *fb, uint32_t *cpu_us, uint32_t *gpu_us) {
    hacc_rtt_pass_t pass;
    uint32_t c = 0u;
    uint32_t g = 0u;
    uint32_t i;
    uint32_t sq;
    const float sx = (float)BLM_W * INV_SCR_W;
    const float sy = (float)BLM_H * INV_SCR_H;
    const float du = 2.0f / (float)BLM_W;
    const float dv = 2.0f / (float)BLM_H;

    if (rtt_fatal) {
        return;
    }
    if (!hacc_rtt_begin(&g_cut, &pass, vr_bloom_src.tex, BLM_W, BLM_H, BLM_W, BLM_TW, BLM_TH)) {
        note_rtt_refused();
        return;
    }
    pvr_list_begin(PVR_LIST_OP_POLY);
    sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, &hdr_col_op);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f, COL_BLACK);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, (float)BLM_W, 0.0f, 0.5f, 0.0f, 0.0f, COL_BLACK);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, 0.0f, (float)BLM_H, 0.5f, 0.0f, 0.0f, COL_BLACK);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, (float)BLM_W, (float)BLM_H,
                           0.5f, 0.0f, 0.0f, COL_BLACK);
    sh4der_sqsend_end(sq);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, &hdr_col_add);
    for (i = 0u; i < fb->disc_count; i++) {
        const bloom_disc_t *d = &fb->discs[i];
        const float r = shz_clampf(d->r * sx, 2.0f, 16.0f);

        sq = send_disc_fan(sq, d->x * sx, d->y * sy, r, r, 4.0f,
                           d->argb, d->argb & 0x00ffffffu);
    }
    sh4der_sqsend_end(sq);
    pvr_list_finish();
    end_rtt_pass(&pass, "glow source", &c, &g);
    *cpu_us += c;
    *gpu_us += g;
    if (rtt_fatal) {
        return;
    }

    c = 0u;
    g = 0u;
    if (!hacc_rtt_begin(&g_cut, &pass, vr_bloom_blur.tex, BLM_W, BLM_H, BLM_W, BLM_TW, BLM_TH)) {
        note_rtt_refused();
        return;
    }
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_math_sample_mod_op(&samp_bloom_src, (float)BLM_W, (float)BLM_H,
                            0.0f, 0.0f, 1.0f, 1.0f, 0xff404040u);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    hacc_sq_rect(&samp_bloom_src.hdr_mod_add_r0, 0.0f, 0.0f, (float)BLM_W, (float)BLM_H, 2.0f,
                 -du, -dv, 1.0f - du, 1.0f - dv, 0xff2c2c2cu, 0xff2c2c2cu);
    hacc_sq_rect(&samp_bloom_src.hdr_mod_add_r0, 0.0f, 0.0f, (float)BLM_W, (float)BLM_H, 3.0f,
                 du, -dv, 1.0f + du, 1.0f - dv, 0xff2c2c2cu, 0xff2c2c2cu);
    hacc_sq_rect(&samp_bloom_src.hdr_mod_add_r0, 0.0f, 0.0f, (float)BLM_W, (float)BLM_H, 4.0f,
                 -du, dv, 1.0f - du, 1.0f + dv, 0xff2c2c2cu, 0xff2c2c2cu);
    hacc_sq_rect(&samp_bloom_src.hdr_mod_add_r0, 0.0f, 0.0f, (float)BLM_W, (float)BLM_H, 5.0f,
                 du, dv, 1.0f + du, 1.0f + dv, 0xff2c2c2cu, 0xff2c2c2cu);
    pvr_list_finish();
    end_rtt_pass(&pass, "glow blur", &c, &g);
    *cpu_us += c;
    *gpu_us += g;
}

/* Send every strip in list. The header must already be in the store queues. */
static uint32_t send_strip_list(uint32_t sq, const strip_list_t *list) {
    uint32_t i;

    for (i = 0u; i < list->count; i++) {
        const vtx2d_t *v = &list->vtx[i];
        uint32_t cmd = PVR_CMD_VERTEX;

        if (list->end[i]) {
            cmd = PVR_CMD_VERTEX_EOL;
        }
        sq = sh4der_sqsend_vtx(sq, cmd, v->x, v->y, v->iw, 0.0f, 0.0f, v->col);
    }
    return sq;
}

/*
 * Send one frame to the screen: the backdrop, the opaque and translucent strips, the sky
 * effects, the glow and the HUD. With use_hacc false the plain sky is drawn in place of the
 * cloud backdrop and the cloud slice in the world is left out. cpu_us receives the time
 * spent before the HUD is drawn, so the HUD does not count as scene time; it may be NULL.
 */
static void submit_main_scene(const frame_buf_t *fb,
                              bool use_hacc,
                              bool draw_hud,
                              uint32_t *cpu_us) {
    const uint64_t t0 = timer_us_gettime64();
    uint64_t t1;
    uint32_t sq;

    if (rtt_fatal) {
        return;
    }
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    if (use_hacc) {
        hacc_sq_rect(&hdr_vol_bg_op, 0.0f, 0.0f, SCR_W, SCR_H, 0.01f,
                     0.0f, 0.0f, RAY_U_MAX, RAY_V_MAX, 0xffffffffu, 0xffffffffu);
    } else {
        draw_sky_gradient(SCR_W, SCR_H, fb->sea_horiz_y);
    }

    sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, &hdr_geom_op);
    sq = send_strip_list(sq, &fb->op);
    sh4der_sqsend_end(sq);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    draw_sky_fx_tr(fb);
    if (use_hacc) {
        draw_vol_world_slices(fb);
    }

    sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, &hdr_geom_tr);
    sq = send_strip_list(sq, &fb->tr);
    sh4der_sqsend_end(sq);

    draw_reticle_and_speedlines(fb);
    draw_bloom_union(fb);

    t1 = timer_us_gettime64();
    if (draw_hud) {
        hacc_hud_draw(&perf_hud, HUD_Z);
    }
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    if (cpu_us) {
        *cpu_us = (uint32_t)(t1 - t0);
    }
}

/*
 * Measure how much GPU time the HUD itself costs, by timing the same frame without and with
 * it, and tell the HUD to subtract that from the figure it shows.
 */
static void calibrate_hud_discount(void) {
    pvr_stats_t st;
    uint32_t g_off = 0u;
    uint32_t g_on = 0u;
    uint32_t c_vol = 0u;
    uint32_t g_vol = 0u;
    uint32_t c_blm = 0u;
    uint32_t g_blm = 0u;
    uint32_t hud_gpu_us = 0u;
    uint32_t i;

    sim_frame(&frame_buf[0], CAL_SIM_FRAME);
    render_vol_raymarch_pass(&frame_buf[0], &c_vol, &g_vol);
    render_bloom_passes(&frame_buf[0], &c_blm, &g_blm);
    for (i = 0u; i < CAL_FRAMES; i++) {
        submit_main_scene(&frame_buf[0], true, false, NULL);
        sh4der_pvrx_wait_idle();
        if (i >= CAL_WARMUP_FRAMES && pvr_get_stats(&st) == 0) {
            g_off += (uint32_t)(st.rnd_last_time / 1000u);
        }
    }
    for (i = 0u; i < CAL_FRAMES; i++) {
        submit_main_scene(&frame_buf[0], true, true, NULL);
        sh4der_pvrx_wait_idle();
        if (i >= CAL_WARMUP_FRAMES && pvr_get_stats(&st) == 0) {
            g_on += (uint32_t)(st.rnd_last_time / 1000u);
        }
    }
    g_off /= (CAL_FRAMES - CAL_WARMUP_FRAMES);
    g_on /= (CAL_FRAMES - CAL_WARMUP_FRAMES);
    if (g_on > g_off) {
        hud_gpu_us = g_on - g_off;
    }
    hacc_hud_set_gpu_discount(&perf_hud, hud_gpu_us);
    printf("HEAVENLY CAL: vol_ray=%luus bloom=%luus main_nohud=%luus main_hud=%luus "
           "hud_disc=%luus\n",
           (unsigned long)g_vol, (unsigned long)g_blm,
           (unsigned long)g_off, (unsigned long)g_on,
           (unsigned long)hud_gpu_us);
}

#ifdef HACC_NETSHOT_PREFIX
/*
 * Render frame fidx and save a screenshot under name. The frames just before it are
 * simulated first, so the sword's light trail has its full length.
 */
static void snap_keyframe(uint32_t fidx, const char *name) {
    uint32_t c_pass = 0u;
    uint32_t g_pass = 0u;
    uint32_t c_main = 0u;
    uint32_t g_main = 0u;
    pvr_stats_t st;
    uint32_t k;

    ribbon_init = false;
    for (k = (fidx > SHOT_LEAD_FRAMES) ? (fidx - SHOT_LEAD_FRAMES) : 0u; k <= fidx; k++) {
        sim_frame(&frame_buf[0], k);
    }
    render_vol_raymarch_pass(&frame_buf[0], &c_pass, &g_pass);
    render_bloom_passes(&frame_buf[0], &c_pass, &g_pass);
    submit_main_scene(&frame_buf[0], true, true, &c_main);
    sh4der_pvrx_wait_idle();
    if (pvr_get_stats(&st) == 0) {
        g_main = (uint32_t)(st.rnd_last_time / 1000u);
    }
    {
        const uint32_t tot_g = g_pass + g_main;
        uint32_t fps10 = FPS_X10_AT_60;

        if (tot_g > FRAME_US_AT_60) {
            fps10 = US_PER_SEC_X10 / tot_g;
        }

        hacc_hud_sample(&perf_hud, timer_us_gettime64() + HACC_HUD_UPDATE_US,
                        c_pass + c_main, tot_g, fps10);
    }
    submit_main_scene(&frame_buf[0], true, true, NULL);
    sh4der_pvrx_wait_idle();
    submit_main_scene(&frame_buf[0], true, true, NULL);
    sh4der_pvrx_wait_idle();
    if (rtt_fatal) {
        return;
    }
    sh4der_netshot(name);
    printf("HEAVENLY SHOT: %s (frame %lu gpu=%lu us)\n",
           name, (unsigned long)fidx, (unsigned long)(g_pass + g_main));
}
#else
/*
 * Play the demo. While the graphics chip draws one frame, the next one is simulated into
 * the other frame buffer. A switches the cloud backdrop, START quits.
 */
static void run_demo(void) {
    uint32_t cur = 0u;
    uint32_t frame = 0u;
    bool use_hacc = true;
    uint32_t prev_btn = 0u;
    uint64_t t_start;
    uint64_t t_end;
    uint32_t wall_us;
    uint32_t fps_x10 = FPS_X10_AT_60;

    ribbon_init = false;
    sim_frame(&frame_buf[cur], 0u);
    t_start = timer_us_gettime64();

    while (frame < TOTAL_FRAMES) {
        const uint32_t next = cur ^ 1u;
        uint32_t c_pass = 0u;
        uint32_t g_pass = 0u;
        uint32_t c_main = 0u;
        uint32_t g_main = 0u;
        pvr_stats_t st;
        maple_device_t *pad = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);

        if (rtt_fatal) {
            break;
        }
        if (pad) {
            const cont_state_t *cs = (const cont_state_t *)maple_dev_status(pad);

            if (cs) {
                if (cs->buttons & CONT_START) {
                    break;
                }
                if ((cs->buttons & CONT_A) && !(prev_btn & CONT_A)) {
                    use_hacc = !use_hacc;
                }
                prev_btn = cs->buttons;
            }
        }

        if (use_hacc) {
            render_vol_raymarch_pass(&frame_buf[cur], &c_pass, &g_pass);
        }
        render_bloom_passes(&frame_buf[cur], &c_pass, &g_pass);

        submit_main_scene(&frame_buf[cur], use_hacc, true, &c_main);

        if (frame + 1u < TOTAL_FRAMES) {
            sim_frame(&frame_buf[next], frame + 1u);
        }
        sh4der_pvrx_wait_idle();
        if (pvr_get_stats(&st) == 0) {
            g_main = (uint32_t)(st.rnd_last_time / 1000u);
        }

        if ((frame & FPS_UPDATE_MASK) == FPS_UPDATE_MASK) {
            const uint32_t el = (uint32_t)(timer_us_gettime64() - t_start);

            if (el > 0u) {
                fps_x10 = (uint32_t)(((uint64_t)(frame + 1u) * US_PER_SEC_X10) / el);
            }
        }
        hacc_hud_sample(&perf_hud, timer_us_gettime64(),
                        c_pass + c_main, g_pass + g_main, fps_x10);
        cur = next;
        frame++;
    }

    t_end = timer_us_gettime64();
    wall_us = (uint32_t)(t_end - t_start);
    fps_x10 = 0u;
    if (wall_us > 0u) {
        fps_x10 = (uint32_t)(((uint64_t)frame * US_PER_SEC_X10) / wall_us);
    }
    printf("HEAVENLY LIVE: 640x480 frames=%lu wall_ms=%lu fps=%lu.%lu "
           "last_cpu_us=%lu last_gpu_us=%lu\n",
           (unsigned long)frame,
           (unsigned long)(wall_us / 1000u),
           (unsigned long)(fps_x10 / 10u),
           (unsigned long)(fps_x10 % 10u),
           (unsigned long)perf_hud.last_cpu_us,
           (unsigned long)perf_hud.last_gpu_us);
}
#endif

int main(void) {
    pvr_init_params_t params = {
        .opb_sizes = {
            PVR_BINSIZE_32, PVR_BINSIZE_0, PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_0
        },
        .vertex_buf_size = VBUF_BYTES,
        .dma_enabled = 0,
        .fsaa_enabled = 0,
        .autosort_disabled = 1,
        .opb_overflow_count = OPB_OVERFLOW,
        .vbuf_doublebuf_disabled = 0
    };
    sh4der_pvrx_ta_t ta_now;
    uint32_t i;

    sh4der_reset_install();
    if (pvr_init(&params) != 0) {
        printf("heavenly_warrior: pvr_init FAILED\n");
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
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
    if (!vram_vol_slices ||
        !hacc_vreg_alloc(&vr_vol_ray, RAY_TEX_W, RAY_TEX_H) ||
        !hacc_vreg_alloc(&vr_bloom_src, BLM_W, BLM_H) ||
        !hacc_vreg_alloc(&vr_bloom_blur, BLM_W, BLM_H) ||
        !hacc_hud_init(&perf_hud) ||
        g_cut.n < SH4DER_TILECUT_TABLES) {
        printf("heavenly_warrior: setup FAILED\n");
        goto cleanup;
    }

    init_rim();
    bake_volume_clouds();
    compile_headers();

    calibrate_hud_discount();

#ifdef HACC_NETSHOT_PREFIX
    snap_keyframe(140u, "act1_hero");
    snap_keyframe(560u, "act2_combat");
    snap_keyframe(980u, "act3_clouds");
#else
    run_demo();
#endif

cleanup:
    if (!rtt_fatal) {
        sh4der_tilecut_end(&g_cut);
    }
    sh4der_pvrx_wait_idle();
    sh4der_pvrx_ta_errors(&ta_now);
    printf("heavenly_warrior: ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", sh4der_pvrx_ta_opb_switches());

    hacc_hud_shutdown(&perf_hud);
    hacc_vreg_free(&vr_bloom_blur);
    hacc_vreg_free(&vr_bloom_src);
    hacc_vreg_free(&vr_vol_ray);
    if (vram_vol_slices) {
        pvr_mem_free(vram_vol_slices);
    }
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    printf("heavenly_warrior: clean exit\n");
    return 0;
}
