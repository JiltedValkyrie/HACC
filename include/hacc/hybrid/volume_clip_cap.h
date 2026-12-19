/*
 * HACC Hybrid (optional SH-4 helper): clip a modifier volume to the near plane and cap it.
 *
 * File: include/hacc/hybrid/volume_clip_cap.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * The chip does not clip a modifier volume against the near plane. A face that lies behind the
 * plane is not counted, so the count of faces in front of a surface is wrong, and a dark wedge
 * can cross the picture. This header cuts a closed volume at the near plane, keeps the part in
 * front of it and closes the cut with cap triangles that lie on the plane. The result is again
 * a closed volume, wholly in front of the plane, so the chip counts it correctly.
 *
 * Coordinates. The camera sits at the origin and looks along +z. A view-space point (x, y, z)
 * has x to the right, y up and z forward. It lands on the screen at
 *     X = cx + sx * x / z,    Y = cy - sy * y / z,    depth = zs / z.
 * These are the words the KOSMOS Maths mesh path sends. ksma_meshr_proj folds the view into
 * XMTRX so that X / W = cx + sx x / z, Y / W = cy - sy y / z and 1 / W = zs / z. A volume
 * vertex therefore lands on the same pixel and depth as a mesh vertex at the same point. The
 * chip takes a larger depth as nearer. The reciprocal is shz_invf, an FSRRA reciprocal on the
 * SH-4 like the mesh path's default. The last bits can differ from the mesh path's.
 *
 * Caps. Each triangle that straddles the plane leaves one cut segment on the plane. The
 * segments make the outline of the volume's cross-section. Each segment p -> q gets one fan
 * triangle (P, q, p), where P is a point on the plane outside the box around all cut points.
 * For any point of the plane, the number of fan triangles that cover it has the same parity as
 * "the point is inside the cross-section", and the chip only needs that parity. So the cap needs
 * no triangulation and no tracing of loops, and it is right for an outline with holes too.
 *
 * Screen x and y are not clipped. sh4der_modbox.h does not clip them either, so a vertex that
 * lands far outside the screen is sent as it is, and the chip clips the triangle to its tiles.
 *
 * Camera inside a volume. A capped volume needs no extra triangle when the camera is inside it.
 * The clipped volume never contains the camera, because all of it lies at or beyond the plane,
 * so the count of faces in front of a surface starts from "outside" and the parity is right
 * for every pixel. The return value says so. Do not add the flip rectangle from
 * hacc_vclip_flip_tris to a capped volume: that inverts the result.
 *
 * Use:
 *   1. Move the volume's vertices into view space, and keep nine floats for each triangle.
 *   2. Call hacc_vclip_volume with a buffer of hacc_vclip_out_max(tri_count) triangles, or of
 *      the count the status tells you it needs.
 *   3. Inside pvr_list_begin(PVR_LIST_OP_MOD), call hacc_vclip_send with the two headers
 *      (see impulse.h). It sends the triangles through the store queues.
 *
 * Maths is SH4ZAM's (shz_), and the zero-area test is SH4DER-PVR's. Nothing is allocated.
 */

#ifndef HACC_HYBRID_VOLUME_CLIP_CAP_H
#define HACC_HYBRID_VOLUME_CLIP_CAP_H

#include <stdbool.h>
#include <stdint.h>
#include <sh4zam/shz_sh4zam.h>
#include <ksma_mesh.h>
#include <sh4der_guard.h>
#include "../core/impulse.h"

