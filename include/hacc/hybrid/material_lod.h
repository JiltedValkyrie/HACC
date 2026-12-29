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

/* Maximum material slot index supported by the 32-bit slot_lock_fused mask. */
#define HACC_MAT_LOD_MAX_SLOTS 32u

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

#endif
