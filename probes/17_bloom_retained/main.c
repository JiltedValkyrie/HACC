/*
 * Probe 17 (Retained bloom): does a bloom replayed from video memory keep the game's overlap?
 *
 * The probe imitates a game that builds frame N+1 while the chip draws frame N: about 28 ms of
 * CPU work and about 24 ms of chip work a frame, with the game's own list set-up (opaque and
 * translucent bins of 32 words, 6 overflow blocks, a 2 MB double-buffered vertex buffer). A
 * light list of 0 to 52 discs moves and changes in size every frame. It runs three modes, each
 * for 89 measured frames:
 *
 * 1 OFF       no bloom.
 * 2 RETAINED  include/hacc/effects/post/bloom_retained.h: the five passes replay at the end of
 *             each screen render, and the last finished bloom is added inside the next scene.
 * 3 BLOCKING  the five passes as normal render-to-texture scenes after each frame.
 *
 * Each mode prints its frame period, average and worst, in microseconds, with the tile
 * accelerator errors and the bloom's faults. During RETAINED's measured frames the probe reads the
 * bloom back twice, 40 or more frames apart, and prints how far its bright centre moved
 * ("LIVE glow moved=<px>"), with two screenshots. The probe ends by itself and gives the
 * console back.
 *
 * File: probes/17_bloom_retained/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <kos.h>
#include <arch/timer.h>
#include <dc/asic.h>
#include "sh4der_pvrx.h"
#include "sh4der_netload.h"
#include "hacc/core/types.h"
#include "hacc/core/sq.h"
#include "hacc/core/pass.h"
#include "hacc/effects/post/bloom_retained.h"

/* The reset combo handler exists only in newer SH4DER-PVR; older pins build without it. */
#if __has_include("sh4der_reset.h")
#include "sh4der_reset.h"
#define PROBE_RESET_INSTALL() sh4der_reset_install()
#else
#define PROBE_RESET_INSTALL() ((void)0)
#endif
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define PROBE_NAME          "probe17_bloom_retained"
#define SHOT_PREFIX         "/pc/j/dev/kosmos-scratch/pvr-shots/bloom17-"

#define SCREEN_W            640.0f
#define SCREEN_H            480.0f

/* The imitated game. */
#define CPU_WORK_US         28000u
#define GPU_TARGET_US       24000u
#define CAL_QUADS           4u
#define MAX_QUADS           28u
#define LOAD_Z_FIRST        1.0f
#define LOAD_Z_STEP         0.01f
#define LOAD_ARGB           0x10ffffffu
#define VBUF_BYTES          (2u * 1024u * 1024u)
#define OPB_OVERFLOW        6

#define WARMUP_FRAMES       10u
#define MEASURED_FRAMES     89u

/* The bloom: five 128 x 64 RGB565 targets. */
#define BLOOM_PASSES        5u
#define BLOOM_TEX_W         128u
#define BLOOM_TEX_H         64u
#define BLOOM_TEX_BYTES     (BLOOM_TEX_W * BLOOM_TEX_H * 2u)
#define BLOOM_Z             1.0f
#define COMPOSITE_Z         5.0f
#define COMPOSITE_ARGB      0xffffffffu

/* The light discs: count and centre move with the frame number. */
#define DISC_COUNT_STEP     3u
#define DISC_COUNT_MOD      (HACC_BLOOMRET_DISC_SLOTS + 1u)
#define DISC_TRAVEL_PX      64u
#define DISC_X_FIRST        16.0f
#define DISC_X_SPACING      1.5f
#define DISC_X_SHIFT        5.0f
#define DISC_Y_FIRST        20.0f
#define DISC_Y_SPACING      3.0f
#define DISC_COLUMNS        8u
#define DISC_RADIUS         4.0f
#define DISC_ARGB           0x00202020u

/* The live check: two reads of the last target at least LIVE_GAP frames apart. */
#define LIVE_GAP            40u
#define LIVE_T0             20u
#define LIVE_MIN_DISCS      8u
#define LIVE_MIN_MOVE_PX    4.0f
#define LIVE_SCALE          2.0f

typedef enum probe_mode {
    MODE_OFF = 0,
    MODE_RETAINED,
    MODE_BLOCKING,
    MODE_COUNT
} probe_mode_t;

typedef struct period_stats {
    uint64_t sum_us;
    uint32_t worst_us;
    uint32_t worst_at;
    uint32_t count;
} period_stats_t;

