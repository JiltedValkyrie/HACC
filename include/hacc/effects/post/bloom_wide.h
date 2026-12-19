/*
 * HACC Effect (Material Function): 3-Octave 5-Tap Gaussian Cinema Bloom.
 * Composed cleanly from hacc/math/blend_alu.h and hacc/math/sample.h.
 *
 * File: include/hacc/effects/post/bloom_wide.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * Every texture the bloom renders into is larger than the picture in it (a 96 x 64 picture
 * in a 128 x 64 texture, for example). The texels past the picture hold whatever was in
 * video memory before, because the render only writes the picture's own pixels. The chip's
 * clamp stops at the texture's edge, not the picture's, so a tap that reads past the
 * picture brings that old data in. Every pass here therefore samples a texture range that
 * is pulled in from the picture's edges just far enough that no tap, with its bilinear
 * reach of half a texel, ever leaves the picture (hacc_bloom_wide_range). Where the
 * picture fills the texture in one direction, the clamp already stops at the picture's
 * edge and that direction is left as it was.
 */

#ifndef HACC_EFFECTS_BLOOM_WIDE_H
#define HACC_EFFECTS_BLOOM_WIDE_H

#include <stdbool.h>
#include <stdint.h>

/*
 * The sampling and feather helpers below need SH4ZAM, so they are built for the Dreamcast,
 * and on a PC only when the including file asks for them with HACC_BLOOM_WIDE_HOST (the
 * host test does, with SH4ZAM on its include path).
 */
#if defined(_arch_dreamcast) || defined(HACC_BLOOM_WIDE_HOST)
#include <sh4zam/shz_sh4zam.h>

/* Distance of the four corner taps of a blur from the centre tap, in source texels. */
#define HACC_BLOOM_TAP_OFFSET_TEXELS  0.75f

/* How far a bilinear sample reaches past its own position, in texels. */
#define HACC_BLOOM_BILINEAR_REACH     0.5f

/*
 * The edge feather of the final add: the bloom fades to nothing over this many pixels at
 * each screen edge. It is a safety, not the fix for reading past the picture (the range
 * above is): it also dims real bloom near the screen edge. 0 draws the plain single quad.
 */
#define HACC_BLOOM_FEATHER_MIN        0.0f
#define HACC_BLOOM_FEATHER_MAX        64.0f
#define HACC_BLOOM_FEATHER_DEFAULT    16.0f

/* Grid lines of the feathered final add in each direction: screen edge, border, border, edge. */
#define HACC_BLOOM_FEATHER_LINES      4u

/*
 * The texture range [lo, hi] (in texture coordinates) that a pass should sample so that
 * every pixel's sample, moved by up to tap source texels either way and widened by the
 * bilinear reach, stays inside the picture. content is the picture's size and tex the
 * texture's size in one direction, both in texels; dst is the size of the drawn rectangle
 * in pixels in that direction; tap is the largest tap offset in texels (0 for a single
 * tap). The range is pulled in by the same margin at both ends, so the picture stays
 * centred. When the picture fills the texture, the clamp at the texture edge is already
 * the picture's edge, and the full range is returned. Inputs must be positive, dst at
 * least 2 pixels.
 */
static inline void hacc_bloom_wide_range(float content,
                                         float tex,
                                         float dst,
                                         float tap,
                                         float *lo,
                                         float *hi) {
    const float half_step = shz_divf(content, 2.0f * dst);
    const float need = tap + HACC_BLOOM_BILINEAR_REACH - half_step;
    const float shrink = 1.0f - shz_invf(dst);
    float margin = 0.0f;

    if (content < tex && need > 0.0f) {
        margin = shz_divf(need, shrink);
    }
    *lo = shz_divf(margin, tex);
    *hi = shz_divf(content - margin, tex);
}

/*
 * The grid of the feathered final add over a w x h rectangle with a border of border
 * pixels: the four x and four y positions of its lines, and for each y line the share of
 * the way down the rectangle (where the top and bottom tints mix). A vertex is inside, and
 * keeps the full bloom, when both its x and its y line are one of the two middle ones; every
 * vertex on the screen edge gets none.
 */
