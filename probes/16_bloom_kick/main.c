/*
 * Probe 16 (Bloom kick): does running the bloom between frames give the game its overlap back?
 *
 * A game that keeps the CPU and the chip busy at the same time builds frame N+1 while the chip
 * draws frame N. A render-to-texture pass, such as each of the bloom's five passes, needs a tile
 * accelerator buffer and an idle chip, so when it runs after the frame is sent it waits for the
 * whole render. This probe imitates such a game: about 28 ms of CPU work and about 25 ms of
 * chip work a frame, the chip work being full-screen translucent quads. It runs three modes, each
 * announced with "<mode>: sending" and ending with one result line:
 *
 * 1 OFF       the game's own order with no bloom: the frame's quads are sent to the chip while
 *             the CPU works, then the scene is finished.
 * 2 BLOCKING  the same order with five bloom-sized render-to-texture passes after the scene.
 * 3 ORDERED   include/hacc/core/frame_order.h: the frame is built in RAM while the CPU works,
 *             then the probe waits for the last render, runs the five passes, and sends the
 *             frame in one burst.
 *
 * Each result line gives the frame period (time between finished frames), average and worst,
 * in microseconds. The probe ends by itself and gives the console back.
 *
 * File: probes/16_bloom_kick/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <kos.h>
#include <arch/timer.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_sqsend.h"
#include "sh4der_tilecut.h"
#include "hacc/hacc.h"
#include "hacc/core/frame_order.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define PROBE_NAME          "probe16_bloom_kick"

/* The screen and its tiles. */
#define SCREEN_W            640.0f
#define SCREEN_H            480.0f
#define SCREEN_TW           20u
#define SCREEN_TH           15u
#define TILE_PX             32u

/* The imitated game: CPU work and chip work for each frame. */
#define CPU_WORK_US         28000u
#define GPU_TARGET_US       25000u

/* Quads sent to find the cost of one full-screen quad, and the most a frame may use. */
#define CAL_QUADS           4u
#define MAX_QUADS           28u
#define LOAD_Z_FIRST        1.0f
#define LOAD_Z_STEP         0.01f
#define LOAD_ARGB           0x10ffffffu

/* Frames thrown away at the start of a mode, and frames measured. */
#define WARMUP_FRAMES       10u
#define MEASURED_FRAMES     90u

/* The bloom-sized passes: five targets of 128 x 128 RGB565, each pass reading the one before. */
#define BLOOM_PASSES        5u
#define BLOOM_TEX_SIDE      128u
#define BLOOM_TEX_BYTES     (BLOOM_TEX_SIDE * BLOOM_TEX_SIDE * 2u)
#define BLOOM_Z             1.0f
#define BLOOM_ARGB          0xffffffffu

/* RAM for one frame's records in the ordered mode: a header and four vertices a quad. */
#define RECORDS_PER_QUAD    5u
#define RAM_LIST_BYTES      (MAX_QUADS * RECORDS_PER_QUAD * HACC_TA_RECORD_BYTES)

#define VBUF_BYTES          (512u * 1024u)
#define OPB_OVERFLOW        4

/* The three ways the probe orders a frame. */
typedef enum probe_mode {
    MODE_OFF = 0,
    MODE_BLOCKING,
    MODE_ORDERED,
    MODE_COUNT
} probe_mode_t;

/* Frame period statistics for one mode. */
typedef struct period_stats {
    uint64_t sum_us;
    uint32_t worst_us;
    uint32_t count;
} period_stats_t;

static const char *const mode_name[MODE_COUNT] = { "1 OFF", "2 BLOCKING", "3 ORDERED" };

/* Width and height of each bloom pass. */
static const uint32_t pass_w[BLOOM_PASSES] = { 96u, 48u, 24u, 12u, 48u };
static const uint32_t pass_h[BLOOM_PASSES] = { 64u, 32u, 16u, 8u, 32u };

static sh4der_tilecut_t cut;
static pvr_ptr_t bloom_tex[BLOOM_PASSES];
static pvr_poly_hdr_t hdr_bloom[BLOOM_PASSES];
/* 32-byte aligned for shz_memcpy32 into the RAM list. */
static pvr_poly_hdr_t hdr_load __attribute__((aligned(32)));
static uint32_t load_quads = CAL_QUADS;
static uint32_t passes_refused;
static bool chip_failed;

static hacc_ram_list_t ram_tr;
static uint8_t ram_tr_data[RAM_LIST_BYTES] __attribute__((aligned(32)));

/* Spin the CPU for us microseconds, as the game's own work would. */
static void cpu_work(uint32_t us) {
    const uint64_t t0 = timer_us_gettime64();

    while (timer_us_gettime64() - t0 < us) {
    }
}

/* Compile the translucent, untextured header of the full-screen load quads. */
static void compile_load_hdr(void) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    pvr_poly_compile(&hdr_load, &cxt);
}

