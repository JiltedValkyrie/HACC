/*
 * HACC Core: frame order for a game that keeps the CPU and the chip busy at the same time.
 *
 * File: include/hacc/core/frame_order.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * A render-to-texture pass (pass.h) needs one of KallistiOS's two tile
 * accelerator (TA) buffers, and waits until the chip is idle. A game that registers frame N+1
 * straight into the TA while frame N renders already holds the other buffer, so a pass run
 * then waits for the whole of render N. The fix is the order of the frame, not a new pass:
 *
 *   1. Build frame N+1 as finished TA records in RAM (hacc_ram_list_t below, or KOSMOS Maths'
 *      RAM-stream kernels). No TA buffer is touched, so this overlaps render N freely.
 *   2. hacc_frame_wait_render: wait for render N. A game whose CPU work is longer than its
 *      render does not wait here at all.
 *   3. Run the render-to-texture passes. The chip is idle, so each pass waits only
 *      for its own render.
 *   4. Begin the screen scene and send each list in one burst (hacc_ram_list_send), then
 *      finish. Render N+1 starts at the next vertical blank, as before.
 *
 * Cost: RAM for one frame's records, and the CPU writes each record to RAM and sends it later
 * instead of sending it at once. See docs/research/13-bloom-non-blocking.md.
 */

#ifndef HACC_CORE_FRAME_ORDER_H
#define HACC_CORE_FRAME_ORDER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Every TA record (a polygon header or a vertex) is 32 bytes. */
#define HACC_TA_RECORD_BYTES 32u

/*
 * One list's records for one frame, kept in RAM until the burst send. data is caller memory,
 * 32-byte aligned, cap bytes long; used counts the bytes written so far.
 */
typedef struct hacc_ram_list {
    uint8_t *data;
    uint32_t cap;
    uint32_t used;
} hacc_ram_list_t;

/* kosmos:node
   id: hacc.frame.list_init
   title: RAM list init
   call: hacc_ram_list_init
   stage: setup
   arg: list runtime
   arg: data runtime
   arg: cap int "Capacity bytes" default=0
*/
/* Point list at caller memory and empty it. data must be 32-byte aligned. */
static inline void hacc_ram_list_init(hacc_ram_list_t *list, void *data, uint32_t cap) {
    list->data = (uint8_t *)data;
    list->cap = cap;
    list->used = 0u;
}

/* kosmos:node
   id: hacc.frame.list_reset
   title: RAM list reset
   call: hacc_ram_list_reset
   stage: step
   arg: list runtime
*/
/* Empty the list at the start of a frame. */
static inline void hacc_ram_list_reset(hacc_ram_list_t *list) {
    list->used = 0u;
}

/*
 * Reserve room for count records and return where to write them, or NULL when the list is
 * full (nothing is reserved then). The caller writes the records in place, with no copy.
 */
static inline void *hacc_ram_list_reserve(hacc_ram_list_t *list, uint32_t count) {
    const uint32_t bytes = count * HACC_TA_RECORD_BYTES;
    uint8_t *at;

    if (bytes > list->cap - list->used) {
        return NULL;
    }
    at = list->data + list->used;
    list->used += bytes;
    return at;
}

#ifdef _arch_dreamcast
#include <kos.h>
#include "sh4der_pvrx.h"
#include "sh4der_sqsend.h"
#include "lib_compat.h"

/*
 * Send the list's records to the TA in one burst through the store queues. Call it between
 * pvr_list_begin and pvr_list_finish of the matching list. About 142 to 311 ns a vertex.
 */
static inline void hacc_ram_list_send(const hacc_ram_list_t *list) {
    if (list->used > 0u) {
        hacc_sq_bytes_run(list->data, list->used);
    }
}

/*
 * Wait until the last finished scene has started rendering and its render is done, outside
 * any open scene. A screen scene starts only at a vertical blank, so a wait for the render
 * alone could return before it began. True when the chip is idle; false when KallistiOS's
 * bounded wait failed, and the caller should stop rendering and shut down. With
 * sh4der_pvrx_wait_hook on, the wait wakes as soon as the render is done.
 */
/* kosmos:node
   id: hacc.frame.wait_render
   title: Wait render idle
   call: hacc_frame_wait_render
   stage: step
   out: return bool "Idle"
*/
static inline bool hacc_frame_wait_render(void) {
    return sh4der_pvrx_wait_idle() == 0;
}
#endif

#endif
