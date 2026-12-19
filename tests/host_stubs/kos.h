/*
 * Host stand-in for the parts of KallistiOS that the HACC headers use, so the code that
 * only builds for the Dreamcast can be compiled and run on a PC. Every register write goes
 * into the array test_pvr_regs, and every other call does nothing.
 *
 * File: tests/host_stubs/kos.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_HOST_STUB_KOS_H
#define HACC_HOST_STUB_KOS_H

#include <stdint.h>
#include <stdbool.h>

/* Registers are addressed by a byte offset below this size. */
#define TEST_PVR_REG_BYTES 0x2000u

#define PVR_COLOR_CLAMP_MIN 0x0000a0u
#define PVR_COLOR_CLAMP_MAX 0x0000a4u

extern uint32_t test_pvr_regs[TEST_PVR_REG_BYTES / 4u];

#define PVR_SET(reg, val) (test_pvr_regs[(reg) / 4u] = (uint32_t)(val))
#define PVR_GET(reg)      (test_pvr_regs[(reg) / 4u])


/* Polygon header and context, with only the fields the HACC headers set. */
typedef uint32_t pvr_ptr_t_stub_;
typedef void *pvr_ptr_t;
typedef int pvr_list_t;
typedef int pvr_blend_mode_t;
typedef struct pvr_poly_hdr {
    uint32_t cmd;
    uint32_t mode1;
    uint32_t mode2;
    uint32_t mode3;
    uint32_t d1;
    uint32_t d2;
    uint32_t d3;
    uint32_t d4;
} pvr_poly_hdr_t;
typedef struct pvr_poly_cxt {
    struct { int culling; int specular; int color_clamp; } gen;
    struct { int src; int dst; int src_enable; int dst_enable; } blend;
    struct { int comparison; int write; } depth;
    struct { int env; int uv_clamp; int enable; int mipmap; int mipmap_bias; } txr;
} pvr_poly_cxt_t;
typedef struct ksma_sqsend_rec {
    uint32_t flags;
    float x;
    float y;
    float z;
    float u;
    float v;
    uint32_t argb;
    uint32_t oargb;
} ksma_sqsend_rec_t;
static inline uint32_t sh4der_sqsend_rec_put_c(uint32_t sq, const ksma_sqsend_rec_t *r,
                                               uint32_t flags) {
    (void)r; (void)flags;
    return sq;
}

enum {
    PVR_LIST_OP_POLY,
    PVR_LIST_TR_POLY,
    PVR_BLEND_ZERO,
    PVR_BLEND_ONE,
    PVR_BLEND_DESTCOLOR,
    PVR_BLEND_INVDESTCOLOR,
    PVR_BLEND_DESTALPHA,
    PVR_BLEND_INVDESTALPHA,
    PVR_CULLING_NONE,
    PVR_DEPTHCMP_ALWAYS,
    PVR_DEPTHWRITE_DISABLE,
    PVR_TXRENV_MODULATE,
    PVR_TXRENV_REPLACE,
    PVR_UVCLAMP_UV,
    PVR_CMD_VERTEX,
    PVR_CMD_VERTEX_EOL,
    PVR_TXRFMT_RGB565,
    PVR_TXRFMT_NONTWIDDLED,
    PVR_FILTER_BILINEAR
};

static inline void pvr_poly_cxt_txr(pvr_poly_cxt_t *cxt, pvr_list_t list, int fmt, int w, int h,
                                    pvr_ptr_t tex, int filter) {
    (void)cxt; (void)list; (void)fmt; (void)w; (void)h; (void)tex; (void)filter;
}

static inline void pvr_list_begin(pvr_list_t list) { (void)list; }
static inline void pvr_list_finish(void) {}
static inline void pvr_poly_cxt_col(pvr_poly_cxt_t *cxt, pvr_list_t list) { (void)cxt; (void)list; }
static inline void pvr_poly_compile(pvr_poly_hdr_t *hdr, pvr_poly_cxt_t *cxt) { (void)hdr; (void)cxt; }
static inline uint32_t sh4der_sqsend_begin(void) { return 0u; }
static inline void sh4der_sqsend_end(uint32_t sq) { (void)sq; }
static inline uint32_t sh4der_sqsend_hdr(uint32_t sq, const pvr_poly_hdr_t *h) { (void)h; return sq; }
static inline uint32_t sh4der_sqsend_vtx(uint32_t sq, int cmd, float x, float y, float z,
                                         float u, float v, uint32_t argb) {
    (void)cmd; (void)x; (void)y; (void)z; (void)u; (void)v; (void)argb;
    return sq;
}
#endif



