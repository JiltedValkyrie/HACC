/*
 * HACC UI: Reusable top-left Saira Bold 20px telemetry plate + dual frame-time graphs.
 *
 * File: include/hacc/ui/perf_hud.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * Usage on Dreamcast:
 *   1. hacc_hud_init(&hud) once after pvr_init.
 *   2. hacc_hud_sample(&hud, now_us, scene_cpu_us, raw_gpu_us, fps_tenths) every frame.
 *   3. hacc_hud_draw(&hud, z) inside the translucent list of an open scene.
 *   4. hacc_hud_shutdown(&hud) before pvr_shutdown.
 * The numbers and graphs change once every HACC_HUD_UPDATE_US, showing the average of the
 * frames in between. The text is formatted only then, never every frame.
 */

#ifndef HACC_UI_PERF_HUD_H
#define HACC_UI_PERF_HUD_H

#include <stdbool.h>
#include <stdint.h>
#include "saira_bold_20.h"

#ifdef _arch_dreamcast
#include <kos.h>
#include <kos/mm.h>
#include <malloc.h>
#include "sh4der_sqsend.h"
#endif

/* Number of averaged samples each graph keeps. */
#define HACC_HUD_HIST            32u

/* Time between two updates of the text and graphs, in microseconds. */
#define HACC_HUD_UPDATE_US       100000ULL

#define HACC_HUD_ATLAS_BYTES     (HACC_SAIRA20_ATLAS_W * HACC_SAIRA20_ATLAS_H * 2u)

/* Frame time that reaches the top of a graph, in microseconds (two 60 Hz frames). */
#define HACC_HUD_RANGE_US        33333.0f

/* Totals shown before the first sample: 16 MB of RAM and 8 MB of video memory, in KB. */
#define HACC_HUD_RAM_TOTAL_KB    16384u
#define HACC_HUD_VRAM_TOTAL_KB   8192u

/* Sizes of the text line buffers, each large enough for its longest line. */
#define HACC_HUD_LINE_SHORT      24u
#define HACC_HUD_LINE_LONG       48u

/* Room for the 10 decimal digits of a uint32_t. */
#define HACC_HUD_UINT_DIGITS     12u

#define HACC_HUD_COL_CARD        0x80141618u
#define HACC_HUD_COL_CARD_EDGE   0x885c626au
#define HACC_HUD_COL_BOX         0x80111316u
#define HACC_HUD_COL_BORDER      0x98888e96u
#define HACC_HUD_COL_GRID        0x8032363cu
#define HACC_HUD_COL_FILL        0x600d485eu
#define HACC_HUD_COL_WAVE        0xd828b8e8u
#define HACC_HUD_COL_TEXT        0xe8f2f6fau
#define HACC_HUD_COL_TEXT_DIM    0xd8c8d2dcu
#define HACC_HUD_COL_TEXT_ACCENT 0xe86ad8ffu

typedef struct hacc_hud {
    uint32_t cpu_hist[HACC_HUD_HIST];
    uint32_t gpu_hist[HACC_HUD_HIST];
    uint32_t hist_head;
    uint32_t hist_count;
    uint64_t last_update_us;
    uint32_t gpu_discount_us;
    uint32_t acc_cpu_us;
    uint32_t acc_gpu_us;
    uint32_t acc_frames;
    uint32_t last_cpu_us;
    uint32_t last_gpu_us;
    uint32_t ram_used_kb;
    uint32_t ram_total_kb;
    uint32_t vram_used_kb;
    uint32_t vram_total_kb;
    uint32_t fps_tenths;
    char line_cpu[HACC_HUD_LINE_SHORT];
    char line_gpu[HACC_HUD_LINE_SHORT];
    char line_mem[HACC_HUD_LINE_LONG];
#ifdef _arch_dreamcast
    pvr_ptr_t font_vram;
    pvr_poly_hdr_t hdr_panel;
    pvr_poly_hdr_t hdr_font;
#endif
} hacc_hud_t;

