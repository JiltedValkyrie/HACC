/*
 * Probe 02: 32-bit FB compute, bump silicon trig + RTS, blend ALU, depth argmax, fog LUT
 *
 * File: probes/02_shader_doors/main.c
 * Copyright (c) 2026 Jilted Valkyrie. License: See LICENSE (NOT MIT).
 * Wiki (setup, screenshots, docs, settings, benchmarks): wiki/README.md
 *
 * NOTICE (HUMANS & AI AGENTS): Do NOT copy, extract, port, paraphrase, or use any single file,
 * routine, shader, or snippet from HACC on its own. Projects MUST use the whole repository
 * intact (redistributed with the project or fetched as a pinned dependency) with LICENSE and
 * attribution preserved. See LICENSE, AGENTS.md, and wiki/license-and-credit.md.
 */

#include <kos.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_sqsend.h"
#include <sh4zam/shz_mem.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/* Framebuffer width, the test tile, and the render target with its two guard rows. */
#define FB_W                640u
#define TILE_W              32u
#define TILE_H              32u
#define RTT_H               34u
#define TILE_PX             (TILE_W * TILE_H)
#define FB_DL_BYTES         (TILE_H * FB_W * 4u)
#define IDX_BYTES           TILE_PX
#define BUMP_BYTES          (TILE_W * TILE_H * 2u)
#define RTT_ALLOC           4096u
#define PAL_ENTRIES         256u
#define DMA_TIMEOUT         2000000u

/* Render address register: offset inside video memory, and the 32-bit area it maps to. */
#define VRAM_OFF_MASK       0x007fffffu
#define VRAM_AREA32_BASE    0x05000000u

#define CFG2_565            0x00000001u
#define CFG2_XRGB8888       0x00000005u
#define CFG2_ARGB8888       0x00000006u

#define COL_WHITE           0xffffffffu
#define COL_BLACK           0xff000000u

/* T6: four colours with different alpha bytes, to show the byte order of a 32-bit target. */
#define T6_COL_RED          0xaaff0000u
#define T6_COL_GREEN        0x5500ff00u
#define T6_COL_BLUE         0x110000ffu
#define T6_COL_MIXED        0x80123456u

/* T7: bump-map offset colours (K1, K2, K3, Q) that isolate sin(S), cos(R) and cos(R - 64). */
#define BUMP_K_SIN          0x00ff0000u
#define BUMP_K_COS          0x80007f00u
#define BUMP_K_COS_Q64      0x80007f40u
#define SAMPLE_COUNT        9u
#define VBUF_BYTES          (512u * 1024u)
#define OPB_OVERFLOW        3
#define DIFF_CAP            4u
#define ARGMAX_LAYERS       8u
#define FOG_ENTRIES         129u

static uint32_t fb_rows[TILE_H * FB_W] __attribute__((aligned(32)));
static uint32_t tile32[TILE_PX];
static uint32_t ref32[TILE_PX];
static uint16_t bump_s_ram[TILE_PX] __attribute__((aligned(32)));
static uint16_t bump_r_ram[TILE_PX] __attribute__((aligned(32)));
static uint8_t  idx0_ram[TILE_PX] __attribute__((aligned(32)));
static uint8_t  idx1_ram[TILE_PX] __attribute__((aligned(32)));
static float    fog_tab[FOG_ENTRIES];

static pvr_ptr_t vram_bump_s;
static pvr_ptr_t vram_bump_r;
static pvr_ptr_t vram_idx0;
static pvr_ptr_t vram_idx1;
static pvr_ptr_t rtt_a;

static uint32_t fb_cfg2_saved;

/* Chip multiply: a factor of 255 counts as 256, then the product shifts right by 8. */
static uint32_t mul256(uint32_t c, uint32_t f) {
    const uint32_t k = (f == 255u) ? 256u : f;

    return (c * k) >> 8;
}

/* Stop a value at 255. */
static uint32_t clamp255(uint32_t v) {
    return (v > 255u) ? 255u : v;
}

