/*
 * Host test of the parallax stage's pure parts and of the palette packing: which height
 * levels each step keeps (up to 16 steps), the step heights, the bank contents, the setting
 * checks, the shadow layer count, the palette entry for each format, and the lift of a mesh
 * (vertices at one position share one lift; a flat grid lifts along its face normal). For the
 * bump compare: the measured height table against the console's cut boundaries, the light
 * word of each plane's cut-out, the levels of a bump heightmap and plane skipping over them.
 * For smooth shading (hybrid/bump_smooth.h): the settings, averaged normals on a sphere, hard
 * edges on a box, the wrap rule of the direction byte, and a sweep of light directions that
 * counts the wrapping triangles of the demo's sphere and rounded crate. For cells: the cell
 * mask from a twiddled heightmap, a shadow's widening and the wrap round the map, and the cover
 * of the kept cells by a quad's runs.
 *
 * Build: gcc -std=gnu11 -Iinclude -I<sh4zam>/include -I<kosmaths>/include
 *        tests/test_hacc_pom.c -lm
 *
 * File: tests/test_hacc_pom.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "hacc/core/palette_format.h"
#include "hacc/effects/material/pbr_material.h"
#include "hacc/effects/material/pom_lift.h"
#include "hacc/hybrid/bump_smooth.h"

/* Largest difference allowed between two lifts that should match. */
#define LIFT_TOLERANCE      1e-3f

/* The test cube: 6 faces of 4 unshared vertices, 2 units wide, texture 0 to 1 a face. */
#define CUBE_FACES          6u
#define CUBE_FACE_VTX       4u
#define CUBE_VTX            (CUBE_FACES * CUBE_FACE_VTX)
#define CUBE_STRIP_WORDS    (CUBE_FACES * (1u + CUBE_FACE_VTX))
#define CUBE_CORNERS        8u

/* The test grid: GRID_N x GRID_N vertices on z = 0, one strip a row. */
#define GRID_N              4u
#define GRID_VTX            (GRID_N * GRID_N)
#define GRID_STRIP_WORDS    ((GRID_N - 1u) * (1u + 2u * GRID_N))

/* Depth of one full height in texture units, for the lift tests. */
#define DEPTH_PER_UV        0.1f

static uint32_t failures;

static ksma_mesh_vtx_t cube_vtx[CUBE_VTX];
static uint16_t cube_strips[CUBE_STRIP_WORDS];
static ksma_mesh_vtx_t grid_vtx[GRID_VTX];
static uint16_t grid_strips[GRID_STRIP_WORDS];
static uint8_t scratch[CUBE_VTX * HACC_POM_LIFT_SCRATCH_BYTES_PER_VTX + 4u]
    __attribute__((aligned(32)));

static void check(bool ok, const char *what) {
    if (!ok) {
        printf("FAIL: %s\n", what);
        failures++;
    }
}

static bool near(float a, float b) {
    return shz_fabsf(a - b) <= LIFT_TOLERANCE;
}

static bool same_vec(shz_vec3_t a, shz_vec3_t b) {
    return near(a.x, b.x) && near(a.y, b.y) && near(a.z, b.z);
}

/* Each step keeps fewer levels than the one below it, the deepest keeps all, the top some. */
static void test_step_levels(void) {
    static const uint32_t eight[8] = { 14u, 12u, 10u, 8u, 6u, 4u, 2u, 0u };
    uint32_t steps;
    uint32_t k;

    for (k = 0u; k < 8u; k++) {
        check(hacc_pbr_pom_step_level(8u, k) == eight[k], "8-step levels");
    }
    for (steps = HACC_PBR_POM_STEPS_MIN; steps <= HACC_PBR_POM_STEPS_MAX; steps++) {
        check(hacc_pbr_pom_step_level(steps, steps - 1u) == 0u, "deepest step keeps all");
        check(hacc_pbr_pom_step_level(steps, 0u) <= HACC_PBR_POM_LEVEL_TOP, "top in range");
        check(hacc_pbr_pom_step_level(steps, 0u) > 0u, "top step cuts something");
        for (k = 1u; k < steps; k++) {
            check(hacc_pbr_pom_step_level(steps, k) < hacc_pbr_pom_step_level(steps, k - 1u),
                  "levels fall with depth");
        }
    }
}

/* At 16 steps every height level is the top of exactly one plane: step k keeps 15 - k. */
static void test_sixteen_steps(void) {
    bool used[HACC_PBR_POM_HEIGHT_LEVELS] = { false };
    uint32_t k;

    check(HACC_PBR_POM_STEPS_MAX == HACC_PBR_POM_HEIGHT_LEVELS, "16 steps allowed");
    for (k = 0u; k < HACC_PBR_POM_STEPS_MAX; k++) {
        const uint32_t level = hacc_pbr_pom_step_level(HACC_PBR_POM_STEPS_MAX, k);

        check(level == HACC_PBR_POM_LEVEL_TOP - k, "16-step level is 15 - k");
        check(!used[level], "16-step levels distinct");
        used[level] = true;
    }
    for (k = 0u; k < HACC_PBR_POM_HEIGHT_LEVELS; k++) {
        check(used[k], "16 steps cover every level");
    }
}

/* Step k's level is the first level at or above the bottom of its slice of the relief. */
static void test_level_matches_height(void) {
    uint32_t steps;
    uint32_t k;

    for (steps = HACC_PBR_POM_STEPS_MIN; steps <= HACC_PBR_POM_STEPS_MAX; steps++) {
        for (k = 0u; k < steps; k++) {
            const float bottom = hacc_pbr_pom_step_height(steps, k) - 0.5f / (float)steps;
            const uint32_t level = hacc_pbr_pom_step_level(steps, k);
            const float h = (float)level / (float)HACC_PBR_POM_LEVEL_TOP;

            check(h >= bottom - 1e-5f, "kept level reaches the slice");
            if (level > 0u) {
                const float below = (float)(level - 1u) / (float)HACC_PBR_POM_LEVEL_TOP;

                check(below < bottom + 1e-5f, "level below is cut");
            }
        }
    }
}

static void test_bank_contents(void) {
    check(hacc_pbr_pom_bank_argb(5u, 4u) == HACC_PBR_POM_CUT_ARGB, "below kept level cut");
    check(hacc_pbr_pom_bank_argb(5u, 5u) == HACC_PBR_POM_KEEP_ARGB, "kept level kept");
    check(hacc_pbr_pom_bank_argb(0u, 0u) == HACC_PBR_POM_KEEP_ARGB, "bank 0 keeps all");
}

static void test_settings(void) {
    hacc_pbr_pom_t pom;

    hacc_pbr_pom_defaults(&pom);
    check(!pom.enabled, "defaults are off");
    check(hacc_pbr_pom_settings_ok(&pom), "defaults are in range");
    check(pom.shadow_layers == HACC_PBR_POM_SHADOW_LAYERS_DEFAULT, "shadow layers default");
    pom.steps = HACC_PBR_POM_STEPS_MAX;
    check(hacc_pbr_pom_settings_ok(&pom), "16 steps accepted");
    pom.steps = HACC_PBR_POM_STEPS_MAX + 1u;
    check(!hacc_pbr_pom_settings_ok(&pom), "too many steps refused");
    hacc_pbr_pom_defaults(&pom);
    pom.shadow_layers = HACC_PBR_POM_SHADOW_LAYERS_MAX + 1u;
    check(!hacc_pbr_pom_settings_ok(&pom), "too many shadow layers refused");
    hacc_pbr_pom_defaults(&pom);
    pom.height_ratio = HACC_PBR_POM_HEIGHT_RATIO_MAX + 0.1f;
    check(!hacc_pbr_pom_settings_ok(&pom), "height ratio over range refused");
    hacc_pbr_pom_defaults(&pom);
    pom.tiling = 0.0f;
    check(!hacc_pbr_pom_settings_ok(&pom), "zero tiling refused");
}

