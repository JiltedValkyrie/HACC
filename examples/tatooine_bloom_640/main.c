/*
 * HACC (Holly ACC2) - Native 640x480 Tatooine Movie-Scene Demo.
 * Combines SH4DER-PVR Dense Lit Meshes (sh4der_dense + ksma_meshr_lit_send_ta),
 * 512x512 PBR-baked Tatooine textures, SH4DER-PVR volumetric dust bank (sh4der_mist),
 * and a 3-octave 5-tap Gaussian HACC Bloom composite at native 640x480.
 *
 * File: examples/tatooine_bloom_640/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <kos.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <sh4zam/shz_sh4zam.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_tilecut.h"
#include "sh4der_sqsend.h"
#include "sh4der_dense.h"
#include "sh4der_mist.h"
#include "sh4der_torch.h"
#include "sh4der_lens.h"
#include "sh4der_clampblend.h"
#include "ksma_mesh_ram_lit.h"
#include "ksma_ta_bytes.h"
#include "hacc/hacc.h"
#include "tatooine_baked.h"

#ifdef HACC_TATOOINE_SHOT_PREFIX
#include "sh4der_netload.h"
#endif

#define SCREEN_W         640u
#define SCREEN_H         480u
#define SCREEN_TW        20u
#define SCREEN_TH        15u
#define TILECUT_TRIES    48u
#define VBUF_BYTES       (2560u * 1024u)
#define OPB_OVERFLOW     3u

#define HI_W             96u
#define HI_H             64u
#define HI_TW            128u
#define HI_TH            64u
#define HI_BYTES         (HI_TW * (HI_TH + HACC_PVR021_GUARD_ROWS) * 2u)

#define MID_W            48u
#define MID_H            32u
#define MID_TW           64u
#define MID_TH           32u
#define MID_BYTES        (MID_TW * (MID_TH + HACC_PVR021_GUARD_ROWS) * 2u)

#define LO_W             24u
#define LO_H             16u
#define LO_TW            32u
#define LO_TH            32u
#define LO_BYTES         (LO_TW * LO_TH * 2u)

#define ULTRA_W          12u
#define ULTRA_H          8u
#define ULTRA_TW         32u
#define ULTRA_TH         32u
#define ULTRA_BYTES      (ULTRA_TW * ULTRA_TH * 2u)

#define COMB_W           48u
#define COMB_H           32u
#define COMB_TW          64u
#define COMB_TH          32u
#define COMB_BYTES       (COMB_TW * (COMB_TH + HACC_PVR021_GUARD_ROWS) * 2u)

#define PBR_TEX_SIDE     512u
#define PBR_TEX_BYTES    (PBR_TEX_SIDE * PBR_TEX_SIDE * 2u)
#define SAND_TEX_SIDE    256u
#define SAND_TEX_BYTES   (SAND_TEX_SIDE * SAND_TEX_SIDE * 2u)
#define MIST_TEX_SIDE    64u
#define MIST_TEX_BYTES   (MIST_TEX_SIDE * MIST_TEX_SIDE * 2u)

#define SUN_SEGS         40u
#define RIDGE_PTS        40u
#define SAND_NX          18u
#define SAND_NZ          16u
#define SHADOW_SEGS      24u
#define BLOW_SAND_CNT    28u

#define GLOW_SEGS        16u

/* How far along the ridge, a sand row or a sand column one step moves, from 0 to 1. */
#define RIDGE_T_STEP     (1.0f / (float)RIDGE_PTS)
#define SAND_Z_STEP      (1.0f / (float)SAND_NZ)
#define SAND_X_STEP      (1.0f / (float)SAND_NX)

/* Height above the ground of the contact shadows, so they do not fight the sand. */
#define SHADOW_Y         0.04f

#define CAM_Y            0.46f
#define HORIZON_Y_640    356.0f
#define FOCAL_640        620.0f

/* Side of one PowerVR tile in pixels. */
#define TILE_PX          32u

/* Render passes in a frame: five small bloom passes, then the screen. */
#define PASS_COUNT       6u
#define PASS_SCREEN      5u

/* Words in one lit mesh record of a baked stream, and in one vertex sent to the chip. */
#define LIT_RECORD_WORDS KSMA_MESHR_LIT_VTX_WORDS
#define TA_VERTEX_WORDS  KSMA_MESHR_BLK_WORDS
#define TA_VERTEX_BYTES  KSMA_MESHR_BLK_BYTES

/* Word of a lit mesh record where its normal block starts. */
#define LIT_NORMAL_WORD  4u

/* How many records or vertices ahead the hero mesh loops prefetch. */
#define PREFETCH_AHEAD   2u

/* The homestead dome. Its stucco, its metal parts and its wind vane share one placement. */
#define HERO_DOME_X      (-3.10f)
#define HERO_DOME_Y      (-0.08f)
#define HERO_DOME_Z      11.2f
#define HERO_DOME_SCALE  1.44f
#define HERO_DOME_YAW    0.16f

/* The near moisture vaporator. Its wind cups share its placement. */
#define HERO_VAP_X       2.92f
#define HERO_VAP_Y       (-0.06f)
#define HERO_VAP_Z       9.2f
#define HERO_VAP_SCALE   1.44f
#define HERO_VAP_YAW     0.55f

/* The two distant vaporators on the horizon. */
#define FAR_VAP_Y        (-0.04f)
#define FAR_VAP_SCALE    2.05f
#define FAR_VAP_KD       0.24f
#define FAR_VAP_AMB      0.18f
#define FAR_VAP_A_X      (-1.68f)
#define FAR_VAP_A_Z      28.0f
#define FAR_VAP_A_YAW    0.35f
#define FAR_VAP_B_X      (-1.18f)
#define FAR_VAP_B_Z      28.8f
#define FAR_VAP_B_YAW    (-0.40f)

/* Centres of the two suns, in 640x480 screen pixels. */
#define SUN_A_X          332.0f
#define SUN_A_Y          146.0f
#define SUN_B_X          434.0f
#define SUN_B_Y          236.0f

/* Depth the performance HUD is drawn at, in front of everything else. */
#define HUD_Z            200.0f

/* Frames times this, divided by elapsed microseconds, gives frames per second in tenths. */
#define FPS_TENTHS_US    10000000u
#define FPS_TENTHS_60    600u
#define FRAME_US_60FPS   16667u
#define FRAME_US_30FPS   33333ULL
#define FRAME_S_30FPS    (1.0f / 30.0f)
#define SECONDS_PER_US   0.000001f

/* The capture build renders for this long, and refreshes its FPS figure on these frames. */
#define CAPTURE_RUN_US   30000000ULL
#define CAPTURE_FPS_MASK 7u
#define CAPTURE_RAW_S    0.4f
#define CAPTURE_BLOOM_S  0.8f

/* The interactive build refreshes its FPS figure every this many frames (a power of two). */
#define LIVE_FPS_FRAMES  16u

/* Scene time used for the calibration frames at start-up. */
#define CAL_TIME_S       1.0f

typedef struct scenepass_cfg {
    float w;
    float h;
    float scale_x;
    float scale_y;
    float cx;
    float cy;
    float cam_x;
    float cam_y;
    float yaw_px;
    float pitch_px;
} scenepass_cfg_t;

/* Figures of the last frame drawn, as the performance HUD shows them. */
typedef struct frame_times {
    /* CPU time spent building the scene, HUD left out. */
    uint32_t cpu_us;
    /* Time the chip took to draw the frame, HUD included. */
    uint32_t gpu_us;
    /* CPU time spent preparing the next frame while the chip was drawing. */
    uint32_t overlap_us;
    /* Frames per second, in tenths. */
    uint32_t fps_tenths;
} frame_times_t;

/* Directions towards the sun and the fill light, in world space. */
static const float sun_dir_world[3] = { 0.34f, 0.48f, 0.81f };
static const float fill_dir_world[3] = { -0.26f, 0.84f, -0.47f };

static sh4der_tilecut_t cut;
static hacc_bloom_wide_t fx_bloom;
static hacc_hud_t perf_hud;
static sh4der_lens_grain_t film_grain;
static ksma_mesh_view_t scene_view;
static sh4der_mist_t dust_bank;
static sh4der_mist_t near_haze_bank;

static pvr_ptr_t rtt_hi;
static pvr_ptr_t rtt_mid;
static pvr_ptr_t rtt_lo;
static pvr_ptr_t rtt_ultra;
static pvr_ptr_t rtt_comb;
static pvr_ptr_t vram_dome;
static pvr_ptr_t vram_prop;
static pvr_ptr_t vram_sand;
static pvr_ptr_t vram_mist;

static pvr_poly_hdr_t hdr_sky;
static pvr_poly_hdr_t hdr_sun_op;
static pvr_poly_hdr_t hdr_sun_soft;
static pvr_poly_hdr_t hdr_ridge;
static pvr_poly_hdr_t hdr_occ_lit;
static pvr_poly_hdr_t hdr_dome_lit;
static pvr_poly_hdr_t hdr_prop_lit;
static pvr_poly_hdr_t hdr_sand;
static pvr_poly_hdr_t hdr_shadow;
static pvr_poly_hdr_t hdr_mist;
static pvr_poly_hdr_t hdr_torch[2];

static sh4der_torch_vert_t torch_verts[SH4DER_TORCH_VERTS] __attribute__((aligned(32)));
static uint8_t mist_noise[MIST_TEX_SIDE * MIST_TEX_SIDE] __attribute__((aligned(32)));
static uint16_t mist_ram[MIST_TEX_SIDE * MIST_TEX_SIDE] __attribute__((aligned(32)));

