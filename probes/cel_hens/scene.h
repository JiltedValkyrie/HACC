/* Orthographic view of the SH4DER-PVR living room.
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */
#ifndef CEL_HENS_SCENE_H
#define CEL_HENS_SCENE_H

#include <stdbool.h>
#include <sh4zam/shz_sh4zam.h>

#define HEN_COUNT 8u

/* Room coordinates in metres, bearing from +Z and peck angle in radians. */
typedef struct hen_pose {
    float x;
    float z;
    float bearing;
    float tilt;
} hen_pose_t;

/* Zoom blends the target from the room centre to a moving hen. */
static float zoom = 1.0f;
#ifdef _arch_dreamcast
static float orbit;
static unsigned focus;
#endif
static float centre_x;
static float centre_y = 1.4f;
static float centre_z;
static float az_sin = 0.70710678f;
static float az_cos = 0.70710678f;

static inline bool scene_project(float x, float y, float z, float *sx, float *sy, float *inv_z) {
    const float pixels = 64.0f * zoom;
    const shz_vec3_t p = shz_vec3_init(x - centre_x, y - centre_y, z - centre_z);
    const shz_vec3_t right = shz_vec3_init(az_cos, 0.0f, -az_sin);
    const shz_vec3_t depth = shz_vec3_init(az_sin, 0.0f, az_cos);
    const float forward = shz_vec3_dot(p, depth);
    *sx = 320.0f + pixels * shz_vec3_dot(p, right);
    *sy = 240.0f + pixels * (0.57735027f * forward - 0.81649658f * p.y);
    *inv_z = 16.0f + 1.41421356f * forward + p.y;
    return *inv_z > 0.0f;
}
#endif
