/* Paired SH-4 timings for cel ramp coordinates, independent of projection and submission.
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */
#ifndef CEL_HENS_METRICS_H
#define CEL_HENS_METRICS_H

#include "birds.h"
#include "hacc/ui/perf_hud.h"

#define LIGHT_WINDOW 60u
#define LIGHT_LABEL_SIZE 64u

static bool compare_light = true;
static bool mismatch;
static unsigned pairs;
static uint64_t full_us;
static uint64_t cached_us;
static char result[LIGHT_LABEL_SIZE] = "CEL   OLD / NEW   sampling";

/* Average the paired differences over a full window. Positive means time saved. */
static void light_report(void) {
    const long saved = (long)full_us - (long)cached_us;
    const long percent = full_us ? saved * 100L / (long)full_us : 0;
    snprintf(result, sizeof result, "CEL  OLD %lu  NEW %lu  SAVE %+ld us  %+ld%%",
             (unsigned long)(full_us / pairs), (unsigned long)(cached_us / pairs),
             saved / (long)pairs, percent);
    pairs = 0;
    full_us = 0;
    cached_us = 0;
}

/* Alternate which pass runs first to reduce cache bias. Exclude the comparison from timing. */
static void light_pair(const hen_pose_t *hens) {
    const bool old_first = (pairs & 1u) == 0;
    const uint64_t start = timer_us_gettime64();
    if (old_first) {
        light_full();
    } else {
        light_cached(hens);
    }
    const uint64_t mid = timer_us_gettime64();
    if (old_first) {
        light_cached(hens);
    } else {
        light_full();
    }
    const uint64_t end = timer_us_gettime64();
    full_us += old_first ? mid - start : end - mid;
    cached_us += old_first ? end - mid : mid - start;
    mismatch |= !light_matches();
    if (++pairs == LIGHT_WINDOW) {
        light_report();
    }
}

static void light_label(const hacc_hud_t *hud, float z) {
    const float top = HACC_HUD_CARD_BOTTOM;
    const float left = HACC_HUD_CARD_X;
    const char *line = compare_light ? result : "CEL  NEW ONLY";
    if (mismatch) {
        line = "CEL  OUTPUT MISMATCH";
    }
    uint32_t sq = sh4der_sqsend_begin();
    sq = sh4der_sqsend_hdr(sq, &hud->hdr_panel);
    sq = hacc_hud_sq_rect(sq, left, top, left + 315.0f, top + 18.0f, z, HACC_HUD_COL_CARD);
    sh4der_sqsend_end(sq);
    hacc_hud_draw_text_scaled(hud, left + HACC_HUD_CARD_PAD, top + 2.0f,
                              z + HACC_HUD_Z_TEXT, HACC_HUD_TEXT_SCALE,
                              HACC_HUD_COL_TEXT, line);
}
#endif
