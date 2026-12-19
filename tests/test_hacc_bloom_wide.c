/*
 * Host test for the wide bloom's sampling ranges and edge feather. For every pass of the
 * bloom at the sizes the demos use, it walks each drawn pixel and each tap and checks that
 * the bilinear sample stays inside the picture rendered into the source texture, where the
 * texture is larger than the picture. It also checks the feather's grid and colour mix.
 *
 * File: tests/test_hacc_bloom_wide.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define HACC_BLOOM_WIDE_HOST
#include "hacc/effects/post/bloom_wide.h"

/* Slack for float rounding, in texels and in pixels. */
#define TEST_EPS            0.001f
#define TEST_FEATHER_PX     16.0f
#define TEST_SCREEN_W       640.0f
#define TEST_SCREEN_H       480.0f
#define TEST_TINT_TOP       0xffffede6u
#define TEST_TINT_BOT       0xffffdfd6u

/* One direction of one pass: picture and texture size of the source, drawn size, tap. */
typedef struct test_axis {
    const char *name;
    float       content;
    float       tex;
    float       dst;
    float       tap;
} test_axis_t;

static int failures;

static void check(bool ok, const char *what) {
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

/*
 * Walk every drawn pixel of one axis. A pixel centre at i + 0.5 samples the source at
 * s = lo * tex + (i + 0.5) * (hi - lo) * tex / dst texels; each tap moves it by up to tap,
 * and bilinear filtering reads half a texel either side.
 */
static void check_axis(const test_axis_t *a) {
    float lo;
    float hi;
    float worst_low = 1.0e9f;
    float worst_high = -1.0e9f;
    uint32_t i;

    hacc_bloom_wide_range(a->content, a->tex, a->dst, a->tap, &lo, &hi);
    if (a->content >= a->tex) {
        check(lo == 0.0f && hi == 1.0f, a->name);
        printf("%-22s picture fills texture: clamp is the picture edge\n", a->name);
        return;
    }
    for (i = 0u; i < (uint32_t)a->dst; i++) {
        const float step = (hi - lo) * a->tex / a->dst;
        const float s = lo * a->tex + ((float)i + 0.5f) * step;
        const float low = s - a->tap - HACC_BLOOM_BILINEAR_REACH;
        const float high = s + a->tap + HACC_BLOOM_BILINEAR_REACH;

        if (low < worst_low) {
            worst_low = low;
        }
        if (high > worst_high) {
            worst_high = high;
        }
    }
    printf("%-22s reach %.3f .. %.3f of 0 .. %.0f texels\n", a->name, worst_low,
           worst_high, a->content);
    check(worst_low >= -TEST_EPS, a->name);
    check(worst_high <= a->content + TEST_EPS, a->name);
}

/* The passes of tatooine_bloom_640, the bloom's main user, in both directions. */
static void test_ranges(void) {
    const float tap = HACC_BLOOM_TAP_OFFSET_TEXELS;
    const test_axis_t axes[] = {
        { "blur1 hi u",          96.0f, 128.0f,  48.0f, tap  },
        { "blur1 hi v",          64.0f,  64.0f,  32.0f, tap  },
        { "blur2 mid u",         48.0f,  64.0f,  24.0f, tap  },
        { "blur2 mid v",         32.0f,  32.0f,  16.0f, tap  },
        { "blur3 lo u",          24.0f,  32.0f,  12.0f, tap  },
        { "blur3 lo v",          16.0f,  32.0f,   8.0f, tap  },
        { "combine mid u",       48.0f,  64.0f,  48.0f, 0.0f },
        { "combine mid v",       32.0f,  32.0f,  32.0f, 0.0f },
        { "combine lo u",        24.0f,  32.0f,  48.0f, 0.0f },
        { "combine lo v",        16.0f,  32.0f,  32.0f, 0.0f },
        { "combine ultra u",     12.0f,  32.0f,  48.0f, 0.0f },
        { "combine ultra v",      8.0f,  32.0f,  32.0f, 0.0f },
        { "composite comb u",    48.0f,  64.0f, 640.0f, 0.0f },
        { "composite comb v",    32.0f,  32.0f, 480.0f, 0.0f },
    };
    uint32_t k;

    for (k = 0u; k < sizeof axes / sizeof axes[0]; k++) {
        check_axis(&axes[k]);
    }
}

/* The 3 x 3 grid at a 16-pixel border, and a 0 border falling back to the single quad. */
static void test_feather(void) {
    float xs[HACC_BLOOM_FEATHER_LINES];
    float ys[HACC_BLOOM_FEATHER_LINES];
    float down[HACC_BLOOM_FEATHER_LINES];
    const float want_x[HACC_BLOOM_FEATHER_LINES] = { 0.0f, 16.0f, 624.0f, 640.0f };
    const float want_y[HACC_BLOOM_FEATHER_LINES] = { 0.0f, 16.0f, 464.0f, 480.0f };
    uint32_t inner = 0u;
    uint32_t i;
    uint32_t j;

    hacc_bloom_wide_feather_grid(TEST_SCREEN_W, TEST_SCREEN_H, TEST_FEATHER_PX, xs, ys, down);
    for (i = 0u; i < HACC_BLOOM_FEATHER_LINES; i++) {
        check(xs[i] == want_x[i], "feather x line");
        check(ys[i] == want_y[i], "feather y line");
        check(down[i] * TEST_SCREEN_H > ys[i] - TEST_EPS, "feather share low");
        check(down[i] * TEST_SCREEN_H < ys[i] + TEST_EPS, "feather share high");
        for (j = 0u; j < HACC_BLOOM_FEATHER_LINES; j++) {
            if (hacc_bloom_wide_feather_inner(i) && hacc_bloom_wide_feather_inner(j)) {
                inner++;
            }
        }
    }
    check(inner == 4u, "four inner vertices keep the full bloom");
    check(hacc_bloom_wide_feather_on(TEST_FEATHER_PX), "16 px border draws the grid");
    check(!hacc_bloom_wide_feather_on(0.0f), "0 px border draws the single quad");

    check(hacc_bloom_wide_argb_mix(TEST_TINT_TOP, TEST_TINT_BOT, 0.0f) == TEST_TINT_TOP,
          "mix at 0 is the top tint");
    check(hacc_bloom_wide_argb_mix(TEST_TINT_TOP, TEST_TINT_BOT, 1.0f) == TEST_TINT_BOT,
          "mix at 1 is the bottom tint");
    check(hacc_bloom_wide_argb_mix(0xff000000u, 0xff0000ffu, 0.5f) == 0xff000080u,
          "mix halfway rounds to the nearest level");
}

int main(void) {
    test_ranges();
    test_feather();
    if (failures != 0) {
        printf("test_hacc_bloom_wide: %d FAILED\n", failures);
        return 1;
    }
    printf("test_hacc_bloom_wide: PASS\n");
    return 0;
}
