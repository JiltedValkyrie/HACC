/*
 * Probe 15 (Bump Gouraud): does the chip blend a bump polygon's light word across a triangle?
 *
 * A bump-mapped polygon carries its light word (K1, K2, K3, Q) in the offset colour of each
 * vertex. Smooth shading of a bump surface needs a different word at each vertex, blended by
 * the chip across the triangle the way Gouraud shading blends a colour. This probe draws a bump
 * texture whose texels are all the same (elevation S 0, azimuth R 0), so the level the chip
 * works out depends only on the word, read back as grey from an opaque decal layer with a black
 * base. Each check prints one result line and announces itself with "<tag>: sending".
 *
 * 1 TABLE     for each byte tested (K1, K3, Q), 256 small quads each drawn with one word whose
 *             tested byte is 0 to 255: the level of every byte value, with no blending.
 * 2 BLEND     a 256 x 16 quad whose left vertices carry byte value A and right vertices B, with
 *             Gouraud shading on. Each pixel is compared with the table level of the value a
 *             linear blend gives at its column, and with A's or B's level alone (no blend).
 * 3 WRAP      Q = 250 on the left and Q = 6 on the right: does the blend go the short way
 *             through 0, or the long way through 128 as a plain byte would?
 * 4 FLAT      the K1 and Q blends of check 2 with Gouraud shading off, as a control.
 *
 * File: probes/15_bump_gouraud/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <kos.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_sqsend.h"
#include "hacc/hacc.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#ifdef HACC_NETSHOT_PREFIX
#include "sh4der_netload.h"
#endif

#define PROBE_NAME       "probe15_bump_gouraud"

/* The 640 x 480 screen; a read-back copies its top 64 rows at 4 bytes per pixel. */
#define FB_W             640u
#define READ_ROWS        64u
#define BYTES_PER_PX_32  4u
#define DMA_TIMEOUT_US   2000000u

/* PVR_RENDER_ADDR keeps the framebuffer offset in its low 23 bits. */
#define FB_OFFSET_MASK   0x007fffffu

/* Base of video memory in the 32-bit access area. */
#define VRAM_32_BASE     0x05000000u

/* PVR_FB_CFG_2 pixel format for a 32-bit render output. */
#define CFG2_ARGB8888    0x00000006u

#define VBUF_BYTES       (512u * 1024u)
/* The table scenes put about 64 small quads in each tile: large bins and spare blocks. */
#define OPB_OVERFLOW     8

/* The bump texture: 8 x 8 texels, all elevation 0 and azimuth 0. */
#define TEX_SIDE         8u
#define TEX_PX           (TEX_SIDE * TEX_SIDE)
#define TEX_BYTES        (TEX_PX * sizeof(uint16_t))
#define TEX_ELEVATION    0u
#define TEX_AZIMUTH      0u

/* Check 1: one 4 x 4 block per byte value, 16 blocks a row, in the top-left 64 x 64 pixels. */
#define BYTE_VALUES      256u
#define CODE_BLOCK       4u
#define CODES_PER_ROW    16u

/* Checks 2 to 4: the blended quad, one column per byte value at a full 0 to 255 blend. */
#define BLEND_W          256u
#define BLEND_H          16u
#define BLEND_PX         (BLEND_W * BLEND_H)
#define SAMPLE_STEP      32u

/*
 * A pixel matches the blend when its level lies between the table levels of the blended value
 * one below and one above, which allows for the chip rounding the blend its own way.
 */
#define BLEND_SLACK      1

/* The bytes of the light word that are tested, and the word the others keep. */
typedef enum word_byte {
    BYTE_K1 = 0,
    BYTE_K3,
    BYTE_Q,
    BYTE_COUNT
} word_byte_t;

/* Fixed parts of the word: K2 plays no part at elevation 0; K3 is full while Q is tested. */
#define FIXED_K1         0u
#define FIXED_K2         0u
#define FIXED_K3_FOR_K1  0u
#define FIXED_K3_FOR_Q   255u
#define FIXED_Q          0u

/* The wrap case: Q either side of 0. */
#define WRAP_Q_LEFT      250
#define WRAP_Q_RIGHT     6
#define BYTE_TURN        256

#define BLACK_ARGB       0xff000000u
#define CHANNEL_MASK     0xffu
#define Z_LAYER          1.0f

/* A function that queues one whole scene. */
typedef void (*queue_fn_t)(void);