/* render_shadows is the switch; shadow_layers the count, never above steps - 1. */
static void test_shadow_count(void) {
    hacc_pbr_pom_t pom;

    hacc_pbr_pom_defaults(&pom);
    check(hacc_pbr_pom_shadow_count(&pom, 16u) == 1u, "default draws 1 shadow");
    pom.shadow_layers = 2u;
    check(hacc_pbr_pom_shadow_count(&pom, 16u) == 2u, "2 shadows at 16 steps");
    check(hacc_pbr_pom_shadow_count(&pom, 2u) == 1u, "2 steps leave room for 1 shadow");
    pom.shadow_layers = 0u;
    check(hacc_pbr_pom_shadow_count(&pom, 16u) == 0u, "0 shadow layers draws none");
    pom.shadow_layers = 2u;
    pom.render_shadows = false;
    check(hacc_pbr_pom_shadow_count(&pom, 16u) == 0u, "switch off draws none");
}

static void test_palette_pack(void) {
    check(hacc_palette_pack_as(HACC_PALETTE_ARGB4444, 0xff000000u) == 0xf000u, "4444 black");
    check(hacc_palette_pack_as(HACC_PALETTE_ARGB4444, 0x12345678u) == 0x1357u, "4444 nibbles");
    check(hacc_palette_pack_as(HACC_PALETTE_ARGB8888, 0x12345678u) == 0x12345678u, "8888");
    check(hacc_palette_pack_as(HACC_PALETTE_RGB565, 0xffffffffu) == 0xffffu, "565 white");
    check(hacc_palette_pack_as(HACC_PALETTE_ARGB1555, 0x7fffffffu) == 0x7fffu, "1555 clear");
    check(hacc_palette_pack_as(HACC_PALETTE_ARGB1555, 0x80000000u) == 0x8000u, "1555 opaque");
}

static void set_vtx(ksma_mesh_vtx_t *v, float x, float y, float z, float u, float t) {
    v->x = x;
    v->y = y;
    v->z = z;
    v->u = u;
    v->v = t;
}

/*
 * Build the cube: face f has axis f / 2 fixed at +1 or -1; its four vertices go round the
 * face's other two axes and form one strip of two triangles.
 */
static void build_cube(ksma_mesh_t *mesh) {
    static const float corner_a[CUBE_FACE_VTX] = { -1.0f, 1.0f, -1.0f, 1.0f };
    static const float corner_b[CUBE_FACE_VTX] = { -1.0f, -1.0f, 1.0f, 1.0f };
    uint32_t f;
    uint32_t k;
    uint32_t w = 0u;

    for (f = 0u; f < CUBE_FACES; f++) {
        const uint32_t axis = f / 2u;
        const float side = (f % 2u) ? 1.0f : -1.0f;

        cube_strips[w++] = (uint16_t)CUBE_FACE_VTX;
        for (k = 0u; k < CUBE_FACE_VTX; k++) {
            float p[HACC_POM_LIFT_AXES];
            const uint32_t i = f * CUBE_FACE_VTX + k;

            p[axis] = side;
            p[(axis + 1u) % HACC_POM_LIFT_AXES] = corner_a[k];
            p[(axis + 2u) % HACC_POM_LIFT_AXES] = corner_b[k];
            set_vtx(&cube_vtx[i], p[0], p[1], p[2], (corner_a[k] + 1.0f) * 0.5f,
                    (corner_b[k] + 1.0f) * 0.5f);
            cube_strips[w++] = (uint16_t)i;
        }
    }
    mesh->vtx = cube_vtx;
    mesh->strips = cube_strips;
    mesh->vtx_count = CUBE_VTX;
    mesh->strips_len = CUBE_STRIP_WORDS;
    mesh->centre[0] = 0.0f;
    mesh->centre[1] = 0.0f;
    mesh->centre[2] = 0.0f;
}

/*
 * Every vertex of the cube is a corner shared by three faces, so the three vertices at each
 * corner get one lift: along the diagonal, stretched so each face sinks by its full depth.
 * A face is 2 units for 1 texture unit, so the full depth is 2 * DEPTH_PER_UV on each axis.
 */
static void test_cube_corners(void) {
    ksma_mesh_t mesh = { 0 };
    const hacc_pom_lift_vtx_t *lifts;
    const float depth = 2.0f * DEPTH_PER_UV;
    uint32_t matched[CUBE_CORNERS] = { 0u };
    uint32_t i;

    build_cube(&mesh);
    check(hacc_pom_lift_scratch_bytes(CUBE_VTX) <= sizeof(scratch), "cube scratch fits");
    lifts = hacc_pom_lift_build(&mesh, DEPTH_PER_UV, scratch);
    for (i = 0u; i < CUBE_VTX; i++) {
        const ksma_mesh_vtx_t *v = &cube_vtx[i];
        const shz_vec3_t want = shz_vec3_init(v->x * depth, v->y * depth, v->z * depth);
        const uint32_t corner = (v->x > 0.0f ? 1u : 0u) + (v->y > 0.0f ? 2u : 0u) +
                                (v->z > 0.0f ? 4u : 0u);

        check(same_vec(lifts[i].normal, want), "cube corner lift on the diagonal");
        matched[corner]++;
    }
    for (i = 0u; i < CUBE_CORNERS; i++) {
        check(matched[i] == 3u, "three cube vertices at each corner");
    }
    for (i = 0u; i < CUBE_VTX; i++) {
        uint32_t j;

        for (j = 0u; j < CUBE_VTX; j++) {
            const bool same_place = cube_vtx[i].x == cube_vtx[j].x &&
                                    cube_vtx[i].y == cube_vtx[j].y &&
                                    cube_vtx[i].z == cube_vtx[j].z;

            if (same_place) {
                check(same_vec(lifts[i].normal, lifts[j].normal), "equal lifts at a corner");
            }
        }
    }
}

/* A flat grid on z = 0, 3 units wide for 1 texture unit, lifts along +z by 3 * depth. */
static void test_flat_grid(void) {
    ksma_mesh_t mesh = { 0 };
    const hacc_pom_lift_vtx_t *lifts;
    const float step = 1.0f;
    const float uv_step = 1.0f / (float)(GRID_N - 1u);
    const float width_per_uv = step / uv_step;
    uint32_t row;
    uint32_t col;
    uint32_t w = 0u;
    uint32_t i;

    for (row = 0u; row < GRID_N; row++) {
        for (col = 0u; col < GRID_N; col++) {
            set_vtx(&grid_vtx[row * GRID_N + col], (float)col * step, (float)row * step, 0.0f,
                    (float)col * uv_step, (float)row * uv_step);
        }
    }
    for (row = 0u; row + 1u < GRID_N; row++) {
        grid_strips[w++] = (uint16_t)(2u * GRID_N);
        for (col = 0u; col < GRID_N; col++) {
            grid_strips[w++] = (uint16_t)(row * GRID_N + col);
            grid_strips[w++] = (uint16_t)((row + 1u) * GRID_N + col);
        }
    }
    mesh.vtx = grid_vtx;
    mesh.strips = grid_strips;
    mesh.vtx_count = GRID_VTX;
    mesh.strips_len = GRID_STRIP_WORDS;
    mesh.centre[0] = 1.5f;
    mesh.centre[1] = 1.5f;
    mesh.centre[2] = -1.0f;
    lifts = hacc_pom_lift_build(&mesh, DEPTH_PER_UV, scratch);
    for (i = 0u; i < GRID_VTX; i++) {
        const shz_vec3_t want = shz_vec3_init(0.0f, 0.0f, width_per_uv * DEPTH_PER_UV);

        check(same_vec(lifts[i].normal, want), "flat grid lifts along its face normal");
    }
}

