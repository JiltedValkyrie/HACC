/*
 * HACC Effect: Sweeping Volumetric Searchlight Cone & Ground Ellipse Helper.
 *
 * File: include/hacc/effects/volume/searchlight_cone.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * PURPOSE.
 *   Computes sweeping searchlight cone geometry, ground-plane ellipse hit parameters,
 *   stealth cone containment tests, and frustum ring vertices on the SH-4 (zero <math.h>).
 *   Pairs naturally with translucent additive cone strips and PVR2 modifier volumes for
 *   zero-overdraw ground spotlight illumination.
 *
 * BUDGET.
 *   - VRAM: 0 KB (untextured additive/translucent cone strips).
 *   - CPU: ~60 SH-4 cycles per searchlight per frame.
 *
 * ALIGNMENT.
 *   - All structs use standard 4-byte float/uint32_t alignment.
 *
 * RECOMMENDED.
 *   - Start with: `half_angle_rad = 0.2618f` (15 deg), `seg_count = 16`,
 *                 `range_m = 28.0f`, `sweep_rad_per_s = 0.6f`.
 *   - Do: reuse `hacc_searchlight_contains_point()` for both visual highlighting and
 *         gameplay spotlight detection so the visible cone matches detection exactly.
 *   - Do not: use `seg_count > 24` on low-budget night scenes with many towers.
 */

#ifndef HACC_EFFECTS_SEARCHLIGHT_CONE_H
#define HACC_EFFECTS_SEARCHLIGHT_CONE_H

#include <stdbool.h>
#include <stdint.h>
#include <sh4zam/shz_scalar.h>
#include <sh4zam/shz_trig.h>
#include <sh4zam/shz_vector.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Static configuration for a sweeping volumetric searchlight. */
typedef struct hacc_searchlight_cfg {
    shz_vec3_t origin;
    float yaw_center;
    float yaw_sweep_amp;
    float sweep_rad_per_s;
    float pitch_rad;
    float half_angle_rad;
    float range_m;
    uint32_t argb;
} hacc_searchlight_cfg_t;

/** \brief Per-frame evaluated cone direction and ground-plane ellipse. */
typedef struct hacc_searchlight_frame {
    shz_vec3_t dir;
    shz_vec3_t ground_hit;
    float ground_radius_x;
    float ground_radius_z;
    bool hits_ground;
} hacc_searchlight_frame_t;

/** \brief Evaluate sweeping cone direction and ground ellipse intersection at `time_s`. */
static inline void hacc_searchlight_eval(const hacc_searchlight_cfg_t *cfg,
                                         float time_s,
                                         float ground_y,
                                         hacc_searchlight_frame_t *out) {
    const float yaw = shz_fmaf(shz_sinf(time_s * cfg->sweep_rad_per_s),
                               cfg->yaw_sweep_amp, cfg->yaw_center);
    const shz_sincos_t sy = shz_sincosf(yaw);
    const shz_sincos_t sp = shz_sincosf(cfg->pitch_rad);
    const shz_vec3_t dir = shz_vec3_init(sy.sin * sp.cos, sp.sin, sy.cos * sp.cos);

    out->dir = dir;
    out->hits_ground = false;
    out->ground_hit = shz_vec3_add(cfg->origin, shz_vec3_scale(dir, cfg->range_m));
    out->ground_radius_x = 0.0f;
    out->ground_radius_z = 0.0f;

    if (dir.y < -0.05f) {
        const float t = (ground_y - cfg->origin.y) * shz_invf(dir.y);

        if (t > 0.0f && t <= cfg->range_m) {
            const float tan_h = shz_tanf(cfg->half_angle_rad);
            const float r_minor = shz_fmaf(t, tan_h, 0.0f);

            out->hits_ground = true;
            out->ground_hit = shz_vec3_add(cfg->origin, shz_vec3_scale(dir, t));
            out->ground_radius_x = r_minor;
            out->ground_radius_z = r_minor * shz_invf(-dir.y);
        }
    }
}

/** \brief Return true if `point` lies inside the active searchlight cone and range. */
static inline bool hacc_searchlight_contains_point(const hacc_searchlight_cfg_t *cfg,
                                                   const hacc_searchlight_frame_t *frame,
                                                   shz_vec3_t point) {
    const shz_vec3_t delta = shz_vec3_sub(point, cfg->origin);
    const float d2 = shz_vec3_magnitude_sqr(delta);

    if (d2 <= 1e-6f || d2 > (cfg->range_m * cfg->range_m)) {
        return false;
    }
    const float inv_d = shz_inv_sqrtf(d2);
    const float cos_ang = shz_vec3_dot(shz_vec3_scale(delta, inv_d), frame->dir);

    return cos_ang >= shz_cosf(cfg->half_angle_rad);
}

/** \brief Compute one rim vertex of the volumetric cone frustum at distance `dist`. */
static inline shz_vec3_t hacc_searchlight_ring_point(const hacc_searchlight_cfg_t *cfg,
                                                     const hacc_searchlight_frame_t *frame,
                                                     uint32_t seg_idx,
                                                     uint32_t seg_count,
                                                     float dist) {
    const float r = shz_fmaf(dist, shz_tanf(cfg->half_angle_rad), 0.0f);
    const float ang = (6.2831853f * (float)seg_idx) * shz_invf((float)seg_count);
    const shz_sincos_t sc = shz_sincosf(ang);
    const shz_vec3_t up_ref = (shz_fabsf(frame->dir.y) < 0.95f)
        ? shz_vec3_init(0.0f, 1.0f, 0.0f)
        : shz_vec3_init(1.0f, 0.0f, 0.0f);
    const shz_vec3_t side = shz_vec3_normalize(shz_vec3_cross(up_ref, frame->dir));
    const shz_vec3_t ortho = shz_vec3_cross(frame->dir, side);
    const shz_vec3_t center = shz_vec3_add(cfg->origin, shz_vec3_scale(frame->dir, dist));
    const shz_vec3_t off = shz_vec3_add(shz_vec3_scale(side, sc.cos * r),
                                        shz_vec3_scale(ortho, sc.sin * r));

    return shz_vec3_add(center, off);
}

#ifdef __cplusplus
}
#endif

#endif /* HACC_EFFECTS_SEARCHLIGHT_CONE_H */