static inline void hacc_bloom_wide_feather_grid(float w,
                                                float h,
                                                float border,
                                                float xs[HACC_BLOOM_FEATHER_LINES],
                                                float ys[HACC_BLOOM_FEATHER_LINES],
                                                float down[HACC_BLOOM_FEATHER_LINES]) {
    const float inv_h = shz_invf(h);

    xs[0] = 0.0f;
    xs[1] = border;
    xs[2] = w - border;
    xs[3] = w;
    ys[0] = 0.0f;
    ys[1] = border;
    ys[2] = h - border;
    ys[3] = h;
    down[0] = 0.0f;
    down[1] = border * inv_h;
    down[2] = (h - border) * inv_h;
    down[3] = 1.0f;
}

/* True when a feather of border pixels is drawn as the grid; false gives the single quad. */
static inline bool hacc_bloom_wide_feather_on(float border) {
    return border > HACC_BLOOM_FEATHER_MIN;
}

/* True when grid line i (0 to 3) is one of the two inner lines of the feather. */
static inline bool hacc_bloom_wide_feather_inner(uint32_t i) {
    return i == 1u || i == 2u;
}

/* Mix two ARGB colours channel by channel: t = 0 gives a, t = 1 gives b. */
static inline uint32_t hacc_bloom_wide_argb_mix(uint32_t a, uint32_t b, float t) {
    uint32_t out = 0u;
    uint32_t shift;

    for (shift = 0u; shift < 32u; shift += 8u) {
        const float ca = (float)((a >> shift) & 0xffu);
        const float cb = (float)((b >> shift) & 0xffu);
        const uint32_t c = (uint32_t)shz_roundf(shz_lerpf(ca, cb, t));

        out |= c << shift;
    }
    return out;
}
#endif

#ifdef _arch_dreamcast
#include "../../math/blend_alu.h"
#include "../../math/sample.h"

/* Depth step between the layers of the bright-pass: the subtract takes three layers. */
#define HACC_BLOOM_SUB_LAYERS         3.0f

/*
 * The picture inside one of the bloom's textures: its size and the texture's size, in
 * texels, and the blur tap offsets in texture coordinates.
 */
typedef struct hacc_bloom_wide_src {
    float w;
    float h;
    float tw;
    float th;
    float du;
    float dv;
} hacc_bloom_wide_src_t;

/*
 * State of the bloom. Four small render textures hold the bright parts of the scene at
 * falling sizes (hi, mid, lo, ultra) and a fifth (comb) holds their sum. feather is the
 * edge feather of the final add in pixels (hacc_bloom_wide_set_feather).
 */
typedef struct hacc_bloom_wide {
    hacc_alu_t            alu;
    hacc_sampler_t        samp_hi;
    hacc_sampler_t        samp_mid;
    hacc_sampler_t        samp_lo;
    hacc_sampler_t        samp_ultra;
    pvr_poly_hdr_t        hdr_comp;
    hacc_bloom_wide_src_t hi;
    hacc_bloom_wide_src_t mid;
    hacc_bloom_wide_src_t lo;
    hacc_bloom_wide_src_t ultra;
    hacc_bloom_wide_src_t comb;
    float                 feather;
} hacc_bloom_wide_t;

/* Build the header that adds the summed bloom texture over the finished scene. */
static inline void hacc_bloom_wide_compile_comp_(pvr_poly_hdr_t *hdr,
                                                 pvr_ptr_t tex,
                                                 int tw,
                                                 int th) {
    const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, fmt, tw, th, tex, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ONE;
    pvr_poly_compile(hdr, &cxt);
}

/* Record the picture size w x h inside a tw x th texture, and its blur tap offsets. */
static inline void hacc_bloom_wide_src_set_(hacc_bloom_wide_src_t *src,
                                            int w,
                                            int h,
                                            int tw,
                                            int th) {
    src->w = (float)w;
    src->h = (float)h;
    src->tw = (float)tw;
    src->th = (float)th;
    src->du = shz_divf(HACC_BLOOM_TAP_OFFSET_TEXELS, src->tw);
    src->dv = shz_divf(HACC_BLOOM_TAP_OFFSET_TEXELS, src->th);
}

/*
 * Set the bloom up. Each of the five textures is RGB565 and non-twiddled. For each one,
 * w and h are the size of the picture rendered into it and tw and th the size of the
 * texture itself. The edge feather starts at HACC_BLOOM_FEATHER_DEFAULT. Call at load time.
 */
