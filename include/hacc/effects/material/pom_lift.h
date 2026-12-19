/*
 * HACC Material: the parallax lift of a mesh, worked out once at load time.
 *
 * The parallax stage of a surface material (pbr_material.h) draws the mesh again on stacked
 * planes, each moved along the surface normal. The lift of a vertex is how far, and which
 * way, it moves for one full height of relief: along the mean outward normal of the triangles
 * round it (each weighted by its angle at the vertex, so a face counts the same however it
 * is cut into triangles), by depth_per_uv times the length one unit of texture coordinate
 * spans on the mesh there.
 *
 * Vertices that sit at the same position (within HACC_POM_LIFT_WELD_STEP) share one lift, even
 * when the mesh keeps them apart for their texture coordinates, as a box does at its edges.
 * So the planes stay closed and bend round an edge instead of splitting open there: on a box
 * the deeper planes are smaller boxes. Where faces meet at an angle, the shared lift is
 * stretched so that every face still sinks by its full depth (up to HACC_POM_LIFT_STRETCH_MAX
 * times). Near an edge the texture slides a little along the face as the plane sinks.
 *
 * Cost: linear in the triangles, plus one sort of the vertices by position, O(n log n). It
 * needs scratch memory of HACC_POM_LIFT_SCRATCH_BYTES_PER_VTX bytes a mesh vertex
 * (hacc_pom_lift_scratch_bytes), on a 4-byte boundary. No allocation. Usable on the host.
 *
 * File: include/hacc/effects/material/pom_lift.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_FX_POM_LIFT_H
#define HACC_FX_POM_LIFT_H

#include <stdbool.h>
#include <stdint.h>
#include <sh4zam/shz_sh4zam.h>
#include "ksma_mesh.h"

/*
 * Positions closer than this (in mesh units) count as one point. They are rounded to a grid
 * of this step, so two points just either side of a grid line can still count as two.
 */
#define HACC_POM_LIFT_WELD_STEP         (1.0f / 1024.0f)
#define HACC_POM_LIFT_WELD_SCALE        1024.0f

/*
 * The most a shared lift is stretched to keep a face's full depth: 1 / the cosine of the
 * widest angle between the lift and a face round it, capped here. A cube's corner needs 1.73.
 */
#define HACC_POM_LIFT_STRETCH_MAX       2.0f
#define HACC_POM_LIFT_COS_MIN           (1.0f / HACC_POM_LIFT_STRETCH_MAX)

/* A triangle with less doubled area than this has no direction and is left out. */
#define HACC_POM_LIFT_AREA_MIN          1e-12f

/* A strip's first two vertices complete no triangle. */
#define HACC_POM_LIFT_STRIP_LEAD        2u

/* Coordinates of a position. */
#define HACC_POM_LIFT_AXES              3u

/*
 * What is added up for one vertex, then what it ends as.
 * While gathering: normal is the sum of the angle-weighted unit outward normals of the
 * triangles round it, area their doubled areas and area_uv their doubled areas in texture
 * coordinates.
 * When done: normal is the vertex's lift. area and area_uv are spent.
 */
typedef struct hacc_pom_lift_vtx {
    shz_vec3_t normal;
    float      area;
    float      area_uv;
} hacc_pom_lift_vtx_t;

/* Scratch bytes for each mesh vertex: its sum and its place in the sort by position. */
#define HACC_POM_LIFT_SCRATCH_BYTES_PER_VTX \
    ((uint32_t)(sizeof(hacc_pom_lift_vtx_t) + sizeof(uint16_t)))

/* Scratch bytes hacc_pom_lift_build needs for a mesh of vtx_count vertices, a multiple of 4. */
static inline uint32_t hacc_pom_lift_scratch_bytes(uint32_t vtx_count) {
    const uint32_t bytes = vtx_count * HACC_POM_LIFT_SCRATCH_BYTES_PER_VTX;

    return (bytes + 3u) & ~3u;
}

/*
 * Triangle (a, b, c) of mesh: its normal turned away from the mesh's centre, as long as its
 * doubled area, and its doubled area in texture coordinates.
 */
static inline hacc_pom_lift_vtx_t hacc_pom_lift_triangle_(const ksma_mesh_t *mesh,
                                                          const ksma_mesh_vtx_t *a,
                                                          const ksma_mesh_vtx_t *b,
                                                          const ksma_mesh_vtx_t *c) {
    const shz_vec3_t p0 = shz_vec3_init(a->x, a->y, a->z);
    const shz_vec3_t p1 = shz_vec3_init(b->x, b->y, b->z);
    const shz_vec3_t p2 = shz_vec3_init(c->x, c->y, c->z);
    const shz_vec3_t centre = shz_vec3_init(mesh->centre[0], mesh->centre[1], mesh->centre[2]);
    const shz_vec3_t corners = shz_vec3_add(p0, shz_vec3_add(p1, p2));
    const shz_vec3_t outward = shz_vec3_sub(corners, shz_vec3_scale(centre, 3.0f));
    const float uv_cross = (b->u - a->u) * (c->v - a->v) - (c->u - a->u) * (b->v - a->v);
    hacc_pom_lift_vtx_t tri;

    tri.normal = shz_vec3_cross(shz_vec3_sub(p1, p0), shz_vec3_sub(p2, p0));
    if (shz_vec3_dot(tri.normal, outward) < 0.0f) {
        tri.normal = shz_vec3_scale(tri.normal, -1.0f);
    }
    tri.area = shz_vec3_magnitude(tri.normal);
    tri.area_uv = shz_fabsf(uv_cross);
    return tri;
}

