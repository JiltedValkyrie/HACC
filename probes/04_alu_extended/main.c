/*
 * Probe 04 (Extended ALU): Verifies 8 untapped Holly 2.42 HACC primitives on real hardware:
 * E1: PAL8BPP hardware divide (A / B via 255*scale/B LUT)
 * E2: 4 simultaneous PAL8BPP banks (sqrt, pow2, ACES tonemap, cel4)
 * E3: Single-layer oargb FMA: clamp(tex * argb + oargb)
 * E4: Scalar R0.a alpha lane lerp (DESTALPHA + INVDESTALPHA)
 * E5: Signed YUV422 3x3 matrix decode (direct raw vs offset-128 chroma check)
 * E6: Bump specular trig (K1, K2, K3, Q) 1-pass lighting (PVR_FILTER_NONE)
 * E7: 128-entry hardware fog table ramp
 * E8: MIP-map bias (d_adjust) variable blur / mip level selection
 *
 * File: probes/04_alu_extended/main.c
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
#include "hacc/hacc.h"
#include <stdint.h>
#include <stdio.h>

#define FB_W                640u
#define TILE_W              32u
#define TILE_H              32u
#define TILE_PX             (TILE_W * TILE_H)
#define FB_DL_BYTES         (TILE_H * FB_W * 4u)
#define DMA_TIMEOUT         2000000u
#define CFG2_ARGB8888       0x00000006u
#define VBUF_BYTES          (512u * 1024u)
#define OPB_OVERFLOW        3

#define MIP_SIDE            64u
#define MIP_BYTES           16384u
#define MIP_BLUE_MIN_SIDE   32u
#define RGB565_BLUE         0x001fu
#define RGB565_RED          0xf800u

#define LUT_ENTRIES         256u
#define FOG_ENTRIES         128u
#define PAL_BANKS           4u

/* Framebuffer address: the offset held in PVR_RENDER_ADDR, seen through the 32-bit area. */
#define FB_OFFSET_MASK      0x007fffffu
#define FB_AREA_32_BASE     0x05000000u

/* Half a tile: each 32 x 32 test is split into four 16 x 16 quadrants. */
#define HALF_TILE           16u
/* A texel well inside the first and the second half of a tile. */
#define SAMPLE_LO           4u
#define SAMPLE_HI           20u
/* Largest difference accepted between the chip and the CPU reference, in 8-bit steps. */
#define REF_TOLERANCE       2

static uint32_t fb_rows[TILE_H * FB_W] __attribute__((aligned(32)));
static uint32_t tile32[TILE_PX];
static uint32_t tile32_b[TILE_PX];

static uint8_t  ram_a8[TILE_PX] __attribute__((aligned(32)));
static uint8_t  ram_b8[TILE_PX] __attribute__((aligned(32)));
static uint16_t ram_fma16[TILE_PX] __attribute__((aligned(32)));
static uint16_t ram_a4444[TILE_PX] __attribute__((aligned(32)));
static uint32_t ram_yuv[(TILE_PX / 2u)] __attribute__((aligned(32)));
static uint16_t ram_bump[TILE_PX] __attribute__((aligned(32)));
static uint16_t ram_mip[MIP_BYTES / 2u] __attribute__((aligned(32)));
static uint16_t mip_lvl[MIP_SIDE * MIP_SIDE];

static uint32_t pal_div[LUT_ENTRIES];
static uint32_t pal_sqrt[LUT_ENTRIES];
static uint32_t pal_pow2[LUT_ENTRIES];
static uint32_t pal_aces[LUT_ENTRIES];
static uint32_t pal_cel[LUT_ENTRIES];
static float    fog_tbl[FOG_ENTRIES];

static pvr_ptr_t vram_a8;
static pvr_ptr_t vram_b8;
static pvr_ptr_t vram_fma16;
static pvr_ptr_t vram_a4444;
static pvr_ptr_t vram_yuv;
static pvr_ptr_t vram_bump;
static pvr_ptr_t vram_mip;

