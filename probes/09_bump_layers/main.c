/*
 * Probe 09 (Bump Layers): hardware checks for bump-lit material layers drawn over a surface
 * (docs/research/09-pbr-suite-spec.md, probes P1, P2, P3, P4, P6 and P7).
 * REF: an opaque bump tile, the reference every later check is compared with
 * P2:  are red, green and blue of a bump layer equal, and what does the vertex colour do?
 * P3:  does a K sum above 255 clamp or wrap, and is the level linear in the K scale?
 * P1:  a bump polygon in the translucent list as a multiply and as an add
 * P6:  a bump polygon in perspective, and which way a dome is lit for four light directions
 * P7:  twelve layers on a mesh built from strips, with translucent sorting switched off
 * P4:  twiddled bump textures at 64, 128 and 256, point-filtered and then bilinear
 *
 * File: probes/09_bump_layers/main.c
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

/* Screen width, the 32 x 32 test tile and the 64 x 64 test area in the top-left corner. */
#define FB_W             640u
#define TILE             32u
#define TILE_PX          (TILE * TILE)
#define AREA             64u
#define AREA_PX          (AREA * AREA)

/* A read-back copies the top AREA rows of the screen at most, at 4 bytes per pixel. */
#define FB_READ_BYTES    (AREA * FB_W * 4u)
#define DMA_TIMEOUT_US   2000000u

/* PVR_RENDER_ADDR keeps the framebuffer offset in its low 23 bits. */
#define FB_OFFSET_MASK   0x007fffffu

/* Base of video memory in the 32-bit access area. */
#define VRAM_32_BASE     0x05000000u

/* PVR_FB_CFG_2 pixel format for a 32-bit render output. */
#define CFG2_ARGB8888    0x00000006u

#define VBUF_BYTES       (512u * 1024u)
#define OPB_OVERFLOW     3

/* Channels of one ARGB8888 pixel. */
#define RGB_MASK         0x00ffffffu
#define CHANNEL_MASK     0xffu
#define RED_SHIFT        16u
#define GREEN_SHIFT      8u

/* The chip multiplies a value by a full-white colour as times 255, shifted right by this. */
#define WHITE_MUL_SHIFT  8u

/* The highest level the bump unit has been seen to return. */
#define BUMP_LEVEL_TOP   252u

/* The light word of the reference tile: K1, K2, K3 and the light direction Q. */
#define LIGHT_K1         32u
#define LIGHT_K2         96u
#define LIGHT_K3         126u
#define LIGHT_Q          64u

/* P3: a word whose K1 + K2 passes 255 wherever the texel stands up from the surface. */
#define OVER_K1          200u
#define OVER_K2          200u

/* P3: largest difference accepted between the half-scale tile and half the reference. */
#define HALF_TOLERANCE   2u

/* P2: largest difference accepted when the level is used as a blend alpha. */
#define ALPHA_TOLERANCE  1u

/* The reference bump pattern: elevation grows down the tile, azimuth turns once across. */
#define BUMP_ELEV_BASE   32u
#define BUMP_ELEV_STEP   4u
#define BUMP_AZIM_STEP   8u

/* Colours of the P2 and P1 checks. */
#define P2_GREY_ARGB     0xff404040u
#define P2_TINT_ARGB     0xff804020u
#define P2_ODD_ARGB      0xff5533c1u

/* The decal table has one entry for each 8-bit level, printed this many to a line. */
#define DECAL_LEVELS         256u
#define DECAL_TABLE_PER_LINE 16u
#define DECAL_ROUND_HALF     128u
#define P1_MUL_ARGB      0xffc8a078u
#define P1_ADD_ARGB      0xff203040u

/* The light word of the dome: a little head-on light and a strong sideways term. */
#define DOME_K2          64u
#define DOME_K3          127u
#define DOME_DIRECTIONS  4u
#define DOME_Q_STEP      64u
#define DOME_HALF        (AREA / 2u)

/* P6: 1/w at the left and right edges of the perspective quad. */
#define PERSP_Z_LEFT     1.0f
#define PERSP_Z_RIGHT    0.5f

/* Depth of every flat test quad (larger is nearer). */
#define FLAT_Z           1.0f

/* P7: the mesh is GRID_QUADS x GRID_QUADS quads of GRID_STEP pixels, one strip a row. */
#define GRID_QUADS       8u
#define GRID_POINTS      (GRID_QUADS + 1u)
#define GRID_STEP        (AREA / GRID_QUADS)

/* P7: 1/w of a mesh vertex is this base plus a small bump that differs from vertex to vertex. */
#define GRID_Z_BASE      0.5f
#define GRID_Z_BUMP      0.004f
#define GRID_Z_PERIOD    11u

/* P7: layer 1 loads ACC2, layers 2 to 11 each add to R0, layer 12 adds ACC2 to R0. */
#define MESH_ADD_LAYERS  10u
#define MESH_ACC2_ARGB   0xff303030u
#define MESH_ADD_ARGB    0xff101010u
#define MESH_WANT        0xd0u
#define MESH_OCCL_ARGB   0xff000040u
#define MESH_WANT_OCCL   0x40u
#define MESH_OCCL_X      48u
#define MESH_OCCL_Z      2.0f

_Static_assert(MESH_WANT == 0x30u + MESH_ADD_LAYERS * 0x10u, "MESH_WANT is the sum of the layers");

/* P4: sizes of the three twiddled bump textures, and the largest. */
#define TWID_SMALL       64u
#define TWID_MEDIUM      128u
#define TWID_LARGE       256u

/* Most differing pixels a check prints before it only counts them. */
#define DIFF_PRINT_MAX   4u

#ifdef HACC_NETSHOT_PREFIX
/* Frames the dome is drawn before a screenshot, so the picture is the one on screen. */
#define SHOT_FRAMES      3u
#define SHOT_SIZE        256.0f
#endif

/* Candidate rules for a decal bump layer over a base colour; see decal_ref. */
enum decal_rule {
    DECAL_RULE_PROMOTED = 0,
    DECAL_RULE_PLAIN,
    DECAL_RULE_REST_PLUS_1,
    DECAL_RULE_SUM_WHITE,
    DECAL_RULE_ROUNDED,
    DECAL_RULE_CEILING,
    DECAL_RULE_COUNT
};

/* How a bump layer is blended. */
enum bump_blend {
    BUMP_OPAQUE = 0,
    BUMP_MUL_R0,
    BUMP_MUL_ACC2,
    BUMP_ADD_R0,
    BUMP_ALPHA_SRC,
    BUMP_ALPHA_DST
};

/* The order the translucent layers of the P7 mesh are sent in. */
enum mesh_order {
    MESH_AS_BASE = 0,
    MESH_ROWS_BOTTOM_UP,
    MESH_VERTICES_REVERSED
};

/* A texel of the 32 x 32 reference pattern. */
typedef struct texel_pos {
    int32_t tx;
    int32_t ty;
} texel_pos_t;

/* Everything that goes into the header of one bump layer. */
typedef struct bump_spec {
    pvr_ptr_t       tex;
    uint32_t        size;
    bool            twiddled;
    bool            bilinear;
    bool            tiled;
    int             env;
    enum bump_blend blend;
} bump_spec_t;

/* Texture coordinates of the top-left and bottom-right corners of a quad. */
typedef struct uv_rect {
    float u0;
    float v0;
    float u1;
    float v1;
} uv_rect_t;

/* How one read-back differs from the picture a check expects. */
typedef struct diff_count {
    uint32_t err;
    uint32_t max_d;
} diff_count_t;

static const uv_rect_t UV_FULL = { 0.0f, 0.0f, 1.0f, 1.0f };

/*
 * Two repeats of a 64-texel texture across the tile, shifted by one texel so every pixel
 * centre lands between two texels of the same 2 x 2 block.
 */
static const uv_rect_t UV_TILED = {
    1.0f / 64.0f, 1.0f / 64.0f, 2.0f + 1.0f / 64.0f, 2.0f + 1.0f / 64.0f
};

static uint32_t fb_rows[AREA * FB_W] __attribute__((aligned(32)));
static uint32_t ref[TILE_PX];
static uint32_t got[AREA_PX];

static uint16_t ram_bump32[TILE_PX] __attribute__((aligned(32)));
static uint16_t ram_dome[AREA_PX] __attribute__((aligned(32)));
static uint16_t ram_twid[TWID_LARGE * TWID_LARGE] __attribute__((aligned(32)));

static pvr_ptr_t vram_bump32;
static pvr_ptr_t vram_dome;
static pvr_ptr_t vram_twid64;
static pvr_ptr_t vram_twid128;
static pvr_ptr_t vram_twid256;

/* The chip's render time of the last scene, in microseconds. */
static uint32_t last_us;

/*
 * False once a wait for the chip or a read-back has failed. Every check then does nothing,
 * so no more scenes are sent to a chip that did not finish.
 */
