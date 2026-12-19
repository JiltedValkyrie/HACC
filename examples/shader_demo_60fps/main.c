/*
 * HACC (Holly ACC2): Locked 60 FPS single-view 3D scene + 4 PVR2 shaders
 *
 * File: examples/shader_demo_60fps/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <kos.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_tilecut.h"
#include "sh4der_sqsend.h"
#include "sh4der_dense.h"
#include "sh4der_clampblend.h"
#ifdef HACC_NETSHOT_PREFIX
#include "sh4der_netload.h"
#endif
#include "hacc/core/sq.h"
#include "hacc/core/pass.h"
#include "hacc/effects/post/neon_edge.h"
#include "hacc/effects/post/cel_ink.h"
#include "hacc/effects/post/thermal.h"
#include "hacc/ui/perf_hud.h"
#include <sh4zam/shz_sh4zam.h>
#include <arch/timer.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define RTT_TEX_W           256u
#define RTT_TEX_H           256u
#define RTT_ALLOC_ROWS      260u
#define RTT_BYTES           (RTT_TEX_W * RTT_ALLOC_ROWS * 2u)
#define RTT_W               224u
#define RTT_H               168u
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
#define ANGLE_STEP          0.032f
#define POST_TAP_TEXELS     1.5f

/* Frame rate is carried in tenths of a frame per second. */
#define FPS_X10_LOCKED      600u
#define US_PER_SEC_X10      10000000u
#define FPS_REFRESH_MASK    15u

/* Bits returned by read_ctrl_mask. */
#define CTRL_QUIT           1u
#define CTRL_NEXT           2u
#define TRIGGER_PRESSED     128

#define SPHERE_SLICES       16u
#define SPHERE_STACKS       12u
#define SPHERE_RAD          1.00f
#define SPHERE_Y            0.15f
#define SPHERE_Z            3.95f
#define SPHERE_SLICE_STEP   (DEMO_TAU / (float)SPHERE_SLICES)
#define SPHERE_BAND_DIM     0.72f
#define SPHERE_SHINE_POWER  6
#define SPHERE_RIM_GAIN     0.45f

/* Direction towards the light that shades the sphere. */
#define LIGHT_X             0.577f
#define LIGHT_Y             0.577f
#define LIGHT_Z             (-0.577f)

#define FLOOR_GRID          8u
#define FLOOR_LINES         (FLOOR_GRID + 1u)
#define FLOOR_Y             -1.25f
#define FLOOR_Z_NEAR        2.4f
#define FLOOR_CELL_Z        0.85f
#define FLOOR_X_LEFT        -3.6f
#define FLOOR_CELL_X        0.9f
#define FLOOR_SWAY          0.6f
#define FLOOR_SWAY_RATE     0.5f
#define FLOOR_FADE_STEP     0.08f
#define CUBE_VERTS          8u
#define CUBE_FACES          6u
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

/* A vertex after projection: screen position, 1/w for depth, and colour. */
typedef struct {
    float    sx;
    float    sy;
    float    iw;
    uint32_t argb;
} proj_vtx_t;

/* Average CPU and GPU time of one mode, in total and for each of its three passes. */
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

static pvr_ptr_t rtt_scene;
static pvr_ptr_t rtt_post;
static sh4der_tilecut_t cut;
static mode_timing_t timings[MODE_COUNT];
static hacc_hud_t perf_hud;

static pvr_poly_hdr_t hdr_sky;
static pvr_poly_hdr_t hdr_world;
static pvr_poly_hdr_t hdr_tex_op;
static pvr_poly_hdr_t hdr_post_op;
static pvr_poly_hdr_t hdr_hud_op;

static hacc_fx_neon_edge_t shdr_neon;
static hacc_fx_cel_ink_t   shdr_comic;
static hacc_fx_thermal_t   shdr_therm;

/* Tables that never change, filled once by build_scene_tables. */
static shz_sincos_t sphere_stack_sc[SPHERE_STACKS + 1u];
static float        floor_line_x[FLOOR_LINES];
static float        floor_line_iw[FLOOR_LINES];
static float        floor_line_sy[FLOOR_LINES];
static uint32_t     floor_cell_col[FLOOR_GRID][2];

