/* HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 * Shade a joint albedo/normal codebook and let PAL8 select the result per texel.
 */
#ifndef BLEND_PALETTE_H
#define BLEND_PALETTE_H

#include <stdbool.h>
#include <stdint.h>
#include "ksma_colour.h"
#include "sh4der_dense.h"
#include "scene.h"

enum {
    PALETTE_BANKS = 3u,
    PALETTE_ENTRIES = 256u,
    PALETTE_BANK_VERTICES = 2u * SCENE_SEND_PER_FACE,
    PALETTE_BANK_BLOCKS = PALETTE_BANK_VERTICES + 1u,
    PALETTE_CHANNEL_MASK = 255u
};

static pvr_ptr_t index_map;
_Alignas(32) static pvr_poly_hdr_t bank_headers[PALETTE_BANKS];
_Alignas(32) static ksma_meshr_blk_t banks[PALETTE_BANKS][PALETTE_BANK_BLOCKS];

/* Split only at existing strip boundaries. Each opposing pair shares one header. */
static void split_faces(void) {
    const ksma_meshr_blk_t *base = hacc_pbr_mesh_stream_(&scene_dressed, 0);
    for (uint32_t f = 0u; f < PALETTE_BANKS; ++f) {
        for (uint32_t j = 0u; j < PALETTE_BANK_VERTICES; ++j) {
            const uint32_t i = f * PALETTE_BANK_VERTICES + j;
            const uint32_t *p = &base->w[ksma_meshr_pos_at(i)];
            const uint32_t *a = base[i + 1u].w;
            ksma_meshr_put(banks[f], j, ksma_bits_float(p[0]), ksma_bits_float(p[1]),
                           ksma_bits_float(p[2]), p[3] == KSMA_MESHR_W_EOL,
                           a[0], a[1], HACC_COL_WHITE, 0u);
        }
        ksma_meshr_put_pad(banks[f], PALETTE_BANK_VERTICES);
    }
}

static bool palette_init(void) {
    index_map = pvr_mem_malloc(sizeof(blend_indices));
    if (!index_map) {
        return false;
    }
    pvr_txr_load(blend_indices, index_map, sizeof(blend_indices));
    split_faces();
    for (uint32_t bank = 0u; bank < PALETTE_BANKS; ++bank) {
        pvr_poly_cxt_t ctx;
        const int fmt = PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_TWIDDLED |
                        PVR_TXRFMT_8BPP_PAL(bank);
        pvr_poly_cxt_txr(&ctx, PVR_LIST_OP_POLY, fmt,
                         PBR_STUDIO_128_ALBEDO_W, PBR_STUDIO_128_ALBEDO_H,
                         index_map, PVR_FILTER_BILINEAR);
        ctx.gen.culling = PVR_CULLING_CW;
        ctx.txr.env = PVR_TXRENV_REPLACE;
        pvr_poly_compile(&bank_headers[bank], &ctx);
        sh4der_dense_strip6(&bank_headers[bank]);
    }
    return true;
}

/* Release the PAL8 index texture after the PVR is idle. */
static void palette_free(void) {
    if (index_map) {
        pvr_mem_free(index_map);
        index_map = NULL;
    }
}

/* Flat palette update: hoist constant reflection out of the loop with zero per-entry floats. */
static void shade_bank_flat(uint32_t bank_base, shz_vec3_t eye, shz_vec3_t n) {
    const shz_vec3_t ray = shz_vec3_reflect(eye, n);
    const uint32_t shine = scene_sheen_color(
        SCENE_SHEEN_UV_CENTER + SCENE_SHEEN_UV_SCALE * ray.x,
        SCENE_SHEEN_UV_CENTER - SCENE_SHEEN_UV_SCALE * ray.y);
    for (uint32_t i = 0u; i < PALETTE_ENTRIES; ++i) {
        pvr_set_pal_entry(bank_base + i, ksma_colour_rgb_add(blend_rgb[i], shine));
    }
}

