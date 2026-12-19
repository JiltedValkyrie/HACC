/*
 * Portable host C verification tests for HACC ISA, LUTs, YUV math, clamp compare, and budgets.
 *
 * File: tests/test_hacc_asm.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <stdint.h>
#include <stdio.h>
#include "hacc/hacc.h"
#include "hacc/hybrid/cel_shade_vtx.h"
#include "hacc/hybrid/cloud_lobe_vtx.h"
#include "hacc/hybrid/outline_extrude.h"
#include "hacc/math/chip_model.h"

/* Largest program the text tests run through the CPU reference. */
#define TEST_ASM_MAX HACC_ASM_PROG_MAX

/* Length of the statement that the too-long program repeats. */
#define TEST_ASM_FILL_LEN 7u

/* One piece of bad text and the error the parser must report for it. */
typedef struct test_asm_bad {
    const char *text;
    uint8_t     code;
    uint32_t    line;
    uint32_t    col;
} test_asm_bad_t;

/*
 * Run a program through hacc_asm_eval_u8. A texture is a pointer to one 8-bit texel, a
 * colour or scale is the low byte of argb, and the offset is the low byte of oargb.
 */
static uint32_t test_asm_run(const hacc_asm_insn_t *prog, uint32_t count) {
    uint8_t ops[TEST_ASM_MAX];
    uint8_t vals[TEST_ASM_MAX];
    uint8_t scales[TEST_ASM_MAX];
    uint8_t biases[TEST_ASM_MAX];
    uint32_t k;

    for (k = 0u; k < count; k++) {
        ops[k] = prog[k].op;
        if (prog[k].tex) {
            vals[k] = *(const uint8_t *)prog[k].tex;
        } else {
            vals[k] = (uint8_t)(prog[k].argb & 255u);
        }
        scales[k] = (uint8_t)(prog[k].argb & 255u);
        biases[k] = (uint8_t)(prog[k].oargb & 255u);
    }
    return hacc_asm_eval_u8(ops, vals, scales, biases, count);
}

static int test_asm_same_insn(const hacc_asm_insn_t *a, const hacc_asm_insn_t *b) {
    return a->op == b->op &&
           a->tex == b->tex &&
           a->fmt == b->fmt &&
           a->argb == b->argb &&
           a->oargb == b->oargb;
}

/* Compare a parsed program with the same program built from the HACC_ASM_ macros. */
static uint32_t test_asm_match(const char *name,
                               int parsed_ok,
                               const hacc_asm_prog_t *got,
                               const hacc_asm_insn_t *want,
                               uint32_t want_count,
                               uint32_t want_r0) {
    uint32_t got_r0;
    uint32_t ref_r0;
    uint32_t k;

    if (!parsed_ok) {
        printf("FAIL asm text %s: %lu:%lu: %s\n", name, (unsigned long)got->err.line,
               (unsigned long)got->err.col, got->err.msg);
        return 1u;
    }
    if (got->count != want_count) {
        printf("FAIL asm text %s: count=%lu want=%lu\n", name,
               (unsigned long)got->count, (unsigned long)want_count);
        return 1u;
    }
    for (k = 0u; k < want_count; k++) {
        if (!test_asm_same_insn(&got->insn[k], &want[k])) {
            printf("FAIL asm text %s: instruction %lu differs\n", name, (unsigned long)k);
            return 1u;
        }
    }
    got_r0 = test_asm_run(got->insn, got->count);
    ref_r0 = test_asm_run(want, want_count);
    if (got_r0 != ref_r0 || got_r0 != want_r0) {
        printf("FAIL asm text %s: r0=%lu macros=%lu want=%lu\n", name,
               (unsigned long)got_r0, (unsigned long)ref_r0, (unsigned long)want_r0);
        return 1u;
    }
    return 0u;
}