/* Floats in one triangle, view space or screen space: three corners of x, y and z. */
#define HACC_VCLIP_TRI_FLOATS       9u
/* Floats in one vertex. */
#define HACC_VCLIP_VERT_FLOATS      3u
/* Corners of a triangle. */
#define HACC_VCLIP_CORNERS          3u
/* Floats in one cut segment: its start, then its end. */
#define HACC_VCLIP_CUT_FLOATS       6u
/* Floats in the two pieces that one triangle can leave. */
#define HACC_VCLIP_PIECE_FLOATS     18u
/* Output triangles at most per input triangle: two pieces and one cap. */
#define HACC_VCLIP_OUT_PER_TRI      3u
/* The cap anchor lies this fraction of the cut's size outside its box, plus an absolute margin. */
#define HACC_VCLIP_CAP_MARGIN_REL   0.0625f
#define HACC_VCLIP_CAP_MARGIN_ABS   0.001f
/* Smallest determinant the camera-inside ray test accepts. */
#define HACC_VCLIP_RAY_EPS          1.0e-12f
/* Direction of the ray for the camera-inside test. It is tilted so that it misses edges. */
#define HACC_VCLIP_RAY_X            0.0137f
#define HACC_VCLIP_RAY_Y            -0.0091f
/* The flip rectangle sits at this fraction of the near depth, in front of every surface. */
#define HACC_VCLIP_FLIP_NEAR_FRAC   0.5f

/* What hacc_vclip_volume did. */
enum hacc_vclip_status {
    HACC_VCLIP_FRONT = 0,
    HACC_VCLIP_CUT,
    HACC_VCLIP_BEHIND,
    HACC_VCLIP_CAMERA_INSIDE,
    HACC_VCLIP_OUT_FULL
};

/*
 * The most output triangles for a volume of tri_count input triangles. A triangle that straddles
 * the plane gives at most two pieces and one cap.
 */
static inline uint32_t hacc_vclip_out_max(uint32_t tri_count) {
    return HACC_VCLIP_OUT_PER_TRI * tri_count;
}

/* True when a view-space point is at or beyond the near plane. */
static inline bool hacc_vclip_front_(const float *p, float near_z) {
    return p[2] >= near_z;
}

/* Fixed order of two view-space points: x first, then y, then z. */
static inline bool hacc_vclip_less_(const float *a, const float *b) {
    if (a[0] != b[0]) {
        return a[0] < b[0];
    }
    if (a[1] != b[1]) {
        return a[1] < b[1];
    }
    return a[2] < b[2];
}

/*
 * Where the edge p-q meets the near plane. The two ends are taken in a fixed order, so the two
 * triangles that share the edge compute the same bits and their outlines meet exactly. The
 * depth of the result is set to near_z exactly, so the point lies on the plane.
 */
static inline void hacc_vclip_cross_(const float *p, const float *q, float near_z, float *out) {
    const float *lo = p;
    const float *hi = q;
    shz_vec3_t from;
    shz_vec3_t to;
    shz_vec3_t hit;
    float t;

    if (hacc_vclip_less_(q, p)) {
        lo = q;
        hi = p;
    }
    from = shz_vec3_init(lo[0], lo[1], lo[2]);
    to = shz_vec3_init(hi[0], hi[1], hi[2]);
    t = shz_divf(near_z - from.z, to.z - from.z);
    hit = shz_vec3_add(from, shz_vec3_scale(shz_vec3_sub(to, from), t));
    out[0] = hit.x;
    out[1] = hit.y;
    out[2] = near_z;
}

/* Copy one point, three floats. */
static inline void hacc_vclip_put_pt_(float *dst, const float *p) {
    dst[0] = p[0];
    dst[1] = p[1];
    dst[2] = p[2];
}

/*
 * Clip one view-space triangle to the half-space at or beyond near_z. The corners are rotated
 * so that the corner in front, or the one outside, comes in a fixed place. A rotation keeps the
 * winding, so every piece keeps the triangle's orientation.
 *   t        the triangle, nine floats
 *   piece    receives the part in front: one triangle, or two, nine floats each
 *   cut      receives the cut segment, start then end, in the order of the piece it bounds
 *   has_cut  is set when the triangle straddles the plane
 * Returns the number of pieces, 0, 1 or 2. Cost: about 150 SH-4 cycles for a straddling
 * triangle (two cuts per crossing edge, plus copies), and about 30 for a triangle wholly in front.
 */