static bool chip_ok = true;

/* Print which check saw the failure and stop all later checks. */
static void chip_fail(const char *check) {
    printf("%s: chip wait or read-back FAILED\n", check);
    chip_ok = false;
}

static uint32_t light_word(void) {
    return hacc_bump_pack_oargb(LIGHT_K1, LIGHT_K2, LIGHT_K3, LIGHT_Q);
}

static uint32_t abs_diff(uint32_t a, uint32_t b) {
    return (a > b) ? (a - b) : (b - a);
}

static uint32_t red_of(uint32_t argb) {
    return (argb >> RED_SHIFT) & CHANNEL_MASK;
}

static uint32_t green_of(uint32_t argb) {
    return (argb >> GREEN_SHIFT) & CHANNEL_MASK;
}

static uint32_t blue_of(uint32_t argb) {
    return argb & CHANNEL_MASK;
}

static uint32_t pack_rgb(uint32_t r, uint32_t g, uint32_t b) {
    return (r << RED_SHIFT) | (g << GREEN_SHIFT) | b;
}

/* Largest difference between two pixels over their red, green and blue channels. */
static uint32_t rgb_max_diff(uint32_t a, uint32_t b) {
    uint32_t d = abs_diff(red_of(a), red_of(b));
    const uint32_t dg = abs_diff(green_of(a), green_of(b));
    const uint32_t db = abs_diff(blue_of(a), blue_of(b));

    if (dg > d) {
        d = dg;
    }
    if (db > d) {
        d = db;
    }
    return d;
}

/* One channel after the chip multiplies it by a full-white colour: times 255 / 256. */
static uint32_t white_mul(uint32_t v) {
    return (v * CHANNEL_MASK) >> WHITE_MUL_SHIFT;
}

/* One channel c of R0 after a multiply layer whose source level is level. */
static uint32_t mul_ref(uint32_t c, uint32_t level) {
    return (c * hacc_kbyte(level)) >> 8;
}

/* Elevation and azimuth of the reference pattern at column x, row y of the 32 x 32 tile. */
static uint8_t bump_elev(uint32_t y) {
    return (uint8_t)(BUMP_ELEV_BASE + y * BUMP_ELEV_STEP);
}

static uint8_t bump_azim(uint32_t x) {
    return (uint8_t)(x * BUMP_AZIM_STEP);
}

/* End the open scene, wait for the chip and keep its render time. False if the wait fails. */
static bool scene_end(const char *check) {
    pvr_stats_t st;

    sh4der_pvrx_scene_finish();
    if (sh4der_pvrx_wait_idle() != 0) {
        chip_fail(check);
        return false;
    }
    last_us = 0u;
    if (pvr_get_stats(&st) == 0) {
        last_us = (uint32_t)(st.rnd_last_time / HACC_NS_PER_US);
    }
    return true;
}

/* Copy the top-left size x size pixels of the framebuffer into dst. False if the read fails. */
static bool read_fb(const char *check, uint32_t *dst, uint32_t size) {
    const uint32_t sof = PVR_GET(PVR_RENDER_ADDR) & FB_OFFSET_MASK;
    const pvr_ptr_t fb = (pvr_ptr_t)(uintptr_t)(VRAM_32_BASE | sof);
    uint32_t y;

    if (sh4der_pvrx_vram_download(fb_rows, fb, size * FB_W * sizeof(uint32_t),
                                  SH4DER_PVRX_AREA_32, SH4DER_PVRX_END_POLL,
                                  DMA_TIMEOUT_US) != 0) {
        chip_fail(check);
        return false;
    }
    for (y = 0u; y < size; y++) {
        shz_memcpy4(&dst[y * size], &fb_rows[y * FB_W], size * sizeof(uint32_t));
    }
    return true;
}

/* A bump layer spec with the settings of the reference: not twiddled, decal, opaque. */
static bump_spec_t plain_spec(pvr_ptr_t tex, uint32_t size) {
    const bump_spec_t s = { tex, size, false, false, false, PVR_TXRENV_DECAL, BUMP_OPAQUE };

    return s;
}

/* Set the blend of a translucent bump layer. */
static void set_bump_blend(pvr_poly_cxt_t *cxt, enum bump_blend blend) {
    cxt->depth.comparison = PVR_DEPTHCMP_GEQUAL;
    cxt->depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt->blend.src_enable = PVR_BLEND_DISABLE;
    cxt->blend.dst_enable = PVR_BLEND_DISABLE;
    if (blend == BUMP_ADD_R0) {
        cxt->blend.src = PVR_BLEND_ONE;
        cxt->blend.dst = PVR_BLEND_ONE;
        return;
    }
    if (blend == BUMP_ALPHA_SRC || blend == BUMP_ALPHA_DST) {
        /* Blend by the layer's own alpha, which is taken from the texture. */
        cxt->gen.alpha = PVR_ALPHA_ENABLE;
        cxt->txr.alpha = PVR_TXRALPHA_ENABLE;
        cxt->blend.src = (blend == BUMP_ALPHA_SRC) ? PVR_BLEND_SRCALPHA : PVR_BLEND_ZERO;
        cxt->blend.dst = (blend == BUMP_ALPHA_SRC) ? PVR_BLEND_ZERO : PVR_BLEND_SRCALPHA;
        return;
    }
    /* As a destination factor, KallistiOS's DESTCOLOR is the chip's "other colour": the source. */
    cxt->blend.src = PVR_BLEND_ZERO;
    cxt->blend.dst = PVR_BLEND_DESTCOLOR;
    if (blend == BUMP_MUL_ACC2) {
        cxt->blend.dst_enable = PVR_BLEND_ENABLE;
    }
}

/*
 * Build the header of one bump layer. The offset bit is always set, so the chip reads the
 * light word from every polygon. Bilinear filtering is only ever asked for on a twiddled
 * texture: on a bump texture that is not twiddled it hangs the chip, so the flag is ignored
 * there.
 */
static void compile_bump_hdr(pvr_poly_hdr_t *hdr, const bump_spec_t *s) {
    pvr_poly_cxt_t cxt;
    const bool bilinear = s->twiddled && s->bilinear;
    const int twiddle = s->twiddled ? PVR_TXRFMT_TWIDDLED : PVR_TXRFMT_NONTWIDDLED;
    const pvr_list_t list = (s->blend == BUMP_OPAQUE) ? PVR_LIST_OP_POLY : PVR_LIST_TR_POLY;

    pvr_poly_cxt_txr(&cxt, list, PVR_TXRFMT_BUMP | twiddle, (int)s->size, (int)s->size,
                     s->tex, bilinear ? PVR_FILTER_BILINEAR : PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.specular = true;
    cxt.txr.env = s->env;
    cxt.txr.uv_clamp = s->tiled ? PVR_UVCLAMP_NONE : PVR_UVCLAMP_UV;
    if (s->blend != BUMP_OPAQUE) {
        set_bump_blend(&cxt, s->blend);
    }
    pvr_poly_compile(hdr, &cxt);
}

/*
 * Build an untextured header. In the translucent list it tests "nearer or equal", writes no
 * depth and blends src / dst; src_acc2 and dst_acc2 pick the second buffer for that side.
 */
static void compile_col_hdr(pvr_poly_hdr_t *hdr,
                            pvr_list_t list,
                            pvr_blend_mode_t src,
                            pvr_blend_mode_t dst,
                            bool src_acc2,
                            bool dst_acc2) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, list);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_DISABLE;
    if (list == PVR_LIST_TR_POLY) {
        cxt.depth.comparison = PVR_DEPTHCMP_GEQUAL;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = src;
        cxt.blend.dst = dst;
        cxt.blend.src_enable = src_acc2 ? PVR_BLEND_ENABLE : PVR_BLEND_DISABLE;
        cxt.blend.dst_enable = dst_acc2 ? PVR_BLEND_ENABLE : PVR_BLEND_DISABLE;
    }
    pvr_poly_compile(hdr, &cxt);
}

/* Fill one store-queue vertex record. */
static void set_rec(ksma_sqsend_rec_t *rec,
                    uint32_t flags,
                    float x,
                    float y,
                    float z,
                    float u,
                    float v,
                    uint32_t argb,
                    uint32_t oargb) {
    rec->flags = flags;
    rec->x = x;
    rec->y = y;
    rec->z = z;
    rec->u = u;
    rec->v = v;
    rec->argb = argb;
    rec->oargb = oargb;
}

/*
 * Send a size x size textured quad in the top-left corner as one strip. 1/w is z_left on
 * the left edge and z_right on the right edge. Every vertex carries the same base colour
 * and the same offset colour, which for a bump layer is the light word.
 */