/* Parse bad text and check the error code, line and column. */
static uint32_t test_asm_rejects(const test_asm_bad_t *bad) {
    static uint8_t texel = 0u;
    hacc_asm_prog_t prog;
    const int ok = hacc_asm(bad->text, &prog,
                            HACC_ASM_IN_TEX(&texel, 0u), HACC_ASM_IN_C(0x80u),
                            HACC_ASM_IN_O(0x10u));

    if (ok || prog.count != 0u || prog.err.code != bad->code ||
        prog.err.line != bad->line || prog.err.col != bad->col) {
        printf("FAIL asm text reject \"%s\": ok=%d code=%u at %lu:%lu, want code=%u at %lu:%lu\n",
               bad->text ? bad->text : "(null)", ok, (unsigned)prog.err.code,
               (unsigned long)prog.err.line, (unsigned long)prog.err.col,
               (unsigned)bad->code, (unsigned long)bad->line, (unsigned long)bad->col);
        return 1u;
    }
    return 0u;
}

/* Text programs must give the same instructions and the same result as the macros. */
static uint32_t test_asm_text_programs(void) {
    static uint8_t tex_a = 200u;
    static uint8_t tex_b = 128u;
    static uint8_t tex_r2 = 180u;
    static uint8_t tex_r3 = 60u;
    const uint32_t fmt_a = HACC_ASM_FMT_RGB565;
    const uint32_t fmt_pal0 = HACC_ASM_FMT_PAL8BPP;
    const uint32_t fmt_pal2 = HACC_ASM_FMT_PAL8BPP | (2u << HACC_ASM_FMT_BANK_SHIFT);
    hacc_asm_prog_t prog;
    uint32_t errs = 0u;
    int ok;

    {
        const hacc_asm_insn_t want[4] = {
            HACC_ASM_TEX(HACC_ASM_MOV_R0, &tex_a, fmt_a),
            HACC_ASM_FMA(&tex_a, fmt_a, 0xff808080u, 0x00000028u),
            HACC_ASM_TEX(HACC_ASM_MOV_R1, &tex_b, fmt_pal0),
            HACC_ASM_OP(HACC_ASM_MUL_R0_R1)
        };

        ok = hacc_asm("mov.r0    %r0, %1;"
                      "fma.r0    %r0, %1, %2, %3;"
                      "lut.pal8  %r1, %4, bank0;"
                      "mul.r0.r1 %0, %r0, %r1;",
                      &prog,
                      HACC_ASM_IN_TEX(&tex_a, fmt_a), HACC_ASM_IN_C(0xff808080u),
                      HACC_ASM_IN_O(0x00000028u), HACC_ASM_IN_TEX(&tex_b, 0u));
        errs += test_asm_match("fma+lut", ok, &prog, want, 4u, 70u);
    }
    {
        const hacc_asm_insn_t want[7] = {
            HACC_ASM_COL(HACC_ASM_MOV_R0, 200u),
            HACC_ASM_COL(HACC_ASM_MUL_R0, 128u),
            HACC_ASM_TEX(HACC_ASM_MOV_R1, &tex_r2, fmt_a),
            HACC_ASM_OP(HACC_ASM_INV_R1),
            HACC_ASM_TEX(HACC_ASM_ADD_R1, &tex_r3, fmt_a),
            HACC_ASM_OP(HACC_ASM_INV_R1),
            HACC_ASM_OP(HACC_ASM_ADD_R0_R1)
        };

        ok = hacc_asm("mov.r0    %r0, %1;\n"
                      "mul.r0    %r0, %2;\n"
                      "mov.r1    %r1, %3;\n"
                      "inv.r1    %r1;\n"
                      "add.r1    %r1, %4;\n"
                      "inv.r1    %r1;\n"
                      "add.r0.r1 %0, %r0, %r1;\n",
                      &prog,
                      HACC_ASM_IN_C(200u), HACC_ASM_IN_C(128u),
                      HACC_ASM_IN_TEX(&tex_r2, fmt_a), HACC_ASM_IN_TEX(&tex_r3, fmt_a));
        errs += test_asm_match("six-register", ok, &prog, want, 7u, 220u);
    }
    {
        const hacc_asm_insn_t want[10] = {
            HACC_ASM_TEX(HACC_ASM_MOV_R0, &tex_b, fmt_pal2),
            HACC_ASM_TEX(HACC_ASM_ADD_R0, &tex_r3, fmt_a),
            HACC_ASM_COL(HACC_ASM_SUB_R0, 0x40u),
            HACC_ASM_OP(HACC_ASM_INV_R0),
            HACC_ASM_OP(HACC_ASM_SHL1_R0),
            HACC_ASM_COL(HACC_ASM_MOV_R1, 48u),
            HACC_ASM_TEX(HACC_ASM_MUL_R1, &tex_a, fmt_a),
            HACC_ASM_OP(HACC_ASM_SUB_R0_R1),
            HACC_ASM_TEX(HACC_ASM_MUL_R0, &tex_b, fmt_pal2),
            HACC_ASM_OP(HACC_ASM_ADD_R0_R1)
        };

        ok = hacc_asm("lut.pal8 %0, %1, bank2;"
                      "add.r0 %2;"
                      "sub.r0 0x40;"
                      "inv.r0;"
                      "shl1.r0;"
                      "mov.r1 48;"
                      "mul.r1 %3;"
                      "sub.r0.r1;"
                      "div.pal8 %0, %r0, %4;"
                      "add.r0.r1;",
                      &prog,
                      HACC_ASM_IN_TEX(&tex_b, 0u), HACC_ASM_IN_TEX(&tex_r3, fmt_a),
                      HACC_ASM_IN_TEX(&tex_a, fmt_a), HACC_ASM_IN_TEX(&tex_b, fmt_pal2));
        errs += test_asm_match("short forms", ok, &prog, want, 10u, 146u);
    }
    return errs;
}