static const char *const mode_name[MODE_COUNT] = { "1 OFF", "2 RETAINED", "3 BLOCKING" };

static const uint32_t pass_w[BLOOM_PASSES] = { 96u, 48u, 24u, 12u, 48u };
static const uint32_t pass_h[BLOOM_PASSES] = { 64u, 32u, 16u, 8u, 32u };

static pvr_ptr_t bloom_tex[BLOOM_PASSES];
static pvr_poly_hdr_t hdr_disc;
static pvr_poly_hdr_t hdr_pass[BLOOM_PASSES];
static pvr_poly_hdr_t hdr_comp;
static pvr_poly_hdr_t hdr_load;
static hacc_bloomret_t bloom;
static hacc_bloomret_disc_t discs[HACC_BLOOMRET_DISC_SLOTS];
static uint32_t load_quads = CAL_QUADS;
static uint32_t frame_no;
static volatile uint32_t ta_errs;

/* The tile accelerator error events counted, each chained to KallistiOS's handler. */
#define TA_ERR_EVENTS 4u
static const uint16_t ta_err_code[TA_ERR_EVENTS] = {
    ASIC_EVT_PVR_ISP_OUTOFMEM,
    ASIC_EVT_PVR_OPB_OUTOFMEM,
    ASIC_EVT_PVR_TA_INPUT_OVERFLOW,
    ASIC_EVT_PVR_TA_INPUT_ERR
};
static asic_evt_handler_entry_t ta_err_prev[TA_ERR_EVENTS];
static volatile uint32_t ta_err_count[TA_ERR_EVENTS];
static const char *const ta_err_name[TA_ERR_EVENTS] = {
    "isp_oom",
    "opb_oom",
    "input_overflow",
    "input_err"
};

/* Print each tile accelerator error's count since the counts in from[]. */
static void print_ta_errs(const char *mode, const char *what, const uint32_t *from) {
    uint32_t i;

    printf("%s: ta errors (%s)", mode, what);
    for (i = 0u; i < TA_ERR_EVENTS; i++) {
        printf(" %s=%lu", ta_err_name[i], (unsigned long)(ta_err_count[i] - from[i]));
    }
    printf("\n");
}

/* Copy the current error counts into to[]. */
static void snap_ta_errs(uint32_t *to) {
    uint32_t i;

    for (i = 0u; i < TA_ERR_EVENTS; i++) {
        to[i] = ta_err_count[i];
    }
}

static void ta_err_evt(uint32_t code, void *data) {
    const uint32_t i = (uint32_t)(uintptr_t)data;

    ta_errs++;
    ta_err_count[i]++;
    if (ta_err_prev[i].hdl) {
        ta_err_prev[i].hdl(code, ta_err_prev[i].data);
    }
}

static void ta_err_hook(bool on) {
    uint32_t i;

    for (i = 0u; i < TA_ERR_EVENTS; i++) {
        if (on) {
            ta_err_prev[i] = asic_evt_set_handler(ta_err_code[i], ta_err_evt,
                                                  (void *)(uintptr_t)i);
        }
        else {
            asic_evt_set_handler(ta_err_code[i], ta_err_prev[i].hdl, ta_err_prev[i].data);
        }
    }
}

/* Spin the CPU for us microseconds, as the game's own work would. */
static void cpu_work(uint32_t us) {
    const uint64_t t0 = timer_us_gettime64();

    while (timer_us_gettime64() - t0 < us) {
    }
}

/* ---- headers ---- */

static void compile_load_hdr(void) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    pvr_poly_compile(&hdr_load, &cxt);
}

/* The light discs: untextured, added on top of each other. */
static void compile_disc_hdr(void) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ONE;
    pvr_poly_compile(&hdr_disc, &cxt);
}

/* A header reading bloom target src, bilinear, with the given blend. */
static void compile_tex_hdr(pvr_poly_hdr_t *hdr, uint32_t src, int dst_blend) {
    const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, fmt, (int)BLOOM_TEX_W, (int)BLOOM_TEX_H,
                     bloom_tex[src], PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = dst_blend;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_compile(hdr, &cxt);
}

