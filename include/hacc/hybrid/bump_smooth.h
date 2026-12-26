/*
 * HACC Hybrid (optional SH-4 helper): smooth bump lighting, one light word for each vertex.
 *
 * File: include/hacc/hybrid/bump_smooth.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * A bump layer is lit by the light word in each vertex's offset colour (bump_light_word.h).
 * With one word for each triangle, a curved mesh such as a sphere or a crate's rounded edge
 * lights in flat facets. This file works out one word for each vertex, from a normal averaged
 * over the triangles round it, for the chip to blend across each triangle. Probe 15 measured
 * that the chip does not: with Gouraud shading or flat, each triangle shows one word. So these
 * words do not smooth the light on the console. The code is kept, unused by the demos.
 *
 * Smoothing groups. Triangles round a point are only averaged when their normals lie within
 * an angle limit of each other (HACC_PBR_SMOOTH_ANGLE_DEFAULT is 60 degrees), so a box keeps
 * its hard 90 degree edges while a rounded edge or a sphere comes out smooth. Vertices at one
 * position are found with the same weld as the parallax lift (pom_lift.h), so a mesh that
 * keeps two records at a point for their texture coordinates (a sphere's seam, a pole) is
 * still averaged across it. Each vertex keeps its own texture directions (tangents), taken
 * from its own triangles only, because two records at one point can map the texture in
 * different directions.
 *
 * The wrap of the direction byte. The direction Q of a light word counts 256 steps to a turn
 * and wraps from 255 to 0. The chip blends each byte of the word on its own, so a triangle
 * whose vertices hold Q = 250 and Q = 3 blends through every direction between them the long
 * way round: a band of wrong light along the line where the light's direction round the
 * texture crosses 0. A strip shares each vertex between up to three triangles, so the wrong
 * triangle cannot be given one flat word of its own without changing its neighbours, which
 * would then wrap in turn. Instead hacc_bump_smooth_unwrap drops the direction term (K3 = 0)
 * at every vertex of such a triangle, wherever that vertex is sent: the triangle then shows
 * the level K1 + K2 sin S, which does not depend on Q, and its neighbours fade the direction
 * term back in over one triangle. Dropping K3 never makes a new triangle wrap, so one pass is
 * enough, and the strips stay as they are.
 *
 * How to use it:
 *   1. Load time: hacc_bump_smooth_frames fills one frame for each vertex the mesh sends,
 *      in the order it sends them, using scratch memory of hacc_bump_smooth_scratch_bytes.
 *   2. When the light moves: hacc_bump_diffuse_words over those frames (one word for each
 *      sent vertex), then hacc_bump_smooth_unwrap on the words, then
 *      hacc_pbr_mesh_set_words.
 */

#ifndef HACC_HYBRID_BUMP_SMOOTH_H
#define HACC_HYBRID_BUMP_SMOOTH_H

#include <stdbool.h>
#include <stdint.h>
#include <sh4zam/shz_sh4zam.h>
#include "bump_light_word.h"
#include "../effects/material/pom_lift.h"

/* A triangle's corners. */
#define HACC_BUMP_SMOOTH_CORNERS    3u

/* A strip's first two vertices complete no triangle. */
#define HACC_BUMP_SMOOTH_STRIP_LEAD 2u

/* Half a turn of the direction byte Q: a triangle whose Q values spread wider than this wraps. */
#define HACC_BUMP_SMOOTH_Q_HALF     128u

/* The K2 and K3 bytes of a packed light word. */
#define HACC_BUMP_SMOOTH_K2_MASK    (HACC_BUMP_LIGHT_BYTE_MASK << HACC_BUMP_LIGHT_K2_SHIFT)
#define HACC_BUMP_SMOOTH_K3_MASK    (HACC_BUMP_LIGHT_BYTE_MASK << HACC_BUMP_LIGHT_K3_SHIFT)

/* A triangle with less doubled area than this has no direction and is left out. */
#define HACC_BUMP_SMOOTH_AREA_MIN   1e-12f

