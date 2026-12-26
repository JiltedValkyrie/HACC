/*
 * HACC Material: a lit surface material drawn as layers over a mesh's own triangles.
 *
 * A material is a set of tiling textures (128 x 128 or 256 x 256) and a list of layers. Each
 * layer draws the whole mesh once with one polygon header: the first in the opaque list,
 * where it writes depth, and the rest in the translucent list at the same depth, where each
 * one changes only the pixels on which this mesh is the nearest thing. It is never a
 * full-screen pass.
 *
 * Parallax occlusion (optional). A material can switch on a parallax stage (def->pom, see
 * hacc_pbr_pom_t), which makes the surface look deep: stones stand proud, nearer stones hide
 * the ones behind them, and the gaps sink. It is the same material with the same layers; the
 * switch changes how they are drawn. The surface is drawn as `steps` stacked planes, each the
 * mesh moved along its normal to one height of the relief:
 *   - The deepest plane is drawn by the material's opaque layer, as without parallax.
 *   - Every nearer plane first draws a cut-out (punch-through list): the 4-bit height texture
 *     read through a palette bank that keeps the texels at least as high as that plane. The
 *     cut-outs write depth, so each pixel ends up holding the nearest plane that is solid
 *     there: the first hit of a ray marched down through the height field. With the bump
 *     compare (pom.compare) the height texture is a bump texture instead, and each cut-out
 *     carries its plane's threshold in its light word: 128 height levels and no palette.
 *   - Then every layer of the material (albedo, bump, grain...) is drawn again on every
 *     plane with the depth test "equal", so each pixel takes its colour and its lighting from
 *     the texture coordinates of the plane it shows. That is the shifted look feeding the
 *     albedo and the bump layers, as the parallax coordinates do in a shader.
 *   - Self-shadow (optional): a dark copy of the cut-out of one or two of the nearest planes
 *     (shadow_layers), moved across the texture towards the light, darkens what lies deeper
 *     than its plane: the tops of the relief cast their shadows into the gaps.
 * The planes are cut hard, one step of the relief at a time, so a step's edge can show as a
 * line on a gentle slope; more steps make the lines finer (16 steps give every height level
 * its own plane). The stage does not write a depth offset for each pixel (Unreal's pixel
 * depth offset): an object pushed into the surface cuts it at the real planes. The stage
 * needs a mesh that bulges outwards round its centre (a box, a sphere, a wall), because each
 * plane is moved along the normal pointing away from it. Vertices at the same position share
 * one movement (pom_lift.h), so where faces meet the planes bend round the edge and stay
 * closed: on a box the deeper planes are smaller boxes.
 *
 * How to use it:
 *   1. Load time: fill a hacc_pbr_material_def_t (hacc_pbr_def_surface for wood, stone and
 *      brick, hacc_pbr_def_ground for ground); to add parallax, call hacc_pbr_def_enable_pom
 *      and change def->pom's settings. Then call hacc_pbr_material_init, which uploads the
 *      textures and compiles the headers.
 *   2. Load time, for each mesh: hacc_pbr_mesh_bake writes the vertex streams. With parallax
 *      on, hacc_pbr_mesh_bake_flat dresses a mesh in the plain look of the same material
 *      (one plane, no cut-outs), so one material and one upload serve both looks; pick the
 *      look by which mesh you draw. hacc_pbr_material_set_steps changes the step count
 *      without uploading again.
 *      hacc_pbr_material_set_bump_filter switches the bump layers between point and
 *      bilinear filtering. A bump texture baked with mipmaps (bake_pbr.py --mips) is read as
 *      a chain at the level bias probe 14 found exact; hacc_pbr_material_set_bump_mipmap and
 *      hacc_pbr_material_set_mip_bias change that.
 *   3. When the light moves: hacc_pbr_mesh_set_word or hacc_pbr_mesh_set_words.
 *   4. Each frame: load the transform matrix, fold the projection into it
 *      (ksma_meshr_xmtrx_apply), and call hacc_pbr_draw_opaque inside the opaque list,
 *      hacc_pbr_draw_punch inside the punch-through list (parallax only) and
 *      hacc_pbr_draw_layers inside the translucent list, under the same matrix each time.
 *
 * What the program must set up:
 *   - pvr_init_params_t.autosort_disabled = 1, so the translucent list keeps the order the
 *     layers are sent in. KallistiOS has no call that reads this setting back, so it cannot
 *     be checked here. With sorting off the program must also send its other translucent
 *     objects back to front itself.
 *   - A vertex buffer large enough: every layer stores the mesh in it again.
 *   - With parallax: a punch-through list (a bin size in pvr_init_params_t.opb_sizes), the
 *     punch-through reference set to 1..255 (core/punch_through.h) and the palette format
 *     chosen (core/palette_format.h), all before hacc_pbr_material_init.
 *
 * Global chip state. Without parallax the layers touch none: no colour clamp, no palette, no
 * fog. With parallax the material reads palette banks 48 to 63, which hacc_pbr_material_init
 * fills (the same contents for every material, so several materials share them), packed in
 * the palette format the frame has chosen. It never writes the palette format itself. With
 * the bump compare it reads no palette, and needs the punch-through reference at 127 or more.
 *
 * File: include/hacc/effects/material/pbr_material.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_FX_PBR_MATERIAL_H
#define HACC_FX_PBR_MATERIAL_H

#include <stdbool.h>
#include <stdint.h>
#include "../../core/types.h"
#include "../../math/trig_bump.h"

/* Most textures one material holds, and most layers it draws. */
#define HACC_PBR_TEXTURES_MAX 4u
#define HACC_PBR_LAYERS_MAX   12u

/* A layer that uses no texture names this slot. */
#define HACC_PBR_NO_TEXTURE   0xffu

/*
 * Light words for a light that does not move, from the measured table of the bump unit:
 * K1 + K2 sin S + K3 cos S cos(R - q). q is the light's direction round the texture, 256
 * steps to a turn. KEY, DAY, DUSK and NIGHT are diffuse words (light 50, 60, 12 and 35
 * degrees above the surface).
 */
#define HACC_PBR_WORD_KEY(q)   hacc_bump_pack_oargb(102u, 117u, 98u, (q))
#define HACC_PBR_WORD_DAY(q)   hacc_bump_pack_oargb(102u, 133u, 77u, (q))
#define HACC_PBR_WORD_DUSK(q)  hacc_bump_pack_oargb(77u, 37u, 175u, (q))
#define HACC_PBR_WORD_NIGHT(q) hacc_bump_pack_oargb(166u, 51u, 73u, (q))

/*
 * How far the diffuse light wraps round each material, 0 to 1: the level is
 * (1 - wrap) + wrap * N.L. Pass it to the routine that works out a diffuse light word.
 */
#define HACC_PBR_WRAP_WOOD    0.45f
#define HACC_PBR_WRAP_STONE   0.7f
#define HACC_PBR_WRAP_BRICK   0.8f
#define HACC_PBR_WRAP_GROUND  0.4f

/* How often the ground's fine grain and its slow colour drift repeat across one base tile. */
#define HACC_PBR_GROUND_DETAIL_UV 4.0f
#define HACC_PBR_GROUND_MACRO_UV  0.25f

/*
 * The parallax settings, named as the pins of Unreal's ParallaxOcclusionMapping node, with
 * the range each accepts and its default.
 *   height_ratio     the depth of the relief, as a fraction of one texture tile's width
 *   steps            how many planes the relief is cut into (Unreal's min and max steps,
 *                    fixed here, since the chip cannot pick a count for each pixel)
 *   reference_plane  where the mesh's own surface sits inside the relief: 0 at the bottom
 *                    (the relief stands out of the mesh), 1 at the top (it sinks into it).
 *                    Use 0 on a closed object that bulges outwards all round (a box, a
 *                    rock, a pillar): the solid deepest plane is the mesh itself, so the
 *                    object keeps its whole outline and the relief stands proud past its
 *                    edges. Leave room for that in the bounding sphere (the planes reach
 *                    height_ratio / tiling texture tiles further). Use 1 on a surface with
 *                    nothing seen past its edges (a wall, a floor, a road): the relief stays
 *                    behind the surface. On a closed object, 1 eats the edges: where the
 *                    relief is low, the sky shows through.
 *   render_shadows   whether the relief shadows itself: the switch. Off, no shadow layer is
 *                    drawn or stored, whatever shadow_layers says
 *   shadow_layers    with render_shadows on, how many dark layers are drawn, 0 to 2. They
 *                    come from the nearest planes (the tops of the relief), which cast the
 *                    shadows that show in the gaps. Never more than steps - 1
 *   shadow_offset    how far a shadow falls, in texture tiles
 *   tiling           how often the textures repeat across one unit of the mesh's texture
 *                    coordinates on the parallax planes
 *   compare          how a plane's cut-out decides which texels stand above it (see
 *                    hacc_pbr_pom_compare_t): a 4-bit palette heightmap with 16 levels, or a
 *                    bump-format heightmap with 128 levels
 * The light vector is not a setting: it comes from the diffuse light word of each triangle.
 */
#define HACC_PBR_POM_HEIGHT_RATIO_MIN         0.0f
#define HACC_PBR_POM_HEIGHT_RATIO_MAX         0.5f
#define HACC_PBR_POM_HEIGHT_RATIO_DEFAULT     0.05f
#define HACC_PBR_POM_STEPS_MIN                2u
#define HACC_PBR_POM_STEPS_MAX                16u
#define HACC_PBR_POM_STEPS_DEFAULT            8u
#define HACC_PBR_POM_REFERENCE_PLANE_MIN      0.0f
#define HACC_PBR_POM_REFERENCE_PLANE_MAX      1.0f
#define HACC_PBR_POM_REFERENCE_PLANE_DEFAULT  1.0f
#define HACC_PBR_POM_RENDER_SHADOWS_MIN       false
#define HACC_PBR_POM_RENDER_SHADOWS_MAX       true
#define HACC_PBR_POM_RENDER_SHADOWS_DEFAULT   true
#define HACC_PBR_POM_SHADOW_LAYERS_MIN        0u
#define HACC_PBR_POM_SHADOW_LAYERS_MAX        2u
#define HACC_PBR_POM_SHADOW_LAYERS_DEFAULT    1u
#define HACC_PBR_POM_SHADOW_OFFSET_MIN        0.0f
#define HACC_PBR_POM_SHADOW_OFFSET_MAX        0.25f
#define HACC_PBR_POM_SHADOW_OFFSET_DEFAULT    0.02f
#define HACC_PBR_POM_TILING_MIN               0.125f
#define HACC_PBR_POM_TILING_MAX               16.0f
#define HACC_PBR_POM_TILING_DEFAULT           1.0f

/*
 * How each plane's cut-out tests the height of a texel (the `compare` setting).
 *   PALETTE  the heightmap is a 4-bit palette texture (16 levels). Each plane reads it through
 *            a palette bank (48 to 63) that turns the levels at or above the plane opaque.
 *   BUMP     the heightmap is a bump-format texture (128 levels) whose elevation angle S holds
 *            the height. The chip's bump unit turns it into a level of K1 + f(S), and the
 *            punch-through alpha test keeps the texels whose level reaches the reference. Each
 *            plane carries its own K1 in its cut-out's light word, so no palette is used.
 *            Shadow layers are not drawn in this mode (see hacc_pbr_pom_shadow_count).
 */
typedef enum hacc_pbr_pom_compare {
    HACC_PBR_POM_COMPARE_PALETTE = 0,
    HACC_PBR_POM_COMPARE_BUMP
} hacc_pbr_pom_compare_t;

#define HACC_PBR_POM_COMPARE_MIN              HACC_PBR_POM_COMPARE_PALETTE
#define HACC_PBR_POM_COMPARE_MAX              HACC_PBR_POM_COMPARE_BUMP
#define HACC_PBR_POM_COMPARE_DEFAULT          HACC_PBR_POM_COMPARE_PALETTE

/* Height levels in a height texture: one 4-bit palette index a texel. */
#define HACC_PBR_POM_HEIGHT_LEVELS            16u
#define HACC_PBR_POM_LEVEL_TOP                (HACC_PBR_POM_HEIGHT_LEVELS - 1u)

/*
 * The palette banks of the parallax stage, one for each height level: bank FIRST + b keeps
 * the texels of level b and higher. 16 entries a bank.
 */
#define HACC_PBR_POM_BANK_FIRST               48u
#define HACC_PBR_POM_BANK_ENTRIES             16u

/* Colour of a kept texel (opaque black) and of a cut one (clear). */
#define HACC_PBR_POM_KEEP_ARGB                0xff000000u
#define HACC_PBR_POM_CUT_ARGB                 0x00000000u

/*
 * The bump compare (HACC_PBR_POM_COMPARE_BUMP). A bump-format heightmap texel holds the height
 * as its elevation angle S (upper byte) with the direction R (lower byte) 0. Every cut-out's
 * light word has K2 = 128, K3 = 0 and Q = 0, so the chip's level is K1 + f(S), where f is the
 * measured table hacc_pbr_pom_bump_height_of_s: 0 at S = 0, rising by 0 or 1 a code, 127 at
 * S = 240 and above. So f(S) is the height, 0 to 127, and every height has an S code.
 */
#define HACC_PBR_POM_BUMP_LEVELS              128u
#define HACC_PBR_POM_BUMP_LEVEL_TOP           (HACC_PBR_POM_BUMP_LEVELS - 1u)
#define HACC_PBR_POM_BUMP_K2                  128u
#define HACC_PBR_POM_BUMP_K3                  0u
#define HACC_PBR_POM_BUMP_Q                   0u
#define HACC_PBR_POM_BUMP_AZIMUTH             0u
#define HACC_PBR_POM_BUMP_S_CODES             256u

/* Words of a set of height levels, one bit a level, large enough for either compare. */
#define HACC_PBR_POM_LEVEL_WORDS              (HACC_PBR_POM_BUMP_LEVELS / 32u)

/* A cut-out in the bump compare is black with a full alpha, so the level alone is tested. */
#define HACC_PBR_POM_BUMP_CUT_ARGB            0xff000000u

/* How dark a step's shadow is: the alpha it blends black with, 0x66 being 0.4. */
#define HACC_PBR_POM_SHADOW_ALPHA             0x66u
#define HACC_PBR_POM_SHADOW_ARGB              ((uint32_t)HACC_PBR_POM_SHADOW_ALPHA << 24)

/* What one layer does. R0 is the colour buffer the screen is made from. */
typedef enum hacc_pbr_layer_kind {
    /* Opaque list. R0 = texture. Writes depth. One textured layer. */
    HACC_PBR_LAYER_ALBEDO = 0,
    /* R0 = R0 * bump level. The level comes from the layer's light word. Textured. */
    HACC_PBR_LAYER_BUMP_MUL,
    /* R0 = R0 * texture, with the layer's own texture coordinate scale. Textured. */
    HACC_PBR_LAYER_TEX_MUL,
    /* R0 = clamp(R0 + bump level). A soft sheen. Textured. */
    HACC_PBR_LAYER_BUMP_ADD,
    /* R0 = R0 * colour. Untextured. */
    HACC_PBR_LAYER_COL_MUL,
    /* R0 = clamp(R0 + colour). Untextured. */
    HACC_PBR_LAYER_COL_ADD,
    /*
     * Tinted lit. R0 = colour * bump level, with the level from the layer's light word.
     * Textured (a bump texture). It gives a lit surface in a flat colour from one translucent
     * layer and no albedo texture: plastic, painted parts, or a colour picked for each mesh.
     * It replaces R0 on the surface's own pixels, so it hides every layer before it; put it
     * straight after the opaque layer. On the console each channel came out within 1 step of
     * 255 of colour * level.
     */
    HACC_PBR_LAYER_BUMP_TINT,
    /*
     * Opaque list. R0 = colour. Writes depth. Untextured. The first layer of a material that
     * has no albedo texture, such as one whose colour comes from a tinted lit layer.
     */
    HACC_PBR_LAYER_COL_BASE,
    /*
     * R0 = clamp(2 * R0 * bump level). The bump multiply with twice the gain, so a texel in
     * full light shows up to twice its albedo: a strong light, or a dark albedo, without a
     * separate brightening layer. Textured (a bump texture).
     */
    HACC_PBR_LAYER_BUMP_MUL2
} hacc_pbr_layer_kind_t;

/* Which light word a bump layer shows. Each kind is set for a whole mesh at once. */
typedef enum hacc_pbr_word {
    HACC_PBR_WORD_NONE = 0,
    HACC_PBR_WORD_DIFFUSE,
    HACC_PBR_WORD_SPECULAR,
    HACC_PBR_WORD_RIM
} hacc_pbr_word_t;

/*
 * One texture as the bake tool writes it: ready for the chip, so twiddled or VQ-compressed
 * data is stored that way already, with its mipmap chain if it has one.
 *   data    the texels, on a 32-byte boundary
 *   bytes   size of data, a multiple of 32
 *   fmt     KallistiOS format flags, for example PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED |
 *           PVR_TXRFMT_VQ_ENABLE, or PVR_TXRFMT_BUMP | PVR_TXRFMT_TWIDDLED
 *   w, h    size in texels
 *   filter  KallistiOS texture filter. A bump texture that is not twiddled must use
 *           PVR_FILTER_NONE: bilinear on it hangs the chip. Bilinear on a twiddled bump
 *           texture works on the console (probe 14, 64 to 256 texels); give bump textures
 *           PVR_FILTER_NONE here and switch with hacc_pbr_material_set_bump_filter
 *   mipmap  true when data holds a mipmap chain. A bump chain must be twiddled and square;
 *           it is read at HACC_PBR_BUMP_MIP_BIAS_DEFAULT, and
 *           hacc_pbr_material_set_bump_mipmap and _set_mip_bias change that after init.
 *           A parallax heightmap never has one
 */