/* Bad text must be refused with the line and column of the mistake. */
static uint32_t test_asm_text_errors(void) {
    static const test_asm_bad_t bad[] = {
        { (const char *)0,                    HACC_ASM_ERR_NULL,          1u, 1u  },
        { "mov.r0 %r0, %1;\nbogus.r0 %1;",    HACC_ASM_ERR_MNEMONIC,      2u, 1u  },
        { "mov.r0 %1;\n  kick.vreg %r3;",     HACC_ASM_ERR_UNSUPPORTED,   2u, 3u  },
        { "mov.r0 $1;",                       HACC_ASM_ERR_OPERAND,       1u, 8u  },
        { "mov.r0 %r0 %1;",                   HACC_ASM_ERR_OPERAND,       1u, 12u },
        { "mov.r0 99999999999;",              HACC_ASM_ERR_OPERAND,       1u, 8u  },
        { "inv.r0 %r0, %1;",                  HACC_ASM_ERR_OPERAND_COUNT, 1u, 1u  },
        { "fma.r0 %1, %2;",                   HACC_ASM_ERR_OPERAND_COUNT, 1u, 1u  },
        { "mov.r0 %r0, %1, %2, %3, %1;",      HACC_ASM_ERR_OPERAND_COUNT, 1u, 25u },
        { "fma.r0 %r0, %2, %2, %3;",          HACC_ASM_ERR_OPERAND_KIND,  1u, 13u },
        { "fma.r0 %r0, %1, %2, %2;",          HACC_ASM_ERR_OPERAND_KIND,  1u, 21u },
        { "mov.r0 %r0, %0;",                  HACC_ASM_ERR_OPERAND_KIND,  1u, 13u },
        { "mov.r0 %r0, %4;",                  HACC_ASM_ERR_ARG_INDEX,     1u, 13u },
        { "mov.r0 %r1, %1;",                  HACC_ASM_ERR_REGISTER,      1u, 8u  },
        { "mov.r1 %r2, %1;",                  HACC_ASM_ERR_REGISTER,      1u, 8u  },
        { "lut.pal8 %r1, %1, bank7;",         HACC_ASM_ERR_BANK,          1u, 19u },
        { "lut.pal8 %r1, %1, %2;",            HACC_ASM_ERR_BANK,          1u, 19u },
        { "mov.r0 %1",                        HACC_ASM_ERR_SEMICOLON,     1u, 10u }
    };
    static const char fill[TEST_ASM_FILL_LEN + 1u] = "inv.r0;";
    char too_long[(HACC_ASM_PROG_MAX + 1u) * TEST_ASM_FILL_LEN + 1u];
    const uint32_t too_long_len = (HACC_ASM_PROG_MAX + 1u) * TEST_ASM_FILL_LEN;
    test_asm_bad_t overflow;
    uint32_t errs = 0u;
    uint32_t k;

    for (k = 0u; k < sizeof(bad) / sizeof(bad[0]); k++) {
        errs += test_asm_rejects(&bad[k]);
    }
    for (k = 0u; k < too_long_len; k++) {
        too_long[k] = fill[k % TEST_ASM_FILL_LEN];
    }
    too_long[too_long_len] = '\0';
    overflow.text = too_long;
    overflow.code = HACC_ASM_ERR_TOO_LONG;
    overflow.line = 1u;
    overflow.col = HACC_ASM_PROG_MAX * TEST_ASM_FILL_LEN + 1u;
    errs += test_asm_rejects(&overflow);
    return errs;
}

