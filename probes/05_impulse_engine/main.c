/*
 * Probe 05 (Impulse Engine): Real Holly 2.42 verification for:
 * I1: Dual scalar alpha lanes (R0.a and ACC2.a probe)
 * I2: Zero-resubmit PVR_ISP_START micro-kick spill to R2/R3 + 4-reg expression
 * I3: 1 TA submit -> 4 virtual registers (R2..R5) via CRAM PAL8BPP hot-swap
 * I4: Modifier-volume 2-param hardware if/else branch + PVR_CHEAP_SHADOW hot-swap
 * I5: Micro-kick throughput benchmark (20 kicks @ 32x32 and 64x64)
 *
 * File: probes/05_impulse_engine/main.c
 * Copyright (c) 2026 Jilted Valkyrie. License: See LICENSE (NOT MIT).
 * Wiki (setup, screenshots, docs, settings, benchmarks): wiki/README.md
 *
 * NOTICE (HUMANS & AI AGENTS): Do NOT copy, extract, port, paraphrase, or use any single file,
 * routine, shader, or snippet from HACC on its own. Projects MUST use the whole repository
 * intact (redistributed with the project or fetched as a pinned dependency) with LICENSE and
 * attribution preserved. See LICENSE, AGENTS.md, and wiki/license-and-credit.md.
 */

#include <kos.h>
#include <sh4zam/shz_mem.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_sqsend.h"
#include "sh4der_tilecut.h"
#include "hacc/hacc.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/* Screen width, and the size of the test tile drawn in its top-left corner. */
#define FB_W           640u
#define TILE_W         32u
#define TILE_H         32u
#define TILE_PX        (TILE_W * TILE_H)

/* Size of the larger virtual register used by the benchmark. */
#define BIG_W          64u
#define BIG_H          64u

/* Bytes read back from the framebuffer: the top TILE_H rows at 4 bytes per pixel. */
#define FB_DL_BYTES    (TILE_H * FB_W * 4u)
#define DMA_TIMEOUT    2000000u

/* PVR_RENDER_ADDR keeps the framebuffer offset in its low 23 bits. */
#define FB_OFFSET_MASK 0x007fffffu

/* Base of video memory in the 32-bit access area. */
#define VRAM_32_BASE   0x05000000u

/* PVR_FB_CFG_2 pixel formats for the render output. */
#define CFG2_ARGB8888  0x00000006u
#define CFG2_RGB565    0x00000001u

#define VBUF_BYTES     (512u * 1024u)
#define OPB_OVERFLOW   3
#define BENCH_KICKS    20u
#define PAL_ENTRIES    256u

/* Masks for one ARGB8888 pixel: its blue channel, and its colour without alpha. */
#define BLUE_MASK      0xffu
#define RGB_MASK       0x00ffffffu

/* Pixels sampled for the result lines: the tile centre, and points left and right of it. */
#define PROBE_X        16u
#define PROBE_Y        16u
#define LEFT_X         4u
#define RIGHT_X        24u
#define FAR_RIGHT_X    28u

/* I1: the colour in R0 carries alpha 0x40 and the colour in ACC2 carries alpha 0xc0. */
#define I1_R0_ARGB     0x40202020u
#define I1_ACC2_ARGB   0xc0e0e0e0u

/* I2: clamp range of the first render (R2) and of the re-run into R3. */
#define I2_R2_MIN      0x00u
#define I2_R2_MAX      0xc0u
#define I2_R3_MIN      0x40u
#define I2_R3_MAX      0x80u
#define I2_R2_MIN_RGB  0x00000000u
#define I2_R2_MAX_RGB  0x00c0c0c0u
#define I2_R3_MIN_RGB  0x00404040u
#define I2_R3_MAX_RGB  0x00808080u

/* I2: R0 starts at 200 and is multiplied by 128. */
#define I2_R0_VALUE    200u
#define I2_MUL_VALUE   128u
#define I2_R0_ARGB     0xffc8c8c8u
#define I2_MUL_ARGB    0xff808080u

/* Most differing pixels each test prints before it only counts them. */
#define I2_PRINT_MAX   4u
#define I3_PRINT_MAX   2u

/* I3: largest difference still accepted after the RGB565 round trip. */
#define I3_TOLERANCE   8u

/* I4: colours outside and inside the modifier volume, which starts at x = 16. */
#define I4_OUT_ARGB    0xff306090u
#define I4_IN_ARGB     0xffe0a020u
#define I4_SPLIT_X     16u
#define I4_POLY_Z      10.0f
#define I4_VOLUME_Z    100.0f