typedef struct hacc_pbr_texture_src {
    const void *data;
    uint32_t    bytes;
    int         fmt;
    uint16_t    w;
    uint16_t    h;
    int         filter;
    bool        mipmap;
} hacc_pbr_texture_src_t;

/*
 * The parallax stage of a material: a switch and its settings (see the HACC_PBR_POM_*
 * constants for what each means and the range it takes).
 *   enabled    the switch. Off, the material draws as it does without parallax and every
 *              other field is ignored
 *   heightmap  the relief, twiddled, read with PVR_FILTER_NONE, no mipmaps. With the palette
 *              compare a 4-bit palette index texture (PVR_TXRFMT_PAL4BPP): level 0 is the
 *              lowest point, level 15 the highest. With the bump compare a bump texture
 *              (PVR_TXRFMT_BUMP) holding the height in S (see HACC_PBR_POM_BUMP_LEVELS).
 *              tools/bake_pbr.py writes the 4-bit one for each material
 */
typedef struct hacc_pbr_pom {
    bool                   enabled;
    hacc_pbr_texture_src_t heightmap;
    float                  height_ratio;
    uint32_t               steps;
    float                  reference_plane;
    bool                   render_shadows;
    uint32_t               shadow_layers;
    float                  shadow_offset;
    float                  tiling;
    hacc_pbr_pom_compare_t compare;
} hacc_pbr_pom_t;

/*
 * Smooth shading of the bump layers, a material setting applied after hacc_pbr_material_init
 * with hacc_pbr_material_set_smooth.
 *   enabled      on: Gouraud shading on the bump layers, for one light word for each vertex
 *                (hybrid/bump_smooth.h); off: flat shading. Probe 15 measured that the chip
 *                does not blend a bump polygon's light word across a triangle, with Gouraud
 *                or flat: each triangle shows one word. So this setting does not smooth the
 *                light; it is kept for that measurement and changes nothing in the picture.
 *                A material that never calls hacc_pbr_material_set_smooth keeps the
 *                KallistiOS default, Gouraud on
 *   angle_limit  degrees: triangles round a point are only averaged when their normals
 *                differ by no more than this, so a box keeps its hard edges. Pass it to
 *                hacc_bump_smooth_frames
 */
#define HACC_PBR_SMOOTH_ANGLE_MIN             0.0f
#define HACC_PBR_SMOOTH_ANGLE_MAX             180.0f
#define HACC_PBR_SMOOTH_ANGLE_DEFAULT         60.0f

typedef struct hacc_pbr_smooth {
    bool  enabled;
    float angle_limit;
} hacc_pbr_smooth_t;

/* Set the smooth shading settings to their defaults: off, with a 60 degree angle limit. */
/* kosmos:node
   id: hacc.pbr.smooth_defaults
   title: PBR smooth defaults
   call: hacc_pbr_smooth_defaults
   stage: setup
   arg: smooth runtime
*/
static inline void hacc_pbr_smooth_defaults(hacc_pbr_smooth_t *smooth) {
    smooth->enabled = false;
    smooth->angle_limit = HACC_PBR_SMOOTH_ANGLE_DEFAULT;
}

/* True when the angle limit lies in HACC_PBR_SMOOTH_ANGLE_MIN to _MAX. */
static inline bool hacc_pbr_smooth_settings_ok(const hacc_pbr_smooth_t *smooth) {
    return smooth->angle_limit >= HACC_PBR_SMOOTH_ANGLE_MIN &&
           smooth->angle_limit <= HACC_PBR_SMOOTH_ANGLE_MAX;
}

/*
 * One layer of a material definition.
 *   kind      what the layer does
 *   texture   index into the definition's textures, or HACC_PBR_NO_TEXTURE
 *   uv_scale  the mesh's texture coordinates are multiplied by this for the layer
 *   argb      the colour of a colour layer or of a tinted lit layer (its alpha is not used);
 *             ignored by the other kinds
 *   word      which light word a bump layer shows; HACC_PBR_WORD_NONE for the other kinds
 */
typedef struct hacc_pbr_layer_def {
    hacc_pbr_layer_kind_t kind;
    uint8_t               texture;
    float                 uv_scale;
    uint32_t              argb;
    hacc_pbr_word_t       word;
} hacc_pbr_layer_def_t;

/*
 * A material definition: its textures, its layers in drawing order, and its parallax stage.
 * culling is the KallistiOS culling mode for every textured layer (PVR_CULLING_NONE always
 * draws right; culling the faces that point away saves the chip work on a closed mesh).
 */
typedef struct hacc_pbr_material_def {
    hacc_pbr_texture_src_t textures[HACC_PBR_TEXTURES_MAX];
    uint32_t               texture_count;
    hacc_pbr_layer_def_t   layers[HACC_PBR_LAYERS_MAX];
    uint32_t               layer_count;
    int                    culling;
    hacc_pbr_pom_t         pom;
} hacc_pbr_material_def_t;

/*
 * Most texels a texture may put on one screen pixel. Above one, the chip reads texels it
 * then skips, and the texture cache thrashes. tools/bake_pbr.py picks sizes by the same rule.
 */
#define HACC_PBR_MAX_TEXELS_PER_PIXEL 1.0f

/*
 * One size of a material's textures, as a game offers it.
 *   side    width and height of the textures in texels (they are square)
 *   albedo  the colour texture
 *   bump    the bump texture
 *   height  the parallax heightmap, or NULL when the material has no parallax stage
 */
typedef struct hacc_pbr_texture_set {
    uint16_t                      side;
    const hacc_pbr_texture_src_t *albedo;
    const hacc_pbr_texture_src_t *bump;
    const hacc_pbr_texture_src_t *height;
} hacc_pbr_texture_set_t;

/* True when side texels repeated tiles_across times fit screen_px pixels at the limit above. */
static inline bool hacc_pbr_texture_side_fits_(uint32_t side, float tiles_across,
                                               float screen_px) {
    return (float)side * tiles_across <= screen_px * HACC_PBR_MAX_TEXELS_PER_PIXEL;
}

/*
 * Pick, at load time, which size of a material's textures to build it from.
 *   sets          the sizes the game offers, in any order
 *   count         how many there are
 *   tiles_across  how often the texture repeats across the surface
 *   screen_px     the widest the surface gets on screen, in pixels
 * Returns the largest set that puts at most HACC_PBR_MAX_TEXELS_PER_PIXEL texels on a pixel,
 * or the smallest set when none does (also when screen_px is 0 or less). Returns NULL only
 * when count is 0. A set with the same side as an earlier one is never picked over it.
 */
static inline const hacc_pbr_texture_set_t *hacc_pbr_pick_texture_set(
    const hacc_pbr_texture_set_t *sets, uint32_t count, float tiles_across, float screen_px) {
    const hacc_pbr_texture_set_t *best_fit = NULL;
    const hacc_pbr_texture_set_t *smallest = NULL;

    for (uint32_t i = 0u; i < count; i++) {
        const hacc_pbr_texture_set_t *set = &sets[i];

        if (smallest == NULL || set->side < smallest->side) {
            smallest = set;
        }
        if (!hacc_pbr_texture_side_fits_(set->side, tiles_across, screen_px)) {
            continue;
        }
        if (best_fit == NULL || set->side > best_fit->side) {
            best_fit = set;
        }
    }
    if (best_fit != NULL) {
        return best_fit;
    }
    return smallest;
}

/* Set every parallax setting to its default, with the stage switched off and no heightmap. */
/* kosmos:node
   id: hacc.pbr.pom_defaults
   title: PBR POM defaults
   call: hacc_pbr_pom_defaults
   stage: setup
   arg: pom runtime
*/
static inline void hacc_pbr_pom_defaults(hacc_pbr_pom_t *pom) {
    const hacc_pbr_texture_src_t none = { 0 };

    pom->enabled = false;
    pom->heightmap = none;
    pom->height_ratio = HACC_PBR_POM_HEIGHT_RATIO_DEFAULT;
    pom->steps = HACC_PBR_POM_STEPS_DEFAULT;
    pom->reference_plane = HACC_PBR_POM_REFERENCE_PLANE_DEFAULT;
    pom->render_shadows = HACC_PBR_POM_RENDER_SHADOWS_DEFAULT;
    pom->shadow_layers = HACC_PBR_POM_SHADOW_LAYERS_DEFAULT;
    pom->shadow_offset = HACC_PBR_POM_SHADOW_OFFSET_DEFAULT;
    pom->tiling = HACC_PBR_POM_TILING_DEFAULT;
    pom->compare = HACC_PBR_POM_COMPARE_DEFAULT;
}

/* True when a float setting lies in [lo, hi]. */
static inline bool hacc_pbr_pom_in_range_(float value, float lo, float hi) {
    return value >= lo && value <= hi;
}

/* True when every parallax setting lies in its range. Says nothing about the heightmap. */
static inline bool hacc_pbr_pom_settings_ok(const hacc_pbr_pom_t *pom) {
    if (pom->steps < HACC_PBR_POM_STEPS_MIN || pom->steps > HACC_PBR_POM_STEPS_MAX) {
        return false;
    }
    if (pom->shadow_layers > HACC_PBR_POM_SHADOW_LAYERS_MAX) {
        return false;
    }
    if (pom->compare != HACC_PBR_POM_COMPARE_PALETTE &&
        pom->compare != HACC_PBR_POM_COMPARE_BUMP) {
        return false;
    }
    if (!hacc_pbr_pom_in_range_(pom->height_ratio, HACC_PBR_POM_HEIGHT_RATIO_MIN,
                                HACC_PBR_POM_HEIGHT_RATIO_MAX)) {
        return false;
    }
    if (!hacc_pbr_pom_in_range_(pom->reference_plane, HACC_PBR_POM_REFERENCE_PLANE_MIN,
                                HACC_PBR_POM_REFERENCE_PLANE_MAX)) {
        return false;
    }
    if (!hacc_pbr_pom_in_range_(pom->shadow_offset, HACC_PBR_POM_SHADOW_OFFSET_MIN,
                                HACC_PBR_POM_SHADOW_OFFSET_MAX)) {
        return false;
    }
    return hacc_pbr_pom_in_range_(pom->tiling, HACC_PBR_POM_TILING_MIN,
                                  HACC_PBR_POM_TILING_MAX);
}

/*
 * The lowest height level step `step` of `steps` keeps, 1 to 15. Step 0 is the nearest
 * plane, at the top of the relief, and step steps - 1 the deepest. Step k stands for the
 * slice of the relief centred at height 1 - (k + 0.5) / steps, so it keeps the levels at
 * or above the bottom of that slice: ceil(15 * (steps - 1 - k) / steps). The deepest step
 * keeps every level (0) and is drawn solid. At 16 steps (one for each height level) step k
 * keeps level 15 - k and up, so the 15 cut-outs use 15 different banks and each height level
 * is the top of exactly one plane. Usable on the host.
 */
static inline uint32_t hacc_pbr_pom_step_level(uint32_t steps, uint32_t step) {
    const uint32_t below = steps - 1u - step;

    return (HACC_PBR_POM_LEVEL_TOP * below + steps - 1u) / steps;
}

/*
 * hacc_pbr_pom_step_level for a heightmap whose highest level is `top`: 15 for the palette
 * compare, 127 for the bump compare. ceil(top * (steps - 1 - step) / steps). Usable on the
 * host.
 */
static inline uint32_t hacc_pbr_pom_step_level_of(uint32_t top, uint32_t steps, uint32_t step) {
    const uint32_t below = steps - 1u - step;

    return (top * below + steps - 1u) / steps;
}

/* The highest height level of a compare mode: 15 for the palette, 127 for the bump compare. */
static inline uint32_t hacc_pbr_pom_level_top(hacc_pbr_pom_compare_t compare) {
    if (compare == HACC_PBR_POM_COMPARE_BUMP) {
        return HACC_PBR_POM_BUMP_LEVEL_TOP;
    }
    return HACC_PBR_POM_LEVEL_TOP;
}

/*
 * The height of step `step` of `steps`, 0 at the bottom of the relief and 1 at the top:
 * the middle of its slice. Usable on the host.
 */
/* kosmos:node
   id: hacc.pbr.pom_step_height
   title: PBR POM step height
   call: hacc_pbr_pom_step_height
   stage: pure
   arg: steps int "Steps" min=1 max=16 default=4
   arg: step int "Step" min=0 max=15 default=0
   out: return float "Height"
*/
static inline float hacc_pbr_pom_step_height(uint32_t steps, uint32_t step) {
    return 1.0f - ((float)step + 0.5f) / (float)steps;
}

/*
 * The number of shadow layers pom draws over `steps` planes: none with render_shadows off,
 * else shadow_layers, but never more than the steps - 1 planes that have a cut-out. Shadow
 * layer s belongs to plane s, counted from the nearest. The bump compare draws none: its
 * cut-out's alpha is a ramp of the height, not an on/off mask, so a translucent dark copy of
 * it would shade the whole plane by height instead of casting a shadow. Usable on the host.
 */
static inline uint32_t hacc_pbr_pom_shadow_count(const hacc_pbr_pom_t *pom, uint32_t steps) {
    if (!pom->render_shadows || steps < HACC_PBR_POM_STEPS_MIN) {
        return 0u;
    }
    if (pom->compare == HACC_PBR_POM_COMPARE_BUMP) {
        return 0u;
    }
    if (pom->shadow_layers > steps - 1u) {
        return steps - 1u;
    }
    return pom->shadow_layers;
}

/*
 * The height levels that occur in a 4-bit heightmap: bit L is set when some texel has level
 * L. texels holds two texels a byte, in any order. Usable on the host.
 * Cost: one pass over the bytes, stopping early once all 16 levels are seen.
 */
static inline uint32_t hacc_pbr_pom_levels_present(const uint8_t *texels, uint32_t bytes) {
    const uint32_t all = (1u << HACC_PBR_POM_HEIGHT_LEVELS) - 1u;
    uint32_t present = 0u;
    uint32_t i;

    for (i = 0u; i < bytes && present != all; i++) {
        present |= 1u << (texels[i] & HACC_PBR_POM_LEVEL_TOP);
        present |= 1u << (texels[i] >> 4);
    }
    return present;
}

/* The levels from lo up to, but not including, hi, as bits. */
static inline uint32_t hacc_pbr_pom_level_span_(uint32_t lo, uint32_t hi) {
    return ((1u << hi) - 1u) & ~((1u << lo) - 1u);
}

/*
 * Which of `steps` steps are drawn as planes, for a heightmap whose levels are `present`
 * (hacc_pbr_pom_levels_present). A step is drawn only when its cut-out keeps some level the
 * nearer drawn steps do not; a step that would keep exactly the same texels as the drawn step
 * above it is left out. The texels of that step then show on the next deeper drawn plane, so
 * a wall made of identical slices is drawn by fewer, deeper slices. The last drawn plane is
 * the floor: the deepest step, or an earlier step when no level lies below it. plane_step
 * receives the step number of each drawn plane, nearest first; the count is returned (1 to
 * steps). Usable on the host.
 */
static inline uint32_t hacc_pbr_pom_plan_planes_set(uint32_t steps,
                                                    uint32_t top,
                                                    const uint32_t *present,
                                                    uint8_t *plane_step);

static inline uint32_t hacc_pbr_pom_plan_planes(uint32_t steps,
                                                uint32_t present,
                                                uint8_t *plane_step) {
    uint32_t set[HACC_PBR_POM_LEVEL_WORDS] = { present, 0u, 0u, 0u };

    return hacc_pbr_pom_plan_planes_set(steps, HACC_PBR_POM_LEVEL_TOP, set, plane_step);
}

/* The bits from lo up to, but not including, hi, within one 32-bit word (lo < hi <= 32). */
static inline uint32_t hacc_pbr_pom_word_span_(uint32_t lo, uint32_t hi) {
    const uint32_t below_hi = (hi >= 32u) ? 0xffffffffu : ((1u << hi) - 1u);

    return below_hi & ~((1u << lo) - 1u);
}

/* True when the level set holds any level from lo up to, but not including, hi. */
static inline bool hacc_pbr_pom_set_any_(const uint32_t *set, uint32_t lo, uint32_t hi) {
    while (lo < hi) {
        const uint32_t word = lo >> 5;
        const uint32_t word_end = (word + 1u) << 5;
        const uint32_t end = (hi < word_end) ? hi : word_end;
        const uint32_t base = word << 5;

        if ((set[word] & hacc_pbr_pom_word_span_(lo - base, end - base)) != 0u) {
            return true;
        }
        lo = end;
    }
    return false;
}

/*
 * hacc_pbr_pom_plan_planes for either compare. present is a set of height levels, bit L of
 * word L / 32 set when level L occurs (HACC_PBR_POM_LEVEL_WORDS words), and top is the
 * highest level (hacc_pbr_pom_level_top). With top 15 and only the first word used it gives
 * the same planes as hacc_pbr_pom_plan_planes. Usable on the host.
 */
static inline uint32_t hacc_pbr_pom_plan_planes_set(uint32_t steps,
                                                    uint32_t top,
                                                    const uint32_t *present,
                                                    uint8_t *plane_step) {
    uint32_t above = top + 1u;
    uint32_t count = 0u;
    uint32_t step;

    for (step = 0u; step + 1u < steps; step++) {
        const uint32_t level = hacc_pbr_pom_step_level_of(top, steps, step);

        if (level < above && hacc_pbr_pom_set_any_(present, level, above)) {
            plane_step[count] = (uint8_t)step;
            count++;
            above = level;
            /* No level lies below this step: the deeper steps add nothing, it is the floor. */
            if (!hacc_pbr_pom_set_any_(present, 0u, level)) {
                return count;
            }
        }
    }
    plane_step[count] = (uint8_t)(steps - 1u);
    return count + 1u;
}

