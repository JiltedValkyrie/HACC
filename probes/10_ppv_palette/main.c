/*
 * Probe 10 (Post-Process Volume, palettes): hardware checks for two questions of
 * docs/research/11-post-process-volume.md. Each check prints one result line.
 * P1: can a palette texture read a render target? An 8-bit palette texture is drawn from
 *     ordinary texture memory, with the "not twiddled" flag set, and over the memory of a
 *     render target; a render target is also read as a 16-bit ARGB4444 texture.
 * P5: what does a palette write do while a render that uses that palette is running, and
 *     how long does it take to write all 1,024 palette entries?
 *
 * File: probes/10_ppv_palette/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <kos.h>
#include <sh4zam/shz_mem.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_sqsend.h"
#include "sh4der_tilecut.h"
#include "hacc/hacc.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#ifdef HACC_NETSHOT_PREFIX
#include "sh4der_netload.h"
#endif

/* The 640 x 480 screen, in pixels and in 32 x 32 tiles. */
#define FB_W             640u
#define FB_H             480u
#define TILE             32u
#define SCREEN_TILES_X   20u
#define SCREEN_TILES_Y   15u
#define SCREEN_TILES     (SCREEN_TILES_X * SCREEN_TILES_Y)

/* One read-back copies this many screen rows, at 4 bytes per pixel: three rows of tiles. */
#define CHUNK_ROWS       96u
#define CHUNK_TILE_ROWS  (CHUNK_ROWS / TILE)
#define CHUNK_COUNT      (FB_H / CHUNK_ROWS)
#define BYTES_PER_PX_32  4u
#define DMA_TIMEOUT_US   2000000u
#define SPIN_MAX_US      100000u

/* PVR_RENDER_ADDR keeps the framebuffer offset in its low 23 bits. */
#define FB_OFFSET_MASK   0x007fffffu

/* Base of video memory in the 32-bit access area. */
#define VRAM_32_BASE     0x05000000u

/* PVR_FB_CFG_2 pixel format for a 32-bit render output. */
#define CFG2_ARGB8888    0x00000006u

#define VBUF_BYTES       (512u * 1024u)
#define OPB_OVERFLOW     3
#define TILECUT_TRIES    4

/* The index texture: 64 x 64 texels of one byte, drawn 1:1 in the top-left corner. */
#define IDX_SIDE         64u
#define IDX_PX           (IDX_SIDE * IDX_SIDE)
#define IDX_BITS         6u

/* The render target read as a texture: 64 x 32 RGB565 pixels, which is 4,096 bytes. */
#define RTT_W            64u
#define RTT_H            32u
#define RTT_BAR_W        8u
#define RTT_BARS         (RTT_W / RTT_BAR_W)
#define RTT_BAR_H        (RTT_H / 2u)

/*
 * Palette banks. Every entry i of bank b is blue = i and green = the bank's marker, so a
 * pixel read back shows which index the chip looked up and in which bank. P1 draws through
 * bank 1; with the "not twiddled" bit set the chip's bank number becomes 3, because that bit
 * is the upper bit of the 8-bit palette's bank field. P5 draws through bank 2.
 */
#define BANK_P1          1u
#define BANK_P1_FLAGGED  3u
#define BANK_P5          2u
#define BANK_CONTROL     0u
#define MARKER_BASE      0x20u
#define MARKER_STEP      0x30u
#define MARKER_NEW       0xe0u
#define NO_BANK          HACC_LUT_BANK_COUNT

/* Colour channels of one ARGB8888 pixel. */
#define RED_SHIFT        16u
#define GREEN_SHIFT      8u
#define CHANNEL_MASK     0xffu
#define RGB_MASK         0x00ffffffu

/* Fields of an RGB565 pixel read as ARGB4444. */
#define NIBBLE_MASK      15u
#define A4_SHIFT         12u
#define R4_SHIFT         8u
#define G4_SHIFT         4u

#define P1_D2_TAG        "P1 D2 TARGET_AS_4444_ALPHA"

/* Largest difference accepted where a result goes through an alpha blend. */
#define BLEND_TOLERANCE  2u

/* Depths: a larger value is nearer the camera. */
#define Z_BACK           1.0f
#define Z_LAYER          2.0f
#define Z_LAYER_STEP     0.25f

/* P5: full-screen palette layers in one render, to make the render last several frames. */
#define P5_LAYERS        6u
#define READY_TIMEOUT_US 100000u
#define P5_FRACTIONS     3u
#ifdef HACC_NETSHOT_PREFIX
#define SHOT_FRAMES      3u
#endif

/* What a palette-texture picture shows, compared with the two ways of reading memory. */
typedef struct pal_view_count {
    uint32_t twiddled_match;
    uint32_t raster_match;
    uint32_t bank[HACC_LUT_BANK_COUNT];
    uint32_t other;
} pal_view_count_t;

/* When P5 writes the palette, relative to the start of the render. */
enum p5_when {
    P5_NO_WRITE = 0,
    P5_BEFORE_START,
    P5_AFTER_START,
    P5_OTHER_BANK
};

