/*
 * HACC Hybrid (optional SH-4 helper): the shadow volume of a closed hull, seen from a point light.
 *
 * File: include/hacc/hybrid/shadow_volume.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * A hull is a closed triangle mesh, such as a torso, a pillar or a box. Seen from a point
 * light, some triangles face the light and the rest turn away. The edges between the two kinds
 * are the silhouette. The shadow volume of a hull is a closed shape with three parts:
 *   1. the triangles that face the light, at their own positions (the near cap);
 *   2. the same triangles pushed away from the light and turned round (the far cap);
 *   3. for each silhouette edge, two triangles that join the edge to its pushed copy (the sides).
 * The chip counts faces of a modifier volume, so the shape must be closed (page 07 of the
 * research notes). The output is in the hull's own space. Move its vertices into view space
 * before hybrid/volume_clip_cap.h clips the volume against the near plane.
 *
 * How to use it:
 *   1. At load time, fill a hacc_hull_t from a hull file (layout in spec section 5.4), or build
 *      a box with hacc_hull_box_build. The hull points at the caller's arrays, so they must
 *      stay alive while the hull is used.
 *   2. Make a hacc_shadow_work_t with one byte for each triangle and three floats for each
 *      vertex. Keep it between frames.
 *   3. Each frame, move the light into the hull's own space once, then call hacc_shadow_build.
 *
 * Limits. The chip counts parity, so a ray from the light that enters the hull twice (a caster
 * that is not convex along that ray) has its two entries cancel, and the shadow behind the second
 * entry is lost. Split such a caster into convex pieces, one hull each (spec section 2.3, rule 1).
 * Where two lit parts of a hull touch at a vertex, one edge of the output is shared by four
 * triangles. The parity count still holds for it; the output is not "exactly two" there.
 *
 * Maths is SH4ZAM's (shz_). The helper allocates nothing and keeps nothing between calls.
 */

#ifndef HACC_HYBRID_SHADOW_VOLUME_H
#define HACC_HYBRID_SHADOW_VOLUME_H

#include <stdbool.h>
#include <stdint.h>
#include <sh4zam/shz_sh4zam.h>

/* Floats in one output triangle: the x, y, z of its three corners. */
#define HACC_SHADOW_TRI_FLOATS    9u
/* Values in one edge record: vertex a, vertex b, and the two triangles that share the edge. */
#define HACC_SHADOW_EDGE_VALUES   4u
/* Corners of a triangle, which is also the number of indices a triangle stores. */
#define HACC_SHADOW_TRI_CORNERS   3u
/* Floats in one vertex. */
#define HACC_SHADOW_VERT_FLOATS   3u
/* Vertices, triangles and edges of the box that hacc_hull_box_build makes. */
#define HACC_HULL_BOX_VERTS       8u
#define HACC_HULL_BOX_TRIS        12u
#define HACC_HULL_BOX_EDGES       18u
/* How far the corridor box of the to-box rule reaches past the corridor walls. */
#define HACC_SHADOW_BOX_MARGIN    0.3f
/* Parameter returned for an axis the ray never leaves: it is large and finite. */
#define HACC_SHADOW_NO_EXIT       3.0e38f
/* Squared distance below which a vertex counts as sitting on the light. */
#define HACC_SHADOW_AT_LIGHT_SQR  1.0e-12f

/* How far a shadow volume is pushed away from the light. */
enum hacc_shadow_mode {
    HACC_SHADOW_FIXED_LENGTH = 0,
    HACC_SHADOW_TO_BOX
};

/*
 * A closed triangle mesh, read only. The arrays belong to the caller. A vertex has three floats,
 * a triangle has three indices and an edge has four values, as the hull files store them.
 */
typedef struct hacc_hull {
    const float    *pos;
    uint32_t        vert_count;
    const uint16_t *tri;
    uint32_t        tri_count;
    const uint16_t *edge;
    uint32_t        edge_count;
} hacc_hull_t;

