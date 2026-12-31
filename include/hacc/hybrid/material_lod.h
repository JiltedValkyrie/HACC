/*
 * HACC Hybrid (optional SH-4 helper): 3-tier distance material LOD selector.
 *
 * File: include/hacc/hybrid/material_lod.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * Selects the material shading tier for a mesh or material slot from camera distance:
 *   - Close  (dist <  near_end_m):                 PAL8 S3 masked palette + optional PVR bump.
 *   - Medium (near_end_m <= dist < mid_end_m):     PAL8 S3 masked palette flat (no bump).
 *   - Far+   (dist >= mid_end_m):                  Opaque base pass only; all extra layers off.
 *
 * Material slots marked in slot_lock_fused override Close and Medium to HACC_MAT_TIER_FUSED
 * (with hardware bump at Close only when bump_enabled is true) so mirror/chrome slots such
 * as visors keep per-vertex reflection, and drop to HACC_MAT_TIER_FLAT_OPAQUE at Far+.
 */

#ifndef HACC_HYBRID_MATERIAL_LOD_H
#define HACC_HYBRID_MATERIAL_LOD_H

#include <stdbool.h>
#include <stdint.h>
#include <sh4zam/shz_sh4zam.h>

/* Maximum material slot index supported by the 32-bit slot_lock_fused mask. */
#define HACC_MAT_LOD_MAX_SLOTS 32u

/* Projected screen-size mip-band thresholds (pixels) matching hardware mip bands. */
#define HACC_MIP0_PX           256.0f
#define HACC_MIP1_PX           128.0f
#define HACC_MIP2_PX           64.0f
#define HACC_MIP_MIN_DEPTH     1.0e-4f
#define HACC_MIP_MAX_SCREEN_PX 1.0e6f

/*
 * Material shading tiers for 3-tier distance LOD plus per-slot fused chrome override.
 */
typedef enum hacc_mat_tier {
    HACC_MAT_TIER_PALETTE_BUMP = 0,
    HACC_MAT_TIER_PALETTE_FLAT = 1,
    HACC_MAT_TIER_FLAT_OPAQUE = 2,
    HACC_MAT_TIER_FUSED = 3
} hacc_mat_tier_t;

/*
 * Distance thresholds and feature flags for 3-tier material LOD selection.
 *   near_end_m       close/medium boundary in metres (Close when dist_m < near_end_m)
 *   mid_end_m        medium/far boundary in metres (Medium when dist_m < mid_end_m)
 *   slot_lock_fused  bitmask (1u << slot) of slots forced to Fused at Close and Medium
 *   bump_enabled     enables hardware PVR bump pass at Close range
 */
typedef struct hacc_mat_lod_cfg {
    float near_end_m;
    float mid_end_m;
    uint32_t slot_lock_fused;
    bool bump_enabled;
} hacc_mat_lod_cfg_t;

/*
 * Select the base 3-tier material LOD for an object at distance dist_m metres.
 * Returns HACC_MAT_TIER_FLAT_OPAQUE if cfg is NULL.
 */
static inline hacc_mat_tier_t hacc_mat_lod_select(const hacc_mat_lod_cfg_t *cfg,
                                                  float dist_m) {
    if (!cfg) {
        return HACC_MAT_TIER_FLAT_OPAQUE;
    }
    if (dist_m < cfg->near_end_m) {
        return HACC_MAT_TIER_PALETTE_BUMP;
    }
    if (dist_m < cfg->mid_end_m) {
        return HACC_MAT_TIER_PALETTE_FLAT;
    }
    return HACC_MAT_TIER_FLAT_OPAQUE;
}

/*
 * Return true when material slot is locked to the fused chrome/mirror path.
 * Slots >= HACC_MAT_LOD_MAX_SLOTS are never locked.
 */
static inline bool hacc_mat_lod_slot_locked(const hacc_mat_lod_cfg_t *cfg, uint32_t slot) {
    if (!cfg || slot >= HACC_MAT_LOD_MAX_SLOTS) {
        return false;
    }
    return (cfg->slot_lock_fused & (1u << slot)) != 0u;
}

/*
 * Select the effective material tier for a specific material slot at distance dist_m.
 * Locked slots return HACC_MAT_TIER_FUSED at Close and Medium, and drop to
 * HACC_MAT_TIER_FLAT_OPAQUE at Far+.
 */