/*
 * Copy the top-left 32 x 32 pixels of the framebuffer just rendered into dst, as 32-bit
 * pixels. Returns 0, or -1 when the download from video memory fails.
 */
static int read_fb_tile32(uint32_t *dst) {
    const uint32_t sof = PVR_GET(PVR_RENDER_ADDR) & FB_OFFSET_MASK;
    const pvr_ptr_t fb = (pvr_ptr_t)(uintptr_t)(FB_AREA_32_BASE | sof);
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

/* Fill every test texture in RAM and load it into video memory. */
static void init_textures(void) {
    uint32_t x;
    uint32_t y;
    uint32_t s;

    for (y = 0u; y < TILE_H; y++) {
        for (x = 0u; x < TILE_W; x++) {
            const uint32_t i = y * TILE_W + x;
            const uint32_t r5 = (x * 31u) / 31u;
            const uint32_t g6 = (y * 63u) / 31u;
            const uint32_t al4 = x >> 1;

            ram_a8[i] = (uint8_t)(i & 255u);
            ram_b8[i] = (uint8_t)(64u + ((x * 5u + y * 3u) & 127u));
            ram_fma16[i] = (uint16_t)((r5 << 11) | (g6 << 5) | r5);
            ram_a4444[i] = (uint16_t)((al4 << 12) | (8u << 8) | (8u << 4) | 8u);
            ram_bump[i] = hacc_bump_pack_texel(64u, (uint8_t)((x * 8u) & 255u));
        }
    }
    pvr_txr_load_ex(ram_a8, vram_a8, TILE_W, TILE_H, PVR_TXRLOAD_8BPP);
    pvr_txr_load_ex(ram_b8, vram_b8, TILE_W, TILE_H, PVR_TXRLOAD_8BPP);
    pvr_txr_load(ram_fma16, vram_fma16, TILE_PX * 2u);
    pvr_txr_load(ram_a4444, vram_a4444, TILE_PX * 2u);
    pvr_txr_load(ram_bump, vram_bump, TILE_PX * 2u);

    /* E5 YUV422: quad split: top-L (raw s8=0), top-R (offset 128), bot-L (u=-88), bot-R (+v). */
    for (y = 0u; y < TILE_H; y++) {
        for (x = 0u; x < TILE_W; x += 2u) {
            const uint32_t wi = (y * TILE_W + x) >> 1;

            if (y < HALF_TILE && x < HALF_TILE) {
                ram_yuv[wi] = hacc_yuv_pack_pair_raw(128u, 128u, 0, 0);
            } else if (y < HALF_TILE && x >= HALF_TILE) {
                ram_yuv[wi] = hacc_yuv_pack_pair_s8(128u, 128u, 0, 0);
            } else if (y >= HALF_TILE && x < HALF_TILE) {
                ram_yuv[wi] = hacc_yuv_pack_pair_s8(128u, 128u, -88, -88);
            } else {
                ram_yuv[wi] = hacc_yuv_pack_pair_raw(128u, 128u, -88, -88);
            }
        }
    }
    pvr_txr_load(ram_yuv, vram_yuv, TILE_PX * 2u);

    /* E8 Mipmap: levels 64, 32 = pure BLUE (0x001f); levels 16..1 = pure RED (0xf800). */
    for (s = MIP_SIDE; s >= 1u; s >>= 1) {
        const uint32_t off = hacc_mip_level_offset_texels(s);
        const uint16_t fill = (s >= MIP_BLUE_MIN_SIDE) ? RGB565_BLUE : RGB565_RED;
        uint32_t n;

        for (n = 0u; n < s * s; n++) {
            mip_lvl[n] = fill;
        }
        hacc_mip_store_twiddled_565(mip_lvl, ram_mip + off, s);
    }
    pvr_txr_load(ram_mip, vram_mip, MIP_BYTES);
}

/* E1: divide one 8-bit texture by another with a reciprocal palette, 1024 pixels checked. */
static void run_e1_pal_divide(void) {
    pvr_poly_hdr_t h_num;
    pvr_poly_hdr_t h_div;
    uint32_t i;
    uint32_t err = 0u;

    for (i = 0u; i < LUT_ENTRIES; i++) {
        pal_cel[i] = 0xff000000u | (i << 16) | (i << 8) | i;
    }
    hacc_lut_fill_recip(pal_div, 255u * 64u);
    hacc_lut_upload_bank(0u, pal_cel);
    hacc_lut_upload_bank(1u, pal_div);

    hacc_lut_compile_hdr(&h_num, PVR_LIST_OP_POLY, 0u, (int)TILE_W, (int)TILE_H,
                         vram_a8, PVR_BLEND_ONE, PVR_BLEND_ZERO);
    hacc_lut_compile_hdr(&h_div, PVR_LIST_TR_POLY, 1u, (int)TILE_W, (int)TILE_H,
                         vram_b8, PVR_BLEND_ZERO, PVR_BLEND_DESTCOLOR);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&h_num, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, 1.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    hacc_sq_rect(&h_div, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, 2.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);

    for (i = 0u; i < TILE_PX; i++) {
        const uint32_t got = tile32[i] & 255u;
        const uint32_t rec = pal_div[ram_b8[i]] & 255u;
        const uint32_t want = (ram_a8[i] * hacc_kbyte(rec)) >> 8;

        if (got != want) {
            err++;
        }
    }
    printf("E1 PAL_DIV(1024): err=%lu px0(a=%u,b=%u,got=%lu)\n",
           (unsigned long)err, ram_a8[100], ram_b8[100],
           (unsigned long)(tile32[100] & 255u));
}

/* E2: draw four quadrants, each through a different palette bank, and check one texel of each. */
static void run_e2_pal_4bank(void) {
    const uint32_t i_sqrt = SAMPLE_LO * TILE_W + SAMPLE_LO;
    const uint32_t i_pow2 = SAMPLE_LO * TILE_W + SAMPLE_HI;
    const uint32_t i_aces = SAMPLE_HI * TILE_W + SAMPLE_LO;
    const uint32_t i_cel = SAMPLE_HI * TILE_W + SAMPLE_HI;
    pvr_poly_hdr_t h_b[PAL_BANKS];
    uint32_t err = 0u;
    uint32_t i;

    hacc_lut_fill_sqrt(pal_sqrt);
    hacc_lut_fill_pow2(pal_pow2);
    hacc_lut_fill_aces(pal_aces);
    hacc_lut_fill_cel(pal_cel, 4u);

    hacc_lut_upload_bank(0u, pal_sqrt);
    hacc_lut_upload_bank(1u, pal_pow2);
    hacc_lut_upload_bank(2u, pal_aces);
    hacc_lut_upload_bank(3u, pal_cel);

    for (i = 0u; i < PAL_BANKS; i++) {
        hacc_lut_compile_hdr(&h_b[i], PVR_LIST_OP_POLY, i, (int)TILE_W, (int)TILE_H,
                             vram_a8, PVR_BLEND_ONE, PVR_BLEND_ZERO);
    }

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&h_b[0],  0.0f,  0.0f, 16.0f, 16.0f, 1.0f,
                 0.0f, 0.0f, 0.5f, 0.5f, HACC_COL_WHITE, HACC_COL_WHITE);
    hacc_sq_rect(&h_b[1], 16.0f,  0.0f, 32.0f, 16.0f, 1.0f,
                 0.5f, 0.0f, 1.0f, 0.5f, HACC_COL_WHITE, HACC_COL_WHITE);
    hacc_sq_rect(&h_b[2],  0.0f, 16.0f, 16.0f, 32.0f, 1.0f,
                 0.0f, 0.5f, 0.5f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
    hacc_sq_rect(&h_b[3], 16.0f, 16.0f, 32.0f, 32.0f, 1.0f,
                 0.5f, 0.5f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);

    if ((tile32[i_sqrt] & 255u) != (pal_sqrt[ram_a8[i_sqrt]] & 255u)) {
        err++;
    }
    if ((tile32[i_pow2] & 255u) != (pal_pow2[ram_a8[i_pow2]] & 255u)) {
        err++;
    }
    if ((tile32[i_aces] & 255u) != (pal_aces[ram_a8[i_aces]] & 255u)) {
        err++;
    }
    if ((tile32[i_cel] & 255u) != (pal_cel[ram_a8[i_cel]] & 255u)) {
        err++;
    }
    printf("E2 PAL_4BANK(sqrt,pow2,aces,cel): err=%lu samples=%lu,%lu,%lu,%lu\n",
           (unsigned long)err,
           (unsigned long)(tile32[i_sqrt] & 255u),
           (unsigned long)(tile32[i_pow2] & 255u),
           (unsigned long)(tile32[i_aces] & 255u),
           (unsigned long)(tile32[i_cel] & 255u));
}

/* E3: one layer computes clamp(texture * gain + bias); the red channel is checked. */
static void run_e3_oargb_fma(void) {
    pvr_poly_hdr_t hdr;
    const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;
    uint32_t i;
    uint32_t err = 0u;
    const uint32_t gain = 0xff808080u;
    const uint32_t bias = 0x00402010u;

    hacc_fma_compile_hdr(&hdr, PVR_LIST_OP_POLY, fmt, (int)TILE_W, (int)TILE_H,
                         vram_fma16, PVR_FILTER_NONE);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect_oargb(&hdr, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, 1.0f,
                       0.0f, 0.0f, 1.0f, 1.0f, gain, bias);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);

    for (i = 0u; i < TILE_PX; i++) {
        const uint32_t r5 = (ram_fma16[i] >> 11) & 31u;
        const uint32_t r8_tex = (r5 << 3) | (r5 >> 2);
        const uint32_t got_r = (tile32[i] >> 16) & 255u;
        const uint32_t want_r = hacc_fma_ref_u8((uint8_t)r8_tex, 0x80u, 0x40u);
        const int32_t d = (int32_t)got_r - (int32_t)want_r;

        if (d > REF_TOLERANCE || d < -REF_TOLERANCE) {
            err++;
        }
    }
    printf("E3 OARGB_FMA(1024): err=%lu px0_r=%lu px31_r=%lu\n",
           (unsigned long)err,
           (unsigned long)((tile32[0] >> 16) & 255u),
           (unsigned long)((tile32[31] >> 16) & 255u));
}