static bool bloom_alloc(void) {
    uint32_t p;

    for (p = 0u; p < BLOOM_PASSES; p++) {
        bloom_tex[p] = pvr_mem_malloc(BLOOM_TEX_BYTES);
        if (!bloom_tex[p]) {
            return false;
        }
    }
    compile_disc_hdr();
    for (p = 1u; p < BLOOM_PASSES; p++) {
        compile_tex_hdr(&hdr_pass[p], p - 1u, PVR_BLEND_ZERO);
    }
    compile_tex_hdr(&hdr_comp, BLOOM_PASSES - 1u, PVR_BLEND_ONE);
    return true;
}

static void bloom_free(void) {
    uint32_t p;

    for (p = 0u; p < BLOOM_PASSES; p++) {
        if (bloom_tex[p]) {
            pvr_mem_free(bloom_tex[p]);
            bloom_tex[p] = NULL;
        }
    }
}

/* The pass list the retained bloom captures. */
static void fill_passes(hacc_bloomret_pass_t *ps) {
    uint32_t p;

    for (p = 0u; p < BLOOM_PASSES; p++) {
        ps[p].tex = bloom_tex[p];
        ps[p].tex_stride_px = BLOOM_TEX_W;
        ps[p].tex_h = BLOOM_TEX_H;
        ps[p].w = pass_w[p];
        ps[p].h = pass_h[p];
        ps[p].hdr = p == 0u ? &hdr_disc : &hdr_pass[p];
        ps[p].u1 = 0.0f;
        ps[p].v1 = 0.0f;
        if (p > 0u) {
            ps[p].u1 = (float)pass_w[p - 1u] / (float)BLOOM_TEX_W;
            ps[p].v1 = (float)pass_h[p - 1u] / (float)BLOOM_TEX_H;
        }
    }
}

/* ---- the light discs ---- */

static uint32_t disc_count(uint32_t f) {
    return (f * DISC_COUNT_STEP) % DISC_COUNT_MOD;
}

static float disc_centre_x(uint32_t f) {
    return DISC_X_FIRST + (float)(f % DISC_TRAVEL_PX);
}

/* Fill the discs of frame f; returns how many there are. */
static uint32_t fill_discs(uint32_t f) {
    const uint32_t n = disc_count(f);
    const float cx = disc_centre_x(f);
    uint32_t s;

    for (s = 0u; s < n; s++) {
        discs[s].x = cx + (float)(s % DISC_COLUMNS) * DISC_X_SPACING - DISC_X_SHIFT;
        discs[s].y = DISC_Y_FIRST + (float)(s / DISC_COLUMNS) * DISC_Y_SPACING;
        discs[s].radius = DISC_RADIUS;
        discs[s].argb = DISC_ARGB;
    }
    return n;
}

/* ---- frames ---- */

static float load_z(uint32_t i) {
    return LOAD_Z_FIRST + (float)i * LOAD_Z_STEP;
}

static void send_load_quad(uint32_t i) {
    hacc_sq_rect(&hdr_load, 0.0f, 0.0f, SCREEN_W, SCREEN_H, load_z(i), 0.0f, 0.0f, 0.0f, 0.0f,
                 LOAD_ARGB, LOAD_ARGB);
}

/* The game's frame: quads sent between slices of CPU work, then the bloom added. */
static void send_frame(bool composite) {
    const uint32_t slice_us = CPU_WORK_US / load_quads;
    uint32_t i;

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_TR_POLY);
    for (i = 0u; i < load_quads; i++) {
        cpu_work(slice_us);
        send_load_quad(i);
    }
    if (composite) {
        hacc_bloomret_composite(&bloom, &hdr_comp, 0.0f, 0.0f, SCREEN_W, SCREEN_H, COMPOSITE_Z,
                                COMPOSITE_ARGB);
    }
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
}

/* One blocking bloom pass as a normal render-to-texture scene. */
static void blocking_pass(uint32_t p, uint32_t n) {
    uint32_t s;

    pvr_scene_begin_rtt(bloom_tex[p], pass_w[p], pass_h[p], BLOOM_TEX_W);
    pvr_list_begin(PVR_LIST_TR_POLY);
    if (p == 0u) {
        for (s = 0u; s < n; s++) {
            const hacc_bloomret_disc_t *d = &discs[s];

            hacc_sq_rect(&hdr_disc, d->x - d->radius, d->y - d->radius, d->x + d->radius,
                         d->y + d->radius, BLOOM_Z, 0.0f, 0.0f, 0.0f, 0.0f, d->argb, d->argb);
        }
    }
    else {
        const float u1 = (float)pass_w[p - 1u] / (float)BLOOM_TEX_W;
        const float v1 = (float)pass_h[p - 1u] / (float)BLOOM_TEX_H;

        hacc_sq_rect(&hdr_pass[p], 0.0f, 0.0f, (float)pass_w[p], (float)pass_h[p], BLOOM_Z,
                     0.0f, 0.0f, u1, v1, 0xffffffffu, 0xffffffffu);
    }
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
}

