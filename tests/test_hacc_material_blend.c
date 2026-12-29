/*
 * Host unit tests for HACC hybrid material-blend headers:
 *   - include/hacc/hybrid/material_lod.h  (3-tier distance LOD + slot lock)
 *   - include/hacc/hybrid/palette_blend.h (S3 masked PAL8 LUT build & shading)
 *   - include/hacc/hybrid/fused_blend.h   (single-pass fused diffuse + env/spec)
 *
 * File: tests/test_hacc_material_blend.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <sh4zam/shz_sh4zam.h>
#include "hacc/hybrid/material_lod.h"
#include "hacc/hybrid/palette_blend.h"
#include "hacc/hybrid/fused_blend.h"

#define TEST_ENV_SIDE    8u
#define TEST_ENV_PIXELS  (TEST_ENV_SIDE * TEST_ENV_SIDE)
#define TEST_SLOT_ARMOR  0u
#define TEST_SLOT_VISOR  1u
#define TEST_SLOT_OOB    32u

static uint32_t test_lod_selection(void) {
    const hacc_mat_lod_cfg_t cfg = { 6.0f, 18.0f, (1u << TEST_SLOT_VISOR), true };
    const hacc_mat_lod_cfg_t no_bump = { 6.0f, 18.0f, (1u << TEST_SLOT_VISOR), false };
    uint32_t errs = 0u;

    if (hacc_mat_lod_select(NULL, 1.0f) != HACC_MAT_TIER_FLAT_OPAQUE) {
        printf("FAIL null cfg did not select flat opaque\n");
        errs++;
    }
    if (hacc_mat_lod_select(&cfg, 2.0f) != HACC_MAT_TIER_PALETTE_BUMP ||
        hacc_mat_lod_select(&cfg, 5.99f) != HACC_MAT_TIER_PALETTE_BUMP) {
        printf("FAIL close distance did not select PALETTE_BUMP\n");
        errs++;
    }
    if (hacc_mat_lod_select(&cfg, 6.0f) != HACC_MAT_TIER_PALETTE_FLAT ||
        hacc_mat_lod_select(&cfg, 17.99f) != HACC_MAT_TIER_PALETTE_FLAT) {
        printf("FAIL medium distance did not select PALETTE_FLAT\n");
        errs++;
    }
    if (hacc_mat_lod_select(&cfg, 18.0f) != HACC_MAT_TIER_FLAT_OPAQUE ||
        hacc_mat_lod_select(&cfg, 25.0f) != HACC_MAT_TIER_FLAT_OPAQUE) {
        printf("FAIL far distance did not select FLAT_OPAQUE\n");
        errs++;
    }
    if (hacc_mat_lod_select_slot(&cfg, 2.0f, TEST_SLOT_ARMOR) != HACC_MAT_TIER_PALETTE_BUMP ||
        hacc_mat_lod_select_slot(&cfg, 10.0f, TEST_SLOT_ARMOR) != HACC_MAT_TIER_PALETTE_FLAT ||
        hacc_mat_lod_select_slot(&cfg, 2.0f, TEST_SLOT_VISOR) != HACC_MAT_TIER_FUSED ||
        hacc_mat_lod_select_slot(&cfg, 10.0f, TEST_SLOT_VISOR) != HACC_MAT_TIER_FUSED ||
        hacc_mat_lod_select_slot(&cfg, 18.0f, TEST_SLOT_VISOR) != HACC_MAT_TIER_FLAT_OPAQUE) {
        printf("FAIL slot_lock_fused override mismatch\n");
        errs++;
    }
    if (hacc_mat_lod_slot_locked(&cfg, TEST_SLOT_OOB)) {
        printf("FAIL out-of-range slot reported locked\n");
        errs++;
    }
    if (!hacc_mat_lod_use_bump(&cfg, 2.0f) ||
        hacc_mat_lod_use_bump(&cfg, 6.0f) ||
        hacc_mat_lod_use_bump(&cfg, 25.0f) ||
        hacc_mat_lod_use_bump(&no_bump, 2.0f)) {
        printf("FAIL bump enable rules mismatch\n");
        errs++;
    }
    return errs;
}

static uint32_t test_palette_mask_and_shade(void) {
    static hacc_pal_lut_t lut;
    static uint32_t rgb[HACC_PAL_ENTRIES];
    static float normals[HACC_PAL_ENTRIES][3];
    static uint8_t mask[HACC_PAL_ENTRIES];
    static uint32_t env_map[TEST_ENV_PIXELS];
    static uint32_t out_with_env[HACC_PAL_ENTRIES];
    static uint32_t out_no_env[HACC_PAL_ENTRIES];
    const hacc_pal_env_cfg_t env_cfg = { env_map, TEST_ENV_SIDE, 0.98f, 1.00f, 0.90f };
    const shz_vec3_t key = shz_vec3_init(0.0f, 0.80f, 0.60f);
    const shz_sincos_t yaw = shz_sincosf(0.5f);
    uint32_t errs = 0u;
    uint32_t i;

    for (i = 0u; i < TEST_ENV_PIXELS; ++i) {
        env_map[i] = 0xffc0c0c0u;
    }
    for (i = 0u; i < HACC_PAL_ENTRIES; ++i) {
        rgb[i] = 0xff406050u;
        normals[i][0] = 0.0f;
        normals[i][1] = 0.0f;
        normals[i][2] = 1.0f;
        mask[i] = (i & 1u) ? 255u : 0u;
    }
    hacc_pal_lut_build(&lut, rgb, normals, mask, 0.50f, TEST_ENV_SIDE);
    hacc_pal_shade_entries(out_with_env, &lut, &env_cfg, key, yaw);
    hacc_pal_shade_entries(out_no_env, &lut, NULL, key, yaw);
    for (i = 0u; i < HACC_PAL_ENTRIES; ++i) {
        const bool matte = (i & 1u) == 0u;

        if (matte && (lut.sheen_scale[i] != 0.0f || out_with_env[i] != out_no_env[i])) {
            printf("FAIL masked entry %lu received env sheen\n", (unsigned long)i);
            errs++;
            break;
        }
        if (!matte && ((out_with_env[i] >> 8) & 255u) <= ((out_no_env[i] >> 8) & 255u)) {
            printf("FAIL metallic entry %lu missing env sheen\n", (unsigned long)i);
            errs++;
            break;
        }
    }
    return errs;
}

static uint32_t test_fused_blend(void) {
    static uint32_t env_map[TEST_ENV_PIXELS];
    const hacc_fused_cfg_t cfg = { env_map, TEST_ENV_SIDE, 0.75f, 0.62f, 0.30f, 0.18f, 0.82f };
    const shz_vec3_t n = shz_vec3_init(0.0f, 0.0f, 1.0f);
    const shz_vec3_t view_head = shz_vec3_init(0.0f, 0.0f, 1.0f);
    const shz_vec3_t view_graze = shz_vec3_normalize(shz_vec3_init(0.98f, 0.0f, 0.20f));
    const shz_vec3_t light_spec = shz_vec3_init(0.0f, 0.0f, 1.0f);
    const shz_vec3_t light_back = shz_vec3_init(0.0f, 0.0f, -1.0f);
    const shz_sincos_t yaw = shz_sincosf(0.0f);
    float glow_peak;
    float glow_graze;
    float ru = -1.0f;
    float rv = -1.0f;
    float glow = -1.0f;
    uint32_t shaded;
    uint32_t i;
    uint32_t errs = 0u;

    for (i = 0u; i < TEST_ENV_PIXELS; ++i) {
        env_map[i] = 0xffe0e0e0u;
    }
    glow_peak = hacc_fused_spec_glow(n, view_head, light_spec, NULL);
    glow_graze = hacc_fused_spec_glow(n, view_graze, light_back, NULL);
    if (glow_peak < 0.85f || glow_peak > 1.0f) {
        printf("FAIL fused specular peak out of range: %.3f\n", (double)glow_peak);
        errs++;
    }
    if (glow_graze <= 0.10f || glow_graze >= glow_peak) {
        printf("FAIL fused Fresnel grazing glow out of range: %.3f\n", (double)glow_graze);
        errs++;
    }
    shaded = hacc_fused_shade_vtx(0xff202020u, n, view_head, light_spec, yaw, &cfg,
                                  &ru, &rv, &glow);
    if (ru < 0.0f || ru > 1.0f || rv < 0.0f || rv > 1.0f || glow < 0.85f) {
        printf("FAIL fused shade_vtx outputs invalid (ru=%.3f rv=%.3f glow=%.3f)\n",
               (double)ru, (double)rv, (double)glow);
        errs++;
    }
    if (((shaded >> 16) & 255u) <= 0x20u || (shaded & 0xff000000u) != 0xff000000u) {
        printf("FAIL fused shade_vtx did not add env sheen: 0x%08lx\n", (unsigned long)shaded);
        errs++;
    }
    return errs;
}

int main(void) {
    uint32_t errs = 0u;

    errs += test_lod_selection();
    errs += test_palette_mask_and_shade();
    errs += test_fused_blend();
    if (errs == 0u) {
        printf("test_hacc_material_blend: PASS\n");
        return 0;
    }
    printf("test_hacc_material_blend: %lu FAIL\n", (unsigned long)errs);
    return 1;
}
