/*
 * HACC Effect: the lamp glow, three soft halo quads that sit on the lantern and add light.
 *
 * File: include/hacc/effects/volume/lamp_glow.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * The glow is one 64 x 64 RGB565 falloff texture, white in the middle and black at its edge.
 * It is drawn as three quads that face the camera and are centred on the lantern: a core, an
 * inner halo and an outer halo. Each quad is added to the frame (ONE / ONE) in the translucent
 * list. The three layers differ only in size and colour.
 *
 * The portable part (the flicker, the texel fill and the quad maths) builds on a PC. The
 * Dreamcast part (the texture upload, the polygon header and the store-queue send) is under
 * _arch_dreamcast.
 */

#ifndef HACC_EFFECTS_VOLUME_LAMP_GLOW_H
#define HACC_EFFECTS_VOLUME_LAMP_GLOW_H

#include <stdint.h>
#include <ksma_mesh.h>
#include <ksma_twiddle.h>
#include <sh4zam/shz_sh4zam.h>

/* Texels across and down the falloff texture. */
#define HACC_LAMP_GLOW_SIDE         64
#define HACC_LAMP_GLOW_TEXELS       (HACC_LAMP_GLOW_SIDE * HACC_LAMP_GLOW_SIDE)
/* Bytes of the texture in video memory: RGB565, two bytes a texel, 8192 bytes. */
#define HACC_LAMP_GLOW_TEX_BYTES    (HACC_LAMP_GLOW_TEXELS * 2)
/* Number of quads the glow draws: core, inner halo, outer halo. */
#define HACC_LAMP_GLOW_LAYERS       3

/* The falloff is exp(-FALLOFF * r^2), where r is 0 at the centre and 1 at the middle of each
   edge. At r = 1 it is about 0.018, which is black at 8 bits. */
#define HACC_LAMP_GLOW_FALLOFF      4.0f
/* Distance between texel centres in the -1 .. 1 range of the falloff. */
#define HACC_LAMP_GLOW_TEXEL_STEP   (2.0f / HACC_LAMP_GLOW_SIDE)
#define HACC_LAMP_GLOW_TEXEL_HALF   0.5f
#define HACC_LAMP_GLOW_TEXEL_ORIGIN 1.0f

/* A colour channel of 1.0 is 255. */
#define HACC_LAMP_GLOW_CHANNEL_MAX  255.0f
#define HACC_LAMP_GLOW_ROUND        0.5f
#define HACC_LAMP_GLOW_ALPHA_OPAQUE 0xff000000u
/* Bit positions of the colour channels in an ARGB word. */
#define HACC_LAMP_GLOW_ARGB_R_SHIFT 16
#define HACC_LAMP_GLOW_ARGB_G_SHIFT 8
#define HACC_LAMP_GLOW_ARGB_B_SHIFT 0

/* RGB565 bit positions and the number of low bits dropped from each 8-bit channel. */
#define HACC_LAMP_GLOW_R_SHIFT      11
#define HACC_LAMP_GLOW_G_SHIFT      5
#define HACC_LAMP_GLOW_B_SHIFT      0
#define HACC_LAMP_GLOW_R_DROP       3
#define HACC_LAMP_GLOW_G_DROP       2
#define HACC_LAMP_GLOW_B_DROP       3

/* The flicker: f(t) = 1 + A0 sin(R0 t) + A1 sin(R1 t + P1) + A2 sin(R2 t + P2). */
#define HACC_LAMP_FLICKER_A0        0.08f
#define HACC_LAMP_FLICKER_R0        7.3f
#define HACC_LAMP_FLICKER_A1        0.05f
#define HACC_LAMP_FLICKER_R1        13.1f
#define HACC_LAMP_FLICKER_P1        1.2f
#define HACC_LAMP_FLICKER_A2        0.03f
#define HACC_LAMP_FLICKER_R2        29.0f
#define HACC_LAMP_FLICKER_P2        2.6f

/* The inner halo grows and shrinks by this share of (f - 1). */
#define HACC_LAMP_GLOW_INNER_GAIN   0.5f