/* How a blend's two ends are joined: as plain bytes, or the short way round a turn. */
typedef enum blend_path {
    PATH_LINEAR = 0,
    PATH_SHORT
} blend_path_t;

static uint32_t fb_rows[READ_ROWS * FB_W] __attribute__((aligned(32)));

static uint16_t ram_tex[TEX_PX] __attribute__((aligned(32)));
static pvr_ptr_t vram_tex;

/* The level of every byte value of each tested byte, from check 1. */
static uint8_t level_tab[BYTE_COUNT][BYTE_VALUES];
static bool    table_read[BYTE_COUNT];

static pvr_poly_hdr_t hdr_gouraud;
static pvr_poly_hdr_t hdr_flat;

static const char *const BYTE_NAMES[BYTE_COUNT] = { "K1", "K3", "Q" };

/* What the queue functions draw: the byte tested, its two ends and the header. */
static word_byte_t           byte_now;
static int32_t               left_now;
static int32_t               right_now;
static const pvr_poly_hdr_t *hdr_now;

/*
 * False once a wait for the chip or a read-back has failed. Every check then does nothing,
 * so no more scenes are sent to a chip that did not finish.
 */
static bool chip_ok = true;

static void chip_fail(const char *check) {
    printf("%s: chip wait or read-back FAILED\n", check);
    chip_ok = false;
}

/* Print the line that names a scene before it is sent, so a stop is traceable in the log. */
static void announce(const char *tag) {
    printf("%s: sending\n", tag);
    fflush(stdout);
}

/* The light word with the tested byte set to value and the others at their fixed values. */
static uint32_t word_with(word_byte_t byte, uint32_t value) {
    const uint8_t v = (uint8_t)value;

    switch (byte) {
    case BYTE_K1:
        return hacc_bump_pack_oargb(v, FIXED_K2, FIXED_K3_FOR_K1, FIXED_Q);
    case BYTE_K3:
        return hacc_bump_pack_oargb(FIXED_K1, FIXED_K2, v, FIXED_Q);
    default:
        return hacc_bump_pack_oargb(FIXED_K1, FIXED_K2, FIXED_K3_FOR_Q, v);
    }
}

/* The grey level of the read-back pixel (x, y): its blue channel. */
static uint32_t level_at(uint32_t x, uint32_t y) {
    return fb_rows[y * FB_W + x] & CHANNEL_MASK;
}

/* Fill the bump texture with one texel value and load it. */
static void load_texture(void) {
    const uint16_t texel = hacc_bump_pack_texel(TEX_ELEVATION, TEX_AZIMUTH);
    uint32_t i;

    for (i = 0u; i < TEX_PX; i++) {
        ram_tex[i] = texel;
    }
    pvr_txr_load(ram_tex, vram_tex, TEX_BYTES);
}

/*
 * An opaque decal bump header with the given shading. With a black base the level shows as
 * grey. The offset bit is on, so each vertex's light word is read.
 */
static void compile_bump_hdr(pvr_poly_hdr_t *hdr, int shading) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, PVR_TXRFMT_BUMP | PVR_TXRFMT_TWIDDLED,
                     (int)TEX_SIDE, (int)TEX_SIDE, vram_tex, PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.shading = shading;
    cxt.gen.specular = true;
    cxt.txr.env = PVR_TXRENV_DECAL;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_compile(hdr, &cxt);
}

/* End the open scene and wait for the chip. Returns false if the wait fails. */
static bool scene_end(const char *check) {
    if (sh4der_pvrx_scene_finish() < 0 || sh4der_pvrx_wait_idle() != 0) {
        chip_fail(check);
        return false;
    }
    return true;
}

/* Copy the top 64 rows of the screen into fb_rows. */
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

/* Announce, queue and render one scene, then read it back. */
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

/* One store-queue vertex record with a black base and the light word word. */
static void set_rec(ksma_sqsend_rec_t *rec, uint32_t flags, float x, float y, uint32_t word) {
    rec->flags = flags;
    rec->x = x;
    rec->y = y;
    rec->z = Z_LAYER;
    rec->u = 0.0f;
    rec->v = 0.0f;
    rec->argb = BLACK_ARGB;
    rec->oargb = word;
}

/*
 * The blended quad in the top-left corner as one strip of two triangles: the left vertices
 * carry word_left, the right ones word_right.
 */
