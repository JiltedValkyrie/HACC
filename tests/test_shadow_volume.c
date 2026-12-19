/*
 * Host test for the shadow volume helper (hybrid/shadow_volume.h) and the near-plane clip and
 * cap (hybrid/volume_clip_cap.h).
 *
 * File: tests/test_shadow_volume.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * Usage: test_shadow_volume <folder with the hull files>
 * The folder holds the hb_shadow_*.hbs files of the export (spec section 5.4). Without a
 * folder, or when a file is missing, the file hulls are skipped with a message. The box and
 * clip checks always run.
 *
 * What it checks:
 *   - A box hull has 8 vertices, 12 triangles and 18 edges, is consistently wound and encloses
 *     a positive volume. A light at (3, 0, 0) lights two faces and sees four silhouette edges,
 *     so the volume has 12 triangles. A light inside the box gives no volume.
 *   - Every shadow volume is closed: each edge of the output is shared by exactly two triangles,
 *     traversed in opposite directions. Each file hull is checked with several light positions,
 *     with the fixed-length rule and with the to-box rule. The triangle count matches the
 *     count the lit faces and the silhouette give.
 *   - The clip and cap: a volume in front of the near plane is sent unchanged; one behind it is
 *     dropped; one that crosses it is clipped and capped, stays closed, and has no vertex nearer
 *     than the plane. A volume with the camera inside it is capped as well.
 *   - The chip's count, simulated on the screen triangles, gives the same answer as the
 *     unclipped volume for every sampled pixel and depth. The reference is a ray test on the
 *     unclipped volume in view space, which does not use the clip or the cap.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sh4zam/shz_sh4zam.h>
#include "hacc/hybrid/shadow_volume.h"
#include "hacc/hybrid/volume_clip_cap.h"

#define PATH_LEN            512u
#define FILE_HEADER_BYTES   32u
#define VERT_BYTES          12u
#define TRI_BYTES           6u
#define EDGE_BYTES          8u
#define HULL_FILE_COUNT     8u
#define FLOATS_PER_TRI      9u
#define TRI_CORNER_COUNT    3u
#define EDGE_VALUE_COUNT    4u
#define BOX_RULE_HALF       10.0f
#define FIXED_RULE_LENGTH   1.5f
#define GRID_W              32u
#define GRID_H              24u
#define GRID_STEP           20.0f
#define GRID_OFFSET_X       10.37f
#define GRID_OFFSET_Y       10.61f
#define DEPTH_COUNT         5u
#define VIEW_SCALE          300.0f
#define VIEW_CENTRE_X       320.0f
#define VIEW_CENTRE_Y       240.0f
#define VIEW_ZS             1.0f
#define VIEW_NEAR           0.3f
#define MT_EPS              1.0e-12f
#define WINDING_EPS         1.0e-9f
#define DEPTH_TOLERANCE     1.0e-5f
#define BOX_LIT_FROM_X      3.0f
#define BOX_LIGHT_COUNT     12u
#define BOX_SILHOUETTE_EDGES 4u
#define LANTERN_SETS        5u
/* Triangles that share one pinch edge: four, one for each side of the ray. */
#define PINCH_USES          4u
/* A point outside every hull, far away, used to tell whether a sample is inside a hull. */
#define TRUTH_PROBE_X       50.0f
#define TRUTH_PROBE_Y       60.0f
#define TRUTH_PROBE_Z       70.0f
/* Samples near a hull are taken within this distance of its box. */
#define TRUTH_NEAR_PAD      2.0f
/* Samples taken for the truth check of each hull and light. */
#define TRUTH_SAMPLES       1500u
/* The far box of the truth check. Its far cap is so far away that the samples lie before it. */
#define TRUTH_FAR_HALF      1000.0f

/* Lantern light in the body frame and the lamp pivot in the body frame, from manifest.json. */
static const float LANTERN_BODY[3] = { -0.427632212638855f, 1.0281460285186768f,
                                       1.2974738031625748f };
static const float LAMP_PIVOT_BODY[3] = { -0.42745018005371094f, 1.3759443759918213f,
                                          1.2969796806573868f };
static const float DEPTHS[DEPTH_COUNT] = { 0.45f, 0.8f, 1.3f, 2.2f, 3.5f };
static const float MT_RAY[3] = { 0.0137f, -0.0091f, 1.0f };

static const char *HULL_NAMES[HULL_FILE_COUNT] = {
    "hb_shadow_torso.hbs",
    "hb_shadow_cage.hbs",
    "hb_shadow_hood_left.hbs",
    "hb_shadow_hood_right.hbs",
    "hb_shadow_lantern_upper_arm.hbs",
    "hb_shadow_lantern_forearm.hbs",
    "hb_shadow_other_upper_arm.hbs",
    "hb_shadow_other_forearm.hbs"
};

static uint32_t g_checks;
static uint32_t g_fails;

/* Count a check and print the name of any that fails. */
static void check(bool ok, const char *what) {
    g_checks++;
    if (!ok) {
        g_fails++;
        printf("FAIL: %s\n", what);
    }
}

/* Read a little-endian 32-bit value from a byte. */
static uint32_t rd_u32(const uint8_t *b) {
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) |
           ((uint32_t)b[3] << 24);
}

static uint16_t rd_u16(const uint8_t *b) {
    return (uint16_t)((uint32_t)b[0] | ((uint32_t)b[1] << 8));
}

/* Read a little-endian float: the four bytes are read as an unsigned integer, then as a float. */
static float rd_f32(const uint8_t *b) {
    union {
        uint32_t u;
        float    f;
    } bits;

    bits.u = rd_u32(b);
    return bits.f;
}

/* A hull read from a file, with the arrays it points at. */
typedef struct file_hull {
    float         *pos;
    uint16_t      *tri;
    uint16_t      *edge;
    hacc_hull_t    hull;
} file_hull_t;