/* How the tiles of one P5 picture came out. */
typedef struct p5_result {
    uint32_t old_px;
    uint32_t new_px;
    uint32_t other_px;
    uint32_t mixed_tiles;
    uint32_t first_new_tile;
    uint32_t old_after_new;
    uint32_t write_us;
    uint32_t render_us;
} p5_result_t;

static uint32_t fb_rows[CHUNK_ROWS * FB_W] __attribute__((aligned(32)));
static uint32_t got[IDX_PX];

static uint8_t  ram_idx[IDX_PX] __attribute__((aligned(32)));
static uint8_t  mem_twid[IDX_PX];
static uint8_t  model_t[IDX_PX];
static uint8_t  model_r[IDX_PX];
static uint16_t rtt_ram[RTT_W * (RTT_H + HACC_PVR021_GUARD_ROWS)] __attribute__((aligned(32)));

static uint32_t pal_old[HACC_LUT_BANK_COUNT][HACC_LUT_SIZE];
static uint32_t pal_new[HACC_LUT_SIZE];

/* Pixels of each kind in each tile of one P5 picture: old palette, new palette, neither. */
static uint16_t tile_old[SCREEN_TILES];
static uint16_t tile_new[SCREEN_TILES];
static uint16_t tile_other[SCREEN_TILES];

static pvr_ptr_t        vram_idx;
static hacc_vreg_t      vr_target;
static sh4der_tilecut_t g_cut;
static pvr_poly_hdr_t   hdr_black;

/* Colours of the bars drawn into the render target: the top row of bars, then the bottom. */
static const uint32_t BAR_ARGB[2u * RTT_BARS] = {
    0xff103050u, 0xff3868a8u, 0xff60a0f8u, 0xff88d820u,
    0xffb01078u, 0xffd848c8u, 0xfff88018u, 0xff18b868u,
    0xff40f0b8u, 0xff682808u, 0xff906058u, 0xffb898a0u,
    0xffe0d0f0u, 0xff080840u, 0xff304090u, 0xff5878e0u
};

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

/* The green marker of palette bank b. */
static uint32_t bank_marker(uint32_t b) {
    return MARKER_BASE + MARKER_STEP * b;
}

/* The bank whose marker is green, or NO_BANK. */
static uint32_t marker_bank(uint32_t green) {
    uint32_t b;

    for (b = 0u; b < HACC_LUT_BANK_COUNT; b++) {
        if (green == bank_marker(b)) {
            return b;
        }
    }
    return NO_BANK;
}

static uint32_t green_of(uint32_t argb) {
    return (argb >> GREEN_SHIFT) & CHANNEL_MASK;
}

static uint32_t blue_of(uint32_t argb) {
    return argb & CHANNEL_MASK;
}

static uint32_t abs_diff(uint32_t a, uint32_t b) {
    return (a > b) ? (a - b) : (b - a);
}

/* Largest difference between the three colour channels of two ARGB8888 pixels. */
static uint32_t rgb_max_diff(uint32_t a, uint32_t b) {
    uint32_t shift;
    uint32_t worst = 0u;

    for (shift = 0u; shift <= RED_SHIFT; shift += GREEN_SHIFT) {
        const uint32_t d = abs_diff((a >> shift) & CHANNEL_MASK, (b >> shift) & CHANNEL_MASK);

        if (d > worst) {
            worst = d;
        }
    }
    return worst;
}

/*
 * Where texel (x, y) of a twiddled texture lies in memory: the bits of y and x interleaved,
 * with bit 0 of y lowest. This is the order KallistiOS's texture loader writes.
 */
static uint32_t twiddled_offset(uint32_t x, uint32_t y) {
    uint32_t bit;
    uint32_t offset = 0u;

    for (bit = 0u; bit < IDX_BITS; bit++) {
        offset |= ((y >> bit) & 1u) << (2u * bit);
        offset |= ((x >> bit) & 1u) << (2u * bit + 1u);
    }
    return offset;
}

/* The index stored at texel (x, y) of the index texture. */
static uint8_t idx_at(uint32_t x, uint32_t y) {
    return (uint8_t)(x * 4u + y);
}

/* End the open scene and wait for the chip. Returns false if the wait fails. */
static bool scene_end(const char *check) {
    if (sh4der_pvrx_scene_finish() < 0 || sh4der_pvrx_wait_idle() != 0) {
        chip_fail(check);
        return false;
    }
    return true;
}

/* Copy rows screen rows, starting at row first, into fb_rows. Returns false on failure. */
static bool read_fb_rows(const char *check, uint32_t first, uint32_t rows) {
    const uint32_t sof = PVR_GET(PVR_RENDER_ADDR) & FB_OFFSET_MASK;
    const uint32_t skip = first * FB_W * BYTES_PER_PX_32;
    const pvr_ptr_t fb = (pvr_ptr_t)(uintptr_t)((VRAM_32_BASE | sof) + skip);

    if (sh4der_pvrx_vram_download(fb_rows, fb, rows * FB_W * BYTES_PER_PX_32,
                                  SH4DER_PVRX_AREA_32, SH4DER_PVRX_END_POLL,
                                  DMA_TIMEOUT_US) != 0) {
        chip_fail(check);
        return false;
    }
    return true;
}

