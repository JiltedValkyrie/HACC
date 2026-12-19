/*
 * HACC Effect: retained bloom, replayed between frames with no scene of its own.
 *
 * File: include/hacc/effects/post/bloom_retained.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * A normal bloom needs its own render-to-texture scenes each frame. Each one waits for the
 * game's render to finish, so a game that builds frame N+1 while the chip draws frame N loses
 * that overlap. This bloom keeps its passes in video memory instead and replays them.
 *
 * At load time (hacc_bloomret_init) the passes are sent once through the tile accelerator into
 * a small private block of video memory placed anywhere in the texture pool. The renderer's
 * parameter base is the 1 MB boundary at or below the block. A test render of the first pass
 * at load checks that the renderer finds the parameters there. KallistiOS's tile accelerator
 * registers are set back afterwards. The first pass draws up to HACC_BLOOMRET_DISC_SLOTS
 * light discs; at load each slot is a quad over the whole pass, so every tile lists every slot.
 * Each later pass reads the pass before it.
 *
 * Each frame:
 * 1. The game sends its light discs with hacc_bloomret_set_discs. Only the discs' parameters
 *    are rewritten in video memory, by store queue. Unused slots get zero size.
 * 2. When the game's screen render finishes, the render-done handler here holds the event back
 *    from KallistiOS and renders the passes one after another, each started by the end of the
 *    one before (hacc_impulse_kick_async). KallistiOS cannot start its next render meanwhile,
 *    because it has not yet seen the render end.
 * 3. After the last pass the handler loads the render registers back and passes the held event
 *    on. KallistiOS then carries on as if the bloom had never run.
 * 4. The game adds the last finished bloom in its own translucent list with
 *    hacc_bloomret_composite. That bloom is one frame old.
 *
 * Safety: a vertical blank handler watches the running pass. When a pass has run longer than
 * HACC_BLOOMRET_WATCHDOG_US and the chip has not signalled its end, the renderer is reset, the
 * registers are loaded back, the held event is passed on, and the bloom stays off for the rest
 * of the run (hacc_bloomret_faults counts it; fault_us and fault_pass say what was seen).
 *
 * Limits: one instance. KallistiOS must run with a double-buffered vertex buffer (the default);
 * the handler must stay on top of the render-done chain from hacc_bloomret_start to
 * hacc_bloomret_stop, so install it after sh4der_pvrx_wait_hook(1) and stop it before
 * sh4der_pvrx_wait_hook(0). Each pass is at most 96 x 64 pixels.
 */

#ifndef HACC_EFFECTS_BLOOM_RETAINED_H
#define HACC_EFFECTS_BLOOM_RETAINED_H

#ifdef _arch_dreamcast

#include <kos.h>
#include <arch/timer.h>
#include <dc/asic.h>
#include <dc/sq.h>
#include <dc/vblank.h>
#include <stdbool.h>
#include <stdint.h>
#include "../../core/lib_compat.h"
#include "../../core/impulse.h"
#include "../../core/sq.h"

/* KallistiOS's own routine that loads its tile accelerator registers for its current set. */
void pvr_sync_reg_buffer(void);

#define HACC_BLOOMRET_MAX_PASSES     5u
#define HACC_BLOOMRET_DISC_SLOTS     52u

/* Each pass gets a band of the private tile grid: 3 tiles across and 2 tiles down. */
#define HACC_BLOOMRET_TILE           32u
#define HACC_BLOOMRET_TILES_X        3u
#define HACC_BLOOMRET_PASS_ROWS      2u
#define HACC_BLOOMRET_PASS_W_MAX     (HACC_BLOOMRET_TILES_X * HACC_BLOOMRET_TILE)
#define HACC_BLOOMRET_PASS_H_MAX     (HACC_BLOOMRET_PASS_ROWS * HACC_BLOOMRET_TILE)
#define HACC_BLOOMRET_TILES_Y        (HACC_BLOOMRET_MAX_PASSES * HACC_BLOOMRET_PASS_ROWS)
#define HACC_BLOOMRET_TILES          (HACC_BLOOMRET_TILES_X * HACC_BLOOMRET_TILES_Y)
#define HACC_BLOOMRET_PASS_TILES     (HACC_BLOOMRET_TILES_X * HACC_BLOOMRET_PASS_ROWS)

/* The private block, as offsets from its start in the 32-bit view of video memory. */
#define HACC_BLOOMRET_PARAM_ALIGN    0x100000u
#define HACC_BLOOMRET_PARAM_BYTES    12288u
#define HACC_BLOOMRET_BG_SLOT        64u
#define HACC_BLOOMRET_BG_OFF         (HACC_BLOOMRET_PARAM_BYTES - HACC_BLOOMRET_BG_SLOT)
#define HACC_BLOOMRET_VTX_END        (HACC_BLOOMRET_BG_OFF - HACC_BLOOMRET_BG_SLOT)
#define HACC_BLOOMRET_BIN_WORDS      32u
#define HACC_BLOOMRET_BIN_BYTES      (HACC_BLOOMRET_BIN_WORDS * 4u)
#define HACC_BLOOMRET_OPB_OFF        HACC_BLOOMRET_PARAM_BYTES
#define HACC_BLOOMRET_OPB_BYTES      (HACC_BLOOMRET_TILES * HACC_BLOOMRET_BIN_BYTES)
#define HACC_BLOOMRET_OPB_OVERFLOW   3u
#define HACC_BLOOMRET_OPB_END_OFF    (HACC_BLOOMRET_OPB_OFF + \
                                      HACC_BLOOMRET_OPB_BYTES * (1u + HACC_BLOOMRET_OPB_OVERFLOW))
#define HACC_BLOOMRET_TM_HEADER      0x48u
#define HACC_BLOOMRET_TM_WORDS       6u
#define HACC_BLOOMRET_TM_STEP        256u
#define HACC_BLOOMRET_TM_OFF         HACC_BLOOMRET_OPB_END_OFF
#define HACC_BLOOMRET_BLOCK_BYTES    (HACC_BLOOMRET_TM_OFF + \
                                      HACC_BLOOMRET_MAX_PASSES * HACC_BLOOMRET_TM_STEP)

/* Tile matrix words, as KallistiOS and SH4DER-PVR's band engine write them. */
#define HACC_BLOOMRET_TM_DUMMY       0x10000000u
#define HACC_BLOOMRET_TM_EMPTY       0x80000000u
#define HACC_BLOOMRET_TM_LAST        0x80000000u
#define HACC_BLOOMRET_TM_PRESORT     (1u << 29)
#define HACC_BLOOMRET_TM_LIST_TR     3u

/* Tile accelerator set-up: only the translucent list, 32-word blocks, growing up. */
#define HACC_BLOOMRET_ALLOC_TR32     (3u << 8)
#define HACC_BLOOMRET_OL_LIMIT_FAR   (0x800000u - 4u)
#define HACC_BLOOMRET_BLANK_HDR      0x80840012u
#define HACC_BLOOMRET_SQ_WORDS       8u
#define HACC_BLOOMRET_SQ_BYTES       32u