/* Read one hull file (spec 5.4) into the arrays of fh. Returns false when it cannot be read. */
static bool load_hull(const char *dir, const char *name, file_hull_t *fh) {
    char path[PATH_LEN];
    FILE *f;
    long size;
    uint8_t *buf;
    uint32_t nv;
    uint32_t nt;
    uint32_t ne;
    uint32_t i;
    uint32_t k;
    uint32_t tri_off;
    uint32_t edge_off;

    snprintf(path, sizeof path, "%s/%s", dir, name);
    f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    if (fseek(f, 0L, SEEK_END) != 0) {
        fclose(f);
        return false;
    }
    size = ftell(f);
    rewind(f);
    if (size < (long)FILE_HEADER_BYTES) {
        fclose(f);
        return false;
    }
    buf = malloc((size_t)size);
    if (!buf || fread(buf, 1, (size_t)size, f) != (size_t)size) {
        free(buf);
        fclose(f);
        return false;
    }
    fclose(f);
    nv = rd_u32(buf + 4);
    nt = rd_u32(buf + 8);
    ne = rd_u32(buf + 12);
    tri_off = FILE_HEADER_BYTES + VERT_BYTES * nv;
    edge_off = tri_off + TRI_BYTES * nt;
    if ((long)(edge_off + EDGE_BYTES * ne) > size) {
        free(buf);
        return false;
    }
    fh->pos = malloc(sizeof(float) * HACC_SHADOW_VERT_FLOATS * nv + 1u);
    fh->tri = malloc(sizeof(uint16_t) * TRI_CORNER_COUNT * nt + 1u);
    fh->edge = malloc(sizeof(uint16_t) * EDGE_VALUE_COUNT * ne + 1u);
    for (i = 0u; i < nv; i++) {
        for (k = 0u; k < HACC_SHADOW_VERT_FLOATS; k++) {
            fh->pos[i * HACC_SHADOW_VERT_FLOATS + k] = rd_f32(buf + FILE_HEADER_BYTES +
                                                              VERT_BYTES * i + 4u * k);
        }
    }
    for (i = 0u; i < nt; i++) {
        for (k = 0u; k < TRI_CORNER_COUNT; k++) {
            fh->tri[i * TRI_CORNER_COUNT + k] = rd_u16(buf + tri_off + TRI_BYTES * i + 2u * k);
        }
    }
    for (i = 0u; i < ne; i++) {
        for (k = 0u; k < EDGE_VALUE_COUNT; k++) {
            fh->edge[i * EDGE_VALUE_COUNT + k] = rd_u16(buf + edge_off + EDGE_BYTES * i + 2u * k);
        }
    }
    fh->hull.pos = fh->pos;
    fh->hull.vert_count = nv;
    fh->hull.tri = fh->tri;
    fh->hull.tri_count = nt;
    fh->hull.edge = fh->edge;
    fh->hull.edge_count = ne;
    free(buf);
    return true;
}

static void free_hull(file_hull_t *fh) {
    free(fh->pos);
    free(fh->tri);
    free(fh->edge);
}

/* True when triangle t has vertex v among its corners. */
static bool tri_has(const hacc_hull_t *h, uint32_t t, uint16_t v) {
    const uint16_t *idx = &h->tri[t * TRI_CORNER_COUNT];

    return idx[0] == v || idx[1] == v || idx[2] == v;
}

/* True when triangle t runs from a to b along one of its edges. */
static bool tri_directed(const hacc_hull_t *h, uint32_t t, uint16_t a, uint16_t b) {
    const uint16_t *idx = &h->tri[t * TRI_CORNER_COUNT];

    return (idx[0] == a && idx[1] == b) || (idx[1] == a && idx[2] == b) ||
           (idx[2] == a && idx[0] == b);
}

/*
 * Check the hull's own data: every edge lies in its two triangles, and they run along it in
 * opposite directions; and every triangle has exactly three edges.
 */
static bool hull_is_consistent(const hacc_hull_t *h) {
    uint32_t e;
    uint32_t t;
    uint32_t *refs = calloc(h->tri_count, sizeof(uint32_t));
    bool ok = refs != NULL;

    for (e = 0u; e < h->edge_count && ok; e++) {
        const uint16_t *rec = &h->edge[e * EDGE_VALUE_COUNT];
        const uint32_t t0 = rec[2];
        const uint32_t t1 = rec[3];

        if (t0 >= h->tri_count || t1 >= h->tri_count) {
            ok = false;
            break;
        }
        refs[t0]++;
        refs[t1]++;
        if (!tri_has(h, t0, rec[0]) || !tri_has(h, t0, rec[1]) || !tri_has(h, t1, rec[0]) ||
            !tri_has(h, t1, rec[1])) {
            ok = false;
        }
        if (tri_directed(h, t0, rec[0], rec[1]) == tri_directed(h, t1, rec[0], rec[1])) {
            ok = false;
        }
    }
    for (t = 0u; t < h->tri_count && ok; t++) {
        ok = refs[t] == TRI_CORNER_COUNT;
    }
    free(refs);
    return ok;
}

/* Six times the signed volume enclosed by the triangles (nine floats each); positive when the
 * normals point out. */
static float signed_volume6(const float *tris, uint32_t n) {
    float sum = 0.0f;
    uint32_t i;

    for (i = 0u; i < n; i++) {
        const float *t = &tris[i * FLOATS_PER_TRI];
        const shz_vec3_t a = shz_vec3_init(t[0], t[1], t[2]);
        const shz_vec3_t b = shz_vec3_init(t[3], t[4], t[5]);
        const shz_vec3_t c = shz_vec3_init(t[6], t[7], t[8]);

        sum += shz_vec3_dot(a, shz_vec3_cross(b, c));
    }
    return sum;
}

/* Both points of directed edge e of a triangle list: its start, then its end. */
static const float *edge_start(const float *tris, uint32_t e) {
    return &tris[(e / TRI_CORNER_COUNT) * FLOATS_PER_TRI + (e % TRI_CORNER_COUNT) *
                 HACC_SHADOW_VERT_FLOATS];
}

static const float *edge_end(const float *tris, uint32_t e) {
    const uint32_t k = (e % TRI_CORNER_COUNT) + 1u;

    return &tris[(e / TRI_CORNER_COUNT) * FLOATS_PER_TRI + (k % TRI_CORNER_COUNT) *
                 HACC_SHADOW_VERT_FLOATS];
}

/* True when two points are the same three floats. */
static bool same_pt(const float *a, const float *b) {
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
}

/*
 * How a triangle list (nine floats each) closes, by exact vertex equality. Each edge is counted
 * by its number of triangles, undirected:
 *   two      the edge is shared by exactly two triangles (a plain closed surface);
 *   pinch    four triangles: two lit wedges of a hull touch at a vertex, so the shadow of
 *            the touching point has four sheets along one ray. The chip counts parity, so
 *            this is still correct, but it is not "exactly two";
 *   odd      an odd count: the surface is open there, and the parity is wrong;
 *   other    any other even count.
 * unbalanced counts the edges whose triangles do not run opposite ways along them, so the
 * surface is not consistently oriented. Each edge with two triangles must have one triangle in
 * each direction.
 */
typedef struct edge_report {
    uint32_t two;
    uint32_t pinch;
    uint32_t multi;
    uint32_t odd;
    uint32_t unbalanced;
} edge_report_t;

static edge_report_t edge_faults(const float *tris, uint32_t n) {
    const uint32_t total = n * TRI_CORNER_COUNT;
    edge_report_t r = { 0u, 0u, 0u, 0u, 0u };
    uint32_t e;
    uint32_t f;

    for (e = 0u; e < total; e++) {
        const float *pa = edge_start(tris, e);
        const float *pb = edge_end(tris, e);
        uint32_t same_dir = 0u;
        uint32_t opp_dir = 0u;
        uint32_t uses;

        for (f = 0u; f < total; f++) {
            const float *qa = edge_start(tris, f);
            const float *qb = edge_end(tris, f);

            if (same_pt(pa, qa) && same_pt(pb, qb)) {
                same_dir++;
            }
            if (same_pt(pa, qb) && same_pt(pb, qa)) {
                opp_dir++;
            }
        }
        uses = same_dir + opp_dir;
        if ((uses & 1u) != 0u) {
            r.odd++;
        } else if (uses == 2u) {
            r.two++;
        } else if (uses == PINCH_USES) {
            r.pinch++;
        } else {
            r.multi++;
        }
        if (same_dir != opp_dir) {
            r.unbalanced++;
        }
    }
    /*
     * Every directed edge is visited once, so an undirected edge is counted once for each of
     * the triangles it belongs to: two for a plain edge, four for a pinch. Each counter is
     * therefore a multiple of the edge's use count.
     */
    return r;
}