/*
 * The height of a bump-format heightmap texel's S code, 0 to 127: the level the chip's bump
 * unit adds to K1 for that S with K2 = 128, K3 = 0 and Q = 0, measured on the console (the
 * level read back at K1 = 64, less 64, plus the one the read-back loses). It rises by 0 or 1
 * a code, so every height has a code. Usable on the host.
 */
static inline uint32_t hacc_pbr_pom_bump_height_of_s(uint32_t s) {
    static const uint8_t height[HACC_PBR_POM_BUMP_S_CODES] = {
          0,   1,   2,   3,   4,   5,   6,   7,   7,   8,   9,  10,  11,  12,  13,  14,
         14,  15,  16,  17,  18,  19,  20,  21,  21,  22,  23,  24,  25,  26,  27,  28,
         28,  29,  30,  31,  31,  32,  33,  34,  34,  35,  36,  37,  38,  39,  39,  40,
         40,  41,  42,  43,  44,  45,  45,  46,  46,  47,  48,  49,  49,  50,  51,  52,
         52,  53,  53,  54,  55,  56,  56,  57,  57,  58,  59,  60,  60,  61,  62,  62,
         62,  63,  64,  65,  65,  66,  67,  67,  67,  68,  69,  69,  70,  71,  71,  72,
         72,  73,  73,  74,  74,  75,  76,  76,  76,  77,  78,  78,  79,  79,  80,  80,
         80,  81,  82,  82,  83,  83,  84,  84,  84,  85,  85,  86,  86,  87,  87,  88,
         88,  89,  89,  90,  90,  91,  91,  92,  93,  93,  94,  94,  95,  95,  96,  96,
         97,  97,  98,  98,  99,  99, 100, 100, 101, 101, 102, 102, 102, 103, 103, 104,
        104, 105, 105, 106, 106, 106, 107, 107, 108, 108, 109, 109, 109, 110, 110, 110,
        111, 111, 112, 112, 112, 113, 113, 113, 114, 114, 114, 115, 115, 115, 115, 116,
        116, 117, 117, 117, 117, 118, 118, 118, 119, 119, 119, 120, 120, 120, 120, 120,
        121, 121, 121, 122, 122, 122, 122, 122, 123, 123, 123, 123, 123, 124, 124, 124,
        124, 125, 125, 125, 125, 125, 125, 125, 126, 126, 126, 126, 126, 126, 126, 126,
        127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127,
    };

    return height[s & (HACC_PBR_POM_BUMP_S_CODES - 1u)];
}

/*
 * The S code that stores height `h` (0 to 127) in a bump-format heightmap: the smallest S
 * whose height is h or more. Heights above 127 give 255. Usable on the host; for bakers and
 * tests, not for a frame (it scans up to 256 codes).
 */
static inline uint32_t hacc_pbr_pom_bump_s_of_height(uint32_t h) {
    uint32_t s;

    for (s = 0u; s < HACC_PBR_POM_BUMP_S_CODES; s++) {
        if (hacc_pbr_pom_bump_height_of_s(s) >= h) {
            return s;
        }
    }
    return HACC_PBR_POM_BUMP_S_CODES - 1u;
}

/*
 * The height levels that occur in a bump-format heightmap of `count` 16-bit texels, in any
 * order: bit L of present[L / 32] is set when some texel has height L. present receives
 * HACC_PBR_POM_LEVEL_WORDS words. Usable on the host. Cost: one pass over the texels.
 */
static inline void hacc_pbr_pom_bump_levels_present(const uint16_t *texels,
                                                    uint32_t count,
                                                    uint32_t *present) {
    uint32_t i;

    for (i = 0u; i < HACC_PBR_POM_LEVEL_WORDS; i++) {
        present[i] = 0u;
    }
    for (i = 0u; i < count; i++) {
        const uint32_t level = hacc_pbr_pom_bump_height_of_s((uint32_t)texels[i] >> 8);

        present[level >> 5] |= 1u << (level & 31u);
    }
}

/*
 * The light word of a cut-out in the bump compare that keeps the texels of height `keep` and
 * up, under punch-through reference `ref` (127 to 255). The chip keeps a texel when its level
 * K1 + height reaches ref, so K1 = ref - keep keeps exactly height >= keep. keep above ref
 * is clamped to ref (K1 = 0). Usable on the host.
 */
static inline uint32_t hacc_pbr_pom_bump_cut_word(uint32_t ref, uint32_t keep) {
    const uint32_t k1 = (keep >= ref) ? 0u : (ref - keep);

    return hacc_bump_pack_oargb((uint8_t)k1, (uint8_t)HACC_PBR_POM_BUMP_K2,
                                (uint8_t)HACC_PBR_POM_BUMP_K3, (uint8_t)HACC_PBR_POM_BUMP_Q);
}

/* The palette entry of height level `level` in the bank that keeps level `keep` and up. */
static inline uint32_t hacc_pbr_pom_bank_argb(uint32_t keep, uint32_t level) {
    if (level >= keep) {
        return HACC_PBR_POM_KEEP_ARGB;
    }
    return HACC_PBR_POM_CUT_ARGB;
}

/*
 * Add one layer to the end of def. Returns false when the definition is full.
 */
static inline bool hacc_pbr_def_add_layer(hacc_pbr_material_def_t *def,
                                          hacc_pbr_layer_kind_t kind,
                                          uint8_t texture,
                                          float uv_scale,
                                          uint32_t argb,
                                          hacc_pbr_word_t word) {
    hacc_pbr_layer_def_t *layer;

    if (def->layer_count >= HACC_PBR_LAYERS_MAX) {
        return false;
    }
    layer = &def->layers[def->layer_count];
    layer->kind = kind;
    layer->texture = texture;
    layer->uv_scale = uv_scale;
    layer->argb = argb;
    layer->word = word;
    def->layer_count++;
    return true;
}

/*
 * Switch the parallax stage of def on, with heightmap as the relief and every setting at its
 * default. Change def->pom's settings afterwards to taste. Call after one of the hacc_pbr_def_
 * fill functions, which switch it off.
 */
static inline void hacc_pbr_def_enable_pom(hacc_pbr_material_def_t *def,
                                           const hacc_pbr_texture_src_t *heightmap) {
    hacc_pbr_pom_defaults(&def->pom);
    def->pom.enabled = true;
    def->pom.heightmap = *heightmap;
}

/*
 * Fill def with the two-layer surface that wood, dry stone and brick share: the albedo
 * texture, then a multiply by the bump level under the diffuse light word. The materials
 * differ in their textures and in how far the light wraps (HACC_PBR_WRAP_*). 2 textured
 * layers. Further layers (a sheen, a wet look) can be added with hacc_pbr_def_add_layer.
 * Parallax is off.
 */
static inline void hacc_pbr_def_surface(hacc_pbr_material_def_t *def,
                                        const hacc_pbr_texture_src_t *albedo,
                                        const hacc_pbr_texture_src_t *bump,
                                        int culling) {
    def->textures[0] = *albedo;
    def->textures[1] = *bump;
    def->texture_count = 2u;
    def->layer_count = 0u;
    def->culling = culling;
    hacc_pbr_pom_defaults(&def->pom);
    (void)hacc_pbr_def_add_layer(def, HACC_PBR_LAYER_ALBEDO, 0u, 1.0f, HACC_COL_WHITE,
                                 HACC_PBR_WORD_NONE);
    (void)hacc_pbr_def_add_layer(def, HACC_PBR_LAYER_BUMP_MUL, 1u, 1.0f, HACC_COL_BLACK,
                                 HACC_PBR_WORD_DIFFUSE);
}

/*
 * Fill def with the four-layer ground: the base colour, a multiply by a fine grain tile that
 * repeats 4 times across the base, a multiply by a slow colour drift that repeats once
 * every 4 base tiles, then a multiply by the bump level. 4 textured layers. Parallax is off.
 */
static inline void hacc_pbr_def_ground(hacc_pbr_material_def_t *def,
                                       const hacc_pbr_texture_src_t *base,
                                       const hacc_pbr_texture_src_t *detail,
                                       const hacc_pbr_texture_src_t *macro,
                                       const hacc_pbr_texture_src_t *bump,
                                       int culling) {
    def->textures[0] = *base;
    def->textures[1] = *detail;
    def->textures[2] = *macro;
    def->textures[3] = *bump;
    def->texture_count = 4u;
    def->layer_count = 0u;
    def->culling = culling;
    hacc_pbr_pom_defaults(&def->pom);
    (void)hacc_pbr_def_add_layer(def, HACC_PBR_LAYER_ALBEDO, 0u, 1.0f, HACC_COL_WHITE,
                                 HACC_PBR_WORD_NONE);
    (void)hacc_pbr_def_add_layer(def, HACC_PBR_LAYER_TEX_MUL, 1u, HACC_PBR_GROUND_DETAIL_UV,
                                 HACC_COL_WHITE, HACC_PBR_WORD_NONE);
    (void)hacc_pbr_def_add_layer(def, HACC_PBR_LAYER_TEX_MUL, 2u, HACC_PBR_GROUND_MACRO_UV,
                                 HACC_COL_WHITE, HACC_PBR_WORD_NONE);
    (void)hacc_pbr_def_add_layer(def, HACC_PBR_LAYER_BUMP_MUL, 3u, 1.0f, HACC_COL_BLACK,
                                 HACC_PBR_WORD_DIFFUSE);
}

/*
 * Fill def with the two-layer painted surface: a flat opaque base, then a tinted lit layer
 * that replaces it with argb times the bump level under the diffuse light word. It needs one
 * bump texture and no albedo texture. 1 untextured and 1 textured layer. Parallax is off.
 *   bump           the bump texture
 *   bump_uv_scale  how often the bump texture repeats across one unit of the mesh's
 *                  texture coordinates
 *   argb           the surface colour
 */
static inline void hacc_pbr_def_painted(hacc_pbr_material_def_t *def,
                                        const hacc_pbr_texture_src_t *bump,
                                        float bump_uv_scale,
                                        uint32_t argb,
                                        int culling) {
    def->textures[0] = *bump;
    def->texture_count = 1u;
    def->layer_count = 0u;
    def->culling = culling;
    hacc_pbr_pom_defaults(&def->pom);
    (void)hacc_pbr_def_add_layer(def, HACC_PBR_LAYER_COL_BASE, HACC_PBR_NO_TEXTURE, 1.0f,
                                 HACC_COL_BLACK, HACC_PBR_WORD_NONE);
    (void)hacc_pbr_def_add_layer(def, HACC_PBR_LAYER_BUMP_TINT, 0u, bump_uv_scale, argb,
                                 HACC_PBR_WORD_DIFFUSE);
}

/* True for the layer kinds that read a bump texture and carry a light word. */
static inline bool hacc_pbr_kind_is_bump(hacc_pbr_layer_kind_t kind) {
    return kind == HACC_PBR_LAYER_BUMP_MUL || kind == HACC_PBR_LAYER_BUMP_ADD ||
           kind == HACC_PBR_LAYER_BUMP_TINT || kind == HACC_PBR_LAYER_BUMP_MUL2;
}

/* True for the layer kinds that read no texture. */
static inline bool hacc_pbr_kind_is_colour(hacc_pbr_layer_kind_t kind) {
    return kind == HACC_PBR_LAYER_COL_MUL || kind == HACC_PBR_LAYER_COL_ADD ||
           kind == HACC_PBR_LAYER_COL_BASE;
}

/* True for the layer kinds drawn in the opaque list. */
static inline bool hacc_pbr_kind_is_opaque(hacc_pbr_layer_kind_t kind) {
    return kind == HACC_PBR_LAYER_ALBEDO || kind == HACC_PBR_LAYER_COL_BASE;
}

#ifdef _arch_dreamcast
#include <kos.h>
#include <sh4zam/shz_sh4zam.h>
#include "sh4der_sqsend.h"
#include "../../core/lib_compat.h"
#include "sh4der_dense.h"
#include "ksma_mesh_ram.h"
#include "pom_lift.h"
#include "../../core/palette_format.h"
#include "../../core/punch_through.h"
#include "../../math/blend_alu.h"
#include "../../math/sample.h"
#include "../../math/mip_blur.h"

/* The KallistiOS texture format bits that name the pixel format, and their bump value. */
#define HACC_PBR_FMT_PIXEL_MASK (7 << 27)

/* The alpha byte of a packed colour at its largest. */
#define HACC_PBR_ALPHA_FULL     0xff000000u

/* Texture sources and layer buffers must sit on this boundary, in bytes. */
#define HACC_PBR_ALIGN_MASK     31u

/* Where a vertex's u, v, colour and offset colour sit among its four carried stream words. */
#define HACC_PBR_ATTR_U         0u
#define HACC_PBR_ATTR_V         1u
#define HACC_PBR_ATTR_ARGB      2u
#define HACC_PBR_ATTR_OARGB     3u

/* The direction byte of a light word, and the angle one step of it turns. */
#define HACC_PBR_WORD_DIR_MASK  0xffu
#define HACC_PBR_WORD_DIR_STEP  (SHZ_F_TAU / 256.0f)

/* Where the user clip mode sits in a polygon header's first word. */
#define HACC_PBR_CLIP_SHIFT     16u

/* A strip's first two vertices complete no triangle. */
#define HACC_PBR_STRIP_LEAD     2u

/*
 * Mipmap level bias (the header's D-adjust): a higher bias picks a smaller level sooner.
 * At 1.0 (KallistiOS's default) the chip reads a level one step too large at 1:2 and 1:4;
 * at 2.0 it reads the level whose texels match the pixels at every scale (probe 14). Bump
 * layers with a mipmap chain start at HACC_PBR_BUMP_MIP_BIAS_DEFAULT; colour layers keep
 * KallistiOS's 1.0 unless set with hacc_pbr_material_set_mip_bias.
 */
#define HACC_PBR_MIP_BIAS_MIN           PVR_MIPBIAS_0_25
#define HACC_PBR_MIP_BIAS_MAX           PVR_MIPBIAS_3_75
#define HACC_PBR_BUMP_MIP_BIAS_DEFAULT  PVR_MIPBIAS_2_00

/* A header's texture address: bits 20 to 0 of its third word, in 8-byte units. */
#define HACC_PBR_TXR_ADDR_MASK          0x001fffffu
#define HACC_PBR_TXR_ADDR_UNIT          8u

/* Bytes in one texel of a bump texture. */
#define HACC_PBR_BUMP_TEXEL_BYTES       2u

/* One compiled layer: its header and what the mesh bake needs to know about it. */
typedef struct hacc_pbr_layer {
    pvr_poly_hdr_t        hdr;
    hacc_pbr_layer_kind_t kind;
    hacc_pbr_word_t       word;
    float                 uv_scale;
    uint32_t              argb;
    /* A bump layer whose texture is a mipmap chain: texture addresses of the chain's start
     * and of its largest level, as the header's third word holds them. */
    bool                  mip_chain;
    uint32_t              chain_addr;
    uint32_t              top_addr;
} hacc_pbr_layer_t;

/*
 * A material ready to draw. Filled by hacc_pbr_material_init; read it, do not write it.
 *   step_hdr    with parallax: each layer's header for the nearer planes (depth "equal";
 *               an opaque kind becomes an add onto the black cut-out)
 *   cut_hdr     with parallax: the cut-out of each plane but the deepest
 *   shadow_hdr  with parallax: the shadow of each of the `shadows` nearest planes
 *   plane_step  with parallax: the step each drawn plane stands for, nearest first
 *               (hacc_pbr_pom_plan_planes)
 *   height_levels  with parallax: the height levels that occur in the heightmap, as bits
 *               (bit L of word L / 32)
 *   cut_word    with the bump compare: the light word of each plane's cut-out
 *               (hacc_pbr_pom_bump_cut_word); 0 with the palette compare
 *   planes     1 without parallax, else the planes drawn: the steps whose cut-outs differ,
 *               which is at most the number of steps
 *   shadows     shadow layers drawn (hacc_pbr_pom_shadow_count), 0 without parallax
 *   culling     the def's culling mode, kept to compile the cut-outs again on a step change
 */
typedef struct hacc_pbr_material {
    hacc_pbr_layer_t layers[HACC_PBR_LAYERS_MAX];
    pvr_poly_hdr_t   step_hdr[HACC_PBR_LAYERS_MAX];
    pvr_poly_hdr_t   cut_hdr[HACC_PBR_POM_STEPS_MAX];
    pvr_poly_hdr_t   shadow_hdr[HACC_PBR_POM_SHADOW_LAYERS_MAX];
    pvr_ptr_t        tex[HACC_PBR_TEXTURES_MAX];
    pvr_ptr_t        height_tex;
    hacc_pbr_pom_t   pom;
    uint8_t          plane_step[HACC_PBR_POM_STEPS_MAX];
    uint32_t         height_levels[HACC_PBR_POM_LEVEL_WORDS];
    uint32_t         cut_word[HACC_PBR_POM_STEPS_MAX];
    uint32_t         layer_count;
    uint32_t         texture_count;
    uint32_t         planes;
    uint32_t         shadows;
    int              culling;
    /* Video memory the textures take, in bytes. */
    uint32_t         vram_bytes;
} hacc_pbr_material_t;

/*
 * The cell geometry of one parallax plane or one shadow (pom_lift.h): the plane sent only over
 * the cells its relief reaches. Filled by hacc_pbr_mesh_bake_cells; read it, do not write it.
 *   streams       stream_count streams of `blocks` blocks each, one after another: for a plane
 *                 each layer's, then its cut-out's; for a shadow its own
 *   vtx_count     vertices in each stream (0: the plane keeps no cell and sends nothing)
 *   src           for each vertex, the send index of the mesh vertex whose light word it shows
 *   base_uv       for a shadow, each vertex's texture coordinates before the shadow's offset
 *                 (u then v), else NULL
 * streams is NULL when the plane is sent whole.
 */
