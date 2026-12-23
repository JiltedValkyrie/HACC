/* HACC host test: verify ps2_post_chain.h budgeting, overlap flags, grade split, shimmer. */
#include <stdint.h>
#include <stdio.h>

#include "hacc/effects/post/ps2_post_chain.h"

int main(void) {
    hacc_ps2_post_plan_t plan;
    hacc_ps2_grade_split_t grade;
    float du = 0.0f;
    float dv = 0.0f;
    int failed = 0;
    const uint32_t all_flags = HACC_PS2_POST_FLAG_BLOOM | HACC_PS2_POST_FLAG_DOF
                               | HACC_PS2_POST_FLAG_VISOR | HACC_PS2_POST_FLAG_SHIMMER
                               | HACC_PS2_POST_FLAG_VIGNETTE | HACC_PS2_POST_FLAG_GRAIN;

    hacc_ps2_post_plan(all_flags, 951u * 1024u, 512u * 1024u, &plan);
    if (!plan.bloom_async_retained || !plan.dof_shares_bloom_rtt) {
        printf("FAIL expected bloom async + shared DoF RTT\n");
        failed++;
    }
    if (plan.sync_waits_midframe != 0u || plan.pal8_rtt_lut_allowed) {
        printf("FAIL overlap or PVR-072 guard violated\n");
        failed++;
    }
    if (plan.vram_bytes > 439u * 1024u) {
        printf("FAIL VRAM exceeded usable headroom: %u\n", (unsigned)plan.vram_bytes);
        failed++;
    }
    hacc_ps2_post_plan(all_flags, 16u * 1024u, 0u, &plan);
    if ((plan.active_flags & HACC_PS2_POST_FLAG_BLOOM) != 0u) {
        printf("FAIL bloom should be gated out under 16 KiB VRAM\n");
        failed++;
    }
    if ((plan.active_flags & HACC_PS2_POST_FLAG_DOF) == 0u || plan.dof_shares_bloom_rtt) {
        printf("FAIL DoF should fall back to own 16 KiB RTT\n");
        failed++;
    }
    hacc_ps2_grade_from_exposure(0.8f, &grade);
    if (grade.needs_boost_layer || grade.multiply_gain < 0.79f || grade.multiply_gain > 0.81f) {
        printf("FAIL exposure 0.8 split invalid\n");
        failed++;
    }
    hacc_ps2_grade_from_exposure(1.5f, &grade);
    if (!grade.needs_boost_layer || grade.boost_add < 0.49f || grade.boost_add > 0.51f) {
        printf("FAIL exposure 1.5 split invalid\n");
        failed++;
    }
    hacc_ps2_shimmer_uv_offset(0.5f, 0.25f, 1.0f, 0.01f, 8.0f, &du, &dv);
    if (du < -0.011f || du > 0.011f || dv < -0.009f || dv > 0.009f) {
        printf("FAIL shimmer offset out of bounds: %g %g\n", du, dv);
        failed++;
    }
    if (hacc_ps2_vignette_alpha(0.2f, 0.5f, 1.0f, 0.6f) != 0.0f) {
        printf("FAIL vignette inner should be 0\n");
        failed++;
    }
    if (hacc_ps2_vignette_alpha(1.2f, 0.5f, 1.0f, 0.6f) < 0.59f) {
        printf("FAIL vignette outer should reach strength\n");
        failed++;
    }
    if (failed != 0) {
        printf("test_ps2_post_chain: %d FAILED\n", failed);
        return 1;
    }
    printf("test_ps2_post_chain OK\n");
    return 0;
}
