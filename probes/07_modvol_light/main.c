/*
 * Probe 07 (modifier volume lighting): real Holly 2.42 checks for lighting that a modifier
 * volume switches per pixel, with PVR_CHEAP_SHADOW off:
 * R0: one-parameter bump-lit rectangle, the lit reference, compared with an SH-4 model
 * R1: one-parameter flat ambient rectangle, the shadowed reference
 * A1: two-parameter rectangle with no volume in the scene
 * A2: two-parameter rectangle, bump-lit outside a volume and flat ambient inside it
 * A3: the same with the two parameter sets swapped, so the bump light is the inside set
 * B1: a volume made of one screen-covering rectangle only
 * B2: the A2 volume with a screen-covering rectangle added to it, which should swap the sides
 *
 * File: probes/07_modvol_light/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <kos.h>
#include <sh4zam/shz_mem.h>
#include <sh4zam/shz_scalar.h>
#include <sh4zam/shz_trig.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_sqsend.h"
#ifdef HACC_NETSHOT_PREFIX
#include "sh4der_netload.h"
#endif
#include "hacc/hacc.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/* Screen size, and the size of the test tile drawn in its top-left corner. */
#define FB_W             640u
#define FB_H             480u
#define TILE_W           32u
#define TILE_H           32u
#define TILE_PX          (TILE_W * TILE_H)

/* The modifier volume of the split tests covers the tile from this column to its right edge. */
#define SPLIT_X          (TILE_W / 2u)

/* Bytes read back from the framebuffer: the top TILE_H rows at 4 bytes per pixel. */
#define FB_DL_BYTES      (TILE_H * FB_W * 4u)
#define DMA_TIMEOUT      2000000u

/* PVR_RENDER_ADDR keeps the framebuffer offset in its low 23 bits. */
#define FB_OFFSET_MASK   0x007fffffu

/* Base of video memory in the 32-bit access area. */
#define VRAM_32_BASE     0x05000000u

/* PVR_FB_CFG_2 pixel format for a 32-bit render output. */
#define CFG2_ARGB8888    0x00000006u

#define VBUF_BYTES       (512u * 1024u)
#define OPB_OVERFLOW     3

/* One ARGB8888 pixel without its alpha, the width of one channel, and the channel shifts. */
#define RGB_MASK         0x00ffffffu
#define CHANNEL_MASK     0xffu
#define RED_SHIFT        16u
#define GREEN_SHIFT      8u

/* The chip's multiply by a texel channel of 255 is times 255, shifted right by this. */
#define WHITE_MODULATE_SHIFT 8u

/* Bits 7 to 0 of PVR_CHEAP_SHADOW hold the shadow scale. Bit 8, the enable, is kept off. */
#define SHADOW_SCALE_MASK 0xffu

/* The bump light word: constant K1, sine weight K2, cosine weight K3 and light direction Q. */
#define LIGHT_K1         32u
#define LIGHT_K2         96u
#define LIGHT_K3         127u
#define LIGHT_Q          64u

/* The bump texture: elevation grows down the tile and azimuth turns once across it. */
#define BUMP_ELEV_BASE   32u
#define BUMP_ELEV_STEP   4u
#define BUMP_AZIM_STEP   8u

/* Radians for one step of the 8-bit elevation (a quarter turn in 256) and azimuth (a turn). */
#define ELEV_STEP_RAD    (SHZ_F_PI_2 / 256.0f)
#define AZIM_STEP_RAD    (SHZ_F_TAU / 256.0f)

/* Largest difference accepted between the chip's bump value and the SH-4 model. */
#define MODEL_TOLERANCE  4u

/* The flat colour of the shadowed parameter set, and the white texture it is drawn with. */
#define AMBIENT_ARGB     0xff402060u
#define FLAT_SIDE        8u
#define FLAT_PX          (FLAT_SIDE * FLAT_SIDE)
#define RGB565_WHITE     0xffffu

/* Depths. A larger value is nearer the camera, so both volume depths are in front. */
#define POLY_Z           10.0f
#define VOLUME_Z         100.0f
#define FLIP_Z           200.0f

/* Most differing pixels a test prints before it only counts them. */
#define DIFF_PRINT_MAX   4u