/* Background plane: the same polygon words KallistiOS and the band engine use. */
#define HACC_BLOOMRET_BG_ISP         0x90800000u
#define HACC_BLOOMRET_BG_TSP         0x20800440u
#define HACC_BLOOMRET_BG_SKIP1       0x01000000u
#define HACC_BLOOMRET_BG_VERTEX_Z    1.1920929e-07f
#define HACC_BLOOMRET_BG_PLANE_Z     0.0001f

/* The capture's light disc slots carry a colour that marks slot and corner in the parameters. */
#define HACC_BLOOMRET_MARK_BASE      0x5a0000a5u
#define HACC_BLOOMRET_MARK_SHIFT     8u
#define HACC_BLOOMRET_CORNERS        4u
#define HACC_BLOOMRET_VTX_BYTES      16u
#define HACC_BLOOMRET_VTX_X_WORD     0u
#define HACC_BLOOMRET_VTX_Y_WORD     1u
#define HACC_BLOOMRET_VTX_Z_WORD     2u
#define HACC_BLOOMRET_VTX_C_WORD     3u
#define HACC_BLOOMRET_HDR_WORDS_MAX  8u
#define HACC_BLOOMRET_CAPTURE_Z      1.0f

/* Time limits. */
#define HACC_BLOOMRET_WATCHDOG_US    3000u
#define HACC_BLOOMRET_CAPTURE_US     100000u
#define HACC_BLOOMRET_STOP_US        50000u
#define HACC_BLOOMRET_STRAY_US       1000u

/* One pass. Pass 0 draws the light discs with hdr (untextured, translucent). Every later pass
   draws one quad with hdr (textured, reading the pass before) from texture coordinates
   (0, 0) to (u1, v1). tex is an RGB565 non-twiddled texture tex_stride_px wide. */
typedef struct hacc_bloomret_pass {
    pvr_ptr_t tex;
    uint32_t tex_stride_px;
    uint32_t tex_h;
    uint32_t w;
    uint32_t h;
    const pvr_poly_hdr_t *hdr;
    float u1;
    float v1;
} hacc_bloomret_pass_t;

/* One light disc in pass 0's pixels: centre, half size and colour. */
typedef struct hacc_bloomret_disc {
    float x;
    float y;
    float radius;
    uint32_t argb;
} hacc_bloomret_disc_t;

/* Where the disc slots lie in the captured parameters, found at load time. */
typedef struct hacc_bloomret_disc_layout {
    uint32_t first;
    uint32_t stride;
    uint32_t hdr_words;
    uint32_t hdr[HACC_BLOOMRET_HDR_WORDS_MAX];
    uint32_t z_bits;
    uint32_t span_lo;
    uint32_t span_hi;
    uint32_t lead[HACC_BLOOMRET_SQ_WORDS];
    uint32_t lead_words;
    uint32_t tail[HACC_BLOOMRET_SQ_WORDS];
    uint32_t tail_words;
} hacc_bloomret_disc_layout_t;

/* Why init failed: the step, and up to three values behind it (hacc_bloomret_diag_t). */
typedef enum hacc_bloomret_fail {
    HACC_BLOOMRET_OK = 0,
    HACC_BLOOMRET_FAIL_ARGS,          /* a: passes, b: pass, c: its width or height */
    HACC_BLOOMRET_FAIL_POOL_PROBE,    /* not used */
    HACC_BLOOMRET_FAIL_POOL_FIT,      /* not used */
    HACC_BLOOMRET_FAIL_POOL_ALLOC,    /* a: bytes asked for */
    HACC_BLOOMRET_FAIL_POOL_PLACE,    /* a: pool offset, b: block offset, c: bytes */
    HACC_BLOOMRET_FAIL_KICK_ADDR,     /* a: pass, b: texture offset, c: rows before it in bytes */
    HACC_BLOOMRET_FAIL_TA_TIMEOUT,    /* a: vertex position, b: list position (words), c: us */
    HACC_BLOOMRET_FAIL_VTX_RANGE,     /* a: bytes used, b: limit */
    HACC_BLOOMRET_FAIL_MARK_DUP,      /* a: slot, b: offset of the fifth marker */
    HACC_BLOOMRET_FAIL_MARK_COUNT,    /* a: slot, b: markers found */
    HACC_BLOOMRET_FAIL_MARK_STRIDE,   /* a: slot 0 offset, b: slot 1 offset */
    HACC_BLOOMRET_FAIL_MARK_HDR,      /* a: header words, b: first vertex offset */
    HACC_BLOOMRET_FAIL_MARK_SLOT,     /* a: slot, b: offset, c: word read; expect: wanted */
    HACC_BLOOMRET_FAIL_VERIFY_TIMEOUT, /* a: us waited */
    HACC_BLOOMRET_FAIL_VERIFY_BLACK   /* a: texel read at the target's centre */
} hacc_bloomret_fail_t;

/* The tile accelerator's registers at one moment. */
typedef struct hacc_bloomret_ta_regs {
    uint32_t opb_start;
    uint32_t vtx_start;
    uint32_t vtx_end;
    uint32_t vtx_pos;
    uint32_t isp_base;
    uint32_t opb_pos;
    uint32_t opb_end;
} hacc_bloomret_ta_regs_t;

#define HACC_BLOOMRET_DUMP_WORDS     64u

/* What init saw, for a program to print when it fails. */
typedef struct hacc_bloomret_diag {
    hacc_bloomret_fail_t fail;
    uint32_t a;
    uint32_t b;
    uint32_t c;
    uint32_t expect;
    hacc_bloomret_ta_regs_t ta_before;
    hacc_bloomret_ta_regs_t ta_listed;
    hacc_bloomret_ta_regs_t ta_after;
    uint32_t dump[HACC_BLOOMRET_DUMP_WORDS];
    uint32_t dump_words;
} hacc_bloomret_diag_t;

/* What the replay is doing. */
typedef enum hacc_bloomret_state {
    HACC_BLOOMRET_IDLE = 0,
    HACC_BLOOMRET_RUNNING
} hacc_bloomret_state_t;

/* State of the retained bloom. */
typedef struct hacc_bloomret {
    hacc_bloomret_pass_t pass[HACC_BLOOMRET_MAX_PASSES];
    uint32_t passes;
    bool presort;
    pvr_ptr_t pool_block;
    uint32_t base;
    uint32_t param_base;
    hacc_impulse_kick_regs_t kick[HACC_BLOOMRET_MAX_PASSES];
    hacc_bloomret_disc_layout_t discs;
    hacc_impulse_kick_regs_t saved;
    asic_evt_handler_entry_t prev_rd;
    int vbl_handle;
    bool started;
    bool ready;
    volatile bool enabled;
    volatile hacc_bloomret_state_t state;
    volatile uint32_t at_pass;
    volatile uint32_t replays;
    volatile uint32_t faults;
    volatile uint64_t pass_t0;
    volatile uint32_t fault_us;
    volatile uint32_t fault_pass;
    volatile uint64_t stray_until;
    volatile uint32_t capture_done;
    volatile uint32_t capture_vtx_pos;
    hacc_bloomret_diag_t diag;
} hacc_bloomret_t;