/* Hero meshes, transformed and lit one frame ahead, as vertices ready to send to the chip. */
static uint32_t hero_dome_stucco_buf[DOME_STUCCO_SEND_COUNT * TA_VERTEX_WORDS]
    __attribute__((aligned(32)));
static uint32_t hero_dome_metal_buf[DOME_METAL_SEND_COUNT * TA_VERTEX_WORDS]
    __attribute__((aligned(32)));
static uint32_t hero_vap_buf[VAPORATOR_SEND_COUNT * TA_VERTEX_WORDS]
    __attribute__((aligned(32)));

static void build_mist_resources(void) {
    uint32_t i;

    sh4der_mist_noise(mist_noise, MIST_TEX_SIDE, MIST_TEX_SIDE, 7u);
    for (i = 0u; i < MIST_TEX_SIDE * MIST_TEX_SIDE; i++) {
        const uint16_t a4 = (uint16_t)(mist_noise[i] >> 4);

        mist_ram[i] = (uint16_t)((a4 << 12) | 0x0fffu);
    }
    pvr_txr_load(mist_ram, vram_mist, MIST_TEX_BYTES);

    sh4der_mist_init(&dust_bank);
    dust_bank.x = 0.0f;
    dust_bank.z = 12.2f;
    dust_bank.dir_x = 0.0f;
    dust_bank.dir_z = 1.0f;
    dust_bank.half_width = 26.0f;
    dust_bank.base_y = -0.18f;
    dust_bank.top_y = 2.40f;
    dust_bank.feather = 2.00f;
    dust_bank.depth = 32.0f;
    dust_bank.slices = 4u;
    dust_bank.opacity = 0.38f;
    dust_bank.near_fade = 4.2f;
    dust_bank.drift = 0.03f;
    dust_bank.seethe = 0.04f;
    dust_bank.tile = 10.0f;
    dust_bank.seed = 11u;

    sh4der_mist_init(&near_haze_bank);
    near_haze_bank.x = 0.0f;
    near_haze_bank.z = 2.2f;
    near_haze_bank.dir_x = 0.0f;
    near_haze_bank.dir_z = 1.0f;
    near_haze_bank.half_width = 9.5f;
    near_haze_bank.base_y = -0.50f;
    near_haze_bank.top_y = 0.62f;
    near_haze_bank.feather = 0.58f;
    near_haze_bank.depth = 8.8f;
    near_haze_bank.slices = 3u;
    near_haze_bank.opacity = 0.40f;
    near_haze_bank.near_fade = 0.9f;
    near_haze_bank.drift = 0.055f;
    near_haze_bank.seethe = 0.03f;
    near_haze_bank.tile = 6.5f;
    near_haze_bank.seed = 29u;
}

static void setup_view(const scenepass_cfg_t *cfg) {
    scene_view.sx = FOCAL_640 * cfg->scale_x;
    scene_view.sy = FOCAL_640 * cfg->scale_y;
    scene_view.cx = cfg->cx;
    scene_view.cy = cfg->cy;
    scene_view.zs = 1.0f;
    scene_view.oargb = 0u;
    scene_view.clip.near_z = 0.5f;
    scene_view.clip.far_z = 200.0f;
    scene_view.clip.kx = 1.0f;
    scene_view.clip.ky = 1.0f;
    scene_view.clip.gkx = 1.5f;
    scene_view.clip.gky = 1.5f;
    scene_view.scale = 1.0f;
    ksma_mesh_view_set(&scene_view);
}

/*
 * Load the transform matrix so that project_point turns world points into screen
 * positions for cfg. setup_view must have been called with the same cfg.
 */
static void load_point_matrix(const scenepass_cfg_t *cfg) {
    shz_xmtrx_init_translation(-cfg->cam_x, -cfg->cam_y, 0.0f);
    ksma_meshr_xmtrx_apply(&scene_view);
}

/*
 * Project one world point with the matrix load_point_matrix loaded. Writes the screen x
 * and y and 1/z, the depth the chip takes. The point must be in front of the camera.
 */
static inline void project_point(float wx, float wy, float wz,
                                 float *sx, float *sy, float *iw) {
    const shz_vec4_t v = shz_xmtrx_transform_vec4(shz_vec4_init(wx, wy, wz, 1.0f));
    const float inv = shz_invf_fsrra(v.w);

    *sx = v.y * inv;
    *sy = v.z * inv;
    *iw = inv;
}

static void compute_handheld_shake(float time_s,
                                   float *cam_x,
                                   float *cam_y,
                                   float *yaw_px,
                                   float *pitch_px) {
    const float s1 = shz_sincosf(time_s * 0.68f).sin;
    const float s2 = shz_sincosf(time_s * 1.92f + 1.1f).sin;
    const float s3 = shz_sincosf(time_s * 5.20f + 0.3f).sin;
    const float p1 = shz_sincosf(time_s * 0.84f + 0.7f).sin;
    const float p2 = shz_sincosf(time_s * 2.35f + 2.2f).sin;
    const float p3 = shz_sincosf(time_s * 5.90f).sin;

    *yaw_px = 0.08f * (3.2f * s1 + 1.4f * s2 + 0.55f * s3);
    *pitch_px = 0.08f * (2.0f * p1 + 0.9f * p2 + 0.40f * p3);
    *cam_x = *yaw_px * 0.012f;
    *cam_y = CAM_Y + *pitch_px * 0.008f;
}

static void compile_scene_headers(void) {
    pvr_poly_cxt_t cxt;
    const int pbr_fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED;
    const int sand_fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED;

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
    cxt.depth.write = PVR_DEPTHWRITE_ENABLE;
    pvr_poly_compile(&hdr_sky, &cxt);

    pvr_poly_compile(&hdr_sun_op, &cxt);

    /* Un-textured dark occluder header for Pass 0 bloom silhouette masking. */
    sh4der_dense_lit_header(&hdr_occ_lit, &cxt, 0.05f, 0.03f, 0.02f);

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.fog_type = PVR_FOG_TABLE;
    pvr_poly_compile(&hdr_ridge, &cxt);
    sh4der_dense_strip6(&hdr_ridge);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, pbr_fmt,
                     (int)PBR_TEX_SIDE, (int)PBR_TEX_SIDE, vram_dome, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.fog_type = PVR_FOG_TABLE;
    sh4der_dense_lit_header(&hdr_dome_lit, &cxt, 1.00f, 0.78f, 0.68f);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, pbr_fmt,
                     (int)PBR_TEX_SIDE, (int)PBR_TEX_SIDE, vram_prop, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.fog_type = PVR_FOG_TABLE;
    sh4der_dense_lit_header(&hdr_prop_lit, &cxt, 0.92f, 0.74f, 0.68f);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, sand_fmt,
                     (int)SAND_TEX_SIDE, (int)SAND_TEX_SIDE, vram_sand, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.fog_type = PVR_FOG_TABLE;
    pvr_poly_compile(&hdr_sand, &cxt);
    sh4der_dense_strip6(&hdr_sand);

    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_SRCALPHA;
    cxt.blend.dst = PVR_BLEND_INVSRCALPHA;
    pvr_poly_compile(&hdr_sun_soft, &cxt);
    pvr_poly_compile(&hdr_shadow, &cxt);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY,
                     PVR_TXRFMT_ARGB4444 | PVR_TXRFMT_NONTWIDDLED,
                     (int)MIST_TEX_SIDE, (int)MIST_TEX_SIDE, vram_mist, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
    cxt.txr.env = PVR_TXRENV_MODULATEALPHA;
    cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_SRCALPHA;
    cxt.blend.dst = PVR_BLEND_INVSRCALPHA;
    pvr_poly_compile(&hdr_mist, &cxt);

    sh4der_torch_headers(hdr_torch);
}

/* Draw the sky as three bands. The bloom source uses darker colours so only the suns glow. */
static void draw_sky_gradient(const scenepass_cfg_t *cfg, bool for_bloom_src) {
    const uint32_t c_top  = for_bloom_src ? 0xff241418u : 0xffd2849au;
    const uint32_t c_mid  = for_bloom_src ? 0xff52343cu : 0xfff0bcc8u;
    const uint32_t c_glow = for_bloom_src ? 0xffa88682u : 0xfffeece8u;
    const uint32_t c_bot  = for_bloom_src ? 0xff000000u : 0xff1e100cu;
    const float y1 = (195.0f + cfg->pitch_px) * cfg->scale_y;
    const float y2 = (HORIZON_Y_640 + cfg->pitch_px) * cfg->scale_y;
    uint32_t sq = sh4der_sqsend_begin();

    sq = sh4der_sqsend_hdr(sq, &hdr_sky);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f,   0.0f,   0.001f, 0.0f, 0.0f, c_top);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     cfg->w, 0.0f,   0.001f, 0.0f, 0.0f, c_top);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f,   y1,     0.001f, 0.0f, 0.0f, c_mid);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     cfg->w, y1,     0.001f, 0.0f, 0.0f, c_mid);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f,   y2,     0.001f, 0.0f, 0.0f, c_glow);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     cfg->w, y2,     0.001f, 0.0f, 0.0f, c_glow);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f,   cfg->h, 0.001f, 0.0f, 0.0f, c_bot);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, cfg->w, cfg->h, 0.001f, 0.0f, 0.0f, c_bot);
    sh4der_sqsend_end(sq);
}

