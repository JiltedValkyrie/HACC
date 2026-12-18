/*
 * HACC (Holly ACC2) - 20-second Locked 60 FPS Anime Fight Demo
 * Uses reusable HACC shaders (Volumetric Clouds + Cel-Ink + Bright Aura Bloom)
 * with parallel SH-4 simulation & skeleton projection during PVR2 Pass 3.
 */

#include <kos.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_tilecut.h"
#include "sh4der_sqsend.h"
#ifdef HACC_NETSHOT_PREFIX
#include "sh4der_netload.h"
#endif
#include "hacc_shaders.h"
#include <sh4zam/shz_sh4zam.h>
#include <arch/timer.h>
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

#define FONT_TEX_SIDE       256u
#define FONT_BYTES          (FONT_TEX_SIDE * FONT_TEX_SIDE * 2u)
#define GLYPH_W             12u
#define GLYPH_BOLD_W        13u
#define GLYPH_H             24u
#define GLYPH_CELL_W        16u
#define FONT_FIRST_CH       32u
#define FONT_LAST_CH        127u

#define CFG2_565_NODITHER   0x00000001u
#define SCREEN_TW           20u
#define SCREEN_TH           15u
#define TILECUT_TRIES       6u
#define VBUF_BYTES          (1024u * 1024u)
#define OPB_OVERFLOW        3

#define CAL_FRAMES          16u
#define TOTAL_FRAMES        1200u
#define FULL_WAIT_FRAMES    3u
#define MAX_OP_TRIS         768u
#define MAX_TR_TRIS         384u
#define MAX_CLOUD_QUADS     36u
#define NUM_SPARKS          48u
#define NUM_SPEED_LINES     24u

#define DEMO_TAU            6.28318530f
#define DEMO_PI             3.14159265f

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

typedef struct {
    float    x[3];
    float    y[3];
    float    iw[3];
    uint32_t col[3];
} tri2d_t;

typedef struct {
    float    x[4];
    float    y[4];
    float    iw[4];
    float    u[4];
    float    v[4];
    uint32_t col[4];
    uint8_t  depth_cmp;
} cloud_quad2d_t;

typedef struct {
    uint32_t       act;
    float          wind_u;
    float          wind_v;
    float          sun_du;
    float          sun_dv;
    uint32_t       bloom_thr;
    int            impact_invert;
    uint32_t       sky_top;
    uint32_t       sky_bot;
    uint32_t       op_count;
    uint32_t       tr_count;
    uint32_t       cloud_count;
    tri2d_t        op_tris[MAX_OP_TRIS];
    tri2d_t        tr_tris[MAX_TR_TRIS];
    cloud_quad2d_t clouds[MAX_CLOUD_QUADS];
} frame_buf_t;

typedef struct {
    shz_vec3_t pos;
    shz_vec3_t right;
    shz_vec3_t up;
    shz_vec3_t fwd;
    float      focal;
} cam_basis_t;

typedef struct {
    shz_vec3_t pos;
    float      facing;
    float      lean;
    float      head_snap;
    float      punch_r;
    float      punch_l;
    float      kick_r;
    float      aura_amp;
    int        is_hero;
} fighter_pose_t;

static uint16_t noise_ram[NOISE_SIDE * NOISE_SIDE] __attribute__((aligned(32)));
static uint16_t font_ram[FONT_TEX_SIDE * FONT_TEX_SIDE] __attribute__((aligned(32)));
static uint16_t glyph_tmp[GLYPH_W * GLYPH_H];
static frame_buf_t frame_buf[2];

static pvr_ptr_t tex_noise;
static pvr_ptr_t rtt_cloud;
static pvr_ptr_t rtt_scene;
static pvr_ptr_t rtt_post;
static pvr_ptr_t font_tex;

static sh4der_tilecut_t cut;
static hacc_vol_cloud_t shdr_cloud;
static hacc_cel_ink_t   shdr_cel;

static pvr_poly_hdr_t hdr_sky_op;
static pvr_poly_hdr_t hdr_geom_op;
static pvr_poly_hdr_t hdr_geom_tr;
static pvr_poly_hdr_t hdr_cloud_sea;
static pvr_poly_hdr_t hdr_cloud_fg;
static pvr_poly_hdr_t hdr_present_op;
static pvr_poly_hdr_t hdr_hud_op;
static pvr_poly_hdr_t hdr_hud_font;

static char hud_perf_line[64];

static uint32_t clamp_u8(float v) {
    if (v <= 0.0f) {
        return 0u;
    }
    if (v >= 1.0f) {
        return 255u;
    }
    return (uint32_t)(v * 255.0f);
}

static uint32_t pack_argb(float a, float r, float g, float b) {
    const uint32_t ai = clamp_u8(a);
    const uint32_t ri = clamp_u8(r);
    const uint32_t gi = clamp_u8(g);
    const uint32_t bi = clamp_u8(b);

    return (ai << 24) | (ri << 16) | (gi << 8) | bi;
}

static uint32_t scale_rgb(uint32_t base, float gain) {
    const float r = (float)((base >> 16) & 255u) * (1.0f / 255.0f) * gain;
    const float g = (float)((base >> 8) & 255u) * (1.0f / 255.0f) * gain;
    const float b = (float)(base & 255u) * (1.0f / 255.0f) * gain;

    return pack_argb(1.0f, r, g, b);
}

static float smooth_step(float t) {
    if (t <= 0.0f) {
        return 0.0f;
    }
    if (t >= 1.0f) {
        return 1.0f;
    }
    return t * t * (3.0f - 2.0f * t);
}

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