typedef struct hacc_pbr_cell_geo {
    ksma_meshr_blk_t *streams;
    uint32_t          vtx_count;
    uint32_t          blocks;
    uint32_t          stream_count;
    uint16_t         *src;
    float            *base_uv;
} hacc_pbr_cell_geo_t;

/*
 * One mesh dressed in one material: vertex streams, every stream of a plane holding the same
 * positions in the same order. In storage come first one stream for each layer on each plane
 * (plane by plane), then with parallax one cut-out for each plane but the deepest, then one
 * stream for each shadow layer. Filled by hacc_pbr_mesh_bake, or by hacc_pbr_mesh_bake_flat
 * for one plane. The draw and word calls follow the mesh: a mesh with one plane draws the
 * plain look even when its material has parallax. With cells (hacc_pbr_mesh_bake_cells) the
 * planes in cell_plane and the shadows in cell_shadow that have streams are sent from those
 * while cells_on is set; the whole streams stay, so cells can be switched off at any time.
 */
typedef struct hacc_pbr_mesh {
    ksma_meshr_blk_t   *streams;
    uint32_t            vtx_count;
    uint32_t            layer_count;
    uint32_t            blocks_per_layer;
    uint32_t            planes;
    uint32_t            shadows;
    hacc_pbr_cell_geo_t cell_plane[HACC_PBR_POM_STEPS_MAX];
    hacc_pbr_cell_geo_t cell_shadow[HACC_PBR_POM_SHADOW_LAYERS_MAX];
    bool                cells_on;
} hacc_pbr_mesh_t;

/* True when mat has the parallax stage switched on. */
static inline bool hacc_pbr_has_pom(const hacc_pbr_material_t *mat) {
    return mat->planes > 1u;
}

/* True when inst was dressed with the parallax planes and draws them. */
static inline bool hacc_pbr_mesh_has_pom(const hacc_pbr_mesh_t *inst) {
    return inst->planes > 1u;
}

/* Streams a mesh of `layers` layers keeps on `planes` planes with `shadows` shadow layers. */
static inline uint32_t hacc_pbr_stream_count_(uint32_t layers, uint32_t planes, uint32_t shadows) {
    if (planes <= 1u) {
        return layers;
    }
    return planes * layers + (planes - 1u) + shadows;
}

/* Index in storage of layer `layer` on plane `plane`. */
static inline uint32_t hacc_pbr_layer_index_(const hacc_pbr_mesh_t *inst,
                                             uint32_t plane,
                                             uint32_t layer) {
    return plane * inst->layer_count + layer;
}

/* Index in storage of the cut-out of plane `plane` (not the deepest). */
static inline uint32_t hacc_pbr_cut_index_(const hacc_pbr_mesh_t *inst, uint32_t plane) {
    return inst->planes * inst->layer_count + plane;
}

/* Index in storage of shadow layer `shadow`, which belongs to plane `shadow`. */
static inline uint32_t hacc_pbr_shadow_index_(const hacc_pbr_mesh_t *inst, uint32_t shadow) {
    return inst->planes * inst->layer_count + (inst->planes - 1u) + shadow;
}

/* The stream at index in storage. */
static inline ksma_meshr_blk_t *hacc_pbr_stream_(const hacc_pbr_mesh_t *inst, uint32_t index) {
    return &inst->streams[index * inst->blocks_per_layer];
}

/* Mark one cell geometry as unused: its plane or shadow is sent whole. */
static inline void hacc_pbr_cell_geo_clear_(hacc_pbr_cell_geo_t *geo) {
    geo->streams = NULL;
    geo->vtx_count = 0u;
    geo->blocks = 0u;
    geo->stream_count = 0u;
    geo->src = NULL;
    geo->base_uv = NULL;
}

/* Drop every cell geometry of inst, so each plane and shadow is sent whole. */
static inline void hacc_pbr_cells_clear_(hacc_pbr_mesh_t *inst) {
    uint32_t i;

    for (i = 0u; i < HACC_PBR_POM_STEPS_MAX; i++) {
        hacc_pbr_cell_geo_clear_(&inst->cell_plane[i]);
    }
    for (i = 0u; i < HACC_PBR_POM_SHADOW_LAYERS_MAX; i++) {
        hacc_pbr_cell_geo_clear_(&inst->cell_shadow[i]);
    }
    inst->cells_on = false;
}

/* The cell geometry plane `plane` of inst is sent from now, or NULL when it is sent whole. */
static inline const hacc_pbr_cell_geo_t *hacc_pbr_plane_cells_(const hacc_pbr_mesh_t *inst,
                                                               uint32_t plane) {
    if (!inst->cells_on || inst->cell_plane[plane].streams == NULL) {
        return NULL;
    }
    return &inst->cell_plane[plane];
}

/* The cell geometry shadow `shadow` of inst is sent from now, or NULL when it is sent whole. */
static inline const hacc_pbr_cell_geo_t *hacc_pbr_shadow_cells_(const hacc_pbr_mesh_t *inst,
                                                                uint32_t shadow) {
    if (!inst->cells_on || inst->cell_shadow[shadow].streams == NULL) {
        return NULL;
    }
    return &inst->cell_shadow[shadow];
}

/* Stream `index` of a cell geometry. */
static inline ksma_meshr_blk_t *hacc_pbr_cell_stream_(const hacc_pbr_cell_geo_t *geo,
                                                      uint32_t index) {
    return &geo->streams[index * geo->blocks];
}

/* Free every texture of mat and clear it. Safe on a material whose init failed. */
static inline void hacc_pbr_material_shutdown(hacc_pbr_material_t *mat) {
    uint32_t i;

    for (i = 0u; i < HACC_PBR_TEXTURES_MAX; i++) {
        if (mat->tex[i]) {
            pvr_mem_free(mat->tex[i]);
            mat->tex[i] = NULL;
        }
    }
    if (mat->height_tex) {
        pvr_mem_free(mat->height_tex);
        mat->height_tex = NULL;
    }
    mat->layer_count = 0u;
    mat->texture_count = 0u;
    mat->planes = 0u;
    mat->vram_bytes = 0u;
}

/* True when src can be uploaded: on a 32-byte boundary, a whole number of 32-byte units. */
static inline bool hacc_pbr_src_aligned_(const hacc_pbr_texture_src_t *src) {
    return ((uintptr_t)src->data & HACC_PBR_ALIGN_MASK) == 0u &&
           (src->bytes & HACC_PBR_ALIGN_MASK) == 0u && src->bytes != 0u;
}

/* Upload one texture. Returns NULL when it is not aligned or does not fit. */
static inline pvr_ptr_t hacc_pbr_upload_one_(hacc_pbr_material_t *mat,
                                             const hacc_pbr_texture_src_t *src) {
    pvr_ptr_t tex;

    if (!hacc_pbr_src_aligned_(src)) {
        return NULL;
    }
    tex = pvr_mem_malloc(src->bytes);
    if (!tex) {
        return NULL;
    }
    pvr_txr_load(src->data, tex, src->bytes);
    mat->vram_bytes += src->bytes;
    return tex;
}

/* Upload the textures of def into video memory. Returns false when one does not fit. */
static inline bool hacc_pbr_upload_textures_(hacc_pbr_material_t *mat,
                                             const hacc_pbr_material_def_t *def) {
    uint32_t i;

    for (i = 0u; i < def->texture_count; i++) {
        mat->tex[i] = hacc_pbr_upload_one_(mat, &def->textures[i]);
        if (!mat->tex[i]) {
            return false;
        }
    }
    mat->texture_count = def->texture_count;
    if (def->pom.enabled) {
        mat->height_tex = hacc_pbr_upload_one_(mat, &def->pom.heightmap);
        if (!mat->height_tex) {
            return false;
        }
    }
    return true;
}

/*
 * Compile the header of a layer that reads a colour texture. step is true for the copy drawn
 * on the nearer parallax planes, where an albedo layer adds onto its plane's black cut-out.
 */
static inline void hacc_pbr_compile_texture_layer_(pvr_poly_hdr_t *hdr,
                                                   hacc_pbr_layer_kind_t kind,
                                                   const hacc_pbr_texture_src_t *src,
                                                   pvr_ptr_t tex,
                                                   int culling,
                                                   const hacc_layer_depth_t *depth,
                                                   bool step) {
    hacc_sampler_t sampler;
    const hacc_sampler_opts_t opts = {
        src->filter,
        PVR_UVCLAMP_NONE,
        culling,
        *depth,
        src->mipmap
    };

    hacc_sampler_init_opts(&sampler, tex, src->fmt, (int)src->w, (int)src->h, &opts);
    if (kind != HACC_PBR_LAYER_ALBEDO) {
        shz_memcpy32(hdr, &sampler.hdr_mul_r0, sizeof(*hdr));
    } else if (step) {
        shz_memcpy32(hdr, &sampler.hdr_mod_add_r0, sizeof(*hdr));
    } else {
        shz_memcpy32(hdr, &sampler.hdr_op, sizeof(*hdr));
    }
}

/*
 * True when src is a bump texture the chip can read as a mipmap chain: twiddled and square,
 * as the bake tool writes it with --mips (padding, then each level from 1 x 1 up).
 */
static inline bool hacc_pbr_bump_chain_ok_(const hacc_pbr_texture_src_t *src) {
    return (src->fmt & PVR_TXRFMT_NONTWIDDLED) == 0 && src->w == src->h;
}

/*
 * Texture address units from the start of a square bump chain of side texels to its largest
 * level: the padding, then every smaller level (1 + 4 + ... texels). The padding makes the
 * texel count a multiple of 4, so the offset is a whole number of 8-byte units.
 */
static inline uint32_t hacc_pbr_bump_top_units_(uint16_t side) {
    const uint32_t smaller = ((uint32_t)side * side - 1u) / 3u;
    const uint32_t texels = HACC_MIP_CHAIN_PAD_TEXELS + smaller;

    return texels * HACC_PBR_BUMP_TEXEL_BYTES / HACC_PBR_TXR_ADDR_UNIT;
}

/* Set the mipmap level bias bits of one header. */
static inline void hacc_pbr_hdr_mip_bias_(pvr_poly_hdr_t *hdr, pvr_mip_bias_t bias) {
    hdr->mode2 = (hdr->mode2 & ~(uint32_t)PVR_TA_PM2_MIPBIAS) |
                 (uint32_t)FIELD_PREP(PVR_TA_PM2_MIPBIAS, bias);
}

/* Point one header at a texture address, read as a mipmap chain (mipmap) or as one level. */
static inline void hacc_pbr_hdr_mip_read_(pvr_poly_hdr_t *hdr, bool mipmap, uint32_t addr) {
    uint32_t mode3 = hdr->mode3 & ~((uint32_t)PVR_TA_PM3_MIPMAP | HACC_PBR_TXR_ADDR_MASK);

    if (mipmap) {
        mode3 |= (uint32_t)PVR_TA_PM3_MIPMAP;
    }
    hdr->mode3 = mode3 | (addr & HACC_PBR_TXR_ADDR_MASK);
}

/*
 * Compile the header of a layer that reads a bump texture. Returns false when the texture
 * is not a bump texture, or is not twiddled and asks for a filter, or holds a mipmap chain
 * that is not twiddled and square. A chain is read with mipmaps at
 * HACC_PBR_BUMP_MIP_BIAS_DEFAULT.
 */
static inline bool hacc_pbr_compile_bump_layer_(pvr_poly_hdr_t *hdr,
                                                hacc_pbr_layer_kind_t kind,
                                                const hacc_pbr_texture_src_t *src,
                                                pvr_ptr_t tex,
                                                int culling,
                                                const hacc_layer_depth_t *depth) {
    hacc_bump_hdr_opts_t opts = {
        (src->fmt & PVR_TXRFMT_NONTWIDDLED) == 0,
        src->filter,
        PVR_UVCLAMP_NONE,
        culling,
        *depth,
        HACC_BUMP_BLEND_MUL_R0
    };

    if ((src->fmt & HACC_PBR_FMT_PIXEL_MASK) != PVR_TXRFMT_BUMP) {
        return false;
    }
    if (src->mipmap && !hacc_pbr_bump_chain_ok_(src)) {
        return false;
    }
    if (kind == HACC_PBR_LAYER_BUMP_ADD) {
        opts.blend = HACC_BUMP_BLEND_ADD_R0;
    }
    if (kind == HACC_PBR_LAYER_BUMP_TINT) {
        opts.blend = HACC_BUMP_BLEND_TINT_LIT;
    }
    if (kind == HACC_PBR_LAYER_BUMP_MUL2) {
        opts.blend = HACC_BUMP_BLEND_MUL2_R0;
    }
    if (!hacc_bump_compile_hdr_opts(hdr, PVR_LIST_TR_POLY, (int)src->w, (int)src->h, tex,
                                    &opts)) {
        return false;
    }
    if (src->mipmap) {
        hdr->mode3 |= (uint32_t)PVR_TA_PM3_MIPMAP;
        hacc_pbr_hdr_mip_bias_(hdr, HACC_PBR_BUMP_MIP_BIAS_DEFAULT);
    }
    return true;
}

/* Compile the header of the flat opaque base layer: depth-tested, writes depth. */
static inline void hacc_pbr_compile_base_layer_(pvr_poly_hdr_t *hdr,
                                                int culling,
                                                const hacc_layer_depth_t *depth) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = culling;
    hacc_layer_depth_apply(&cxt, depth, true);
    pvr_poly_compile(hdr, &cxt);
}

/*
 * Compile the header of a layer that draws a flat colour. On the nearer parallax planes
 * (step true) the flat base becomes an add onto the plane's black cut-out.
 */
static inline void hacc_pbr_compile_colour_layer_(pvr_poly_hdr_t *hdr,
                                                  hacc_pbr_layer_kind_t kind,
                                                  const hacc_alu_t *alu,
                                                  int culling,
                                                  const hacc_layer_depth_t *depth,
                                                  bool step) {
    if (kind == HACC_PBR_LAYER_COL_BASE && !step) {
        hacc_pbr_compile_base_layer_(hdr, culling, depth);
    } else if (kind == HACC_PBR_LAYER_COL_MUL) {
        shz_memcpy32(hdr, &alu->hdr_col_mul_r0, sizeof(*hdr));
    } else {
        shz_memcpy32(hdr, &alu->hdr_col_add_r0, sizeof(*hdr));
    }
}

/*
 * Compile one layer's header with the given depth settings. Returns false when the layer
 * cannot be built.
 */
static inline bool hacc_pbr_compile_layer_(pvr_poly_hdr_t *hdr,
                                           const hacc_pbr_layer_def_t *ld,
                                           const hacc_pbr_material_t *mat,
                                           const hacc_pbr_material_def_t *def,
                                           const hacc_layer_depth_t *depth,
                                           bool step) {
    hacc_alu_t alu;

    if (hacc_pbr_kind_is_colour(ld->kind)) {
        hacc_alu_init_depth(&alu, depth);
        hacc_pbr_compile_colour_layer_(hdr, ld->kind, &alu, def->culling, depth, step);
    } else if (hacc_pbr_kind_is_bump(ld->kind)) {
        if (!hacc_pbr_compile_bump_layer_(hdr, ld->kind, &def->textures[ld->texture],
                                          mat->tex[ld->texture], def->culling, depth)) {
            return false;
        }
    } else {
        hacc_pbr_compile_texture_layer_(hdr, ld->kind, &def->textures[ld->texture],
                                        mat->tex[ld->texture], def->culling, depth, step);
    }
    sh4der_dense_strip6(hdr);
    return true;
}

/*
 * Note in layer whether it is a bump layer reading a mipmap chain, and the texture addresses
 * of the chain and of its largest level, for hacc_pbr_material_set_bump_mipmap.
 */
static inline void hacc_pbr_note_mip_chain_(hacc_pbr_layer_t *layer,
                                            const hacc_pbr_layer_def_t *ld,
                                            const hacc_pbr_material_def_t *def) {
    const hacc_pbr_texture_src_t *src;

    layer->mip_chain = false;
    layer->chain_addr = 0u;
    layer->top_addr = 0u;
    if (!hacc_pbr_kind_is_bump(ld->kind)) {
        return;
    }
    src = &def->textures[ld->texture];
    if (!src->mipmap) {
        return;
    }
    layer->mip_chain = true;
    layer->chain_addr = layer->hdr.mode3 & HACC_PBR_TXR_ADDR_MASK;
    layer->top_addr = layer->chain_addr + hacc_pbr_bump_top_units_(src->w);
}

/* Compile every layer header of def. Returns false when a layer cannot be built. */
static inline bool hacc_pbr_compile_layers_(hacc_pbr_material_t *mat,
                                            const hacc_pbr_material_def_t *def) {
    const hacc_layer_depth_t surface = HACC_LAYER_DEPTH_SURFACE_INIT;
    const hacc_layer_depth_t step = HACC_LAYER_DEPTH_STEP_INIT;
    uint32_t i;

    for (i = 0u; i < def->layer_count; i++) {
        const hacc_pbr_layer_def_t *ld = &def->layers[i];
        hacc_pbr_layer_t *layer = &mat->layers[i];

        if (!hacc_pbr_kind_is_colour(ld->kind) && ld->texture >= def->texture_count) {
            return false;
        }
        layer->kind = ld->kind;
        layer->word = ld->word;
        layer->uv_scale = ld->uv_scale;
        layer->argb = ld->argb;
        if (!hacc_pbr_compile_layer_(&layer->hdr, ld, mat, def, &surface, false)) {
            return false;
        }
        hacc_pbr_note_mip_chain_(layer, ld, def);
        if (def->pom.enabled &&
            !hacc_pbr_compile_layer_(&mat->step_hdr[i], ld, mat, def, &step, true)) {
            return false;
        }
    }
    mat->layer_count = def->layer_count;
    return true;
}