/* Note why init failed and return false. */
static inline bool hacc_bloomret_fail_(hacc_bloomret_t *fx, hacc_bloomret_fail_t why,
                                       uint32_t a, uint32_t b, uint32_t c) {
    fx->diag.fail = why;
    fx->diag.a = a;
    fx->diag.b = b;
    fx->diag.c = c;
    return false;
}

/* Read the tile accelerator's registers. */
static inline void hacc_bloomret_read_ta_(hacc_bloomret_ta_regs_t *r) {
    r->opb_start = PVR_GET(PVR_TA_OPB_START);
    r->vtx_start = PVR_GET(PVR_TA_VERTBUF_START);
    r->vtx_end = PVR_GET(PVR_TA_VERTBUF_END);
    r->vtx_pos = PVR_GET(PVR_TA_VERTBUF_POS);
    r->isp_base = PVR_GET(PVR_ISP_VERTBUF_ADDR);
    r->opb_pos = PVR_GET(PVR_TA_OPB_POS) << 2;
    r->opb_end = PVR_GET(PVR_TA_OPB_END);
}

/* A word of video memory, by its offset in the 32-bit view. */
static inline volatile uint32_t *hacc_bloomret_vram32_(uint32_t off) {
    return (volatile uint32_t *)(uintptr_t)(PVR_RAM_BASE + off);
}

/* The marker colour of disc slot s, corner c. */
static inline uint32_t hacc_bloomret_mark_(uint32_t s, uint32_t c) {
    const uint32_t id = s * HACC_BLOOMRET_CORNERS + c;

    return HACC_BLOOMRET_MARK_BASE | (id << HACC_BLOOMRET_MARK_SHIFT);
}

/* Pass p's first pixel row in the private tile grid. */
static inline uint32_t hacc_bloomret_pass_y0_(uint32_t p) {
    return p * HACC_BLOOMRET_PASS_H_MAX;
}

/* Whole tiles needed to cover n pixels. */
static inline uint32_t hacc_bloomret_tiles_for_(uint32_t n) {
    return (n + HACC_BLOOMRET_TILE - 1u) / HACC_BLOOMRET_TILE;
}

/* ---- the private block ---- */

/*
 * Reserve the private block anywhere in the texture pool. A block of b bytes in the first bank's
 * 32-bit view covers 2 b bytes of the 64-bit pool, so the pool block is twice the size, plus
 * room to put the start on 32 bytes. The renderer's parameter base is the 1 MB boundary at or
 * below the block (param_base); each parameter then sits less than 1 MB + 40 KB above it.
 */
static inline bool hacc_bloomret_reserve_(hacc_bloomret_t *fx) {
    const uint32_t bytes = 2u * HACC_BLOOMRET_BLOCK_BYTES + 2u * HACC_BLOOMRET_SQ_BYTES;
    uint32_t at;
    uint32_t block;

    fx->pool_block = pvr_mem_malloc(bytes);
    if (!fx->pool_block) {
        return hacc_bloomret_fail_(fx, HACC_BLOOMRET_FAIL_POOL_ALLOC, bytes, 0u, 0u);
    }
    at = (uint32_t)((uintptr_t)fx->pool_block - PVR_RAM_INT_BASE);
    block = ((at + 1u) / 2u + HACC_BLOOMRET_SQ_BYTES - 1u) & ~(HACC_BLOOMRET_SQ_BYTES - 1u);
    if (2u * (block + HACC_BLOOMRET_BLOCK_BYTES) > at + bytes) {
        pvr_mem_free(fx->pool_block);
        fx->pool_block = NULL;
        return hacc_bloomret_fail_(fx, HACC_BLOOMRET_FAIL_POOL_PLACE, at, block, bytes);
    }
    fx->base = block;
    fx->param_base = block & ~(HACC_BLOOMRET_PARAM_ALIGN - 1u);
    return true;
}

/* One vertex of the background polygon. */
static inline void hacc_bloomret_bg_vertex_(volatile uint32_t *w, float x, float y) {
    w[0] = hacc_float_bits(x);
    w[1] = hacc_float_bits(y);
    w[2] = hacc_float_bits(HACC_BLOOMRET_BG_VERTEX_Z);
    w[3] = 0u;
}

/* The black background polygon every pass shares, over the whole private grid. */
static inline void hacc_bloomret_write_bg_(const hacc_bloomret_t *fx) {
    volatile uint32_t *w = hacc_bloomret_vram32_(fx->base + HACC_BLOOMRET_BG_OFF);
    const float right = (float)(HACC_BLOOMRET_TILES_X * HACC_BLOOMRET_TILE);
    const float bottom = (float)(HACC_BLOOMRET_TILES_Y * HACC_BLOOMRET_TILE);

    w[0] = HACC_BLOOMRET_BG_ISP;
    w[1] = HACC_BLOOMRET_BG_TSP;
    w[2] = 0u;
    hacc_bloomret_bg_vertex_(&w[3], 0.0f, bottom);
    hacc_bloomret_bg_vertex_(&w[7], 0.0f, 0.0f);
    hacc_bloomret_bg_vertex_(&w[11], right, bottom);
}

/* Address of pass p's tile matrix (its first entry, after the zero header). */
static inline uint32_t hacc_bloomret_tm_addr_(const hacc_bloomret_t *fx, uint32_t p) {
    return fx->base + HACC_BLOOMRET_TM_OFF + p * HACC_BLOOMRET_TM_STEP + HACC_BLOOMRET_TM_HEADER;
}

/* Write one tile matrix entry: a control word, then the five list pointers. */
static inline void hacc_bloomret_tm_entry_(volatile uint32_t *w, uint32_t ctrl, uint32_t tr) {
    uint32_t i;

    w[0] = ctrl;
    for (i = 1u; i < HACC_BLOOMRET_TM_WORDS; i++) {
        w[i] = HACC_BLOOMRET_TM_EMPTY;
    }
    w[HACC_BLOOMRET_TM_LIST_TR] = tr;
}