static void build_font_atlas(void) {
    uint32_t i;
    uint32_t c;
    uint32_t x;
    uint32_t y;

    for (i = 0u; i < FONT_TEX_SIDE * FONT_TEX_SIDE; i++) {
        font_ram[i] = 0x0000u;
    }
    for (c = FONT_FIRST_CH; c < FONT_LAST_CH; c++) {
        const uint32_t idx = c - FONT_FIRST_CH;
        const uint32_t col = idx & 15u;
        const uint32_t row = idx >> 4;
        const uint32_t bx = col * GLYPH_CELL_W;
        const uint32_t by = row * GLYPH_H;

        for (i = 0u; i < GLYPH_W * GLYPH_H; i++) {
            glyph_tmp[i] = 0x0000u;
        }
        bfont_draw(glyph_tmp, GLYPH_W, false, c);
        for (y = 0u; y < GLYPH_H; y++) {
            const uint32_t dst_row = (by + y) * FONT_TEX_SIDE + bx;

            for (x = 0u; x < GLYPH_W; x++) {
                if (glyph_tmp[y * GLYPH_W + x] != 0u) {
                    font_ram[dst_row + x] = 0xffffu;
                    font_ram[dst_row + x + 1u] = 0xffffu;
                }
            }
        }
    }
    pvr_txr_load(font_ram, font_tex, FONT_BYTES);
}

static void compile_all_headers(void) {
    pvr_poly_cxt_t cxt;
    const int fmt565 = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;
    const int font_fmt = PVR_TXRFMT_ARGB4444 | PVR_TXRFMT_NONTWIDDLED;

    hacc_vol_cloud_init(&shdr_cloud, tex_noise, (int)NOISE_SIDE, (int)NOISE_SIDE);
    hacc_cel_ink_init(&shdr_cel, rtt_scene, (int)RTT_TEX_W, (int)RTT_TEX_H);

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

    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_SRCALPHA;
    cxt.blend.dst = PVR_BLEND_ONE;
    pvr_poly_compile(&hdr_geom_tr, &cxt);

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

    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, font_fmt,
                     (int)FONT_TEX_SIDE, (int)FONT_TEX_SIDE,
                     font_tex, PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
    cxt.txr.env = PVR_TXRENV_MODULATEALPHA;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_SRCALPHA;
    cxt.blend.dst = PVR_BLEND_INVSRCALPHA;
    pvr_poly_compile(&hdr_hud_font, &cxt);
}

static void draw_text(float x, float y, float cw, float ch, float z,
                      uint32_t argb, const char *s) {
    const float inv = 1.0f / (float)FONT_TEX_SIDE;
    uint32_t sq = sh4der_sqsend_begin();

    sq = sh4der_sqsend_hdr(sq, &hdr_hud_font);
    while (*s) {
        const uint32_t ch_code = (uint32_t)(uint8_t)(*s++);

        if (ch_code > FONT_FIRST_CH && ch_code < FONT_LAST_CH) {
            const uint32_t idx = ch_code - FONT_FIRST_CH;
            const float u0 = (float)((idx & 15u) * GLYPH_CELL_W) * inv;
            const float u1 = (float)((idx & 15u) * GLYPH_CELL_W + GLYPH_BOLD_W) * inv;
            const float v0 = (float)((idx >> 4) * GLYPH_H) * inv;
            const float v1 = (float)((idx >> 4) * GLYPH_H + GLYPH_H) * inv;

            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     x,      y,      z, u0, v0, argb);
            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     x + cw, y,      z, u1, v0, argb);
            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     x,      y + ch, z, u0, v1, argb);
            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, x + cw, y + ch, z, u1, v1, argb);
        }
        x += cw;
    }
    sh4der_sqsend_end(sq);
}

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

static int proj_vec(const cam_basis_t *cam, shz_vec3_t p,
                    float *sx, float *sy, float *iw) {
    const shz_vec3_t d = shz_vec3_sub(p, cam->pos);
    const float zc = shz_vec3_dot(d, cam->fwd);
    float inv_z;

    if (zc < 0.35f) {
        return 0;
    }
    inv_z = shz_invf(zc);
    *sx = (float)RTT_W * 0.5f + shz_vec3_dot(d, cam->right) * cam->focal * inv_z;
    *sy = (float)RTT_H * 0.53f - shz_vec3_dot(d, cam->up) * cam->focal * inv_z;
    *iw = inv_z;
    return 1;
}

static void push_tri_buf(tri2d_t *arr, uint32_t *cnt, uint32_t cap,
                         float x0, float y0, float iw0, uint32_t c0,
                         float x1, float y1, float iw1, uint32_t c1,
                         float x2, float y2, float iw2, uint32_t c2) {
    tri2d_t *t;

    if (*cnt >= cap) {
        return;
    }
    t = &arr[*cnt];
    t->x[0] = x0;
    t->y[0] = y0;
    t->iw[0] = iw0;
    t->col[0] = c0;
    t->x[1] = x1;
    t->y[1] = y1;
    t->iw[1] = iw1;
    t->col[1] = c1;
    t->x[2] = x2;
    t->y[2] = y2;
    t->iw[2] = iw2;
    t->col[2] = c2;
    (*cnt)++;
}

static void emit_cel_tri(frame_buf_t *fb, const cam_basis_t *cam,
                         shz_vec3_t a, shz_vec3_t b, shz_vec3_t c,
                         uint32_t base_col, int is_tr, uint32_t tr_col) {
    float x0, y0, iw0;
    float x1, y1, iw1;
    float x2, y2, iw2;
    shz_vec3_t n;
    float ndl;
    float gain;
    uint32_t c_use;

    if (!proj_vec(cam, a, &x0, &y0, &iw0)) {
        return;
    }
    if (!proj_vec(cam, b, &x1, &y1, &iw1)) {
        return;
    }
    if (!proj_vec(cam, c, &x2, &y2, &iw2)) {
        return;
    }
    if (is_tr) {
        push_tri_buf(fb->tr_tris, &fb->tr_count, MAX_TR_TRIS,
                     x0, y0, iw0, tr_col,
                     x1, y1, iw1, tr_col,
                     x2, y2, iw2, tr_col);
        return;
    }
    n = shz_vec3_normalize_safe(shz_vec3_cross(shz_vec3_sub(b, a), shz_vec3_sub(c, a)));
    ndl = n.x * 0.48f + n.y * 0.72f + n.z * 0.50f;
    if (ndl < 0.0f) {
        ndl = -ndl * 0.45f;
    }
    /* Crisp 3-band anime cel lighting step. */
    if (ndl > 0.68f) {
        gain = 1.15f;
    } else if (ndl > 0.25f) {
        gain = 0.84f;
    } else {
        gain = 0.46f;
    }
    c_use = scale_rgb(base_col, gain);
    push_tri_buf(fb->op_tris, &fb->op_count, MAX_OP_TRIS,
                 x0, y0, iw0, c_use,
                 x1, y1, iw1, c_use,
                 x2, y2, iw2, c_use);
}