static void send_bump_quad(const pvr_poly_hdr_t *hdr,
                           float size,
                           float z_left,
                           float z_right,
                           const uv_rect_t *uv,
                           uint32_t argb,
                           uint32_t oargb) {
    ksma_sqsend_rec_t rec[4];
    uint32_t sq;
    uint32_t i;

    set_rec(&rec[0], PVR_CMD_VERTEX, 0.0f, 0.0f, z_left, uv->u0, uv->v0, argb, oargb);
    set_rec(&rec[1], PVR_CMD_VERTEX, size, 0.0f, z_right, uv->u1, uv->v0, argb, oargb);
    set_rec(&rec[2], PVR_CMD_VERTEX, 0.0f, size, z_left, uv->u0, uv->v1, argb, oargb);
    set_rec(&rec[3], PVR_CMD_VERTEX_EOL, size, size, z_right, uv->u1, uv->v1, argb, oargb);

    sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, hdr);
    for (i = 0u; i < 4u; i++) {
        sq = sh4der_sqsend_rec_put_c(sq, &rec[i], rec[i].flags);
    }
    sh4der_sqsend_end(sq);
}

/* Send a flat untextured rectangle from column x0 to x1, size pixels tall, at depth z. */
static void send_col_rect(const pvr_poly_hdr_t *hdr,
                          float x0,
                          float x1,
                          float size,
                          float z,
                          uint32_t argb) {
    hacc_sq_rect(hdr, x0, 0.0f, x1, size, z, 0.0f, 0.0f, 1.0f, 1.0f, argb, argb);
}

/*
 * Render one scene that holds a single opaque bump quad of size pixels and wait for the
 * chip. Returns false if the chip did not finish.
 */
static bool render_opaque_bump(const char *check,
                               const bump_spec_t *spec,
                               float size,
                               float z_right,
                               const uv_rect_t *uv,
                               uint32_t argb,
                               uint32_t word) {
    pvr_poly_hdr_t hdr;

    compile_bump_hdr(&hdr, spec);
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_bump_quad(&hdr, size, FLAT_Z, z_right, uv, argb, word);
    pvr_list_finish();
    return scene_end(check);
}

/* Count the tile pixels whose three channels are not all equal. */
static uint32_t count_rgb_unequal(const uint32_t *tile) {
    uint32_t i;
    uint32_t n = 0u;

    for (i = 0u; i < TILE_PX; i++) {
        if (red_of(tile[i]) != green_of(tile[i]) || green_of(tile[i]) != blue_of(tile[i])) {
            n++;
        }
    }
    return n;
}

/*
 * Compare the tile in got with the picture want_fn gives, on red, green and blue. A pixel
 * counts as an error when a channel is more than tolerance away; max_d is the largest
 * difference of all. tag names the check in the lines printed for the first errors.
 */
static diff_count_t compare_tile(const char *tag,
                                 uint32_t (*want_fn)(uint32_t x, uint32_t y),
                                 uint32_t tolerance) {
    diff_count_t n = { 0u, 0u };
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < TILE; y++) {
        for (x = 0u; x < TILE; x++) {
            const uint32_t have = got[y * TILE + x] & RGB_MASK;
            const uint32_t want = want_fn(x, y) & RGB_MASK;
            const uint32_t d = rgb_max_diff(have, want);

            if (d > n.max_d) {
                n.max_d = d;
            }
            if (d <= tolerance) {
                continue;
            }
            if (tag && n.err < DIFF_PRINT_MAX) {
                printf("  %s diff (%lu,%lu) got=%06lx want=%06lx\n", tag,
                       (unsigned long)x, (unsigned long)y,
                       (unsigned long)have, (unsigned long)want);
            }
            n.err++;
        }
    }
    return n;
}

/* The reference tile itself. */
static uint32_t want_ref(uint32_t x, uint32_t y) {
    return ref[y * TILE + x];
}

/* The reference tile as a 64-texel texture shows it when repeated twice across the tile. */
static uint32_t want_ref_tiled(uint32_t x, uint32_t y) {
    const uint32_t tx = (2u * x + 1u) & (TILE - 1u);
    const uint32_t ty = (2u * y + 1u) & (TILE - 1u);

    return ref[ty * TILE + tx];
}

/*
 * One channel of a candidate decal rule. The bump texel acts as white with the level as its
 * alpha, and decal mixes it over the base colour. The candidates differ in how the weight
 * of the base is formed from the level and in how the result is rounded.
 */
static uint32_t decal_ref(enum decal_rule rule, uint32_t base, uint32_t level) {
    const uint32_t rest = CHANNEL_MASK - level;

    switch (rule) {
    case DECAL_RULE_PROMOTED:
        return hacc_clamp255(level + ((base * hacc_kbyte(rest)) >> 8));
    case DECAL_RULE_PLAIN:
        return hacc_clamp255(level + ((base * rest) >> 8));
    case DECAL_RULE_REST_PLUS_1:
        return hacc_clamp255(level + ((base * (rest + 1u)) >> 8));
    case DECAL_RULE_SUM_WHITE:
        return hacc_clamp255((CHANNEL_MASK * level + base * (rest + 1u)) >> 8);
    case DECAL_RULE_ROUNDED:
        return hacc_clamp255(level + ((base * rest + DECAL_ROUND_HALF) >> 8));
    case DECAL_RULE_CEILING:
    default:
        return hacc_clamp255(level + ((base * rest + CHANNEL_MASK) >> 8));
    }
}

/* The base colour and the candidate rule that want_decal compares with. */
static uint32_t decal_base_argb;
static enum decal_rule decal_rule_now;

/* The tile a decal bump layer over decal_base_argb should show under decal_rule_now. */
static uint32_t want_decal(uint32_t x, uint32_t y) {
    const uint32_t level = blue_of(ref[y * TILE + x]);

    return pack_rgb(decal_ref(decal_rule_now, red_of(decal_base_argb), level),
                    decal_ref(decal_rule_now, green_of(decal_base_argb), level),
                    decal_ref(decal_rule_now, blue_of(decal_base_argb), level));
}

/* A vertex colour after the chip multiplies it by the white the bump texel counts as. */
static uint32_t white_mul_rgb(uint32_t argb) {
    return pack_rgb(white_mul(red_of(argb)), white_mul(green_of(argb)),
                    white_mul(blue_of(argb)));
}

/* The flat colour a modulated bump layer shows: the vertex colour times white. */
static uint32_t want_white_flat(uint32_t x, uint32_t y) {
    (void)x;
    (void)y;
    return white_mul_rgb(HACC_COL_WHITE);
}

static uint32_t want_tint_flat(uint32_t x, uint32_t y) {
    (void)x;
    (void)y;
    return white_mul_rgb(P2_TINT_ARGB);
}

/* The tint times white, then weighted by the reference level as a blend alpha. */
static uint32_t want_tint_lit(uint32_t x, uint32_t y) {
    const uint32_t level = blue_of(ref[y * TILE + x]);
    const uint32_t tint = white_mul_rgb(P2_TINT_ARGB);

    return pack_rgb(mul_ref(red_of(tint), level), mul_ref(green_of(tint), level),
                    mul_ref(blue_of(tint), level));
}

/* P1_MUL_ARGB multiplied by the reference level, as the multiply blend does it. */
static uint32_t want_mul(uint32_t x, uint32_t y) {
    const uint32_t level = blue_of(ref[y * TILE + x]);

    return pack_rgb(mul_ref(red_of(P1_MUL_ARGB), level),
                    mul_ref(green_of(P1_MUL_ARGB), level),
                    mul_ref(blue_of(P1_MUL_ARGB), level));
}

/* P1_ADD_ARGB plus the reference level, clamped at 255. */
static uint32_t want_add(uint32_t x, uint32_t y) {
    const uint32_t level = blue_of(ref[y * TILE + x]);

    return pack_rgb(hacc_clamp255(red_of(P1_ADD_ARGB) + level),
                    hacc_clamp255(green_of(P1_ADD_ARGB) + level),
                    hacc_clamp255(blue_of(P1_ADD_ARGB) + level));
}

/* Centre pixel of the tile in got, without its alpha. */
static uint32_t got_centre(void) {
    return got[(TILE / 2u) * TILE + TILE / 2u] & RGB_MASK;
}

/*
 * REF: draw the 32 x 32 bump pattern, not twiddled and point-filtered, as one opaque decal
 * polygon with a black base colour, and keep the picture. Probes 04 and 07 ran this path.
 * Every later check is compared with this tile as the chip drew it, so none of them depends
 * on a model of the bump formula. rgb_unequal answers the first half of P2: pass is 0, the
 * level is the same in red, green and blue.
 */
