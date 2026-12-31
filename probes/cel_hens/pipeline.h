/* Match each completed PVR timing to its pass without draining the render pipeline.
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */
#ifndef CEL_HENS_PIPELINE_H
#define CEL_HENS_PIPELINE_H

#include <kos.h>
#include <stdbool.h>
#include <stdint.h>

static asic_evt_handler_entry_t previous_done;
static volatile uint32_t completed;
static uint32_t submitted;
static uint32_t prior_shadow_us;
static bool prior_shadow_valid;
static bool have_display;

/* Keep floating-point PVR statistics out of interrupt context. */
static void count_render(uint32_t code, void *data) {
    (void)data;
    previous_done.hdl(code, previous_done.data);
    ++completed;
}

/* Install only after calibration has drained both TA buffers. */
static bool pipeline_start(void) {
    const int flags = irq_disable();
    previous_done = asic_evt_set_handler(ASIC_EVT_PVR_RENDERDONE_TSP, count_render, NULL);
    if (!previous_done.hdl) {
        asic_evt_set_handler(ASIC_EVT_PVR_RENDERDONE_TSP, NULL, NULL);
    }
    irq_restore(flags);
    return previous_done.hdl != NULL;
}

static void pipeline_stop(void) {
    if (previous_done.hdl) {
        asic_evt_set_handler(ASIC_EVT_PVR_RENDERDONE_TSP, previous_done.hdl, previous_done.data);
    }
}

/* TA ready means the queued pass has started. Only its predecessor's time belongs here.
 * If the new render already finished, discard the sample instead of counting it twice.
 */
static bool pass_started(uint32_t *previous_us, bool *valid) {
    pvr_stats_t stats;
    const uint32_t expected = submitted++;
    if (pvr_wait_ready() != 0 || pvr_get_stats(&stats) != 0) {
        return false;
    }
    *valid = completed == expected && expected != 0;
    *previous_us = (uint32_t)(stats.rnd_last_time / 1000u);
    return true;
}
#endif