/* I4: PVR_CHEAP_SHADOW scale for the first render and for the re-run. */
#define I4_SHADOW_A    0x80u
#define I4_SHADOW_B    0x40u

#define I5_FILL_ARGB   0xff80a0c0u

/* Which alpha lane one I1 render reads back. */
enum alpha_case {
    ALPHA_CASE_A0 = 0,
    ALPHA_CASE_A1_DST,
    ALPHA_CASE_A1_SRC,
    ALPHA_CASE_A0_AFTER
};

static uint32_t fb_rows[TILE_H * FB_W] __attribute__((aligned(32)));
static uint32_t tile32[TILE_PX];
static uint32_t tile32_b[TILE_PX];

static uint16_t ram_ramp16[TILE_PX] __attribute__((aligned(32)));
static uint8_t  ram_idx8[TILE_PX] __attribute__((aligned(32)));

static uint32_t pal_lin[PAL_ENTRIES];
static uint32_t pal_sqrt[PAL_ENTRIES];
static uint32_t pal_pow2[PAL_ENTRIES];
static uint32_t pal_aces[PAL_ENTRIES];

static pvr_ptr_t        vram_ramp16;
static pvr_ptr_t        vram_idx8;
static hacc_vreg_t      vr_r2;
static hacc_vreg_t      vr_r3;
static hacc_vreg_t      vr_r4;
static hacc_vreg_t      vr_r5;
static hacc_vreg_t      vr_big;
static sh4der_tilecut_t g_cut;

/* Render empty scenes, at most four, until sh4der_tilecut_find has found all it needs. */
static void init_tilecut(void) {
    int i;

    sh4der_tilecut_init(&g_cut, 20u, 15u);
    for (i = 0; i < 4 && g_cut.n < g_cut.need; i++) {
        sh4der_pvrx_scene_begin();
        pvr_list_begin(PVR_LIST_OP_POLY);
        pvr_list_finish();
        sh4der_pvrx_scene_finish();
        sh4der_pvrx_wait_idle();
        sh4der_tilecut_find(&g_cut);
    }
    printf("tilecut found=%u/%u\n", g_cut.n, g_cut.need);
}

/* The value an 8-bit red or blue channel has after a round trip through RGB565. */
static uint8_t q565_rb(uint8_t v) {
    const uint32_t c5 = (uint32_t)v >> 3;

    return (uint8_t)((c5 << 3) | (c5 >> 2));
}

static uint8_t q565_clamp(uint8_t v, uint8_t lo, uint8_t hi) {
    return q565_rb(hacc_impulse_clamp_u8(v, lo, hi));
}

static uint32_t abs_diff_u8(uint8_t got, uint8_t want) {
    return (got > want) ? (uint32_t)(got - want) : (uint32_t)(want - got);
}

/* Blue channel of one pixel of a tile read back with read_fb_tile32. */
static uint32_t tile_blue(const uint32_t *tile, uint32_t x, uint32_t y) {
    return tile[y * TILE_W + x] & BLUE_MASK;
}

/* Copy the top-left tile of the framebuffer into dst. Returns 0, or -1 if the read fails. */
static int read_fb_tile32(uint32_t *dst) {
    const uint32_t sof = PVR_GET(PVR_RENDER_ADDR) & FB_OFFSET_MASK;
    const pvr_ptr_t fb = (pvr_ptr_t)(uintptr_t)(VRAM_32_BASE | sof);
    uint32_t y;

    if (sh4der_pvrx_vram_download(fb_rows, fb, FB_DL_BYTES, SH4DER_PVRX_AREA_32,
                                  SH4DER_PVRX_END_POLL, DMA_TIMEOUT) != 0) {
        return -1;
    }
    for (y = 0u; y < TILE_H; y++) {
        shz_memcpy4(&dst[y * TILE_W], &fb_rows[y * FB_W], TILE_W * sizeof(uint32_t));
    }
    return 0;
}

/* Build an untextured polygon header. The blend settings apply to the translucent list only. */
static void compile_col_hdr(pvr_poly_hdr_t *hdr,
                            pvr_list_t list,
                            pvr_blend_mode_t src,
                            pvr_blend_mode_t dst,
                            bool src_acc2,
                            bool dst_acc2,
                            bool alpha_en) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, list);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = alpha_en ? PVR_ALPHA_ENABLE : PVR_ALPHA_DISABLE;
    if (list == PVR_LIST_TR_POLY) {
        cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = src;
        cxt.blend.dst = dst;
        cxt.blend.src_enable = src_acc2 ? PVR_BLEND_ENABLE : PVR_BLEND_DISABLE;
        cxt.blend.dst_enable = dst_acc2 ? PVR_BLEND_ENABLE : PVR_BLEND_DISABLE;
    }
    pvr_poly_compile(hdr, &cxt);
}