static inline hacc_mat_tier_t hacc_mat_lod_select_slot(const hacc_mat_lod_cfg_t *cfg,
                                                       float dist_m,
                                                       uint32_t slot) {
    const hacc_mat_tier_t tier = hacc_mat_lod_select(cfg, dist_m);

    if (tier != HACC_MAT_TIER_FLAT_OPAQUE && hacc_mat_lod_slot_locked(cfg, slot)) {
        return HACC_MAT_TIER_FUSED;
    }
    return tier;
}

/*
 * Return true when hardware PVR bump mapping should run at distance dist_m.
 * Bump runs only at Close range (dist_m < near_end_m) when bump_enabled is true;
 * Medium (PAL8 Flat or Fused) and Far+ (Flat Opaque) always disable bump.
 */
static inline bool hacc_mat_lod_use_bump(const hacc_mat_lod_cfg_t *cfg, float dist_m) {
    if (!cfg || !cfg->bump_enabled) {
        return false;
    }
    return dist_m < cfg->near_end_m;
}

/* Mip-map screen-size LOD bands (Mip 0-1 = NEAR, Mip 2 = FAR, Mip 3+ = XFAR). */
typedef enum hacc_mip_band {
    HACC_MIP_BAND_0 = 0,
    HACC_MIP_BAND_1 = 1,
    HACC_MIP_BAND_2 = 2,
    HACC_MIP_BAND_3P = 3
} hacc_mip_band_t;

/* 3-preset graphics quality levels for character shading tier selection. */
typedef enum hacc_char_preset {
    HACC_CHAR_PRESET_PERFORMANCE = 0,
    HACC_CHAR_PRESET_BALANCED = 1,
    HACC_CHAR_PRESET_FIDELITY = 2
} hacc_char_preset_t;

/* Character shading mode resolved from preset, mip band, and hero flag. */
typedef enum hacc_char_tier {
    HACC_CHAR_TIER_PAL_1P_BUMP = 0,
    HACC_CHAR_TIER_PAL_TURBO_VTX = 1,
    HACC_CHAR_TIER_PAL_TURBO_LUT = 2,
    HACC_CHAR_TIER_GREY_PBR = 3
} hacc_char_tier_t;

/*
 * Compute projected screen diameter in pixels using SH4ZAM fast reciprocal:
 *   screen_px = (2.0f * world_radius) * focal_px * shz_invf(depth)
 * Automatically scales with camera zoom/FOV (focal_px) and actor size (world_radius).
 */
static inline float hacc_mip_screen_px(float world_radius, float focal_px, float depth) {
    if (world_radius <= 0.0f || focal_px <= 0.0f) {
        return 0.0f;
    }
    if (depth <= HACC_MIP_MIN_DEPTH) {
        return HACC_MIP_MAX_SCREEN_PX;
    }
    return (2.0f * world_radius) * focal_px * shz_invf(depth);
}

/* Map a projected screen size in pixels to a mip-map band (0, 1, 2, or 3+). */
static inline hacc_mip_band_t hacc_mip_band_from_px(float screen_px) {
    if (screen_px >= HACC_MIP0_PX) {
        return HACC_MIP_BAND_0;
    }
    if (screen_px >= HACC_MIP1_PX) {
        return HACC_MIP_BAND_1;
    }
    if (screen_px >= HACC_MIP2_PX) {
        return HACC_MIP_BAND_2;
    }
    return HACC_MIP_BAND_3P;
}

/* Compute the mip-map LOD band directly from world radius, focal length, and depth. */
static inline hacc_mip_band_t hacc_mip_band_select(float world_radius,
                                                   float focal_px,
                                                   float depth) {
    return hacc_mip_band_from_px(hacc_mip_screen_px(world_radius, focal_px, depth));
}

/*
 * Return true when extra visor/detail layers (e.g. hardware bump TR pass) are enabled.
 * From MIP2 onward, drop extra layers except opaque and environment reflection.
 */
static inline bool hacc_mip_visor_bump_enabled(hacc_mip_band_t band) {
    return band <= HACC_MIP_BAND_1;
}

/*
 * Resolve character shading tier from graphics preset, mip-map band, hero status,
 * and cutscene context:
 *   Performance: MIP0-2 = PAL TURBO LUT, MIP3+ = Grey PBR (XFAR 1P)
 *   Balanced:    MIP0 = PAL TURBO VTX, MIP1 = LUT (gameplay) / VTX (cutscene),
 *                MIP2 = PAL TURBO LUT, MIP3+ = Grey PBR (XFAR 1P)
 *   Fidelity:    MIP0 = PAL 1P BUMP (hero) / PAL TURBO VTX (non-hero),
 *                MIP1 = PAL TURBO VTX, MIP2 = PAL TURBO LUT, MIP3+ = Grey PBR (XFAR 1P)
 */