static void run_ref(void) {
    const bump_spec_t spec = plain_spec(vram_bump32, TILE);
    uint32_t i;
    uint32_t lo = CHANNEL_MASK;
    uint32_t hi = 0u;

    if (!chip_ok) {
        return;
    }
    if (!render_opaque_bump("REF BUMP32", &spec, (float)TILE, FLAT_Z, &UV_FULL,
                            HACC_COL_BLACK, light_word()) ||
        !read_fb("REF BUMP32", ref, TILE)) {
        return;
    }
    for (i = 0u; i < TILE_PX; i++) {
        const uint32_t level = blue_of(ref[i]);

        if (level < lo) {
            lo = level;
        }
        if (level > hi) {
            hi = level;
        }
    }
    printf("REF BUMP32: rgb_unequal=%lu/%lu min=%02lx max=%02lx centre_rgb=%06lx us=%lu\n",
           (unsigned long)count_rgb_unequal(ref), (unsigned long)TILE_PX,
           (unsigned long)lo, (unsigned long)hi,
           (unsigned long)(ref[(TILE / 2u) * TILE + TILE / 2u] & RGB_MASK),
           (unsigned long)last_us);
}

/*
 * P2: draw the reference pattern opaque with another texture environment or base colour
 * and compare it with the rule want_fn states. Returns false if the chip did not finish.
 */
static bool p2_case(const char *tag,
                    int env,
                    uint32_t argb,
                    uint32_t (*want_fn)(uint32_t x, uint32_t y)) {
    bump_spec_t spec = plain_spec(vram_bump32, TILE);
    diff_count_t n;

    if (!chip_ok) {
        return false;
    }
    spec.env = env;
    if (!render_opaque_bump(tag, &spec, (float)TILE, FLAT_Z, &UV_FULL, argb, light_word()) ||
        !read_fb(tag, got, TILE)) {
        return false;
    }
    n = compare_tile(tag, want_fn, 0u);
    printf("%s: err=%lu/%lu max_d=%lu rgb_unequal=%lu centre_rgb=%06lx want_centre=%06lx "
           "us=%lu\n",
           tag, (unsigned long)n.err, (unsigned long)TILE_PX, (unsigned long)n.max_d,
           (unsigned long)count_rgb_unequal(got), (unsigned long)got_centre(),
           (unsigned long)(want_fn(TILE / 2u, TILE / 2u) & RGB_MASK),
           (unsigned long)last_us);
    return true;
}

/*
 * Print, for every level the reference tile holds, the value of one colour channel that the
 * tile in got shows on the pixels of that level: "level:value", or "level:lowest-highest"
 * if they are not all the same, sixteen to a line. The table is the chip's decal rule for
 * one base value, read straight off the picture, so an exact rule can be fitted on a PC.
 */
static void decal_table_print(const char *tag, const char *channel, uint32_t shift) {
    static uint8_t lowest[DECAL_LEVELS];
    static uint8_t highest[DECAL_LEVELS];
    static bool seen[DECAL_LEVELS];
    uint32_t i;
    uint32_t printed = 0u;

    for (i = 0u; i < DECAL_LEVELS; i++) {
        seen[i] = false;
    }
    for (i = 0u; i < TILE_PX; i++) {
        const uint32_t level = blue_of(ref[i]);
        const uint8_t value = (uint8_t)((got[i] >> shift) & CHANNEL_MASK);

        if (!seen[level] || value < lowest[level]) {
            lowest[level] = value;
        }
        if (!seen[level] || value > highest[level]) {
            highest[level] = value;
        }
        seen[level] = true;
    }
    for (i = 0u; i < DECAL_LEVELS; i++) {
        if (!seen[i]) {
            continue;
        }
        if (printed % DECAL_TABLE_PER_LINE == 0u) {
            printf("%s%s LUT %s", (printed == 0u) ? "" : "\n", tag, channel);
        }
        if (lowest[i] == highest[i]) {
            printf(" %02lx:%02x", (unsigned long)i, lowest[i]);
        } else {
            printf(" %02lx:%02x-%02x", (unsigned long)i, lowest[i], highest[i]);
        }
        printed++;
    }
    printf("\n");
}

/*
 * P2: draw the reference pattern opaque under decal over base_argb, score every candidate
 * rule against the picture and print the table of level against value. The result line is
 * for the rule with a weight of 255 counted as 256; the "rules" line gives the error count
 * of each candidate. all_channels also prints the red and green tables, for a base whose
 * three channels differ.
 */
static void decal_case(const char *tag, uint32_t base_argb, bool all_channels) {
    uint32_t errs[DECAL_RULE_COUNT];
    uint32_t rule;

    decal_base_argb = base_argb;
    decal_rule_now = DECAL_RULE_PROMOTED;
    if (!p2_case(tag, PVR_TXRENV_DECAL, base_argb, want_decal)) {
        return;
    }
    for (rule = 0u; rule < DECAL_RULE_COUNT; rule++) {
        decal_rule_now = (enum decal_rule)rule;
        errs[rule] = compare_tile(NULL, want_decal, 0u).err;
    }
    printf("%s rules: promoted=%lu plain=%lu rest_plus_1=%lu sum_white=%lu rounded=%lu "
           "ceiling=%lu\n",
           tag, (unsigned long)errs[DECAL_RULE_PROMOTED], (unsigned long)errs[DECAL_RULE_PLAIN],
           (unsigned long)errs[DECAL_RULE_REST_PLUS_1],
           (unsigned long)errs[DECAL_RULE_SUM_WHITE], (unsigned long)errs[DECAL_RULE_ROUNDED],
           (unsigned long)errs[DECAL_RULE_CEILING]);
    decal_table_print(tag, "b", 0u);
    if (all_channels) {
        decal_table_print(tag, "g", GREEN_SHIFT);
        decal_table_print(tag, "r", RED_SHIFT);
    }
}

/*
 * P2: what the texture environment and the base colour do to a bump layer. The bump texel
 * acts as a white colour whose alpha is the level, and each line is compared with the rule
 * that follows from it. Pass is err=0 on each.
 * DECAL_GREY, DECAL_WHITE, DECAL_ODD: decal mixes the white texel over the base colour by
 *   the level, so the pixel is about level + base * (255 - level) / 256. A black base
 *   leaves the level alone, which is why every lit layer uses one. The exact rounding is
 *   not known: with a grey base the best candidate so far missed 4 pixels by one step. Each
 *   base prints the error count of every candidate rule and the table of level against
 *   value. A white base shows the weight almost unscaled, and the odd base gives three
 *   more base values in one picture.
 * MODULATE_WHITE, MODULATE_TINT: modulate multiplies the vertex colour by the white texel,
 *   so the colour is the vertex colour times 255 / 256 on every pixel. The level is not in
 *   the colour at all; it is in the alpha (see run_p2_alpha_layers).
 */
static void run_p2_channels(void) {
    decal_case("P2 DECAL_GREY", P2_GREY_ARGB, false);
    decal_case("P2 DECAL_WHITE", HACC_COL_WHITE, false);
    decal_case("P2 DECAL_ODD", P2_ODD_ARGB, true);
    p2_case("P2 MODULATE_WHITE", PVR_TXRENV_MODULATE, HACC_COL_WHITE, want_white_flat);
    p2_case("P2 MODULATE_TINT", PVR_TXRENV_MODULATE, P2_TINT_ARGB, want_tint_flat);
}

/*
 * P3: a light word whose K1 + K2 is 400. Every texel of the pattern then has a level above
 * 255 before the chip limits it. Pass is wrapped=0: no pixel reads below K1, so the sum
 * clamps and does not wrap. top is the highest level returned.
 */
static void run_p3_k_sum(void) {
    const bump_spec_t spec = plain_spec(vram_bump32, TILE);
    const uint32_t word = hacc_bump_pack_oargb(OVER_K1, OVER_K2, 0u, LIGHT_Q);
    uint32_t i;
    uint32_t wrapped = 0u;
    uint32_t lo = CHANNEL_MASK;
    uint32_t hi = 0u;

    if (!chip_ok) {
        return;
    }
    if (!render_opaque_bump("P3 K_SUM", &spec, (float)TILE, FLAT_Z, &UV_FULL,
                            HACC_COL_BLACK, word) ||
        !read_fb("P3 K_SUM", got, TILE)) {
        return;
    }
    for (i = 0u; i < TILE_PX; i++) {
        const uint32_t level = blue_of(got[i]);

        if (level < OVER_K1) {
            wrapped++;
        }
        if (level < lo) {
            lo = level;
        }
        if (level > hi) {
            hi = level;
        }
    }
    printf("P3 K_SUM(k1=200 k2=200): wrapped=%lu/%lu min=%02lx top=%02lx (chip top so far "
           "%02lx)\n",
           (unsigned long)wrapped, (unsigned long)TILE_PX, (unsigned long)lo,
           (unsigned long)hi, (unsigned long)BUMP_LEVEL_TOP);
}

/*
 * P3: the reference light word with K1, K2 and K3 halved. Pass is err=0: every pixel is
 * within HALF_TOLERANCE of half the reference level, so a strength can be set by scaling
 * the three constants.
 */