static void draw_sun_disc(const scenepass_cfg_t *cfg,
                          const pvr_poly_hdr_t *hdr,
                          float cx_640,
                          float cy_640,
                          float r_640,
                          float r0_frac,
                          float r1_frac,
                          float z,
                          uint32_t col_center,
                          uint32_t col_inner,
                          uint32_t col_outer) {
    const float cx = (cx_640 - cfg->yaw_px) * cfg->scale_x;
    const float cy = (cy_640 + cfg->pitch_px) * cfg->scale_y;
    const float rx0 = (r_640 * r0_frac) * cfg->scale_x;
    const float ry0 = (r_640 * r0_frac) * cfg->scale_y;
    const float rx1 = (r_640 * r1_frac) * cfg->scale_x;
    const float ry1 = (r_640 * r1_frac) * cfg->scale_y;
    const float step = (2.0f * SHZ_F_PI) / (float)SUN_SEGS;
    uint32_t i;
    uint32_t sq = sh4der_sqsend_begin();

    sq = sh4der_sqsend_hdr(sq, hdr);
    for (i = 0u; i < SUN_SEGS; i++) {
        const shz_sincos_t sc0 = shz_sincosf((float)i * step);
        const shz_sincos_t sc1 = shz_sincosf((float)(i + 1u) * step);

        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                               cx + rx0 * sc0.cos, cy + ry0 * sc0.sin, z, 0.0f, 0.0f, col_inner);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                               cx, cy, z, 0.0f, 0.0f, col_center);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL,
                               cx + rx0 * sc1.cos, cy + ry0 * sc1.sin, z, 0.0f, 0.0f, col_inner);

        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                               cx + rx0 * sc0.cos, cy + ry0 * sc0.sin, z, 0.0f, 0.0f, col_inner);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                               cx + rx1 * sc0.cos, cy + ry1 * sc0.sin, z, 0.0f, 0.0f, col_outer);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                               cx + rx0 * sc1.cos, cy + ry0 * sc1.sin, z, 0.0f, 0.0f, col_inner);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL,
                               cx + rx1 * sc1.cos, cy + ry1 * sc1.sin, z, 0.0f, 0.0f, col_outer);
    }
    sh4der_sqsend_end(sq);
}

static void draw_sun_soft(const scenepass_cfg_t *cfg,
                          const pvr_poly_hdr_t *hdr,
                          float cx_640,
                          float cy_640,
                          float r_640,
                          float z,
                          uint32_t col_center,
                          uint32_t col_inner,
                          uint32_t col_outer) {
    draw_sun_disc(cfg, hdr, cx_640, cy_640, r_640, 0.85f, 1.16f, z,
                  col_center, col_inner, col_outer);
}

static void draw_glow_oval(const scenepass_cfg_t *cfg,
                           const pvr_poly_hdr_t *hdr,
                           float cx_640,
                           float cy_640,
                           float rx_640,
                           float ry_640,
                           float z,
                           uint32_t col_center,
                           uint32_t col_outer) {
    const float cx = (cx_640 - cfg->yaw_px) * cfg->scale_x;
    const float cy = (cy_640 + cfg->pitch_px) * cfg->scale_y;
    const float rx = rx_640 * cfg->scale_x;
    const float ry = ry_640 * cfg->scale_y;
    const float step = (2.0f * SHZ_F_PI) / (float)GLOW_SEGS;
    uint32_t i;
    uint32_t sq = sh4der_sqsend_begin();

    sq = sh4der_sqsend_hdr(sq, hdr);
    for (i = 0u; i < GLOW_SEGS; i++) {
        const shz_sincos_t sc0 = shz_sincosf((float)i * step);
        const shz_sincos_t sc1 = shz_sincosf((float)(i + 1u) * step);

        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                               cx + rx * sc0.cos, cy + ry * sc0.sin, z, 0.0f, 0.0f, col_outer);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                               cx, cy, z, 0.0f, 0.0f, col_center);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL,
                               cx + rx * sc1.cos, cy + ry * sc1.sin, z, 0.0f, 0.0f, col_outer);
    }
    sh4der_sqsend_end(sq);
}

static float ridge_height_profile(float u_norm) {
    const float saddle = 1.0f - 0.85f * shz_expf(-12.0f * (u_norm - 0.56f) * (u_norm - 0.56f));
    const float left_hill = 2.9f * shz_expf(-8.0f * (u_norm - 0.14f) * (u_norm - 0.14f));
    const float mid_slope = 2.5f * shz_expf(-14.0f * (u_norm - 0.34f) * (u_norm - 0.34f));
    const float right_mesa = (u_norm > 0.62f) ? (1.45f * (1.0f - 0.14f * (u_norm - 0.62f))) : 0.0f;
    const float jag = 0.24f * shz_sincosf(u_norm * 37.0f).sin +
                      0.15f * shz_sincosf(u_norm * 71.0f).cos;

    return (0.52f + left_hill + mid_slope + right_mesa + jag) * (0.42f + 0.58f * saddle);
}

static void draw_horizon_ridge(const scenepass_cfg_t *cfg) {
    const float wz = 54.0f;
    const float iw = shz_invf(wz);
    const float base_sy = cfg->cy + (cfg->cam_y + 0.25f) * FOCAL_640 * cfg->scale_y * iw;
    uint32_t i;
    uint32_t sq = sh4der_sqsend_begin();

    sq = sh4der_sqsend_hdr(sq, &hdr_ridge);
    for (i = 0u; i <= RIDGE_PTS; i++) {
        const float t = (float)i * RIDGE_T_STEP;
        const float sx = -24.0f + t * (cfg->w + 48.0f) - cfg->yaw_px * 0.45f * cfg->scale_x;
        const float h = ridge_height_profile(t);
        const float top_sy = cfg->cy - (h - cfg->cam_y) * FOCAL_640 * cfg->scale_y * iw;
        const uint32_t col_top = (t > 0.44f && t < 0.72f) ? 0xff5a3c32u : 0xff20120fu;
        const uint32_t col_bot = 0xff36221bu;
        const uint32_t eol = (i == RIDGE_PTS) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;

        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, sx, top_sy, iw, 0.0f, 0.0f, col_top);
        sq = sh4der_sqsend_vtx(sq, eol, sx, base_sy, iw, 0.0f, 0.0f, col_bot);
    }
    sh4der_sqsend_end(sq);
}

/*
 * Draw the rippled sand as SAND_NZ strips that run across the view, near to far.
 * setup_view must have been called with cfg.
 */
static void draw_desert_sand(const scenepass_cfg_t *cfg) {
    uint32_t iz;
    uint32_t ix;

    load_point_matrix(cfg);
    for (iz = 0u; iz < SAND_NZ; iz++) {
        const float t0 = (float)iz * SAND_Z_STEP;
        const float t1 = (float)(iz + 1u) * SAND_Z_STEP;
        const float z0 = 1.15f + t0 * t0 * 52.0f;
        const float z1 = 1.15f + t1 * t1 * 52.0f;
        const float hw0 = z0 * 0.96f;
        const float hw1 = z1 * 0.96f;
        const uint32_t c0 = sh4der_clampblend_argb(1.0f, 0.28f + t0 * 0.56f,
                                                   0.17f + t0 * 0.42f, 0.13f + t0 * 0.34f);
        const uint32_t c1 = sh4der_clampblend_argb(1.0f, 0.28f + t1 * 0.56f,
                                                   0.17f + t1 * 0.42f, 0.13f + t1 * 0.34f);
        uint32_t sq = sh4der_sqsend_begin();

        sq = sh4der_sqsend_hdr(sq, &hdr_sand);
        for (ix = 0u; ix <= SAND_NX; ix++) {
            const float u = (float)ix * SAND_X_STEP;
            const float x0 = (u * 2.0f - 1.0f) * hw0;
            const float x1 = (u * 2.0f - 1.0f) * hw1;
            const float bump0 = 0.062f * shz_sincosf(x0 * 0.65f + z0 * 0.42f).sin;
            const float bump1 = 0.062f * shz_sincosf(x1 * 0.65f + z1 * 0.42f).sin;
            const uint32_t eol = (ix == SAND_NX) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
            float sx0;
            float sy0;
            float iw0;
            float sx1;
            float sy1;
            float iw1;

            project_point(x0, bump0, z0, &sx0, &sy0, &iw0);
            project_point(x1, bump1, z1, &sx1, &sy1, &iw1);
            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, sx0, sy0, iw0, x0 * 0.42f, z0 * 0.42f, c0);
            sq = sh4der_sqsend_vtx(sq, eol,            sx1, sy1, iw1, x1 * 0.42f, z1 * 0.42f, c1);
        }
        sh4der_sqsend_end(sq);
    }
}

static void draw_contact_shadow(const scenepass_cfg_t *cfg,
                                float wx,
                                float wz,
                                float rx,
                                float rz,
                                uint32_t c_inner) {
    const float step = (2.0f * SHZ_F_PI) / (float)SHADOW_SEGS;
    const uint32_t c_edge = 0x00180d0au;
    float sx_c;
    float sy_c;
    float iw_c;
    uint32_t i;
    uint32_t sq;

    load_point_matrix(cfg);
    project_point(wx, SHADOW_Y, wz, &sx_c, &sy_c, &iw_c);
    sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, &hdr_shadow);
    for (i = 0u; i < SHADOW_SEGS; i++) {
        const shz_sincos_t sc0 = shz_sincosf((float)i * step);
        const shz_sincos_t sc1 = shz_sincosf((float)(i + 1u) * step);
        float sx0;
        float sy0;
        float iw0;
        float sx1;
        float sy1;
        float iw1;

        project_point(wx + rx * sc0.cos, SHADOW_Y, wz + rz * sc0.sin, &sx0, &sy0, &iw0);
        project_point(wx + rx * sc1.cos, SHADOW_Y, wz + rz * sc1.sin, &sx1, &sy1, &iw1);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, sx0, sy0, iw0, 0.0f, 0.0f, c_edge);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, sx_c, sy_c, iw_c, 0.0f, 0.0f, c_inner);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, sx1, sy1, iw1, 0.0f, 0.0f, c_edge);
    }
    sh4der_sqsend_end(sq);
}

