/*
 * HACC: two small library routines kept in HACC so it builds on older library versions.
 *
 * File: include/hacc/core/lib_compat.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * KOSMOS Maths' ksma_float_bits and SH4DER-PVR's sh4der_sqsend_bytes_run are static inline and
 * neither library has a version or feature macro for them, so HACC cannot test for them. The
 * wrappers below always use their own copy of the library's code.
 */

#ifndef HACC_CORE_LIB_COMPAT_H
#define HACC_CORE_LIB_COMPAT_H

#include <assert.h>
#include <stddef.h>
#include <stdint.h>

/* Matches KOSMOS Maths' ksma_float_bits (a union pun); works on older library versions. */
static inline uint32_t hacc_float_bits(float value) {
    union {
        float f;
        uint32_t u;
    } pun;

    pun.f = value;
    return pun.u;
}

#ifdef _arch_dreamcast

#include "sh4der_sqsend.h"

/*
 * Matches SH4DER-PVR's sh4der_sqsend_bytes_run; works on older library versions.
 * Sends a run of 32-byte records through the store queues, one after another; each record's
 * first word is its command. bytes must be a multiple of 32 (asserted, as the library does; a
 * shorter tail is not sent). data sits on 32 bytes.
 */
static inline void hacc_sq_bytes_run(const void *data, size_t bytes) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t sq = sh4der_sqsend_begin();
    size_t off;

    assert((bytes & 31u) == 0u);
    for (off = 0u; off + 32u <= bytes; off += 32u) {
        const ksma_sqsend_rec_t *rec = (const ksma_sqsend_rec_t *)(const void *)(p + off);

        sq = sh4der_sqsend_rec_put_c(sq, rec, rec->flags);
    }
    sh4der_sqsend_end(sq);
}

#endif /* _arch_dreamcast */

#endif /* HACC_CORE_LIB_COMPAT_H */