static void emit_cel_quad(frame_buf_t *fb, const cam_basis_t *cam,
                          shz_vec3_t a, shz_vec3_t b, shz_vec3_t c, shz_vec3_t d,
                          uint32_t col) {
    emit_cel_tri(fb, cam, a, b, c, col, 0, 0u);
    emit_cel_tri(fb, cam, a, c, d, col, 0, 0u);
}

static void emit_box_3d(frame_buf_t *fb, const cam_basis_t *cam,
                        shz_vec3_t ctr, shz_vec3_t ax, shz_vec3_t ay, shz_vec3_t az,
                        uint32_t col_main, uint32_t col_front) {
    shz_vec3_t p[8];
    uint32_t i;

    for (i = 0u; i < 8u; i++) {
        const float sx = (i & 1u) ? 1.0f : -1.0f;
        const float sy = (i & 2u) ? 1.0f : -1.0f;
        const float sz = (i & 4u) ? 1.0f : -1.0f;
        shz_vec3_t v = shz_vec3_add(ctr, shz_vec3_scale(ax, sx));

        v = shz_vec3_add(v, shz_vec3_scale(ay, sy));
        v = shz_vec3_add(v, shz_vec3_scale(az, sz));
        p[i] = v;
    }
    emit_cel_quad(fb, cam, p[1], p[3], p[7], p[5], col_front);
    emit_cel_quad(fb, cam, p[0], p[4], p[6], p[2], col_main);
    emit_cel_quad(fb, cam, p[4], p[5], p[7], p[6], col_main);
    emit_cel_quad(fb, cam, p[0], p[2], p[3], p[1], col_main);
    emit_cel_quad(fb, cam, p[2], p[6], p[7], p[3], col_main);
    emit_cel_quad(fb, cam, p[0], p[1], p[5], p[4], col_main);
}

static void emit_spike_cone(frame_buf_t *fb, const cam_basis_t *cam,
                            shz_vec3_t base, shz_vec3_t tip, float rad, uint32_t col) {
    const shz_vec3_t side = { .x = 0.0f, .y = 0.0f, .z = rad };
    const shz_vec3_t up_off = { .x = 0.0f, .y = rad * 0.7f, .z = 0.0f };
    const shz_vec3_t v0 = shz_vec3_add(base, side);
    const shz_vec3_t v1 = shz_vec3_sub(base, side);
    const shz_vec3_t v2 = shz_vec3_add(base, up_off);
    const shz_vec3_t v3 = shz_vec3_sub(base, up_off);

    emit_cel_tri(fb, cam, v0, v2, tip, col, 0, 0u);
    emit_cel_tri(fb, cam, v2, v1, tip, col, 0, 0u);
    emit_cel_tri(fb, cam, v1, v3, tip, col, 0, 0u);
    emit_cel_tri(fb, cam, v3, v0, tip, col, 0, 0u);
}

static void emit_aura_flames(frame_buf_t *fb, const cam_basis_t *cam,
                             shz_vec3_t ctr, float scale, float phase,
                             uint32_t col_inner, uint32_t col_outer) {
    uint32_t k;

    for (k = 0u; k < 6u; k++) {
        const float th = phase + DEMO_TAU * (float)k / 6.0f;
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

        emit_cel_tri(fb, cam, b0, b1, tip, 0u, 1, col_outer);
        emit_cel_tri(fb, cam, shz_vec3_lerp(b0, ctr, 0.4f),
                     shz_vec3_lerp(b1, ctr, 0.4f), tip, 0u, 1, col_inner);
    }
}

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
    const shz_vec3_t r_foot = shz_vec3_add(shz_vec3_add(r_hip, shz_vec3_scale(upv, -0.34f + fp->kick_r * 0.28f)),
                                           shz_vec3_scale(fwd, fp->kick_r * 0.45f - 0.08f));
    const shz_vec3_t l_foot = shz_vec3_add(shz_vec3_add(l_hip, shz_vec3_scale(upv, -0.36f)),
                                           shz_vec3_scale(fwd, -0.15f));
    const float fist_sz = 0.068f + fp->punch_r * 0.055f;
    uint32_t k;

    /* Torso & belt */
    emit_box_3d(fb, cam, torso_c, shz_vec3_scale(fwd, 0.10f),
                shz_vec3_scale(upv, 0.18f), shz_vec3_scale(rgt, 0.14f),
                col_gi, col_gi);
    emit_box_3d(fb, cam, shz_vec3_add(torso_c, shz_vec3_scale(upv, -0.06f)),
                shz_vec3_scale(fwd, 0.108f), shz_vec3_scale(upv, 0.04f),
                shz_vec3_scale(rgt, 0.145f), col_belt, col_belt);

    /* Head + clear face visor so punch-to-face reads cleanly */
    emit_box_3d(fb, cam, head_c, shz_vec3_scale(head_fwd, 0.10f),
                shz_vec3_scale(head_up, 0.11f), shz_vec3_scale(rgt, 0.095f),
                col_skin, col_skin);
    emit_box_3d(fb, cam, shz_vec3_add(shz_vec3_add(head_c, shz_vec3_scale(head_fwd, 0.095f)),
                                      shz_vec3_scale(head_up, 0.025f)),
                shz_vec3_scale(head_fwd, 0.015f), shz_vec3_scale(head_up, 0.020f),
                shz_vec3_scale(rgt, 0.075f), col_visor, col_visor);

    /* Spiky anime hair crown */
    for (k = 0u; k < 5u; k++) {
        const float ao = ((float)k - 2.0f) * 0.055f;
        const shz_vec3_t hb = shz_vec3_add(head_c, shz_vec3_scale(head_up, 0.09f));
        shz_vec3_t tip = shz_vec3_add(head_c, shz_vec3_scale(head_up, 0.29f));

        tip = shz_vec3_add(tip, shz_vec3_scale(head_fwd, -0.14f + (float)(k & 1u) * 0.10f));
        tip = shz_vec3_add(tip, shz_vec3_scale(rgt, ao * 2.2f));
        emit_spike_cone(fb, cam, shz_vec3_add(hb, shz_vec3_scale(rgt, ao)), tip, 0.06f, col_hair);
    }

    /* Arms + fists */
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

    /* Legs + boots */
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