#ifdef HACC_NETSHOT_PREFIX
/* Frames drawn before a screenshot, so the picture is the one on screen. */
#define SHOT_FRAMES      3u
#endif

/* Which triangles the modifier volume of a test is made of. */
enum volume_shape {
    VOLUME_NONE = 0,
    VOLUME_RIGHT_HALF,
    VOLUME_FLIP_ONLY,
    VOLUME_RIGHT_HALF_FLIPPED
};

/* A screen rectangle from (x0, y0) to (x1, y1). */
typedef struct rect {
    float x0;
    float y0;
    float x1;
    float y1;
} rect_t;

/* Base and offset colour of both parameter sets of a two-parameter vertex. */
typedef struct two_param_colours {
    uint32_t argb_out;
    uint32_t oargb_out;
    uint32_t argb_in;
    uint32_t oargb_in;
} two_param_colours_t;

/* Wrong pixels of one readback, counted apart for outside and inside the volume. */
typedef struct region_count {
    uint32_t out_px;
    uint32_t out_err;
    uint32_t in_px;
    uint32_t in_err;
    uint32_t max_d;
} region_count_t;

/* One test: its name, which set carries the bump light, and the volume it draws. */
typedef struct probe_case {
    const char        *tag;
    bool               lit_inside;
    enum volume_shape  shape;
    bool               has_flip;
    enum volume_shape  unflipped_shape;
} probe_case_t;

static const rect_t TILE_RECT = { 0.0f, 0.0f, (float)TILE_W, (float)TILE_H };
static const rect_t SCREEN_RECT = { 0.0f, 0.0f, (float)FB_W, (float)FB_H };
#ifdef HACC_NETSHOT_PREFIX
static const rect_t SHOW_RECT = { 192.0f, 112.0f, 448.0f, 368.0f };
#endif

/*
 * A1: with no volume every pixel is outside, so all of it must be the lit reference. This
 *     proves a two-parameter header with a bump texture draws at all.
 * A2: left half outside (lit reference), right half inside (ambient reference). This is the
 *     lighting switch itself.
 * A3: the sets are swapped, so the left half is ambient and the right half is lit. This
 *     proves the inside set can carry a bump light word too.
 * B1: a volume of one screen-covering rectangle puts every pixel inside (all ambient).
 * B2: the same rectangle added to the A2 volume swaps the halves: left inside, right outside.
 * Every test passes when out_err and in_err are both 0. For B1 and B2, unflipped_err counts
 * the pixels that fit the picture without the flip; it is the full pixel count when the flip
 * works and 0 when the screen-covering rectangle had no effect.
 */
static const probe_case_t CASES[] = {
    { "A1 TWO_PARAM_NO_VOLUME", false, VOLUME_NONE, false, VOLUME_NONE },
    { "A2 TWO_PARAM_SPLIT", false, VOLUME_RIGHT_HALF, false, VOLUME_NONE },
    { "A3 TWO_PARAM_SPLIT_SWAPPED", true, VOLUME_RIGHT_HALF, false, VOLUME_NONE },
    { "B1 PARITY_FLIP_ALONE", false, VOLUME_FLIP_ONLY, true, VOLUME_NONE },
    { "B2 PARITY_FLIP_SPLIT", false, VOLUME_RIGHT_HALF_FLIPPED, true, VOLUME_RIGHT_HALF }
};
#define CASE_COUNT (sizeof(CASES) / sizeof(CASES[0]))

static uint32_t fb_rows[TILE_H * FB_W] __attribute__((aligned(32)));
static uint32_t ref_lit[TILE_PX];
static uint32_t ref_amb[TILE_PX];
static uint32_t got[TILE_PX];

static uint16_t ram_bump[TILE_PX] __attribute__((aligned(32)));
static uint16_t ram_flat[FLAT_PX] __attribute__((aligned(32)));

static pvr_ptr_t     vram_bump;
static pvr_ptr_t     vram_flat;
static pvr_mod_hdr_t g_mod_other;
static pvr_mod_hdr_t g_mod_last;

