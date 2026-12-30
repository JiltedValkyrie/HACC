/*
 * Host unit tests for include/hacc/hybrid/cel_ramp.h. A small model of the chip looks the
 * ramp up between texels and works out pixel = texture * argb + oargb.
 *
 * File: tests/test_cel_ramp.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <sh4zam/shz_sh4zam.h>
#include "hacc/hybrid/cel_ramp.h"
#include "hacc/math/chip_model.h"

#define TEST_STEPS          1000u
#define TEST_LIGHT_FROM     (-0.6f)
#define TEST_LIGHT_TO       1.0f
#define TEST_THRESHOLD      0.5f
#define TEST_TEXEL          (1.0f / (float)HACC_CEL_RAMP_WIDTH)
#define TEST_SOFT           0.25f
#define TEST_FACING         1.0f
#define TEST_NEAR           0.0001f
#define TEST_DIM_LIMIT      2u
#define TEST_WIDE_LIMIT     4u

static const hacc_cel_palette_t WIDE = {
    0x404860u, 0xa0a0b0u, 0xffffffu, 0u, 0.3f, 0.7f, 0.0f
};
static const hacc_cel_palette_t DIM = {
    0x1a1c26u, 0x24262fu, 0x34343au, 0u, 0.3f, 0.7f, 0.0f
};
static const hacc_cel_palette_t TWO_TONE = {
    0x000000u, 0x000000u, 0xffffffu, 0u, TEST_THRESHOLD, TEST_THRESHOLD, 0.0f
};
static const uint32_t SURFACES[] = { 0xffffffu, 0xe8b888u, 0x3060c0u, 0x000000u };

#define TEST_SURFACES (sizeof(SURFACES) / sizeof(SURFACES[0]))

/* One channel of a texel as the chip reads it. */
static uint32_t texel_channel(uint16_t texel, uint32_t shift) {
    if (shift == HACC_CEL_RAMP_R_SHIFT) {
        return hacc_chip_expand5((texel >> HACC_CEL_RAMP_R565) & HACC_CEL_RAMP_5BIT_MAX);
    }
    if (shift == HACC_CEL_RAMP_G_SHIFT) {
        return hacc_chip_expand6((texel >> HACC_CEL_RAMP_G565) & HACC_CEL_RAMP_6BIT_MAX);
    }
    return hacc_chip_expand5((texel >> HACC_CEL_RAMP_B565) & HACC_CEL_RAMP_5BIT_MAX);
}

/* The texture at u, clamped at both ends and blended between texels. */
static uint32_t chip_sample(const hacc_cel_ramp_t *ramp, float u) {
    const float last = (float)(HACC_CEL_RAMP_WIDTH - 1u);
    const float at = shz_clampf(u * (float)HACC_CEL_RAMP_WIDTH - 0.5f, 0.0f, last);
    const uint32_t left = (uint32_t)at;
    const uint32_t right = left + (left < HACC_CEL_RAMP_WIDTH - 1u);
    const float part = at - (float)left;
    uint32_t out = 0u;
    uint32_t shift;

    for (shift = 0u; shift <= 16u; shift += 8u) {
        const float a = (float)texel_channel(ramp->texels[left], shift);
        const float b = (float)texel_channel(ramp->texels[right], shift);

        out |= (uint32_t)(a + (b - a) * part + 0.5f) << shift;
    }
    return out;
}

/*
 * The drawn pixel. The texture times the vertex colour drops the low 8 bits and does not
 * count 255 as 256, as measured for hacc_chip_white_mul.
 */
static uint32_t chip_pixel(const hacc_cel_ramp_t *ramp, hacc_cel_ramp_tint_t tint, float u) {
    const uint32_t texture = chip_sample(ramp, u);
    uint32_t product = 0u;
    uint32_t shift;

    for (shift = 0u; shift <= 16u; shift += 8u) {
        const uint32_t channel = (texture >> shift) & 255u;
        const uint32_t colour = (tint.argb >> shift) & 255u;

        product |= ((channel * colour) >> HACC_CHIP_PRODUCT_SHIFT) << shift;
    }
    return hacc_cel_add_rgb_(product, tint.oargb);
}

/* The largest difference of any channel. */
static uint32_t colour_error(uint32_t a, uint32_t b) {
    uint32_t worst = 0u;
    uint32_t shift;

    for (shift = 0u; shift <= 16u; shift += 8u) {
        const uint32_t x = (a >> shift) & 255u;
        const uint32_t y = (b >> shift) & 255u;
        const uint32_t diff = x > y ? x - y : y - x;

        if (diff > worst) {
            worst = diff;
        }
    }
    return worst;
}

