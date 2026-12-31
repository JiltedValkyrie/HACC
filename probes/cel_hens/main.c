/* Eight moving hens with HACC ramp lighting in the AO4 room.
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */
#include <kos.h>
#include <stdbool.h>
#include <stdint.h>
#include "sh4der_pvrx.h"
#include "sh4der_reset.h"
#define ROOM_NO_AO
#include "room_data.h"
#include "hen_eyes.h"
#include "hen_sweep.h"
#include "hen_room.h"
#include "scene.h"
#include "room.h"
#include "birds.h"
#include "feathers.h"
#include "shadows.h"
#include "metrics.h"

#define HUD_DEPTH 100.0f
#define CAL_PAIRS 8u
#define NS_PER_US 1000u
#define FPS_TENTHS 10000000ull

static hacc_hud_t hud;
static bool show_hud = true;

#define FRAME_BYTES (1024u * 1024u)
#define MAX_STEP_NS 100000000ull
#define NS_TO_SECONDS 1.0e-9f

static henr_t hen_world;
static bool show_coat = true;
static bool show_shadows = true;
static hen_pose_t poses[HEN_COUNT];

static float stick(int axis) {
    const int dead_zone = 16;
    if (axis > dead_zone) {
        return (axis - dead_zone) * (1.0f / 111.0f);
    }
    if (axis < -dead_zone) {
        return (axis + dead_zone) * (1.0f / 112.0f);
    }
    return 0;
}

/* Reproject the static geometry without rebaking its ambient occlusion. */
static void camera(const cont_state_t *pad, uint32_t pressed, float dt) {
    if (pad) {
        zoom = shz_clampf(zoom - stick(pad->joyy) * dt * 3.0f, 1.0f, 6.0f);
        orbit = shz_clampf(orbit + stick(pad->joyx) * dt, -0.65f, 0.65f);
    }
    if (pressed & CONT_X) {
        focus = (focus + 1u) % HEN_COUNT;
    }
    if (pressed & CONT_Y) {
        zoom = 1.0f;
        orbit = 0.0f;
    }
    const float follow = shz_saturatef(2.0f * (zoom - 1.0f));
    centre_x = poses[focus].x * follow;
    centre_y = shz_lerpf(1.4f, 0.22f, follow);
    centre_z = poses[focus].z * follow;
    sh4der_sincos_(0.78539816f + orbit, &az_sin, &az_cos);
    for (unsigned i = 0; i < ROOM_V; ++i) {
        ksma_sqsend_rec_t *v = &interior[i];
        const float *p = room_v[i];
        scene_project(p[0], p[1], p[2], &v->x, &v->y, &v->z);
        if (i < room_obj[0].vn) {
            receiver[i].x = v->x;
            receiver[i].y = v->y;
            receiver[i].z = v->z + FLOOR_BIAS;
        }
    }
}

/* Both passes must see the same walk and peck positions. */
static void advance(uint64_t elapsed) {
    if (elapsed > MAX_STEP_NS) {
        elapsed = MAX_STEP_NS;
    }
    henr_advance(&hen_world, (float)elapsed * NS_TO_SECONDS);
    for (unsigned i = 0; i < HEN_COUNT; ++i) {
        const henr_hen_t *hen = &hen_world.h[i];
        poses[i].x = hen->x;
        poses[i].z = hen->z;
        poses[i].bearing = hen->bearing;
        poses[i].tilt = hen->tilt;
    }
}

/* Read each completed pass separately. The shadow map is a second PVR render. */
static bool gpu_sample(uint32_t *gpu) {
    pvr_stats_t stats;
    if (sh4der_pvrx_wait_idle() != 0 || pvr_get_stats(&stats) != 0) {
        return false;
    }
    *gpu += (uint32_t)(stats.rnd_last_time / NS_PER_US);
    return true;
}

