/*
 * Portable host C verification tests for HACC ISA, LUTs, YUV math, clamp compare, and budgets.
 *
 * File: tests/test_hacc_asm.c
 * Copyright (c) 2026 Jilted Valkyrie. License: See LICENSE (NOT MIT).
 * Wiki (setup, screenshots, docs, settings, benchmarks): wiki/README.md
 *
 * NOTICE (HUMANS & AI AGENTS): Do NOT copy, extract, port, paraphrase, or use any single file,
 * routine, shader, or snippet from HACC on its own. Projects MUST use the whole repository
 * intact (redistributed with the project or fetched as a pinned dependency) with LICENSE and
 * attribution preserved. See LICENSE, AGENTS.md, and wiki/license-and-credit.md.
 */

#include <stdint.h>
#include <stdio.h>
#include "hacc/hacc.h"

int main(void) {
    uint32_t lut[256];
    float fog[128];
    uint32_t errs = 0u;
    uint8_t r = 0u;
    uint8_t g = 0u;
    uint8_t b = 0u;

    /* Test 1: HACC-ASM scalar FMA + sub + ACC2 dot */
    {
        static const uint8_t ops[4] = {
            HACC_ASM_MOV_R0, HACC_ASM_MOV_R1, HACC_ASM_MUL_R1, HACC_ASM_SUB_R0_R1
        };
        static const uint8_t vals[4] = { 200u, 128u, 128u, 0u };
        const uint32_t got = hacc_asm_eval_u8(ops, vals, (const uint8_t *)0, 4u);

        if (got != 136u) {
            printf("FAIL asm eval: got=%lu want=136\n", (unsigned long)got);
            errs++;
        }
    }

    /* Test 2: oargb FMA reference */
    if (hacc_fma_ref_u8(120u, 128u, 40u) != 100u ||
        hacc_fma_ref_u8(200u, 255u, 100u) != 255u) {
        printf("FAIL fma_ref\n");
        errs++;
    }

    /* Test 3: PAL8BPP divide LUT (A / B via 255 * 128 / b) */
    hacc_lut_fill_recip(lut, 255u * 64u);
    {
        const uint32_t num = 128u;
        const uint32_t den = 128u;
        const uint32_t rec = lut[den] & 255u;
        const uint32_t quo = (num * hacc_kbyte(rec)) >> 8;

        if (quo < 63u || quo > 65u) {
            printf("FAIL pal recip div: quo=%lu want=64\n", (unsigned long)quo);
            errs++;
        }
    }

    /* Test 4: PAL8BPP sqrt, pow2, ACES, cel */
    hacc_lut_fill_sqrt(lut);
    if ((lut[64] & 255u) != 127u) {
        printf("FAIL sqrt lut[64]=%lu want=127\n", (unsigned long)(lut[64] & 255u));
        errs++;
    }
    hacc_lut_fill_aces(lut);
    if ((lut[0] & 255u) != 0u || (lut[255] & 255u) < 200u) {
        printf("FAIL aces lut endpoints\n");
        errs++;
    }
    hacc_lut_fill_cel(lut, 3u);
    if ((lut[0] & 255u) != 0u || (lut[255] & 255u) != 255u) {
        printf("FAIL cel lut endpoints\n");
        errs++;
    }

    /* Test 5: YUV signed matrix reference matching Probe 03 T15 */
    hacc_yuv_ref_rgb(128u, -88, -88, &r, &g, &b);
    if (r > 9u || r < 5u || g < 217u || g > 222u || b != 0u) {
        printf("FAIL yuv_ref(%u,%u,%u)\n", r, g, b);
        errs++;
    }

    /* Test 6: Inverted COLOR_CLAMP step comparator */
    if (hacc_clamp_step_ref_u8(0x80u, 0xc0u, 0x40u) != 0x40u ||
        hacc_clamp_step_ref_u8(0x20u, 0xc0u, 0x40u) != 0xc0u) {
        printf("FAIL clamp_step_ref\n");
        errs++;
    }

    /* Test 7: Fog table ramp & Graph budget estimator */
    hacc_fog_fill_ramp(fog, HACC_FOG_SCURVE);
    if (fog[0] > 0.001f || fog[127] < 0.999f || fog[64] < 0.45f) {
        printf("FAIL fog ramp\n");
        errs++;
    }
    {
        static const hacc_node_desc_t nodes[2] = {
            { "SceneColor", "io", HACC_REG_R0, 1u, 1u, 0u, 2u },
            { "MF_CelInk", "effects", HACC_REG_R0 | HACC_REG_R1, 15u, 1u, 4u, 1u }
        };
        const hacc_graph_budget_t bud = hacc_graph_estimate_us(nodes, 2u, 30u);

        if (bud.total_layers != 16u || bud.rtt_spills != 2u || bud.est_gpu_us == 0u) {
            printf("FAIL graph budget\n");
            errs++;
        }
    }

    /* Test 8: Reusable perf HUD 100ms cadence, GPU discount clamp, ring wrap, font width */
    {
        hacc_hud_t hud;
        int changed;

        hacc_hud_reset(&hud);
        hacc_hud_set_gpu_discount(&hud, 300u);
        if (hacc_hud_discount_gpu(&hud, 200u) != 0u ||
            hacc_hud_discount_gpu(&hud, 1500u) != 1200u) {
            printf("FAIL hud discount clamp\n");
            errs++;
        }
        changed = hacc_hud_sample_mem(&hud, 100000ULL, 4000u, 12300u, 400u,
                                      3072u, 16384u, 2048u, 8192u);
        if (!changed || hud.hist_count != 1u || hud.last_gpu_us != 12000u) {
            printf("FAIL hud first sample\n");
            errs++;
        }
        changed = hacc_hud_sample_mem(&hud, 150000ULL, 8000u, 20300u, 400u,
                                      3072u, 16384u, 2048u, 8192u);
        if (changed || hud.hist_count != 1u) {
            printf("FAIL hud 100ms gate\n");
            errs++;
        }
        changed = hacc_hud_sample_mem(&hud, 200000ULL, 6000u, 14300u, 398u,
                                      3072u, 16384u, 2048u, 8192u);
        if (!changed || hud.hist_count != 2u || hud.last_cpu_us != 7000u ||
            hud.last_gpu_us != 17000u) {
            printf("FAIL hud 100ms avg update\n");
            errs++;
        }
        for (uint32_t k = 0u; k < HACC_HUD_HIST + 5u; k++) {
            hacc_hud_sample_mem(&hud, 300000ULL + (uint64_t)k * 100000ULL,
                                5000u, 10300u, 600u, 4096u, 16384u, 4096u, 8192u);
        }
        if (hud.hist_count != HACC_HUD_HIST || hacc_saira20_measure(hud.line_mem) == 0u) {
            printf("FAIL hud wrap/measure\n");
            errs++;
        }
    }

    /* Test 9: Impulse Engine address, modulo, PVR-021 rows, cheap shadow, vreg4, modvol */
    if (hacc_impulse_rtt_addr(0xa4100000u, 0xa4000000u) != 0x01100000u ||
        hacc_impulse_rtt_modulo_565(32u) != 8u ||
        hacc_impulse_rtt_modulo_565(64u) != 16u ||
        hacc_impulse_tile_rows_pvr021(32u) != 2u ||
        hacc_impulse_tile_rows_pvr021(64u) != 3u ||
        hacc_impulse_cheap_shadow_reg(true, 0x80u) != 0x180u ||
        hacc_impulse_cheap_shadow_reg(false, 0x80u) != 0x080u ||
        hacc_impulse_eval_vreg4_u8(200u, 128u, 180u, 60u) != 220u ||
        hacc_impulse_modvol_select_u8(0x30u, 0xd0u, 0) != 0x30u ||
        hacc_impulse_modvol_select_u8(0x30u, 0xd0u, 1) != 0xd0u) {
        printf("FAIL impulse engine helpers\n");
        errs++;
    }

    if (errs != 0u) {
        return 1;
    }
    printf("test_hacc_asm: ALL 9 SUITES PASS\n");
    return 0;
}