static void build_dense_lit2_ram(const uint32_t *stream,
                                 uint32_t send_count,
                                 const ksma_mesh_light_t *l0,
                                 const ksma_mesh_light_t *l1,
                                 uint32_t *dst) {
    const shz_alias_uint32_t *p = (const shz_alias_uint32_t *)stream;
    const shz_vec3_t v_l0 = shz_vec3_init(l0->l[0] * 2.0f, l0->l[1] * 2.0f, l0->l[2] * 2.0f);
    const shz_vec3_t v_l1 = shz_vec3_init(l1->l[0] * 2.0f, l1->l[1] * 2.0f, l1->l[2] * 2.0f);
    const float amb = l0->amb;
    uint32_t *o = dst;

    for (uint32_t i = 0u; i < send_count; ++i) {
        const shz_alias_uint32_t *q = p + LIT_NORMAL_WORD;
        const uint32_t eol = (p[3] & KSMA_MESHR_EOL_BIT) << KSMA_MESHR_EOL_SHIFT;
        const shz_vec4_t v = shz_xmtrx_transform_vec4(
            shz_vec4_init(ksma_bits_float(p[0]), ksma_bits_float(p[1]),
                          ksma_bits_float(p[2]), 1.0f));
        const float inv = shz_invf_fsrra(v.w);
        const shz_vec2_t d = shz_vec3_dot2(
            shz_vec3_init(ksma_bits_float(q[2]), ksma_bits_float(q[3]),
                          ksma_bits_float(q[1])),
            v_l0, v_l1);
        const float lit = shz_fminf(amb + shz_fmaxf(d.x, 0.0f) + shz_fmaxf(d.y, 0.0f), 1.0f);

        SHZ_PREFETCH(p + PREFETCH_AHEAD * LIT_RECORD_WORDS);
        shz_dcache_alloc_line(o);
        o[0] = KSMA_MESH_VERTEX | eol;
        o[1] = ksma_float_bits(v.y * inv);
        o[2] = ksma_float_bits(v.z * inv);
        o[3] = ksma_float_bits(inv);
        o[4] = p[8];
        o[5] = p[9];
        o[6] = ksma_float_bits(lit);
        o[7] = 0u;
        p += LIT_RECORD_WORDS;
        o += TA_VERTEX_WORDS;
    }
}

/*
 * Turn a world-space direction into the space of an object turned about the vertical axis.
 * sc is the sine and cosine of minus the object's turn.
 */
static void dir_to_object_space(const float *world, shz_sincos_t sc, float *object) {
    object[0] = world[0] * sc.cos + world[2] * sc.sin;
    object[1] = world[1];
    object[2] = -world[0] * sc.sin + world[2] * sc.cos;
}

static void prepare_dense_lit2_mesh(const scenepass_cfg_t *cfg,
                                    const uint32_t *stream,
                                    uint32_t send_count,
                                    float px,
                                    float py,
                                    float pz,
                                    float scale,
                                    float yaw,
                                    float kd_sun,
                                    float kd_fill,
                                    float amb,
                                    uint32_t *dst) {
    const shz_sincos_t sc = shz_sincosf(-yaw);
    float obj_sun[3];
    float obj_fill[3];
    ksma_mesh_light_t l0;
    ksma_mesh_light_t l1;

    dir_to_object_space(sun_dir_world, sc, obj_sun);
    dir_to_object_space(fill_dir_world, sc, obj_fill);
    ksma_mesh_light_make(&l0, obj_sun, kd_sun, amb);
    ksma_mesh_light_make(&l1, obj_fill, kd_fill, 0.0f);
    shz_xmtrx_init_translation(px - cfg->cam_x, py - cfg->cam_y, pz);
    shz_xmtrx_rotate_y(yaw);
    shz_xmtrx_scale(scale, scale, scale);
    ksma_meshr_xmtrx_apply(&scene_view);

    build_dense_lit2_ram(stream, send_count, &l0, &l1, dst);
}

static void prepare_hero_frame(const scenepass_cfg_t *cfg) {
    setup_view(cfg);
    prepare_dense_lit2_mesh(cfg, dome_stucco_stream, DOME_STUCCO_SEND_COUNT,
                            HERO_DOME_X, HERO_DOME_Y, HERO_DOME_Z, HERO_DOME_SCALE, HERO_DOME_YAW,
                            0.84f, 0.38f, 0.14f, hero_dome_stucco_buf);
    prepare_dense_lit2_mesh(cfg, dome_metal_stream, DOME_METAL_SEND_COUNT,
                            HERO_DOME_X, HERO_DOME_Y, HERO_DOME_Z, HERO_DOME_SCALE, HERO_DOME_YAW,
                            0.68f, 0.34f, 0.16f, hero_dome_metal_buf);
    prepare_dense_lit2_mesh(cfg, vaporator_stream, VAPORATOR_SEND_COUNT,
                            HERO_VAP_X, HERO_VAP_Y, HERO_VAP_Z, HERO_VAP_SCALE, HERO_VAP_YAW,
                            0.62f, 0.34f, 0.16f, hero_vap_buf);
}

static void send_prelit_buf_ta(ksma_ta_budget_t *budget,
                               uint32_t *sq,
                               const pvr_poly_hdr_t *lit_hdr,
                               const uint32_t *buf,
                               uint32_t send_count,
                               uint32_t fast_bytes) {
    uint32_t a;
    const uint32_t *p = buf;

    if (budget && !ksma_ta_budget_take(budget, fast_bytes)) {
        return;
    }
    a = sh4der_sqsend_hdr32(*sq, lit_hdr);
    for (uint32_t i = 0u; i < send_count; ++i) {
        SHZ_PREFETCH(p + PREFETCH_AHEAD * TA_VERTEX_WORDS);
        shz_sq_memcpy32_1((void *)(uintptr_t)a, p);
        a ^= TA_VERTEX_BYTES;
        p += TA_VERTEX_WORDS;
    }
    *sq = a;
}

static void draw_dense_lit_instance(const scenepass_cfg_t *cfg,
                                    ksma_ta_budget_t *budget,
                                    uint32_t *sq,
                                    const pvr_poly_hdr_t *lit_hdr,
                                    const uint32_t *stream,
                                    uint32_t send_count,
                                    uint32_t fast_bytes,
                                    float px,
                                    float py,
                                    float pz,
                                    float scale,
                                    float yaw,
                                    float kd,
                                    float amb) {
    const shz_sincos_t sc = shz_sincosf(-yaw);
    float obj_sun[3];
    ksma_mesh_light_t light;

    if (budget && !ksma_ta_budget_take(budget, fast_bytes)) {
        return;
    }
    dir_to_object_space(sun_dir_world, sc, obj_sun);
    ksma_mesh_light_make(&light, obj_sun, kd, amb);
    shz_xmtrx_init_translation(px - cfg->cam_x, py - cfg->cam_y, pz);
    shz_xmtrx_rotate_y(yaw);
    shz_xmtrx_scale(scale, scale, scale);
    ksma_meshr_xmtrx_apply(&scene_view);

    *sq = sh4der_sqsend_hdr32(*sq, lit_hdr);
    ksma_meshr_lit_send_ta(stream, send_count, &light, sq);
}

static void draw_dense_lit_spinner(const scenepass_cfg_t *cfg,
                                   ksma_ta_budget_t *budget,
                                   uint32_t *sq,
                                   const pvr_poly_hdr_t *lit_hdr,
                                   const uint32_t *stream,
                                   uint32_t send_count,
                                   uint32_t fast_bytes,
                                   float px,
                                   float py,
                                   float pz,
                                   float scale,
                                   float yaw,
                                   float spin_px,
                                   float spin_py,
                                   float spin_pz,
                                   float spin_angle,
                                   float kd,
                                   float amb) {
    const shz_sincos_t sc = shz_sincosf(-(yaw + spin_angle));
    float obj_sun[3];
    ksma_mesh_light_t light;

    if (budget && !ksma_ta_budget_take(budget, fast_bytes)) {
        return;
    }
    dir_to_object_space(sun_dir_world, sc, obj_sun);
    ksma_mesh_light_make(&light, obj_sun, kd, amb);
    shz_xmtrx_init_translation(px - cfg->cam_x, py - cfg->cam_y, pz);
    shz_xmtrx_rotate_y(yaw);
    shz_xmtrx_scale(scale, scale, scale);
    shz_xmtrx_translate(spin_px, spin_py, spin_pz);
    shz_xmtrx_rotate_y(spin_angle);
    ksma_meshr_xmtrx_apply(&scene_view);

    *sq = sh4der_sqsend_hdr32(*sq, lit_hdr);
    ksma_meshr_lit_send_ta(stream, send_count, &light, sq);
}

