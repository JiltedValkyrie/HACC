/* HACC host test: verify cloud_horizon.h presets, overlap plan, edge/skirt fade, fog mix. */
#include <stdint.h>
#include <stdio.h>

#include "hacc/effects/volume/cloud_horizon.h"

static float absf_(float x) {
    return (x < 0.0f) ? -x : x;
}

int main(void) {
    hacc_cloud_horizon_cfg_t cfg;
    hacc_cloud_horizon_plan_t plan;
    int failed = 0;

    hacc_cloud_horizon_preset_cfg(HACC_CLOUD_HORIZON_HALO_OVERCAST, &cfg);
    if (cfg.sky_rgb != 0xB8C2A8u || cfg.fog_far_m != 210.0f) {
        printf("FAIL halo preset mismatch\n");
        failed++;
    }
    if (!hacc_cloud_horizon_make_plan(507u * 1024u, false, &plan)) {
        printf("FAIL plan should fit inside 507 KiB\n");
        failed++;
    }
    if (!plan.async_kick || !plan.one_frame_lag || plan.sync_wait_midframe) {
        printf("FAIL overlap flags invalid\n");
        failed++;
    }
    if (hacc_cloud_horizon_make_plan(1024u, false, &plan)) {
        printf("FAIL plan should reject tiny VRAM\n");
        failed++;
    }
    if (!hacc_cloud_horizon_make_plan(0u, true, &plan) || plan.vram_bytes != 0u) {
        printf("FAIL reused RTT should cost 0 bytes\n");
        failed++;
    }
    if (hacc_cloud_horizon_edge_alpha(&cfg, 20.0f) != 1.0f) {
        printf("FAIL edge alpha inside inner should be 1\n");
        failed++;
    }
    if (hacc_cloud_horizon_edge_alpha(&cfg, 300.0f) != 0.0f) {
        printf("FAIL edge alpha outside outer should be 0\n");
        failed++;
    }
    {
        const float mid = hacc_cloud_horizon_edge_alpha(&cfg, 145.0f);

        if (!(mid > 0.4f && mid < 0.6f)) {
            printf("FAIL edge alpha mid=%g\n", mid);
            failed++;
        }
    }
    {
        const float level = hacc_cloud_horizon_skirt_alpha(&cfg, 100.0f, 0.0f, 2u);
        const float down = hacc_cloud_horizon_skirt_alpha(&cfg, 100.0f, -1.2f, 2u);

        if (!(level > down && level > 0.5f && down >= 0.0f)) {
            printf("FAIL skirt alpha level=%g down=%g\n", level, down);
            failed++;
        }
    }
    if (absf_(hacc_cloud_horizon_fog_mix(&cfg, cfg.fog_near_m)) > 1e-5f) {
        printf("FAIL fog near should be 0\n");
        failed++;
    }
    if (absf_(hacc_cloud_horizon_fog_mix(&cfg, cfg.fog_far_m) - 1.0f) > 1e-5f) {
        printf("FAIL fog far should be 1\n");
        failed++;
    }
    if ((hacc_cloud_horizon_pack_argb(0x112233u, 0.5f) >> 24) != 128u) {
        printf("FAIL pack_argb alpha\n");
        failed++;
    }
    if (failed != 0) {
        printf("test_cloud_horizon: %d FAILED\n", failed);
        return 1;
    }
    printf("test_cloud_horizon OK\n");
    return 0;
}
