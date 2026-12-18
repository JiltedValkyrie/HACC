/*
 * HACC (Holly ACC2) - Programmable 2-register pixel shader bytecode VM
 * Runs custom per-pixel math directly in the PowerVR2 / Holly TSP blender.
 */

#ifndef HACC_VM_H
#define HACC_VM_H

#include <stdbool.h>
#include <stdint.h>

#define HACC_OP_COL_WHITE 0xffffffffu

enum hacc_op {
    HACC_OP_LOAD_TEX = 0,
    HACC_OP_MUL_TEX,
    HACC_OP_ADD_TEX,
    HACC_OP_SUB_TEX,
    HACC_OP_ACC2_LOAD,
    HACC_OP_ACC2_MUL,
    HACC_OP_ACC2_ADD_R0,
    HACC_OP_ACC2_MUL_R0
};

typedef struct hacc_insn {
    uint8_t  op;
    void    *tex;
    uint32_t fmt;
} hacc_insn_t;

static inline uint32_t hacc_clamp255(uint32_t v) {
    if (v > 255u) {
        return 255u;
    }
    return v;
}

/* Holly TSP normalizes an 8-bit blend weight by mapping 255 to 256. */
static inline uint32_t hacc_kbyte(uint32_t x) {
    return x + (x == 255u);
}

/* Exact Holly 2.42 TSP 8-bit scalar reference evaluator for host verification. */
static inline uint32_t hacc_ref_eval_u8(const uint8_t *ops,
                                        const uint8_t *vals,
                                        uint32_t count) {
    uint32_t r0 = 0u;
    uint32_t r1 = 0u;
    uint32_t k;

    for (k = 0u; k < count; k++) {
        const uint32_t v = vals[k];

        if (ops[k] == HACC_OP_LOAD_TEX) {
            r0 = v;
        } else if (ops[k] == HACC_OP_MUL_TEX) {
            r0 = (r0 * hacc_kbyte(v)) >> 8;
        } else if (ops[k] == HACC_OP_ADD_TEX) {
            r0 = hacc_clamp255(r0 + v);
        } else if (ops[k] == HACC_OP_SUB_TEX) {
            r0 = (r0 > v) ? (r0 - v) : 0u;
        } else if (ops[k] == HACC_OP_ACC2_LOAD) {
            r1 = v;
        } else if (ops[k] == HACC_OP_ACC2_MUL) {
            r1 = (r1 * hacc_kbyte(v)) >> 8;
        } else if (ops[k] == HACC_OP_ACC2_ADD_R0) {
            r0 = hacc_clamp255(r0 + r1);
        } else if (ops[k] == HACC_OP_ACC2_MUL_R0) {
            r0 = (r0 * hacc_kbyte(r1)) >> 8;
        }
    }
    return r0;
}

#ifdef _arch_dreamcast
#include <kos.h>
#include "sh4der_pvrx.h"
#include "sh4der_sqsend.h"

static inline void hacc_send_quad(const pvr_poly_hdr_t *hdr,
                                  float w,
                                  float h,
                                  float z,
                                  uint32_t argb) {
    uint32_t sq = sh4der_sqsend_begin();

    sq = sh4der_sqsend_hdr(sq, hdr);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, 0.0f, z, 0.0f, 0.0f, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     w,    0.0f, z, 1.0f, 0.0f, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX,     0.0f, h,    z, 0.0f, 1.0f, argb);
    sq = sh4der_sqsend_vtx(sq, PVR_CMD_VERTEX_EOL, w,    h,    z, 1.0f, 1.0f, argb);
    sh4der_sqsend_end(sq);
}

static inline void hacc_compile_txr(pvr_poly_hdr_t *hdr,
                                    pvr_list_t list,
                                    int fmt,
                                    int tw,
                                    int th,
                                    pvr_ptr_t tex,
                                    pvr_blend_mode_t src,
                                    pvr_blend_mode_t dst,
                                    bool src_acc2,
                                    bool dst_acc2) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, list, fmt, tw, th, tex, PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    if (list == PVR_LIST_TR_POLY) {
        cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = src;
        cxt.blend.dst = dst;
        cxt.blend.src_enable = src_acc2;
        cxt.blend.dst_enable = dst_acc2;
    }
    pvr_poly_compile(hdr, &cxt);
}

static inline void hacc_compile_col(pvr_poly_hdr_t *hdr,
                                    pvr_list_t list,
                                    pvr_blend_mode_t src,
                                    pvr_blend_mode_t dst,
                                    bool src_acc2,
                                    bool dst_acc2) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, list);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    if (list == PVR_LIST_TR_POLY) {
        cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = src;
        cxt.blend.dst = dst;
        cxt.blend.src_enable = src_acc2;
        cxt.blend.dst_enable = dst_acc2;
    }
    pvr_poly_compile(hdr, &cxt);
}