static void blend_quad(const pvr_poly_hdr_t *hdr, uint32_t word_left, uint32_t word_right) {
    const float w = (float)BLEND_W;
    const float h = (float)BLEND_H;
    ksma_sqsend_rec_t rec[4];
    uint32_t sq;
    uint32_t i;

    set_rec(&rec[0], PVR_CMD_VERTEX, 0.0f, 0.0f, word_left);
    set_rec(&rec[1], PVR_CMD_VERTEX, w, 0.0f, word_right);
    set_rec(&rec[2], PVR_CMD_VERTEX, 0.0f, h, word_left);
    set_rec(&rec[3], PVR_CMD_VERTEX_EOL, w, h, word_right);
    sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, hdr);
    for (i = 0u; i < 4u; i++) {
        sq = sh4der_sqsend_rec_put_c(sq, &rec[i], rec[i].flags);
    }
    sh4der_sqsend_end(sq);
}

/* ---------------------------------------------------------------------------------------- */
/* 1 TABLE                                                                                  */
/* ---------------------------------------------------------------------------------------- */

/* 256 blocks of 4 x 4 pixels, block v drawn flat with byte value v. */
static void queue_table(void) {
    uint32_t v;

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    for (v = 0u; v < BYTE_VALUES; v++) {
        const float x = (float)((v % CODES_PER_ROW) * CODE_BLOCK);
        const float y = (float)((v / CODES_PER_ROW) * CODE_BLOCK);
        const uint32_t word = word_with(byte_now, v);

        hacc_sq_rect_oargb(&hdr_flat, x, y, x + (float)CODE_BLOCK, y + (float)CODE_BLOCK,
                           Z_LAYER, 0.0f, 0.0f, 1.0f, 1.0f, BLACK_ARGB, word);
    }
    pvr_list_finish();
}

/* Keep each value's level (its block's first pixel); count pixels that differ in a block. */
static uint32_t keep_table(word_byte_t byte) {
    uint32_t uneven = 0u;
    uint32_t v;

    for (v = 0u; v < BYTE_VALUES; v++) {
        const uint32_t x0 = (v % CODES_PER_ROW) * CODE_BLOCK;
        const uint32_t y0 = (v / CODES_PER_ROW) * CODE_BLOCK;
        uint32_t dx;
        uint32_t dy;

        level_tab[byte][v] = (uint8_t)level_at(x0, y0);
        for (dy = 0u; dy < CODE_BLOCK; dy++) {
            for (dx = 0u; dx < CODE_BLOCK; dx++) {
                if (level_at(x0 + dx, y0 + dy) != level_tab[byte][v]) {
                    uneven++;
                }
            }
        }
    }
    table_read[byte] = true;
    return uneven;
}

/* Smallest and largest level in a table. */
static void table_range(word_byte_t byte, uint32_t *lo, uint32_t *hi) {
    uint32_t v;

    *lo = level_tab[byte][0];
    *hi = level_tab[byte][0];
    for (v = 1u; v < BYTE_VALUES; v++) {
        if (level_tab[byte][v] < *lo) {
            *lo = level_tab[byte][v];
        }
        if (level_tab[byte][v] > *hi) {
            *hi = level_tab[byte][v];
        }
    }
}

/* Print a table, 16 values a line. */
static void print_table(word_byte_t byte) {
    uint32_t v;

    for (v = 0u; v < BYTE_VALUES; v++) {
        if (v % CODES_PER_ROW == 0u) {
            printf("  1 TABLE %s v=%3lu:", BYTE_NAMES[byte], (unsigned long)v);
        }
        printf(" %02x", level_tab[byte][v]);
        if (v % CODES_PER_ROW == CODES_PER_ROW - 1u) {
            printf("\n");
        }
    }
}

/*
 * 1: the level of every value of K1, K3 and Q drawn flat. Each line gives the levels at 0, 128
 * and 255, the range, and uneven (pixels unlike the rest of their block; 0 expected). The
 * whole table is printed for each byte; the blends of checks 2 to 4 are judged against it.
 */
