/* Bake room occlusion at load time and submit the projected room geometry.
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */
#ifndef CEL_HENS_ROOM_H
#define CEL_HENS_ROOM_H
#include <ksma_sqsend.h>
#include <sh4der_aobake.h>
#include "room_boxes.h"
#include "scene.h"

#define ROOM_RAYS 64u
#define ROOM_REACH 3.0f
#define ROOM_PUSH 0.02f
#define GRID_SIDE 25u

static ksma_sqsend_rec_t interior[ROOM_V];
static pvr_poly_hdr_t solid;
static pvr_poly_hdr_t foliage;
static uint16_t rows[ROOM_SURFS][GRID_SIDE * GRID_SIDE * 2u];

/* Right to left preserves the exporter's diagonal and outward winding. */
static bool room_rows(void) {
    for (unsigned s = 0; s < ROOM_SURFS; ++s) {
        const room_surf_t *surface = &room_surf[s];
        const unsigned width = surface->nu + 1u;
        if (width > GRID_SIDE || surface->nv >= GRID_SIDE) {
            return false;
        }
        unsigned at = 0;
        for (unsigned y = 0; y < surface->nv; ++y) {
            for (unsigned x = width; x > 0; --x) {
                const unsigned index = surface->v0 + y * width + x - 1u;
                rows[s][at++] = index;
                rows[s][at++] = index + width;
            }
        }
    }
    return true;
}

/* Colours follow the room manifest. The rug shares the floor's grid. */
static void room_project(const uint8_t *ao) {
    static const uint32_t paint[ROOM_OBJS] = {
        0xe5bd91, 0xf6ebdb, 0xf6ebdb, 0xfff6e8, 0xe8d7bb, 0xacb697, 0xe8bc86,
        0xfff6e5, 0xd99882, 0xd99882, 0xffe3ad, 0x91a272, 0x91a272
    };
    for (unsigned i = 0; i < ROOM_OBJS; ++i) {
        const room_obj_t *obj = &room_obj[i];
        for (unsigned j = obj->v0; j < obj->v0 + obj->vn; ++j) {
            const float *p = room_v[j];
            const float light = 0.8f + 0.2f * room_n[j][1];
            const float ambient = sh4der_aobake_open(ao[j], 0);
            const float k = (0.22f + 0.78f * ambient) * light * (1.0f / 255.0f);
            const uint32_t rgb = i == 0 && room_tint[j] == 1 ? 0x98b3c5 : paint[i];
            ksma_sqsend_rec_t *v = &interior[j];
            scene_project(p[0], p[1], p[2], &v->x, &v->y, &v->z);
            v->argb = PVR_PACK_COLOR(1.0f, (rgb >> 16) * k, ((rgb >> 8) & 255) * k,
                                     (rgb & 255) * k);
        }
    }
}

static bool room_init(void) {
    static uint8_t ao[ROOM_V];
    float rays[ROOM_RAYS][3];
    const sh4der_aobake_occl_t scene = {
        .box = room_boxes,
        .nbox = sizeof room_boxes / sizeof room_boxes[0],
        .ground = 1
    };
    sh4der_aobake_rays(rays, ROOM_RAYS);
    sh4der_aobake_bytes(&scene, room_v, room_n, ROOM_V, rays, ROOM_RAYS,
                        ROOM_REACH, ROOM_PUSH, ao, NULL);
    room_project(ao);
    pvr_poly_cxt_t ctx;
    pvr_poly_cxt_col(&ctx, PVR_LIST_OP_POLY);
    ctx.gen.culling = PVR_CULLING_CW;
    pvr_poly_compile(&solid, &ctx);
    ctx.gen.culling = PVR_CULLING_NONE;
    pvr_poly_compile(&foliage, &ctx);
    return room_rows();
}

/* Only the open plant meshes need two-sided drawing. */
static void room_draw(void) {
    uint32_t sq = ksma_sqsend_begin();
    const pvr_poly_hdr_t *active = NULL;
    for (unsigned i = 0; i < ROOM_OBJS; ++i) {
        const room_obj_t *obj = &room_obj[i];
        const pvr_poly_hdr_t *hdr = obj->flags & ROOM_OPEN ? &foliage : &solid;
        if (hdr != active) {
            sq = ksma_sqsend_hdr(sq, hdr);
            active = hdr;
        }
        if (obj->surf >= 0) {
            const room_surf_t *s = &room_surf[obj->surf];
            sq = ksma_sqsend_model_batch(sq, interior, rows[obj->surf], s->nv,
                                         2u * (s->nu + 1u));
        } else {
            sq = ksma_sqsend_model_batch(sq, interior, room_t[obj->t0], obj->tn, 3u);
        }
    }
    ksma_sqsend_end(sq);
}
#endif