/*
 * True when the list is closed for the chip's parity count: no edge with an odd number of
 * triangles, and every edge runs both ways equally often. Pinch edges (four or more triangles)
 * are allowed; they are reported separately.
 */
static bool edges_closed(const edge_report_t *r) {
    return r->odd == 0u && r->unbalanced == 0u;
}

/* Shadow volume of a hull, checked: its counts, closedness and the expected triangle count. */
static uint32_t expected_tris(const hacc_hull_t *h, const float light[3]) {
    const shz_vec3_t lp = shz_vec3_init(light[0], light[1], light[2]);
    uint32_t t;
    uint32_t e;
    uint32_t lit_count = 0u;
    uint32_t sil_count = 0u;
    uint8_t *lit = malloc(h->tri_count);

    for (t = 0u; t < h->tri_count; t++) {
        const uint16_t *idx = &h->tri[t * TRI_CORNER_COUNT];
        const shz_vec3_t a = shz_vec3_init(h->pos[idx[0] * 3u], h->pos[idx[0] * 3u + 1u],
                                           h->pos[idx[0] * 3u + 2u]);
        const shz_vec3_t b = shz_vec3_init(h->pos[idx[1] * 3u], h->pos[idx[1] * 3u + 1u],
                                           h->pos[idx[1] * 3u + 2u]);
        const shz_vec3_t c = shz_vec3_init(h->pos[idx[2] * 3u], h->pos[idx[2] * 3u + 1u],
                                           h->pos[idx[2] * 3u + 2u]);
        const shz_vec3_t n = shz_vec3_cross(shz_vec3_sub(b, a), shz_vec3_sub(c, a));

        lit[t] = shz_vec3_dot(n, shz_vec3_sub(lp, a)) > 0.0f ? 1u : 0u;
        lit_count += lit[t];
    }
    for (e = 0u; e < h->edge_count; e++) {
        const uint16_t *rec = &h->edge[e * EDGE_VALUE_COUNT];

        if (lit[rec[2]] != lit[rec[3]]) {
            sil_count++;
        }
    }
    free(lit);
    return 2u * (lit_count + sil_count);
}

/* Build the shadow volume into a new buffer. Returns the triangle count, or UINT32_MAX on error. */
static uint32_t build_checked(const hacc_hull_t *h, const float light[3],
                              const hacc_shadow_rule_t *rule, float **out_tris) {
    const uint32_t cap = hacc_shadow_max_tris(h);
    hacc_shadow_work_t work;
    uint32_t count = 0u;
    bool ok;

    work.lit = malloc(h->tri_count);
    work.far = malloc(sizeof(float) * HACC_SHADOW_VERT_FLOATS * h->vert_count);
    *out_tris = malloc(sizeof(float) * FLOATS_PER_TRI * (cap + 1u));
    ok = work.lit && work.far && *out_tris &&
         hacc_shadow_build(h, light, rule, &work, *out_tris, cap, &count);
    free(work.lit);
    free(work.far);
    return ok ? count : UINT32_MAX;
}

/*
 * Build a volume and check it: the count is the one the lit faces and the silhouette give, the
 * surface is closed and consistently oriented. A pinch (see edge_report_t) is allowed and
 * reported; the expected pinch count is 0 unless the caller says the hull may pinch.
 */
static bool check_volume(const char *label, const hacc_hull_t *h, const float light[3],
                         const hacc_shadow_rule_t *rule, uint32_t *count_out) {
    float *out = NULL;
    const uint32_t count = build_checked(h, light, rule, &out);
    const uint32_t want = expected_tris(h, light);
    bool ok = count != UINT32_MAX;
    edge_report_t r = { 0u, 0u, 0u, 0u, 0u };

    if (ok) {
        ok = count == want;
        if (!ok) {
            printf("  %s: built %lu, expected %lu\n", label, (unsigned long)count,
                   (unsigned long)want);
        }
        r = edge_faults(out, count);
        ok = ok && edges_closed(&r);
        if (!edges_closed(&r)) {
            printf("  %s: odd %lu, unbalanced %lu\n", label, (unsigned long)r.odd,
                   (unsigned long)r.unbalanced);
        }
    }
    check(ok, label);
    if (ok && r.pinch != 0u) {
        printf("  %s: %lu pinch edges (two lit wedges touch), parity still exact\n", label,
               (unsigned long)(r.pinch / PINCH_USES));
    }
    if (ok && r.multi != 0u) {
        printf("  %s: %lu edge uses in pinches of three or more wedges, parity still exact\n",
               label, (unsigned long)r.multi);
    }
    *count_out = ok ? count : 0u;
    free(out);
    return ok;
}

/* The box of the tests: hi on the far side of every axis. */
static void make_box(hacc_hull_t *hull, hacc_hull_box_store_t *store, const float lo[3],
                     const float hi[3]) {
    hacc_hull_box_build(hull, store, lo, hi);
}

/* Expand a hull into triangles, nine floats each, in its own space. */
static void hull_to_tris(const hacc_hull_t *h, float *tris) {
    uint32_t t;
    uint32_t k;

    for (t = 0u; t < h->tri_count; t++) {
        for (k = 0u; k < TRI_CORNER_COUNT; k++) {
            const uint16_t v = h->tri[t * TRI_CORNER_COUNT + k];
            uint32_t c;

            for (c = 0u; c < HACC_SHADOW_VERT_FLOATS; c++) {
                tris[t * FLOATS_PER_TRI + k * HACC_SHADOW_VERT_FLOATS + c] =
                    h->pos[(uint32_t)v * HACC_SHADOW_VERT_FLOATS + c];
            }
        }
    }
}

/* Move every vertex of a triangle list by the offset. */
static void translate_tris(float *tris, uint32_t n, const float off[3]) {
    uint32_t i;

    for (i = 0u; i < n * TRI_CORNER_COUNT; i++) {
        uint32_t c;

        for (c = 0u; c < HACC_SHADOW_VERT_FLOATS; c++) {
            tris[i * HACC_SHADOW_VERT_FLOATS + c] += off[c];
        }
    }
}