/* E4: blend red over grey, weighted by the alpha a first quad left in the framebuffer. */
static void run_e4_alpha_lane(void) {
    hacc_alu_t alu;
    pvr_poly_hdr_t h_a4;
    pvr_poly_cxt_t cxt;
    const int fmt = PVR_TXRFMT_ARGB4444 | PVR_TXRFMT_NONTWIDDLED;
    uint32_t x;
    uint32_t err = 0u;

    hacc_alu_init(&alu);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, fmt, (int)TILE_W, (int)TILE_H,
                     vram_a4444, PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    pvr_poly_compile(&h_a4, &cxt);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&h_a4, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, 1.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    /* Blend pure RED using R0.a loaded by ARGB4444 OP quad. */
    hacc_math_alpha_lerp_col_r0(&alu, (float)TILE_W, (float)TILE_H, 2.0f, 0xffff0000u);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);

    for (x = 0u; x < TILE_W; x++) {
        const uint32_t r = (tile32[x] >> 16) & 255u;
        const uint32_t a8 = (x >> 1) * 17u;
        const uint32_t want = ((255u * hacc_kbyte(a8)) >> 8) +
                              ((0x88u * hacc_kbyte(255u - a8)) >> 8);
        const int32_t d = (int32_t)r - (int32_t)want;

        if (d > REF_TOLERANCE || d < -REF_TOLERANCE) {
            err++;
        }
    }
    printf("E4 ALPHA_LANE(R0.a lerp): err=%lu r@x0=%lu r@x16=%lu r@x31=%lu\n",
           (unsigned long)err,
           (unsigned long)((tile32[0] >> 16) & 255u),
           (unsigned long)((tile32[16] >> 16) & 255u),
           (unsigned long)((tile32[31] >> 16) & 255u));
}