/* Layer indices into hacc_fx_lamp_layers. */
#define HACC_LAMP_LAYER_CORE        0
#define HACC_LAMP_LAYER_INNER       1
#define HACC_LAMP_LAYER_OUTER       2

/* Half of each layer's width in world units, and its colour before the flicker. The full
   widths are 0.2, 0.6 and 1.6 units: the core is the flame inside the cage. */
#define HACC_LAMP_CORE_HALF         0.10f
#define HACC_LAMP_CORE_R            1.00f
#define HACC_LAMP_CORE_G            0.86f
#define HACC_LAMP_CORE_B            0.60f
#define HACC_LAMP_INNER_HALF        0.30f
#define HACC_LAMP_INNER_R           0.90f
#define HACC_LAMP_INNER_G           0.35f
#define HACC_LAMP_INNER_B           0.15f
#define HACC_LAMP_OUTER_HALF        0.80f
#define HACC_LAMP_OUTER_R           0.25f
#define HACC_LAMP_OUTER_G           0.06f
#define HACC_LAMP_OUTER_B           0.05f

typedef struct hacc_fx_lamp_layer {
    float half_size;
    float red;
    float green;
    float blue;
} hacc_fx_lamp_layer_t;

/* The three layers, in the order of the HACC_LAMP_LAYER_ indices. */
static const hacc_fx_lamp_layer_t hacc_fx_lamp_layers[HACC_LAMP_GLOW_LAYERS]
    __attribute__((unused)) = {
    {
        .half_size = HACC_LAMP_CORE_HALF,
        .red = HACC_LAMP_CORE_R,
        .green = HACC_LAMP_CORE_G,
        .blue = HACC_LAMP_CORE_B,
    },
    {
        .half_size = HACC_LAMP_INNER_HALF,
        .red = HACC_LAMP_INNER_R,
        .green = HACC_LAMP_INNER_G,
        .blue = HACC_LAMP_INNER_B,
    },
    {
        .half_size = HACC_LAMP_OUTER_HALF,
        .red = HACC_LAMP_OUTER_R,
        .green = HACC_LAMP_OUTER_G,
        .blue = HACC_LAMP_OUTER_B,
    },
};

/* One screen rectangle for one layer: its corners, its depth word and its ARGB colour. */
typedef struct hacc_fx_lamp_quad {
    float x0;
    float y0;
    float x1;
    float y1;
    float z;
    uint32_t argb;
} hacc_fx_lamp_quad_t;

/*
 * The lamp's flicker, a number near 1 that scales the glow colours and the inner halo size.
 *   t    time in seconds (any value; the sines wrap)
 *   returns  about 0.84 to 1.16
 * Cost: three shz_sinf calls.
 */
static inline float hacc_fx_lamp_flicker(float t) {
    float wave = HACC_LAMP_FLICKER_A0 * shz_sinf(HACC_LAMP_FLICKER_R0 * t);

    wave += HACC_LAMP_FLICKER_A1 * shz_sinf(HACC_LAMP_FLICKER_R1 * t + HACC_LAMP_FLICKER_P1);
    wave += HACC_LAMP_FLICKER_A2 * shz_sinf(HACC_LAMP_FLICKER_R2 * t + HACC_LAMP_FLICKER_P2);
    return 1.0f + wave;
}

/* An 8-bit grey level as RGB565 (all three channels equal). */
static inline uint16_t hacc_fx_lamp_pack_grey(uint32_t level) {
    const uint32_t r = level >> HACC_LAMP_GLOW_R_DROP;
    const uint32_t g = level >> HACC_LAMP_GLOW_G_DROP;
    const uint32_t b = level >> HACC_LAMP_GLOW_B_DROP;

    return (uint16_t)((r << HACC_LAMP_GLOW_R_SHIFT) | (g << HACC_LAMP_GLOW_G_SHIFT)
                      | (b << HACC_LAMP_GLOW_B_SHIFT));
}

/*
 * Fills the falloff texture. The texels go in the PVR's twiddled order, so the texture is
 * uploaded as it is. Texel (x, y) goes to index spread(y) | spread(x) << 1.
 *   texels  room for HACC_LAMP_GLOW_TEXELS values, aligned to 32 bytes
 * Cost: one shz_expf per texel, 4096 calls, at load time only.
 */