/* Take the HUD's own GPU cost off a measured GPU time. Never goes below zero. */
static inline uint32_t hacc_hud_discount_gpu(const hacc_hud_t *hud, uint32_t raw_gpu_us) {
    if (raw_gpu_us <= hud->gpu_discount_us) {
        return 0u;
    }
    return raw_gpu_us - hud->gpu_discount_us;
}

/* Set the GPU time, in microseconds, that drawing the HUD itself costs. */
static inline void hacc_hud_set_gpu_discount(hacc_hud_t *hud, uint32_t overhead_us) {
    hud->gpu_discount_us = overhead_us;
}

/* Width of a text line in font pixels at scale 1. Characters outside the font count as 0. */
static inline uint32_t hacc_saira20_measure(const char *s) {
    uint32_t w = 0u;

    while (*s) {
        const uint32_t ch = (uint32_t)(uint8_t)(*s++);

        if (ch >= HACC_SAIRA20_FIRST_CH && ch <= HACC_SAIRA20_LAST_CH) {
            w += (uint32_t)hacc_saira20_glyphs[ch - HACC_SAIRA20_FIRST_CH].xadv;
        }
    }
    return w;
}

/*
 * The hacc_hud_put_ helpers append text at p and return the new end. They do not write the
 * closing zero and do not check the buffer size.
 */
static inline char *hacc_hud_put_str(char *p, const char *s) {
    while (*s) {
        *p++ = *s++;
    }
    return p;
}

