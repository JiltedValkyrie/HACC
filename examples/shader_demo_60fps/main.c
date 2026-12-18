/* HACC (Holly ACC2): Locked 60 FPS single-view 3D scene + 4 PVR2 shaders */

#include <kos.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_tilecut.h"
#include "sh4der_sqsend.h"
#ifdef HACC_NETSHOT_PREFIX
#include "sh4der_netload.h"
#endif
#include <sh4zam/shz_sh4zam.h>
#include <arch/timer.h>
#include <stdint.h>
#include <stdio.h>

#define RTT_TEX_W           256u
#define RTT_TEX_H           256u
#define RTT_BYTES           (RTT_TEX_W * 260u * 2u)
#define RTT_W               224u
#define RTT_H               168u
#define RTT_PAD_H           170u
#define RTT_TW              7u
#define RTT_TH              6u
#define SCR_W               640.0f
#define SCR_H               480.0f

#define U_MAX               ((float)RTT_W / (float)RTT_TEX_W)
#define V_MAX               ((float)RTT_H / (float)RTT_TEX_H)
#define U_DISP_0            (2.0f / (float)RTT_TEX_W)
#define V_DISP_0            (2.0f / (float)RTT_TEX_H)
#define U_DISP_1            ((float)(RTT_W - 2u) / (float)RTT_TEX_W)
#define V_DISP_1            ((float)(RTT_H - 2u) / (float)RTT_TEX_H)

#define FONT_TEX_SIDE       256u
#define FONT_BYTES          (FONT_TEX_SIDE * FONT_TEX_SIDE * 2u)
#define GLYPH_W             12u
#define GLYPH_BOLD_W        13u
#define GLYPH_H             24u
#define GLYPH_CELL_W        16u
#define FONT_FIRST_CH       32u
#define FONT_LAST_CH        127u

#define CFG2_565_NODITHER   0x00000001u
#define CLAMP_THERM_LO      0x00ff20d0u
#define CLAMP_THERM_HI      0x0070e058u
#define CLAMP_OPEN_LO       0x00000000u
#define CLAMP_OPEN_HI       0xffffffffu

#define CAL_FRAMES          16u
#define FRAMES_PER_MODE     300u
#define FULL_WAIT_FRAMES    3u
#define SHOT_ANGLE          0.16f
#define FRAME_BUDGET_US     16667u
#define SCREEN_TW           20u
#define SCREEN_TH           15u
#define TILECUT_TRIES       6u
#define VBUF_BYTES          (1024u * 1024u)
#define OPB_OVERFLOW        3

#define SPHERE_SLICES       16u
#define SPHERE_STACKS       12u
#define SPHERE_RAD          1.00f
#define FLOOR_GRID          8u
#define DEMO_PI             3.14159265f
#define DEMO_TAU            6.28318530f
#define FOCAL_X             160.0f
#define FOCAL_Y             160.0f
#define RTT_CX              112.0f
#define RTT_CY              96.0f

#define COL_WHITE           0xffffffffu
#define COL_BLACK           0xff000000u
#define COL_SKY_TOP         0xff0b1228u
#define COL_SKY_BOT         0xff283e72u
#define COL_AVG2_WEIGHT     0xff808080u
#define COL_NEON_TINT       0xff28f8ffu
#define COL_BRIGHT_THR      0xff888888u
#define COL_HUD_BORDER      0xff00e8ffu
#define COL_HUD_TITLE       0xfffff040u
#define COL_HUD_TEXT        0xffffffffu
#define COL_HUD_HINT        0xff90f4ffu

enum demo_mode {
    MODE_RAW = 0,
    MODE_NEON,
    MODE_COMIC,
    MODE_THERMAL,
    MODE_COUNT
};

typedef struct {
    float    sx;
    float    sy;
    float    iw;
    uint32_t argb;
} proj_vtx_t;

typedef struct {
    uint32_t cpu_us;
    uint32_t gpu_us;
    uint32_t cpu_p1_us;
    uint32_t cpu_p2_us;
    uint32_t cpu_p3_us;
    uint32_t gpu_p1_us;
    uint32_t gpu_p2_us;
    uint32_t gpu_p3_us;
} mode_timing_t;

static uint16_t font_ram[FONT_TEX_SIDE * FONT_TEX_SIDE] __attribute__((aligned(32)));
static uint16_t glyph_tmp[GLYPH_W * GLYPH_H];