static inline void hacc_bloom_wide_init(hacc_bloom_wide_t *fx,
                                        pvr_ptr_t tex_hi,
                                        int hi_w,
                                        int hi_h,
                                        int hi_tw,
                                        int hi_th,
                                        pvr_ptr_t tex_mid,
                                        int mid_w,
                                        int mid_h,
                                        int mid_tw,
                                        int mid_th,
                                        pvr_ptr_t tex_lo,
                                        int lo_w,
                                        int lo_h,
                                        int lo_tw,
                                        int lo_th,
                                        pvr_ptr_t tex_ultra,
                                        int ultra_w,
                                        int ultra_h,
                                        int ultra_tw,
                                        int ultra_th,
                                        pvr_ptr_t tex_comb,
                                        int comb_w,
                                        int comb_h,
                                        int comb_tw,
                                        int comb_th) {
    const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;

    hacc_alu_init(&fx->alu);
    hacc_sampler_init(&fx->samp_hi, tex_hi, fmt, hi_tw, hi_th,
                      PVR_FILTER_BILINEAR, PVR_UVCLAMP_UV);
    hacc_sampler_init(&fx->samp_mid, tex_mid, fmt, mid_tw, mid_th,
                      PVR_FILTER_BILINEAR, PVR_UVCLAMP_UV);
    hacc_sampler_init(&fx->samp_lo, tex_lo, fmt, lo_tw, lo_th,
                      PVR_FILTER_BILINEAR, PVR_UVCLAMP_UV);
    hacc_sampler_init(&fx->samp_ultra, tex_ultra, fmt, ultra_tw, ultra_th,
                      PVR_FILTER_BILINEAR, PVR_UVCLAMP_UV);

    hacc_bloom_wide_compile_comp_(&fx->hdr_comp, tex_comb, comb_tw, comb_th);

    hacc_bloom_wide_src_set_(&fx->hi, hi_w, hi_h, hi_tw, hi_th);
    hacc_bloom_wide_src_set_(&fx->mid, mid_w, mid_h, mid_tw, mid_th);
    hacc_bloom_wide_src_set_(&fx->lo, lo_w, lo_h, lo_tw, lo_th);
    hacc_bloom_wide_src_set_(&fx->ultra, ultra_w, ultra_h, ultra_tw, ultra_th);
    hacc_bloom_wide_src_set_(&fx->comb, comb_w, comb_h, comb_tw, comb_th);
    fx->feather = HACC_BLOOM_FEATHER_DEFAULT;
}

/*
 * Set the edge feather of the final add, in pixels. 0 switches it off and draws the plain
 * single quad. Returns false, changing nothing, outside HACC_BLOOM_FEATHER_MIN to _MAX.
 */
static inline bool hacc_bloom_wide_set_feather(hacc_bloom_wide_t *fx, float border_px) {
    if (border_px < HACC_BLOOM_FEATHER_MIN || border_px > HACC_BLOOM_FEATHER_MAX) {
        return false;
    }
    fx->feather = border_px;
    return true;
}

/*
 * Keep only the bright parts of the picture already drawn in the hi texture:
 * R0 = clamp((R0 - thr) * 2^gain_shifts). thr is an ARGB level. Call inside an open
 * translucent list; the layers start at depth z0.
 */
static inline void hacc_bloom_wide_extract(const hacc_bloom_wide_t *fx,
                                           float w,
                                           float h,
                                           float z0,
                                           uint32_t thr,
                                           uint32_t gain_shifts) {
    uint32_t i;

    hacc_math_sub_col_r0(&fx->alu, w, h, z0, thr);
    for (i = 0u; i < gain_shifts; i++) {
        hacc_math_shl1_r0(&fx->alu, w, h, z0 + HACC_BLOOM_SUB_LAYERS + (float)i);
    }
}

/*
 * Shrink and blur a texture into the current render target with five taps: one in the
 * centre, drawn opaque, and four on the diagonals, added on top. w_center and w_corner
 * are the ARGB weights of the taps. Opens and closes both lists itself.
 */