static const char *const mode_names[MODE_COUNT] = {
    "RAW",
    "NEON",
    "COMIC",
    "THERMAL"
};

/* Build the polygon headers and the three post effects. Needs both RTT textures. */
static void compile_shaders(void) {
    pvr_poly_cxt_t cxt;
    const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;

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
    sh4der_dense_strip6(&hdr_world);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, fmt, (int)RTT_TEX_W, (int)RTT_TEX_H,
                     rtt_scene, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_compile(&hdr_tex_op, &cxt);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, fmt, (int)RTT_TEX_W, (int)RTT_TEX_H,
                     rtt_post, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_compile(&hdr_post_op, &cxt);

    hacc_fx_neon_edge_init(&shdr_neon, rtt_scene, (int)RTT_TEX_W, (int)RTT_TEX_H);
    hacc_fx_cel_ink_init(&shdr_comic, rtt_scene, (int)RTT_TEX_W, (int)RTT_TEX_H);
    hacc_fx_thermal_init(&shdr_therm, rtt_scene, (int)RTT_TEX_W, (int)RTT_TEX_H);
}

/* Pack an opaque colour from red, green and blue levels, each clamped to 0.0..1.0. */
static uint32_t pack_argb(float r, float g, float b) {
    return sh4der_clampblend_argb(1.0f, r, g, b);
}

/* Project a view-space point onto the scene render target. wz must not be zero. */
static void project_pt(float wx, float wy, float wz, proj_vtx_t *out, uint32_t argb) {
    const float iw = shz_invf(wz);

    out->sx = shz_fmaf(wx * FOCAL_X, iw, RTT_CX);
    out->sy = shz_fmaf(wy * -FOCAL_Y, iw, RTT_CY);
    out->iw = iw;
    out->argb = argb;
}

/* Send one flat-coloured quad as a four-vertex strip through the store queues. */
static void send_world_quad(const proj_vtx_t *a,
                            const proj_vtx_t *b,
                            const proj_vtx_t *c,
                            const proj_vtx_t *d,
                            uint32_t col) {
    uint32_t sq = sh4der_sqsend_begin();

    sq = sh4der_sqsend_hdr(sq, &hdr_world);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, a->sx, a->sy, a->iw, 0.0f, 0.0f, col);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, b->sx, b->sy, b->iw, 0.0f, 0.0f, col);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, c->sx, c->sy, c->iw, 0.0f, 0.0f, col);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, d->sx, d->sy, d->iw, 0.0f, 0.0f, col);
    sh4der_sqsend_end(sq);
}

/*
 * Fill the tables that stay the same every frame: the sphere's stack angles, the floor's
 * grid lines with their depth and screen row, and the floor's two colours for each row of
 * cells. Call once at load time.
 */
static void build_scene_tables(void) {
    uint32_t k;

    for (k = 0u; k <= SPHERE_STACKS; k++) {
        sphere_stack_sc[k] = shz_sincosf(DEMO_PI * (float)k / (float)SPHERE_STACKS);
    }
    for (k = 0u; k < FLOOR_LINES; k++) {
        const float iw = shz_invf(FLOOR_Z_NEAR + (float)k * FLOOR_CELL_Z);

        floor_line_x[k] = FLOOR_X_LEFT + (float)k * FLOOR_CELL_X;
        floor_line_iw[k] = iw;
        floor_line_sy[k] = shz_fmaf(FLOOR_Y * -FOCAL_Y, iw, RTT_CY);
    }
    for (k = 0u; k < FLOOR_GRID; k++) {
        const float fade = 1.0f - (float)k * FLOOR_FADE_STEP;

        floor_cell_col[k][0] = pack_argb(0.10f * fade, 0.34f * fade, 0.52f * fade);
        floor_cell_col[k][1] = pack_argb(0.95f * fade, 0.88f * fade, 0.68f * fade);
    }
}

