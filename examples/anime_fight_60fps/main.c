/*
 * HACC (Holly ACC2) - 20-second Locked 60 FPS Anime Fight Demo
 * Uses reusable HACC shaders (Volumetric Clouds + Cel-Ink + Bright Aura Bloom)
 * with parallel SH-4 simulation & skeleton projection during PVR2 Pass 3.
 *
 * File: examples/anime_fight_60fps/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <kos.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_tilecut.h"
#include "sh4der_sqsend.h"
#include "sh4der_dense.h"
#ifdef HACC_NETSHOT_PREFIX
#include "sh4der_netload.h"
#endif
#include "hacc/core/sq.h"
#include "hacc/core/pass.h"
#include "hacc/effects/volume/vol_cloud.h"
#include "hacc/effects/post/cel_ink.h"
#include "hacc/ui/perf_hud.h"
#include <sh4zam/shz_sh4zam.h>
#include <arch/timer.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define NOISE_SIDE          128u
#define NOISE_BYTES         (NOISE_SIDE * NOISE_SIDE * 2u)

#define CLOUD_TEX_SIDE      128u
#define CLOUD_W             96u
#define CLOUD_H             64u
#define CLOUD_PAD_H         66u
#define CLOUD_TW            3u
#define CLOUD_TH            3u
#define CLOUD_BYTES         (CLOUD_TEX_SIDE * (CLOUD_TEX_SIDE + 4u) * 2u)

#define RTT_TEX_W           256u
#define RTT_TEX_H           256u
#define RTT_W               192u
#define RTT_H               144u
#define RTT_PAD_H           146u
#define RTT_TW              6u
#define RTT_TH              5u
#define RTT_BYTES           (RTT_TEX_W * (RTT_TEX_H + 4u) * 2u)

#define SCR_W               640.0f
#define SCR_H               480.0f

#define U_SCENE_MAX         ((float)RTT_W / (float)RTT_TEX_W)
#define V_SCENE_MAX         ((float)RTT_H / (float)RTT_TEX_H)
#define U_DISP_0            (2.0f / (float)RTT_TEX_W)
#define V_DISP_0            (2.0f / (float)RTT_TEX_H)
#define U_DISP_1            ((float)(RTT_W - 2u) / (float)RTT_TEX_W)
#define V_DISP_1            ((float)(RTT_H - 2u) / (float)RTT_TEX_H)

#define U_CLD_0             (2.0f / (float)CLOUD_TEX_SIDE)
#define V_CLD_0             (2.0f / (float)CLOUD_TEX_SIDE)
#define U_CLD_1             ((float)(CLOUD_W - 2u) / (float)CLOUD_TEX_SIDE)
#define V_CLD_1             ((float)(CLOUD_H - 2u) / (float)CLOUD_TEX_SIDE)

#define CFG2_565_NODITHER   0x00000001u
#define SCREEN_TW           20u
#define SCREEN_TH           15u
#define TILECUT_TRIES       6u
#define VBUF_BYTES          (1024u * 1024u)
#define OPB_OVERFLOW        3

/* Ink line strength. One doubling is one layer cheaper than two, with lines half as dark. */
#define INK_GAIN            HACC_CEL_INK_GAIN_2X
/* The ink goes over the scene in one layer, not two, which saves one more layer. */
#define INK_MULTIPLY       HACC_CEL_INK_MULTIPLY_ONE_LAYER

#define CAL_FRAMES          16u
#define CAL_STILL_FRAME     138u
#define CAL_SIM_FIRST_FRAME 340u
#define TOTAL_FRAMES        1200u
#define FULL_WAIT_FRAMES    3u
#define FRAME_DT            (1.0f / 60.0f)
#define FPS_X10_AT_60       600u
#define US_PER_MS           1000u

/* The fight runs in five acts. Each constant is the first frame after its act. */
#define ACT_COUNT           5u
#define ACT1_END_FRAME      210u
#define ACT2_END_FRAME      510u
#define ACT3_END_FRAME      720u
#define ACT4_END_FRAME      930u

/* Act 1: the frame the two fists meet, and the frames its flash effects cover. */
#define CLASH_FRAME         135u
#define CLASH_BLOOM_FIRST   134u
#define CLASH_BLOOM_END     145u
#define CLASH_INVERT_FRAME  136u

/* Act 4: the frame the punch lands, the last inverted frame, and the end of camera shake. */
#define PUNCH_FRAME         771u
#define PUNCH_INVERT_LAST   772u
#define PUNCH_SHAKE_END     795u

#define BOX_CORNERS         8u
#define HAIR_SPIKES         5u
#define AURA_FLAMES         6u
#define RING_SEGMENTS       12u
#define CLOUD_BANKS         6u

/* Which pass a cloud quad is drawn in: the flat sea below, or the banks in front. */
#define CLOUD_LAYER_SEA     0u
#define CLOUD_LAYER_FG      1u

/*
 * Most primitives one frame can queue. A primitive is one triangle or one quad. A frame
 * queues about 184 opaque ones (two fighters) and at most about 130 translucent ones.
 */
#define MAX_OP_PRIMS        384u
#define MAX_TR_PRIMS        256u
#define MAX_CLOUD_QUADS     36u
#define NUM_SPARKS          48u
#define NUM_SPEED_LINES     24u

#define DEMO_TAU            6.28318530f
#define DEMO_PI             3.14159265f

/* Angle between neighbours in each ring of flames, ring segments and speed lines. */
#define AURA_STEP           (DEMO_TAU / (float)AURA_FLAMES)
#define RING_STEP           (DEMO_TAU / (float)RING_SEGMENTS)
#define SPEED_LINE_STEP     (DEMO_TAU / (float)NUM_SPEED_LINES)

/* Reciprocals of the act lengths in frames, so the frame loop multiplies and never divides. */
#define ACT1_INV_FRAMES     (1.0f / (float)ACT1_END_FRAME)
#define ACT3_INV_FRAMES     (1.0f / (float)(ACT3_END_FRAME - ACT2_END_FRAME))
#define ACT5_INV_FRAMES     (1.0f / (float)(TOTAL_FRAMES - ACT4_END_FRAME))

/* A world point closer to the camera than this is not drawn. */
#define NEAR_Z              0.35f

/* Depth value (1/w) of the speed lines, which puts them in front of the whole scene. */
#define SPEED_LINE_IW       25.0f

#define COL_WHITE           0xffffffffu
#define COL_BLACK           0xff000000u
#define COL_SKY_TOP         0xff0b1d4au
#define COL_SKY_MID         0xff184282u
#define COL_SKY_BOT         0xff285c9eu
#define COL_CLD_SKY_ADD     0xff040814u
#define COL_CLD_SUN         0xfffff2d8u
#define COL_CLD_TINT_SEA    0xffa8a49cu
#define COL_CLD_TINT_FG     0xffc8c4bcu
#define COL_HUD_BORDER      0xff00e8ffu
#define COL_HUD_TITLE       0xfffff040u
#define COL_HUD_TEXT        0xffffffffu
#define COL_HUD_ACT         0xff90f4ffu

/* Corners of the largest primitive, a quad. */
#define PRIM_MAX_VERTS      4u

/*
 * One projected primitive in one flat colour: a triangle (count 3) or a quad stored in
 * strip order (count 4). Each corner has screen x and y and 1/w for depth.
 */
typedef struct {
    float    x[PRIM_MAX_VERTS];
    float    y[PRIM_MAX_VERTS];
    float    iw[PRIM_MAX_VERTS];
    uint32_t col;
    uint32_t count;
} prim2d_t;

/* A world point after projection. ok is false when the point is too near to draw. */
typedef struct {
    float x;
    float y;
    float iw;
    bool  ok;
} proj_pt_t;

/* One projected cloud quad. depth_cmp is CLOUD_LAYER_SEA or CLOUD_LAYER_FG. */
typedef struct {
    float    x[4];
    float    y[4];
    float    iw[4];
    float    u[4];
    float    v[4];
    uint32_t col[4];
    uint8_t  depth_cmp;
} cloud_quad2d_t;

/* Everything one frame draws, built by the CPU while the chip renders the frame before. */
typedef struct {
    uint32_t       act;
    float          wind_u;
    float          wind_v;
    float          sun_du;
    float          sun_dv;
    uint32_t       bloom_thr;
    bool           impact_invert;
    uint32_t       sky_top;
    uint32_t       sky_bot;
    uint32_t       op_count;
    uint32_t       tr_count;
    uint32_t       cloud_count;
    prim2d_t       op_prims[MAX_OP_PRIMS];
    prim2d_t       tr_prims[MAX_TR_PRIMS];
    cloud_quad2d_t clouds[MAX_CLOUD_QUADS];
} frame_buf_t;

/* Camera position, its three axes, and the focal length in pixels. */
typedef struct {
    shz_vec3_t pos;
    shz_vec3_t right;
    shz_vec3_t up;
    shz_vec3_t fwd;
    float      focal;
} cam_basis_t;

/* Pose of one fighter: where the torso is and how far each limb is extended. */
typedef struct {
    shz_vec3_t pos;
    float      facing;
    float      lean;
    float      head_snap;
    float      punch_r;
    float      punch_l;
    float      kick_r;
    float      aura_amp;
    bool       is_hero;
} fighter_pose_t;

static uint16_t noise_ram[NOISE_SIDE * NOISE_SIDE] __attribute__((aligned(32)));
static frame_buf_t frame_buf[2];
static hacc_hud_t perf_hud;

static pvr_ptr_t tex_noise;
static pvr_ptr_t rtt_cloud;
static pvr_ptr_t rtt_scene;
static pvr_ptr_t rtt_post;

static sh4der_tilecut_t cut;
static hacc_fx_vol_cloud_t shdr_cloud;
static hacc_fx_cel_ink_t   shdr_cel;