static pvr_ptr_t rtt_scene;
static pvr_ptr_t rtt_post;
static pvr_ptr_t font_tex;
static sh4der_tilecut_t cut;
static mode_timing_t timings[MODE_COUNT];
static char timing_lines[MODE_COUNT][48];

static pvr_poly_hdr_t hdr_sky;
static pvr_poly_hdr_t hdr_world;
static pvr_poly_hdr_t hdr_tex_op;
static pvr_poly_hdr_t hdr_tex_clamp;
static pvr_poly_hdr_t hdr_post_op;
static pvr_poly_hdr_t hdr_tex_acc2_load;
static pvr_poly_hdr_t hdr_tex_acc2_add;
static pvr_poly_hdr_t hdr_tex_mul_r0;
static pvr_poly_hdr_t hdr_col_inv;
static pvr_poly_hdr_t hdr_col_add_acc2;
static pvr_poly_hdr_t hdr_col_mul_r0;
static pvr_poly_hdr_t hdr_col_mul_acc2;
static pvr_poly_hdr_t hdr_r1_load;
static pvr_poly_hdr_t hdr_r1_inv;
static pvr_poly_hdr_t hdr_r1_add_col;
static pvr_poly_hdr_t hdr_hud_op;
static pvr_poly_hdr_t hdr_hud_font;

static void send_rect(const pvr_poly_hdr_t *hdr, float x0, float y0, float x1, float y1,
                      float z, float u0, float v0, float u1, float v1,
                      uint32_t c_top, uint32_t c_bot) {
    uint32_t sq = sh4der_sqsend_begin();

    sq = sh4der_sqsend_hdr(sq, hdr);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     x0, y0, z, u0, v0, c_top);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     x1, y0, z, u1, v0, c_top);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     x0, y1, z, u0, v1, c_bot);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, x1, y1, z, u1, v1, c_bot);
    sh4der_sqsend_end(sq);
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

static void compile_shaders(void) {
    pvr_poly_cxt_t cxt;
    const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;
    const int font_fmt = PVR_TXRFMT_ARGB4444 | PVR_TXRFMT_NONTWIDDLED;

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    pvr_poly_compile(&hdr_sky, &cxt);

    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    pvr_poly_compile(&hdr_hud_op, &cxt);

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.shading = PVR_SHADE_GOURAUD;
    cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
    cxt.depth.write = PVR_DEPTHWRITE_ENABLE;
    pvr_poly_compile(&hdr_world, &cxt);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, fmt, (int)RTT_TEX_W, (int)RTT_TEX_H,
                     rtt_scene, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_compile(&hdr_tex_op, &cxt);

    cxt.gen.color_clamp = true;
    pvr_poly_compile(&hdr_tex_clamp, &cxt);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, fmt, (int)RTT_TEX_W, (int)RTT_TEX_H,
                     rtt_post, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_compile(&hdr_post_op, &cxt);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, fmt, (int)RTT_TEX_W, (int)RTT_TEX_H,
                     rtt_scene, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;

    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ZERO;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = true;
    pvr_poly_compile(&hdr_tex_acc2_load, &cxt);

    cxt.blend.dst = PVR_BLEND_ONE;
    pvr_poly_compile(&hdr_tex_acc2_add, &cxt);

    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ZERO;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = true;
    pvr_poly_compile(&hdr_r1_load, &cxt);

    cxt.blend.src = PVR_BLEND_ZERO;
    cxt.blend.dst = PVR_BLEND_DESTCOLOR;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&hdr_tex_mul_r0, &cxt);

    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;

    cxt.blend.src = PVR_BLEND_INVDESTCOLOR;
    cxt.blend.dst = PVR_BLEND_ZERO;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&hdr_col_inv, &cxt);

    cxt.blend.dst_enable = true;
    pvr_poly_compile(&hdr_r1_inv, &cxt);

    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ONE;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = true;
    pvr_poly_compile(&hdr_r1_add_col, &cxt);

    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ONE;
    cxt.blend.src_enable = true;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&hdr_col_add_acc2, &cxt);

    cxt.blend.src = PVR_BLEND_DESTCOLOR;
    cxt.blend.dst = PVR_BLEND_ONE;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&hdr_col_mul_r0, &cxt);

    cxt.blend.src = PVR_BLEND_ZERO;
    cxt.blend.dst = PVR_BLEND_DESTCOLOR;
    cxt.blend.src_enable = false;
    cxt.blend.dst_enable = false;
    pvr_poly_compile(&hdr_col_mul_acc2, &cxt);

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