static inline char *hacc_hud_put_uint(char *p, uint32_t v) {
    char buf[HACC_HUD_UINT_DIGITS];
    uint32_t n = 0u;

    if (v == 0u) {
        *p++ = '0';
        return p;
    }
    while (v > 0u) {
        buf[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0u) {
        *p++ = buf[--n];
    }
    return p;
}

/* Append a value given in tenths as "12.3". */
static inline char *hacc_hud_put_tenths(char *p, uint32_t tenths) {
    p = hacc_hud_put_uint(p, tenths / 10u);
    *p++ = '.';
    *p++ = (char)('0' + (tenths % 10u));
    return p;
}

/* Append microseconds as milliseconds with one decimal, rounded. */
static inline char *hacc_hud_put_ms_1d(char *p, uint32_t us) {
    const uint32_t tenths = (us + 50u) / 100u;

    return hacc_hud_put_tenths(p, tenths);
}

/* Append kilobytes as megabytes with one decimal, rounded. */
static inline char *hacc_hud_put_mb_1d(char *p, uint32_t kb) {
    const uint32_t tenths = (kb * 10u + 512u) >> 10;

    return hacc_hud_put_tenths(p, tenths);
}

/* Rebuild the three text lines from the given times and the memory figures in hud. */
static inline void hacc_hud_format_lines(hacc_hud_t *hud, uint32_t cpu_us, uint32_t gpu_us) {
    char *p = hud->line_cpu;
    const uint32_t ram_tot_mb = (hud->ram_total_kb + 512u) >> 10;
    const uint32_t vram_tot_mb = (hud->vram_total_kb + 512u) >> 10;

    p = hacc_hud_put_str(p, "CPU ");
    p = hacc_hud_put_ms_1d(p, cpu_us);
    p = hacc_hud_put_str(p, "ms");
    *p = '\0';

    p = hud->line_gpu;
    p = hacc_hud_put_str(p, "GPU ");
    p = hacc_hud_put_ms_1d(p, gpu_us);
    p = hacc_hud_put_str(p, "ms");
    *p = '\0';

    p = hud->line_mem;
    p = hacc_hud_put_str(p, "RAM ");
    p = hacc_hud_put_mb_1d(p, hud->ram_used_kb);
    *p++ = '/';
    p = hacc_hud_put_uint(p, ram_tot_mb);
    p = hacc_hud_put_str(p, "M VRAM ");
    p = hacc_hud_put_mb_1d(p, hud->vram_used_kb);
    *p++ = '/';
    p = hacc_hud_put_uint(p, vram_tot_mb);
    p = hacc_hud_put_str(p, "M ");
    p = hacc_hud_put_uint(p, (hud->fps_tenths + 5u) / 10u);
    p = hacc_hud_put_str(p, "FPS");
    *p = '\0';
}

/* Clear all history and counters. Does not touch the font texture or the polygon headers. */
static inline void hacc_hud_reset(hacc_hud_t *hud) {
    uint32_t i;

    for (i = 0u; i < HACC_HUD_HIST; i++) {
        hud->cpu_hist[i] = 0u;
        hud->gpu_hist[i] = 0u;
    }
    hud->hist_head = 0u;
    hud->hist_count = 0u;
    hud->last_update_us = 0ULL;
    hud->gpu_discount_us = 0u;
    hud->acc_cpu_us = 0u;
    hud->acc_gpu_us = 0u;
    hud->acc_frames = 0u;
    hud->last_cpu_us = 0u;
    hud->last_gpu_us = 0u;
    hud->ram_used_kb = 0u;
    hud->ram_total_kb = HACC_HUD_RAM_TOTAL_KB;
    hud->vram_used_kb = 0u;
    hud->vram_total_kb = HACC_HUD_VRAM_TOTAL_KB;
    hud->fps_tenths = 0u;
#ifdef _arch_dreamcast
    hud->font_vram = (pvr_ptr_t)0;
#endif
    hacc_hud_format_lines(hud, 0u, 0u);
}

/*
 * Drop the frames added since the last display update and make the next sample update the
 * display by itself. Call it when the scene changes, so the first figures shown for the new
 * scene are not averaged with frames of the old one. The graphs and the GPU discount stay.
 */
static inline void hacc_hud_restart_average(hacc_hud_t *hud) {
    hud->acc_cpu_us = 0u;
    hud->acc_gpu_us = 0u;
    hud->acc_frames = 0u;
    hud->last_update_us = 0ULL;
}

/*
 * Add one frame to the running totals. Returns true when it is time to update the display:
 * on the first frame, and then once every HACC_HUD_UPDATE_US.
 */
static inline bool hacc_hud_accumulate_(hacc_hud_t *hud,
                                        uint64_t now_us,
                                        uint32_t scene_cpu_us,
                                        uint32_t raw_gpu_us) {
    const uint32_t gpu_us = hacc_hud_discount_gpu(hud, raw_gpu_us);

    hud->acc_cpu_us += scene_cpu_us;
    hud->acc_gpu_us += gpu_us;
    hud->acc_frames++;

    return hud->hist_count == 0u || (now_us - hud->last_update_us) >= HACC_HUD_UPDATE_US;
}

/* Average the frames added so far, push the result into both graphs and rebuild the text. */
static inline void hacc_hud_commit_(hacc_hud_t *hud,
                                    uint64_t now_us,
                                    uint32_t fps_tenths,
                                    uint32_t ram_used_kb,
                                    uint32_t ram_total_kb,
                                    uint32_t vram_used_kb,
                                    uint32_t vram_total_kb) {
    hud->last_cpu_us = hud->acc_cpu_us / hud->acc_frames;
    hud->last_gpu_us = hud->acc_gpu_us / hud->acc_frames;
    hud->acc_cpu_us = 0u;
    hud->acc_gpu_us = 0u;
    hud->acc_frames = 0u;
    hud->last_update_us = now_us;

    hud->cpu_hist[hud->hist_head] = hud->last_cpu_us;
    hud->gpu_hist[hud->hist_head] = hud->last_gpu_us;
    hud->hist_head = (hud->hist_head + 1u) % HACC_HUD_HIST;
    if (hud->hist_count < HACC_HUD_HIST) {
        hud->hist_count++;
    }

    hud->ram_used_kb = ram_used_kb;
    hud->ram_total_kb = ram_total_kb;
    hud->vram_used_kb = vram_used_kb;
    hud->vram_total_kb = vram_total_kb;
    hud->fps_tenths = fps_tenths;
    hacc_hud_format_lines(hud, hud->last_cpu_us, hud->last_gpu_us);
}

/*
 * Feed one frame with memory figures supplied by the caller, in KB. This is the portable
 * form of hacc_hud_sample. scene_cpu_us and raw_gpu_us are microseconds, fps_tenths is the
 * frame rate times ten. Returns true on the frames where the display was updated.
 */
static inline bool hacc_hud_sample_mem(hacc_hud_t *hud,
                                       uint64_t now_us,
                                       uint32_t scene_cpu_us,
                                       uint32_t raw_gpu_us,
                                       uint32_t fps_tenths,
                                       uint32_t ram_used_kb,
                                       uint32_t ram_total_kb,
                                       uint32_t vram_used_kb,
                                       uint32_t vram_total_kb) {
    if (!hacc_hud_accumulate_(hud, now_us, scene_cpu_us, raw_gpu_us)) {
        return false;
    }
    hacc_hud_commit_(hud, now_us, fps_tenths,
                     ram_used_kb, ram_total_kb, vram_used_kb, vram_total_kb);
    return true;
}

#ifdef _arch_dreamcast

/* Start of main RAM in the cached address area. */
#define HACC_HUD_RAM_BASE         0x8c000000u

/* Colour bits of an atlas texel: white, with the glyph coverage in the alpha bits. */
#define HACC_HUD_TEXEL_WHITE      0x0fffu
#define HACC_HUD_TEXEL_ALPHA_BITS 12u

/* Card position and size on screen, in pixels. */
#define HACC_HUD_CARD_X           8.0f
#define HACC_HUD_CARD_Y           8.0f
#define HACC_HUD_CARD_BOTTOM      60.0f
#define HACC_HUD_CARD_MIN_W       186.0f
#define HACC_HUD_CARD_PAD         6.0f
#define HACC_HUD_CARD_TEXT_PAD    12.0f
#define HACC_HUD_GRAPH_TOP        16.0f
#define HACC_HUD_GRAPH_H          22.0f
#define HACC_HUD_TEXT_DROP        2.5f
#define HACC_HUD_TEXT_SCALE       0.55f
#define HACC_HUD_TEXT_SCALE_PLAIN 0.75f
#define HACC_HUD_LINE_PX          1.0f

/* Parts of one graph: grid lines per axis, and space kept free above the curve. */
#define HACC_HUD_GRID_DIVS        4u
#define HACC_HUD_GRID_STEP        0.25f
#define HACC_HUD_PLOT_HEADROOM    4.0f
#define HACC_HUD_WAVE_ABOVE       1.2f
#define HACC_HUD_WAVE_BELOW       0.2f

/* Depth steps that keep each layer in front of the one before it. */
#define HACC_HUD_Z_CARD_EDGE      0.05f
#define HACC_HUD_Z_BOX            0.1f
#define HACC_HUD_Z_GRID           0.2f
#define HACC_HUD_Z_BORDER         0.3f
#define HACC_HUD_Z_FILL           0.4f
#define HACC_HUD_Z_WAVE           0.5f
#define HACC_HUD_Z_TEXT           1.0f

/* Alignment of the temporary RAM copy of the font atlas. */
#define HACC_HUD_ATLAS_ALIGN      32u

/*
 * Expand the packed 4-bit glyph coverage into white ARGB4444 texels. texels holds
 * HACC_SAIRA20_ATLAS_W * HACC_SAIRA20_ATLAS_H entries.
 */
static inline void hacc_hud_unpack_atlas_(uint16_t *texels) {
    uint32_t i;

    for (i = 0u; i < HACC_SAIRA20_PACKED_LEN; i++) {
        const uint8_t b = hacc_saira20_a4[i];
        const uint16_t a0 = (uint16_t)(b & 0x0fu);
        const uint16_t a1 = (uint16_t)((b >> 4) & 0x0fu);

        texels[i * 2u] =
            (uint16_t)((a0 << HACC_HUD_TEXEL_ALPHA_BITS) | HACC_HUD_TEXEL_WHITE);
        texels[i * 2u + 1u] =
            (uint16_t)((a1 << HACC_HUD_TEXEL_ALPHA_BITS) | HACC_HUD_TEXEL_WHITE);
    }
}

/* Build the polygon header for the flat-coloured card, boxes and graph strips. */
static inline void hacc_hud_compile_panel_(hacc_hud_t *hud) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_SRCALPHA;
    cxt.blend.dst = PVR_BLEND_INVSRCALPHA;
    pvr_poly_compile(&hud->hdr_panel, &cxt);
}

