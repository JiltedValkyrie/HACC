/* HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 * Material blend probe live overlay and four-case result chart.
 */
#ifndef HACC_PROBE_MATERIAL_BLEND_UI_H
#define HACC_PROBE_MATERIAL_BLEND_UI_H

#include <stdbool.h>
#include <stdint.h>
#include "hacc/core/sq.h"
#include "hacc/ui/perf_hud.h"
#include "layers.h"

/* Mean submission and render times, wall rate in tenths, and submitted cube vertices. */
typedef struct {
    uint32_t cpu_us;
    uint32_t gpu_us;
    uint32_t fps_x10;
    uint32_t vertices;
} blend_result_t;

#define UI_RESULT_COUNT BLEND_CASE_COUNT
#define UI_BAR_MAX 94u
#define UI_BAR_MIN_MAX_US 1u
#define UI_PROGRESS_MAX 100u
#define UI_PROGRESS_BAR_W 160u
#define UI_VALUE_BUF 24u

#define UI_Z_PANEL 40.0f
#define UI_Z_TEXT 41.0f

#define UI_COL_PANEL 0xd00a1126u
#define UI_COL_EDGE 0xf34283ffu
#define UI_COL_EDGE_DIM 0xc02b5790u
#define UI_COL_TEXT 0xffe7f2ffu
#define UI_COL_MUTED 0xff91a9cbu
#define UI_COL_ACCENT 0xff56c6ffu
#define UI_COL_CPU 0xff4fe09au
#define UI_COL_GPU 0xffffb45cu
#define UI_COL_TRACK 0xff152744u

#define UI_HEADER_X0 18.0f
#define UI_HEADER_X1 622.0f
#define UI_HEADER_Y0 16.0f
#define UI_HEADER_Y1 58.0f
#define UI_BORDER_PX 2.0f
#define UI_TITLE_X 366.0f
#define UI_TITLE_Y 25.0f

#define UI_VIEW_X0 10.0f
#define UI_VIEW_X1 460.0f
#define UI_VIEW_Y0 76.0f
#define UI_VIEW_Y1 372.0f

#define UI_LAYERS_X0 470.0f
#define UI_LAYERS_X1 630.0f
#define UI_LAYERS_HDR_Y1 104.0f
#define UI_PREVIEW_SIZE 48.0f
#define UI_PREVIEW_FRAME_X0 482.0f
#define UI_PREVIEW_FRAME_X1 534.0f
#define UI_PREVIEW_TEXT_X 542.0f
#define UI_PREVIEW_ROW_STEP 82.0f
#define UI_PREVIEW_Y0 114.0f

#define UI_FOOTER_Y0 386.0f
#define UI_FOOTER_Y1 454.0f
#define UI_FOOTER_LABEL_Y 398.0f
#define UI_FOOTER_VAL_Y 422.0f
#define UI_FOOTER_PROG_X 440.0f
#define UI_FOOTER_PROG_Y0 427.0f
#define UI_FOOTER_PROG_Y1 435.0f

#define UI_RES_X0 28.0f
#define UI_RES_X1 612.0f
#define UI_RES_ROW_Y0 124.0f
#define UI_RES_ROW_STEP 44.0f
#define UI_RES_ROW_H 34.0f
#define UI_RES_BAR_H 7.0f
#define UI_RES_COL_BUMP 34.0f
#define UI_RES_COL_MODE 74.0f
#define UI_RES_COL_CPU 190.0f
#define UI_RES_COL_GPU 262.0f
#define UI_RES_COL_FPS 332.0f
#define UI_RES_COL_VERT 390.0f
#define UI_RES_COL_BAR 510.0f

/* Descriptor for one material preview swatch in the live side panel. */
typedef struct {
    uint32_t tile;
    const char *title;
    const char *role;
} ui_layer_swatch_t;

static const ui_layer_swatch_t ui_layer_swatches[3] = {
    { TILE_BRICK,  "Brick",  "Base"  },
    { TILE_STONE,  "Stone",  "Layer" },
    { TILE_STUDIO, "Studio", "Env"   }
};

static inline void ui_rect(const pvr_poly_hdr_t *hdr,
                           float x0,
                           float y0,
                           float x1,
                           float y1,
                           uint32_t color) {
    hacc_sq_rect(hdr, x0, y0, x1, y1, UI_Z_PANEL,
                 0.0f, 0.0f, 1.0f, 1.0f, color, color);
}

