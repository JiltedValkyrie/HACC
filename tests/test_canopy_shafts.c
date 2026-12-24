/* HACC host test: verify canopy_shafts.h sun vis, ribbon eval, and gas contact fade. */
#include <stdint.h>
#include <stdio.h>

#include "hacc/effects/volume/canopy_shafts.h"

int main(void) {
    hacc_canopy_shaft_cfg_t cfg;
    hacc_canopy_shaft_ribbon_t r0;
    hacc_canopy_shaft_ribbon_t r4;
    int failed = 0;

    hacc_canopy_shaft_defaults(&cfg);
    if (cfg.count != 5u) {
        printf("FAIL default shaft count=%u\n", (unsigned)cfg.count);
        failed++;
    }
    {
        const float v_away = hacc_canopy_sun_vis(-1.0f, 0.35f);
        const float v_toward = hacc_canopy_sun_vis(1.0f, 0.35f);

        if (v_away < 0.34f || v_away > 0.36f || v_toward < 0.99f) {
            printf("FAIL sun_vis away=%g toward=%g\n", v_away, v_toward);
            failed++;
        }
    }
    hacc_canopy_shaft_eval(&cfg, 0u, 1.0f, 0.8f, 640.0f, 360.0f, &r0);
    hacc_canopy_shaft_eval(&cfg, 4u, 1.0f, 0.8f, 640.0f, 360.0f, &r4);
    if (!(r4.top_x > r0.top_x)) {
        printf("FAIL ribbons not ordered left-to-right\n");
        failed++;
    }
    if ((r0.bot_argb >> 24) != 0u || (r0.top_argb >> 24) == 0u) {
        printf("FAIL ribbon vertical alpha fade invalid\n");
        failed++;
    }
    if (hacc_canopy_gas_fade(0.1f, 2.0f, 20.0f, 0.7f) != 0.0f) {
        printf("FAIL gas near clamp failed\n");
        failed++;
    }
    if (hacc_canopy_gas_fade(25.0f, 2.0f, 20.0f, 0.7f) != 0.0f) {
        printf("FAIL gas far clamp failed\n");
        failed++;
    }
    if (!(hacc_canopy_gas_fade(3.0f, 2.0f, 20.0f, 0.7f) > 0.4f)) {
        printf("FAIL gas mid fade too low\n");
        failed++;
    }
    {
        const float sl_pos = hacc_canopy_shaft_slant_from_sun(0.5f, 0.8f, 110.0f);
        const float sl_neg = hacc_canopy_shaft_slant_from_sun(-0.5f, 0.8f, 110.0f);

        if (!(sl_pos < 0.0f && sl_neg > 0.0f)) {
            printf("FAIL shaft slant signs pos=%g neg=%g\n", sl_pos, sl_neg);
            failed++;
        }
    }
    if (failed != 0) {
        printf("test_canopy_shafts: %d FAILED\n", failed);
        return 1;
    }
    printf("test_canopy_shafts OK\n");
    return 0;
}
