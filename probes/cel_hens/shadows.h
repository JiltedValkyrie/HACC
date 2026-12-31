/* Project all eight hen silhouettes into one RGB565 floor shadow map.
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */
#ifndef CEL_HENS_SHADOWS_H
#define CEL_HENS_SHADOWS_H

#include "birds.h"
#include "room.h"

#define MAP_SIZE 256u
#define MAP_PADDING 8u
#define FLOOR_SPAN 6.0f
#define MAP_SCALE (MAP_SIZE / FLOOR_SPAN)
#define FLOOR_BIAS 0.002f

static pvr_ptr_t shadow_map;
static pvr_poly_hdr_t caster_header;
static pvr_poly_hdr_t floor_header;
static ksma_sqsend_rec_t receiver[GRID_SIDE * GRID_SIDE];
static ksma_sqsend_rec_t casters[HEN_COUNT][PSM_TOWN_HEN_CV];

/* Reuse the floor grid to bound perspective distortion of orthographic UVs. */
static bool shadows_init(void) {
    const room_surf_t *floor = &room_surf[0];
    if (floor->kind != ROOM_FLOOR || floor->v0 != 0) {
        return false;
    }
    shadow_map = pvr_mem_malloc(MAP_SIZE * (MAP_SIZE + MAP_PADDING) * sizeof(uint16_t));
    if (!shadow_map) {
        return false;
    }
    pvr_poly_cxt_t ctx;
    pvr_poly_cxt_col(&ctx, PVR_LIST_OP_POLY);
    /* The exported caster boxes omit faces. Both sides contribute to the silhouette. */
    ctx.gen.culling = PVR_CULLING_NONE;
    pvr_poly_compile(&caster_header, &ctx);
    pvr_poly_cxt_txr(&ctx, PVR_LIST_TR_POLY, PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED,
                     MAP_SIZE, MAP_SIZE, shadow_map, PVR_FILTER_BILINEAR);
    ctx.gen.culling = PVR_CULLING_CW;
    ctx.blend.src = PVR_BLEND_DESTCOLOR;
    ctx.blend.dst = PVR_BLEND_ZERO;
    ctx.depth.write = PVR_DEPTHWRITE_DISABLE;
    ctx.txr.env = PVR_TXRENV_REPLACE;
    ctx.txr.alpha = PVR_TXRALPHA_DISABLE;
    ctx.txr.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_compile(&floor_header, &ctx);
    for (unsigned i = 0; i < room_obj[0].vn; ++i) {
        receiver[i].x = interior[i].x;
        receiver[i].y = interior[i].y;
        receiver[i].z = interior[i].z + FLOOR_BIAS;
        receiver[i].u = 0.5f + room_v[i][0] * (1.0f / FLOOR_SPAN);
        receiver[i].v = 0.5f + room_v[i][2] * (1.0f / FLOOR_SPAN);
        receiver[i].argb = 0xffffffffu;
    }
    return true;
}

/* The ramp light points along (1,2,1), so each metre up shifts the shadow half a metre. */
static void caster_pose(unsigned h, const hen_pose_t *hen) {
    const henr_hen_t pose = { .x = hen->x, .z = hen->z };
    float sb;
    float cb;
    float st;
    float ct;
    sh4der_sincos_(hen->bearing, &sb, &cb);
    sh4der_sincos_(hen->tilt, &st, &ct);
    for (unsigned i = 0; i < PSM_TOWN_HEN_CV; ++i) {
        float p[3];
        henr_place(&pose, sb, cb, st, ct, psm_town_hen_cv[i], p);
        ksma_sqsend_rec_t *v = &casters[h][i];
        v->x = MAP_SIZE * 0.5f + (p[0] - 0.5f * p[1]) * MAP_SCALE;
        v->y = MAP_SIZE * 0.5f + (p[2] - 0.5f * p[1]) * MAP_SCALE;
        v->z = 1.0f;
        v->argb = 0xff969ba6u;
    }
}

static bool shadows_render(const hen_pose_t *hens) {
    for (unsigned i = 0; i < HEN_COUNT; ++i) {
        caster_pose(i, &hens[i]);
    }
    pvr_set_bg_color(1, 1, 1);
    if (sh4der_pvrx_scene_begin_rtt(shadow_map, MAP_SIZE, MAP_SIZE + 2u, MAP_SIZE) < 0) {
        return false;
    }
    pvr_list_begin(PVR_LIST_OP_POLY);
    uint32_t sq = ksma_sqsend_begin();
    sq = ksma_sqsend_hdr(sq, &caster_header);
    for (unsigned i = 0; i < HEN_COUNT; ++i) {
        sq = ksma_sqsend_model_batch(sq, casters[i], psm_town_hen_ct[0], PSM_TOWN_HEN_CT, 3);
    }
    ksma_sqsend_end(sq);
    pvr_list_finish();
    return sh4der_pvrx_scene_finish() >= 0;
}

static void shadows_draw(void) {
    const room_surf_t *floor = &room_surf[0];
    uint32_t sq = ksma_sqsend_begin();
    sq = ksma_sqsend_hdr(sq, &floor_header);
    sq = ksma_sqsend_model_batch(sq, receiver, rows[0], floor->nv, 2u * (floor->nu + 1u));
    ksma_sqsend_end(sq);
}

static void shadows_shutdown(void) {
    if (shadow_map) {
        pvr_mem_free(shadow_map);
    }
}
#endif
