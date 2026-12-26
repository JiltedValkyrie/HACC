/*
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 * Screen bloom for double-buffered RGB565. See wiki/bloom.md for the frame contract.
 */
#ifndef HACC_EFFECTS_POST_BLOOM_H
#define HACC_EFFECTS_POST_BLOOM_H

#include <stdbool.h>
#include <stdint.h>

#define HACC_BLOOM_WIDTH 640u
#define HACC_BLOOM_SIDE 1024u
#define HACC_BLOOM_HALF (HACC_BLOOM_WIDTH / 2u)
#define HACC_BLOOM_PAIR 2u
#define HACC_BLOOM_STEP 16u
#define HACC_BLOOM_TAPS 2u
#define HACC_BLOOM_LAYERS 6u
/* Two textured passes, three rectangles and a cutoff grid of three eight-vertex strips. */
#define HACC_BLOOM_ENTRIES (2u * (1u + 4u * (HACC_BLOOM_WIDTH / HACC_BLOOM_STEP)) + 40u)

/* In the texture view, pairs from the two banks alternate. Each screen row occupies
   two texture rows at stride 640. Never interpolate across a pair boundary. */
static inline unsigned hacc_bloom_u(unsigned x, unsigned bank) {
    return (x % HACC_BLOOM_HALF) * 2u + bank * HACC_BLOOM_PAIR;
}

static inline unsigned hacc_bloom_v(unsigned x, unsigned y) {
    return y * 2u + (x >= HACC_BLOOM_HALF);
}

/* The last span ends just beyond the screen. Hold its final complete bank pair. */
static inline unsigned hacc_bloom_source(unsigned x, unsigned tap) {
    const unsigned column = x + tap * HACC_BLOOM_STEP;
    return column < HACC_BLOOM_WIDTH ? column : HACC_BLOOM_WIDTH - HACC_BLOOM_PAIR;
}

typedef struct hacc_bloom_rect {
    unsigned x0;
    unsigned y0;
    unsigned x1;
    unsigned y1;
} hacc_bloom_rect_t;

static inline bool hacc_bloom_valid_rect(hacc_bloom_rect_t r, unsigned height) {
    return r.x0 < r.x1 && r.x1 <= HACC_BLOOM_WIDTH && r.y0 < r.y1 && r.y1 <= height &&
           r.x0 % HACC_BLOOM_STEP == 0u && r.x1 % HACC_BLOOM_STEP == 0u &&
           r.x1 - r.x0 >= 2u * HACC_BLOOM_STEP && r.y1 - r.y0 > 2u * HACC_BLOOM_STEP;
}

/* kosmos:node
   id: hacc.bloom.half
   title: Bloom half ARGB
   call: hacc_bloom_half
   stage: pure
   arg: rgb int "ARGB" default=0
   out: return int "Half ARGB"
*/
/* Limit total feedback to half the input. Threshold follows tint and gain. */
static inline uint32_t hacc_bloom_half(uint32_t rgb) {
    return 0xff000000u | ((rgb & 0x00fefefeu) >> 1);
}

#ifdef _arch_dreamcast
#include "../../math/blend_alu.h"
#include "../../math/sample.h"

typedef struct hacc_bloom {
    hacc_alu_t alu;
    hacc_sampler_t sampler;
    pvr_ptr_t base;
    unsigned height;
    hacc_bloom_rect_t rect;
} hacc_bloom_t;