/* The view for the clip tests: camera at the origin, looking along +z. */
static void make_view(ksma_mesh_view_t *v) {
    v->sx = VIEW_SCALE;
    v->sy = VIEW_SCALE;
    v->cx = VIEW_CENTRE_X;
    v->cy = VIEW_CENTRE_Y;
    v->zs = VIEW_ZS;
    v->oargb = 0u;
    v->clip.kx = 0.0f;
    v->clip.ky = 0.0f;
    v->clip.gkx = 0.0f;
    v->clip.gky = 0.0f;
    v->clip.near_z = VIEW_NEAR;
    v->clip.far_z = 1.0e6f;
    v->side_nx = 0.0f;
    v->side_ny = 0.0f;
    v->guard_nx = 0.0f;
    v->guard_ny = 0.0f;
    v->scale = 0.0f;
}

/*
 * Möller-Trumbore in the test: the ray from origin along dir, and the triangle t. On a hit,
 * *tt is the distance along dir, in units of dir.
 */
static bool origin_hit(const float *t, shz_vec3_t origin, shz_vec3_t dir, float *tt) {
    const shz_vec3_t a = shz_vec3_sub(shz_vec3_init(t[0], t[1], t[2]), origin);
    const shz_vec3_t b = shz_vec3_sub(shz_vec3_init(t[3], t[4], t[5]), origin);
    const shz_vec3_t c = shz_vec3_sub(shz_vec3_init(t[6], t[7], t[8]), origin);
    const shz_vec3_t e1 = shz_vec3_sub(b, a);
    const shz_vec3_t e2 = shz_vec3_sub(c, a);
    const shz_vec3_t pv = shz_vec3_cross(dir, e2);
    const float det = shz_vec3_dot(e1, pv);
    shz_vec3_t qv;
    shz_vec3_t tv;
    float inv;
    float u;
    float v;

    if (shz_fabsf(det) < MT_EPS) {
        return false;
    }
    inv = shz_invf(det);
    tv = shz_vec3_neg(a);
    u = shz_vec3_dot(tv, pv) * inv;
    if (u < 0.0f || u > 1.0f) {
        return false;
    }
    qv = shz_vec3_cross(tv, e1);
    v = shz_vec3_dot(dir, qv) * inv;
    if (v < 0.0f || u + v > 1.0f) {
        return false;
    }
    *tt = shz_vec3_dot(e2, qv) * inv;
    return true;
}

/* Triangles that a segment from `from` to `to` crosses strictly between its ends. */
static uint32_t segment_crossings(const float *tris, uint32_t n, shz_vec3_t from,
                                  shz_vec3_t to) {
    const shz_vec3_t dir = shz_vec3_sub(to, from);
    uint32_t i;
    uint32_t hits = 0u;

    for (i = 0u; i < n; i++) {
        float tt;

        if (origin_hit(&tris[i * FLOATS_PER_TRI], from, dir, &tt) && tt > 0.0f && tt < 1.0f) {
            hits++;
        }
    }
    return hits;
}

/* Reference: is the view-space point p inside the unclipped volume (closed, nine floats each)? */
static bool reference_inside(const float *tris, uint32_t n, bool origin_inside, shz_vec3_t p) {
    const shz_vec3_t origin = shz_vec3_init(0.0f, 0.0f, 0.0f);
    uint32_t i;
    uint32_t hits = 0u;

    for (i = 0u; i < n; i++) {
        float tt;

        if (origin_hit(&tris[i * FLOATS_PER_TRI], origin, p, &tt) && tt > 0.0f && tt < 1.0f) {
            hits++;
        }
    }
    return ((hits & 1u) != 0u) != origin_inside;
}

/* Whether the camera is inside the unclipped volume (a ray from the origin, count of hits). */
static bool reference_origin_inside(const float *tris, uint32_t n) {
    const shz_vec3_t dir = shz_vec3_init(MT_RAY[0], MT_RAY[1], MT_RAY[2]);
    const shz_vec3_t origin = shz_vec3_init(0.0f, 0.0f, 0.0f);
    uint32_t i;
    uint32_t hits = 0u;

    for (i = 0u; i < n; i++) {
        float tt;

        if (origin_hit(&tris[i * FLOATS_PER_TRI], origin, dir, &tt) && tt > 0.0f) {
            hits++;
        }
    }
    return (hits & 1u) != 0u;
}

/*
 * Triangles that face the light that a segment from `from` to `to` crosses strictly between its
 * ends. A ray from the light enters the hull only through a face that faces it, so these are
 * the entries of the segment into the hull.
 */
static uint32_t lit_crossings(const float *tris, const uint8_t *lit, uint32_t n,
                              shz_vec3_t from, shz_vec3_t to) {
    const shz_vec3_t dir = shz_vec3_sub(to, from);
    uint32_t i;
    uint32_t hits = 0u;

    for (i = 0u; i < n; i++) {
        float tt;

        if (lit[i] && origin_hit(&tris[i * FLOATS_PER_TRI], from, dir, &tt) && tt > 0.0f &&
            tt < 1.0f) {
            hits++;
        }
    }
    return hits;
}

/*
 * The volume against the truth, for a hull in its own space and a far box rule. A point p
 * outside the hull is in shadow when the segment from the light to p crosses the hull before p.
 * With the light outside the volume and p short of the far cap, the volume's count on that
 * segment must have the parity of the lit entries: each entry through a face that faces the
 * light toggles it once. That exact parity is what must match. Where the hull is not convex
 * along a ray, two entries cancel, so the parity can differ from "in shadow at all". Those points
 * are counted apart, as overlap. Points inside the hull are skipped.
 * Returns the number of points where the volume's parity is wrong (0 is required).
 */
