/* HACC Shader Language by Jilted Valkyrie, 2027. MIT License. */
/*
 * The smoke under the demon: a volume cloud drawn as a stack of see-through slices.
 *
 * At start-up the heavenly warrior's cloud bake (hacc/effects/volume/vol_cloud.h) fills a
 * small block of density. That bake makes a sky layer that tiles, so the demo then fades each
 * cell out towards the edge of an ellipsoid, which gives the cloud a round, lumpy edge. The
 * same file's slice bake lights the block with its "sun" pointing at the lantern, so the top
 * front is lit and the underside stays dark, and writes one 64 x 64 ARGB4444 texture a slice.
 *
 * Each frame the slices are drawn as flat quads across the corridor, in the body's frame (so
 * the cloud bobs with the body), back to front for the camera. They blend by their alpha, test
 * depth and never write it, so the body and the corridor hide what lies behind them. The
 * vertex colour is the lantern's red times the flicker, which turns the bake's blue-grey and
 * white into near-black and red. Each slice's texture turns a little about its centre, by a
 * different amount, so the lumps seem to churn.
 *
 * Video memory: SMOKE_SLICES textures of 8 KB. RAM: the density block, only during the bake.
 */
#ifndef CORRIDOR_SMOKE_CLOUD_H
#define CORRIDOR_SMOKE_CLOUD_H

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <kos.h>
#include <sh4zam/shz_sh4zam.h>
#include "hacc/effects/volume/vol_cloud.h"
#include "ksma_mesh.h"
#include "sh4der_sqsend.h"
#include "corridor_assets.h"

/* Texture size of one slice, and the number of slices across the corridor's length. */
#define SMOKE_TEX_SIDE          64u
#define SMOKE_SLICES            6u
#define SMOKE_TEXELS            (SMOKE_TEX_SIDE * SMOKE_TEX_SIDE)
#define SMOKE_SLICE_BYTES       (SMOKE_TEXELS * 2u)
#define SMOKE_QUAD_VERTS        4u

/*
 * The cloud's box in the body's frame. The model's smoke is 1.78 x 1.33 x 1.73 units; the
 * demo scales it up so its top hides the cut at the waist. The base stays at SMOKE_BASE_Y,
 * below the body's floating bottom, and the box grows upwards from it.
 */
#define SMOKE_MODEL_HALF_X      0.89f
#define SMOKE_MODEL_HALF_Y      0.665f
#define SMOKE_MODEL_HALF_Z      0.865f
#define SMOKE_HEIGHT_SCALE      1.25f
#define SMOKE_WIDTH_SCALE       1.15f
#define SMOKE_BASE_Y            (-0.75f)
#define SMOKE_HALF_X            (SMOKE_MODEL_HALF_X * SMOKE_WIDTH_SCALE)
#define SMOKE_HALF_Y            (SMOKE_MODEL_HALF_Y * SMOKE_HEIGHT_SCALE)
#define SMOKE_HALF_Z            (SMOKE_MODEL_HALF_Z * SMOKE_WIDTH_SCALE)
#define SMOKE_CENTRE_X          0.0f
#define SMOKE_CENTRE_Y          (SMOKE_BASE_Y + SMOKE_HALF_Y)
#define SMOKE_CENTRE_Z          0.05f

/*
 * The ellipsoid fade: full density inside SMOKE_EDGE_INNER of the radius, none past 1. The
 * gain makes the cloud dense, so its look comes from the edge.
 */
#define SMOKE_EDGE_INNER        0.55f
#define SMOKE_EDGE_OUTER        1.0f
#define SMOKE_DENSITY_GAIN      2.6f
#define SMOKE_DENSITY_MAX       255.0f

/* The tint is the lantern's colour times this: the lit rim comes out about (0.55, 0.14, 0.11). */
#define SMOKE_TINT_GAIN         1.3f
/* Swirl: each slice's texture turns by up to this angle, at this rate and phase step. */
#define SMOKE_SWIRL_RADIANS     0.2094395f
#define SMOKE_SWIRL_RATE        0.5f
#define SMOKE_SWIRL_PHASE_STEP  0.35f
#define SMOKE_UV_CENTRE         0.5f

typedef struct smoke_slice {
    pvr_vertex_t verts[SMOKE_QUAD_VERTS] __attribute__((aligned(32)));
    bool         visible;
} smoke_slice_t;