/* Place the floor point at sideways position x on grid line `line` (0 is nearest). */
static void floor_point(float x, uint32_t line, proj_vtx_t *out) {
    out->sx = shz_fmaf(x * FOCAL_X, floor_line_iw[line], RTT_CX);
    out->sy = floor_line_sy[line];
    out->iw = floor_line_iw[line];
    out->argb = COL_WHITE;
}

/* Draw the checkered floor. It slides sideways with phase and darkens with distance. */
static void draw_checker_floor(float phase) {
    uint32_t ix;
    uint32_t iz;
    const float x_off = shz_sincosf(phase * FLOOR_SWAY_RATE).sin * FLOOR_SWAY;

    for (iz = 0u; iz < FLOOR_GRID; iz++) {
        for (ix = 0u; ix < FLOOR_GRID; ix++) {
            const float x0 = floor_line_x[ix] + x_off;
            const float x1 = floor_line_x[ix + 1u] + x_off;
            const uint32_t col = floor_cell_col[iz][(ix + iz) & 1u];
            proj_vtx_t v[4];

            floor_point(x0, iz, &v[0]);
            floor_point(x1, iz, &v[1]);
            floor_point(x0, iz + 1u, &v[2]);
            floor_point(x1, iz + 1u, &v[3]);
            send_world_quad(&v[0], &v[1], &v[2], &v[3], col);
        }
    }
}

/*
 * Colour of a sphere point with unit normal (nx, ny, nz): a diffuse term scaled by band, a
 * sixth-power highlight and a blue rim on the side facing the camera.
 */
static uint32_t sphere_colour(float nx, float ny, float nz, float band) {
    const float d = shz_fmaxf(shz_dot6f(nx, ny, nz, LIGHT_X, LIGHT_Y, LIGHT_Z), 0.0f);
    const float shine = shz_powif(d, SPHERE_SHINE_POWER);
    const float facing = shz_fmaxf(1.0f + nz, 0.0f);
    const float rim = facing * facing * SPHERE_RIM_GAIN;

    return pack_argb((0.15f + 0.90f * d) * band + shine + 0.1f * rim,
                     (0.10f + 0.62f * d) * band + shine + 0.45f * rim,
                     (0.18f + 0.20f * d) * band + shine + 0.95f * rim);
}

/* Light, project and send the sphere vertex at stack angle sp and slice angle sth. */
static uint32_t send_sphere_vtx(uint32_t sq,
                                uint32_t flags,
                                shz_sincos_t sp,
                                shz_sincos_t sth,
                                float band) {
    const float nx = sp.sin * sth.cos;
    const float ny = sp.cos;
    const float nz = sp.sin * sth.sin;
    proj_vtx_t v;

    project_pt(SPHERE_RAD * nx, SPHERE_Y + SPHERE_RAD * ny, SPHERE_Z + SPHERE_RAD * nz,
               &v, sphere_colour(nx, ny, nz, band));
    return sh4der_sqsend_vtx(sq, flags, v.sx, v.sy, v.iw, 0.0f, 0.0f, v.argb);
}

/*
 * Draw the spinning sphere, one triangle strip for each stack. Each vertex is lit on the
 * CPU, with alternate stacks dimmed. The slice angles turn with angle, so their sines and
 * cosines are worked out once a frame and shared by every stack.
 */
static void draw_lit_sphere(float angle) {
    static const float stack_band[2] = { SPHERE_BAND_DIM, 1.0f };
    shz_sincos_t slice_sc[SPHERE_SLICES + 1u];
    uint32_t st;
    uint32_t sl;

    for (sl = 0u; sl <= SPHERE_SLICES; sl++) {
        slice_sc[sl] = shz_sincosf(angle + (float)sl * SPHERE_SLICE_STEP);
    }
    for (st = 0u; st < SPHERE_STACKS; st++) {
        const shz_sincos_t sp0 = sphere_stack_sc[st];
        const shz_sincos_t sp1 = sphere_stack_sc[st + 1u];
        const float band = stack_band[st & 1u];
        uint32_t sq = sh4der_sqsend_begin();

        sq = sh4der_sqsend_hdr(sq, &hdr_world);
        for (sl = 0u; sl < SPHERE_SLICES; sl++) {
            sq = send_sphere_vtx(sq, PVR_CMD_VERTEX, sp0, slice_sc[sl], band);
            sq = send_sphere_vtx(sq, PVR_CMD_VERTEX, sp1, slice_sc[sl], band);
        }
        sq = send_sphere_vtx(sq, PVR_CMD_VERTEX, sp0, slice_sc[SPHERE_SLICES], band);
        sq = send_sphere_vtx(sq, PVR_CMD_VERTEX_EOL, sp1, slice_sc[SPHERE_SLICES], band);
        sh4der_sqsend_end(sq);
    }
}

