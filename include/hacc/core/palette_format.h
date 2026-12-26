/*
 * HACC Core: the palette format, one setting for the whole frame.
 *
 * The chip holds 1024 palette entries (64 banks of 16, or 4 banks of 256) and reads every one
 * of them in a single format, set by one register that the chip reads while it renders. So
 * the format is not a property of a material or an effect: every palette user drawn in a
 * frame (the parallax steps of the surface materials, the lookup tables of math/lut_pal.h,
 * the post-process volume) sees the same format. A program picks it once, in its frame
 * set-up, and every palette user packs its entries with hacc_palette_pack.
 *
 * Which format to pick:
 *   - ARGB4444, the default. Each channel has 4 bits. A parallax step read through a palette
 *     costs about 53 to 95 us per 10,000 covered pixels in this format. Grading and lookup
 *     tables then hold 16 levels per channel, not 256.
 *   - ARGB8888. Each channel has 8 bits, so a scene that needs 8-bit grading picks it. The
 *     same parallax step then costs about 200 us per 10,000 covered pixels, about twice as
 *     much: the chip reads a palettised texel more slowly with 32-bit entries.
 *   - RGB565 and ARGB1555 are also accepted, for programs that want them.
 *
 * Rules:
 *   - hacc_palette_format_set is the only HACC call that writes the format register. Call
 *     it only while the chip is idle (before the first frame, or after a wait for the last
 *     render), because a render in flight reads it.
 *   - Entries already written are not converted when the format changes. Write them again.
 *
 * File: include/hacc/core/palette_format.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_CORE_PALETTE_FORMAT_H
#define HACC_CORE_PALETTE_FORMAT_H

#include <stdint.h>

/* The four palette formats, with the register values KallistiOS gives them (pvr_palfmt_t). */
typedef enum hacc_palette_format {
    HACC_PALETTE_ARGB1555 = 0,
    HACC_PALETTE_RGB565 = 1,
    HACC_PALETTE_ARGB4444 = 2,
    HACC_PALETTE_ARGB8888 = 3
} hacc_palette_format_t;

/* The format a frame uses unless its set-up picks another. */
#define HACC_PALETTE_FORMAT_DEFAULT HACC_PALETTE_ARGB4444

/* The bits of the format register that hold the format. */
#define HACC_PALETTE_FORMAT_MASK    3u

/* Where each channel sits in an ARGB8888 colour. */
#define HACC_PALETTE_SHIFT_A        24u
#define HACC_PALETTE_SHIFT_R        16u
#define HACC_PALETTE_SHIFT_G        8u
#define HACC_PALETTE_CHANNEL_MASK   0xffu

/* The lowest alpha that counts as opaque in ARGB1555. */
#define HACC_PALETTE_1555_ALPHA_MIN 128u

/* One channel of an ARGB8888 colour, 0 to 255. */
static inline uint32_t hacc_palette_channel_(uint32_t argb, uint32_t shift) {
    return (argb >> shift) & HACC_PALETTE_CHANNEL_MASK;
}

/* Pack an ARGB8888 colour as an ARGB4444 entry: the top 4 bits of each channel. */
static inline uint32_t hacc_palette_pack_4444_(uint32_t argb) {
    const uint32_t a = hacc_palette_channel_(argb, HACC_PALETTE_SHIFT_A) >> 4;
    const uint32_t r = hacc_palette_channel_(argb, HACC_PALETTE_SHIFT_R) >> 4;
    const uint32_t g = hacc_palette_channel_(argb, HACC_PALETTE_SHIFT_G) >> 4;
    const uint32_t b = hacc_palette_channel_(argb, 0u) >> 4;

    return (a << 12) | (r << 8) | (g << 4) | b;
}

/* Pack an ARGB8888 colour as an RGB565 entry. Alpha is dropped. */
static inline uint32_t hacc_palette_pack_565_(uint32_t argb) {
    const uint32_t r = hacc_palette_channel_(argb, HACC_PALETTE_SHIFT_R) >> 3;
    const uint32_t g = hacc_palette_channel_(argb, HACC_PALETTE_SHIFT_G) >> 2;
    const uint32_t b = hacc_palette_channel_(argb, 0u) >> 3;

    return (r << 11) | (g << 5) | b;
}

/* Pack an ARGB8888 colour as an ARGB1555 entry: alpha 128 and over is opaque. */
static inline uint32_t hacc_palette_pack_1555_(uint32_t argb) {
    const uint32_t a = hacc_palette_channel_(argb, HACC_PALETTE_SHIFT_A);
    const uint32_t r = hacc_palette_channel_(argb, HACC_PALETTE_SHIFT_R) >> 3;
    const uint32_t g = hacc_palette_channel_(argb, HACC_PALETTE_SHIFT_G) >> 3;
    const uint32_t b = hacc_palette_channel_(argb, 0u) >> 3;
    uint32_t bit = 0u;

    if (a >= HACC_PALETTE_1555_ALPHA_MIN) {
        bit = 1u;
    }
    return (bit << 15) | (r << 10) | (g << 5) | b;
}

/*
 * Pack an ARGB8888 colour as one palette entry in format fmt. A 16-bit format leaves the
 * upper half of the entry 0, as the chip wants. Usable on the host.
 */
/* kosmos:node
   id: hacc.palette.pack_as
   title: Pack palette entry
   call: hacc_palette_pack_as
   stage: pure
   arg: fmt int "Palette format" min=0 max=3 default=2
   arg: argb int "ARGB8888" default=0
   out: return int "Packed entry"
*/
static inline uint32_t hacc_palette_pack_as(hacc_palette_format_t fmt, uint32_t argb) {
    switch (fmt) {
    case HACC_PALETTE_ARGB4444:
        return hacc_palette_pack_4444_(argb);
    case HACC_PALETTE_RGB565:
        return hacc_palette_pack_565_(argb);
    case HACC_PALETTE_ARGB1555:
        return hacc_palette_pack_1555_(argb);
    default:
        return argb;
    }
}

#ifdef _arch_dreamcast
#include <kos.h>

_Static_assert((int)HACC_PALETTE_ARGB4444 == (int)PVR_PAL_ARGB4444,
               "palette format values must match KallistiOS");
_Static_assert((int)HACC_PALETTE_ARGB8888 == (int)PVR_PAL_ARGB8888,
               "palette format values must match KallistiOS");

/*
 * Set the palette format of the whole frame. Call it once in the frame set-up, while the
 * chip is idle, then write (or write again) every palette entry the frame uses.
 */
static inline void hacc_palette_format_set(hacc_palette_format_t fmt) {
    pvr_set_pal_format((pvr_palfmt_t)fmt);
}

/* The palette format the chip holds now, read from its register. */
static inline hacc_palette_format_t hacc_palette_format_get(void) {
    return (hacc_palette_format_t)(PVR_GET(PVR_PALETTE_CFG) & HACC_PALETTE_FORMAT_MASK);
}

/* Pack an ARGB8888 colour as one palette entry in the format the chip holds now. */
static inline uint32_t hacc_palette_pack(uint32_t argb) {
    return hacc_palette_pack_as(hacc_palette_format_get(), argb);
}
#endif

#endif