static inline uint32_t hacc_vclip_clip_tri_(const float *t,
                                            float near_z,
                                            float *piece,
                                            float *cut,
                                            bool *has_cut) {
    const float *c[HACC_VCLIP_CORNERS];
    bool in[HACC_VCLIP_CORNERS];
    uint32_t n_in = 0u;
    uint32_t k;
    uint32_t f = 0u;
    const float *a;
    const float *b;
    const float *d;

    for (k = 0u; k < HACC_VCLIP_CORNERS; k++) {
        c[k] = &t[k * HACC_VCLIP_VERT_FLOATS];
        in[k] = hacc_vclip_front_(c[k], near_z);
        n_in += in[k] ? 1u : 0u;
    }
    *has_cut = false;
    if (n_in == HACC_VCLIP_CORNERS) {
        for (k = 0u; k < HACC_VCLIP_TRI_FLOATS; k++) {
            piece[k] = t[k];
        }
        return 1u;
    }
    if (n_in == 0u) {
        return 0u;
    }
    *has_cut = true;
    if (n_in == 1u) {
        /* f is the corner in front. Piece (a, x, y); the cut runs from x to y. */
        for (k = 0u; k < HACC_VCLIP_CORNERS; k++) {
            if (in[k]) {
                f = k;
            }
        }
        a = c[f];
        b = c[(f + 1u) % HACC_VCLIP_CORNERS];
        d = c[(f + 2u) % HACC_VCLIP_CORNERS];
        hacc_vclip_cross_(a, b, near_z, &cut[0]);
        hacc_vclip_cross_(d, a, near_z, &cut[HACC_VCLIP_VERT_FLOATS]);
        hacc_vclip_put_pt_(&piece[0], a);
        hacc_vclip_put_pt_(&piece[HACC_VCLIP_VERT_FLOATS], &cut[0]);
        hacc_vclip_put_pt_(&piece[2u * HACC_VCLIP_VERT_FLOATS], &cut[HACC_VCLIP_VERT_FLOATS]);
        return 1u;
    }
    /* Two corners in front. f is the corner outside: the pieces are (a, b, x) and (a, x, y). */
    for (k = 0u; k < HACC_VCLIP_CORNERS; k++) {
        if (!in[k]) {
            f = k;
        }
    }
    a = c[(f + 1u) % HACC_VCLIP_CORNERS];
    b = c[(f + 2u) % HACC_VCLIP_CORNERS];
    d = c[f];
    hacc_vclip_cross_(b, d, near_z, &cut[0]);
    hacc_vclip_cross_(d, a, near_z, &cut[HACC_VCLIP_VERT_FLOATS]);
    hacc_vclip_put_pt_(&piece[0], a);
    hacc_vclip_put_pt_(&piece[HACC_VCLIP_VERT_FLOATS], b);
    hacc_vclip_put_pt_(&piece[2u * HACC_VCLIP_VERT_FLOATS], &cut[0]);
    hacc_vclip_put_pt_(&piece[HACC_VCLIP_TRI_FLOATS], a);
    hacc_vclip_put_pt_(&piece[HACC_VCLIP_TRI_FLOATS + HACC_VCLIP_VERT_FLOATS], &cut[0]);
    hacc_vclip_put_pt_(&piece[HACC_VCLIP_TRI_FLOATS + 2u * HACC_VCLIP_VERT_FLOATS],
                       &cut[HACC_VCLIP_VERT_FLOATS]);
    return 2u;
}

/*
 * Project one view-space point to the screen: x and y in pixels, and the depth the chip
 * compares, zs / z. Cost: one reciprocal and four multiplies and adds.
 */
static inline void hacc_vclip_project_pt_(const ksma_mesh_view_t *view,
                                          const float *p,
                                          float *s) {
    const float inv_z = shz_invf(p[2]);

    s[0] = shz_fmaf(view->sx * p[0], inv_z, view->cx);
    s[1] = shz_fmaf(-view->sy * p[1], inv_z, view->cy);
    s[2] = view->zs * inv_z;
}

/* Project a view-space triangle to a screen-space triangle, nine floats each. */
static inline void hacc_vclip_project_tri_(const ksma_mesh_view_t *view,
                                           const float *t,
                                           float *s) {
    uint32_t k;

    for (k = 0u; k < HACC_VCLIP_CORNERS; k++) {
        hacc_vclip_project_pt_(view, &t[k * HACC_VCLIP_VERT_FLOATS],
                               &s[k * HACC_VCLIP_VERT_FLOATS]);
    }
}