/* The drawn colour is the surface times the ramp, within the limit, on every surface. */
static uint32_t test_colours(const hacc_cel_palette_t *pal, uint32_t limit, const char *name) {
    uint32_t colours[HACC_CEL_RAMP_WIDTH];
    hacc_cel_ramp_t ramp;
    uint32_t worst = 0u;
    uint32_t s;
    uint32_t i;

    hacc_cel_ramp_bands(colours, pal, 0.1f);
    hacc_cel_ramp_split(&ramp, colours);
    for (s = 0u; s < TEST_SURFACES; s++) {
        const hacc_cel_ramp_tint_t tint = hacc_cel_ramp_tint(&ramp.ends, SURFACES[s]);

        for (i = 0u; i < HACC_CEL_RAMP_WIDTH; i++) {
            const float u = ((float)i + 0.5f) * TEST_TEXEL;
            const uint32_t want = hacc_cel_mul_rgb_(colours[i], SURFACES[s]);
            const uint32_t diff = colour_error(chip_pixel(&ramp, tint, u), want);

            if (diff > worst) {
                worst = diff;
            }
        }
    }
    printf("%s ramp: largest colour error %u of 255\n", name, (unsigned)worst);
    if (worst > limit) {
        printf("FAIL %s ramp error is over %u\n", name, (unsigned)limit);
        return 1u;
    }
    return 0u;
}

/* Away from its lines a sharp ramp has the bands of hacc_cel_shade_rgb. */
static uint32_t test_bands(void) {
    uint32_t colours[HACC_CEL_RAMP_WIDTH];
    uint32_t i;

    hacc_cel_ramp_bands(colours, &WIDE, 0.0f);
    for (i = 0u; i < HACC_CEL_RAMP_WIDTH; i++) {
        const float light = ((float)i + 0.5f) * TEST_TEXEL;
        const uint32_t band = hacc_cel_shade_rgb(&WIDE, light, TEST_FACING, 0xffffffu);
        const uint32_t ramp = HACC_COL_BLACK | hacc_cel_mul_rgb_(0xffffffu, colours[i]);

        if (shz_fabsf(light - WIDE.mid_thr) < TEST_TEXEL ||
            shz_fabsf(light - WIDE.lit_thr) < TEST_TEXEL) {
            continue;
        }
        if (ramp != band) {
            printf("FAIL texel %u is %08x and not its band's %08x\n", (unsigned)i,
                   (unsigned)ramp, (unsigned)band);
            return 1u;
        }
    }
    return 0u;
}

/* A soft line is as wide as asked for: mixed colours within it, whole bands outside it. */
static uint32_t test_soft(void) {
    uint32_t colours[HACC_CEL_RAMP_WIDTH];
    uint32_t i;

    hacc_cel_ramp_bands(colours, &TWO_TONE, TEST_SOFT);
    for (i = 0u; i < HACC_CEL_RAMP_WIDTH; i++) {
        const float light = ((float)i + 0.5f) * TEST_TEXEL;
        const bool inside = shz_fabsf(light - TEST_THRESHOLD) < TEST_SOFT * 0.5f;
        const bool mixed = colours[i] != TWO_TONE.shadow_rgb && colours[i] != TWO_TONE.lit_rgb;

        if (inside != mixed) {
            printf("FAIL the soft line is wrong at texel %u\n", (unsigned)i);
            return 1u;
        }
    }
    return 0u;
}

/* The tint is opaque and spreads the ramp's ends over the surface colour. */
static uint32_t test_tint(void) {
    const hacc_cel_ramp_ends_t ends = { 0x204060u, 0x808080u };
    const hacc_cel_ramp_tint_t tint = hacc_cel_ramp_tint(&ends, 0xff8000u);

    if (tint.argb != 0xff804000u || tint.oargb != 0x00202000u) {
        printf("FAIL tint %08x %08x\n", (unsigned)tint.argb, (unsigned)tint.oargb);
        return 1u;
    }
    return 0u;
}