/* Copy the top-left IDX_SIDE x rows pixels of the screen into got. */
static bool read_corner(const char *check, uint32_t rows) {
    uint32_t y;

    if (!read_fb_rows(check, 0u, rows)) {
        return false;
    }
    for (y = 0u; y < rows; y++) {
        shz_memcpy4(&got[y * IDX_SIDE], &fb_rows[y * FB_W], IDX_SIDE * sizeof(uint32_t));
    }
    return true;
}

/* Render empty scenes, at most TILECUT_TRIES, until the tile cut has found its tables. */
static bool init_tilecut(void) {
    int i;

    sh4der_tilecut_init(&g_cut, SCREEN_TILES_X, SCREEN_TILES_Y);
    for (i = 0; i < TILECUT_TRIES && g_cut.n < g_cut.need; i++) {
        sh4der_pvrx_scene_begin();
        pvr_list_begin(PVR_LIST_OP_POLY);
        pvr_list_finish();
        if (!scene_end("tilecut")) {
            return false;
        }
        sh4der_tilecut_find(&g_cut);
    }
    printf("tilecut found=%u/%u\n", g_cut.n, g_cut.need);
    return g_cut.n >= g_cut.need;
}

/* Write table into palette bank bank. The palette format is not touched. */
static void write_bank(uint32_t bank, const uint32_t table[HACC_LUT_SIZE]) {
    const uint32_t base = bank * HACC_LUT_SIZE;
    uint32_t i;

    for (i = 0u; i < HACC_LUT_SIZE; i++) {
        pvr_set_pal_entry(base + i, table[i]);
    }
}

/* Build the palette tables and the index texture, and load them. */
static void init_tables(void) {
    uint32_t b;
    uint32_t i;
    uint32_t x;
    uint32_t y;

    for (i = 0u; i < HACC_LUT_SIZE; i++) {
        for (b = 0u; b < HACC_LUT_BANK_COUNT; b++) {
            pal_old[b][i] = HACC_LUT_ALPHA_OPAQUE | (bank_marker(b) << GREEN_SHIFT) | i;
        }
        pal_new[i] = HACC_LUT_ALPHA_OPAQUE | (MARKER_NEW << GREEN_SHIFT) | i;
    }
    for (b = 0u; b < HACC_LUT_BANK_COUNT; b++) {
        hacc_lut_upload_bank(b, pal_old[b]);
    }
    for (y = 0u; y < IDX_SIDE; y++) {
        for (x = 0u; x < IDX_SIDE; x++) {
            ram_idx[y * IDX_SIDE + x] = idx_at(x, y);
            mem_twid[twiddled_offset(x, y)] = idx_at(x, y);
        }
    }
    pvr_txr_load_ex(ram_idx, vram_idx, IDX_SIDE, IDX_SIDE, PVR_TXRLOAD_8BPP);
}

/* Build the opaque untextured header used for backdrops and for the bars in the target. */
static void compile_black_hdr(void) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    pvr_poly_compile(&hdr_black, &cxt);
}

/*
 * Build an opaque header that reads tex as a point-filtered 8-bit palette texture of
 * IDX_SIDE x IDX_SIDE texels through bank BANK_P1. flags is PVR_TXRFMT_TWIDDLED or
 * PVR_TXRFMT_NONTWIDDLED. The texture colour is drawn as it is, with no multiply.
 */
static void compile_pal_hdr(pvr_poly_hdr_t *hdr, pvr_ptr_t tex, int flags) {
    pvr_poly_cxt_t cxt;
    const int fmt = PVR_TXRFMT_PAL8BPP | flags | PVR_TXRFMT_8BPP_PAL((int)BANK_P1);

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, fmt, (int)IDX_SIDE, (int)IDX_SIDE, tex,
                     PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_compile(hdr, &cxt);
}

/*
 * Build a header that reads the render target as a 64 x 32 ARGB4444 texture, not twiddled
 * and point-filtered. With by_alpha it goes in the translucent list and is blended by the
 * texture's alpha; otherwise it is opaque.
 */