static pvr_poly_hdr_t hdr_sky_op;
static pvr_poly_hdr_t hdr_geom_op;
static pvr_poly_hdr_t hdr_geom_tr;
static pvr_poly_hdr_t hdr_cloud_sea;
static pvr_poly_hdr_t hdr_cloud_fg;
static pvr_poly_hdr_t hdr_present_op;
static pvr_poly_hdr_t hdr_hud_op;

/* Turn a 0..1 value into 0..255, clamped at both ends. */
static uint32_t clamp_u8(float v) {
    return (uint32_t)(shz_saturatef(v) * 255.0f);
}

static uint32_t pack_argb(float a, float r, float g, float b) {
    const uint32_t ai = clamp_u8(a);
    const uint32_t ri = clamp_u8(r);
    const uint32_t gi = clamp_u8(g);
    const uint32_t bi = clamp_u8(b);

    return (ai << 24) | (ri << 16) | (gi << 8) | bi;
}

/* Multiply the red, green and blue of a packed colour by gain. Alpha becomes 255. */
static uint32_t scale_rgb(uint32_t base, float gain) {
    const float r = (float)((base >> 16) & 255u) * (1.0f / 255.0f) * gain;
    const float g = (float)((base >> 8) & 255u) * (1.0f / 255.0f) * gain;
    const float b = (float)(base & 255u) * (1.0f / 255.0f) * gain;

    return pack_argb(1.0f, r, g, b);
}

/* Ease t from 0 to 1 with a smooth start and end. t outside 0..1 is clamped. */
static float smooth_step(float t) {
    return shz_smoothstepf_safe(t, 0.0f, 1.0f);
}

/* Fill the tileable RGB565 noise texture the cloud shader scrolls. Runs once at load. */
static void build_noise_texture(void) {
    uint32_t y;
    uint32_t x;
    const float inv = DEMO_TAU / (float)NOISE_SIDE;

    for (y = 0u; y < NOISE_SIDE; y++) {
        const float fy = (float)y * inv;

        for (x = 0u; x < NOISE_SIDE; x++) {
            const float fx = (float)x * inv;
            const shz_sincos_t sx1 = shz_sincosf(fx);
            const shz_sincos_t sy1 = shz_sincosf(fy);
            const shz_sincos_t sx2 = shz_sincosf(fx * 2.0f + 1.1f);
            const shz_sincos_t sy2 = shz_sincosf(fy * 2.0f + 0.7f);
            const shz_sincos_t sxy = shz_sincosf(fx * 3.0f - fy * 2.0f);
            const shz_sincos_t syx = shz_sincosf(fy * 4.0f + fx * 2.0f + 1.9f);
            float v = 0.50f + 0.22f * sx1.sin * sy1.cos;
            uint32_t val;

            v += 0.14f * (sx2.cos + sy2.sin) * 0.5f;
            v += 0.10f * sxy.sin;
            v += 0.06f * syx.cos;
            val = clamp_u8(v);
            noise_ram[y * NOISE_SIDE + x] = (uint16_t)(((val >> 3) << 11) |
                                                       ((val >> 2) << 5) |
                                                       (val >> 3));
        }
    }
    pvr_txr_load(noise_ram, tex_noise, NOISE_BYTES);
}

/* Set up both shaders and compile every polygon header once at load. */
static void compile_all_headers(void) {
    pvr_poly_cxt_t cxt;
    const int fmt565 = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;

    hacc_fx_vol_cloud_init(&shdr_cloud, tex_noise, (int)NOISE_SIDE, (int)NOISE_SIDE);
    hacc_fx_cel_ink_init(&shdr_cel, rtt_scene, (int)RTT_TEX_W, (int)RTT_TEX_H);

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    pvr_poly_compile(&hdr_sky_op, &cxt);
    pvr_poly_compile(&hdr_hud_op, &cxt);

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.shading = PVR_SHADE_FLAT;
    cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
    cxt.depth.write = PVR_DEPTHWRITE_ENABLE;
    pvr_poly_compile(&hdr_geom_op, &cxt);
    sh4der_dense_strip6(&hdr_geom_op);

    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_SRCALPHA;
    cxt.blend.dst = PVR_BLEND_ONE;
    pvr_poly_compile(&hdr_geom_tr, &cxt);
    sh4der_dense_strip6(&hdr_geom_tr);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, fmt565,
                     (int)CLOUD_TEX_SIDE, (int)CLOUD_TEX_SIDE,
                     rtt_cloud, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    pvr_poly_compile(&hdr_cloud_sea, &cxt);

    cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
    pvr_poly_compile(&hdr_cloud_fg, &cxt);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, fmt565,
                     (int)RTT_TEX_W, (int)RTT_TEX_H,
                     rtt_post, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_compile(&hdr_present_op, &cxt);
}

/* Build the camera axes from a position, a look-at target and a roll angle in radians. */
static void build_cam_basis(cam_basis_t *cam, shz_vec3_t pos, shz_vec3_t target,
                            float roll, float focal) {
    const shz_vec3_t world_up = { .x = 0.0f, .y = 1.0f, .z = 0.0f };
    const shz_sincos_t sr = shz_sincosf(roll);
    shz_vec3_t r0;
    shz_vec3_t u0;

    cam->pos = pos;
    cam->focal = focal;
    cam->fwd = shz_vec3_normalize_safe(shz_vec3_sub(target, pos));
    r0 = shz_vec3_normalize_safe(shz_vec3_cross(cam->fwd, world_up));
    u0 = shz_vec3_cross(r0, cam->fwd);
    cam->right = shz_vec3_add(shz_vec3_scale(r0, sr.cos), shz_vec3_scale(u0, sr.sin));
    cam->up = shz_vec3_sub(shz_vec3_scale(u0, sr.cos), shz_vec3_scale(r0, sr.sin));
}

/*
 * Project a world point to render-target pixels. Returns false, and writes nothing, when the
 * point is closer than the near distance.
 */
static bool proj_vec(const cam_basis_t *cam, shz_vec3_t p,
                     float *sx, float *sy, float *iw) {
    const shz_vec3_t d = shz_vec3_sub(p, cam->pos);
    const float zc = shz_vec3_dot(d, cam->fwd);
    float inv_z;

    if (zc < NEAR_Z) {
        return false;
    }
    inv_z = shz_invf(zc);
    *sx = (float)RTT_W * 0.5f + shz_vec3_dot(d, cam->right) * cam->focal * inv_z;
    *sy = (float)RTT_H * 0.53f - shz_vec3_dot(d, cam->up) * cam->focal * inv_z;
    *iw = inv_z;
    return true;
}

/* Project a world point and keep the result together with whether it can be drawn. */
static proj_pt_t proj_corner(const cam_basis_t *cam, shz_vec3_t p) {
    proj_pt_t out = { 0.0f, 0.0f, 0.0f, false };

    out.ok = proj_vec(cam, p, &out.x, &out.y, &out.iw);
    return out;
}

/* Take the next free primitive of a list. Returns null when the list is full. */
static prim2d_t *next_prim(prim2d_t *arr, uint32_t *cnt, uint32_t cap) {
    prim2d_t *prim;

    if (*cnt >= cap) {
        return NULL;
    }
    prim = &arr[*cnt];
    (*cnt)++;
    return prim;
}

static void set_prim_corner(prim2d_t *prim, uint32_t slot, const proj_pt_t *pt) {
    prim->x[slot] = pt->x;
    prim->y[slot] = pt->y;
    prim->iw[slot] = pt->iw;
}

/* Append one triangle in one colour to a list. A full list drops it. */
static void push_tri(prim2d_t *arr, uint32_t *cnt, uint32_t cap,
                     const proj_pt_t *a, const proj_pt_t *b, const proj_pt_t *c,
                     uint32_t col) {
    prim2d_t *prim = next_prim(arr, cnt, cap);

    if (!prim) {
        return;
    }
    set_prim_corner(prim, 0u, a);
    set_prim_corner(prim, 1u, b);
    set_prim_corner(prim, 2u, c);
    prim->col = col;
    prim->count = 3u;
}

/*
 * Append the quad a, b, c, d (corners in order around its edge) to a list as one strip. The
 * strip order b, c, a, d gives the triangles (a, b, c) and (a, c, d) with their winding kept.
 * A full list drops it.
 */
static void push_quad(prim2d_t *arr, uint32_t *cnt, uint32_t cap,
                      const proj_pt_t *a, const proj_pt_t *b,
                      const proj_pt_t *c, const proj_pt_t *d,
                      uint32_t col) {
    prim2d_t *prim = next_prim(arr, cnt, cap);

    if (!prim) {
        return;
    }
    set_prim_corner(prim, 0u, b);
    set_prim_corner(prim, 1u, c);
    set_prim_corner(prim, 2u, a);
    set_prim_corner(prim, 3u, d);
    prim->col = col;
    prim->count = PRIM_MAX_VERTS;
}

/* Colour of an opaque face: base_col in one of three flat light bands from its normal. */
static uint32_t cel_face_colour(shz_vec3_t a, shz_vec3_t b, shz_vec3_t c, uint32_t base_col) {
    const shz_vec3_t n = shz_vec3_normalize_safe(
        shz_vec3_cross(shz_vec3_sub(b, a), shz_vec3_sub(c, a)));
    float ndl = n.x * 0.48f + n.y * 0.72f + n.z * 0.50f;
    float gain;

    if (ndl < 0.0f) {
        ndl = -ndl * 0.45f;
    }
    /* Three flat light bands: lit, mid and shadow. */
    if (ndl > 0.68f) {
        gain = 1.15f;
    } else if (ndl > 0.25f) {
        gain = 0.84f;
    } else {
        gain = 0.46f;
    }
    return scale_rgb(base_col, gain);
}

/*
 * Project one world triangle and queue it. An opaque triangle gets its flat light band from
 * its face normal. A translucent one (is_tr) is queued with tr_col unchanged. The triangle
 * is dropped when any corner is too near.
 */