/* Bump palette update: shade each codebook normal with wrapped diffuse and studio sheen. */
static void shade_bank_bump(uint32_t bank_base,
                            shz_vec3_t eye,
                            shz_vec3_t u,
                            shz_vec3_t v,
                            shz_vec3_t n,
                            shz_vec3_t light) {
    for (uint32_t i = 0u; i < PALETTE_ENTRIES; ++i) {
        const float *t = blend_normal[i];
        const shz_vec3_t slope = shz_vec3_add(shz_vec3_scale(u, t[0]),
                                              shz_vec3_scale(v, t[1]));
        const shz_vec3_t normal = shz_vec3_add(slope, shz_vec3_scale(n, t[2]));
        const float level = shz_clampf(
            1.0f - SCENE_WRAP + SCENE_WRAP * shz_vec3_dot(normal, light),
            0.0f, 1.0f);
        const shz_vec3_t ray = shz_vec3_reflect(eye, normal);
        const uint32_t shine = scene_sheen_color(
            SCENE_SHEEN_UV_CENTER + SCENE_SHEEN_UV_SCALE * ray.x,
            SCENE_SHEEN_UV_CENTER - SCENE_SHEEN_UV_SCALE * ray.y);
        const uint32_t rgb = blend_rgb[i];
        const uint32_t r = (uint32_t)((float)((rgb >> 16) & PALETTE_CHANNEL_MASK) * level);
        const uint32_t g = (uint32_t)((float)((rgb >> 8) & PALETTE_CHANNEL_MASK) * level);
        const uint32_t b = (uint32_t)((float)(rgb & PALETTE_CHANNEL_MASK) * level);
        const uint32_t color = ksma_colour_rgb_add((r << 16) | (g << 8) | b, shine);
        pvr_set_pal_entry(bank_base + i, color);
    }
}

/* The camera ray is constant across one face. Normal variation stays in the texel index. */
static void shade_bank(uint32_t face, shz_vec3_t light, shz_vec3_t origin, bool bump) {
    const scene_face_axes_t *axes = &scene_faces[face];
    const shz_vec3_t u = shz_xmtrx_transform_vec3(scene_vec3_from_array(axes->u_axis));
    const shz_vec3_t v = shz_xmtrx_transform_vec3(scene_vec3_from_array(axes->v_axis));
    const shz_vec3_t n = shz_xmtrx_transform_vec3(scene_vec3_from_array(axes->normal));
    const shz_vec3_t center = shz_vec3_add(origin, shz_vec3_scale(n, SCENE_CUBE_HALF));
    const shz_vec3_t eye = shz_vec3_normalize_safe(center);
    const uint32_t bank_base = (face / 2u) * PALETTE_ENTRIES;
    if (!bump) {
        shade_bank_flat(bank_base, eye, n);
        return;
    }
    shade_bank_bump(bank_base, eye, u, v, n, light);
}

/* The previous frame is idle. Only one side of a convex box can face the eye per axis. */
static void update_palette(float angle, bool bump) {
    const shz_vec3_t light = scene_world_light();
    const shz_vec3_t origin = shz_vec3_init(SCENE_WORLD_X, SCENE_WORLD_Y, SCENE_CUBE_Z);
    shz_xmtrx_init_rotation_y(angle);
    shz_xmtrx_rotate_x(angle * SCENE_OBJECT_TILT);
    for (uint32_t f = 0u; f < SCENE_CUBE_FACE_COUNT; f += 2u) {
        const shz_vec3_t normal = shz_xmtrx_transform_vec3(
            scene_vec3_from_array(scene_faces[f].normal));
        const uint32_t facing = shz_vec3_dot(normal, origin) > 0.0f ? 1u : 0u;
        shade_bank(f + facing, light, origin, bump);
    }
}

static uint32_t send_palette(uint32_t sq) {
    for (uint32_t f = 0u; f < PALETTE_BANKS; ++f) {
        sq = sh4der_sqsend_hdr(sq, &bank_headers[f]);
        ksma_meshr_send_ta(banks[f], PALETTE_BANK_VERTICES, &sq);
    }
    return sq;
}

#endif