/* Compile the header of pass p, which reads the target of the pass before it. */
static void compile_bloom_hdr(uint32_t p) {
    const uint32_t src = (p + BLOOM_PASSES - 1u) % BLOOM_PASSES;
    const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, fmt, (int)BLOOM_TEX_SIDE, (int)BLOOM_TEX_SIDE,
                     bloom_tex[src], PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ZERO;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_compile(&hdr_bloom[p], &cxt);
}

/* Allocate the five targets and compile their headers. False when video memory is full. */
static bool bloom_init(void) {
    uint32_t p;

    for (p = 0u; p < BLOOM_PASSES; p++) {
        bloom_tex[p] = pvr_mem_malloc(BLOOM_TEX_BYTES);
        if (!bloom_tex[p]) {
            return false;
        }
    }
    for (p = 0u; p < BLOOM_PASSES; p++) {
        compile_bloom_hdr(p);
    }
    return true;
}

/* Free whatever bloom_init allocated. */
static void bloom_free(void) {
    uint32_t p;

    for (p = 0u; p < BLOOM_PASSES; p++) {
        if (bloom_tex[p]) {
            pvr_mem_free(bloom_tex[p]);
            bloom_tex[p] = NULL;
        }
    }
}

/* Tile rows a pass renders: its height plus the guard rows, rounded up to whole tiles. */
static uint32_t pass_tile_rows(uint32_t h) {
    return (h + HACC_PVR021_GUARD_ROWS + TILE_PX - 1u) / TILE_PX;
}

/* Run one bloom pass. False when its end failed: the caller must stop drawing. */
static bool run_bloom_pass(uint32_t p) {
    const uint32_t tw = (pass_w[p] + TILE_PX - 1u) / TILE_PX;
    hacc_rtt_pass_t pass;

    if (!hacc_rtt_begin(&cut, &pass, bloom_tex[p], pass_w[p], pass_h[p], BLOOM_TEX_SIDE, tw,
                        pass_tile_rows(pass_h[p]))) {
        passes_refused++;
        return hacc_rtt_end(&cut, &pass, NULL, NULL);
    }
    pvr_list_begin(PVR_LIST_TR_POLY);
    hacc_sq_rect(&hdr_bloom[p], 0.0f, 0.0f, (float)pass_w[p], (float)pass_h[p], BLOOM_Z,
                 0.0f, 0.0f, 1.0f, 1.0f, BLOOM_ARGB, BLOOM_ARGB);
    pvr_list_finish();
    return hacc_rtt_end(&cut, &pass, NULL, NULL);
}

/* Run all five bloom passes with the chip idle. False on a failed pass. */
static bool run_bloom(void) {
    uint32_t p;

    sh4der_tilecut_find(&cut);
    for (p = 0u; p < BLOOM_PASSES; p++) {
        if (!run_bloom_pass(p)) {
            printf("%s: bloom pass %lu FAILED\n", PROBE_NAME, (unsigned long)p);
            return false;
        }
    }
    return true;
}

/* Depth of load quad i: each one a little nearer, so all are drawn in order. */
static float load_z(uint32_t i) {
    return LOAD_Z_FIRST + (float)i * LOAD_Z_STEP;
}

/* Send load quad i straight to the chip. */
static void send_load_quad(uint32_t i) {
    hacc_sq_rect(&hdr_load, 0.0f, 0.0f, SCREEN_W, SCREEN_H, load_z(i), 0.0f, 0.0f, 0.0f, 0.0f,
                 LOAD_ARGB, LOAD_ARGB);
}

/* Fill one vertex of a load quad. */
static void put_load_vertex(pvr_vertex_t *v, uint32_t flags, float x, float y, float z) {
    v->flags = flags;
    v->x = x;
    v->y = y;
    v->z = z;
    v->u = 0.0f;
    v->v = 0.0f;
    v->argb = LOAD_ARGB;
    v->oargb = 0u;
}

/* Write load quad i into the RAM list: its header, then four vertices as one strip. */
static bool put_load_quad(uint32_t i) {
    pvr_poly_hdr_t *hdr = (pvr_poly_hdr_t *)hacc_ram_list_reserve(&ram_tr, RECORDS_PER_QUAD);
    pvr_vertex_t *v;
    const float z = load_z(i);

    if (!hdr) {
        return false;
    }
    shz_memcpy32(hdr, &hdr_load, sizeof(hdr_load));
    v = (pvr_vertex_t *)(void *)(hdr + 1);
    put_load_vertex(&v[0], PVR_CMD_VERTEX, 0.0f, 0.0f, z);
    put_load_vertex(&v[1], PVR_CMD_VERTEX, SCREEN_W, 0.0f, z);
    put_load_vertex(&v[2], PVR_CMD_VERTEX, 0.0f, SCREEN_H, z);
    put_load_vertex(&v[3], PVR_CMD_VERTEX_EOL, SCREEN_W, SCREEN_H, z);
    return true;
}