static inline hacc_char_tier_t hacc_char_lod_select_ctx(hacc_char_preset_t preset,
                                                        hacc_mip_band_t band,
                                                        bool is_hero,
                                                        bool is_cutscene) {
    if (preset == HACC_CHAR_PRESET_PERFORMANCE) {
        return (band <= HACC_MIP_BAND_2) ? HACC_CHAR_TIER_PAL_TURBO_LUT
                                         : HACC_CHAR_TIER_GREY_PBR;
    }
    if (preset == HACC_CHAR_PRESET_BALANCED) {
        if (band == HACC_MIP_BAND_0) {
            return HACC_CHAR_TIER_PAL_TURBO_VTX;
        }
        if (band == HACC_MIP_BAND_1) {
            return is_cutscene ? HACC_CHAR_TIER_PAL_TURBO_VTX
                               : HACC_CHAR_TIER_PAL_TURBO_LUT;
        }
        return (band == HACC_MIP_BAND_2) ? HACC_CHAR_TIER_PAL_TURBO_LUT
                                         : HACC_CHAR_TIER_GREY_PBR;
    }
    if (band == HACC_MIP_BAND_0) {
        return is_hero ? HACC_CHAR_TIER_PAL_1P_BUMP : HACC_CHAR_TIER_PAL_TURBO_VTX;
    }
    if (band == HACC_MIP_BAND_1) {
        return HACC_CHAR_TIER_PAL_TURBO_VTX;
    }
    return (band == HACC_MIP_BAND_2) ? HACC_CHAR_TIER_PAL_TURBO_LUT
                                     : HACC_CHAR_TIER_GREY_PBR;
}

/* Gameplay wrapper resolving character shading tier with is_cutscene = false. */
static inline hacc_char_tier_t hacc_char_lod_select(hacc_char_preset_t preset,
                                                    hacc_mip_band_t band,
                                                    bool is_hero) {
    return hacc_char_lod_select_ctx(preset, band, is_hero, false);
}

/* Convenience wrapper computing projected mip band and resolving tier with cutscene flag. */
static inline hacc_char_tier_t hacc_char_lod_eval_ctx(hacc_char_preset_t preset,
                                                      float world_radius,
                                                      float focal_px,
                                                      float depth,
                                                      bool is_hero,
                                                      bool is_cutscene) {
    const hacc_mip_band_t band = hacc_mip_band_select(world_radius, focal_px, depth);

    return hacc_char_lod_select_ctx(preset, band, is_hero, is_cutscene);
}

/* Convenience wrapper computing projected mip band and resolving gameplay character tier. */
static inline hacc_char_tier_t hacc_char_lod_eval(hacc_char_preset_t preset,
                                                  float world_radius,
                                                  float focal_px,
                                                  float depth,
                                                  bool is_hero) {
    return hacc_char_lod_eval_ctx(preset, world_radius, focal_px, depth, is_hero, false);
}

/* Project-agnostic world surface shading layer bitmask flags. */
#define HACC_WORLD_LAYER_OPAQUE   (1u << 0)
#define HACC_WORLD_LAYER_BUMP     (1u << 1)
#define HACC_WORLD_LAYER_METALLIC (1u << 2)
#define HACC_WORLD_LAYER_RIM      (1u << 3)

/*
 * Resolve active world shading layers from graphics preset and mip-map band.
 * The opaque pin (opaque + detail + colour blend) is always retained at every band:
 *   Fidelity:    MIP0 = OPAQUE|BUMP|METALLIC|RIM, MIP1 = OPAQUE|BUMP|METALLIC,
 *                MIP2+ = OPAQUE|BUMP
 *   Balanced:    MIP0 = OPAQUE|BUMP|METALLIC|RIM, MIP1 = OPAQUE|BUMP|METALLIC,
 *                MIP2 = OPAQUE|BUMP, MIP3+ = OPAQUE
 *   Performance: MIP0 = OPAQUE|BUMP|METALLIC, MIP1 = OPAQUE|BUMP, MIP2+ = OPAQUE
 */