/* Pass p's tile matrix: the entry ahead of the first tile, then the pass's own tiles only. */
static inline void hacc_bloomret_write_tm_(const hacc_bloomret_t *fx, uint32_t p) {
    const uint32_t tm = hacc_bloomret_tm_addr_(fx, p);
    const uint32_t cols = hacc_bloomret_tiles_for_(fx->pass[p].w);
    const uint32_t rows = hacc_bloomret_tiles_for_(fx->pass[p].h);
    const uint32_t presort = fx->presort ? HACC_BLOOMRET_TM_PRESORT : 0u;
    volatile uint32_t *head = hacc_bloomret_vram32_(tm - HACC_BLOOMRET_TM_HEADER);
    volatile uint32_t *w = hacc_bloomret_vram32_(tm);
    uint32_t i;
    uint32_t ty;
    uint32_t tx;

    for (i = 0u; i < HACC_BLOOMRET_TM_HEADER / 4u; i++) {
        head[i] = 0u;
    }
    hacc_bloomret_tm_entry_(w, HACC_BLOOMRET_TM_DUMMY, HACC_BLOOMRET_TM_EMPTY);
    w += HACC_BLOOMRET_TM_WORDS;
    for (ty = 0u; ty < rows; ty++) {
        for (tx = 0u; tx < cols; tx++) {
            const uint32_t y = p * HACC_BLOOMRET_PASS_ROWS + ty;
            const uint32_t tn = y * HACC_BLOOMRET_TILES_X + tx;
            const uint32_t bin = fx->base + HACC_BLOOMRET_OPB_OFF + tn * HACC_BLOOMRET_BIN_BYTES;
            const bool last = (ty + 1u == rows) && (tx + 1u == cols);
            uint32_t ctrl = presort | (y << 8) | (tx << 2);

            if (last) {
                ctrl |= HACC_BLOOMRET_TM_LAST;
            }
            hacc_bloomret_tm_entry_(w, ctrl, bin);
            w += HACC_BLOOMRET_TM_WORDS;
        }
    }
}

/* The render registers of pass p. False when its target cannot be addressed. */
static inline bool hacc_bloomret_build_kick_(hacc_bloomret_t *fx, uint32_t p) {
    const hacc_bloomret_pass_t *ps = &fx->pass[p];
    const uint32_t y0 = hacc_bloomret_pass_y0_(p);
    const uint32_t row_bytes = ps->tex_stride_px * HACC_IMPULSE_BYTES_PER_PX;
    const uint32_t tex64 = (uint32_t)((uintptr_t)ps->tex - PVR_RAM_INT_BASE);
    hacc_impulse_kick_regs_t *k = &fx->kick[p];

    /* The grid puts the pass at row y0, so its target address starts y0 rows before it. */
    if (tex64 < y0 * row_bytes) {
        return hacc_bloomret_fail_(fx, HACC_BLOOMRET_FAIL_KICK_ADDR, p, tex64, y0 * row_bytes);
    }
    k->tile_matrix = hacc_bloomret_tm_addr_(fx, p);
    k->param_base = fx->param_base;
    k->render_addr = (tex64 - y0 * row_bytes) | HACC_IMPULSE_RENDER_ADDR_TEX;
    k->render_addr2 = k->render_addr;
    k->render_mod = hacc_impulse_rtt_modulo_565(ps->tex_stride_px);
    k->pclip_x = (ps->w - 1u) << 16;
    k->pclip_y = ((y0 + ps->h - 1u) << 16) | y0;
    k->fb_cfg2 = HACC_IMPULSE_CFG2_565;
    k->bg_cfg = HACC_BLOOMRET_BG_SKIP1 |
                ((fx->base + HACC_BLOOMRET_BG_OFF - fx->param_base) << 1);
    k->bg_z = hacc_float_bits(HACC_BLOOMRET_BG_PLANE_Z);
    return true;
}

/* ---- capture through the tile accelerator ---- */

/* The capture's list is in: note how far the parameters reach. */
static void hacc_bloomret_capture_evt_(uint32_t code, void *data) {
    hacc_bloomret_t *fx = (hacc_bloomret_t *)data;

    (void)code;
    fx->capture_vtx_pos = PVR_GET(PVR_TA_VERTBUF_POS);
    hacc_bloomret_read_ta_(&fx->diag.ta_listed);
    fx->capture_done = 1u;
}

/* Point the tile accelerator at the private block, in the band engine's register order. */
static inline void hacc_bloomret_ta_start_(const hacc_bloomret_t *fx) {
    const uint32_t opb = fx->base + HACC_BLOOMRET_OPB_OFF;
    const uint32_t tiles = ((HACC_BLOOMRET_TILES_Y - 1u) << 16) | (HACC_BLOOMRET_TILES_X - 1u);

    PVR_SET(PVR_TA_OPB_END, HACC_BLOOMRET_OL_LIMIT_FAR);
    PVR_SET(PVR_TA_OPB_START, opb);
    PVR_SET(PVR_TA_OPB_INIT, opb + HACC_BLOOMRET_OPB_BYTES);
    PVR_SET(PVR_TA_VERTBUF_START, fx->base);
    PVR_SET(PVR_TA_VERTBUF_END, fx->base + HACC_BLOOMRET_VTX_END);
    PVR_SET(PVR_TILEMAT_CFG, tiles);
    PVR_SET(PVR_OPB_CFG, HACC_BLOOMRET_ALLOC_TR32);
    PVR_SET(PVR_TA_INIT, PVR_TA_INIT_GO);
    (void)PVR_GET(PVR_TA_INIT);
    PVR_SET(PVR_TA_OPB_END, fx->base + HACC_BLOOMRET_OPB_END_OFF);
}

/* One 32-byte record of a first word and seven zeros, out through the store queue. */
static inline uint32_t hacc_bloomret_sq_record_(uint32_t sq, uint32_t w0) {
    volatile uint32_t *d;
    uint32_t i;

    sq ^= HACC_BLOOMRET_SQ_BYTES;
    d = (volatile uint32_t *)(uintptr_t)sq;
    d[0] = w0;
    for (i = 1u; i < HACC_BLOOMRET_SQ_WORDS; i++) {
        d[i] = 0u;
    }
    pvr_dr_commit((void *)(uintptr_t)sq);
    return sq;
}

/* Send every pass's geometry, each at its own band of the private grid. */
static inline void hacc_bloomret_send_capture_(const hacc_bloomret_t *fx) {
    const hacc_bloomret_pass_t *p0 = &fx->pass[0];
    const float w0 = (float)p0->w;
    const float h0 = (float)p0->h;
    const float z = HACC_BLOOMRET_CAPTURE_Z;
    uint32_t s;
    uint32_t p;
    uint32_t sq;

    for (s = 0u; s < HACC_BLOOMRET_DISC_SLOTS; s++) {
        sq = sh4der_sqsend_begin();
        sq = sh4der_sqsend_hdr(sq, p0->hdr);
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, 0.0f, 0.0f, z, 0.0f, 0.0f,
                               hacc_bloomret_mark_(s, 0u));
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, w0, 0.0f, z, 0.0f, 0.0f,
                               hacc_bloomret_mark_(s, 1u));
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, 0.0f, h0, z, 0.0f, 0.0f,
                               hacc_bloomret_mark_(s, 2u));
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, w0, h0, z, 0.0f, 0.0f,
                               hacc_bloomret_mark_(s, 3u));
        sh4der_sqsend_end(sq);
    }
    for (p = 1u; p < fx->passes; p++) {
        const hacc_bloomret_pass_t *ps = &fx->pass[p];
        const float y0 = (float)hacc_bloomret_pass_y0_(p);

        hacc_sq_rect(ps->hdr, 0.0f, y0, (float)ps->w, y0 + (float)ps->h, z,
                     0.0f, 0.0f, ps->u1, ps->v1, 0xffffffffu, 0xffffffffu);
    }
    sq = sh4der_sqsend_begin();
    sq = hacc_bloomret_sq_record_(sq, ((uint32_t)PVR_LIST_TR_POLY << 24) |
                                      HACC_BLOOMRET_BLANK_HDR);
    sq = hacc_bloomret_sq_record_(sq, 0u);
    sh4der_sqsend_end(sq);
}

