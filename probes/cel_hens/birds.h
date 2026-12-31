/* Project and submit the generated hen strips with the HACC cel ramp.
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */
#ifndef CEL_HENS_BIRDS_H
#define CEL_HENS_BIRDS_H

#ifdef _arch_dreamcast
#include <kos.h>
#endif
#include <stdbool.h>
#include <stdint.h>
#include <ksma_sqsend.h>
#include "hacc/hybrid/cel_ramp.h"
#include "scene.h"
#include "hero_hens.h"
#include "hen_light.h"

#define BIRDS_VERTS (HEN_COUNT * PSM_TOWN_HEN_V)

static ksma_sqsend_rec_t birds_vtx_[BIRDS_VERTS];

#ifdef _arch_dreamcast
static hacc_cel_ramp_t birds_ramp_ __attribute__((aligned(32)));
static pvr_ptr_t birds_ramp_tex_;
static pvr_poly_hdr_t birds_hdr_;
/* Upload the three-band ramp and configure backface culling for outward-facing strips. */
static inline bool birds_init(void) {
    static const hacc_cel_palette_t palette = {
        0x677797u, 0xBCC9DDu, 0xFFFFFFu, 0u, 0.34f, 0.72f, 1.0f
    };
    uint32_t colours[HACC_CEL_RAMP_WIDTH];
    const unsigned count = sizeof hero_hen_pal / sizeof hero_hen_pal[0];

    birds_ramp_tex_ = pvr_mem_malloc(HACC_CEL_RAMP_BYTES);
    if (birds_ramp_tex_ == NULL) {
        return false;
    }
    hacc_cel_ramp_bands(colours, &palette, 0.0f);
    hacc_cel_ramp_split(&birds_ramp_, colours);
    hacc_cel_ramp_load(&birds_ramp_, birds_ramp_tex_);
    hacc_cel_ramp_compile_hdr(&birds_hdr_, birds_ramp_tex_, PVR_CULLING_CW);
    for (unsigned i = 0; i < count; ++i) {
        const float *rgb = hero_hen_pal[i];
        const uint32_t base = PVR_PACK_COLOR(1.0f, rgb[0], rgb[1], rgb[2]);
        const hacc_cel_ramp_tint_t tint = hacc_cel_ramp_tint(&birds_ramp_.ends, base);
        for (unsigned j = 0; j < BIRDS_VERTS; ++j) {
            if (psm_town_hen_c[j % PSM_TOWN_HEN_V] == i + HERO_HEN_PAL0) {
                birds_vtx_[j].argb = tint.argb;
                birds_vtx_[j].oargb = tint.oargb;
                birds_vtx_[j].v = HACC_CEL_RAMP_V;
            }
        }
    }
    return true;
}

#endif

/* The baker groups the six faces of each rounded part by subdivision count. */
enum {
    BODY_VERTS = 96,
    TAIL_START = 2 * BODY_VERTS,
    TAIL_VERTS = 54,
    LARGE_STRIPS = 36,
    MEDIUM_STRIPS = 48,
    SMALL_STRIPS = 6,
    MEDIUM_START = LARGE_STRIPS * 8,
    SMALL_START = MEDIUM_START + MEDIUM_STRIPS * 6
};
_Static_assert(PSM_TOWN_HEN_SV == SMALL_START + SMALL_STRIPS * 4, "Hen strip layout");
static shz_vec3_t coat_normals[HEN_COUNT][TAIL_START + TAIL_VERTS];

/* Lighting depends only on orientation. Translation and camera motion affect projection. */
static float rotation[HEN_COUNT][4];
static ksma_sqsend_rec_t reference[BIRDS_VERTS];
static shz_vec3_t reference_normals[HEN_COUNT][TAIL_START + TAIL_VERTS];
static bool light_valid[HEN_COUNT];
static float last_bearing[HEN_COUNT];
static float last_tilt[HEN_COUNT];

/* Keep the signed dot product at every vertex so the PVR can interpolate across bands. */
static inline void light_vertex(unsigned i, const float *r, ksma_sqsend_rec_t *v,
                                shz_vec3_t *normals) {
    const shz_vec3_t light = shz_vec3_init(0.4082483f, 0.8164966f, 0.4082483f);
    const float scale = 1.0f / 127.0f;
    const int8_t *n = psm_town_hen_n[i];
    const float local[3] = { n[0] * scale, n[1] * scale, n[2] * scale };
    float world[3];
    henr_turn(r[0], r[1], r[2], r[3], local, world);
    const shz_vec3_t normal = shz_vec3_init(world[0], world[1], world[2]);
    if (i < TAIL_START + TAIL_VERTS) {
        normals[i] = normal;
    }
    v[i].u = hacc_cel_ramp_u(normal, light);
}