/* Storage for a box made by hacc_hull_box_build. */
typedef struct hacc_hull_box_store {
    float    pos[HACC_HULL_BOX_VERTS * HACC_SHADOW_VERT_FLOATS];
    uint16_t tri[HACC_HULL_BOX_TRIS * HACC_SHADOW_TRI_CORNERS];
    uint16_t edge[HACC_HULL_BOX_EDGES * HACC_SHADOW_EDGE_VALUES];
} hacc_hull_box_store_t;

/*
 * How far each vertex is pushed. FIXED_LENGTH moves a vertex `length` units further from the
 * light, along the ray from the light through it. TO_BOX moves it along that ray until the ray
 * leaves the box box_lo .. box_hi. A vertex already past the box is left where it is. TO_BOX
 * needs the light inside the box.
 *
 * sides_only leaves out both caps and writes only the sides. That is right only when no
 * visible surface can see either cap: the hull lies wholly inside an opaque skin (so every
 * ray to the near cap meets the skin first), and the far cap lies outside every surface the
 * camera can see (TO_BOX with the box round the room). The near-plane clip still closes the
 * cut, because the plane never meets the missing caps. Zero keeps both caps.
 */
typedef struct hacc_shadow_rule {
    enum hacc_shadow_mode mode;
    float                 length;
    float                 box_lo[3];
    float                 box_hi[3];
    bool                  sides_only;
} hacc_shadow_rule_t;

/*
 * Scratch arrays that hacc_shadow_build uses. Both belong to the caller and stay between
 * frames: lit holds tri_count bytes, far holds vert_count * 3 floats.
 */
typedef struct hacc_shadow_work {
    uint8_t *lit;
    float   *far;
} hacc_shadow_work_t;

/*
 * Fill a box hull with the corners lo and hi (lo below hi on every axis). The hull's arrays are
 * the store's. The box is closed and its triangles face outwards, counter-clockwise.
 * Cost: 8 vertices, 12 triangles and 18 edges copied, once, at load time.
 */
static inline void hacc_hull_box_build(hacc_hull_t *hull,
                                       hacc_hull_box_store_t *store,
                                       const float lo[3],
                                       const float hi[3]) {
    /* Vertex i takes hi on axis k when bit k of i is set, and lo otherwise. */
    static const uint16_t BOX_TRI[HACC_HULL_BOX_TRIS * HACC_SHADOW_TRI_CORNERS] = {
        0u, 4u, 6u,  0u, 6u, 2u,
        1u, 3u, 7u,  1u, 7u, 5u,
        0u, 1u, 5u,  0u, 5u, 4u,
        2u, 6u, 7u,  2u, 7u, 3u,
        0u, 2u, 3u,  0u, 3u, 1u,
        4u, 5u, 7u,  4u, 7u, 6u,
    };
    /* Each edge: vertex a, vertex b, then the two triangles that share it. */
    static const uint16_t BOX_EDGE[HACC_HULL_BOX_EDGES * HACC_SHADOW_EDGE_VALUES] = {
        0u, 4u, 0u, 5u,   0u, 2u, 1u, 8u,   0u, 1u, 4u, 9u,
        1u, 3u, 2u, 9u,   1u, 5u, 3u, 4u,   2u, 6u, 1u, 6u,
        2u, 3u, 7u, 8u,   4u, 5u, 5u, 10u,  4u, 6u, 0u, 11u,
        5u, 7u, 3u, 10u,  6u, 7u, 6u, 11u,  3u, 7u, 2u, 7u,
        0u, 6u, 0u, 1u,   1u, 7u, 2u, 3u,   0u, 5u, 4u, 5u,
        2u, 7u, 6u, 7u,   0u, 3u, 8u, 9u,   4u, 7u, 10u, 11u,
    };
    uint32_t i;
    uint32_t k;

    for (i = 0u; i < HACC_HULL_BOX_VERTS; i++) {
        for (k = 0u; k < HACC_SHADOW_VERT_FLOATS; k++) {
            const bool high = ((i >> k) & 1u) != 0u;

            store->pos[i * HACC_SHADOW_VERT_FLOATS + k] = high ? hi[k] : lo[k];
        }
    }
    for (i = 0u; i < HACC_HULL_BOX_TRIS * HACC_SHADOW_TRI_CORNERS; i++) {
        store->tri[i] = BOX_TRI[i];
    }
    for (i = 0u; i < HACC_HULL_BOX_EDGES * HACC_SHADOW_EDGE_VALUES; i++) {
        store->edge[i] = BOX_EDGE[i];
    }
    hull->pos = store->pos;
    hull->vert_count = HACC_HULL_BOX_VERTS;
    hull->tri = store->tri;
    hull->tri_count = HACC_HULL_BOX_TRIS;
    hull->edge = store->edge;
    hull->edge_count = HACC_HULL_BOX_EDGES;
}