static uint32_t clamp_u8(float v) {
    if (v <= 0.0f) {
        return 0u;
    }
    if (v >= 1.0f) {
        return 255u;
    }
    return (uint32_t)(v * 255.0f);
}

static uint32_t pack_argb(float r, float g, float b) {
    const uint32_t ri = clamp_u8(r);
    const uint32_t gi = clamp_u8(g);
    const uint32_t bi = clamp_u8(b);

    return 0xff000000u | (ri << 16) | (gi << 8) | bi;
}

static void project_pt(float wx, float wy, float wz, proj_vtx_t *out, uint32_t argb) {
    const float iw = shz_invf(wz);

    out->sx = RTT_CX + wx * FOCAL_X * iw;
    out->sy = RTT_CY - wy * FOCAL_Y * iw;
    out->iw = iw;
    out->argb = argb;
}

static void draw_checker_floor(float phase) {
    uint32_t ix;
    uint32_t iz;
    const float x_off = shz_sincosf(phase * 0.5f).sin * 0.6f;

    for (iz = 0u; iz < FLOOR_GRID; iz++) {
        const float z0 = 2.4f + (float)iz * 0.85f;
        const float z1 = z0 + 0.85f;

        for (ix = 0u; ix < FLOOR_GRID; ix++) {
            const float x0 = -3.6f + (float)ix * 0.9f + x_off;
            const float x1 = x0 + 0.9f;
            const uint32_t even = (ix + iz) & 1u;
            const float fade = 1.0f - (float)iz * 0.08f;
            uint32_t col;
            proj_vtx_t v[4];
            uint32_t sq;

            if (even) {
                col = pack_argb(0.95f * fade, 0.88f * fade, 0.68f * fade);
            } else {
                col = pack_argb(0.10f * fade, 0.34f * fade, 0.52f * fade);
            }
            project_pt(x0, -1.25f, z0, &v[0], col);
            project_pt(x1, -1.25f, z0, &v[1], col);
            project_pt(x0, -1.25f, z1, &v[2], col);
            project_pt(x1, -1.25f, z1, &v[3], col);

            sq = sh4der_sqsend_begin();
            sq = sh4der_sqsend_hdr(sq, &hdr_world);
            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     v[0].sx, v[0].sy, v[0].iw, 0.0f, 0.0f, col);
            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     v[1].sx, v[1].sy, v[1].iw, 0.0f, 0.0f, col);
            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     v[2].sx, v[2].sy, v[2].iw, 0.0f, 0.0f, col);
            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, v[3].sx, v[3].sy, v[3].iw, 0.0f, 0.0f, col);
            sh4der_sqsend_end(sq);
        }
    }
}