/* Add tri into sum. */
static inline void hacc_pom_lift_add_(hacc_pom_lift_vtx_t *sum, const hacc_pom_lift_vtx_t *tri) {
    sum->normal = shz_vec3_add(sum->normal, tri->normal);
    sum->area += tri->area;
    sum->area_uv += tri->area_uv;
}

/* The position of a vertex. */
static inline shz_vec3_t hacc_pom_lift_pos_(const ksma_mesh_vtx_t *v) {
    return shz_vec3_init(v->x, v->y, v->z);
}

/*
 * Add triangle (corner[0], corner[1], corner[2]) into the sums of its corners: at each, the
 * triangle's unit outward normal times the triangle's angle there (so a face counts as much
 * however it is cut into triangles), and the triangle's areas. A triangle with no area is
 * left out.
 */
static inline void hacc_pom_lift_add_triangle_(const ksma_mesh_t *mesh,
                                               hacc_pom_lift_vtx_t *sums,
                                               const uint32_t *corner) {
    const ksma_mesh_vtx_t *v = mesh->vtx;
    hacc_pom_lift_vtx_t tri = hacc_pom_lift_triangle_(mesh, &v[corner[0]], &v[corner[1]],
                                                      &v[corner[2]]);
    shz_vec3_t face;
    uint32_t c;

    if (tri.area < HACC_POM_LIFT_AREA_MIN) {
        return;
    }
    face = shz_vec3_scale(tri.normal, shz_invf(tri.area));
    for (c = 0u; c < HACC_POM_LIFT_AXES; c++) {
        const shz_vec3_t at = hacc_pom_lift_pos_(&v[corner[c]]);
        const shz_vec3_t to_next =
            shz_vec3_sub(hacc_pom_lift_pos_(&v[corner[(c + 1u) % HACC_POM_LIFT_AXES]]), at);
        const shz_vec3_t to_prev =
            shz_vec3_sub(hacc_pom_lift_pos_(&v[corner[(c + 2u) % HACC_POM_LIFT_AXES]]), at);

        tri.normal = shz_vec3_scale(face, shz_vec3_angle_between(to_next, to_prev));
        hacc_pom_lift_add_(&sums[corner[c]], &tri);
    }
}

/* Clear every sum, then add each triangle of mesh into the sums of its three vertices. */
static inline void hacc_pom_lift_gather_(const ksma_mesh_t *mesh, hacc_pom_lift_vtx_t *sums) {
    const hacc_pom_lift_vtx_t zero = { shz_vec3_init(0.0f, 0.0f, 0.0f), 0.0f, 0.0f };
    const uint16_t *list = mesh->strips;
    const uint16_t *const end = list + mesh->strips_len;
    uint32_t i;

    for (i = 0u; i < mesh->vtx_count; i++) {
        sums[i] = zero;
    }
    while (list < end) {
        const uint32_t n = *list++;
        uint32_t k;

        for (k = HACC_POM_LIFT_STRIP_LEAD; k < n; k++) {
            const uint32_t corner[HACC_POM_LIFT_AXES] = { list[k - 2u], list[k - 1u], list[k] };

            hacc_pom_lift_add_triangle_(mesh, sums, corner);
        }
        list += n;
    }
}

/* One coordinate of a position, rounded to the weld grid. */
static inline int32_t hacc_pom_lift_grid_(float coord) {
    return (int32_t)shz_floorf(coord * HACC_POM_LIFT_WELD_SCALE + 0.5f);
}

/* True when vertex a's rounded position sorts before vertex b's (x, then y, then z). */
static inline bool hacc_pom_lift_before_(const ksma_mesh_vtx_t *vtx, uint32_t a, uint32_t b) {
    const float pa[HACC_POM_LIFT_AXES] = { vtx[a].x, vtx[a].y, vtx[a].z };
    const float pb[HACC_POM_LIFT_AXES] = { vtx[b].x, vtx[b].y, vtx[b].z };
    uint32_t axis;

    for (axis = 0u; axis < HACC_POM_LIFT_AXES; axis++) {
        const int32_t ga = hacc_pom_lift_grid_(pa[axis]);
        const int32_t gb = hacc_pom_lift_grid_(pb[axis]);

        if (ga != gb) {
            return ga < gb;
        }
    }
    return false;
}

