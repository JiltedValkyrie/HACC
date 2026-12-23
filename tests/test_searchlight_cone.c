/* Host test for hacc/effects/volume/searchlight_cone.h. */
#include <stdio.h>
#include <sh4zam/shz_scalar.h>

#include "hacc/effects/volume/searchlight_cone.h"

static int checks;
static int failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        failures++; \
    } \
} while (0)

int main(void)
{
    const hacc_searchlight_cfg_t cfg = {
        .origin = shz_vec3_init(0.0f, 10.0f, 0.0f),
        .yaw_center = 0.0f,
        .yaw_sweep_amp = 0.5f,
        .sweep_rad_per_s = 1.0f,
        .pitch_rad = -0.5235988f,
        .half_angle_rad = 0.2617994f,
        .range_m = 30.0f,
        .argb = 0x60FFFFCCu,
    };
    hacc_searchlight_frame_t frame;

    hacc_searchlight_eval(&cfg, 0.0f, 0.0f, &frame);
    CHECK(frame.hits_ground);
    CHECK(frame.ground_radius_x > 0.0f);
    CHECK(frame.ground_radius_z >= frame.ground_radius_x);
    CHECK(hacc_searchlight_contains_point(&cfg, &frame, frame.ground_hit));
    CHECK(!hacc_searchlight_contains_point(&cfg, &frame, shz_vec3_init(0.0f, 0.0f, -20.0f)));
    CHECK(!hacc_searchlight_contains_point(&cfg, &frame, shz_vec3_init(0.0f, -100.0f, 100.0f)));

    /* Sweeping moves the beam horizontally. */
    hacc_searchlight_frame_t frame2;

    hacc_searchlight_eval(&cfg, 1.5707963f, 0.0f, &frame2);
    CHECK(frame2.ground_hit.x > frame.ground_hit.x + 1.0f);

    /* 16-segment frustum ring vertices lie at uniform distance from cone axis. */
    const shz_vec3_t p0 = hacc_searchlight_ring_point(&cfg, &frame, 0u, 16u, 10.0f);
    const shz_vec3_t p8 = hacc_searchlight_ring_point(&cfg, &frame, 8u, 16u, 10.0f);
    const shz_vec3_t mid = shz_vec3_add(cfg.origin, shz_vec3_scale(frame.dir, 10.0f));
    const float r0 = shz_vec3_magnitude(shz_vec3_sub(p0, mid));
    const float r8 = shz_vec3_magnitude(shz_vec3_sub(p8, mid));

    CHECK(shz_fabsf(r0 - r8) < 1e-3f);

    printf("test_searchlight_cone: %d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