/*
 * Compile the header of one parallax plane's cut-out (punch-through list) or shadow
 * (translucent list): the height texture through the palette bank that keeps `level` and up.
 * The cut-out shows the bank's colour (black) and writes depth where the texel is kept. The
 * shadow blends black by the bank's alpha times the vertex alpha, only on what lies deeper.
 */
static inline void hacc_pbr_compile_pom_hdr_(pvr_poly_hdr_t *hdr,
                                             const hacc_pbr_material_t *mat,
                                             int culling,
                                             uint32_t level,
                                             bool shadow) {
    const hacc_pbr_texture_src_t *src = &mat->pom.heightmap;
    const int fmt = src->fmt | PVR_TXRFMT_4BPP_PAL((int)(HACC_PBR_POM_BANK_FIRST + level));
    const pvr_list_t list = shadow ? PVR_LIST_TR_POLY : PVR_LIST_PT_POLY;
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, list, fmt, (int)src->w, (int)src->h, mat->height_tex,
                     PVR_FILTER_NONE);
    cxt.gen.culling = culling;
    cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
    if (shadow) {
        cxt.txr.env = PVR_TXRENV_MODULATEALPHA;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = PVR_BLEND_SRCALPHA;
        cxt.blend.dst = PVR_BLEND_INVSRCALPHA;
    } else {
        cxt.txr.env = PVR_TXRENV_REPLACE;
        cxt.depth.write = PVR_DEPTHWRITE_ENABLE;
    }
    pvr_poly_compile(hdr, &cxt);
    sh4der_dense_strip6(hdr);
}

/*
 * Compile the header of one parallax plane's cut-out with the bump compare (punch-through
 * list): the bump-format heightmap modulated by a black vertex colour, with the offset colour
 * on so the chip reads each vertex's light word. The level K1 + height lands in the texel's
 * alpha, and the punch-through test keeps the texels where it reaches the reference. The
 * plane's threshold lives in the light word (mat->cut_word), not in the header.
 */
static inline void hacc_pbr_compile_pom_bump_hdr_(pvr_poly_hdr_t *hdr,
                                                  const hacc_pbr_material_t *mat,
                                                  int culling) {
    const hacc_pbr_texture_src_t *src = &mat->pom.heightmap;
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_PT_POLY, src->fmt, (int)src->w, (int)src->h,
                     mat->height_tex, PVR_FILTER_NONE);
    cxt.gen.culling = culling;
    cxt.gen.specular = true;
    cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_NONE;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.depth.comparison = PVR_DEPTHCMP_GREATER;
    cxt.depth.write = PVR_DEPTHWRITE_ENABLE;
    pvr_poly_compile(hdr, &cxt);
    sh4der_dense_strip6(hdr);
}

/*
 * Write the 16 parallax palette banks (48 to 63) in the palette format the chip holds now.
 * hacc_pbr_material_init calls it; call it again after the frame's palette format changes.
 * Every material shares these banks. Call only while the chip is idle.
 * Cost: 256 palette register writes.
 */
static inline void hacc_pbr_pom_write_banks(void) {
    const hacc_palette_format_t fmt = hacc_palette_format_get();
    uint32_t keep;
    uint32_t level;

    for (keep = 0u; keep < HACC_PBR_POM_HEIGHT_LEVELS; keep++) {
        const uint32_t base = (HACC_PBR_POM_BANK_FIRST + keep) * HACC_PBR_POM_BANK_ENTRIES;

        for (level = 0u; level < HACC_PBR_POM_HEIGHT_LEVELS; level++) {
            const uint32_t argb = hacc_pbr_pom_bank_argb(keep, level);

            pvr_set_pal_entry(base + level, hacc_palette_pack_as(fmt, argb));
        }
    }
}

/*
 * True when def's heightmap is twiddled, read without filtering, has no mipmaps, and is a
 * 4-bit palette texture (palette compare) or a bump texture (bump compare).
 */
static inline bool hacc_pbr_pom_heightmap_ok_(const hacc_pbr_texture_src_t *src,
                                              hacc_pbr_pom_compare_t compare) {
    const int pixel = src->fmt & HACC_PBR_FMT_PIXEL_MASK;
    const int wanted = (compare == HACC_PBR_POM_COMPARE_BUMP) ? PVR_TXRFMT_BUMP
                                                              : PVR_TXRFMT_PAL4BPP;

    return pixel == wanted && (src->fmt & PVR_TXRFMT_NONTWIDDLED) == 0 &&
           src->filter == PVR_FILTER_NONE && !src->mipmap;
}

/*
 * True when the punch-through reference suits the compare: above 0 for the palette, and
 * at least the top height level for the bump compare, so K1 = ref - level is never negative.
 */
static inline bool hacc_pbr_pom_ref_ok_(hacc_pbr_pom_compare_t compare) {
    const uint32_t ref = hacc_punch_ref_get();

    if (compare == HACC_PBR_POM_COMPARE_BUMP) {
        return ref >= HACC_PBR_POM_BUMP_LEVEL_TOP;
    }
    return ref != 0u;
}

/* Fill mat->height_levels from the heightmap's texels, in the compare's own format. */
static inline void hacc_pbr_pom_read_levels_(hacc_pbr_material_t *mat) {
    const hacc_pbr_texture_src_t *src = &mat->pom.heightmap;
    uint32_t i;

    for (i = 0u; i < HACC_PBR_POM_LEVEL_WORDS; i++) {
        mat->height_levels[i] = 0u;
    }
    if (mat->pom.compare == HACC_PBR_POM_COMPARE_BUMP) {
        hacc_pbr_pom_bump_levels_present((const uint16_t *)src->data,
                                         src->bytes / (uint32_t)sizeof(uint16_t),
                                         mat->height_levels);
        return;
    }
    mat->height_levels[0] = hacc_pbr_pom_levels_present((const uint8_t *)src->data,
                                                        src->bytes);
}

/*
 * Set mat's planes and shadow count from mat->pom.steps and the heightmap's levels, then
 * compile the cut-out of every drawn plane but the deepest and the shadows of the nearest.
 * With the bump compare it also sets each cut-out's light word.
 */
static inline void hacc_pbr_compile_pom_(hacc_pbr_material_t *mat) {
    const uint32_t steps = mat->pom.steps;
    const bool bump = mat->pom.compare == HACC_PBR_POM_COMPARE_BUMP;
    const uint32_t top = hacc_pbr_pom_level_top(mat->pom.compare);
    const uint32_t ref = hacc_punch_ref_get();
    uint32_t plane;

    mat->planes = hacc_pbr_pom_plan_planes_set(steps, top, mat->height_levels, mat->plane_step);
    mat->shadows = hacc_pbr_pom_shadow_count(&mat->pom, mat->planes);
    for (plane = 0u; plane < HACC_PBR_POM_STEPS_MAX; plane++) {
        mat->cut_word[plane] = 0u;
    }
    for (plane = 0u; plane + 1u < mat->planes; plane++) {
        const uint32_t level = hacc_pbr_pom_step_level_of(top, steps, mat->plane_step[plane]);

        if (bump) {
            hacc_pbr_compile_pom_bump_hdr_(&mat->cut_hdr[plane], mat, mat->culling);
            mat->cut_word[plane] = hacc_pbr_pom_bump_cut_word(ref, level);
            continue;
        }
        hacc_pbr_compile_pom_hdr_(&mat->cut_hdr[plane], mat, mat->culling, level, false);
        if (plane < mat->shadows) {
            hacc_pbr_compile_pom_hdr_(&mat->shadow_hdr[plane], mat, mat->culling, level, true);
        }
    }
}

/*
 * Build mat from def: upload its textures and compile its headers. Call once at load time,
 * after pvr_init, while the chip is idle. Returns false, with nothing left allocated, when
 * def has no layer or too many layers or textures, a texture is not on a 32-byte boundary or
 * does not fit in video memory, a layer names a texture that is not there, or a bump layer's
 * texture is not a bump texture or is not twiddled and asks for a filter. With parallax it
 * also returns false when a setting is out of its range, the heightmap is not twiddled and
 * read without filtering in the compare's format (4-bit palette, or bump), or the
 * punch-through reference is 0 (every texel would pass, so nothing would be cut); with the
 * bump compare the reference must be 127 or more. mat->vram_bytes holds the video memory taken.
 * Free with hacc_pbr_material_shutdown.
 */
static inline bool hacc_pbr_material_init(hacc_pbr_material_t *mat,
                                          const hacc_pbr_material_def_t *def) {
    uint32_t i;

    for (i = 0u; i < HACC_PBR_TEXTURES_MAX; i++) {
        mat->tex[i] = NULL;
    }
    mat->height_tex = NULL;
    mat->pom = def->pom;
    mat->layer_count = 0u;
    mat->texture_count = 0u;
    mat->planes = 1u;
    mat->shadows = 0u;
    for (i = 0u; i < HACC_PBR_POM_LEVEL_WORDS; i++) {
        mat->height_levels[i] = 0u;
    }
    for (i = 0u; i < HACC_PBR_POM_STEPS_MAX; i++) {
        mat->cut_word[i] = 0u;
    }
    mat->culling = def->culling;
    mat->vram_bytes = 0u;
    if (def->layer_count == 0u || def->layer_count > HACC_PBR_LAYERS_MAX ||
        def->texture_count > HACC_PBR_TEXTURES_MAX) {
        return false;
    }
    if (def->pom.enabled &&
        (!hacc_pbr_pom_settings_ok(&def->pom) ||
         !hacc_pbr_pom_heightmap_ok_(&def->pom.heightmap, def->pom.compare) ||
         !hacc_pbr_pom_ref_ok_(def->pom.compare))) {
        return false;
    }
    if (!hacc_pbr_upload_textures_(mat, def) || !hacc_pbr_compile_layers_(mat, def)) {
        hacc_pbr_material_shutdown(mat);
        return false;
    }
    if (def->pom.enabled) {
        hacc_pbr_pom_read_levels_(mat);
        hacc_pbr_compile_pom_(mat);
        if (def->pom.compare == HACC_PBR_POM_COMPARE_PALETTE) {
            hacc_pbr_pom_write_banks();
        }
    }
    return true;
}

/* Set the user clip mode bits of one header. */
static inline void hacc_pbr_hdr_clip_(pvr_poly_hdr_t *hdr, pvr_clip_mode_t mode) {
    hdr->cmd = (hdr->cmd & ~(uint32_t)PVR_TA_CMD_USERCLIP) |
               ((uint32_t)mode << HACC_PBR_CLIP_SHIFT);
}

/*
 * Make every header of mat draw only inside (PVR_USERCLIP_INSIDE) or outside
 * (PVR_USERCLIP_OUTSIDE) the user clip rectangle, or everywhere (PVR_USERCLIP_DISABLE). The
 * rectangle itself is set in the display list by the program, for example with
 * sh4der_pvrx_clip_set before the material's layers in each list. Load time.
 */
static inline void hacc_pbr_material_set_clip(hacc_pbr_material_t *mat, pvr_clip_mode_t mode) {
    uint32_t i;

    for (i = 0u; i < mat->layer_count; i++) {
        hacc_pbr_hdr_clip_(&mat->layers[i].hdr, mode);
        hacc_pbr_hdr_clip_(&mat->step_hdr[i], mode);
    }
    for (i = 0u; i + 1u < mat->planes; i++) {
        hacc_pbr_hdr_clip_(&mat->cut_hdr[i], mode);
    }
    for (i = 0u; i < mat->shadows; i++) {
        hacc_pbr_hdr_clip_(&mat->shadow_hdr[i], mode);
    }
}

/* True when a header reads a texture stored without twiddling. */
static inline bool hacc_pbr_hdr_nontwiddled_(const pvr_poly_hdr_t *hdr) {
    return (hdr->mode3 & (uint32_t)PVR_TXRFMT_NONTWIDDLED) != 0u;
}

/* Set the texture filter bits of one header. */
static inline void hacc_pbr_hdr_filter_(pvr_poly_hdr_t *hdr, pvr_filter_mode_t filter) {
    hdr->mode2 = (hdr->mode2 & ~(uint32_t)PVR_TA_PM2_FILTER) |
                 (uint32_t)FIELD_PREP(PVR_TA_PM2_FILTER, filter);
}

/*
 * Set the filter every bump layer of mat reads its bump texture with, on the surface and on
 * the parallax planes: PVR_FILTER_NONE (point, which hacc_pbr_material_init compiles from the
 * texture source) or PVR_FILTER_BILINEAR, which softens the blocky light up close. Bilinear
 * on a twiddled bump texture works on the console (probe 14, 64 to 256 texels); its cost is
 * timed by the bump filter set of examples/pbr_materials. Returns false and changes nothing
 * when filter is not PVR_FILTER_NONE and a bump layer's texture is not twiddled: that
 * combination hangs the chip. Colour layers, cut-outs and shadows keep their own filter.
 * CPU only, one header word for each bump layer. A header is read when it is sent, so the
 * filter can change between two draws of the same frame.
 */
static inline bool hacc_pbr_material_set_bump_filter(hacc_pbr_material_t *mat,
                                                     pvr_filter_mode_t filter) {
    uint32_t i;

    for (i = 0u; i < mat->layer_count; i++) {
        if (filter != PVR_FILTER_NONE && hacc_pbr_kind_is_bump(mat->layers[i].kind) &&
            hacc_pbr_hdr_nontwiddled_(&mat->layers[i].hdr)) {
            return false;
        }
    }
    for (i = 0u; i < mat->layer_count; i++) {
        if (!hacc_pbr_kind_is_bump(mat->layers[i].kind)) {
            continue;
        }
        hacc_pbr_hdr_filter_(&mat->layers[i].hdr, filter);
        if (mat->pom.enabled) {
            hacc_pbr_hdr_filter_(&mat->step_hdr[i], filter);
        }
    }
    return true;
}

/*
 * Read every bump layer whose texture is a mipmap chain (texture source mipmap true, as the
 * bake tool writes it with --mips) as a chain (on, the default after init) or as its largest
 * level alone (off), on the surface and on the parallax planes. Off is for timing the gain
 * and costs no upload: the header points at the chain's largest level. Returns false and
 * changes nothing when no bump layer reads a chain. CPU only, one header word for each.
 */
static inline bool hacc_pbr_material_set_bump_mipmap(hacc_pbr_material_t *mat, bool on) {
    bool any = false;
    uint32_t i;

    for (i = 0u; i < mat->layer_count; i++) {
        const hacc_pbr_layer_t *layer = &mat->layers[i];
        const uint32_t addr = on ? layer->chain_addr : layer->top_addr;

        if (!layer->mip_chain) {
            continue;
        }
        any = true;
        hacc_pbr_hdr_mip_read_(&mat->layers[i].hdr, on, addr);
        if (mat->pom.enabled) {
            hacc_pbr_hdr_mip_read_(&mat->step_hdr[i], on, addr);
        }
    }
    return any;
}

/*
 * Set the mipmap level bias (HACC_PBR_MIP_BIAS_MIN to _MAX) of the bump layers (bump true)
 * or of the colour texture layers (bump false), on the surface and on the parallax planes.
 * Only layers read as a mipmap chain use it. Init gives bump chains
 * HACC_PBR_BUMP_MIP_BIAS_DEFAULT and colour textures KallistiOS's 1.0. Returns false and
 * changes nothing when bias is out of range. CPU only, one header word for each layer.
 */
static inline bool hacc_pbr_material_set_mip_bias(hacc_pbr_material_t *mat,
                                                  bool bump,
                                                  pvr_mip_bias_t bias) {
    uint32_t i;

    if (bias < HACC_PBR_MIP_BIAS_MIN || bias > HACC_PBR_MIP_BIAS_MAX) {
        return false;
    }
    for (i = 0u; i < mat->layer_count; i++) {
        const hacc_pbr_layer_kind_t kind = mat->layers[i].kind;

        if (hacc_pbr_kind_is_colour(kind) || hacc_pbr_kind_is_bump(kind) != bump) {
            continue;
        }
        hacc_pbr_hdr_mip_bias_(&mat->layers[i].hdr, bias);
        if (mat->pom.enabled) {
            hacc_pbr_hdr_mip_bias_(&mat->step_hdr[i], bias);
        }
    }
    return true;
}

/* Turn Gouraud shading on or off in one header. */
static inline void hacc_pbr_hdr_shade_(pvr_poly_hdr_t *hdr, bool gouraud) {
    hdr->cmd &= ~(uint32_t)PVR_TA_CMD_SHADE;
    if (gouraud) {
        hdr->cmd |= (uint32_t)PVR_TA_CMD_SHADE;
    }
}

/*
 * Apply the smooth shading setting (hacc_pbr_smooth_t) to every bump layer of mat, on the
 * surface and on the parallax planes: Gouraud shading on or off. Probe 15 measured that the
 * light word is not blended either way: each triangle shows one word. The cut-outs and
 * shadows are not touched. A material that never calls this keeps the header
 * KallistiOS compiles by default, which has Gouraud on. Returns false
 * and changes nothing when the angle limit is out of range. Load time, CPU only: one header
 * word for each bump layer. The light words for smooth shading come from
 * hybrid/bump_smooth.h, with smooth->angle_limit.
 */
static inline bool hacc_pbr_material_set_smooth(hacc_pbr_material_t *mat,
                                                const hacc_pbr_smooth_t *smooth) {
    uint32_t i;

    if (!hacc_pbr_smooth_settings_ok(smooth)) {
        return false;
    }
    for (i = 0u; i < mat->layer_count; i++) {
        if (!hacc_pbr_kind_is_bump(mat->layers[i].kind)) {
            continue;
        }
        hacc_pbr_hdr_shade_(&mat->layers[i].hdr, smooth->enabled);
        if (mat->pom.enabled) {
            hacc_pbr_hdr_shade_(&mat->step_hdr[i], smooth->enabled);
        }
    }
    return true;
}