/* Submit a HACC bytecode sequence inside an active PVR scene pass. */
static inline void hacc_vm_emit_quad(const hacc_insn_t *prog,
                                     uint32_t count,
                                     float w,
                                     float h) {
    pvr_poly_hdr_t hdr;
    uint32_t k;
    float z = 2.0f;

    pvr_list_begin(PVR_LIST_OP_POLY);
    for (k = 0u; k < count; k++) {
        if (prog[k].op == HACC_OP_LOAD_TEX) {
            hacc_compile_txr(&hdr, PVR_LIST_OP_POLY, (int)prog[k].fmt,
                             (int)w, (int)h, (pvr_ptr_t)prog[k].tex,
                             PVR_BLEND_ONE, PVR_BLEND_ZERO, false, false);
            hacc_send_quad(&hdr, w, h, 1.0f, HACC_OP_COL_WHITE);
        }
    }
    pvr_list_finish();

    pvr_list_begin(PVR_LIST_TR_POLY);
    for (k = 0u; k < count; k++) {
        const hacc_insn_t *in = &prog[k];

        if (in->op == HACC_OP_LOAD_TEX) {
            continue;
        }
        if (in->op == HACC_OP_MUL_TEX) {
            hacc_compile_txr(&hdr, PVR_LIST_TR_POLY, (int)in->fmt,
                             (int)w, (int)h, (pvr_ptr_t)in->tex,
                             PVR_BLEND_ZERO, PVR_BLEND_DESTCOLOR, false, false);
            hacc_send_quad(&hdr, w, h, z, HACC_OP_COL_WHITE);
            z += 1.0f;
        } else if (in->op == HACC_OP_ADD_TEX) {
            hacc_compile_txr(&hdr, PVR_LIST_TR_POLY, (int)in->fmt,
                             (int)w, (int)h, (pvr_ptr_t)in->tex,
                             PVR_BLEND_ONE, PVR_BLEND_ONE, false, false);
            hacc_send_quad(&hdr, w, h, z, HACC_OP_COL_WHITE);
            z += 1.0f;
        } else if (in->op == HACC_OP_SUB_TEX) {
            hacc_compile_col(&hdr, PVR_LIST_TR_POLY,
                             PVR_BLEND_INVDESTCOLOR, PVR_BLEND_ZERO, false, false);
            hacc_send_quad(&hdr, w, h, z, HACC_OP_COL_WHITE);
            z += 1.0f;
            hacc_compile_txr(&hdr, PVR_LIST_TR_POLY, (int)in->fmt,
                             (int)w, (int)h, (pvr_ptr_t)in->tex,
                             PVR_BLEND_ONE, PVR_BLEND_ONE, false, false);
            hacc_send_quad(&hdr, w, h, z, HACC_OP_COL_WHITE);
            z += 1.0f;
            hacc_compile_col(&hdr, PVR_LIST_TR_POLY,
                             PVR_BLEND_INVDESTCOLOR, PVR_BLEND_ZERO, false, false);
            hacc_send_quad(&hdr, w, h, z, HACC_OP_COL_WHITE);
            z += 1.0f;
        } else if (in->op == HACC_OP_ACC2_LOAD) {
            hacc_compile_txr(&hdr, PVR_LIST_TR_POLY, (int)in->fmt,
                             (int)w, (int)h, (pvr_ptr_t)in->tex,
                             PVR_BLEND_ONE, PVR_BLEND_ZERO, false, true);
            hacc_send_quad(&hdr, w, h, z, HACC_OP_COL_WHITE);
            z += 1.0f;
        } else if (in->op == HACC_OP_ACC2_MUL) {
            hacc_compile_txr(&hdr, PVR_LIST_TR_POLY, (int)in->fmt,
                             (int)w, (int)h, (pvr_ptr_t)in->tex,
                             PVR_BLEND_ZERO, PVR_BLEND_DESTCOLOR, false, true);
            hacc_send_quad(&hdr, w, h, z, HACC_OP_COL_WHITE);
            z += 1.0f;
        } else if (in->op == HACC_OP_ACC2_ADD_R0) {
            hacc_compile_col(&hdr, PVR_LIST_TR_POLY,
                             PVR_BLEND_ONE, PVR_BLEND_ONE, true, false);
            hacc_send_quad(&hdr, w, h, z, HACC_OP_COL_WHITE);
            z += 1.0f;
        } else if (in->op == HACC_OP_ACC2_MUL_R0) {
            hacc_compile_col(&hdr, PVR_LIST_TR_POLY,
                             PVR_BLEND_ZERO, PVR_BLEND_DESTCOLOR, true, false);
            hacc_send_quad(&hdr, w, h, z, HACC_OP_COL_WHITE);
            z += 1.0f;
        }
    }
    pvr_list_finish();
}

static inline void hacc_vm_exec_quad(const hacc_insn_t *prog,
                                     uint32_t count,
                                     float w,
                                     float h) {
    sh4der_pvrx_scene_begin();
    hacc_vm_emit_quad(prog, count, w, h);
    sh4der_pvrx_scene_finish();
    sh4der_pvrx_wait_idle();
}
#endif

#endif