/*
 * 1 when the view-space triangle has screen area. The SH4DER-PVR test drops a triangle the chip
 * would draw as a line. It judges only points at or beyond the near plane, which all of ours are.
 */
static inline bool hacc_vclip_has_area_(const float *t, float near_z) {
    return sh4der_tri_area_ok(&t[0], &t[3], &t[6], near_z, SH4DER_GUARD_MIN_AREA2) != 0;
}

/*
 * 1 when a ray from the origin along (RAY_X, RAY_Y, 1) hits the triangle in front of the camera.
 * Möller-Trumbore, with the origin as the start of the ray.
 */
static inline bool hacc_vclip_ray_hits_(const float *t) {
    const shz_vec3_t dir = shz_vec3_init(HACC_VCLIP_RAY_X, HACC_VCLIP_RAY_Y, 1.0f);
    const shz_vec3_t a = shz_vec3_init(t[0], t[1], t[2]);
    const shz_vec3_t b = shz_vec3_init(t[3], t[4], t[5]);
    const shz_vec3_t c = shz_vec3_init(t[6], t[7], t[8]);
    const shz_vec3_t e1 = shz_vec3_sub(b, a);
    const shz_vec3_t e2 = shz_vec3_sub(c, a);
    const shz_vec3_t pv = shz_vec3_cross(dir, e2);
    const float det = shz_vec3_dot(e1, pv);
    shz_vec3_t tv;
    shz_vec3_t qv;
    float inv_det;
    float u;
    float v;

    if (shz_fabsf(det) < HACC_VCLIP_RAY_EPS) {
        return false;
    }
    inv_det = shz_invf(det);
    tv = shz_vec3_neg(a);
    u = shz_vec3_dot(tv, pv) * inv_det;
    if (u < 0.0f || u > 1.0f) {
        return false;
    }
    qv = shz_vec3_cross(tv, e1);
    v = shz_vec3_dot(dir, qv) * inv_det;
    if (v < 0.0f || u + v > 1.0f) {
        return false;
    }
    return shz_vec3_dot(e2, qv) * inv_det > 0.0f;
}

/*
 * 1 when the camera (the origin) is inside the closed volume. A ray from a point inside a
 * closed surface crosses it an odd number of times, and a ray from outside an even number.
 * Only called for a volume with vertices on both sides of the plane.
 */
static inline bool hacc_vclip_origin_inside_(const float *tris, uint32_t tri_count) {
    uint32_t i;
    uint32_t hits = 0u;

    for (i = 0u; i < tri_count; i++) {
        if (hacc_vclip_ray_hits_(&tris[i * HACC_VCLIP_TRI_FLOATS])) {
            hits++;
        }
    }
    return (hits & 1u) != 0u;
}

/* Grow the cut's box (x and y only) so it holds the point p. */
static inline void hacc_vclip_grow_box_(float *lo, float *hi, const float *p) {
    if (p[0] < lo[0]) {
        lo[0] = p[0];
    }
    if (p[1] < lo[1]) {
        lo[1] = p[1];
    }
    if (p[0] > hi[0]) {
        hi[0] = p[0];
    }
    if (p[1] > hi[1]) {
        hi[1] = p[1];
    }
}

/*
 * Pass 1 over the volume: classify every triangle and count the output. It also finds the box of
 * the cut points, which the cap anchor needs. Returns the number of output triangles before the
 * zero-area test, and sets the flags and the box.
 */