/* Build the polygon header for text drawn from the font atlas. */
static inline void hacc_hud_compile_font_(hacc_hud_t *hud) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY,
                     PVR_TXRFMT_ARGB4444 | PVR_TXRFMT_NONTWIDDLED,
                     (int)HACC_SAIRA20_ATLAS_W, (int)HACC_SAIRA20_ATLAS_H,
                     hud->font_vram, PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
    cxt.txr.env = PVR_TXRENV_MODULATEALPHA;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_SRCALPHA;
    cxt.blend.dst = PVR_BLEND_INVSRCALPHA;
    pvr_poly_compile(&hud->hdr_font, &cxt);
}

/*
 * Reset the HUD, upload the font atlas (HACC_HUD_ATLAS_BYTES of video memory) and build the
 * polygon headers. Call once after pvr_init. The atlas is expanded in a temporary
 * HACC_HUD_ATLAS_BYTES block of RAM that is freed again before this returns. Returns false,
 * with nothing left allocated, when video memory or RAM is full.
 */
static inline bool hacc_hud_init(hacc_hud_t *hud) {
    uint16_t *texels;

    hacc_hud_reset(hud);
    hud->font_vram = pvr_mem_malloc(HACC_HUD_ATLAS_BYTES);
    if (!hud->font_vram) {
        return false;
    }
    texels = (uint16_t *)memalign(HACC_HUD_ATLAS_ALIGN, HACC_HUD_ATLAS_BYTES);
    if (!texels) {
        pvr_mem_free(hud->font_vram);
        hud->font_vram = NULL;
        return false;
    }

    hacc_hud_unpack_atlas_(texels);
    pvr_txr_load(texels, hud->font_vram, HACC_HUD_ATLAS_BYTES);
    free(texels);

    hacc_hud_compile_panel_(hud);
    hacc_hud_compile_font_(hud);
    return true;
}