static void emit_shockwave_ring(frame_buf_t *fb, const cam_basis_t *cam,
                                shz_vec3_t ctr, float r_in, float r_out,
                                float roll, uint32_t col) {
    uint32_t k;
    const uint32_t segs = 12u;

    for (k = 0u; k < segs; k++) {
        const float a0 = DEMO_TAU * (float)k / (float)segs + roll;
        const float a1 = DEMO_TAU * (float)(k + 1u) / (float)segs + roll;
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

        emit_cel_tri(fb, cam, p0i, p0o, p1o, 0u, 1, col);
        emit_cel_tri(fb, cam, p0i, p1o, p1i, 0u, 1, col);
    }
}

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

        emit_cel_tri(fb, cam, p0, shz_vec3_add(p1, side), shz_vec3_sub(p1, side), 0u, 1, col);
    }
}

static void emit_speed_lines(frame_buf_t *fb, float intensity, float spin) {
    uint32_t k;
    const float cx = (float)RTT_W * 0.5f;
    const float cy = (float)RTT_H * 0.5f;
    const uint32_t col = pack_argb(intensity * 0.55f, 1.0f, 0.96f, 0.78f);

    for (k = 0u; k < NUM_SPEED_LINES; k++) {
        const float a = spin + DEMO_TAU * (float)k / (float)NUM_SPEED_LINES;
        const shz_sincos_t s0 = shz_sincosf(a);
        const shz_sincos_t s1 = shz_sincosf(a + 0.024f);
        const float r_in = 36.0f + (float)(k & 3u) * 10.0f;
        const float r_out = 138.0f;

        push_tri_buf(fb->tr_tris, &fb->tr_count, MAX_TR_TRIS,
                     cx + s0.cos * r_in,  cy + s0.sin * r_in,  25.0f, col,
                     cx + s0.cos * r_out, cy + s0.sin * r_out, 25.0f, col,
                     cx + s1.cos * r_out, cy + s1.sin * r_out, 25.0f, col);
    }
}

static void push_cloud_quad(frame_buf_t *fb, const cam_basis_t *cam,
                            shz_vec3_t p0, shz_vec3_t p1, shz_vec3_t p2, shz_vec3_t p3,
                            float u0, float v0, float u1, float v1,
                            uint32_t c0, uint32_t c1, uint32_t c2, uint32_t c3,
                            uint8_t depth_cmp) {
    cloud_quad2d_t *q;
    float x0, y0, iw0;
    float x1, y1, iw1;
    float x2, y2, iw2;
    float x3, y3, iw3;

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
    q = &fb->clouds[fb->cloud_count++];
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

static void emit_volumetric_clouds_3d(frame_buf_t *fb, const cam_basis_t *cam, float t_s) {
    /* Cloud sea deck below arena */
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
                            COL_CLD_TINT_SEA, COL_CLD_TINT_SEA, 0u);
        }
    }

    /* Mid-air drifting volumetric cloud banks with feathered edges (center bright, rim zero) */
    for (b = 0u; b < 6u; b++) {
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
                        COL_BLACK, COL_BLACK, COL_BLACK, COL_CLD_TINT_FG, 1u);
        push_cloud_quad(fb, cam, top_m, top_r, ctr, mid_r,
                        u_mid, V_CLD_0, U_CLD_1, v_mid,
                        COL_BLACK, COL_BLACK, COL_CLD_TINT_FG, COL_BLACK, 1u);
        push_cloud_quad(fb, cam, mid_l, ctr, bot_l, bot_m,
                        U_CLD_0, v_mid, u_mid, V_CLD_1,
                        COL_BLACK, COL_CLD_TINT_FG, COL_BLACK, COL_BLACK, 1u);
        push_cloud_quad(fb, cam, ctr, mid_r, bot_m, bot_r,
                        u_mid, v_mid, U_CLD_1, V_CLD_1,
                        COL_CLD_TINT_FG, COL_BLACK, COL_BLACK, COL_BLACK, 1u);
    }
}