static void run_p3_half_scale(void) {
    const bump_spec_t spec = plain_spec(vram_bump32, TILE);
    const uint32_t word = hacc_bump_pack_oargb(LIGHT_K1 / 2u, LIGHT_K2 / 2u, LIGHT_K3 / 2u,
                                               LIGHT_Q);
    uint32_t i;
    uint32_t err = 0u;
    uint32_t max_d = 0u;

    if (!chip_ok) {
        return;
    }
    if (!render_opaque_bump("P3 HALF_SCALE", &spec, (float)TILE, FLAT_Z, &UV_FULL,
                            HACC_COL_BLACK, word) ||
        !read_fb("P3 HALF_SCALE", got, TILE)) {
        return;
    }
    for (i = 0u; i < TILE_PX; i++) {
        const uint32_t d = abs_diff(blue_of(got[i]), blue_of(ref[i]) / 2u);

        if (d > HALF_TOLERANCE) {
            err++;
        }
        if (d > max_d) {
            max_d = d;
        }
    }
    printf("P3 HALF_SCALE: err=%lu/%lu max_d=%lu centre=%02lx (ref centre %02lx)\n",
           (unsigned long)err, (unsigned long)TILE_PX, (unsigned long)max_d,
           (unsigned long)blue_of(got_centre()),
           (unsigned long)blue_of(ref[(TILE / 2u) * TILE + TILE / 2u]));
}

/* Print the result line of one P1 check from the tile in got. */
static void p1_report(const char *tag,
                      uint32_t (*want_fn)(uint32_t x, uint32_t y),
                      uint32_t tolerance) {
    const diff_count_t n = compare_tile(tag, want_fn, tolerance);

    printf("%s: err=%lu/%lu max_d=%lu centre_rgb=%06lx want_centre=%06lx us=%lu\n",
           tag, (unsigned long)n.err, (unsigned long)TILE_PX, (unsigned long)n.max_d,
           (unsigned long)got_centre(),
           (unsigned long)(want_fn(TILE / 2u, TILE / 2u) & RGB_MASK),
           (unsigned long)last_us);
}

/*
 * Draw a flat colour in the opaque list, then one translucent bump layer at the same depth
 * blended into R0, and read the tile back into got. spec gives the layer's blend and
 * texture environment and layer_argb its base colour. Returns false if the chip failed.
 */
static bool layer_over_colour(const char *tag,
                              const bump_spec_t *spec,
                              uint32_t layer_argb,
                              uint32_t base_argb) {
    pvr_poly_hdr_t h_base;
    pvr_poly_hdr_t h_bump;

    compile_bump_hdr(&h_bump, spec);
    compile_col_hdr(&h_base, PVR_LIST_OP_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO, false, false);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_col_rect(&h_base, 0.0f, (float)TILE, (float)TILE, FLAT_Z, base_argb);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    send_bump_quad(&h_bump, (float)TILE, FLAT_Z, FLAT_Z, &UV_FULL, layer_argb, light_word());
    pvr_list_finish();
    return scene_end(tag) && read_fb(tag, got, TILE);
}

/*
 * P1: one translucent decal bump layer over a flat colour. With BUMP_MUL_R0 the layer
 * multiplies R0 by the level (the diffuse layer of every material); with BUMP_ADD_R0 it
 * adds the level (the boost layer). Pass is err=0 against the reference level and the blend
 * rules.
 */
static void p1_into_r0(const char *tag,
                       enum bump_blend blend,
                       uint32_t base_argb,
                       uint32_t (*want_fn)(uint32_t x, uint32_t y)) {
    bump_spec_t spec = plain_spec(vram_bump32, TILE);

    if (!chip_ok) {
        return;
    }
    spec.blend = blend;
    if (layer_over_colour(tag, &spec, HACC_COL_BLACK, base_argb)) {
        p1_report(tag, want_fn, 0u);
    }
}

/* P2: one translucent modulated bump layer in the tint colour, blended by its own alpha. */
static void p2_alpha_case(const char *tag,
                          enum bump_blend blend,
                          uint32_t base_argb,
                          uint32_t (*want_fn)(uint32_t x, uint32_t y)) {
    bump_spec_t spec = plain_spec(vram_bump32, TILE);

    if (!chip_ok) {
        return;
    }
    spec.blend = blend;
    spec.env = PVR_TXRENV_MODULATE;
    printf("%s: sending\n", tag);
    fflush(stdout);
    if (layer_over_colour(tag, &spec, P2_TINT_ARGB, base_argb)) {
        p1_report(tag, want_fn, ALPHA_TOLERANCE);
    }
}

/*
 * P2: the level of a modulated bump layer used as its alpha. Under modulate the layer's
 * colour is the vertex colour and its alpha comes from the texture, which for a bump texel
 * should be the level. Both lines pass with err=0 (within ALPHA_TOLERANCE); max_d shows the
 * rounding.
 * TINT_SRC_ALPHA: source alpha / zero. The layer replaces R0 with its own colour times its
 *   alpha, so the pixel is the tint times the level: a lit layer in a colour, in one layer.
 * MUL_DST_ALPHA: zero / source alpha. R0 is multiplied by the alpha, which should give the
 *   same picture as P1 DM_R0.
 */
static void run_p2_alpha_layers(void) {
    p2_alpha_case("P2 TINT_SRC_ALPHA", BUMP_ALPHA_SRC, P1_ADD_ARGB, want_tint_lit);
    p2_alpha_case("P2 MUL_DST_ALPHA", BUMP_ALPHA_DST, P1_MUL_ARGB, want_mul);
}

/*
 * P1: the multiply done in the second buffer. A black opaque tile, then three translucent
 * layers at its depth: the flat colour loaded into ACC2, the bump layer multiplying ACC2,
 * and ACC2 added to R0. This is how a material keeps its lit colour while a highlight is
 * built in R0. Pass is err=0, the same picture as P1 DM_R0.
 */
static void run_p1_dm_acc2(void) {
    pvr_poly_hdr_t h_black;
    pvr_poly_hdr_t h_load;
    pvr_poly_hdr_t h_bump;
    pvr_poly_hdr_t h_fuse;
    bump_spec_t spec = plain_spec(vram_bump32, TILE);
    const float size = (float)TILE;

    if (!chip_ok) {
        return;
    }
    spec.blend = BUMP_MUL_ACC2;
    compile_bump_hdr(&h_bump, &spec);
    compile_col_hdr(&h_black, PVR_LIST_OP_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO, false, false);
    compile_col_hdr(&h_load, PVR_LIST_TR_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO, false, true);
    compile_col_hdr(&h_fuse, PVR_LIST_TR_POLY, PVR_BLEND_ONE, PVR_BLEND_ONE, true, false);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_col_rect(&h_black, 0.0f, size, size, FLAT_Z, HACC_COL_BLACK);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    send_col_rect(&h_load, 0.0f, size, size, FLAT_Z, P1_MUL_ARGB);
    send_bump_quad(&h_bump, size, FLAT_Z, FLAT_Z, &UV_FULL, HACC_COL_BLACK, light_word());
    send_col_rect(&h_fuse, 0.0f, size, size, FLAT_Z, HACC_COL_WHITE);
    pvr_list_finish();
    if (scene_end("P1 DM_ACC2") && read_fb("P1 DM_ACC2", got, TILE)) {
        p1_report("P1 DM_ACC2", want_mul, 0u);
    }
}

static void run_p1_blends(void) {
    p1_into_r0("P1 DM_R0", BUMP_MUL_R0, P1_MUL_ARGB, want_mul);
    run_p1_dm_acc2();
    p1_into_r0("P1 BOOST_R0", BUMP_ADD_R0, P1_ADD_ARGB, want_add);
}

/* Texel index of a texture coordinate, with the coordinate clamped to the texture. */
static int32_t texel_index(float coord) {
    const float scaled = coord * (float)TILE;

    if (scaled <= 0.0f) {
        return 0;
    }
    if (scaled >= (float)TILE) {
        return (int32_t)TILE - 1;
    }
    return (int32_t)scaled;
}

/*
 * The texel that pixel (x, y) of the perspective quad should show. The chip takes each
 * vertex's 1/w from its z, interpolates u/w, v/w and 1/w in a straight line across each
 * triangle, and divides at every pixel. 1/w runs from z_left to z_right across the quad, and
 * u/w is the same plane in both triangles, so u = z_right * t / (1/w). v/w is not: a square
 * on screen whose 1/w changes sideways is not a flat rectangle seen in perspective, so the
 * two triangles of the strip carry different planes for v/w. The upper-left triangle (top
 * left, top right, bottom left) has v/w = z_left * s. The lower-right one (top right,
 * bottom left, bottom right) has v/w = (z_left - z_right) * (1 - t) + z_right * s. t and s
 * are the pixel centre's position across and down the quad, 0 to 1.
 */