/* Wait, bounded, for the capture's list-done event. True when it came. */
static inline bool hacc_bloomret_wait_capture_(const hacc_bloomret_t *fx) {
    const uint64_t t0 = timer_us_gettime64();

    while (!fx->capture_done) {
        if (timer_us_gettime64() - t0 >= HACC_BLOOMRET_CAPTURE_US) {
            return false;
        }
    }
    return true;
}

/* Keep the first words of the captured parameters, so a failed check can show the layout. */
static inline void hacc_bloomret_dump_(hacc_bloomret_t *fx) {
    uint32_t i;

    for (i = 0u; i < HACC_BLOOMRET_DUMP_WORDS; i++) {
        fx->diag.dump[i] = *hacc_bloomret_vram32_(fx->base + i * 4u);
    }
    fx->diag.dump_words = HACC_BLOOMRET_DUMP_WORDS;
}

/*
 * Send the passes through the tile accelerator into the private block, then give the tile
 * accelerator back to KallistiOS. KallistiOS must be idle: call before the game loop, after
 * waiting for any render. True when the list arrived within the time limit.
 */
static inline bool hacc_bloomret_capture_(hacc_bloomret_t *fx) {
    asic_evt_handler_entry_t prev;
    const uint32_t old_dr = pvr_dr_addr;
    bool ok;

    fx->capture_done = 0u;
    hacc_bloomret_read_ta_(&fx->diag.ta_before);
    prev = asic_evt_set_handler(ASIC_EVT_PVR_TRANSDONE, hacc_bloomret_capture_evt_, fx);
    hacc_bloomret_ta_start_(fx);
    pvr_dr_addr = (uint32_t)(uintptr_t)sq_lock((void *)PVR_TA_INPUT);
    hacc_bloomret_send_capture_(fx);
    sq_unlock();
    pvr_dr_addr = old_dr;
    ok = hacc_bloomret_wait_capture_(fx);
    if (!ok) {
        hacc_bloomret_fail_(fx, HACC_BLOOMRET_FAIL_TA_TIMEOUT, PVR_GET(PVR_TA_VERTBUF_POS),
                            PVR_GET(PVR_TA_OPB_POS), HACC_BLOOMRET_CAPTURE_US);
        PVR_SET(PVR_RESET, PVR_RESET_TA);
        PVR_SET(PVR_RESET, PVR_RESET_NONE);
    }
    asic_evt_set_handler(ASIC_EVT_PVR_TRANSDONE, prev.hdl, prev.data);
    pvr_sync_reg_buffer();
    hacc_bloomret_read_ta_(&fx->diag.ta_after);
    hacc_bloomret_dump_(fx);
    return ok;
}

/* ---- finding the disc slots in the captured parameters ---- */

/* Note the positions of every marker word. False when a slot shows more than four. */
static inline bool hacc_bloomret_scan_marks_(hacc_bloomret_t *fx, uint32_t used,
                                             uint32_t pos[][HACC_BLOOMRET_CORNERS],
                                             uint32_t count[]) {
    uint32_t off;
    uint32_t s;

    for (s = 0u; s < HACC_BLOOMRET_DISC_SLOTS; s++) {
        count[s] = 0u;
    }
    for (off = 0u; off + 4u <= used; off += 4u) {
        const uint32_t w = *hacc_bloomret_vram32_(fx->base + off);
        const uint32_t id = (w >> HACC_BLOOMRET_MARK_SHIFT) & 0xffu;
        const uint32_t slot = id / HACC_BLOOMRET_CORNERS;

        if (slot >= HACC_BLOOMRET_DISC_SLOTS || w != hacc_bloomret_mark_(slot, id & 3u)) {
            continue;
        }
        if (count[slot] >= HACC_BLOOMRET_CORNERS) {
            return hacc_bloomret_fail_(fx, HACC_BLOOMRET_FAIL_MARK_DUP, slot, off, 0u);
        }
        pos[slot][count[slot]] = off;
        count[slot]++;
    }
    return true;
}

/* True when the word at offset off holds expect; otherwise notes slot s's failure. */
static inline bool hacc_bloomret_word_is_(hacc_bloomret_t *fx, uint32_t s, uint32_t off,
                                          uint32_t expect) {
    const uint32_t got = *hacc_bloomret_vram32_(fx->base + off);

    if (got == expect) {
        return true;
    }
    fx->diag.expect = expect;
    return hacc_bloomret_fail_(fx, HACC_BLOOMRET_FAIL_MARK_SLOT, s, off, got);
}

/* True when slot s's four vertices sit where the layout says, with the capture's corners. */
static inline bool hacc_bloomret_slot_ok_(hacc_bloomret_t *fx,
                                          const hacc_bloomret_disc_layout_t *d, uint32_t s,
                                          const uint32_t pos[]) {
    const uint32_t xs[HACC_BLOOMRET_CORNERS] = { 0u, 1u, 0u, 1u };
    const uint32_t ys[HACC_BLOOMRET_CORNERS] = { 0u, 0u, 1u, 1u };
    const uint32_t w_bits = hacc_float_bits((float)fx->pass[0].w);
    const uint32_t h_bits = hacc_float_bits((float)fx->pass[0].h);
    const uint32_t rec = d->first + s * d->stride;
    uint32_t c;
    uint32_t i;

    for (c = 0u; c < HACC_BLOOMRET_CORNERS; c++) {
        const uint32_t expect = rec + d->hdr_words * 4u + c * HACC_BLOOMRET_VTX_BYTES +
                                HACC_BLOOMRET_VTX_C_WORD * 4u;
        const uint32_t xb = xs[c] ? w_bits : 0u;
        const uint32_t yb = ys[c] ? h_bits : 0u;
        const uint32_t vtx = expect - HACC_BLOOMRET_VTX_C_WORD * 4u;

        if (pos[c] != expect) {
            fx->diag.expect = expect;
            return hacc_bloomret_fail_(fx, HACC_BLOOMRET_FAIL_MARK_SLOT, s, pos[c],
                                       hacc_bloomret_mark_(s, c));
        }
        if (!hacc_bloomret_word_is_(fx, s, vtx + HACC_BLOOMRET_VTX_X_WORD * 4u, xb) ||
            !hacc_bloomret_word_is_(fx, s, vtx + HACC_BLOOMRET_VTX_Y_WORD * 4u, yb) ||
            !hacc_bloomret_word_is_(fx, s, vtx + HACC_BLOOMRET_VTX_Z_WORD * 4u, d->z_bits)) {
            return false;
        }
    }
    for (i = 0u; i < d->hdr_words; i++) {
        if (!hacc_bloomret_word_is_(fx, s, rec + i * 4u, d->hdr[i])) {
            return false;
        }
    }
    return true;
}