/* Draw one frame of the given mode. False when a wait failed. */
static bool run_frame(probe_mode_t mode) {
    const uint32_t n = fill_discs(frame_no);
    uint32_t p;

    frame_no++;
    send_frame(mode != MODE_OFF);
    if (mode == MODE_RETAINED) {
        hacc_bloomret_set_discs(&bloom, discs, n);
        return true;
    }
    if (mode == MODE_BLOCKING) {
        if (sh4der_pvrx_wait_idle() != 0) {
            return false;
        }
        for (p = 0u; p < BLOOM_PASSES; p++) {
            blocking_pass(p, n);
        }
    }
    return true;
}

/* Add the period of measured frame at to the statistics. */
static void stats_add(period_stats_t *s, uint32_t us, uint32_t at) {
    s->sum_us += us;
    s->count++;
    if (us > s->worst_us) {
        s->worst_us = us;
        s->worst_at = at;
    }
}

static uint32_t stats_avg(const period_stats_t *s) {
    if (s->count == 0u) {
        return 0u;
    }
    return (uint32_t)(s->sum_us / s->count);
}

/* ---- the live check ---- */

/* Brightness of one RGB565 texel. */
static uint32_t texel_level(uint16_t t) {
    return ((uint32_t)(t >> 11) << 1) + ((t >> 5) & 0x3fu) + ((uint32_t)(t & 0x1fu) << 1);
}

/* Centre x, in pass 0's pixels, of the last target's texels above half its peak. */
static bool glow_centre(float *x_out) {
    const hacc_bloomret_pass_t *last = &bloom.pass[BLOOM_PASSES - 1u];
    const volatile uint16_t *t = (const volatile uint16_t *)bloom_tex[BLOOM_PASSES - 1u];
    uint32_t peak = 0u;
    uint32_t sum = 0u;
    uint32_t sum_x = 0u;
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < last->h; y++) {
        for (x = 0u; x < last->w; x++) {
            const uint32_t v = texel_level(t[y * BLOOM_TEX_W + x]);

            if (v > peak) {
                peak = v;
            }
        }
    }
    if (peak == 0u) {
        return false;
    }
    for (y = 0u; y < last->h; y++) {
        for (x = 0u; x < last->w; x++) {
            const uint32_t v = texel_level(t[y * BLOOM_TEX_W + x]);

            if (2u * v >= peak) {
                sum += v;
                sum_x += v * x;
            }
        }
    }
    *x_out = LIVE_SCALE * (float)sum_x / (float)sum;
    return true;
}

/* Read the glow after the last replay and take a screenshot. False when nothing glows. */
static bool live_sample(const char *shot, float *centre) {
    if (sh4der_pvrx_wait_idle() != 0 || !glow_centre(centre)) {
        return false;
    }
    vid_waitvbl();
    sh4der_netshot(shot);
    return true;
}

/* The live check's progress through the RETAINED mode. */
typedef struct live_state {
    bool have0;
    bool done;
    float c0;
    float e0;
    uint32_t f0;
    uint32_t shot_at[2];
} live_state_t;

/* Print the LIVE result for the second read at frame f. */
static void live_report(const live_state_t *ls, float c1, uint32_t f) {
    const float moved = c1 > ls->c0 ? c1 - ls->c0 : ls->c0 - c1;
    const float e1 = disc_centre_x(f);
    const float expect = e1 > ls->e0 ? e1 - ls->e0 : ls->e0 - e1;

    printf("LIVE glow moved=%lu px (discs moved %lu px) %s\n", (unsigned long)moved,
           (unsigned long)expect, moved > LIVE_MIN_MOVE_PX ? "PASS" : "FAIL static");
}

/*
 * The live check inside the RETAINED loop: a read at the first measured frame from LIVE_T0 with
 * enough discs, and one LIVE_GAP or more frames later. True when a read was taken, so the caller
 * leaves that frame's period out.
 */