static void emit_cel_tri(frame_buf_t *fb, const cam_basis_t *cam,
                         shz_vec3_t a, shz_vec3_t b, shz_vec3_t c,
                         uint32_t base_col, bool is_tr, uint32_t tr_col) {
    const proj_pt_t pa = proj_corner(cam, a);
    const proj_pt_t pb = proj_corner(cam, b);
    const proj_pt_t pc = proj_corner(cam, c);

    if (!pa.ok || !pb.ok || !pc.ok) {
        return;
    }
    if (is_tr) {
        push_tri(fb->tr_prims, &fb->tr_count, MAX_TR_PRIMS, &pa, &pb, &pc, tr_col);
        return;
    }
    push_tri(fb->op_prims, &fb->op_count, MAX_OP_PRIMS, &pa, &pb, &pc,
             cel_face_colour(a, b, c, base_col));
}

/*
 * Project the world quad a, b, c, d and queue it as one four-vertex strip. The quad is the
 * two triangles (a, b, c) and (a, c, d). When one corner is too near, the triangle that does
 * not use that corner is still queued by itself, and the other is dropped.
 */
static void emit_cel_quad(frame_buf_t *fb, const cam_basis_t *cam,
                          shz_vec3_t a, shz_vec3_t b, shz_vec3_t c, shz_vec3_t d,
                          uint32_t base_col, bool is_tr, uint32_t tr_col) {
    const proj_pt_t pa = proj_corner(cam, a);
    const proj_pt_t pb = proj_corner(cam, b);
    const proj_pt_t pc = proj_corner(cam, c);
    const proj_pt_t pd = proj_corner(cam, d);
    prim2d_t *arr = fb->op_prims;
    uint32_t *cnt = &fb->op_count;
    uint32_t cap = MAX_OP_PRIMS;
    uint32_t col = tr_col;

    if (!pa.ok || !pc.ok) {
        return;
    }
    if (!pb.ok && !pd.ok) {
        return;
    }
    if (is_tr) {
        arr = fb->tr_prims;
        cnt = &fb->tr_count;
        cap = MAX_TR_PRIMS;
    } else if (pb.ok) {
        col = cel_face_colour(a, b, c, base_col);
    } else {
        col = cel_face_colour(a, c, d, base_col);
    }
    if (pb.ok && pd.ok) {
        push_quad(arr, cnt, cap, &pa, &pb, &pc, &pd, col);
    } else if (pb.ok) {
        push_tri(arr, cnt, cap, &pa, &pb, &pc, col);
    } else {
        push_tri(arr, cnt, cap, &pa, &pc, &pd, col);
    }
}

/* Queue a box from its centre and three half-axes. The +ax face takes col_front. */
static void emit_box_3d(frame_buf_t *fb, const cam_basis_t *cam,
                        shz_vec3_t ctr, shz_vec3_t ax, shz_vec3_t ay, shz_vec3_t az,
                        uint32_t col_main, uint32_t col_front) {
    shz_vec3_t p[BOX_CORNERS];
    uint32_t i;

    for (i = 0u; i < BOX_CORNERS; i++) {
        const float sx = (i & 1u) ? 1.0f : -1.0f;
        const float sy = (i & 2u) ? 1.0f : -1.0f;
        const float sz = (i & 4u) ? 1.0f : -1.0f;
        shz_vec3_t v = shz_vec3_add(ctr, shz_vec3_scale(ax, sx));

        v = shz_vec3_add(v, shz_vec3_scale(ay, sy));
        v = shz_vec3_add(v, shz_vec3_scale(az, sz));
        p[i] = v;
    }
    emit_cel_quad(fb, cam, p[1], p[3], p[7], p[5], col_front, false, 0u);
    emit_cel_quad(fb, cam, p[0], p[4], p[6], p[2], col_main, false, 0u);
    emit_cel_quad(fb, cam, p[4], p[5], p[7], p[6], col_main, false, 0u);
    emit_cel_quad(fb, cam, p[0], p[2], p[3], p[1], col_main, false, 0u);
    emit_cel_quad(fb, cam, p[2], p[6], p[7], p[3], col_main, false, 0u);
    emit_cel_quad(fb, cam, p[0], p[1], p[5], p[4], col_main, false, 0u);
}

/* Queue a four-sided spike from a square base to a tip. */
static void emit_spike_cone(frame_buf_t *fb, const cam_basis_t *cam,
                            shz_vec3_t base, shz_vec3_t tip, float rad, uint32_t col) {
    const shz_vec3_t side = { .x = 0.0f, .y = 0.0f, .z = rad };
    const shz_vec3_t up_off = { .x = 0.0f, .y = rad * 0.7f, .z = 0.0f };
    const shz_vec3_t v0 = shz_vec3_add(base, side);
    const shz_vec3_t v1 = shz_vec3_sub(base, side);
    const shz_vec3_t v2 = shz_vec3_add(base, up_off);
    const shz_vec3_t v3 = shz_vec3_sub(base, up_off);

    emit_cel_tri(fb, cam, v0, v2, tip, col, false, 0u);
    emit_cel_tri(fb, cam, v2, v1, tip, col, false, 0u);
    emit_cel_tri(fb, cam, v1, v3, tip, col, false, 0u);
    emit_cel_tri(fb, cam, v3, v0, tip, col, false, 0u);
}

/* Queue the ring of translucent flame triangles around a fighter. */
static void emit_aura_flames(frame_buf_t *fb, const cam_basis_t *cam,
                             shz_vec3_t ctr, float scale, float phase,
                             uint32_t col_inner, uint32_t col_outer) {
    uint32_t k;

    for (k = 0u; k < AURA_FLAMES; k++) {
        const float th = phase + (float)k * AURA_STEP;
        const shz_sincos_t s = shz_sincosf(th);
        const shz_sincos_t sn = shz_sincosf(th + 0.55f);
        const shz_vec3_t b0 = {
            .x = ctr.x + s.cos * 0.24f * scale,
            .y = ctr.y - 0.35f * scale,
            .z = ctr.z + s.sin * 0.24f * scale
        };
        const shz_vec3_t b1 = {
            .x = ctr.x + sn.cos * 0.24f * scale,
            .y = ctr.y - 0.30f * scale,
            .z = ctr.z + sn.sin * 0.24f * scale
        };
        const shz_vec3_t tip = {
            .x = ctr.x + s.cos * 0.42f * scale,
            .y = ctr.y + (0.65f + 0.20f * sn.sin) * scale,
            .z = ctr.z + s.sin * 0.42f * scale
        };

        emit_cel_tri(fb, cam, b0, b1, tip, 0u, true, col_outer);
        emit_cel_tri(fb, cam, shz_vec3_lerp(b0, ctr, 0.4f),
                     shz_vec3_lerp(b1, ctr, 0.4f), tip, 0u, true, col_inner);
    }
}