static inline void ui_text(hacc_hud_t *hud,
                           float x,
                           float y,
                           uint32_t color,
                           const char *text) {
    hacc_hud_draw_text(hud, x, y, UI_Z_TEXT, color, text);
}

static inline void ui_draw_frame(hacc_hud_t *hud) {
    ui_rect(&hud->hdr_panel, UI_HEADER_X0, UI_HEADER_Y0,
            UI_HEADER_X1, UI_HEADER_Y1, UI_COL_PANEL);
    ui_rect(&hud->hdr_panel, UI_HEADER_X0, UI_HEADER_Y0,
            UI_HEADER_X1, UI_HEADER_Y0 + UI_BORDER_PX, UI_COL_EDGE);
    ui_rect(&hud->hdr_panel, UI_HEADER_X0, UI_HEADER_Y1 - UI_BORDER_PX,
            UI_HEADER_X1, UI_HEADER_Y1, UI_COL_EDGE_DIM);
}

static inline void ui_draw_layers(hacc_hud_t *hud) {
    ui_rect(&hud->hdr_panel, UI_LAYERS_X0, UI_VIEW_Y0,
            UI_LAYERS_X1, UI_VIEW_Y1, UI_COL_PANEL);
    ui_rect(&hud->hdr_panel, UI_LAYERS_X0, UI_VIEW_Y0,
            UI_LAYERS_X1, UI_LAYERS_HDR_Y1, UI_COL_EDGE);
    ui_rect(&hud->hdr_panel, UI_LAYERS_X0, UI_VIEW_Y1 - UI_BORDER_PX,
            UI_LAYERS_X1, UI_VIEW_Y1, UI_COL_EDGE);
    ui_rect(&hud->hdr_panel, UI_LAYERS_X0, UI_VIEW_Y0,
            UI_LAYERS_X0 + UI_BORDER_PX, UI_VIEW_Y1, UI_COL_EDGE);
    ui_rect(&hud->hdr_panel, UI_LAYERS_X1 - UI_BORDER_PX, UI_VIEW_Y0,
            UI_LAYERS_X1, UI_VIEW_Y1, UI_COL_EDGE);
    ui_text(hud, UI_PREVIEW_FRAME_X0, UI_VIEW_Y0 + 4.0f, UI_COL_TEXT, "MATERIAL LAYERS");

    for (uint32_t i = 0u; i < 3u; ++i) {
        const float y = UI_PREVIEW_Y0 + (float)i * UI_PREVIEW_ROW_STEP;
        ui_rect(&hud->hdr_panel, UI_PREVIEW_FRAME_X0, y,
                UI_PREVIEW_FRAME_X1, y + UI_PREVIEW_SIZE + 4.0f, UI_COL_EDGE);
        preview_tile(ui_layer_swatches[i].tile,
                     UI_PREVIEW_FRAME_X0 + UI_BORDER_PX,
                     y + UI_BORDER_PX,
                     UI_PREVIEW_SIZE);
        ui_text(hud, UI_PREVIEW_TEXT_X, y + 6.0f, UI_COL_TEXT, ui_layer_swatches[i].title);
        ui_text(hud, UI_PREVIEW_TEXT_X, y + 26.0f, UI_COL_MUTED, ui_layer_swatches[i].role);
    }
}