/* The level of every texel of a 4-bit heightmap shows in the mask, from either nibble. */
static void test_levels_present(void) {
    static const uint8_t texels[] = { 0x10u, 0x98u, 0xf0u, 0x0au };
    static const uint8_t flat[] = { 0x33u, 0x33u };
    uint8_t every[HACC_PBR_POM_HEIGHT_LEVELS / 2u];
    uint32_t i;

    check(hacc_pbr_pom_levels_present(texels, sizeof(texels)) == 0x8703u,
          "levels from both nibbles");
    check(hacc_pbr_pom_levels_present(flat, sizeof(flat)) == 0x0008u, "one level");
    check(hacc_pbr_pom_levels_present(texels, 0u) == 0u, "no texels, no levels");
    for (i = 0u; i < sizeof(every); i++) {
        every[i] = (uint8_t)((2u * i) | ((2u * i + 1u) << 4));
    }
    check(hacc_pbr_pom_levels_present(every, sizeof(every)) == 0xffffu, "all 16 levels");
}

/* Steps whose cut-out keeps the same texels as the drawn step above them are not drawn. */
static void test_plan_planes(void) {
    /* Bricks: mortar floor at 0 and 1, bevel at 8 to 10, brick tops at 15. */
    const uint32_t brick = (1u << 0) | (1u << 1) | (1u << 8) | (1u << 9) | (1u << 10) |
                           (1u << 15);
    static const uint8_t brick_steps[] = { 0u, 2u, 3u, 7u };
    uint8_t plane_step[HACC_PBR_POM_STEPS_MAX];
    uint32_t count;
    uint32_t k;

    count = hacc_pbr_pom_plan_planes(8u, brick, plane_step);
    check(count == sizeof(brick_steps), "brick draws 4 of 8 steps");
    for (k = 0u; k < count && k < sizeof(brick_steps); k++) {
        check(plane_step[k] == brick_steps[k], "brick keeps steps 0, 2, 3 and 7");
    }
    count = hacc_pbr_pom_plan_planes(16u, 0xffffu, plane_step);
    check(count == 16u, "every level present draws every step");
    for (k = 0u; k < count; k++) {
        check(plane_step[k] == k, "every step in order");
    }
    count = hacc_pbr_pom_plan_planes(8u, 1u << 5, plane_step);
    check(count == 1u && plane_step[0] == 5u, "one level draws one plane at its step");
    count = hacc_pbr_pom_plan_planes(8u, 1u << 15, plane_step);
    check(count == 1u && plane_step[0] == 0u, "top level only draws the top step");
    count = hacc_pbr_pom_plan_planes(8u, 0u, plane_step);
    check(count == 1u && plane_step[0] == 7u, "no levels draws only the floor");
    count = hacc_pbr_pom_plan_planes(2u, 0xffffu, plane_step);
    check(count == 2u && plane_step[0] == 0u && plane_step[1] == 1u, "2 steps both drawn");
}

/* Punch-through references the bump compare is checked under: its lowest, the default, more. */
#define BUMP_REFS           4u

/* A bump-format height ramp: one texel for each height 0 to 127, R = 0. */
static uint16_t bump_ramp[HACC_PBR_POM_BUMP_LEVELS];

static void build_bump_ramp(void) {
    uint32_t h;

    for (h = 0u; h < HACC_PBR_POM_BUMP_LEVELS; h++) {
        const uint32_t s = hacc_pbr_pom_bump_s_of_height(h);

        bump_ramp[h] = hacc_bump_pack_texel((uint8_t)s, (uint8_t)HACC_PBR_POM_BUMP_AZIMUTH);
    }
}

/*
 * The chip's punch-through decision for one bump texel under one light word, as measured:
 * the level is K1 + height(S), held at 255, and the texel is kept when the level reaches ref.
 */
static bool bump_chip_keeps(uint32_t word, uint16_t texel, uint32_t ref) {
    const uint32_t k1 = word >> 24;
    uint32_t level = k1 + hacc_pbr_pom_bump_height_of_s((uint32_t)texel >> 8);

    if (level > 255u) {
        level = 255u;
    }
    return level >= ref;
}

/* The measured height table rises by 0 or 1 a code from 0 to 127; every height has a code. */
static void test_bump_height_table(void) {
    uint32_t s;
    uint32_t h;

    check(hacc_pbr_pom_bump_height_of_s(0u) == 0u, "S 0 is height 0");
    check(hacc_pbr_pom_bump_height_of_s(255u) == HACC_PBR_POM_BUMP_LEVEL_TOP, "S 255 is 127");
    for (s = 1u; s < HACC_PBR_POM_BUMP_S_CODES; s++) {
        const uint32_t rise = hacc_pbr_pom_bump_height_of_s(s) -
                              hacc_pbr_pom_bump_height_of_s(s - 1u);

        check(rise <= 1u, "height rises by 0 or 1 a code");
    }
    for (h = 0u; h < HACC_PBR_POM_BUMP_LEVELS; h++) {
        const uint32_t code = hacc_pbr_pom_bump_s_of_height(h);

        check(hacc_pbr_pom_bump_height_of_s(code) == h, "S code stores its height");
        check(code == 0u || hacc_pbr_pom_bump_height_of_s(code - 1u) < h,
              "S code is the smallest for its height");
    }
}

/*
 * The first S code each cut keeps on the console, with ref 128, K2 128, K3 0, Q 0 and R 0
 * (rows K1 = 16 to 128 of the bump cut probe): the table must reproduce every boundary.
 */
static void test_bump_probe_boundaries(void) {
    static const uint32_t k1[] = { 16u, 32u, 48u, 64u, 80u, 96u, 112u, 128u };
    static const uint32_t first_s[] = { 178u, 142u, 110u, 82u, 58u, 37u, 18u, 0u };
    const uint32_t ref = 128u;
    uint32_t row;
    uint32_t s;

    for (row = 0u; row < sizeof(k1) / sizeof(k1[0]); row++) {
        const uint32_t word = hacc_bump_pack_oargb((uint8_t)k1[row], 128u, 0u, 0u);

        for (s = 0u; s < HACC_PBR_POM_BUMP_S_CODES; s++) {
            const uint16_t texel = hacc_bump_pack_texel((uint8_t)s, 0u);

            check(bump_chip_keeps(word, texel, ref) == (s >= first_s[row]),
                  "table matches the measured cut boundary");
        }
    }
    for (s = 0u; s < HACC_PBR_POM_BUMP_S_CODES; s++) {
        const uint32_t word = hacc_bump_pack_oargb(0u, 128u, 0u, 0u);
        const uint16_t texel = hacc_bump_pack_texel((uint8_t)s, 0u);

        check(!bump_chip_keeps(word, texel, ref), "K1 0 cuts every code at ref 128");
    }
}

/* K1 = ref - t keeps exactly the heights t and up, for every threshold and reference. */
static void test_bump_cut_word(void) {
    static const uint32_t refs[BUMP_REFS] = { 127u, 128u, 200u, 255u };
    uint32_t r;
    uint32_t t;
    uint32_t h;

    build_bump_ramp();
    for (r = 0u; r < BUMP_REFS; r++) {
        for (t = 0u; t < HACC_PBR_POM_BUMP_LEVELS; t++) {
            const uint32_t word = hacc_pbr_pom_bump_cut_word(refs[r], t);

            check((word >> 24) == refs[r] - t, "K1 is ref less the threshold");
            check(((word >> 16) & 0xffu) == HACC_PBR_POM_BUMP_K2, "K2 is 128");
            check((word & 0xffffu) == 0u, "K3 and Q are 0");
            for (h = 0u; h < HACC_PBR_POM_BUMP_LEVELS; h++) {
                check(bump_chip_keeps(word, bump_ramp[h], refs[r]) == (h >= t),
                      "cut keeps exactly the heights at or above its threshold");
            }
        }
    }
    check((hacc_pbr_pom_bump_cut_word(128u, 200u) >> 24) == 0u, "threshold above ref gives 0");
}

