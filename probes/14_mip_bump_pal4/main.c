/*
 * Probe 14 (Mip bump and PAL4): do mipmapped twiddled bump textures and mipmapped twiddled
 * 4-bit palette textures work on the chip, and which mip level does the chip pick?
 *
 * Every test texture holds one constant value in each mip level, different for each level,
 * so the grey a pixel shows names the level the chip read. Each texture is drawn four times
 * side by side in the top-left corner of the screen: at 1:1, and shrunk to a half, a quarter
 * and an eighth of its size. Each check prints, for each size, which level filled the quad.
 * Each scene announces itself with "<tag>: sending" before it is sent.
 *
 * 1 BUMP_REF       a 64 x 64 bump texture without mipmaps, eight stripes, one for the value of
 *                  each mip level: the grey of each level as the chip draws it (opaque decal
 *                  with a black base, probe 09's known-safe route).
 * 2 BUMP_MIP       the same values as a mipmapped bump texture, 64 x 64 and 128 x 128, point
 *                  filtered, with the mip bias at its default (1.0) and at 2.0.
 * 3 PAL4_MIP       a mipmapped 64 x 64 4-bit palette texture, each level its own index, read
 *                  through a grey-ramp bank (opaque), then in the punch-through list through a
 *                  bank that cuts every second level, as the parallax cut-outs use it.
 * 4 BUMP_BILINEAR  the mipmapped bump textures with bilinear filtering, at 64 x 64, then
 *                  128 x 128, then 256 x 256, each its own announced scene, so a stop names the
 *                  size. Each size also prints how many pixels of each quad are lit (not
 *                  black). Run only when check 2 at the default bias came out clean. Never a
 *                  texture that is not twiddled: bilinear filtering of a non-twiddled bump
 *                  texture stops the chip.
 *
 * Mip chain layout (KallistiOS utils/pvrtex/pvr_texture.c, MipMapOffset): the levels follow
 * each other from 1 x 1 up to the full size, each twiddled on its own. For 16-bit texels (bump
 * included) the 1 x 1 level sits at byte 6, after 3 texels of padding; each level n then starts
 * where the one before ends. 4-bit palette chains use the same texel offsets at a quarter of
 * the bytes (two texels a byte, the first in the low four bits). The padding is filled with the
 * 1 x 1 value, so a reader that takes the 1 x 1 texel from either padding position sees it.
 *
 * File: probes/14_mip_bump_pal4/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <kos.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_sqsend.h"
#include "hacc/hacc.h"
#include "hacc/math/chip_model.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#ifdef HACC_NETSHOT_PREFIX
#include "sh4der_netload.h"
#endif

#define PROBE_NAME       "probe14_mip_bump_pal4"

/* The 640 x 480 screen; a read-back copies its top rows at 4 bytes per pixel. */
#define FB_W             640u
#define READ_ROWS        128u
#define BYTES_PER_PX_32  4u
#define DMA_TIMEOUT_US   2000000u

/* PVR_RENDER_ADDR keeps the framebuffer offset in its low 23 bits. */
#define FB_OFFSET_MASK   0x007fffffu

/* Base of video memory in the 32-bit access area. */
#define VRAM_32_BASE     0x05000000u

/* PVR_FB_CFG_2 pixel format for a 32-bit render output. */
#define CFG2_ARGB8888    0x00000006u

#define VBUF_BYTES       (512u * 1024u)
#define OPB_OVERFLOW     3

/* Mip levels: level j is 2^j texels square, from 1 x 1 (level 0) to 128 x 128 (level 7). */
#define LEVELS_MAX       8u
#define BITS_64          6u
#define BITS_128         7u
#define BITS_256         8u
#define SIDE_64          (1u << BITS_64)
#define SIDE_128         (1u << BITS_128)
#define SIDE_256         (1u << BITS_256)

/* Texels of padding before the 1 x 1 level of a mip chain. */
#define MIP_PAD_TEXELS   3u

/* Texel counts of whole chains, rounded up to 32 bytes (16 texels of 16 bits, 64 of 4 bits). */
#define CHAIN_TEXELS_64  5472u
#define CHAIN_TEXELS_128 21856u
#define CHAIN_TEXELS_256 87392u
#define PAL4_CHAIN_BYTES 2752u
#define REF_TEXELS       (SIDE_64 * SIDE_64)

/* The reference texture: eight stripes of 8 texels, stripe k holds level k's value. */
#define STRIPE_W         8u

/* The elevation S of the bump texels of each level, and the light word they are lit with. */
#define BUMP_AZIMUTH     0u
#define WORD_K1          0u
#define WORD_K2          255u
#define WORD_K3          0u
#define WORD_Q           0u