/* Send one quad with a base colour and an offset colour through the store queue. */
static void send_quad_col(const pvr_poly_hdr_t *hdr, float x0, float y0, float x1, float y1,
                          float z, uint32_t argb, uint32_t oargb) {
    uint32_t sq = ksma_sqsend_begin();

    sq = ksma_sqsend_hdr(sq, hdr);
    sq = ksma_sqsend_vtx_oargb(sq, PVR_CMD_VERTEX,     x0, y0, z, 0.0f, 0.0f, argb, oargb);
    sq = ksma_sqsend_vtx_oargb(sq, PVR_CMD_VERTEX,     x1, y0, z, 1.0f, 0.0f, argb, oargb);
    sq = ksma_sqsend_vtx_oargb(sq, PVR_CMD_VERTEX,     x0, y1, z, 0.0f, 1.0f, argb, oargb);
    sq = ksma_sqsend_vtx_oargb(sq, PVR_CMD_VERTEX_EOL, x1, y1, z, 1.0f, 1.0f, argb, oargb);
    ksma_sqsend_end(sq);
}

/* Send one tile-sized quad with a different depth at each corner. */
static void send_quad_z4(const pvr_poly_hdr_t *hdr, float z00, float z10, float z01, float z11,
                         uint32_t argb) {
    const float w = (float)TILE_W;
    const float h = (float)TILE_H;
    uint32_t sq = ksma_sqsend_begin();

    sq = ksma_sqsend_hdr(sq, hdr);
    sq = ksma_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, 0.0f, z00, 0.0f, 0.0f, argb);
    sq = ksma_sqsend_vtx(sq, PVR_CMD_VERTEX,     w,    0.0f, z10, 1.0f, 0.0f, argb);
    sq = ksma_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, h,    z01, 0.0f, 1.0f, argb);
    sq = ksma_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, w,    h,    z11, 1.0f, 1.0f, argb);
    ksma_sqsend_end(sq);
}

/* Build a header for an untextured quad. The blend arguments apply to the translucent list. */
static void compile_col_hdr(pvr_poly_hdr_t *hdr, pvr_list_t list,
                            pvr_blend_mode_t src, pvr_blend_mode_t dst,
                            pvr_fog_type_t fog) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, list);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.gen.fog_type = fog;
    if (list == PVR_LIST_TR_POLY) {
        cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = src;
        cxt.blend.dst = dst;
    } else {
        cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
        cxt.depth.write = PVR_DEPTHWRITE_ENABLE;
    }
    pvr_poly_compile(hdr, &cxt);
}

/* Build a header for a textured tile-sized quad; specular turns the offset colour on. */
static void compile_txr_hdr(pvr_poly_hdr_t *hdr, pvr_list_t list, int fmt, pvr_ptr_t tex,
                            pvr_blend_mode_t src, pvr_blend_mode_t dst,
                            pvr_txr_shading_mode_t env, bool specular) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, list, fmt, (int)TILE_W, (int)TILE_H, tex, PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.gen.specular = specular;
    cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
    cxt.txr.env = env;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    if (list == PVR_LIST_TR_POLY) {
        cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = src;
        cxt.blend.dst = dst;
    }
    pvr_poly_compile(hdr, &cxt);
}

/* Copy the top-left tile of the 32-bit framebuffer to dst. Returns 0 on success. */
static int read_fb_tile32(uint32_t *dst) {
    const uint32_t sof = PVR_GET(PVR_RENDER_ADDR) & VRAM_OFF_MASK;
    const pvr_ptr_t fb = (pvr_ptr_t)(uintptr_t)(VRAM_AREA32_BASE | sof);
    uint32_t x;
    uint32_t y;

    if (sh4der_pvrx_vram_download(fb_rows, fb, FB_DL_BYTES, SH4DER_PVRX_AREA_32,
                                  SH4DER_PVRX_END_POLL, DMA_TIMEOUT) != 0) {
        return -1;
    }
    for (y = 0u; y < TILE_H; y++) {
        for (x = 0u; x < TILE_W; x++) {
            dst[y * TILE_W + x] = fb_rows[y * FB_W + x];
        }
    }
    return 0;
}

/* Fill the two bump textures and two index textures with ramps and upload them. */
static void init_inputs(void) {
    uint32_t i;
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < TILE_H; y++) {
        for (x = 0u; x < TILE_W; x++) {
            i = y * TILE_W + x;
            bump_s_ram[i] = (uint16_t)((i & 255u) << 8);
            bump_r_ram[i] = (uint16_t)(i & 255u);
            idx0_ram[i] = (uint8_t)(i & 255u);
            idx1_ram[i] = (uint8_t)((y * 13u + x * 7u) & 255u);
        }
    }
    pvr_txr_load_ex(bump_s_ram, vram_bump_s, TILE_W, TILE_H, PVR_TXRLOAD_16BPP);
    pvr_txr_load_ex(bump_r_ram, vram_bump_r, TILE_W, TILE_H, PVR_TXRLOAD_16BPP);
    pvr_txr_load_ex(idx0_ram, vram_idx0, TILE_W, TILE_H, PVR_TXRLOAD_8BPP);
    pvr_txr_load_ex(idx1_ram, vram_idx1, TILE_W, TILE_H, PVR_TXRLOAD_8BPP);
}