static void run_1_tables(void) {
    uint32_t b;

    for (b = 0u; b < BYTE_COUNT && chip_ok; b++) {
        char tag[24];
        uint32_t uneven;
        uint32_t lo;
        uint32_t hi;

        byte_now = (word_byte_t)b;
        snprintf(tag, sizeof(tag), "1 TABLE %s", BYTE_NAMES[b]);
        if (!run_scene(tag, queue_table)) {
            return;
        }
        uneven = keep_table(byte_now);
        table_range(byte_now, &lo, &hi);
        printf("%s: v0=%02x v128=%02x v255=%02x range=%lu..%lu uneven=%lu\n", tag,
               level_tab[b][0], level_tab[b][128], level_tab[b][255], (unsigned long)lo,
               (unsigned long)hi, (unsigned long)uneven);
        print_table(byte_now);
    }
}

/* ---------------------------------------------------------------------------------------- */
/* Blend models                                                                             */
/* ---------------------------------------------------------------------------------------- */

/*
 * The byte value a blend gives at the centre of column x, rounded: left + (right - left) *
 * (x + 0.5) / width, in integers. The short path first moves right by a turn so the two ends
 * are less than half a turn apart, and wraps the result back into 0 to 255.
 */
static uint32_t blended_value(int32_t left, int32_t right, uint32_t x, blend_path_t path) {
    const int32_t two_w = 2 * (int32_t)BLEND_W;
    int32_t num;

    if (path == PATH_SHORT && right - left > BYTE_TURN / 2) {
        right -= BYTE_TURN;
    } else if (path == PATH_SHORT && left - right > BYTE_TURN / 2) {
        right += BYTE_TURN;
    }
    num = left * two_w + (right - left) * (2 * (int32_t)x + 1) + (int32_t)BLEND_W;
    num += BYTE_TURN * two_w;
    return ((uint32_t)(num / two_w)) % (uint32_t)BYTE_TURN;
}

/* Whether level is between the table levels of the values next to value v. */
static bool level_near(word_byte_t byte, uint32_t v, uint32_t level) {
    int32_t d;
    uint32_t lo = 255u;
    uint32_t hi = 0u;

    for (d = -BLEND_SLACK; d <= BLEND_SLACK; d++) {
        const uint32_t n = (uint32_t)((int32_t)v + d + BYTE_TURN) % (uint32_t)BYTE_TURN;
        const uint32_t l = level_tab[byte][n];

        if (l < lo) {
            lo = l;
        }
        if (l > hi) {
            hi = l;
        }
    }
    return level >= lo && level <= hi;
}

/* Pixels of the quad that do not match the blend along path. */
static uint32_t blend_errors(blend_path_t path) {
    uint32_t err = 0u;
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < BLEND_H; y++) {
        for (x = 0u; x < BLEND_W; x++) {
            const uint32_t v = blended_value(left_now, right_now, x, path);

            if (!level_near(byte_now, v, level_at(x, y))) {
                err++;
            }
        }
    }
    return err;
}

/* Pixels of the quad whose level is exactly the table level of value v (no blend). */
static uint32_t flat_matches(uint32_t v) {
    const uint32_t want = level_tab[byte_now][v];
    uint32_t hits = 0u;
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < BLEND_H; y++) {
        for (x = 0u; x < BLEND_W; x++) {
            if (level_at(x, y) == want) {
                hits++;
            }
        }
    }
    return hits;
}

/* Print the level of the middle row every 32 columns and at the last, with the linear model. */
static void print_samples(const char *tag) {
    const uint32_t y = BLEND_H / 2u;
    uint32_t x;

    printf("  %s samples x:level/linear_v/table:", tag);
    for (x = 0u; x < BLEND_W; x += SAMPLE_STEP) {
        const uint32_t v = blended_value(left_now, right_now, x, PATH_LINEAR);

        printf(" %lu:%02lx/%lu/%02x", (unsigned long)x, (unsigned long)level_at(x, y),
               (unsigned long)v, level_tab[byte_now][v]);
    }
    x = BLEND_W - 1u;
    printf(" %lu:%02lx\n", (unsigned long)x, (unsigned long)level_at(x, y));
}

/* ---------------------------------------------------------------------------------------- */
/* 2 BLEND, 3 WRAP, 4 FLAT                                                                  */
/* ---------------------------------------------------------------------------------------- */

static void queue_blend(void) {
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    blend_quad(hdr_now, word_with(byte_now, (uint32_t)left_now),
               word_with(byte_now, (uint32_t)right_now));
    pvr_list_finish();
}