/* Draw the small cube that orbits the sphere, one flat colour for each face. */
static void draw_orbit_cube(float angle) {
    static const float cv[CUBE_VERTS][3] = {
        { -0.34f, -0.34f, -0.34f }, {  0.34f, -0.34f, -0.34f },
        {  0.34f,  0.34f, -0.34f }, { -0.34f,  0.34f, -0.34f },
        { -0.34f, -0.34f,  0.34f }, {  0.34f, -0.34f,  0.34f },
        {  0.34f,  0.34f,  0.34f }, { -0.34f,  0.34f,  0.34f }
    };
    static const uint8_t cf[CUBE_FACES][4] = {
        { 0, 1, 3, 2 }, { 5, 4, 6, 7 }, { 4, 0, 7, 3 },
        { 1, 5, 2, 6 }, { 3, 2, 7, 6 }, { 4, 5, 0, 1 }
    };
    static const uint32_t cc[CUBE_FACES] = {
        0xffff4848u, 0xff48ff78u, 0xffffd840u,
        0xff48b8ffu, 0xffffffffu, 0xffff60e0u
    };
    const shz_sincos_t orb = shz_sincosf(angle * 1.4f);
    const shz_sincos_t rot = shz_sincosf(angle * 2.1f);
    const float cx = orb.cos * 1.55f;
    const float cy = 0.25f + orb.sin * 0.35f;
    const float cz = 3.55f - orb.sin * 0.90f;
    proj_vtx_t pv[CUBE_VERTS];
    uint32_t i;

    for (i = 0u; i < CUBE_VERTS; i++) {
        const float rx = cv[i][0] * rot.cos - cv[i][2] * rot.sin;
        const float rz = cv[i][0] * rot.sin + cv[i][2] * rot.cos;
        const float ry = cv[i][1] * rot.cos - rz * rot.sin;
        const float zz = cv[i][1] * rot.sin + rz * rot.cos;

        project_pt(cx + rx, cy + ry, cz + zz, &pv[i], COL_WHITE);
    }
    for (i = 0u; i < CUBE_FACES; i++) {
        send_world_quad(&pv[cf[i][0]], &pv[cf[i][1]], &pv[cf[i][2]], &pv[cf[i][3]], cc[i]);
    }
}

/*
 * Store the CPU time between t0 and t1 and the chip's last render time, both in
 * microseconds. Either output pointer may be null.
 */
static void record_pass_stats(uint64_t t0,
                              uint64_t t1,
                              uint32_t *cpu_us_out,
                              uint32_t *gpu_us_out) {
    pvr_stats_t st;

    if (cpu_us_out) {
        *cpu_us_out = (uint32_t)(t1 - t0);
    }
    if (gpu_us_out && pvr_get_stats(&st) == 0) {
        *gpu_us_out = (uint32_t)(st.rnd_last_time / 1000u);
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
        printf("pvr_shader_demo: pass %s FAILED (%s), shutting down\n", name, why);
    }
    rtt_fatal = true;
}

/* Render-to-texture passes skipped so far because the tile area could not be cut. */
static uint32_t rtt_refused;

/* Count a pass that hacc_rtt_begin refused, and say so the first time it happens. */
static void note_rtt_refused(void) {
    if (rtt_refused == 0u) {
        printf("hacc_demo_60fps: tile cut refused, render-to-texture pass skipped\n");
    }
    rtt_refused++;
}