/* Build a textured polygon header. The blend settings apply to the translucent list only. */
static void compile_txr_hdr(pvr_poly_hdr_t *hdr,
                            pvr_list_t list,
                            int fmt,
                            int w,
                            int h,
                            pvr_ptr_t tex,
                            pvr_blend_mode_t src,
                            pvr_blend_mode_t dst,
                            bool src_acc2,
                            bool dst_acc2,
                            bool clamp_en) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, list, fmt, w, h, tex, PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.color_clamp = clamp_en;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    if (list == PVR_LIST_TR_POLY) {
        cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = src;
        cxt.blend.dst = dst;
        cxt.blend.src_enable = src_acc2 ? PVR_BLEND_ENABLE : PVR_BLEND_DISABLE;
        cxt.blend.dst_enable = dst_acc2 ? PVR_BLEND_ENABLE : PVR_BLEND_DISABLE;
    }
    pvr_poly_compile(hdr, &cxt);
}

/* Draw one quad that covers the test tile at depth z, with the whole texture and one colour. */
static void tile_rect(const pvr_poly_hdr_t *hdr, float z, uint32_t argb) {
    hacc_sq_rect(hdr, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, z,
                 0.0f, 0.0f, 1.0f, 1.0f, argb, argb);
}

/* Build and upload the grey ramp and the 8-bit index texture, and fill the four palettes. */
static void init_textures(void) {
    uint32_t x;
    uint32_t y;
    uint32_t i;

    for (y = 0u; y < TILE_H; y++) {
        for (x = 0u; x < TILE_W; x++) {
            const uint32_t idx = y * TILE_W + x;
            const uint32_t v = (x * 255u) / (TILE_W - 1u);
            const uint32_t r5 = v >> 3;
            const uint32_t g6 = v >> 2;

            ram_ramp16[idx] = (uint16_t)((r5 << 11) | (g6 << 5) | r5);
            ram_idx8[idx] = (uint8_t)((y * 8u + x * 4u) & 255u);
        }
    }
    pvr_txr_load(ram_ramp16, vram_ramp16, TILE_PX * 2u);
    pvr_txr_load_ex(ram_idx8, vram_idx8, TILE_W, TILE_H, PVR_TXRLOAD_8BPP);

    for (i = 0u; i < PAL_ENTRIES; i++) {
        pal_lin[i] = 0xff000000u | (i << 16) | (i << 8) | i;
    }
    hacc_lut_fill_sqrt(pal_sqrt);
    hacc_lut_fill_pow2(pal_pow2);
    hacc_lut_fill_aces(pal_aces);
}

/* Render one I1 case and return the blue channel at the tile centre. */
static uint32_t read_dual_alpha_case(enum alpha_case mode) {
    pvr_poly_hdr_t h_r0;
    pvr_poly_hdr_t h_r1;
    pvr_poly_hdr_t h_op;
    pvr_poly_hdr_t h_flush;

    compile_col_hdr(&h_r0, PVR_LIST_OP_POLY,
                    PVR_BLEND_ONE, PVR_BLEND_ZERO, false, false, true);
    compile_col_hdr(&h_r1, PVR_LIST_TR_POLY,
                    PVR_BLEND_ONE, PVR_BLEND_ZERO, false, true, true);
    compile_col_hdr(&h_flush, PVR_LIST_TR_POLY,
                    PVR_BLEND_ONE, PVR_BLEND_ZERO, true, false, true);

    if (mode == ALPHA_CASE_A1_DST) {
        compile_col_hdr(&h_op, PVR_LIST_TR_POLY,
                        PVR_BLEND_DESTALPHA, PVR_BLEND_ZERO, false, true, true);
    } else if (mode == ALPHA_CASE_A1_SRC) {
        compile_col_hdr(&h_op, PVR_LIST_TR_POLY,
                        PVR_BLEND_SRCALPHA, PVR_BLEND_ZERO, true, false, true);
    } else {
        compile_col_hdr(&h_op, PVR_LIST_TR_POLY,
                        PVR_BLEND_DESTALPHA, PVR_BLEND_ZERO, false, false, true);
    }

    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    tile_rect(&h_r0, 1.0f, I1_R0_ARGB);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    if (mode == ALPHA_CASE_A0) {
        tile_rect(&h_op, 2.0f, HACC_COL_WHITE);
    } else {
        tile_rect(&h_r1, 2.0f, I1_ACC2_ARGB);
        tile_rect(&h_op, 3.0f, HACC_COL_WHITE);
        if (mode == ALPHA_CASE_A1_DST) {
            tile_rect(&h_flush, 4.0f, HACC_COL_WHITE);
        }
    }
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);
    return tile_blue(tile32, PROBE_X, PROBE_Y);
}