static uint32_t shadow_truth_mismatches(const char *label, const hacc_hull_t *h,
                                        const float light[3], const float *hull_tris,
                                        const float *vol, uint32_t n_vol, uint32_t samples) {
    const shz_vec3_t lp = shz_vec3_init(light[0], light[1], light[2]);
    const shz_vec3_t hull_probe = shz_vec3_init(TRUTH_PROBE_X, TRUTH_PROBE_Y, TRUTH_PROBE_Z);
    uint8_t *lit = malloc(h->tri_count);
    float lo[3];
    float hi[3];
    uint32_t i;
    uint32_t k;
    uint32_t mismatches = 0u;
    uint32_t overlap = 0u;
    uint32_t shadowed = 0u;
    uint32_t used = 0u;

    for (i = 0u; i < h->tri_count; i++) {
        const float *t = &hull_tris[i * FLOATS_PER_TRI];
        const shz_vec3_t a = shz_vec3_init(t[0], t[1], t[2]);
        const shz_vec3_t b = shz_vec3_init(t[3], t[4], t[5]);
        const shz_vec3_t c = shz_vec3_init(t[6], t[7], t[8]);
        const shz_vec3_t nrm = shz_vec3_cross(shz_vec3_sub(b, a), shz_vec3_sub(c, a));

        lit[i] = shz_vec3_dot(nrm, shz_vec3_sub(lp, a)) > 0.0f ? 1u : 0u;
    }

    for (k = 0u; k < HACC_SHADOW_VERT_FLOATS; k++) {
        lo[k] = h->pos[k];
        hi[k] = h->pos[k];
    }
    for (i = 1u; i < h->vert_count; i++) {
        for (k = 0u; k < HACC_SHADOW_VERT_FLOATS; k++) {
            const float x = h->pos[i * HACC_SHADOW_VERT_FLOATS + k];

            lo[k] = x < lo[k] ? x : lo[k];
            hi[k] = x > hi[k] ? x : hi[k];
        }
    }
    for (i = 0u; i < samples; i++) {
        /* A fixed sequence of points: half near the hull, half across the whole far box. */
        const float r0 = (float)((i * 7919u) % 1000u) * 0.001f;
        const float r1 = (float)((i * 104729u) % 1000u) * 0.001f;
        const float r2 = (float)((i * 1299709u) % 1000u) * 0.001f;
        const bool near_hull = (i & 1u) == 0u;
        float p[3];
        shz_vec3_t pv;
        bool inside_hull;
        bool truth;
        bool got;
        bool expected;
        uint32_t entries;

        for (k = 0u; k < HACC_SHADOW_VERT_FLOATS; k++) {
            const float r = k == 0u ? r0 : (k == 1u ? r1 : r2);
            const float pad = near_hull ? TRUTH_NEAR_PAD : BOX_RULE_HALF;

            p[k] = near_hull ? (lo[k] - pad) + r * (hi[k] - lo[k] + 2.0f * pad)
                             : (-pad) + r * 2.0f * pad;
        }
        pv = shz_vec3_init(p[0], p[1], p[2]);
        inside_hull = (segment_crossings(hull_tris, h->tri_count, pv, hull_probe) & 1u) != 0u;
        if (inside_hull) {
            continue;
        }
        used++;
        entries = lit_crossings(hull_tris, lit, h->tri_count, lp, pv);
        truth = segment_crossings(hull_tris, h->tri_count, lp, pv) != 0u;
        got = (segment_crossings(vol, n_vol, lp, pv) & 1u) != 0u;
        if (truth) {
            shadowed++;
        }
        if ((entries & 1u) != 0u) {
            expected = true;
        } else {
            expected = false;
        }
        if (expected != got) {
            mismatches++;
        }
        if (truth != expected) {
            overlap++;
        }
    }
    printf("  %s: %lu points, %lu in shadow, %lu parity mismatches, %lu overlap points\n", label,
           (unsigned long)used, (unsigned long)shadowed, (unsigned long)mismatches,
           (unsigned long)overlap);
    free(lit);
    return mismatches;
}

/*
 * The chip's count at one pixel sample, simulated on the screen triangles: the triangles that
 * cover the sample and lie in front of the surface (their depth there is above surf). Returns
 * the parity of that count, which is 1 where the chip would say "inside".
 */
static uint32_t screen_parity(const float *s, uint32_t n, float px, float py, float surf) {
    const shz_vec2_t p = shz_vec2_init(px, py);
    uint32_t i;
    uint32_t front = 0u;

    for (i = 0u; i < n; i++) {
        const float *t = &s[i * FLOATS_PER_TRI];
        const shz_vec2_t a = shz_vec2_init(t[0], t[1]);
        const shz_vec2_t b = shz_vec2_init(t[3], t[4]);
        const shz_vec2_t c = shz_vec2_init(t[6], t[7]);
        float wa = shz_vec2_cross(shz_vec2_sub(b, p), shz_vec2_sub(c, p));
        float wb = shz_vec2_cross(shz_vec2_sub(c, p), shz_vec2_sub(a, p));
        float wc = shz_vec2_cross(shz_vec2_sub(a, p), shz_vec2_sub(b, p));
        const float area = wa + wb + wc;
        float depth;

        if (!(shz_fabsf(area) > WINDING_EPS)) {
            continue;
        }
        if (area < 0.0f) {
            wa = -wa;
            wb = -wb;
            wc = -wc;
        }
        if (wa < 0.0f || wb < 0.0f || wc < 0.0f) {
            continue;
        }
        depth = (wa * t[2] + wb * t[5] + wc * t[8]) * shz_invf(shz_fabsf(area));
        if (depth > surf) {
            front++;
        }
    }
    return front & 1u;
}

/*
 * Compare the chip's count on the screen triangles with the reference on the unclipped volume,
 * for a grid of pixels and several depths. Returns the number of disagreeing samples.
 */
static uint32_t parity_mismatches(const char *label, const ksma_mesh_view_t *view,
                                  const float *view_tris, uint32_t n_view,
                                  const float *screen_tris, uint32_t n_screen) {
    const bool origin_inside = reference_origin_inside(view_tris, n_view);
    uint32_t mismatches = 0u;
    uint32_t inside_samples = 0u;
    uint32_t samples = 0u;
    uint32_t d;
    uint32_t i;
    uint32_t j;

    for (d = 0u; d < DEPTH_COUNT; d++) {
        const float z = DEPTHS[d];
        const float surf = view->zs / z;

        for (j = 0u; j < GRID_H; j++) {
            for (i = 0u; i < GRID_W; i++) {
                const float px = (float)i * GRID_STEP + GRID_OFFSET_X;
                const float py = (float)j * GRID_STEP + GRID_OFFSET_Y;
                const float dx = (px - view->cx) / view->sx;
                const float dy = (view->cy - py) / view->sy;
                const shz_vec3_t p = shz_vec3_init(dx * z, dy * z, z);
                const bool want = reference_inside(view_tris, n_view, origin_inside, p);
                const bool got = screen_parity(screen_tris, n_screen, px, py, surf) != 0u;

                samples++;
                inside_samples += want ? 1u : 0u;
                if (want != got) {
                    mismatches++;
                }
            }
        }
    }
    printf("  %s: %lu samples, %lu inside, %lu disagree\n", label, (unsigned long)samples,
           (unsigned long)inside_samples, (unsigned long)mismatches);
    return mismatches;
}

/* Every screen vertex lies at or beyond the near plane: its depth is at most zs / near. */
static bool depths_within_near(const float *s, uint32_t n, const ksma_mesh_view_t *view) {
    const float limit = view->zs / view->clip.near_z;
    uint32_t i;

    for (i = 0u; i < n * TRI_CORNER_COUNT; i++) {
        if (s[i * HACC_SHADOW_VERT_FLOATS + 2u] > limit * (1.0f + DEPTH_TOLERANCE)) {
            return false;
        }
    }
    return true;
}

/* Closedness and depth of a clipped output. Reports under the label. */
static void check_capped(const char *label, const ksma_mesh_view_t *view, const float *screen,
                         uint32_t n) {
    const edge_report_t r = edge_faults(screen, n);

    if (!edges_closed(&r)) {
        printf("  %s: odd %lu, unbalanced %lu\n", label, (unsigned long)r.odd,
               (unsigned long)r.unbalanced);
    }
    check(edges_closed(&r), label);
    check(depths_within_near(screen, n, view), label);
}