/*
 * What is added up for one mesh vertex, then what it ends as.
 * While gathering: n, u and v are the sums of the unit normal and the unit texture directions
 * of the triangles that use this record, each weighted by the triangle's angle at it.
 * smooth: the sum of n over the records at the same position that lie within the angle limit.
 * When done: n, u and v are the vertex's frame (hacc_bump_frame_t). smooth is spent.
 */
typedef struct hacc_bump_smooth_vtx {
    shz_vec3_t n;
    shz_vec3_t u;
    shz_vec3_t v;
    shz_vec3_t smooth;
} hacc_bump_smooth_vtx_t;

/* Scratch bytes for each mesh vertex: its sums and its place in the sort by position. */
#define HACC_BUMP_SMOOTH_SCRATCH_BYTES_PER_VTX \
    ((uint32_t)(sizeof(hacc_bump_smooth_vtx_t) + sizeof(uint16_t)))

/* Scratch bytes hacc_bump_smooth_frames needs for vtx_count vertices, a multiple of 4. */
/* kosmos:node
   id: hacc.bump_smooth.scratch_bytes
   title: Bump smooth scratch
   call: hacc_bump_smooth_scratch_bytes
   stage: pure
   arg: vtx_count int "Vertex count" default=0
   out: return int "Scratch bytes"
*/
static inline uint32_t hacc_bump_smooth_scratch_bytes(uint32_t vtx_count) {
    const uint32_t bytes = vtx_count * HACC_BUMP_SMOOTH_SCRATCH_BYTES_PER_VTX;

    return (bytes + 3u) & ~3u;
}

/* The position of a mesh record. */
static inline shz_vec3_t hacc_bump_smooth_pos_(const ksma_mesh_vtx_t *r) {
    return shz_vec3_init(r->x, r->y, r->z);
}

/*
 * The unit outward normal and unit texture directions of triangle (a, b, c), as
 * hacc_bump_frame_make expects them. The u direction is where u grows along the triangle and
 * v where v grows; a mirrored texture turns both round. The normal points away from the
 * mesh's centre, which is right for a convex mesh (a box, a sphere, a rounded box); on a
 * concave mesh it can turn a normal inwards. Returns false for a triangle with no area.
 */
static inline bool hacc_bump_smooth_triangle_(const ksma_mesh_t *mesh,
                                              const ksma_mesh_vtx_t *a,
                                              const ksma_mesh_vtx_t *b,
                                              const ksma_mesh_vtx_t *c,
                                              hacc_bump_smooth_vtx_t *tri) {
    const shz_vec3_t p0 = hacc_bump_smooth_pos_(a);
    const shz_vec3_t e1 = shz_vec3_sub(hacc_bump_smooth_pos_(b), p0);
    const shz_vec3_t e2 = shz_vec3_sub(hacc_bump_smooth_pos_(c), p0);
    const shz_vec3_t centre = shz_vec3_init(mesh->centre[0], mesh->centre[1], mesh->centre[2]);
    const shz_vec3_t corners = shz_vec3_add(p0, shz_vec3_add(hacc_bump_smooth_pos_(b),
                                                             hacc_bump_smooth_pos_(c)));
    const shz_vec3_t outward = shz_vec3_sub(corners, shz_vec3_scale(centre, 3.0f));
    const float du1 = b->u - a->u;
    const float dv1 = b->v - a->v;
    const float du2 = c->u - a->u;
    const float dv2 = c->v - a->v;
    shz_vec3_t normal = shz_vec3_cross(e1, e2);
    shz_vec3_t u_axis = shz_vec3_sub(shz_vec3_scale(e1, dv2), shz_vec3_scale(e2, dv1));
    shz_vec3_t v_axis = shz_vec3_sub(shz_vec3_scale(e2, du1), shz_vec3_scale(e1, du2));

    if (shz_vec3_magnitude(normal) < HACC_BUMP_SMOOTH_AREA_MIN) {
        return false;
    }
    if (du1 * dv2 - du2 * dv1 < 0.0f) {
        u_axis = shz_vec3_neg(u_axis);
        v_axis = shz_vec3_neg(v_axis);
    }
    if (shz_vec3_dot(normal, outward) < 0.0f) {
        normal = shz_vec3_neg(normal);
    }
    tri->n = shz_vec3_normalize_safe(normal);
    tri->u = shz_vec3_normalize_safe(u_axis);
    tri->v = shz_vec3_normalize_safe(v_axis);
    return true;
}

