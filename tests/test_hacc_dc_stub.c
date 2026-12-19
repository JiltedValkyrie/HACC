/*
 * Host test for the thermal pass, compiled as if for the Dreamcast against the stand-in
 * KallistiOS header in tests/host_stubs, so the colour clamp registers can be read back.
 *
 * File: tests/test_hacc_dc_stub.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#define _arch_dreamcast 1

#include <stdint.h>
#include <stdio.h>
#include "hacc/effects/post/thermal.h"

uint32_t test_pvr_regs[TEST_PVR_REG_BYTES / 4u];

/* Clamp bounds that make the hard steps: lo above hi. */
#define TEST_THERMAL_LO 0x00c0c0c0u
#define TEST_THERMAL_HI 0x00404040u

/* Rectangle and texture coordinates handed to the thermal pass. */
#define TEST_THERMAL_W   64.0f
#define TEST_THERMAL_H   48.0f
#define TEST_THERMAL_UV  1.0f
#define TEST_THERMAL_THR 0x00808080u

/* The thermal pass sets the colour clamp, and hacc_fx_thermal_end opens it again. */
uint32_t test_thermal_end(void) {
    hacc_fx_thermal_t fx;
    uint32_t errs = 0u;

    PVR_SET(PVR_COLOR_CLAMP_MIN, HACC_CLAMP_OPEN_LO);
    PVR_SET(PVR_COLOR_CLAMP_MAX, HACC_CLAMP_OPEN_HI);

    hacc_fx_thermal_emit(&fx, TEST_THERMAL_W, TEST_THERMAL_H, TEST_THERMAL_UV, TEST_THERMAL_UV,
                         TEST_THERMAL_LO, TEST_THERMAL_HI, TEST_THERMAL_THR);
    if (PVR_GET(PVR_COLOR_CLAMP_MIN) != TEST_THERMAL_LO ||
        PVR_GET(PVR_COLOR_CLAMP_MAX) != TEST_THERMAL_HI) {
        printf("FAIL thermal emit does not leave the clamp set\n");
        errs++;
    }

    hacc_fx_thermal_end();
    if (PVR_GET(PVR_COLOR_CLAMP_MIN) != HACC_CLAMP_OPEN_LO ||
        PVR_GET(PVR_COLOR_CLAMP_MAX) != HACC_CLAMP_OPEN_HI) {
        printf("FAIL thermal end does not open the clamp\n");
        errs++;
    }

    hacc_fx_thermal_end();
    if (PVR_GET(PVR_COLOR_CLAMP_MIN) != HACC_CLAMP_OPEN_LO ||
        PVR_GET(PVR_COLOR_CLAMP_MAX) != HACC_CLAMP_OPEN_HI) {
        printf("FAIL thermal end twice changes the clamp\n");
        errs++;
    }
    return errs;
}