/* Palette banks: a grey ramp, and the same greys with every second level cut (alpha 0). */
#define GREY_BANK        0u
#define CUT_BANK         1u
#define BANK_ENTRIES     16u
#define PAL_OPAQUE       0xff000000u

/* The punch-through reference: a texel is kept where its alpha is at least this. */
#define CUT_REF          128u

/* The four sizes each texture is drawn at, and the gap between the quads. */
#define SCALES           4u
#define QUAD_GAP         16u

/* Colours. */
#define BLACK_ARGB       0xff000000u
#define BASE_ARGB        0xff303030u
#define RGB_MASK         0x00ffffffu
#define CHANNEL_MASK     0xffu
#define GREEN_SHIFT      8u
#define RED_SHIFT        16u

/* Depths: a larger value is nearer the camera. */
#define Z_BACK           1.0f
#define Z_TEX            2.0f

/* A level that matched no pixel, printed as "none". */
#define NO_LEVEL         LEVELS_MAX

/* A function that queues one whole scene. */
typedef void (*queue_fn_t)(void);

/* What one quad of a check showed: pixels per mip level, cut pixels and other pixels. */
typedef struct quad_count {
    uint32_t per_level[LEVELS_MAX];
    uint32_t cut;
    uint32_t other;
    uint32_t total;
} quad_count_t;

static const uint32_t SCALE_DIV[SCALES] = { 1u, 2u, 4u, 8u };

/* The elevation of every level's texels: far enough apart that their greys differ. */
static const uint8_t LEVEL_S[LEVELS_MAX] = { 16u, 48u, 80u, 112u, 144u, 176u, 208u, 240u };

static uint32_t fb_rows[READ_ROWS * FB_W] __attribute__((aligned(32)));

static uint16_t ram_ref[REF_TEXELS] __attribute__((aligned(32)));
static uint16_t ram_bump64[CHAIN_TEXELS_64] __attribute__((aligned(32)));
static uint16_t ram_bump128[CHAIN_TEXELS_128] __attribute__((aligned(32)));
static uint16_t ram_bump256[CHAIN_TEXELS_256] __attribute__((aligned(32)));
static uint8_t  ram_pal4[PAL4_CHAIN_BYTES] __attribute__((aligned(32)));

static pvr_ptr_t vram_ref;
static pvr_ptr_t vram_bump64;
static pvr_ptr_t vram_bump128;
static pvr_ptr_t vram_bump256;
static pvr_ptr_t vram_pal4;

static pvr_poly_hdr_t hdr_ref;
static pvr_poly_hdr_t hdr_bump64;
static pvr_poly_hdr_t hdr_bump64_bias2;
static pvr_poly_hdr_t hdr_bump128;
static pvr_poly_hdr_t hdr_bump64_bilinear;
static pvr_poly_hdr_t hdr_bump128_bilinear;
static pvr_poly_hdr_t hdr_bump256_bilinear;
static pvr_poly_hdr_t hdr_pal_op;
static pvr_poly_hdr_t hdr_pal_pt;
static pvr_poly_hdr_t hdr_backdrop;

/* The grey of each level's bump value, as check 1 read it, and whether all eight differ. */
static uint32_t level_grey[LEVELS_MAX];
static bool     greys_read;
static bool     greys_distinct;

/* What the queue functions draw: header, texture side, and whether it is the bump kind. */
static const pvr_poly_hdr_t *hdr_now;
static uint32_t side_now;
static bool     bump_now;

/* True once check 2 at the default bias showed every pixel as one of the levels. */
static bool mip_bump_clean;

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

/* Print the line that names a scene before it is sent, so a stop is traceable in the log. */
static void announce(const char *tag) {
    printf("%s: sending\n", tag);
    fflush(stdout);
}

/*
 * The index of texel (x, y) in the chip's twiddled order for a square texture of side
 * 1 << bits: bit b of y goes to bit 2b and bit b of x to bit 2b + 1.
 */
static uint32_t twiddle_index(uint32_t x, uint32_t y, uint32_t bits) {
    uint32_t idx = 0u;
    uint32_t b;

    for (b = 0u; b < bits; b++) {
        idx |= ((y >> b) & 1u) << (2u * b);
        idx |= ((x >> b) & 1u) << (2u * b + 1u);
    }
    return idx;
}

/* The texel at which mip level j starts: 3 texels of padding, then every smaller level. */
static uint32_t mip_offset(uint32_t j) {
    uint32_t off = MIP_PAD_TEXELS;
    uint32_t i;

    for (i = 0u; i < j; i++) {
        off += (1u << i) * (1u << i);
    }
    return off;
}

/*
 * The bump texel of level j: elevation LEVEL_S[j], azimuth 0. Level 8, which only the
 * 256 x 256 chain has, shares level 7's value, so check 1's greys name it as level 7.
 */