static void compile_4444_hdr(pvr_poly_hdr_t *hdr, bool by_alpha) {
    pvr_poly_cxt_t cxt;
    const pvr_list_t list = by_alpha ? PVR_LIST_TR_POLY : PVR_LIST_OP_POLY;
    const int fmt = PVR_TXRFMT_ARGB4444 | PVR_TXRFMT_NONTWIDDLED;

    pvr_poly_cxt_txr(&cxt, list, fmt, (int)RTT_W, (int)RTT_H, vr_target.tex, PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    if (by_alpha) {
        cxt.gen.alpha = PVR_ALPHA_ENABLE;
        cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
        cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = PVR_BLEND_SRCALPHA;
        cxt.blend.dst = PVR_BLEND_INVSRCALPHA;
    }
    pvr_poly_compile(hdr, &cxt);
}

/* Draw one textured quad of w x h pixels in the top-left corner, showing the whole texture. */
static void corner_quad(const pvr_poly_hdr_t *hdr, uint32_t w, uint32_t h, float z) {
    hacc_sq_rect(hdr, 0.0f, 0.0f, (float)w, (float)h, z, 0.0f, 0.0f, 1.0f, 1.0f,
                 HACC_COL_WHITE, HACC_COL_WHITE);
}

/*
 * Render one scene with a single opaque textured quad in the corner and read the corner
 * back into got. Returns false if the chip did not finish.
 */
static bool render_corner(const char *check, const pvr_poly_hdr_t *hdr, uint32_t w, uint32_t h) {
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    corner_quad(hdr, w, h, Z_LAYER);
    pvr_list_finish();
    return scene_end(check) && read_corner(check, h);
}

/*
 * Compare the palette picture in got with the two models and print the line. A pixel's blue
 * channel is the index the chip looked up and its green channel names the bank.
 * twiddled_match counts pixels whose index is the one a twiddled read of the memory gives,
 * raster_match the one a row-by-row read gives.
 */
static void report_pal_view(const char *tag) {
    pal_view_count_t n = { 0u, 0u, { 0u, 0u, 0u, 0u }, 0u };
    uint32_t i;

    for (i = 0u; i < IDX_PX; i++) {
        const uint32_t index = blue_of(got[i]);
        const uint32_t bank = marker_bank(green_of(got[i]));

        if (index == model_t[i]) {
            n.twiddled_match++;
        }
        if (index == model_r[i]) {
            n.raster_match++;
        }
        if (bank == NO_BANK) {
            n.other++;
        } else {
            n.bank[bank]++;
        }
    }
    printf("%s: twiddled_match=%lu raster_match=%lu of %lu, bank seen 0=%lu 1=%lu 2=%lu "
           "3=%lu none=%lu\n",
           tag, (unsigned long)n.twiddled_match, (unsigned long)n.raster_match,
           (unsigned long)IDX_PX,
           (unsigned long)n.bank[0], (unsigned long)n.bank[1], (unsigned long)n.bank[2],
           (unsigned long)n.bank[3], (unsigned long)n.other);
}

/* Fill the two models for a palette texture laid over the IDX_PX bytes at mem. */
static void fill_models(const uint8_t *mem) {
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < IDX_SIDE; y++) {
        for (x = 0u; x < IDX_SIDE; x++) {
            model_t[y * IDX_SIDE + x] = mem[twiddled_offset(x, y)];
            model_r[y * IDX_SIDE + x] = mem[y * IDX_SIDE + x];
        }
    }
}

/*
 * Draw a palette texture over the memory at tex with the given flag and report it. mem is
 * a copy of the bytes that memory holds. The line "<tag>: sending" is printed first, so if
 * the chip stops, the log names the scene.
 */
static void pal_view_case(const char *tag, pvr_ptr_t tex, int flags, const uint8_t *mem) {
    pvr_poly_hdr_t hdr;

    if (!chip_ok) {
        return;
    }
    fill_models(mem);
    compile_pal_hdr(&hdr, tex, flags);
    printf("%s: sending\n", tag);
    fflush(stdout);
    if (render_corner(tag, &hdr, IDX_SIDE, IDX_SIDE)) {
        report_pal_view(tag);
    }
}

/*
 * P1 A: the baseline, a twiddled 8-bit palette texture through bank 1, as probes 05 and 08
 * drew. Pass is twiddled_match=4096 and every pixel in bank 1.
 */
static void run_p1_baseline(void) {
    pal_view_case("P1 A TWIDDLED_BANK1", vram_idx, PVR_TXRFMT_TWIDDLED, mem_twid);
}

/* Draw the bars into the render target. Returns false if the pass could not be drawn. */
static bool render_target_bars(void) {
    hacc_rtt_pass_t pass;
    uint32_t i;

    if (!hacc_rtt_begin(&g_cut, &pass, vr_target.tex, RTT_W, RTT_H, RTT_W,
                        RTT_W / TILE, hacc_impulse_tile_rows_pvr021(RTT_H))) {
        printf("P1 TARGET: tile cut refused\n");
        chip_ok = false;
        return false;
    }
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&hdr_black, 0.0f, 0.0f, (float)RTT_W,
                 (float)(RTT_H + HACC_PVR021_GUARD_ROWS), Z_BACK, 0.0f, 0.0f, 1.0f, 1.0f,
                 HACC_COL_BLACK, HACC_COL_BLACK);
    for (i = 0u; i < 2u * RTT_BARS; i++) {
        const float x0 = (float)((i % RTT_BARS) * RTT_BAR_W);
        const float y0 = (float)((i / RTT_BARS) * RTT_BAR_H);

        hacc_sq_rect(&hdr_black, x0, y0, x0 + (float)RTT_BAR_W, y0 + (float)RTT_BAR_H,
                     Z_LAYER, 0.0f, 0.0f, 1.0f, 1.0f, BAR_ARGB[i], BAR_ARGB[i]);
    }
    pvr_list_finish();
    if (!hacc_rtt_end(&g_cut, &pass, NULL, NULL)) {
        chip_fail("P1 TARGET");
        return false;
    }
    return true;
}