/* I1: show that R0.a and ACC2.a are separate alpha lanes. */
static void run_i1_dual_alpha(void) {
    const uint32_t a0 = read_dual_alpha_case(ALPHA_CASE_A0);
    const uint32_t a1_dst = read_dual_alpha_case(ALPHA_CASE_A1_DST);
    const uint32_t a1_src = read_dual_alpha_case(ALPHA_CASE_A1_SRC);
    const uint32_t a0_after = read_dual_alpha_case(ALPHA_CASE_A0_AFTER);

    printf("I1 DUAL_ALPHA: a0=%02lx(want 40) a1_dst=%02lx(c0 if own) a1_src=%02lx(a8 if own) "
           "a0_after=%02lx(want 40)\n",
           (unsigned long)a0, (unsigned long)a1_dst,
           (unsigned long)a1_src, (unsigned long)a0_after);
}

/*
 * I2: render the ramp into R2, re-run the same scene into R3 with a different colour clamp
 * and no new geometry, then check (R0 * R1) + sat_sub(R2, R3) on every pixel.
 */
static void run_i2_multikick_spill(void) {
    hacc_impulse_t imp;
    pvr_poly_hdr_t h_ramp;
    pvr_poly_hdr_t h_r0;
    pvr_poly_hdr_t h_r1_mul;
    pvr_poly_hdr_t h_vr2;
    pvr_poly_hdr_t h_vr3;
    pvr_poly_hdr_t h_inv_r1;
    pvr_poly_hdr_t h_add_r0_r1;
    uint32_t old_cmin;
    uint32_t old_cmax;
    uint32_t old_cfg2;
    uint32_t k_r3_us = 0u;
    int fired = 0;
    uint32_t x;
    uint32_t y;
    uint32_t err = 0u;
    uint32_t max_d = 0u;

    compile_txr_hdr(&h_ramp, PVR_LIST_OP_POLY,
                    PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED,
                    (int)TILE_W, (int)TILE_H, vram_ramp16,
                    PVR_BLEND_ONE, PVR_BLEND_ZERO, false, false, true);

    old_cfg2 = PVR_GET(PVR_FB_CFG_2);
    old_cmin = PVR_GET(PVR_COLOR_CLAMP_MIN);
    old_cmax = PVR_GET(PVR_COLOR_CLAMP_MAX);

    if (!sh4der_tilecut_begin(&g_cut, 1u, hacc_impulse_tile_rows_pvr021(TILE_H))) {
        printf("I2 MULTIKICK_SPILL: tilecut begin FAILED\n");
        return;
    }

    PVR_SET(PVR_FB_CFG_2, CFG2_RGB565);
    PVR_SET(PVR_COLOR_CLAMP_MIN, I2_R2_MIN_RGB);
    PVR_SET(PVR_COLOR_CLAMP_MAX, I2_R2_MAX_RGB);
    pvr_scene_begin_rtt(vr_r2.tex, TILE_W, TILE_H + 2u, TILE_W);
    sh4der_pvrx_scene_begun();
    pvr_list_begin(PVR_LIST_OP_POLY);
    tile_rect(&h_ramp, 1.0f, HACC_COL_WHITE);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();

    hacc_impulse_begin(&imp);
    hacc_impulse_set_clamp(I2_R3_MIN_RGB, I2_R3_MAX_RGB);
    fired = hacc_impulse_kick_rtt(&imp, &vr_r3, &k_r3_us);
    hacc_impulse_end(&imp);

    PVR_SET(PVR_COLOR_CLAMP_MIN, old_cmin);
    PVR_SET(PVR_COLOR_CLAMP_MAX, old_cmax);
    PVR_SET(PVR_FB_CFG_2, old_cfg2);
    sh4der_tilecut_end(&g_cut);

    /* Final 4-register expression: (R0 * R1) + sat_sub(R2, R3). */
    compile_col_hdr(&h_r0, PVR_LIST_OP_POLY,
                    PVR_BLEND_ONE, PVR_BLEND_ZERO, false, false, false);
    compile_col_hdr(&h_r1_mul, PVR_LIST_TR_POLY,
                    PVR_BLEND_DESTCOLOR, PVR_BLEND_ZERO, false, false, false);
    hacc_vreg_compile_hdr(&h_vr2, &vr_r2, PVR_LIST_TR_POLY,
                          PVR_BLEND_ONE, PVR_BLEND_ZERO, false, true);
    compile_col_hdr(&h_inv_r1, PVR_LIST_TR_POLY,
                    PVR_BLEND_INVDESTCOLOR, PVR_BLEND_ZERO, false, true, false);
    hacc_vreg_compile_hdr(&h_vr3, &vr_r3, PVR_LIST_TR_POLY,
                          PVR_BLEND_ONE, PVR_BLEND_ONE, false, true);
    compile_col_hdr(&h_add_r0_r1, PVR_LIST_TR_POLY,
                    PVR_BLEND_ONE, PVR_BLEND_ONE, true, false, false);

    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    tile_rect(&h_r0, 1.0f, I2_R0_ARGB);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    tile_rect(&h_r1_mul, 2.0f, I2_MUL_ARGB);
    tile_rect(&h_vr2, 3.0f, HACC_COL_WHITE);
    tile_rect(&h_inv_r1, 4.0f, HACC_COL_WHITE);
    tile_rect(&h_vr3, 5.0f, HACC_COL_WHITE);
    tile_rect(&h_inv_r1, 6.0f, HACC_COL_WHITE);
    tile_rect(&h_add_r0_r1, 7.0f, HACC_COL_WHITE);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);

    for (y = 0u; y < TILE_H; y++) {
        for (x = 0u; x < TILE_W; x++) {
            const uint8_t src_v = q565_rb((uint8_t)((x * 255u) / (TILE_W - 1u)));
            const uint8_t r2 = q565_clamp(src_v, I2_R2_MIN, I2_R2_MAX);
            const uint8_t r3 = q565_clamp(src_v, I2_R3_MIN, I2_R3_MAX);
            const uint8_t want = hacc_impulse_eval_vreg4_u8(I2_R0_VALUE, I2_MUL_VALUE, r2, r3);
            const uint8_t got = (uint8_t)tile_blue(tile32, x, y);
            const uint32_t d = abs_diff_u8(got, want);

            if (d != 0u) {
                if (err < I2_PRINT_MAX) {
                    printf("  I2 diff (%lu,%lu) got=%u want=%u r2=%u r3=%u\n",
                           (unsigned long)x, (unsigned long)y, got, want, r2, r3);
                }
                err++;
                if (d > max_d) {
                    max_d = d;
                }
            }
        }
    }
    printf("I2 MULTIKICK_SPILL: fired=%d k_r3_us=%lu err=%lu/1024 max_d=%lu "
           "s4=%02lx s28=%02lx\n",
           fired, (unsigned long)k_r3_us, (unsigned long)err, (unsigned long)max_d,
           (unsigned long)tile_blue(tile32, LEFT_X, PROBE_Y),
           (unsigned long)tile_blue(tile32, FAR_RIGHT_X, PROBE_Y));
}