static texel_pos_t persp_texel(uint32_t x, uint32_t y, float z_left, float z_right, bool lower) {
    const float step = 1.0f / (float)TILE;
    const float t = ((float)x + 0.5f) * step;
    const float s = ((float)y + 0.5f) * step;
    const float w = shz_invf(z_left + (z_right - z_left) * t);
    float v_over_w = z_left * s;
    texel_pos_t pos;

    if (lower) {
        v_over_w = (z_left - z_right) * (1.0f - t) + z_right * s;
    }
    pos.tx = texel_index(z_right * t * w);
    pos.ty = texel_index(v_over_w * w);
    return pos;
}

/* True when the pixel in got at (x, y) equals the reference at texel (tx, ty). */
static bool persp_matches(uint32_t x, uint32_t y, int32_t tx, int32_t ty) {
    uint32_t index;

    if (tx < 0 || ty < 0 || tx >= (int32_t)TILE || ty >= (int32_t)TILE) {
        return false;
    }
    index = (uint32_t)ty * TILE + (uint32_t)tx;
    return (got[y * TILE + x] & RGB_MASK) == (ref[index] & RGB_MASK);
}

/* True when the pixel equals the reference at one of the eight texels around pos. */
static bool persp_matches_near(uint32_t x, uint32_t y, texel_pos_t pos) {
    int32_t dx;
    int32_t dy;

    for (dy = -1; dy <= 1; dy++) {
        for (dx = -1; dx <= 1; dx++) {
            if (persp_matches(x, y, pos.tx + dx, pos.ty + dy)) {
                return true;
            }
        }
    }
    return false;
}

/*
 * How the pixel at (x, y) fits the model: 0 when it equals the model's texel, 1 when it
 * equals a texel next to it, 2 otherwise. A pixel on the strip's diagonal may belong to
 * either triangle, so the better of the two is taken.
 */
static uint32_t persp_class(uint32_t x, uint32_t y, float z_left, float z_right) {
    const bool on_diagonal = (x + y == TILE - 1u);
    const bool lower = (x + y > TILE - 1u);
    uint32_t best = 2u;
    uint32_t pass;

    for (pass = 0u; pass < 2u; pass++) {
        const bool use_lower = on_diagonal ? (pass == 1u) : lower;
        const texel_pos_t pos = persp_texel(x, y, z_left, z_right, use_lower);

        if (persp_matches(x, y, pos.tx, pos.ty)) {
            return 0u;
        }
        if (persp_matches_near(x, y, pos)) {
            best = 1u;
        }
    }
    return best;
}

/*
 * Find the texel of the reference whose value the pixel at (x, y) equals. Several texels
 * can hold the same value, so the one nearest the model's texel is taken. Returns (-1, -1)
 * when no texel matches.
 */
static texel_pos_t persp_find(uint32_t x, uint32_t y, texel_pos_t model) {
    texel_pos_t found = { -1, -1 };
    uint32_t best = TILE * 2u;
    int32_t tx;
    int32_t ty;

    for (ty = 0; ty < (int32_t)TILE; ty++) {
        for (tx = 0; tx < (int32_t)TILE; tx++) {
            const uint32_t d = abs_diff((uint32_t)tx, (uint32_t)model.tx) +
                               abs_diff((uint32_t)ty, (uint32_t)model.ty);

            if (d < best && persp_matches(x, y, tx, ty)) {
                best = d;
                found.tx = tx;
                found.ty = ty;
            }
        }
    }
    return found;
}

/* Print one line of TILE small numbers after a label. */
static void print_row(const char *tag, const char *label, const int32_t *values) {
    uint32_t x;

    printf("  %s %s:", tag, label);
    for (x = 0u; x < TILE; x++) {
        printf(" %ld", (long)values[x]);
    }
    printf("\n");
}

/*
 * Print, for the middle row of the perspective quad, the texel each pixel was found to show
 * beside the texel the model gives: four lines of 32 numbers, columns then rows.
 */
static void persp_print_row(const char *tag, float z_left, float z_right) {
    const uint32_t y = TILE / 2u;
    int32_t got_u[TILE];
    int32_t got_v[TILE];
    int32_t model_u[TILE];
    int32_t model_v[TILE];
    uint32_t x;

    for (x = 0u; x < TILE; x++) {
        const texel_pos_t model = persp_texel(x, y, z_left, z_right, x + y > TILE - 1u);
        const texel_pos_t found = persp_find(x, y, model);

        model_u[x] = model.tx;
        model_v[x] = model.ty;
        got_u[x] = found.tx;
        got_v[x] = found.ty;
    }
    print_row(tag, "row16 got_u  ", got_u);
    print_row(tag, "row16 model_u", model_u);
    print_row(tag, "row16 got_v  ", got_v);
    print_row(tag, "row16 model_v", model_v);
}

/* P6: draw the reference pattern on a quad whose 1/w is z_left and z_right at its edges. */
static void persp_case(const char *tag, float z_left, float z_right) {
    const bump_spec_t spec = plain_spec(vram_bump32, TILE);
    pvr_poly_hdr_t hdr;
    uint32_t count[3] = { 0u, 0u, 0u };
    uint32_t x;
    uint32_t y;

    if (!chip_ok) {
        return;
    }
    compile_bump_hdr(&hdr, &spec);
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_bump_quad(&hdr, (float)TILE, z_left, z_right, &UV_FULL, HACC_COL_BLACK, light_word());
    pvr_list_finish();
    if (!scene_end(tag) || !read_fb(tag, got, TILE)) {
        return;
    }
    for (y = 0u; y < TILE; y++) {
        for (x = 0u; x < TILE; x++) {
            count[persp_class(x, y, z_left, z_right)]++;
        }
    }
    persp_print_row(tag, z_left, z_right);
    printf("%s: exact=%lu near=%lu err=%lu/%lu us=%lu\n",
           tag, (unsigned long)count[0], (unsigned long)count[1], (unsigned long)count[2],
           (unsigned long)TILE_PX, (unsigned long)last_us);
}

/*
 * P6: the reference pattern on a quad whose 1/w differs between its left and right edges,
 * so the chip corrects the texture for perspective. Each pixel is compared with the
 * reference at the texel the SH-4 works out for it (see persp_texel). exact counts pixels
 * that match that texel, near those that match a texel next to it (a rounding difference at
 * a texel edge), and err the rest. Pass is err=0: the bump level on a 3D surface is the
 * level of the texel that is drawn there. The second run swaps the two depths, which tells
 * a mirrored model from a real effect. The four lines before each result show the middle
 * row: the texel each pixel was found to show and the texel the model gives.
 */
static void run_p6_perspective(void) {
    persp_case("P6 PERSPECTIVE", PERSP_Z_LEFT, PERSP_Z_RIGHT);
    persp_case("P6 PERSPECTIVE_SWAPPED", PERSP_Z_RIGHT, PERSP_Z_LEFT);
}

/*
 * Build the dome: a 64 x 64 field of the normals of a half sphere seen from above. The
 * normal at texel (x, y) leans towards +x on the right half and towards +y on the lower
 * half, with y counted down the image as the texels are stored. S is the elevation of the
 * normal above the surface and R its direction, measured from the +x axis towards +y.
 * Outside the circle the normal points straight out.
 */
static void init_dome(void) {
    const float scale = 1.0f / (float)DOME_HALF;
    const float elev_per_rad = 255.0f / SHZ_F_PI_2;
    const float azim_per_rad = 256.0f / SHZ_F_TAU;
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < AREA; y++) {
        for (x = 0u; x < AREA; x++) {
            const float nx = ((float)x + 0.5f - (float)DOME_HALF) * scale;
            const float ny = ((float)y + 0.5f - (float)DOME_HALF) * scale;
            const float r2 = nx * nx + ny * ny;
            uint8_t elev = CHANNEL_MASK;
            uint8_t azim = 0u;

            if (r2 < 1.0f) {
                const float nz = shz_sqrtf(1.0f - r2);
                float turn = shz_atan2f(ny, nx) * azim_per_rad;

                if (turn < 0.0f) {
                    turn += 256.0f;
                }
                elev = (uint8_t)(shz_asinf(nz) * elev_per_rad + 0.5f);
                azim = (uint8_t)((uint32_t)(turn + 0.5f) & CHANNEL_MASK);
            }
            ram_dome[y * AREA + x] = hacc_bump_pack_texel(elev, azim);
        }
    }
}