/* Queue one fighter: torso, belt, head, hair, arms, legs and, when strong enough, aura. */
static void emit_fighter(frame_buf_t *fb, const cam_basis_t *cam,
                         const fighter_pose_t *fp, float time_s) {
    const shz_sincos_t sl = shz_sincosf(fp->lean);
    const shz_sincos_t sh = shz_sincosf(fp->head_snap);
    const float fx = fp->facing;
    const shz_vec3_t fwd = { .x = fx * sl.cos, .y = fx * sl.sin, .z = 0.0f };
    const shz_vec3_t upv = { .x = -fx * sl.sin, .y = sl.cos, .z = 0.0f };
    const shz_vec3_t rgt = { .x = 0.0f, .y = 0.0f, .z = fx };

    const uint32_t col_skin   = fp->is_hero ? 0xffffcaa0u : 0xffd8c2d8u;
    const uint32_t col_gi     = fp->is_hero ? 0xffff6a18u : 0xff28243cu;
    const uint32_t col_belt   = fp->is_hero ? 0xff1c48d8u : 0xffc81840u;
    const uint32_t col_hair   = fp->is_hero ? 0xffffe638u : 0xffd82058u;
    const uint32_t col_visor  = 0xff181018u;
    const uint32_t col_aura_i = fp->is_hero ? 0x40fff060u : 0x40ff5080u;
    const uint32_t col_aura_o = fp->is_hero ? 0x30ff9010u : 0x30b010d8u;

    const shz_vec3_t torso_c = fp->pos;
    const shz_vec3_t head_c = shz_vec3_add(torso_c, shz_vec3_scale(upv, 0.34f));
    const shz_vec3_t head_fwd = { .x = fx * sh.cos, .y = fx * sh.sin, .z = 0.0f };
    const shz_vec3_t head_up  = { .x = -fx * sh.sin, .y = sh.cos, .z = 0.0f };

    const shz_vec3_t r_sh = shz_vec3_add(shz_vec3_add(torso_c, shz_vec3_scale(upv, 0.14f)),
                                         shz_vec3_scale(rgt, 0.16f));
    const shz_vec3_t l_sh = shz_vec3_add(shz_vec3_add(torso_c, shz_vec3_scale(upv, 0.14f)),
                                         shz_vec3_scale(rgt, -0.16f));
    const shz_vec3_t r_fist = shz_vec3_add(r_sh, shz_vec3_scale(fwd, 0.16f + fp->punch_r));
    const shz_vec3_t l_fist = shz_vec3_add(l_sh, shz_vec3_scale(fwd, 0.14f + fp->punch_l));
    const shz_vec3_t r_hip  = shz_vec3_add(shz_vec3_add(torso_c, shz_vec3_scale(upv, -0.18f)),
                                           shz_vec3_scale(rgt, 0.10f));
    const shz_vec3_t l_hip  = shz_vec3_add(shz_vec3_add(torso_c, shz_vec3_scale(upv, -0.18f)),
                                           shz_vec3_scale(rgt, -0.10f));
    const shz_vec3_t r_foot = shz_vec3_add(
        shz_vec3_add(r_hip, shz_vec3_scale(upv, -0.34f + fp->kick_r * 0.28f)),
        shz_vec3_scale(fwd, fp->kick_r * 0.45f - 0.08f));
    const shz_vec3_t l_foot = shz_vec3_add(shz_vec3_add(l_hip, shz_vec3_scale(upv, -0.36f)),
                                           shz_vec3_scale(fwd, -0.15f));
    const float fist_sz = 0.068f + fp->punch_r * 0.055f;
    uint32_t k;

    /* Torso and belt */
    emit_box_3d(fb, cam, torso_c, shz_vec3_scale(fwd, 0.10f),
                shz_vec3_scale(upv, 0.18f), shz_vec3_scale(rgt, 0.14f),
                col_gi, col_gi);
    emit_box_3d(fb, cam, shz_vec3_add(torso_c, shz_vec3_scale(upv, -0.06f)),
                shz_vec3_scale(fwd, 0.108f), shz_vec3_scale(upv, 0.04f),
                shz_vec3_scale(rgt, 0.145f), col_belt, col_belt);

    /* Head, with a dark visor so the face reads clearly when the punch lands */
    emit_box_3d(fb, cam, head_c, shz_vec3_scale(head_fwd, 0.10f),
                shz_vec3_scale(head_up, 0.11f), shz_vec3_scale(rgt, 0.095f),
                col_skin, col_skin);
    emit_box_3d(fb, cam, shz_vec3_add(shz_vec3_add(head_c, shz_vec3_scale(head_fwd, 0.095f)),
                                      shz_vec3_scale(head_up, 0.025f)),
                shz_vec3_scale(head_fwd, 0.015f), shz_vec3_scale(head_up, 0.020f),
                shz_vec3_scale(rgt, 0.075f), col_visor, col_visor);

    /* Crown of hair spikes */
    for (k = 0u; k < HAIR_SPIKES; k++) {
        const float ao = ((float)k - 2.0f) * 0.055f;
        const shz_vec3_t hb = shz_vec3_add(head_c, shz_vec3_scale(head_up, 0.09f));
        shz_vec3_t tip = shz_vec3_add(head_c, shz_vec3_scale(head_up, 0.29f));

        tip = shz_vec3_add(tip, shz_vec3_scale(head_fwd, -0.14f + (float)(k & 1u) * 0.10f));
        tip = shz_vec3_add(tip, shz_vec3_scale(rgt, ao * 2.2f));
        emit_spike_cone(fb, cam, shz_vec3_add(hb, shz_vec3_scale(rgt, ao)), tip, 0.06f, col_hair);
    }

    /* Arms and fists */
    emit_box_3d(fb, cam, shz_vec3_lerp(r_sh, r_fist, 0.45f),
                shz_vec3_scale(fwd, 0.12f + fp->punch_r * 0.40f),
                shz_vec3_scale(upv, 0.050f), shz_vec3_scale(rgt, 0.050f),
                col_skin, col_skin);
    emit_box_3d(fb, cam, r_fist,
                shz_vec3_scale(fwd, fist_sz), shz_vec3_scale(upv, fist_sz),
                shz_vec3_scale(rgt, fist_sz), col_skin, col_skin);

    emit_box_3d(fb, cam, shz_vec3_lerp(l_sh, l_fist, 0.45f),
                shz_vec3_scale(fwd, 0.11f + fp->punch_l * 0.35f),
                shz_vec3_scale(upv, 0.048f), shz_vec3_scale(rgt, 0.048f),
                col_skin, col_skin);
    emit_box_3d(fb, cam, l_fist,
                shz_vec3_scale(fwd, 0.065f), shz_vec3_scale(upv, 0.065f),
                shz_vec3_scale(rgt, 0.065f), col_skin, col_skin);

    /* Legs and boots */
    emit_box_3d(fb, cam, shz_vec3_lerp(r_hip, r_foot, 0.5f),
                shz_vec3_scale(fwd, 0.07f + fp->kick_r * 0.18f),
                shz_vec3_scale(upv, 0.18f), shz_vec3_scale(rgt, 0.06f),
                col_gi, col_gi);
    emit_box_3d(fb, cam, r_foot,
                shz_vec3_scale(fwd, 0.085f), shz_vec3_scale(upv, 0.055f),
                shz_vec3_scale(rgt, 0.065f), col_belt, col_belt);

    emit_box_3d(fb, cam, shz_vec3_lerp(l_hip, l_foot, 0.5f),
                shz_vec3_scale(fwd, 0.07f), shz_vec3_scale(upv, 0.18f),
                shz_vec3_scale(rgt, 0.06f), col_gi, col_gi);
    emit_box_3d(fb, cam, l_foot,
                shz_vec3_scale(fwd, 0.085f), shz_vec3_scale(upv, 0.055f),
                shz_vec3_scale(rgt, 0.065f), col_belt, col_belt);

    if (fp->aura_amp > 0.05f) {
        emit_aura_flames(fb, cam, torso_c, fp->aura_amp, time_s * 12.0f, col_aura_i, col_aura_o);
    }
}

/* Queue a translucent ring that faces the camera, from radius r_in to r_out. */
static void emit_shockwave_ring(frame_buf_t *fb, const cam_basis_t *cam,
                                shz_vec3_t ctr, float r_in, float r_out,
                                float roll, uint32_t col) {
    uint32_t k;

    for (k = 0u; k < RING_SEGMENTS; k++) {
        const float a0 = (float)k * RING_STEP + roll;
        const float a1 = (float)(k + 1u) * RING_STEP + roll;
        const shz_sincos_t s0 = shz_sincosf(a0);
        const shz_sincos_t s1 = shz_sincosf(a1);
        const shz_vec3_t p0i = shz_vec3_add(ctr, shz_vec3_add(
            shz_vec3_scale(cam->right, s0.cos * r_in),
            shz_vec3_scale(cam->up, s0.sin * r_in)));
        const shz_vec3_t p0o = shz_vec3_add(ctr, shz_vec3_add(
            shz_vec3_scale(cam->right, s0.cos * r_out),
            shz_vec3_scale(cam->up, s0.sin * r_out)));
        const shz_vec3_t p1i = shz_vec3_add(ctr, shz_vec3_add(
            shz_vec3_scale(cam->right, s1.cos * r_in),
            shz_vec3_scale(cam->up, s1.sin * r_in)));
        const shz_vec3_t p1o = shz_vec3_add(ctr, shz_vec3_add(
            shz_vec3_scale(cam->right, s1.cos * r_out),
            shz_vec3_scale(cam->up, s1.sin * r_out)));

        emit_cel_quad(fb, cam, p0i, p0o, p1o, p1i, 0u, true, col);
    }
}

/* Queue the sparks that fly out from an impact. age is seconds since the impact. */
static void emit_sparks_burst(frame_buf_t *fb, const cam_basis_t *cam,
                              shz_vec3_t origin, float age, float spread,
                              uint32_t col) {
    uint32_t k;

    for (k = 0u; k < NUM_SPARKS; k++) {
        const float th = (float)k * 2.39996f;
        const float el = ((float)(k % 7u) - 3.0f) * 0.28f;
        const shz_sincos_t sth = shz_sincosf(th);
        const shz_sincos_t sel = shz_sincosf(el);
        const float spd = 1.8f + (float)(k % 5u) * 0.65f;
        const float d0 = age * spd * spread;
        const float d1 = d0 + 0.24f * spread;
        const shz_vec3_t dir = {
            .x = sel.cos * sth.cos,
            .y = sel.sin,
            .z = sel.cos * sth.sin
        };
        const shz_vec3_t p0 = shz_vec3_add(origin, shz_vec3_scale(dir, d0));
        const shz_vec3_t p1 = shz_vec3_add(origin, shz_vec3_scale(dir, d1));
        const shz_vec3_t side = shz_vec3_scale(cam->up, 0.045f);

        emit_cel_tri(fb, cam, p0, shz_vec3_add(p1, side), shz_vec3_sub(p1, side), 0u, true, col);
    }
}

/* Queue the screen-space streaks that radiate from the centre of the picture. */
static void emit_speed_lines(frame_buf_t *fb, float intensity, float spin) {
    uint32_t k;
    const float cx = (float)RTT_W * 0.5f;
    const float cy = (float)RTT_H * 0.5f;
    const uint32_t col = pack_argb(intensity * 0.55f, 1.0f, 0.96f, 0.78f);

    for (k = 0u; k < NUM_SPEED_LINES; k++) {
        const float a = spin + (float)k * SPEED_LINE_STEP;
        const shz_sincos_t s0 = shz_sincosf(a);
        const shz_sincos_t s1 = shz_sincosf(a + 0.024f);
        const float r_in = 36.0f + (float)(k & 3u) * 10.0f;
        const float r_out = 138.0f;
        const proj_pt_t inner = { cx + s0.cos * r_in, cy + s0.sin * r_in, SPEED_LINE_IW, true };
        const proj_pt_t outer0 = { cx + s0.cos * r_out, cy + s0.sin * r_out, SPEED_LINE_IW, true };
        const proj_pt_t outer1 = { cx + s1.cos * r_out, cy + s1.sin * r_out, SPEED_LINE_IW, true };

        push_tri(fb->tr_prims, &fb->tr_count, MAX_TR_PRIMS, &inner, &outer0, &outer1, col);
    }
}