/* Bump levels show in the right word and bit; a full ramp fills all 128. */
static void test_bump_levels_present(void) {
    uint32_t present[HACC_PBR_POM_LEVEL_WORDS];
    uint16_t two[2];
    uint32_t i;

    build_bump_ramp();
    hacc_pbr_pom_bump_levels_present(bump_ramp, HACC_PBR_POM_BUMP_LEVELS, present);
    for (i = 0u; i < HACC_PBR_POM_LEVEL_WORDS; i++) {
        check(present[i] == 0xffffffffu, "full ramp has every level");
    }
    two[0] = bump_ramp[5];
    two[1] = bump_ramp[100];
    hacc_pbr_pom_bump_levels_present(two, 2u, present);
    check(present[0] == (1u << 5) && present[1] == 0u, "level 5 in word 0");
    check(present[2] == 0u && present[3] == (1u << (100u - 96u)), "level 100 in word 3");
    hacc_pbr_pom_bump_levels_present(two, 0u, present);
    check(present[0] == 0u && present[3] == 0u, "no texels, no levels");
}

/* Plane skipping over 128 levels, and the palette path unchanged through the shared planner. */
static void test_bump_plan_planes(void) {
    const uint32_t brick = (1u << 0) | (1u << 1) | (1u << 8) | (1u << 9) | (1u << 10) |
                           (1u << 15);
    const uint32_t brick_set[HACC_PBR_POM_LEVEL_WORDS] = { brick, 0u, 0u, 0u };
    const uint32_t ends[HACC_PBR_POM_LEVEL_WORDS] = { 1u, 0u, 0u, 1u << 31 };
    uint32_t full[HACC_PBR_POM_LEVEL_WORDS];
    uint8_t old_step[HACC_PBR_POM_STEPS_MAX];
    uint8_t new_step[HACC_PBR_POM_STEPS_MAX];
    uint32_t steps;
    uint32_t count;
    uint32_t k;

    for (steps = HACC_PBR_POM_STEPS_MIN; steps <= HACC_PBR_POM_STEPS_MAX; steps++) {
        const uint32_t old_count = hacc_pbr_pom_plan_planes(steps, brick, old_step);

        count = hacc_pbr_pom_plan_planes_set(steps, HACC_PBR_POM_LEVEL_TOP, brick_set,
                                             new_step);
        check(count == old_count, "palette plan count unchanged");
        for (k = 0u; k < count && k < old_count; k++) {
            check(new_step[k] == old_step[k], "palette plan steps unchanged");
        }
        for (k = 0u; k < steps; k++) {
            check(hacc_pbr_pom_step_level_of(HACC_PBR_POM_LEVEL_TOP, steps, k) ==
                      hacc_pbr_pom_step_level(steps, k),
                  "palette step levels unchanged");
        }
    }
    /* Heights 0 and 127 only: the top step and the floor, nothing between. */
    count = hacc_pbr_pom_plan_planes_set(8u, HACC_PBR_POM_BUMP_LEVEL_TOP, ends, new_step);
    check(count == 2u && new_step[0] == 0u && new_step[1] == 7u, "bump ends draw 2 of 8");
    check(hacc_pbr_pom_step_level_of(HACC_PBR_POM_BUMP_LEVEL_TOP, 8u, 0u) == 112u,
          "bump top step of 8 keeps 112 and up");
    build_bump_ramp();
    hacc_pbr_pom_bump_levels_present(bump_ramp, HACC_PBR_POM_BUMP_LEVELS, full);
    count = hacc_pbr_pom_plan_planes_set(16u, HACC_PBR_POM_BUMP_LEVEL_TOP, full, new_step);
    check(count == 16u, "full bump ramp draws every step");
}

/* The compare setting: palette by default, bump accepted, others refused, bump has no shadow. */
static void test_bump_settings(void) {
    hacc_pbr_pom_t pom;

    hacc_pbr_pom_defaults(&pom);
    check(pom.compare == HACC_PBR_POM_COMPARE_PALETTE, "palette compare by default");
    pom.compare = HACC_PBR_POM_COMPARE_BUMP;
    check(hacc_pbr_pom_settings_ok(&pom), "bump compare accepted");
    check(hacc_pbr_pom_shadow_count(&pom, 16u) == 0u, "bump compare draws no shadow");
    check(hacc_pbr_pom_level_top(pom.compare) == HACC_PBR_POM_BUMP_LEVEL_TOP, "bump top 127");
    pom.compare = (hacc_pbr_pom_compare_t)(HACC_PBR_POM_COMPARE_MAX + 1);
    check(!hacc_pbr_pom_settings_ok(&pom), "unknown compare refused");
}

/* One texture-size case: repeats across the surface, its widest on screen, the side expected. */
typedef struct pick_case {
    float    tiles_across;
    float    screen_px;
    uint16_t side;
} pick_case_t;

/* The same answers as pick_size in tools/bake_pbr.py, with its sizes 256, 128 and 64. */
static const pick_case_t pick_cases[] = {
    { 1.0f,  256.0f,  256u },
    { 1.0f,  255.0f,  128u },
    { 3.0f,  384.0f,  128u },
    { 3.0f,  383.0f,  64u  },
    { 3.0f,  192.0f,  64u  },
    { 3.0f,  100.0f,  64u  },
    { 0.5f,  128.0f,  256u },
    { 2.0f,  1000.0f, 256u },
    { 0.25f, 40.0f,   128u },
    { 1.0f,  0.0f,    64u  }
};

/* The material picks the largest texture size with at most one texel to a screen pixel. */
static void test_pick_texture_set(void) {
    /* Out of order on purpose: the pick must not depend on the order of the sets. */
    const hacc_pbr_texture_set_t sets[] = {
        { 128u, NULL, NULL, NULL },
        { 64u,  NULL, NULL, NULL },
        { 256u, NULL, NULL, NULL }
    };
    const uint32_t set_count = sizeof sets / sizeof sets[0];
    const uint32_t case_count = sizeof pick_cases / sizeof pick_cases[0];

    for (uint32_t i = 0u; i < case_count; i++) {
        const pick_case_t *c = &pick_cases[i];
        const hacc_pbr_texture_set_t *set =
            hacc_pbr_pick_texture_set(sets, set_count, c->tiles_across, c->screen_px);

        check(set != NULL && set->side == c->side, "texture set matches bake_pbr.py");
    }
    check(hacc_pbr_pick_texture_set(sets, 0u, 1.0f, 256.0f) == NULL, "no sets gives NULL");
}

/*
 * Smooth shading. The sphere and the rounded crate are built as examples/pbr_materials builds
 * them: a sphere of 16 slices and 12 stacks with a seam column of its own, and a box of six
 * faces of 6 x 6 cells whose edges and corners are rounded with radius 0.2.
 */