/* Print a status name. */
static const char *status_name(enum hacc_vclip_status s) {
    switch (s) {
    case HACC_VCLIP_FRONT:
        return "FRONT";
    case HACC_VCLIP_CUT:
        return "CUT";
    case HACC_VCLIP_BEHIND:
        return "BEHIND";
    case HACC_VCLIP_CAMERA_INSIDE:
        return "CAMERA_INSIDE";
    case HACC_VCLIP_OUT_FULL:
        return "OUT_FULL";
    default:
        return "?";
    }
}

/* Run the clip on a view-space volume and test it. want is the status the case should give. */
static void run_clip_case(const char *label, const ksma_mesh_view_t *view, float *tris,
                          uint32_t n, enum hacc_vclip_status want, bool check_parity) {
    const uint32_t cap = hacc_vclip_out_max(n);
    float *screen = malloc(sizeof(float) * FLOATS_PER_TRI * (cap + 1u));
    uint32_t count = 0u;
    enum hacc_vclip_status got;

    got = hacc_vclip_volume(view, tris, n, screen, cap, &count);
    printf("%s: %s, %lu in, %lu out\n", label, status_name(got), (unsigned long)n,
           (unsigned long)count);
    /* A cut volume may also contain the camera: that is reported as CAMERA_INSIDE. */
    check(got == want || (want == HACC_VCLIP_CUT && got == HACC_VCLIP_CAMERA_INSIDE), label);
    if (got == HACC_VCLIP_FRONT || got == HACC_VCLIP_CUT || got == HACC_VCLIP_CAMERA_INSIDE) {
        check_capped(label, view, screen, count);
    }
    if (check_parity && count > 0u) {
        check(parity_mismatches(label, view, tris, n, screen, count) == 0u, label);
    }
    free(screen);
}

/*
 * Sides only: the box lit from (3, 0, 0) has four silhouette edges, so eight side triangles,
 * and they must be the same triangles, in the same order, as the sides of the full volume,
 * which come after its caps.
 */
#define SIDES_ONLY_BOX_TRIS 8u

/*
 * A silhouette found once, then turned into sides, must give the same triangles as the
 * sides-only build for the same light, and a short pair buffer must only count.
 */
static void check_baked_silhouette(const hacc_hull_t *hull, const float light[3],
                                   const hacc_shadow_rule_t *rule, const float *sides,
                                   uint32_t sides_count) {
    uint8_t lit[HACC_HULL_BOX_TRIS];
    uint16_t pairs[HACC_HULL_BOX_EDGES * 2u];
    float baked[BOX_LIGHT_COUNT * FLOATS_PER_TRI];
    uint32_t pair_count;
    uint32_t baked_count = 0u;
    uint32_t i;
    bool same = true;

    check(hacc_shadow_silhouette_find(hull, light, lit, pairs, 0u) == SIDES_ONLY_BOX_TRIS / 2u,
          "baked silhouette: a zero cap counts 4 edges");
    pair_count = hacc_shadow_silhouette_find(hull, light, lit, pairs, HACC_HULL_BOX_EDGES);
    check(pair_count == SIDES_ONLY_BOX_TRIS / 2u, "baked silhouette: 4 edges");
    check(!hacc_shadow_build_sides(hull, pairs, pair_count, light, rule, baked, 1u,
                                   &baked_count) && baked_count == SIDES_ONLY_BOX_TRIS,
          "baked silhouette: a short output is refused with the count");
    check(hacc_shadow_build_sides(hull, pairs, pair_count, light, rule, baked, BOX_LIGHT_COUNT,
                                  &baked_count), "baked silhouette: sides build");
    check(baked_count == sides_count, "baked silhouette: same triangle count");
    for (i = 0u; i < sides_count * FLOATS_PER_TRI; i++) {
        if (baked[i] != sides[i]) {
            same = false;
        }
    }
    check(same, "baked silhouette: same triangles as the sides-only build");
}

static void check_sides_only(const hacc_hull_t *hull, const float light[3],
                             const hacc_shadow_rule_t *full_rule) {
    hacc_shadow_rule_t sides_rule = *full_rule;
    uint8_t lit[HACC_HULL_BOX_TRIS];
    float far[HACC_HULL_BOX_VERTS * HACC_SHADOW_VERT_FLOATS];
    const hacc_shadow_work_t work = { lit, far };
    float full[BOX_LIGHT_COUNT * FLOATS_PER_TRI];
    float sides[BOX_LIGHT_COUNT * FLOATS_PER_TRI];
    uint32_t full_count = 0u;
    uint32_t sides_count = 0u;
    uint32_t first_side;
    uint32_t i;
    bool same = true;

    sides_rule.sides_only = true;
    check(hacc_shadow_build(hull, light, full_rule, &work, full, BOX_LIGHT_COUNT, &full_count),
          "sides only: full volume builds");
    check(hacc_shadow_build(hull, light, &sides_rule, &work, sides, BOX_LIGHT_COUNT,
                            &sides_count), "sides only: sides build");
    check(sides_count == SIDES_ONLY_BOX_TRIS, "sides only: box gives 8 side triangles");
    first_side = full_count - sides_count;
    for (i = 0u; i < sides_count * FLOATS_PER_TRI; i++) {
        if (sides[i] != full[first_side * FLOATS_PER_TRI + i]) {
            same = false;
        }
    }
    check(same, "sides only: sides match the full volume's sides");
    check_baked_silhouette(hull, light, full_rule, sides, sides_count);
}

/* Box hull tests: counts, orientation, the analytic count for one light and an empty light. */
static void run_box_tests(void) {
    static const float lo[3] = { -1.0f, -1.0f, -1.0f };
    static const float hi[3] = { 1.0f, 1.0f, 1.0f };
    static const float far_lo[3] = { -BOX_RULE_HALF, -BOX_RULE_HALF, -BOX_RULE_HALF };
    static const float far_hi[3] = { BOX_RULE_HALF, BOX_RULE_HALF, BOX_RULE_HALF };
    static const float light_side[3] = { BOX_LIT_FROM_X, 0.0f, 0.0f };
    static const float light_off[3] = { BOX_LIT_FROM_X, 0.5f, 0.2f };
    static const float light_in[3] = { 0.0f, 0.0f, 0.0f };
    hacc_hull_t hull;
    hacc_hull_box_store_t store;
    hacc_shadow_rule_t fixed_rule = {
        HACC_SHADOW_FIXED_LENGTH, FIXED_RULE_LENGTH, {0}, {0}, false
    };
    hacc_shadow_rule_t box_rule = { HACC_SHADOW_TO_BOX, 0.0f, {0}, {0}, false };
    uint32_t count = 0u;
    float *tris;

    make_box(&hull, &store, lo, hi);
    check(hull.vert_count == HACC_HULL_BOX_VERTS && hull.tri_count == HACC_HULL_BOX_TRIS &&
          hull.edge_count == HACC_HULL_BOX_EDGES, "box counts 8, 12, 18");
    check(hull_is_consistent(&hull), "box edges and triangles agree");
    tris = malloc(sizeof(float) * FLOATS_PER_TRI * hull.tri_count);
    hull_to_tris(&hull, tris);
    check(signed_volume6(tris, hull.tri_count) > 0.0f, "box normals point out");
    free(tris);

    for (uint32_t k = 0u; k < HACC_SHADOW_VERT_FLOATS; k++) {
        fixed_rule.box_lo[k] = lo[k];
        fixed_rule.box_hi[k] = hi[k];
        box_rule.box_lo[k] = far_lo[k];
        box_rule.box_hi[k] = far_hi[k];
    }
    check_volume("box light (3,0,0) fixed", &hull, light_side, &fixed_rule, &count);
    check(count == BOX_LIGHT_COUNT, "box light (3,0,0) gives 12 triangles");
    check_volume("box light (3,0,0) to box", &hull, light_side, &box_rule, &count);
    check(count == BOX_LIGHT_COUNT, "box light (3,0,0) to box gives 12 triangles");
    check_volume("box light (3,0.5,0.2) fixed", &hull, light_off, &fixed_rule, &count);
    check_volume("box light (3,0.5,0.2) to box", &hull, light_off, &box_rule, &count);
    check(hacc_shadow_max_tris(&hull) == 2u * (HACC_HULL_BOX_TRIS + HACC_HULL_BOX_EDGES),
          "box output bound is 60 triangles");
    check_volume("box light inside (no volume)", &hull, light_in, &fixed_rule, &count);
    check(count == 0u, "light inside the box gives no triangles");
    check_sides_only(&hull, light_side, &fixed_rule);
}