static inline void hacc_fx_lamp_fill_texels(uint16_t *texels) {
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < HACC_LAMP_GLOW_SIDE; y++) {
        const float dy = ((float)y + HACC_LAMP_GLOW_TEXEL_HALF) * HACC_LAMP_GLOW_TEXEL_STEP
                         - HACC_LAMP_GLOW_TEXEL_ORIGIN;
        const uint32_t spread_y = ksma_twiddle_spread(y);

        for (x = 0u; x < HACC_LAMP_GLOW_SIDE; x++) {
            const float dx = ((float)x + HACC_LAMP_GLOW_TEXEL_HALF) * HACC_LAMP_GLOW_TEXEL_STEP
                             - HACC_LAMP_GLOW_TEXEL_ORIGIN;
            const float r2 = dx * dx + dy * dy;
            const float value = shz_expf(-HACC_LAMP_GLOW_FALLOFF * r2);
            const uint32_t level = (uint32_t)(value * HACC_LAMP_GLOW_CHANNEL_MAX
                                              + HACC_LAMP_GLOW_ROUND);
            const uint32_t index = spread_y | (ksma_twiddle_spread(x) << 1);

            texels[index] = hacc_fx_lamp_pack_grey(level);
        }
    }
}

/* One colour channel: the layer colour times the flicker, clamped to 0 .. 1, as 0 .. 255. */
static inline uint32_t hacc_fx_lamp_channel(float colour, float flicker) {
    const float value = shz_clampf(colour * flicker, 0.0f, 1.0f);

    return (uint32_t)(value * HACC_LAMP_GLOW_CHANNEL_MAX + HACC_LAMP_GLOW_ROUND);
}

/* An opaque ARGB colour from a layer colour and the flicker. */
static inline uint32_t hacc_fx_lamp_argb(const hacc_fx_lamp_layer_t *layer, float flicker) {
    const uint32_t r = hacc_fx_lamp_channel(layer->red, flicker);
    const uint32_t g = hacc_fx_lamp_channel(layer->green, flicker);
    const uint32_t b = hacc_fx_lamp_channel(layer->blue, flicker);

    return HACC_LAMP_GLOW_ALPHA_OPAQUE | (r << HACC_LAMP_GLOW_ARGB_R_SHIFT)
           | (g << HACC_LAMP_GLOW_ARGB_G_SHIFT) | (b << HACC_LAMP_GLOW_ARGB_B_SHIFT);
}

/*
 * The three screen quads of the glow for this frame. The lamp centre is given in view space,
 * which is the space after the camera's view matrix and before the projection. Each quad is
 * a square in the plane of the lamp centre, so it projects to an axis-aligned rectangle.
 *
 * The projection is the one ksma_mesh uses for its vertices (ksma_mesh.h, ksma_mesh_put_):
 *   screen x = cx + sx * x / z
 *   screen y = cy - sy * y / z
 *   depth word = zs / z
 * A quad's corners all lie at the centre's z, so the depth word of the whole quad is zs / z.
 *
 *   view        the camera's projection, through ksma_mesh_view_set
 *   lamp        the lamp centre in view space (x, y, z), z forward
 *   t           time in seconds, for the flicker
 *   out         room for HACC_LAMP_GLOW_LAYERS quads: core, inner halo, outer halo
 *   returns     HACC_LAMP_GLOW_LAYERS, or 0 when the lamp centre lies behind the near plane
 *               (z < near_z). Then out is not written.
 * Cost: one shz_invf, one flicker and three rectangles.
 * Not checked here: the far plane, and whether a quad lies outside the guard band. The
 * caller decides both.
 */