/* The game's own order: the quads go to the chip between slices of CPU work. */
static void send_frame_direct(void) {
    const uint32_t slice_us = CPU_WORK_US / load_quads;
    uint32_t i;

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_TR_POLY);
    for (i = 0u; i < load_quads; i++) {
        cpu_work(slice_us);
        send_load_quad(i);
    }
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
}

/* Frame for modes 1 and 2. Mode 2 waits for the chip, then runs the bloom. */
static bool frame_direct(bool bloom) {
    send_frame_direct();
    if (!bloom) {
        return true;
    }
    if (sh4der_pvrx_wait_idle() != 0) {
        printf("%s: wait before bloom FAILED\n", PROBE_NAME);
        return false;
    }
    return run_bloom();
}

/* Frame for mode 3: build in RAM while working, wait, bloom, then one burst. */
static bool frame_ordered(void) {
    const uint32_t slice_us = CPU_WORK_US / load_quads;
    uint32_t i;

    hacc_ram_list_reset(&ram_tr);
    for (i = 0u; i < load_quads; i++) {
        cpu_work(slice_us);
        if (!put_load_quad(i)) {
            printf("%s: RAM list full\n", PROBE_NAME);
            return false;
        }
    }
    if (!hacc_frame_wait_render()) {
        printf("%s: wait for render FAILED\n", PROBE_NAME);
        return false;
    }
    if (!run_bloom()) {
        return false;
    }
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_TR_POLY);
    hacc_ram_list_send(&ram_tr);
    pvr_list_finish();
    sh4der_pvrx_scene_finish();
    return true;
}

/* Draw one frame of the given mode. False when the chip failed. */
static bool run_frame(probe_mode_t mode) {
    if (mode == MODE_ORDERED) {
        return frame_ordered();
    }
    return frame_direct(mode == MODE_BLOCKING);
}

/* Add one frame period to the statistics. */
static void stats_add(period_stats_t *s, uint32_t us) {
    s->sum_us += us;
    s->count++;
    if (us > s->worst_us) {
        s->worst_us = us;
    }
}

/* Average frame period, or 0 when nothing was measured. */
static uint32_t stats_avg(const period_stats_t *s) {
    if (s->count == 0u) {
        return 0u;
    }
    return (uint32_t)(s->sum_us / s->count);
}

/* Run one mode: warm up, measure, print its result line. False when the chip failed. */
static bool run_mode(probe_mode_t mode) {
    period_stats_t s = { 0u, 0u, 0u };
    uint64_t last = 0u;
    uint32_t f;

    printf("%s: sending\n", mode_name[mode]);
    for (f = 0u; f < WARMUP_FRAMES + MEASURED_FRAMES; f++) {
        uint64_t now;

        if (!run_frame(mode)) {
            return false;
        }
        now = timer_us_gettime64();
        if (f > WARMUP_FRAMES) {
            stats_add(&s, (uint32_t)(now - last));
        }
        last = now;
    }
    printf("%s: frames=%lu period avg=%lu worst=%lu us quads=%lu refused=%lu\n",
           mode_name[mode], (unsigned long)s.count, (unsigned long)stats_avg(&s),
           (unsigned long)s.worst_us, (unsigned long)load_quads,
           (unsigned long)passes_refused);
    passes_refused = 0u;
    return sh4der_pvrx_wait_idle() == 0;
}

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

/* Run the three modes in order, stopping at the first failure. */
static void run_all_modes(void) {
    uint32_t m;

    for (m = 0u; m < (uint32_t)MODE_COUNT; m++) {
        if (!run_mode((probe_mode_t)m)) {
            printf("%s: %s FAILED\n", PROBE_NAME, mode_name[m]);
            chip_failed = true;
            return;
        }
    }
}

int main(void) {
    pvr_init_params_t params = {
        .opb_sizes = { PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_32, PVR_BINSIZE_0,
                       PVR_BINSIZE_0 },
        .vertex_buf_size = VBUF_BYTES,
        .autosort_disabled = 1,
        .opb_overflow_count = OPB_OVERFLOW
    };

    sh4der_reset_install();
    pvr_init(&params);
    sh4der_pvrx_wait_hook(1);
    sh4der_tilecut_init(&cut, SCREEN_TW, SCREEN_TH);
    hacc_ram_list_init(&ram_tr, ram_tr_data, RAM_LIST_BYTES);
    compile_load_hdr();
    printf("%s: start\n", PROBE_NAME);

    if (!bloom_init()) {
        printf("%s: VRAM alloc FAILED\n", PROBE_NAME);
    }
    else if (!calibrate_load()) {
        printf("%s: calibration FAILED\n", PROBE_NAME);
    }
    else {
        run_all_modes();
    }

    if (!chip_failed) {
        sh4der_pvrx_wait_idle();
    }
    bloom_free();
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    printf("%s: clean exit\n", PROBE_NAME);
    return 0;
}