/*
 * Change the number of parallax steps of mat without uploading anything: the cut-out and
 * shadow headers are compiled again and keep the clip mode the layers have. Every mesh
 * dressed in mat with planes must then be baked again with hacc_pbr_mesh_bake before it is
 * drawn; meshes from hacc_pbr_mesh_bake_flat stay as they are. Returns false and changes
 * nothing when mat has no parallax or steps is outside HACC_PBR_POM_STEPS_MIN to _MAX.
 * Load time. CPU only: one header compile for each plane but the deepest, and one for each
 * shadow layer.
 */
static inline bool hacc_pbr_material_set_steps(hacc_pbr_material_t *mat, uint32_t steps) {
    const uint32_t clip_bits = mat->layers[0].hdr.cmd & (uint32_t)PVR_TA_CMD_USERCLIP;
    const pvr_clip_mode_t clip = (pvr_clip_mode_t)(clip_bits >> HACC_PBR_CLIP_SHIFT);

    if (!mat->pom.enabled || steps < HACC_PBR_POM_STEPS_MIN ||
        steps > HACC_PBR_POM_STEPS_MAX) {
        return false;
    }
    mat->pom.steps = steps;
    hacc_pbr_compile_pom_(mat);
    hacc_pbr_material_set_clip(mat, clip);
    return true;
}

/* The number of stream blocks a mesh dressed in mat with `planes` planes needs. */
static inline uint32_t hacc_pbr_mesh_blocks_at_(const hacc_pbr_material_t *mat,
                                                uint32_t planes,
                                                uint32_t send_count) {
    const uint32_t streams = hacc_pbr_stream_count_(mat->layer_count, planes, mat->shadows);

    return streams * ksma_meshr_blocks(send_count);
}

/*
 * The number of 32-byte stream blocks hacc_pbr_mesh_bake needs for a mesh that sends
 * send_count vertices: one stream of send_count + 1 blocks for each layer of mat, times the
 * number of parallax planes drawn (mat->planes) when the stage is on, plus one stream for
 * each plane's cut-out but the deepest and one for each shadow layer.
 */
static inline uint32_t hacc_pbr_mesh_blocks(const hacc_pbr_material_t *mat, uint32_t send_count) {
    return hacc_pbr_mesh_blocks_at_(mat, mat->planes, send_count);
}

/* The blocks hacc_pbr_mesh_bake_flat needs: one stream for each layer of mat. */
static inline uint32_t hacc_pbr_mesh_blocks_flat(const hacc_pbr_material_t *mat,
                                                 uint32_t send_count) {
    return hacc_pbr_mesh_blocks_at_(mat, 1u, send_count);
}

/* The stream of layer number layer on the surface (the deepest plane with parallax). */
static inline ksma_meshr_blk_t *hacc_pbr_mesh_stream_(const hacc_pbr_mesh_t *inst,
                                                      uint32_t layer) {
    return hacc_pbr_stream_(inst, hacc_pbr_layer_index_(inst, inst->planes - 1u, layer));
}

/*
 * The colour every vertex of a layer carries. A tinted lit layer carries its colour with an
 * alpha of 255, because the chip multiplies the bump level by the vertex alpha.
 */
static inline uint32_t hacc_pbr_layer_vertex_argb_(const hacc_pbr_layer_t *layer) {
    if (layer->kind == HACC_PBR_LAYER_BUMP_TINT) {
        return layer->argb | HACC_PBR_ALPHA_FULL;
    }
    if (hacc_pbr_kind_is_bump(layer->kind)) {
        return HACC_COL_BLACK;
    }
    if (hacc_pbr_kind_is_colour(layer->kind)) {
        return layer->argb;
    }
    return HACC_COL_WHITE;
}

/* What a stream needs at bake time: its texture scale, vertex colour and offset colour. */
typedef struct hacc_pbr_slot {
    float    uv_scale;
    uint32_t argb;
    uint32_t oargb;
} hacc_pbr_slot_t;

/* The slots of the planes: each layer, each plane's cut-out and the shadow. */
typedef struct hacc_pbr_slots {
    hacc_pbr_slot_t layer[HACC_PBR_LAYERS_MAX];
    hacc_pbr_slot_t cut[HACC_PBR_POM_STEPS_MAX];
    hacc_pbr_slot_t shadow;
} hacc_pbr_slots_t;

/*
 * Fill the texture scale and colours of every slot of inst. A cut-out is white with a black
 * offset colour under the palette compare; under the bump compare it is black with its
 * plane's light word as the offset colour (mat->cut_word).
 */
static inline void hacc_pbr_slots_(hacc_pbr_slots_t *slots,
                                   const hacc_pbr_mesh_t *inst,
                                   const hacc_pbr_material_t *mat) {
    const bool bump = mat->pom.compare == HACC_PBR_POM_COMPARE_BUMP;
    float tiling = 1.0f;
    uint32_t i;

    if (hacc_pbr_mesh_has_pom(inst)) {
        tiling = mat->pom.tiling;
    }
    for (i = 0u; i < mat->layer_count; i++) {
        slots->layer[i].uv_scale = mat->layers[i].uv_scale * tiling;
        slots->layer[i].argb = hacc_pbr_layer_vertex_argb_(&mat->layers[i]);
        slots->layer[i].oargb = 0u;
    }
    for (i = 0u; i < HACC_PBR_POM_STEPS_MAX; i++) {
        slots->cut[i].uv_scale = tiling;
        slots->cut[i].argb = bump ? HACC_PBR_POM_BUMP_CUT_ARGB : HACC_COL_WHITE;
        slots->cut[i].oargb = bump ? mat->cut_word[i] : 0u;
    }
    slots->shadow.uv_scale = tiling;
    slots->shadow.argb = HACC_PBR_POM_SHADOW_ARGB;
    slots->shadow.oargb = 0u;
}

/*
 * The offset of each plane along its lift, in heights of relief: the plane's height in the
 * relief less the height at which the mesh's own surface sits.
 */
static inline void hacc_pbr_plane_offsets_(float *offsets,
                                           const hacc_pbr_mesh_t *inst,
                                           const hacc_pbr_material_t *mat) {
    uint32_t plane;

    offsets[0] = 0.0f;
    if (!hacc_pbr_mesh_has_pom(inst)) {
        return;
    }
    for (plane = 0u; plane < inst->planes; plane++) {
        offsets[plane] = hacc_pbr_pom_step_height(mat->pom.steps, mat->plane_step[plane]) -
                         mat->pom.reference_plane;
    }
}

/* The stream index the bake fills last, from the others, or none for a mesh without planes. */
#define HACC_PBR_NO_STREAM 0xffffffffu

/* One sent vertex, as every stream of a plane gets it. */
typedef struct hacc_pbr_bake_vtx {
    const ksma_mesh_vtx_t *r;
    shz_vec3_t             pos;
    uint32_t               i;
    bool                   last;
} hacc_pbr_bake_vtx_t;

/* Write vertex v into stream `index` with the texture scale and colour of slot. */
static inline void hacc_pbr_put_(const hacc_pbr_mesh_t *inst,
                                 uint32_t index,
                                 uint32_t skip,
                                 const hacc_pbr_bake_vtx_t *v,
                                 const hacc_pbr_slot_t *slot) {
    const uint32_t u = hacc_float_bits(v->r->u * slot->uv_scale);
    const uint32_t t = hacc_float_bits(v->r->v * slot->uv_scale);

    if (index == skip) {
        return;
    }
    ksma_meshr_put(hacc_pbr_stream_(inst, index), v->i, v->pos.x, v->pos.y, v->pos.z, v->last,
                   u, t, slot->argb, slot->oargb);
}

/* Write one sent vertex into every stream of every plane but `skip`. */
static inline void hacc_pbr_bake_vertex_(const hacc_pbr_mesh_t *inst,
                                         const hacc_pbr_slots_t *slots,
                                         const float *offsets,
                                         const ksma_mesh_vtx_t *r,
                                         shz_vec3_t lift,
                                         uint32_t i,
                                         bool last,
                                         uint32_t skip) {
    const shz_vec3_t surface = shz_vec3_init(r->x, r->y, r->z);
    hacc_pbr_bake_vtx_t v = { r, surface, i, last };
    uint32_t plane;
    uint32_t layer;

    for (plane = 0u; plane < inst->planes; plane++) {
        v.pos = shz_vec3_add(surface, shz_vec3_scale(lift, offsets[plane]));
        for (layer = 0u; layer < inst->layer_count; layer++) {
            hacc_pbr_put_(inst, hacc_pbr_layer_index_(inst, plane, layer), skip, &v,
                          &slots->layer[layer]);
        }
        if (plane + 1u < inst->planes) {
            hacc_pbr_put_(inst, hacc_pbr_cut_index_(inst, plane), skip, &v, &slots->cut[plane]);
        }
        if (plane < inst->shadows) {
            hacc_pbr_put_(inst, hacc_pbr_shadow_index_(inst, plane), skip, &v, &slots->shadow);
        }
    }
}

/*
 * With parallax: the stream the bake fills last (the last in storage), the plane it is on,
 * and its slot. Its room holds the lift scratch until then.
 */
static inline uint32_t hacc_pbr_scratch_stream_(const hacc_pbr_mesh_t *inst,
                                                const hacc_pbr_slots_t *slots,
                                                uint32_t *plane,
                                                const hacc_pbr_slot_t **slot) {
    if (inst->shadows > 0u) {
        *plane = inst->shadows - 1u;
        *slot = &slots->shadow;
        return hacc_pbr_shadow_index_(inst, *plane);
    }
    *plane = inst->planes - 2u;
    *slot = &slots->cut[*plane];
    return hacc_pbr_cut_index_(inst, *plane);
}

/*
 * Fill stream `index` (on plane `plane`) last: copy the first layer's stream of the same
 * plane, which holds the same positions, then give each vertex the slot's texture
 * coordinates, colour and offset colour.
 */
static inline void hacc_pbr_fill_from_plane_(const hacc_pbr_mesh_t *inst,
                                             const ksma_mesh_t *mesh,
                                             uint32_t index,
                                             uint32_t plane,
                                             const hacc_pbr_slot_t *slot) {
    uint32_t *dst = &hacc_pbr_stream_(inst, index)->w[0];
    const uint16_t *list = mesh->strips;
    const uint16_t *const end = list + mesh->strips_len;
    uint32_t i = 0u;

    shz_memcpy(dst, hacc_pbr_stream_(inst, hacc_pbr_layer_index_(inst, plane, 0u)),
               inst->blocks_per_layer * sizeof(ksma_meshr_blk_t));
    while (list < end) {
        const uint32_t n = *list++;
        uint32_t k;

        for (k = 0u; k < n; k++) {
            const ksma_mesh_vtx_t *r = &mesh->vtx[list[k]];
            const uint32_t at = ksma_meshr_attr_at(i);

            dst[at + HACC_PBR_ATTR_U] = hacc_float_bits(r->u * slot->uv_scale);
            dst[at + HACC_PBR_ATTR_V] = hacc_float_bits(r->v * slot->uv_scale);
            dst[at + HACC_PBR_ATTR_ARGB] = slot->argb;
            dst[at + HACC_PBR_ATTR_OARGB] = slot->oargb;
            i++;
        }
        list += n;
    }
}

/*
 * Write every stream of inst from the mesh's strips, in the order they are sent. With
 * parallax the lifts are worked out first in the room of the last stream, which is then
 * filled after all the others.
 */
static inline void hacc_pbr_bake_streams_(hacc_pbr_mesh_t *inst,
                                          const hacc_pbr_material_t *mat,
                                          const ksma_mesh_t *mesh) {
    hacc_pbr_slots_t slots;
    float offsets[HACC_PBR_POM_STEPS_MAX];
    const uint16_t *list = mesh->strips;
    const uint16_t *const end = list + mesh->strips_len;
    const hacc_pom_lift_vtx_t *lifts = NULL;
    const hacc_pbr_slot_t *last_slot = NULL;
    const uint32_t streams = hacc_pbr_stream_count_(inst->layer_count, inst->planes,
                                                    inst->shadows);
    shz_vec3_t lift = shz_vec3_init(0.0f, 0.0f, 0.0f);
    uint32_t skip = HACC_PBR_NO_STREAM;
    uint32_t last_plane = 0u;
    uint32_t i = 0u;
    uint32_t s;

    hacc_pbr_slots_(&slots, inst, mat);
    hacc_pbr_plane_offsets_(offsets, inst, mat);
    if (hacc_pbr_mesh_has_pom(inst)) {
        skip = hacc_pbr_scratch_stream_(inst, &slots, &last_plane, &last_slot);
        lifts = hacc_pom_lift_build(mesh, shz_divf(mat->pom.height_ratio, mat->pom.tiling),
                                    hacc_pbr_stream_(inst, skip));
    }
    while (list < end) {
        const uint32_t n = *list++;
        uint32_t k;

        for (k = 0u; k < n; k++) {
            if (lifts) {
                lift = lifts[list[k]].normal;
            }
            hacc_pbr_bake_vertex_(inst, &slots, offsets, &mesh->vtx[list[k]], lift, i,
                                  k + 1u == n, skip);
            i++;
        }
        list += n;
    }
    for (s = 0u; s < streams; s++) {
        if (s != skip) {
            ksma_meshr_put_pad(hacc_pbr_stream_(inst, s), i);
        }
    }
    if (skip != HACC_PBR_NO_STREAM) {
        hacc_pbr_fill_from_plane_(inst, mesh, skip, last_plane, last_slot);
    }
}

/* Dress mesh in mat with `planes` planes (1 for the plain look). */
static inline bool hacc_pbr_mesh_bake_at_(hacc_pbr_mesh_t *inst,
                                          const hacc_pbr_material_t *mat,
                                          const ksma_mesh_t *mesh,
                                          ksma_meshr_blk_t *storage,
                                          uint32_t cap,
                                          uint32_t planes) {
    const uint32_t blocks = ksma_meshr_blocks(mesh->send_count);
    const uint32_t stream_bytes = blocks * (uint32_t)sizeof(ksma_meshr_blk_t);

    if (mesh->send_count == 0u || mesh->strip_count == 0u || mat->layer_count == 0u ||
        cap < hacc_pbr_mesh_blocks_at_(mat, planes, mesh->send_count)) {
        return false;
    }
    if (planes > 1u && hacc_pom_lift_scratch_bytes(mesh->vtx_count) > stream_bytes) {
        return false;
    }
    inst->streams = storage;
    inst->vtx_count = mesh->send_count;
    inst->layer_count = mat->layer_count;
    inst->blocks_per_layer = blocks;
    inst->planes = planes;
    inst->shadows = 0u;
    hacc_pbr_cells_clear_(inst);
    if (planes > 1u) {
        inst->shadows = mat->shadows;
    }
    hacc_pbr_bake_streams_(inst, mat, mesh);
    return true;
}

/*
 * Dress mesh in mat: write its vertex streams into storage. Every stream of a plane holds the
 * same positions in the same order, so every layer lands on exactly the same pixels at
 * exactly the same depth; the streams differ in texture coordinates, colour and light word.
 * With parallax each plane is the mesh moved along its outward normal (see the top of this
 * file). Call once at load time.
 *   mesh     a mesh baked by ksma_mesh_bake or ksma_mesh_adopt
 *   storage  cap blocks on a 32-byte boundary, kept for as long as inst is drawn
 *   cap      at least hacc_pbr_mesh_blocks(mat, mesh->send_count)
 * Returns false and writes nothing when the mesh is empty or cap is too small, or with
 * parallax when the mesh has so many vertices no triangle sends that the lift scratch does
 * not fit in one stream (hacc_pom_lift_scratch_bytes(mesh->vtx_count) must be at most
 * 32 * (send_count + 1)). The light words start at 0 (black): set them before the first draw.
 * RAM: 32 bytes for each vertex sent, for each stream. With parallax the lifts are worked
 * out in the room of the last stream before it is written (HACC_POM_LIFT_SCRATCH_BYTES_PER_VTX
 * bytes a mesh vertex, see pom_lift.h), so the bake takes no other memory.
 * Time: linear in the vertices sent for each stream; with parallax, plus the lift, which is
 * O(n log n) in the mesh's vertices.
 */
static inline bool hacc_pbr_mesh_bake(hacc_pbr_mesh_t *inst,
                                      const hacc_pbr_material_t *mat,
                                      const ksma_mesh_t *mesh,
                                      ksma_meshr_blk_t *storage,
                                      uint32_t cap) {
    return hacc_pbr_mesh_bake_at_(inst, mat, mesh, storage, cap, mat->planes);
}

/*
 * Dress mesh in mat on its own surface only, without the parallax planes, even when mat has
 * them: the plain look of the same material, sharing its textures and headers. Draws with the
 * same calls. cap is at least hacc_pbr_mesh_blocks_flat(mat, mesh->send_count); otherwise as
 * hacc_pbr_mesh_bake.
 */
static inline bool hacc_pbr_mesh_bake_flat(hacc_pbr_mesh_t *inst,
                                           const hacc_pbr_material_t *mat,
                                           const ksma_mesh_t *mesh,
                                           ksma_meshr_blk_t *storage,
                                           uint32_t cap) {
    return hacc_pbr_mesh_bake_at_(inst, mat, mesh, storage, cap, 1u);
}

/*
 * The word of sent vertex i that decides its shadow offset: its own, or for the first two
 * vertices of a strip, which complete no triangle, the word of the strip's first triangle.
 */