/*
 * False once a wait for the chip or a read-back has failed. Every later test and screenshot
 * is then skipped, so no more scenes are sent to a chip that did not finish.
 */
static bool chip_ok = true;

/* Elevation and azimuth stored in the bump texel at column x, row y. */
static uint8_t bump_elev(uint32_t y) {
    return (uint8_t)(BUMP_ELEV_BASE + y * BUMP_ELEV_STEP);
}

static uint8_t bump_azim(uint32_t x) {
    return (uint8_t)(x * BUMP_AZIM_STEP);
}

/*
 * The bump value expected for one texel under the probe's light word, 0 to 255:
 * K1 + K2 * sin(S) + K3 * cos(S) * cos(R - Q).
 */
static uint8_t model_bump_u8(uint8_t elev_s, uint8_t azim_r) {
    const float s = (float)elev_s * ELEV_STEP_RAD;
    const float d = (float)(uint8_t)(azim_r - LIGHT_Q) * AZIM_STEP_RAD;
    const float v = (float)LIGHT_K1 + (float)LIGHT_K2 * shz_sinf(s)
                  + (float)LIGHT_K3 * shz_cosf(s) * shz_cosf(d);

    return (uint8_t)shz_clampf(v, 0.0f, 255.0f);
}

static uint32_t abs_diff_u32(uint32_t a, uint32_t b) {
    return (a > b) ? (a - b) : (b - a);
}

/* Largest difference between two pixels over their red, green and blue channels. */
static uint32_t rgb_max_diff(uint32_t a, uint32_t b) {
    const uint32_t dr = abs_diff_u32((a >> RED_SHIFT) & CHANNEL_MASK,
                                     (b >> RED_SHIFT) & CHANNEL_MASK);
    const uint32_t dg = abs_diff_u32((a >> GREEN_SHIFT) & CHANNEL_MASK,
                                     (b >> GREEN_SHIFT) & CHANNEL_MASK);
    const uint32_t db = abs_diff_u32(a & CHANNEL_MASK, b & CHANNEL_MASK);
    uint32_t d = dr;

    if (dg > d) {
        d = dg;
    }
    if (db > d) {
        d = db;
    }
    return d;
}

/*
 * Copy the top-left tile of the framebuffer into dst. Returns false and clears chip_ok if
 * the read fails.
 */
static bool read_fb_tile32(uint32_t *dst) {
    const uint32_t sof = PVR_GET(PVR_RENDER_ADDR) & FB_OFFSET_MASK;
    const pvr_ptr_t fb = (pvr_ptr_t)(uintptr_t)(VRAM_32_BASE | sof);
    uint32_t y;

    if (sh4der_pvrx_vram_download(fb_rows, fb, FB_DL_BYTES, SH4DER_PVRX_AREA_32,
                                  SH4DER_PVRX_END_POLL, DMA_TIMEOUT) != 0) {
        chip_ok = false;
        return false;
    }
    for (y = 0u; y < TILE_H; y++) {
        shz_memcpy4(&dst[y * TILE_W], &fb_rows[y * FB_W], TILE_W * sizeof(uint32_t));
    }
    return true;
}

/*
 * End the open scene, wait for the chip and return its render time in microseconds. Clears
 * chip_ok and returns 0 when the wait fails or times out.
 */
static uint32_t finish_scene_us(void) {
    pvr_stats_t st;

    sh4der_pvrx_scene_finish();
    if (sh4der_pvrx_wait_idle() != 0) {
        chip_ok = false;
        return 0u;
    }
    if (pvr_get_stats(&st) != 0) {
        return 0u;
    }
    return (uint32_t)(st.rnd_last_time / HACC_NS_PER_US);
}

/* Build and upload the bump texture and the small white texture. */
static void init_textures(void) {
    uint32_t x;
    uint32_t y;
    uint32_t i;

    for (y = 0u; y < TILE_H; y++) {
        for (x = 0u; x < TILE_W; x++) {
            ram_bump[y * TILE_W + x] = hacc_bump_pack_texel(bump_elev(y), bump_azim(x));
        }
    }
    for (i = 0u; i < FLAT_PX; i++) {
        ram_flat[i] = RGB565_WHITE;
    }
    pvr_txr_load(ram_bump, vram_bump, TILE_PX * sizeof(uint16_t));
    pvr_txr_load(ram_flat, vram_flat, FLAT_PX * sizeof(uint16_t));
}