/*
 * Draw 16 colour bars into the 64 x 32 RGB565 render target and copy its memory to RAM, so
 * the checks that follow can work out what any way of reading that memory must show.
 */
static bool prepare_target(void) {
    if (!chip_ok || !render_target_bars()) {
        return false;
    }
    if (sh4der_pvrx_vram_download(rtt_ram, vr_target.tex, vr_target.bytes, SH4DER_PVRX_AREA_64,
                                  SH4DER_PVRX_END_POLL, DMA_TIMEOUT_US) != 0) {
        chip_fail("P1 TARGET");
        return false;
    }
    printf("P1 TARGET(64x32 RGB565): first pixels %04x %04x %04x %04x\n",
           rtt_ram[0], rtt_ram[RTT_BAR_W], rtt_ram[2u * RTT_BAR_W], rtt_ram[3u * RTT_BAR_W]);
    return true;
}

/* A 4-bit field as the chip reads it into 8 bits. */
static uint32_t expand4(uint32_t n) {
    return (n << 4) | n;
}

/* The colour of target pixel p read as ARGB4444, with no alpha applied. */
static uint32_t rgb_as_4444(uint16_t p) {
    const uint32_t r = expand4(((uint32_t)p >> R4_SHIFT) & NIBBLE_MASK);
    const uint32_t g = expand4(((uint32_t)p >> G4_SHIFT) & NIBBLE_MASK);
    const uint32_t b = expand4((uint32_t)p & NIBBLE_MASK);

    return (r << RED_SHIFT) | (g << GREEN_SHIFT) | b;
}

/* The same colour blended over black by the pixel's top four bits as alpha. */
static uint32_t rgb_as_4444_blended(uint16_t p) {
    const uint32_t weight = hacc_kbyte(expand4((uint32_t)p >> A4_SHIFT));
    const uint32_t rgb = rgb_as_4444(p);
    const uint32_t r = ((rgb >> RED_SHIFT) & CHANNEL_MASK) * weight;
    const uint32_t g = ((rgb >> GREEN_SHIFT) & CHANNEL_MASK) * weight;
    const uint32_t b = (rgb & CHANNEL_MASK) * weight;

    return ((r >> 8) << RED_SHIFT) | ((g >> 8) << GREEN_SHIFT) | (b >> 8);
}

/* Count the corner pixels that differ from want(pixel) by more than tolerance. */
static void report_4444(const char *tag, uint32_t (*want)(uint16_t p), uint32_t tolerance) {
    uint32_t x;
    uint32_t y;
    uint32_t err = 0u;
    uint32_t max_d = 0u;

    for (y = 0u; y < RTT_H; y++) {
        for (x = 0u; x < RTT_W; x++) {
            const uint32_t d = rgb_max_diff(got[y * IDX_SIDE + x], want(rtt_ram[y * RTT_W + x]));

            if (d > tolerance) {
                err++;
            }
            if (d > max_d) {
                max_d = d;
            }
        }
    }
    printf("%s: err=%lu/%lu max_d=%lu first=%06lx (target pixel %04x)\n",
           tag, (unsigned long)err, (unsigned long)(RTT_W * RTT_H), (unsigned long)max_d,
           (unsigned long)(got[0] & RGB_MASK), rtt_ram[0]);
}

/*
 * P1 D: the render target read as a 16-bit ARGB4444 texture. D1 draws it opaque: pass is
 * err=0, each colour channel is one 4-bit field of the RGB565 pixel. D2 blends it over black
 * by its alpha: pass is err=0 within BLEND_TOLERANCE, which shows the alpha is the top four
 * bits of the pixel, that is the top four bits of its red.
 */
static void run_p1_target_as_4444(void) {
    pvr_poly_hdr_t hdr;

    if (!chip_ok) {
        return;
    }
    compile_4444_hdr(&hdr, false);
    if (!render_corner("P1 D1 TARGET_AS_4444_RGB", &hdr, RTT_W, RTT_H)) {
        return;
    }
    report_4444("P1 D1 TARGET_AS_4444_RGB", rgb_as_4444, 0u);

    compile_4444_hdr(&hdr, true);
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    corner_quad(&hdr_black, RTT_W, RTT_H, Z_BACK);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    corner_quad(&hdr, RTT_W, RTT_H, Z_LAYER);
    pvr_list_finish();
    if (scene_end(P1_D2_TAG) && read_corner(P1_D2_TAG, RTT_H)) {
        report_4444(P1_D2_TAG, rgb_as_4444_blended, BLEND_TOLERANCE);
    }
}