static inline uint32_t hacc_pbr_shadow_word_(const uint32_t *words,
                                             uint32_t word,
                                             uint32_t i,
                                             uint32_t pos_in_strip) {
    if (!words) {
        return word;
    }
    if (pos_in_strip < HACC_PBR_STRIP_LEAD) {
        return words[i + HACC_PBR_STRIP_LEAD - pos_in_strip];
    }
    return words[i];
}

/* True when sent vertex i ends its strip, read from a stream's position words. */
static inline bool hacc_pbr_stream_last_(const ksma_meshr_blk_t *stream, uint32_t i) {
    return stream->w[ksma_meshr_pos_at(i) + 3u] == KSMA_MESHR_W_EOL;
}

/*
 * Move the texture coordinates of every shadow stream towards the light. Each vertex's
 * shadow reads the cut-out's texture at its own coordinates plus shadow_offset along the
 * light's direction round the texture, taken from the direction byte of its light word.
 * words is one word a vertex sent, or NULL to use `word` for all.
 */
static inline void hacc_pbr_pom_shadow_update_(hacc_pbr_mesh_t *inst,
                                               const hacc_pbr_material_t *mat,
                                               const uint32_t *words,
                                               uint32_t word) {
    const ksma_meshr_blk_t *cut = hacc_pbr_stream_(inst, hacc_pbr_cut_index_(inst, 0u));
    const float reach = mat->pom.shadow_offset;
    uint32_t pos_in_strip = 0u;
    uint32_t i;

    for (i = 0u; i < inst->vtx_count; i++) {
        const uint32_t w = hacc_pbr_shadow_word_(words, word, i, pos_in_strip);
        const float angle = (float)(w & HACC_PBR_WORD_DIR_MASK) * HACC_PBR_WORD_DIR_STEP;
        const shz_sincos_t dir = shz_sincosf(angle);
        const uint32_t at = ksma_meshr_attr_at(i);
        const uint32_t u = hacc_float_bits(ksma_bits_float(cut->w[at + HACC_PBR_ATTR_U]) +
                                           reach * dir.cos);
        const uint32_t v = hacc_float_bits(ksma_bits_float(cut->w[at + HACC_PBR_ATTR_V]) +
                                           reach * dir.sin);
        uint32_t shadow;

        for (shadow = 0u; shadow < inst->shadows; shadow++) {
            uint32_t *sw = &hacc_pbr_stream_(inst, hacc_pbr_shadow_index_(inst, shadow))->w[0];

            sw[at + HACC_PBR_ATTR_U] = u;
            sw[at + HACC_PBR_ATTR_V] = v;
        }
        pos_in_strip++;
        if (hacc_pbr_stream_last_(cut, i)) {
            pos_in_strip = 0u;
        }
    }
}

/*
 * Store the light word of each cell vertex in every cell stream whose layer shows which: the
 * word of the mesh vertex it takes its word from (src).
 */
static inline void hacc_pbr_cells_store_words_(hacc_pbr_mesh_t *inst,
                                               const hacc_pbr_material_t *mat,
                                               hacc_pbr_word_t which,
                                               const uint32_t *words,
                                               uint32_t word) {
    uint32_t plane;
    uint32_t layer;
    uint32_t i;

    for (plane = 0u; plane < inst->planes; plane++) {
        const hacc_pbr_cell_geo_t *geo = &inst->cell_plane[plane];

        if (geo->streams == NULL) {
            continue;
        }
        for (layer = 0u; layer < inst->layer_count; layer++) {
            uint32_t *w;

            if (mat->layers[layer].word != which) {
                continue;
            }
            w = &hacc_pbr_cell_stream_(geo, layer)->w[0];
            for (i = 0u; i < geo->vtx_count; i++) {
                const uint32_t value = words ? words[geo->src[i]] : word;

                w[ksma_meshr_attr_at(i) + HACC_PBR_ATTR_OARGB] = value;
            }
        }
    }
}

/*
 * The offset the shadow of the whole mesh gives sent vertex src: its shadow coordinates less
 * the cut-out's, which hacc_pbr_pom_shadow_update_ has just set.
 */
static inline void hacc_pbr_shadow_shift_(const hacc_pbr_mesh_t *inst,
                                          uint32_t shadow,
                                          uint32_t src,
                                          float *du,
                                          float *dv) {
    const uint32_t *cut = &hacc_pbr_stream_(inst, hacc_pbr_cut_index_(inst, 0u))->w[0];
    const uint32_t *sw = &hacc_pbr_stream_(inst, hacc_pbr_shadow_index_(inst, shadow))->w[0];
    const uint32_t at = ksma_meshr_attr_at(src);

    *du = ksma_bits_float(sw[at + HACC_PBR_ATTR_U]) - ksma_bits_float(cut[at + HACC_PBR_ATTR_U]);
    *dv = ksma_bits_float(sw[at + HACC_PBR_ATTR_V]) - ksma_bits_float(cut[at + HACC_PBR_ATTR_V]);
}

/*
 * Move the texture coordinates of every cell shadow by the same offset the whole shadow gives
 * the mesh vertex each cell vertex takes its word from. Call after hacc_pbr_pom_shadow_update_.
 */
static inline void hacc_pbr_cells_shadow_update_(hacc_pbr_mesh_t *inst) {
    uint32_t shadow;
    uint32_t i;

    for (shadow = 0u; shadow < inst->shadows; shadow++) {
        const hacc_pbr_cell_geo_t *geo = &inst->cell_shadow[shadow];
        uint32_t *w;

        if (geo->streams == NULL) {
            continue;
        }
        w = &hacc_pbr_cell_stream_(geo, 0u)->w[0];
        for (i = 0u; i < geo->vtx_count; i++) {
            const uint32_t at = ksma_meshr_attr_at(i);
            float du;
            float dv;

            hacc_pbr_shadow_shift_(inst, shadow, geo->src[i], &du, &dv);
            w[at + HACC_PBR_ATTR_U] = hacc_float_bits(geo->base_uv[2u * i] + du);
            w[at + HACC_PBR_ATTR_V] = hacc_float_bits(geo->base_uv[2u * i + 1u] + dv);
        }
    }
}

/* Store the light word of each vertex in every stream of every plane whose layer shows which. */
static inline void hacc_pbr_store_words_(hacc_pbr_mesh_t *inst,
                                         const hacc_pbr_material_t *mat,
                                         hacc_pbr_word_t which,
                                         const uint32_t *words,
                                         uint32_t word) {
    uint32_t plane;
    uint32_t layer;
    uint32_t i;

    for (plane = 0u; plane < inst->planes; plane++) {
        for (layer = 0u; layer < inst->layer_count; layer++) {
            uint32_t *w;

            if (mat->layers[layer].word != which) {
                continue;
            }
            w = &hacc_pbr_stream_(inst, hacc_pbr_layer_index_(inst, plane, layer))->w[0];
            for (i = 0u; i < inst->vtx_count; i++) {
                const uint32_t value = words ? words[i] : word;

                w[ksma_meshr_attr_at(i) + HACC_PBR_ATTR_OARGB] = value;
            }
        }
    }
    hacc_pbr_cells_store_words_(inst, mat, which, words, word);
    if (which == HACC_PBR_WORD_DIFFUSE && inst->shadows > 0u) {
        hacc_pbr_pom_shadow_update_(inst, mat, words, word);
        hacc_pbr_cells_shadow_update_(inst);
    }
}

/*
 * Give every triangle of the mesh the same light word, in every bump layer that shows
 * which. Use it for a small or distant object, or for a light fixed at load. word comes from
 * hacc_bump_pack_oargb, from one of the HACC_PBR_WORD_* presets, or from the optional
 * SH-4 helper that works a word out from a light direction. With parallax shadows, the
 * diffuse word also points the shadows.
 * Cost: one 4-byte store for each vertex of each such layer, on every plane; with parallax
 * shadows, one sine and cosine and two stores a plane for each vertex.
 */
static inline void hacc_pbr_mesh_set_word(hacc_pbr_mesh_t *inst,
                                          const hacc_pbr_material_t *mat,
                                          hacc_pbr_word_t which,
                                          uint32_t word) {
    hacc_pbr_store_words_(inst, mat, which, NULL, word);
}

/*
 * Give each triangle its own light word, in every bump layer that shows which. words holds
 * one word for each vertex in the order the mesh is sent (inst->vtx_count of them). With
 * flat shading the chip lights a triangle with the word of the last vertex sent for it, so
 * words[i] is the word of the triangle that vertex i completes and the first two words of
 * each strip are not shown. The chip does not blend the words of a triangle's vertices, with
 * Gouraud shading or without (probe 15), so one word for each vertex does not smooth the
 * light. With parallax shadows, the diffuse words also point the shadows.
 * Cost: one 4-byte load and store for each vertex of each such layer, on every plane; with
 * parallax shadows, one sine and cosine and two stores a plane for each vertex.
 */
static inline void hacc_pbr_mesh_set_words(hacc_pbr_mesh_t *inst,
                                           const hacc_pbr_material_t *mat,
                                           hacc_pbr_word_t which,
                                           const uint32_t *words) {
    hacc_pbr_store_words_(inst, mat, which, words, 0u);
}

/*
 * Cells for a parallax mesh: each plane sent only over the cells of the heightmap that reach
 * its level (pom_lift.h has the rule for which faces take cells). The planes that take them
 * are those whose kept cells cover less than cells->max_kept of the area that can take cells;
 * the deepest plane, which keeps every texel, never does. A shadow takes the cells of its
 * plane, widened by its offset rounded up to whole cells.
 */

/* Fill map from mat's heightmap in cells of cell_texels texels. False when it does not fit. */
static inline bool hacc_pbr_cell_map_(hacc_pom_cell_map_t *map,
                                      const hacc_pbr_material_t *mat,
                                      uint32_t cell_texels) {
    const hacc_pbr_texture_src_t *src = &mat->pom.heightmap;

    if (src->data == NULL || src->w != src->h) {
        return false;
    }
    if (mat->pom.compare == HACC_PBR_POM_COMPARE_BUMP) {
        return hacc_pom_cell_map_bump(map, (const uint16_t *)src->data, src->w, cell_texels,
                                      hacc_pbr_pom_bump_height_of_s);
    }
    return hacc_pom_cell_map_pal4(map, (const uint8_t *)src->data, src->w, cell_texels);
}

/* The cell walk's view of plane `plane` of mat, widened by `reach` cells. */
static inline hacc_pom_cell_plane_t hacc_pbr_cell_plane_(const hacc_pom_cell_map_t *map,
                                                         const hacc_pbr_material_t *mat,
                                                         uint32_t plane,
                                                         uint32_t reach) {
    const uint32_t top = hacc_pbr_pom_level_top(mat->pom.compare);
    hacc_pom_cell_plane_t view;

    view.map = map;
    view.tiling = mat->pom.tiling;
    view.level = hacc_pbr_pom_step_level_of(top, mat->pom.steps, mat->plane_step[plane]);
    view.reach = reach;
    return view;
}

/* The cells a shadow is widened by: its offset in texels, rounded up to whole cells. */
static inline uint32_t hacc_pbr_cell_reach_(const hacc_pbr_material_t *mat,
                                            uint32_t cell_texels) {
    const float texels = mat->pom.shadow_offset * (float)mat->pom.heightmap.w;

    return (uint32_t)shz_ceilf(texels * shz_invf((float)cell_texels));
}

/* True when plane `plane` of inst takes cells under the settings. */
static inline bool hacc_pbr_plane_takes_cells_(const hacc_pbr_mesh_t *inst,
                                               const hacc_pbr_material_t *mat,
                                               const ksma_mesh_t *mesh,
                                               const hacc_pom_cell_map_t *map,
                                               const hacc_pom_cells_t *cells,
                                               uint32_t plane) {
    const hacc_pom_cell_plane_t view = hacc_pbr_cell_plane_(map, mat, plane, 0u);
    float share;

    if (plane + 1u >= inst->planes) {
        return false;
    }
    share = hacc_pom_cells_kept_share(mesh, &view);
    return share >= 0.0f && share < cells->max_kept;
}

/*
 * One pass of the cell walk into one cell geometry: geo NULL only counts the vertices. A plane
 * geometry's streams are each layer's, then the cut-out's; a shadow's is its own.
 */
typedef struct hacc_pbr_cell_job {
    const hacc_pbr_mesh_t  *inst;
    const hacc_pbr_slots_t *slots;
    hacc_pbr_cell_geo_t    *geo;
    uint32_t                plane;
    bool                    shadow;
    float                   tiling;
    uint32_t                count;
} hacc_pbr_cell_job_t;

/* The position sent vertex i has in stream s (x y z). */
static inline shz_vec3_t hacc_pbr_stream_pos_(const ksma_meshr_blk_t *s, uint32_t i) {
    const uint32_t *p = &s->w[ksma_meshr_pos_at(i)];

    return shz_vec3_init(ksma_bits_float(p[0]), ksma_bits_float(p[1]), ksma_bits_float(p[2]));
}

/* a + t (b - a) for each axis, giving exactly a at t = 0 and exactly b at t = 1. */
static inline shz_vec3_t hacc_pbr_cell_lerp3_(shz_vec3_t a, shz_vec3_t b, float t) {
    return shz_vec3_init(hacc_pom_cell_lerp_(a.x, b.x, t), hacc_pom_cell_lerp_(a.y, b.y, t),
                         hacc_pom_cell_lerp_(a.z, b.z, t));
}

/* Where cell vertex v lies on plane `plane`: the bilinear blend of its quad's lifted corners. */
static inline shz_vec3_t hacc_pbr_cell_pos_(const hacc_pbr_mesh_t *inst,
                                            uint32_t plane,
                                            const hacc_pom_cell_vtx_t *v) {
    const ksma_meshr_blk_t *s = hacc_pbr_stream_(inst, hacc_pbr_layer_index_(inst, plane, 0u));
    const shz_vec3_t a = hacc_pbr_stream_pos_(s, v->corner[0]);
    const shz_vec3_t b = hacc_pbr_stream_pos_(s, v->corner[1]);
    const shz_vec3_t c = hacc_pbr_stream_pos_(s, v->corner[2]);
    const shz_vec3_t d = hacc_pbr_stream_pos_(s, v->corner[3]);

    return hacc_pbr_cell_lerp3_(hacc_pbr_cell_lerp3_(a, c, v->s), hacc_pbr_cell_lerp3_(b, d, v->s),
                                v->t);
}

/*
 * Write cell vertex v as vertex i of cell stream `out`, with u and v from the given texture
 * coordinates and the colour and light word of whole stream `whole` at v's source vertex.
 */
static inline void hacc_pbr_cell_put_(const hacc_pbr_mesh_t *inst,
                                      ksma_meshr_blk_t *out,
                                      uint32_t i,
                                      shz_vec3_t pos,
                                      bool last,
                                      float u,
                                      float v,
                                      uint32_t whole,
                                      uint32_t src) {
    const uint32_t *w = &hacc_pbr_stream_(inst, whole)->w[ksma_meshr_attr_at(src)];

    ksma_meshr_put(out, i, pos.x, pos.y, pos.z, last, hacc_float_bits(u), hacc_float_bits(v),
                   w[HACC_PBR_ATTR_ARGB], w[HACC_PBR_ATTR_OARGB]);
}

/* Write cell vertex v into every stream of a plane geometry. */
static inline void hacc_pbr_cell_put_plane_(const hacc_pbr_cell_job_t *job,
                                            const hacc_pom_cell_vtx_t *v,
                                            shz_vec3_t pos,
                                            bool last) {
    const hacc_pbr_mesh_t *inst = job->inst;
    const hacc_pbr_cell_geo_t *geo = job->geo;
    uint32_t layer;

    for (layer = 0u; layer < inst->layer_count; layer++) {
        const float scale = job->slots->layer[layer].uv_scale;

        hacc_pbr_cell_put_(inst, hacc_pbr_cell_stream_(geo, layer), job->count, pos, last,
                           v->u * scale, v->v * scale,
                           hacc_pbr_layer_index_(inst, job->plane, layer), v->src);
    }
    hacc_pbr_cell_put_(inst, hacc_pbr_cell_stream_(geo, inst->layer_count), job->count, pos, last,
                       v->u * job->tiling, v->v * job->tiling,
                       hacc_pbr_cut_index_(inst, job->plane), v->src);
}

/* Write cell vertex v into a shadow geometry, at the offset the whole shadow has now. */
static inline void hacc_pbr_cell_put_shadow_(const hacc_pbr_cell_job_t *job,
                                             const hacc_pom_cell_vtx_t *v,
                                             shz_vec3_t pos,
                                             bool last) {
    const hacc_pbr_cell_geo_t *geo = job->geo;
    const float u = v->u * job->tiling;
    const float t = v->v * job->tiling;
    float du;
    float dv;

    hacc_pbr_shadow_shift_(job->inst, job->plane, v->src, &du, &dv);
    geo->base_uv[2u * job->count] = u;
    geo->base_uv[2u * job->count + 1u] = t;
    hacc_pbr_cell_put_(job->inst, hacc_pbr_cell_stream_(geo, 0u), job->count, pos, last,
                       u + du, t + dv, hacc_pbr_shadow_index_(job->inst, job->plane), v->src);
}

/* Take one strip from the cell walk: count it, and with a geometry write it. */
static inline void hacc_pbr_cell_emit_(void *ctx, const hacc_pom_cell_vtx_t *vtx, uint32_t n) {
    hacc_pbr_cell_job_t *job = (hacc_pbr_cell_job_t *)ctx;
    uint32_t k;

    for (k = 0u; k < n; k++) {
        if (job->geo) {
            const shz_vec3_t pos = hacc_pbr_cell_pos_(job->inst, job->plane, &vtx[k]);
            const bool last = k + 1u == n;

            job->geo->src[job->count] = (uint16_t)vtx[k].src;
            if (job->shadow) {
                hacc_pbr_cell_put_shadow_(job, &vtx[k], pos, last);
            } else {
                hacc_pbr_cell_put_plane_(job, &vtx[k], pos, last);
            }
        }
        job->count++;
    }
}