/* E5: decode the four YUV422 quadrants and print one pixel of each. */
static void run_e5_yuv_signed(void) {
    pvr_poly_hdr_t hdr;

    hacc_yuv_compile_hdr(&hdr, PVR_LIST_OP_POLY, (int)TILE_W, (int)TILE_H, vram_yuv);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&hdr, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, 1.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);

    printf("E5 YUV_SIGNED(raw0,off128,off-88,raw-88): %06lx %06lx %06lx %06lx\n",
           (unsigned long)(tile32[SAMPLE_LO * TILE_W + SAMPLE_LO] & 0xffffffu),
           (unsigned long)(tile32[SAMPLE_LO * TILE_W + SAMPLE_HI] & 0xffffffu),
           (unsigned long)(tile32[SAMPLE_HI * TILE_W + SAMPLE_LO] & 0xffffffu),
           (unsigned long)(tile32[SAMPLE_HI * TILE_W + SAMPLE_HI] & 0xffffffu));
}

/* E6: light a bump map in one pass and print the result at five places along a row. */
static void run_e6_bump_light(void) {
    pvr_poly_hdr_t hdr;
    const uint32_t k123q = hacc_bump_pack_oargb(0u, 128u, 127u, 64u);

    hacc_bump_compile_hdr(&hdr, PVR_LIST_OP_POLY, (int)TILE_W, (int)TILE_H, vram_bump);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_bump_emit_rect(&hdr, (float)TILE_W, (float)TILE_H, 1.0f, k123q);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);

    printf("E6 BUMP_LIGHT(x=0,8,16,24,31): %lu %lu %lu %lu %lu\n",
           (unsigned long)(tile32[0] & 255u),
           (unsigned long)(tile32[8] & 255u),
           (unsigned long)(tile32[16] & 255u),
           (unsigned long)(tile32[24] & 255u),
           (unsigned long)(tile32[31] & 255u));
}

