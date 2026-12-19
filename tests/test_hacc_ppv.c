/*
 * Host test for the parts of the post-process volumes that need no Dreamcast: the blend of
 * two palette tables, the cycle that keeps a palette bank from being written while a frame
 * that used it can still be on the chip, and the packing of a look into the palette formats.
 *
 * File: tests/test_hacc_ppv.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <stdint.h>
#include <stdio.h>
#include "hacc/effects/post/ppv.h"

#define TEST_BANK_A      2u
#define TEST_BANK_B      3u
#define TEST_FRAMES      12u
#define TEST_HALF_WEIGHT (HACC_PPV_WEIGHT_ONE / 2u)
#define TEST_BYTE_MAX    255u
#define TEST_BYTE_BITS   8u
#define TEST_CHANNELS    4u
/* Packing checks: an impossible entry to start from, and the shape of an ARGB4444 grey. */
#define TEST_PACK_NONE    0xffffffffu
#define TEST_NIBBLE_SHIFT 4u
#define TEST_4444_ALPHA   0xf000u
#define TEST_4444_LEVELS  16u

/* The blend of one channel worked out the plain way, rounded down. */
static uint32_t ref_channel(uint32_t a, uint32_t b, uint32_t weight) {
    return (a * (HACC_PPV_WEIGHT_ONE - weight) + b * weight) >> HACC_PPV_WEIGHT_SHIFT;
}

/* Both ends of a blend are exact and every weight matches the plain blend on each channel. */
static uint32_t test_blend_argb(void) {
    const uint32_t a = 0xff10c040u;
    const uint32_t b = 0x00f02080u;
    uint32_t errs = 0u;
    uint32_t weight;

    if (hacc_ppv_blend_argb(a, b, 0u) != a) {
        printf("FAIL blend at weight 0 is not the first colour\n");
        errs++;
    }
    if (hacc_ppv_blend_argb(a, b, HACC_PPV_WEIGHT_ONE) != b) {
        printf("FAIL blend at weight 256 is not the second colour\n");
        errs++;
    }
    for (weight = 0u; weight <= HACC_PPV_WEIGHT_ONE; weight++) {
        const uint32_t got = hacc_ppv_blend_argb(a, b, weight);
        uint32_t channel;

        for (channel = 0u; channel < TEST_CHANNELS; channel++) {
            const uint32_t shift = channel * TEST_BYTE_BITS;
            const uint32_t want = ref_channel((a >> shift) & TEST_BYTE_MAX,
                                              (b >> shift) & TEST_BYTE_MAX, weight);

            if (((got >> shift) & TEST_BYTE_MAX) != want) {
                printf("FAIL blend weight %lu channel %lu\n", (unsigned long)weight,
                       (unsigned long)channel);
                errs++;
            }
        }
    }
    return errs;
}

/* A table blend applies the colour blend to each of the 256 entries. */
static uint32_t test_blend_table(void) {
    static uint32_t a[HACC_LUT_SIZE];
    static uint32_t b[HACC_LUT_SIZE];
    static uint32_t out[HACC_LUT_SIZE];
    uint32_t errs = 0u;
    uint32_t i;

    for (i = 0u; i < HACC_LUT_SIZE; i++) {
        a[i] = hacc_lut_pack_gray_(i);
        b[i] = hacc_lut_pack_gray_(TEST_BYTE_MAX - i);
    }
    hacc_ppv_blend_table(out, a, b, TEST_HALF_WEIGHT);
    for (i = 0u; i < HACC_LUT_SIZE; i++) {
        if (out[i] != hacc_ppv_blend_argb(a[i], b[i], TEST_HALF_WEIGHT)) {
            printf("FAIL table entry %lu\n", (unsigned long)i);
            errs++;
        }
    }
    return errs;
}

/*
 * With a write wanted every frame, a bank is written only when the last two frames did not
 * draw with it: the frame being built and the frame before it, which the chip may still be
 * rendering.
 */
static uint32_t test_bank_cycle(void) {
    hacc_ppv_banks_t banks;
    uint32_t drawn_last = TEST_BANK_A;
    uint32_t writes = 0u;
    uint32_t errs = 0u;
    uint32_t frame;

    hacc_ppv_banks_init(&banks, TEST_BANK_A, TEST_BANK_B);
    for (frame = 0u; frame < TEST_FRAMES; frame++) {
        if (hacc_ppv_banks_step(&banks)) {
            if (banks.spare == banks.live || banks.spare == drawn_last) {
                printf("FAIL frame %lu writes a bank that is in use\n", (unsigned long)frame);
                errs++;
            }
            hacc_ppv_banks_written(&banks);
            writes++;
        }
        drawn_last = banks.live;
    }
    if (writes != TEST_FRAMES / 2u) {
        printf("FAIL %lu writes in %lu frames, expected one every second frame\n",
               (unsigned long)writes, (unsigned long)TEST_FRAMES);
        errs++;
    }
    return errs;
}

/*
 * A look packs into both palette formats the chip is used with: ARGB8888 unchanged, and
 * ARGB4444 keeping the top 4 bits of each channel, so a 4-bit grade has 16 levels.
 */
static uint32_t test_pack_table(void) {
    static uint32_t table[HACC_LUT_SIZE];
    static uint32_t out[HACC_LUT_SIZE];
    uint32_t levels_seen = 0u;
    uint32_t prev = TEST_PACK_NONE;
    uint32_t errs = 0u;
    uint32_t i;

    for (i = 0u; i < HACC_LUT_SIZE; i++) {
        table[i] = hacc_lut_pack_gray_(i);
    }
    hacc_ppv_pack_table(out, table, HACC_PALETTE_ARGB8888);
    for (i = 0u; i < HACC_LUT_SIZE; i++) {
        if (out[i] != table[i]) {
            printf("FAIL ARGB8888 entry %lu changed\n", (unsigned long)i);
            errs++;
        }
    }
    hacc_ppv_pack_table(out, table, HACC_PALETTE_ARGB4444);
    for (i = 0u; i < HACC_LUT_SIZE; i++) {
        const uint32_t n = i >> TEST_NIBBLE_SHIFT;
        const uint32_t want = TEST_4444_ALPHA | (n << 8) | (n << 4) | n;

        if (out[i] != want) {
            printf("FAIL ARGB4444 entry %lu is %04lx, want %04lx\n", (unsigned long)i,
                   (unsigned long)out[i], (unsigned long)want);
            errs++;
        }
        if (out[i] != prev) {
            levels_seen++;
            prev = out[i];
        }
    }
    if (levels_seen != TEST_4444_LEVELS) {
        printf("FAIL ARGB4444 grey ramp has %lu levels, want %lu\n",
               (unsigned long)levels_seen, (unsigned long)TEST_4444_LEVELS);
        errs++;
    }
    return errs;
}

int main(void) {
    uint32_t errs = 0u;

    errs += test_blend_argb();
    errs += test_blend_table();
    errs += test_bank_cycle();
    errs += test_pack_table();
    if (errs != 0u) {
        printf("test_hacc_ppv: %lu FAILURES\n", (unsigned long)errs);
        return 1;
    }
    printf("test_hacc_ppv: PASS\n");
    return 0;
}