/* Pass 1: draw the sky, floor, sphere and cube into the scene texture. */
static void render_scene_rtt(float angle, uint32_t *cpu_us_out, uint32_t *gpu_us_out) {
    hacc_rtt_pass_t pass;

    if (rtt_fatal) {
        return;
    }
    if (!hacc_rtt_begin(&cut, &pass, rtt_scene, RTT_W, RTT_H, RTT_TEX_W, RTT_TW, RTT_TH)) {
        note_rtt_refused();
        hacc_rtt_end(&cut, &pass, cpu_us_out, gpu_us_out);
        return;
    }
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&hdr_sky, 0.0f, 0.0f, (float)RTT_W, (float)RTT_H, 0.01f,
                 0.0f, 0.0f, 1.0f, 1.0f, COL_SKY_TOP, COL_SKY_BOT);
    draw_checker_floor(angle);
    draw_lit_sphere(angle);
    draw_orbit_cube(angle);
    pvr_list_finish();
    end_rtt_pass(&pass, "scene", cpu_us_out, gpu_us_out);
}

/* Pass 2: run the post effect of mode over the scene texture into the post texture. */
static void render_post_rtt(enum demo_mode mode, uint32_t *cpu_us_out, uint32_t *gpu_us_out) {
    hacc_rtt_pass_t pass;
    const float w = (float)RTT_W;
    const float h = (float)RTT_H;
    const float d = POST_TAP_TEXELS / (float)RTT_TEX_W;

    if (rtt_fatal) {
        return;
    }
    if (!hacc_rtt_begin(&cut, &pass, rtt_post, RTT_W, RTT_H, RTT_TEX_W, RTT_TW, RTT_TH)) {
        note_rtt_refused();
        hacc_rtt_end(&cut, &pass, cpu_us_out, gpu_us_out);
        return;
    }
    if (mode == MODE_NEON) {
        hacc_fx_neon_edge_emit(&shdr_neon, w, h, U_MAX, V_MAX, d, d, COL_NEON_TINT);
    } else if (mode == MODE_COMIC) {
        hacc_fx_cel_ink_emit(&shdr_comic, w, h, U_MAX, V_MAX, d, d, HACC_CEL_INK_GAIN_4X,
                             HACC_CEL_INK_MULTIPLY_TWO_LAYER, HACC_COL_WHITE, false);
    } else if (mode == MODE_THERMAL) {
        hacc_fx_thermal_emit(&shdr_therm, w, h, U_MAX, V_MAX,
                             CLAMP_THERM_LO, CLAMP_THERM_HI, COL_BRIGHT_THR);
    }
    end_rtt_pass(&pass, "post effect", cpu_us_out, gpu_us_out);
    if (mode == MODE_THERMAL) {
        /* The render has finished, so the clamp the thermal pass set can be opened. */
        hacc_fx_thermal_end();
    }
}

/*
 * Pass 3: stretch the finished texture over the screen and draw the title bar, the button
 * hints and, when show_hud is set, the performance HUD. The CPU time reported stops before
 * the HUD and text are drawn, so it counts the scene only.
 */