#define SMOOTH_SLICES        16u
#define SMOOTH_STACKS        12u
#define SMOOTH_ROW_VTX       (SMOOTH_SLICES + 1u)
#define SMOOTH_SPHERE_VTX    (SMOOTH_ROW_VTX * (SMOOTH_STACKS + 1u))
#define SMOOTH_SPHERE_SEND   (SMOOTH_STACKS * 2u * SMOOTH_ROW_VTX)
#define SMOOTH_SPHERE_WORDS  (SMOOTH_STACKS * (1u + 2u * SMOOTH_ROW_VTX))
#define SMOOTH_U_REPEAT      4.0f
#define SMOOTH_V_REPEAT      2.0f
#define SMOOTH_BOX_FACES     6u
#define SMOOTH_CRATE_CELLS   6u
#define SMOOTH_CRATE_HALF    0.7f
#define SMOOTH_CRATE_ROUND   0.2f
#define SMOOTH_FACE_VTX      ((SMOOTH_CRATE_CELLS + 1u) * (SMOOTH_CRATE_CELLS + 1u))
#define SMOOTH_CRATE_VTX     (SMOOTH_BOX_FACES * SMOOTH_FACE_VTX)
#define SMOOTH_CRATE_SEND    (SMOOTH_BOX_FACES * SMOOTH_CRATE_CELLS * 2u * \
                              (SMOOTH_CRATE_CELLS + 1u))
#define SMOOTH_CRATE_WORDS   (SMOOTH_BOX_FACES * SMOOTH_CRATE_CELLS * \
                              (1u + 2u * (SMOOTH_CRATE_CELLS + 1u)))
/* Smallest cosine allowed between a sphere vertex's averaged normal and the true one. */
#define SMOOTH_SPHERE_COS    0.999f
/* Light directions of the sweep: azimuth steps round the object, elevations above and below. */
#define SWEEP_AZIMUTHS       72u
#define SWEEP_ELEVATIONS     7u
#define SWEEP_ELEVATION_STEP 25.0f
#define SWEEP_WRAP           0.7f

static ksma_mesh_vtx_t sphere_vtx[SMOOTH_SPHERE_VTX];
static uint16_t sphere_strips[SMOOTH_SPHERE_WORDS];
static ksma_mesh_vtx_t crate_vtx[SMOOTH_CRATE_VTX];
static uint16_t crate_strips[SMOOTH_CRATE_WORDS];
static hacc_bump_frame_t smooth_frames[SMOOTH_CRATE_SEND];
static uint32_t smooth_words[SMOOTH_CRATE_SEND];
static uint8_t smooth_flags[SMOOTH_CRATE_VTX];
static uint8_t smooth_scratch[SMOOTH_CRATE_VTX * HACC_BUMP_SMOOTH_SCRATCH_BYTES_PER_VTX + 4u]
    __attribute__((aligned(32)));

/* The directions of one box face: its normal, and the way u and v grow across it. */
static const float box_dirs[SMOOTH_BOX_FACES][3][3] = {
    { {  0.0f,  0.0f, -1.0f }, {  1.0f, 0.0f,  0.0f }, { 0.0f, -1.0f,  0.0f } },
    { {  0.0f,  0.0f,  1.0f }, { -1.0f, 0.0f,  0.0f }, { 0.0f, -1.0f,  0.0f } },
    { {  1.0f,  0.0f,  0.0f }, {  0.0f, 0.0f,  1.0f }, { 0.0f, -1.0f,  0.0f } },
    { { -1.0f,  0.0f,  0.0f }, {  0.0f, 0.0f, -1.0f }, { 0.0f, -1.0f,  0.0f } },
    { {  0.0f,  1.0f,  0.0f }, {  1.0f, 0.0f,  0.0f }, { 0.0f,  0.0f, -1.0f } },
    { {  0.0f, -1.0f,  0.0f }, {  1.0f, 0.0f,  0.0f }, { 0.0f,  0.0f,  1.0f } }
};

/* Strips of a grid of rows by cells squares stored row after row, from record first. */
static uint16_t *put_grid(uint16_t *list, uint32_t first, uint32_t rows, uint32_t cells) {
    const uint32_t row_vtx = cells + 1u;
    uint32_t row;
    uint32_t i;

    for (row = 0u; row < rows; row++) {
        *list++ = (uint16_t)(2u * row_vtx);
        for (i = 0u; i < row_vtx; i++) {
            *list++ = (uint16_t)(first + row * row_vtx + i);
            *list++ = (uint16_t)(first + (row + 1u) * row_vtx + i);
        }
    }
    return list;
}

static void mesh_over(ksma_mesh_t *mesh, ksma_mesh_vtx_t *vtx, uint32_t vtx_count,
                      uint16_t *strips, uint32_t strips_len, uint32_t send_count) {
    mesh->vtx = vtx;
    mesh->strips = strips;
    mesh->vtx_count = vtx_count;
    mesh->strips_len = strips_len;
    mesh->send_count = send_count;
    mesh->centre[0] = 0.0f;
    mesh->centre[1] = 0.0f;
    mesh->centre[2] = 0.0f;
}

static void build_sphere(ksma_mesh_t *mesh) {
    uint32_t stack;
    uint32_t slice;

    for (stack = 0u; stack <= SMOOTH_STACKS; stack++) {
        const shz_sincos_t down = shz_sincosf((float)stack * SHZ_F_PI / (float)SMOOTH_STACKS);

        for (slice = 0u; slice <= SMOOTH_SLICES; slice++) {
            const shz_sincos_t round =
                shz_sincosf((float)slice * SHZ_F_TAU / (float)SMOOTH_SLICES);

            set_vtx(&sphere_vtx[stack * SMOOTH_ROW_VTX + slice], down.sin * round.cos,
                    down.cos, down.sin * round.sin,
                    (float)slice * SMOOTH_U_REPEAT / (float)SMOOTH_SLICES,
                    (float)stack * SMOOTH_V_REPEAT / (float)SMOOTH_STACKS);
        }
    }
    (void)put_grid(sphere_strips, 0u, SMOOTH_STACKS, SMOOTH_SLICES);
    mesh_over(mesh, sphere_vtx, SMOOTH_SPHERE_VTX, sphere_strips, SMOOTH_SPHERE_WORDS,
              SMOOTH_SPHERE_SEND);
}

/* A point q of the sharp box pulled in to round its edges, as the demo's crate does. */
static shz_vec3_t round_point(shz_vec3_t q) {
    const float inner = SMOOTH_CRATE_HALF - SMOOTH_CRATE_ROUND;
    const shz_vec3_t core = shz_vec3_init(shz_clampf(q.x, -inner, inner),
                                          shz_clampf(q.y, -inner, inner),
                                          shz_clampf(q.z, -inner, inner));
    const shz_vec3_t out = shz_vec3_normalize_safe(shz_vec3_sub(q, core));

    return shz_vec3_add(core, shz_vec3_scale(out, SMOOTH_CRATE_ROUND));
}

static void build_crate(ksma_mesh_t *mesh, bool rounded) {
    const float step = 1.0f / (float)SMOOTH_CRATE_CELLS;
    uint16_t *list = crate_strips;
    uint32_t f;

    for (f = 0u; f < SMOOTH_BOX_FACES; f++) {
        const shz_vec3_t n = shz_vec3_init(box_dirs[f][0][0], box_dirs[f][0][1],
                                           box_dirs[f][0][2]);
        const shz_vec3_t du = shz_vec3_init(box_dirs[f][1][0], box_dirs[f][1][1],
                                            box_dirs[f][1][2]);
        const shz_vec3_t dv = shz_vec3_init(box_dirs[f][2][0], box_dirs[f][2][1],
                                            box_dirs[f][2][2]);
        uint32_t row;
        uint32_t col;

        for (row = 0u; row <= SMOOTH_CRATE_CELLS; row++) {
            for (col = 0u; col <= SMOOTH_CRATE_CELLS; col++) {
                const float u = (float)col * step;
                const float v = (float)row * step;
                const shz_vec3_t on_face =
                    shz_vec3_add(n, shz_vec3_add(shz_vec3_scale(du, 2.0f * u - 1.0f),
                                                 shz_vec3_scale(dv, 2.0f * v - 1.0f)));
                shz_vec3_t p = shz_vec3_scale(on_face, SMOOTH_CRATE_HALF);

                if (rounded) {
                    p = round_point(p);
                }
                set_vtx(&crate_vtx[f * SMOOTH_FACE_VTX + row * (SMOOTH_CRATE_CELLS + 1u) + col],
                        p.x, p.y, p.z, u, v);
            }
        }
        list = put_grid(list, f * SMOOTH_FACE_VTX, SMOOTH_CRATE_CELLS, SMOOTH_CRATE_CELLS);
    }
    mesh_over(mesh, crate_vtx, SMOOTH_CRATE_VTX, crate_strips, SMOOTH_CRATE_WORDS,
              SMOOTH_CRATE_SEND);
}