/* Add triangle (corner[0], corner[1], corner[2]) into its corners' sums, by angle. */
static inline void hacc_bump_smooth_add_triangle_(const ksma_mesh_t *mesh,
                                                  hacc_bump_smooth_vtx_t *sums,
                                                  const uint32_t *corner) {
    const ksma_mesh_vtx_t *v = mesh->vtx;
    hacc_bump_smooth_vtx_t tri;
    uint32_t c;

    if (!hacc_bump_smooth_triangle_(mesh, &v[corner[0]], &v[corner[1]], &v[corner[2]],
                                    &tri)) {
        return;
    }
    for (c = 0u; c < HACC_BUMP_SMOOTH_CORNERS; c++) {
        const uint32_t next = corner[(c + 1u) % HACC_BUMP_SMOOTH_CORNERS];
        const uint32_t prev = corner[(c + 2u) % HACC_BUMP_SMOOTH_CORNERS];
        const shz_vec3_t at = hacc_bump_smooth_pos_(&v[corner[c]]);
        const float angle =
            shz_vec3_angle_between(shz_vec3_sub(hacc_bump_smooth_pos_(&v[next]), at),
                                   shz_vec3_sub(hacc_bump_smooth_pos_(&v[prev]), at));
        hacc_bump_smooth_vtx_t *s = &sums[corner[c]];

        s->n = shz_vec3_add(s->n, shz_vec3_scale(tri.n, angle));
        s->u = shz_vec3_add(s->u, shz_vec3_scale(tri.u, angle));
        s->v = shz_vec3_add(s->v, shz_vec3_scale(tri.v, angle));
    }
}

/* Clear every sum, then add each triangle of mesh into the sums of its three vertices. */
static inline void hacc_bump_smooth_gather_(const ksma_mesh_t *mesh,
                                            hacc_bump_smooth_vtx_t *sums) {
    const shz_vec3_t zero = shz_vec3_init(0.0f, 0.0f, 0.0f);
    const hacc_bump_smooth_vtx_t clear = { zero, zero, zero, zero };
    const uint16_t *list = mesh->strips;
    const uint16_t *const end = list + mesh->strips_len;
    uint32_t i;

    for (i = 0u; i < mesh->vtx_count; i++) {
        sums[i] = clear;
    }
    while (list < end) {
        const uint32_t n = *list++;
        uint32_t k;

        for (k = HACC_BUMP_SMOOTH_STRIP_LEAD; k < n; k++) {
            const uint32_t corner[HACC_BUMP_SMOOTH_CORNERS] = {
                list[k - 2u],
                list[k - 1u],
                list[k]
            };

            hacc_bump_smooth_add_triangle_(mesh, sums, corner);
        }
        list += n;
    }
}

/*
 * Give each member of one group of records at the same position its smooth normal: the sum of
 * the normals of the members whose own normal lies within the angle limit of its own.
 */
static inline void hacc_bump_smooth_group_(hacc_bump_smooth_vtx_t *sums,
                                           const uint16_t *members,
                                           uint32_t size,
                                           float cos_limit) {
    uint32_t i;
    uint32_t j;

    for (i = 0u; i < size; i++) {
        hacc_bump_smooth_vtx_t *own = &sums[members[i]];
        const shz_vec3_t own_dir = shz_vec3_normalize_safe(own->n);

        own->smooth = shz_vec3_init(0.0f, 0.0f, 0.0f);
        if (shz_vec3_magnitude_sqr(own->n) < HACC_BUMP_SMOOTH_AREA_MIN) {
            continue;
        }
        for (j = 0u; j < size; j++) {
            const shz_vec3_t other = sums[members[j]].n;

            if (shz_vec3_dot(own_dir, shz_vec3_normalize_safe(other)) >= cos_limit) {
                own->smooth = shz_vec3_add(own->smooth, other);
            }
        }
    }
}