/* Blocks of 32 bytes that `bytes` bytes take. */
static inline uint32_t hacc_pbr_cell_blocks_of_(uint32_t bytes) {
    return (bytes + KSMA_MESHR_BLK_BYTES - 1u) / KSMA_MESHR_BLK_BYTES;
}

/* Blocks a cell geometry of n vertices takes: its streams, its sources, its base coordinates. */
static inline uint32_t hacc_pbr_cell_geo_blocks_(uint32_t n, uint32_t streams, bool shadow) {
    uint32_t blocks = streams * ksma_meshr_blocks(n);

    blocks += hacc_pbr_cell_blocks_of_(n * (uint32_t)sizeof(uint16_t));
    if (shadow) {
        blocks += hacc_pbr_cell_blocks_of_(2u * n * (uint32_t)sizeof(float));
    }
    return blocks;
}

/* Vertices the cell walk sends for one plane or shadow of inst. */
static inline uint32_t hacc_pbr_cell_count_(const hacc_pbr_mesh_t *inst,
                                            const hacc_pbr_material_t *mat,
                                            const ksma_mesh_t *mesh,
                                            const hacc_pom_cell_plane_t *view) {
    hacc_pbr_cell_job_t job = { inst, NULL, NULL, 0u, false, mat->pom.tiling, 0u };

    hacc_pom_cells_walk(mesh, view, hacc_pbr_cell_emit_, &job);
    return job.count;
}

/*
 * Lay out and write one cell geometry at *storage, n vertices: the streams, then the sources,
 * then for a shadow the base coordinates. *storage moves past it.
 */
static inline void hacc_pbr_cell_geo_bake_(hacc_pbr_cell_job_t *job,
                                           const ksma_mesh_t *mesh,
                                           const hacc_pom_cell_plane_t *view,
                                           uint32_t n,
                                           ksma_meshr_blk_t **storage) {
    hacc_pbr_cell_geo_t *geo = job->geo;
    const uint32_t streams = job->shadow ? 1u : job->inst->layer_count + 1u;
    ksma_meshr_blk_t *at = *storage;
    uint32_t s;

    geo->streams = at;
    geo->vtx_count = n;
    geo->blocks = ksma_meshr_blocks(n);
    geo->stream_count = streams;
    at += streams * geo->blocks;
    geo->src = (uint16_t *)(void *)at;
    at += hacc_pbr_cell_blocks_of_(n * (uint32_t)sizeof(uint16_t));
    geo->base_uv = NULL;
    if (job->shadow) {
        geo->base_uv = (float *)(void *)at;
        at += hacc_pbr_cell_blocks_of_(2u * n * (uint32_t)sizeof(float));
    }
    *storage = at;
    if (n == 0u) {
        return;
    }
    hacc_pom_cells_walk(mesh, view, hacc_pbr_cell_emit_, job);
    for (s = 0u; s < streams; s++) {
        ksma_meshr_put_pad(hacc_pbr_cell_stream_(geo, s), n);
    }
}

/* True when inst can take cells under the settings and its heightmap fills map. */
static inline bool hacc_pbr_cells_ready_(const hacc_pbr_mesh_t *inst,
                                         const hacc_pbr_material_t *mat,
                                         const ksma_mesh_t *mesh,
                                         const hacc_pom_cells_t *cells,
                                         hacc_pom_cell_map_t *map) {
    if (!cells->enabled || !hacc_pbr_mesh_has_pom(inst) || !hacc_pom_cells_settings_ok(cells)) {
        return false;
    }
    if (mesh->send_count != inst->vtx_count || mesh->send_count > UINT16_MAX) {
        return false;
    }
    return hacc_pbr_cell_map_(map, mat, cells->cell_texels);
}

/*
 * The number of 32-byte blocks hacc_pbr_mesh_bake_cells needs for inst, which mesh was just
 * baked into with mat (hacc_pbr_mesh_bake). 0 when no plane takes cells, cells are off, or the
 * heightmap is not square, a power of two, a whole number of cells and at most
 * HACC_POM_CELLS_ACROSS_MAX cells across. Load time: one walk of the strips for each plane.
 */
static inline uint32_t hacc_pbr_mesh_cell_blocks(const hacc_pbr_mesh_t *inst,
                                                 const hacc_pbr_material_t *mat,
                                                 const ksma_mesh_t *mesh,
                                                 const hacc_pom_cells_t *cells) {
    hacc_pom_cell_map_t map;
    const uint32_t reach = hacc_pbr_cell_reach_(mat, cells->cell_texels);
    uint32_t blocks = 0u;
    uint32_t plane;

    if (!hacc_pbr_cells_ready_(inst, mat, mesh, cells, &map)) {
        return 0u;
    }
    for (plane = 0u; plane + 1u < inst->planes; plane++) {
        hacc_pom_cell_plane_t view = hacc_pbr_cell_plane_(&map, mat, plane, 0u);

        if (!hacc_pbr_plane_takes_cells_(inst, mat, mesh, &map, cells, plane)) {
            continue;
        }
        blocks += hacc_pbr_cell_geo_blocks_(hacc_pbr_cell_count_(inst, mat, mesh, &view),
                                            inst->layer_count + 1u, false);
        if (plane < inst->shadows) {
            view.reach = reach;
            blocks += hacc_pbr_cell_geo_blocks_(hacc_pbr_cell_count_(inst, mat, mesh, &view),
                                                1u, true);
        }
    }
    return blocks;
}

/*
 * Give inst, which mesh was just baked into with mat (hacc_pbr_mesh_bake), its cells: each
 * plane that takes them is then sent only over its kept cells, with the same picture. Call at
 * load time after the bake, and again after every bake of inst (a bake drops the cells). The
 * light words already stored are carried over; later word calls keep the cells in step.
 *   cells    the settings; enabled false leaves inst sending every plane whole, exactly as
 *            without this call
 *   storage  cap blocks on a 32-byte boundary, kept for as long as inst is drawn
 *   cap      at least hacc_pbr_mesh_cell_blocks(inst, mat, mesh, cells)
 * Returns false, leaving inst sending every plane whole, when cap is too small. Returns true
 * with cells off when no plane takes cells or the heightmap does not suit them
 * (hacc_pbr_mesh_cell_blocks gives 0). inst->cells_on tells which.
 * RAM: 32 bytes for each cell vertex, for each layer and the cut-out of its plane (one stream
 * for a shadow), plus 2 bytes a vertex (8 more for a shadow).
 * Time: one walk of the strips for each plane to choose, then one to count and one to write
 * for each plane that takes cells.
 */
static inline bool hacc_pbr_mesh_bake_cells(hacc_pbr_mesh_t *inst,
                                            const hacc_pbr_material_t *mat,
                                            const ksma_mesh_t *mesh,
                                            const hacc_pom_cells_t *cells,
                                            ksma_meshr_blk_t *storage,
                                            uint32_t cap) {
    hacc_pbr_slots_t slots;
    hacc_pom_cell_map_t map;
    const uint32_t reach = hacc_pbr_cell_reach_(mat, cells->cell_texels);
    const uint32_t need = hacc_pbr_mesh_cell_blocks(inst, mat, mesh, cells);
    ksma_meshr_blk_t *at = storage;
    bool any = false;
    uint32_t plane;

    hacc_pbr_cells_clear_(inst);
    if (need == 0u) {
        return true;
    }
    if (cap < need || !hacc_pbr_cells_ready_(inst, mat, mesh, cells, &map)) {
        return false;
    }
    hacc_pbr_slots_(&slots, inst, mat);
    for (plane = 0u; plane + 1u < inst->planes; plane++) {
        hacc_pom_cell_plane_t view = hacc_pbr_cell_plane_(&map, mat, plane, 0u);
        hacc_pbr_cell_job_t job = { inst, &slots, &inst->cell_plane[plane], plane, false,
                                    mat->pom.tiling, 0u };

        if (!hacc_pbr_plane_takes_cells_(inst, mat, mesh, &map, cells, plane)) {
            continue;
        }
        hacc_pbr_cell_geo_bake_(&job, mesh, &view, hacc_pbr_cell_count_(inst, mat, mesh, &view),
                                &at);
        any = true;
        if (plane < inst->shadows) {
            hacc_pbr_cell_job_t shade = { inst, &slots, &inst->cell_shadow[plane], plane, true,
                                          mat->pom.tiling, 0u };

            view.reach = reach;
            hacc_pbr_cell_geo_bake_(&shade, mesh, &view,
                                    hacc_pbr_cell_count_(inst, mat, mesh, &view), &at);
        }
    }
    inst->cells_on = any;
    return true;
}

/*
 * Send inst's planes over their cells (on) or whole (off), for a timing or a comparison. Only
 * takes effect when hacc_pbr_mesh_bake_cells gave inst cells. Free: no data moves.
 */
static inline void hacc_pbr_mesh_use_cells(hacc_pbr_mesh_t *inst, bool on) {
    uint32_t plane;

    inst->cells_on = false;
    if (!on) {
        return;
    }
    for (plane = 0u; plane < HACC_PBR_POM_STEPS_MAX; plane++) {
        if (inst->cell_plane[plane].streams != NULL) {
            inst->cells_on = true;
        }
    }
}

/*
 * Vertices inst sends for one draw of every list, with its cells as they are switched now:
 * each layer once on every plane (the opaque one on the deepest plane in the opaque list and
 * on the others as an add), each cut-out, and each shadow.
 */
static inline uint32_t hacc_pbr_mesh_sent_vertices(const hacc_pbr_mesh_t *inst) {
    uint32_t total = 0u;
    uint32_t plane;

    for (plane = 0u; plane < inst->planes; plane++) {
        const hacc_pbr_cell_geo_t *geo = hacc_pbr_plane_cells_(inst, plane);
        const uint32_t n = geo ? geo->vtx_count : inst->vtx_count;

        total += n * inst->layer_count;
        if (plane + 1u < inst->planes) {
            total += n;
        }
    }
    for (plane = 0u; plane < inst->shadows; plane++) {
        const hacc_pbr_cell_geo_t *geo = hacc_pbr_shadow_cells_(inst, plane);

        total += geo ? geo->vtx_count : inst->vtx_count;
    }
    return total;
}

/* Send one header, then the mesh through one stream. */
static inline uint32_t hacc_pbr_send_(const hacc_pbr_mesh_t *inst,
                                      const pvr_poly_hdr_t *hdr,
                                      const ksma_meshr_blk_t *stream,
                                      uint32_t sq) {
    sq = sh4der_sqsend_hdr32(sq, hdr);
    ksma_meshr_send_ta(stream, inst->vtx_count, &sq);
    return sq;
}

/* Send one header, then stream `index` of a cell geometry; nothing when it keeps no cell. */
static inline uint32_t hacc_pbr_send_cells_(const hacc_pbr_cell_geo_t *geo,
                                            const pvr_poly_hdr_t *hdr,
                                            uint32_t index,
                                            uint32_t sq) {
    if (geo->vtx_count == 0u) {
        return sq;
    }
    sq = sh4der_sqsend_hdr32(sq, hdr);
    ksma_meshr_send_ta(hacc_pbr_cell_stream_(geo, index), geo->vtx_count, &sq);
    return sq;
}

/*
 * Send the opaque layer of the mesh: on its surface, or with parallax on the deepest plane.
 * Call inside pvr_list_begin(PVR_LIST_OP_POLY), between sh4der_sqsend_begin and
 * sh4der_sqsend_end; sq is the store-queue address and the new one is returned.
 *
 * Before the call the transform matrix (XMTRX) must hold view times world for this mesh
 * with the projection folded in by ksma_meshr_xmtrx_apply, and the mesh must lie wholly in
 * front of the near plane and inside the guard band (ksma_mesh_classify returns
 * KSMA_MESH_FAST): this path does not clip. With parallax, planes that stand out of the
 * mesh (reference_plane below 1) reach a little past its bounding sphere: leave room.
 * Cost: the mesh is transformed and sent once, about 12 SH-4 cycles a vertex before the
 * chip's own intake time.
 */
static inline uint32_t hacc_pbr_draw_opaque(const hacc_pbr_mesh_t *inst,
                                            const hacc_pbr_material_t *mat,
                                            uint32_t sq) {
    uint32_t layer;

    for (layer = 0u; layer < inst->layer_count; layer++) {
        const hacc_pbr_layer_t *l = &mat->layers[layer];

        if (hacc_pbr_kind_is_opaque(l->kind)) {
            sq = hacc_pbr_send_(inst, &l->hdr, hacc_pbr_mesh_stream_(inst, layer), sq);
        }
    }
    return sq;
}

/*
 * Send the parallax cut-outs of the mesh, one for each plane but the deepest. Sends nothing
 * for a mesh dressed without parallax. Call inside pvr_list_begin(PVR_LIST_PT_POLY), between
 * sh4der_sqsend_begin and sh4der_sqsend_end, under the matrix hacc_pbr_draw_opaque used.
 * Cost: the mesh is sent mat->planes - 1 times. Each cut-out reads the height texture over the
 * pixels of its plane.
 */
static inline uint32_t hacc_pbr_draw_punch(const hacc_pbr_mesh_t *inst,
                                           const hacc_pbr_material_t *mat,
                                           uint32_t sq) {
    uint32_t plane;

    if (!hacc_pbr_mesh_has_pom(inst)) {
        return sq;
    }
    for (plane = 0u; plane + 1u < inst->planes; plane++) {
        const hacc_pbr_cell_geo_t *geo = hacc_pbr_plane_cells_(inst, plane);

        if (geo) {
            sq = hacc_pbr_send_cells_(geo, &mat->cut_hdr[plane], inst->layer_count, sq);
            continue;
        }
        sq = hacc_pbr_send_(inst, &mat->cut_hdr[plane],
                            hacc_pbr_stream_(inst, hacc_pbr_cut_index_(inst, plane)), sq);
    }
    return sq;
}

/*
 * Send the layers of one material layer on every parallax plane that needs it: an opaque
 * kind on every plane but the deepest (which the opaque list drew), any other kind on all.
 * One header, then each plane's stream.
 */
static inline uint32_t hacc_pbr_draw_layer_steps_(const hacc_pbr_mesh_t *inst,
                                                  const hacc_pbr_material_t *mat,
                                                  uint32_t layer,
                                                  uint32_t sq) {
    uint32_t planes = inst->planes;
    uint32_t plane;

    if (hacc_pbr_kind_is_opaque(mat->layers[layer].kind)) {
        planes--;
    }
    sq = sh4der_sqsend_hdr32(sq, &mat->step_hdr[layer]);
    for (plane = 0u; plane < planes; plane++) {
        const uint32_t index = hacc_pbr_layer_index_(inst, plane, layer);
        const hacc_pbr_cell_geo_t *geo = hacc_pbr_plane_cells_(inst, plane);

        if (geo) {
            if (geo->vtx_count > 0u) {
                ksma_meshr_send_ta(hacc_pbr_cell_stream_(geo, layer), geo->vtx_count, &sq);
            }
            continue;
        }
        ksma_meshr_send_ta(hacc_pbr_stream_(inst, index), inst->vtx_count, &sq);
    }
    return sq;
}

/* Send the parallax shadow layers, one for each of the nearest inst->shadows planes. */
static inline uint32_t hacc_pbr_draw_shadows_(const hacc_pbr_mesh_t *inst,
                                              const hacc_pbr_material_t *mat,
                                              uint32_t sq) {
    uint32_t shadow;

    for (shadow = 0u; shadow < inst->shadows; shadow++) {
        const hacc_pbr_cell_geo_t *geo = hacc_pbr_shadow_cells_(inst, shadow);

        if (geo) {
            sq = hacc_pbr_send_cells_(geo, &mat->shadow_hdr[shadow], 0u, sq);
            continue;
        }
        sq = hacc_pbr_send_(inst, &mat->shadow_hdr[shadow],
                            hacc_pbr_stream_(inst, hacc_pbr_shadow_index_(inst, shadow)), sq);
    }
    return sq;
}

/*
 * Send the translucent layers of the mesh, in order. Call inside
 * pvr_list_begin(PVR_LIST_TR_POLY), between sh4der_sqsend_begin and sh4der_sqsend_end; sq is
 * the store-queue address and the new one is returned.
 *
 * The transform matrix must hold exactly the matrix hacc_pbr_draw_opaque was given for this
 * mesh in this frame, bit for bit: build it with the same calls from the same values, or
 * keep a copy and load it again. Only then do the layers come out at the depth of the
 * opaque layer. The translucent list must keep submission order (autosort_disabled).
 * Cost: without parallax, the mesh is transformed and sent once for each translucent layer.
 * With parallax, it is sent once a drawn plane for each layer (one fewer for the opaque one), and
 * once more for each shadow layer (hacc_pbr_pom_shadow_count: 0 to 2).
 */
static inline uint32_t hacc_pbr_draw_layers(const hacc_pbr_mesh_t *inst,
                                            const hacc_pbr_material_t *mat,
                                            uint32_t sq) {
    uint32_t layer;

    for (layer = 0u; layer < inst->layer_count; layer++) {
        const hacc_pbr_layer_t *l = &mat->layers[layer];

        if (hacc_pbr_mesh_has_pom(inst)) {
            sq = hacc_pbr_draw_layer_steps_(inst, mat, layer, sq);
        } else if (!hacc_pbr_kind_is_opaque(l->kind)) {
            sq = hacc_pbr_send_(inst, &l->hdr, hacc_pbr_mesh_stream_(inst, layer), sq);
        }
    }
    sq = hacc_pbr_draw_shadows_(inst, mat, sq);
    return sq;
}
#endif

#endif