static void draw_blowing_sand(const scenepass_cfg_t *cfg, float time_s) {
    uint32_t i;
    uint32_t sq;

    load_point_matrix(cfg);
    sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, &hdr_sun_soft);
    for (i = 0u; i < BLOW_SAND_CNT; i++) {
        const uint32_t h1 = i * 2654435761u;
        const uint32_t h2 = h1 ^ (h1 >> 13);
        const float wz = 2.6f + (float)(h1 & 255u) * (18.5f / 255.0f);
        const float span = wz * 1.95f;
        const float spd = 1.45f + (float)((h2 >> 8) & 31u) * 0.06f;
        const float u0 = (float)((h1 >> 8) & 1023u) * (1.0f / 1024.0f) + time_s * spd * 0.08f;
        const float frac = shz_fractf(u0);
        const float wx = (frac * 2.0f - 1.0f) * span * 0.55f;
        const float wy = 0.05f + (float)((h2 >> 3) & 31u) * 0.022f +
                         0.03f * shz_sincosf(time_s * 1.8f + (float)i * 0.7f).sin;
        const float thick = (0.85f + (float)(h1 & 3u) * 0.20f) * cfg->scale_y;
        const uint32_t alpha = 0x12u + ((h2 >> 16) & 0x14u);
        const uint32_t col_end = 0x00e0b694u;
        const uint32_t col_mid = (alpha << 24) | col_end;
        float sx;
        float sy;
        float iw;
        float len;

        project_point(wx, wy, wz, &sx, &sy, &iw);
        len = (28.0f + (float)((h2 >> 13) & 31u) * 1.8f) * iw * cfg->scale_x;
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                               sx - len, sy, iw, 0.0f, 0.0f, col_end);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                               sx, sy - thick, iw, 0.0f, 0.0f, col_mid);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,
                               sx, sy + thick, iw, 0.0f, 0.0f, col_mid);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL,
                               sx + len, sy, iw, 0.0f, 0.0f, col_end);
    }
    sh4der_sqsend_end(sq);
}

static void draw_mist_bank(const scenepass_cfg_t *cfg,
                           const sh4der_mist_t *bank,
                           float time_s,
                           float cr,
                           float cg,
                           float cb) {
    const float eye[3] = { cfg->cam_x, cfg->cam_y, 0.0f };
    sh4der_mist_vtx_t mv[SH4DER_MIST_SLICE_VERTS];
    uint32_t i;
    uint32_t sq;

    load_point_matrix(cfg);
    sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, &hdr_mist);
    for (i = 0u; i < bank->slices; i++) {
        const unsigned n = sh4der_mist_slice(bank, i, time_s, eye, mv);
        uint32_t k;

        if (n < SH4DER_MIST_SLICE_VERTS) {
            continue;
        }
        for (k = 0u; k < SH4DER_MIST_SLICE_VERTS; k++) {
            const uint32_t col = sh4der_clampblend_argb(mv[k].alpha, cr, cg, cb);
            const uint32_t cmd = (k == (SH4DER_MIST_SLICE_VERTS - 1u))
                                 ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
            float sx;
            float sy;
            float iw;

            project_point(mv[k].x, mv[k].y, mv[k].z, &sx, &sy, &iw);
            sq = sh4der_sqsend_vtx(sq, cmd, sx, sy, iw, mv[k].u, mv[k].v, col);
        }
    }
    sh4der_sqsend_end(sq);
}

static void emit_tatooine_bloom_src(const scenepass_cfg_t *cfg) {
    uint32_t sq;

    setup_view(cfg);
    draw_sky_gradient(cfg, true);
    draw_horizon_ridge(cfg);

    sq = sh4der_sqsend_begin();
    draw_dense_lit_instance(cfg, NULL, &sq, &hdr_occ_lit,
                            dome_stucco_stream, DOME_STUCCO_SEND_COUNT, DOME_STUCCO_FAST_BYTES,
                            HERO_DOME_X, HERO_DOME_Y, HERO_DOME_Z, HERO_DOME_SCALE, HERO_DOME_YAW,
                            0.0f, 1.0f);
    sh4der_sqsend_end(sq);
}

static void emit_tatooine_scene(const scenepass_cfg_t *cfg,
                                ksma_ta_budget_t *budget,
                                float time_s) {
    uint32_t sq;

    setup_view(cfg);
    draw_sky_gradient(cfg, false);
    draw_horizon_ridge(cfg);
    draw_desert_sand(cfg);

    sq = sh4der_sqsend_begin();
    /* The two distant vaporators on the horizon, each with its turning wind cups. */
    draw_dense_lit_instance(cfg, budget, &sq, &hdr_prop_lit,
                            vaporator_dist_stream, VAPORATOR_DIST_SEND_COUNT,
                            VAPORATOR_DIST_FAST_BYTES,
                            FAR_VAP_A_X, FAR_VAP_Y, FAR_VAP_A_Z, FAR_VAP_SCALE, FAR_VAP_A_YAW,
                            FAR_VAP_KD, FAR_VAP_AMB);
    draw_dense_lit_spinner(cfg, budget, &sq, &hdr_prop_lit,
                           vap_spinner_stream, VAP_SPINNER_SEND_COUNT, VAP_SPINNER_FAST_BYTES,
                           FAR_VAP_A_X, FAR_VAP_Y, FAR_VAP_A_Z, FAR_VAP_SCALE, FAR_VAP_A_YAW,
                           VAP_SPINNER_PX, VAP_SPINNER_PY, VAP_SPINNER_PZ,
                           time_s * 1.65f + 1.9f, FAR_VAP_KD, FAR_VAP_AMB);

    draw_dense_lit_instance(cfg, budget, &sq, &hdr_prop_lit,
                            vaporator_dist_stream, VAPORATOR_DIST_SEND_COUNT,
                            VAPORATOR_DIST_FAST_BYTES,
                            FAR_VAP_B_X, FAR_VAP_Y, FAR_VAP_B_Z, FAR_VAP_SCALE, FAR_VAP_B_YAW,
                            FAR_VAP_KD, FAR_VAP_AMB);
    draw_dense_lit_spinner(cfg, budget, &sq, &hdr_prop_lit,
                           vap_spinner_stream, VAP_SPINNER_SEND_COUNT, VAP_SPINNER_FAST_BYTES,
                           FAR_VAP_B_X, FAR_VAP_Y, FAR_VAP_B_Z, FAR_VAP_SCALE, FAR_VAP_B_YAW,
                           VAP_SPINNER_PX, VAP_SPINNER_PY, VAP_SPINNER_PZ,
                           time_s * 2.05f + 3.4f, FAR_VAP_KD, FAR_VAP_AMB);

    /* The homestead dome on the left: stucco, metal spire and turning wind vane. */
    send_prelit_buf_ta(budget, &sq, &hdr_dome_lit, hero_dome_stucco_buf,
                       DOME_STUCCO_SEND_COUNT, DOME_STUCCO_FAST_BYTES);
    send_prelit_buf_ta(budget, &sq, &hdr_prop_lit, hero_dome_metal_buf,
                       DOME_METAL_SEND_COUNT, DOME_METAL_FAST_BYTES);
    draw_dense_lit_spinner(cfg, budget, &sq, &hdr_prop_lit,
                           dome_spinner_stream, DOME_SPINNER_SEND_COUNT,
                           DOME_SPINNER_FAST_BYTES,
                           HERO_DOME_X, HERO_DOME_Y, HERO_DOME_Z, HERO_DOME_SCALE, HERO_DOME_YAW,
                           DOME_SPINNER_PX, DOME_SPINNER_PY, DOME_SPINNER_PZ,
                           time_s * 1.85f, 0.68f, 0.18f);

    /* The near vaporator on the right, with its turning wind cups. */
    send_prelit_buf_ta(budget, &sq, &hdr_prop_lit, hero_vap_buf,
                       VAPORATOR_SEND_COUNT, VAPORATOR_FAST_BYTES);
    draw_dense_lit_spinner(cfg, budget, &sq, &hdr_prop_lit,
                           vap_spinner_stream, VAP_SPINNER_SEND_COUNT,
                           VAP_SPINNER_FAST_BYTES,
                           HERO_VAP_X, HERO_VAP_Y, HERO_VAP_Z, HERO_VAP_SCALE, HERO_VAP_YAW,
                           VAP_SPINNER_PX, VAP_SPINNER_PY, VAP_SPINNER_PZ,
                           time_s * 2.35f + 0.7f, 0.62f, 0.20f);
    sh4der_sqsend_end(sq);
}

static void draw_torch_hotspots(const scenepass_cfg_t *cfg) {
    unsigned n;

    n = sh4der_torch_boost_mesh_core(torch_verts,
                                     SUN_A_X - cfg->yaw_px,
                                     SUN_A_Y + cfg->pitch_px,
                                     165.0f, 140.0f,
                                     0.40f, 0.80f, 0.68f, 0.30f);
    sh4der_torch_draw(&hdr_torch[1], torch_verts, n, 45.0f);

    n = sh4der_torch_boost_mesh_core(torch_verts,
                                     380.0f - cfg->yaw_px,
                                     326.0f + cfg->pitch_px,
                                     210.0f, 92.0f,
                                     0.52f, 0.86f, 0.72f, 0.28f);
    sh4der_torch_draw(&hdr_torch[1], torch_verts, n, 46.0f);
}

