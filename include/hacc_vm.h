/*
 * Compatibility shim: forwards to modular hacc/core/asm.h and hacc/math/blend_alu.h.
 */

#ifndef HACC_VM_H
#define HACC_VM_H

#include "hacc/core/asm.h"
#include "hacc/math/blend_alu.h"

#define HACC_OP_LOAD_TEX     HACC_ASM_MOV_R0
#define HACC_OP_MUL_TEX      HACC_ASM_MUL_R0
#define HACC_OP_ADD_TEX      HACC_ASM_ADD_R0
#define HACC_OP_SUB_TEX      HACC_ASM_SUB_R0
#define HACC_OP_ACC2_LOAD    HACC_ASM_MOV_R1
#define HACC_OP_ACC2_MUL     HACC_ASM_MUL_R1
#define HACC_OP_ACC2_ADD_R0  HACC_ASM_ADD_R0_R1
#define HACC_OP_ACC2_MUL_R0  HACC_ASM_MUL_R0_R1

typedef hacc_asm_insn_t hacc_insn_t;

static inline uint32_t hacc_ref_eval_u8(const uint8_t *ops,
                                        const uint8_t *vals,
                                        uint32_t count) {
    return hacc_asm_eval_u8(ops, vals, (const uint8_t *)0, count);
}

#ifdef _arch_dreamcast
#define hacc_vm_emit_quad hacc_asm_emit_quad
#define hacc_vm_exec_quad hacc_asm_exec_quad
#endif

#endif