/*
 * The most triangles hacc_shadow_build can write for hull: two for each triangle that faces the
 * light and two for each silhouette edge, so the hull's own counts bound both. Size the output
 * with this when the light position is not known in advance. The real count is often much less.
 */
static inline uint32_t hacc_shadow_max_tris(const hacc_hull_t *hull) {
    return 2u * (hull->tri_count + hull->edge_count);
}

/* The position of vertex i of the hull, as an SH4ZAM vector. */
static inline shz_vec3_t hacc_shadow_vert_(const hacc_hull_t *hull, uint16_t i) {
    const float *p = &hull->pos[(uint32_t)i * HACC_SHADOW_VERT_FLOATS];

    return shz_vec3_init(p[0], p[1], p[2]);
}

/* The pushed position of vertex i, from the work arrays. */
static inline shz_vec3_t hacc_shadow_far_(const hacc_shadow_work_t *work, uint16_t i) {
    const float *p = &work->far[(uint32_t)i * HACC_SHADOW_VERT_FLOATS];

    return shz_vec3_init(p[0], p[1], p[2]);
}

/*
 * Mark every triangle that faces the light: its normal, counter-clockwise from outside, points
 * towards the light. A triangle the light lies exactly in the plane of is not marked. Returns
 * the number of marked triangles. Cost: about 40 SH-4 cycles a triangle.
 */
static inline uint32_t hacc_shadow_mark_lit_(const hacc_hull_t *hull,
                                             shz_vec3_t light,
                                             uint8_t *lit) {
    uint32_t t;
    uint32_t count = 0u;

    for (t = 0u; t < hull->tri_count; t++) {
        const uint16_t *idx = &hull->tri[t * HACC_SHADOW_TRI_CORNERS];
        const shz_vec3_t a = hacc_shadow_vert_(hull, idx[0]);
        const shz_vec3_t b = hacc_shadow_vert_(hull, idx[1]);
        const shz_vec3_t c = hacc_shadow_vert_(hull, idx[2]);
        const shz_vec3_t n = shz_vec3_cross(shz_vec3_sub(b, a), shz_vec3_sub(c, a));
        const bool facing = shz_vec3_dot(n, shz_vec3_sub(light, a)) > 0.0f;

        lit[t] = facing ? 1u : 0u;
        count += lit[t];
    }
    return count;
}

/* Parameter at which the ray from `from` along `dir` leaves the slab lo .. hi on one axis. */
static inline float hacc_shadow_leave_axis_(float from, float dir, float lo, float hi) {
    float bound;

    if (dir > 0.0f) {
        bound = hi;
    } else if (dir < 0.0f) {
        bound = lo;
    } else {
        return HACC_SHADOW_NO_EXIT;
    }
    return (bound - from) * shz_invf(dir);
}

/* The vertex p pushed `length` units further from the light, along the ray from the light. */
static inline shz_vec3_t hacc_shadow_push_fixed_(shz_vec3_t light, shz_vec3_t p, float length) {
    const shz_vec3_t d = shz_vec3_sub(p, light);
    const float len_sqr = shz_vec3_magnitude_sqr(d);
    float scale;

    if (!(len_sqr > HACC_SHADOW_AT_LIGHT_SQR)) {
        return p;
    }
    scale = shz_fmaf(length, shz_inv_sqrtf(len_sqr), 1.0f);
    return shz_vec3_add(light, shz_vec3_scale(d, scale));
}