static inline void ui_draw_live_footer(hacc_hud_t *hud,
                                       const blend_case_t *spec,
                                       uint32_t vertices,
                                       uint32_t progress) {
    char value[UI_VALUE_BUF];
    char *out;
    const float fill_x = UI_FOOTER_PROG_X +
                         (float)(progress * UI_PROGRESS_BAR_W / UI_PROGRESS_MAX);

    ui_rect(&hud->hdr_panel, UI_HEADER_X0, UI_FOOTER_Y0,
            UI_HEADER_X1, UI_FOOTER_Y1, UI_COL_PANEL);
    ui_rect(&hud->hdr_panel, UI_HEADER_X0, UI_FOOTER_Y0,
            UI_HEADER_X1, UI_FOOTER_Y0 + UI_BORDER_PX, UI_COL_EDGE);
    ui_text(hud, 30.0f, UI_FOOTER_LABEL_Y, UI_COL_MUTED, "MODE");
    ui_text(hud, 30.0f, UI_FOOTER_VAL_Y, UI_COL_TEXT, spec->name);
    ui_text(hud, 170.0f, UI_FOOTER_LABEL_Y, UI_COL_MUTED, "BUMP PATH");
    ui_text(hud, 170.0f, UI_FOOTER_VAL_Y,
            spec->bump ? UI_COL_ACCENT : UI_COL_TEXT,
            spec->bump ? "ENABLED" : "DISABLED");
    ui_text(hud, 318.0f, UI_FOOTER_LABEL_Y, UI_COL_MUTED, "VERTICES");
    out = hacc_hud_put_uint(value, vertices);
    *out = '\0';
    ui_text(hud, 318.0f, UI_FOOTER_VAL_Y, UI_COL_TEXT, value);
    ui_text(hud, UI_FOOTER_PROG_X, UI_FOOTER_LABEL_Y, UI_COL_MUTED, "PROGRESS");
    ui_rect(&hud->hdr_panel, UI_FOOTER_PROG_X, UI_FOOTER_PROG_Y0,
            UI_FOOTER_PROG_X + (float)UI_PROGRESS_BAR_W, UI_FOOTER_PROG_Y1, UI_COL_TRACK);
    ui_rect(&hud->hdr_panel, UI_FOOTER_PROG_X, UI_FOOTER_PROG_Y0,
            fill_x, UI_FOOTER_PROG_Y1, UI_COL_ACCENT);
    out = hacc_hud_put_uint(value, progress);
    *out++ = '%';
    *out = '\0';
    ui_text(hud, 558.0f, UI_FOOTER_LABEL_Y, UI_COL_TEXT, value);
}

/* Draw live mode, bump state, mesh size, and progress inside an open TR list. */
static inline void ui_live(hacc_hud_t *hud,
                           uint32_t case_index,
                           uint32_t vertices,
                           uint32_t progress) {
    if (progress > UI_PROGRESS_MAX) {
        progress = UI_PROGRESS_MAX;
    }

    ui_draw_frame(hud);
    ui_text(hud, UI_TITLE_X, UI_TITLE_Y, UI_COL_TEXT, "MATERIAL BLEND / LIVE");

    ui_rect(&hud->hdr_panel, UI_VIEW_X0, UI_VIEW_Y0,
            UI_VIEW_X1, UI_VIEW_Y0 + UI_BORDER_PX, UI_COL_EDGE);
    ui_rect(&hud->hdr_panel, UI_VIEW_X0, UI_VIEW_Y1 - UI_BORDER_PX,
            UI_VIEW_X1, UI_VIEW_Y1, UI_COL_EDGE);
    ui_rect(&hud->hdr_panel, UI_VIEW_X0, UI_VIEW_Y0,
            UI_VIEW_X0 + UI_BORDER_PX, UI_VIEW_Y1, UI_COL_EDGE);
    ui_rect(&hud->hdr_panel, UI_VIEW_X1 - UI_BORDER_PX, UI_VIEW_Y0,
            UI_VIEW_X1, UI_VIEW_Y1, UI_COL_EDGE);

    ui_draw_layers(hud);
    ui_draw_live_footer(hud, &blend_cases[case_index], vertices, progress);
}

static inline uint32_t ui_bar_width(uint32_t value, uint32_t maximum) {
    if (maximum == 0u) {
        return 0u;
    }
    return (uint32_t)(((uint64_t)value * (uint64_t)UI_BAR_MAX) / maximum);
}

static inline void ui_draw_bar(hacc_hud_t *hud,
                               float x,
                               float y,
                               uint32_t value,
                               uint32_t maximum,
                               uint32_t color) {
    const uint32_t width = ui_bar_width(value, maximum);

    ui_rect(&hud->hdr_panel, x, y, x + (float)UI_BAR_MAX, y + UI_RES_BAR_H, UI_COL_TRACK);
    if (width > 0u) {
        ui_rect(&hud->hdr_panel, x, y, x + (float)width, y + UI_RES_BAR_H, color);
    }
}