/* Test 1: HACC-ASM scalar FMA + sub + ACC2 dot */
static uint32_t test_asm_eval(void) {
    uint32_t errs = 0u;

    {
        static const uint8_t ops[4] = {
            HACC_ASM_MOV_R0, HACC_ASM_MOV_R1, HACC_ASM_MUL_R1, HACC_ASM_SUB_R0_R1
        };
        static const uint8_t vals[4] = { 200u, 128u, 128u, 0u };
        const uint32_t got = hacc_asm_eval_u8(ops, vals, (const uint8_t *)0,
                                              (const uint8_t *)0, 4u);

        if (got != 136u) {
            printf("FAIL asm eval: got=%lu want=136\n", (unsigned long)got);
            errs++;
        }
    }
    return errs;
}

/* Test 2: oargb FMA reference, and the same law in the HACC-ASM evaluator */
static uint32_t test_fma(void) {
    uint32_t errs = 0u;

    if (hacc_fma_ref_u8(120u, 128u, 40u) != 100u ||
        hacc_fma_ref_u8(200u, 255u, 100u) != 255u) {
        printf("FAIL fma_ref\n");
        errs++;
    }
    {
        static const uint8_t ops[1] = { HACC_ASM_FMA_OFF };
        static const uint8_t texel[1] = { 120u };
        static const uint8_t half[1] = { 128u };
        static const uint8_t full[1] = { 255u };
        static const uint8_t bias[1] = { 40u };
        const uint32_t scaled = hacc_asm_eval_u8(ops, texel, half, bias, 1u);
        const uint32_t unscaled = hacc_asm_eval_u8(ops, texel, full, bias, 1u);
        const uint32_t no_scales = hacc_asm_eval_u8(ops, texel, (const uint8_t *)0, bias, 1u);

        if (scaled != hacc_fma_ref_u8(120u, 128u, 40u) || scaled != 100u ||
            unscaled != 160u || no_scales != 160u) {
            printf("FAIL asm eval fma: scaled=%lu want=100 unscaled=%lu none=%lu want=160\n",
                   (unsigned long)scaled, (unsigned long)unscaled,
                   (unsigned long)no_scales);
            errs++;
        }
    }
    return errs;
}

/* Test 3: PAL8BPP divide LUT (A / B via 255 * 128 / b) */
static uint32_t test_pal_recip(void) {
    uint32_t lut[256];
    uint32_t errs = 0u;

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
    return errs;
}

/* Test 4: PAL8BPP sqrt, pow2, ACES, cel */
static uint32_t test_pal_curves(void) {
    uint32_t lut[256];
    uint32_t errs = 0u;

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
    return errs;
}

/* Test 5: YUV signed matrix reference matching Probe 03 T15 */
static uint32_t test_yuv(void) {
    uint8_t r = 0u;
    uint8_t g = 0u;
    uint8_t b = 0u;
    uint32_t errs = 0u;

    hacc_yuv_ref_rgb(128u, -88, -88, &r, &g, &b);
    if (r > 9u || r < 5u || g < 217u || g > 222u || b != 0u) {
        printf("FAIL yuv_ref(%u,%u,%u)\n", r, g, b);
        errs++;
    }
    return errs;
}

/* Test 6: Inverted COLOR_CLAMP step comparator */
static uint32_t test_clamp_step(void) {
    uint32_t errs = 0u;

    if (hacc_clamp_step_ref_u8(0x80u, 0xc0u, 0x40u) != 0x40u ||
        hacc_clamp_step_ref_u8(0x20u, 0xc0u, 0x40u) != 0xc0u) {
        printf("FAIL clamp_step_ref\n");
        errs++;
    }
    return errs;
}

/* Test 7: Fog table ramp & Graph budget estimator */
static uint32_t test_fog_and_budget(void) {
    float fog[128];
    uint32_t errs = 0u;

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
    return errs;
}