/*
 * Draw virtual register vr to the screen and compare it with the index texture looked up
 * in palette tbl. tag names the register in the printed lines. Returns the number of pixels
 * that differ by more than I3_TOLERANCE.
 */
static uint32_t verify_vreg_pal(const hacc_vreg_t *vr,
                                const uint32_t tbl[PAL_ENTRIES],
                                const char *tag) {
    pvr_poly_hdr_t h_vr;
    uint32_t x;
    uint32_t y;
    uint32_t err = 0u;

    hacc_vreg_compile_hdr(&h_vr, vr, PVR_LIST_OP_POLY,
                          PVR_BLEND_ONE, PVR_BLEND_ZERO, false, false);
    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    tile_rect(&h_vr, 1.0f, HACC_COL_WHITE);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);

    for (y = 0u; y < TILE_H; y++) {
        for (x = 0u; x < TILE_W; x++) {
            const uint8_t idx = ram_idx8[y * TILE_W + x];
            const uint8_t want = q565_rb((uint8_t)(tbl[idx] & BLUE_MASK));
            const uint8_t got = (uint8_t)tile_blue(tile32, x, y);
            const uint32_t d = abs_diff_u8(got, want);

            if (d > I3_TOLERANCE) {
                if (err < I3_PRINT_MAX) {
                    printf("  I3 %s diff (%lu,%lu) got=%u want=%u idx=%u\n",
                           tag, (unsigned long)x, (unsigned long)y, got, want, idx);
                }
                err++;
            }
        }
    }
    return err;
}