/* The settings: off by default with a 60 degree limit, and the limit's range is checked. */
static void test_smooth_settings(void) {
    hacc_pbr_smooth_t smooth;

    hacc_pbr_smooth_defaults(&smooth);
    check(!smooth.enabled, "smooth shading is off by default");
    check(smooth.angle_limit == HACC_PBR_SMOOTH_ANGLE_DEFAULT, "default angle limit");
    check(HACC_PBR_SMOOTH_ANGLE_DEFAULT == 60.0f, "the default limit is 60 degrees");
    check(hacc_pbr_smooth_settings_ok(&smooth), "defaults accepted");
    smooth.angle_limit = HACC_PBR_SMOOTH_ANGLE_MAX + 1.0f;
    check(!hacc_pbr_smooth_settings_ok(&smooth), "limit above the range refused");
    smooth.angle_limit = HACC_PBR_SMOOTH_ANGLE_MIN - 1.0f;
    check(!hacc_pbr_smooth_settings_ok(&smooth), "limit below the range refused");
}

/*
 * On the sphere every sent vertex's averaged normal lies within SMOOTH_SPHERE_COS of the true
 * normal (its position), across the seam column and at the poles too, except the two pole
 * records that only sit in triangles with no area, which get zero frames.
 */
static void test_smooth_sphere(void) {
    ksma_mesh_t mesh = { 0 };
    const uint16_t *list = sphere_strips;
    const uint16_t *const end = list + SMOOTH_SPHERE_WORDS;
    float worst = 1.0f;
    uint32_t sent = 0u;
    uint32_t zero_frames = 0u;

    build_sphere(&mesh);
    check(hacc_bump_smooth_scratch_bytes(SMOOTH_SPHERE_VTX) <= sizeof(smooth_scratch),
          "sphere scratch fits");
    hacc_bump_smooth_frames(&mesh, HACC_PBR_SMOOTH_ANGLE_DEFAULT, smooth_scratch,
                            smooth_frames);
    while (list < end) {
        const uint32_t n = *list++;
        uint32_t k;

        for (k = 0u; k < n; k++) {
            const ksma_mesh_vtx_t *r = &sphere_vtx[list[k]];
            const shz_vec3_t truth = shz_vec3_normalize_safe(shz_vec3_init(r->x, r->y, r->z));
            const float c = shz_vec3_dot(truth, smooth_frames[sent].n);

            if (shz_vec3_magnitude_sqr(smooth_frames[sent].n) == 0.0f) {
                zero_frames++;
            } else if (c < worst) {
                worst = c;
            }
            sent++;
        }
        list += n;
    }
    check(sent == SMOOTH_SPHERE_SEND, "sphere sends every vertex");
    /*
     * The first record of the top strip touches no area. The last of the bottom strip does
     * too unless rounding leaves the bottom pole's records a hair apart.
     */
    check(zero_frames >= 1u && zero_frames <= 2u, "only pole records have zero frames");
    check(worst >= SMOOTH_SPHERE_COS, "sphere normals match the true normals");
    printf("smooth sphere: worst cosine to the true normal %.6f, %lu zero frames\n",
           (double)worst, (unsigned long)zero_frames);
}

/* A sharp box keeps its hard edges at 60 degrees: every vertex shows its own face's normal. */
static void test_smooth_hard_edges(void) {
    ksma_mesh_t mesh = { 0 };
    uint32_t i;

    build_crate(&mesh, false);
    hacc_bump_smooth_frames(&mesh, HACC_PBR_SMOOTH_ANGLE_DEFAULT, smooth_scratch,
                            smooth_frames);
    for (i = 0u; i < SMOOTH_CRATE_SEND; i++) {
        const uint32_t face = i / (SMOOTH_CRATE_SEND / SMOOTH_BOX_FACES);
        const shz_vec3_t want = shz_vec3_init(box_dirs[face][0][0], box_dirs[face][0][1],
                                              box_dirs[face][0][2]);

        check(same_vec(smooth_frames[i].n, want), "box face keeps its own normal");
    }
}

/* The wrap test, and the unwrap clearing K3 at every copy of a corner of a wrapping triangle. */
static void test_smooth_wrap_rule(void) {
    /*
     * Strip one sends records 0 1 2 3 4: triangles (0 1 2), (1 2 3) and (2 3 4). Strip two
     * sends records 4 5 6 again elsewhere: triangle (4 5 6). Only (1 2 3) and (2 3 4) wrap,
     * so records 1 to 4 lose K3 in both strips, and records 0, 5 and 6 keep it.
     */
    static uint16_t strips[] = { 5u, 0u, 1u, 2u, 3u, 4u, 3u, 4u, 5u, 6u };
    static const uint32_t record[8] = { 0u, 1u, 2u, 3u, 4u, 4u, 5u, 6u };
    static const uint32_t q[8] = { 10u, 20u, 30u, 250u, 40u, 40u, 60u, 80u };
    static const bool corner[7] = { false, true, true, true, true, false, false };
    ksma_mesh_vtx_t vtx[7] = { { 0 } };
    ksma_mesh_t mesh = { 0 };
    const uint32_t word = hacc_bump_pack_oargb(10u, 20u, 30u, 0u);
    uint32_t words[8];
    uint32_t i;

    check(hacc_bump_smooth_wraps(250u, 3u, 0u), "250 and 3 wrap");
    check(!hacc_bump_smooth_wraps(10u, 100u, 60u), "10 to 100 does not wrap");
    check(!hacc_bump_smooth_wraps(0u, 128u, 64u), "exactly half a turn does not wrap");
    check(hacc_bump_smooth_wraps(0u, 129u, 64u), "past half a turn wraps");
    mesh_over(&mesh, vtx, 7u, strips, sizeof(strips) / sizeof(strips[0]), 8u);
    for (i = 0u; i < 8u; i++) {
        words[i] = word | q[i];
    }
    check(hacc_bump_smooth_unwrap(&mesh, words, smooth_flags) == 2u, "two triangles wrap");
    for (i = 0u; i < 8u; i++) {
        const uint32_t k3 = (words[i] >> HACC_BUMP_LIGHT_K3_SHIFT) & HACC_BUMP_LIGHT_BYTE_MASK;

        check((k3 == 0u) == corner[record[i]], "K3 cleared at every copy of a wrapping corner");
        check((words[i] & HACC_BUMP_LIGHT_Q_MASK) == q[i], "Q kept");
        check((words[i] | HACC_BUMP_SMOOTH_K3_MASK) == (word | q[i] | HACC_BUMP_SMOOTH_K3_MASK),
              "K1 and K2 kept");
    }
}