static uint16_t bump_texel(uint32_t j) {
    if (j >= LEVELS_MAX) {
        j = LEVELS_MAX - 1u;
    }
    return hacc_bump_pack_texel(LEVEL_S[j], BUMP_AZIMUTH);
}

/* The palette index of level j's texels: even indices 2 to 16, away from 0. */
static uint32_t pal_index(uint32_t j) {
    return 2u * j + 2u;
}

/* The mip level whose index is i, or NO_LEVEL. */
static uint32_t level_of_index(uint32_t i) {
    if (i < 2u || (i & 1u) != 0u) {
        return NO_LEVEL;
    }
    return (i - 2u) / 2u;
}

/* Fill a twiddled 16-bit bump mip chain with levels 0 to bits, each its own constant value. */
static void build_bump_chain(uint16_t *chain, uint32_t bits) {
    uint32_t j;
    uint32_t i;

    for (i = 0u; i < MIP_PAD_TEXELS; i++) {
        chain[i] = bump_texel(0u);
    }
    for (j = 0u; j <= bits; j++) {
        const uint32_t base = mip_offset(j);
        const uint32_t side = 1u << j;
        uint32_t x;
        uint32_t y;

        for (y = 0u; y < side; y++) {
            for (x = 0u; x < side; x++) {
                chain[base + twiddle_index(x, y, j)] = bump_texel(j);
            }
        }
    }
}

/* Write 4-bit palette index value into texel t of a packed chain, the even texel low. */
static void put_nibble(uint8_t *chain, uint32_t t, uint32_t value) {
    uint8_t *byte = &chain[t / 2u];

    if ((t & 1u) == 0u) {
        *byte = (uint8_t)((*byte & 0xf0u) | (value & 0x0fu));
    } else {
        *byte = (uint8_t)((*byte & 0x0fu) | ((value & 0x0fu) << 4));
    }
}

/* Fill the 64 x 64 4-bit palette mip chain, each level its own index. */
static void build_pal4_chain(void) {
    uint32_t j;
    uint32_t i;

    for (i = 0u; i <= MIP_PAD_TEXELS; i++) {
        put_nibble(ram_pal4, i, pal_index(0u));
    }
    for (j = 0u; j <= BITS_64; j++) {
        const uint32_t base = mip_offset(j);
        const uint32_t side = 1u << j;
        uint32_t x;
        uint32_t y;

        for (y = 0u; y < side; y++) {
            for (x = 0u; x < side; x++) {
                put_nibble(ram_pal4, base + twiddle_index(x, y, j), pal_index(j));
            }
        }
    }
}

/* Fill the reference: 64 x 64 without mipmaps, stripe k (columns 8k to 8k + 7) at level k. */
static void build_ref(void) {
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < SIDE_64; y++) {
        for (x = 0u; x < SIDE_64; x++) {
            ram_ref[twiddle_index(x, y, BITS_64)] = bump_texel(x / STRIPE_W);
        }
    }
}

/* Build every test texture and load it into video memory. */
static void load_textures(void) {
    build_ref();
    build_bump_chain(ram_bump64, BITS_64);
    build_bump_chain(ram_bump128, BITS_128);
    build_bump_chain(ram_bump256, BITS_256);
    build_pal4_chain();
    pvr_txr_load(ram_ref, vram_ref, sizeof(ram_ref));
    pvr_txr_load(ram_bump64, vram_bump64, sizeof(ram_bump64));
    pvr_txr_load(ram_bump128, vram_bump128, sizeof(ram_bump128));
    pvr_txr_load(ram_bump256, vram_bump256, sizeof(ram_bump256));
    pvr_txr_load(ram_pal4, vram_pal4, sizeof(ram_pal4));
}

/*
 * Write this probe's two palette banks in the frame's palette format: GREY_BANK shows index i
 * as an opaque grey of 17 i; CUT_BANK is the same, but the indices of odd levels are clear.
 * Call only while the chip is idle.
 */
static void write_banks(void) {
    uint32_t i;

    for (i = 0u; i < BANK_ENTRIES; i++) {
        const uint32_t grey = hacc_chip_expand4(i) * 0x010101u;
        const uint32_t level = level_of_index(i);
        uint32_t cut_argb = PAL_OPAQUE | grey;

        if (level != NO_LEVEL && (level & 1u) != 0u) {
            cut_argb = 0u;
        }
        pvr_set_pal_entry(GREY_BANK * BANK_ENTRIES + i, hacc_palette_pack(PAL_OPAQUE | grey));
        pvr_set_pal_entry(CUT_BANK * BANK_ENTRIES + i, hacc_palette_pack(cut_argb));
    }
}

/* ---------------------------------------------------------------------------------------- */
/* Headers                                                                                  */
/* ---------------------------------------------------------------------------------------- */