/* Project one cloud quad and queue it. The quad is dropped if any corner is too near. */
static void push_cloud_quad(frame_buf_t *fb, const cam_basis_t *cam,
                            shz_vec3_t p0, shz_vec3_t p1, shz_vec3_t p2, shz_vec3_t p3,
                            float u0, float v0, float u1, float v1,
                            uint32_t c0, uint32_t c1, uint32_t c2, uint32_t c3,
                            uint8_t depth_cmp) {
    cloud_quad2d_t *q;
    float x0;
    float y0;
    float iw0;
    float x1;
    float y1;
    float iw1;
    float x2;
    float y2;
    float iw2;
    float x3;
    float y3;
    float iw3;

    if (fb->cloud_count >= MAX_CLOUD_QUADS) {
        return;
    }
    if (!proj_vec(cam, p0, &x0, &y0, &iw0)) {
        return;
    }
    if (!proj_vec(cam, p1, &x1, &y1, &iw1)) {
        return;
    }
    if (!proj_vec(cam, p2, &x2, &y2, &iw2)) {
        return;
    }
    if (!proj_vec(cam, p3, &x3, &y3, &iw3)) {
        return;
    }
    q = &fb->clouds[fb->cloud_count];
    fb->cloud_count++;
    q->x[0] = x0;
    q->y[0] = y0;
    q->iw[0] = iw0;
    q->x[1] = x1;
    q->y[1] = y1;
    q->iw[1] = iw1;
    q->x[2] = x2;
    q->y[2] = y2;
    q->iw[2] = iw2;
    q->x[3] = x3;
    q->y[3] = y3;
    q->iw[3] = iw3;

    q->u[0] = u0;
    q->v[0] = v0;
    q->u[1] = u1;
    q->v[1] = v0;
    q->u[2] = u0;
    q->v[2] = v1;
    q->u[3] = u1;
    q->v[3] = v1;
    q->col[0] = c0;
    q->col[1] = c1;
    q->col[2] = c2;
    q->col[3] = c3;
    q->depth_cmp = depth_cmp;
}

/* Queue the flat cloud sea under the arena and the six drifting cloud banks. */
static void emit_volumetric_clouds_3d(frame_buf_t *fb, const cam_basis_t *cam, float t_s) {
    /* Corners of the cloud sea grid below the arena */
    static const float sea_x[3] = { -16.0f, 0.0f, 16.0f };
    static const float sea_z[3] = { -12.0f, -2.0f, 8.0f };
    const float u_mid = 0.5f * (U_CLD_0 + U_CLD_1);
    const float v_mid = 0.5f * (V_CLD_0 + V_CLD_1);
    uint32_t ix;
    uint32_t iz;
    uint32_t b;

    for (iz = 0u; iz < 2u; iz++) {
        for (ix = 0u; ix < 2u; ix++) {
            const float y = -2.2f;
            const shz_vec3_t p0 = { .x = sea_x[ix],     .y = y, .z = sea_z[iz] };
            const shz_vec3_t p1 = { .x = sea_x[ix + 1], .y = y, .z = sea_z[iz] };
            const shz_vec3_t p2 = { .x = sea_x[ix],     .y = y, .z = sea_z[iz + 1] };
            const shz_vec3_t p3 = { .x = sea_x[ix + 1], .y = y, .z = sea_z[iz + 1] };

            push_cloud_quad(fb, cam, p0, p1, p2, p3,
                            U_CLD_0, V_CLD_0, U_CLD_1, V_CLD_1,
                            COL_CLD_TINT_SEA, COL_CLD_TINT_SEA,
                            COL_CLD_TINT_SEA, COL_CLD_TINT_SEA, CLOUD_LAYER_SEA);
        }
    }

    /* Drifting cloud banks. Each is four quads, bright at the centre and black at the rim. */
    for (b = 0u; b < CLOUD_BANKS; b++) {
        const shz_sincos_t sb = shz_sincosf(t_s * 0.35f + (float)b * 1.15f);
        const float cx = ((float)(b % 3u) - 1.0f) * 2.8f + sb.cos * 0.8f;
        const float cy = -0.7f + (float)(b / 3u) * 1.65f + sb.sin * 0.25f;
        const float cz = -3.8f + (float)b * 1.15f;
        const float half_w = 1.95f;
        const float half_h = 0.95f;
        const shz_vec3_t ctr = { .x = cx, .y = cy, .z = cz };
        const shz_vec3_t rx = shz_vec3_scale(cam->right, half_w);
        const shz_vec3_t ry = shz_vec3_scale(cam->up, half_h);
        const shz_vec3_t top_l = shz_vec3_sub(shz_vec3_add(ctr, ry), rx);
        const shz_vec3_t top_m = shz_vec3_add(ctr, ry);
        const shz_vec3_t top_r = shz_vec3_add(shz_vec3_add(ctr, ry), rx);
        const shz_vec3_t mid_l = shz_vec3_sub(ctr, rx);
        const shz_vec3_t mid_r = shz_vec3_add(ctr, rx);
        const shz_vec3_t bot_l = shz_vec3_sub(shz_vec3_sub(ctr, ry), rx);
        const shz_vec3_t bot_m = shz_vec3_sub(ctr, ry);
        const shz_vec3_t bot_r = shz_vec3_add(shz_vec3_sub(ctr, ry), rx);

        push_cloud_quad(fb, cam, top_l, top_m, mid_l, ctr,
                        U_CLD_0, V_CLD_0, u_mid, v_mid,
                        COL_BLACK, COL_BLACK, COL_BLACK, COL_CLD_TINT_FG, CLOUD_LAYER_FG);
        push_cloud_quad(fb, cam, top_m, top_r, ctr, mid_r,
                        u_mid, V_CLD_0, U_CLD_1, v_mid,
                        COL_BLACK, COL_BLACK, COL_CLD_TINT_FG, COL_BLACK, CLOUD_LAYER_FG);
        push_cloud_quad(fb, cam, mid_l, ctr, bot_l, bot_m,
                        U_CLD_0, v_mid, u_mid, V_CLD_1,
                        COL_BLACK, COL_CLD_TINT_FG, COL_BLACK, COL_BLACK, CLOUD_LAYER_FG);
        push_cloud_quad(fb, cam, ctr, mid_r, bot_m, bot_r,
                        u_mid, v_mid, U_CLD_1, V_CLD_1,
                        COL_CLD_TINT_FG, COL_BLACK, COL_BLACK, COL_BLACK, CLOUD_LAYER_FG);
    }
}

/*
 * Work out the fight for one frame number and fill fb with everything that frame draws.
 * The result depends only on frame_idx, so any frame can be built on its own.
 */
