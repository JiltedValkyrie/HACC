/* HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 * Alternate source banks. The black frame should show only the preceding bright blocks. */
#include <kos.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_netload.h"
#include "hacc/effects/post/bloom.h"

static hacc_bloom_t bloom;
static pvr_poly_hdr_t clear_hdr;

static void block(float x, float y, float right, float bottom, uint32_t colour) {
    hacc_sq_rect(&bloom.alu.hdr_col_add_r0, x, y, right, bottom, 2.0f,
                 0, 0, 1, 1, colour, colour);
}

static bool frame(bool source, bool enable) {
    if (sh4der_pvrx_wait_ready_poll(SH4DER_PVRX_WAIT_US)) {
        return false;
    }
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    sh4der_pvrx_clear(&clear_hdr, 0, 0, 640, 480, 0xff000000u);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    if (source) {
        block(16, 16, 144, 144, 0xffff0000u);
        block(272, 192, 368, 288, 0xffffffffu);
        block(496, 336, 624, 464, 0xff00ff00u);
    }
    const bool ok = !enable || hacc_bloom_draw(&bloom, 10.0f, 0xffffffffu);
    pvr_list_finish();
    return sh4der_pvrx_scene_finish() == 0 && ok;
}

static bool capture(const char *name) {
    if (!frame(true, false) || !frame(false, true) || sh4der_pvrx_wait_idle()) {
        return false;
    }
    /* The screenshot reads scanout after the pending page flip. */
    thd_sleep(40);
    return sh4der_netshot(name) >= 0;
}

static bool measure(bool enable) {
    const unsigned count = 60u;
    uint64_t gpu = 0;
    const uint64_t start = timer_us_gettime64();
    for (unsigned i = 0; i < count; ++i) {
        pvr_stats_t stats;
        if (!frame(true, enable) || pvr_get_stats(&stats)) {
            return false;
        }
        if (i >= 2u) {
            gpu += stats.rnd_last_time;
        }
    }
    const uint64_t elapsed = timer_us_gettime64() - start;
    printf("bloom %u frame_us=%lu gpu_us=%lu\n", (unsigned)enable,
           (unsigned long)(elapsed / count), (unsigned long)(gpu / (count - 2u) / 1000u));
    return true;
}

int main(void) {
    sh4der_reset_install();
    pvr_init_params_t params = {
        .opb_sizes = { PVR_BINSIZE_32, 0, PVR_BINSIZE_32, 0, 0 },
        .vertex_buf_size = 1024u * 1024u,
        .opb_overflow_count = 3
    };
    if (pvr_init(&params)) {
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    sh4der_pvrx_clear_hdr(&clear_hdr, PVR_LIST_OP_POLY);
    sh4der_netshot_files(HACC_BLOOM_PREFIX);
    bool ok = hacc_bloom_init(&bloom, 640, 480) && capture("bank-a") &&
              frame(false, false) && capture("bank-b") && measure(false) && measure(true);
    if (sh4der_pvrx_wait_idle()) {
        ok = false;
    }
    sh4der_pvrx_ta_t ta;
    sh4der_pvrx_ta_errors(&ta);
    for (unsigned i = 0; i < SH4DER_PVRX_TA_EVENTS; ++i) {
        if (ta.n[i]) {
            ok = false;
        }
    }
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    printf("bloom probe %s, state %u bytes\n", ok ? "ok" : "failed", (unsigned)sizeof(bloom));
    return ok ? 0 : 1;
}