/*
 * An opaque bump header: twiddled, decal with a black base so the level shows as grey,
 * offset colour on so each vertex's light word is read, coordinates clamped.
 */
static void compile_bump_hdr(pvr_poly_hdr_t *hdr, pvr_ptr_t tex, uint32_t side, bool mipmap,
                             pvr_filter_mode_t filter, pvr_mip_bias_t bias) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, PVR_TXRFMT_BUMP | PVR_TXRFMT_TWIDDLED, (int)side,
                     (int)side, tex, filter);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.specular = true;
    cxt.txr.env = PVR_TXRENV_DECAL;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.txr.mipmap = mipmap;
    cxt.txr.mipmap_bias = bias;
    pvr_poly_compile(hdr, &cxt);
}

/*
 * A header for the 4-bit palette chain through bank: opaque, or in the punch-through list
 * set up as the parallax cut-outs are (texture alpha on, writes depth, test "greater").
 */
static void compile_pal_hdr(pvr_poly_hdr_t *hdr, uint32_t bank, bool punch) {
    const int fmt = PVR_TXRFMT_PAL4BPP | PVR_TXRFMT_TWIDDLED | PVR_TXRFMT_4BPP_PAL((int)bank);
    const pvr_list_t list = punch ? PVR_LIST_PT_POLY : PVR_LIST_OP_POLY;
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, list, fmt, (int)SIDE_64, (int)SIDE_64, vram_pal4, PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.txr.mipmap = true;
    cxt.txr.mipmap_bias = PVR_MIPBIAS_NORMAL;
    if (punch) {
        cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
        cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
        cxt.depth.write = PVR_DEPTHWRITE_ENABLE;
    }
    pvr_poly_compile(hdr, &cxt);
}

/* The opaque untextured backdrop under the punch-through check. */
static void compile_backdrop_hdr(void) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
    pvr_poly_compile(&hdr_backdrop, &cxt);
}

static void compile_headers(void) {
    compile_bump_hdr(&hdr_ref, vram_ref, SIDE_64, false, PVR_FILTER_NONE, PVR_MIPBIAS_NORMAL);
    compile_bump_hdr(&hdr_bump64, vram_bump64, SIDE_64, true, PVR_FILTER_NONE,
                     PVR_MIPBIAS_NORMAL);
    compile_bump_hdr(&hdr_bump64_bias2, vram_bump64, SIDE_64, true, PVR_FILTER_NONE,
                     PVR_MIPBIAS_2_00);
    compile_bump_hdr(&hdr_bump128, vram_bump128, SIDE_128, true, PVR_FILTER_NONE,
                     PVR_MIPBIAS_NORMAL);
    compile_bump_hdr(&hdr_bump64_bilinear, vram_bump64, SIDE_64, true, PVR_FILTER_BILINEAR,
                     PVR_MIPBIAS_NORMAL);
    compile_bump_hdr(&hdr_bump128_bilinear, vram_bump128, SIDE_128, true, PVR_FILTER_BILINEAR,
                     PVR_MIPBIAS_NORMAL);
    compile_bump_hdr(&hdr_bump256_bilinear, vram_bump256, SIDE_256, true, PVR_FILTER_BILINEAR,
                     PVR_MIPBIAS_NORMAL);
    compile_pal_hdr(&hdr_pal_op, GREY_BANK, false);
    compile_pal_hdr(&hdr_pal_pt, CUT_BANK, true);
    compile_backdrop_hdr();
}

/* ---------------------------------------------------------------------------------------- */
/* Scenes and read-back                                                                     */
/* ---------------------------------------------------------------------------------------- */

/* End the open scene and wait for the chip. Returns false if the wait fails. */
static bool scene_end(const char *check) {
    if (sh4der_pvrx_scene_finish() < 0 || sh4der_pvrx_wait_idle() != 0) {
        chip_fail(check);
        return false;
    }
    return true;
}

/* Copy the top READ_ROWS rows of the screen into fb_rows. */
static bool read_rows(const char *check) {
    const uint32_t sof = PVR_GET(PVR_RENDER_ADDR) & FB_OFFSET_MASK;
    const pvr_ptr_t fb = (pvr_ptr_t)(uintptr_t)(VRAM_32_BASE | sof);

    if (sh4der_pvrx_vram_download(fb_rows, fb, READ_ROWS * FB_W * BYTES_PER_PX_32,
                                  SH4DER_PVRX_AREA_32, SH4DER_PVRX_END_POLL,
                                  DMA_TIMEOUT_US) != 0) {
        chip_fail(check);
        return false;
    }
    return true;
}

/*
 * Announce, queue and render one scene, then read back the top rows of the screen.
 * Returns false, with every later check stopped, if the chip did not finish.
 */
