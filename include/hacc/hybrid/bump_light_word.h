/*
 * HACC Hybrid (optional SH-4 helper): the bump light word of a polygon, from a light.
 *
 * File: include/hacc/hybrid/bump_light_word.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * The graphics chip lights a bump-mapped polygon from one 32-bit word in its offset colour:
 * three weights K1, K2, K3 and a direction Q (see hacc_bump_pack_oargb in math/trig_bump.h).
 * This header works that word out on the SH-4 from a light direction, once for each polygon
 * and never for a vertex or a pixel. It is optional: hacc/hacc.h does not include it, and a
 * material whose light never moves can store its words at load time and leave it out.
 *
 * Every maths call is SH4ZAM's, so the header needs SH4ZAM on the include path, on the
 * Dreamcast and in a host build alike.
 *
 * How to use it:
 *   1. At load time, build one hacc_bump_frame_t for each polygon (or each flat group of
 *      polygons that share a texture direction) with hacc_bump_frame_make.
 *   2. Each frame, bring the light direction into the object's own space once, then fill
 *      one word for each polygon with hacc_bump_diffuse_words or hacc_bump_specular_words.
 *   3. Put a polygon's word in the offset colour of all three of its vertices. With flat
 *      shading or Gouraud shading alike the chip lights the triangle with one word and does
 *      not blend the words of its vertices (probe 15).
 */

#ifndef HACC_HYBRID_BUMP_LIGHT_WORD_H
#define HACC_HYBRID_BUMP_LIGHT_WORD_H

#include <stdint.h>
#include <sh4zam/shz_sh4zam.h>
#include "../math/trig_bump.h"

/*
 * Which way the bump texture's v axis counts as positive when Q is measured: 1.0f or -1.0f.
 * It depends on whether the texture generator stores a normal's y component with v running
 * down the picture or up it. If a dome-shaped bump texture lights from the side opposite
 * the light across v, change this one value. It is applied when a frame is built, so it
 * costs nothing for each word.
 */
#ifndef HACC_BUMP_LIGHT_V_SIGN
#define HACC_BUMP_LIGHT_V_SIGN       1.0f
#endif

/* The largest weight a light word can hold. */
#define HACC_BUMP_LIGHT_K_MAX        255.0f
/* Added before a weight is cut to a whole number, so it rounds to the nearest. */
#define HACC_BUMP_LIGHT_ROUND        0.5f
/* Steps of Q for one radian: Q counts 256 steps to a full turn. */
#define HACC_BUMP_LIGHT_Q_PER_RADIAN 40.7436654f
/* One full turn of Q plus the rounding half, which keeps the value positive before the cut. */
#define HACC_BUMP_LIGHT_Q_BIAS       256.5f
#define HACC_BUMP_LIGHT_Q_MASK       255u
/* A brightness factor as a whole number: this many steps stand for 1. */
#define HACC_BUMP_LIGHT_FACTOR_ONE   256.0f
#define HACC_BUMP_LIGHT_FACTOR_SHIFT 8u
/* Where each weight sits in the packed word. */
#define HACC_BUMP_LIGHT_K1_SHIFT     24u
#define HACC_BUMP_LIGHT_K2_SHIFT     16u
#define HACC_BUMP_LIGHT_K3_SHIFT     8u
#define HACC_BUMP_LIGHT_BYTE_MASK    255u

/*
 * The directions of a polygon's bump texture in the object's own space: three unit vectors
 * at right angles. u runs along the texture's u axis, v along its v axis, n is the surface
 * normal. 36 bytes, all floats, so an array of frames needs 4-byte alignment only.
 */
typedef struct hacc_bump_frame {
    shz_vec3_t u;
    shz_vec3_t v;
    shz_vec3_t n;
} hacc_bump_frame_t;

/*
 * Build the frame of one polygon. Call it at load time, not every frame.
 *   u_axis   the direction in which the texture's u coordinate grows across the polygon
 *   v_axis   the direction in which v grows; only its side of u matters, so a mirrored
 *            texture gives a mirrored frame
 *   normal   the polygon's normal
 * None of the three needs to be unit length, and u_axis need not be square to the normal.
 * A zero normal, or a u_axis along the normal, gives zero vectors, and every word made from
 * that frame then holds only its constant weight K1.
 */
