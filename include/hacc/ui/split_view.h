/*
 * HACC UI: one object shown in two halves of the screen, a different setting on each side.
 *
 * File: include/hacc/ui/split_view.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * A comparison draws the same object twice in each list: once clipped to the left half of the
 * screen with one setting, once clipped to the right half with the other. A thin white line
 * marks the middle, and a label under each half names its setting. The column maths (which
 * tiles each half covers, where a label is centred) comes from SH4DER-PVR's sh4der_split.h;
 * this file adds the headers, the line and the labels.
 *
 * The chip's user clip works in 32-pixel tiles, so the split sits on a tile edge: the middle
 * of a 640-pixel screen. Each material drawn in a half must have its headers set to draw only
 * inside the clip (hacc_pbr_material_set_clip with PVR_USERCLIP_INSIDE, for example).
 *
 * How to use it:
 *   1. Load time: hacc_split_init once, after pvr_init; hacc_split_set_labels for each
 *      comparison (it measures the labels once).
 *   2. In each list, before each half's polygons: hacc_split_clip(&split, list, side). It
 *      sends a dummy polygon and the clip, so hand the store queue back before calling it.
 *   3. In the translucent list, after both halves: hacc_split_draw_line, then
 *      hacc_split_draw_labels.
 * Cost: one dummy polygon and one clip word for each half in each list, the line (one
 * rectangle) and the two labels.
 */

#ifndef HACC_UI_SPLIT_VIEW_H
#define HACC_UI_SPLIT_VIEW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <dc/pvr.h>
#include "sh4der_pvrx.h"
#include "sh4der_split.h"
#include "../core/sq.h"
#include "perf_hud.h"

/* The line down the middle: 2 pixels wide, nearly white. */
#define HACC_SPLIT_LINE_HALF_W  1.0f
#define HACC_SPLIT_LINE_ARGB    0xffe8eef4u

/* The labels: the HUD's plain text size and colour. */
#define HACC_SPLIT_LABEL_SCALE  HACC_HUD_TEXT_SCALE_PLAIN
#define HACC_SPLIT_LABEL_ARGB   HACC_HUD_COL_TEXT

/* Which half of the screen. */
typedef enum hacc_split_side {
    HACC_SPLIT_LEFT = 0,
    HACC_SPLIT_RIGHT,
    HACC_SPLIT_SIDES
} hacc_split_side_t;

/* One split screen: its clip rectangles, headers, line and labels. */
typedef struct hacc_split_view {
    /* Untextured headers sent before each change of clip, one for each list. */
    pvr_poly_hdr_t      clip_op;
    pvr_poly_hdr_t      clip_pt;
    pvr_poly_hdr_t      clip_tr;
    /* Flat colour, translucent list, drawn over everything: the line. */
    pvr_poly_hdr_t      line_hdr;
    sh4der_split_half_t half[HACC_SPLIT_SIDES];
    float               line_x;
    float               line_y0;
    float               line_y1;
    float               z;
    const char         *label[HACC_SPLIT_SIDES];
    float               label_x[HACC_SPLIT_SIDES];
    float               label_y;
    /* Changes of clip the chip library refused; that half is then not drawn. */
    uint32_t            refused;
} hacc_split_view_t;

/* Compile one untextured, always-on-top header of list. */
static inline void hacc_split_compile_flat_(pvr_poly_hdr_t *hdr, pvr_list_t list) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, list);
    cxt.gen.culling = PVR_CULLING_NONE;
    if (list != PVR_LIST_PT_POLY) {
        cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    }
    pvr_poly_compile(hdr, &cxt);
}

/*
 * Set up a split down the middle of a 640 x 480 screen.
 *   line_y1  where the line ends at the bottom, in pixels (above a text panel, or the screen's
 *            height)
 *   label_y  the top of the labels, in pixels
 *   z        the depth of the line and the labels: above the objects
 * Load time, after pvr_init.
 */