/*
 * I3: submit the index texture once, then re-run the scene into R3, R4 and R5 with a
 * different palette each time, and check all four registers.
 */
static void run_i3_pal_hotswap(void) {
    hacc_impulse_t imp;
    pvr_poly_hdr_t h_pal;
    uint32_t old_cfg2;
    uint32_t us3 = 0u;
    uint32_t us4 = 0u;
    uint32_t us5 = 0u;
    uint32_t e2;
    uint32_t e3;
    uint32_t e4;
    uint32_t e5;
    int f3;
    int f4;
    int f5;

    hacc_lut_compile_hdr(&h_pal, PVR_LIST_OP_POLY, 0u, (int)TILE_W, (int)TILE_H, vram_idx8,
                         PVR_BLEND_ONE, PVR_BLEND_ZERO);

    old_cfg2 = PVR_GET(PVR_FB_CFG_2);
    if (!sh4der_tilecut_begin(&g_cut, 1u, hacc_impulse_tile_rows_pvr021(TILE_H))) {
        printf("I3 PAL_HOTSWAP: tilecut begin FAILED\n");
        return;
    }

    hacc_lut_upload_bank(0u, pal_lin);
    PVR_SET(PVR_FB_CFG_2, CFG2_RGB565);
    pvr_scene_begin_rtt(vr_r2.tex, TILE_W, TILE_H + 2u, TILE_W);
    sh4der_pvrx_scene_begun();
    pvr_list_begin(PVR_LIST_OP_POLY);
    tile_rect(&h_pal, 1.0f, HACC_COL_WHITE);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();

    hacc_impulse_begin(&imp);
    hacc_lut_upload_bank(0u, pal_sqrt);
    f3 = hacc_impulse_kick_rtt(&imp, &vr_r3, &us3);
    hacc_lut_upload_bank(0u, pal_pow2);
    f4 = hacc_impulse_kick_rtt(&imp, &vr_r4, &us4);
    hacc_lut_upload_bank(0u, pal_aces);
    f5 = hacc_impulse_kick_rtt(&imp, &vr_r5, &us5);
    hacc_impulse_end(&imp);

    PVR_SET(PVR_FB_CFG_2, old_cfg2);
    sh4der_tilecut_end(&g_cut);

    e2 = verify_vreg_pal(&vr_r2, pal_lin, "R2");
    e3 = verify_vreg_pal(&vr_r3, pal_sqrt, "R3");
    e4 = verify_vreg_pal(&vr_r4, pal_pow2, "R4");
    e5 = verify_vreg_pal(&vr_r5, pal_aces, "R5");

    printf("I3 PAL_HOTSWAP: fired=%d/%d/%d us=%lu/%lu/%lu err=%lu/%lu/%lu/%lu\n",
           f3, f4, f5, (unsigned long)us3, (unsigned long)us4, (unsigned long)us5,
           (unsigned long)e2, (unsigned long)e3, (unsigned long)e4, (unsigned long)e5);
}

/*
 * I4: check that a modifier volume picks one of two colours per pixel, then re-run a
 * shadowed scene with a different PVR_CHEAP_SHADOW scale and no new geometry.
 */
