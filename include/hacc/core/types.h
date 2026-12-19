/*
 * HACC Core: Types, register masks, pin types, and standard color constants.
 *
 * File: include/hacc/core/types.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_CORE_TYPES_H
#define HACC_CORE_TYPES_H

#include <stdint.h>

/* Opaque ARGB colours. */
#define HACC_COL_WHITE       0xffffffffu
#define HACC_COL_BLACK       0xff000000u
#define HACC_COL_HALF        0xff808080u

/*
 * Spare rows every render-to-texture target needs below its last row. The chip holds back
 * the last 32 bytes of each render and only writes them at the next render (PVR-021 in
 * SH4DER-PVR's hardware ledger), so without spare rows the end of the bottom row keeps stale
 * pixels. The target is allocated and rendered this much taller than the picture.
 */
#define HACC_PVR021_GUARD_ROWS 2u

/* One bit for each Holly register or lane a node uses. */
enum hacc_reg_mask {
    HACC_REG_R0    = 0x01u,
    HACC_REG_R1    = 0x02u,
    HACC_REG_A0    = 0x04u,
    HACC_REG_A1    = 0x08u,
    HACC_REG_OARGB = 0x10u,
    HACC_REG_CLAMP = 0x20u,
    HACC_REG_Z     = 0x40u,
    HACC_REG_MOD   = 0x80u
};

/* Value type carried by a node pin. */
enum hacc_pin_type {
    HACC_PIN_FLOAT = 0,
    HACC_PIN_VEC2,
    HACC_PIN_VEC3,
    HACC_PIN_VEC4,
    HACC_PIN_SAMPLER2D,
    HACC_PIN_BOOL
};

/* Screen rectangle from (x0, y0) to (x1, y1) at depth z. */
typedef struct hacc_rect {
    float x0;
    float y0;
    float x1;
    float y1;
    float z;
} hacc_rect_t;

/* Texture coordinates of the top-left (u0, v0) and bottom-right (u1, v1) corners. */
typedef struct hacc_uv {
    float u0;
    float v0;
    float u1;
    float v1;
} hacc_uv_t;

#endif