/*
 * Fill one bump frame for each vertex mesh sends, in the order it sends them, from normals
 * averaged over the triangles round each point.
 *   mesh         a baked mesh whose strips are counts followed by indices (KSMA_MESH_STRIPS);
 *                every mesh hacc_pbr_mesh_bake takes is one
 *   angle_limit  degrees: triangles round a point whose normals differ by more than this are
 *                not averaged (HACC_PBR_SMOOTH_ANGLE_MIN to _MAX in pbr_material.h)
 *   scratch      hacc_bump_smooth_scratch_bytes(mesh->vtx_count) bytes on a 4-byte boundary
 *   frames       receives mesh->send_count frames
 * Unlike the frames of one triangle each, every sent vertex gets a real frame, the first two
 * of each strip as well, because the chip blends all three words of a triangle. A record
 * that is only a corner of triangles with no area (the first record of a strip that starts
 * at a sphere's pole) gets a frame of zeros: its word then holds K1 only, and it sits only
 * in triangles the chip does not draw. Load time only.
 * Time: two walks of the strip list, a heap sort of the vertices by position (O(n log n)),
 * and for each group of records at one point a comparison of every pair. RAM: only scratch.
 */
static inline void hacc_bump_smooth_frames(const ksma_mesh_t *mesh,
                                           float angle_limit,
                                           void *scratch,
                                           hacc_bump_frame_t *frames) {
    hacc_bump_smooth_vtx_t *sums = (hacc_bump_smooth_vtx_t *)scratch;
    uint16_t *order = (uint16_t *)(void *)&sums[mesh->vtx_count];
    const float cos_limit = shz_cosf_deg(angle_limit);
    const uint16_t *list = mesh->strips;
    const uint16_t *const end = list + mesh->strips_len;
    uint32_t first;
    uint32_t sent = 0u;
    uint32_t i;

    hacc_bump_smooth_gather_(mesh, sums);
    hacc_pom_lift_sort_(mesh->vtx, order, mesh->vtx_count);
    for (first = 0u; first < mesh->vtx_count;) {
        const uint32_t size = hacc_pom_lift_group_(mesh->vtx, order, first, mesh->vtx_count);

        hacc_bump_smooth_group_(sums, &order[first], size, cos_limit);
        first += size;
    }
    for (i = 0u; i < mesh->vtx_count; i++) {
        const hacc_bump_frame_t f = hacc_bump_frame_make(sums[i].u, sums[i].v, sums[i].smooth);

        sums[i].u = f.u;
        sums[i].v = f.v;
        sums[i].n = f.n;
    }
    while (list < end) {
        const uint32_t n = *list++;
        uint32_t k;

        for (k = 0u; k < n; k++) {
            const hacc_bump_smooth_vtx_t *s = &sums[list[k]];

            frames[sent].u = s->u;
            frames[sent].v = s->v;
            frames[sent].n = s->n;
            sent++;
        }
        list += n;
    }
}

/* The direction byte Q of a packed light word. */
static inline uint32_t hacc_bump_smooth_q_(uint32_t word) {
    return word & HACC_BUMP_LIGHT_Q_MASK;
}

/*
 * True when a word has no direction terms (K2 and K3 both 0). A vertex whose frame is all
 * zeros gets such a word; it only sits in triangles with no area.
 */
static inline bool hacc_bump_smooth_no_dir_(uint32_t word) {
    return (word & (HACC_BUMP_SMOOTH_K3_MASK | HACC_BUMP_SMOOTH_K2_MASK)) == 0u;
}

/*
 * True when a triangle whose vertices hold these three words would blend its direction the
 * long way round: its Q values spread over more than half a turn.
 */
