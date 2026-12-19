/*
 * Probe 03: blend rounding, shader VM, 128x130 ARGB8888 offscreen, YUV, 2-param modvol
 *
 * File: probes/03_shader_vm/main.c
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
#include "sh4der_tilecut.h"
#include "sh4der_sqsend.h"
#include <sh4zam/shz_mem.h>
#include <dc/asic.h>
#include <arch/timer.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/* Framebuffer width, the small test tile, and the 128 x 128 image with two guard rows. */
#define FB_W                640u
#define TILE_W              32u
#define TILE_H              32u
#define TILE_PX             (TILE_W * TILE_H)
#define FB_DL_BYTES         (TILE_H * FB_W * 4u)
#define BIG_W               128u
#define BIG_H               128u
#define BIG_RTT_H           130u
#define BIG_PX              (BIG_W * BIG_H)
#define BIG_OUT_BYTES       (BIG_W * BIG_RTT_H * 4u)
#define BIG_MODULO          ((BIG_W * 4u) / 8u)

/* The 128 x 128 test image: a bright disc on a checkerboard. */
#define IMG_CENTRE          64
#define IMG_DISC_R2         900

#define IDX_BYTES           TILE_PX
#define PAL_ENTRIES         256u
#define DMA_TIMEOUT         2000000u
#define KICK_TIMEOUT        200000u
#define KICK_RUNS           20u
#define SH4_RUNS            20u
#define DIFF_CAP            4u

/* Render address register: offset inside video memory, and the 32-bit area it maps to. */
#define VRAM_OFF_MASK       0x007fffffu
#define VRAM_AREA32_BASE    0x05000000u

#define CFG2_ARGB8888       0x00000006u
#define COL_WHITE           0xffffffffu
#define VBUF_BYTES          (512u * 1024u)
#define OPB_OVERFLOW        3
#define SCREEN_TW           20u
#define SCREEN_TH           15u
#define TILECUT_TRIES       6u

/* One YUV420 macroblock: 64 bytes of U, 64 of V, then 256 of Y. */
#define YUV_MB_BYTES        384u
#define YUV_U_BYTES         64u
#define YUV_V_OFFSET        64u
#define YUV_Y_OFFSET        128u
#define YUV_Y_BYTES         256u
#define YUV_MB_COUNT        4u
#define YUV_TEX_BYTES       (TILE_W * TILE_H * 2u)

/* Operations of the small blend-mode program that T12 runs on the chip. */
enum pvr_vm_op {
    VM_LOAD_TEX,
    VM_MUL_TEX,
    VM_ADD_TEX,
    VM_SUB_TEX,
    VM_ACC2_LOAD,
    VM_ACC2_MUL,
    VM_ACC2_ADD_R0,
    VM_ACC2_MUL_R0
};

/* One program step: the operation and the texture it reads. */
typedef struct {
    uint8_t   op;
    pvr_ptr_t tex;
    uint32_t  fmt;
} pvr_vm_insn_t;

static uint32_t fb_rows[TILE_H * FB_W] __attribute__((aligned(32)));
static uint32_t tile32[TILE_PX];
static uint32_t out32_ram[BIG_W * BIG_RTT_H] __attribute__((aligned(32)));
static uint8_t  sh4_lap[BIG_PX];

static uint8_t  idx_a[TILE_PX] __attribute__((aligned(32)));
static uint8_t  idx_b[TILE_PX] __attribute__((aligned(32)));
static uint8_t  idx_c[TILE_PX] __attribute__((aligned(32)));
static uint8_t  idx_d[TILE_PX] __attribute__((aligned(32)));
static uint8_t  idx_e[TILE_PX] __attribute__((aligned(32)));
static uint8_t  img128_ram[BIG_PX] __attribute__((aligned(32)));
static uint8_t  yuv_mb[YUV_MB_COUNT * YUV_MB_BYTES] __attribute__((aligned(32)));

static pvr_ptr_t vram_a;
static pvr_ptr_t vram_b;
static pvr_ptr_t vram_c;
static pvr_ptr_t vram_d;
static pvr_ptr_t vram_e;
static pvr_ptr_t vram_img128;
static pvr_ptr_t vram_yuv;

static sh4der_tilecut_t cut;
static uint32_t fb_cfg2_saved;
static asic_evt_handler_entry_t kick_prev;
static volatile uint32_t kick_done;

/* Stop a value at 255. */
static uint32_t clamp255(uint32_t v) {
    return (v > 255u) ? 255u : v;
}

/* Chip multiply factor: 255 counts as 256. */
static uint32_t kbyte(uint32_t x) {
    return x + (x == 255u);
}

/* Send one quad from (0, 0) to (w, h) with the given texture window through the store queue. */
static void send_quad_uv(const pvr_poly_hdr_t *hdr, float w, float h, float z,
                         float u0, float v0, float u1, float v1, uint32_t argb) {
    uint32_t sq = sh4der_sqsend_begin();

    sq = sh4der_sqsend_hdr(sq, hdr);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, 0.0f, z, u0, v0, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     w,    0.0f, z, u1, v0, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, h,    z, u0, v1, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, w,    h,    z, u1, v1, argb);
    sh4der_sqsend_end(sq);
}