/*
 * P1 B and C, the scenes nobody has tried on this chip, so they run last.
 * B: the index texture with the "not twiddled" bit set. That bit is the upper bit of the
 *    palette bank number, so the expected result is the same picture read twiddled, in
 *    bank 3: twiddled_match=4096 and every pixel in bank 3. raster_match=4096 would mean the
 *    chip can read 8-bit indices row by row.
 * C: a palette texture laid over the render target's memory, so the indices are the bytes
 *    of its RGB565 pixels; with and without the bit. twiddled_match=4096 means the chip
 *    reads those bytes in twiddled order, so a palette cannot regrade a rendered picture.
 *    raster_match=4096 would mean it can.
 */
static void run_p1_unknown(void) {
    const uint8_t *target_bytes = (const uint8_t *)rtt_ram;

    pal_view_case("P1 B NOT_TWIDDLED_BIT", vram_idx, PVR_TXRFMT_NONTWIDDLED, mem_twid);
    pal_view_case("P1 C1 TARGET_AS_PAL8", vr_target.tex, PVR_TXRFMT_TWIDDLED, target_bytes);
    pal_view_case("P1 C2 TARGET_AS_PAL8_BIT", vr_target.tex, PVR_TXRFMT_NONTWIDDLED,
                  target_bytes);
}

/* Queue the P5 scene: a black backdrop and P5_LAYERS full-screen palette layers. */
static void p5_queue_scene(const pvr_poly_hdr_t *hdr_layer) {
    uint32_t i;

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&hdr_black, 0.0f, 0.0f, (float)FB_W, (float)FB_H, Z_BACK,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_BLACK, HACC_COL_BLACK);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    for (i = 0u; i < P5_LAYERS; i++) {
        hacc_sq_rect(hdr_layer, 0.0f, 0.0f, (float)FB_W, (float)FB_H,
                     Z_LAYER + Z_LAYER_STEP * (float)i, 0.0f, 0.0f, 1.0f, 1.0f,
                     HACC_COL_WHITE, HACC_COL_WHITE);
    }
    pvr_list_finish();
}

/* Wait until delay_us microseconds have passed since start_us. The delay comes from a
 * measured render time, so it is capped: a wrong measurement cannot hold the probe up. */
static void spin_until(uint64_t start_us, uint32_t delay_us) {
    if (delay_us > SPIN_MAX_US) {
        delay_us = SPIN_MAX_US;
    }
    while (timer_us_gettime64() - start_us < (uint64_t)delay_us) {
    }
}

/* Write the new table into bank and return how long the 256 writes took, in microseconds. */
static uint32_t timed_write(uint32_t bank) {
    const uint64_t t0 = timer_us_gettime64();

    write_bank(bank, pal_new);
    return (uint32_t)(timer_us_gettime64() - t0);
}

/*
 * Render the P5 scene once and write the palette at the moment when says. The render is
 * started without waiting; sh4der_pvrx_wait_ready_poll returns when the chip has begun to
 * draw it, and delay_us is counted from there. The render is always waited for before this
 * returns. Returns false if the chip did not finish.
 */
static bool p5_render(const char *tag,
                      const pvr_poly_hdr_t *hdr_layer,
                      enum p5_when when,
                      uint32_t delay_us,
                      p5_result_t *res) {
    pvr_stats_t st;
    uint64_t t_start;

    res->write_us = 0u;
    res->render_us = 0u;
    p5_queue_scene(hdr_layer);
    if (sh4der_pvrx_scene_finish() < 0) {
        chip_fail(tag);
        return false;
    }
    if (when == P5_BEFORE_START) {
        res->write_us = timed_write(BANK_P5);
    }
    if (sh4der_pvrx_wait_ready_poll(READY_TIMEOUT_US) != 0) {
        chip_fail(tag);
        return false;
    }
    t_start = timer_us_gettime64();
    if (when == P5_AFTER_START || when == P5_OTHER_BANK) {
        spin_until(t_start, delay_us);
        res->write_us = timed_write((when == P5_OTHER_BANK) ? BANK_CONTROL : BANK_P5);
    }
    if (sh4der_pvrx_wait_idle() != 0) {
        chip_fail(tag);
        return false;
    }
    if (pvr_get_stats(&st) == 0) {
        res->render_us = (uint32_t)(st.rnd_last_time / HACC_NS_PER_US);
    }
    return true;
}

/* Put both banks P5 may have written back to their first contents. No render is running. */
static void p5_restore_banks(void) {
    write_bank(BANK_P5, pal_old[BANK_P5]);
    write_bank(BANK_CONTROL, pal_old[BANK_CONTROL]);
}

/* Add the pixels of the chunk in fb_rows, which starts at tile row first_tile_row. */
static void p5_count_chunk(uint32_t first_tile_row) {
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < CHUNK_ROWS; y++) {
        const uint32_t tile_row = first_tile_row + y / TILE;

        for (x = 0u; x < FB_W; x++) {
            const uint32_t green = green_of(fb_rows[y * FB_W + x]);
            const uint32_t tile = tile_row * SCREEN_TILES_X + x / TILE;

            if (green == bank_marker(BANK_P5)) {
                tile_old[tile]++;
            } else if (green == MARKER_NEW) {
                tile_new[tile]++;
            } else {
                tile_other[tile]++;
            }
        }
    }
}