static inline int hacc_fx_lamp_glow_quads(const ksma_mesh_view_t *view,
                                          const float lamp[3],
                                          float t,
                                          hacc_fx_lamp_quad_t out[HACC_LAMP_GLOW_LAYERS]) {
    const float z = lamp[2];
    float flicker;
    float inv_z;
    float centre_x;
    float centre_y;
    float depth;
    int i;

    if (z < view->clip.near_z) {
        return 0;
    }
    flicker = hacc_fx_lamp_flicker(t);
    inv_z = shz_invf(z);
    centre_x = view->cx + view->sx * lamp[0] * inv_z;
    centre_y = view->cy - view->sy * lamp[1] * inv_z;
    depth = view->zs * inv_z;
    for (i = 0; i < HACC_LAMP_GLOW_LAYERS; i++) {
        const hacc_fx_lamp_layer_t *layer = &hacc_fx_lamp_layers[i];
        float half = layer->half_size;
        float half_x;
        float half_y;

        if (i == HACC_LAMP_LAYER_INNER) {
            half = half * (1.0f + HACC_LAMP_GLOW_INNER_GAIN * (flicker - 1.0f));
        }
        half_x = view->sx * half * inv_z;
        half_y = view->sy * half * inv_z;
        out[i].x0 = centre_x - half_x;
        out[i].x1 = centre_x + half_x;
        out[i].y0 = centre_y - half_y;
        out[i].y1 = centre_y + half_y;
        out[i].z = depth;
        out[i].argb = hacc_fx_lamp_argb(layer, flicker);
    }
    return HACC_LAMP_GLOW_LAYERS;
}

#ifdef _arch_dreamcast
#include <dc/pvr.h>
#include "../../core/sq.h"

/* The glow's video memory texture and the polygon header that draws its quads. */
typedef struct hacc_fx_lamp_glow {
    pvr_ptr_t tex;
    pvr_poly_hdr_t hdr;
} hacc_fx_lamp_glow_t;

/*
 * Load time: fills the texture, uploads it and compiles the header. Call once.
 *   g        the glow to set up
 *   scratch  HACC_LAMP_GLOW_TEXELS values, aligned to 32 bytes; used only during this call,
 *            so the caller can reuse it afterwards
 *   returns  1 on success, 0 when video memory is short (nothing is held)
 * Cost: 8192 bytes of video memory, and the upload at load.
 */
static inline int hacc_fx_lamp_glow_init(hacc_fx_lamp_glow_t *g, uint16_t *scratch) {
    pvr_poly_cxt_t cxt;

    g->tex = pvr_mem_malloc(HACC_LAMP_GLOW_TEX_BYTES);
    if (g->tex == NULL) {
        return 0;
    }
    hacc_fx_lamp_fill_texels(scratch);
    pvr_txr_load(scratch, g->tex, HACC_LAMP_GLOW_TEX_BYTES);
    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, PVR_TXRFMT_RGB565,
                     HACC_LAMP_GLOW_SIDE, HACC_LAMP_GLOW_SIDE, g->tex, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.depth.comparison = PVR_DEPTHCMP_GEQUAL;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ONE;
    pvr_poly_compile(&g->hdr, &cxt);
    return 1;
}

/* Frees the video memory texture. */
static inline void hacc_fx_lamp_glow_shutdown(hacc_fx_lamp_glow_t *g) {
    pvr_mem_free(g->tex);
    g->tex = NULL;
}

/*
 * Sends the three quads for this frame. Call inside pvr_list_begin(PVR_LIST_TR_POLY) and
 * pvr_list_finish(), after the scene's other translucent layers if the glow must add on top
 * of them. Nothing is sent when the lamp lies behind the near plane (see
 * hacc_fx_lamp_glow_quads). Cost: three polygon headers and twelve vertices of 32 bytes each,
 * 480 bytes through the store queues, plus the quad maths.
 */
static inline void hacc_fx_lamp_glow_draw(const hacc_fx_lamp_glow_t *g,
                                          const ksma_mesh_view_t *view,
                                          const float lamp[3],
                                          float t) {
    hacc_fx_lamp_quad_t quads[HACC_LAMP_GLOW_LAYERS];
    int count = hacc_fx_lamp_glow_quads(view, lamp, t, quads);
    int i;

    for (i = 0; i < count; i++) {
        const hacc_fx_lamp_quad_t *q = &quads[i];

        hacc_sq_rect(&g->hdr, q->x0, q->y0, q->x1, q->y1, q->z, 0.0f, 0.0f, 1.0f, 1.0f,
                     q->argb, q->argb);
    }
}
#endif

#endif /* HACC_EFFECTS_VOLUME_LAMP_GLOW_H */