/* Free the font atlas. Safe to call twice. */
static inline void hacc_hud_shutdown(hacc_hud_t *hud) {
    if (hud->font_vram) {
        pvr_mem_free(hud->font_vram);
        hud->font_vram = (pvr_ptr_t)0;
    }
}

/* a - b, or 0 when b is the larger one. */
static inline uintptr_t hacc_hud_sub_floor0_(uintptr_t a, uintptr_t b) {
    if (a > b) {
        return a - b;
    }
    return 0u;
}

/* RAM in use, in bytes: the heap span from the start of RAM, less the free heap blocks. */
static inline uintptr_t hacc_hud_ram_used_bytes_(void) {
    const uintptr_t brk = (uintptr_t)mm_sbrk(0);
    const struct mallinfo mi = mallinfo();
    const uintptr_t span = hacc_hud_sub_floor0_(brk, HACC_HUD_RAM_BASE);

    return hacc_hud_sub_floor0_(span, (uintptr_t)mi.fordblks);
}

/* Video memory in use, in bytes, not counting the HUD's own font atlas. */
static inline uint32_t hacc_hud_vram_used_bytes_(void) {
    const uint32_t total = (uint32_t)PVR_RAM_SIZE;
    const uint32_t avail = (uint32_t)pvr_mem_available();
    uint32_t used = (uint32_t)hacc_hud_sub_floor0_(total, avail);

    if (used > HACC_HUD_ATLAS_BYTES) {
        used -= HACC_HUD_ATLAS_BYTES;
    }
    return used;
}

/*
 * Feed one frame and read RAM and video memory use from the system. Call every frame.
 * scene_cpu_us must leave out the time spent drawing the HUD. raw_gpu_us is the measured
 * GPU time; the discount set by hacc_hud_set_gpu_discount is taken off it. fps_tenths is
 * the frame rate times ten. Memory is read only when the display updates.
 */
