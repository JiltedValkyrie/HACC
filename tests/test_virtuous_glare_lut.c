/* HACC host test: verify virtuous_glare_lut.h CLUT, ACC2 bloom solver, and residual fit. */
#include <stdint.h>
#include <stdio.h>

#include "hacc/effects/post/lut/virtuous_glare_lut.h"

static int check_channel_approx(const char *name, float got, float lo, float hi) {
    if (got < lo || got > hi) {
        printf("FAIL %s: got=%g expected=[%g, %g]\n", name, got, lo, hi);
        return 1;
    }
    return 0;
}

static float cutoff_ratio(uint32_t tint, uint32_t cutoff, uint32_t channel) {
    const uint32_t shift = (2u - channel) * 8u;
    const uint32_t t = (tint >> shift) & 0xFFu;
    const uint32_t c = (cutoff >> shift) & 0xFFu;
    const uint32_t sum = hacc_glare_lut_tap_sum_(t);

    return (sum > 0u) ? ((float)c / (float)sum) : 0.0f;
}

int main(void) {
    uint32_t clut[HACC_GLARE_LUT_CLUT_LEN];
    hacc_glare_lut_params_t glare;
    hacc_glare_contrast_params_t contrast;
    hacc_glare_bloom_params_t b_low;
    hacc_glare_bloom_params_t b_mid;
    hacc_glare_bloom_params_t b_zero;
    float gain[3];
    float lift[3];
    float bloom[3];
    float bloom_a = 0.0f;
    uint32_t scaled_tint = 0u;
    uint32_t scaled_cut = 0u;
    int failed = 0;

    /* 1. Disabled identity check. */
    hacc_glare_lut_init(&glare);
    hacc_glare_contrast_init(&contrast);
    hacc_glare_lut_solve_grade(&glare, &contrast, gain, lift, bloom, &bloom_a);
    failed += check_channel_approx("id_g0", gain[0], 1.0f, 1.0f);
    failed += check_channel_approx("id_g1", gain[1], 1.0f, 1.0f);
    failed += check_channel_approx("id_g2", gain[2], 1.0f, 1.0f);
    failed += check_channel_approx("id_l0", lift[0], 0.0f, 0.0f);
    failed += check_channel_approx("id_ba", bloom_a, 0.0f, 0.0f);

    /* 2. Jungle daylight dual-ramp glare. */
    glare = (hacc_glare_lut_params_t){
        .passes = 4u,
        .thresh1 = 32.0f,
        .gain1 = { 272.0f, 256.0f, 176.0f },
        .thresh2 = 224.0f,
        .gain2 = { 256.0f, 256.0f, 256.0f },
        .alpha = 32.0f,
        .enabled = true,
    };
    hacc_glare_lut_build(&glare, clut);
    if ((clut[0] >> 24) != 0x80u || (clut[32] & 0x00FFFFFFu) != 0u) {
        printf("FAIL daylight threshold/alpha clut[0]=%08x clut[32]=%08x\n",
               (unsigned)clut[0], (unsigned)clut[32]);
        failed++;
    }
    if (((clut[255] >> 16) & 0xFFu) != 255u || ((clut[255] >> 8) & 0xFFu) != 255u) {
        printf("FAIL daylight peak saturation clut[255]=%08x\n", (unsigned)clut[255]);
        failed++;
    }
    hacc_glare_lut_solve_grade(&glare, &contrast, gain, lift, bloom, &bloom_a);
    failed += check_channel_approx("daylight_r_gain", gain[0], 1.15f, 1.38f);
    failed += check_channel_approx("daylight_g_gain", gain[1], 1.15f, 1.35f);
    failed += check_channel_approx("daylight_b_gain", gain[2], 1.08f, 1.30f);
    failed += check_channel_approx("daylight_l0_origin", lift[0], 0.0f, 0.0f);
    failed += check_channel_approx("daylight_l1_origin", lift[1], 0.0f, 0.0f);
    failed += check_channel_approx("daylight_l2_origin", lift[2], 0.0f, 0.0f);
    failed += check_channel_approx("daylight_ba", bloom_a, 0.24f, 0.26f);
    if (!(bloom[0] >= bloom[1] && bloom[1] >= bloom[2])) {
        printf("FAIL daylight bloom warmth order r=%g g=%g b=%g\n", bloom[0], bloom[1], bloom[2]);
        failed++;
    }

    /* 2b. Bloom active avoids double-counting glare in grade when slope <= 0.5. */
    hacc_glare_lut_solve_grade_split(&glare, &contrast, true, gain, lift, &b_low);
    if (!b_low.enabled) {
        printf("FAIL b_low not enabled\n");
        failed++;
    }
    failed += check_channel_approx("split_g0_no_dbl", gain[0], 0.99f, 1.06f);
    failed += check_channel_approx("split_l0_no_dbl", lift[0], 0.0f, 0.0f);

    /* 3. Warm sunset glare (early red saturation, capped blue, higher threshold). */
    glare = (hacc_glare_lut_params_t){
        .passes = 3u,
        .thresh1 = 63.0f,
        .gain1 = { 1136.0f, 384.0f, 94.0f },
        .thresh2 = 256.0f,
        .gain2 = { 0.0f, 0.0f, 0.0f },
        .alpha = 10.0f,
        .enabled = true,
    };
    hacc_glare_lut_build(&glare, clut);
    if (((clut[128] >> 16) & 0xFFu) != 255u) {
        printf("FAIL sunset red shoulder clip at 128: %08x\n", (unsigned)clut[128]);
        failed++;
    }
    if ((clut[255] & 0xFFu) > 95u || (clut[255] & 0xFFu) < 93u) {
        printf("FAIL sunset blue cap at 255: %u\n", (unsigned)(clut[255] & 0xFFu));
        failed++;
    }
    hacc_glare_lut_solve_bloom(&glare, &b_mid);
    if (!(b_mid.threshold[0] > b_low.threshold[0] && b_mid.cutoff_argb != b_low.cutoff_argb)) {
        printf("FAIL threshold differentiation low=%g mid=%g cut=%08x/%08x\n",
               b_low.threshold[0], b_mid.threshold[0],
               (unsigned)b_low.cutoff_argb, (unsigned)b_mid.cutoff_argb);
        failed++;
    }

    /* 3b. Scale bloom preserves cutoff/tap_sum ratio across fade. */
    hacc_glare_lut_scale_bloom(&b_mid, 0.5f, &scaled_tint, &scaled_cut);
    failed += check_channel_approx("fade_ratio_r",
                                   cutoff_ratio(scaled_tint, scaled_cut, 0u),
                                   b_mid.threshold[0] - 0.06f,
                                   b_mid.threshold[0] + 0.06f);

    /* 4. Dim interior warm glare. */
    glare = (hacc_glare_lut_params_t){
        .passes = 4u,
        .thresh1 = 28.0f,
        .gain1 = { 800.0f, 700.0f, 650.0f },
        .thresh2 = 256.0f,
        .gain2 = { 0.0f, 0.0f, 0.0f },
        .alpha = 20.0f,
        .enabled = true,
    };
    hacc_glare_lut_solve_grade(&glare, &contrast, gain, lift, bloom, &bloom_a);
    if (!(gain[0] > 1.0f && bloom_a > 0.14f && bloom_a < 0.17f)) {
        printf("FAIL interior lift gain=%g ba=%g\n", gain[0], bloom_a);
        failed++;
    }

    /* 5. Zero-alpha glare returns exact identity. */
    glare.alpha = 0.0f;
    hacc_glare_lut_solve_grade(&glare, &contrast, gain, lift, bloom, &bloom_a);
    failed += check_channel_approx("off_g0", gain[0], 1.0f, 1.0f);
    failed += check_channel_approx("off_ba", bloom_a, 0.0f, 0.0f);

    /* 6. Zero threshold yields zero cutoff; overcast glare + black-level stretch. */
    glare = (hacc_glare_lut_params_t){
        .passes = 4u,
        .thresh1 = 0.0f,
        .gain1 = { 271.0f, 290.0f, 244.0f },
        .thresh2 = 256.0f,
        .gain2 = { 0.0f, 0.0f, 0.0f },
        .alpha = 100.0f,
        .enabled = true,
    };
    hacc_glare_lut_solve_bloom(&glare, &b_zero);
    if ((b_zero.cutoff_argb & HACC_GLARE_LUT_RGB_MASK) != 0u) {
        printf("FAIL zero threshold cutoff=%08x\n", (unsigned)b_zero.cutoff_argb);
        failed++;
    }
    contrast = (hacc_glare_contrast_params_t){
        .black = { 20.0f, 20.0f, 20.0f },
        .gain = 200.0f / 128.0f,
        .enabled = true,
    };
    hacc_glare_lut_solve_grade(&glare, &contrast, gain, lift, bloom, &bloom_a);
    if (!(gain[0] * 0.35f + lift[0] > 0.45f && bloom_a > 0.7f)) {
        printf("FAIL overcast contrast+glare gain=(%g,%g,%g) lift=(%g,%g,%g) ba=%g\n",
               gain[0], gain[1], gain[2], lift[0], lift[1], lift[2], bloom_a);
        failed++;
    }

    if (failed != 0) {
        printf("test_virtuous_glare_lut: %d FAILED\n", failed);
        return 1;
    }
    printf("test_virtuous_glare_lut OK\n");
    return 0;
}
