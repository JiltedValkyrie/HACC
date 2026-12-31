/* HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 * Benchmark Regular (Bump ON), Fused (Bump ON), and Palette (Bump OFF/ON) on a cube sweep.
 */
#include <kos.h>
#include <arch/timer.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "hacc/ui/perf_hud.h"
#include "hacc/core/palette_format.h"
#include "layers.h"
#include "ui.h"

enum {
    SWEEP_FRAMES = 180u,
    CAL_PAIRS = 12u,
    NS_PER_USEC = 1000u,
    PVR_VERTEX_BUF_BYTES = 512u * 1024u,
    PVR_OVERFLOW_COUNT = 3u
};

#define BG_COLOR_R 0.035f
#define BG_COLOR_G 0.055f
#define BG_COLOR_B 0.09f
#define HUD_OVERLAY_Z 100.0f
#define FPS_TENTHS_SCALE 10000000ull

static hacc_hud_t perf_hud;

_Static_assert(BLEND_CASE_COUNT == UI_RESULT_COUNT, "Show each timing row exactly once");

static uint32_t buttons(void) {
    maple_device_t *pad = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
    const cont_state_t *state = pad ? maple_dev_status(pad) : NULL;
    return state ? state->buttons : 0u;
}

static bool finish_frame(void) {
    pvr_list_finish();
    return sh4der_pvrx_scene_finish() >= 0 && sh4der_pvrx_wait_idle() == 0;
}

/* Read the completed frame before submitting any more geometry. */
static bool sample_frame(uint32_t case_index,
                         uint32_t frame,
                         bool overlay,
                         blend_result_t *out) {
    const float angle = (float)frame * (SHZ_F_TAU / (float)SWEEP_FRAMES);
    pvr_stats_t stats;
    const uint64_t begin = timer_us_gettime64();
    if (!scene_draw(angle, case_index)) {
        printf("Cube outside fast path. Discarding the sweep.\n");
        return false;
    }
    out->cpu_us = (uint32_t)(timer_us_gettime64() - begin);
    out->vertices = scene_vertices(case_index);
    if (overlay) {
        const uint32_t progress = (frame + 1u) * UI_PROGRESS_MAX / SWEEP_FRAMES;
        ui_live(&perf_hud, case_index, out->vertices, progress);
        hacc_hud_draw(&perf_hud, HUD_OVERLAY_Z);
    }
    if (!finish_frame() || pvr_get_stats(&stats) != 0) {
        return false;
    }
    out->gpu_us = (uint32_t)(stats.rnd_last_time / NS_PER_USEC);
    return true;
}

/* Match pose and list order for each HUD calibration pair. */
static bool calibrate(uint32_t case_index) {
    blend_result_t bare;
    blend_result_t shown;
    uint32_t base = 0u;
    uint32_t total = 0u;
    for (uint32_t i = 0u; i < CAL_PAIRS; ++i) {
        if (!sample_frame(case_index, i, false, &bare) ||
            !sample_frame(case_index, i, true, &shown)) {
            return false;
        }
        base += bare.gpu_us;
        total += shown.gpu_us;
    }
    hacc_hud_set_gpu_discount(&perf_hud, total > base ? (total - base) / CAL_PAIRS : 0u);
    return true;
}

static uint32_t wall_rate(uint32_t frames, uint64_t start) {
    const uint64_t elapsed = timer_us_gettime64() - start;
    return elapsed ? (uint32_t)(FPS_TENTHS_SCALE * (uint64_t)frames / elapsed) : 0u;
}

/* Repeat the visible rotation without any UI submissions for the final charts. */
static bool sweep(uint32_t case_index, bool overlay, blend_result_t *row) {
    blend_result_t sample;
    uint32_t cpu = 0u;
    uint32_t gpu = 0u;
    const uint64_t start = timer_us_gettime64();
    for (uint32_t i = 0u; i < SWEEP_FRAMES; ++i) {
        if (buttons() & CONT_START) {
            return false;
        }
        if (!sample_frame(case_index, i, overlay, &sample)) {
            printf("Material blend frame failed at %lu/%lu\n",
                   (unsigned long)case_index, (unsigned long)i);
            return false;
        }
        cpu += sample.cpu_us;
        gpu += sample.gpu_us;
        if (overlay) {
            hacc_hud_sample(&perf_hud, timer_us_gettime64(), sample.cpu_us, sample.gpu_us,
                            wall_rate(i + 1u, start));
        }
    }
    row->fps_x10 = wall_rate(SWEEP_FRAMES, start);
    row->cpu_us = cpu / SWEEP_FRAMES;
    row->gpu_us = gpu / SWEEP_FRAMES;
    row->vertices = sample.vertices;
    return true;
}

static bool results_screen(const blend_result_t *rows) {
    uint32_t previous = buttons();
    for (;;) {
        const uint32_t held = buttons();
        if (held & CONT_START) {
            return false;
        }
        if ((held & ~previous) & CONT_A) {
            return true;
        }
        previous = held;
        sh4der_pvrx_scene_begin();
        pvr_list_begin(PVR_LIST_OP_POLY);
        pvr_list_finish();
        pvr_list_begin(PVR_LIST_TR_POLY);
        ui_results(&perf_hud, rows);
        if (!finish_frame()) {
            return false;
        }
    }
}

static void benchmark(void) {
    blend_result_t rows[BLEND_CASE_COUNT];
    do {
        printf("case,mode,bump,cpu_us,gpu_us,fps_x10,vertices\n");
        for (uint32_t i = 0u; i < BLEND_CASE_COUNT; ++i) {
            blend_result_t *row = &rows[i];
            const blend_case_t *spec = &blend_cases[i];
            if (!calibrate(i) || !sweep(i, true, row) || !sweep(i, false, row)) {
                return;
            }
            printf("%lu,%s,%u,%lu,%lu,%lu,%lu\n",
                   (unsigned long)i,
                   spec->name,
                   spec->bump ? 1u : 0u,
                   (unsigned long)row->cpu_us,
                   (unsigned long)row->gpu_us,
                   (unsigned long)row->fps_x10,
                   (unsigned long)row->vertices);
        }
    } while (results_screen(rows));
}

int main(void) {
    pvr_init_params_t params = {
        .opb_sizes = { PVR_BINSIZE_16, 0, PVR_BINSIZE_32, 0, 0 },
        .vertex_buf_size = PVR_VERTEX_BUF_BYTES,
        .autosort_disabled = 1,
        .opb_overflow_count = PVR_OVERFLOW_COUNT
    };
    sh4der_reset_install();
    if (pvr_init(&params) != 0) {
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(BG_COLOR_R, BG_COLOR_G, BG_COLOR_B);
    hacc_palette_format_set(HACC_PALETTE_ARGB8888);
    const bool ready = hacc_hud_init(&perf_hud) && scene_init() && layers_init()
                       && palette_init();
    if (ready) {
        benchmark();
    } else {
        printf("Material blend initialization failed\n");
    }
    sh4der_pvrx_wait_idle();
    palette_free();
    layers_free();
    scene_free();
    hacc_hud_shutdown(&perf_hud);
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    return ready ? 0 : 1;
}