static void draw_lit_sphere(float angle) {
    uint32_t st;
    uint32_t sl;
    const float lx = 0.577f;
    const float ly = 0.577f;
    const float lz = -0.577f;
    const float cz = 3.95f;
    const float cy = 0.15f;

    for (st = 0u; st < SPHERE_STACKS; st++) {
        const float p0 = DEMO_PI * (float)st / (float)SPHERE_STACKS;
        const float p1 = DEMO_PI * (float)(st + 1u) / (float)SPHERE_STACKS;
        const shz_sincos_t sp0 = shz_sincosf(p0);
        const shz_sincos_t sp1 = shz_sincosf(p1);
        const float band = (st & 1u) ? 1.0f : 0.72f;
        uint32_t sq = sh4der_sqsend_begin();

        sq = sh4der_sqsend_hdr(sq, &hdr_world);
        for (sl = 0u; sl <= SPHERE_SLICES; sl++) {
            const float th = angle + DEMO_TAU * (float)sl / (float)SPHERE_SLICES;
            const shz_sincos_t sth = shz_sincosf(th);
            const float nx0 = sp0.sin * sth.cos;
            const float ny0 = sp0.cos;
            const float nz0 = sp0.sin * sth.sin;
            const float nx1 = sp1.sin * sth.cos;
            const float ny1 = sp1.cos;
            const float nz1 = sp1.sin * sth.sin;
            float d0 = nx0 * lx + ny0 * ly + nz0 * lz;
            float d1 = nx1 * lx + ny1 * ly + nz1 * lz;
            float spc0;
            float spc1;
            float rim0;
            float rim1;
            uint32_t c0;
            uint32_t c1;
            proj_vtx_t v0;
            proj_vtx_t v1;
            const uint32_t flags = (sl == SPHERE_SLICES) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;

            if (d0 < 0.0f) {
                d0 = 0.0f;
            }
            if (d1 < 0.0f) {
                d1 = 0.0f;
            }
            spc0 = d0 * d0 * d0 * d0 * d0 * d0;
            spc1 = d1 * d1 * d1 * d1 * d1 * d1;
            rim0 = 1.0f + nz0;
            rim1 = 1.0f + nz1;
            if (rim0 < 0.0f) {
                rim0 = 0.0f;
            }
            if (rim1 < 0.0f) {
                rim1 = 0.0f;
            }
            rim0 = rim0 * rim0 * 0.45f;
            rim1 = rim1 * rim1 * 0.45f;

            c0 = pack_argb((0.15f + 0.90f * d0) * band + spc0 + 0.1f * rim0,
                           (0.10f + 0.62f * d0) * band + spc0 + 0.45f * rim0,
                           (0.18f + 0.20f * d0) * band + spc0 + 0.95f * rim0);
            c1 = pack_argb((0.15f + 0.90f * d1) * band + spc1 + 0.1f * rim1,
                           (0.10f + 0.62f * d1) * band + spc1 + 0.45f * rim1,
                           (0.18f + 0.20f * d1) * band + spc1 + 0.95f * rim1);

            project_pt(SPHERE_RAD * nx0, cy + SPHERE_RAD * ny0, cz + SPHERE_RAD * nz0, &v0, c0);
            project_pt(SPHERE_RAD * nx1, cy + SPHERE_RAD * ny1, cz + SPHERE_RAD * nz1, &v1, c1);
            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, v0.sx, v0.sy, v0.iw, 0.0f, 0.0f, v0.argb);
            sq = sh4der_sqsend_vtx(sq, flags,          v1.sx, v1.sy, v1.iw, 0.0f, 0.0f, v1.argb);
        }
        sh4der_sqsend_end(sq);
    }
}

static void draw_orbit_cube(float angle) {
    static const float cv[8][3] = {
        { -0.34f, -0.34f, -0.34f }, {  0.34f, -0.34f, -0.34f },
        {  0.34f,  0.34f, -0.34f }, { -0.34f,  0.34f, -0.34f },
        { -0.34f, -0.34f,  0.34f }, {  0.34f, -0.34f,  0.34f },
        {  0.34f,  0.34f,  0.34f }, { -0.34f,  0.34f,  0.34f }
    };
    static const uint8_t cf[6][4] = {
        { 0, 1, 3, 2 }, { 5, 4, 6, 7 }, { 4, 0, 7, 3 },
        { 1, 5, 2, 6 }, { 3, 2, 7, 6 }, { 4, 5, 0, 1 }
    };
    static const uint32_t cc[6] = {
        0xffff4848u, 0xff48ff78u, 0xffffd840u,
        0xff48b8ffu, 0xffffffffu, 0xffff60e0u
    };
    const shz_sincos_t orb = shz_sincosf(angle * 1.4f);
    const shz_sincos_t rot = shz_sincosf(angle * 2.1f);
    const float cx = orb.cos * 1.55f;
    const float cy = 0.25f + orb.sin * 0.35f;
    const float cz = 3.55f - orb.sin * 0.90f;
    proj_vtx_t pv[8];
    uint32_t i;

    for (i = 0u; i < 8u; i++) {
        const float rx = cv[i][0] * rot.cos - cv[i][2] * rot.sin;
        const float rz = cv[i][0] * rot.sin + cv[i][2] * rot.cos;
        const float ry = cv[i][1] * rot.cos - rz * rot.sin;
        const float zz = cv[i][1] * rot.sin + rz * rot.cos;

        project_pt(cx + rx, cy + ry, cz + zz, &pv[i], COL_WHITE);
    }
    for (i = 0u; i < 6u; i++) {
        const proj_vtx_t *a = &pv[cf[i][0]];
        const proj_vtx_t *b = &pv[cf[i][1]];
        const proj_vtx_t *c = &pv[cf[i][2]];
        const proj_vtx_t *d = &pv[cf[i][3]];
        const uint32_t col = cc[i];
        uint32_t sq = sh4der_sqsend_begin();

        sq = sh4der_sqsend_hdr(sq, &hdr_world);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     a->sx, a->sy, a->iw, 0.0f, 0.0f, col);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     b->sx, b->sy, b->iw, 0.0f, 0.0f, col);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     c->sx, c->sy, c->iw, 0.0f, 0.0f, col);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, d->sx, d->sy, d->iw, 0.0f, 0.0f, col);
        sh4der_sqsend_end(sq);
    }
}