/* kosmos:node
   id: hacc.bump.frame_make
   title: Bump tangent frame
   call: hacc_bump_frame_make
   stage: setup
   arg: u_axis vec3 "U axis"
   arg: v_axis vec3 "V axis"
   arg: normal vec3 "Normal"
   see: wiki/pbr-materials.md
*/
static inline hacc_bump_frame_t hacc_bump_frame_make(shz_vec3_t u_axis,
                                                     shz_vec3_t v_axis,
                                                     shz_vec3_t normal) {
    hacc_bump_frame_t f;
    shz_vec3_t along_n;
    shz_vec3_t v;

    f.n = shz_vec3_normalize_safe(normal);
    along_n = shz_vec3_scale(f.n, shz_vec3_dot(u_axis, f.n));
    f.u = shz_vec3_normalize_safe(shz_vec3_sub(u_axis, along_n));
    v = shz_vec3_cross(f.n, f.u);
    if (shz_vec3_dot(v, v_axis) < 0.0f) {
        v = shz_vec3_neg(v);
    }
    f.v = shz_vec3_scale(v, HACC_BUMP_LIGHT_V_SIGN);
    return f;
}

/* A weight from 0 to 255 as the byte the word stores, rounded to the nearest. */
static inline uint8_t hacc_bump_light_byte_(float k) {
    return (uint8_t)(int32_t)(k + HACC_BUMP_LIGHT_ROUND);
}

/*
 * The word for a unit direction dir seen from frame f. k1 is the constant weight and k23
 * the weight shared by the two direction terms, both already limited to 0..255. With e the
 * height of dir above the surface, the word holds K1 = k1, K2 = k23 sin e, K3 = k23 cos e
 * and Q = the direction of dir round the texture. sin e is the part of dir along the normal
 * and cos e the length of the part in the surface, so no angle is worked out but Q. A
 * direction below the surface counts as lying in it.
 */
static inline uint32_t hacc_bump_light_word_(const hacc_bump_frame_t *f,
                                             shz_vec3_t dir,
                                             float k1,
                                             float k23) {
    const shz_vec3_t l = shz_vec3_dot3(dir, f->u, f->v, f->n);
    const float sin_e = shz_clampf(l.z, 0.0f, 1.0f);
    const float xy2 = l.x * l.x + l.y * l.y;
    const float cos_e = (xy2 > 1e-12f)
        ? shz_fminf(xy2 * shz_inv_sqrtf_fsrra(xy2), 1.0f) : 0.0f;
    const float q_steps = shz_atan2f(l.y, l.x) * HACC_BUMP_LIGHT_Q_PER_RADIAN;
    const uint32_t q = (uint32_t)(int32_t)(q_steps + HACC_BUMP_LIGHT_Q_BIAS)
                       & HACC_BUMP_LIGHT_Q_MASK;

    return hacc_bump_pack_oargb(hacc_bump_light_byte_(k1),
                                hacc_bump_light_byte_(k23 * sin_e),
                                hacc_bump_light_byte_(k23 * cos_e),
                                (uint8_t)q);
}

/* The constant weight K1 of a diffuse word: 255 (1 - wrap) brightness, limited to 0..255. */
static inline float hacc_bump_diffuse_k1_(float wrap, float brightness) {
    return shz_clampf(HACC_BUMP_LIGHT_K_MAX * (1.0f - wrap) * brightness,
                      0.0f, HACC_BUMP_LIGHT_K_MAX);
}

/* The weight of the direction terms of a diffuse word: 255 wrap brightness, 0..255. */
static inline float hacc_bump_diffuse_k23_(float wrap, float brightness) {
    return shz_clampf(HACC_BUMP_LIGHT_K_MAX * wrap * brightness, 0.0f, HACC_BUMP_LIGHT_K_MAX);
}

/* The weight of the direction terms of a specular word: 255 strength, limited to 0..255. */
static inline float hacc_bump_specular_k23_(float strength) {
    return shz_clampf(HACC_BUMP_LIGHT_K_MAX * strength, 0.0f, HACC_BUMP_LIGHT_K_MAX);
}

/*
 * The direction half way between the light and the viewer, unit length: the direction a
 * surface must face to mirror the light into the eye. Both inputs are unit vectors that
 * point away from the surface. For a far light and a far viewer it is the same for every
 * polygon of an object, so work it out once for each draw.
 */
/* kosmos:node
   id: hacc.bump.half_vector
   title: Bump half vector
   call: hacc_bump_half_vector
   stage: pure
   arg: light_dir vec3 "Light direction" optional runtime=sun
   arg: view_dir vec3 "View direction"
   out: return vec3 "Half vector"
   see: wiki/pbr-materials.md
*/
static inline shz_vec3_t hacc_bump_half_vector(shz_vec3_t light_dir, shz_vec3_t view_dir) {
    return shz_vec3_normalize_safe(shz_vec3_add(light_dir, view_dir));
}