static void render_screen_present(enum demo_mode mode,
                                  bool show_hud,
                                  uint32_t *cpu_us_out,
                                  uint32_t *gpu_us_out) {
    static const char *const titles[MODE_COUNT] = {
        "1/4 RAW 3D SCENE",
        "2/4 PVR2 NEON GLOW",
        "3/4 PVR2 COMIC CEL",
        "4/4 PVR2 THERMAL+BLOOM"
    };
    const pvr_poly_hdr_t *src_hdr = (mode == MODE_RAW) ? &hdr_tex_op : &hdr_post_op;
    uint64_t t0;
    uint64_t t1;

    if (rtt_fatal) {
        return;
    }
    t0 = timer_us_gettime64();
    sh4der_pvrx_scene_begin();

    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(src_hdr, 0.0f, 0.0f, SCR_W, SCR_H, 1.0f,
                 U_DISP_0, V_DISP_0, U_DISP_1, V_DISP_1, COL_WHITE, COL_WHITE);
    /* Title bar, bottom left: a border line above a black panel. */
    hacc_sq_rect(&hdr_hud_op, 10.0f, 444.0f, 340.0f, 446.0f, 11.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, COL_HUD_BORDER, COL_HUD_BORDER);
    hacc_sq_rect(&hdr_hud_op, 10.0f, 446.0f, 340.0f, 472.0f, 10.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, COL_BLACK, COL_BLACK);
    /* Button hints, bottom right: the same border and panel. */
    hacc_sq_rect(&hdr_hud_op, 404.0f, 444.0f, 630.0f, 446.0f, 11.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, COL_HUD_BORDER, COL_HUD_BORDER);
    hacc_sq_rect(&hdr_hud_op, 404.0f, 446.0f, 630.0f, 472.0f, 10.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, COL_BLACK, COL_BLACK);
    pvr_list_finish();

    t1 = timer_us_gettime64();
    pvr_list_begin(PVR_LIST_TR_POLY);
    hacc_hud_draw_text(&perf_hud, 18.0f, 449.0f, 20.0f, COL_HUD_TITLE, titles[mode]);
    hacc_hud_draw_text(&perf_hud, 412.0f, 449.0f, 20.0f, COL_HUD_HINT, "A: NEXT  START: EXIT");
    if (show_hud) {
        hacc_hud_draw(&perf_hud, 25.0f);
    }
    pvr_list_finish();

    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    record_pass_stats(t0, t1, cpu_us_out, gpu_us_out);
}

/* Frame rate, in tenths, that a GPU time of gpu_us a frame allows. Capped at 60.0. */
static uint32_t estimate_fps_x10(uint32_t gpu_us) {
    if (gpu_us <= FRAME_BUDGET_US) {
        return FPS_X10_LOCKED;
    }
    return US_PER_SEC_X10 / gpu_us;
}

/*
 * Time every mode over CAL_FRAMES frames, print the averages, then measure how much GPU
 * time the HUD itself adds so that later HUD samples can leave it out.
 */