static bool frame(uint64_t start, bool overlay, uint32_t *cpu, uint32_t *gpu) {
    *cpu = 0;
    *gpu = 0;
    if (show_shadows) {
        if (!shadows_render(poses)) {
            return false;
        }
        *cpu = (uint32_t)(timer_us_gettime64() - start);
        if (!gpu_sample(gpu)) {
            return false;
        }
        start = timer_us_gettime64();
    }
    pvr_set_bg_color(0.18f, 0.20f, 0.24f);
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    room_draw();
    prepare_rotation(poses);
    if (compare_light && show_hud) {
        light_pair(poses);
    } else {
        light_cached(poses);
    }
    birds_draw(poses);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    if (show_shadows) {
        shadows_draw();
    }
    if (show_coat) {
        feathers_draw();
    }
    *cpu += (uint32_t)(timer_us_gettime64() - start);
    if (overlay) {
        hacc_hud_draw(&hud, HUD_DEPTH);
        light_label(&hud, HUD_DEPTH);
    }
    pvr_list_finish();
    return sh4der_pvrx_scene_finish() >= 0 && gpu_sample(gpu);
}

/* Freeze the walk so both sides of each calibration pair draw identical geometry. */
static bool calibrate(void) {
    uint32_t bare = 0;
    uint32_t shown = 0;
    uint32_t cpu;
    uint32_t gpu;
    advance(0);
    if (!frame(timer_us_gettime64(), false, &cpu, &gpu)) {
        return false;
    }
    hacc_hud_sample(&hud, timer_us_gettime64(), cpu, gpu, 0);
    for (unsigned i = 0; i < CAL_PAIRS; ++i) {
        if (!frame(timer_us_gettime64(), false, &cpu, &gpu)) {
            return false;
        }
        bare += gpu;
        if (!frame(timer_us_gettime64(), true, &cpu, &gpu)) {
            return false;
        }
        shown += gpu;
    }
    hacc_hud_set_gpu_discount(&hud, shown > bare ? (shown - bare) / CAL_PAIRS : 0);
    return true;
}

static bool run(void) {
    if (!hacc_hud_init(&hud) || !henr_init(&hen_world) || !room_init() || !birds_init()
        || !feathers_init() || !shadows_init()) {
        printf("Cel hens initialisation failed\n");
        return false;
    }
    henr_reset(&hen_world, HEN_COUNT, HENR_EYES);
    compare_light = false;
    if (!calibrate()) {
        return false;
    }
    compare_light = true;
    hacc_hud_restart_average(&hud);
    uint64_t last = timer_ns_gettime64();
    uint32_t held = 0;
    for (;;) {
        maple_device_t *dev = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
        const cont_state_t *pad = dev ? maple_dev_status(dev) : NULL;
        const uint32_t keys = pad ? pad->buttons : 0u;
        const uint32_t pressed = keys & ~held;
        held = keys;
        if (pressed & CONT_START) {
            return true;
        }
        if (pressed & CONT_A) {
            show_coat = !show_coat;
        }
        if (pressed & CONT_B) {
            show_shadows = !show_shadows;
        }
        if (pressed & CONT_DPAD_LEFT) {
            compare_light = !compare_light;
        }
        if (pressed & CONT_DPAD_UP) {
            show_hud = !show_hud;
        }
        if (pressed & (CONT_DPAD_LEFT | CONT_DPAD_UP | CONT_A | CONT_B)) {
            hacc_hud_restart_average(&hud);
        }
        const uint64_t now = timer_ns_gettime64();
        advance(now - last);
        camera(pad, pressed, shz_fminf((float)(now - last) * NS_TO_SECONDS, 0.1f));
        last = now;
        uint32_t cpu;
        uint32_t gpu;
        if (!frame(now / NS_PER_US, show_hud, &cpu, &gpu)) {
            return false;
        }
        if (show_hud) {
            const uint64_t end = timer_us_gettime64();
            const uint64_t elapsed = end - now / NS_PER_US;
            const uint32_t rate = elapsed ? (uint32_t)(FPS_TENTHS / elapsed) : 0;
            hacc_hud_sample(&hud, end, cpu, gpu, rate);
        }
    }
}

int main(void) {
    pvr_init_params_t params = {
        .opb_sizes = { PVR_BINSIZE_32, 0, PVR_BINSIZE_16, 0, PVR_BINSIZE_16 },
        .vertex_buf_size = FRAME_BYTES,
        .opb_overflow_count = 3
    };
    sh4der_reset_install();
    if (pvr_init(&params) != 0) {
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    pvr_set_bg_color(0.18f, 0.20f, 0.24f);
    const bool ok = run();
    sh4der_pvrx_wait_idle();
    hacc_hud_shutdown(&hud);
    shadows_shutdown();
    birds_shutdown();
    feathers_shutdown();
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    return ok ? 0 : 1;
}