/* Read the words around the disc span that the store queue rewrites but must keep. */
static inline void hacc_bloomret_read_edges_(const hacc_bloomret_t *fx,
                                             hacc_bloomret_disc_layout_t *d) {
    const uint32_t end = d->first + HACC_BLOOMRET_DISC_SLOTS * d->stride;
    uint32_t i;

    d->span_lo = d->first & ~(HACC_BLOOMRET_SQ_BYTES - 1u);
    d->span_hi = (end + HACC_BLOOMRET_SQ_BYTES - 1u) & ~(HACC_BLOOMRET_SQ_BYTES - 1u);
    d->lead_words = (d->first - d->span_lo) / 4u;
    d->tail_words = (d->span_hi - end) / 4u;
    for (i = 0u; i < d->lead_words; i++) {
        d->lead[i] = *hacc_bloomret_vram32_(fx->base + d->span_lo + i * 4u);
    }
    for (i = 0u; i < d->tail_words; i++) {
        d->tail[i] = *hacc_bloomret_vram32_(fx->base + end + i * 4u);
    }
}

/*
 * Find the disc slots in the captured parameters by their marker colours. Each slot must show
 * one header and four 16-byte vertices (x, y, z, colour), every slot the same size, one after
 * another. Anything else returns false and the bloom stays off: nothing is guessed.
 */
static inline bool hacc_bloomret_find_discs_(hacc_bloomret_t *fx, uint32_t used) {
    static uint32_t pos[HACC_BLOOMRET_DISC_SLOTS][HACC_BLOOMRET_CORNERS];
    static uint32_t count[HACC_BLOOMRET_DISC_SLOTS];
    hacc_bloomret_disc_layout_t *d = &fx->discs;
    uint32_t vtx0;
    uint32_t s;
    uint32_t i;

    if (!hacc_bloomret_scan_marks_(fx, used, pos, count)) {
        return false;
    }
    for (s = 0u; s < HACC_BLOOMRET_DISC_SLOTS; s++) {
        if (count[s] != HACC_BLOOMRET_CORNERS) {
            return hacc_bloomret_fail_(fx, HACC_BLOOMRET_FAIL_MARK_COUNT, s, count[s], 0u);
        }
    }
    vtx0 = pos[0][0] - HACC_BLOOMRET_VTX_C_WORD * 4u;
    d->stride = pos[1][0] - pos[0][0];
    if (pos[1][0] <= pos[0][0] ||
        d->stride < HACC_BLOOMRET_CORNERS * HACC_BLOOMRET_VTX_BYTES) {
        return hacc_bloomret_fail_(fx, HACC_BLOOMRET_FAIL_MARK_STRIDE, pos[0][0], pos[1][0], 0u);
    }
    d->hdr_words = (d->stride - HACC_BLOOMRET_CORNERS * HACC_BLOOMRET_VTX_BYTES) / 4u;
    if (d->hdr_words > HACC_BLOOMRET_HDR_WORDS_MAX || vtx0 < d->hdr_words * 4u) {
        return hacc_bloomret_fail_(fx, HACC_BLOOMRET_FAIL_MARK_HDR, d->hdr_words, vtx0, 0u);
    }
    d->first = vtx0 - d->hdr_words * 4u;
    d->z_bits = hacc_float_bits(HACC_BLOOMRET_CAPTURE_Z);
    for (i = 0u; i < d->hdr_words; i++) {
        d->hdr[i] = *hacc_bloomret_vram32_(fx->base + d->first + i * 4u);
    }
    for (s = 0u; s < HACC_BLOOMRET_DISC_SLOTS; s++) {
        if (!hacc_bloomret_slot_ok_(fx, d, s, pos[s])) {
            return false;
        }
    }
    hacc_bloomret_read_edges_(fx, d);
    return true;
}

/* ---- the replay, in the render-done handler ---- */

/* Pass the held render-done on to the handlers below (SH4DER-PVR's count, then KallistiOS). */
static inline void hacc_bloomret_release_(hacc_bloomret_t *fx, uint32_t code) {
    hacc_impulse_regs_load(&fx->saved);
    fx->state = HACC_BLOOMRET_IDLE;
    if (fx->prev_rd.hdl) {
        fx->prev_rd.hdl(code, fx->prev_rd.data);
    }
}

/* Stop the replay for good: count the fault, switch the bloom off, give the event back. */
static inline void hacc_bloomret_fault_(hacc_bloomret_t *fx, bool reset_renderer) {
    if (reset_renderer) {
        PVR_SET(PVR_RESET, PVR_RESET_ISPTSP);
        PVR_SET(PVR_RESET, PVR_RESET_NONE);
    }
    fx->enabled = false;
    fx->faults++;
    if (reset_renderer) {
        fx->stray_until = timer_us_gettime64() + HACC_BLOOMRET_STRAY_US;
    }
    hacc_bloomret_release_(fx, ASIC_EVT_PVR_RENDERDONE_TSP);
}

/* Time since the running pass was started, in microseconds. */
static inline uint64_t hacc_bloomret_elapsed_(const hacc_bloomret_t *fx) {
    return timer_us_gettime64() - fx->pass_t0;
}

/* Start pass p and note when. */
static inline void hacc_bloomret_kick_pass_(hacc_bloomret_t *fx, uint32_t p) {
    fx->at_pass = p;
    fx->pass_t0 = timer_us_gettime64();
    hacc_impulse_kick_async(&fx->kick[p]);
}

/* True when the chip has signalled a render-done that has not been handled yet. */
static inline bool hacc_bloomret_done_pending_(void) {
    const uint32_t bit = 1u << (ASIC_EVT_PVR_RENDERDONE_TSP & 0xffu);

    return (*(volatile uint32_t *)ASIC_ACK_A & bit) != 0u;
}

/*
 * One pass ended: start the next, or finish and give the event back. A pass that ended is not
 * a fault however late its event comes: interrupts held off elsewhere (a debug print, for one)
 * only delay the event.
 */
static inline void hacc_bloomret_pass_done_(hacc_bloomret_t *fx, uint32_t code) {
    const uint32_t next = fx->at_pass + 1u;

    if (next < fx->passes) {
        hacc_bloomret_kick_pass_(fx, next);
        return;
    }
    fx->replays++;
    hacc_bloomret_release_(fx, code);
}

/* True when a render-done event is the game's screen render and the bloom should replay. */
static inline bool hacc_bloomret_should_hold_(const hacc_bloomret_t *fx) {
    if (!fx->enabled) {
        return false;
    }
    return (PVR_GET(PVR_RENDER_ADDR) & HACC_IMPULSE_RENDER_ADDR_TEX) == 0u;
}