static void record_pass_stats(uint64_t t0, uint64_t t1,
                              uint32_t *cpu_us_out, uint32_t *gpu_us_out) {
    pvr_stats_t st;

    if (cpu_us_out) {
        *cpu_us_out = (uint32_t)(t1 - t0);
    }
    if (gpu_us_out && pvr_get_stats(&st) == 0) {
        *gpu_us_out = (uint32_t)(st.rnd_last_time / 1000u);
    }
}

static void render_scene_rtt(float angle, uint32_t *cpu_us_out, uint32_t *gpu_us_out) {
    const uint32_t saved_cfg2 = PVR_GET(PVR_FB_CFG_2);
    uint64_t t0;
    uint64_t t1;

    sh4der_tilecut_begin(&cut, RTT_TW, RTT_TH);
    PVR_SET(PVR_FB_CFG_2, CFG2_565_NODITHER);
    t0 = timer_us_gettime64();
    pvr_scene_begin_rtt(rtt_scene, RTT_W, RTT_PAD_H, RTT_TEX_W);
    sh4der_pvrx_scene_begun();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_rect(&hdr_sky, 0.0f, 0.0f, (float)RTT_W, (float)RTT_H, 0.01f,
              0.0f, 0.0f, 1.0f, 1.0f, COL_SKY_TOP, COL_SKY_BOT);
    draw_checker_floor(angle);
    draw_lit_sphere(angle);
    draw_orbit_cube(angle);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    t1 = timer_us_gettime64();
    sh4der_pvrx_wait_idle();
    PVR_SET(PVR_FB_CFG_2, saved_cfg2);
    sh4der_tilecut_end(&cut);
    record_pass_stats(t0, t1, cpu_us_out, gpu_us_out);
}

static void emit_edge_extract_tr(float x0, float y0, float x1, float y1, float z0) {
    const float d = 1.5f / (float)RTT_TEX_W;

    send_rect(&hdr_tex_acc2_load, x0, y0, x1, y1, z0 + 0.0f,
              -d, -d, U_MAX - d, V_MAX - d, COL_AVG2_WEIGHT, COL_AVG2_WEIGHT);
    send_rect(&hdr_tex_acc2_add,  x0, y0, x1, y1, z0 + 1.0f,
               d,  d, U_MAX + d, V_MAX + d, COL_AVG2_WEIGHT, COL_AVG2_WEIGHT);
    send_rect(&hdr_col_inv,       x0, y0, x1, y1, z0 + 2.0f,
              0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE, COL_WHITE);
    send_rect(&hdr_col_add_acc2,  x0, y0, x1, y1, z0 + 3.0f,
              0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE, COL_WHITE);
    send_rect(&hdr_col_inv,       x0, y0, x1, y1, z0 + 4.0f,
              0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE, COL_WHITE);
    send_rect(&hdr_col_mul_r0,    x0, y0, x1, y1, z0 + 5.0f,
              0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE, COL_WHITE);
    send_rect(&hdr_col_mul_r0,    x0, y0, x1, y1, z0 + 6.0f,
              0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE, COL_WHITE);
}

static void emit_thermal_tr(float x0, float y0, float x1, float y1, float z0) {
    send_rect(&hdr_r1_load,      x0, y0, x1, y1, z0 + 0.0f,
              0.0f, 0.0f, U_MAX, V_MAX, COL_WHITE, COL_WHITE);
    send_rect(&hdr_r1_inv,       x0, y0, x1, y1, z0 + 1.0f,
              0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE, COL_WHITE);
    send_rect(&hdr_r1_add_col,   x0, y0, x1, y1, z0 + 2.0f,
              0.0f, 0.0f, 1.0f, 1.0f, COL_BRIGHT_THR, COL_BRIGHT_THR);
    send_rect(&hdr_r1_inv,       x0, y0, x1, y1, z0 + 3.0f,
              0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE, COL_WHITE);
    send_rect(&hdr_col_add_acc2, x0, y0, x1, y1, z0 + 4.0f,
              0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE, COL_WHITE);
}