/*
 * The diffuse light word of one polygon: the chip then gives each pixel the level
 * (1 - wrap) + wrap * (N . L), times brightness.
 *   f           the polygon's frame
 *   light_dir   unit vector from the surface towards the light, in the frame's space
 *   wrap        0..1: 1 is plain N . L, lower values lift the dark side
 *   brightness  0..1, scales the whole word
 * Returns the packed offset colour. Cost: three dot products, one square root and one
 * arctangent, about 1 microsecond (estimate).
 */
/* kosmos:node
   id: hacc.bump.diffuse_word
   title: Bump diffuse word
   call: hacc_bump_diffuse_word
   stage: pure
   arg: f runtime
   arg: light_dir vec3 "Light direction" optional runtime=sun
   arg: wrap float "Wrap" min=0 max=1 default=1
   arg: brightness float "Brightness" min=0 max=1 default=1
   out: return int "Light word"
   see: wiki/pbr-materials.md
*/
static inline uint32_t hacc_bump_diffuse_word(const hacc_bump_frame_t *f,
                                              shz_vec3_t light_dir,
                                              float wrap,
                                              float brightness) {
    return hacc_bump_light_word_(f, light_dir,
                                 hacc_bump_diffuse_k1_(wrap, brightness),
                                 hacc_bump_diffuse_k23_(wrap, brightness));
}

/*
 * The specular light word of one polygon: the chip then gives each pixel the level
 * strength * (N . H), with H the direction half way between light and viewer.
 *   f          the polygon's frame
 *   light_dir  unit vector from the surface towards the light, in the frame's space
 *   view_dir   unit vector from the surface towards the viewer, in the frame's space
 *   strength   0..1
 * Returns the packed offset colour, with K1 = 0.
 */
/* kosmos:node
   id: hacc.bump.specular_word
   title: Bump specular word
   call: hacc_bump_specular_word
   stage: pure
   arg: f runtime
   arg: light_dir vec3 "Light direction" optional runtime=sun
   arg: view_dir vec3 "View direction"
   arg: strength float "Strength" min=0 max=1 default=1
   out: return int "Light word"
   see: wiki/pbr-materials.md
*/
static inline uint32_t hacc_bump_specular_word(const hacc_bump_frame_t *f,
                                               shz_vec3_t light_dir,
                                               shz_vec3_t view_dir,
                                               float strength) {
    return hacc_bump_light_word_(f, hacc_bump_half_vector(light_dir, view_dir),
                                 0.0f, hacc_bump_specular_k23_(strength));
}

/*
 * Scale the three weights of a packed word by factor (0..1) and keep its direction Q. Use
 * it to dim a word that was worked out earlier, for example one stored at load time.
 * Whole-number work only: factor is taken in steps of 1/256 and each weight rounds down.
 */
/* kosmos:node
   id: hacc.bump.word_attenuate
   title: Bump word attenuate
   call: hacc_bump_word_attenuate
   stage: pure
   arg: word int "Light word"
   arg: factor float "Factor" min=0 max=1 default=1
   out: return int "Light word"
   see: wiki/pbr-materials.md
*/
static inline uint32_t hacc_bump_word_attenuate(uint32_t word, float factor) {
    const float steps = shz_clampf(factor, 0.0f, 1.0f) * HACC_BUMP_LIGHT_FACTOR_ONE;
    const uint32_t f = (uint32_t)(steps + HACC_BUMP_LIGHT_ROUND);
    const uint32_t k1 = (word >> HACC_BUMP_LIGHT_K1_SHIFT) & HACC_BUMP_LIGHT_BYTE_MASK;
    const uint32_t k2 = (word >> HACC_BUMP_LIGHT_K2_SHIFT) & HACC_BUMP_LIGHT_BYTE_MASK;
    const uint32_t k3 = (word >> HACC_BUMP_LIGHT_K3_SHIFT) & HACC_BUMP_LIGHT_BYTE_MASK;

    return hacc_bump_pack_oargb((uint8_t)((k1 * f) >> HACC_BUMP_LIGHT_FACTOR_SHIFT),
                                (uint8_t)((k2 * f) >> HACC_BUMP_LIGHT_FACTOR_SHIFT),
                                (uint8_t)((k3 * f) >> HACC_BUMP_LIGHT_FACTOR_SHIFT),
                                (uint8_t)(word & HACC_BUMP_LIGHT_BYTE_MASK));
}

/*
 * How much of a point light reaches a surface: 1 / (1 + d^2 / r^2), from 1 at the light to
 * a half at distance r.
 *   dist_sqr    the squared distance from the surface to the light
 *   inv_r_sqr   1 / r^2, worked out once for the light (shz_invf), so nothing is divided here
 */