/* Sum of the blue channel of got over the rectangle from (x0, y0) to (x1, y1). */
static uint32_t area_sum(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {
    uint32_t x;
    uint32_t y;
    uint32_t sum = 0u;

    for (y = y0; y < y1; y++) {
        for (x = x0; x < x1; x++) {
            sum += blue_of(got[y * AREA + x]);
        }
    }
    return sum;
}

/* Name of the largest of the four half sums. */
static const char *brightest_side(uint32_t left, uint32_t right, uint32_t top, uint32_t bottom) {
    const char *name = "LEFT";
    uint32_t best = left;

    if (right > best) {
        best = right;
        name = "RIGHT";
    }
    if (top > best) {
        best = top;
        name = "TOP";
    }
    if (bottom > best) {
        name = "BOTTOM";
    }
    return name;
}

/* P6: light the dome from direction q and print which half of it is brightest. */
static void dome_case(uint32_t q) {
    const bump_spec_t spec = plain_spec(vram_dome, AREA);
    const uint32_t word = hacc_bump_pack_oargb(0u, DOME_K2, DOME_K3, (uint8_t)q);
    uint32_t left;
    uint32_t right;
    uint32_t top;
    uint32_t bottom;

    if (!chip_ok) {
        return;
    }
    if (!render_opaque_bump("P6 DOME", &spec, (float)AREA, FLAT_Z, &UV_FULL,
                            HACC_COL_BLACK, word) ||
        !read_fb("P6 DOME", got, AREA)) {
        return;
    }
    left = area_sum(0u, 0u, DOME_HALF, AREA);
    right = area_sum(DOME_HALF, 0u, AREA, AREA);
    top = area_sum(0u, 0u, AREA, DOME_HALF);
    bottom = area_sum(0u, DOME_HALF, AREA, AREA);
    printf("P6 DOME(q=%lu): left=%lu right=%lu top=%lu bottom=%lu brightest=%s\n",
           (unsigned long)q, (unsigned long)left, (unsigned long)right,
           (unsigned long)top, (unsigned long)bottom,
           brightest_side(left, right, top, bottom));
}

/*
 * P6: the orientation dome, lit from Q = 0, 64, 128 and 192 (256 is a full turn). The four
 * lines fix the sign convention the texture baker and the light-word helper must share. If
 * Q is measured the same way as R, the brightest half is RIGHT for 0, BOTTOM for 64, LEFT
 * for 128 and TOP for 192. Any other order is still a result: it says how Q runs.
 */
static void run_p6_dome(void) {
    uint32_t i;

    for (i = 0u; i < DOME_DIRECTIONS; i++) {
        dome_case(i * DOME_Q_STEP);
    }
}

#ifdef HACC_NETSHOT_PREFIX
/* Draw the dome enlarged, lit from Q = 0, and save a screenshot of it. */
static void save_dome_shot(void) {
    const bump_spec_t spec = plain_spec(vram_dome, AREA);
    const uint32_t word = hacc_bump_pack_oargb(0u, DOME_K2, DOME_K3, 0u);
    uint32_t i;

    for (i = 0u; i < SHOT_FRAMES; i++) {
        if (!chip_ok || !render_opaque_bump("shot dome", &spec, SHOT_SIZE, FLAT_Z, &UV_FULL,
                                            HACC_COL_BLACK, word)) {
            return;
        }
    }
    sh4der_netshot("dome");
}
#endif

/* 1/w of mesh vertex (ix, iy): no three neighbours share a plane with the next. */
static float grid_z(uint32_t ix, uint32_t iy) {
    const uint32_t bump = (ix * 7u + iy * 13u) % GRID_Z_PERIOD;

    return GRID_Z_BASE + GRID_Z_BUMP * (float)bump;
}

/* Send one mesh vertex of an untextured strip. */
static uint32_t grid_vertex(uint32_t sq, uint32_t flags, uint32_t ix, uint32_t iy, uint32_t argb) {
    return sh4der_sqsend_vtx(sq, flags, (float)(ix * GRID_STEP), (float)(iy * GRID_STEP),
                             grid_z(ix, iy), 0.0f, 0.0f, argb);
}

/*
 * Send one row of the mesh as a strip of 2 * GRID_POINTS vertices. Left to right, each
 * column sends its top vertex and then its bottom one, which splits every quad along the
 * diagonal from bottom left to top right. right_to_left walks the columns the other way and
 * sends the bottom vertex of each column first. That keeps the same diagonal, so the strip
 * holds the same triangles with their vertices in another order. (Sending the top vertex
 * first from the right would split the quads along the other diagonal, and on this mesh,
 * which is not flat, those are different triangles at different depths.)
 */
static void send_grid_row(const pvr_poly_hdr_t *hdr,
                          uint32_t row,
                          uint32_t argb,
                          bool right_to_left) {
    uint32_t sq = sh4der_sqsend_begin();
    uint32_t i;

    sq = sh4der_sqsend_hdr(sq, hdr);
    for (i = 0u; i < GRID_POINTS; i++) {
        const uint32_t ix = right_to_left ? (GRID_QUADS - i) : i;
        const uint32_t first_row = right_to_left ? (row + 1u) : row;
        const uint32_t second_row = right_to_left ? row : (row + 1u);
        const uint32_t last = (i == GRID_QUADS) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;

        sq = grid_vertex(sq, PVR_CMD_VERTEX, ix, first_row, argb);
        sq = grid_vertex(sq, last, ix, second_row, argb);
    }
    sh4der_sqsend_end(sq);
}

/*
 * Send the whole mesh once. MESH_AS_BASE sends the rows top down and each row left to
 * right. MESH_ROWS_BOTTOM_UP sends the rows from the bottom up. MESH_VERTICES_REVERSED does
 * that and also walks each row from right to left.
 */
static void send_grid(const pvr_poly_hdr_t *hdr, uint32_t argb, enum mesh_order order) {
    uint32_t i;

    for (i = 0u; i < GRID_QUADS; i++) {
        const uint32_t row = (order == MESH_AS_BASE) ? i : (GRID_QUADS - 1u - i);

        send_grid_row(hdr, row, argb, order == MESH_VERTICES_REVERSED);
    }
}

/*
 * P7: render the mesh as an opaque base with a nearer occluder over its right quarter, then
 * twelve translucent layers of the same mesh. Returns false if the chip did not finish.
 */
static bool mesh_render(const char *tag, enum mesh_order order) {
    pvr_poly_hdr_t h_op;
    pvr_poly_hdr_t h_load;
    pvr_poly_hdr_t h_add;
    pvr_poly_hdr_t h_fuse;
    uint32_t layer;

    compile_col_hdr(&h_op, PVR_LIST_OP_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO, false, false);
    compile_col_hdr(&h_load, PVR_LIST_TR_POLY, PVR_BLEND_ONE, PVR_BLEND_ZERO, false, true);
    compile_col_hdr(&h_add, PVR_LIST_TR_POLY, PVR_BLEND_ONE, PVR_BLEND_ONE, false, false);
    compile_col_hdr(&h_fuse, PVR_LIST_TR_POLY, PVR_BLEND_ONE, PVR_BLEND_ONE, true, false);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    send_grid(&h_op, HACC_COL_BLACK, MESH_AS_BASE);
    send_col_rect(&h_op, (float)MESH_OCCL_X, (float)AREA, (float)AREA, MESH_OCCL_Z,
                  MESH_OCCL_ARGB);
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    send_grid(&h_load, MESH_ACC2_ARGB, order);
    for (layer = 0u; layer < MESH_ADD_LAYERS; layer++) {
        send_grid(&h_add, MESH_ADD_ARGB, order);
    }
    send_grid(&h_fuse, HACC_COL_WHITE, order);
    pvr_list_finish();
    return scene_end(tag);
}

/* P7: run one variant and print how many pixels differ from the expected sum. */
static void mesh_case(const char *tag, enum mesh_order order) {
    uint32_t x;
    uint32_t y;
    uint32_t err = 0u;
    uint32_t low = 0u;
    uint32_t high = 0u;

    if (!chip_ok || !mesh_render(tag, order) || !read_fb(tag, got, AREA)) {
        return;
    }
    for (y = 0u; y < AREA; y++) {
        for (x = 0u; x < AREA; x++) {
            const uint32_t want = (x >= MESH_OCCL_X) ? MESH_WANT_OCCL : MESH_WANT;
            const uint32_t have = blue_of(got[y * AREA + x]);

            if (have == want) {
                continue;
            }
            if (err < DIFF_PRINT_MAX) {
                printf("  %s diff (%lu,%lu) got=%02lx want=%02lx\n", tag,
                       (unsigned long)x, (unsigned long)y,
                       (unsigned long)have, (unsigned long)want);
            }
            err++;
            if (have < want) {
                low++;
            } else {
                high++;
            }
        }
    }
    printf("%s: err=%lu/%lu low=%lu high=%lu centre=%02lx(want d0) occluded=%02lx(want 40) "
           "us=%lu\n",
           tag, (unsigned long)err, (unsigned long)AREA_PX,
           (unsigned long)low, (unsigned long)high,
           (unsigned long)blue_of(got[(AREA / 2u) * AREA + AREA / 4u]),
           (unsigned long)blue_of(got[(AREA / 2u) * AREA + AREA - 2u]),
           (unsigned long)last_us);
}

/*
 * P7: twelve translucent layers on a mesh of 8 x 8 quads built from 8 strips, whose
 * vertices do not lie in one plane, drawn with "nearer or equal" depth, no depth write and
 * the chip's sorting of translucent polygons switched off. Layer 1 loads ACC2, ten layers
 * add to R0 and the last adds ACC2, so every mesh pixel must end at d0 and every pixel
 * behind the occluder must stay 40. Pass is err=0: no gaps along the strip edges (low), no
 * pixel drawn twice (high), and the layers ran in the order sent. "same_order" sends every
 * layer as the base was sent. "rows_bottom_up" sends the layers' strips in another order
 * and leaves each strip as it was. "vertices_reversed" also walks each strip from right to
 * left, so the same triangles arrive with their vertices in another order.
 */
static void run_p7_mesh_layers(void) {
    mesh_case("P7 MESH_LAYERS(same_order)", MESH_AS_BASE);
    mesh_case("P7 MESH_LAYERS(rows_bottom_up)", MESH_ROWS_BOTTOM_UP);
    mesh_case("P7 MESH_LAYERS(vertices_reversed)", MESH_VERTICES_REVERSED);
}

/*
 * Fill ram_twid with the reference pattern enlarged to size x size (each pattern texel
 * becomes a block of size / 32 texels) and upload it. pvr_txr_load_ex puts the rows into
 * the twiddled order as it copies, because PVR_TXRLOAD_FMT_NOTWIDDLE is not passed.
 */
static void upload_twiddled(pvr_ptr_t dst, uint32_t size) {
    const uint32_t block = size / TILE;
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < size; y++) {
        for (x = 0u; x < size; x++) {
            ram_twid[y * size + x] = hacc_bump_pack_texel(bump_elev(y / block),
                                                          bump_azim(x / block));
        }
    }
    pvr_txr_load_ex(ram_twid, dst, size, size, PVR_TXRLOAD_16BPP);
}