/* The render-done handler on top of the chain. */
static void hacc_bloomret_rd_evt_(uint32_t code, void *data) {
    hacc_bloomret_t *fx = (hacc_bloomret_t *)data;

    if (fx->state == HACC_BLOOMRET_RUNNING) {
        hacc_bloomret_pass_done_(fx, code);
        return;
    }
    if (timer_us_gettime64() < fx->stray_until) {
        return;
    }
    if (!hacc_bloomret_should_hold_(fx)) {
        if (fx->prev_rd.hdl) {
            fx->prev_rd.hdl(code, fx->prev_rd.data);
        }
        return;
    }
    hacc_impulse_regs_save(&fx->saved);
    fx->state = HACC_BLOOMRET_RUNNING;
    hacc_bloomret_kick_pass_(fx, 0u);
}

/*
 * The watchdog, at each vertical blank: a pass running longer than the limit, whose render-done
 * has not been signalled, is ended by force. The pending check keeps a pass that finished while
 * interrupts were held off from counting as a fault.
 */
static void hacc_bloomret_vbl_evt_(uint32_t code, void *data) {
    hacc_bloomret_t *fx = (hacc_bloomret_t *)data;
    uint64_t us;

    (void)code;
    if (fx->state != HACC_BLOOMRET_RUNNING || hacc_bloomret_done_pending_()) {
        return;
    }
    us = hacc_bloomret_elapsed_(fx);
    if (us > HACC_BLOOMRET_WATCHDOG_US) {
        fx->fault_us = (uint32_t)us;
        fx->fault_pass = fx->at_pass;
        hacc_bloomret_fault_(fx, true);
    }
}

/* ---- the test render at load ---- */

static void hacc_bloomret_verify_evt_(uint32_t code, void *data) {
    hacc_bloomret_t *fx = (hacc_bloomret_t *)data;

    (void)code;
    fx->capture_done = 2u;
}

/*
 * Render the first pass once, with the disc slots still covering it in their marker colours,
 * and check that its target is no longer black. This shows the renderer reads the parameters
 * from the block through param_base. A render that does not end within HACC_BLOOMRET_CAPTURE_US
 * resets the renderer. KallistiOS must be idle; its render-done handler is swapped out meanwhile.
 */
static inline bool hacc_bloomret_verify_(hacc_bloomret_t *fx) {
    const hacc_bloomret_pass_t *p0 = &fx->pass[0];
    volatile uint16_t *tex = (volatile uint16_t *)p0->tex;
    const uint32_t centre = (p0->h / 2u) * p0->tex_stride_px + p0->w / 2u;
    hacc_impulse_kick_regs_t saved;
    asic_evt_handler_entry_t prev;
    uint64_t t0;
    bool ok = true;

    tex[centre] = 0u;
    hacc_impulse_regs_save(&saved);
    fx->capture_done = 0u;
    prev = asic_evt_set_handler(ASIC_EVT_PVR_RENDERDONE_TSP, hacc_bloomret_verify_evt_, fx);
    t0 = timer_us_gettime64();
    hacc_impulse_kick_async(&fx->kick[0]);
    while (fx->capture_done != 2u) {
        if (timer_us_gettime64() - t0 >= HACC_BLOOMRET_CAPTURE_US) {
            ok = false;
            break;
        }
    }
    if (!ok) {
        PVR_SET(PVR_RESET, PVR_RESET_ISPTSP);
        PVR_SET(PVR_RESET, PVR_RESET_NONE);
    }
    asic_evt_set_handler(ASIC_EVT_PVR_RENDERDONE_TSP, prev.hdl, prev.data);
    hacc_impulse_regs_load(&saved);
    if (!ok) {
        return hacc_bloomret_fail_(fx, HACC_BLOOMRET_FAIL_VERIFY_TIMEOUT,
                                   HACC_BLOOMRET_CAPTURE_US, 0u, 0u);
    }
    if (tex[centre] == 0u) {
        return hacc_bloomret_fail_(fx, HACC_BLOOMRET_FAIL_VERIFY_BLACK, tex[centre], 0u, 0u);
    }
    return true;
}

/* ---- the public calls ---- */

/* True when the captured parameters end inside the private block's parameter area. */
static inline bool hacc_bloomret_used_ok_(hacc_bloomret_t *fx) {
    const uint32_t pos = fx->capture_vtx_pos;

    if (pos < fx->base || pos - fx->base >= HACC_BLOOMRET_VTX_END) {
        return hacc_bloomret_fail_(fx, HACC_BLOOMRET_FAIL_VTX_RANGE, pos - fx->base,
                                   HACC_BLOOMRET_VTX_END, 0u);
    }
    return true;
}

/*
 * Set the bloom up: reserve the private block, write its tile matrices and background, send
 * the passes through the tile accelerator once and find the disc slots. passes holds n passes
 * (1 to HACC_BLOOMRET_MAX_PASSES), each at most 96 x 64; presort is true when KallistiOS runs
 * with autosort disabled. KallistiOS must be idle. Returns false, with nothing held, when any
 * step fails. Call at load time.
 */
static inline bool hacc_bloomret_init(hacc_bloomret_t *fx, const hacc_bloomret_pass_t *passes,
                                      uint32_t n, bool presort) {
    uint32_t p;

    fx->ready = false;
    fx->started = false;
    fx->enabled = false;
    fx->state = HACC_BLOOMRET_IDLE;
    fx->faults = 0u;
    fx->replays = 0u;
    fx->stray_until = 0u;
    fx->fault_us = 0u;
    fx->fault_pass = 0u;
    fx->pool_block = NULL;
    fx->diag.fail = HACC_BLOOMRET_OK;
    fx->diag.dump_words = 0u;
    if (n == 0u || n > HACC_BLOOMRET_MAX_PASSES) {
        return hacc_bloomret_fail_(fx, HACC_BLOOMRET_FAIL_ARGS, n, 0u, 0u);
    }
    fx->passes = n;
    fx->presort = presort;
    for (p = 0u; p < n; p++) {
        fx->pass[p] = passes[p];
        if (passes[p].w > HACC_BLOOMRET_PASS_W_MAX || passes[p].h > HACC_BLOOMRET_PASS_H_MAX) {
            return hacc_bloomret_fail_(fx, HACC_BLOOMRET_FAIL_ARGS, n, p, passes[p].w);
        }
    }
    if (!hacc_bloomret_reserve_(fx)) {
        return false;
    }
    hacc_bloomret_write_bg_(fx);
    for (p = 0u; p < n; p++) {
        hacc_bloomret_write_tm_(fx, p);
        if (!hacc_bloomret_build_kick_(fx, p)) {
            break;
        }
    }
    if (p == n && hacc_bloomret_capture_(fx) && hacc_bloomret_used_ok_(fx) &&
        hacc_bloomret_find_discs_(fx, fx->capture_vtx_pos - fx->base) &&
        hacc_bloomret_verify_(fx)) {
        fx->ready = true;
        return true;
    }
    pvr_mem_free(fx->pool_block);
    fx->pool_block = NULL;
    return false;
}

/*
 * Put the replay handler on top of the render-done chain and the watchdog on the vertical
 * blank. Call after sh4der_pvrx_wait_hook(1), with no render in flight. The bloom starts off:
 * switch it on with hacc_bloomret_set_enabled. False when init failed or the handler could not
 * be added.
 */