/* E7: draw four black strips at growing depth through the fog table and print their red. */
static void run_e7_fog_ramp(void) {
    pvr_poly_hdr_t hdr;

    hacc_fog_fill_ramp(fog_tbl, HACC_FOG_SCURVE);
    hacc_fog_upload_ramp(fog_tbl, 100.0f, 1.0f, 0.0f, 1.0f);
    hacc_fog_compile_col_hdr(&hdr, PVR_LIST_OP_POLY, PVR_FOG_TABLE);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&hdr,  0.0f,  0.0f,  8.0f, 32.0f, 1.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_BLACK, HACC_COL_BLACK);
    hacc_sq_rect(&hdr,  8.0f,  0.0f, 16.0f, 32.0f, 0.08f,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_BLACK, HACC_COL_BLACK);
    hacc_sq_rect(&hdr, 16.0f,  0.0f, 24.0f, 32.0f, 0.025f,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_BLACK, HACC_COL_BLACK);
    hacc_sq_rect(&hdr, 24.0f,  0.0f, 32.0f, 32.0f, 0.005f,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_BLACK, HACC_COL_BLACK);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);

    printf("E7 FOG_RAMP(z=near..far R): %lu %lu %lu %lu\n",
           (unsigned long)((tile32[4] >> 16) & 255u),
           (unsigned long)((tile32[12] >> 16) & 255u),
           (unsigned long)((tile32[20] >> 16) & 255u),
           (unsigned long)((tile32[28] >> 16) & 255u));
}

