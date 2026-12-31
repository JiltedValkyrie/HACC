/* HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 * Compare Regular (layered), Fused, and Palette material blend paths on a spinning cube.
 */
#ifndef BLEND_LAYERS_H
#define BLEND_LAYERS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sh4der_dense.h"
#include "hacc/core/sq.h"
#include "scene.h"
#include "palette.h"

/* Texture tile slots uploaded for preview and multi-layer passes. */
enum {
    TILE_BRICK = 0u,
    TILE_STONE = 1u,
    TILE_STUDIO = 2u,
    TILE_MIX = 3u,
    TILE_COUNT = 4u,
    BLEND_MAP_SIDE = PBR_STUDIO_128_ALBEDO_W
};

/* Rendering modes evaluated by the benchmark cases. */
typedef enum {
    BLEND_MODE_REGULAR = 0u,
    BLEND_MODE_FUSED = 1u,
    BLEND_MODE_PALETTE = 2u
} blend_mode_t;

/* Benchmark case specification pairing a render mode with its bump setting and label. */
typedef struct {
    blend_mode_t mode;
    bool bump;
    const char *name;
} blend_case_t;

enum {
    BLEND_CASE_COUNT = 4u,
    BLEND_REGULAR_PASSES = 4u,
    BLEND_FUSED_PASSES = 2u,
    BLEND_PALETTE_PASSES = 1u
};

#define BLEND_STONE_ARGB 0x80ffffffu
#define BLEND_ENV_ARGB 0xff404040u
#define BLEND_PREVIEW_Z 40.0f

static const blend_case_t blend_cases[BLEND_CASE_COUNT] = {
    { BLEND_MODE_REGULAR, true,  "Regular" },
    { BLEND_MODE_FUSED,   true,  "Fused"   },
    { BLEND_MODE_PALETTE, false, "Palette" },
    { BLEND_MODE_PALETTE, true,  "Palette" }
};

static pvr_ptr_t tiles[TILE_COUNT];
_Alignas(32) static pvr_poly_hdr_t previews[TILE_COUNT];
_Alignas(32) static pvr_poly_hdr_t mix_header;
_Alignas(32) static pvr_poly_hdr_t stone_header;
_Alignas(32) static pvr_poly_hdr_t reflection_header;
_Alignas(32) static ksma_meshr_blk_t stone_stream[SCENE_SEND_COUNT + 1u];
_Alignas(32) static ksma_meshr_blk_t fused_stream[SCENE_SEND_COUNT + 1u];
_Alignas(32) static ksma_meshr_blk_t env_stream[SCENE_SEND_COUNT + 1u];

static bool upload_tile(uint32_t tile, const void *data, size_t bytes) {
    tiles[tile] = pvr_mem_malloc(bytes);
    if (!tiles[tile]) {
        return false;
    }
    pvr_txr_load(data, tiles[tile], bytes);
    return true;
}

/* All four RGB565 mip chains use the same dimensions and sampler state. */
static void tile_context(pvr_poly_cxt_t *ctx, uint32_t tile, pvr_list_t list) {
    pvr_poly_cxt_txr(ctx, list, PBR_STUDIO_128_ALBEDO_FMT,
                     BLEND_MAP_SIDE, BLEND_MAP_SIDE,
                     tiles[tile], PVR_FILTER_BILINEAR);
    ctx->txr.mipmap = true;
    ctx->txr.alpha = PVR_TXRALPHA_DISABLE;
    ctx->txr.env = PVR_TXRENV_MODULATE;
    ctx->gen.culling = PVR_CULLING_CW;
    if (list == PVR_LIST_TR_POLY) {
        ctx->gen.alpha = PVR_ALPHA_ENABLE;
        ctx->depth.write = PVR_DEPTHWRITE_DISABLE;
        ctx->depth.comparison = PVR_DEPTHCMP_EQUAL;
        ctx->blend.src = PVR_BLEND_SRCALPHA;
        ctx->blend.dst = PVR_BLEND_INVSRCALPHA;
    }
}