static void sim_and_build_frame(uint32_t frame_idx, frame_buf_t *fb) {
    const float t_s = (float)frame_idx * FRAME_DT;
    const float f = (float)frame_idx;
    cam_basis_t cam;
    shz_vec3_t cam_pos;
    shz_vec3_t cam_tgt;
    float cam_roll = 0.0f;
    float cam_focal = 152.0f;
    fighter_pose_t hero;
    fighter_pose_t rival;
    float impact_age = -1.0f;
    shz_vec3_t impact_pos = { .x = 0.0f, .y = 0.5f, .z = 0.0f };
    float speed_line_alpha = 0.0f;
    bool has_blast = false;
    shz_vec3_t blast_pos = { .x = 0.0f, .y = 0.0f, .z = 0.0f };
    float blast_spin = 0.0f;

    fb->op_count = 0u;
    fb->tr_count = 0u;
    fb->cloud_count = 0u;
    fb->wind_u = t_s * 0.045f;
    fb->wind_v = t_s * 0.018f;
    fb->sun_du = 0.055f;
    fb->sun_dv = -0.045f;
    fb->bloom_thr = 0xffdcdcdcu;
    fb->impact_invert = false;
    fb->sky_top = COL_SKY_TOP;
    fb->sky_bot = COL_SKY_BOT;

    hero.is_hero = true;
    hero.facing = 1.0f;
    hero.lean = 0.12f;
    hero.head_snap = 0.0f;
    hero.punch_r = 0.0f;
    hero.punch_l = 0.0f;
    hero.kick_r = 0.0f;
    hero.aura_amp = 1.0f;

    rival.is_hero = false;
    rival.facing = -1.0f;
    rival.lean = 0.12f;
    rival.head_snap = 0.0f;
    rival.punch_r = 0.0f;
    rival.punch_l = 0.0f;
    rival.kick_r = 0.0f;
    rival.aura_amp = 1.0f;

    if (frame_idx < ACT1_END_FRAME) {
        /* Act 1: both fighters power up, dash in, and their fists clash in mid-air. */
        const float u = f * ACT1_INV_FRAMES;
        const float dash = smooth_step((f - 85.0f) * (1.0f / 48.0f));
        const float sep = 2.4f * (1.0f - dash) + 0.34f;
        const shz_sincos_t orb = shz_sincosf(u * 2.2f);

        fb->act = 0u;
        hero.pos = (shz_vec3_t){ .x = -sep, .y = 0.15f + 0.25f * dash, .z = 0.0f };
        rival.pos = (shz_vec3_t){ .x = sep, .y = 0.15f + 0.25f * dash, .z = 0.0f };
        hero.punch_r = dash * 0.42f;
        rival.punch_r = dash * 0.42f;
        hero.aura_amp = 0.9f + 0.6f * dash;
        rival.aura_amp = 0.9f + 0.6f * dash;

        if (frame_idx >= CLASH_BLOOM_FIRST && frame_idx < CLASH_BLOOM_END) {
            fb->bloom_thr = 0xffb4b4b4u;
        }
        if (frame_idx == CLASH_INVERT_FRAME) {
            fb->impact_invert = true;
        }
        if (frame_idx >= CLASH_FRAME) {
            impact_age = (f - (float)CLASH_FRAME) * FRAME_DT;
            impact_pos = (shz_vec3_t){ .x = 0.0f, .y = 0.50f, .z = 0.0f };
            speed_line_alpha = 0.72f * (1.0f - smooth_step(impact_age * (60.0f / 55.0f)));
        }
        cam_pos = (shz_vec3_t){
            .x = orb.sin * 1.4f,
            .y = -0.35f + u * 0.85f,
            .z = 3.5f - dash * 0.95f
        };
        cam_tgt = (shz_vec3_t){ .x = 0.0f, .y = 0.35f, .z = 0.0f };
        cam_roll = 0.06f * orb.sin;
    } else if (frame_idx < ACT2_END_FRAME) {
        /* Act 2: a fast chase through the clouds, with the camera following in depth. */
        const float dt = (f - (float)ACT1_END_FRAME) * FRAME_DT;
        const shz_sincos_t s1 = shz_sincosf(dt * 3.1f);
        const shz_sincos_t s2 = shz_sincosf(dt * 5.8f);
        const float alt = s1.sin * 1.15f;

        fb->act = 1u;
        hero.pos = (shz_vec3_t){ .x = -0.55f + s1.cos * 1.35f, .y = alt, .z = s1.sin * 1.6f };
        rival.pos = (shz_vec3_t){
            .x = hero.pos.x + 0.72f + 0.35f * s2.cos,
            .y = alt + 0.14f * s2.sin,
            .z = hero.pos.z - 0.15f
        };
        hero.lean = 0.45f;
        rival.lean = 0.38f;
        hero.punch_r = (s2.sin > 0.0f) ? s2.sin * 0.45f : 0.0f;
        rival.kick_r = (s2.cos > 0.0f) ? s2.cos * 0.55f : 0.0f;
        if (s2.sin > 0.65f) {
            impact_age = (s2.sin - 0.65f) * 0.5f;
            impact_pos = shz_vec3_lerp(hero.pos, rival.pos, 0.5f);
            impact_pos.y += 0.15f;
        }
        cam_pos = (shz_vec3_t){
            .x = hero.pos.x - 0.8f * s1.sin,
            .y = alt + 0.45f,
            .z = hero.pos.z + 2.45f + 0.45f * s2.cos
        };
        cam_tgt = shz_vec3_lerp(hero.pos, rival.pos, 0.5f);
        cam_roll = 0.22f * s1.cos;
        speed_line_alpha = 0.45f;
    } else if (frame_idx < ACT3_END_FRAME) {
        /* Act 3: the rival fires an energy blast and the hero rushes through it. */
        const float u = (f - (float)ACT2_END_FRAME) * ACT3_INV_FRAMES;
        const float rush = smooth_step((u - 0.55f) * (1.0f / 0.45f));
        const shz_sincos_t sb = shz_sincosf(u * 6.0f);
        const shz_vec3_t blast_p = {
            .x = 1.1f - u * 2.8f,
            .y = 0.45f + ((u > 0.42f) ? (u - 0.42f) * 4.5f : 0.0f),
            .z = 0.2f * sb.sin
        };

        fb->act = 2u;
        hero.pos = (shz_vec3_t){ .x = -1.25f + rush * 0.55f, .y = 0.35f, .z = 0.0f };
        rival.pos = (shz_vec3_t){ .x = 1.15f - rush * 0.65f, .y = 0.35f, .z = 0.0f };
        hero.punch_l = 0.35f * (1.0f - rush);
        hero.lean = 0.20f + rush * 0.40f;
        hero.aura_amp = 1.1f + rush * 0.7f;

        has_blast = true;
        blast_pos = blast_p;
        blast_spin = u * 8.0f;
        cam_pos = (shz_vec3_t){ .x = -0.2f + rush * 0.3f, .y = 0.45f, .z = 3.2f - rush * 1.15f };
        cam_tgt = (shz_vec3_t){ .x = 0.0f, .y = 0.42f, .z = 0.0f };
        cam_roll = -0.08f - rush * 0.12f;
        speed_line_alpha = rush * 0.85f;
    } else if (frame_idx < ACT4_END_FRAME) {
        /* Act 4: the big punch. It lands on PUNCH_FRAME with an inverted flash and a shake. */
        const float dt = f - (float)ACT3_END_FRAME;
        const float wind = smooth_step(dt * (1.0f / 44.0f));
        const float slam = smooth_step((dt - 44.0f) * (1.0f / 7.0f));
        const float follow = smooth_step((dt - 60.0f) * (1.0f / 140.0f));
        float shake_x = 0.0f;
        float shake_y = 0.0f;

        fb->act = 3u;
        hero.pos = (shz_vec3_t){ .x = -0.82f + slam * 0.20f, .y = 0.30f, .z = 0.0f };
        hero.lean = -0.22f * wind + slam * 0.50f;
        hero.punch_r = -0.18f * wind + slam * 0.62f;
        hero.aura_amp = 1.55f;

        rival.pos = (shz_vec3_t){
            .x = 0.42f + follow * 1.45f,
            .y = 0.30f - follow * 0.15f,
            .z = -follow * 0.6f
        };
        rival.head_snap = -slam * 0.92f;
        rival.lean = -slam * 0.48f;
        rival.aura_amp = 0.4f;

        if (frame_idx >= PUNCH_FRAME && frame_idx <= PUNCH_INVERT_LAST) {
            fb->impact_invert = true;
        }
        if (frame_idx >= PUNCH_FRAME) {
            const float ia = (f - (float)PUNCH_FRAME) * FRAME_DT;
            const shz_sincos_t sh = shz_sincosf(dt * 2.4f);

            impact_age = ia;
            impact_pos = (shz_vec3_t){ .x = 0.22f, .y = 0.62f, .z = 0.05f };
            fb->bloom_thr = 0xffa8a8a8u;
            speed_line_alpha = 1.0f - smooth_step(ia * (1.0f / 1.2f));
            if (frame_idx < PUNCH_SHAKE_END) {
                shake_x = sh.sin * 0.12f;
                shake_y = sh.cos * 0.12f;
            }
        }
        cam_pos = (shz_vec3_t){
            .x = -0.18f + shake_x,
            .y = 0.46f + shake_y,
            .z = 2.15f + follow * 0.9f
        };
        cam_tgt = (shz_vec3_t){ .x = 0.02f + follow * 0.35f, .y = 0.48f, .z = 0.0f };
        cam_roll = -0.14f + shake_x * 0.5f;
        cam_focal = 175.0f;
    } else {
        /* Act 5: the rival is knocked back through the clouds while the hero hovers. */
        const float u = (f - (float)ACT4_END_FRAME) * ACT5_INV_FRAMES;
        const shz_sincos_t sc = shz_sincosf(u * 18.0f);
        const float kback = smooth_step(u * (1.0f / 0.72f));

        fb->act = 4u;
        hero.pos = (shz_vec3_t){ .x = -0.95f, .y = 0.48f + 0.08f * sc.sin, .z = 0.35f };
        hero.punch_r = 0.35f * (1.0f - u);
        hero.aura_amp = 1.15f;

        rival.pos = (shz_vec3_t){
            .x = 1.4f + kback * 6.5f,
            .y = 0.2f - kback * 2.1f + 0.25f * sc.sin,
            .z = -0.6f - kback * 6.8f
        };
        rival.head_snap = -0.85f;
        rival.lean = -1.1f - u * 4.0f;
        rival.aura_amp = 0.2f;

        impact_age = 0.25f + u * 1.4f;
        impact_pos = rival.pos;
        cam_pos = (shz_vec3_t){ .x = -0.6f + u * 1.1f, .y = 0.65f, .z = 3.2f + u * 0.8f };
        cam_tgt = shz_vec3_lerp(rival.pos, hero.pos, smooth_step((u - 0.55f) * (1.0f / 0.45f)));
        cam_roll = 0.10f * (1.0f - u);
        speed_line_alpha = 0.65f * (1.0f - u);
    }

    build_cam_basis(&cam, cam_pos, cam_tgt, cam_roll, cam_focal);

    /* Cloud sea and drifting cloud banks */
    emit_volumetric_clouds_3d(fb, &cam, t_s);

    /* The two fighters */
    emit_fighter(fb, &cam, &hero, t_s);
    emit_fighter(fb, &cam, &rival, t_s);

    /* Energy blast, shockwave ring and sparks */
    if (has_blast) {
        emit_shockwave_ring(fb, &cam, blast_pos, 0.02f, 0.28f, blast_spin, 0xffff3868u);
        emit_shockwave_ring(fb, &cam, blast_pos, 0.02f, 0.16f, -blast_spin * 1.25f, 0xffffe8b0u);
    }
    if (impact_age >= 0.0f && impact_age < 1.3f) {
        const float r = 0.14f + impact_age * 2.2f;
        const float ring_w = (fb->act == ACT_COUNT - 1u) ? 0.12f : (r * 0.28f);

        emit_shockwave_ring(fb, &cam, impact_pos,
                            (r > ring_w) ? (r - ring_w) : 0.02f, r,
                            impact_age * 4.0f, 0x70fff080u);
        emit_sparks_burst(fb, &cam, impact_pos, impact_age, 1.3f, 0xd0ffe868u);
    }
    if (speed_line_alpha > 0.08f) {
        emit_speed_lines(fb, speed_line_alpha * 0.7f, t_s * 14.0f);
    }
}

/*
 * Send a primitive list to the open PVR list through the store queues. Each primitive is
 * one strip of three or four vertices in its one colour.
 */
static void submit_prim_list(const pvr_poly_hdr_t *hdr, const prim2d_t *arr, uint32_t cnt) {
    uint32_t i;
    uint32_t sq;

    if (cnt == 0u) {
        return;
    }
    sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, hdr);
    for (i = 0u; i < cnt; i++) {
        const prim2d_t *p = &arr[i];
        const uint32_t last = p->count - 1u;
        uint32_t v;

        for (v = 0u; v < last; v++) {
            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                                  p->x[v], p->y[v], p->iw[v], 0.0f, 0.0f, p->col);
        }
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL,
                              p->x[last], p->y[last], p->iw[last], 0.0f, 0.0f, p->col);
    }
    sh4der_sqsend_end(sq);
}

/*
 * Send the cloud quads of one layer (CLOUD_LAYER_SEA or CLOUD_LAYER_FG) as 4-vertex strips
 * after one header. Nothing is sent when the layer has no quads.
 */