typedef struct smoke_cloud {
    pvr_poly_hdr_t header[SMOKE_SLICES] __attribute__((aligned(32)));
    smoke_slice_t  slice[SMOKE_SLICES];
    pvr_ptr_t      vram[SMOKE_SLICES];
    float          tint[3];
    /* Each slice's quad as a share of the box: the ellipsoid's cross-section at its depth. */
    float          extent[SMOKE_SLICES];
    /* Slice draw order for this frame: true when the last slice is the farthest. */
    bool           far_is_last;
    uint32_t       vram_bytes;
} smoke_cloud_t;

/* What the cloud needs for a frame: the body's position with its bob, the camera and time. */
typedef struct smoke_frame {
    shz_vec3_t               body;
    shz_vec3_t               camera;
    const shz_mat4x4_t      *world_to_view;
    const ksma_mesh_view_t  *view;
    float                    time;
    float                    flicker;
} smoke_frame_t;

/* One slice texture, built at load time; 32-byte aligned for the upload. */
static uint16_t smoke_slice_pixels[SMOKE_TEXELS] __attribute__((aligned(32)));

/* How far cell (ix, iy, iz) lies from the ellipsoid's centre, 1 on its surface. */
static inline float smoke_ellipsoid_radius(uint32_t ix, uint32_t iy, uint32_t iz) {
    const float half_cells = 0.5f * (float)SMOKE_TEX_SIDE;
    const float half_slices = 0.5f * (float)SMOKE_SLICES;
    const float dx = ((float)ix + 0.5f - half_cells) * shz_invf(half_cells);
    const float dy = ((float)iy + 0.5f - half_cells) * shz_invf(half_cells);
    const float dz = ((float)iz + 0.5f - half_slices) * shz_invf(half_slices);

    return shz_sqrtf(dx * dx + dy * dy + dz * dz);
}

/* Fade the tiling bake to the ellipsoid and make it denser. Runs once at load time. */
static inline void smoke_shape_density(uint8_t *dens) {
    uint32_t iz;
    uint32_t iy;
    uint32_t ix;

    for (iz = 0u; iz < SMOKE_SLICES; iz++) {
        for (iy = 0u; iy < SMOKE_TEX_SIDE; iy++) {
            for (ix = 0u; ix < SMOKE_TEX_SIDE; ix++) {
                const uint32_t idx = (iz * SMOKE_TEX_SIDE + iy) * SMOKE_TEX_SIDE + ix;
                const float r = smoke_ellipsoid_radius(ix, iy, iz);
                const float keep = 1.0f - shz_smoothstepf(r, SMOKE_EDGE_INNER,
                                                          SMOKE_EDGE_OUTER);
                const float value = (float)dens[idx] * keep * SMOKE_DENSITY_GAIN;

                dens[idx] = (uint8_t)shz_fminf(value, SMOKE_DENSITY_MAX);
            }
        }
    }
}

/*
 * The bake's "sun" direction, in cells: from the cloud's centre towards the lantern at rest.
 * The bake walks in cells, and a slice is much thicker than a cell is wide, so each axis is
 * scaled by cells per unit before the direction is made unit length. y points up.
 */
static inline shz_vec3_t smoke_sun_in_cells(void) {
    const corridor_light_t light = corridor_lantern_light();
    const float cells_x = (float)SMOKE_TEX_SIDE * shz_invf(2.0f * SMOKE_HALF_X);
    const float cells_y = (float)SMOKE_TEX_SIDE * shz_invf(2.0f * SMOKE_HALF_Y);
    const float cells_z = (float)SMOKE_SLICES * shz_invf(2.0f * SMOKE_HALF_Z);
    const shz_vec3_t dir = shz_vec3_init((light.position[0] - SMOKE_CENTRE_X) * cells_x,
                                         (light.position[1] - SMOKE_CENTRE_Y) * cells_y,
                                         (light.position[2] - SMOKE_CENTRE_Z) * cells_z);

    return shz_vec3_normalize(dir);
}

/* The quad's face colour comes from its vertices, so the header uses the textured defaults. */
static inline void smoke_compile_header(pvr_poly_hdr_t *hdr, pvr_ptr_t vram) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY,
                     PVR_TXRFMT_ARGB4444 | PVR_TXRFMT_NONTWIDDLED,
                     (int)SMOKE_TEX_SIDE, (int)SMOKE_TEX_SIDE, vram, PVR_FILTER_BILINEAR);
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.blend.src = PVR_BLEND_SRCALPHA;
    cxt.blend.dst = PVR_BLEND_INVSRCALPHA;
    cxt.depth.comparison = PVR_DEPTHCMP_GEQUAL;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    pvr_poly_compile(hdr, &cxt);
}

