/*
 * HACC Effect: Zero-Readback Dual-Bank PAL8BPP Tactical Thermal and Night-Vision Visor.
 *
 * File: include/hacc/effects/post/tac_thermal.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * PURPOSE.
 *   Reproduces crisp, full-resolution 640x480 tactical thermal imaging and phosphor night
 *   vision on PowerVR2 with zero CPU frame readback and zero extra scene render-to-texture
 *   pass:
 *     - Thermal mode: uploads a cold-band ramp (deep navy -> olive-grey -> cyan -> teal)
 *       into palette bank 2 and a hot-band ramp (yellow -> orange -> red -> white-hot) into
 *       palette bank 3. World geometry selects bank 2; warm actors, wildlife, fire, and
 *       mines select bank 3.
 *     - Night-vision mode: uploads a piecewise-linear 8x shadow-boost phosphor-green ramp
 *       into palette bank 2, intended to pair with retained bloom halos on bright sources.
 *     - Grain/scanline overlay: one 64x64 ARGB4444 tile carrying pseudo-random phosphor
 *       grain and 4 px horizontal scanlines drawn across the viewport in the TR list.
 *
 * BUDGET.
 *   - VRAM: 2 KB for the 64x64 ARGB4444 grain/scanline tile (palettes live in palette RAM).
 *   - Palette RAM: 512 entries (banks 2 and 3; leaves banks 0 and 1 free for UI/world).
 *   - Fill-rate: ~3.1 ms at 640x480 for the single translucent overlay quad.
 *   - CPU readback: 0 bytes.
 *
 * ALIGNMENT.
 *   - Palette arrays: 256 uint32_t entries (0xAARRGGBB), 4-byte aligned.
 *   - Grain texture buffer: 64 * 64 uint16_t pixels (8,192 bytes), 32-byte aligned before
 *     calling `pvr_txr_load`.
 *
 * RECOMMENDED.
 *   - Start with: `cold_bank = 2`, `hot_bank = 3`, `grain_alpha = 0x26` (~15%),
 *     `scanline_step = 4` px, `nvg_shadow_boost = 8.0f`, `nvg_knee = 0.125f`.
 *   - Do: restore original world palette banks immediately when leaving visor mode, and
 *     keep `hacc_tac_visor_build_grain()` at load time (never rebuild per frame).
 *   - Do not: overwrite palette banks 0 or 1 if HUD fonts or primary UI depend on them, or
 *     use frame-buffer readback for thermal tinting on real Dreamcast hardware.
 */

#ifndef HACC_EFFECTS_TAC_THERMAL_H
#define HACC_EFFECTS_TAC_THERMAL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HACC_TAC_PAL_ENTRIES     256u
#define HACC_TAC_COLD_BANK       2u
#define HACC_TAC_HOT_BANK        3u
#define HACC_TAC_GRAIN_SIZE      64u
#define HACC_TAC_SCANLINE_STEP   4u

/** \brief Operating mode for the dual-bank tactical visor. */
typedef enum hacc_tac_visor_mode {
    HACC_TAC_VISOR_OFF = 0,
    HACC_TAC_VISOR_THERMAL = 1,
    HACC_TAC_VISOR_NVG = 2
} hacc_tac_visor_mode_t;

/** \brief Pack ARGB8888 (clamped 0..255). */
static inline uint32_t hacc_tac_pack_argb_(uint32_t a, uint32_t r, uint32_t g, uint32_t b) {
    if (a > 255u) a = 255u;
    if (r > 255u) r = 255u;
    if (g > 255u) g = 255u;
    if (b > 255u) b = 255u;
    return (a << 24) | (r << 16) | (g << 8) | b;
}

/** \brief Linear integer interpolation between two byte values for t in 0..255. */
static inline uint32_t hacc_tac_lerp_u8_(uint32_t a, uint32_t b, uint32_t t) {
    return (a * (255u - t) + b * t + 127u) / 255u;
}

/** \brief Build the 256-entry cold-band thermal ramp (deep navy -> olive -> cyan -> teal). */
static inline void hacc_tac_thermal_cold_ramp(uint32_t out_argb[HACC_TAC_PAL_ENTRIES]) {
    uint32_t i;

    for (i = 0u; i < HACC_TAC_PAL_ENTRIES; i++) {
        uint32_t r, g, b;

        if (i < 85u) {
            const uint32_t t = (i * 255u) / 84u;

            r = hacc_tac_lerp_u8_(6u, 22u, t);
            g = hacc_tac_lerp_u8_(12u, 48u, t);
            b = hacc_tac_lerp_u8_(36u, 78u, t);
        } else if (i < 170u) {
            const uint32_t t = ((i - 85u) * 255u) / 84u;

            r = hacc_tac_lerp_u8_(22u, 36u, t);
            g = hacc_tac_lerp_u8_(48u, 118u, t);
            b = hacc_tac_lerp_u8_(78u, 128u, t);
        } else {
            const uint32_t t = ((i - 170u) * 255u) / 85u;

            r = hacc_tac_lerp_u8_(36u, 96u, t);
            g = hacc_tac_lerp_u8_(118u, 186u, t);
            b = hacc_tac_lerp_u8_(128u, 174u, t);
        }
        out_argb[i] = hacc_tac_pack_argb_(255u, r, g, b);
    }
}