static void submit_cloud_list(const cloud_quad2d_t *arr, uint32_t cnt, uint8_t target_cmp) {
    const pvr_poly_hdr_t *hdr = &hdr_cloud_fg;
    bool open = false;
    uint32_t sq = 0u;
    uint32_t i;

    if (target_cmp == CLOUD_LAYER_SEA) {
        hdr = &hdr_cloud_sea;
    }
    for (i = 0u; i < cnt; i++) {
        const cloud_quad2d_t *q = &arr[i];

        if (q->depth_cmp != target_cmp) {
            continue;
        }
        if (!open) {
            sq = sh4der_sqsend_begin();
            sq = sh4der_sqsend_hdr(sq, hdr);
            open = true;
        }
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                              q->x[0], q->y[0], q->iw[0], q->u[0], q->v[0], q->col[0]);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                              q->x[1], q->y[1], q->iw[1], q->u[1], q->v[1], q->col[1]);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                              q->x[2], q->y[2], q->iw[2], q->u[2], q->v[2], q->col[2]);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL,
                              q->x[3], q->y[3], q->iw[3], q->u[3], q->v[3], q->col[3]);
    }
    if (open) {
        sh4der_sqsend_end(sq);
    }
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

    if (hacc_rtt_end(&cut, pass, cpu_us, gpu_us)) {
        return;
    }
    if (pass->fault == HACC_RTT_FAULT_WAIT) {
        why = "chip wait";
    }
    if (!rtt_fatal) {
        printf("hacc_anime_fight: pass %s FAILED (%s), shutting down\n", name, why);
    }
    rtt_fatal = true;
}

/* Render-to-texture passes skipped so far because the tile area could not be cut. */
static uint32_t rtt_refused;

/* Count a pass that hacc_rtt_begin refused, and say so the first time it happens. */
static void note_rtt_refused(void) {
    if (rtt_refused == 0u) {
        printf("hacc_anime_fight: tile cut refused, render-to-texture pass skipped\n");
    }
    rtt_refused++;
}

/* Pass 0: draw the scrolling cloud shader into the small cloud texture. */
static void render_cloud_rtt(const frame_buf_t *fb, uint32_t *cpu_us, uint32_t *gpu_us) {
    hacc_rtt_pass_t pass;

    if (rtt_fatal) {
        return;
    }
    if (!hacc_rtt_begin(&cut, &pass, rtt_cloud, CLOUD_W, CLOUD_H,
                        CLOUD_TEX_SIDE, CLOUD_TW, CLOUD_TH)) {
        note_rtt_refused();
        hacc_rtt_end(&cut, &pass, cpu_us, gpu_us);
        return;
    }
    hacc_fx_vol_cloud_emit(&shdr_cloud, (float)CLOUD_W, (float)CLOUD_H,
                           fb->wind_u, fb->wind_v, fb->sun_du, fb->sun_dv,
                           COL_CLD_SKY_ADD, COL_CLD_SUN);
    end_rtt_pass(&pass, "cloud", cpu_us, gpu_us);
}

/* Pass 1: draw sky, fighters, clouds and effects into the scene texture. */
static void render_scene_rtt(const frame_buf_t *fb, uint32_t *cpu_us, uint32_t *gpu_us) {
    hacc_rtt_pass_t pass;

    if (rtt_fatal) {
        return;
    }
    if (!hacc_rtt_begin(&cut, &pass, rtt_scene, RTT_W, RTT_H,
                        RTT_TEX_W, RTT_TW, RTT_TH)) {
        note_rtt_refused();
        hacc_rtt_end(&cut, &pass, cpu_us, gpu_us);
        return;
    }

    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&hdr_sky_op, 0.0f, 0.0f, (float)RTT_W, (float)RTT_H * 0.56f, 0.01f,
                 0.0f, 0.0f, 1.0f, 1.0f, fb->sky_top, COL_SKY_MID);
    hacc_sq_rect(&hdr_sky_op, 0.0f, (float)RTT_H * 0.56f, (float)RTT_W, (float)RTT_H, 0.01f,
                 0.0f, 0.0f, 1.0f, 1.0f, COL_SKY_MID, fb->sky_bot);
    submit_prim_list(&hdr_geom_op, fb->op_prims, fb->op_count);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    submit_cloud_list(fb->clouds, fb->cloud_count, CLOUD_LAYER_SEA);
    submit_cloud_list(fb->clouds, fb->cloud_count, CLOUD_LAYER_FG);
    submit_prim_list(&hdr_geom_tr, fb->tr_prims, fb->tr_count);
    pvr_list_finish();

    end_rtt_pass(&pass, "scene", cpu_us, gpu_us);
}

/* Pass 2: run the outline and bloom shader over the scene texture into the post texture. */
static void render_post_rtt(const frame_buf_t *fb, uint32_t *cpu_us, uint32_t *gpu_us) {
    hacc_rtt_pass_t pass;
    const float du = 1.4f / (float)RTT_TEX_W;
    const float dv = 1.4f / (float)RTT_TEX_H;

    if (rtt_fatal) {
        return;
    }
    if (!hacc_rtt_begin(&cut, &pass, rtt_post, RTT_W, RTT_H,
                        RTT_TEX_W, RTT_TW, RTT_TH)) {
        note_rtt_refused();
        hacc_rtt_end(&cut, &pass, cpu_us, gpu_us);
        return;
    }
    hacc_fx_cel_ink_emit(&shdr_cel, (float)RTT_W, (float)RTT_H,
                         U_SCENE_MAX, V_SCENE_MAX, du, dv, INK_GAIN, INK_MULTIPLY,
                         fb->bloom_thr, fb->impact_invert);
    end_rtt_pass(&pass, "ink", cpu_us, gpu_us);
}

/*
 * Pass 3: stretch the post texture over the screen, then draw the act label and, when
 * show_hud is set, the performance HUD. cpu_us receives the time spent before the label and
 * HUD are drawn, so the HUD does not count as scene time. cpu_us may be NULL.
 */
static void kick_screen_present(const frame_buf_t *fb, bool show_hud, uint32_t *cpu_us) {
    static const char *const act_labels[ACT_COUNT] = {
        "HACC CLOUDS+CEL | ACT 1: POWER UP & CLASH",
        "HACC CLOUDS+CEL | ACT 2: VOLUMETRIC CLOUD FIGHT",
        "HACC CLOUDS+CEL | ACT 3: KI BLAST COUNTER",
        "HACC CLOUDS+CEL | ACT 4: MEGA FACE PUNCH!",
        "HACC CLOUDS+CEL | ACT 5: CLOUD-SMASH FINISH"
    };
    const uint32_t act = (fb->act < ACT_COUNT) ? fb->act : (ACT_COUNT - 1u);
    uint64_t t0;
    uint64_t t1;

    if (rtt_fatal) {
        return;
    }
    t0 = timer_us_gettime64();
    sh4der_pvrx_scene_begin();

    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&hdr_present_op, 0.0f, 0.0f, SCR_W, SCR_H, 1.0f,
                 U_DISP_0, V_DISP_0, U_DISP_1, V_DISP_1, COL_WHITE, COL_WHITE);
    hacc_sq_rect(&hdr_hud_op, 12.0f, 444.0f, 444.0f, 446.0f, 11.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, COL_HUD_BORDER, COL_HUD_BORDER);
    hacc_sq_rect(&hdr_hud_op, 12.0f, 446.0f, 444.0f, 472.0f, 10.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, COL_BLACK, COL_BLACK);
    pvr_list_finish();

    t1 = timer_us_gettime64();
    pvr_list_begin(PVR_LIST_TR_POLY);
    hacc_hud_draw_text(&perf_hud, 20.0f, 449.0f, 20.0f, COL_HUD_ACT, act_labels[act]);
    if (show_hud) {
        hacc_hud_draw(&perf_hud, 25.0f);
    }
    pvr_list_finish();

    sh4der_pvrx_scene_finish();
    if (cpu_us) {
        *cpu_us = (uint32_t)(t1 - t0);
    }
}

/*
 * Time the four passes over CAL_FRAMES frames and print the averages. Then measure how much
 * GPU time the HUD itself costs, so the HUD can subtract it from what it shows.
 */