/* kosmos:node
   id: hacc.bloom.init
   title: Bloom init
   call: hacc_bloom_init
   stage: setup
   arg: fx runtime
   arg: width int "Width" default=640
   arg: height int "Height" default=480
   out: return bool "Ready"
*/
/* Call once after video setup, with the PVR idle. Stride is global to all X32 textures. */
static inline bool hacc_bloom_init(hacc_bloom_t *fx, unsigned width, unsigned height) {
    if (!fx) {
        return false;
    }
    fx->height = 0u;
    if (width != HACC_BLOOM_WIDTH || height <= 2u * HACC_BLOOM_STEP ||
        height > HACC_BLOOM_SIDE / 2u || !vid_mode || vid_mode->pm != PM_RGB565 ||
        vid_mode->width != width || vid_mode->height != height) {
        return false;
    }
    const size_t stride = pvr_txr_get_stride();
    if (stride && stride != width) {
        return false;
    }
    pvr_txr_set_stride(width);
    hacc_alu_init(&fx->alu);
    fx->base = NULL;
    fx->height = height;
    fx->rect = (hacc_bloom_rect_t){ .x1 = width, .y1 = height };
    return true;
}

/* Optional bounds for known highlight regions. Coordinates are half open. */
static inline bool hacc_bloom_set_rect(hacc_bloom_t *fx, hacc_bloom_rect_t rect) {
    if (!fx || !hacc_bloom_valid_rect(rect, fx->height)) {
        return false;
    }
    fx->rect = rect;
    return true;
}

/* Sample one bank-safe column at each end of the span. Opposing Gouraud ramps
   interpolate the two contributions without filtering into the adjacent bank. */
static inline void hacc_bloom_tap_(const hacc_bloom_t *fx, const pvr_poly_hdr_t *hdr,
                                   unsigned bank, unsigned tap, float z, uint32_t gain) {
    const hacc_bloom_rect_t r = fx->rect;
    const float unit = 1.0f / HACC_BLOOM_SIDE;
    const float y0 = (float)r.y0;
    const float y1 = (float)r.y1;
    const float span = (y1 - y0) * (2.0f * unit);
    const uint32_t black = 0xff000000u;
    uint32_t sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, hdr);
    for (unsigned x = r.x0; x < r.x1; x += HACC_BLOOM_STEP) {
        const unsigned src = hacc_bloom_source(x, tap);
        const float u = ((float)hacc_bloom_u(src, bank) + 0.5f) * unit;
        const float v = ((float)hacc_bloom_v(src, r.y0) - 0.5f) * unit;
        const float a = (float)x;
        const float b = a + HACC_BLOOM_STEP;
        const bool fade_left = hdr == &fx->sampler.hdr_mod_add_r0 &&
                               x == r.x0 && r.x0 != 0u;
        const bool fade_right = hdr == &fx->sampler.hdr_mod_add_r0 &&
                                x + HACC_BLOOM_STEP == r.x1 && r.x1 != HACC_BLOOM_WIDTH;
        const uint32_t left = tap == 0u && !fade_left ? gain : black;
        const uint32_t right = tap == 1u && !fade_right ? gain : black;
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, a, y0, z, u, v, left);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, b, y0, z, u, v, right);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, a, y1, z, u, v + span, left);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, b, y1, z, u, v + span, right);
    }
    sh4der_sqsend_end(sq);
}