/* Build a one-parameter header that draws the white texture times the vertex colour. */
static void compile_flat_hdr(pvr_poly_hdr_t *hdr) {
    pvr_poly_cxt_t cxt;
    const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, fmt, (int)FLAT_SIDE, (int)FLAT_SIDE, vram_flat,
                     PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_compile(hdr, &cxt);
}

/*
 * Build a two-parameter header for the opaque list. One set is the bump texture with its
 * light word in the offset colour, the other is the white texture times a flat colour. The
 * bump set is the outside set, or the inside set when lit_inside is true. The bump texture
 * is not twiddled, so its filter must stay off: bilinear there hangs the chip.
 */
static void compile_two_param_hdr(pvr_poly_mod_hdr_t *hdr, bool lit_inside) {
    pvr_poly_cxt_t cxt;
    const int bump_fmt = PVR_TXRFMT_BUMP | PVR_TXRFMT_NONTWIDDLED;
    const int flat_fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;

    if (lit_inside) {
        pvr_poly_cxt_txr_mod(&cxt, PVR_LIST_OP_POLY,
                             flat_fmt, (int)FLAT_SIDE, (int)FLAT_SIDE, vram_flat,
                             PVR_FILTER_NONE,
                             bump_fmt, (int)TILE_W, (int)TILE_H, vram_bump,
                             PVR_FILTER_NONE);
        cxt.txr.env = PVR_TXRENV_MODULATE;
        cxt.txr2.env = PVR_TXRENV_DECAL;
    } else {
        pvr_poly_cxt_txr_mod(&cxt, PVR_LIST_OP_POLY,
                             bump_fmt, (int)TILE_W, (int)TILE_H, vram_bump,
                             PVR_FILTER_NONE,
                             flat_fmt, (int)FLAT_SIDE, (int)FLAT_SIDE, vram_flat,
                             PVR_FILTER_NONE);
        cxt.txr.env = PVR_TXRENV_DECAL;
        cxt.txr2.env = PVR_TXRENV_MODULATE;
    }
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.specular = true;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.txr2.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_mod_compile(hdr, &cxt);
}

/* The vertex colours that go with compile_two_param_hdr for the same lit_inside. */
static two_param_colours_t two_param_colours(bool lit_inside) {
    const uint32_t light_word = hacc_bump_pack_oargb(LIGHT_K1, LIGHT_K2, LIGHT_K3, LIGHT_Q);
    two_param_colours_t c;

    if (lit_inside) {
        c.argb_out = AMBIENT_ARGB;
        c.oargb_out = 0u;
        c.argb_in = HACC_COL_BLACK;
        c.oargb_in = light_word;
    } else {
        c.argb_out = HACC_COL_BLACK;
        c.oargb_out = light_word;
        c.argb_in = AMBIENT_ARGB;
        c.oargb_in = 0u;
    }
    return c;
}

/* Fill one two-parameter vertex. Both sets use the same texture coordinate (tu, tv). */
static void set_two_param_vertex(pvr_vertex_tpcm_t *v,
                                 uint32_t flags,
                                 float x,
                                 float y,
                                 float tu,
                                 float tv,
                                 const two_param_colours_t *c) {
    v->flags = flags;
    v->x = x;
    v->y = y;
    v->z = POLY_Z;
    v->u0 = tu;
    v->v0 = tv;
    v->argb0 = c->argb_out;
    v->oargb0 = c->oargb_out;
    v->u1 = tu;
    v->v1 = tv;
    v->argb1 = c->argb_in;
    v->oargb1 = c->oargb_in;
    v->d1 = 0u;
    v->d2 = 0u;
    v->d3 = 0u;
    v->d4 = 0u;
}

