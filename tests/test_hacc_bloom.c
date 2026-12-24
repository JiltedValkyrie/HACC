/* HACC Shader Language by Jilted Valkyrie, 2027. MIT License. */
#include <assert.h>
#include <stdio.h>
#include "hacc/effects/post/bloom.h"

/* Decode the texture address back into a bank and a linear RGB565 pixel. */
static void check_frame(unsigned height, unsigned bank) {
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < 640; x += HACC_BLOOM_STEP) {
            for (unsigned tap = 0; tap < HACC_BLOOM_TAPS; ++tap) {
                const unsigned src = hacc_bloom_source(x, tap);
                assert(src < 640 && !(src & 1));
                const unsigned sample = x + tap * 16u;
                assert(src == (sample == 640 ? 638 : sample));
                const unsigned u = hacc_bloom_u(src, bank);
                const unsigned v = hacc_bloom_v(src, y);
                assert(u + 1 < 640 && v < 1024);
                for (unsigned lane = 0; lane < 2; ++lane) {
                    const unsigned index = v * 640 + u + lane;
                    assert(((index >> 1) & 1) == bank);
                    assert((index / 4) * 2 + index % 2 == y * 640 + src + lane);
                }
            }
        }
    }
}

int main(void) {
    for (unsigned bank = 0; bank < 2; ++bank) {
        check_frame(360, bank);
        check_frame(480, bank);
    }
    assert(hacc_bloom_half(0xff0103ffu) == 0xff00017fu);
    hacc_bloom_rect_t r = { .x0 = 224, .x1 = 512, .y0 = 64, .y1 = 320 };
    assert(hacc_bloom_valid_rect(r, 480));
    assert(!hacc_bloom_valid_rect(r, 300));
    r.x0++;
    assert(!hacc_bloom_valid_rect(r, 480));
    r.x0 = 512;
    assert(!hacc_bloom_valid_rect(r, 480));
    r.x0 = 0;
    r.y0 = 300;
    assert(!hacc_bloom_valid_rect(r, 480));
    assert(HACC_BLOOM_ENTRIES == 362);
    puts("Bloom RGB565 bank and row mapping passed");
    return 0;
}