/* True when vertices a and b round to the same position. */
static inline bool hacc_pom_lift_same_(const ksma_mesh_vtx_t *vtx, uint32_t a, uint32_t b) {
    return !hacc_pom_lift_before_(vtx, a, b) && !hacc_pom_lift_before_(vtx, b, a);
}

/* Move order[at] down the heap of the first count entries until both children sort before it. */
static inline void hacc_pom_lift_sift_(const ksma_mesh_vtx_t *vtx,
                                       uint16_t *order,
                                       uint32_t at,
                                       uint32_t count) {
    for (;;) {
        uint32_t child = at * 2u + 1u;
        uint16_t swap;

        if (child >= count) {
            return;
        }
        if (child + 1u < count && hacc_pom_lift_before_(vtx, order[child], order[child + 1u])) {
            child++;
        }
        if (!hacc_pom_lift_before_(vtx, order[at], order[child])) {
            return;
        }
        swap = order[at];
        order[at] = order[child];
        order[child] = swap;
        at = child;
    }
}

/* Fill order with 0 to count - 1, sorted by rounded position (heap sort, in place). */
static inline void hacc_pom_lift_sort_(const ksma_mesh_vtx_t *vtx,
                                       uint16_t *order,
                                       uint32_t count) {
    uint32_t i;

    for (i = 0u; i < count; i++) {
        order[i] = (uint16_t)i;
    }
    for (i = count / 2u; i > 0u; i--) {
        hacc_pom_lift_sift_(vtx, order, i - 1u, count);
    }
    for (i = count; i > 1u; i--) {
        const uint16_t top = order[0];

        order[0] = order[i - 1u];
        order[i - 1u] = top;
        hacc_pom_lift_sift_(vtx, order, 0u, i - 1u);
    }
}

/* The number of entries of order from first on that round to the same position. */
static inline uint32_t hacc_pom_lift_group_(const ksma_mesh_vtx_t *vtx,
                                            const uint16_t *order,
                                            uint32_t first,
                                            uint32_t count) {
    uint32_t end = first + 1u;

    while (end < count && hacc_pom_lift_same_(vtx, order[first], order[end])) {
        end++;
    }
    return end - first;
}

/*
 * Add up the sums of one group of vertices at the same position and give every member the
 * group's direction (normal, unit length) and reach (area: how far one full height moves
 * it before stretching). area_uv becomes 1, ready to take the smallest face cosine.
 */
static inline void hacc_pom_lift_merge_group_(hacc_pom_lift_vtx_t *sums,
                                              const uint16_t *members,
                                              uint32_t size,
                                              float depth_per_uv) {
    hacc_pom_lift_vtx_t total = { shz_vec3_init(0.0f, 0.0f, 0.0f), 0.0f, 0.0f };
    shz_vec3_t dir = shz_vec3_init(0.0f, 0.0f, 0.0f);
    float reach = 0.0f;
    uint32_t i;

    for (i = 0u; i < size; i++) {
        hacc_pom_lift_add_(&total, &sums[members[i]]);
    }
    if (total.area_uv > 0.0f && total.area > 0.0f) {
        dir = shz_vec3_normalize_safe(total.normal);
        reach = shz_sqrtf(shz_divf(total.area, total.area_uv)) * depth_per_uv;
    }
    for (i = 0u; i < size; i++) {
        sums[members[i]].normal = dir;
        sums[members[i]].area = reach;
        sums[members[i]].area_uv = 1.0f;
    }
}

/*
 * For each vertex, keep in area_uv the smallest cosine between its direction and the unit
 * normal of a triangle round it. Triangles with no area are left out.
 */
static inline void hacc_pom_lift_cosines_(const ksma_mesh_t *mesh, hacc_pom_lift_vtx_t *sums) {
    const uint16_t *list = mesh->strips;
    const uint16_t *const end = list + mesh->strips_len;

    while (list < end) {
        const uint32_t n = *list++;
        uint32_t k;

        for (k = HACC_POM_LIFT_STRIP_LEAD; k < n; k++) {
            const uint32_t corner[HACC_POM_LIFT_AXES] = { list[k - 2u], list[k - 1u], list[k] };
            const hacc_pom_lift_vtx_t tri =
                hacc_pom_lift_triangle_(mesh, &mesh->vtx[corner[0]], &mesh->vtx[corner[1]],
                                        &mesh->vtx[corner[2]]);
            shz_vec3_t face;
            uint32_t c;

            if (tri.area < HACC_POM_LIFT_AREA_MIN) {
                continue;
            }
            face = shz_vec3_scale(tri.normal, shz_invf(tri.area));
            for (c = 0u; c < HACC_POM_LIFT_AXES; c++) {
                hacc_pom_lift_vtx_t *s = &sums[corner[c]];
                const float cosine = shz_vec3_dot(face, s->normal);

                if (cosine < s->area_uv) {
                    s->area_uv = cosine;
                }
            }
        }
        list += n;
    }
}

/*
 * Finish one group: every member takes the group's direction times its reach, stretched by
 * 1 / the smallest face cosine of any member (no more than HACC_POM_LIFT_STRETCH_MAX).
 */