/*
 * How much of the box each slice's quad covers. The ellipsoid's cross-section at a slice's
 * depth has radius sqrt(1 - d^2), with d the slice's distance from the centre as a share of
 * the half depth. Outside it the slice texture is empty, so the quad is cut to it.
 */
static inline void smoke_set_extents(smoke_cloud_t *s) {
    const float half_slices = 0.5f * (float)SMOKE_SLICES;
    uint32_t k;

    for (k = 0u; k < SMOKE_SLICES; k++) {
        const float d = ((float)k + 0.5f - half_slices) * shz_invf(half_slices);

        s->extent[k] = shz_sqrtf(shz_fmaxf(1.0f - d * d, 0.0f));
    }
}

/* The lantern's colour times the tint gain. */
static inline void smoke_set_tint(smoke_cloud_t *s) {
    const corridor_light_t light = corridor_lantern_light();
    uint32_t k;

    for (k = 0u; k < 3u; k++) {
        s->tint[k] = shz_fminf(light.colour[k] * SMOKE_TINT_GAIN, 1.0f);
    }
}

/*
 * Bake the cloud and upload its slices. Load time only: the upload uses pvr_txr_load. Returns
 * false, with nothing left allocated, when RAM or video memory runs out.
 */
static inline bool smoke_cloud_init(smoke_cloud_t *s) {
    const uint32_t cells = SMOKE_TEXELS * SMOKE_SLICES;
    const shz_vec3_t sun = smoke_sun_in_cells();
    uint8_t *dens = (uint8_t *)malloc(cells);
    uint32_t i;

    s->vram_bytes = 0u;
    for (i = 0u; i < SMOKE_SLICES; i++) {
        s->vram[i] = NULL;
        s->slice[i].visible = false;
    }
    if (dens == NULL) {
        return false;
    }
    hacc_fx_vol_cloud_bake_dens3d(dens, SMOKE_TEX_SIDE, SMOKE_TEX_SIDE, SMOKE_SLICES);
    smoke_shape_density(dens);
    for (i = 0u; i < SMOKE_SLICES; i++) {
        s->vram[i] = pvr_mem_malloc(SMOKE_SLICE_BYTES);
        if (s->vram[i] == NULL) {
            break;
        }
        hacc_fx_vol_cloud_bake_slice_argb4444(dens, SMOKE_TEX_SIDE, SMOKE_TEX_SIDE,
                                              SMOKE_SLICES, i, sun.x, sun.y, sun.z,
                                              smoke_slice_pixels);
        pvr_txr_load(smoke_slice_pixels, s->vram[i], SMOKE_SLICE_BYTES);
        smoke_compile_header(&s->header[i], s->vram[i]);
        s->vram_bytes += SMOKE_SLICE_BYTES;
    }
    free(dens);
    smoke_set_tint(s);
    smoke_set_extents(s);
    if (i < SMOKE_SLICES) {
        for (i = 0u; i < SMOKE_SLICES; i++) {
            if (s->vram[i] != NULL) {
                pvr_mem_free(s->vram[i]);
                s->vram[i] = NULL;
            }
        }
        s->vram_bytes = 0u;
        return false;
    }
    return true;
}

/* Free the slice textures. */
static inline void smoke_cloud_shutdown(smoke_cloud_t *s) {
    uint32_t i;

    for (i = 0u; i < SMOKE_SLICES; i++) {
        if (s->vram[i] != NULL) {
            pvr_mem_free(s->vram[i]);
            s->vram[i] = NULL;
        }
    }
}

/* One corner of a slice, in world space: the body's position plus the corner's offset. */
static inline shz_vec3_t smoke_corner(const smoke_frame_t *f, float x, float y, float z) {
    return shz_vec3_add(f->body, shz_vec3_init(x, y, z));
}

/*
 * Project one view-space corner and store it with its turned texture coordinates. Returns
 * false when the corner is nearer than the near plane, so the slice is skipped.
 */
static inline bool smoke_put_vertex(pvr_vertex_t *v, uint32_t flags, const smoke_frame_t *f,
                                    shz_vec3_t world, float u, float tv, uint32_t argb) {
    const shz_vec3_t p = shz_mat4x4_transform_point3(f->world_to_view, world);
    const ksma_mesh_view_t *view = f->view;
    float inv_z;

    if (p.z < view->clip.near_z) {
        return false;
    }
    inv_z = shz_invf(p.z);
    v->flags = flags;
    v->x = view->cx + view->sx * p.x * inv_z;
    v->y = view->cy - view->sy * p.y * inv_z;
    v->z = view->zs * inv_z;
    v->u = u;
    v->v = tv;
    v->argb = argb;
    v->oargb = 0u;
    return true;
}