static inline void hacc_bloom_threshold_(const hacc_bloom_t *fx, float z, uint32_t thr,
                                         uint32_t gain) {
    const hacc_bloom_rect_t r = fx->rect;
    const float x = (float)r.x0;
    const float y = (float)r.y0;
    const float w = (float)r.x1;
    const float h = (float)r.y1;
    const uint32_t white = HACC_COL_WHITE;
    const pvr_poly_hdr_t *add = &fx->alu.hdr_col_add_r1;
    const pvr_poly_hdr_t *inv = &fx->alu.hdr_col_inv_r1;
    hacc_sq_rect(inv, x, y, w, h, z, 0, 0, 1, 1, white, white);
    if (!r.x0 && !r.y0 && r.x1 == HACC_BLOOM_WIDTH && r.y1 == fx->height) {
        hacc_sq_rect(add, x, y, w, h, z + 1, 0, 0, 1, 1, thr, thr);
    } else {
        /* Over the outer third, raise the cutoff to the maximum source gain.
           Shared edge colours keep adjacent strips continuous. */
        const float dx = (w - x) * (1.0f / 3.0f);
        const float dy = (h - y) * (1.0f / 3.0f);
        const float xs[] = { x, x + dx, w - dx, w };
        const float ys[] = { y, y + dy, h - dy, h };
        uint32_t sq = sh4der_sqsend_begin();
        sq = sh4der_sqsend_hdr(sq, add);
        for (unsigned row = 0; row < 3u; ++row) {
            for (unsigned col = 0; col < 4u; ++col) {
                const bool edge = (!col && r.x0) || (col == 3u && r.x1 < HACC_BLOOM_WIDTH);
                const bool top = edge || (!row && r.y0);
                const bool bottom = edge || (row == 2u && r.y1 < fx->height);
                const unsigned cmd = col == 3u ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
                sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, xs[col], ys[row], z + 1,
                                        0, 0, top ? gain : thr);
                sq = sh4der_sqsend_vtx(sq, cmd, xs[col], ys[row + 1u], z + 1,
                                        0, 0, bottom ? gain : thr);
            }
        }
        sh4der_sqsend_end(sq);
    }
    hacc_sq_rect(inv, x, y, w, h, z + 2, 0, 0, 1, 1, white, white);
    hacc_sq_rect(&fx->alu.hdr_col_add_r1_to_r0, x, y, w, h, z + 3, 0, 0, 1, 1, white, white);
}

/* Reserve depths z through z+5. A zero cutoff adds both samples directly to the scene. */
static inline bool hacc_bloom_draw_cutoff(hacc_bloom_t *fx, float z, uint32_t tint,
                                          uint32_t cutoff) {
    if (!fx || !fx->height || pvr_txr_get_stride() != HACC_BLOOM_WIDTH) {
        return false;
    }
    const uintptr_t front = (uintptr_t)pvr_get_front_buffer();
    const unsigned bank = (front & PVR_RAM_SIZE) != 0u;
    pvr_ptr_t base = (pvr_ptr_t)(front & ~(uintptr_t)PVR_RAM_SIZE);
    if (!front || !base) {
        return false;
    }
    if (base != fx->base) {
        const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED | PVR_TXRFMT_X32_STRIDE;
        hacc_sampler_init(&fx->sampler, base, fmt, HACC_BLOOM_SIDE, HACC_BLOOM_SIDE,
                          PVR_FILTER_NEAREST, PVR_UVCLAMP_UV);
        fx->base = base;
    }
    const uint32_t gain = hacc_bloom_half(tint);
    const uint32_t thr = 0xff000000u | (cutoff & 0x00ffffffu);
    if (!(gain & 0x00ffffffu)) {
        return false;
    }
    const bool direct = !(thr & 0x00ffffffu);
    const pvr_poly_hdr_t *add = &fx->sampler.hdr_mod_add_r0;
    hacc_bloom_tap_(fx, direct ? add : &fx->sampler.hdr_acc2_mod_load, bank, 0u, z, gain);
    hacc_bloom_tap_(fx, direct ? add : &fx->sampler.hdr_acc2_mod_add, bank, 1u, z + 1, gain);
    if (!direct) {
        hacc_bloom_threshold_(fx, z + 2, thr, gain);
    }
    return true;
}

/* Call inside the screen translucent list after a valid world frame. Reserve z through z+5.
   tint is RGB gain, including fade. The cutoff is three eighths of each weighted channel. */
static inline bool hacc_bloom_draw(hacc_bloom_t *fx, float z, uint32_t tint) {
    const uint32_t gain = hacc_bloom_half(tint);
    const uint32_t left = hacc_bloom_half(gain);
    const uint32_t side = hacc_bloom_half(left);
    const uint32_t cutoff = side + (hacc_bloom_half(side) & 0x00ffffffu);
    if (!(side & 0x00ffffffu)) {
        return false;
    }
    return hacc_bloom_draw_cutoff(fx, z, tint, cutoff);
}
#endif
#endif