static inline void hacc_pom_lift_finish_group_(hacc_pom_lift_vtx_t *sums,
                                               const uint16_t *members,
                                               uint32_t size) {
    float cos_min = 1.0f;
    shz_vec3_t lift;
    uint32_t i;

    for (i = 0u; i < size; i++) {
        if (sums[members[i]].area_uv < cos_min) {
            cos_min = sums[members[i]].area_uv;
        }
    }
    if (cos_min < HACC_POM_LIFT_COS_MIN) {
        cos_min = HACC_POM_LIFT_COS_MIN;
    }
    lift = shz_vec3_scale(sums[members[0]].normal, sums[members[0]].area * shz_invf(cos_min));
    for (i = 0u; i < size; i++) {
        sums[members[i]].normal = lift;
    }
}

/*
 * Work out the lift of every vertex of mesh for one full height of relief.
 *   mesh          a baked mesh whose strips are counts followed by indices (KSMA_MESH_STRIPS)
 *   depth_per_uv  depth of one full height, in texture-coordinate units (the material's
 *                 height ratio over its tiling)
 *   scratch       hacc_pom_lift_scratch_bytes(mesh->vtx_count) bytes on a 4-byte boundary
 * Returns the vertices' results in scratch: result[i].normal is the lift of mesh vertex i;
 * its other fields are spent. A vertex no triangle uses gets no lift.
 * Time: three walks of the strip list and a heap sort of the vertices, O(n log n).
 */
static inline const hacc_pom_lift_vtx_t *hacc_pom_lift_build(const ksma_mesh_t *mesh,
                                                             float depth_per_uv,
                                                             void *scratch) {
    hacc_pom_lift_vtx_t *sums = (hacc_pom_lift_vtx_t *)scratch;
    uint16_t *order = (uint16_t *)(void *)&sums[mesh->vtx_count];
    const uint32_t count = mesh->vtx_count;
    uint32_t first;

    hacc_pom_lift_gather_(mesh, sums);
    hacc_pom_lift_sort_(mesh->vtx, order, count);
    for (first = 0u; first < count;) {
        const uint32_t size = hacc_pom_lift_group_(mesh->vtx, order, first, count);

        hacc_pom_lift_merge_group_(sums, &order[first], size, depth_per_uv);
        first += size;
    }
    hacc_pom_lift_cosines_(mesh, sums);
    for (first = 0u; first < count;) {
        const uint32_t size = hacc_pom_lift_group_(mesh->vtx, order, first, count);

        hacc_pom_lift_finish_group_(sums, &order[first], size);
        first += size;
    }
    return sums;
}

/*
 * Cells: sending each parallax plane only where its relief reaches.
 *
 * A plane's cut-out keeps the texels whose height reaches the plane's level; everywhere else
 * the chip still tests depth over the plane and throws the pixel away. The heightmap is cut
 * into square cells of cell_texels texels, and the highest level in each cell is noted once
 * (hacc_pom_cell_map_t). A plane is then sent only over the cells whose highest level reaches
 * its level: exactly the pixels it can keep, so the picture does not change.
 *
 * Which faces take cells: two triangles of a strip, starting at an even place in it, that form
 * a rectangle in texture coordinates (two u values and two v values, the u running from the
 * first vertex to the third and the v from the first to the second, as a grid strip lays
 * them) and span at least one cell each way. Such a quad is cut along the cell grid in texture
 * space; runs of kept cells side by side in one row go as one quad, its corners placed by
 * bilinear interpolation of the quad's four corners. Every other triangle (a sphere, a
 * rounded edge, a quad smaller than a cell) is sent whole on a plane that takes cells.
 *
 * Usable on the host. No allocation.
 */

#include "ksma_twiddle.h"

/* Texels along one side of a cell: a power of two from MIN to MAX. */
#define HACC_POM_CELL_TEXELS_MIN        8u
#define HACC_POM_CELL_TEXELS_MAX        64u
#define HACC_POM_CELL_TEXELS_DEFAULT    16u

/*
 * A plane takes cells only when its kept cells cover less than this share of the area of the
 * quads that can take them. Denser planes are sent whole: cells would add vertices and save
 * little.
 */
#define HACC_POM_CELL_KEPT_MIN          0.0f
#define HACC_POM_CELL_KEPT_MAX          1.0f
#define HACC_POM_CELL_KEPT_DEFAULT      0.75f

/* Most cells along one side of the heightmap (a 256-texel map in 8-texel cells). */
#define HACC_POM_CELLS_ACROSS_MAX       32u

/* Most cell boundaries a quad may cross along one side; a wider quad is sent whole. */
#define HACC_POM_CELL_BOUNDS_MAX        130u

/* Corners of a quad, and vertices of a whole triangle and of a run. */
#define HACC_POM_CELL_QUAD_CORNERS      4u
#define HACC_POM_CELL_TRI_VTX           3u
#define HACC_POM_CELL_RUN_VTX           4u