static inline void hacc_hud_sample(hacc_hud_t *hud,
                                   uint64_t now_us,
                                   uint32_t scene_cpu_us,
                                   uint32_t raw_gpu_us,
                                   uint32_t fps_tenths) {
    uint32_t ram_total_b;

    if (!hacc_hud_accumulate_(hud, now_us, scene_cpu_us, raw_gpu_us)) {
        return;
    }
    ram_total_b = (uint32_t)(_arch_mem_top - HACC_HUD_RAM_BASE);
    hacc_hud_commit_(hud, now_us, fps_tenths,
                     (uint32_t)(hacc_hud_ram_used_bytes_() >> 10),
                     ram_total_b >> 10,
                     hacc_hud_vram_used_bytes_() >> 10,
                     (uint32_t)PVR_RAM_SIZE >> 10);
}

/* Send one flat-coloured rectangle through the store queue. Returns the queue position. */
static inline uint32_t hacc_hud_sq_rect(uint32_t sq,
                                        float x0,
                                        float y0,
                                        float x1,
                                        float y1,
                                        float z,
                                        uint32_t argb) {
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     x0, y0, z, 0.0f, 0.0f, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     x1, y0, z, 0.0f, 0.0f, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     x0, y1, z, 0.0f, 0.0f, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, x1, y1, z, 0.0f, 0.0f, argb);
    return sq;
}

/* Send the box, grid lines and border of one graph. */
static inline uint32_t hacc_hud_sq_graph_frame_(uint32_t sq,
                                                float gx,
                                                float gy,
                                                float gw,
                                                float gh,
                                                float z) {
    const float line = HACC_HUD_LINE_PX;
    const float z_grid = z + HACC_HUD_Z_GRID;
    const float z_border = z + HACC_HUD_Z_BORDER;
    uint32_t i;

    sq = hacc_hud_sq_rect(sq, gx, gy, gx + gw, gy + gh, z + HACC_HUD_Z_BOX, HACC_HUD_COL_BOX);

    for (i = 1u; i < HACC_HUD_GRID_DIVS; i++) {
        const float lx = gx + gw * ((float)i * HACC_HUD_GRID_STEP);
        const float ly = gy + gh * ((float)i * HACC_HUD_GRID_STEP);

        sq = hacc_hud_sq_rect(sq, lx, gy + line, lx + line, gy + gh - line,
                              z_grid, HACC_HUD_COL_GRID);
        sq = hacc_hud_sq_rect(sq, gx + line, ly, gx + gw - line, ly + line,
                              z_grid, HACC_HUD_COL_GRID);
    }

    sq = hacc_hud_sq_rect(sq, gx, gy, gx + gw, gy + line, z_border, HACC_HUD_COL_BORDER);
    sq = hacc_hud_sq_rect(sq, gx, gy + gh - line, gx + gw, gy + gh,
                          z_border, HACC_HUD_COL_BORDER);
    sq = hacc_hud_sq_rect(sq, gx, gy, gx + line, gy + gh, z_border, HACC_HUD_COL_BORDER);
    sq = hacc_hud_sq_rect(sq, gx + gw - line, gy, gx + gw, gy + gh,
                          z_border, HACC_HUD_COL_BORDER);
    return sq;
}

/* Where one graph's curve sits: its left edge, baseline, height and sample spacing. */
typedef struct hacc_hud_plot_ {
    float left;
    float base_y;
    float height;
    float dx;
} hacc_hud_plot_t_;

/*
 * Send one triangle strip that follows the history curve, two vertices per sample. With
 * to_baseline set, the strip fills from the curve down to the baseline. Otherwise it is a
 * thin band around the curve, from HACC_HUD_WAVE_ABOVE over it to HACC_HUD_WAVE_BELOW
 * under it.
 */