/* Send rectangle r as one two-parameter strip of four vertices, through the store queues. */
static void send_two_param_quad(const pvr_poly_mod_hdr_t *hdr,
                                const rect_t *r,
                                const two_param_colours_t *c) {
    pvr_vertex_tpcm_t v[4];

    set_two_param_vertex(&v[0], PVR_CMD_VERTEX, r->x0, r->y0, 0.0f, 0.0f, c);
    set_two_param_vertex(&v[1], PVR_CMD_VERTEX, r->x1, r->y0, 1.0f, 0.0f, c);
    set_two_param_vertex(&v[2], PVR_CMD_VERTEX, r->x0, r->y1, 0.0f, 1.0f, c);
    set_two_param_vertex(&v[3], PVR_CMD_VERTEX_EOL, r->x1, r->y1, 1.0f, 1.0f, c);
    sh4der_sqsend_bytes_run(hdr, sizeof(*hdr));
    sh4der_sqsend_bytes_run(v, sizeof(v));
}

/* Send one flat modifier volume triangle at depth z. */
static void send_volume_tri(float ax, float ay, float bx, float by, float cx, float cy, float z) {
    pvr_modifier_vol_t mv;

    mv.flags = PVR_CMD_VERTEX_EOL;
    mv.ax = ax;
    mv.ay = ay;
    mv.az = z;
    mv.bx = bx;
    mv.by = by;
    mv.bz = z;
    mv.cx = cx;
    mv.cy = cy;
    mv.cz = z;
    mv.d1 = 0u;
    mv.d2 = 0u;
    mv.d3 = 0u;
    mv.d4 = 0u;
    mv.d5 = 0u;
    mv.d6 = 0u;
    sh4der_sqsend_bytes_run(&mv, sizeof(mv));
}

/*
 * Send rectangle r as two volume triangles at depth z. When closes_volume is true the second
 * triangle is marked as the last one of an inclusion volume; otherwise more triangles of the
 * same volume must follow.
 */
static void send_volume_rect(const rect_t *r, float z, bool closes_volume) {
    sh4der_sqsend_bytes_run(&g_mod_other, sizeof(g_mod_other));
    send_volume_tri(r->x0, r->y0, r->x1, r->y0, r->x0, r->y1, z);
    if (closes_volume) {
        sh4der_sqsend_bytes_run(&g_mod_last, sizeof(g_mod_last));
    }
    send_volume_tri(r->x1, r->y0, r->x1, r->y1, r->x0, r->y1, z);
}

/*
 * Send the volume of one test for a polygon drawn in r. The half volume covers the right
 * half of r. The flip is a rectangle over the whole screen, nearer than everything else, in
 * the same volume, so it adds one face in front of every pixel.
 */
static void send_volume(enum volume_shape shape, const rect_t *r) {
    const rect_t half = { (r->x0 + r->x1) * 0.5f, r->y0, r->x1, r->y1 };

    if (shape == VOLUME_RIGHT_HALF) {
        send_volume_rect(&half, VOLUME_Z, true);
    } else if (shape == VOLUME_FLIP_ONLY) {
        send_volume_rect(&SCREEN_RECT, FLIP_Z, true);
    } else if (shape == VOLUME_RIGHT_HALF_FLIPPED) {
        send_volume_rect(&half, VOLUME_Z, false);
        send_volume_rect(&SCREEN_RECT, FLIP_Z, true);
    }
}

/*
 * Render one scene: a two-parameter rectangle in r and the volume of shape. Returns the
 * chip's render time in microseconds.
 */
static uint32_t draw_case(const rect_t *r, bool lit_inside, enum volume_shape shape) {
    pvr_poly_mod_hdr_t hdr;
    const two_param_colours_t colours = two_param_colours(lit_inside);

    compile_two_param_hdr(&hdr, lit_inside);
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_two_param_quad(&hdr, r, &colours);
    pvr_list_finish();
    if (shape != VOLUME_NONE) {
        pvr_list_begin(PVR_LIST_OP_MOD);
        send_volume(shape, r);
        pvr_list_finish();
    }
    return finish_scene_us();
}

/* True when tile column x is predicted to be inside the volume of shape. */
static bool predicted_inside(enum volume_shape shape, uint32_t x) {
    if (shape == VOLUME_RIGHT_HALF) {
        return x >= SPLIT_X;
    }
    if (shape == VOLUME_FLIP_ONLY) {
        return true;
    }
    if (shape == VOLUME_RIGHT_HALF_FLIPPED) {
        return x < SPLIT_X;
    }
    return false;
}