/* u is the cosine of the angle to the light, and stays below 0 on the far side. */
static uint32_t test_u(void) {
    const shz_vec3_t normal = shz_vec3_init(0.0f, 0.0f, 1.0f);
    const shz_vec3_t near_side = shz_vec3_init(0.6f, 0.0f, 0.8f);
    const shz_vec3_t far_side = shz_vec3_init(0.6f, 0.0f, -0.8f);

    if (shz_fabsf(hacc_cel_ramp_u(normal, near_side) - 0.8f) > TEST_NEAR ||
        shz_fabsf(hacc_cel_ramp_u(normal, far_side) + 0.8f) > TEST_NEAR) {
        printf("FAIL u\n");
        return 1u;
    }
    return 0u;
}

/* A flat ramp has nothing to stretch: every texel is 0 and the offset holds the colour. */
static uint32_t test_flat(void) {
    uint32_t colours[HACC_CEL_RAMP_WIDTH];
    hacc_cel_ramp_t ramp;
    uint32_t i;

    for (i = 0u; i < HACC_CEL_RAMP_WIDTH; i++) {
        colours[i] = 0x336699u;
    }
    hacc_cel_ramp_split(&ramp, colours);
    if (ramp.ends.low_rgb != 0x336699u || ramp.ends.rise_rgb != 0u || ramp.texels[0] != 0u) {
        printf("FAIL flat ramp\n");
        return 1u;
    }
    return 0u;
}

/* Every row of the texture is the same. */
static uint32_t test_rows(void) {
    uint32_t colours[HACC_CEL_RAMP_WIDTH];
    hacc_cel_ramp_t ramp;
    uint32_t i;

    hacc_cel_ramp_bands(colours, &WIDE, 0.1f);
    hacc_cel_ramp_split(&ramp, colours);
    for (i = 0u; i < HACC_CEL_RAMP_TEXELS; i++) {
        if (ramp.texels[i] != ramp.texels[i % HACC_CEL_RAMP_WIDTH]) {
            printf("FAIL texel %u differs from the first row\n", (unsigned)i);
            return 1u;
        }
    }
    return 0u;
}

/* A second light: none changes nothing, and its colour goes on top and stops at white. */
static uint32_t test_second_light(void) {
    const hacc_cel_ramp_ends_t ends = { 0x204060u, 0x808080u };
    const uint32_t low = hacc_cel_ramp_tint(&ends, 0xffffffu).oargb;

    if (hacc_cel_ramp_add(low, 0u) != low || hacc_cel_ramp_add(low, 0x1010f0u) != 0x3050ffu) {
        printf("FAIL second light\n");
        return 1u;
    }
    return 0u;
}

/*
 * Across a triangle edge whose light runs from below 0 to 1, the line lies where the light
 * crosses the threshold and is about a texel wide.
 */
static uint32_t test_line(void) {
    uint32_t colours[HACC_CEL_RAMP_WIDTH];
    hacc_cel_ramp_t ramp;
    hacc_cel_ramp_tint_t tint;
    float first = TEST_LIGHT_TO;
    float last = TEST_LIGHT_FROM;
    uint32_t i;

    hacc_cel_ramp_bands(colours, &TWO_TONE, 0.0f);
    hacc_cel_ramp_split(&ramp, colours);
    tint = hacc_cel_ramp_tint(&ramp.ends, 0xffffffu);
    for (i = 0u; i <= TEST_STEPS; i++) {
        const float part = (float)i / (float)TEST_STEPS;
        const float light = TEST_LIGHT_FROM + (TEST_LIGHT_TO - TEST_LIGHT_FROM) * part;
        const uint32_t green = (chip_pixel(&ramp, tint, light) >> 8) & 255u;

        if (green > 25u && light < first) {
            first = light;
        }
        if (green < 230u) {
            last = light;
        }
    }
    printf("line from light %.3f to %.3f\n", (double)first, (double)last);
    if (first < TEST_THRESHOLD - TEST_TEXEL || last > TEST_THRESHOLD + TEST_TEXEL) {
        printf("FAIL the line is wide or in the wrong place\n");
        return 1u;
    }
    return 0u;
}

int main(void) {
    uint32_t errs = 0u;

    errs += test_colours(&WIDE, TEST_WIDE_LIMIT, "wide");
    errs += test_colours(&DIM, TEST_DIM_LIMIT, "dim");
    errs += test_bands();
    errs += test_soft();
    errs += test_tint();
    errs += test_u();
    errs += test_flat();
    errs += test_rows();
    errs += test_second_light();
    errs += test_line();
    if (errs != 0u) {
        printf("cel_ramp: %u tests failed\n", (unsigned)errs);
        return 1;
    }
    printf("cel_ramp: all tests passed\n");
    return 0;
}