/*
 * Build a header for a textured quad. The blend arguments apply to the translucent list;
 * src_acc2 and dst_acc2 pick the second accumulation buffer.
 */
static void compile_txr_hdr(pvr_poly_hdr_t *hdr, pvr_list_t list, int fmt, int tw, int th,
                            pvr_ptr_t tex, pvr_blend_mode_t src, pvr_blend_mode_t dst,
                            bool src_acc2, bool dst_acc2) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, list, fmt, tw, th, tex, PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    if (list == PVR_LIST_TR_POLY) {
        cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = src;
        cxt.blend.dst = dst;
        cxt.blend.src_enable = src_acc2;
        cxt.blend.dst_enable = dst_acc2;
    }
    pvr_poly_compile(hdr, &cxt);
}

/* Build a header for an untextured quad, with the same blend arguments. */
static void compile_col_hdr(pvr_poly_hdr_t *hdr, pvr_list_t list,
                            pvr_blend_mode_t src, pvr_blend_mode_t dst,
                            bool src_acc2, bool dst_acc2) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, list);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    if (list == PVR_LIST_TR_POLY) {
        cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = src;
        cxt.blend.dst = dst;
        cxt.blend.src_enable = src_acc2;
        cxt.blend.dst_enable = dst_acc2;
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

/* Fill the five index textures and the 128 x 128 image with patterns and upload them. */
static void init_inputs(void) {
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < TILE_H; y++) {
        for (x = 0u; x < TILE_W; x++) {
            const uint32_t i = y * TILE_W + x;

            idx_a[i] = (uint8_t)(i & 255u);
            idx_b[i] = (uint8_t)((y * 13u + x * 7u) & 255u);
            idx_c[i] = (uint8_t)((x * 11u + y * 3u + 17u) & 255u);
            idx_d[i] = (uint8_t)((255u - (x * 5u + y * 9u)) & 255u);
            idx_e[i] = (uint8_t)(((x ^ y) * 7u + 10u) & 255u);
        }
    }
    for (y = 0u; y < BIG_H; y++) {
        for (x = 0u; x < BIG_W; x++) {
            const int dx = (int)x - IMG_CENTRE;
            const int dy = (int)y - IMG_CENTRE;
            const int r2 = dx * dx + dy * dy;
            uint32_t v = (x * 2u + y) & 127u;

            if (r2 < IMG_DISC_R2) {
                v += 96u;
            } else if (((x >> 4) ^ (y >> 4)) & 1u) {
                v += 48u;
            }
            img128_ram[y * BIG_W + x] = (uint8_t)clamp255(v);
        }
    }
    pvr_txr_load_ex(idx_a, vram_a, TILE_W, TILE_H, PVR_TXRLOAD_8BPP);
    pvr_txr_load_ex(idx_b, vram_b, TILE_W, TILE_H, PVR_TXRLOAD_8BPP);
    pvr_txr_load_ex(idx_c, vram_c, TILE_W, TILE_H, PVR_TXRLOAD_8BPP);
    pvr_txr_load_ex(idx_d, vram_d, TILE_W, TILE_H, PVR_TXRLOAD_8BPP);
    pvr_txr_load_ex(idx_e, vram_e, TILE_W, TILE_H, PVR_TXRLOAD_8BPP);
    pvr_txr_load_ex(img128_ram, vram_img128, BIG_W, BIG_H, PVR_TXRLOAD_8BPP);
}

/* Palette bank 0 is a grey ramp; bank 1 is the same ramp divided by four. */
static void set_pal_linear_and_qtr(void) {
    uint32_t i;

    pvr_set_pal_format(PVR_PAL_ARGB8888);
    for (i = 0u; i < PAL_ENTRIES; i++) {
        const uint32_t q = i >> 2;

        pvr_set_pal_entry(i, (255u << 24) | (i << 16) | (i << 8) | i);
        pvr_set_pal_entry(PAL_ENTRIES + i, (255u << 24) | (q << 16) | (q << 8) | q);
    }
}