/* Test 8: Reusable perf HUD 100ms cadence, GPU discount clamp, ring wrap, font width */
static uint32_t test_perf_hud(void) {
    uint32_t errs = 0u;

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
    return errs;
}

/* Test 9: Impulse Engine address, modulo, PVR-021 rows, cheap shadow, vreg4, modvol */
static uint32_t test_impulse(void) {
    uint32_t errs = 0u;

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
    return errs;
}

/* Test 10: Toon cel_shade, cel_outline extrude, and seamless billow cloud noise */
static uint32_t test_toon_and_cloud(void) {
    uint32_t errs = 0u;

    {
        const hacc_cel_palette_t pal = {
            0x00506090u, 0x00b0b8d0u, 0x00fff6e0u, 0x00403018u, 0.1f, 0.55f, 0.25f
        };
        const uint32_t cs = hacc_cel_shade_rgb(&pal, -0.5f, 0.8f, 0x00f0e8d0u);
        const uint32_t cm = hacc_cel_shade_rgb(&pal, 0.3f, 0.8f, 0x00f0e8d0u);
        const uint32_t cl = hacc_cel_shade_rgb(&pal, 0.8f, 0.8f, 0x00f0e8d0u);
        const uint32_t cr = hacc_cel_shade_rgb(&pal, 0.8f, 0.1f, 0x00f0e8d0u);
        const float p0[3] = { 1.0f, 2.0f, 3.0f };
        const float n0[3] = { 0.0f, 1.0f, 0.0f };
        float pe[3];
        uint16_t billow[32u * 32u];
        uint16_t mn = 0xffffu;
        uint16_t mx = 0u;

        hacc_outline_extrude_vtx(p0, n0, 0.5f, pe);
        hacc_fx_vol_cloud_fill_billow(billow, 32u);
        for (uint32_t i = 0u; i < 32u * 32u; i++) {
            if (billow[i] < mn) {
                mn = billow[i];
            }
            if (billow[i] > mx) {
                mx = billow[i];
            }
        }
        if (cs == cm || cm == cl || cr == cl ||
            pe[1] < 2.49f || pe[1] > 2.51f ||
            mn >= mx) {
            printf("FAIL cel/outline/billow\n");
            errs++;
        }
        {
            const hacc_cloud_ramp_t ramp = {
                0x00587cc2u, 0x0088ace0u, 0x00eef3fcu, 0x00fffdf0u, 0x0094caffu, 0.28f
            };
            const uint32_t c_belly = hacc_fx_vol_cloud_shade_lobe_vtx(&ramp, -0.8f, 0.0f,
                                                                      0.0f, 0.0f);
            const uint32_t c_mid = hacc_fx_vol_cloud_shade_lobe_vtx(&ramp, -0.2f, 0.4f,
                                                                    0.0f, 0.0f);
            const uint32_t c_sun = hacc_fx_vol_cloud_shade_lobe_vtx(&ramp, 0.9f, 1.0f,
                                                                    0.5f, 0.0f);
            const uint32_t c_norim = hacc_fx_vol_cloud_shade_lobe_vtx(&ramp, 0.2f, 0.5f,
                                                                      0.0f, 0.0f);
            const uint32_t c_rim = hacc_fx_vol_cloud_shade_lobe_vtx(&ramp, 0.2f, 0.5f,
                                                                    0.8f, 0.0f);
            const uint32_t c_fog = hacc_fx_vol_cloud_shade_lobe_vtx(&ramp, -0.8f, 0.0f,
                                                                    0.0f, 0.5f);
            const uint32_t br = (c_belly >> 16) & 255u;
            const uint32_t bg = (c_belly >> 8) & 255u;
            const uint32_t bb = c_belly & 255u;
            const uint32_t mr = (c_mid >> 16) & 255u;
            const uint32_t mg = (c_mid >> 8) & 255u;
            const uint32_t mb = c_mid & 255u;
            const uint32_t sr = (c_sun >> 16) & 255u;
            const uint32_t sg = (c_sun >> 8) & 255u;
            const uint32_t sb = c_sun & 255u;
            const uint32_t nr_sum = ((c_norim >> 16) & 255u) + ((c_norim >> 8) & 255u) +
                                    (c_norim & 255u);
            const uint32_t rm_sum = ((c_rim >> 16) & 255u) + ((c_rim >> 8) & 255u) +
                                    (c_rim & 255u);
            const uint32_t fr = (c_fog >> 16) & 255u;
            const uint32_t fgr = (ramp.col_fog >> 16) & 255u;

            if ((c_belly >> 24) != 0xffu || (c_mid >> 24) != 0xffu ||
                (c_sun >> 24) != 0xffu ||
                !(sr > mr && mr > br) ||
                !(sg > mg && mg > bg) ||
                !(sb > mb && mb > bb) ||
                !(rm_sum > nr_sum) ||
                !((fr > br && fr <= fgr) || (fr < br && fr >= fgr))) {
                printf("FAIL cloud lobe ramp\n");
                errs++;
            }
        }
        {
            uint8_t dens[8u * 8u * 4u];
            uint16_t slice[8u * 8u];
            uint32_t border_nz = 0u;
            uint32_t inner_nz = 0u;
            uint32_t px_nz = 0u;
            uint32_t iz;
            uint32_t iy;
            uint32_t ix;

            hacc_fx_vol_cloud_bake_dens3d(dens, 8u, 8u, 4u);
            hacc_fx_vol_cloud_bake_slice_argb4444(dens, 8u, 8u, 4u, 1u,
                                                  -0.55f, 0.62f, -0.56f, slice);
            for (iz = 0u; iz < 4u; iz++) {
                for (ix = 0u; ix < 8u; ix++) {
                    if (dens[(iz * 8u + 0u) * 8u + ix] != 0u ||
                        dens[(iz * 8u + 7u) * 8u + ix] != 0u) {
                        border_nz++;
                    }
                }
            }
            for (ix = 0u; ix < 8u; ix++) {
                if (slice[0u * 8u + ix] != 0x0000u || slice[7u * 8u + ix] != 0x0000u) {
                    border_nz++;
                }
            }
            for (iy = 1u; iy < 7u; iy++) {
                for (ix = 0u; ix < 8u; ix++) {
                    if (dens[(1u * 8u + iy) * 8u + ix] != 0u) {
                        inner_nz++;
                    }
                    if ((slice[iy * 8u + ix] >> 12) != 0u &&
                        (slice[iy * 8u + ix] & 0x0fffu) != 0u) {
                        px_nz++;
                    }
                }
            }
            if (border_nz != 0u || inner_nz == 0u || px_nz == 0u) {
                printf("FAIL vol cloud 3d bake (b=%lu i=%lu p=%lu)\n",
                       (unsigned long)border_nz,
                       (unsigned long)inner_nz,
                       (unsigned long)px_nz);
                errs++;
            }
        }
    }
    return errs;
}