static inline uint32_t ui_result_max_us(const blend_result_t *rows) {
    uint32_t maximum = UI_BAR_MIN_MAX_US;

    for (uint32_t i = 0u; i < UI_RESULT_COUNT; ++i) {
        if (rows[i].cpu_us > maximum) {
            maximum = rows[i].cpu_us;
        }
        if (rows[i].gpu_us > maximum) {
            maximum = rows[i].gpu_us;
        }
    }
    return maximum;
}

static inline void ui_draw_result_headings(hacc_hud_t *hud) {
    ui_text(hud, UI_RES_COL_BUMP, 74.0f, UI_COL_MUTED, "PATH");
    ui_text(hud, UI_RES_COL_CPU, 74.0f, UI_COL_MUTED, "CPU US");
    ui_text(hud, UI_RES_COL_GPU, 74.0f, UI_COL_MUTED, "GPU US");
    ui_text(hud, UI_RES_COL_FPS, 74.0f, UI_COL_MUTED, "FPS");
    ui_text(hud, UI_RES_COL_VERT, 74.0f, UI_COL_MUTED, "VERTICES");
    ui_text(hud, UI_RES_COL_BAR, 98.0f, UI_COL_MUTED, "GRAPH");
    ui_text(hud, UI_RES_COL_BUMP, 98.0f, UI_COL_MUTED, "BUMP / MODE");
}

static inline void ui_draw_result_row(hacc_hud_t *hud,
                                      const blend_result_t *rows,
                                      uint32_t index,
                                      uint32_t max_us) {
    const blend_case_t *spec = &blend_cases[index];
    const float y = UI_RES_ROW_Y0 + (float)index * UI_RES_ROW_STEP;
    const uint32_t label_color = spec->bump ? UI_COL_ACCENT : UI_COL_TEXT;
    char value[UI_VALUE_BUF];
    char *out;

    ui_rect(&hud->hdr_panel, UI_RES_X0, y - 2.0f,
            UI_RES_X1, y + UI_RES_ROW_H, UI_COL_PANEL);
    ui_text(hud, UI_RES_COL_BUMP, y + 6.0f, label_color, spec->bump ? "ON" : "OFF");
    ui_text(hud, UI_RES_COL_MODE, y + 6.0f, UI_COL_TEXT, spec->name);
    out = hacc_hud_put_uint(value, rows[index].cpu_us);
    *out = '\0';
    ui_text(hud, UI_RES_COL_CPU, y + 6.0f, UI_COL_TEXT, value);
    out = hacc_hud_put_uint(value, rows[index].gpu_us);
    *out = '\0';
    ui_text(hud, UI_RES_COL_GPU, y + 6.0f, UI_COL_TEXT, value);
    out = hacc_hud_put_tenths(value, rows[index].fps_x10);
    *out = '\0';
    ui_text(hud, UI_RES_COL_FPS, y + 6.0f, UI_COL_TEXT, value);
    out = hacc_hud_put_uint(value, rows[index].vertices);
    *out = '\0';
    ui_text(hud, UI_RES_COL_VERT, y + 6.0f, UI_COL_TEXT, value);
    ui_draw_bar(hud, UI_RES_COL_BAR, y + 4.0f, rows[index].cpu_us, max_us, UI_COL_CPU);
    ui_draw_bar(hud, UI_RES_COL_BAR, y + 18.0f, rows[index].gpu_us, max_us, UI_COL_GPU);
}

/* Draw the four target benchmark rows inside an open TR list. */
static inline void ui_results(hacc_hud_t *hud, const blend_result_t *rows) {
    const uint32_t max_us = ui_result_max_us(rows);

    ui_draw_frame(hud);
    ui_text(hud, UI_TITLE_X, UI_TITLE_Y, UI_COL_TEXT, "MATERIAL BLEND / RESULTS");
    ui_draw_result_headings(hud);
    for (uint32_t i = 0u; i < UI_RESULT_COUNT; ++i) {
        ui_draw_result_row(hud, rows, i, max_us);
    }
    ui_text(hud, UI_RES_COL_BUMP, 390.0f, UI_COL_CPU, "CPU");
    ui_text(hud, 93.0f, 390.0f, UI_COL_GPU, "GPU");
    ui_text(hud, 384.0f, 390.0f, UI_COL_MUTED, "A: RERUN    START: QUIT");
}

#endif