/*
 * P4: draw one twiddled bump texture over the tile and compare it with the reference. A
 * line is printed before the scene is sent, so if the chip stops, the log names the scene.
 */
static void p4_case(const char *tag, pvr_ptr_t tex, uint32_t size, bool bilinear, bool tiled) {
    bump_spec_t spec = plain_spec(tex, size);
    diff_count_t n;

    if (!chip_ok) {
        return;
    }
    spec.twiddled = true;
    spec.bilinear = bilinear;
    spec.tiled = tiled;
    printf("%s: sending\n", tag);
    fflush(stdout);
    if (!render_opaque_bump(tag, &spec, (float)TILE, FLAT_Z, tiled ? &UV_TILED : &UV_FULL,
                            HACC_COL_BLACK, light_word()) ||
        !read_fb(tag, got, TILE)) {
        return;
    }
    n = compare_tile(tag, tiled ? want_ref_tiled : want_ref, 0u);
    printf("%s: err=%lu/%lu max_d=%lu centre_rgb=%06lx us=%lu\n",
           tag, (unsigned long)n.err, (unsigned long)TILE_PX, (unsigned long)n.max_d,
           (unsigned long)got_centre(), (unsigned long)last_us);
}

/*
 * P4: twiddled bump textures. Each holds the reference pattern enlarged, and every pixel
 * centre falls inside one block of equal texels, so both filters must give the reference
 * tile exactly: pass is err=0 on every line. The scenes run from the settings nearest to
 * what has run before to the ones nobody has tried on this console: point-filtered first
 * (64 repeated twice across the tile with the clamp off, then 128 and 256), bilinear last.
 * Bilinear on a bump texture that is NOT twiddled hangs the chip; that header is never
 * built here (see compile_bump_hdr).
 */
static void run_p4_twiddled(void) {
    p4_case("P4 TWID64_TILED_POINT", vram_twid64, TWID_SMALL, false, true);
    p4_case("P4 TWID128_POINT", vram_twid128, TWID_MEDIUM, false, false);
    p4_case("P4 TWID256_POINT", vram_twid256, TWID_LARGE, false, false);
#ifdef HACC_P09_NO_BILINEAR
    /* A build for a first run: the bilinear scenes, which could stop the chip, are left out. */
    printf("P4 bilinear scenes: left out of this build\n");
    return;
#endif
    p4_case("P4 TWID64_BILINEAR", vram_twid64, TWID_SMALL, true, false);
    p4_case("P4 TWID128_BILINEAR", vram_twid128, TWID_MEDIUM, true, false);
    p4_case("P4 TWID256_BILINEAR", vram_twid256, TWID_LARGE, true, false);
    p4_case("P4 TWID64_TILED_BILINEAR", vram_twid64, TWID_SMALL, true, true);
}

/* Build and upload every texture. */
static void init_textures(void) {
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < TILE; y++) {
        for (x = 0u; x < TILE; x++) {
            ram_bump32[y * TILE + x] = hacc_bump_pack_texel(bump_elev(y), bump_azim(x));
        }
    }
    pvr_txr_load(ram_bump32, vram_bump32, sizeof(ram_bump32));
    init_dome();
    pvr_txr_load(ram_dome, vram_dome, sizeof(ram_dome));
    upload_twiddled(vram_twid64, TWID_SMALL);
    upload_twiddled(vram_twid128, TWID_MEDIUM);
    upload_twiddled(vram_twid256, TWID_LARGE);
}

/* Allocate every texture. Returns false when video memory is full. */
static bool alloc_vram(void) {
    vram_bump32 = pvr_mem_malloc(TILE_PX * sizeof(uint16_t));
    vram_dome = pvr_mem_malloc(AREA_PX * sizeof(uint16_t));
    vram_twid64 = pvr_mem_malloc(TWID_SMALL * TWID_SMALL * sizeof(uint16_t));
    vram_twid128 = pvr_mem_malloc(TWID_MEDIUM * TWID_MEDIUM * sizeof(uint16_t));
    vram_twid256 = pvr_mem_malloc(TWID_LARGE * TWID_LARGE * sizeof(uint16_t));
    return vram_bump32 && vram_dome && vram_twid64 && vram_twid128 && vram_twid256;
}

static void free_ptr(pvr_ptr_t ptr) {
    if (ptr) {
        pvr_mem_free(ptr);
    }
}

static void free_vram(void) {
    free_ptr(vram_twid256);
    free_ptr(vram_twid128);
    free_ptr(vram_twid64);
    free_ptr(vram_dome);
    free_ptr(vram_bump32);
}

/*
 * Run every check. The screen renders in 32-bit colour so read-backs are exact. P4 comes
 * last because its bilinear scenes are the ones most likely to stop the chip.
 */
static void run_checks(void) {
    const uint32_t saved_cfg2 = PVR_GET(PVR_FB_CFG_2);

    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);
    init_textures();

    run_ref();
    run_p2_channels();
    run_p3_k_sum();
    run_p3_half_scale();
    run_p1_blends();
    run_p6_perspective();
    run_p6_dome();
#ifdef HACC_NETSHOT_PREFIX
    save_dome_shot();
#endif
    run_p7_mesh_layers();
    run_p4_twiddled();
    /* Last, because a bump layer blended by its alpha has not run on the chip before. */
    run_p2_alpha_layers();

    sh4der_pvrx_wait_idle();
    PVR_SET(PVR_FB_CFG_2, saved_cfg2);
}

/* Print the chip's error counts for the whole run. */
static void print_ta_errors(void) {
    sh4der_pvrx_ta_t ta_now;
    uint32_t i;

    sh4der_pvrx_ta_errors(&ta_now);
    printf("probe09_bump_layers: ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", sh4der_pvrx_ta_opb_switches());
}

int main(void) {
    /*
     * Opaque and translucent lists only. The translucent list gets the larger blocks, for
     * the twelve mesh layers of P7. Sorting of translucent polygons is switched off, so the
     * chip draws them in the order they are sent, as a layered material needs.
     */
    pvr_init_params_t params = {
        .opb_sizes = { PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_32, PVR_BINSIZE_0,
                       PVR_BINSIZE_0 },
        .vertex_buf_size = VBUF_BYTES,
        .autosort_disabled = 1,
        .opb_overflow_count = OPB_OVERFLOW
    };

    sh4der_reset_install();
    vid_set_mode(DM_640x480, PM_RGB0888);
    if (pvr_init(&params) != 0) {
        printf("probe09_bump_layers: pvr_init FAILED\n");
        vid_set_mode(DM_640x480, PM_RGB565);
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(0.0f, 0.0f, 0.0f);
#ifdef HACC_NETSHOT_PREFIX
    sh4der_netshot_files(HACC_NETSHOT_PREFIX);
#endif

    if (alloc_vram()) {
        run_checks();
    } else {
        printf("probe09_bump_layers: VRAM alloc FAILED\n");
    }

    sh4der_pvrx_wait_idle();
    print_ta_errors();
    free_vram();
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    vid_set_mode(DM_640x480, PM_RGB565);
    printf("probe09_bump_layers: clean exit\n");
    return 0;
}
