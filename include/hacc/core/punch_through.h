/*
 * HACC Core: the punch-through alpha reference, one setting for the whole frame.
 *
 * A polygon in the punch-through list draws a pixel only where its alpha (texture alpha
 * times vertex alpha) is at least the reference value held in one chip register. The chip
 * reads that register while it renders, so it applies to every punch-through polygon of a
 * frame. KallistiOS does not set it, so a program that draws punch-through polygons sets it
 * once in its frame set-up, while the chip is idle.
 *
 * hacc_punch_ref_set is the only HACC code that writes this register. Effects read the
 * setting with hacc_punch_ref_get and never write it; one that needs a different reference
 * asks the program to choose it for the frame.
 *
 * The parallax steps of the surface materials cut with alpha 0 or 255, so any reference
 * from 1 to 255 suits them; HACC_PUNCH_REF_DEFAULT is the middle.
 *
 * File: include/hacc/core/punch_through.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_CORE_PUNCH_THROUGH_H
#define HACC_CORE_PUNCH_THROUGH_H

#include <stdint.h>

/* The reference a frame uses unless its set-up picks another. */
#define HACC_PUNCH_REF_DEFAULT 128u

/* The bits of the register that hold the reference. */
#define HACC_PUNCH_REF_MASK    0xffu

#ifdef _arch_dreamcast
#include <kos.h>

/* kosmos:node
   id: hacc.pt.ref_set
   title: PT alpha ref set
   call: hacc_punch_ref_set
   stage: setup
   arg: ref int "Alpha ref" min=0 max=255 default=128
*/
/* Set the punch-through reference, 0 to 255. Call only while the chip is idle. */
static inline void hacc_punch_ref_set(uint32_t ref) {
    PVR_SET(PVR_PT_ALPHA_REF, ref & HACC_PUNCH_REF_MASK);
}

/* kosmos:node
   id: hacc.pt.ref_get
   title: PT alpha ref get
   call: hacc_punch_ref_get
   stage: pure
   out: return int "Alpha ref"
*/
/* The punch-through reference the chip holds now. */
static inline uint32_t hacc_punch_ref_get(void) {
    return PVR_GET(PVR_PT_ALPHA_REF) & HACC_PUNCH_REF_MASK;
}
#endif

#endif
