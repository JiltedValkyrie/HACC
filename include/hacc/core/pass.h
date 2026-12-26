/*
 * HACC Core: Tilecut RTT pass lifecycle with PVR-021 padding and CFG2 restore.
 *
 * File: include/hacc/core/pass.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_CORE_PASS_H
#define HACC_CORE_PASS_H

#include <stdbool.h>
#include <stdint.h>
#include "types.h"

#ifdef _arch_dreamcast
#include <kos.h>
#include <arch/timer.h>
#include "sh4der_pvrx.h"
#include "sh4der_tilecut.h"

/* PVR_FB_CFG_2 value for an RGB565 target without dithering. */
#define HACC_CFG2_565_NODITHER 0x00000001u

/* The chip reports its render time in nanoseconds. */
#define HACC_NS_PER_US         1000u

/* Why hacc_rtt_end returned false. */
typedef enum hacc_rtt_fault {
    HACC_RTT_FAULT_NONE = 0,
    /* The wait for the chip failed or timed out. */
    HACC_RTT_FAULT_WAIT,
    /* The tile tables could not be put back after the cut. */
    HACC_RTT_FAULT_TILE_TABLE
} hacc_rtt_fault_t;

/*
 * State of one render-to-texture pass: whether it began, why its end failed if it did, the
 * saved PVR_FB_CFG_2 and the submit time stamps.
 */
typedef struct hacc_rtt_pass {
    bool             begun;
    hacc_rtt_fault_t fault;
    uint32_t         saved_cfg2;
    uint64_t         t_submit_0;
    uint64_t         t_submit_1;
} hacc_rtt_pass_t;

/*
 * Begin an RGB565 render-to-texture pass into target, which is w x h pixels with stride_px
 * pixels per row and must have HACC_PVR021_GUARD_ROWS spare rows. tw and th are the size of
 * the tile area to render, in tiles. End the pass with hacc_rtt_end.
 *
 * Returns false when the tile area could not be cut to tw x th: the tile tables have not
 * all been found yet, the area is larger than the screen or than SH4DER_TILECUT_MAX tiles,
 * or a cut is already on. Nothing has been changed then and no scene is open, because
 * rendering the whole screen's tiles into a small target would write past its end. The
 * caller must draw nothing for this pass: no pvr_list_begin and no polygons. The check costs
 * one compare.
 */
/* kosmos:node
   id: hacc.pass.rtt_begin
   title: RTT pass begin
   call: hacc_rtt_begin
   stage: step
   arg: cut runtime
   arg: pass runtime
   arg: target runtime
   arg: w int "Width" default=256
   arg: h int "Height" default=128
   arg: stride_px int "Stride px" default=256
   arg: tw int "Tile width" default=8
   arg: th int "Tile height" default=4
   out: return bool "Begun"
*/
static inline bool hacc_rtt_begin(sh4der_tilecut_t *cut,
                                  hacc_rtt_pass_t *pass,
                                  pvr_ptr_t target,
                                  uint32_t w,
                                  uint32_t h,
                                  uint32_t stride_px,
                                  uint32_t tw,
                                  uint32_t th) {
    pass->begun = false;
    pass->fault = HACC_RTT_FAULT_NONE;
    if (!sh4der_tilecut_begin(cut, tw, th)) {
        return false;
    }
    pass->saved_cfg2 = PVR_GET(PVR_FB_CFG_2);
    PVR_SET(PVR_FB_CFG_2, HACC_CFG2_565_NODITHER);
    pass->t_submit_0 = timer_us_gettime64();
    pvr_scene_begin_rtt(target, w, h + HACC_PVR021_GUARD_ROWS, stride_px);
    sh4der_pvrx_scene_begun();
    pass->begun = true;
    return true;
}

/*
 * Finish the pass: submit the scene, wait until the chip is idle, then restore PVR_FB_CFG_2
 * and the tile area. cpu_us receives the submit time and gpu_us the chip's render time, both
 * in microseconds. Either may be null. On a pass that hacc_rtt_begin refused this touches
 * nothing on the chip, sets both times to 0 and returns true, so it is safe to call either
 * way.
 *
 * Returns false, with the reason in pass->fault and both times 0, when the pass did not end
 * cleanly:
 *   HACC_RTT_FAULT_WAIT        the chip did not finish in time. PVR_FB_CFG_2 is left as the
 *                              pass set it and the tile area stays cut, because neither
 *                              may be rewritten while a render may still be running.
 *   HACC_RTT_FAULT_TILE_TABLE  the tile tables did not read back as restored.
 * After false the caller must stop rendering, begin no further pass and take its normal
 * shutdown: pvr_shutdown, and pvr_init builds the tile tables anew. It must not call
 * sh4der_tilecut_end itself on the way. The two checks cost two compares.
 */
/* kosmos:node
   id: hacc.pass.rtt_end
   title: RTT pass end
   call: hacc_rtt_end
   stage: step
   arg: cut runtime
   arg: pass runtime
   out: cpu_us int "CPU us"
   out: gpu_us int "GPU us"
   out: return bool "Clean"
*/
static inline bool hacc_rtt_end(sh4der_tilecut_t *cut,
                                hacc_rtt_pass_t *pass,
                                uint32_t *cpu_us,
                                uint32_t *gpu_us) {
    pvr_stats_t st;
    bool wait_failed;

    if (cpu_us) {
        *cpu_us = 0u;
    }
    if (gpu_us) {
        *gpu_us = 0u;
    }
    if (!pass->begun) {
        return true;
    }
    pass->begun = false;
    sh4der_pvrx_scene_finish();
    pass->t_submit_1 = timer_us_gettime64();
    wait_failed = sh4der_pvrx_wait_idle() != 0;
    if (wait_failed) {
        pass->fault = HACC_RTT_FAULT_WAIT;
        return false;
    }
    PVR_SET(PVR_FB_CFG_2, pass->saved_cfg2);
    if (sh4der_tilecut_end(cut) != 0u) {
        pass->fault = HACC_RTT_FAULT_TILE_TABLE;
        return false;
    }

    if (cpu_us) {
        *cpu_us = (uint32_t)(pass->t_submit_1 - pass->t_submit_0);
    }
    if (gpu_us && pvr_get_stats(&st) == 0) {
        *gpu_us = (uint32_t)(st.rnd_last_time / HACC_NS_PER_US);
    }
    return true;
}
#endif

#endif