static void render_post_rtt(enum demo_mode mode, uint32_t *cpu_us_out, uint32_t *gpu_us_out) {
    const uint32_t saved_cfg2 = PVR_GET(PVR_FB_CFG_2);
    const float w = (float)RTT_W;
    const float h = (float)RTT_H;
    uint64_t t0;
    uint64_t t1;

    sh4der_tilecut_begin(&cut, RTT_TW, RTT_TH);
    PVR_SET(PVR_FB_CFG_2, CFG2_565_NODITHER);
    t0 = timer_us_gettime64();
    pvr_scene_begin_rtt(rtt_post, RTT_W, RTT_PAD_H, RTT_TEX_W);
    sh4der_pvrx_scene_begun();

    pvr_list_begin(PVR_LIST_OP_POLY);
    if (mode == MODE_THERMAL) {
        send_rect(&hdr_tex_clamp, 0.0f, 0.0f, w, h, 1.0f,
                  0.0f, 0.0f, U_MAX, V_MAX, COL_WHITE, COL_WHITE);
    } else {
        send_rect(&hdr_tex_op, 0.0f, 0.0f, w, h, 1.0f,
                  0.0f, 0.0f, U_MAX, V_MAX, COL_WHITE, COL_WHITE);
    }
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    if (mode == MODE_NEON) {
        emit_edge_extract_tr(0.0f, 0.0f, w, h, 2.0f);
        send_rect(&hdr_col_mul_acc2, 0.0f, 0.0f, w, h, 9.0f,
                  0.0f, 0.0f, 1.0f, 1.0f, COL_NEON_TINT, COL_NEON_TINT);
    } else if (mode == MODE_COMIC) {
        emit_edge_extract_tr(0.0f, 0.0f, w, h, 2.0f);
        send_rect(&hdr_col_inv, 0.0f, 0.0f, w, h, 9.0f,
                  0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE, COL_WHITE);
        send_rect(&hdr_tex_mul_r0, 0.0f, 0.0f, w, h, 10.0f,
                  0.0f, 0.0f, U_MAX, V_MAX, COL_WHITE, COL_WHITE);
    } else if (mode == MODE_THERMAL) {
        emit_thermal_tr(0.0f, 0.0f, w, h, 2.0f);
    }
    pvr_list_finish();

    sh4der_pvrx_scene_finish();
    t1 = timer_us_gettime64();
    sh4der_pvrx_wait_idle();
    PVR_SET(PVR_FB_CFG_2, saved_cfg2);
    sh4der_tilecut_end(&cut);
    record_pass_stats(t0, t1, cpu_us_out, gpu_us_out);
}