/* E8: draw the mipmapped texture with a small and a large mip bias and print both colours. */
static void run_e8_mip_bias(void) {
    pvr_poly_hdr_t h_sharp;
    pvr_poly_hdr_t h_blur;

    hacc_mip_compile_hdr(&h_sharp, PVR_LIST_OP_POLY, (int)MIP_SIDE, (int)MIP_SIDE,
                         vram_mip, PVR_MIPBIAS_0_25);
    hacc_mip_compile_hdr(&h_blur, PVR_LIST_OP_POLY, (int)MIP_SIDE, (int)MIP_SIDE,
                         vram_mip, PVR_MIPBIAS_3_75);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&h_sharp, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, 1.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&h_blur, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, 1.0f,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32_b);

    printf("E8 MIP_BIAS(0.25 vs 3.75): sharp=%06lx blur=%06lx\n",
           (unsigned long)(tile32[HALF_TILE * TILE_W + HALF_TILE] & 0xffffffu),
           (unsigned long)(tile32_b[HALF_TILE * TILE_W + HALF_TILE] & 0xffffffu));
}

int main(void) {
    pvr_init_params_t params = {
        { PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_0 },
        VBUF_BYTES, 0, 0, 0, OPB_OVERFLOW, 0
    };
    sh4der_pvrx_ta_t ta_now;
    uint32_t saved_cfg2;
    uint32_t i;

    sh4der_reset_install();
    vid_set_mode(DM_640x480, PM_RGB0888);
    if (pvr_init(&params) != 0) {
        printf("probe04_alu_extended: pvr_init FAILED\n");
        vid_set_mode(DM_640x480, PM_RGB565);
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(0.0f, 0.0f, 0.0f);

    vram_a8    = pvr_mem_malloc(TILE_PX);
    vram_b8    = pvr_mem_malloc(TILE_PX);
    vram_fma16 = pvr_mem_malloc(TILE_PX * 2u);
    vram_a4444 = pvr_mem_malloc(TILE_PX * 2u);
    vram_yuv   = pvr_mem_malloc(TILE_PX * 2u);
    vram_bump  = pvr_mem_malloc(TILE_PX * 2u);
    vram_mip   = pvr_mem_malloc(MIP_BYTES);

    if (!vram_a8 || !vram_b8 || !vram_fma16 || !vram_a4444 ||
        !vram_yuv || !vram_bump || !vram_mip) {
        printf("probe04_alu_extended: pvr_mem_malloc FAILED\n");
        goto cleanup;
    }

    saved_cfg2 = PVR_GET(PVR_FB_CFG_2);
    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);
    init_textures();

    run_e1_pal_divide();
    run_e2_pal_4bank();
    run_e3_oargb_fma();
    run_e4_alpha_lane();
    run_e5_yuv_signed();
    run_e6_bump_light();
    run_e7_fog_ramp();
    run_e8_mip_bias();

    PVR_SET(PVR_FB_CFG_2, saved_cfg2);

cleanup:
    sh4der_pvrx_wait_idle();
    sh4der_pvrx_ta_errors(&ta_now);
    printf("probe04_alu_extended: ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", sh4der_pvrx_ta_opb_switches());

    if (vram_mip) {
        pvr_mem_free(vram_mip);
    }
    if (vram_bump) {
        pvr_mem_free(vram_bump);
    }
    if (vram_yuv) {
        pvr_mem_free(vram_yuv);
    }
    if (vram_a4444) {
        pvr_mem_free(vram_a4444);
    }
    if (vram_fma16) {
        pvr_mem_free(vram_fma16);
    }
    if (vram_b8) {
        pvr_mem_free(vram_b8);
    }
    if (vram_a8) {
        pvr_mem_free(vram_a8);
    }
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    vid_set_mode(DM_640x480, PM_RGB565);
    printf("probe04_alu_extended: clean exit\n");
    return 0;
}
