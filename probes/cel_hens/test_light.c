/* Check ramp coordinates and feather normals over 3,600 movement steps.
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */
#include <stdio.h>
#include <stdbool.h>
#define ROOM_NO_AO
#include "room_data.h"
#include "hen_eyes.h"
#include "hen_sweep.h"
#include "hen_room.h"
#include "birds.h"

static henr_t walk;

int main(void) {
    if (!henr_init(&walk)) {
        return 1;
    }
    henr_reset(&walk, HEN_COUNT, HENR_EYES);
    unsigned changed = 0;
    const unsigned frames = 3600;
    for (unsigned frame = 0; frame < frames; ++frame) {
        henr_step(&walk);
        hen_pose_t poses[HEN_COUNT];
        for (unsigned i = 0; i < HEN_COUNT; ++i) {
            poses[i].bearing = walk.h[i].bearing;
            poses[i].tilt = walk.h[i].tilt;
            if (!light_valid[i] || last_bearing[i] != walk.h[i].bearing
                || last_tilt[i] != walk.h[i].tilt) {
                ++changed;
            }
        }
        prepare_rotation(poses);
        light_full();
        light_cached(poses);
        if (!light_matches()) {
            printf("Lighting mismatch at frame %u\n", frame);
            return 1;
        }
    }
    printf("Matched %u poses, %u orientation changes\n", frames * HEN_COUNT, changed);
    return 0;
}