static void sim_and_build_frame(uint32_t frame_idx, frame_buf_t *fb) {
    const float t_s = (float)frame_idx * (1.0f / 60.0f);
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
    int has_blast = 0;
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
    fb->impact_invert = 0;
    fb->sky_top = COL_SKY_TOP;
    fb->sky_bot = COL_SKY_BOT;

    hero.is_hero = 1;
    hero.facing = 1.0f;
    hero.lean = 0.12f;
    hero.head_snap = 0.0f;
    hero.punch_r = 0.0f;
    hero.punch_l = 0.0f;
    hero.kick_r = 0.0f;
    hero.aura_amp = 1.0f;

    rival.is_hero = 0;
    rival.facing = -1.0f;
    rival.lean = 0.12f;
    rival.head_snap = 0.0f;
    rival.punch_r = 0.0f;
    rival.punch_l = 0.0f;
    rival.kick_r = 0.0f;
    rival.aura_amp = 1.0f;

    if (frame_idx < 210u) {
        /* ACT 1: Power up & mid-air fist clash */
        const float u = f / 210.0f;
        const float dash = smooth_step((f - 85.0f) / 48.0f);
        const float sep = 2.4f * (1.0f - dash) + 0.34f;
        const shz_sincos_t orb = shz_sincosf(u * 2.2f);

        fb->act = 0u;
        hero.pos = (shz_vec3_t){ .x = -sep, .y = 0.15f + 0.25f * dash, .z = 0.0f };
        rival.pos = (shz_vec3_t){ .x = sep, .y = 0.15f + 0.25f * dash, .z = 0.0f };
        hero.punch_r = dash * 0.42f;
        rival.punch_r = dash * 0.42f;
        hero.aura_amp = 0.9f + 0.6f * dash;
        rival.aura_amp = 0.9f + 0.6f * dash;

        if (frame_idx >= 134u && frame_idx < 145u) {
            fb->bloom_thr = 0xffb4b4b4u;
        }
        if (frame_idx == 136u) {
            fb->impact_invert = 1;
        }
        if (frame_idx >= 135u) {
            impact_age = (f - 135.0f) * (1.0f / 60.0f);
            impact_pos = (shz_vec3_t){ .x = 0.0f, .y = 0.50f, .z = 0.0f };
            speed_line_alpha = 0.72f * (1.0f - smooth_step((f - 135.0f) / 55.0f));
        }
        cam_pos = (shz_vec3_t){ .x = orb.sin * 1.4f, .y = -0.35f + u * 0.85f, .z = 3.5f - dash * 0.95f };
        cam_tgt = (shz_vec3_t){ .x = 0.0f, .y = 0.35f, .z = 0.0f };
        cam_roll = 0.06f * orb.sin;
    } else if (frame_idx < 510u) {
        /* ACT 2: High-speed aerial cloud dogfight with depth camera chase */
        const float dt = (f - 210.0f) * (1.0f / 60.0f);
        const shz_sincos_t s1 = shz_sincosf(dt * 3.1f);
        const shz_sincos_t s2 = shz_sincosf(dt * 5.8f);
        const float alt = s1.sin * 1.15f;

        fb->act = 1u;
        hero.pos = (shz_vec3_t){ .x = -0.55f + s1.cos * 1.35f, .y = alt, .z = s1.sin * 1.6f };
        rival.pos = (shz_vec3_t){ .x = hero.pos.x + 0.72f + 0.35f * s2.cos, .y = alt + 0.14f * s2.sin, .z = hero.pos.z - 0.15f };
        hero.lean = 0.45f;
        rival.lean = 0.38f;
        hero.punch_r = (s2.sin > 0.0f) ? s2.sin * 0.45f : 0.0f;
        rival.kick_r = (s2.cos > 0.0f) ? s2.cos * 0.55f : 0.0f;
        if (s2.sin > 0.65f) {
            impact_age = (s2.sin - 0.65f) * 0.5f;
            impact_pos = shz_vec3_lerp(hero.pos, rival.pos, 0.5f);
            impact_pos.y += 0.15f;
        }
        cam_pos = (shz_vec3_t){ .x = hero.pos.x - 0.8f * s1.sin, .y = alt + 0.45f, .z = hero.pos.z + 2.45f + 0.45f * s2.cos };
        cam_tgt = shz_vec3_lerp(hero.pos, rival.pos, 0.5f);
        cam_roll = 0.22f * s1.cos;
        speed_line_alpha = 0.45f;
    } else if (frame_idx < 720u) {
        /* ACT 3: Ki blast counter & blinding rush */
        const float u = (f - 510.0f) / 210.0f;
        const float rush = smooth_step((u - 0.55f) / 0.45f);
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

        has_blast = 1;
        blast_pos = blast_p;
        blast_spin = u * 8.0f;
        cam_pos = (shz_vec3_t){ .x = -0.2f + rush * 0.3f, .y = 0.45f, .z = 3.2f - rush * 1.15f };
        cam_tgt = (shz_vec3_t){ .x = 0.0f, .y = 0.42f, .z = 0.0f };
        cam_roll = -0.08f - rush * 0.12f;
        speed_line_alpha = rush * 0.85f;
    } else if (frame_idx < 930u) {
        /* ACT 4: THE MEGA FACE PUNCH (Frame 771 impact + hitstop + negative flash!) */
        const float dt = f - 720.0f;
        const float wind = smooth_step(dt / 44.0f);
        const float slam = smooth_step((dt - 44.0f) / 7.0f);
        const float follow = smooth_step((dt - 60.0f) / 140.0f);
        float shake_x = 0.0f;
        float shake_y = 0.0f;

        fb->act = 3u;
        hero.pos = (shz_vec3_t){ .x = -0.82f + slam * 0.20f, .y = 0.30f, .z = 0.0f };
        hero.lean = -0.22f * wind + slam * 0.50f;
        hero.punch_r = -0.18f * wind + slam * 0.62f;
        hero.aura_amp = 1.55f;

        rival.pos = (shz_vec3_t){ .x = 0.42f + follow * 1.45f, .y = 0.30f - follow * 0.15f, .z = -follow * 0.6f };
        rival.head_snap = -slam * 0.92f;
        rival.lean = -slam * 0.48f;
        rival.aura_amp = 0.4f;

        if (frame_idx >= 771u && frame_idx <= 772u) {
            fb->impact_invert = 1;
        }
        if (frame_idx >= 771u) {
            const float ia = (f - 771.0f) * (1.0f / 60.0f);
            const shz_sincos_t sh = shz_sincosf(dt * 2.4f);

            impact_age = ia;
            impact_pos = (shz_vec3_t){ .x = 0.22f, .y = 0.62f, .z = 0.05f };
            fb->bloom_thr = 0xffa8a8a8u;
            speed_line_alpha = 1.0f - smooth_step(ia / 1.2f);
            if (frame_idx < 795u) {
                shake_x = sh.sin * 0.12f;
                shake_y = sh.cos * 0.12f;
            }
        }
        cam_pos = (shz_vec3_t){ .x = -0.18f + shake_x, .y = 0.46f + shake_y, .z = 2.15f + follow * 0.9f };
        cam_tgt = (shz_vec3_t){ .x = 0.02f + follow * 0.35f, .y = 0.48f, .z = 0.0f };
        cam_roll = -0.14f + shake_x * 0.5f;
        cam_focal = 175.0f;
    } else {
        /* ACT 5: Rival blasts through volumetric clouds into the distance; Hero hovers */
        const float u = (f - 930.0f) / 270.0f;
        const shz_sincos_t sc = shz_sincosf(u * 18.0f);
        const float kback = smooth_step(u / 0.72f);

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
        cam_tgt = shz_vec3_lerp(rival.pos, hero.pos, smooth_step((u - 0.55f) / 0.45f));
        cam_roll = 0.10f * (1.0f - u);
        speed_line_alpha = 0.65f * (1.0f - u);
    }

    build_cam_basis(&cam, cam_pos, cam_tgt, cam_roll, cam_focal);

    /* Volumetric 3D cloud decks + drifting mid-air banks */
    emit_volumetric_clouds_3d(fb, &cam, t_s);

    /* 3D cel-shaded fighters */
    emit_fighter(fb, &cam, &hero, t_s);
    emit_fighter(fb, &cam, &rival, t_s);

    /* Shockwave rings, ki blast, + spark bursts */
    if (has_blast) {
        emit_shockwave_ring(fb, &cam, blast_pos, 0.02f, 0.28f, blast_spin, 0xffff3868u);
        emit_shockwave_ring(fb, &cam, blast_pos, 0.02f, 0.16f, -blast_spin * 1.25f, 0xffffe8b0u);
    }
    if (impact_age >= 0.0f && impact_age < 1.3f) {
        const float r = 0.14f + impact_age * 2.2f;
        const float ring_w = (fb->act == 4u) ? 0.12f : (r * 0.28f);

        emit_shockwave_ring(fb, &cam, impact_pos,
                            (r > ring_w) ? (r - ring_w) : 0.02f, r,
                            impact_age * 4.0f, 0x70fff080u);
        emit_sparks_burst(fb, &cam, impact_pos, impact_age, 1.3f, 0xd0ffe868u);
    }
    if (speed_line_alpha > 0.08f) {
        emit_speed_lines(fb, speed_line_alpha * 0.7f, t_s * 14.0f);
    }
}