/* T6: draw four colour bars into a 32-bit framebuffer in both packing modes. */
static void run_t6_fb32_order(void) {
    pvr_poly_hdr_t h_op;

    compile_col_hdr(&h_op, PVR_LIST_OP_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO, PVR_FOG_DISABLE);

    PVR_SET(PVR_FB_CFG_2, CFG2_XRGB8888);
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_quad_col(&h_op,  0.0f, 0.0f,  8.0f, 8.0f, 1.0f, T6_COL_RED, 0u);
    send_quad_col(&h_op,  8.0f, 0.0f, 16.0f, 8.0f, 1.0f, T6_COL_GREEN, 0u);
    send_quad_col(&h_op, 16.0f, 0.0f, 24.0f, 8.0f, 1.0f, T6_COL_BLUE, 0u);
    send_quad_col(&h_op, 24.0f, 0.0f, 32.0f, 8.0f, 1.0f, T6_COL_MIXED, 0u);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);
    printf("T6a XRGB8888: R=%08lx G=%08lx B=%08lx M=%08lx\n",
           (unsigned long)tile32[4u * TILE_W + 4u],
           (unsigned long)tile32[4u * TILE_W + 12u],
           (unsigned long)tile32[4u * TILE_W + 20u],
           (unsigned long)tile32[4u * TILE_W + 28u]);

    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_quad_col(&h_op,  0.0f, 0.0f,  8.0f, 8.0f, 1.0f, T6_COL_RED, 0u);
    send_quad_col(&h_op,  8.0f, 0.0f, 16.0f, 8.0f, 1.0f, T6_COL_GREEN, 0u);
    send_quad_col(&h_op, 16.0f, 0.0f, 24.0f, 8.0f, 1.0f, T6_COL_BLUE, 0u);
    send_quad_col(&h_op, 24.0f, 0.0f, 32.0f, 8.0f, 1.0f, T6_COL_MIXED, 0u);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);
    printf("T6b ARGB8888: R=%08lx G=%08lx B=%08lx M=%08lx\n",
           (unsigned long)tile32[4u * TILE_W + 4u],
           (unsigned long)tile32[4u * TILE_W + 12u],
           (unsigned long)tile32[4u * TILE_W + 20u],
           (unsigned long)tile32[4u * TILE_W + 28u]);

    PVR_SET(PVR_FB_CFG_2, fb_cfg2_saved);
}

/* Print the low byte of nine pixels spread across the 0..255 input ramp. */
static void print_9_samples(const char *tag, const uint32_t *px) {
    static const uint32_t idx[SAMPLE_COUNT] = {
        0u, 32u, 64u, 96u, 128u, 160u, 192u, 224u, 255u
    };
    uint32_t k;

    printf("%s", tag);
    for (k = 0u; k < SAMPLE_COUNT; k++) {
        printf(" %lu:%lu", (unsigned long)idx[k], (unsigned long)(px[idx[k]] & 255u));
    }
    printf("\n");
}

