/* HACC host test: verify tac_thermal.h palette ramps and grain/scanline tile. */
#include <stdint.h>
#include <stdio.h>

#include "hacc/effects/post/tac_thermal.h"

int main(void) {
    uint32_t cold[HACC_TAC_PAL_ENTRIES];
    uint32_t hot[HACC_TAC_PAL_ENTRIES];
    uint32_t nvg[HACC_TAC_PAL_ENTRIES];
    uint16_t grain[HACC_TAC_GRAIN_SIZE * HACC_TAC_GRAIN_SIZE];
    uint32_t i;
    int failed = 0;

    hacc_tac_thermal_cold_ramp(cold);
    hacc_tac_thermal_hot_ramp(hot);
    hacc_tac_nvg_ramp(nvg);
    hacc_tac_visor_build_grain(grain, 0x12345678u);

    for (i = 0u; i < HACC_TAC_PAL_ENTRIES; i++) {
        if ((cold[i] >> 24) != 0xFFu || (hot[i] >> 24) != 0xFFu || (nvg[i] >> 24) != 0xFFu) {
            printf("FAIL alpha i=%u\n", i);
            failed++;
        }
    }
    /* Hot ramp peak must be brighter than cold ramp peak. */
    if (((hot[255] >> 16) & 0xFFu) <= ((cold[255] >> 16) & 0xFFu)) {
        printf("FAIL hot peak not brighter than cold\n");
        failed++;
    }
    /* NVG knee: index 31 must hit boosted green = 192. */
    if (((nvg[31] >> 8) & 0xFFu) != 192u) {
        printf("FAIL nvg knee g=%u expected 192\n", (nvg[31] >> 8) & 0xFFu);
        failed++;
    }
    /* Scanlines every 4 rows must have higher alpha than non-scanline rows. */
    {
        uint32_t scan_a = 0u;
        uint32_t body_a = 0u;
        uint32_t y, x;

        for (y = 0u; y < HACC_TAC_GRAIN_SIZE; y++) {
            for (x = 0u; x < HACC_TAC_GRAIN_SIZE; x++) {
                uint32_t a = (grain[y * HACC_TAC_GRAIN_SIZE + x] >> 12) & 0xFu;

                if ((y % HACC_TAC_SCANLINE_STEP) == 0u) {
                    scan_a += a;
                } else {
                    body_a += a;
                }
            }
        }
        if (scan_a * 3u <= body_a) {
            printf("FAIL scanline alpha avg not above body\n");
            failed++;
        }
    }
    if (failed != 0) {
        printf("test_tac_thermal: %d FAILED\n", failed);
        return 1;
    }
    printf("test_tac_thermal OK\n");
    return 0;
}
