/*
 * HACC Math: Hardware PVR_COLOR_CLAMP step comparator (when lo > hi per channel).
 *
 * File: include/hacc/math/compare.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_MATH_COMPARE_H
#define HACC_MATH_COMPARE_H

#include <stdint.h>

/* Clamp bounds that let every colour through unchanged. */
#define HACC_CLAMP_OPEN_LO 0x00000000u
#define HACC_CLAMP_OPEN_HI 0xffffffffu

/*
 * CPU reference for the colour clamp on one 8-bit channel, as measured on Holly 2.42. The
 * chip tests the upper bound first, so with lo > hi the clamp becomes a step: a channel
 * above hi gives hi, and every other channel gives lo.
 */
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

/*
 * Set the colour clamp registers. Polygons whose header has colour clamp enabled are clamped
 * per channel to lo_rgb..hi_rgb. The chip reads these registers when it renders a scene, not
 * when polygons are queued, so keep them set until that render has finished.
 */
static inline void hacc_clamp_step_set(uint32_t lo_rgb, uint32_t hi_rgb) {
    PVR_SET(PVR_COLOR_CLAMP_MIN, lo_rgb);
    PVR_SET(PVR_COLOR_CLAMP_MAX, hi_rgb);
}

/* Reset the colour clamp registers so nothing is clamped. */
static inline void hacc_clamp_open(void) {
    PVR_SET(PVR_COLOR_CLAMP_MIN, HACC_CLAMP_OPEN_LO);
    PVR_SET(PVR_COLOR_CLAMP_MAX, HACC_CLAMP_OPEN_HI);
}
#endif

#endif