static bool live_step(live_state_t *ls, uint32_t measured, uint32_t f) {
    float c = 0.0f;

    if (ls->done || measured < LIVE_T0 || disc_count(f) < LIVE_MIN_DISCS) {
        return false;
    }
    if (ls->have0 && f - ls->f0 < LIVE_GAP) {
        return false;
    }
    if (!bloom.enabled) {
        printf("LIVE FAIL bloom off at frame %lu (faults=%lu)\n", (unsigned long)f,
               (unsigned long)hacc_bloomret_faults(&bloom));
        ls->done = true;
        return false;
    }
    if (!live_sample(ls->have0 ? "retained-t1" : "retained-t0", &c)) {
        printf("LIVE FAIL no glow read at frame %lu\n", (unsigned long)f);
        ls->done = true;
        return true;
    }
    if (!ls->have0) {
        ls->have0 = true;
        ls->c0 = c;
        ls->e0 = disc_centre_x(f);
        ls->f0 = f;
        ls->shot_at[0] = measured;
        return true;
    }
    ls->shot_at[1] = measured;
    live_report(ls, c, f);
    ls->done = true;
    return true;
}

/* Print why the bloom went off, when it did. */
static void print_fault(void) {
    if (hacc_bloomret_faults(&bloom) == 0u) {
        return;
    }
    printf("%s: bloom FAULT: pass %lu ran %lu us without ending, retained bloom off\n",
           PROBE_NAME, (unsigned long)bloom.fault_pass, (unsigned long)bloom.fault_us);
}

/* Run one mode: warm up, measure, print its result line. False when a wait failed. */
static bool run_mode(probe_mode_t mode) {
    period_stats_t s = { 0u, 0u, 0u, 0u };
    live_state_t ls = { false, false, 0.0f, 0.0f, 0u, { 0u, 0u } };
    const uint32_t errs0 = ta_errs;
    uint32_t err_from[TA_ERR_EVENTS];
    uint64_t last = 0u;
    bool skip = false;
    uint32_t f;

    hacc_bloomret_set_enabled(&bloom, mode == MODE_RETAINED);
    snap_ta_errs(err_from);
    printf("%s: sending\n", mode_name[mode]);
    for (f = 0u; f <= WARMUP_FRAMES + MEASURED_FRAMES; f++) {
        const uint32_t frame = frame_no;
        uint64_t now;

        if (!run_frame(mode)) {
            return false;
        }
        now = timer_us_gettime64();
        if (f > WARMUP_FRAMES && !skip) {
            stats_add(&s, (uint32_t)(now - last), f - WARMUP_FRAMES);
        }
        skip = false;
        if (mode == MODE_RETAINED && f > WARMUP_FRAMES) {
            skip = live_step(&ls, f - WARMUP_FRAMES, frame);
            now = timer_us_gettime64();
        }
        last = now;
    }
    if (mode == MODE_RETAINED && !ls.done) {
        printf("LIVE FAIL no read taken (first read %s)\n", ls.have0 ? "taken" : "missing");
    }
    printf("%s: frames=%lu period avg=%lu worst=%lu us ta_errs=%lu faults=%lu replays=%lu\n",
           mode_name[mode], (unsigned long)s.count, (unsigned long)stats_avg(&s),
           (unsigned long)s.worst_us, (unsigned long)(ta_errs - errs0),
           (unsigned long)hacc_bloomret_faults(&bloom),
           (unsigned long)hacc_bloomret_replays(&bloom));
    printf("%s: worst at measured frame %lu", mode_name[mode], (unsigned long)s.worst_at);
    if (mode == MODE_RETAINED) {
        printf(", shots after measured frames %lu and %lu (their own periods left out)",
               (unsigned long)ls.shot_at[0], (unsigned long)ls.shot_at[1]);
    }
    printf("\n");
    print_ta_errs(mode_name[mode], "probe load, not the bloom", err_from);
    print_fault();
    return sh4der_pvrx_wait_idle() == 0;
}

/* ---- the full 52-disc comparison ---- */

#define FULL_COLUMNS        13u
#define FULL_X_FIRST        4.0f
#define FULL_X_STEP         7.0f
#define FULL_Y_FIRST        8.0f
#define FULL_Y_STEP         16.0f
#define FULL_RADIUS         3.0f
#define FULL_TEXELS         (BLOOM_TEX_W * BLOOM_TEX_H)