/* Count the triangles of mesh whose smooth words wrap, over a sweep of light directions. */
static void sweep_wraps(const char *name, const ksma_mesh_t *mesh, uint32_t triangles) {
    uint32_t worst = 0u;
    uint32_t total = 0u;
    uint32_t a;
    uint32_t e;

    hacc_bump_smooth_frames(mesh, HACC_PBR_SMOOTH_ANGLE_DEFAULT, smooth_scratch,
                            smooth_frames);
    for (e = 0u; e < SWEEP_ELEVATIONS; e++) {
        const float elevation = ((float)e - (float)(SWEEP_ELEVATIONS / 2u)) *
                                SWEEP_ELEVATION_STEP;
        const shz_sincos_t up = shz_sincosf_deg(elevation);

        for (a = 0u; a < SWEEP_AZIMUTHS; a++) {
            const shz_sincos_t round = shz_sincosf_deg(360.0f * (float)a /
                                                       (float)SWEEP_AZIMUTHS);
            const shz_vec3_t light = shz_vec3_init(up.cos * round.cos, up.sin,
                                                   up.cos * round.sin);
            uint32_t wrapped;

            hacc_bump_diffuse_words(smooth_frames, mesh->send_count, light, SWEEP_WRAP, 1.0f,
                                    smooth_words);
            wrapped = hacc_bump_smooth_unwrap(mesh, smooth_words, smooth_flags);
            total += wrapped;
            if (wrapped > worst) {
                worst = wrapped;
            }
        }
    }
    printf("smooth %s: %lu triangles; wrapping triangles per light direction: worst %lu, "
           "mean %.1f over %lu directions\n", name, (unsigned long)triangles,
           (unsigned long)worst,
           (double)total / (double)(SWEEP_AZIMUTHS * SWEEP_ELEVATIONS),
           (unsigned long)(SWEEP_AZIMUTHS * SWEEP_ELEVATIONS));
    check(worst < triangles, "a sweep never wraps every triangle");
}

static void test_smooth_sweep(void) {
    ksma_mesh_t mesh = { 0 };

    build_sphere(&mesh);
    sweep_wraps("sphere", &mesh, SMOOTH_STACKS * 2u * SMOOTH_SLICES);
    build_crate(&mesh, true);
    sweep_wraps("crate", &mesh, SMOOTH_BOX_FACES * SMOOTH_CRATE_CELLS * SMOOTH_CRATE_CELLS * 2u);
}

/* The cell tests: a 32 x 32 heightmap in 8-texel cells, 4 cells across. */
#define CELL_SIDE           32u
#define CELL_TEXELS         8u
#define CELL_ACROSS         (CELL_SIDE / CELL_TEXELS)
#define CELL_LEVELS         16u
/* The level the cover tests cut at. */
#define CELL_TEST_LEVEL     9u
/* Most runs one walk of the test quad may send, and most cells along its side. */
#define CELL_RUNS_MAX       64u
#define CELL_GRID_MAX       16u

static uint8_t cell_linear[CELL_SIDE * CELL_SIDE / 2u];
static _Alignas(4) uint8_t cell_twiddled[CELL_SIDE * CELL_SIDE / 2u];

/* The level the test field gives cell (cx, cy). */
static uint32_t cell_test_level(uint32_t cx, uint32_t cy) {
    return (cx + CELL_ACROSS * cy * 3u) % CELL_LEVELS;
}

/* Set texel (x, y) of the linear 4-bit field: even x in the low nibble. */
static void cell_set_texel(uint32_t x, uint32_t y, uint32_t level) {
    uint8_t *byte = &cell_linear[(y * CELL_SIDE + x) / 2u];

    if (x & 1u) {
        *byte = (uint8_t)((*byte & 0x0fu) | (level << 4));
    } else {
        *byte = (uint8_t)((*byte & 0xf0u) | level);
    }
}

/* A field of level 0 with one texel in each cell at that cell's test level, twiddled. */
static void cell_build_field(void) {
    uint32_t cx;
    uint32_t cy;

    for (cx = 0u; cx < sizeof(cell_linear); cx++) {
        cell_linear[cx] = 0u;
    }
    for (cy = 0u; cy < CELL_ACROSS; cy++) {
        for (cx = 0u; cx < CELL_ACROSS; cx++) {
            const uint32_t x = cx * CELL_TEXELS + (cx + cy) % CELL_TEXELS;
            const uint32_t y = cy * CELL_TEXELS + (cx * 3u) % CELL_TEXELS;

            cell_set_texel(x, y, cell_test_level(cx, cy));
        }
    }
    ksma_twiddle_4bpp(cell_twiddled, cell_linear, CELL_SIDE, CELL_SIDE);
}

/* Each cell's highest level lands in its own place of the map, from a twiddled field. */
static void test_cell_mask(void) {
    hacc_pom_cell_map_t map;
    uint32_t cx;
    uint32_t cy;

    cell_build_field();
    check(hacc_pom_cell_map_pal4(&map, cell_twiddled, CELL_SIDE, CELL_TEXELS), "cell map fits");
    check(map.across == CELL_ACROSS, "cells across");
    for (cy = 0u; cy < CELL_ACROSS; cy++) {
        for (cx = 0u; cx < CELL_ACROSS; cx++) {
            const uint32_t level = cell_test_level(cx, cy);

            check(map.top[cy * CELL_ACROSS + cx] == level, "cell holds its highest level");
            check(hacc_pom_cell_kept(&map, (int32_t)cx, (int32_t)cy, level, 0u),
                  "cell kept at its level");
            if (level + 1u < CELL_LEVELS) {
                check(!hacc_pom_cell_kept(&map, (int32_t)cx, (int32_t)cy, level + 1u, 0u),
                      "cell cut above its level");
            }
        }
    }
    check(!hacc_pom_cell_map_pal4(&map, cell_twiddled, CELL_SIDE, CELL_SIDE * 2u),
          "cell larger than the map refused");
}

/* A map of level 0 with one cell at level top. */
static void cell_single_map(hacc_pom_cell_map_t *map, uint32_t cx, uint32_t cy, uint8_t top) {
    uint32_t i;

    map->across = CELL_ACROSS;
    for (i = 0u; i < CELL_ACROSS * CELL_ACROSS; i++) {
        map->top[i] = 0u;
    }
    map->top[cy * CELL_ACROSS + cx] = top;
}

/* A shadow's reach widens a kept cell to its neighbours, wrapping round the map's edges. */
static void test_cell_widening(void) {
    hacc_pom_cell_map_t map;
    hacc_pom_cells_t cells;

    cell_single_map(&map, 0u, 0u, 15u);
    check(hacc_pom_cell_kept(&map, 0, 0, 15u, 0u), "the cell itself");
    check(!hacc_pom_cell_kept(&map, 1, 0, 15u, 0u), "a neighbour without reach");
    check(hacc_pom_cell_kept(&map, 1, 1, 15u, 1u), "a diagonal neighbour with reach 1");
    check(hacc_pom_cell_kept(&map, 3, 3, 15u, 1u), "reach wraps over both edges");
    check(hacc_pom_cell_kept(&map, 3, 0, 15u, 1u), "reach wraps over one edge");
    check(!hacc_pom_cell_kept(&map, 2, 2, 15u, 1u), "two cells away is cut at reach 1");
    check(hacc_pom_cell_kept(&map, 2, 2, 15u, 2u), "two cells away is kept at reach 2");
    check(hacc_pom_cell_kept(&map, -4, 4, 15u, 0u), "tiling wraps whole maps");
    hacc_pom_cells_defaults(&cells);
    check(cells.enabled && hacc_pom_cells_settings_ok(&cells), "cell defaults in range");
    cells.cell_texels = 12u;
    check(!hacc_pom_cells_settings_ok(&cells), "cell size not a power of two refused");
    cells.cell_texels = HACC_POM_CELL_TEXELS_MAX * 2u;
    check(!hacc_pom_cells_settings_ok(&cells), "cell size over range refused");
    hacc_pom_cells_defaults(&cells);
    cells.max_kept = HACC_POM_CELL_KEPT_MAX + 1.0f;
    check(!hacc_pom_cells_settings_ok(&cells), "kept share over range refused");
}