static void compile_tiles(void) {
    pvr_poly_cxt_t ctx;
    for (uint32_t i = 0u; i < TILE_COUNT; ++i) {
        tile_context(&ctx, i, PVR_LIST_TR_POLY);
        ctx.gen.culling = PVR_CULLING_NONE;
        ctx.depth.comparison = PVR_DEPTHCMP_ALWAYS;
        pvr_poly_compile(&previews[i], &ctx);
    }

    tile_context(&ctx, TILE_STONE, PVR_LIST_TR_POLY);
    /* RGB565 supplies no alpha. Keep the half-weight from the strip vertices. */
    ctx.txr.env = PVR_TXRENV_MODULATEALPHA;
    ctx.gen.specular = PVR_SPECULAR_DISABLE;
    pvr_poly_compile(&stone_header, &ctx);
    sh4der_dense_strip6(&stone_header);

    tile_context(&ctx, TILE_MIX, PVR_LIST_OP_POLY);
    ctx.gen.specular = PVR_SPECULAR_ENABLE;
    pvr_poly_compile(&mix_header, &ctx);
    sh4der_dense_strip6(&mix_header);

    tile_context(&ctx, TILE_STUDIO, PVR_LIST_TR_POLY);
    ctx.blend.src = PVR_BLEND_ONE;
    ctx.blend.dst = PVR_BLEND_ONE;
    ctx.txr.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_compile(&reflection_header, &ctx);
    sh4der_dense_strip6(&reflection_header);
}

static bool layers_init(void) {
    tiles[TILE_BRICK] = scene_material.tex[0];
    if (!upload_tile(TILE_STONE, pbr_stone_128_albedo, PBR_STONE_128_ALBEDO_BYTES) ||
        !upload_tile(TILE_STUDIO, pbr_studio_128_albedo, PBR_STUDIO_128_ALBEDO_BYTES) ||
        !upload_tile(TILE_MIX, pbr_brick_stone_128_albedo, PBR_BRICK_STONE_128_ALBEDO_BYTES)) {
        return false;
    }
    compile_tiles();
    const ksma_meshr_blk_t *base = hacc_pbr_mesh_stream_(&scene_dressed, 0);
    shz_memcpy32(stone_stream, base, sizeof(stone_stream));
    shz_memcpy32(fused_stream, base, sizeof(fused_stream));
    shz_memcpy32(env_stream, base, sizeof(env_stream));
    for (uint32_t i = 0u; i < SCENE_SEND_COUNT; ++i) {
        stone_stream[i + 1u].w[HACC_PBR_ATTR_ARGB] = BLEND_STONE_ARGB;
        env_stream[i + 1u].w[HACC_PBR_ATTR_ARGB] = BLEND_ENV_ARGB;
    }
    return true;
}

static void layers_free(void) {
    for (uint32_t i = TILE_STONE; i < TILE_COUNT; ++i) {
        if (tiles[i]) {
            pvr_mem_free(tiles[i]);
            tiles[i] = NULL;
        }
    }
}

static void preview_tile(uint32_t tile, float x, float y, float size) {
    hacc_sq_rect(&previews[tile], x, y, x + size, y + size, BLEND_PREVIEW_Z,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_WHITE, HACC_COL_WHITE);
}