/*
 * The cell settings of a parallax mesh.
 *   enabled      on: planes are sent over their kept cells (hacc_pbr_mesh_bake_cells). Off:
 *                every plane is sent whole, exactly as without cells
 *   cell_texels  texels along a cell's side
 *   max_kept     a plane takes cells only below this share of kept area
 */
typedef struct hacc_pom_cells {
    bool     enabled;
    uint32_t cell_texels;
    float    max_kept;
} hacc_pom_cells_t;

/* Set the cell settings to their defaults: on, 16-texel cells, below 75% kept. */
static inline void hacc_pom_cells_defaults(hacc_pom_cells_t *cells) {
    cells->enabled = true;
    cells->cell_texels = HACC_POM_CELL_TEXELS_DEFAULT;
    cells->max_kept = HACC_POM_CELL_KEPT_DEFAULT;
}

/* True when cell_texels is a power of two in range and max_kept lies in its range. */
static inline bool hacc_pom_cells_settings_ok(const hacc_pom_cells_t *cells) {
    const uint32_t n = cells->cell_texels;

    if (n < HACC_POM_CELL_TEXELS_MIN || n > HACC_POM_CELL_TEXELS_MAX || (n & (n - 1u)) != 0u) {
        return false;
    }
    return cells->max_kept >= HACC_POM_CELL_KEPT_MIN &&
           cells->max_kept <= HACC_POM_CELL_KEPT_MAX;
}

/* The highest height level in each cell of a square heightmap, rows of `across` cells. */
typedef struct hacc_pom_cell_map {
    uint8_t  top[HACC_POM_CELLS_ACROSS_MAX * HACC_POM_CELLS_ACROSS_MAX];
    uint32_t across;
} hacc_pom_cell_map_t;

/* Index of texel (x, y) in a square twiddled texture: y on the even bits, x on the odd. */
static inline uint32_t hacc_pom_cell_twiddle_(uint32_t x, uint32_t y) {
    return ksma_twiddle_spread(y) | (ksma_twiddle_spread(x) << 1);
}

/* Start a cell map for a side x side heightmap. False when the sizes do not fit. */
static inline bool hacc_pom_cell_map_start_(hacc_pom_cell_map_t *map,
                                            uint32_t side,
                                            uint32_t cell_texels) {
    uint32_t i;

    if (cell_texels == 0u || side < cell_texels || side % cell_texels != 0u ||
        (side & (side - 1u)) != 0u) {
        return false;
    }
    map->across = side / cell_texels;
    if (map->across > HACC_POM_CELLS_ACROSS_MAX) {
        return false;
    }
    for (i = 0u; i < map->across * map->across; i++) {
        map->top[i] = 0u;
    }
    return true;
}

/* Note level at texel (x, y) in its cell. */
static inline void hacc_pom_cell_map_note_(hacc_pom_cell_map_t *map,
                                           uint32_t x,
                                           uint32_t y,
                                           uint32_t cell_texels,
                                           uint32_t level) {
    uint8_t *top = &map->top[(y / cell_texels) * map->across + x / cell_texels];

    if (level > *top) {
        *top = (uint8_t)level;
    }
}

/*
 * Fill map from a square, twiddled 4-bit heightmap (levels 0 to 15), side x side texels, two
 * a byte. Returns false when side is not a power of two, not a whole number of cells, or more
 * than HACC_POM_CELLS_ACROSS_MAX cells across. Load time: one pass over the texels.
 */
static inline bool hacc_pom_cell_map_pal4(hacc_pom_cell_map_t *map,
                                          const uint8_t *texels,
                                          uint32_t side,
                                          uint32_t cell_texels) {
    uint32_t x;
    uint32_t y;

    if (!hacc_pom_cell_map_start_(map, side, cell_texels)) {
        return false;
    }
    for (y = 0u; y < side; y++) {
        for (x = 0u; x < side; x++) {
            const uint32_t t = hacc_pom_cell_twiddle_(x, y);
            const uint32_t byte = texels[t >> 1];
            const uint32_t level = (t & 1u) ? (byte >> 4) : (byte & 0x0fu);

            hacc_pom_cell_map_note_(map, x, y, cell_texels, level);
        }
    }
    return true;
}

/*
 * Fill map from a square, twiddled bump-format heightmap of 16-bit texels whose high byte is
 * the S code; height_of_s turns a code into a level (hacc_pbr_pom_bump_height_of_s). As
 * hacc_pom_cell_map_pal4 otherwise.
 */
static inline bool hacc_pom_cell_map_bump(hacc_pom_cell_map_t *map,
                                          const uint16_t *texels,
                                          uint32_t side,
                                          uint32_t cell_texels,
                                          uint32_t (*height_of_s)(uint32_t)) {
    uint32_t x;
    uint32_t y;

    if (!hacc_pom_cell_map_start_(map, side, cell_texels)) {
        return false;
    }
    for (y = 0u; y < side; y++) {
        for (x = 0u; x < side; x++) {
            const uint32_t s = (uint32_t)texels[hacc_pom_cell_twiddle_(x, y)] >> 8;

            hacc_pom_cell_map_note_(map, x, y, cell_texels, height_of_s(s));
        }
    }
    return true;
}