/* The vertex p pushed along the ray from the light until that ray leaves the box. */
static inline shz_vec3_t hacc_shadow_push_box_(shz_vec3_t light,
                                               shz_vec3_t p,
                                               const float lo[3],
                                               const float hi[3]) {
    const shz_vec3_t d = shz_vec3_sub(p, light);
    float s = hacc_shadow_leave_axis_(light.x, d.x, lo[0], hi[0]);

    s = shz_fminf(s, hacc_shadow_leave_axis_(light.y, d.y, lo[1], hi[1]));
    s = shz_fminf(s, hacc_shadow_leave_axis_(light.z, d.z, lo[2], hi[2]));
    if (!(s > 1.0f)) {
        return p;
    }
    return shz_vec3_add(light, shz_vec3_scale(d, s));
}

/* The pushed position of one vertex under the rule. */
static inline shz_vec3_t hacc_shadow_push_(const hacc_shadow_rule_t *rule,
                                           shz_vec3_t light,
                                           shz_vec3_t p) {
    if (rule->mode == HACC_SHADOW_TO_BOX) {
        return hacc_shadow_push_box_(light, p, rule->box_lo, rule->box_hi);
    }
    return hacc_shadow_push_fixed_(light, p, rule->length);
}

/* Push every vertex of the hull and store it in work->far. */
static inline void hacc_shadow_push_all_(const hacc_hull_t *hull,
                                         shz_vec3_t light,
                                         const hacc_shadow_rule_t *rule,
                                         float *far) {
    uint32_t v;

    for (v = 0u; v < hull->vert_count; v++) {
        const shz_vec3_t q = hacc_shadow_push_(rule, light, hacc_shadow_vert_(hull, (uint16_t)v));

        far[v * HACC_SHADOW_VERT_FLOATS + 0u] = q.x;
        far[v * HACC_SHADOW_VERT_FLOATS + 1u] = q.y;
        far[v * HACC_SHADOW_VERT_FLOATS + 2u] = q.z;
    }
}

/* Count the edges whose two triangles differ in facing: the silhouette. */
static inline uint32_t hacc_shadow_count_silhouette_(const hacc_hull_t *hull,
                                                     const uint8_t *lit) {
    uint32_t e;
    uint32_t count = 0u;

    for (e = 0u; e < hull->edge_count; e++) {
        const uint16_t *rec = &hull->edge[e * HACC_SHADOW_EDGE_VALUES];

        if (lit[rec[2]] != lit[rec[3]]) {
            count++;
        }
    }
    return count;
}

/* True when the triangle idx runs from vertex a to vertex b along one of its three edges. */
static inline bool hacc_shadow_has_directed_(const uint16_t *idx, uint16_t a, uint16_t b) {
    return (idx[0] == a && idx[1] == b) || (idx[1] == a && idx[2] == b)
        || (idx[2] == a && idx[0] == b);
}

/* Write one triangle of three positions, nine floats, and return the next free slot. */
static inline float *hacc_shadow_put_(float *dst, shz_vec3_t a, shz_vec3_t b, shz_vec3_t c) {
    dst[0] = a.x;
    dst[1] = a.y;
    dst[2] = a.z;
    dst[3] = b.x;
    dst[4] = b.y;
    dst[5] = b.z;
    dst[6] = c.x;
    dst[7] = c.y;
    dst[8] = c.z;
    return dst + HACC_SHADOW_TRI_FLOATS;
}

/*
 * The near cap and the far cap. Each lit triangle is written at its own positions, and again at
 * the pushed positions with its winding reversed.
 */
static inline float *hacc_shadow_emit_caps_(const hacc_hull_t *hull,
                                            const hacc_shadow_work_t *work,
                                            float *dst) {
    uint32_t t;

    for (t = 0u; t < hull->tri_count; t++) {
        const uint16_t *idx = &hull->tri[t * HACC_SHADOW_TRI_CORNERS];

        if (work->lit[t]) {
            dst = hacc_shadow_put_(dst, hacc_shadow_vert_(hull, idx[0]),
                                   hacc_shadow_vert_(hull, idx[1]),
                                   hacc_shadow_vert_(hull, idx[2]));
        }
    }
    for (t = 0u; t < hull->tri_count; t++) {
        const uint16_t *idx = &hull->tri[t * HACC_SHADOW_TRI_CORNERS];

        if (work->lit[t]) {
            dst = hacc_shadow_put_(dst, hacc_shadow_far_(work, idx[0]),
                                   hacc_shadow_far_(work, idx[2]),
                                   hacc_shadow_far_(work, idx[1]));
        }
    }
    return dst;
}