/* Read the whole screen back in chunks and count each tile's pixels. */
static bool p5_read_screen(const char *tag) {
    uint32_t chunk;
    uint32_t i;

    for (i = 0u; i < SCREEN_TILES; i++) {
        tile_old[i] = 0u;
        tile_new[i] = 0u;
        tile_other[i] = 0u;
    }
    for (chunk = 0u; chunk < CHUNK_COUNT; chunk++) {
        if (!read_fb_rows(tag, chunk * CHUNK_ROWS, CHUNK_ROWS)) {
            return false;
        }
        p5_count_chunk(chunk * CHUNK_TILE_ROWS);
    }
    return true;
}

/* The letter that stands for one tile in the printed map. */
static char p5_tile_letter(uint32_t tile) {
    if (tile_other[tile] != 0u) {
        return '?';
    }
    if (tile_new[tile] == 0u) {
        return 'o';
    }
    if (tile_old[tile] == 0u) {
        return 'N';
    }
    return 'm';
}

/* Sum the tile counts into res, in the order the chip draws the tiles. */
static void p5_summarise(p5_result_t *res) {
    uint32_t tile;

    res->old_px = 0u;
    res->new_px = 0u;
    res->other_px = 0u;
    res->mixed_tiles = 0u;
    res->first_new_tile = SCREEN_TILES;
    res->old_after_new = 0u;
    for (tile = 0u; tile < SCREEN_TILES; tile++) {
        res->old_px += tile_old[tile];
        res->new_px += tile_new[tile];
        res->other_px += tile_other[tile];
        if (tile_old[tile] != 0u && tile_new[tile] != 0u) {
            res->mixed_tiles++;
        }
        if (tile_new[tile] != 0u && res->first_new_tile == SCREEN_TILES) {
            res->first_new_tile = tile;
        }
        if (tile_old[tile] != 0u && res->first_new_tile != SCREEN_TILES &&
            tile > res->first_new_tile) {
            res->old_after_new++;
        }
    }
}

/* Print the tile map: one letter a tile, o old palette, N new, m both, ? neither. */
static void p5_print_map(const char *tag) {
    char line[SCREEN_TILES_X + 1u];
    uint32_t tx;
    uint32_t ty;

    for (ty = 0u; ty < SCREEN_TILES_Y; ty++) {
        for (tx = 0u; tx < SCREEN_TILES_X; tx++) {
            line[tx] = p5_tile_letter(ty * SCREEN_TILES_X + tx);
        }
        line[SCREEN_TILES_X] = '\0';
        printf("  %s map %02lu %s\n", tag, (unsigned long)ty, line);
    }
}

/*
 * Run one P5 case: render, write, read the screen back, restore the banks and print. The
 * map is printed only when the picture is not all one palette. Returns the render time, or
 * 0 after a failure.
 */
static uint32_t p5_case(const char *tag,
                        const pvr_poly_hdr_t *hdr_layer,
                        enum p5_when when,
                        uint32_t delay_us) {
    p5_result_t res;
    bool drawn;

    if (!chip_ok) {
        return 0u;
    }
    drawn = p5_render(tag, hdr_layer, when, delay_us, &res);
    if (drawn) {
        drawn = p5_read_screen(tag);
    }
    if (sh4der_pvrx_wait_idle() == 0) {
        p5_restore_banks();
    }
    if (!drawn) {
        return 0u;
    }
    p5_summarise(&res);
    printf("%s: delay_us=%lu write_us=%lu render_us=%lu old=%lu new=%lu other=%lu "
           "mixed_tiles=%lu first_new_tile=%lu old_after_new=%lu\n",
           tag, (unsigned long)delay_us, (unsigned long)res.write_us,
           (unsigned long)res.render_us, (unsigned long)res.old_px, (unsigned long)res.new_px,
           (unsigned long)res.other_px, (unsigned long)res.mixed_tiles,
           (unsigned long)res.first_new_tile, (unsigned long)res.old_after_new);
    if (res.old_px != 0u && (res.new_px != 0u || res.other_px != 0u)) {
        p5_print_map(tag);
    }
    return res.render_us;
}

/* P5: how long the SH-4 takes to write all four banks, 1,024 entries, with no render running. */
static void run_p5_write_time(void) {
    uint64_t t0;
    uint32_t b;
    uint32_t us;

    if (!chip_ok) {
        return;
    }
    t0 = timer_us_gettime64();
    for (b = 0u; b < HACC_LUT_BANK_COUNT; b++) {
        write_bank(b, pal_old[b]);
    }
    us = (uint32_t)(timer_us_gettime64() - t0);
    printf("P5 WRITE_TIME: 1024 entries us=%lu\n", (unsigned long)us);
}