static inline uint32_t hacc_hud_sq_graph_strip_(const hacc_hud_t *hud,
                                                const uint32_t *hist,
                                                uint32_t sq,
                                                const hacc_hud_plot_t_ *plot,
                                                bool to_baseline,
                                                float z,
                                                uint32_t argb) {
    const float inv_range = 1.0f / HACC_HUD_RANGE_US;
    const uint32_t count = hud->hist_count;
    const uint32_t oldest = (hud->hist_head + HACC_HUD_HIST - count) % HACC_HUD_HIST;
    const uint32_t x_off = HACC_HUD_HIST - count;
    uint32_t i;

    for (i = 0u; i < count; i++) {
        const uint32_t idx = (oldest + i) % HACC_HUD_HIST;
        float norm = (float)hist[idx] * inv_range;
        float px;
        float py;
        float top;
        float bottom;
        uint32_t cmd = PVR_CMD_VERTEX;

        if (norm > 1.0f) {
            norm = 1.0f;
        }
        px = plot->left + (float)(x_off + i) * plot->dx;
        py = plot->base_y - norm * plot->height;
        if (to_baseline) {
            top = py;
            bottom = plot->base_y;
        } else {
            top = py - HACC_HUD_WAVE_ABOVE;
            bottom = py + HACC_HUD_WAVE_BELOW;
        }
        if ((i + 1u) == count) {
            cmd = PVR_CMD_VERTEX_EOL;
        }
        sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX, px, top, z, 0.0f, 0.0f, argb);
        sq = sh4der_sqsend_vtx(sq, cmd, px, bottom, z, 0.0f, 0.0f, argb);
    }
    return sq;
}

/*
 * Send one whole graph: frame, filled area and curve. hist is one of the two history rings
 * in hud. The curve appears once there are two samples.
 */
static inline uint32_t hacc_hud_sq_graph(const hacc_hud_t *hud,
                                         const uint32_t *hist,
                                         uint32_t sq,
                                         float gx,
                                         float gy,
                                         float gw,
                                         float gh,
                                         float z) {
    hacc_hud_plot_t_ plot;

    plot.left = gx + HACC_HUD_LINE_PX;
    plot.base_y = gy + gh - HACC_HUD_LINE_PX;
    plot.height = gh - HACC_HUD_PLOT_HEADROOM;
    plot.dx = (gw - 2.0f * HACC_HUD_LINE_PX) * (1.0f / (float)(HACC_HUD_HIST - 1u));

    sq = hacc_hud_sq_graph_frame_(sq, gx, gy, gw, gh, z);
    if (hud->hist_count >= 2u) {
        sq = hacc_hud_sq_graph_strip_(hud, hist, sq, &plot, true,
                                      z + HACC_HUD_Z_FILL, HACC_HUD_COL_FILL);
        sq = hacc_hud_sq_graph_strip_(hud, hist, sq, &plot, false,
                                      z + HACC_HUD_Z_WAVE, HACC_HUD_COL_WAVE);
    }
    return sq;
}

/*
 * Draw a text line with its top-left corner at (x, y). scale 1 is the 20-pixel font size.
 * Call inside the translucent list. Characters outside the font are skipped.
 */
static inline void hacc_hud_draw_text_scaled(const hacc_hud_t *hud,
                                             float x,
                                             float y,
                                             float z,
                                             float scale,
                                             uint32_t argb,
                                             const char *s) {
    const float inv_w = 1.0f / (float)HACC_SAIRA20_ATLAS_W;
    const float inv_h = 1.0f / (float)HACC_SAIRA20_ATLAS_H;
    uint32_t sq = sh4der_sqsend_begin();

    sq = sh4der_sqsend_hdr(sq, &hud->hdr_font);
    while (*s) {
        const uint32_t ch = (uint32_t)(uint8_t)(*s++);

        if (ch >= HACC_SAIRA20_FIRST_CH && ch <= HACC_SAIRA20_LAST_CH) {
            const hacc_glyph_t *g = &hacc_saira20_glyphs[ch - HACC_SAIRA20_FIRST_CH];

            if (g->w > 0u && g->h > 0u) {
                const float gx0 = x + (float)g->xoff * scale;
                const float gy0 = y + (float)g->yoff * scale;
                const float gx1 = gx0 + (float)g->w * scale;
                const float gy1 = gy0 + (float)g->h * scale;
                const float u0 = (float)g->x * inv_w;
                const float v0 = (float)g->y * inv_h;
                const float u1 = (float)(g->x + g->w) * inv_w;
                const float v1 = (float)(g->y + g->h) * inv_h;

                sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     gx0, gy0, z, u0, v0, argb);
                sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     gx1, gy0, z, u1, v0, argb);
                sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     gx0, gy1, z, u0, v1, argb);
                sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, gx1, gy1, z, u1, v1, argb);
            }
            x += (float)g->xadv * scale;
        }
    }
    sh4der_sqsend_end(sq);
}