static bool run_scene(const char *tag, queue_fn_t queue) {
    if (!chip_ok) {
        return false;
    }
    announce(tag);
    queue();
    return scene_end(tag) && read_rows(tag);
}

#ifdef HACC_NETSHOT_PREFIX
/* Frames drawn before a screenshot, so the shown buffer holds the scene. */
#define SHOT_FRAMES 3u

/* Draw a scene a few more times, then save a screenshot of it. */
static void save_shot(const char *tag, const char *name, queue_fn_t queue) {
    uint32_t i;

    if (!chip_ok) {
        return;
    }
    for (i = 0u; i < SHOT_FRAMES; i++) {
        queue();
        if (!scene_end(tag)) {
            return;
        }
    }
    vid_waitvbl();
    sh4der_netshot(name);
}
#define SAVE_SHOT(tag, name, queue) save_shot((tag), (name), (queue))
#else
#define SAVE_SHOT(tag, name, queue) ((void)(tag), (void)(name), (void)(queue))
#endif

/* The left edge of quad number q for a texture of side side. */
static uint32_t quad_x(uint32_t side, uint32_t q) {
    uint32_t x = 0u;
    uint32_t i;

    for (i = 0u; i < q; i++) {
        x += side / SCALE_DIV[i] + QUAD_GAP;
    }
    return x;
}

/* The light word of the bump textures. */
static uint32_t bump_word(void) {
    return hacc_bump_pack_oargb(WORD_K1, WORD_K2, WORD_K3, WORD_Q);
}

/* Queue the current texture at its four sizes, each quad covering the whole texture. */
static void queue_quads(void) {
    uint32_t q;

    for (q = 0u; q < SCALES; q++) {
        const float x0 = (float)quad_x(side_now, q);
        const float size = (float)(side_now / SCALE_DIV[q]);

        if (bump_now) {
            hacc_sq_rect_oargb(hdr_now, x0, 0.0f, x0 + size, size, Z_TEX, 0.0f, 0.0f, 1.0f,
                               1.0f, BLACK_ARGB, bump_word());
        } else {
            hacc_sq_rect(hdr_now, x0, 0.0f, x0 + size, size, Z_TEX, 0.0f, 0.0f, 1.0f, 1.0f,
                         BLACK_ARGB, BLACK_ARGB);
        }
    }
}

/* A whole scene of the current texture in the opaque list. */
static void queue_opaque(void) {
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    queue_quads();
    pvr_list_finish();
}

/* A whole scene of the punch-through check: a grey backdrop, the cut-outs nearer than it. */
static void queue_punch(void) {
    const float right = (float)(quad_x(side_now, SCALES - 1u) + side_now);

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&hdr_backdrop, 0.0f, 0.0f, right, (float)side_now, Z_BACK, 0.0f, 0.0f, 1.0f,
                 1.0f, BASE_ARGB, BASE_ARGB);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_PT_POLY);
    queue_quads();
    pvr_list_finish();
}

/* The pixel at (x, y) of the last read-back, colour only. */
static uint32_t pixel_at(uint32_t x, uint32_t y) {
    return fb_rows[y * FB_W + x] & RGB_MASK;
}

/* The grey of a pixel whose three channels match, or a value above 255 when they do not. */
static uint32_t grey_of(uint32_t rgb) {
    const uint32_t b = rgb & CHANNEL_MASK;

    if (rgb != b * 0x010101u) {
        return CHANNEL_MASK + 1u;
    }
    return b;
}

/* The level whose grey is g in the current check, or NO_LEVEL. */
static uint32_t level_of_grey(uint32_t g) {
    uint32_t j;

    for (j = 0u; j < LEVELS_MAX; j++) {
        if (bump_now && greys_read && level_grey[j] == g) {
            return j;
        }
        if (!bump_now && pal_index(j) < BANK_ENTRIES && hacc_chip_expand4(pal_index(j)) == g) {
            return j;
        }
    }
    return NO_LEVEL;
}

/* The rows of a quad of side size that the read-back holds: all of them up to READ_ROWS. */
static uint32_t rows_read(uint32_t size) {
    if (size > READ_ROWS) {
        return READ_ROWS;
    }
    return size;
}

/*
 * Count what quad q of the last read-back shows: pixels per level, cut and other. A quad
 * taller than the read-back is counted over its top READ_ROWS rows only.
 */
static quad_count_t count_quad(uint32_t q) {
    const uint32_t x0 = quad_x(side_now, q);
    const uint32_t size = side_now / SCALE_DIV[q];
    const uint32_t rows = rows_read(size);
    quad_count_t c = { { 0u }, 0u, 0u, 0u };
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < rows; y++) {
        for (x = 0u; x < size; x++) {
            const uint32_t rgb = pixel_at(x0 + x, y);
            const uint32_t level = level_of_grey(grey_of(rgb));

            c.total++;
            if (!bump_now && rgb == (BASE_ARGB & RGB_MASK)) {
                c.cut++;
            } else if (level == NO_LEVEL) {
                c.other++;
            } else {
                c.per_level[level]++;
            }
        }
    }
    return c;
}