/* kosmos:node
   id: hacc.bump_smooth.wraps
   title: Bump smooth wraps
   call: hacc_bump_smooth_wraps
   stage: pure
   arg: a int "Word A" default=0
   arg: b int "Word B" default=0
   arg: c int "Word C" default=0
   out: return bool "Wraps"
*/
static inline bool hacc_bump_smooth_wraps(uint32_t a, uint32_t b, uint32_t c) {
    const uint32_t qa = hacc_bump_smooth_q_(a);
    const uint32_t qb = hacc_bump_smooth_q_(b);
    const uint32_t qc = hacc_bump_smooth_q_(c);
    uint32_t lo = qa;
    uint32_t hi = qa;

    if (qb < lo) {
        lo = qb;
    }
    if (qc < lo) {
        lo = qc;
    }
    if (qb > hi) {
        hi = qb;
    }
    if (qc > hi) {
        hi = qc;
    }
    return hi - lo > HACC_BUMP_SMOOTH_Q_HALF;
}

/*
 * Mark in flags (one byte for each mesh record) every record that is a corner of a triangle
 * whose words wrap. words holds one word for each sent vertex. Returns how many triangles wrap.
 */
static inline uint32_t hacc_bump_smooth_mark_(const ksma_mesh_t *mesh,
                                              const uint32_t *words,
                                              uint8_t *flags) {
    const uint16_t *list = mesh->strips;
    const uint16_t *const end = list + mesh->strips_len;
    uint32_t sent = 0u;
    uint32_t wrapped = 0u;
    uint32_t i;

    for (i = 0u; i < mesh->vtx_count; i++) {
        flags[i] = 0u;
    }
    while (list < end) {
        const uint32_t n = *list++;
        uint32_t k;

        for (k = HACC_BUMP_SMOOTH_STRIP_LEAD; k < n; k++) {
            const uint32_t at = sent + k;
            const uint32_t a = words[at - 2u];
            const uint32_t b = words[at - 1u];
            const uint32_t c = words[at];

            if (hacc_bump_smooth_no_dir_(a) || hacc_bump_smooth_no_dir_(b) ||
                hacc_bump_smooth_no_dir_(c) || !hacc_bump_smooth_wraps(a, b, c)) {
                continue;
            }
            flags[list[k - 2u]] = 1u;
            flags[list[k - 1u]] = 1u;
            flags[list[k]] = 1u;
            wrapped++;
        }
        sent += n;
        list += n;
    }
    return wrapped;
}

/*
 * Remove the wrap of the direction byte from one word for each sent vertex (see the top of
 * this file): every vertex of a triangle whose Q values spread over more than half a turn
 * loses its direction weight K3, in every place that vertex is sent, so it stays the same
 * on both sides of a strip boundary.
 *   mesh   the mesh the words were made for
 *   words  mesh->send_count words in the order the mesh sends them, changed in place
 *   flags  mesh->vtx_count bytes of scratch
 * A triangle with a corner whose word has no direction terms (a zero frame, see
 * hacc_bump_smooth_frames) has no area and is skipped.
 * Returns the number of triangles that wrapped. Call after the words are made and before they
 * are stored. Cost: one look at each triangle's three direction bytes, then one byte read
 * for each sent vertex; no floating point.
 */
static inline uint32_t hacc_bump_smooth_unwrap(const ksma_mesh_t *mesh,
                                               uint32_t *words,
                                               uint8_t *flags) {
    const uint16_t *list = mesh->strips;
    const uint16_t *const end = list + mesh->strips_len;
    const uint32_t wrapped = hacc_bump_smooth_mark_(mesh, words, flags);
    uint32_t sent = 0u;

    if (wrapped == 0u) {
        return 0u;
    }
    while (list < end) {
        const uint32_t n = *list++;
        uint32_t k;

        for (k = 0u; k < n; k++) {
            if (flags[list[k]]) {
                words[sent] &= ~(uint32_t)HACC_BUMP_SMOOTH_K3_MASK;
            }
            sent++;
        }
        list += n;
    }
    return wrapped;
}

#endif