/*
 * Compare the readback in got with the picture predicted for shape, built on the SH-4 from
 * the two reference tiles. tag names the test in the lines printed for the first differing
 * pixels; pass NULL to print none.
 */
static region_count_t count_errors(bool lit_inside, enum volume_shape shape, const char *tag) {
    region_count_t n = { 0u, 0u, 0u, 0u, 0u };
    uint32_t printed = 0u;
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < TILE_H; y++) {
        for (x = 0u; x < TILE_W; x++) {
            const uint32_t i = y * TILE_W + x;
            const bool inside = predicted_inside(shape, x);
            const bool lit = (inside == lit_inside);
            const uint32_t want = (lit ? ref_lit[i] : ref_amb[i]) & RGB_MASK;
            const uint32_t have = got[i] & RGB_MASK;
            const uint32_t d = rgb_max_diff(have, want);

            if (inside) {
                n.in_px++;
            } else {
                n.out_px++;
            }
            if (d == 0u) {
                continue;
            }
            if (inside) {
                n.in_err++;
            } else {
                n.out_err++;
            }
            if (d > n.max_d) {
                n.max_d = d;
            }
            if (tag && printed < DIFF_PRINT_MAX) {
                printf("  %s diff (%lu,%lu) got=%06lx want=%06lx\n", tag,
                       (unsigned long)x, (unsigned long)y,
                       (unsigned long)have, (unsigned long)want);
                printed++;
            }
        }
    }
    return n;
}

/*
 * R0: draw the bump texture with a plain one-parameter polygon and keep the picture as the
 * lit reference. The blue channel is compared with the SH-4 model of the bump formula;
 * model_err counts pixels further than MODEL_TOLERANCE from it. On Holly 2.42 the chip's
 * value differs from the float formula by up to 8 steps (2 below it at the centre pixel), so
 * model_err is not 0 there; no fixed-point model has been fitted. The tests after R1 do not
 * depend on the model, because they compare with this picture as the chip drew it.
 */
static void run_r0_ref_bump(void) {
    pvr_poly_hdr_t hdr;
    const uint32_t light_word = hacc_bump_pack_oargb(LIGHT_K1, LIGHT_K2, LIGHT_K3, LIGHT_Q);
    uint32_t us;
    uint32_t err = 0u;
    uint32_t max_d = 0u;
    uint32_t x;
    uint32_t y;

    if (!chip_ok) {
        return;
    }
    hacc_bump_compile_hdr(&hdr, PVR_LIST_OP_POLY, (int)TILE_W, (int)TILE_H, vram_bump);
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_bump_emit_rect(&hdr, (float)TILE_W, (float)TILE_H, POLY_Z, light_word);
    pvr_list_finish();
    us = finish_scene_us();
    if (!chip_ok || !read_fb_tile32(ref_lit)) {
        printf("R0 REF_BUMP: chip wait or read-back FAILED\n");
        return;
    }

    for (y = 0u; y < TILE_H; y++) {
        for (x = 0u; x < TILE_W; x++) {
            const uint32_t model = model_bump_u8(bump_elev(y), bump_azim(x));
            const uint32_t d = abs_diff_u32(ref_lit[y * TILE_W + x] & CHANNEL_MASK, model);

            if (d > MODEL_TOLERANCE) {
                err++;
            }
            if (d > max_d) {
                max_d = d;
            }
        }
    }
    printf("R0 REF_BUMP: model_err=%lu/%lu max_d=%lu centre_rgb=%06lx us=%lu\n",
           (unsigned long)err, (unsigned long)TILE_PX, (unsigned long)max_d,
           (unsigned long)(ref_lit[(TILE_H / 2u) * TILE_W + TILE_W / 2u] & RGB_MASK),
           (unsigned long)us);
}

/* One colour channel after the chip multiplies it by a full-white texel: times 255 / 256. */
static uint32_t white_modulate_u8(uint32_t channel) {
    return (channel * CHANNEL_MASK) >> WHITE_MODULATE_SHIFT;
}