static void calibrate_pipeline(void) {
    uint32_t k;
    uint32_t sum_sim = 0u;
    uint32_t sum_wait = 0u;
    uint32_t sum_c0 = 0u;
    uint32_t sum_g0 = 0u;
    uint32_t sum_c1 = 0u;
    uint32_t sum_g1 = 0u;
    uint32_t sum_c2 = 0u;
    uint32_t sum_g2 = 0u;
    uint32_t sum_c3 = 0u;
    uint32_t sum_g3 = 0u;
    uint32_t sim_avg;
    uint32_t sub_avg;
    uint32_t wait_avg;
    uint32_t gpu_avg;
    uint32_t g_nohud = 0u;
    uint32_t g_hud = 0u;
    pvr_stats_t st;

    sim_and_build_frame(CAL_STILL_FRAME, &frame_buf[0]);
    for (k = 0u; k < CAL_FRAMES; k++) {
        uint32_t c0 = 0u;
        uint32_t g0 = 0u;
        uint32_t c1 = 0u;
        uint32_t g1 = 0u;
        uint32_t c2 = 0u;
        uint32_t g2 = 0u;
        uint32_t c3 = 0u;
        uint64_t ts0;
        uint64_t ts1;
        uint64_t tw0;
        uint64_t tw1;

        if (rtt_fatal) {
            return;
        }
        vid_waitvbl();
        render_cloud_rtt(&frame_buf[0], &c0, &g0);
        render_scene_rtt(&frame_buf[0], &c1, &g1);
        render_post_rtt(&frame_buf[0], &c2, &g2);
        vid_waitvbl();
        kick_screen_present(&frame_buf[0], false, &c3);

        ts0 = timer_us_gettime64();
        sim_and_build_frame(CAL_SIM_FIRST_FRAME + k, &frame_buf[1]);
        ts1 = timer_us_gettime64();

        tw0 = timer_us_gettime64();
        sh4der_pvrx_wait_idle();
        tw1 = timer_us_gettime64();

        sum_c0 += c0;
        sum_g0 += g0;
        sum_c1 += c1;
        sum_g1 += g1;
        sum_c2 += c2;
        sum_g2 += g2;
        sum_c3 += c3;
        if (pvr_get_stats(&st) == 0) {
            sum_g3 += (uint32_t)(st.rnd_last_time / 1000u);
        }
        sum_sim += (uint32_t)(ts1 - ts0);
        sum_wait += (uint32_t)(tw1 - tw0);
    }

    sim_avg = sum_sim / CAL_FRAMES;
    sub_avg = (sum_c0 + sum_c1 + sum_c2 + sum_c3) / CAL_FRAMES;
    wait_avg = sum_wait / CAL_FRAMES;
    gpu_avg = (sum_g0 + sum_g1 + sum_g2 + sum_g3) / CAL_FRAMES;

    kick_screen_present(&frame_buf[0], false, NULL);
    sh4der_pvrx_wait_idle();
    if (pvr_get_stats(&st) == 0) {
        g_nohud = (uint32_t)(st.rnd_last_time / 1000u);
    }
    kick_screen_present(&frame_buf[0], true, NULL);
    sh4der_pvrx_wait_idle();
    if (pvr_get_stats(&st) == 0) {
        g_hud = (uint32_t)(st.rnd_last_time / 1000u);
    }
    hacc_hud_set_gpu_discount(&perf_hud, (g_hud > g_nohud) ? (g_hud - g_nohud) : 0u);

    printf("CAL SH4_SIM_OVR=%luus SH4_SUBMIT=%luus(p0=%lu,p1=%lu,p2=%lu,p3=%lu) "
           "WAIT_POST=%luus\n",
           (unsigned long)sim_avg,
           (unsigned long)sub_avg,
           (unsigned long)(sum_c0 / CAL_FRAMES),
           (unsigned long)(sum_c1 / CAL_FRAMES),
           (unsigned long)(sum_c2 / CAL_FRAMES),
           (unsigned long)(sum_c3 / CAL_FRAMES),
           (unsigned long)wait_avg);
    printf("CAL PVR2_GPU=%luus(cloud=%lu,scene=%lu,cel_ink=%lu,present=%lu)\n",
           (unsigned long)gpu_avg,
           (unsigned long)(sum_g0 / CAL_FRAMES),
           (unsigned long)(sum_g1 / CAL_FRAMES),
           (unsigned long)(sum_g2 / CAL_FRAMES),
           (unsigned long)(sum_g3 / CAL_FRAMES));
}

#ifdef HACC_NETSHOT_PREFIX
/*
 * Draw one chosen frame a few times so it is on screen, then save a screenshot of it. The
 * HUD average is restarted first, so the figures in the picture come from this frame only.
 */
static void snap_story_frame(uint32_t frame_idx, const char *name) {
    uint32_t i;
    uint32_t c0 = 0u;
    uint32_t g0 = 0u;
    uint32_t c1 = 0u;
    uint32_t g1 = 0u;
    uint32_t c2 = 0u;
    uint32_t g2 = 0u;
    uint32_t c3 = 0u;
    uint32_t g3 = 0u;
    pvr_stats_t st;

    sim_and_build_frame(frame_idx, &frame_buf[0]);
    hacc_hud_restart_average(&perf_hud);
    for (i = 0u; i < FULL_WAIT_FRAMES && !rtt_fatal; i++) {
        render_cloud_rtt(&frame_buf[0], &c0, &g0);
        render_scene_rtt(&frame_buf[0], &c1, &g1);
        render_post_rtt(&frame_buf[0], &c2, &g2);
        kick_screen_present(&frame_buf[0], true, &c3);
        sh4der_pvrx_wait_idle();
        if (pvr_get_stats(&st) == 0) {
            g3 = (uint32_t)(st.rnd_last_time / 1000u);
        }
        hacc_hud_sample(&perf_hud, timer_us_gettime64(),
                        c0 + c1 + c2 + c3, g0 + g1 + g2 + g3, FPS_X10_AT_60);
        vid_waitvbl();
    }
    if (rtt_fatal) {
        return;
    }
    vid_waitvbl();
    sh4der_netshot(name);
}
#endif

/* True while START is held on the first controller. */
static bool start_pressed(void) {
    maple_device_t *dev = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
    const cont_state_t *st;

    if (!dev) {
        return false;
    }
    st = (const cont_state_t *)maple_dev_status(dev);
    return st && ((st->buttons & CONT_START) != 0u);
}

/*
 * Play the whole fight. Each frame the four passes are submitted, then the CPU builds the
 * next frame while the chip is still drawing. START ends the demo early.
 */
static void run_20s_parallel_fight(void) {
    uint32_t cur = 0u;
    uint32_t f;
    uint64_t t_start;
    uint64_t t_end;
    uint32_t wall_us;
    uint32_t fps_x10 = FPS_X10_AT_60;
    uint32_t frames_done = 0u;

    sim_and_build_frame(0u, &frame_buf[0]);
    t_start = timer_us_gettime64();

    for (f = 0u; f < TOTAL_FRAMES; f++) {
        const uint32_t next = 1u - cur;
        uint32_t c0 = 0u;
        uint32_t g0 = 0u;
        uint32_t c1 = 0u;
        uint32_t g1 = 0u;
        uint32_t c2 = 0u;
        uint32_t g2 = 0u;
        uint32_t c3 = 0u;
        uint32_t g3 = 0u;
        pvr_stats_t st;

        if (start_pressed() || rtt_fatal) {
            break;
        }
        render_cloud_rtt(&frame_buf[cur], &c0, &g0);
        render_scene_rtt(&frame_buf[cur], &c1, &g1);
        render_post_rtt(&frame_buf[cur], &c2, &g2);
        kick_screen_present(&frame_buf[cur], true, &c3);

        /* Build the next frame on the CPU while the chip draws this one. */
        if (f + 1u < TOTAL_FRAMES) {
            sim_and_build_frame(f + 1u, &frame_buf[next]);
        }
        sh4der_pvrx_wait_idle();
        if (pvr_get_stats(&st) == 0) {
            g3 = (uint32_t)(st.rnd_last_time / 1000u);
        }
        if ((frames_done & 15u) == 15u) {
            const uint64_t dt = timer_us_gettime64() - t_start;

            if (dt > 0u) {
                fps_x10 = (uint32_t)(((uint64_t)(frames_done + 1u) * 10000000ULL) / dt);
            }
        }
        hacc_hud_sample(&perf_hud, timer_us_gettime64(),
                        c0 + c1 + c2 + c3, g0 + g1 + g2 + g3, fps_x10);
        cur = next;
        frames_done++;
    }

    t_end = timer_us_gettime64();
    wall_us = (uint32_t)(t_end - t_start);
    fps_x10 = 0u;
    if (wall_us > 0u) {
        fps_x10 = (uint32_t)(((uint64_t)frames_done * 10000000ull) / wall_us);
    }
    printf("LIVE FIGHT: frames=%lu wall_ms=%lu fps=%lu.%lu\n",
           (unsigned long)frames_done,
           (unsigned long)(wall_us / US_PER_MS),
           (unsigned long)(fps_x10 / 10u),
           (unsigned long)(fps_x10 % 10u));
}

int main(void) {
    pvr_init_params_t params = {
        { PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_0 },
        VBUF_BYTES, 0, 0, 0, OPB_OVERFLOW, 0
    };
    sh4der_pvrx_ta_t ta_now;
    uint32_t i;

    sh4der_reset_install();
    if (pvr_init(&params) != 0) {
        printf("hacc_anime_fight: pvr_init FAILED\n");
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(0.04f, 0.10f, 0.24f);
#ifdef HACC_NETSHOT_PREFIX
    sh4der_netshot_files(HACC_NETSHOT_PREFIX);
#endif

    sh4der_tilecut_init(&cut, SCREEN_TW, SCREEN_TH);
    for (i = 0u; i < TILECUT_TRIES && cut.n < SH4DER_TILECUT_TABLES; i++) {
        sh4der_pvrx_scene_begin();
        sh4der_pvrx_scene_finish();
        sh4der_pvrx_wait_idle();
        sh4der_tilecut_find(&cut);
    }

    tex_noise = pvr_mem_malloc(NOISE_BYTES);
    rtt_cloud = pvr_mem_malloc(CLOUD_BYTES);
    rtt_scene = pvr_mem_malloc(RTT_BYTES);
    rtt_post  = pvr_mem_malloc(RTT_BYTES);

    if (!tex_noise || !rtt_cloud || !rtt_scene || !rtt_post ||
        !hacc_hud_init(&perf_hud) || cut.n < SH4DER_TILECUT_TABLES) {
        printf("hacc_anime_fight: setup FAILED\n");
        goto cleanup;
    }

    build_noise_texture();
    compile_all_headers();

    calibrate_pipeline();

#ifdef HACC_NETSHOT_PREFIX
    snap_story_frame(138u,  "fight-clash");
    snap_story_frame(340u,  "fight-clouds");
    snap_story_frame(773u,  "fight-punch");
    snap_story_frame(1010u, "fight-knockback");
#endif

    run_20s_parallel_fight();

cleanup:
    if (!rtt_fatal) {
        sh4der_tilecut_end(&cut);
    }
    sh4der_pvrx_wait_idle();
    sh4der_pvrx_ta_errors(&ta_now);
    printf("hacc_anime_fight: ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", sh4der_pvrx_ta_opb_switches());

    hacc_hud_shutdown(&perf_hud);
    if (rtt_post) {
        pvr_mem_free(rtt_post);
    }
    if (rtt_scene) {
        pvr_mem_free(rtt_scene);
    }
    if (rtt_cloud) {
        pvr_mem_free(rtt_cloud);
    }
    if (tex_noise) {
        pvr_mem_free(tex_noise);
    }
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    printf("hacc_anime_fight: clean exit\n");
    return 0;
}