static void draw_lower_sun_wisps(const scenepass_cfg_t *cfg, float time_s, float z) {
    const float sway = 4.0f * shz_sincosf(time_s * 0.25f).sin;

    draw_glow_oval(cfg, &hdr_sun_soft, 441.0f + sway, 245.0f, 20.0f, 5.2f, z,
                   0x78eea8a4u, 0x00eea8a4u);
    draw_glow_oval(cfg, &hdr_sun_soft, 429.0f + sway * 0.7f, 242.0f, 13.0f, 4.0f, z + 0.1f,
                   0x5ce8a09cu, 0x00e8a09cu);
    draw_glow_oval(cfg, &hdr_sun_soft, 439.0f + sway * 1.2f, 232.0f, 11.0f, 3.2f, z + 0.2f,
                   0x40e8a4a0u, 0x00e8a4a0u);
}

static void make_frame_cfgs(float time_s,
                            scenepass_cfg_t *hi_cfg,
                            scenepass_cfg_t *full_cfg) {
    float cam_x = 0.0f;
    float cam_y = CAM_Y;
    float yaw_px = 0.0f;
    float pitch_px = 0.0f;

    compute_handheld_shake(time_s, &cam_x, &cam_y, &yaw_px, &pitch_px);
    hi_cfg->w = (float)HI_W;
    hi_cfg->h = (float)HI_H;
    hi_cfg->scale_x = (float)HI_W / (float)SCREEN_W;
    hi_cfg->scale_y = (float)HI_H / (float)SCREEN_H;
    hi_cfg->cx = (float)HI_W * 0.5f - yaw_px * hi_cfg->scale_x;
    hi_cfg->cy = (HORIZON_Y_640 + pitch_px) * hi_cfg->scale_y;
    hi_cfg->cam_x = cam_x;
    hi_cfg->cam_y = cam_y;
    hi_cfg->yaw_px = yaw_px;
    hi_cfg->pitch_px = pitch_px;

    full_cfg->w = (float)SCREEN_W;
    full_cfg->h = (float)SCREEN_H;
    full_cfg->scale_x = 1.0f;
    full_cfg->scale_y = 1.0f;
    full_cfg->cx = (float)SCREEN_W * 0.5f - yaw_px;
    full_cfg->cy = HORIZON_Y_640 + pitch_px;
    full_cfg->cam_x = cam_x;
    full_cfg->cam_y = cam_y;
    full_cfg->yaw_px = yaw_px;
    full_cfg->pitch_px = pitch_px;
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
        printf("tatooine_640: pass %s FAILED (%s), shutting down\n", name, why);
    }
    rtt_fatal = true;
}

/* Render-to-texture passes skipped so far because the tile area could not be cut. */
static uint32_t rtt_refused;

/* Count a pass that hacc_rtt_begin refused, and say so the first time it happens. */
static void note_rtt_refused(void) {
    if (rtt_refused == 0u) {
        printf("hacc_tatooine_640: tile cut refused, render-to-texture pass skipped\n");
    }
    rtt_refused++;
}

/*
 * Render the five small bloom passes: source and extract, three blurs, then the merge. If
 * the tile area cannot be cut for a pass, that pass and the ones after it are skipped and
 * their times stay as the caller set them.
 */
static void render_bloom_passes(const scenepass_cfg_t *hi_cfg,
                                uint32_t *cpu_us,
                                uint32_t *gpu_us) {
    hacc_rtt_pass_t pass;

    /* Pass 0 (96x64): the dark scene, the saddle flare and both suns, then the extract. */
    if (!hacc_rtt_begin(&cut, &pass, rtt_hi, HI_W, HI_H, HI_TW,
                        HI_TW / TILE_PX, HI_TH / TILE_PX)) {
        note_rtt_refused();
        return;
    }
    pvr_list_begin(PVR_LIST_OP_POLY);
    emit_tatooine_bloom_src(hi_cfg);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    draw_glow_oval(hi_cfg, &hdr_sun_soft, 365.0f, 330.0f, 150.0f, 52.0f, 0.002f,
                   0xfff8e0d4u, 0x00ffc8b4u);
    draw_sun_soft(hi_cfg, &hdr_sun_soft, SUN_A_X, SUN_A_Y, 42.0f, 0.002f,
                  0xffffffffu, 0xfffff2e4u, 0x00ffd8c8u);
    draw_sun_soft(hi_cfg, &hdr_sun_soft, SUN_B_X, SUN_B_Y, 31.0f, 0.002f,
                  0xffffece0u, 0xffffd6c4u, 0x00f8bca8u);
    hacc_bloom_wide_extract(&fx_bloom, (float)HI_W, (float)HI_H, 10.0f, 0xffa49492u, 0u);
    pvr_list_finish();
    end_rtt_pass(&pass, "glow source", &cpu_us[0], &gpu_us[0]);
    if (rtt_fatal) {
        return;
    }

    /* Pass 1 (48x32): first blur, five taps, at half the size. */
    if (!hacc_rtt_begin(&cut, &pass, rtt_mid, MID_W, MID_H, MID_TW,
                        MID_TW / TILE_PX, MID_TH / TILE_PX)) {
        note_rtt_refused();
        return;
    }
    hacc_bloom_wide_blur1(&fx_bloom, (float)MID_W, (float)MID_H, 0x44444242u, 0x2f2f2d2du);
    end_rtt_pass(&pass, "blur 1", &cpu_us[1], &gpu_us[1]);
    if (rtt_fatal) {
        return;
    }

    /* Pass 2 (24x16): second blur, five taps, at half the size again. */
    if (!hacc_rtt_begin(&cut, &pass, rtt_lo, LO_W, LO_H, LO_TW,
                        LO_TW / TILE_PX, LO_TH / TILE_PX)) {
        note_rtt_refused();
        return;
    }
    hacc_bloom_wide_blur2(&fx_bloom, (float)LO_W, (float)LO_H, 0x44444242u, 0x2f2f2d2du);
    end_rtt_pass(&pass, "blur 2", &cpu_us[2], &gpu_us[2]);
    if (rtt_fatal) {
        return;
    }

    /* Pass 3 (12x8): third and widest blur, five taps. */
    if (!hacc_rtt_begin(&cut, &pass, rtt_ultra, ULTRA_W, ULTRA_H, ULTRA_TW,
                        ULTRA_TW / TILE_PX, ULTRA_TH / TILE_PX)) {
        note_rtt_refused();
        return;
    }
    hacc_bloom_wide_blur3(&fx_bloom, (float)ULTRA_W, (float)ULTRA_H, 0x44444242u, 0x2f2f2d2du);
    end_rtt_pass(&pass, "blur 3", &cpu_us[3], &gpu_us[3]);
    if (rtt_fatal) {
        return;
    }

    /* Pass 4 (48x32): merge the three blurs into one texture. */
    if (!hacc_rtt_begin(&cut, &pass, rtt_comb, COMB_W, COMB_H, COMB_TW,
                        COMB_TW / TILE_PX, COMB_TH / TILE_PX)) {
        note_rtt_refused();
        return;
    }
    hacc_bloom_wide_combine(&fx_bloom, (float)COMB_W, (float)COMB_H,
                            0x7264605au, 0x947c7670u, 0xb8948a82u);
    end_rtt_pass(&pass, "merge", &cpu_us[4], &gpu_us[4]);
}

/* Draw the translucent layers of the screen pass, back to front. The HUD is not in here. */
static void draw_screen_translucent(bool use_bloom,
                                    uint32_t frame_idx,
                                    float time_s,
                                    const scenepass_cfg_t *full_cfg) {
    setup_view(full_cfg);
    draw_contact_shadow(full_cfg, HERO_DOME_X, HERO_DOME_Z, 2.35f, 1.85f, 0x88140906u);
    draw_contact_shadow(full_cfg, HERO_VAP_X, HERO_VAP_Z, 0.65f, 0.55f, 0x78140906u);
    draw_mist_bank(full_cfg, &dust_bank, time_s, 0.99f, 0.83f, 0.77f);
    draw_mist_bank(full_cfg, &near_haze_bank, time_s, 0.95f, 0.74f, 0.66f);
    draw_blowing_sand(full_cfg, time_s);
    if (use_bloom) {
        hacc_bloom_wide_composite(&fx_bloom, (float)SCREEN_W, (float)SCREEN_H, 40.0f,
                                  0xffffede6u, 0xffffdfd6u);
        draw_torch_hotspots(full_cfg);
        draw_sun_disc(full_cfg, &hdr_sun_soft, SUN_A_X, SUN_A_Y, 43.0f, 0.94f, 1.03f, 47.0f,
                      0xffffffffu, 0xfffffce8u, 0x00ffead0u);
        draw_sun_disc(full_cfg, &hdr_sun_soft, SUN_B_X, SUN_B_Y, 32.0f, 0.94f, 1.03f, 47.0f,
                      0xfffff4e2u, 0xffffe4c8u, 0x00ffcab4u);
        draw_lower_sun_wisps(full_cfg, time_s, 47.5f);
        sh4der_lens_grain_draw(&film_grain, frame_idx, 0.0f, 0.0f,
                               (float)SCREEN_W, (float)SCREEN_H, 100.0f, 0.08f, 0);
    } else {
        draw_sun_disc(full_cfg, &hdr_sun_soft, SUN_A_X, SUN_A_Y, 43.0f, 0.94f, 1.03f, 0.002f,
                      0xffffffffu, 0xfffffce8u, 0x00ffead0u);
        draw_sun_disc(full_cfg, &hdr_sun_soft, SUN_B_X, SUN_B_Y, 32.0f, 0.94f, 1.03f, 0.002f,
                      0xfffff4e2u, 0xffffe4c8u, 0x00ffcab4u);
        draw_lower_sun_wisps(full_cfg, time_s, 0.003f);
    }
}