static inline bool hacc_bloomret_start(hacc_bloomret_t *fx) {
    if (!fx->ready || fx->started) {
        return false;
    }
    fx->vbl_handle = vblank_handler_add(hacc_bloomret_vbl_evt_, fx);
    if (fx->vbl_handle < 0) {
        return false;
    }
    fx->prev_rd = asic_evt_set_handler(ASIC_EVT_PVR_RENDERDONE_TSP, hacc_bloomret_rd_evt_, fx);
    fx->started = true;
    return true;
}

/* Switch the replay on or off. It stays off after a fault. */
static inline void hacc_bloomret_set_enabled(hacc_bloomret_t *fx, bool on) {
    if (on && fx->faults != 0u) {
        return;
    }
    fx->enabled = on && fx->started;
}

/* Faults so far: replays the watchdog ended. Non-zero means the bloom is off for good. */
static inline uint32_t hacc_bloomret_faults(const hacc_bloomret_t *fx) {
    return fx->faults;
}

/* Replays that finished every pass. */
static inline uint32_t hacc_bloomret_replays(const hacc_bloomret_t *fx) {
    return fx->replays;
}

/* One store queue write of the disc span, eight words at a time. */
typedef struct hacc_bloomret_sq_writer {
    uint32_t *sq;
    uint32_t n;
} hacc_bloomret_sq_writer_t;

/* Add one word; every eighth sends the block to video memory. */
static inline void hacc_bloomret_sq_put_(hacc_bloomret_sq_writer_t *wr, uint32_t w) {
    wr->sq[wr->n] = w;
    wr->n++;
    if (wr->n == HACC_BLOOMRET_SQ_WORDS) {
        sq_flush(wr->sq);
        wr->sq += HACC_BLOOMRET_SQ_WORDS;
        wr->n = 0u;
    }
}

/* One vertex of a disc slot: x, y, the captured depth, colour. */
static inline void hacc_bloomret_put_vtx_(hacc_bloomret_sq_writer_t *wr,
                                          const hacc_bloomret_disc_layout_t *d, float x,
                                          float y, uint32_t argb) {
    hacc_bloomret_sq_put_(wr, hacc_float_bits(x));
    hacc_bloomret_sq_put_(wr, hacc_float_bits(y));
    hacc_bloomret_sq_put_(wr, d->z_bits);
    hacc_bloomret_sq_put_(wr, argb);
}

/* One disc slot: its captured header, then four corners in the capture's order. */
static inline void hacc_bloomret_put_slot_(hacc_bloomret_sq_writer_t *wr,
                                           const hacc_bloomret_disc_layout_t *d,
                                           const hacc_bloomret_disc_t *disc) {
    uint32_t i;
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
    uint32_t argb = 0u;

    for (i = 0u; i < d->hdr_words; i++) {
        hacc_bloomret_sq_put_(wr, d->hdr[i]);
    }
    if (disc) {
        x0 = disc->x - disc->radius;
        y0 = disc->y - disc->radius;
        x1 = disc->x + disc->radius;
        y1 = disc->y + disc->radius;
        argb = disc->argb;
    }
    hacc_bloomret_put_vtx_(wr, d, x0, y0, argb);
    hacc_bloomret_put_vtx_(wr, d, x1, y0, argb);
    hacc_bloomret_put_vtx_(wr, d, x0, y1, argb);
    hacc_bloomret_put_vtx_(wr, d, x1, y1, argb);
}

/*
 * Rewrite the light discs for the next replay: the first n of discs (n is capped at
 * HACC_BLOOMRET_DISC_SLOTS), the other slots get zero size and colour. Writes video memory by
 * store queue from the calling thread. Call between scenes, never inside an open list. A replay
 * running at the same moment may draw a mix of old and new discs for that one frame.
 */
static inline void hacc_bloomret_set_discs(const hacc_bloomret_t *fx,
                                           const hacc_bloomret_disc_t *discs, uint32_t n) {
    const hacc_bloomret_disc_layout_t *d = &fx->discs;
    hacc_bloomret_sq_writer_t wr;
    uint32_t i;
    uint32_t s;

    if (!fx->ready) {
        return;
    }
    wr.sq = sq_lock((void *)hacc_bloomret_vram32_(fx->base + d->span_lo));
    wr.n = 0u;
    for (i = 0u; i < d->lead_words; i++) {
        hacc_bloomret_sq_put_(&wr, d->lead[i]);
    }
    for (s = 0u; s < HACC_BLOOMRET_DISC_SLOTS; s++) {
        hacc_bloomret_put_slot_(&wr, d, s < n ? &discs[s] : NULL);
    }
    for (i = 0u; i < d->tail_words; i++) {
        hacc_bloomret_sq_put_(&wr, d->tail[i]);
    }
    sq_wait();
    sq_unlock();
}

/*
 * Add the last finished bloom over the screen as one quad from (x0, y0) to (x1, y1) at depth
 * z, with hdr compiled to read the last pass's texture additively. Call inside an open
 * translucent list.
 */
static inline void hacc_bloomret_composite(const hacc_bloomret_t *fx, const pvr_poly_hdr_t *hdr,
                                           float x0, float y0, float x1, float y1, float z,
                                           uint32_t argb) {
    const hacc_bloomret_pass_t *last = &fx->pass[fx->passes - 1u];
    const float u1 = (float)last->w / (float)last->tex_stride_px;
    const float v1 = (float)last->h / (float)last->tex_h;

    hacc_sq_rect(hdr, x0, y0, x1, y1, z, 0.0f, 0.0f, u1, v1, argb, argb);
}

/*
 * Take the handlers off and free the private block. A replay still running is waited for, up
 * to HACC_BLOOMRET_STOP_US; the watchdog releases it well within that. Call before
 * sh4der_pvrx_wait_hook(0).
 */
static inline void hacc_bloomret_stop(hacc_bloomret_t *fx) {
    const uint64_t t0 = timer_us_gettime64();

    fx->enabled = false;
    if (fx->started) {
        irq_mask_t old;

        while (fx->state == HACC_BLOOMRET_RUNNING &&
               timer_us_gettime64() - t0 < HACC_BLOOMRET_STOP_US) {
        }
        old = irq_disable();
        if (fx->state == HACC_BLOOMRET_RUNNING) {
            /* The watchdog should have ended it already: reset the renderer, load the
               registers back and pass the held event on. */
            hacc_bloomret_fault_(fx, true);
        }
        asic_evt_set_handler(ASIC_EVT_PVR_RENDERDONE_TSP, fx->prev_rd.hdl, fx->prev_rd.data);
        irq_restore(old);
        vblank_handler_remove(fx->vbl_handle);
        fx->started = false;
    }
    if (fx->pool_block) {
        pvr_mem_free(fx->pool_block);
        fx->pool_block = NULL;
    }
    fx->ready = false;
}

#endif /* _arch_dreamcast */

#endif /* HACC_EFFECTS_BLOOM_RETAINED_H */