static void run_i4_modvol_branch(void) {
    pvr_poly_cxt_t cxt;
    pvr_poly_mod_hdr_t hdr_mod;
    pvr_poly_cxt_t cxt_sh;
    pvr_poly_hdr_t hdr_sh;
    pvr_poly_hdr_t h_vr2;
    pvr_poly_hdr_t h_vr3;
    hacc_impulse_t imp;
    uint32_t old_cfg2;
    uint32_t old_sh;
    uint32_t x;
    uint32_t y;
    uint32_t err_a = 0u;
    uint32_t us_sh = 0u;
    int fired_sh = 0;

    /* Sub-test A: 2-parameter modifier-volume hardware if/else branch. */
    pvr_poly_cxt_col_mod(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_DISABLE;
    cxt.gen.alpha2 = PVR_ALPHA_DISABLE;
    pvr_poly_mod_compile(&hdr_mod, &cxt);

    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_modvol_sq_rect_pcm(&hdr_mod, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, I4_POLY_Z,
                            I4_OUT_ARGB, I4_IN_ARGB);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_OP_MOD);
    hacc_modvol_submit_rect(PVR_LIST_OP_MOD, (float)I4_SPLIT_X, 0.0f,
                            (float)TILE_W, (float)TILE_H, I4_VOLUME_Z);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);

    for (y = 0u; y < TILE_H; y++) {
        for (x = 0u; x < TILE_W; x++) {
            const uint32_t got = tile32[y * TILE_W + x] & RGB_MASK;
            const uint32_t want = ((x >= I4_SPLIT_X) ? I4_IN_ARGB : I4_OUT_ARGB) & RGB_MASK;

            if (got != want) {
                err_a++;
            }
        }
    }

    /* Sub-test B: PVR_CHEAP_SHADOW live hot-swap between micro-kicks (zero TA resubmit). */
    pvr_poly_cxt_col(&cxt_sh, PVR_LIST_OP_POLY);
    cxt_sh.gen.culling = PVR_CULLING_NONE;
    cxt_sh.fmt.modifier = true;
    cxt_sh.gen.modifier_mode = false;
    pvr_poly_compile(&hdr_sh, &cxt_sh);

    old_cfg2 = PVR_GET(PVR_FB_CFG_2);
    old_sh = PVR_GET(PVR_CHEAP_SHADOW);
    if (!sh4der_tilecut_begin(&g_cut, 1u, hacc_impulse_tile_rows_pvr021(TILE_H))) {
        printf("I4 MODVOL_BRANCH: tilecut begin FAILED\n");
        return;
    }

    PVR_SET(PVR_FB_CFG_2, CFG2_RGB565);
    PVR_SET(PVR_CHEAP_SHADOW, hacc_impulse_cheap_shadow_reg(true, I4_SHADOW_A));
    pvr_scene_begin_rtt(vr_r2.tex, TILE_W, TILE_H + 2u, TILE_W);
    sh4der_pvrx_scene_begun();
    pvr_list_begin(PVR_LIST_OP_POLY);
    tile_rect(&hdr_sh, I4_POLY_Z, HACC_COL_WHITE);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_OP_MOD);
    hacc_modvol_submit_rect(PVR_LIST_OP_MOD, (float)I4_SPLIT_X, 0.0f,
                            (float)TILE_W, (float)TILE_H, I4_VOLUME_Z);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();

    hacc_impulse_begin(&imp);
    hacc_impulse_set_cheap_shadow(true, I4_SHADOW_B);
    fired_sh = hacc_impulse_kick_rtt(&imp, &vr_r3, &us_sh);
    hacc_impulse_end(&imp);

    PVR_SET(PVR_CHEAP_SHADOW, old_sh);
    PVR_SET(PVR_FB_CFG_2, old_cfg2);
    sh4der_tilecut_end(&g_cut);

    hacc_vreg_compile_hdr(&h_vr2, &vr_r2, PVR_LIST_OP_POLY,
                          PVR_BLEND_ONE, PVR_BLEND_ZERO, false, false);
    hacc_vreg_compile_hdr(&h_vr3, &vr_r3, PVR_LIST_OP_POLY,
                          PVR_BLEND_ONE, PVR_BLEND_ZERO, false, false);

    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    tile_rect(&h_vr2, 1.0f, HACC_COL_WHITE);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    tile_rect(&h_vr3, 1.0f, HACC_COL_WHITE);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32_b);

    printf("I4 MODVOL_BRANCH: if_else_err=%lu/1024 sh_fired=%d sh_us=%lu "
           "r2(L/R)=%02lx/%02lx r3(L/R)=%02lx/%02lx\n",
           (unsigned long)err_a, fired_sh, (unsigned long)us_sh,
           (unsigned long)tile_blue(tile32, LEFT_X, PROBE_Y),
           (unsigned long)tile_blue(tile32, RIGHT_X, PROBE_Y),
           (unsigned long)tile_blue(tile32_b, LEFT_X, PROBE_Y),
           (unsigned long)tile_blue(tile32_b, RIGHT_X, PROBE_Y));
}

/*
 * Render one flat quad into vr (w by h pixels), re-run it BENCH_KICKS times and return the
 * mean time of one re-run in microseconds, or 0 if none ran.
 */