static uint16_t full_ret0[FULL_TEXELS] __attribute__((aligned(32)));
static uint16_t full_ret4[FULL_TEXELS] __attribute__((aligned(32)));
static uint16_t full_blk0[FULL_TEXELS] __attribute__((aligned(32)));
static uint16_t full_blk4[FULL_TEXELS] __attribute__((aligned(32)));

/* All 52 slots on a 13 x 4 grid over pass 0, each disc apart from the others. */
static void fill_full_discs(void) {
    uint32_t s;

    for (s = 0u; s < HACC_BLOOMRET_DISC_SLOTS; s++) {
        discs[s].x = FULL_X_FIRST + (float)(s % FULL_COLUMNS) * FULL_X_STEP;
        discs[s].y = FULL_Y_FIRST + (float)(s / FULL_COLUMNS) * FULL_Y_STEP;
        discs[s].radius = FULL_RADIUS;
        discs[s].argb = DISC_ARGB;
    }
}

/* Copy bloom targets 0 and the last out of video memory. */
static void read_targets(uint16_t *t0, uint16_t *t_last) {
    shz_memcpy4(t0, (const void *)bloom_tex[0], BLOOM_TEX_BYTES);
    shz_memcpy4(t_last, (const void *)bloom_tex[BLOOM_PASSES - 1u], BLOOM_TEX_BYTES);
}

/* Largest difference of one RGB565 channel between two texels. */
static uint32_t texel_diff(uint16_t a, uint16_t b) {
    const int32_t dr = (int32_t)(a >> 11) - (int32_t)(b >> 11);
    const int32_t dg = (int32_t)((a >> 5) & 0x3fu) - (int32_t)((b >> 5) & 0x3fu);
    const int32_t db = (int32_t)(a & 0x1fu) - (int32_t)(b & 0x1fu);
    uint32_t m = (uint32_t)(dr < 0 ? -dr : dr);

    if ((uint32_t)(dg < 0 ? -dg : dg) > m) {
        m = (uint32_t)(dg < 0 ? -dg : dg);
    }
    if ((uint32_t)(db < 0 ? -db : db) > m) {
        m = (uint32_t)(db < 0 ? -db : db);
    }
    return m;
}

/* Count the texels of pass p's picture that differ, and the largest difference. */
static uint32_t compare_pass(const uint16_t *a, const uint16_t *b, uint32_t p, uint32_t *max) {
    uint32_t n = 0u;
    uint32_t x;
    uint32_t y;

    *max = 0u;
    for (y = 0u; y < pass_h[p]; y++) {
        for (x = 0u; x < pass_w[p]; x++) {
            const uint32_t d = texel_diff(a[y * BLOOM_TEX_W + x], b[y * BLOOM_TEX_W + x]);

            if (d != 0u) {
                n++;
            }
            if (d > *max) {
                *max = d;
            }
        }
    }
    return n;
}

/* One more screen frame so the shot shows this bloom, then the shot. */
static void full_shot(const char *name) {
    send_frame(true);
    sh4der_pvrx_wait_idle();
    vid_waitvbl();
    sh4der_netshot(name);
}

/* The 52 discs through the retained replay. False when the bloom is off. */
static bool full_retained(void) {
    if (!bloom.enabled) {
        printf("FULL52 FAIL bloom off (faults=%lu)\n",
               (unsigned long)hacc_bloomret_faults(&bloom));
        return false;
    }
    sh4der_pvrx_wait_idle();
    hacc_bloomret_set_discs(&bloom, discs, HACC_BLOOMRET_DISC_SLOTS);
    send_frame(true);
    sh4der_pvrx_wait_idle();
    read_targets(full_ret0, full_ret4);
    full_shot("full-retained");
    return true;
}

/* The same 52 discs as normal render-to-texture scenes. */
static void full_blocking(void) {
    uint32_t p;

    hacc_bloomret_set_enabled(&bloom, false);
    send_frame(true);
    sh4der_pvrx_wait_idle();
    for (p = 0u; p < BLOOM_PASSES; p++) {
        blocking_pass(p, HACC_BLOOMRET_DISC_SLOTS);
    }
    sh4der_pvrx_wait_idle();
    read_targets(full_blk0, full_blk4);
    full_shot("full-blocking");
}