#ifdef HACC_NETSHOT_PREFIX
/* Draw the half-way case a few times so it is on screen, then save a screenshot of it. */
static void save_p5_shot(const pvr_poly_hdr_t *hdr_layer, uint32_t delay_us) {
    p5_result_t res;
    uint32_t i;
    bool drawn = chip_ok;

    for (i = 0u; i < SHOT_FRAMES && drawn; i++) {
        drawn = p5_render("P5 shot", hdr_layer, P5_AFTER_START, delay_us, &res);
        if (sh4der_pvrx_wait_idle() == 0) {
            p5_restore_banks();
        }
    }
    if (drawn) {
        sh4der_netshot("p5-write-mid-render");
    }
}
#endif

/*
 * P5: a palette write while a render that uses the palette is running. The scene is six
 * full-screen palette layers through bank 2, which takes the chip several frames' time.
 *   PLAIN            no write: every pixel old, and render_us is the length of the render.
 *   BEFORE_START     the bank is written after the scene is handed over but before the chip
 *                    starts to draw it. All new means the chip reads the palette when it
 *                    draws, not when polygons are sent.
 *   OTHER_BANK       another bank is written half way through: every pixel must stay old.
 *   AFTER_START(n/4) the bank is written a quarter, a half and three quarters of the way
 *                    through. If the chip reads the palette as it draws each tile, the tiles
 *                    drawn before the write are old (o) and the later ones new (N), and
 *                    first_new_tile moves down the screen with the delay. mixed_tiles counts
 *                    tiles caught half way, old_after_new tiles that break the order, and
 *                    other pixels that show neither palette.
 * All old in every AFTER_START case would mean the chip keeps its own copy for the render.
 */
static void run_p5_write_during_render(void) {
    pvr_poly_hdr_t hdr_layer;
    uint32_t render_us;
    uint32_t k;

    if (!chip_ok) {
        return;
    }
    hacc_lut_compile_hdr(&hdr_layer, PVR_LIST_TR_POLY, BANK_P5, (int)IDX_SIDE, (int)IDX_SIDE,
                         vram_idx, PVR_BLEND_ONE, PVR_BLEND_ZERO);
    render_us = p5_case("P5 PLAIN", &hdr_layer, P5_NO_WRITE, 0u);
    (void)p5_case("P5 BEFORE_START", &hdr_layer, P5_BEFORE_START, 0u);
    (void)p5_case("P5 OTHER_BANK", &hdr_layer, P5_OTHER_BANK, render_us / 2u);
    for (k = 1u; k <= P5_FRACTIONS; k++) {
        char tag[32];

        snprintf(tag, sizeof(tag), "P5 AFTER_START(%lu/4)", (unsigned long)k);
        (void)p5_case(tag, &hdr_layer, P5_AFTER_START, (render_us * k) / (P5_FRACTIONS + 1u));
    }
#ifdef HACC_NETSHOT_PREFIX
    save_p5_shot(&hdr_layer, render_us / 2u);
#endif
}

/*
 * Run every check. The screen renders in 32-bit colour so read-backs are exact. The two P1
 * scenes that have not run on this chip before come last.
 */
static void run_checks(void) {
    const uint32_t saved_cfg2 = PVR_GET(PVR_FB_CFG_2);

    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);
    init_tables();
    compile_black_hdr();
    if (init_tilecut()) {
        run_p1_baseline();
        if (prepare_target()) {
            run_p1_target_as_4444();
        }
        run_p5_write_time();
        run_p5_write_during_render();
        run_p1_unknown();
    } else if (chip_ok) {
        printf("probe10_ppv_palette: tile cut not found, checks skipped\n");
    }
    if (sh4der_pvrx_wait_idle() == 0) {
        PVR_SET(PVR_FB_CFG_2, saved_cfg2);
    }
}

/* Print the chip's error counts for the whole run. */
static void print_ta_errors(void) {
    sh4der_pvrx_ta_t ta_now;
    uint32_t i;

    sh4der_pvrx_ta_errors(&ta_now);
    printf("probe10_ppv_palette: ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", sh4der_pvrx_ta_opb_switches());
}

/* Allocate the index texture and the render target. Returns false when memory is full. */
static bool alloc_vram(void) {
    vram_idx = pvr_mem_malloc(IDX_PX);
    return vram_idx && hacc_vreg_alloc(&vr_target, RTT_W, RTT_H);
}

static void free_vram(void) {
    hacc_vreg_free(&vr_target);
    if (vram_idx) {
        pvr_mem_free(vram_idx);
    }
}

int main(void) {
    pvr_init_params_t params = {
        .opb_sizes = { PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_16, PVR_BINSIZE_0,
                       PVR_BINSIZE_0 },
        .vertex_buf_size = VBUF_BYTES,
        .opb_overflow_count = OPB_OVERFLOW
    };

    sh4der_reset_install();
    vid_set_mode(DM_640x480, PM_RGB0888);
    if (pvr_init(&params) != 0) {
        printf("probe10_ppv_palette: pvr_init FAILED\n");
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
        printf("probe10_ppv_palette: VRAM alloc FAILED\n");
    }

    sh4der_pvrx_wait_idle();
    print_ta_errors();
    free_vram();
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    vid_set_mode(DM_640x480, PM_RGB565);
    printf("probe10_ppv_palette: clean exit\n");
    return 0;
}