/* The red, green and blue the chip draws for AMBIENT_ARGB times the white texture. */
static uint32_t ambient_want_rgb(void) {
    const uint32_t r = white_modulate_u8((AMBIENT_ARGB >> RED_SHIFT) & CHANNEL_MASK);
    const uint32_t g = white_modulate_u8((AMBIENT_ARGB >> GREEN_SHIFT) & CHANNEL_MASK);
    const uint32_t b = white_modulate_u8(AMBIENT_ARGB & CHANNEL_MASK);

    return (r << RED_SHIFT) | (g << GREEN_SHIFT) | b;
}

/*
 * R1: draw the flat ambient colour with a plain one-parameter polygon and keep the picture
 * as the shadowed reference. The chip multiplies the colour by the white texel as times
 * 255 / 256 rounded down, so each channel comes out one step under the vertex colour. It
 * passes when colour_err is 0 (every pixel is that colour) and lit_differs is above 0 (the
 * two references can be told apart).
 */
static void run_r1_ref_ambient(void) {
    pvr_poly_hdr_t hdr;
    uint32_t us;
    uint32_t err = 0u;
    uint32_t differs = 0u;
    uint32_t i;
    const uint32_t want = ambient_want_rgb();

    if (!chip_ok) {
        return;
    }
    compile_flat_hdr(&hdr);
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&hdr, 0.0f, 0.0f, (float)TILE_W, (float)TILE_H, POLY_Z,
                 0.0f, 0.0f, 1.0f, 1.0f, AMBIENT_ARGB, AMBIENT_ARGB);
    pvr_list_finish();
    us = finish_scene_us();
    if (!chip_ok || !read_fb_tile32(ref_amb)) {
        printf("R1 REF_AMBIENT: chip wait or read-back FAILED\n");
        return;
    }

    for (i = 0u; i < TILE_PX; i++) {
        if ((ref_amb[i] & RGB_MASK) != want) {
            err++;
        }
        if ((ref_amb[i] & RGB_MASK) != (ref_lit[i] & RGB_MASK)) {
            differs++;
        }
    }
    printf("R1 REF_AMBIENT: colour_err=%lu/%lu lit_differs=%lu/%lu centre_rgb=%06lx us=%lu\n",
           (unsigned long)err, (unsigned long)TILE_PX,
           (unsigned long)differs, (unsigned long)TILE_PX,
           (unsigned long)(ref_amb[(TILE_H / 2u) * TILE_W + TILE_W / 2u] & RGB_MASK),
           (unsigned long)us);
}

/*
 * Draw one test in the tile, read it back and print its result line. Does nothing once
 * chip_ok is false.
 */
static void run_case(const probe_case_t *c) {
    uint32_t us;
    region_count_t n;
    region_count_t unflipped;

    if (!chip_ok) {
        return;
    }
    us = draw_case(&TILE_RECT, c->lit_inside, c->shape);
    if (!chip_ok || !read_fb_tile32(got)) {
        printf("%s: chip wait or read-back FAILED\n", c->tag);
        return;
    }
    n = count_errors(c->lit_inside, c->shape, c->tag);
    if (!c->has_flip) {
        printf("%s: out_err=%lu/%lu in_err=%lu/%lu max_d=%lu us=%lu\n", c->tag,
               (unsigned long)n.out_err, (unsigned long)n.out_px,
               (unsigned long)n.in_err, (unsigned long)n.in_px,
               (unsigned long)n.max_d, (unsigned long)us);
        return;
    }
    unflipped = count_errors(c->lit_inside, c->unflipped_shape, NULL);
    printf("%s: out_err=%lu/%lu in_err=%lu/%lu max_d=%lu unflipped_err=%lu/%lu us=%lu\n",
           c->tag,
           (unsigned long)n.out_err, (unsigned long)n.out_px,
           (unsigned long)n.in_err, (unsigned long)n.in_px,
           (unsigned long)n.max_d,
           (unsigned long)(unflipped.out_err + unflipped.in_err), (unsigned long)TILE_PX,
           (unsigned long)us);
}

#ifdef HACC_NETSHOT_PREFIX
/*
 * Draw one test enlarged in the middle of the screen and save a screenshot of it as name.
 * Does nothing once chip_ok is false.
 */