static void render_screen_present(enum demo_mode mode, uint32_t *cpu_us_out, uint32_t *gpu_us_out) {
    static const char *const titles[MODE_COUNT] = {
        "1/4  RAW 3D SCENE (NO SHADER)",
        "2/4  PVR2 NEON EDGE SHADER",
        "3/4  PVR2 COMIC INK SHADER",
        "4/4  PVR2 THERMAL + BLOOM SHADER"
    };
    const pvr_poly_hdr_t *src_hdr = (mode == MODE_RAW) ? &hdr_tex_op : &hdr_post_op;
    uint64_t t0;
    uint64_t t1;

    t0 = timer_us_gettime64();
    sh4der_pvrx_scene_begin();

    pvr_list_begin(PVR_LIST_OP_POLY);
    send_rect(src_hdr, 0.0f, 0.0f, SCR_W, SCR_H, 1.0f,
              U_DISP_0, V_DISP_0, U_DISP_1, V_DISP_1, COL_WHITE, COL_WHITE);
    send_rect(&hdr_hud_op, 0.0f, 0.0f, SCR_W, 66.0f, 10.0f,
              0.0f, 0.0f, 1.0f, 1.0f, COL_BLACK, COL_BLACK);
    send_rect(&hdr_hud_op, 0.0f, 66.0f, SCR_W, 69.0f, 11.0f,
              0.0f, 0.0f, 1.0f, 1.0f, COL_HUD_BORDER, COL_HUD_BORDER);
    send_rect(&hdr_hud_op, 344.0f, 444.0f, 632.0f, 446.0f, 11.0f,
              0.0f, 0.0f, 1.0f, 1.0f, COL_HUD_BORDER, COL_HUD_BORDER);
    send_rect(&hdr_hud_op, 344.0f, 446.0f, 632.0f, 476.0f, 10.0f,
              0.0f, 0.0f, 1.0f, 1.0f, COL_BLACK, COL_BLACK);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    draw_text( 16.0f,   7.0f, 13.0f, 24.0f, 20.0f, COL_HUD_TITLE, titles[mode]);
    draw_text( 16.0f,  37.0f, 13.0f, 24.0f, 20.0f, COL_HUD_TEXT,  timing_lines[mode]);
    draw_text(354.0f, 448.0f, 13.0f, 24.0f, 20.0f, COL_HUD_HINT,  "A: NEXT  START: EXIT");
    pvr_list_finish();

    sh4der_pvrx_scene_finish();
    t1 = timer_us_gettime64();
    sh4der_pvrx_wait_idle();
    record_pass_stats(t0, t1, cpu_us_out, gpu_us_out);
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

static void calibrate_modes(void) {
    static const char *const mode_names[MODE_COUNT] = {
        "RAW", "NEON", "COMIC", "THERMAL"
    };
    uint32_t m;
    uint32_t k;

    for (m = 0u; m < MODE_COUNT; m++) {
        uint32_t sum_c1 = 0u;
        uint32_t sum_g1 = 0u;
        uint32_t sum_c2 = 0u;
        uint32_t sum_g2 = 0u;
        uint32_t sum_c3 = 0u;
        uint32_t sum_g3 = 0u;
        uint32_t fps;
        char *p = timing_lines[m];

        for (k = 0u; k < CAL_FRAMES; k++) {
            uint32_t c1 = 0u;
            uint32_t g1 = 0u;
            uint32_t c2 = 0u;
            uint32_t g2 = 0u;
            uint32_t c3 = 0u;
            uint32_t g3 = 0u;

            vid_waitvbl();
            render_scene_rtt(SHOT_ANGLE, &c1, &g1);
            if (m != MODE_RAW) {
                render_post_rtt((enum demo_mode)m, &c2, &g2);
            }
            vid_waitvbl();
            render_screen_present((enum demo_mode)m, &c3, &g3);
            sum_c1 += c1;
            sum_g1 += g1;
            sum_c2 += c2;
            sum_g2 += g2;
            sum_c3 += c3;
            sum_g3 += g3;
        }
        timings[m].cpu_p1_us = sum_c1 / CAL_FRAMES;
        timings[m].gpu_p1_us = sum_g1 / CAL_FRAMES;
        timings[m].cpu_p2_us = sum_c2 / CAL_FRAMES;
        timings[m].gpu_p2_us = sum_g2 / CAL_FRAMES;
        timings[m].cpu_p3_us = sum_c3 / CAL_FRAMES;
        timings[m].gpu_p3_us = sum_g3 / CAL_FRAMES;
        timings[m].cpu_us = timings[m].cpu_p1_us + timings[m].cpu_p2_us + timings[m].cpu_p3_us;
        timings[m].gpu_us = timings[m].gpu_p1_us + timings[m].gpu_p2_us + timings[m].gpu_p3_us;

        fps = (timings[m].gpu_us <= FRAME_BUDGET_US) ? 60u : (1000000u / timings[m].gpu_us);
        p = put_str(p, "CPU ");
        p = put_ms(p, timings[m].cpu_us);
        p = put_str(p, "ms  GPU ");
        p = put_ms(p, timings[m].gpu_us);
        p = put_str(p, "ms  ");
        p = put_uint(p, fps);
        p = put_str(p, " FPS");
        *p = '\0';

        printf("TIMING %s: cpu_us=%lu(p1=%lu,p2=%lu,p3=%lu) gpu_us=%lu(p1=%lu,p2=%lu,p3=%lu)\n",
               mode_names[m],
               (unsigned long)timings[m].cpu_us,
               (unsigned long)timings[m].cpu_p1_us,
               (unsigned long)timings[m].cpu_p2_us,
               (unsigned long)timings[m].cpu_p3_us,
               (unsigned long)timings[m].gpu_us,
               (unsigned long)timings[m].gpu_p1_us,
               (unsigned long)timings[m].gpu_p2_us,
               (unsigned long)timings[m].gpu_p3_us);
    }
}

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
        mask |= 1u;
    }
    if ((st->buttons & CONT_A) != 0u || st->rtrig > 128) {
        mask |= 2u;
    }
    return mask;
}

