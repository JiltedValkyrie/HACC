/* HACC host test: verify dof_depth.h inv_z, tint packing, and scope ring falloff. */
#include <sh4zam/shz_scalar.h>
#include <stdint.h>
#include <stdio.h>

#include "hacc/effects/post/dof_depth.h"

int main(void) {
    const hacc_dof_params_t p = {
        .focal_far_m = 14.0f,
        .blur_alpha = 0.65f,
        .scope_inner_r = 0.42f,
        .scope_outer_r = 0.92f,
    };
    int failed = 0;

    if (shz_fabsf(hacc_dof_inv_z(10.0f) - 0.1f) > 1e-5f) {
        printf("FAIL inv_z(10)=%g\n", hacc_dof_inv_z(10.0f));
        failed++;
    }
    if (hacc_dof_inv_z(0.0f) != 4.0f) {
        printf("FAIL inv_z floor=%g\n", hacc_dof_inv_z(0.0f));
        failed++;
    }
    if ((hacc_dof_tint_argb(0.5f) >> 24) != 128u) {
        printf("FAIL tint alpha=%u\n", hacc_dof_tint_argb(0.5f) >> 24);
        failed++;
    }
    if (hacc_dof_scope_alpha(&p, 0.2f) != 0.0f) {
        printf("FAIL scope inner not sharp\n");
        failed++;
    }
    if (shz_fabsf(hacc_dof_scope_alpha(&p, 0.95f) - p.blur_alpha) > 1e-5f) {
        printf("FAIL scope outer not peak\n");
        failed++;
    }
    {
        const float mid = hacc_dof_scope_alpha(&p, 0.67f);

        if (!(mid > 0.2f && mid < 0.5f)) {
            printf("FAIL scope midpoint=%g\n", mid);
            failed++;
        }
    }
    if (failed != 0) {
        printf("test_dof_depth: %d FAILED\n", failed);
        return 1;
    }
    printf("test_dof_depth OK\n");
    return 0;
}