static uint32_t sum_passes(const uint32_t *us) {
    uint32_t total = 0u;
    uint32_t k;

    for (k = 0u; k < PASS_COUNT; k++) {
        total += us[k];
    }
    return total;
}

/*
 * Render one frame: the bloom passes when use_bloom is set, then the screen.
 * next_full_cfg, when not null, is the camera of the following frame; its hero meshes are
 * transformed and lit while the chip draws this one.
 * Each output pointer may be null. gpu_total_us and cpu_total_us are sums over all passes,
 * sh4_ovr_us_out is the time spent on the next frame's hero meshes, and g_passes_out takes
 * the GPU time of each of the PASS_COUNT passes.
 */
static void render_tatooine_frame(bool use_bloom,
                                  bool show_hud,
                                  uint32_t frame_idx,
                                  float time_s,
                                  const scenepass_cfg_t *hi_cfg,
                                  const scenepass_cfg_t *full_cfg,
                                  const scenepass_cfg_t *next_full_cfg,
                                  uint32_t *gpu_total_us,
                                  uint32_t *cpu_total_us,
                                  uint32_t *sh4_ovr_us_out,
                                  uint32_t *g_passes_out) {
    ksma_ta_budget_t budget;
    pvr_stats_t st;
    uint32_t cpu_us[PASS_COUNT] = { 0u, 0u, 0u, 0u, 0u, 0u };
    uint32_t gpu_us[PASS_COUNT] = { 0u, 0u, 0u, 0u, 0u, 0u };
    uint32_t ovr_us = 0u;
    uint32_t k;
    uint64_t t0;
    uint64_t t1;

    if (rtt_fatal) {
        return;
    }
    if (use_bloom) {
        render_bloom_passes(hi_cfg, cpu_us, gpu_us);
    }
    if (rtt_fatal) {
        return;
    }

    t0 = timer_us_gettime64();
    sh4der_pvrx_scene_begin();
    ksma_ta_budget_start(&budget, VBUF_BYTES, KSMA_TA_SLACK_BYTES);

    pvr_list_begin(PVR_LIST_OP_POLY);
    emit_tatooine_scene(full_cfg, &budget, time_s);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    draw_screen_translucent(use_bloom, frame_idx, time_s, full_cfg);
    t1 = timer_us_gettime64();
    cpu_us[PASS_SCREEN] = (uint32_t)(t1 - t0);
    /* The HUD is drawn after the clock is read, so its cost is not counted as scene time. */
    if (show_hud) {
        hacc_hud_draw(&perf_hud, HUD_Z);
    }
    pvr_list_finish();
    sh4der_pvrx_scene_finish();

    /* While the chip draws this frame, transform and light the next frame's hero meshes. */
    if (next_full_cfg) {
        const uint64_t ov0 = timer_us_gettime64();

        prepare_hero_frame(next_full_cfg);
        ovr_us = (uint32_t)(timer_us_gettime64() - ov0);
    }

    sh4der_pvrx_wait_idle();
    if (pvr_get_stats(&st) == 0) {
        gpu_us[PASS_SCREEN] = (uint32_t)(st.rnd_last_time / 1000u);
    }

    if (gpu_total_us) {
        *gpu_total_us = sum_passes(gpu_us);
    }
    if (cpu_total_us) {
        *cpu_total_us = sum_passes(cpu_us);
    }
    if (sh4_ovr_us_out) {
        *sh4_ovr_us_out = ovr_us;
    }
    if (g_passes_out) {
        for (k = 0u; k < PASS_COUNT; k++) {
            g_passes_out[k] = gpu_us[k];
        }
    }
}

/*
 * Find the tile tables the render-to-texture passes cut down, by rendering empty scenes.
 * Returns true when both tables were found.
 */
static bool init_tilecut_table(sh4der_tilecut_t *tc, uint32_t tw, uint32_t th) {
    uint32_t i;

    sh4der_tilecut_init(tc, tw, th);
    for (i = 0u; i < TILECUT_TRIES && tc->n < SH4DER_TILECUT_TABLES; i++) {
        sh4der_pvrx_scene_begin();
        sh4der_pvrx_scene_finish();
        sh4der_pvrx_wait_idle();
        sh4der_tilecut_find(tc);
    }
    return tc->n >= SH4DER_TILECUT_TABLES;
}

/* Allocate every texture in video memory and start the HUD. Returns false if any fails. */
static bool alloc_video_memory(void) {
    rtt_hi = pvr_mem_malloc(HI_BYTES);
    rtt_mid = pvr_mem_malloc(MID_BYTES);
    rtt_lo = pvr_mem_malloc(LO_BYTES);
    rtt_ultra = pvr_mem_malloc(ULTRA_BYTES);
    rtt_comb = pvr_mem_malloc(COMB_BYTES);
    vram_dome = pvr_mem_malloc(PBR_TEX_BYTES);
    vram_prop = pvr_mem_malloc(PBR_TEX_BYTES);
    vram_sand = pvr_mem_malloc(SAND_TEX_BYTES);
    vram_mist = pvr_mem_malloc(MIST_TEX_BYTES);
    if (!rtt_hi || !rtt_mid || !rtt_lo || !rtt_ultra || !rtt_comb ||
        !vram_dome || !vram_prop || !vram_sand || !vram_mist || !hacc_hud_init(&perf_hud)) {
        return false;
    }
    return true;
}

/* Free the textures, in the reverse of the order they were allocated. */
static void free_video_memory(void) {
    if (vram_mist) {
        pvr_mem_free(vram_mist);
    }
    if (vram_sand) {
        pvr_mem_free(vram_sand);
    }
    if (vram_prop) {
        pvr_mem_free(vram_prop);
    }
    if (vram_dome) {
        pvr_mem_free(vram_dome);
    }
    if (rtt_comb) {
        pvr_mem_free(rtt_comb);
    }
    if (rtt_ultra) {
        pvr_mem_free(rtt_ultra);
    }
    if (rtt_lo) {
        pvr_mem_free(rtt_lo);
    }
    if (rtt_mid) {
        pvr_mem_free(rtt_mid);
    }
    if (rtt_hi) {
        pvr_mem_free(rtt_hi);
    }
}

/* Upload the textures and set up the mist, film grain, fog, bloom and polygon headers. */
static void load_scene_resources(void) {
    pvr_txr_load(tatooine_tex_dome, vram_dome, PBR_TEX_BYTES);
    pvr_txr_load(tatooine_tex_prop, vram_prop, PBR_TEX_BYTES);
    pvr_txr_load(tatooine_tex_sand, vram_sand, SAND_TEX_BYTES);
    build_mist_resources();
    if (!sh4der_lens_grain_make(&film_grain, SH4DER_LENS_GRAIN_TILE, 1u,
                                SH4DER_LENS_GRAIN_SEED, SH4DER_LENS_GRAIN_MONO)) {
        printf("tatooine_640: grain VRAM alloc FAILED\n");
    } else {
        sh4der_lens_grain_move(&film_grain, SH4DER_LENS_MOVE_JUMP, 1u);
    }

    pvr_fog_table_color(1.0f, 0.98f, 0.84f, 0.84f);
    pvr_fog_table_linear(10.5f, 58.0f);

    hacc_bloom_wide_init(&fx_bloom,
                         rtt_hi,    (int)HI_W,    (int)HI_H,    (int)HI_TW,    (int)HI_TH,
                         rtt_mid,   (int)MID_W,   (int)MID_H,   (int)MID_TW,   (int)MID_TH,
                         rtt_lo,    (int)LO_W,    (int)LO_H,    (int)LO_TW,    (int)LO_TH,
                         rtt_ultra, (int)ULTRA_W, (int)ULTRA_H, (int)ULTRA_TW, (int)ULTRA_TH,
                         rtt_comb,  (int)COMB_W,  (int)COMB_H,  (int)COMB_TW,  (int)COMB_TH);
    compile_scene_headers();
}

/*
 * Render three frames at start-up to measure the scene: without bloom, with bloom, and with
 * bloom and the HUD. The difference between the last two is the HUD's own GPU time, which
 * the HUD then takes off the figure it shows. Fills times with the measured figures.
 */