/* Render the 52-disc frame both ways and compare the first and the last bloom target. */
static void full_check(void) {
    uint32_t max0;
    uint32_t max4;
    uint32_t n0;
    uint32_t n4;

    fill_full_discs();
    if (!full_retained()) {
        return;
    }
    full_blocking();
    n0 = compare_pass(full_ret0, full_blk0, 0u, &max0);
    n4 = compare_pass(full_ret4, full_blk4, BLOOM_PASSES - 1u, &max4);
    printf("FULL52 pass0 differ=%lu max=%lu, final differ=%lu max=%lu %s\n",
           (unsigned long)n0, (unsigned long)max0, (unsigned long)n4, (unsigned long)max4,
           (n0 == 0u && n4 == 0u) ? "PASS" : "FAIL");
}

/* ---- set-up ---- */

/* Render CAL_QUADS quads alone and set the quad count that gives about GPU_TARGET_US. */
static bool calibrate_load(void) {
    pvr_stats_t st;
    uint32_t per_quad_us;
    uint32_t i;

    load_quads = CAL_QUADS;
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_TR_POLY);
    for (i = 0u; i < CAL_QUADS; i++) {
        send_load_quad(i);
    }
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    if (sh4der_pvrx_wait_idle() != 0 || pvr_get_stats(&st) != 0) {
        return false;
    }
    per_quad_us = (uint32_t)(st.rnd_last_time / HACC_NS_PER_US) / CAL_QUADS;
    if (per_quad_us == 0u) {
        per_quad_us = 1u;
    }
    load_quads = GPU_TARGET_US / per_quad_us;
    if (load_quads < 1u) {
        load_quads = 1u;
    }
    if (load_quads > MAX_QUADS) {
        load_quads = MAX_QUADS;
    }
    printf("%s: one quad %lu us, %lu quads a frame (chip about %lu us)\n", PROBE_NAME,
           (unsigned long)per_quad_us, (unsigned long)load_quads,
           (unsigned long)(per_quad_us * load_quads));
    return true;
}

/* Names of the init failure reasons, in hacc_bloomret_fail_t order. */
static const char *const fail_name[] = {
    "ok",
    "bad arguments (passes, pass, width)",
    "unused",
    "unused",
    "block allocation failed (bytes)",
    "block does not fit its pool block (pool offset, block offset, bytes)",
    "pass target below its grid rows (pass, texture offset, bytes needed)",
    "TA list done timeout list=TR (vertex pos, list pos in words, us)",
    "parameters out of range (bytes used, limit)",
    "fifth marker for a slot (slot, offset)",
    "slot does not show four markers (slot, found)",
    "bad slot stride (slot 0 offset, slot 1 offset)",
    "header too long (header words, first vertex offset)",
    "marker check (slot, offset, read; expected below)",
    "test render of pass 0 timed out (us)",
    "test render of pass 0 left its target black (texel)"
};

/* The tile accelerator's registers at one moment of the capture. */
static void print_ta(const char *when, const hacc_bloomret_ta_regs_t *r) {
    printf("capture: TA %s opb_start=%08lx vtx_start=%08lx vtx_end=%08lx vtx_pos=%08lx "
           "isp_base=%08lx\n", when, (unsigned long)r->opb_start, (unsigned long)r->vtx_start,
           (unsigned long)r->vtx_end, (unsigned long)r->vtx_pos, (unsigned long)r->isp_base);
    printf("capture: TA %s opb_pos=%08lx opb_end=%08lx\n", when, (unsigned long)r->opb_pos,
           (unsigned long)r->opb_end);
}

/* The first words of the captured parameters, eight to a line. */
static void print_dump(const hacc_bloomret_diag_t *d) {
    uint32_t i;

    for (i = 0u; i + 8u <= d->dump_words; i += 8u) {
        printf("capture: +%03lx %08lx %08lx %08lx %08lx %08lx %08lx %08lx %08lx\n",
               (unsigned long)(i * 4u), (unsigned long)d->dump[i],
               (unsigned long)d->dump[i + 1u], (unsigned long)d->dump[i + 2u],
               (unsigned long)d->dump[i + 3u], (unsigned long)d->dump[i + 4u],
               (unsigned long)d->dump[i + 5u], (unsigned long)d->dump[i + 6u],
               (unsigned long)d->dump[i + 7u]);
    }
}