/* Frames fed to the HUD before and after the scene changes. */
#define TEST_HUD_OLD_CPU_US 9000u
#define TEST_HUD_NEW_CPU_US 5000u
#define TEST_HUD_OLD_GPU_US 30300u
#define TEST_HUD_NEW_GPU_US 10300u
#define TEST_HUD_DISCOUNT_US 300u

/* Defined in test_hacc_dc_stub.c, which is built as if for the Dreamcast. */
uint32_t test_thermal_end(void);

/*
 * After hacc_hud_restart_average the frames of the old scene are dropped, the next frame
 * updates the display by itself, and the figure shown uses only new frames.
 */
static uint32_t test_hud_restart_average(void) {
    hacc_hud_t hud;
    uint32_t errs = 0u;

    hacc_hud_reset(&hud);
    hacc_hud_set_gpu_discount(&hud, TEST_HUD_DISCOUNT_US);
    hacc_hud_sample_mem(&hud, 100000ULL, TEST_HUD_OLD_CPU_US, TEST_HUD_OLD_GPU_US, 400u,
                        3072u, 16384u, 2048u, 8192u);
    hacc_hud_sample_mem(&hud, 150000ULL, TEST_HUD_OLD_CPU_US, TEST_HUD_OLD_GPU_US, 400u,
                        3072u, 16384u, 2048u, 8192u);
    if (hud.acc_frames != 1u) {
        printf("FAIL hud restart: a frame inside the update window is not kept\n");
        errs++;
    }

    hacc_hud_restart_average(&hud);
    if (hud.acc_frames != 0u || hud.acc_cpu_us != 0u || hud.acc_gpu_us != 0u ||
        hud.last_update_us != 0ULL) {
        printf("FAIL hud restart does not clear the running totals\n");
        errs++;
    }
    if (hud.hist_count != 1u || hud.gpu_discount_us != TEST_HUD_DISCOUNT_US) {
        printf("FAIL hud restart clears the graph or the discount\n");
        errs++;
    }

    if (!hacc_hud_sample_mem(&hud, 160000ULL, TEST_HUD_NEW_CPU_US, TEST_HUD_NEW_GPU_US, 400u,
                             3072u, 16384u, 2048u, 8192u)) {
        printf("FAIL hud restart: the next frame does not update the display\n");
        errs++;
    }
    if (hud.last_cpu_us != TEST_HUD_NEW_CPU_US ||
        hud.last_gpu_us != TEST_HUD_NEW_GPU_US - TEST_HUD_DISCOUNT_US ||
        hud.hist_count != 2u) {
        printf("FAIL hud restart: the figure still holds frames of the old scene\n");
        errs++;
    }
    return errs;
}