/* How many pixels of quad q's read rows are lit: any colour other than black. */
static uint32_t count_lit(uint32_t q) {
    const uint32_t x0 = quad_x(side_now, q);
    const uint32_t size = side_now / SCALE_DIV[q];
    const uint32_t rows = rows_read(size);
    uint32_t lit = 0u;
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < rows; y++) {
        for (x = 0u; x < size; x++) {
            if (pixel_at(x0 + x, y) != 0u) {
                lit++;
            }
        }
    }
    return lit;
}

/* Print one line per quad of the last read-back: its lit pixels out of the pixels read. */
static void report_lit(const char *tag) {
    uint32_t q;

    for (q = 0u; q < SCALES; q++) {
        const uint32_t size = side_now / SCALE_DIV[q];

        printf("%s: scale 1:%lu lit=%lu/%lu\n", tag, (unsigned long)SCALE_DIV[q],
               (unsigned long)count_lit(q), (unsigned long)(size * rows_read(size)));
    }
}

/* The level that filled most of a quad, or NO_LEVEL when none matched. */
static uint32_t main_level(const quad_count_t *c) {
    uint32_t best = NO_LEVEL;
    uint32_t most = 0u;
    uint32_t j;

    for (j = 0u; j < LEVELS_MAX; j++) {
        if (c->per_level[j] > most) {
            most = c->per_level[j];
            best = j;
        }
    }
    return best;
}

/* How many different levels appear in a quad. */
static uint32_t levels_seen(const quad_count_t *c) {
    uint32_t seen = 0u;
    uint32_t j;

    for (j = 0u; j < LEVELS_MAX; j++) {
        if (c->per_level[j] != 0u) {
            seen++;
        }
    }
    return seen;
}

/*
 * Print one line per quad: the drawn size, the texture size of the level that filled most of
 * it (0 when none matched), how many of its pixels that level filled, how many levels appear,
 * and the cut and other pixels. Returns the other pixels over all four quads.
 */
static uint32_t report_quads(const char *tag) {
    uint32_t other = 0u;
    uint32_t q;

    for (q = 0u; q < SCALES; q++) {
        const quad_count_t c = count_quad(q);
        const uint32_t level = main_level(&c);
        uint32_t picked = 0u;
        uint32_t filled = 0u;

        if (level != NO_LEVEL) {
            picked = 1u << level;
            filled = c.per_level[level];
        }
        printf("%s: scale 1:%lu drawn=%lu picked=%lu filled=%lu/%lu levels=%lu cut=%lu "
               "other=%lu\n", tag, (unsigned long)SCALE_DIV[q],
               (unsigned long)(side_now / SCALE_DIV[q]), (unsigned long)picked,
               (unsigned long)filled, (unsigned long)c.total, (unsigned long)levels_seen(&c),
               (unsigned long)c.cut, (unsigned long)c.other);
        other += c.other;
    }
    return other;
}

/* Draw the current texture as a scene and report its four quads. Returns their other count. */
static bool run_quads(const char *tag, queue_fn_t queue, uint32_t *other) {
    if (!run_scene(tag, queue)) {
        return false;
    }
    *other = report_quads(tag);
    return true;
}

/* Point the queue functions at a texture. */
static void use_texture(const pvr_poly_hdr_t *hdr, uint32_t side, bool bump) {
    hdr_now = hdr;
    side_now = side;
    bump_now = bump;
}

/* ---------------------------------------------------------------------------------------- */
/* 1 BUMP_REF                                                                               */
/* ---------------------------------------------------------------------------------------- */

/* The reference drawn once, 1:1, in the opaque list. */
static void queue_ref(void) {
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect_oargb(&hdr_ref, 0.0f, 0.0f, (float)SIDE_64, (float)SIDE_64, Z_TEX, 0.0f, 0.0f,
                       1.0f, 1.0f, BLACK_ARGB, bump_word());
    pvr_list_finish();
}

/* Keep the grey of each stripe; count the reference pixels that differ from their stripe. */
static uint32_t keep_greys(void) {
    uint32_t uneven = 0u;
    uint32_t x;
    uint32_t y;

    for (x = 0u; x < LEVELS_MAX; x++) {
        level_grey[x] = grey_of(pixel_at(x * STRIPE_W, 0u));
    }
    for (y = 0u; y < SIDE_64; y++) {
        for (x = 0u; x < SIDE_64; x++) {
            if (grey_of(pixel_at(x, y)) != level_grey[x / STRIPE_W]) {
                uneven++;
            }
        }
    }
    return uneven;
}