static inline uint32_t hacc_vclip_survey_(const float *tris,
                                          uint32_t tri_count,
                                          float near_z,
                                          bool *any_front,
                                          bool *any_behind,
                                          float *cut_lo,
                                          float *cut_hi,
                                          bool *any_cut) {
    uint32_t i;
    uint32_t need = 0u;
    float piece[HACC_VCLIP_PIECE_FLOATS];
    float cut[HACC_VCLIP_CUT_FLOATS];
    bool has_cut;

    *any_front = false;
    *any_behind = false;
    *any_cut = false;
    for (i = 0u; i < tri_count; i++) {
        const float *t = &tris[i * HACC_VCLIP_TRI_FLOATS];
        uint32_t k;

        for (k = 0u; k < HACC_VCLIP_CORNERS; k++) {
            if (hacc_vclip_front_(&t[k * HACC_VCLIP_VERT_FLOATS], near_z)) {
                *any_front = true;
            } else {
                *any_behind = true;
            }
        }
        need += hacc_vclip_clip_tri_(t, near_z, piece, cut, &has_cut);
        if (has_cut) {
            need++;
            if (!*any_cut) {
                *any_cut = true;
                hacc_vclip_put_pt_(cut_lo, &cut[0]);
                hacc_vclip_put_pt_(cut_hi, &cut[0]);
            }
            hacc_vclip_grow_box_(cut_lo, cut_hi, &cut[0]);
            hacc_vclip_grow_box_(cut_lo, cut_hi, &cut[HACC_VCLIP_VERT_FLOATS]);
        }
    }
    return need;
}

/*
 * Pass 2: write the output. Each piece is projected, then each cut gets its fan triangle
 * (anchor, q, p). A triangle with no screen area is dropped. Returns the number written.
 */
static inline uint32_t hacc_vclip_emit_(const ksma_mesh_view_t *view,
                                        const float *tris,
                                        uint32_t tri_count,
                                        const float *anchor,
                                        float *out) {
    const float near_z = view->clip.near_z;
    uint32_t i;
    uint32_t count = 0u;
    float piece[HACC_VCLIP_PIECE_FLOATS];
    float cut[HACC_VCLIP_CUT_FLOATS];
    float tri[HACC_VCLIP_TRI_FLOATS];
    bool has_cut;

    for (i = 0u; i < tri_count; i++) {
        const uint32_t pieces =
            hacc_vclip_clip_tri_(&tris[i * HACC_VCLIP_TRI_FLOATS], near_z, piece, cut, &has_cut);
        uint32_t j;

        for (j = 0u; j < pieces; j++) {
            const float *p = &piece[j * HACC_VCLIP_TRI_FLOATS];

            if (hacc_vclip_has_area_(p, near_z)) {
                hacc_vclip_project_tri_(view, p, &out[count * HACC_VCLIP_TRI_FLOATS]);
                count++;
            }
        }
        if (has_cut) {
            /* The fan triangle (anchor, q, p) runs opposite to the cut p -> q. */
            hacc_vclip_put_pt_(&tri[0], anchor);
            hacc_vclip_put_pt_(&tri[HACC_VCLIP_VERT_FLOATS], &cut[HACC_VCLIP_VERT_FLOATS]);
            hacc_vclip_put_pt_(&tri[2u * HACC_VCLIP_VERT_FLOATS], &cut[0]);
            if (hacc_vclip_has_area_(tri, near_z)) {
                hacc_vclip_project_tri_(view, tri, &out[count * HACC_VCLIP_TRI_FLOATS]);
                count++;
            }
        }
    }
    return count;
}

/*
 * Clip one volume to the near plane, cap it and project it to the screen.
 *   view       the camera; its clip.near_z is the plane, and sx, sy, cx, cy, zs give the
 *              projection (see the header's notes)
 *   tris       the volume in view space, nine floats a triangle, closed
 *   tri_count  the triangles of tris
 *   out        receives the screen-space triangles, nine floats each: x, y, depth per corner
 *   out_cap    the number of triangles out can hold
 *   out_count  receives the number written. When out_cap is too small it receives the number
 *              needed (at most hacc_vclip_out_max(tri_count)), and nothing is written.
 * Returns:
 *   HACC_VCLIP_FRONT          all of it is in front: out holds the volume, no cap
 *   HACC_VCLIP_CUT            clipped and capped; out holds the result
 *   HACC_VCLIP_BEHIND         nothing in front of the plane (or no triangles): out is empty
 *   HACC_VCLIP_CAMERA_INSIDE  clipped and capped, and the camera is inside the volume; out is
 *                             the result, and it needs nothing more (see the header's notes)
 *   HACC_VCLIP_OUT_FULL       out_cap is too small; out_count holds the number needed
 * Cost (estimate, not measured): about 150 SH-4 cycles for a triangle that straddles the plane,
 * about 30 for one in front, and about 60 for each output triangle to project. A cut volume
 * that is also tested for the camera adds about 40 cycles for each input triangle.
 */