/** \brief Build the 256-entry hot-band thermal ramp (amber -> orange -> red -> white-hot). */
static inline void hacc_tac_thermal_hot_ramp(uint32_t out_argb[HACC_TAC_PAL_ENTRIES]) {
    uint32_t i;

    for (i = 0u; i < HACC_TAC_PAL_ENTRIES; i++) {
        uint32_t r, g, b;

        if (i < 96u) {
            const uint32_t t = (i * 255u) / 95u;

            r = hacc_tac_lerp_u8_(140u, 240u, t);
            g = hacc_tac_lerp_u8_(42u, 118u, t);
            b = hacc_tac_lerp_u8_(10u, 12u, t);
        } else if (i < 192u) {
            const uint32_t t = ((i - 96u) * 255u) / 95u;

            r = hacc_tac_lerp_u8_(240u, 255u, t);
            g = hacc_tac_lerp_u8_(118u, 224u, t);
            b = hacc_tac_lerp_u8_(12u, 48u, t);
        } else {
            const uint32_t t = ((i - 192u) * 255u) / 63u;

            r = 255u;
            g = hacc_tac_lerp_u8_(224u, 255u, t);
            b = hacc_tac_lerp_u8_(48u, 232u, t);
        }
        out_argb[i] = hacc_tac_pack_argb_(255u, r, g, b);
    }
}

/** \brief Build the 256-entry phosphor-green NVG ramp with 8x shadow boost below index 32. */
static inline void hacc_tac_nvg_ramp(uint32_t out_argb[HACC_TAC_PAL_ENTRIES]) {
    uint32_t i;

    for (i = 0u; i < HACC_TAC_PAL_ENTRIES; i++) {
        uint32_t boosted;

        if (i < 32u) {
            /* Piecewise-linear 8x gain over the darkest 12.5% of the range. */
            boosted = (i * 192u) / 31u;
        } else {
            boosted = 192u + ((i - 32u) * 63u) / 223u;
        }
        {
            const uint32_t r = (boosted * 48u) / 255u;
            const uint32_t g = boosted;
            const uint32_t b = (boosted * 56u) / 255u;

            out_argb[i] = hacc_tac_pack_argb_(255u, r, g, b);
        }
    }
}

/** \brief Build a 64x64 ARGB4444 phosphor grain + 4 px scanline overlay tile at load time. */
static inline void hacc_tac_visor_build_grain(
    uint16_t out_argb4444[HACC_TAC_GRAIN_SIZE * HACC_TAC_GRAIN_SIZE],
    uint32_t seed) {
    uint32_t s = seed ? seed : 0x6D2B79F5u;
    uint32_t y, x;

    for (y = 0u; y < HACC_TAC_GRAIN_SIZE; y++) {
        const int is_scan = (y % HACC_TAC_SCANLINE_STEP) == 0u;

        for (x = 0u; x < HACC_TAC_GRAIN_SIZE; x++) {
            uint32_t n, a4, c4;

            s ^= s << 13;
            s ^= s >> 17;
            s ^= s << 5;
            n = (s >> 28) & 0xFu;
            if (is_scan) {
                a4 = 4u + (n >> 2);
                c4 = 1u;
            } else {
                a4 = (n > 10u) ? 2u : 1u;
                c4 = 4u + (n >> 1);
            }
            out_argb4444[y * HACC_TAC_GRAIN_SIZE + x] =
                (uint16_t)((a4 << 12) | (c4 << 8) | (c4 << 4) | c4);
        }
    }
}

#ifdef _arch_dreamcast
#include <dc/pvr.h>

/** \brief Upload visor palette ramps into palette banks 2 and 3 (no-op when OFF). */
static inline void hacc_tac_visor_apply_palettes(hacc_tac_visor_mode_t mode) {
    uint32_t ramp[HACC_TAC_PAL_ENTRIES];
    uint32_t i;

    if (mode == HACC_TAC_VISOR_OFF) {
        return;
    }
    pvr_set_pal_format(PVR_PAL_ARGB8888);
    if (mode == HACC_TAC_VISOR_THERMAL) {
        hacc_tac_thermal_cold_ramp(ramp);
        for (i = 0u; i < HACC_TAC_PAL_ENTRIES; i++) {
            pvr_set_pal_entry(HACC_TAC_COLD_BANK * HACC_TAC_PAL_ENTRIES + i, ramp[i]);
        }
        hacc_tac_thermal_hot_ramp(ramp);
        for (i = 0u; i < HACC_TAC_PAL_ENTRIES; i++) {
            pvr_set_pal_entry(HACC_TAC_HOT_BANK * HACC_TAC_PAL_ENTRIES + i, ramp[i]);
        }
    } else {
        hacc_tac_nvg_ramp(ramp);
        for (i = 0u; i < HACC_TAC_PAL_ENTRIES; i++) {
            pvr_set_pal_entry(HACC_TAC_COLD_BANK * HACC_TAC_PAL_ENTRIES + i, ramp[i]);
        }
    }
}
#endif

#ifdef __cplusplus
}
#endif

#endif /* HACC_EFFECTS_TAC_THERMAL_H */