/* Whether the eight greys all differ, so a grey names one level. */
static bool greys_all_differ(void) {
    uint32_t i;
    uint32_t j;

    for (i = 0u; i < LEVELS_MAX; i++) {
        for (j = i + 1u; j < LEVELS_MAX; j++) {
            if (level_grey[i] == level_grey[j]) {
                return false;
            }
        }
    }
    return true;
}

/*
 * 1: the bump value of every mip level, drawn without mipmaps, read as grey. Pass is
 * uneven=0 and distinct=1: every level shows its own even grey, so checks 2 and 4 can name the
 * level a pixel came from.
 */
static void run_1_ref(void) {
    static const char tag[] = "1 BUMP_REF";
    uint32_t uneven;
    uint32_t j;

    if (!run_scene(tag, queue_ref)) {
        return;
    }
    uneven = keep_greys();
    greys_read = true;
    greys_distinct = greys_all_differ();
    printf("%s: uneven=%lu distinct=%lu greys:", tag, (unsigned long)uneven,
           (unsigned long)greys_distinct);
    for (j = 0u; j < LEVELS_MAX; j++) {
        printf(" %lu=%02lx", (unsigned long)(1u << j), (unsigned long)level_grey[j]);
    }
    printf("\n");
}

/* ---------------------------------------------------------------------------------------- */
/* 2 BUMP_MIP                                                                               */
/* ---------------------------------------------------------------------------------------- */

/*
 * 2: the mipmapped bump textures at four sizes. Each line names the level that filled the
 * quad (by its texture size). Pass is other=0 on every quad: every pixel shows one of the
 * levels, so the chip reads the bump mip chain where KallistiOS's layout puts it. The level
 * picked at each size, at bias 1.0 and 2.0, is the result.
 */
static void run_2_bump_mip(void) {
    uint32_t other = 0u;

    if (!greys_read || !greys_distinct) {
        printf("2 BUMP_MIP: skipped, check 1 greys not usable\n");
        return;
    }
    use_texture(&hdr_bump64, SIDE_64, true);
    if (!run_quads("2 BUMP_MIP 64 BIAS 1.0", queue_opaque, &other)) {
        return;
    }
    mip_bump_clean = other == 0u;
    SAVE_SHOT("2 BUMP_MIP 64 BIAS 1.0", "bump-mip", queue_opaque);
    use_texture(&hdr_bump64_bias2, SIDE_64, true);
    if (!run_quads("2 BUMP_MIP 64 BIAS 2.0", queue_opaque, &other)) {
        return;
    }
    use_texture(&hdr_bump128, SIDE_128, true);
    (void)run_quads("2 BUMP_MIP 128 BIAS 1.0", queue_opaque, &other);
}

/* ---------------------------------------------------------------------------------------- */
/* 3 PAL4_MIP                                                                               */
/* ---------------------------------------------------------------------------------------- */

/*
 * 3: the mipmapped 4-bit palette texture at four sizes, opaque through the grey ramp, then in
 * the punch-through list through the bank that cuts odd levels. Opaque pass is other=0 on
 * every quad. Punch-through pass is other=0, with a quad whose level is odd shown wholly cut
 * (cut equal to its pixels) and an even one wholly kept.
 */
static void run_3_pal4_mip(void) {
    uint32_t other = 0u;

    use_texture(&hdr_pal_op, SIDE_64, false);
    if (!run_quads("3 PAL4_MIP OPAQUE", queue_opaque, &other)) {
        return;
    }
    use_texture(&hdr_pal_pt, SIDE_64, false);
    if (!run_quads("3 PAL4_MIP PUNCH", queue_punch, &other)) {
        return;
    }
    SAVE_SHOT("3 PAL4_MIP PUNCH", "pal4-mip", queue_punch);
}

/* ---------------------------------------------------------------------------------------- */
/* 4 BUMP_BILINEAR                                                                          */
/* ---------------------------------------------------------------------------------------- */

/*
 * Draw one bilinear size as its own announced scene, report its levels and lit pixels, and
 * save a shot of it when shot_name is not NULL. Returns false if the chip did not finish.
 */
static bool run_bilinear_size(const char *tag, const pvr_poly_hdr_t *hdr, uint32_t side,
                              const char *shot_name) {
    uint32_t other = 0u;

    use_texture(hdr, side, true);
    if (!run_quads(tag, queue_opaque, &other)) {
        return false;
    }
    report_lit(tag);
    if (shot_name != NULL) {
        SAVE_SHOT(tag, shot_name, queue_opaque);
    }
    return chip_ok;
}