static inline uint32_t hacc_world_lod_select(hacc_char_preset_t preset,
                                             hacc_mip_band_t band) {
    if (preset == HACC_CHAR_PRESET_PERFORMANCE) {
        if (band == HACC_MIP_BAND_0) {
            return HACC_WORLD_LAYER_OPAQUE | HACC_WORLD_LAYER_BUMP
                   | HACC_WORLD_LAYER_METALLIC;
        }
        if (band == HACC_MIP_BAND_1) {
            return HACC_WORLD_LAYER_OPAQUE | HACC_WORLD_LAYER_BUMP;
        }
        return HACC_WORLD_LAYER_OPAQUE;
    }
    if (preset == HACC_CHAR_PRESET_BALANCED) {
        if (band == HACC_MIP_BAND_0) {
            return HACC_WORLD_LAYER_OPAQUE | HACC_WORLD_LAYER_BUMP
                   | HACC_WORLD_LAYER_METALLIC | HACC_WORLD_LAYER_RIM;
        }
        if (band == HACC_MIP_BAND_1) {
            return HACC_WORLD_LAYER_OPAQUE | HACC_WORLD_LAYER_BUMP
                   | HACC_WORLD_LAYER_METALLIC;
        }
        if (band == HACC_MIP_BAND_2) {
            return HACC_WORLD_LAYER_OPAQUE | HACC_WORLD_LAYER_BUMP;
        }
        return HACC_WORLD_LAYER_OPAQUE;
    }
    if (band == HACC_MIP_BAND_0) {
        return HACC_WORLD_LAYER_OPAQUE | HACC_WORLD_LAYER_BUMP
               | HACC_WORLD_LAYER_METALLIC | HACC_WORLD_LAYER_RIM;
    }
    if (band == HACC_MIP_BAND_1) {
        return HACC_WORLD_LAYER_OPAQUE | HACC_WORLD_LAYER_BUMP
               | HACC_WORLD_LAYER_METALLIC;
    }
    return HACC_WORLD_LAYER_OPAQUE | HACC_WORLD_LAYER_BUMP;
}

/*
 * Compute the maximum eye-space depth where the given mip band is still active,
 * matching hacc_mip_band_select(world_ref_radius, focal_px, depth):
 *   MIP0 -> (2 * r * focal_px) / HACC_MIP0_PX
 *   MIP1 -> (2 * r * focal_px) / HACC_MIP1_PX
 *   MIP2 -> (2 * r * focal_px) / HACC_MIP2_PX
 *   MIP3+ -> HACC_MIP_MAX_SCREEN_PX (unbounded within scene far plane)
 */
static inline float hacc_mip_band_max_depth(float world_ref_radius,
                                            float focal_px,
                                            hacc_mip_band_t band) {
    if (world_ref_radius <= 0.0f || focal_px <= 0.0f) {
        return 0.0f;
    }
    const float num = 2.0f * world_ref_radius * focal_px;

    if (band == HACC_MIP_BAND_0) {
        return num * (1.0f / HACC_MIP0_PX);
    }
    if (band == HACC_MIP_BAND_1) {
        return num * (1.0f / HACC_MIP1_PX);
    }
    if (band == HACC_MIP_BAND_2) {
        return num * (1.0f / HACC_MIP2_PX);
    }
    return HACC_MIP_MAX_SCREEN_PX;
}

/*
 * Return the maximum eye-space depth at which a world layer flag remains active
 * for (preset, world_ref_radius, focal_px). Returns 0.0f when the layer is off
 * at all bands, or HACC_MIP_MAX_SCREEN_PX when active through MIP3+.
 */
static inline float hacc_world_layer_max_depth(hacc_char_preset_t preset,
                                               uint32_t layer_flag,
                                               float world_ref_radius,
                                               float focal_px) {
    if ((hacc_world_lod_select(preset, HACC_MIP_BAND_3P) & layer_flag) != 0u) {
        return HACC_MIP_MAX_SCREEN_PX;
    }
    if ((hacc_world_lod_select(preset, HACC_MIP_BAND_2) & layer_flag) != 0u) {
        return hacc_mip_band_max_depth(world_ref_radius, focal_px, HACC_MIP_BAND_2);
    }
    if ((hacc_world_lod_select(preset, HACC_MIP_BAND_1) & layer_flag) != 0u) {
        return hacc_mip_band_max_depth(world_ref_radius, focal_px, HACC_MIP_BAND_1);
    }
    if ((hacc_world_lod_select(preset, HACC_MIP_BAND_0) & layer_flag) != 0u) {
        return hacc_mip_band_max_depth(world_ref_radius, focal_px, HACC_MIP_BAND_0);
    }
    return 0.0f;
}

#endif