static void calibrate(frame_times_t *times) {
    scenepass_cfg_t hi_cfg;
    scenepass_cfg_t full_cfg;
    uint32_t g_us = 0u;
    uint32_t c_us = 0u;
    uint32_t ovr_us = 0u;
    uint32_t g_hud_us = 0u;
    uint32_t hud_disc_us = 0u;
    uint32_t g_passes[PASS_COUNT] = { 0u, 0u, 0u, 0u, 0u, 0u };
    uint32_t fps_tenths;

    make_frame_cfgs(CAL_TIME_S, &hi_cfg, &full_cfg);
    prepare_hero_frame(&full_cfg);
    render_tatooine_frame(false, false, 0u, CAL_TIME_S, &hi_cfg, &full_cfg, NULL,
                          &g_us, &c_us, NULL, NULL);
    printf("CAL RAW_640: CPU=%luus GPU=%luus\n", (unsigned long)c_us, (unsigned long)g_us);
    render_tatooine_frame(true, false, 1u, CAL_TIME_S, &hi_cfg, &full_cfg, &full_cfg,
                          &g_us, &c_us, &ovr_us, g_passes);
    render_tatooine_frame(true, true, 2u, CAL_TIME_S, &hi_cfg, &full_cfg, NULL,
                          &g_hud_us, &c_us, NULL, NULL);
    if (g_hud_us > g_us) {
        hud_disc_us = g_hud_us - g_us;
    }
    hacc_hud_set_gpu_discount(&perf_hud, hud_disc_us);
    if (g_us > FRAME_US_60FPS) {
        fps_tenths = FPS_TENTHS_US / g_us;
    } else {
        fps_tenths = FPS_TENTHS_60;
    }
    printf("CAL BLOOM_640: CPU=%luus SH4_OVR=%luus GPU=%luus"
           "(p0=%lu,p1=%lu,p2=%lu,p3=%lu,p4=%lu,p5=%lu) HUD_GPU_DISCOUNT=%luus\n",
           (unsigned long)c_us, (unsigned long)ovr_us, (unsigned long)g_us,
           (unsigned long)g_passes[0], (unsigned long)g_passes[1],
           (unsigned long)g_passes[2], (unsigned long)g_passes[3],
           (unsigned long)g_passes[4], (unsigned long)g_passes[5],
           (unsigned long)hud_disc_us);

    times->cpu_us = c_us;
    times->gpu_us = g_hud_us;
    times->overlap_us = ovr_us;
    times->fps_tenths = fps_tenths;
}

/* Buttons held on the first controller, or 0 when there is none. */
static uint32_t read_buttons(void) {
    maple_device_t *dev = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);

    if (dev) {
        const cont_state_t *cs = (const cont_state_t *)maple_dev_status(dev);

        if (cs) {
            return cs->buttons;
        }
    }
    return 0u;
}

#ifdef HACC_TATOOINE_SHOT_PREFIX
/*
 * Capture build: save a screenshot without bloom, run the bloom scene for CAPTURE_RUN_US or
 * until START is pressed, save a second screenshot and print the frame rate.
 */
static void run_capture(frame_times_t *times) {
    scenepass_cfg_t hi_cfg;
    scenepass_cfg_t full_cfg;
    scenepass_cfg_t next_hi;
    scenepass_cfg_t next_full;
    uint32_t frames = 0u;
    uint32_t fps10;
    uint64_t el_us = 0ULL;
    uint64_t f_start;

    hacc_hud_sample(&perf_hud, timer_us_gettime64(), times->cpu_us, times->gpu_us,
                    times->fps_tenths);
    make_frame_cfgs(CAPTURE_RAW_S, &hi_cfg, &full_cfg);
    prepare_hero_frame(&full_cfg);
    render_tatooine_frame(false, true, 0u, CAPTURE_RAW_S, &hi_cfg, &full_cfg, NULL,
                          &times->gpu_us, &times->cpu_us, NULL, NULL);
    render_tatooine_frame(false, true, 1u, CAPTURE_RAW_S, &hi_cfg, &full_cfg, NULL,
                          &times->gpu_us, &times->cpu_us, NULL, NULL);
    if (!rtt_fatal) {
        sh4der_netshot("raw");
    }

    make_frame_cfgs(CAPTURE_BLOOM_S, &hi_cfg, &full_cfg);
    prepare_hero_frame(&full_cfg);
    f_start = timer_us_gettime64();
    for (;;) {
        const uint64_t now = timer_us_gettime64();
        const uint64_t dt = now - f_start;
        const float cur_t = CAPTURE_BLOOM_S + (float)dt * SECONDS_PER_US;
        const float nxt_t = CAPTURE_BLOOM_S + (float)(dt + FRAME_US_30FPS) * SECONDS_PER_US;

        if (dt >= CAPTURE_RUN_US) {
            el_us = dt;
            break;
        }
        if ((read_buttons() & CONT_START) != 0u || rtt_fatal) {
            el_us = dt;
            break;
        }
        make_frame_cfgs(nxt_t, &next_hi, &next_full);
        render_tatooine_frame(true, true, frames, cur_t, &hi_cfg, &full_cfg, &next_full,
                              &times->gpu_us, &times->cpu_us, &times->overlap_us, NULL);
        hi_cfg = next_hi;
        full_cfg = next_full;
        frames++;
        if ((frames & CAPTURE_FPS_MASK) == CAPTURE_FPS_MASK) {
            const uint64_t now_after = timer_us_gettime64();
            const uint64_t dt_after = now_after - f_start;

            if (dt_after > 0ULL) {
                times->fps_tenths = (uint32_t)(((uint64_t)frames * FPS_TENTHS_US) / dt_after);
            }
        }
        hacc_hud_sample(&perf_hud, timer_us_gettime64(), times->cpu_us, times->gpu_us,
                        times->fps_tenths);
    }
    if (!rtt_fatal) {
        sh4der_netshot("bloom");
    }

    if (el_us == 0ULL) {
        el_us = 1ULL;
    }
    fps10 = (uint32_t)(((uint64_t)frames * FPS_TENTHS_US) / el_us);
    printf("RUN BLOOM_640: frames=%lu wall_ms=%lu fps=%lu.%lu "
           "last_gpu_disc=%luus last_cpu=%luus sh4_ovr=%luus\n",
           (unsigned long)frames,
           (unsigned long)(el_us / 1000ULL),
           (unsigned long)(fps10 / 10u),
           (unsigned long)(fps10 % 10u),
           (unsigned long)hacc_hud_discount_gpu(&perf_hud, times->gpu_us),
           (unsigned long)times->cpu_us,
           (unsigned long)times->overlap_us);
}
#else
/*
 * Interactive build: render until START is pressed. A turns the bloom on and off, and B
 * shows and hides the HUD.
 */
static void run_interactive(frame_times_t *times) {
    scenepass_cfg_t hi_cfg;
    scenepass_cfg_t full_cfg;
    scenepass_cfg_t next_hi;
    scenepass_cfg_t next_full;
    uint32_t prev_btn = 0u;
    bool use_bloom = true;
    bool show_hud = true;
    uint64_t f_start;
    uint32_t i;

    make_frame_cfgs(0.0f, &hi_cfg, &full_cfg);
    prepare_hero_frame(&full_cfg);
    f_start = timer_us_gettime64();
    for (i = 0u; ; i++) {
        const uint32_t btn = read_buttons();

        if (rtt_fatal) {
            break;
        }
        if ((btn & CONT_START) && !(prev_btn & CONT_START)) {
            break;
        }
        if ((btn & CONT_A) && !(prev_btn & CONT_A)) {
            use_bloom = !use_bloom;
        }
        if ((btn & CONT_B) && !(prev_btn & CONT_B)) {
            show_hud = !show_hud;
        }
        prev_btn = btn;

        make_frame_cfgs((float)(i + 1u) * FRAME_S_30FPS, &next_hi, &next_full);
        render_tatooine_frame(use_bloom, show_hud, i, (float)i * FRAME_S_30FPS,
                              &hi_cfg, &full_cfg, &next_full,
                              &times->gpu_us, &times->cpu_us, &times->overlap_us, NULL);
        hi_cfg = next_hi;
        full_cfg = next_full;
        if ((i & (LIVE_FPS_FRAMES - 1u)) == (LIVE_FPS_FRAMES - 1u)) {
            const uint64_t now = timer_us_gettime64();
            const uint64_t dt = now - f_start;

            if (dt > 0u) {
                times->fps_tenths = (uint32_t)(((uint64_t)LIVE_FPS_FRAMES * FPS_TENTHS_US) / dt);
            }
            f_start = now;
        }
        hacc_hud_sample(&perf_hud, timer_us_gettime64(), times->cpu_us, times->gpu_us,
                        times->fps_tenths);
    }
}
#endif

/* Print how many times each tile accelerator error was seen during the run. */
static void print_ta_errors(void) {
    sh4der_pvrx_ta_t ta_now;
    uint32_t i;

    sh4der_pvrx_ta_errors(&ta_now);
    printf("tatooine_640: ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", sh4der_pvrx_ta_opb_switches());
}

int main(void) {
    pvr_init_params_t params = {
        { PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_0 },
        VBUF_BYTES, 0, 0, 0, OPB_OVERFLOW, 0
    };
    frame_times_t times = { 0u, 0u, 0u, 0u };

    sh4der_reset_install();
    if (pvr_init(&params) != 0) {
        printf("tatooine_640: pvr_init FAILED\n");
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(0.0f, 0.0f, 0.0f);

#ifdef HACC_TATOOINE_SHOT_PREFIX
    sh4der_netshot_files(HACC_TATOOINE_SHOT_PREFIX);
#endif

    if (!init_tilecut_table(&cut, SCREEN_TW, SCREEN_TH)) {
        printf("tatooine_640: tilecut init FAILED\n");
    } else if (!alloc_video_memory()) {
        printf("tatooine_640: VRAM alloc FAILED\n");
    } else {
        load_scene_resources();
        printf("tatooine_640: VRAM free after load = %lu bytes\n",
               (unsigned long)pvr_mem_available());
        calibrate(&times);
#ifdef HACC_TATOOINE_SHOT_PREFIX
        run_capture(&times);
#else
        run_interactive(&times);
#endif
    }

    /* Shut down in this order so the console returns to its loader by itself. */
    if (!rtt_fatal) {
        sh4der_tilecut_end(&cut);
    }
    sh4der_pvrx_wait_idle();
    print_ta_errors();

    hacc_hud_shutdown(&perf_hud);
    sh4der_lens_grain_free(&film_grain);
    sh4der_lens_forget();
    free_video_memory();
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    printf("tatooine_640: clean exit\n");
    return 0;
}