static inline void hacc_bloom_wide_blur5_(const hacc_sampler_t *s,
                                          const hacc_bloom_wide_src_t *src,
                                          float dst_w,
                                          float dst_h,
                                          uint32_t w_center,
                                          uint32_t w_corner) {
    float ulo;
    float uhi;
    float vlo;
    float vhi;

    hacc_bloom_wide_range(src->w, src->tw, dst_w, HACC_BLOOM_TAP_OFFSET_TEXELS, &ulo, &uhi);
    hacc_bloom_wide_range(src->h, src->th, dst_h, HACC_BLOOM_TAP_OFFSET_TEXELS, &vlo, &vhi);

    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_math_sample_mod_op(s, dst_w, dst_h, ulo, vlo, uhi, vhi, w_center);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    hacc_sq_rect(&s->hdr_mod_add_r0, 0.0f, 0.0f, dst_w, dst_h, 2.0f,
                 ulo - src->du, vlo - src->dv, uhi - src->du, vhi - src->dv,
                 w_corner, w_corner);
    hacc_sq_rect(&s->hdr_mod_add_r0, 0.0f, 0.0f, dst_w, dst_h, 3.0f,
                 ulo + src->du, vlo - src->dv, uhi + src->du, vhi - src->dv,
                 w_corner, w_corner);
    hacc_sq_rect(&s->hdr_mod_add_r0, 0.0f, 0.0f, dst_w, dst_h, 4.0f,
                 ulo - src->du, vlo + src->dv, uhi - src->du, vhi + src->dv,
                 w_corner, w_corner);
    hacc_sq_rect(&s->hdr_mod_add_r0, 0.0f, 0.0f, dst_w, dst_h, 5.0f,
                 ulo + src->du, vlo + src->dv, uhi + src->du, vhi + src->dv,
                 w_corner, w_corner);
    pvr_list_finish();
}

/* Blur the hi texture into the mid target, which is mid_w by mid_h. */
static inline void hacc_bloom_wide_blur1(const hacc_bloom_wide_t *fx,
                                         float mid_w,
                                         float mid_h,
                                         uint32_t w_center,
                                         uint32_t w_corner) {
    hacc_bloom_wide_blur5_(&fx->samp_hi, &fx->hi, mid_w, mid_h, w_center, w_corner);
}

/* Blur the mid texture into the lo target, which is lo_w by lo_h. */
static inline void hacc_bloom_wide_blur2(const hacc_bloom_wide_t *fx,
                                         float lo_w,
                                         float lo_h,
                                         uint32_t w_center,
                                         uint32_t w_corner) {
    hacc_bloom_wide_blur5_(&fx->samp_mid, &fx->mid, lo_w, lo_h, w_center, w_corner);
}

/* Blur the lo texture into the ultra target, which is ultra_w by ultra_h. */
static inline void hacc_bloom_wide_blur3(const hacc_bloom_wide_t *fx,
                                         float ultra_w,
                                         float ultra_h,
                                         uint32_t w_center,
                                         uint32_t w_corner) {
    hacc_bloom_wide_blur5_(&fx->samp_lo, &fx->lo, ultra_w, ultra_h, w_center, w_corner);
}

/* Add one source picture over the whole w x h target, sampled inside its own picture. */
static inline void hacc_bloom_wide_add_(const hacc_sampler_t *s,
                                        const hacc_bloom_wide_src_t *src,
                                        float w,
                                        float h,
                                        float z,
                                        uint32_t weight) {
    float ulo;
    float uhi;
    float vlo;
    float vhi;

    hacc_bloom_wide_range(src->w, src->tw, w, 0.0f, &ulo, &uhi);
    hacc_bloom_wide_range(src->h, src->th, h, 0.0f, &vlo, &vhi);
    hacc_sq_rect(&s->hdr_mod_add_r0, 0.0f, 0.0f, w, h, z, ulo, vlo, uhi, vhi, weight, weight);
}

/*
 * Add the mid, lo and ultra blurs into the comb target, which is comb_w by comb_h.
 * w_mid, w_lo and w_ultra are their ARGB weights. Opens and closes both lists itself.
 */
static inline void hacc_bloom_wide_combine(const hacc_bloom_wide_t *fx,
                                           float comb_w,
                                           float comb_h,
                                           uint32_t w_mid,
                                           uint32_t w_lo,
                                           uint32_t w_ultra) {
    float ulo;
    float uhi;
    float vlo;
    float vhi;

    hacc_bloom_wide_range(fx->mid.w, fx->mid.tw, comb_w, 0.0f, &ulo, &uhi);
    hacc_bloom_wide_range(fx->mid.h, fx->mid.th, comb_h, 0.0f, &vlo, &vhi);

    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_math_sample_mod_op(&fx->samp_mid, comb_w, comb_h, ulo, vlo, uhi, vhi, w_mid);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    hacc_bloom_wide_add_(&fx->samp_lo, &fx->lo, comb_w, comb_h, 2.0f, w_lo);
    hacc_bloom_wide_add_(&fx->samp_ultra, &fx->ultra, comb_w, comb_h, 3.0f, w_ultra);
    pvr_list_finish();
}