/*
 * 4: the twiddled mipmapped bump textures with bilinear filtering, 64, then 128, then 256.
 * Inside one level every texel is the same, so filtering should change nothing: pass is
 * other=0 and the same levels as check 2 at bias 1.0, with every read pixel lit. The 256
 * texture's 1:1 quad is 256 rows tall, so only its top 128 rows are counted, and its largest
 * level shares level 7's value (it reads as picked=128). Run only when check 2 was clean.
 */
static void run_4_bilinear(void) {
    if (!mip_bump_clean) {
        printf("4 BUMP_BILINEAR: skipped, check 2 was not clean\n");
        return;
    }
    if (!run_bilinear_size("4 BUMP_BILINEAR 64", &hdr_bump64_bilinear, SIDE_64, NULL)) {
        return;
    }
    if (!run_bilinear_size("4 BUMP_BILINEAR 128", &hdr_bump128_bilinear, SIDE_128,
                           "bump-bilinear-128")) {
        return;
    }
    (void)run_bilinear_size("4 BUMP_BILINEAR 256", &hdr_bump256_bilinear, SIDE_256,
                            "bump-bilinear-256");
}

/* ---------------------------------------------------------------------------------------- */

/*
 * Run every check from the known-safe scene to the new ones. The screen renders in 32-bit
 * colour so read-backs are exact. The palette format and punch-through reference are set
 * through their core headers; they and the render format are put back only after the chip is
 * known to be idle.
 */
static void run_checks(void) {
    const uint32_t saved_cfg2 = PVR_GET(PVR_FB_CFG_2);
    const hacc_palette_format_t saved_fmt = hacc_palette_format_get();
    const uint32_t saved_ref = hacc_punch_ref_get();

    if (sh4der_pvrx_wait_idle() != 0) {
        chip_fail("start");
        return;
    }
    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);
    hacc_palette_format_set(HACC_PALETTE_FORMAT_DEFAULT);
    hacc_punch_ref_set(CUT_REF);
    write_banks();
    load_textures();
    compile_headers();
    run_1_ref();
    run_2_bump_mip();
    run_3_pal4_mip();
    run_4_bilinear();
    if (sh4der_pvrx_wait_idle() == 0) {
        PVR_SET(PVR_FB_CFG_2, saved_cfg2);
        hacc_palette_format_set(saved_fmt);
        hacc_punch_ref_set(saved_ref);
    }
}

/* Print the chip's error counts for the whole run. */
static void print_ta_errors(void) {
    sh4der_pvrx_ta_t ta_now;
    uint32_t i;

    sh4der_pvrx_ta_errors(&ta_now);
    printf(PROBE_NAME ": ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", sh4der_pvrx_ta_opb_switches());
}

/* Allocate every test texture. Returns false, with nothing held, if one does not fit. */
static bool alloc_textures(void) {
    vram_ref = pvr_mem_malloc(sizeof(ram_ref));
    vram_bump64 = pvr_mem_malloc(sizeof(ram_bump64));
    vram_bump128 = pvr_mem_malloc(sizeof(ram_bump128));
    vram_bump256 = pvr_mem_malloc(sizeof(ram_bump256));
    vram_pal4 = pvr_mem_malloc(sizeof(ram_pal4));
    return vram_ref && vram_bump64 && vram_bump128 && vram_bump256 && vram_pal4;
}

/* Free whatever alloc_textures got. */
static void free_textures(void) {
    if (vram_ref) {
        pvr_mem_free(vram_ref);
    }
    if (vram_bump64) {
        pvr_mem_free(vram_bump64);
    }
    if (vram_bump128) {
        pvr_mem_free(vram_bump128);
    }
    if (vram_bump256) {
        pvr_mem_free(vram_bump256);
    }
    if (vram_pal4) {
        pvr_mem_free(vram_pal4);
    }
}

int main(void) {
    pvr_init_params_t params = {
        .opb_sizes = { PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_32, PVR_BINSIZE_0,
                       PVR_BINSIZE_32 },
        .vertex_buf_size = VBUF_BYTES,
        .autosort_disabled = 1,
        .opb_overflow_count = OPB_OVERFLOW
    };

    sh4der_reset_install();
    vid_set_mode(DM_640x480, PM_RGB0888);
    if (pvr_init(&params) != 0) {
        printf(PROBE_NAME ": pvr_init FAILED\n");
        vid_set_mode(DM_640x480, PM_RGB565);
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(0.0f, 0.0f, 0.0f);
#ifdef HACC_NETSHOT_PREFIX
    sh4der_netshot_files(HACC_NETSHOT_PREFIX);
#endif

    if (alloc_textures()) {
        run_checks();
    } else {
        printf(PROBE_NAME ": VRAM alloc FAILED\n");
    }

    sh4der_pvrx_wait_idle();
    print_ta_errors();
    free_textures();
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    vid_set_mode(DM_640x480, PM_RGB565);
    printf(PROBE_NAME ": clean exit\n");
    return 0;
}