/* Draw a text line at the default size, three quarters of the 20-pixel font. */
static inline void hacc_hud_draw_text(const hacc_hud_t *hud,
                                      float x,
                                      float y,
                                      float z,
                                      uint32_t argb,
                                      const char *s) {
    hacc_hud_draw_text_scaled(hud, x, y, z, HACC_HUD_TEXT_SCALE_PLAIN, argb, s);
}

/*
 * Draw the whole HUD in the top-left corner: card, two graphs (CPU left, GPU right) and
 * three text lines. Call inside the translucent list of an open scene. The HUD uses depths
 * from z to z + HACC_HUD_Z_TEXT.
 */
static inline void hacc_hud_draw(const hacc_hud_t *hud, float z) {
    const float sc = HACC_HUD_TEXT_SCALE;
    const float mem_w = (float)hacc_saira20_measure(hud->line_mem) * sc + HACC_HUD_CARD_TEXT_PAD;
    const float x0 = HACC_HUD_CARD_X;
    const float y0 = HACC_HUD_CARD_Y;
    const float y1 = HACC_HUD_CARD_BOTTOM;
    const float gh = HACC_HUD_GRAPH_H;
    const float g0x = x0 + HACC_HUD_CARD_PAD;
    const float gy = y0 + HACC_HUD_GRAPH_TOP;
    const float z_edge = z + HACC_HUD_Z_CARD_EDGE;
    const float z_text = z + HACC_HUD_Z_TEXT;
    float card_w = HACC_HUD_CARD_MIN_W;
    float x1;
    float gw;
    float g1x;
    uint32_t sq = sh4der_sqsend_begin();

    if (mem_w > card_w) {
        card_w = mem_w;
    }
    x1 = x0 + card_w;
    gw = (card_w - 3.0f * HACC_HUD_CARD_PAD) * 0.5f;
    g1x = g0x + gw + HACC_HUD_CARD_PAD;

    sq = sh4der_sqsend_hdr(sq, &hud->hdr_panel);
    sq = hacc_hud_sq_rect(sq, x0, y0, x1, y1, z, HACC_HUD_COL_CARD);
    sq = hacc_hud_sq_rect(sq, x0, y0, x1, y0 + HACC_HUD_LINE_PX,
                          z_edge, HACC_HUD_COL_CARD_EDGE);
    sq = hacc_hud_sq_rect(sq, x0, y1 - HACC_HUD_LINE_PX, x1, y1,
                          z_edge, HACC_HUD_COL_CARD_EDGE);
    sq = hacc_hud_sq_graph(hud, hud->cpu_hist, sq, g0x, gy, gw, gh, z);
    sq = hacc_hud_sq_graph(hud, hud->gpu_hist, sq, g1x, gy, gw, gh, z);
    sh4der_sqsend_end(sq);

    hacc_hud_draw_text_scaled(hud, g0x, y0 + HACC_HUD_TEXT_DROP, z_text, sc,
                              HACC_HUD_COL_TEXT_ACCENT, hud->line_cpu);
    hacc_hud_draw_text_scaled(hud, g1x, y0 + HACC_HUD_TEXT_DROP, z_text, sc,
                              HACC_HUD_COL_TEXT, hud->line_gpu);
    hacc_hud_draw_text_scaled(hud, g0x, gy + gh + HACC_HUD_TEXT_DROP, z_text, sc,
                              HACC_HUD_COL_TEXT_DIM, hud->line_mem);
}
#endif

#endif