/*
 * The sides. For each silhouette edge, take the lit triangle's own direction of the edge, u to
 * v. The sides run v to u at the hull and join it to the pushed copy, so each side edge meets
 * the caps' edges in the opposite direction. Each side is two triangles: (v, u, u') and
 * (v, u', v'), where primes mark pushed positions.
 */
static inline float *hacc_shadow_emit_sides_(const hacc_hull_t *hull,
                                             const hacc_shadow_work_t *work,
                                             float *dst) {
    uint32_t e;

    for (e = 0u; e < hull->edge_count; e++) {
        const uint16_t *rec = &hull->edge[e * HACC_SHADOW_EDGE_VALUES];
        const uint8_t lit_a = work->lit[rec[2]];
        const uint8_t lit_b = work->lit[rec[3]];
        const uint16_t lit_tri = (lit_a != 0u) ? rec[2] : rec[3];
        const uint16_t *lit_idx = &hull->tri[(uint32_t)lit_tri * HACC_SHADOW_TRI_CORNERS];
        uint16_t u = rec[0];
        uint16_t v = rec[1];

        if (lit_a == lit_b) {
            continue;
        }
        if (!hacc_shadow_has_directed_(lit_idx, u, v)) {
            u = rec[1];
            v = rec[0];
        }
        dst = hacc_shadow_put_(dst, hacc_shadow_vert_(hull, v), hacc_shadow_vert_(hull, u),
                               hacc_shadow_far_(work, u));
        dst = hacc_shadow_put_(dst, hacc_shadow_vert_(hull, v), hacc_shadow_far_(work, u),
                               hacc_shadow_far_(work, v));
    }
    return dst;
}

/*
 * Build the shadow volume of hull for a point light, in the hull's own space.
 *   hull        the closed hull (a file hull or a box)
 *   light       the light's position, in the same space; three floats
 *   rule        how far to push the vertices
 *   work        the scratch arrays (see hacc_shadow_work_t)
 *   out         receives the triangles, nine floats each, counter-clockwise from outside
 *   out_cap     the number of triangles out can hold
 *   out_count   receives the number of triangles written. When out_cap is too small it
 *               receives the number needed, and nothing is written.
 * Returns false when out_cap is too small. A light inside the hull, or a hull that no face
 * faces, gives zero triangles and true.
 * Cost (estimate, not measured): about 40 SH-4 cycles a triangle to mark it, about 60 cycles a
 * vertex to push it (the box rule costs three reciprocals more), and about 10 stores for each
 * output triangle. A torso of 214 triangles and 321 edges should be near 0.1 to 0.2 ms.
 */
static inline bool hacc_shadow_build(const hacc_hull_t *hull,
                                     const float light[3],
                                     const hacc_shadow_rule_t *rule,
                                     const hacc_shadow_work_t *work,
                                     float *out,
                                     uint32_t out_cap,
                                     uint32_t *out_count) {
    const shz_vec3_t lp = shz_vec3_init(light[0], light[1], light[2]);
    uint32_t lit_count;
    uint32_t need;
    float *dst;

    *out_count = 0u;
    lit_count = hacc_shadow_mark_lit_(hull, lp, work->lit);
    if (lit_count == 0u) {
        return true;
    }
    need = 2u * hacc_shadow_count_silhouette_(hull, work->lit);
    if (!rule->sides_only) {
        need += 2u * lit_count;
    }
    *out_count = need;
    if (out_cap < need) {
        return false;
    }
    hacc_shadow_push_all_(hull, lp, rule, work->far);
    dst = out;
    if (!rule->sides_only) {
        dst = hacc_shadow_emit_caps_(hull, work, dst);
    }
    dst = hacc_shadow_emit_sides_(hull, work, dst);
    (void)dst;
    return true;
}