/* What one walk sent: every run's vertices, and how many whole triangles. */
typedef struct cell_capture {
    hacc_pom_cell_vtx_t run[CELL_RUNS_MAX][HACC_POM_CELL_RUN_VTX];
    uint32_t            runs;
    uint32_t            tris;
} cell_capture_t;

static cell_capture_t capture;

/* Keep one strip from the cell walk in a cell_capture_t. */
static void cell_capture_emit(void *ctx, const hacc_pom_cell_vtx_t *vtx, uint32_t count) {
    cell_capture_t *cap = (cell_capture_t *)ctx;
    uint32_t k;

    if (count != HACC_POM_CELL_RUN_VTX) {
        cap->tris++;
        return;
    }
    if (cap->runs >= CELL_RUNS_MAX) {
        return;
    }
    for (k = 0u; k < count; k++) {
        cap->run[cap->runs][k] = vtx[k];
    }
    cap->runs++;
}

/* One quad strip, A B C D, with texture u from u0 to u1 and v from 0 to 1. */
static void cell_build_quad(ksma_mesh_t *mesh, float u0, float u1) {
    set_vtx(&grid_vtx[0], 0.0f, 0.0f, 0.0f, u0, 0.0f);
    set_vtx(&grid_vtx[1], 0.0f, 1.0f, 0.0f, u0, 1.0f);
    set_vtx(&grid_vtx[2], 1.0f, 0.0f, 0.0f, u1, 0.0f);
    set_vtx(&grid_vtx[3], 1.0f, 1.0f, 0.0f, u1, 1.0f);
    grid_strips[0] = 4u;
    grid_strips[1] = 0u;
    grid_strips[2] = 1u;
    grid_strips[3] = 2u;
    grid_strips[4] = 3u;
    mesh->vtx = grid_vtx;
    mesh->strips = grid_strips;
    mesh->vtx_count = 4u;
    mesh->strips_len = 5u;
    mesh->send_count = 4u;
    mesh->strip_count = 1u;
}

/* True when run r covers the point (u, v), in the mesh's texture units. */
static bool cell_run_covers(const hacc_pom_cell_vtx_t *r, float u, float v) {
    const float u_lo = r[0].u < r[2].u ? r[0].u : r[2].u;
    const float u_hi = r[0].u < r[2].u ? r[2].u : r[0].u;

    return u > u_lo && u < u_hi && v > r[0].v && v < r[1].v;
}

/* A run keeps the quad's shape and winding: A and B share s, A and C share t. */
static bool cell_run_shape_ok(const hacc_pom_cell_vtx_t *r) {
    const bool sides = r[0].s == r[1].s && r[2].s == r[3].s;
    const bool rows = r[0].t == r[2].t && r[1].t == r[3].t;

    return sides && rows && r[0].s < r[2].s && r[0].t < r[1].t && r[3].src == 3u;
}

/*
 * The runs of one quad cover each kept cell exactly once and no cut cell, for a quad tiled
 * `tiling` times, with u running either way, widened by reach.
 */
static void cell_check_cover(float u0, float u1, float tiling, uint32_t reach) {
    hacc_pom_cell_map_t map;
    hacc_pom_cell_plane_t plane;
    ksma_mesh_t mesh;
    const uint32_t across = (uint32_t)(tiling * (float)CELL_ACROSS);
    const float step = shz_invf((float)across);
    uint32_t kept_cells = 0u;
    uint32_t cx;
    uint32_t cy;
    uint32_t r;

    cell_build_field();
    (void)hacc_pom_cell_map_pal4(&map, cell_twiddled, CELL_SIDE, CELL_TEXELS);
    cell_build_quad(&mesh, u0, u1);
    plane.map = &map;
    plane.tiling = tiling;
    plane.level = CELL_TEST_LEVEL;
    plane.reach = reach;
    capture.runs = 0u;
    capture.tris = 0u;
    hacc_pom_cells_walk(&mesh, &plane, cell_capture_emit, &capture);
    check(capture.tris == 0u, "a qualifying quad sends no whole triangle");
    check(capture.runs > 0u && capture.runs < CELL_RUNS_MAX, "runs sent");
    for (r = 0u; r < capture.runs; r++) {
        check(cell_run_shape_ok(capture.run[r]), "run keeps the quad's shape");
    }
    check(across <= CELL_GRID_MAX, "test grid fits");
    for (cy = 0u; cy < across; cy++) {
        for (cx = 0u; cx < across; cx++) {
            const float u = ((float)cx + 0.5f) * step;
            const float v = ((float)cy + 0.5f) * step;
            const bool kept = hacc_pom_cell_kept(&map, (int32_t)cx, (int32_t)cy, plane.level,
                                                 reach);
            uint32_t hits = 0u;

            for (r = 0u; r < capture.runs; r++) {
                hits += cell_run_covers(capture.run[r], u, v) ? 1u : 0u;
            }
            check(hits == (kept ? 1u : 0u), "each kept cell covered once, no cut cell");
            kept_cells += kept ? 1u : 0u;
        }
    }
    check(near(hacc_pom_cells_kept_share(&mesh, &plane), (float)kept_cells * step * step),
          "kept share is the kept cells' area");
}

/* Geometry coverage, and a strip that is not a texture rectangle sent whole. */
static void test_cell_cover(void) {
    ksma_mesh_t mesh;
    hacc_pom_cell_map_t map;
    hacc_pom_cell_plane_t plane = { &map, 1.0f, 0u, 0u };

    cell_check_cover(0.0f, 1.0f, 1.0f, 0u);
    cell_check_cover(1.0f, 0.0f, 1.0f, 0u);
    cell_check_cover(0.0f, 1.0f, 2.0f, 0u);
    cell_check_cover(0.0f, 1.0f, 1.0f, 1u);
    cell_single_map(&map, 0u, 0u, 15u);
    cell_build_quad(&mesh, 0.0f, 1.0f);
    grid_vtx[3].u = 0.5f;
    capture.runs = 0u;
    capture.tris = 0u;
    hacc_pom_cells_walk(&mesh, &plane, cell_capture_emit, &capture);
    check(capture.runs == 0u && capture.tris == 2u, "a skewed quad is sent as 2 triangles");
    check(hacc_pom_cells_kept_share(&mesh, &plane) < 0.0f, "no qualifying quad, no share");
}

int main(void) {
    test_cell_mask();
    test_cell_widening();
    test_cell_cover();
    test_smooth_settings();
    test_smooth_sphere();
    test_smooth_hard_edges();
    test_smooth_wrap_rule();
    test_smooth_sweep();
    test_pick_texture_set();
    test_step_levels();
    test_sixteen_steps();
    test_level_matches_height();
    test_bank_contents();
    test_settings();
    test_shadow_count();
    test_levels_present();
    test_plan_planes();
    test_bump_height_table();
    test_bump_probe_boundaries();
    test_bump_cut_word();
    test_bump_levels_present();
    test_bump_plan_planes();
    test_bump_settings();
    test_palette_pack();
    test_cube_corners();
    test_flat_grid();
    if (failures != 0u) {
        printf("test_hacc_pom: %lu FAILED\n", (unsigned long)failures);
        return 1;
    }
    printf("test_hacc_pom: PASS\n");
    return 0;
}