static void submit_tri_list(const pvr_poly_hdr_t *hdr, const tri2d_t *arr, uint32_t cnt) {
    uint32_t i;
    uint32_t sq;

    if (cnt == 0u) {
        return;
    }
    sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, hdr);
    for (i = 0u; i < cnt; i++) {
        const tri2d_t *t = &arr[i];

        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                              t->x[0], t->y[0], t->iw[0], 0.0f, 0.0f, t->col[0]);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                              t->x[1], t->y[1], t->iw[1], 0.0f, 0.0f, t->col[1]);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL,
                              t->x[2], t->y[2], t->iw[2], 0.0f, 0.0f, t->col[2]);
    }
    sh4der_sqsend_end(sq);
}

static void submit_cloud_list(const cloud_quad2d_t *arr, uint32_t cnt, uint8_t target_cmp) {
    uint32_t i;
    const pvr_poly_hdr_t *hdr = (target_cmp == 0u) ? &hdr_cloud_sea : &hdr_cloud_fg;

    for (i = 0u; i < cnt; i++) {
        const cloud_quad2d_t *q = &arr[i];
        uint32_t sq;

        if (q->depth_cmp != target_cmp) {
            continue;
        }
        sq = sh4der_sqsend_begin();
        sq = sh4der_sqsend_hdr(sq, hdr);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                              q->x[0], q->y[0], q->iw[0], q->u[0], q->v[0], q->col[0]);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                              q->x[1], q->y[1], q->iw[1], q->u[1], q->v[1], q->col[1]);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                              q->x[2], q->y[2], q->iw[2], q->u[2], q->v[2], q->col[2]);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL,
                              q->x[3], q->y[3], q->iw[3], q->u[3], q->v[3], q->col[3]);
        sh4der_sqsend_end(sq);
    }
}

static void record_stats(uint64_t t0, uint64_t t1, uint32_t *cpu_us, uint32_t *gpu_us) {
    pvr_stats_t st;

    if (cpu_us) {
        *cpu_us = (uint32_t)(t1 - t0);
    }
    if (gpu_us && pvr_get_stats(&st) == 0) {
        *gpu_us = (uint32_t)(st.rnd_last_time / 1000u);
    }
}

static void render_cloud_rtt(const frame_buf_t *fb, uint32_t *cpu_us, uint32_t *gpu_us) {
    const uint32_t saved_cfg2 = PVR_GET(PVR_FB_CFG_2);
    uint64_t t0;
    uint64_t t1;

    sh4der_tilecut_begin(&cut, CLOUD_TW, CLOUD_TH);
    PVR_SET(PVR_FB_CFG_2, CFG2_565_NODITHER);
    t0 = timer_us_gettime64();
    pvr_scene_begin_rtt(rtt_cloud, CLOUD_W, CLOUD_PAD_H, CLOUD_TEX_SIDE);
    sh4der_pvrx_scene_begun();
    hacc_vol_cloud_emit(&shdr_cloud, (float)CLOUD_W, (float)CLOUD_H,
                        fb->wind_u, fb->wind_v, fb->sun_du, fb->sun_dv,
                        COL_CLD_SKY_ADD, COL_CLD_SUN);
    sh4der_pvrx_scene_finish();
    t1 = timer_us_gettime64();
    sh4der_pvrx_wait_idle();
    PVR_SET(PVR_FB_CFG_2, saved_cfg2);
    sh4der_tilecut_end(&cut);
    record_stats(t0, t1, cpu_us, gpu_us);
}