/* Both lighting passes use the same trigonometry and identical vertex record strides. */
static void prepare_rotation(const hen_pose_t *hens) {
    for (unsigned h = 0; h < HEN_COUNT; ++h) {
        float *r = rotation[h];
        sh4der_sincos_(hens[h].bearing, &r[0], &r[1]);
        sh4der_sincos_(hens[h].tilt, &r[2], &r[3]);
    }
}

static void __attribute__((noinline)) light_full(void) {
    for (unsigned h = 0; h < HEN_COUNT; ++h) {
        ksma_sqsend_rec_t *v = &reference[h * PSM_TOWN_HEN_V];
        for (unsigned i = 0; i < PSM_TOWN_HEN_V; ++i) {
            light_vertex(i, rotation[h], v, reference_normals[h]);
        }
    }
}

/* Only previously computed, byte-identical local normals share a lighting result. */
static void __attribute__((noinline)) light_cached(const hen_pose_t *hens) {
    for (unsigned h = 0; h < HEN_COUNT; ++h) {
        if (light_valid[h] && last_bearing[h] == hens[h].bearing
            && last_tilt[h] == hens[h].tilt) {
            continue;
        }
        last_bearing[h] = hens[h].bearing;
        last_tilt[h] = hens[h].tilt;
        light_valid[h] = true;
        ksma_sqsend_rec_t *v = &birds_vtx_[h * PSM_TOWN_HEN_V];
        for (unsigned i = 0; i < PSM_TOWN_HEN_V; ++i) {
            const unsigned source = light_source[i];
            if (source == i) {
                light_vertex(i, rotation[h], v, coat_normals[h]);
                continue;
            }
            v[i].u = v[source].u;
            if (i < TAIL_START + TAIL_VERTS) {
                coat_normals[h][i] = coat_normals[h][source];
            }
        }
    }
}

static bool light_matches(void) {
    for (unsigned i = 0; i < BIRDS_VERTS; ++i) {
        if (reference[i].u != birds_vtx_[i].u) {
            return false;
        }
    }
    for (unsigned h = 0; h < HEN_COUNT; ++h) {
        for (unsigned i = 0; i < TAIL_START + TAIL_VERTS; ++i) {
            const shz_vec3_t a = coat_normals[h][i];
            const shz_vec3_t b = reference_normals[h][i];
            if (a.x != b.x || a.y != b.y || a.z != b.z) {
                return false;
            }
        }
    }
    return true;
}

#ifdef _arch_dreamcast
static inline void birds_pose(const hen_pose_t *hen, unsigned bird) {
    const henr_hen_t pose = { .x = hen->x, .z = hen->z };
    const float *r = rotation[bird];
    for (unsigned i = 0; i < PSM_TOWN_HEN_V; ++i) {
        float world[3];
        ksma_sqsend_rec_t *v = &birds_vtx_[bird * PSM_TOWN_HEN_V + i];
        henr_place(&pose, r[0], r[1], r[2], r[3], psm_town_hen_v[i], world);
        scene_project(world[0], world[1], world[2], &v->x, &v->y, &v->z);
    }
}

/* Three indexed batches per bird. The store queue kernel stamps strip ends. */
static inline void birds_draw(const hen_pose_t *hens) {
    for (unsigned i = 0; i < HEN_COUNT; ++i) {
        birds_pose(&hens[i], i);
    }
    uint32_t sq = ksma_sqsend_begin();
    sq = ksma_sqsend_hdr(sq, &birds_hdr_);
    for (unsigned i = 0; i < HEN_COUNT; ++i) {
        const ksma_sqsend_rec_t *v = &birds_vtx_[i * PSM_TOWN_HEN_V];
        const uint16_t *idx = psm_town_hen_sv;
        sq = ksma_sqsend_model_batch(sq, v, idx, LARGE_STRIPS, 8);
        sq = ksma_sqsend_model_batch(sq, v, idx + MEDIUM_START, MEDIUM_STRIPS, 6);
        sq = ksma_sqsend_model_batch(sq, v, idx + SMALL_START, SMALL_STRIPS, 4);
    }
    ksma_sqsend_end(sq);
}

/* Release ramp VRAM after the caller waits for the PVR. */
static inline void birds_shutdown(void) {
    if (birds_ramp_tex_ != NULL) {
        pvr_mem_free(birds_ramp_tex_);
        birds_ramp_tex_ = NULL;
    }
}

#endif
#endif