/* c wrapped into 0 .. n - 1, for any integer c. */
static inline uint32_t hacc_pom_cell_wrap_(int32_t c, uint32_t n) {
    const int32_t m = c % (int32_t)n;

    return (uint32_t)(m < 0 ? m + (int32_t)n : m);
}

/*
 * True when cell (cx, cy), wrapped round the map, or any cell within `reach` cells of it,
 * holds a level of at least `level`. reach 0 tests the cell alone; a shadow, which reads the
 * heightmap moved by up to its offset, widens by the offset in whole cells.
 */
static inline bool hacc_pom_cell_kept(const hacc_pom_cell_map_t *map,
                                      int32_t cx,
                                      int32_t cy,
                                      uint32_t level,
                                      uint32_t reach) {
    const int32_t r = (int32_t)reach;
    int32_t dy;
    int32_t dx;

    for (dy = -r; dy <= r; dy++) {
        const uint32_t row = hacc_pom_cell_wrap_(cy + dy, map->across) * map->across;

        for (dx = -r; dx <= r; dx++) {
            if (map->top[row + hacc_pom_cell_wrap_(cx + dx, map->across)] >= level) {
                return true;
            }
        }
    }
    return false;
}

/* One plane as the cell walk sees it. */
typedef struct hacc_pom_cell_plane {
    const hacc_pom_cell_map_t *map;
    float                      tiling;
    uint32_t                   level;
    uint32_t                   reach;
} hacc_pom_cell_plane_t;

/*
 * One vertex the cell walk sends. Its position is the bilinear blend of the quad's corners
 * A, B, C, D (A to C along s, A to B along t); a vertex of a whole triangle names one mesh
 * vertex four times with s = t = 0.
 *   corner  send indices of A, B, C, D: the place of each in the order the mesh is sent
 *   s, t    where the vertex lies across the quad, 0 to 1
 *   u, v    its texture coordinates, in the mesh's own units
 *   src     the send index whose light word it shows: the last vertex of its triangle
 */
typedef struct hacc_pom_cell_vtx {
    uint32_t corner[HACC_POM_CELL_QUAD_CORNERS];
    float    s;
    float    t;
    float    u;
    float    v;
    uint32_t src;
} hacc_pom_cell_vtx_t;

/* Takes one strip of `count` vertices (3 or 4) from the cell walk. */
typedef void (*hacc_pom_cell_emit_fn)(void *ctx, const hacc_pom_cell_vtx_t *vtx, uint32_t count);

/* A quad of a strip that can take cells: its corners and its cell boundaries each way. */
typedef struct hacc_pom_cell_quad {
    uint32_t corner[HACC_POM_CELL_QUAD_CORNERS];
    float    u0;
    float    u1;
    float    v0;
    float    v1;
    float    s_bound[HACC_POM_CELL_BOUNDS_MAX];
    float    t_bound[HACC_POM_CELL_BOUNDS_MAX];
    int32_t  cell_x[HACC_POM_CELL_BOUNDS_MAX];
    int32_t  cell_y[HACC_POM_CELL_BOUNDS_MAX];
    uint32_t s_count;
    uint32_t t_count;
} hacc_pom_cell_quad_t;

/* a + t (b - a), giving exactly a at t = 0 and exactly b at t = 1. */
static inline float hacc_pom_cell_lerp_(float a, float b, float t) {
    if (t >= 1.0f) {
        return b;
    }
    return shz_lerpf(a, b, t);
}

/*
 * The cell boundaries crossed going from a to b, in cell units, as places 0 to 1 along the way
 * (bound) with the cell each stretch lies in (cell). Returns the number of stretches, or 0 when
 * the way spans less than one cell or crosses more than HACC_POM_CELL_BOUNDS_MAX - 1.
 */
static inline uint32_t hacc_pom_cell_bounds_(float a, float b, float *bound, int32_t *cell) {
    const float lo = (a < b) ? a : b;
    const float hi = (a < b) ? b : a;
    const float first = shz_floorf(lo) + 1.0f;
    const float inv = shz_invf(b - a);
    uint32_t count = 0u;
    float x = first;
    float prev = lo;
    uint32_t i;

    if (hi - lo < 1.0f) {
        return 0u;
    }
    while (x < hi) {
        if (count + 2u >= HACC_POM_CELL_BOUNDS_MAX) {
            return 0u;
        }
        bound[count + 1u] = x;
        cell[count] = (int32_t)shz_floorf(prev);
        prev = x;
        count++;
        x += 1.0f;
    }
    cell[count] = (int32_t)shz_floorf(prev);
    count++;
    bound[0] = lo;
    bound[count] = hi;
    for (i = 0u; i <= count; i++) {
        bound[i] = (bound[i] - a) * inv;
    }
    if (b < a) {
        for (i = 0u; i < (count + 1u) / 2u; i++) {
            const float swap = bound[i];

            bound[i] = bound[count - i];
            bound[count - i] = swap;
        }
        for (i = 0u; i < count / 2u; i++) {
            const int32_t swap = cell[i];

            cell[i] = cell[count - 1u - i];
            cell[count - 1u - i] = swap;
        }
    }
    bound[0] = 0.0f;
    bound[count] = 1.0f;
    return count;
}