/* Turn texture coordinate (u, v) about the slice texture's centre by the angle in sc. */
static inline void smoke_turn_uv(shz_sincos_t sc, float u, float v, float *out_u,
                                 float *out_v) {
    const float du = u - SMOKE_UV_CENTRE;
    const float dv = v - SMOKE_UV_CENTRE;

    *out_u = SMOKE_UV_CENTRE + du * sc.cos - dv * sc.sin;
    *out_v = SMOKE_UV_CENTRE + du * sc.sin + dv * sc.cos;
}

/* Set up slice k's quad for the frame: four corners, top row first, in strip order. */
static inline void smoke_prepare_slice(smoke_cloud_t *s, uint32_t k, const smoke_frame_t *f,
                                       uint32_t argb) {
    static const float corner_u[SMOKE_QUAD_VERTS] = { 0.0f, 1.0f, 0.0f, 1.0f };
    static const float corner_v[SMOKE_QUAD_VERTS] = { 0.0f, 0.0f, 1.0f, 1.0f };
    const float slice_depth = 2.0f * SMOKE_HALF_Z * shz_invf((float)SMOKE_SLICES);
    const float z = SMOKE_CENTRE_Z - SMOKE_HALF_Z + ((float)k + 0.5f) * slice_depth;
    const float angle = SMOKE_SWIRL_RADIANS
                        * shz_sinf(SMOKE_SWIRL_RATE * f->time
                                   + SMOKE_SWIRL_PHASE_STEP * (float)k);
    const shz_sincos_t sc = shz_sincosf(angle);
    smoke_slice_t *slice = &s->slice[k];
    const float extent = s->extent[k];
    uint32_t c;

    slice->visible = true;
    for (c = 0u; c < SMOKE_QUAD_VERTS; c++) {
        const uint32_t flags = (c + 1u == SMOKE_QUAD_VERTS) ? PVR_CMD_VERTEX_EOL
                                                             : PVR_CMD_VERTEX;
        const float cu = SMOKE_UV_CENTRE + (corner_u[c] - SMOKE_UV_CENTRE) * extent;
        const float cv = SMOKE_UV_CENTRE + (corner_v[c] - SMOKE_UV_CENTRE) * extent;
        const float x = SMOKE_CENTRE_X + SMOKE_HALF_X * (2.0f * cu - 1.0f);
        const float y = SMOKE_CENTRE_Y + SMOKE_HALF_Y * (1.0f - 2.0f * cv);
        float u;
        float v;

        smoke_turn_uv(sc, cu, cv, &u, &v);
        if (!smoke_put_vertex(&slice->verts[c], flags, f, smoke_corner(f, x, y, z), u, v,
                              argb)) {
            slice->visible = false;
            return;
        }
    }
}

/* The CPU work of the cloud for this frame. Touches no chip state. */
static inline void smoke_cloud_prepare(smoke_cloud_t *s, const smoke_frame_t *f) {
    const uint32_t argb = PVR_PACK_COLOR(1.0f, s->tint[0] * f->flicker,
                                         s->tint[1] * f->flicker, s->tint[2] * f->flicker);
    uint32_t k;

    /* The camera looks along +z when it is behind the cloud's centre: the last slice is far. */
    s->far_is_last = (f->camera.z < f->body.z + SMOKE_CENTRE_Z);
    for (k = 0u; k < SMOKE_SLICES; k++) {
        smoke_prepare_slice(s, k, f, argb);
    }
}

/* Send one slice: its header, then its four vertices. */
static inline void smoke_draw_slice(smoke_cloud_t *s, uint32_t k) {
    if (!s->slice[k].visible) {
        return;
    }
    sh4der_sqsend_bytes_run(&s->header[k], sizeof(pvr_poly_hdr_t));
    sh4der_sqsend_bytes_run(s->slice[k].verts, sizeof(s->slice[k].verts));
}

/* Send the slices back to front. Call inside pvr_list_begin(PVR_LIST_TR_POLY). */
static inline void smoke_cloud_draw(smoke_cloud_t *s) {
    uint32_t i;

    for (i = 0u; i < SMOKE_SLICES; i++) {
        const uint32_t k = s->far_is_last ? (SMOKE_SLICES - 1u - i) : i;

        smoke_draw_slice(s, k);
    }
}

#endif