/*
 * Send the final add as a 3 x 3 grid: one strip for each row of three cells, all under one
 * header. Vertices on the screen edge get colour 0, so the bloom fades out across the
 * border; inner vertices get the tint mixed for their height, so the middle matches the
 * single quad.
 */
static inline void hacc_bloom_wide_composite_feather_(const hacc_bloom_wide_t *fx,
                                                      float screen_w,
                                                      float screen_h,
                                                      float z,
                                                      float ulo,
                                                      float vlo,
                                                      float uhi,
                                                      float vhi,
                                                      uint32_t tint_top,
                                                      uint32_t tint_bot) {
    float xs[HACC_BLOOM_FEATHER_LINES];
    float ys[HACC_BLOOM_FEATHER_LINES];
    float down[HACC_BLOOM_FEATHER_LINES];
    float us[HACC_BLOOM_FEATHER_LINES];
    float vs[HACC_BLOOM_FEATHER_LINES];
    const float inv_w = shz_invf(screen_w);
    uint32_t sq;
    uint32_t row;
    uint32_t i;

    hacc_bloom_wide_feather_grid(screen_w, screen_h, fx->feather, xs, ys, down);
    us[0] = ulo;
    us[1] = shz_lerpf(ulo, uhi, xs[1] * inv_w);
    us[2] = shz_lerpf(ulo, uhi, xs[2] * inv_w);
    us[3] = uhi;
    vs[0] = vlo;
    vs[1] = shz_lerpf(vlo, vhi, down[1]);
    vs[2] = shz_lerpf(vlo, vhi, down[2]);
    vs[3] = vhi;

    sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, &fx->hdr_comp);
    for (row = 0u; row + 1u < HACC_BLOOM_FEATHER_LINES; row++) {
        const uint32_t tint_a = hacc_bloom_wide_argb_mix(tint_top, tint_bot, down[row]);
        const uint32_t tint_b = hacc_bloom_wide_argb_mix(tint_top, tint_bot, down[row + 1u]);

        for (i = 0u; i < HACC_BLOOM_FEATHER_LINES; i++) {
            const bool inner_x = hacc_bloom_wide_feather_inner(i);
            const bool inner_a = inner_x && hacc_bloom_wide_feather_inner(row);
            const bool inner_b = inner_x && hacc_bloom_wide_feather_inner(row + 1u);
            const bool last = i + 1u == HACC_BLOOM_FEATHER_LINES;
            const uint32_t flags_b = last ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;

            sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, xs[i], ys[row], z, us[i], vs[row],
                                   inner_a ? tint_a : 0u);
            sq = sh4der_sqsend_vtx(sq, flags_b, xs[i], ys[row + 1u], z, us[i],
                                   vs[row + 1u], inner_b ? tint_b : 0u);
        }
    }
    sh4der_sqsend_end(sq);
}

/*
 * Add the summed bloom over the finished scene as a screen_w by screen_h rectangle at
 * depth z. tint_top and tint_bot colour the top and the bottom edge. With the edge feather
 * on, the bloom fades to nothing over the feather's border at every screen edge. Call
 * inside an open translucent list.
 */
static inline void hacc_bloom_wide_composite(const hacc_bloom_wide_t *fx,
                                             float screen_w,
                                             float screen_h,
                                             float z,
                                             uint32_t tint_top,
                                             uint32_t tint_bot) {
    float ulo;
    float uhi;
    float vlo;
    float vhi;

    hacc_bloom_wide_range(fx->comb.w, fx->comb.tw, screen_w, 0.0f, &ulo, &uhi);
    hacc_bloom_wide_range(fx->comb.h, fx->comb.th, screen_h, 0.0f, &vlo, &vhi);
    if (!hacc_bloom_wide_feather_on(fx->feather)) {
        hacc_sq_rect(&fx->hdr_comp, 0.0f, 0.0f, screen_w, screen_h, z,
                     ulo, vlo, uhi, vhi, tint_top, tint_bot);
        return;
    }
    hacc_bloom_wide_composite_feather_(fx, screen_w, screen_h, z, ulo, vlo, uhi, vhi,
                                       tint_top, tint_bot);
}
#endif

#endif