static void render_scene_rtt(const frame_buf_t *fb, uint32_t *cpu_us, uint32_t *gpu_us) {
    const uint32_t saved_cfg2 = PVR_GET(PVR_FB_CFG_2);
    uint64_t t0;
    uint64_t t1;

    sh4der_tilecut_begin(&cut, RTT_TW, RTT_TH);
    PVR_SET(PVR_FB_CFG_2, CFG2_565_NODITHER);
    t0 = timer_us_gettime64();
    pvr_scene_begin_rtt(rtt_scene, RTT_W, RTT_PAD_H, RTT_TEX_W);
    sh4der_pvrx_scene_begun();

    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_shdr_send_rect(&hdr_sky_op, 0.0f, 0.0f, (float)RTT_W, (float)RTT_H * 0.56f, 0.01f,
                        0.0f, 0.0f, 1.0f, 1.0f, fb->sky_top, COL_SKY_MID);
    hacc_shdr_send_rect(&hdr_sky_op, 0.0f, (float)RTT_H * 0.56f, (float)RTT_W, (float)RTT_H, 0.01f,
                        0.0f, 0.0f, 1.0f, 1.0f, COL_SKY_MID, fb->sky_bot);
    submit_tri_list(&hdr_geom_op, fb->op_tris, fb->op_count);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    submit_cloud_list(fb->clouds, fb->cloud_count, 0u);
    submit_cloud_list(fb->clouds, fb->cloud_count, 1u);
    submit_tri_list(&hdr_geom_tr, fb->tr_tris, fb->tr_count);
    pvr_list_finish();

    sh4der_pvrx_scene_finish();
    t1 = timer_us_gettime64();
    sh4der_pvrx_wait_idle();
    PVR_SET(PVR_FB_CFG_2, saved_cfg2);
    sh4der_tilecut_end(&cut);
    record_stats(t0, t1, cpu_us, gpu_us);
}

static void render_post_rtt(const frame_buf_t *fb, uint32_t *cpu_us, uint32_t *gpu_us) {
    const uint32_t saved_cfg2 = PVR_GET(PVR_FB_CFG_2);
    const float du = 1.4f / (float)RTT_TEX_W;
    const float dv = 1.4f / (float)RTT_TEX_H;
    uint64_t t0;
    uint64_t t1;

    sh4der_tilecut_begin(&cut, RTT_TW, RTT_TH);
    PVR_SET(PVR_FB_CFG_2, CFG2_565_NODITHER);
    t0 = timer_us_gettime64();
    pvr_scene_begin_rtt(rtt_post, RTT_W, RTT_PAD_H, RTT_TEX_W);
    sh4der_pvrx_scene_begun();
    hacc_cel_ink_emit(&shdr_cel, (float)RTT_W, (float)RTT_H,
                      U_SCENE_MAX, V_SCENE_MAX, du, dv,
                      fb->bloom_thr, fb->impact_invert);
    sh4der_pvrx_scene_finish();
    t1 = timer_us_gettime64();
    sh4der_pvrx_wait_idle();
    PVR_SET(PVR_FB_CFG_2, saved_cfg2);
    sh4der_tilecut_end(&cut);
    record_stats(t0, t1, cpu_us, gpu_us);
}

static void kick_screen_present(const frame_buf_t *fb, uint32_t *cpu_us) {
    static const char *const act_labels[5] = {
        "ACT 1: POWER UP & CLASH",
        "ACT 2: VOLUMETRIC CLOUD FIGHT",
        "ACT 3: KI BLAST COUNTER",
        "ACT 4: MEGA FACE PUNCH!",
        "ACT 5: CLOUD-SMASH FINISH"
    };
    const uint32_t act = (fb->act < 5u) ? fb->act : 4u;
    uint64_t t0;
    uint64_t t1;

    t0 = timer_us_gettime64();
    sh4der_pvrx_scene_begin();

    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_shdr_send_rect(&hdr_present_op, 0.0f, 0.0f, SCR_W, SCR_H, 1.0f,
                        U_DISP_0, V_DISP_0, U_DISP_1, V_DISP_1, COL_WHITE, COL_WHITE);
    hacc_shdr_send_rect(&hdr_hud_op, 0.0f, 0.0f, SCR_W, 64.0f, 10.0f,
                        0.0f, 0.0f, 1.0f, 1.0f, COL_BLACK, COL_BLACK);
    hacc_shdr_send_rect(&hdr_hud_op, 0.0f, 64.0f, SCR_W, 67.0f, 11.0f,
                        0.0f, 0.0f, 1.0f, 1.0f, COL_HUD_BORDER, COL_HUD_BORDER);
    hacc_shdr_send_rect(&hdr_hud_op, 12.0f, 444.0f, 412.0f, 446.0f, 11.0f,
                        0.0f, 0.0f, 1.0f, 1.0f, COL_HUD_BORDER, COL_HUD_BORDER);
    hacc_shdr_send_rect(&hdr_hud_op, 12.0f, 446.0f, 412.0f, 476.0f, 10.0f,
                        0.0f, 0.0f, 1.0f, 1.0f, COL_BLACK, COL_BLACK);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    draw_text(14.0f,   6.0f, 13.0f, 24.0f, 20.0f, COL_HUD_TITLE,
              "HACC: VOL CLOUDS + CEL-INK + SH4 OVERLAP");
    draw_text(14.0f,  35.0f, 13.0f, 24.0f, 20.0f, COL_HUD_TEXT, hud_perf_line);
    draw_text(20.0f, 448.0f, 13.0f, 24.0f, 20.0f, COL_HUD_ACT,  act_labels[act]);
    pvr_list_finish();

    sh4der_pvrx_scene_finish();
    t1 = timer_us_gettime64();
    if (cpu_us) {
        *cpu_us = (uint32_t)(t1 - t0);
    }
}