/* Orthographic projection of the reflected view ray onto the studio map. */
static void reflection_coords(float angle, bool fused) {
    const ksma_meshr_blk_t *base = hacc_pbr_mesh_stream_(&scene_dressed, 0);
    const shz_vec3_t origin = shz_vec3_init(SCENE_WORLD_X, SCENE_WORLD_Y, SCENE_CUBE_Z);
    shz_xmtrx_init_rotation_y(angle);
    shz_xmtrx_rotate_x(angle * SCENE_OBJECT_TILT);
    for (uint32_t f = 0u; f < SCENE_CUBE_FACE_COUNT; ++f) {
        const shz_vec3_t normal = shz_xmtrx_transform_vec3(
            scene_vec3_from_array(scene_faces[f].normal));
        const uint32_t start = f * SCENE_SEND_PER_FACE;
        const uint32_t end = start + SCENE_SEND_PER_FACE;
        for (uint32_t i = start; i < end; ++i) {
            const uint32_t *p = &base->w[ksma_meshr_pos_at(i)];
            const shz_vec3_t pos = shz_vec3_init(ksma_bits_float(p[0]),
                                                 ksma_bits_float(p[1]),
                                                 ksma_bits_float(p[2]));
            const shz_vec3_t eye = shz_vec3_add(origin, shz_xmtrx_transform_vec3(pos));
            const shz_vec3_t ray = shz_vec3_reflect(shz_vec3_normalize_safe(eye), normal);
            const float u = SCENE_SHEEN_UV_CENTER + SCENE_SHEEN_UV_SCALE * ray.x;
            const float v = SCENE_SHEEN_UV_CENTER - SCENE_SHEEN_UV_SCALE * ray.y;
            if (fused) {
                fused_stream[i + 1u].w[HACC_PBR_ATTR_OARGB] = scene_sheen_color(u, v);
            } else {
                env_stream[i + 1u].w[HACC_PBR_ATTR_U] = ksma_float_bits(u);
                env_stream[i + 1u].w[HACC_PBR_ATTR_V] = ksma_float_bits(v);
            }
        }
    }
}

static uint32_t send_cube(uint32_t sq,
                          const pvr_poly_hdr_t *header,
                          const ksma_meshr_blk_t *stream) {
    sq = sh4der_sqsend_hdr(sq, header);
    ksma_meshr_send_ta(stream, SCENE_SEND_COUNT, &sq);
    return sq;
}

/* Submit opaque and translucent passes for one benchmark case, leaving TR open for UI. */
static bool scene_draw(float angle, uint32_t case_index) {
    const blend_case_t *spec = &blend_cases[case_index];
    const bool palette = spec->mode == BLEND_MODE_PALETTE;
    const bool fused = spec->mode == BLEND_MODE_FUSED;
    if (palette) {
        update_palette(angle, spec->bump);
    } else {
        reflection_coords(angle, fused);
    }
    if (!scene_pose(angle, spec->bump && !palette)) {
        return false;
    }
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    uint32_t sq = sh4der_sqsend_begin();
    if (palette) {
        sq = send_palette(sq);
    } else if (fused) {
        sq = send_cube(sq, &mix_header, fused_stream);
    } else {
        sq = hacc_pbr_draw_opaque(&scene_dressed, &scene_material, sq);
    }
    sh4der_sqsend_end(sq);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    if (palette) {
        return true;
    }
    sq = sh4der_sqsend_begin();
    if (!fused) {
        sq = send_cube(sq, &stone_header, stone_stream);
    }
    if (spec->bump) {
        sq = hacc_pbr_draw_layers(&scene_dressed, &scene_material, sq);
    }
    if (!fused) {
        sq = send_cube(sq, &reflection_header, env_stream);
    }
    sh4der_sqsend_end(sq);
    return true;
}

/* Return total cube vertices submitted per frame for the selected benchmark case. */
static uint32_t scene_vertices(uint32_t case_index) {
    const blend_mode_t mode = blend_cases[case_index].mode;
    if (mode == BLEND_MODE_REGULAR) {
        return SCENE_SEND_COUNT * BLEND_REGULAR_PASSES;
    }
    if (mode == BLEND_MODE_FUSED) {
        return SCENE_SEND_COUNT * BLEND_FUSED_PASSES;
    }
    return SCENE_SEND_COUNT * BLEND_PALETTE_PASSES;
}

#endif