/* T11: find which rounding rule the chip uses when both blend factors are active. */
static void run_t11_blend_law(void) {
    pvr_poly_hdr_t h_op;
    pvr_poly_hdr_t h_tr;
    uint32_t i;
    uint32_t err_a = 0u;
    uint32_t err_b = 0u;
    uint32_t err_c = 0u;
    const int fmt0 = PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_TWIDDLED | PVR_TXRFMT_8BPP_PAL(0);

    compile_txr_hdr(&h_op, PVR_LIST_OP_POLY, fmt0, (int)TILE_W, (int)TILE_H, vram_a,
                    PVR_BLEND_ONE, PVR_BLEND_ZERO, false, false);
    compile_txr_hdr(&h_tr, PVR_LIST_TR_POLY, fmt0, (int)TILE_W, (int)TILE_H, vram_b,
                    PVR_BLEND_INVDESTCOLOR, PVR_BLEND_INVDESTCOLOR, false, false);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_quad_uv(&h_op, (float)TILE_W, (float)TILE_H, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    send_quad_uv(&h_tr, (float)TILE_W, (float)TILE_H, 2.0f, 0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);

    for (i = 0u; i < TILE_PX; i++) {
        const uint32_t got = tile32[i] & 255u;
        const uint32_t d = idx_a[i];
        const uint32_t s = idx_b[i];
        const uint32_t wa = clamp255((s * (256u - kbyte(d)) + d * (256u - kbyte(s))) >> 8);
        const uint32_t wb = clamp255((s * (256u - d) + d * (256u - s)) >> 8);
        const uint32_t wc = clamp255((s * (255u - d) + d * (255u - s)) >> 8);

        if (got != wa) {
            if (err_a < DIFF_CAP) {
                printf("  T11A diff px=%lu s=%lu d=%lu got=%lu want=%lu\n",
                       (unsigned long)i, (unsigned long)s, (unsigned long)d,
                       (unsigned long)got, (unsigned long)wa);
            }
            err_a++;
        }
        if (got != wb) {
            err_b++;
        }
        if (got != wc) {
            err_c++;
        }
    }
    printf("T11 BLEND_LAW(1024): errA(sum+k)=%lu errB(sum+256)=%lu errC(sum+255)=%lu\n",
           (unsigned long)err_a, (unsigned long)err_b, (unsigned long)err_c);
}

/* Draw a program as one scene: loads go to the opaque list, every other step blends. */
static void pvr_vm_exec(const pvr_vm_insn_t *prog, uint32_t count, float w, float h) {
    pvr_poly_hdr_t hdr;
    uint32_t k;
    float z = 2.0f;

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    for (k = 0u; k < count; k++) {
        if (prog[k].op == VM_LOAD_TEX) {
            compile_txr_hdr(&hdr, PVR_LIST_OP_POLY, (int)prog[k].fmt,
                            (int)w, (int)h, prog[k].tex,
                            PVR_BLEND_ONE, PVR_BLEND_ZERO, false, false);
            send_quad_uv(&hdr, w, h, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE);
        }
    }
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    for (k = 0u; k < count; k++) {
        const pvr_vm_insn_t *in = &prog[k];

        if (in->op == VM_LOAD_TEX) {
            continue;
        }
        if (in->op == VM_MUL_TEX) {
            compile_txr_hdr(&hdr, PVR_LIST_TR_POLY, (int)in->fmt, (int)w, (int)h, in->tex,
                            PVR_BLEND_ZERO, PVR_BLEND_DESTCOLOR, false, false);
            send_quad_uv(&hdr, w, h, z, 0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE);
            z += 1.0f;
        } else if (in->op == VM_ADD_TEX) {
            compile_txr_hdr(&hdr, PVR_LIST_TR_POLY, (int)in->fmt, (int)w, (int)h, in->tex,
                            PVR_BLEND_ONE, PVR_BLEND_ONE, false, false);
            send_quad_uv(&hdr, w, h, z, 0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE);
            z += 1.0f;
        } else if (in->op == VM_SUB_TEX) {
            compile_col_hdr(&hdr, PVR_LIST_TR_POLY,
                            PVR_BLEND_INVDESTCOLOR, PVR_BLEND_ZERO, false, false);
            send_quad_uv(&hdr, w, h, z, 0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE);
            z += 1.0f;
            compile_txr_hdr(&hdr, PVR_LIST_TR_POLY, (int)in->fmt, (int)w, (int)h, in->tex,
                            PVR_BLEND_ONE, PVR_BLEND_ONE, false, false);
            send_quad_uv(&hdr, w, h, z, 0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE);
            z += 1.0f;
            compile_col_hdr(&hdr, PVR_LIST_TR_POLY,
                            PVR_BLEND_INVDESTCOLOR, PVR_BLEND_ZERO, false, false);
            send_quad_uv(&hdr, w, h, z, 0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE);
            z += 1.0f;
        } else if (in->op == VM_ACC2_LOAD) {
            compile_txr_hdr(&hdr, PVR_LIST_TR_POLY, (int)in->fmt, (int)w, (int)h, in->tex,
                            PVR_BLEND_ONE, PVR_BLEND_ZERO, false, true);
            send_quad_uv(&hdr, w, h, z, 0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE);
            z += 1.0f;
        } else if (in->op == VM_ACC2_MUL) {
            compile_txr_hdr(&hdr, PVR_LIST_TR_POLY, (int)in->fmt, (int)w, (int)h, in->tex,
                            PVR_BLEND_ZERO, PVR_BLEND_DESTCOLOR, false, true);
            send_quad_uv(&hdr, w, h, z, 0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE);
            z += 1.0f;
        } else if (in->op == VM_ACC2_ADD_R0) {
            compile_col_hdr(&hdr, PVR_LIST_TR_POLY,
                            PVR_BLEND_ONE, PVR_BLEND_ONE, true, false);
            send_quad_uv(&hdr, w, h, z, 0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE);
            z += 1.0f;
        } else if (in->op == VM_ACC2_MUL_R0) {
            compile_col_hdr(&hdr, PVR_LIST_TR_POLY,
                            PVR_BLEND_ZERO, PVR_BLEND_DESTCOLOR, true, false);
            send_quad_uv(&hdr, w, h, z, 0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE);
            z += 1.0f;
        }
    }
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
}

/* Work out on the CPU what a program gives for one pixel. */
static uint32_t vm_ref_eval(const uint8_t *ops, const uint8_t *vals, uint32_t n) {
    uint32_t r0 = 0u;
    uint32_t r1 = 0u;
    uint32_t k;

    for (k = 0u; k < n; k++) {
        const uint32_t v = vals[k];

        if (ops[k] == VM_LOAD_TEX) {
            r0 = v;
        } else if (ops[k] == VM_MUL_TEX) {
            r0 = (r0 * kbyte(v)) >> 8;
        } else if (ops[k] == VM_ADD_TEX) {
            r0 = clamp255(r0 + v);
        } else if (ops[k] == VM_SUB_TEX) {
            r0 = (r0 > v) ? (r0 - v) : 0u;
        } else if (ops[k] == VM_ACC2_LOAD) {
            r1 = v;
        } else if (ops[k] == VM_ACC2_MUL) {
            r1 = (r1 * kbyte(v)) >> 8;
        } else if (ops[k] == VM_ACC2_ADD_R0) {
            r0 = clamp255(r0 + r1);
        } else if (ops[k] == VM_ACC2_MUL_R0) {
            r0 = (r0 * kbyte(r1)) >> 8;
        }
    }
    return r0;
}

/* T12: run two programs on the chip and compare every pixel with the CPU result. */
static void run_t12_vm(void) {
    const uint32_t fmt0 = PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_TWIDDLED | PVR_TXRFMT_8BPP_PAL(0);
    const pvr_vm_insn_t prog_a[6] = {
        { VM_LOAD_TEX,    vram_a, fmt0 },
        { VM_MUL_TEX,     vram_b, fmt0 },
        { VM_ACC2_LOAD,   vram_c, fmt0 },
        { VM_ACC2_MUL,    vram_d, fmt0 },
        { VM_ACC2_ADD_R0, NULL,   0u   },
        { VM_SUB_TEX,     vram_e, fmt0 }
    };
    const pvr_vm_insn_t prog_b[5] = {
        { VM_LOAD_TEX,    vram_a, fmt0 },
        { VM_MUL_TEX,     vram_b, fmt0 },
        { VM_ACC2_LOAD,   vram_c, fmt0 },
        { VM_ACC2_MUL,    vram_d, fmt0 },
        { VM_ACC2_MUL_R0, NULL,   0u   }
    };
    static const uint8_t ops_a[6] = {
        VM_LOAD_TEX, VM_MUL_TEX, VM_ACC2_LOAD, VM_ACC2_MUL, VM_ACC2_ADD_R0, VM_SUB_TEX
    };
    static const uint8_t ops_b[5] = {
        VM_LOAD_TEX, VM_MUL_TEX, VM_ACC2_LOAD, VM_ACC2_MUL, VM_ACC2_MUL_R0
    };
    uint32_t i;
    uint32_t err_a = 0u;
    uint32_t err_b = 0u;

    pvr_vm_exec(prog_a, 6u, (float)TILE_W, (float)TILE_H);
    read_fb_tile32(tile32);
    for (i = 0u; i < TILE_PX; i++) {
        const uint8_t vals[6] = { idx_a[i], idx_b[i], idx_c[i], idx_d[i], 0u, idx_e[i] };
        const uint32_t want = vm_ref_eval(ops_a, vals, 6u);
        const uint32_t got = tile32[i] & 255u;

        if (got != want) {
            if (err_a < DIFF_CAP) {
                printf("  T12a diff px=%lu got=%lu want=%lu\n",
                       (unsigned long)i, (unsigned long)got, (unsigned long)want);
            }
            err_a++;
        }
    }

    pvr_vm_exec(prog_b, 5u, (float)TILE_W, (float)TILE_H);
    read_fb_tile32(tile32);
    for (i = 0u; i < TILE_PX; i++) {
        const uint8_t vals[5] = { idx_a[i], idx_b[i], idx_c[i], idx_d[i], 0u };
        const uint32_t want = vm_ref_eval(ops_b, vals, 5u);
        const uint32_t got = tile32[i] & 255u;

        if (got != want) {
            if (err_b < DIFF_CAP) {
                printf("  T12b diff px=%lu got=%lu want=%lu\n",
                       (unsigned long)i, (unsigned long)got, (unsigned long)want);
            }
            err_b++;
        }
    }
    printf("T12 VM: progA(8layers)_err=%lu progB(acc2_mul)_err=%lu\n",
           (unsigned long)err_a, (unsigned long)err_b);
}

/* Render-done interrupt: pass it to the handler that was there before, then count it. */
static void kick_evt_handler(uint32_t code, void *data) {
    (void)data;
    if (kick_prev.hdl) {
        kick_prev.hdl(code, kick_prev.data);
    }
    kick_done++;
}

/* CPU version of the edge filter, for the reference result and the timing comparison. */
static void sh4_laplacian_128(void) {
    uint32_t x;
    uint32_t y;

    for (y = 1u; y < BIG_H - 1u; y++) {
        const uint32_t row = y * BIG_W;

        for (x = 1u; x < BIG_W - 1u; x++) {
            const uint32_t idx = row + x;
            const uint32_t c = img128_ram[idx];
            const uint32_t nb = (uint32_t)(img128_ram[idx - 1u] >> 2) +
                                (uint32_t)(img128_ram[idx + 1u] >> 2) +
                                (uint32_t)(img128_ram[idx - BIG_W] >> 2) +
                                (uint32_t)(img128_ram[idx + BIG_W] >> 2);

            sh4_lap[idx] = (uint8_t)((c > nb) ? (c - nb) : 0u);
        }
    }
}

/*
 * T13/T14: run the edge filter on the chip into a 32-bit off-screen target, restart the
 * render several times without sending the geometry again, and time it against the CPU.
 */
static void run_t13_t14_laplacian128(void) {
    pvr_poly_hdr_t h_c;
    pvr_poly_hdr_t h_nb_load;
    pvr_poly_hdr_t h_nb_add;
    pvr_poly_hdr_t h_inv;
    pvr_poly_hdr_t h_add_r1;
    const int fmt0 = PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_TWIDDLED | PVR_TXRFMT_8BPP_PAL(0);
    const int fmt1 = PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_TWIDDLED | PVR_TXRFMT_8BPP_PAL(1);
    const float bw = (float)BIG_W;
    const float bh = (float)BIG_H;
    const float du = 1.0f / (float)BIG_W;
    const float dv = 1.0f / (float)BIG_H;
    uint32_t old_ra;
    uint32_t old_ra2;
    uint32_t old_rm;
    uint32_t old_cx;
    uint32_t old_cy;
    uint32_t out_off;
    uint64_t t0;
    uint64_t t1;
    uint64_t kick_us = 0u;
    uint64_t dl_us = 0u;
    uint64_t sh4_us = 0u;
    uint32_t k;
    uint32_t x;
    uint32_t y;
    uint32_t err = 0u;
    uint32_t max_d = 0u;
    uint32_t nz32 = 0u;
    int fired = 1;

    compile_txr_hdr(&h_c, PVR_LIST_OP_POLY, fmt0, (int)BIG_W, (int)BIG_H, vram_img128,
                    PVR_BLEND_ONE, PVR_BLEND_ZERO, false, false);
    compile_txr_hdr(&h_nb_load, PVR_LIST_TR_POLY, fmt1, (int)BIG_W, (int)BIG_H, vram_img128,
                    PVR_BLEND_ONE, PVR_BLEND_ZERO, false, true);
    compile_txr_hdr(&h_nb_add, PVR_LIST_TR_POLY, fmt1, (int)BIG_W, (int)BIG_H, vram_img128,
                    PVR_BLEND_ONE, PVR_BLEND_ONE, false, true);
    compile_col_hdr(&h_inv, PVR_LIST_TR_POLY, PVR_BLEND_INVDESTCOLOR, PVR_BLEND_ZERO,
                    false, false);
    compile_col_hdr(&h_add_r1, PVR_LIST_TR_POLY, PVR_BLEND_ONE, PVR_BLEND_ONE, true, false);

    if (!sh4der_tilecut_begin(&cut, 4u, 5u)) {
        printf("T13/14: 4x5 tilecut begin failed\n");
        return;
    }

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_quad_uv(&h_c, bw, bh, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    send_quad_uv(&h_nb_load, bw, bh, 2.0f, -du, 0.0f, 1.0f - du, 1.0f, COL_WHITE);
    send_quad_uv(&h_nb_add,  bw, bh, 3.0f,  du, 0.0f, 1.0f + du, 1.0f, COL_WHITE);
    send_quad_uv(&h_nb_add,  bw, bh, 4.0f, 0.0f, -dv, 1.0f, 1.0f - dv, COL_WHITE);
    send_quad_uv(&h_nb_add,  bw, bh, 5.0f, 0.0f,  dv, 1.0f, 1.0f + dv, COL_WHITE);
    send_quad_uv(&h_inv,     bw, bh, 6.0f, 0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE);
    send_quad_uv(&h_add_r1,  bw, bh, 7.0f, 0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE);
    send_quad_uv(&h_inv,     bw, bh, 8.0f, 0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();

    old_ra = PVR_GET(PVR_RENDER_ADDR);
    old_ra2 = PVR_GET(PVR_RENDER_ADDR_2);
    old_rm = PVR_GET(PVR_RENDER_MODULO);
    old_cx = PVR_GET(PVR_PCLIP_X);
    old_cy = PVR_GET(PVR_PCLIP_Y);

    sh4der_pvrx_wait_hook(0);
    kick_prev = asic_evt_set_handler(ASIC_EVT_PVR_RENDERDONE_TSP, kick_evt_handler, NULL);

    out_off = old_ra & VRAM_OFF_MASK;
    PVR_SET(PVR_RENDER_ADDR, old_ra);
    PVR_SET(PVR_RENDER_ADDR_2, old_ra);
    PVR_SET(PVR_RENDER_MODULO, BIG_MODULO);
    PVR_SET(PVR_PCLIP_X, ((BIG_W - 1u) << 16) | 0u);
    PVR_SET(PVR_PCLIP_Y, ((BIG_RTT_H - 1u) << 16) | 0u);
    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);

    t0 = timer_us_gettime64();
    for (k = 0u; k < KICK_RUNS; k++) {
        const uint32_t before = kick_done;
        const uint64_t kt0 = timer_us_gettime64();

        PVR_SET(PVR_ISP_START, PVR_ISP_START_GO);
        while (kick_done == before && (timer_us_gettime64() - kt0) < KICK_TIMEOUT) {
        }
        if (kick_done == before) {
            fired = 0;
            break;
        }
    }
    t1 = timer_us_gettime64();
    kick_us = t1 - t0;

    PVR_SET(PVR_RENDER_ADDR, old_ra);
    PVR_SET(PVR_RENDER_ADDR_2, old_ra2);
    PVR_SET(PVR_RENDER_MODULO, old_rm);
    PVR_SET(PVR_PCLIP_X, old_cx);
    PVR_SET(PVR_PCLIP_Y, old_cy);

    asic_evt_set_handler(ASIC_EVT_PVR_RENDERDONE_TSP, kick_prev.hdl, kick_prev.data);
    sh4der_pvrx_wait_hook(1);
    sh4der_tilecut_end(&cut);

    t0 = timer_us_gettime64();
    sh4der_pvrx_vram_download(out32_ram, (pvr_ptr_t)(uintptr_t)(VRAM_AREA32_BASE | out_off),
                              BIG_OUT_BYTES, SH4DER_PVRX_AREA_32,
                              SH4DER_PVRX_END_POLL, DMA_TIMEOUT);
    t1 = timer_us_gettime64();
    dl_us = t1 - t0;

    for (k = 0u; k < BIG_PX; k++) {
        if (out32_ram[k] != 0u) {
            nz32++;
        }
    }

    t0 = timer_us_gettime64();
    for (k = 0u; k < SH4_RUNS; k++) {
        sh4_laplacian_128();
    }
    t1 = timer_us_gettime64();
    sh4_us = t1 - t0;

    for (y = 1u; y < BIG_H - 1u; y++) {
        for (x = 1u; x < BIG_W - 1u; x++) {
            const uint32_t idx = y * BIG_W + x;
            const uint32_t got = out32_ram[idx] & 255u;
            const uint32_t want = sh4_lap[idx];
            const uint32_t d = (got > want) ? (got - want) : (want - got);

            if (d != 0u) {
                if (err < DIFF_CAP) {
                    printf("  T13 diff (%lu,%lu) got=%lu want=%lu\n",
                           (unsigned long)x, (unsigned long)y,
                           (unsigned long)got, (unsigned long)want);
                }
                err++;
                if (d > max_d) {
                    max_d = d;
                }
            }
        }
    }

    printf("T13/14 LAP128_32B: fired=%d nz=%lu err=%lu/15876 max_d=%lu "
           "pvr_kick_us=%lu dl_us=%lu sh4_us=%lu\n",
           fired, (unsigned long)nz32, (unsigned long)err, (unsigned long)max_d,
           (unsigned long)(kick_us / KICK_RUNS), (unsigned long)dl_us,
           (unsigned long)(sh4_us / SH4_RUNS));
}

/* Fill one macroblock with a flat colour. */
static void fill_yuv_mb(uint8_t *dst, uint8_t yv, uint8_t uv, uint8_t vv) {
    uint32_t i;

    for (i = 0u; i < YUV_U_BYTES; i++) {
        dst[i] = uv;
        dst[YUV_V_OFFSET + i] = vv;
    }
    for (i = 0u; i < YUV_Y_BYTES; i++) {
        dst[YUV_Y_OFFSET + i] = yv;
    }
}

/* T15: push four flat macroblocks through the YUV converter and read back the colours. */
static void run_t15_yuv(void) {
    pvr_poly_hdr_t h_yuv;
    uint64_t t0;
    uint64_t t1;
    uint32_t stat;

    fill_yuv_mb(yuv_mb + 0u * YUV_MB_BYTES, 128u, 128u, 128u);
    fill_yuv_mb(yuv_mb + 1u * YUV_MB_BYTES, 200u, 128u, 240u);
    fill_yuv_mb(yuv_mb + 2u * YUV_MB_BYTES, 200u, 240u, 128u);
    fill_yuv_mb(yuv_mb + 3u * YUV_MB_BYTES, 128u,  40u,  40u);

    PVR_SET(PVR_YUV_ADDR, ((uint32_t)vram_yuv) & 0x00ffffffu);
    PVR_SET(PVR_YUV_CFG, (0x00u << 24) | (((TILE_H / 16u) - 1u) << 8) | ((TILE_W / 16u) - 1u));
    (void)PVR_GET(PVR_YUV_CFG);

    t0 = timer_us_gettime64();
    sq_cpy((void *)PVR_TA_YUV_CONV, yuv_mb, YUV_MB_COUNT * YUV_MB_BYTES);
    t1 = timer_us_gettime64();
    stat = PVR_GET(PVR_YUV_STAT);

    compile_txr_hdr(&h_yuv, PVR_LIST_OP_POLY, PVR_TXRFMT_YUV422 | PVR_TXRFMT_NONTWIDDLED,
                    (int)TILE_W, (int)TILE_H, vram_yuv,
                    PVR_BLEND_ONE, PVR_BLEND_ZERO, false, false);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_quad_uv(&h_yuv, (float)TILE_W, (float)TILE_H, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, COL_WHITE);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);

    printf("T15 YUV: us=%lu stat=%lu b0=%06lx b1=%06lx b2=%06lx b3=%06lx\n",
           (unsigned long)(t1 - t0), (unsigned long)stat,
           (unsigned long)(tile32[8u * TILE_W + 8u] & 0xffffffu),
           (unsigned long)(tile32[8u * TILE_W + 24u] & 0xffffffu),
           (unsigned long)(tile32[24u * TILE_W + 8u] & 0xffffffu),
           (unsigned long)(tile32[24u * TILE_W + 24u] & 0xffffffu));
}

/* Fill one modifier-volume triangle that lies flat at depth z. */
static void set_mod_tri(pvr_modifier_vol_t *tri, float ax, float ay, float bx, float by,
                        float cx, float cy, float z) {
    tri->flags = PVR_CMD_VERTEX_EOL;
    tri->ax = ax;
    tri->ay = ay;
    tri->az = z;
    tri->bx = bx;
    tri->by = by;
    tri->bz = z;
    tri->cx = cx;
    tri->cy = cy;
    tri->cz = z;
    tri->d1 = 0u;
    tri->d2 = 0u;
    tri->d3 = 0u;
    tri->d4 = 0u;
    tri->d5 = 0u;
    tri->d6 = 0u;
}

/*
 * Send a modifier volume made of a front and a back rectangle, two triangles each.
 * last_mode says whether the volume includes or excludes the pixels it covers.
 */
static void send_mod_box(float x0, float y0, float x1, float y1,
                         float zf, float zb, uint32_t last_mode) {
    static pvr_mod_hdr_t mh_other;
    static pvr_mod_hdr_t mh_last;
    static pvr_modifier_vol_t mv[4];

    pvr_mod_compile(&mh_other, PVR_LIST_OP_MOD, PVR_MODIFIER_OTHER_POLY, PVR_CULLING_NONE);
    pvr_mod_compile(&mh_last, PVR_LIST_OP_MOD, last_mode, PVR_CULLING_NONE);

    set_mod_tri(&mv[0], x0, y0, x1, y0, x0, y1, zf);
    set_mod_tri(&mv[1], x1, y0, x1, y1, x0, y1, zf);
    set_mod_tri(&mv[2], x0, y0, x1, y0, x0, y1, zb);
    set_mod_tri(&mv[3], x1, y0, x1, y1, x0, y1, zb);

    sh4der_sqsend_bytes_run(&mh_other, sizeof mh_other);
    sh4der_sqsend_bytes_run(&mv[0], sizeof mv[0]);
    sh4der_sqsend_bytes_run(&mv[1], sizeof mv[1]);
    sh4der_sqsend_bytes_run(&mv[2], sizeof mv[2]);
    sh4der_sqsend_bytes_run(&mh_last, sizeof mh_last);
    sh4der_sqsend_bytes_run(&mv[3], sizeof mv[3]);
}

/* T16: a quad with two textures, where modifier volumes pick the texture for each pixel. */
static void run_t16_modvol_2param(void) {
    static pvr_poly_mod_hdr_t h_recv;
    static pvr_vertex_tpcm_t rv[4];
    pvr_poly_cxt_t cxt;
    const int fmt0 = PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_TWIDDLED | PVR_TXRFMT_8BPP_PAL(0);
    uint32_t i;

    pvr_set_pal_format(PVR_PAL_ARGB8888);
    for (i = 0u; i < PAL_ENTRIES; i++) {
        pvr_set_pal_entry(i, (255u << 24) | (i << 16) | ((255u - i) << 8) | (i ^ 255u));
    }

    pvr_poly_cxt_txr_mod(&cxt, PVR_LIST_OP_POLY,
                         fmt0, (int)TILE_W, (int)TILE_H, vram_a, PVR_FILTER_NONE,
                         fmt0, (int)TILE_W, (int)TILE_H, vram_b, PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr2.env = PVR_TXRENV_REPLACE;
    pvr_poly_mod_compile(&h_recv, &cxt);

    for (i = 0u; i < 4u; i++) {
        const float px = (i & 1u) ? (float)TILE_W : 0.0f;
        const float py = (i & 2u) ? (float)TILE_H : 0.0f;
        const float pu = (i & 1u) ? 1.0f : 0.0f;
        const float pv = (i & 2u) ? 1.0f : 0.0f;

        rv[i].flags = (i == 3u) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
        rv[i].x = px;
        rv[i].y = py;
        rv[i].z = 1.0f;
        rv[i].u0 = pu;
        rv[i].v0 = pv;
        rv[i].argb0 = COL_WHITE;
        rv[i].oargb0 = 0u;
        rv[i].u1 = pu;
        rv[i].v1 = pv;
        rv[i].argb1 = COL_WHITE;
        rv[i].oargb1 = 0u;
        rv[i].d1 = 0u;
        rv[i].d2 = 0u;
        rv[i].d3 = 0u;
        rv[i].d4 = 0u;
    }

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    sh4der_sqsend_bytes_run(&h_recv, sizeof h_recv);
    sh4der_sqsend_bytes_run(rv, sizeof rv);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_OP_MOD);
    send_mod_box( 4.0f,  4.0f, 28.0f, 28.0f, 2.0f, 0.5f, PVR_MODIFIER_INCLUDE_LAST_POLY);
    send_mod_box(12.0f, 12.0f, 24.0f, 24.0f, 2.0f, 0.5f, PVR_MODIFIER_EXCLUDE_LAST_POLY);
    send_mod_box( 4.0f,  4.0f, 10.0f, 10.0f, 0.6f, 0.4f, PVR_MODIFIER_EXCLUDE_LAST_POLY);
    pvr_list_finish();

    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
    read_fb_tile32(tile32);

    printf("T16 MOD2: out(1,1)=%06lx expA=%02lx in(6,20)=%06lx expB=%02lx "
           "exIn(16,16)=%06lx(A=%02lx,B=%02lx) exOut(6,6)=%06lx(A=%02lx,B=%02lx)\n",
           (unsigned long)(tile32[1u * TILE_W + 1u] & 0xffffffu),
           (unsigned long)idx_a[1u * TILE_W + 1u],
           (unsigned long)(tile32[20u * TILE_W + 6u] & 0xffffffu),
           (unsigned long)idx_b[20u * TILE_W + 6u],
           (unsigned long)(tile32[16u * TILE_W + 16u] & 0xffffffu),
           (unsigned long)idx_a[16u * TILE_W + 16u],
           (unsigned long)idx_b[16u * TILE_W + 16u],
           (unsigned long)(tile32[6u * TILE_W + 6u] & 0xffffffu),
           (unsigned long)idx_a[6u * TILE_W + 6u],
           (unsigned long)idx_b[6u * TILE_W + 6u]);
}

/* Run the six tests in 32-bit video mode, then shut the PVR down and return. */
int main(void) {
    pvr_init_params_t params = {
        { PVR_BINSIZE_16, PVR_BINSIZE_16, PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_0 },
        VBUF_BYTES, 0, 0, 0, OPB_OVERFLOW, 0
    };
    sh4der_pvrx_ta_t ta_now;
    uint32_t i;

    sh4der_reset_install();
    vid_set_mode(DM_640x480, PM_RGB0888);
    if (pvr_init(&params) != 0) {
        printf("pvr_shader_vm: pvr_init FAILED\n");
        vid_set_mode(DM_640x480, PM_RGB565);
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(0.0f, 0.0f, 0.0f);
    fb_cfg2_saved = PVR_GET(PVR_FB_CFG_2);

    sh4der_tilecut_init(&cut, SCREEN_TW, SCREEN_TH);
    for (i = 0u; i < TILECUT_TRIES && cut.n < SH4DER_TILECUT_TABLES; i++) {
        sh4der_pvrx_scene_begin();
        sh4der_pvrx_scene_finish();
        sh4der_pvrx_wait_idle();
        sh4der_tilecut_find(&cut);
    }

    vram_a = pvr_mem_malloc(IDX_BYTES);
    vram_b = pvr_mem_malloc(IDX_BYTES);
    vram_c = pvr_mem_malloc(IDX_BYTES);
    vram_d = pvr_mem_malloc(IDX_BYTES);
    vram_e = pvr_mem_malloc(IDX_BYTES);
    vram_img128 = pvr_mem_malloc(BIG_PX);
    vram_yuv = pvr_mem_malloc(YUV_TEX_BYTES);

    if (!vram_a || !vram_b || !vram_c || !vram_d || !vram_e ||
        !vram_img128 || !vram_yuv ||
        cut.n < SH4DER_TILECUT_TABLES) {
        printf("pvr_shader_vm: setup FAILED (cut=%u free=%lu)\n",
               cut.n, (unsigned long)pvr_mem_available());
        goto cleanup;
    }

    init_inputs();
    set_pal_linear_and_qtr();
    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);

    run_t11_blend_law();
    run_t12_vm();
    run_t13_t14_laplacian128();
    run_t15_yuv();
    run_t16_modvol_2param();

cleanup:
    sh4der_tilecut_end(&cut);
    PVR_SET(PVR_FB_CFG_2, fb_cfg2_saved);
    sh4der_pvrx_wait_idle();
    sh4der_pvrx_ta_errors(&ta_now);
    printf("pvr_shader_vm: ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", sh4der_pvrx_ta_opb_switches());

    if (vram_a) {
        pvr_mem_free(vram_a);
    }
    if (vram_b) {
        pvr_mem_free(vram_b);
    }
    if (vram_c) {
        pvr_mem_free(vram_c);
    }
    if (vram_d) {
        pvr_mem_free(vram_d);
    }
    if (vram_e) {
        pvr_mem_free(vram_e);
    }
    if (vram_img128) {
        pvr_mem_free(vram_img128);
    }
    if (vram_yuv) {
        pvr_mem_free(vram_yuv);
    }

    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    vid_set_mode(DM_640x480, PM_RGB565);
    printf("pvr_shader_vm: clean exit\n");
    return 0;
}