static char *put_str(char *p, const char *s) {
    while (*s) {
        *p++ = *s++;
    }
    return p;
}

static char *put_uint(char *p, uint32_t v) {
    char buf[12];
    uint32_t n = 0u;

    if (v == 0u) {
        *p++ = '0';
        return p;
    }
    while (v > 0u) {
        buf[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0u) {
        *p++ = buf[--n];
    }
    return p;
}

static char *put_ms(char *p, uint32_t us) {
    const uint32_t cs = (us + 5u) / 10u;
    const uint32_t whole = cs / 100u;
    const uint32_t frac = cs % 100u;

    p = put_uint(p, whole);
    *p++ = '.';
    *p++ = (char)('0' + (frac / 10u));
    *p++ = (char)('0' + (frac % 10u));
    return p;
}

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
    uint32_t fps;
    char *p = hud_perf_line;

    sim_and_build_frame(138u, &frame_buf[0]);
    for (k = 0u; k < CAL_FRAMES; k++) {
        uint32_t c0 = 0u, g0 = 0u, c1 = 0u, g1 = 0u, c2 = 0u, g2 = 0u, c3 = 0u;
        uint64_t ts0, ts1, tw0, tw1;
        pvr_stats_t st;

        vid_waitvbl();
        render_cloud_rtt(&frame_buf[0], &c0, &g0);
        render_scene_rtt(&frame_buf[0], &c1, &g1);
        render_post_rtt(&frame_buf[0], &c2, &g2);
        vid_waitvbl();
        kick_screen_present(&frame_buf[0], &c3);

        ts0 = timer_us_gettime64();
        sim_and_build_frame(340u + k, &frame_buf[1]);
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
    fps = (gpu_avg <= 16667u) ? 60u : (1000000u / gpu_avg);

    p = put_str(p, "SH4 ");
    p = put_ms(p, sim_avg);
    p = put_str(p, "ms(OVR)  GPU ");
    p = put_ms(p, gpu_avg);
    p = put_str(p, "ms  ");
    p = put_uint(p, fps);
    p = put_str(p, " FPS");
    *p = '\0';

    printf("CAL SH4_SIM_OVR=%luus SH4_SUBMIT=%luus(p0=%lu,p1=%lu,p2=%lu,p3=%lu) WAIT_POST=%luus\n",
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
static void snap_story_frame(uint32_t frame_idx, const char *name) {
    uint32_t i;

    sim_and_build_frame(frame_idx, &frame_buf[0]);
    render_cloud_rtt(&frame_buf[0], NULL, NULL);
    render_scene_rtt(&frame_buf[0], NULL, NULL);
    render_post_rtt(&frame_buf[0], NULL, NULL);
    for (i = 0u; i < FULL_WAIT_FRAMES; i++) {
        kick_screen_present(&frame_buf[0], NULL);
        sh4der_pvrx_wait_idle();
        vid_waitvbl();
    }
    vid_waitvbl();
    sh4der_netshot(name);
}
#endif

static int start_pressed(void) {
    maple_device_t *dev = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
    cont_state_t *st;

    if (!dev) {
        return 0;
    }
    st = (cont_state_t *)maple_dev_status(dev);
    return st && ((st->buttons & CONT_START) != 0u);
}

static void run_20s_parallel_fight(void) {
    uint32_t cur = 0u;
    uint32_t f;
    uint64_t t_start;
    uint64_t t_end;
    uint32_t wall_us;
    uint32_t fps_x10;
    uint32_t frames_done = 0u;

    sim_and_build_frame(0u, &frame_buf[0]);
    t_start = timer_us_gettime64();

    for (f = 0u; f < TOTAL_FRAMES; f++) {
        const uint32_t next = 1u - cur;

        if (start_pressed()) {
            break;
        }
        render_cloud_rtt(&frame_buf[cur], NULL, NULL);
        render_scene_rtt(&frame_buf[cur], NULL, NULL);
        render_post_rtt(&frame_buf[cur], NULL, NULL);
        kick_screen_present(&frame_buf[cur], NULL);

        /* Run SH-4 fight physics + 3D cel projection IN PARALLEL with Pass 3. */
        if (f + 1u < TOTAL_FRAMES) {
            sim_and_build_frame(f + 1u, &frame_buf[next]);
        }
        sh4der_pvrx_wait_idle();
        cur = next;
        frames_done++;
    }

    t_end = timer_us_gettime64();
    wall_us = (uint32_t)(t_end - t_start);
    fps_x10 = (wall_us > 0u)
            ? (uint32_t)(((uint64_t)frames_done * 10000000ull) / wall_us)
            : 0u;
    printf("LIVE FIGHT: frames=%lu wall_ms=%lu fps=%lu.%lu\n",
           (unsigned long)frames_done,
           (unsigned long)(wall_us / 1000u),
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
    font_tex  = pvr_mem_malloc(FONT_BYTES);

    if (!tex_noise || !rtt_cloud || !rtt_scene || !rtt_post ||
        !font_tex || cut.n < SH4DER_TILECUT_TABLES) {
        printf("hacc_anime_fight: setup FAILED\n");
        goto cleanup;
    }

    build_noise_texture();
    build_font_atlas();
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
    sh4der_tilecut_end(&cut);
    sh4der_pvrx_wait_idle();
    sh4der_pvrx_ta_errors(&ta_now);
    printf("hacc_anime_fight: ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", sh4der_pvrx_ta_opb_switches());

    if (font_tex) {
        pvr_mem_free(font_tex);
    }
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