static void calibrate_modes(void) {
    uint32_t m;
    uint32_t k;
    uint32_t g_nohud = 0u;
    uint32_t g_hud = 0u;

    for (m = 0u; m < MODE_COUNT; m++) {
        uint32_t sum_c1 = 0u;
        uint32_t sum_g1 = 0u;
        uint32_t sum_c2 = 0u;
        uint32_t sum_g2 = 0u;
        uint32_t sum_c3 = 0u;
        uint32_t sum_g3 = 0u;

        for (k = 0u; k < CAL_FRAMES; k++) {
            uint32_t c1 = 0u;
            uint32_t g1 = 0u;
            uint32_t c2 = 0u;
            uint32_t g2 = 0u;
            uint32_t c3 = 0u;
            uint32_t g3 = 0u;

            if (rtt_fatal) {
                return;
            }
            vid_waitvbl();
            render_scene_rtt(SHOT_ANGLE, &c1, &g1);
            if (m != MODE_RAW) {
                render_post_rtt((enum demo_mode)m, &c2, &g2);
            }
            vid_waitvbl();
            render_screen_present((enum demo_mode)m, false, &c3, &g3);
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

    render_scene_rtt(SHOT_ANGLE, NULL, NULL);
    render_screen_present(MODE_RAW, false, NULL, &g_nohud);
    render_screen_present(MODE_RAW, true, NULL, &g_hud);
    hacc_hud_set_gpu_discount(&perf_hud, (g_hud > g_nohud) ? (g_hud - g_nohud) : 0u);
}

/* Read the first controller: CTRL_QUIT for START, CTRL_NEXT for A or the right trigger. */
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
    return mask;
}

#ifdef HACC_NETSHOT_PREFIX
/*
 * Render mode for a few frames at the fixed shot angle, then save a screenshot as name. The
 * HUD average is restarted first, so the figures in the picture come from this mode only.
 */
static void snap_full_mode(enum demo_mode mode, const char *name) {
    uint32_t i;
    uint32_t c1 = 0u;
    uint32_t g1 = 0u;
    uint32_t c2 = 0u;
    uint32_t g2 = 0u;
    uint32_t c3 = 0u;
    uint32_t g3 = 0u;
    const uint32_t fps10 = estimate_fps_x10(timings[mode].gpu_us);

    hacc_hud_restart_average(&perf_hud);
    for (i = 0u; i < FULL_WAIT_FRAMES && !rtt_fatal; i++) {
        render_scene_rtt(SHOT_ANGLE, &c1, &g1);
        if (mode != MODE_RAW) {
            render_post_rtt(mode, &c2, &g2);
        }
        render_screen_present(mode, true, &c3, &g3);
        hacc_hud_sample(&perf_hud, timer_us_gettime64(), c1 + c2 + c3, g1 + g2 + g3, fps10);
        vid_waitvbl();
    }
    if (rtt_fatal) {
        return;
    }
    vid_waitvbl();
    sh4der_netshot(name);
}
#endif

/*
 * Show each mode for FRAMES_PER_MODE frames and print its measured frame rate. A or the
 * right trigger skips to the next mode; START ends the showcase.
 */
static void run_live_showcase(void) {
    float angle = 0.0f;
    uint32_t prev_next = 0u;
    uint32_t m;

    for (m = 0u; m < MODE_COUNT; m++) {
        const uint64_t t_start = timer_us_gettime64();
        uint64_t t_end;
        uint32_t wall_us;
        uint32_t fps_x10 = estimate_fps_x10(timings[m].gpu_us);
        uint32_t frames = 0u;
        bool quit_all = false;

        while (frames < FRAMES_PER_MODE) {
            const uint32_t ctrl = read_ctrl_mask();
            const uint32_t next_now = (ctrl & CTRL_NEXT) != 0u;
            uint32_t c1 = 0u;
            uint32_t g1 = 0u;
            uint32_t c2 = 0u;
            uint32_t g2 = 0u;
            uint32_t c3 = 0u;
            uint32_t g3 = 0u;

            if ((ctrl & CTRL_QUIT) != 0u || rtt_fatal) {
                quit_all = true;
                break;
            }
            if (next_now && !prev_next) {
                prev_next = next_now;
                break;
            }
            prev_next = next_now;

            render_scene_rtt(angle, &c1, &g1);
            if (m != MODE_RAW) {
                render_post_rtt((enum demo_mode)m, &c2, &g2);
            }
            render_screen_present((enum demo_mode)m, true, &c3, &g3);
            if ((frames & FPS_REFRESH_MASK) == FPS_REFRESH_MASK) {
                const uint64_t dt = timer_us_gettime64() - t_start;

                if (dt > 0u) {
                    fps_x10 = (uint32_t)(((uint64_t)(frames + 1u) * US_PER_SEC_X10) / dt);
                }
            }
            hacc_hud_sample(&perf_hud, timer_us_gettime64(),
                            c1 + c2 + c3, g1 + g2 + g3, fps_x10);
            angle += ANGLE_STEP;
            frames++;
        }
        t_end = timer_us_gettime64();
        wall_us = (uint32_t)(t_end - t_start);
        fps_x10 = 0u;
        if (wall_us > 0u) {
            fps_x10 = (uint32_t)(((uint64_t)frames * US_PER_SEC_X10) / wall_us);
        }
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
    if (!rtt_scene || !rtt_post || !hacc_hud_init(&perf_hud) || cut.n < SH4DER_TILECUT_TABLES) {
        printf("pvr_shader_demo: setup FAILED\n");
        goto cleanup;
    }

    compile_shaders();
    build_scene_tables();

    calibrate_modes();

#ifdef HACC_NETSHOT_PREFIX
    snap_full_mode(MODE_RAW,     "raw-60");
    snap_full_mode(MODE_NEON,    "neon-60");
    snap_full_mode(MODE_COMIC,   "comic-60");
    snap_full_mode(MODE_THERMAL, "thermal-60");
#endif

    run_live_showcase();

cleanup:
    if (!rtt_fatal) {
        sh4der_tilecut_end(&cut);
    }
    hacc_clamp_open();
    sh4der_pvrx_wait_idle();
    sh4der_pvrx_ta_errors(&ta_now);
    printf("pvr_shader_demo: ta_errs=");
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
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    printf("pvr_shader_demo: clean exit\n");
    return 0;
}