/*
 * Fill q from the quad that starts at place j of a strip (list holds its indices, base is the
 * send index of its first vertex). False when the four vertices are not a rectangle in
 * texture coordinates or the quad spans less than one cell a side.
 */
static inline bool hacc_pom_cell_quad_(const ksma_mesh_t *mesh,
                                       const uint16_t *list,
                                       uint32_t j,
                                       uint32_t base,
                                       const hacc_pom_cell_plane_t *plane,
                                       hacc_pom_cell_quad_t *q) {
    const ksma_mesh_vtx_t *a = &mesh->vtx[list[j]];
    const ksma_mesh_vtx_t *b = &mesh->vtx[list[j + 1u]];
    const ksma_mesh_vtx_t *c = &mesh->vtx[list[j + 2u]];
    const ksma_mesh_vtx_t *d = &mesh->vtx[list[j + 3u]];
    const float scale = plane->tiling * (float)plane->map->across;
    uint32_t k;

    if (a->u != b->u || c->u != d->u || a->v != c->v || b->v != d->v ||
        a->u == c->u || a->v == b->v) {
        return false;
    }
    q->s_count = hacc_pom_cell_bounds_(a->u * scale, c->u * scale, q->s_bound, q->cell_x);
    q->t_count = hacc_pom_cell_bounds_(a->v * scale, b->v * scale, q->t_bound, q->cell_y);
    if (q->s_count == 0u || q->t_count == 0u) {
        return false;
    }
    for (k = 0u; k < HACC_POM_CELL_QUAD_CORNERS; k++) {
        q->corner[k] = base + j + k;
    }
    q->u0 = a->u;
    q->u1 = c->u;
    q->v0 = a->v;
    q->v1 = b->v;
    return true;
}

/* True when the cell of stretch (i, row) of q is kept on plane. */
static inline bool hacc_pom_cell_quad_kept_(const hacc_pom_cell_quad_t *q,
                                            const hacc_pom_cell_plane_t *plane,
                                            uint32_t i,
                                            uint32_t row) {
    return hacc_pom_cell_kept(plane->map, q->cell_x[i], q->cell_y[row], plane->level,
                              plane->reach);
}

/* One vertex of a run of q at (s, t). */
static inline hacc_pom_cell_vtx_t hacc_pom_cell_run_vtx_(const hacc_pom_cell_quad_t *q,
                                                         float s,
                                                         float t) {
    hacc_pom_cell_vtx_t v;
    uint32_t k;

    for (k = 0u; k < HACC_POM_CELL_QUAD_CORNERS; k++) {
        v.corner[k] = q->corner[k];
    }
    v.s = s;
    v.t = t;
    v.u = hacc_pom_cell_lerp_(q->u0, q->u1, s);
    v.v = hacc_pom_cell_lerp_(q->v0, q->v1, t);
    v.src = q->corner[HACC_POM_CELL_QUAD_CORNERS - 1u];
    return v;
}

/*
 * Send the kept cells of q as runs: in each row of cells, each stretch of kept cells side by
 * side becomes one quad strip, in the winding of the quad's first triangle.
 */
static inline void hacc_pom_cell_emit_quad_(const hacc_pom_cell_quad_t *q,
                                            const hacc_pom_cell_plane_t *plane,
                                            hacc_pom_cell_emit_fn emit,
                                            void *ctx) {
    uint32_t row;

    for (row = 0u; row < q->t_count; row++) {
        const float t0 = q->t_bound[row];
        const float t1 = q->t_bound[row + 1u];
        uint32_t i = 0u;

        while (i < q->s_count) {
            hacc_pom_cell_vtx_t run[HACC_POM_CELL_RUN_VTX];
            uint32_t end = i;

            if (!hacc_pom_cell_quad_kept_(q, plane, i, row)) {
                i++;
                continue;
            }
            while (end + 1u < q->s_count && hacc_pom_cell_quad_kept_(q, plane, end + 1u, row)) {
                end++;
            }
            run[0] = hacc_pom_cell_run_vtx_(q, q->s_bound[i], t0);
            run[1] = hacc_pom_cell_run_vtx_(q, q->s_bound[i], t1);
            run[2] = hacc_pom_cell_run_vtx_(q, q->s_bound[end + 1u], t0);
            run[3] = hacc_pom_cell_run_vtx_(q, q->s_bound[end + 1u], t1);
            emit(ctx, run, HACC_POM_CELL_RUN_VTX);
            i = end + 1u;
        }
    }
}