static inline enum hacc_vclip_status hacc_vclip_volume(const ksma_mesh_view_t *view,
                                                       const float *tris,
                                                       uint32_t tri_count,
                                                       float *out,
                                                       uint32_t out_cap,
                                                       uint32_t *out_count) {
    const float near_z = view->clip.near_z;
    float cut_lo[HACC_VCLIP_VERT_FLOATS];
    float cut_hi[HACC_VCLIP_VERT_FLOATS];
    float anchor[HACC_VCLIP_VERT_FLOATS];
    float margin;
    float extent;
    bool any_front;
    bool any_behind;
    bool any_cut;
    uint32_t need;
    enum hacc_vclip_status status;

    *out_count = 0u;
    cut_lo[0] = 0.0f;
    cut_lo[1] = 0.0f;
    cut_lo[2] = 0.0f;
    cut_hi[0] = 0.0f;
    cut_hi[1] = 0.0f;
    cut_hi[2] = 0.0f;
    need = hacc_vclip_survey_(tris, tri_count, near_z, &any_front, &any_behind, cut_lo, cut_hi,
                              &any_cut);
    if (!any_front) {
        return HACC_VCLIP_BEHIND;
    }
    if (need > out_cap) {
        *out_count = need;
        return HACC_VCLIP_OUT_FULL;
    }
    if (!any_behind) {
        status = HACC_VCLIP_FRONT;
    } else if (hacc_vclip_origin_inside_(tris, tri_count)) {
        status = HACC_VCLIP_CAMERA_INSIDE;
    } else {
        status = HACC_VCLIP_CUT;
    }
    extent = shz_fmaxf(cut_hi[0] - cut_lo[0], cut_hi[1] - cut_lo[1]);
    margin = shz_fmaf(HACC_VCLIP_CAP_MARGIN_REL, extent, HACC_VCLIP_CAP_MARGIN_ABS);
    anchor[0] = cut_lo[0] - margin;
    anchor[1] = cut_lo[1] - margin;
    anchor[2] = near_z;
    *out_count = hacc_vclip_emit_(view, tris, tri_count, anchor, out);
    return status;
}

/*
 * Two triangles that cover the whole screen, `width` by `height` pixels, at a depth in front of
 * every surface. They are a "flip": one more face in front of every pixel, which toggles the
 * parity. Use them only for a volume that was sent without hacc_vclip_volume while the camera
 * is inside it. Do not add them to a volume that hacc_vclip_volume clipped (see the notes).
 * out receives 18 floats, two triangles of nine. The depth is above zs / near, so the rectangle
 * is nearer than any point at or beyond the plane.
 */
static inline void hacc_vclip_flip_tris(const ksma_mesh_view_t *view,
                                        float width,
                                        float height,
                                        float *out) {
    const float depth = view->zs * shz_invf(view->clip.near_z * HACC_VCLIP_FLIP_NEAR_FRAC);
    const float corners[4][2] = { { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f } };
    const uint32_t order[6] = { 0u, 1u, 2u, 0u, 2u, 3u };
    uint32_t i;

    for (i = 0u; i < 6u; i++) {
        const float *uv = corners[order[i]];

        out[i * HACC_VCLIP_VERT_FLOATS + 0u] = uv[0] * width;
        out[i * HACC_VCLIP_VERT_FLOATS + 1u] = uv[1] * height;
        out[i * HACC_VCLIP_VERT_FLOATS + 2u] = depth;
    }
}

#ifdef _arch_dreamcast
/*
 * Send the screen-space triangles of hacc_vclip_volume through the store queues, with the
 * headers. Call inside pvr_list_begin(PVR_LIST_OP_MOD) and pvr_list_finish(). See
 * hacc_modvol_submit_tris in impulse.h for the header rule and the cost.
 */
static inline void hacc_vclip_send(const pvr_mod_hdr_t *mh_other,
                                   const pvr_mod_hdr_t *mh_last,
                                   const float *screen_tris,
                                   uint32_t count) {
    hacc_modvol_submit_tris(mh_other, mh_last, screen_tris, count);
}
#endif

#endif