#ifdef HACC_NETSHOT_PREFIX
static void snap_full_mode(enum demo_mode mode, const char *name) {
    uint32_t i;

    render_scene_rtt(SHOT_ANGLE, NULL, NULL);
    if (mode != MODE_RAW) {
        render_post_rtt(mode, NULL, NULL);
    }
    for (i = 0u; i < FULL_WAIT_FRAMES; i++) {
        render_screen_present(mode, NULL, NULL);
        vid_waitvbl();
    }
    vid_waitvbl();
    sh4der_netshot(name);
}
#endif

static void run_live_showcase(void) {
    static const char *const mode_names[MODE_COUNT] = {
        "RAW", "NEON", "COMIC", "THERMAL"
    };
    float angle = 0.0f;
    uint32_t prev_next = 0u;
    uint32_t m;

    for (m = 0u; m < MODE_COUNT; m++) {
        const uint64_t t_start = timer_us_gettime64();
        uint64_t t_end;
        uint32_t wall_us;
        uint32_t fps_x10;
        uint32_t frames = 0u;
        int quit_all = 0;

        while (frames < FRAMES_PER_MODE) {
            const uint32_t ctrl = read_ctrl_mask();
            const uint32_t next_now = (ctrl >> 1) & 1u;

            if ((ctrl & 1u) != 0u) {
                quit_all = 1;
                break;
            }
            if (next_now && !prev_next) {
                prev_next = next_now;
                break;
            }
            prev_next = next_now;

            render_scene_rtt(angle, NULL, NULL);
            if (m != MODE_RAW) {
                render_post_rtt((enum demo_mode)m, NULL, NULL);
            }
            render_screen_present((enum demo_mode)m, NULL, NULL);
            angle += 0.032f;
            frames++;
        }
        t_end = timer_us_gettime64();
        wall_us = (uint32_t)(t_end - t_start);
        fps_x10 = (wall_us > 0u) ? (uint32_t)(((uint64_t)frames * 10000000ull) / wall_us) : 0u;
        printf("LIVE %s: frames=%lu wall_ms=%lu fps=%lu.%lu\n",
               mode_names[m],
               (unsigned long)frames,
               (unsigned long)(wall_us / 1000u),
               (unsigned long)(fps_x10 / 10u),
               (unsigned long)(fps_x10 % 10u));
        if (quit_all) {
            break;
        }
    }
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
        printf("pvr_shader_demo: pvr_init FAILED\n");
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(0.05f, 0.07f, 0.14f);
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

    rtt_scene = pvr_mem_malloc(RTT_BYTES);
    rtt_post = pvr_mem_malloc(RTT_BYTES);
    font_tex = pvr_mem_malloc(FONT_BYTES);
    if (!rtt_scene || !rtt_post || !font_tex || cut.n < SH4DER_TILECUT_TABLES) {
        printf("pvr_shader_demo: setup FAILED\n");
        goto cleanup;
    }

    build_font_atlas();
    compile_shaders();
    PVR_SET(PVR_COLOR_CLAMP_MIN, CLAMP_THERM_LO);
    PVR_SET(PVR_COLOR_CLAMP_MAX, CLAMP_THERM_HI);

    calibrate_modes();

#ifdef HACC_NETSHOT_PREFIX
    snap_full_mode(MODE_RAW,     "raw-60");
    snap_full_mode(MODE_NEON,    "neon-60");
    snap_full_mode(MODE_COMIC,   "comic-60");
    snap_full_mode(MODE_THERMAL, "thermal-60");
#endif

    run_live_showcase();

cleanup:
    sh4der_tilecut_end(&cut);
    PVR_SET(PVR_COLOR_CLAMP_MIN, CLAMP_OPEN_LO);
    PVR_SET(PVR_COLOR_CLAMP_MAX, CLAMP_OPEN_HI);
    sh4der_pvrx_wait_idle();
    sh4der_pvrx_ta_errors(&ta_now);
    printf("pvr_shader_demo: ta_errs=");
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
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    printf("pvr_shader_demo: clean exit\n");
    return 0;
}