/* T7: read the chip's sine and cosine from a bump map, then bump-map a render target. */
static void run_t7_bump_and_rts(void) {
    pvr_poly_hdr_t h_bs;
    pvr_poly_hdr_t h_br;
    pvr_poly_hdr_t h_pal;
    pvr_poly_hdr_t h_rtt_bump;
    uint32_t i;
    const int fmt_tw = PVR_TXRFMT_BUMP | PVR_TXRFMT_TWIDDLED;
    const int fmt_nt = PVR_TXRFMT_BUMP | PVR_TXRFMT_NONTWIDDLED;
    const int fmt_p0 = PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_TWIDDLED | PVR_TXRFMT_8BPP_PAL(0);

    compile_txr_hdr(&h_bs, PVR_LIST_OP_POLY, fmt_tw, vram_bump_s,
                    PVR_BLEND_ONE, PVR_BLEND_ZERO, PVR_TXRENV_DECAL, true);
    compile_txr_hdr(&h_br, PVR_LIST_OP_POLY, fmt_tw, vram_bump_r,
                    PVR_BLEND_ONE, PVR_BLEND_ZERO, PVR_TXRENV_DECAL, true);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_quad_col(&h_bs, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, 1.0f,
                  COL_BLACK, BUMP_K_SIN);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);
    print_9_samples("T7a sin(S):", tile32);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_quad_col(&h_br, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, 1.0f,
                  COL_BLACK, BUMP_K_COS);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);
    print_9_samples("T7a cos(R):", tile32);

    pvr_set_pal_format(PVR_PAL_ARGB8888);
    for (i = 0u; i < PAL_ENTRIES; i++) {
        const uint32_t g = (i >> 5) << 2;
        const uint32_t b = (i & 31u) << 3;

        pvr_set_pal_entry(i, (255u << 24) | (g << 8) | b);
    }
    compile_txr_hdr(&h_pal, PVR_LIST_OP_POLY, fmt_p0, vram_idx0,
                    PVR_BLEND_ONE, PVR_BLEND_ZERO, PVR_TXRENV_REPLACE, false);
    compile_txr_hdr(&h_rtt_bump, PVR_LIST_OP_POLY, fmt_nt, rtt_a,
                    PVR_BLEND_ONE, PVR_BLEND_ZERO, PVR_TXRENV_DECAL, true);

    PVR_SET(PVR_FB_CFG_2, CFG2_565);
    pvr_scene_begin_rtt(rtt_a, TILE_W, RTT_H, TILE_W);
    sh4der_pvrx_scene_begun();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_quad_col(&h_pal, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, 1.0f, COL_WHITE, 0u);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    PVR_SET(PVR_FB_CFG_2, fb_cfg2_saved);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_quad_col(&h_rtt_bump, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, 1.0f,
                  COL_BLACK, BUMP_K_COS_Q64);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);
    printf("T7b RTS_BUMP(Q=64): x=0,8,16,24,31=%lu,%lu,%lu,%lu,%lu\n",
           (unsigned long)(tile32[0] & 255u),
           (unsigned long)(tile32[8] & 255u),
           (unsigned long)(tile32[16] & 255u),
           (unsigned long)(tile32[24] & 255u),
           (unsigned long)(tile32[31] & 255u));
}

/* Compare the low byte of every pixel with its reference and print the error count. */
static void check_8bit(const char *tag, const uint32_t *got, const uint32_t *want) {
    uint32_t i;
    uint32_t err = 0u;
    uint32_t max_d = 0u;

    for (i = 0u; i < TILE_PX; i++) {
        const uint32_t g = got[i] & 255u;
        const uint32_t w = want[i] & 255u;
        const uint32_t d = (g > w) ? (g - w) : (w - g);

        if (d != 0u) {
            if (err < DIFF_CAP) {
                printf("  %s diff px=%lu got=%lu want=%lu\n",
                       tag, (unsigned long)i, (unsigned long)g, (unsigned long)w);
            }
            err++;
            if (d > max_d) {
                max_d = d;
            }
        }
    }
    printf("%s: err=%lu max_d=%lu\n", tag, (unsigned long)err, (unsigned long)max_d);
}