/*
 * Find the silhouette of hull for a point light, for use later with hacc_shadow_build_sides.
 * Use it at load time to bake one silhouette for each of a few light positions, when the light
 * only moves along a known path in the hull's frame.
 *   hull       the closed hull
 *   light      the light's position in the hull's space; three floats
 *   lit        scratch of hull->tri_count bytes
 *   pairs      receives two vertex indices for each silhouette edge, u then v, in the
 *              direction the triangle facing the light runs along it
 *   pair_cap   how many edges pairs can hold; 0 only counts them
 * Returns the number of silhouette edges. When it is more than pair_cap, nothing is written.
 */
static inline uint32_t hacc_shadow_silhouette_find(const hacc_hull_t *hull,
                                                   const float light[3],
                                                   uint8_t *lit,
                                                   uint16_t *pairs,
                                                   uint32_t pair_cap) {
    const shz_vec3_t lp = shz_vec3_init(light[0], light[1], light[2]);
    uint32_t count;
    uint32_t e;

    if (hacc_shadow_mark_lit_(hull, lp, lit) == 0u) {
        return 0u;
    }
    count = hacc_shadow_count_silhouette_(hull, lit);
    if (count > pair_cap) {
        return count;
    }
    for (e = 0u; e < hull->edge_count; e++) {
        const uint16_t *rec = &hull->edge[e * HACC_SHADOW_EDGE_VALUES];
        const uint16_t lit_tri = (lit[rec[2]] != 0u) ? rec[2] : rec[3];
        const uint16_t *lit_idx = &hull->tri[(uint32_t)lit_tri * HACC_SHADOW_TRI_CORNERS];
        const bool forward = hacc_shadow_has_directed_(lit_idx, rec[0], rec[1]);

        if (lit[rec[2]] == lit[rec[3]]) {
            continue;
        }
        pairs[0] = forward ? rec[0] : rec[1];
        pairs[1] = forward ? rec[1] : rec[0];
        pairs += 2u;
    }
    return count;
}

/*
 * Build only the sides of a shadow volume, from a silhouette found earlier with
 * hacc_shadow_silhouette_find, pushed from the light's position now. See sides_only in
 * hacc_shadow_rule_t for when a volume without caps is right. A silhouette baked for a light
 * near this one still bounds a set of faces, so the sides stay closed against each other; the
 * shadow's edge is only as far off as the light has moved.
 *   hull        the hull the silhouette belongs to (its positions may have moved since)
 *   pairs       pair_count silhouette edges, two vertex indices each
 *   light       the light's position in the hull's space; three floats
 *   rule        how far to push the vertices; sides_only is not read
 *   out         receives 2 * pair_count triangles, nine floats each
 *   out_cap     the number of triangles out can hold
 *   out_count   receives the number of triangles written, or needed when out_cap is too small
 * Returns false when out_cap is too small. Cost: two vertex pushes and two triangles for each
 * silhouette edge; no work for the triangles off the silhouette.
 */
static inline bool hacc_shadow_build_sides(const hacc_hull_t *hull,
                                           const uint16_t *pairs,
                                           uint32_t pair_count,
                                           const float light[3],
                                           const hacc_shadow_rule_t *rule,
                                           float *out,
                                           uint32_t out_cap,
                                           uint32_t *out_count) {
    const shz_vec3_t lp = shz_vec3_init(light[0], light[1], light[2]);
    uint32_t e;

    *out_count = 2u * pair_count;
    if (out_cap < *out_count) {
        return false;
    }
    for (e = 0u; e < pair_count; e++) {
        const shz_vec3_t u = hacc_shadow_vert_(hull, pairs[2u * e]);
        const shz_vec3_t v = hacc_shadow_vert_(hull, pairs[2u * e + 1u]);
        const shz_vec3_t u_far = hacc_shadow_push_(rule, lp, u);
        const shz_vec3_t v_far = hacc_shadow_push_(rule, lp, v);

        out = hacc_shadow_put_(out, v, u, u_far);
        out = hacc_shadow_put_(out, v, u_far, v_far);
    }
    return true;
}

#endif