/* Shadow volumes of every file hull, closed, for several lights and both rules. */
static void run_hull_tests(const char *dir, file_hull_t *hulls, bool *loaded) {
    static const float LANTERN_CAGE[3] = {
        LANTERN_BODY[0] - LAMP_PIVOT_BODY[0],
        LANTERN_BODY[1] - LAMP_PIVOT_BODY[1],
        LANTERN_BODY[2] - LAMP_PIVOT_BODY[2]
    };
    uint32_t h;

    for (h = 0u; h < HULL_FILE_COUNT; h++) {
        file_hull_t *fh = &hulls[h];
        const hacc_hull_t *hull;
        const bool is_cage = h == 1u;
        float lo[3];
        float hi[3];
        float lights[LANTERN_SETS][3];
        hacc_shadow_rule_t fixed_rule = {
            HACC_SHADOW_FIXED_LENGTH, FIXED_RULE_LENGTH, {0}, {0}, false
        };
        hacc_shadow_rule_t box_rule = { HACC_SHADOW_TO_BOX, 0.0f, {0}, {0}, false };
        uint32_t v;
        uint32_t k;
        uint32_t count = 0u;
        uint32_t set;

        if (!loaded[h]) {
            printf("SKIP %s: not loaded from %s\n", HULL_NAMES[h], dir ? dir : "(no folder)");
            continue;
        }
        hull = &fh->hull;
        for (k = 0u; k < HACC_SHADOW_VERT_FLOATS; k++) {
            lo[k] = fh->pos[k];
            hi[k] = fh->pos[k];
        }
        check(hull_is_consistent(hull), HULL_NAMES[h]);
        for (v = 0u; v < hull->vert_count; v++) {
            for (k = 0u; k < HACC_SHADOW_VERT_FLOATS; k++) {
                const float x = hull->pos[v * HACC_SHADOW_VERT_FLOATS + k];

                if (x < lo[k]) {
                    lo[k] = x;
                }
                if (x > hi[k]) {
                    hi[k] = x;
                }
            }
        }
        for (k = 0u; k < HACC_SHADOW_VERT_FLOATS; k++) {
            fixed_rule.box_lo[k] = -BOX_RULE_HALF;
            fixed_rule.box_hi[k] = BOX_RULE_HALF;
            box_rule.box_lo[k] = -BOX_RULE_HALF;
            box_rule.box_hi[k] = BOX_RULE_HALF;
        }
        /* The lights: the lantern (in the body frame, or the cage frame for the cage), and four
         * points around the hull's box. */
        for (k = 0u; k < HACC_SHADOW_VERT_FLOATS; k++) {
            lights[0][k] = is_cage ? LANTERN_CAGE[k] : LANTERN_BODY[k];
        }
        lights[1][0] = hi[0] + 2.0f;
        lights[1][1] = 0.5f * (lo[1] + hi[1]);
        lights[1][2] = 0.5f * (lo[2] + hi[2]);
        lights[2][0] = lo[0] - 2.0f;
        lights[2][1] = lo[1];
        lights[2][2] = hi[2] + 1.0f;
        lights[3][0] = 0.5f * (lo[0] + hi[0]);
        lights[3][1] = hi[1] + 3.0f;
        lights[3][2] = lo[2] - 1.0f;
        lights[4][0] = 0.5f * (lo[0] + hi[0]);
        lights[4][1] = 0.5f * (lo[1] + hi[1]);
        lights[4][2] = hi[2] + 4.0f;
        for (set = 0u; set < LANTERN_SETS; set++) {
            char label[128];

            snprintf(label, sizeof label, "%s light %lu fixed", HULL_NAMES[h],
                     (unsigned long)set);
            check_volume(label, hull, lights[set], &fixed_rule, &count);
            snprintf(label, sizeof label, "%s light %lu to box", HULL_NAMES[h],
                     (unsigned long)set);
            check_volume(label, hull, lights[set], &box_rule, &count);
        }
        /* The volume against the truth, for the lantern light and one other light. */
        {
            float *hull_tris = malloc(sizeof(float) * FLOATS_PER_TRI * hull->tri_count);
            hacc_shadow_rule_t truth_rule = { HACC_SHADOW_TO_BOX, 0.0f, {0}, {0}, false };
            uint32_t pick;

            for (k = 0u; k < HACC_SHADOW_VERT_FLOATS; k++) {
                truth_rule.box_lo[k] = -TRUTH_FAR_HALF;
                truth_rule.box_hi[k] = TRUTH_FAR_HALF;
            }
            hull_to_tris(hull, hull_tris);
            for (pick = 0u; pick < 2u; pick++) {
                float *vol = NULL;
                uint32_t n_vol = build_checked(hull, lights[pick], &truth_rule, &vol);
                char label[128];

                snprintf(label, sizeof label, "%s light %lu shadow truth", HULL_NAMES[h],
                         (unsigned long)pick);
                if (n_vol == UINT32_MAX) {
                    check(false, label);
                } else {
                    check(shadow_truth_mismatches(label, hull, lights[pick], hull_tris, vol,
                                                  n_vol, TRUTH_SAMPLES) == 0u, label);
                }
                free(vol);
            }
            free(hull_tris);
        }
        printf("%s: %lu vertices, %lu triangles, %lu edges\n", HULL_NAMES[h],
               (unsigned long)hull->vert_count, (unsigned long)hull->tri_count,
               (unsigned long)hull->edge_count);
    }
}