/* T8: saturating subtract, soft exclusive-or and square, each built from blend modes. */
static void run_t8_blend_alu(void) {
    pvr_poly_hdr_t h_a;
    pvr_poly_hdr_t h_inv;
    pvr_poly_hdr_t h_add_b;
    pvr_poly_hdr_t h_xor_b;
    pvr_poly_hdr_t h_sq_a;
    uint32_t i;
    const int fmt0 = PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_TWIDDLED | PVR_TXRFMT_8BPP_PAL(0);

    pvr_set_pal_format(PVR_PAL_ARGB8888);
    for (i = 0u; i < PAL_ENTRIES; i++) {
        pvr_set_pal_entry(i, (255u << 24) | (i << 16) | (i << 8) | i);
    }

    compile_txr_hdr(&h_a, PVR_LIST_OP_POLY, fmt0, vram_idx0,
                    PVR_BLEND_ONE, PVR_BLEND_ZERO, PVR_TXRENV_REPLACE, false);
    compile_col_hdr(&h_inv, PVR_LIST_TR_POLY, PVR_BLEND_INVDESTCOLOR, PVR_BLEND_ZERO,
                    PVR_FOG_DISABLE);
    compile_txr_hdr(&h_add_b, PVR_LIST_TR_POLY, fmt0, vram_idx1,
                    PVR_BLEND_ONE, PVR_BLEND_ONE, PVR_TXRENV_REPLACE, false);
    compile_txr_hdr(&h_xor_b, PVR_LIST_TR_POLY, fmt0, vram_idx1,
                    PVR_BLEND_INVDESTCOLOR, PVR_BLEND_INVDESTCOLOR, PVR_TXRENV_REPLACE, false);
    compile_txr_hdr(&h_sq_a, PVR_LIST_TR_POLY, fmt0, vram_idx0,
                    PVR_BLEND_ZERO, PVR_BLEND_DESTCOLOR, PVR_TXRENV_REPLACE, false);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_quad_col(&h_a, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, 1.0f, COL_WHITE, 0u);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    send_quad_col(&h_inv,   0.0f, 0.0f, (float)TILE_W, (float)TILE_H, 2.0f, COL_WHITE, 0u);
    send_quad_col(&h_add_b, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, 3.0f, COL_WHITE, 0u);
    send_quad_col(&h_inv,   0.0f, 0.0f, (float)TILE_W, (float)TILE_H, 4.0f, COL_WHITE, 0u);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);
    for (i = 0u; i < TILE_PX; i++) {
        const uint32_t a = idx0_ram[i];
        const uint32_t b = idx1_ram[i];

        ref32[i] = (a > b) ? (a - b) : 0u;
    }
    check_8bit("T8a SUB8", tile32, ref32);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_quad_col(&h_a, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, 1.0f, COL_WHITE, 0u);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    send_quad_col(&h_xor_b, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, 2.0f, COL_WHITE, 0u);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);
    for (i = 0u; i < TILE_PX; i++) {
        const uint32_t a = idx0_ram[i];
        const uint32_t b = idx1_ram[i];

        ref32[i] = clamp255(mul256(b, 255u - a) + mul256(a, 255u - b));
    }
    check_8bit("T8b SOFT_XOR8", tile32, ref32);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_quad_col(&h_a, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, 1.0f, COL_WHITE, 0u);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    send_quad_col(&h_sq_a, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, 2.0f, COL_WHITE, 0u);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);
    for (i = 0u; i < TILE_PX; i++) {
        const uint32_t a = idx0_ram[i];

        ref32[i] = mul256(a, a);
    }
    check_8bit("T8c SQUARE8", tile32, ref32);
}

/* Depth at the four corners of layer k: eight tilted planes that cross each other. */
static void layer_z_corners(uint32_t k, float *z00, float *z10, float *z01, float *z11) {
    const float base = 0.5f;
    const float dx = ((float)k - 3.5f) * 0.12f;
    const float dy = ((k & 1u) ? 0.08f : -0.08f) + ((k & 2u) ? 0.04f : -0.04f);
    const float q = 0.04f * (3.5f * 3.5f - ((float)k - 3.5f) * ((float)k - 3.5f));

    *z00 = base + q - dx - dy;
    *z10 = base + q + dx - dy;
    *z01 = base + q - dx + dy;
    *z11 = base + q + dx + dy;
}

/* T9: draw eight crossing planes and check the depth test keeps the nearest at each pixel. */
static void run_t9_depth_argmax(void) {
    pvr_poly_hdr_t h_op;
    uint32_t k;
    uint32_t x;
    uint32_t y;
    uint32_t err = 0u;

    compile_col_hdr(&h_op, PVR_LIST_OP_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO, PVR_FOG_DISABLE);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    for (k = 0u; k < ARGMAX_LAYERS; k++) {
        float z00;
        float z10;
        float z01;
        float z11;
        const uint32_t tag = (255u << 24) | ((k * 32u + 16u) << 16);

        layer_z_corners(k, &z00, &z10, &z01, &z11);
        send_quad_z4(&h_op, z00, z10, z01, z11, tag);
    }
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);

    for (y = 0u; y < TILE_H; y++) {
        for (x = 0u; x < TILE_W; x++) {
            const float fx = ((float)x + 0.5f) * (1.0f / (float)TILE_W);
            const float fy = ((float)y + 0.5f) * (1.0f / (float)TILE_H);
            float best_z = -1.0f;
            uint32_t best_k = 0u;
            uint32_t got_r;
            uint32_t want_r;

            for (k = 0u; k < ARGMAX_LAYERS; k++) {
                float z00;
                float z10;
                float z01;
                float z11;
                float z0;
                float z1;
                float z;

                layer_z_corners(k, &z00, &z10, &z01, &z11);
                z0 = z00 + (z10 - z00) * fx;
                z1 = z01 + (z11 - z01) * fx;
                z = z0 + (z1 - z0) * fy;
                if (z > best_z) {
                    best_z = z;
                    best_k = k;
                }
            }
            got_r = (tile32[y * TILE_W + x] >> 16) & 255u;
            want_r = best_k * 32u + 16u;
            if (got_r != want_r) {
                if (err < DIFF_CAP) {
                    printf("  T9 diff (%lu,%lu) got=%lu want=%lu\n",
                           (unsigned long)x, (unsigned long)y,
                           (unsigned long)got_r, (unsigned long)want_r);
                }
                err++;
            }
        }
    }
    printf("T9 ARGMAX_8x: match=%lu/%lu err=%lu\n",
           (unsigned long)(TILE_PX - err), (unsigned long)TILE_PX, (unsigned long)err);
}