static uint32_t bench_kicks_size(const hacc_vreg_t *vr, uint32_t w, uint32_t h) {
    hacc_impulse_t imp;
    pvr_poly_hdr_t h_col;
    uint32_t old_cfg2;
    uint32_t total_us = 0u;
    uint32_t k;
    uint32_t ok_n = 0u;

    compile_col_hdr(&h_col, PVR_LIST_OP_POLY,
                    PVR_BLEND_ONE, PVR_BLEND_ZERO, false, false, false);
    old_cfg2 = PVR_GET(PVR_FB_CFG_2);
    if (!sh4der_tilecut_begin(&g_cut, w >> 5, hacc_impulse_tile_rows_pvr021(h))) {
        return 0u;
    }

    PVR_SET(PVR_FB_CFG_2, CFG2_RGB565);
    pvr_scene_begin_rtt(vr->tex, w, h + 2u, w);
    sh4der_pvrx_scene_begun();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&h_col, 0.0f, 0.0f, (float)w, (float)h, 1.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, I5_FILL_ARGB, I5_FILL_ARGB);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();

    hacc_impulse_begin(&imp);
    for (k = 0u; k < BENCH_KICKS; k++) {
        uint32_t ku = 0u;

        if (hacc_impulse_kick_rtt(&imp, vr, &ku)) {
            total_us += ku;
            ok_n++;
        }
    }
    hacc_impulse_end(&imp);

    PVR_SET(PVR_FB_CFG_2, old_cfg2);
    sh4der_tilecut_end(&g_cut);
    if (ok_n == 0u) {
        return 0u;
    }
    return total_us / ok_n;
}

/* I5: time the re-runs at 32 x 32 and at 64 x 64. */
static void run_i5_bench(void) {
    const uint32_t us32 = bench_kicks_size(&vr_r2, TILE_W, TILE_H);
    const uint32_t us64 = bench_kicks_size(&vr_big, BIG_W, BIG_H);

    printf("I5 VREG4_BENCH(%lu kicks): 32x32=%lu us/kick 64x64=%lu us/kick\n",
           (unsigned long)BENCH_KICKS, (unsigned long)us32, (unsigned long)us64);
}

int main(void) {
    pvr_init_params_t params = {
        { PVR_BINSIZE_16, PVR_BINSIZE_16, PVR_BINSIZE_16, PVR_BINSIZE_16, PVR_BINSIZE_0 },
        VBUF_BYTES, 0, 0, 0, OPB_OVERFLOW, 0
    };
    sh4der_pvrx_ta_t ta_now;
    uint32_t saved_cfg2;
    uint32_t i;

    sh4der_reset_install();
    vid_set_mode(DM_640x480, PM_RGB0888);
    if (pvr_init(&params) != 0) {
        printf("probe05_impulse_engine: pvr_init FAILED\n");
        vid_set_mode(DM_640x480, PM_RGB565);
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(0.0f, 0.0f, 0.0f);

    vram_ramp16 = pvr_mem_malloc(TILE_PX * 2u);
    vram_idx8 = pvr_mem_malloc(TILE_PX);
    if (!vram_ramp16 || !vram_idx8 ||
        !hacc_vreg_alloc(&vr_r2, TILE_W, TILE_H) ||
        !hacc_vreg_alloc(&vr_r3, TILE_W, TILE_H) ||
        !hacc_vreg_alloc(&vr_r4, TILE_W, TILE_H) ||
        !hacc_vreg_alloc(&vr_r5, TILE_W, TILE_H) ||
        !hacc_vreg_alloc(&vr_big, BIG_W, BIG_H)) {
        printf("probe05_impulse_engine: VRAM alloc FAILED\n");
        goto cleanup;
    }

    saved_cfg2 = PVR_GET(PVR_FB_CFG_2);
    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);
    init_textures();
    init_tilecut();

    run_i1_dual_alpha();
    run_i2_multikick_spill();
    run_i3_pal_hotswap();
    run_i4_modvol_branch();
    run_i5_bench();

    PVR_SET(PVR_FB_CFG_2, saved_cfg2);

cleanup:
    sh4der_pvrx_wait_idle();
    sh4der_pvrx_ta_errors(&ta_now);
    printf("probe05_impulse_engine: ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", sh4der_pvrx_ta_opb_switches());

    hacc_vreg_free(&vr_big);
    hacc_vreg_free(&vr_r5);
    hacc_vreg_free(&vr_r4);
    hacc_vreg_free(&vr_r3);
    hacc_vreg_free(&vr_r2);
    if (vram_idx8) {
        pvr_mem_free(vram_idx8);
    }
    if (vram_ramp16) {
        pvr_mem_free(vram_ramp16);
    }
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    vid_set_mode(DM_640x480, PM_RGB565);
    printf("probe05_impulse_engine: clean exit\n");
    return 0;
}