static void shoot_case(const char *name, bool lit_inside, enum volume_shape shape) {
    uint32_t i;

    for (i = 0u; i < SHOT_FRAMES && chip_ok; i++) {
        (void)draw_case(&SHOW_RECT, lit_inside, shape);
    }
    if (!chip_ok) {
        printf("shot %s: skipped, chip wait or read-back FAILED\n", name);
        return;
    }
    sh4der_netshot(name);
}
#endif

/* Print the tile accelerator's error counts since start-up. */
static void print_ta_errors(void) {
    sh4der_pvrx_ta_t ta_now;
    uint32_t i;

    sh4der_pvrx_ta_errors(&ta_now);
    printf("probe07_modvol_light: ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", sh4der_pvrx_ta_opb_switches());
}

int main(void) {
    pvr_init_params_t params = {
        { PVR_BINSIZE_16, PVR_BINSIZE_16, PVR_BINSIZE_16, PVR_BINSIZE_16, PVR_BINSIZE_0 },
        VBUF_BYTES, 0, 0, 0, OPB_OVERFLOW, 0
    };
    uint32_t saved_cfg2;
    uint32_t saved_shadow;
    uint32_t shadow_off;
    uint32_t i;

    sh4der_reset_install();
    vid_set_mode(DM_640x480, PM_RGB0888);
    if (pvr_init(&params) != 0) {
        printf("probe07_modvol_light: pvr_init FAILED\n");
        vid_set_mode(DM_640x480, PM_RGB565);
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(0.0f, 0.0f, 0.0f);
#ifdef HACC_NETSHOT_PREFIX
    sh4der_netshot_files(HACC_NETSHOT_PREFIX);
#endif

    vram_bump = pvr_mem_malloc(TILE_PX * sizeof(uint16_t));
    vram_flat = pvr_mem_malloc(FLAT_PX * sizeof(uint16_t));
    if (!vram_bump || !vram_flat) {
        printf("probe07_modvol_light: VRAM alloc FAILED\n");
        goto cleanup;
    }

    /* Two-parameter polygons need the cheap shadow mode off, so switch it off explicitly. */
    saved_cfg2 = PVR_GET(PVR_FB_CFG_2);
    saved_shadow = PVR_GET(PVR_CHEAP_SHADOW);
    shadow_off = hacc_impulse_cheap_shadow_reg(false, (uint8_t)(saved_shadow & SHADOW_SCALE_MASK));
    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);
    PVR_SET(PVR_CHEAP_SHADOW, shadow_off);
    printf("probe07_modvol_light: cheap_shadow_reg was=%03lx now=%03lx\n",
           (unsigned long)saved_shadow, (unsigned long)PVR_GET(PVR_CHEAP_SHADOW));

    init_textures();
    pvr_mod_compile(&g_mod_other, PVR_LIST_OP_MOD, PVR_MODIFIER_OTHER_POLY, PVR_CULLING_NONE);
    pvr_mod_compile(&g_mod_last, PVR_LIST_OP_MOD, PVR_MODIFIER_INCLUDE_LAST_POLY,
                    PVR_CULLING_NONE);

    run_r0_ref_bump();
    run_r1_ref_ambient();
    for (i = 0u; i < CASE_COUNT; i++) {
        run_case(&CASES[i]);
    }
#ifdef HACC_NETSHOT_PREFIX
    shoot_case("a2-split", false, VOLUME_RIGHT_HALF);
    shoot_case("b2-flip-split", false, VOLUME_RIGHT_HALF_FLIPPED);
#endif

    sh4der_pvrx_wait_idle();
    PVR_SET(PVR_CHEAP_SHADOW, saved_shadow);
    PVR_SET(PVR_FB_CFG_2, saved_cfg2);

cleanup:
    sh4der_pvrx_wait_idle();
    print_ta_errors();
    if (vram_flat) {
        pvr_mem_free(vram_flat);
    }
    if (vram_bump) {
        pvr_mem_free(vram_bump);
    }
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    vid_set_mode(DM_640x480, PM_RGB565);
    printf("probe07_modvol_light: clean exit\n");
    return 0;
}