/* Add the kept and the whole area of q's cells on plane, in square cells. */
static inline void hacc_pom_cell_quad_area_(const hacc_pom_cell_quad_t *q,
                                            const hacc_pom_cell_plane_t *plane,
                                            float *kept,
                                            float *total) {
    const float scale = plane->tiling * (float)plane->map->across;
    const float du = shz_fabsf((q->u1 - q->u0) * scale);
    const float dv = shz_fabsf((q->v1 - q->v0) * scale);
    uint32_t row;
    uint32_t i;

    for (row = 0u; row < q->t_count; row++) {
        const float h = (q->t_bound[row + 1u] - q->t_bound[row]) * dv;

        for (i = 0u; i < q->s_count; i++) {
            const float area = (q->s_bound[i + 1u] - q->s_bound[i]) * du * h;

            *total += area;
            if (hacc_pom_cell_quad_kept_(q, plane, i, row)) {
                *kept += area;
            }
        }
    }
}

/*
 * Send triangle number tri of a strip (list, base as for hacc_pom_cell_quad_) whole, in its
 * own winding: a triangle at an odd place has its first two vertices swapped. A triangle with
 * two equal indices has no area and is left out.
 */
static inline void hacc_pom_cell_emit_tri_(const ksma_mesh_t *mesh,
                                           const uint16_t *list,
                                           uint32_t tri,
                                           uint32_t base,
                                           hacc_pom_cell_emit_fn emit,
                                           void *ctx) {
    uint32_t place[HACC_POM_CELL_TRI_VTX] = { tri, tri + 1u, tri + 2u };
    hacc_pom_cell_vtx_t out[HACC_POM_CELL_TRI_VTX];
    uint32_t k;

    if (list[tri] == list[tri + 1u] || list[tri + 1u] == list[tri + 2u] ||
        list[tri] == list[tri + 2u]) {
        return;
    }
    if (tri & 1u) {
        place[0] = tri + 1u;
        place[1] = tri;
    }
    for (k = 0u; k < HACC_POM_CELL_TRI_VTX; k++) {
        const ksma_mesh_vtx_t *r = &mesh->vtx[list[place[k]]];
        uint32_t c;

        for (c = 0u; c < HACC_POM_CELL_QUAD_CORNERS; c++) {
            out[k].corner[c] = base + place[k];
        }
        out[k].s = 0.0f;
        out[k].t = 0.0f;
        out[k].u = r->u;
        out[k].v = r->v;
        out[k].src = base + tri + 2u;
    }
    emit(ctx, out, HACC_POM_CELL_TRI_VTX);
}

/*
 * Walk mesh's strips for one plane. With emit set, send the plane's geometry through it: the
 * kept runs of every quad that takes cells, and every other triangle whole. With kept and
 * total set, add up the kept and the whole cell area of the quads that take cells.
 */
static inline void hacc_pom_cells_walk_(const ksma_mesh_t *mesh,
                                        const hacc_pom_cell_plane_t *plane,
                                        hacc_pom_cell_emit_fn emit,
                                        void *ctx,
                                        float *kept,
                                        float *total) {
    const uint16_t *list = mesh->strips;
    const uint16_t *const end = list + mesh->strips_len;
    hacc_pom_cell_quad_t q;
    uint32_t base = 0u;

    while (list < end) {
        const uint32_t n = *list++;
        uint32_t tri = 0u;

        while (tri + HACC_POM_LIFT_STRIP_LEAD < n) {
            const bool quad_room = (tri & 1u) == 0u && tri + HACC_POM_CELL_QUAD_CORNERS <= n;

            if (quad_room && hacc_pom_cell_quad_(mesh, list, tri, base, plane, &q)) {
                if (emit) {
                    hacc_pom_cell_emit_quad_(&q, plane, emit, ctx);
                } else {
                    hacc_pom_cell_quad_area_(&q, plane, kept, total);
                }
                tri += 2u;
                continue;
            }
            if (emit) {
                hacc_pom_cell_emit_tri_(mesh, list, tri, base, emit, ctx);
            }
            tri++;
        }
        list += n;
        base += n;
    }
}

/*
 * The share of the cell-taking quads' area whose cells plane keeps, 0 to 1, or a negative
 * value when no quad of mesh can take cells. Load time.
 */
static inline float hacc_pom_cells_kept_share(const ksma_mesh_t *mesh,
                                              const hacc_pom_cell_plane_t *plane) {
    float kept = 0.0f;
    float total = 0.0f;

    hacc_pom_cells_walk_(mesh, plane, NULL, NULL, &kept, &total);
    if (total <= 0.0f) {
        return -1.0f;
    }
    return kept * shz_invf(total);
}

/*
 * Send plane's geometry through emit, one strip at a time: the kept runs of every quad that
 * takes cells, and every other triangle whole. Load time.
 */
static inline void hacc_pom_cells_walk(const ksma_mesh_t *mesh,
                                       const hacc_pom_cell_plane_t *plane,
                                       hacc_pom_cell_emit_fn emit,
                                       void *ctx) {
    hacc_pom_cells_walk_(mesh, plane, emit, ctx, NULL, NULL);
}

#endif
