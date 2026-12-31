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

        if (matte && (lut.mask_gain[i] != 0.0f || out_with_env[i] != out_no_env[i])) {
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

static uint32_t test_palette_3d_bump(void) {
    static hacc_pal_lut_t lut;
    static uint32_t rgb[HACC_PAL_ENTRIES];
    static float normals[HACC_PAL_ENTRIES][3];
    static uint8_t mask[HACC_PAL_ENTRIES];
    static uint32_t env_map[TEST_ENV_PIXELS];
    static uint32_t out[HACC_PAL_ENTRIES];
    const hacc_pal_env_cfg_t env_cfg = { env_map, TEST_ENV_SIDE, 0.98f, 1.00f, 0.90f };
    const shz_sincos_t yaw = shz_sincosf(0.5f);
    uint32_t i;

    for (i = 0u; i < TEST_ENV_PIXELS; ++i) {
        env_map[i] = 0xffc0c0c0u;
    }
    for (i = 0u; i < HACC_PAL_ENTRIES; ++i) {
        rgb[i] = 0xff406050u;
        normals[i][0] = 0.0f;
        normals[i][1] = 0.0f;
        normals[i][2] = 1.0f;
        mask[i] = 255u;
    }
    normals[0][0] = 1.0f;
    normals[0][2] = 0.0f;
    normals[1][0] = -1.0f;
    normals[1][2] = 0.0f;
    hacc_pal_lut_build(&lut, rgb, normals, mask, 0.50f, TEST_ENV_SIDE);
    hacc_pal_shade_entries(out, &lut, &env_cfg, shz_vec3_init(1.0f, 0.0f, 0.0f), yaw);
    if (((out[0] >> 8) & 255u) <= ((out[1] >> 8) & 255u)) {
        printf("FAIL 3D bump dot did not differentiate +X vs -X normals\n");
        return 1u;
    }
    return 0u;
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

static uint32_t test_palette_turbo_rim_and_tune(void) {
    const hacc_pal_tune_t def = hacc_pal_tune_default();
    hacc_pal_rim_lut_t rim_lut;
    const shz_vec3_t view_z = shz_vec3_scale(shz_vec3_init(0.0f, 0.0f, 1.0f),
                                             HACC_PAL_RIM_LUT_SCALE);
    const shz_vec3_t view_s8 = shz_vec3_scale(shz_vec3_init(0.0f, 0.0f, 1.0f),
                                              HACC_PAL_RIM_LUT_S8_SCALE);
    uint32_t graze_f;
    uint32_t head_f;
    uint32_t graze_s8;
    uint32_t masked_s8;
    shz_vec3_t rot;
    uint32_t errs = 0u;

    if (shz_fabsf(def.amb_base - 0.10f) > 1e-4f ||
        shz_fabsf(def.bump_diff - 0.25f) > 1e-4f ||
        shz_fabsf(def.rim_gain - 0.10f) > 1e-4f ||
        shz_fabsf(def.rim_r - 55.0f) > 1e-4f ||
        shz_fabsf(def.rim_g - 180.0f) > 1e-4f ||
        shz_fabsf(def.rim_b - 120.0f) > 1e-4f) {
        printf("FAIL hacc_pal_tune_default values mismatch\n");
        errs++;
    }
    {
        static uint32_t rgb[HACC_PAL_ENTRIES];
        static float normals[HACC_PAL_ENTRIES][3];
        static uint8_t mask[HACC_PAL_ENTRIES];
        static uint32_t out[HACC_PAL_ENTRIES];
        static hacc_pal_lut_t lut;
        const hacc_pal_tune_t matte_t = {
            HACC_PAL_AMB_BASE, HACC_PAL_BUMP_DIFF, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f
        };
        uint32_t i;

        for (i = 0u; i < HACC_PAL_ENTRIES; ++i) {
            rgb[i] = 0xff808080u;
            normals[i][0] = 0.0f;
            normals[i][1] = 0.0f;
            normals[i][2] = 1.0f;
            mask[i] = (i == 0u) ? 0u : 255u;
        }
        hacc_pal_lut_build(&lut, rgb, normals, mask, 0.82f, TEST_ENV_SIDE);
        hacc_pal_shade_entries_split(out, &lut, NULL, &def, &matte_t,
                                     shz_vec3_init(0.0f, 0.0f, 1.0f), shz_sincosf(0.0f));
        if (((out[0] >> 16) & 255u) <= ((out[1] >> 16) & 255u)) {
            printf("FAIL split shading matte floor (0=0x%08lx 1=0x%08lx)\n",
                   (unsigned long)out[0], (unsigned long)out[1]);
            errs++;
        }
    }
    hacc_pal_rim_lut_build(&rim_lut, &def);
    if ((rim_lut.entries[0] & 0xff000000u) != 0u ||
        rim_lut.entries[0] == 0u ||
        rim_lut.entries[HACC_PAL_RIM_LUT_MASK] != 0u) {
        printf("FAIL rim_lut endpoints invalid (0=0x%08lx 63=0x%08lx)\n",
               (unsigned long)rim_lut.entries[0],
               (unsigned long)rim_lut.entries[HACC_PAL_RIM_LUT_MASK]);
        errs++;
    }
    graze_f = hacc_pal_rim_sample_f32(&rim_lut, shz_vec3_init(1.0f, 0.0f, 0.0f), view_z);
    head_f = hacc_pal_rim_sample_f32(&rim_lut, shz_vec3_init(0.0f, 0.0f, 1.0f), view_z);
    if (graze_f != rim_lut.entries[0] || head_f != 0u) {
        printf("FAIL rim_sample_f32 grazing/head-on mismatch\n");
        errs++;
    }
    graze_s8 = hacc_pal_rim_sample_s8(&rim_lut, 127, 0, 0, 255u, view_s8);
    masked_s8 = hacc_pal_rim_sample_s8(&rim_lut, 127, 0, 0, 0u, view_s8);
    if (graze_s8 != rim_lut.entries[0] || masked_s8 != 0u) {
        printf("FAIL rim_sample_s8 mask/grazing mismatch\n");
        errs++;
    }
    /* 90-degree Y rotation: row0=(0,0,1), row1=(0,1,0), row2=(-1,0,0). */
    rot = hacc_pal_bone_inv_rot(shz_vec4_init(0.0f, 0.0f, 1.0f, 0.0f),
                                shz_vec4_init(0.0f, 1.0f, 0.0f, 0.0f),
                                shz_vec4_init(-1.0f, 0.0f, 0.0f, 0.0f),
                                shz_vec3_init(0.0f, 0.0f, 1.0f));
    if (shz_fabsf(rot.x + 1.0f) > 1e-4f || shz_fabsf(rot.y) > 1e-4f ||
        shz_fabsf(rot.z) > 1e-4f) {
        printf("FAIL bone_inv_rot mismatch (%.3f, %.3f, %.3f)\n",
               (double)rot.x, (double)rot.y, (double)rot.z);
        errs++;
    }
    return errs;
}

static uint32_t test_mip_band_and_char_presets(void) {
    const float px_1x = hacc_mip_screen_px(0.70f, 457.0f, 2.0f);
    const float px_2x = hacc_mip_screen_px(0.70f, 914.0f, 2.0f);
    const float px_big = hacc_mip_screen_px(1.40f, 457.0f, 2.0f);
    uint32_t errs = 0u;

    if (shz_fabsf(px_1x - (2.0f * 0.70f * 457.0f * 0.5f)) > 0.25f ||
        shz_fabsf(px_2x - px_1x * 2.0f) > 0.25f ||
        shz_fabsf(px_big - px_1x * 2.0f) > 0.25f ||
        hacc_mip_band_select(0.70f, 457.0f, 0.0f) != HACC_MIP_BAND_0 ||
        hacc_mip_band_select(0.0f, 457.0f, 2.0f) != HACC_MIP_BAND_3P) {
        printf("FAIL mip_screen_px scaling or edge cases\n");
        errs++;
    }
    if (hacc_mip_band_from_px(256.0f) != HACC_MIP_BAND_0 ||
        hacc_mip_band_from_px(128.0f) != HACC_MIP_BAND_1 ||
        hacc_mip_band_from_px(64.0f) != HACC_MIP_BAND_2 ||
        hacc_mip_band_from_px(63.9f) != HACC_MIP_BAND_3P) {
        printf("FAIL mip_band_from_px boundary mismatch\n");
        errs++;
    }
    /* Performance: MIP0-2 = PAL TURBO LUT, MIP3+ = Grey PBR. */
    if (hacc_char_lod_select(HACC_CHAR_PRESET_PERFORMANCE, HACC_MIP_BAND_0, true)
            != HACC_CHAR_TIER_PAL_TURBO_LUT ||
        hacc_char_lod_select(HACC_CHAR_PRESET_PERFORMANCE, HACC_MIP_BAND_1, false)
            != HACC_CHAR_TIER_PAL_TURBO_LUT ||
        hacc_char_lod_select(HACC_CHAR_PRESET_PERFORMANCE, HACC_MIP_BAND_2, true)
            != HACC_CHAR_TIER_PAL_TURBO_LUT ||
        hacc_char_lod_select(HACC_CHAR_PRESET_PERFORMANCE, HACC_MIP_BAND_3P, true)
            != HACC_CHAR_TIER_GREY_PBR) {
        printf("FAIL Performance preset tier matrix\n");
        errs++;
    }
    /* Balanced: MIP0 = VTX, MIP1 = LUT (gameplay) / VTX (cutscene), MIP2 = LUT, MIP3+ = Grey. */
    if (hacc_char_lod_select(HACC_CHAR_PRESET_BALANCED, HACC_MIP_BAND_0, false)
            != HACC_CHAR_TIER_PAL_TURBO_VTX ||
        hacc_char_lod_select(HACC_CHAR_PRESET_BALANCED, HACC_MIP_BAND_1, true)
            != HACC_CHAR_TIER_PAL_TURBO_LUT ||
        hacc_char_lod_select_ctx(HACC_CHAR_PRESET_BALANCED, HACC_MIP_BAND_1, true, true)
            != HACC_CHAR_TIER_PAL_TURBO_VTX ||
        hacc_char_lod_select(HACC_CHAR_PRESET_BALANCED, HACC_MIP_BAND_2, true)
            != HACC_CHAR_TIER_PAL_TURBO_LUT ||
        hacc_char_lod_select(HACC_CHAR_PRESET_BALANCED, HACC_MIP_BAND_3P, false)
            != HACC_CHAR_TIER_GREY_PBR) {
        printf("FAIL Balanced preset tier matrix\n");
        errs++;
    }
    /* Fidelity: MIP0 = PAL (hero) / VTX, MIP1 = VTX, MIP2 = LUT, MIP3+ = Grey PBR. */
    if (hacc_char_lod_select(HACC_CHAR_PRESET_FIDELITY, HACC_MIP_BAND_0, true)
            != HACC_CHAR_TIER_PAL_1P_BUMP ||
        hacc_char_lod_select(HACC_CHAR_PRESET_FIDELITY, HACC_MIP_BAND_0, false)
            != HACC_CHAR_TIER_PAL_TURBO_VTX ||
        hacc_char_lod_select(HACC_CHAR_PRESET_FIDELITY, HACC_MIP_BAND_1, false)
            != HACC_CHAR_TIER_PAL_TURBO_VTX ||
        hacc_char_lod_select(HACC_CHAR_PRESET_FIDELITY, HACC_MIP_BAND_2, true)
            != HACC_CHAR_TIER_PAL_TURBO_LUT ||
        hacc_char_lod_select(HACC_CHAR_PRESET_FIDELITY, HACC_MIP_BAND_3P, false)
            != HACC_CHAR_TIER_GREY_PBR) {
        printf("FAIL Fidelity preset tier matrix\n");
        errs++;
    }
    if (!hacc_mip_visor_bump_enabled(HACC_MIP_BAND_0) ||
        !hacc_mip_visor_bump_enabled(HACC_MIP_BAND_1) ||
        hacc_mip_visor_bump_enabled(HACC_MIP_BAND_2) ||
        hacc_mip_visor_bump_enabled(HACC_MIP_BAND_3P)) {
        printf("FAIL visor bump MIP2+ cutoff\n");
        errs++;
    }
    if (hacc_char_lod_eval(HACC_CHAR_PRESET_FIDELITY, 0.703f, 457.0f, 2.0f, true)
            != HACC_CHAR_TIER_PAL_1P_BUMP ||
        hacc_char_lod_eval(HACC_CHAR_PRESET_BALANCED, 0.703f, 457.0f, 5.0f, false)
            != HACC_CHAR_TIER_PAL_TURBO_LUT ||
        hacc_char_lod_eval_ctx(HACC_CHAR_PRESET_BALANCED, 0.703f, 457.0f, 5.0f, false, true)
            != HACC_CHAR_TIER_PAL_TURBO_VTX ||
        hacc_char_lod_eval(HACC_CHAR_PRESET_BALANCED, 0.703f, 457.0f, 8.0f, false)
            != HACC_CHAR_TIER_PAL_TURBO_LUT ||
        hacc_char_lod_eval(HACC_CHAR_PRESET_FIDELITY, 0.703f, 457.0f, 8.0f, true)
            != HACC_CHAR_TIER_PAL_TURBO_LUT ||
        hacc_char_lod_eval(HACC_CHAR_PRESET_BALANCED, 0.703f, 457.0f, 12.0f, false)
            != HACC_CHAR_TIER_GREY_PBR) {
        printf("FAIL hacc_char_lod_eval end-to-end mismatch\n");
        errs++;
    }
    return errs;
}

static uint32_t test_world_lod_presets(void) {
    const uint32_t all4 = HACC_WORLD_LAYER_OPAQUE | HACC_WORLD_LAYER_BUMP
                          | HACC_WORLD_LAYER_METALLIC | HACC_WORLD_LAYER_RIM;
    const uint32_t obm = HACC_WORLD_LAYER_OPAQUE | HACC_WORLD_LAYER_BUMP
                         | HACC_WORLD_LAYER_METALLIC;
    const uint32_t ob = HACC_WORLD_LAYER_OPAQUE | HACC_WORLD_LAYER_BUMP;
    const uint32_t op = HACC_WORLD_LAYER_OPAQUE;
    const float ref_r = 0.75f;
    const float focal = 457.0f;
    const float d0 = hacc_mip_band_max_depth(ref_r, focal, HACC_MIP_BAND_0);
    const float d1 = hacc_mip_band_max_depth(ref_r, focal, HACC_MIP_BAND_1);
    const float d2 = hacc_mip_band_max_depth(ref_r, focal, HACC_MIP_BAND_2);
    uint32_t errs = 0u;

    /* Fidelity: MIP0=all4, MIP1=OBM, MIP2+=OB. */
    if (hacc_world_lod_select(HACC_CHAR_PRESET_FIDELITY, HACC_MIP_BAND_0) != all4 ||
        hacc_world_lod_select(HACC_CHAR_PRESET_FIDELITY, HACC_MIP_BAND_1) != obm ||
        hacc_world_lod_select(HACC_CHAR_PRESET_FIDELITY, HACC_MIP_BAND_2) != ob ||
        hacc_world_lod_select(HACC_CHAR_PRESET_FIDELITY, HACC_MIP_BAND_3P) != ob) {
        printf("FAIL Fidelity world LOD matrix\n");
        errs++;
    }
    /* Balanced: MIP0=all4, MIP1=OBM, MIP2=OB, MIP3+=OP. */
    if (hacc_world_lod_select(HACC_CHAR_PRESET_BALANCED, HACC_MIP_BAND_0) != all4 ||
        hacc_world_lod_select(HACC_CHAR_PRESET_BALANCED, HACC_MIP_BAND_1) != obm ||
        hacc_world_lod_select(HACC_CHAR_PRESET_BALANCED, HACC_MIP_BAND_2) != ob ||
        hacc_world_lod_select(HACC_CHAR_PRESET_BALANCED, HACC_MIP_BAND_3P) != op) {
        printf("FAIL Balanced world LOD matrix\n");
        errs++;
    }
    /* Performance: MIP0=OBM, MIP1=OB, MIP2+=OP. */
    if (hacc_world_lod_select(HACC_CHAR_PRESET_PERFORMANCE, HACC_MIP_BAND_0) != obm ||
        hacc_world_lod_select(HACC_CHAR_PRESET_PERFORMANCE, HACC_MIP_BAND_1) != ob ||
        hacc_world_lod_select(HACC_CHAR_PRESET_PERFORMANCE, HACC_MIP_BAND_2) != op ||
        hacc_world_lod_select(HACC_CHAR_PRESET_PERFORMANCE, HACC_MIP_BAND_3P) != op) {
        printf("FAIL Performance world LOD matrix\n");
        errs++;
    }
    if (shz_fabsf(d1 - 2.0f * d0) > 1e-3f || shz_fabsf(d2 - 4.0f * d0) > 1e-3f ||
        hacc_mip_band_max_depth(0.0f, focal, HACC_MIP_BAND_0) != 0.0f ||
        hacc_mip_band_max_depth(ref_r, 0.0f, HACC_MIP_BAND_0) != 0.0f ||
        hacc_mip_band_max_depth(ref_r, focal, HACC_MIP_BAND_3P) != HACC_MIP_MAX_SCREEN_PX) {
        printf("FAIL hacc_mip_band_max_depth scaling or edge cases\n");
        errs++;
    }
    const float p_rim = hacc_world_layer_max_depth(
        HACC_CHAR_PRESET_PERFORMANCE, HACC_WORLD_LAYER_RIM, ref_r, focal);
    const float p_met = hacc_world_layer_max_depth(
        HACC_CHAR_PRESET_PERFORMANCE, HACC_WORLD_LAYER_METALLIC, ref_r, focal);
    const float p_bmp = hacc_world_layer_max_depth(
        HACC_CHAR_PRESET_PERFORMANCE, HACC_WORLD_LAYER_BUMP, ref_r, focal);
    const float p_op = hacc_world_layer_max_depth(
        HACC_CHAR_PRESET_PERFORMANCE, HACC_WORLD_LAYER_OPAQUE, ref_r, focal);
    const float b_rim = hacc_world_layer_max_depth(
        HACC_CHAR_PRESET_BALANCED, HACC_WORLD_LAYER_RIM, ref_r, focal);
    const float b_met = hacc_world_layer_max_depth(
        HACC_CHAR_PRESET_BALANCED, HACC_WORLD_LAYER_METALLIC, ref_r, focal);
    const float b_bmp = hacc_world_layer_max_depth(
        HACC_CHAR_PRESET_BALANCED, HACC_WORLD_LAYER_BUMP, ref_r, focal);
    const float f_rim = hacc_world_layer_max_depth(
        HACC_CHAR_PRESET_FIDELITY, HACC_WORLD_LAYER_RIM, ref_r, focal);
    const float f_met = hacc_world_layer_max_depth(
        HACC_CHAR_PRESET_FIDELITY, HACC_WORLD_LAYER_METALLIC, ref_r, focal);
    const float f_bmp = hacc_world_layer_max_depth(
        HACC_CHAR_PRESET_FIDELITY, HACC_WORLD_LAYER_BUMP, ref_r, focal);
    if (p_rim != 0.0f || shz_fabsf(p_met - d0) > 1e-3f || shz_fabsf(p_bmp - d1) > 1e-3f ||
        p_op != HACC_MIP_MAX_SCREEN_PX || shz_fabsf(b_rim - d0) > 1e-3f ||
        shz_fabsf(b_met - d1) > 1e-3f || shz_fabsf(b_bmp - d2) > 1e-3f ||
        shz_fabsf(f_rim - d0) > 1e-3f || shz_fabsf(f_met - d1) > 1e-3f ||
        f_bmp != HACC_MIP_MAX_SCREEN_PX) {
        printf("FAIL hacc_world_layer_max_depth preset cutoffs\n");
        errs++;
    }
    return errs;
}

int main(void) {
    uint32_t errs = 0u;

    errs += test_lod_selection();
    errs += test_palette_mask_and_shade();
    errs += test_palette_3d_bump();
    errs += test_fused_blend();
    errs += test_palette_turbo_rim_and_tune();
    errs += test_mip_band_and_char_presets();
    errs += test_world_lod_presets();
    if (errs == 0u) {
        printf("test_hacc_material_blend: PASS\n");
        return 0;
    }
    printf("test_hacc_material_blend: %lu FAIL\n", (unsigned long)errs);
    return 1;
}