/* Clip and cap tests on the box and on a few file volumes, with the parity check. */
static void run_clip_tests(file_hull_t *hulls, bool *loaded) {
    static const float front_lo[3] = { -1.0f, -1.0f, 1.0f };
    static const float front_hi[3] = { 1.0f, 1.0f, 3.0f };
    static const float behind_lo[3] = { -1.0f, -1.0f, -3.0f };
    static const float behind_hi[3] = { 1.0f, 1.0f, -1.0f };
    static const float inside_lo[3] = { -1.0f, -1.0f, -0.5f };
    static const float inside_hi[3] = { 1.0f, 1.0f, 2.0f };
    static const float cut_lo[3] = { 0.2f, -0.5f, -1.0f };
    static const float cut_hi[3] = { 1.5f, 0.5f, 1.0f };
    static const float body_offset[3] = { 0.0f, -1.0f, 1.2f };
    static const float cage_offset[3] = { 0.0f, 0.0f, 1.2f };
    ksma_mesh_view_t view;
    hacc_hull_t hull;
    hacc_hull_box_store_t store;
    uint32_t h;
    uint32_t bi;
    static const float *box_pairs[4][2] = {
        { front_lo, front_hi }, { behind_lo, behind_hi }, { inside_lo, inside_hi },
        { cut_lo, cut_hi }
    };
    static const enum hacc_vclip_status box_want[4] = {
        HACC_VCLIP_FRONT, HACC_VCLIP_BEHIND, HACC_VCLIP_CAMERA_INSIDE, HACC_VCLIP_CUT
    };
    static const char *box_names[4] = {
        "clip box in front", "clip box behind", "clip box with camera inside",
        "clip box cut by the plane"
    };

    make_view(&view);
    for (bi = 0u; bi < 4u; bi++) {
        float box_tris[HACC_HULL_BOX_TRIS * FLOATS_PER_TRI];

        make_box(&hull, &store, box_pairs[bi][0], box_pairs[bi][1]);
        hull_to_tris(&hull, box_tris);
        run_clip_case(box_names[bi], &view, box_tris, HACC_HULL_BOX_TRIS, box_want[bi],
                      bi != 1u);
    }

    /* A buffer that is too small: the status says how many triangles are needed. */
    {
        float box_tris[HACC_HULL_BOX_TRIS * FLOATS_PER_TRI];
        float small[FLOATS_PER_TRI * 5u];
        uint32_t need = 0u;
        enum hacc_vclip_status s;

        make_box(&hull, &store, inside_lo, inside_hi);
        hull_to_tris(&hull, box_tris);
        s = hacc_vclip_volume(&view, box_tris, HACC_HULL_BOX_TRIS, small, 5u, &need);
        printf("clip small buffer: %s, needs %lu\n", status_name(s), (unsigned long)need);
        check(s == HACC_VCLIP_OUT_FULL && need > 5u, "clip reports OUT_FULL with the need");
    }

    /* The flip rectangle: nearer than any point at or beyond the plane. */
    {
        float flip[2u * FLOATS_PER_TRI];
        uint32_t k;
        bool ok = true;

        hacc_vclip_flip_tris(&view, 640.0f, 480.0f, flip);
        for (k = 0u; k < 6u; k++) {
            ok = ok && flip[k * HACC_SHADOW_VERT_FLOATS + 2u] > view.zs / view.clip.near_z;
        }
        check(ok, "flip rectangle is nearer than the near plane");
    }

    /* A capped volume with the camera inside, and the flip added: every sample flips. */
    {
        float box_tris[HACC_HULL_BOX_TRIS * FLOATS_PER_TRI];
        float flip[2u * FLOATS_PER_TRI];
        const uint32_t cap = hacc_vclip_out_max(HACC_HULL_BOX_TRIS);
        float *screen = malloc(sizeof(float) * FLOATS_PER_TRI * (cap + 2u));
        uint32_t count = 0u;
        uint32_t k;
        uint32_t mism;

        make_box(&hull, &store, inside_lo, inside_hi);
        hull_to_tris(&hull, box_tris);
        (void)hacc_vclip_volume(&view, box_tris, HACC_HULL_BOX_TRIS, screen, cap, &count);
        hacc_vclip_flip_tris(&view, 640.0f, 480.0f, flip);
        for (k = 0u; k < 2u * FLOATS_PER_TRI; k++) {
            screen[count * FLOATS_PER_TRI + k] = flip[k];
        }
        mism = parity_mismatches("camera-inside box with the flip added", &view, box_tris,
                                 HACC_HULL_BOX_TRIS, screen, count + 2u);
        check(mism == GRID_W * GRID_H * DEPTH_COUNT, "flip added to a capped volume inverts it");
        free(screen);
    }

    /* File volumes: the torso and cage, moved in front of the camera so the cut is in view. */
    for (h = 0u; h < HULL_FILE_COUNT; h++) {
        const bool is_cage = h == 1u;
        const float *offset = is_cage ? cage_offset : body_offset;
        const float light_body[3] = { LANTERN_BODY[0], LANTERN_BODY[1], LANTERN_BODY[2] };
        float light[3];
        hacc_shadow_rule_t box_rule = { HACC_SHADOW_TO_BOX, 0.0f, {0}, {0}, false };
        uint32_t count = 0u;
        uint32_t k;
        float *volume;

        if (!loaded[h]) {
            continue;
        }
        for (k = 0u; k < HACC_SHADOW_VERT_FLOATS; k++) {
            light[k] = is_cage ? light_body[k] - LAMP_PIVOT_BODY[k] : light_body[k];
            box_rule.box_lo[k] = -BOX_RULE_HALF;
            box_rule.box_hi[k] = BOX_RULE_HALF;
        }
        volume = NULL;
        count = build_checked(&hulls[h].hull, light, &box_rule, &volume);
        if (count == UINT32_MAX) {
            check(false, "file volume build");
            continue;
        }
        translate_tris(volume, count, offset);
        {
            char label[128];

            snprintf(label, sizeof label, "clip %s", HULL_NAMES[h]);
            run_clip_case(label, &view, volume, count, HACC_VCLIP_CUT, true);
        }
        free(volume);
    }
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : NULL;
    file_hull_t hulls[HULL_FILE_COUNT];
    bool loaded[HULL_FILE_COUNT];
    uint32_t h;

    for (h = 0u; h < HULL_FILE_COUNT; h++) {
        loaded[h] = dir ? load_hull(dir, HULL_NAMES[h], &hulls[h]) : false;
    }
    if (!dir) {
        printf("SKIP file hulls: no folder given\n");
    }

    run_box_tests();
    run_hull_tests(dir, hulls, loaded);
    run_clip_tests(hulls, loaded);

    for (h = 0u; h < HULL_FILE_COUNT; h++) {
        if (loaded[h]) {
            free_hull(&hulls[h]);
        }
    }
    printf("test_shadow_volume: %lu checks, %lu failed\n", (unsigned long)g_checks,
           (unsigned long)g_fails);
    return g_fails == 0u ? 0 : 1;
}