/* Backdrop channel of probe 11's check B, and two of the blended samples the chip drew. */
#define CHIP_B_BACKDROP   0x40u
#define CHIP_B_SRC_1      229u
#define CHIP_B_ALPHA_1    238u
#define CHIP_B_DRAWN_1    216u
#define CHIP_B_SRC_2      164u
#define CHIP_B_ALPHA_2    68u
#define CHIP_B_DRAWN_2    90u

/* Test 14: the shared chip rounding model against console read-backs and its end points */
static uint32_t test_chip_model(void) {
    uint32_t errs = 0u;
    uint32_t v;

    if (hacc_chip_expand4(15u) != 255u || hacc_chip_expand5(31u) != 255u ||
        hacc_chip_expand6(63u) != 255u || hacc_chip_expand5(0u) != 0u) {
        printf("FAIL chip model: a texture field does not expand to 0 and 255\n");
        errs++;
    }
    if (hacc_chip_white_mul(255u) != 254u || hacc_chip_white_mul(0u) != 0u) {
        printf("FAIL chip model: full white does not take one step off 255\n");
        errs++;
    }
    if (hacc_chip_alpha_blend(CHIP_B_SRC_1, CHIP_B_BACKDROP, CHIP_B_ALPHA_1) != CHIP_B_DRAWN_1 ||
        hacc_chip_alpha_blend(CHIP_B_SRC_2, CHIP_B_BACKDROP, CHIP_B_ALPHA_2) != CHIP_B_DRAWN_2) {
        printf("FAIL chip model: alpha blend differs from the console samples\n");
        errs++;
    }
    for (v = 0u; v <= HACC_ALU_CHANNEL_MAX; v++) {
        const uint32_t other = HACC_ALU_CHANNEL_MAX - v;

        if (hacc_chip_mul(v, HACC_ALU_CHANNEL_MAX) != v || hacc_chip_mul(v, 0u) != 0u) {
            printf("FAIL chip model: weight 255 or 0 does not keep or clear %lu\n",
                   (unsigned long)v);
            errs++;
        }
        if (hacc_chip_alpha_blend(v, other, HACC_ALU_CHANNEL_MAX) != v ||
            hacc_chip_alpha_blend(v, other, 0u) != other) {
            printf("FAIL chip model: alpha 255 or 0 does not give source or destination\n");
            errs++;
        }
    }
    return errs;
}

int main(void) {
    uint32_t errs = 0u;

    errs += test_asm_eval();
    errs += test_fma();
    errs += test_pal_recip();
    errs += test_pal_curves();
    errs += test_yuv();
    errs += test_clamp_step();
    errs += test_fog_and_budget();
    errs += test_perf_hud();
    errs += test_impulse();
    errs += test_toon_and_cloud();

    /* Test 11: HACC-ASM text parser against the macro-built programs, and its errors */
    errs += test_asm_text_programs();
    errs += test_asm_text_errors();

    /* Test 12: the HUD average restarts when the scene changes */
    errs += test_hud_restart_average();

    /* Test 13: the thermal pass leaves the clamp set and its end call opens it */
    errs += test_thermal_end();

    /* Test 14: the shared model of the chip's rounding */
    errs += test_chip_model();

    if (errs != 0u) {
        return 1;
    }
    printf("test_hacc_asm: ALL 14 SUITES PASS\n");
    return 0;
}