static inline float hacc_bump_point_falloff(float dist_sqr, float inv_r_sqr) {
    return shz_invf_fsrra(shz_fmaf(dist_sqr, inv_r_sqr, 1.0f));
}

/*
 * The diffuse light word of one polygon lit by a point light. The direction runs from the
 * polygon's centre to the light, and the brightness falls with distance as in
 * hacc_bump_point_falloff.
 *   f           the polygon's frame
 *   centre      the polygon's centre, in the frame's space
 *   light_pos   the light's position, in the same space
 *   inv_r_sqr   1 / r^2 for the light's half-brightness distance r
 *   wrap, brightness   as in hacc_bump_diffuse_word
 * A polygon wider than its distance to the light still gets one flat direction, so keep
 * polygons near a light small. A light exactly at the centre gives K1 only.
 */
static inline uint32_t hacc_bump_diffuse_word_point(const hacc_bump_frame_t *f,
                                                    shz_vec3_t centre,
                                                    shz_vec3_t light_pos,
                                                    float inv_r_sqr,
                                                    float wrap,
                                                    float brightness) {
    const shz_vec3_t to_light = shz_vec3_sub(light_pos, centre);
    const float dist_sqr = shz_vec3_magnitude_sqr(to_light);
    const shz_vec3_t dir = shz_vec3_scale(to_light, shz_inv_sqrtf(dist_sqr));
    const float lit = brightness * hacc_bump_point_falloff(dist_sqr, inv_r_sqr);

    return hacc_bump_light_word_(f, dir,
                                 hacc_bump_diffuse_k1_(wrap, lit),
                                 hacc_bump_diffuse_k23_(wrap, lit));
}

/*
 * Fill one diffuse word for each of count polygons lit by one far light.
 *   frames      count frames, in the object's own space
 *   light_dir   unit vector towards the light, brought into that space once by the caller
 *   wrap, brightness   as in hacc_bump_diffuse_word
 *   words       receives count packed offset colours
 * The two weights that do not depend on the polygon are worked out once, so each polygon
 * costs three dot products, one square root, one arctangent and the packing.
 */
static inline void hacc_bump_diffuse_words(const hacc_bump_frame_t *frames,
                                           uint32_t count,
                                           shz_vec3_t light_dir,
                                           float wrap,
                                           float brightness,
                                           uint32_t *words) {
    const float k1 = hacc_bump_diffuse_k1_(wrap, brightness);
    const float k23 = hacc_bump_diffuse_k23_(wrap, brightness);
    uint32_t i;

    for (i = 0u; i < count; i++) {
        words[i] = hacc_bump_light_word_(&frames[i], light_dir, k1, k23);
    }
}

/*
 * Fill one specular word for each of count polygons, for a far light and a far viewer.
 *   frames      count frames, in the object's own space
 *   half_dir    from hacc_bump_half_vector, with both directions in that space
 *   strength    0..1
 *   words       receives count packed offset colours
 */
static inline void hacc_bump_specular_words(const hacc_bump_frame_t *frames,
                                            uint32_t count,
                                            shz_vec3_t half_dir,
                                            float strength,
                                            uint32_t *words) {
    const float k23 = hacc_bump_specular_k23_(strength);
    uint32_t i;

    for (i = 0u; i < count; i++) {
        words[i] = hacc_bump_light_word_(&frames[i], half_dir, 0.0f, k23);
    }
}

/*
 * Fill one diffuse word for each of count polygons lit by one point light.
 *   frames      count frames, in the object's own space
 *   centres     count polygon centres, in the same space
 *   light_pos   the light's position, brought into that space once by the caller
 *   inv_r_sqr   1 / r^2 for the light's half-brightness distance r
 *   wrap, brightness   as in hacc_bump_diffuse_word
 *   words       receives count packed offset colours
 * Each polygon also costs one inverse square root and one reciprocal for its own direction
 * and distance.
 */
static inline void hacc_bump_diffuse_words_point(const hacc_bump_frame_t *frames,
                                                 const shz_vec3_t *centres,
                                                 uint32_t count,
                                                 shz_vec3_t light_pos,
                                                 float inv_r_sqr,
                                                 float wrap,
                                                 float brightness,
                                                 uint32_t *words) {
    uint32_t i;

    for (i = 0u; i < count; i++) {
        words[i] = hacc_bump_diffuse_word_point(&frames[i], centres[i], light_pos, inv_r_sqr,
                                                wrap, brightness);
    }
}

#endif