/* Everything init saw. */
static void print_diag(void) {
    const hacc_bloomret_diag_t *d = &bloom.diag;
    const uint32_t names = (uint32_t)(sizeof(fail_name) / sizeof(fail_name[0]));
    const char *why = (uint32_t)d->fail < names ? fail_name[d->fail] : "unknown";
    printf("capture: block=%08lx param_base=%08lx (offset %08lx) pool block=%08lx\n",
           (unsigned long)bloom.base, (unsigned long)bloom.param_base,
           (unsigned long)(bloom.base - bloom.param_base),
           (unsigned long)(uintptr_t)bloom.pool_block);
    printf("capture: result %lu %s a=%08lx b=%08lx c=%08lx expected=%08lx\n",
           (unsigned long)d->fail, why, (unsigned long)d->a, (unsigned long)d->b,
           (unsigned long)d->c, (unsigned long)d->expect);
    printf("capture: listed=%lu vtx_pos=%08lx\n", (unsigned long)bloom.capture_done,
           (unsigned long)bloom.capture_vtx_pos);
    print_ta("before", &d->ta_before);
    print_ta("listed", &d->ta_listed);
    print_ta("after ", &d->ta_after);
    print_dump(d);
}

/* Capture the retained bloom while KallistiOS is idle. */
static bool bloom_capture(void) {
    hacc_bloomret_pass_t ps[BLOOM_PASSES];
    const uint32_t none[TA_ERR_EVENTS] = { 0u, 0u, 0u, 0u };
    bool ok;

    fill_passes(ps);
    ok = hacc_bloomret_init(&bloom, ps, BLOOM_PASSES, true);
    print_diag();
    print_ta_errs("capture", "bloom capture", none);
    if (!ok) {
        return false;
    }
    printf("%s: captured, disc stride %lu header words %lu\n", PROBE_NAME,
           (unsigned long)bloom.discs.stride, (unsigned long)bloom.discs.hdr_words);
    return true;
}

/* Run the modes in order; RETAINED only when the capture worked. */
static void run_all_modes(bool retained) {
    uint32_t m;

    for (m = 0u; m < (uint32_t)MODE_COUNT; m++) {
        if (m == (uint32_t)MODE_RETAINED && !retained) {
            printf("%s: skipped, capture failed\n", mode_name[m]);
            continue;
        }
        if (!run_mode((probe_mode_t)m)) {
            printf("%s: %s FAILED\n", PROBE_NAME, mode_name[m]);
            return;
        }
        if (m == (uint32_t)MODE_RETAINED) {
            full_check();
            hacc_bloomret_set_enabled(&bloom, false);
        }
    }
}

int main(void) {
    pvr_init_params_t params = {
        .opb_sizes = { PVR_BINSIZE_32, PVR_BINSIZE_0, PVR_BINSIZE_32, PVR_BINSIZE_0,
                       PVR_BINSIZE_0 },
        .vertex_buf_size = VBUF_BYTES,
        .autosort_disabled = 1,
        .opb_overflow_count = OPB_OVERFLOW
    };
    bool started = false;

    PROBE_RESET_INSTALL();
    pvr_init(&params);
    sh4der_netshot_files(SHOT_PREFIX);
    compile_load_hdr();
    printf("%s: start\n", PROBE_NAME);
    ta_err_hook(true);

    if (!bloom_alloc()) {
        printf("%s: VRAM alloc FAILED\n", PROBE_NAME);
    }
    else {
        if (!bloom_capture()) {
            printf("%s: capture FAILED, running OFF and BLOCKING only\n", PROBE_NAME);
        }
        sh4der_pvrx_wait_hook(1);
        started = hacc_bloomret_start(&bloom);
        if (bloom.ready && !started) {
            printf("%s: start FAILED, running OFF and BLOCKING only\n", PROBE_NAME);
        }
        if (!calibrate_load()) {
            printf("%s: calibration FAILED\n", PROBE_NAME);
        }
        else {
            run_all_modes(started);
        }
        sh4der_pvrx_wait_idle();
        hacc_bloomret_stop(&bloom);
    }

    sh4der_pvrx_wait_idle();
    ta_err_hook(false);
    bloom_free();
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    printf("%s: clean exit (faults=%lu)\n", PROBE_NAME,
           (unsigned long)hacc_bloomret_faults(&bloom));
    return 0;
}