static inline void hacc_split_init(hacc_split_view_t *sv, float line_y1, float label_y, float z) {
    const unsigned middle = sh4der_split_middle(SH4DER_SPLIT_COLS);
    uint32_t side;

    hacc_split_compile_flat_(&sv->clip_op, PVR_LIST_OP_POLY);
    hacc_split_compile_flat_(&sv->clip_pt, PVR_LIST_PT_POLY);
    hacc_split_compile_flat_(&sv->clip_tr, PVR_LIST_TR_POLY);
    hacc_split_compile_flat_(&sv->line_hdr, PVR_LIST_TR_POLY);
    sh4der_split_halves(middle, SH4DER_SPLIT_COLS, SH4DER_SPLIT_ROWS,
                        &sv->half[HACC_SPLIT_LEFT], &sv->half[HACC_SPLIT_RIGHT]);
    sv->line_x = sh4der_split_x(middle);
    sv->line_y0 = 0.0f;
    sv->line_y1 = line_y1;
    sv->z = z;
    sv->label_y = label_y;
    sv->refused = 0u;
    for (side = 0u; side < HACC_SPLIT_SIDES; side++) {
        sv->label[side] = NULL;
        sv->label_x[side] = 0.0f;
    }
}

/* Where label s starts on side, centred on its half; 0 when it does not fit. */
static inline float hacc_split_label_x_(const hacc_split_view_t *sv,
                                        hacc_split_side_t side,
                                        const char *s) {
    const float width = (float)hacc_saira20_measure(s) * HACC_SPLIT_LABEL_SCALE;
    /* One pixel more than the truncated width, so the label never runs past its room. */
    const int x = sh4der_split_label_x(&sv->half[side], (unsigned)width + 1u);

    if (x < 0) {
        return 0.0f;
    }
    return (float)x;
}

/*
 * Name the two halves. The strings must stay alive while they are shown; NULL draws no label
 * on that side. Measures the text, so call it when the comparison changes, not every frame.
 */
static inline void hacc_split_set_labels(hacc_split_view_t *sv,
                                         const char *left,
                                         const char *right) {
    sv->label[HACC_SPLIT_LEFT] = left;
    sv->label[HACC_SPLIT_RIGHT] = right;
    if (left) {
        sv->label_x[HACC_SPLIT_LEFT] = hacc_split_label_x_(sv, HACC_SPLIT_LEFT, left);
    }
    if (right) {
        sv->label_x[HACC_SPLIT_RIGHT] = hacc_split_label_x_(sv, HACC_SPLIT_RIGHT, right);
    }
}

/* The untextured header of list, sent before each change of clip in it. */
static inline const pvr_poly_hdr_t *hacc_split_dummy_(const hacc_split_view_t *sv,
                                                      pvr_list_t list) {
    if (list == PVR_LIST_OP_POLY) {
        return &sv->clip_op;
    }
    if (list == PVR_LIST_PT_POLY) {
        return &sv->clip_pt;
    }
    return &sv->clip_tr;
}

/*
 * Clip the polygons sent after this call, in the open list `list`, to one half of the screen.
 * Returns false, counted in sv->refused, when the chip library refuses the clip: then send
 * nothing for that half. Hand the store queue back (sh4der_sqsend_end) before calling it.
 */
static inline bool hacc_split_clip(hacc_split_view_t *sv, pvr_list_t list,
                                   hacc_split_side_t side) {
    const sh4der_split_half_t *h = &sv->half[side];

    if (h->hidden) {
        return false;
    }
    if (sh4der_pvrx_clip_set(hacc_split_dummy_(sv, list), h->tx0, h->ty0, h->tx1, h->ty1)) {
        return true;
    }
    sv->refused++;
    return false;
}

/*
 * Draw the line down the middle. Translucent list, after both halves; its header draws
 * everywhere, so the clip set last does not cut it.
 */
static inline void hacc_split_draw_line(const hacc_split_view_t *sv) {
    hacc_sq_rect(&sv->line_hdr, sv->line_x - HACC_SPLIT_LINE_HALF_W, sv->line_y0,
                 sv->line_x + HACC_SPLIT_LINE_HALF_W, sv->line_y1, sv->z,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_SPLIT_LINE_ARGB, HACC_SPLIT_LINE_ARGB);
}

/* Draw the two labels under their halves with the HUD's font. Translucent list. */
static inline void hacc_split_draw_labels(const hacc_split_view_t *sv, const hacc_hud_t *hud) {
    uint32_t side;

    for (side = 0u; side < HACC_SPLIT_SIDES; side++) {
        if (sv->label[side] && sv->label_x[side] > 0.0f) {
            hacc_hud_draw_text(hud, sv->label_x[side], sv->label_y, sv->z,
                               HACC_SPLIT_LABEL_ARGB, sv->label[side]);
        }
    }
}

#endif