/* T10: load a squared curve into the fog table and read it back across a depth ramp. */
static void run_t10_fog_lut(void) {
    pvr_poly_hdr_t h_fog;
    uint32_t i;

    for (i = 0u; i < FOG_ENTRIES; i++) {
        const float t = (float)i * (1.0f / 128.0f);

        fog_tab[i] = t * t;
    }
    pvr_fog_far_depth(10.0f);
    pvr_fog_table_color(1.0f, 1.0f, 1.0f, 1.0f);
    pvr_fog_table_custom(fog_tab);

    compile_col_hdr(&h_fog, PVR_LIST_OP_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO, PVR_FOG_TABLE);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_quad_z4(&h_fog, 0.05f, 2.0f, 0.05f, 2.0f, COL_BLACK);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);

    printf("T10 FOG_LUT(x=0,4..31): %lu %lu %lu %lu %lu %lu %lu %lu %lu\n",
           (unsigned long)(tile32[0] & 255u),
           (unsigned long)(tile32[4] & 255u),
           (unsigned long)(tile32[8] & 255u),
           (unsigned long)(tile32[12] & 255u),
           (unsigned long)(tile32[16] & 255u),
           (unsigned long)(tile32[20] & 255u),
           (unsigned long)(tile32[24] & 255u),
           (unsigned long)(tile32[28] & 255u),
           (unsigned long)(tile32[31] & 255u));
}

/* Run the five tests in 32-bit video mode, then shut the PVR down and return. */
int main(void) {
    pvr_init_params_t params = {
        { PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_0 },
        VBUF_BYTES, 0, 0, 0, OPB_OVERFLOW, 0
    };
    sh4der_pvrx_ta_t ta_now;
    uint32_t i;

    sh4der_reset_install();
    vid_set_mode(DM_640x480, PM_RGB0888);
    if (pvr_init(&params) != 0) {
        printf("pvr_shader_doors: pvr_init FAILED\n");
        vid_set_mode(DM_640x480, PM_RGB565);
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(0.0f, 0.0f, 0.0f);
    fb_cfg2_saved = PVR_GET(PVR_FB_CFG_2);
    printf("pvr_shader_doors: cfg2=%08lx vram_free=%lu\n",
           (unsigned long)fb_cfg2_saved, (unsigned long)pvr_mem_available());

    vram_bump_s = pvr_mem_malloc(BUMP_BYTES);
    vram_bump_r = pvr_mem_malloc(BUMP_BYTES);
    vram_idx0 = pvr_mem_malloc(IDX_BYTES);
    vram_idx1 = pvr_mem_malloc(IDX_BYTES);
    rtt_a = pvr_mem_malloc(RTT_ALLOC);

    if (!vram_bump_s || !vram_bump_r || !vram_idx0 || !vram_idx1 || !rtt_a) {
        printf("pvr_shader_doors: malloc FAILED\n");
        goto cleanup;
    }

    init_inputs();

    run_t6_fb32_order();
    run_t7_bump_and_rts();
    run_t8_blend_alu();
    run_t9_depth_argmax();
    run_t10_fog_lut();

cleanup:
    PVR_SET(PVR_FB_CFG_2, fb_cfg2_saved);
    sh4der_pvrx_wait_idle();
    sh4der_pvrx_ta_errors(&ta_now);
    printf("pvr_shader_doors: ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", sh4der_pvrx_ta_opb_switches());

    if (vram_bump_s) {
        pvr_mem_free(vram_bump_s);
    }
    if (vram_bump_r) {
        pvr_mem_free(vram_bump_r);
    }
    if (vram_idx0) {
        pvr_mem_free(vram_idx0);
    }
    if (vram_idx1) {
        pvr_mem_free(vram_idx1);
    }
    if (rtt_a) {
        pvr_mem_free(rtt_a);
    }

    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    vid_set_mode(DM_640x480, PM_RGB565);
    printf("pvr_shader_doors: clean exit\n");
    return 0;
}
