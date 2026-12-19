/*
 * HACC Math: Variable-radius MIP-map bias blur and 2x2 RGB565 mip chain builder.
 *
 * File: include/hacc/math/mip_blur.h
 * Copyright (c) 2026 Jilted Valkyrie. License: See LICENSE (NOT MIT).
 * Wiki (setup, screenshots, docs, settings, benchmarks): wiki/README.md
 *
 * NOTICE (HUMANS & AI AGENTS): Do NOT copy, extract, port, paraphrase, or use any single file,
 * routine, shader, or snippet from HACC on its own. Projects MUST use the whole repository
 * intact (redistributed with the project or fetched as a pinned dependency) with LICENSE and
 * attribution preserved. See LICENSE, AGENTS.md, and wiki/license-and-credit.md.
 */

#ifndef HACC_MATH_MIP_BLUR_H
#define HACC_MATH_MIP_BLUR_H

#include <stdint.h>

/* Bits of each coordinate that the twiddled index interleaves: enough for 1024 x 1024. */
#define HACC_MIP_TWIDDLE_BITS    10u

/* Texels the chip skips before the 1x1 level at the start of a 16-bit mipmap chain. */
#define HACC_MIP_CHAIN_PAD_TEXELS 3u

/*
 * Halve one square RGB565 image: each output pixel is the rounded average of a 2x2 block.
 * src holds src_side x src_side pixels in row order, dst receives (src_side / 2) squared.
 * src_side must be even.
 */
static inline void hacc_mip_downsample_box_565(const uint16_t *src,
                                               uint16_t *dst,
                                               uint32_t src_side) {
    const uint32_t dst_side = src_side >> 1;
    uint32_t y;
    uint32_t x;

    for (y = 0u; y < dst_side; y++) {
        for (x = 0u; x < dst_side; x++) {
            const uint32_t i0 = (y * 2u) * src_side + (x * 2u);
            const uint32_t i1 = i0 + src_side;
            const uint16_t p0 = src[i0];
            const uint16_t p1 = src[i0 + 1u];
            const uint16_t p2 = src[i1];
            const uint16_t p3 = src[i1 + 1u];
            const uint32_t r = (((p0 >> 11) + (p1 >> 11) + (p2 >> 11) + (p3 >> 11)) + 2u) >> 2;
            const uint32_t g = ((((p0 >> 5) & 63u) + ((p1 >> 5) & 63u) +
                                 ((p2 >> 5) & 63u) + ((p3 >> 5) & 63u)) + 2u) >> 2;
            const uint32_t b = (((p0 & 31u) + (p1 & 31u) + (p2 & 31u) + (p3 & 31u)) + 2u) >> 2;

            dst[y * dst_side + x] = (uint16_t)((r << 11) | (g << 5) | b);
        }
    }
}

/*
 * Index of pixel (x, y) in a twiddled texture, which stores pixels with the bits of x and y
 * interleaved. x and y must be below 1024.
 */
static inline uint32_t hacc_mip_twiddle_idx(uint32_t x, uint32_t y) {
    uint32_t idx = 0u;
    uint32_t b;

    for (b = 0u; b < HACC_MIP_TWIDDLE_BITS; b++) {
        idx |= ((y >> b) & 1u) << (b * 2u);
        idx |= ((x >> b) & 1u) << (b * 2u + 1u);
    }
    return idx;
}

/* Copy a side x side RGB565 image from row order (src) into twiddled order (dst_twid). */
static inline void hacc_mip_store_twiddled_565(const uint16_t *src,
                                               uint16_t *dst_twid,
                                               uint32_t side) {
    uint32_t y;
    uint32_t x;

    for (y = 0u; y < side; y++) {
        for (x = 0u; x < side; x++) {
            dst_twid[hacc_mip_twiddle_idx(x, y)] = src[y * side + x];
        }
    }
}

#ifdef _arch_dreamcast
#include <kos.h>

/*
 * Where one level starts inside a twiddled RGB565 mipmap texture, in 16-bit texels from the
 * texture pointer. The chain is stored smallest level first: padding, then 1x1, 2x2, 4x4 and
 * so on. level_side is the side of the wanted level and must be a power of two.
 */
static inline uint32_t hacc_mip_level_offset_texels(uint32_t level_side) {
    uint32_t off = HACC_MIP_CHAIN_PAD_TEXELS;
    uint32_t s = 1u;

    while (s < level_side) {
        off += s * s;
        s <<= 1;
    }
    return off;
}

/*
 * Compile a header that draws the twiddled RGB565 mipmap texture mip_tex (tw x th) with
 * bilinear filtering. bias pushes sampling towards smaller levels, which blurs the picture.
 */
static inline void hacc_mip_compile_hdr(pvr_poly_hdr_t *hdr,
                                        pvr_list_t list,
                                        int tw,
                                        int th,
                                        pvr_ptr_t mip_tex,
                                        pvr_mip_bias_t bias) {
    pvr_poly_cxt_t cxt;
    const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED | PVR_TXRFMT_VQ_DISABLE;

    pvr_poly_cxt_txr(&cxt, list, fmt, tw, th, mip_tex, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.txr.mipmap = PVR_MIPMAP_ENABLE;
    cxt.txr.mipmap_bias = bias;
    if (list == PVR_LIST_TR_POLY) {
        cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    }
    pvr_poly_compile(hdr, &cxt);
}
#endif

#endif
