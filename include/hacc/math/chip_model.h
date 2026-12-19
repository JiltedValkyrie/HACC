/*
 * HACC Math: integer models of how the PowerVR2 rounds, as measured on a console.
 *
 * File: include/hacc/math/chip_model.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * Each function gives the exact 8-bit result the chip writes for one channel, so a probe or
 * a host test can predict a picture pixel for pixel. They are for checking and for building
 * tables at load time, not for drawing. Every rule below matched a console read-back with no
 * difference; the probe scenes that measured it are named with each function.
 *
 * A depth fact kept elsewhere: layers in two vertex formats can get slightly different depth
 * from the same 1/z; see HACC_LAYER_DEPTH_FORMAT_MIX_BIAS in layer_depth.h.
 *
 * A punch-through fact, measured by probe 13: a bump-map texture drawn in the punch-through
 * list keeps a texel when its bump level A = K1 + B(S) is at least the reference (128 in
 * that probe; equal is kept). The grey the chip writes for that texel reads back as A - 1,
 * one below the level it was tested on. Only K2 = 128 and K1 up to 128 were measured.
 * hacc_pbr_pom_bump_cut_word in pbr_material.h builds the cut word from this rule.
 */

#ifndef HACC_MATH_CHIP_MODEL_H
#define HACC_MATH_CHIP_MODEL_H

#include <stdint.h>
#include "blend_alu.h"

/* Bits the blend unit drops from each product of a channel and a weight. */
#define HACC_CHIP_PRODUCT_SHIFT 8u

/* The weight that keeps all of the destination when the source weight is zero. */
#define HACC_CHIP_FULL_WEIGHT   256u

/*
 * A 4-bit texture or palette field as the chip reads it into 8 bits: the field repeated,
 * so 0 stays 0 and 15 becomes 255. Measured by probe 10, scene D1 (a render target read as
 * ARGB4444 gives its RGB exactly). Input 0 to 15.
 */
static inline uint32_t hacc_chip_expand4(uint32_t field4) {
    return (field4 << 4) | field4;
}

/*
 * A 5-bit field (red or blue of RGB565) as the chip reads it into 8 bits: the top bits are
 * repeated into the bottom. Measured by probe 06, the depth-code scenes drawn with the
 * texture alone (REPLACE). Input 0 to 31.
 */
static inline uint32_t hacc_chip_expand5(uint32_t field5) {
    return (field5 << 3) | (field5 >> 2);
}

/* A 6-bit field (green of RGB565) read into 8 bits the same way. Input 0 to 63. */
static inline uint32_t hacc_chip_expand6(uint32_t field6) {
    return (field6 << 2) | (field6 >> 4);
}

/*
 * One channel times a blend weight, as the blend unit does it: the weight counts 255 as 256
 * (hacc_kbyte) and the low 8 bits of the product are dropped. A weight of 255 keeps the
 * channel unchanged. Measured by probes 03 and 04 (the multiply layers and the palette
 * divide) and probe 06, scene S3. Inputs 0 to 255; the result is 0 to 255.
 */
static inline uint32_t hacc_chip_mul(uint32_t channel, uint32_t weight) {
    return (channel * hacc_kbyte(weight)) >> HACC_CHIP_PRODUCT_SHIFT;
}

/*
 * One channel times a full-white colour: a texture drawn with a white vertex colour under
 * MODULATE, or a white polygon weighted by a blend factor (pass the factor after
 * hacc_kbyte). Here 255 is not promoted, so every value from 1 to 255 comes out one step
 * low: 255 gives 254. Drawing with REPLACE instead keeps the texture exact. Measured by
 * probe 06 (the MODULATE depth-code scenes, the invert and doubling layers) and probe 07,
 * scene R1. Input 0 to 256.
 */
static inline uint32_t hacc_chip_white_mul(uint32_t value) {
    return (value * HACC_ALU_CHANNEL_MAX) >> HACC_CHIP_PRODUCT_SHIFT;
}

/*
 * Normal alpha blending (source SRCALPHA, destination INVSRCALPHA) of one channel: the
 * source weight is the alpha with 255 counted as 256, the destination weight is 256 minus
 * that, and the low 8 bits of each product are dropped before the two are added. Alpha 255
 * gives the source exactly and alpha 0 the destination exactly. Measured by probe 11:
 * every blended sample of scene B and every pixel of the 8-layer and 15-layer stacks of
 * scenes C and D. Inputs 0 to 255; the result is 0 to 255.
 */
static inline uint32_t hacc_chip_alpha_blend(uint32_t src, uint32_t dst, uint32_t alpha) {
    const uint32_t src_weight = hacc_kbyte(alpha);
    const uint32_t dst_weight = HACC_CHIP_FULL_WEIGHT - src_weight;

    return ((src * src_weight) >> HACC_CHIP_PRODUCT_SHIFT) +
           ((dst * dst_weight) >> HACC_CHIP_PRODUCT_SHIFT);
}

#endif /* HACC_MATH_CHIP_MODEL_H */