/*
 * Draw one blend of byte from left to right with header hdr and report it. linear_err and
 * short_err count pixels (of 4096) that miss the plain-byte blend and the short-way blend;
 * flat_left and flat_right count pixels that show the left or right value's level alone.
 */
static void run_blend(const char *tag, const char *shot, word_byte_t byte, int32_t left,
                      int32_t right, const pvr_poly_hdr_t *hdr) {
    if (!table_read[byte]) {
        return;
    }
    byte_now = byte;
    left_now = left;
    right_now = right;
    hdr_now = hdr;
    if (!run_scene(tag, queue_blend)) {
        return;
    }
    printf("%s: %s %ld..%ld linear_err=%lu short_err=%lu flat_left=%lu flat_right=%lu "
           "of %lu\n", tag, BYTE_NAMES[byte], (long)left, (long)right,
           (unsigned long)blend_errors(PATH_LINEAR), (unsigned long)blend_errors(PATH_SHORT),
           (unsigned long)flat_matches((uint32_t)left),
           (unsigned long)flat_matches((uint32_t)right), (unsigned long)BLEND_PX);
    print_samples(tag);
    SAVE_SHOT(tag, shot, queue_blend);
}

/*
 * 2: Gouraud blends of each byte. Interpolated per byte if linear_err is 0 (or a few pixels at
 * table steps) while flat_left and flat_right stay small. K1 and K3 go 0 to 255; Q goes 0 to
 * 128, half a turn, so both paths agree and only the blend itself is tested.
 */
static void run_2_blend(void) {
    run_blend("2 BLEND K1", "blend-k1", BYTE_K1, 0, 255, &hdr_gouraud);
    run_blend("2 BLEND K3", "blend-k3", BYTE_K3, 0, 255, &hdr_gouraud);
    run_blend("2 BLEND Q", "blend-q", BYTE_Q, 0, 128, &hdr_gouraud);
}

/*
 * 3: Q from 250 to 6. linear_err 0 means the chip blends Q as a plain byte, the long way
 * through 128 (the middle of the quad goes dark); short_err 0 means it goes the short way
 * through 0 (the quad stays bright). The two models differ over most of the quad.
 */
static void run_3_wrap(void) {
    run_blend("3 WRAP Q", "wrap-q", BYTE_Q, WRAP_Q_LEFT, WRAP_Q_RIGHT, &hdr_gouraud);
}

/*
 * 4: the K1 and Q blends with Gouraud shading off. Expected: no blend; each triangle shows one
 * vertex's value, so flat_left + flat_right is close to 4096, split along the diagonal.
 */
static void run_4_flat(void) {
    run_blend("4 FLAT K1", "flat-k1", BYTE_K1, 0, 255, &hdr_flat);
    run_blend("4 FLAT Q", "flat-q", BYTE_Q, 0, 128, &hdr_flat);
}

/* ---------------------------------------------------------------------------------------- */

/*
 * Run every check. The screen renders in 32-bit colour so read-backs are exact; the render
 * format is put back only after the chip is known to be idle.
 */
static void run_checks(void) {
    const uint32_t saved_cfg2 = PVR_GET(PVR_FB_CFG_2);

    if (sh4der_pvrx_wait_idle() != 0) {
        chip_fail("start");
        return;
    }
    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);
    load_texture();
    compile_bump_hdr(&hdr_gouraud, PVR_SHADE_GOURAUD);
    compile_bump_hdr(&hdr_flat, PVR_SHADE_FLAT);
    run_1_tables();
    run_2_blend();
    run_3_wrap();
    run_4_flat();
    if (sh4der_pvrx_wait_idle() == 0) {
        PVR_SET(PVR_FB_CFG_2, saved_cfg2);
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

int main(void) {
    pvr_init_params_t params = {
        .opb_sizes = { PVR_BINSIZE_32, PVR_BINSIZE_0, PVR_BINSIZE_0, PVR_BINSIZE_0,
                       PVR_BINSIZE_0 },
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

    vram_tex = pvr_mem_malloc(TEX_BYTES);
    if (vram_tex) {
        run_checks();
    } else {
        printf(PROBE_NAME ": VRAM alloc FAILED\n");
    }

    sh4der_pvrx_wait_idle();
    print_ta_errors();
    if (vram_tex) {
        pvr_mem_free(vram_tex);
    }
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    vid_set_mode(DM_640x480, PM_RGB565);
    printf(PROBE_NAME ": clean exit\n");
    return 0;
}
