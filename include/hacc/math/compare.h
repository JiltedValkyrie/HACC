/*
 * HACC Math: Hardware PVR_COLOR_CLAMP step comparator (when lo > hi per channel).
 */

#ifndef HACC_MATH_COMPARE_H
#define HACC_MATH_COMPARE_H

#include <stdint.h>

#define HACC_CLAMP_OPEN_LO 0x00000000u
#define HACC_CLAMP_OPEN_HI 0xffffffffu

/* Verified Holly 2.42 per-channel clamp behavior for both normal and inverted bounds. */
static inline uint32_t hacc_clamp_step_ref_u8(uint8_t c, uint8_t lo, uint8_t hi) {
    if (c > hi) {
        return hi;
    }
    if (c < lo) {
        return lo;
    }
    return c;
}

#ifdef _arch_dreamcast
#include <kos.h>

static inline void hacc_clamp_step_set(uint32_t lo_rgb, uint32_t hi_rgb) {
    PVR_SET(PVR_COLOR_CLAMP_MIN, lo_rgb);
    PVR_SET(PVR_COLOR_CLAMP_MAX, hi_rgb);
}

static inline void hacc_clamp_open(void) {
    PVR_SET(PVR_COLOR_CLAMP_MIN, HACC_CLAMP_OPEN_LO);
    PVR_SET(PVR_COLOR_CLAMP_MAX, HACC_CLAMP_OPEN_HI);
}
#endif

#endif
