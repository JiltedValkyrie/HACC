/*
 * HACC Effect: post-process volumes. Boxes and spheres placed in a level change the camera's
 * picture as the camera enters them: exposure, tint, lift, a colour look, a vignette, film
 * grain and letterbox bars, plus a few effect strengths the program reads and applies itself
 * (night vision, colour fringes, ink, whatever it draws).
 *
 * File: include/hacc/effects/post/ppv.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 *
 * Every pixel is shaded by the graphics chip. The SH-4 blends a few settings once a frame
 * and rewrites one palette and 63 vertex colours when a setting has moved.
 *
 * What each setting costs. "u" is one untextured layer over the picture and "t" one textured
 * layer (3.1 ms and 6.3 ms at 640 x 480, 0.78 ms and 1.6 ms at 320 x 240):
 *   exposure up to 1, tint, lift   nothing with a scene target: they ride on the stretch to
 *                                  the screen. Without one: 1 u for the gain, 1 u for the lift
 *   exposure above 1, up to 2      1 u
 *   look                           no layer: the palette the world draws through is rewritten
 *   vignette                       1 u
 *   vignette with grain            1 t in place of that 1 u
 *   letterbox                      two bars, 1 u over the part they cover
 *   the stretch to the screen      1 t at the size of the screen
 *
 * How the look works. The world's PAL8 textures are drawn through one palette bank. A look is
 * that palette passed through a grade function at load time. Two looks are cross-faded by
 * blending their two tables on the SH-4. The chip reads the palette while it renders, and it
 * may still be rendering the frame before the one being built, so a bank is never written
 * while a frame that used it can still be on the chip. The header keeps two banks: it writes
 * the spare one, draws with it from the next frame on, and leaves the old one alone for one
 * more frame. A fading look therefore changes every second frame. Ask hacc_ppv_look_bank
 * each frame which bank to draw the world's palette textures with.
 *
 * Palette format. The looks are kept as ARGB8888 and packed into the format the chip holds
 * when a bank is written (core/palette_format.h, which alone sets that format). Under the
 * default ARGB4444 each channel of a look has 4 bits, so a grade has 16 levels per channel and
 * shows steps in smooth gradients. A program that wants smooth 8-bit grades sets ARGB8888 with
 * hacc_palette_format_set before hacc_ppv_init, at about twice the cost per palettised texel.
 * The two banks are 256-entry banks 0 to 3, which share palette memory with every other
 * palette user: bank 3 is the same memory as the 16-entry banks 48 to 63.
 *
 * How to use it:
 *   1. At load time, with nothing rendering: hacc_ppv_init, hacc_ppv_look_register for each
 *      look, and hacc_ppv_add for each volume.
 *   2. Each frame, before drawing: hacc_ppv_update with the camera position, then
 *      hacc_ppv_emit_scene. Draw the world, picking PAL8 headers by hacc_ppv_look_bank.
 *   3. After the world, inside the same translucent list: hacc_ppv_emit_post.
 *   4. With a scene target, in the scene that goes to the screen: hacc_ppv_emit_present.
 *
 * The translucent list must keep the order polygons are sent in (autosort_disabled in
 * pvr_init_params_t), or the layers must be the nearest things in it.
 */

#ifndef HACC_EFFECTS_PPV_H
#define HACC_EFFECTS_PPV_H

#include <stdbool.h>
#include <stdint.h>
#include "../../core/types.h"
#include "../../core/palette_format.h"
#include "../../math/lut_pal.h"

/* Most volumes one hacc_ppv_t holds. */
#define HACC_PPV_VOLUME_MAX     16u
/* Most looks, counting look 0, which is the palette unchanged. */
#define HACC_PPV_LOOK_MAX       8u
#define HACC_PPV_LOOK_IDENTITY  0u

/* A table blend weight is a whole number of 256ths: 0 gives table A and 256 table B. */
#define HACC_PPV_WEIGHT_ONE     256u
#define HACC_PPV_WEIGHT_SHIFT   8u
/* The red and blue channels of an ARGB8888 value, and its alpha and green channels. */
#define HACC_PPV_MASK_RB        0x00ff00ffu
#define HACC_PPV_MASK_AG        0xff00ff00u

/* Where the two palette banks stand in the write, switch and rest cycle. */
typedef enum hacc_ppv_bank_state {
    /* Both banks are settled. The spare one may be written. */
    HACC_PPV_BANK_IDLE = 0,
    /* The spare bank was written this frame. The next frame draws with it. */
    HACC_PPV_BANK_WRITTEN,
    /* The banks were switched this frame. The old bank may still be read by the chip. */
    HACC_PPV_BANK_SWITCHED
} hacc_ppv_bank_state_t;

/* The two palette banks of the look: the one polygons use this frame and the spare one. */
typedef struct hacc_ppv_banks {
    uint32_t              live;
    uint32_t              spare;
    hacc_ppv_bank_state_t state;
} hacc_ppv_banks_t;

/* Start with bank live in use and bank spare free. */
static inline void hacc_ppv_banks_init(hacc_ppv_banks_t *banks, uint32_t live, uint32_t spare) {
    banks->live = live;
    banks->spare = spare;
    banks->state = HACC_PPV_BANK_IDLE;
}

/*
 * Move the cycle on by one frame. Call once a frame, before any polygon of the frame is
 * sent. Returns true when the spare bank may be written during this frame; the caller then
 * writes it and calls hacc_ppv_banks_written. After a write, the next frame draws with the
 * new bank, and the frame after that is the first that may write again.
 */
static inline bool hacc_ppv_banks_step(hacc_ppv_banks_t *banks) {
    if (banks->state == HACC_PPV_BANK_WRITTEN) {
        const uint32_t old_live = banks->live;

        banks->live = banks->spare;
        banks->spare = old_live;
        banks->state = HACC_PPV_BANK_SWITCHED;
        return false;
    }
    banks->state = HACC_PPV_BANK_IDLE;
    return true;
}

/* Record that the spare bank was written during this frame. */
static inline void hacc_ppv_banks_written(hacc_ppv_banks_t *banks) {
    banks->state = HACC_PPV_BANK_WRITTEN;
}

/*
 * Blend two ARGB8888 colours, channel by channel: a at weight 0, b at weight 256
 * (HACC_PPV_WEIGHT_ONE). Both ends are exact. Between them each channel is rounded down.
 */
static inline uint32_t hacc_ppv_blend_argb(uint32_t a, uint32_t b, uint32_t weight) {
    const uint32_t keep = HACC_PPV_WEIGHT_ONE - weight;
    const uint32_t a_rb = a & HACC_PPV_MASK_RB;
    const uint32_t b_rb = b & HACC_PPV_MASK_RB;
    const uint32_t a_ag = (a >> HACC_PPV_WEIGHT_SHIFT) & HACC_PPV_MASK_RB;
    const uint32_t b_ag = (b >> HACC_PPV_WEIGHT_SHIFT) & HACC_PPV_MASK_RB;
    const uint32_t rb = ((a_rb * keep + b_rb * weight) >> HACC_PPV_WEIGHT_SHIFT) &
                        HACC_PPV_MASK_RB;
    const uint32_t ag = (a_ag * keep + b_ag * weight) & HACC_PPV_MASK_AG;

    return rb | ag;
}

/* Blend two palette tables of 256 entries into out with hacc_ppv_blend_argb. */
static inline void hacc_ppv_blend_table(uint32_t out[HACC_LUT_SIZE],
                                        const uint32_t a[HACC_LUT_SIZE],
                                        const uint32_t b[HACC_LUT_SIZE],
                                        uint32_t weight) {
    uint32_t i;

    for (i = 0u; i < HACC_LUT_SIZE; i++) {
        out[i] = hacc_ppv_blend_argb(a[i], b[i], weight);
    }
}

/*
 * Pack a table of 256 ARGB8888 colours into palette entries of format fmt, as the bank
 * write does. Under ARGB4444 each channel keeps its top 4 bits.
 */
static inline void hacc_ppv_pack_table(uint32_t out[HACC_LUT_SIZE],
                                       const uint32_t table[HACC_LUT_SIZE],
                                       hacc_palette_format_t fmt) {
    uint32_t i;

    for (i = 0u; i < HACC_LUT_SIZE; i++) {
        out[i] = hacc_palette_pack_as(fmt, table[i]);
    }
}

#ifdef _arch_dreamcast
#include <kos.h>
#include <sh4zam/shz_sh4zam.h>
#include "sh4der_sqsend.h"
#include "../../core/lib_compat.h"
#include "../../core/sq.h"
#include "../../math/blend_alu.h"

/* The overlay that carries the vignette and the grain is a grid of 8 x 6 quads. */
#define HACC_PPV_GRID_COLS        8u
#define HACC_PPV_GRID_ROWS        6u
#define HACC_PPV_GRID_POINTS      ((HACC_PPV_GRID_COLS + 1u) * (HACC_PPV_GRID_ROWS + 1u))
/* It is sent as one triangle strip for each row of quads. */
#define HACC_PPV_STRIP_VERTS      (2u * (HACC_PPV_GRID_COLS + 1u))
#define HACC_PPV_OVERLAY_VERTS    (HACC_PPV_STRIP_VERTS * HACC_PPV_GRID_ROWS)

/* Depth slots the post layers use, counted up from the first one in steps of 1. */
#define HACC_PPV_Z_BOOST          0.0f
#define HACC_PPV_Z_GAIN           1.0f
#define HACC_PPV_Z_LIFT           2.0f
#define HACC_PPV_Z_OVERLAY        3.0f
#define HACC_PPV_Z_BARS           4.0f
#define HACC_PPV_Z_SLOTS          5u

/* Limits of the settings. */
#define HACC_PPV_EXPOSURE_MAX     2.0f
#define HACC_PPV_LETTERBOX_MAX    0.5f
#define HACC_PPV_RADIUS_MIN       0.05f

/* A setting that has moved by less than this is not worth a rebuild. */
#define HACC_PPV_QUANT_STEPS      64.0f
#define HACC_PPV_LOOK_WEIGHT_STEP (HACC_PPV_WEIGHT_ONE / 64u)
/* Half a colour step: an exposure this close to 1, or a bar this thin, draws nothing. */
#define HACC_PPV_EPSILON          (0.5f / 255.0f)

#define HACC_PPV_CHANNEL_MAX      255.0f
#define HACC_PPV_ROUND            0.5f
#define HACC_PPV_RED_SHIFT        16u
#define HACC_PPV_GREEN_SHIFT      8u
/* Where the user clip mode sits in a polygon header's command word (PVR_TA_CMD_USERCLIP). */
#define HACC_PPV_CLIP_SHIFT       16u

/* Measured chip time for one layer, in milliseconds for each pixel it covers. */
#define HACC_PPV_MS_PER_PX_UNTEX  (3.1f / 307200.0f)
#define HACC_PPV_MS_PER_PX_TEX    (6.3f / 307200.0f)

/* Bits of a volume's override mask: which settings the volume changes. */
enum hacc_ppv_set {
    HACC_PPV_SET_EXPOSURE  = 0x01u,
    HACC_PPV_SET_TINT      = 0x02u,
    HACC_PPV_SET_LIFT      = 0x04u,
    HACC_PPV_SET_LOOK      = 0x08u,
    HACC_PPV_SET_VIGNETTE  = 0x10u,
    HACC_PPV_SET_GRAIN     = 0x20u,
    HACC_PPV_SET_LETTERBOX = 0x40u,
    HACC_PPV_SET_FX        = 0x80u,
    HACC_PPV_SET_ALL       = 0xffu
};

/* Effect strengths a volume can carry for the program to apply (hacc_ppv_fx). */
#define HACC_PPV_FX_COUNT         4u

/*
 * The settings. Each has a neutral value at which it draws nothing.
 *   exposure            gain on the picture, 0 to 2. Neutral 1
 *   tint                gain for red, green and blue, 0 to 1 each. Neutral 1
 *   lift                added to red, green and blue, 0 to 1 each. Neutral 0
 *   look_weight         0 shows look_a, 1 shows look_b. Neutral 0
 *   vignette_strength   how dark the corners get, 0 to 1. Neutral 0
 *   vignette_radius     distance from the centre at which the full strength is reached, as
 *                       a fraction of the distance to a corner. Neutral 1
 *   grain_strength      how much of the grain tile shows, 0 to 1. Neutral 0
 *   letterbox           height of each bar as a fraction of the picture, 0 to 0.5. Neutral 0
 *   look_a, look_b      look numbers given to hacc_ppv_look_register. Neutral 0, the
 *                       palette unchanged
 *   fx                  strengths of effects the program draws itself, 0 to 1 each. They
 *                       blend at volume edges like the other settings; ppv draws nothing for
 *                       them. Neutral 0
 */
typedef struct hacc_ppv_settings {
    float    exposure;
    float    tint[3];
    float    lift[3];
    float    look_weight;
    float    vignette_strength;
    float    vignette_radius;
    float    grain_strength;
    float    letterbox;
    uint16_t look_a;
    uint16_t look_b;
    float    fx[HACC_PPV_FX_COUNT];
} hacc_ppv_settings_t;

/* Every setting at its neutral value. */
#define HACC_PPV_SETTINGS_NEUTRAL_INIT \
    { 1.0f, { 1.0f, 1.0f, 1.0f }, { 0.0f, 0.0f, 0.0f }, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, \
      HACC_PPV_LOOK_IDENTITY, HACC_PPV_LOOK_IDENTITY, { 0.0f, 0.0f, 0.0f, 0.0f } }

/* Shape of a volume. An unbound volume applies everywhere. */
typedef enum hacc_ppv_shape {
    HACC_PPV_SHAPE_BOX = 0,
    HACC_PPV_SHAPE_SPHERE,
    HACC_PPV_SHAPE_UNBOUND
} hacc_ppv_shape_t;

/*
 * One volume.
 *   center         centre, in world units
 *   half_size      half the box's size along its own x, y and z. A sphere's radius is
 *                  half_size[0]
 *   yaw            how far a box is turned about the vertical (y) axis, in radians
 *   blend_radius   how far outside the shape the influence fades out. 0 gives a hard edge
 *   weight         strength at full influence, 0 to 1
 *   priority       where volumes overlap, the higher priority is applied last and wins
 *   override_mask  hacc_ppv_set bits: the settings this volume changes
 *   settings       the values of those settings
 */
typedef struct hacc_ppv_volume {
    hacc_ppv_shape_t    shape;
    float               center[3];
    float               half_size[3];
    float               yaw;
    float               blend_radius;
    float               weight;
    int16_t             priority;
    uint32_t            override_mask;
    hacc_ppv_settings_t settings;
} hacc_ppv_volume_t;

/*
 * What hacc_ppv_init needs to know.
 *   scene_tex           the render target the world is drawn into, RGB565 and not twiddled.
 *                       Null when the world is drawn straight to the screen
 *   scene_w, scene_h    size of the picture the post layers cover, in pixels: the scene
 *                       target's picture, or the screen when scene_tex is null
 *   tex_w, tex_h        size of the scene target's texture. Not used when scene_tex is null
 *   screen_w, screen_h  size of the screen the picture is stretched to
 *   present_list        the list hacc_ppv_emit_present draws in, PVR_LIST_OP_POLY or
 *                       PVR_LIST_TR_POLY
 *   z_first             depth of the first post layer. The layers use HACC_PPV_Z_SLOTS
 *                       depths from here in steps of 1
 *   ease_seconds        time the settings take to follow a change, 0 for at once
 *   palette             the 256 ARGB8888 colours the world's PAL8 textures use. Null when no
 *                       look is wanted; the palette banks are then left alone
 *   bank_a, bank_b      the two palette banks, 0 to 3 and different, that the look owns
 *   grain_tex           a small tiling texture for the grain, or null for none
 *   grain_fmt           its KallistiOS texture format
 *   grain_w, grain_h    its size in texels
 *   grain_filter        its KallistiOS texture filter
 */
typedef struct hacc_ppv_config {
    pvr_ptr_t       scene_tex;
    uint32_t        scene_w;
    uint32_t        scene_h;
    uint32_t        tex_w;
    uint32_t        tex_h;
    uint32_t        screen_w;
    uint32_t        screen_h;
    pvr_list_t      present_list;
    float           z_first;
    float           ease_seconds;
    const uint32_t *palette;
    uint32_t        bank_a;
    uint32_t        bank_b;
    pvr_ptr_t       grain_tex;
    int             grain_fmt;
    uint32_t        grain_w;
    uint32_t        grain_h;
    int             grain_filter;
} hacc_ppv_config_t;

/* A grade function: takes one ARGB8888 palette colour and returns the colour of the look. */
typedef uint32_t (*hacc_ppv_grade_fn)(uint32_t argb, void *user);

/* How the overlay layer is drawn this frame. */
typedef enum hacc_ppv_overlay_mode {
    HACC_PPV_OVERLAY_NONE = 0,
    HACC_PPV_OVERLAY_VIGNETTE,
    HACC_PPV_OVERLAY_GRAIN
} hacc_ppv_overlay_mode_t;

/* The layers the current settings need, worked out by hacc_ppv_update. */
typedef struct hacc_ppv_plan {
    bool                    boost;
    bool                    gain;
    bool                    lift;
    bool                    bars;
    hacc_ppv_overlay_mode_t overlay;
    uint32_t                boost_argb;
    uint32_t                gain_argb;
    uint32_t                lift_argb;
} hacc_ppv_plan_t;

/* Layer counts and chip time of the current settings. */
typedef struct hacc_ppv_cost {
    uint32_t untextured_layers;
    uint32_t textured_layers;
    float    ms;
} hacc_ppv_cost_t;

/* A volume as it is kept, with what hacc_ppv_add works out once. */
typedef struct hacc_ppv_slot {
    hacc_ppv_volume_t volume;
    float             yaw_sin;
    float             yaw_cos;
    float             inv_blend_radius;
    bool              in_use;
} hacc_ppv_slot_t;

/*
 * The state of the post-process volumes. Declare it static: it holds about 15 KB. The
 * overlay's vertices go to the chip by store queue from inside it, so they must sit on 32
 * bytes. Their type (ksma_sqsend_rec_t) is aligned to 32, which aligns the struct too; a static
 * declaration keeps that, but malloc does not, so never put this struct on the heap.
 */
typedef struct hacc_ppv {
    hacc_ppv_config_t    config;
    hacc_ppv_settings_t  base;
    hacc_ppv_settings_t  now;
    hacc_ppv_plan_t      plan;
    hacc_ppv_slot_t      slot[HACC_PPV_VOLUME_MAX];
    uint8_t              order[HACC_PPV_VOLUME_MAX];
    uint32_t             order_count;

    float                pic_w;
    float                pic_h;
    float                present_u;
    float                present_v;

    hacc_alu_t           alu;
    pvr_poly_hdr_t       hdr_grain;
    pvr_poly_hdr_t       hdr_bar;
    pvr_poly_hdr_t       hdr_present;

    hacc_ppv_banks_t     banks;
    uint32_t             look_ready;
    uint32_t             shown_look_a;
    uint32_t             shown_look_b;
    uint32_t             shown_weight;
    bool                 look_dirty;
    uint32_t             look[HACC_PPV_LOOK_MAX][HACC_LUT_SIZE];
    uint32_t             look_work[HACC_LUT_SIZE];

    int32_t              overlay_key_strength;
    int32_t              overlay_key_radius;
    int32_t              overlay_key_grain;
    float                grain_u_per_px;
    float                grain_v_per_px;
    float                grid_r2[HACC_PPV_GRID_POINTS];
    uint8_t              vert_point[HACC_PPV_OVERLAY_VERTS];
    ksma_sqsend_rec_t    overlay[HACC_PPV_OVERLAY_VERTS];
} hacc_ppv_t;

/* A colour channel in 0..1 as a whole number in 0..255, rounded to the nearest. */
static inline uint32_t hacc_ppv_channel_(float v) {
    const float c = shz_clampf(v, 0.0f, 1.0f);

    return (uint32_t)(c * HACC_PPV_CHANNEL_MAX + HACC_PPV_ROUND);
}

/* Pack red, green and blue in 0..1 into an opaque ARGB8888 colour. */
static inline uint32_t hacc_ppv_pack_rgb_(float r, float g, float b) {
    return HACC_LUT_ALPHA_OPAQUE |
           (hacc_ppv_channel_(r) << HACC_PPV_RED_SHIFT) |
           (hacc_ppv_channel_(g) << HACC_PPV_GREEN_SHIFT) |
           hacc_ppv_channel_(b);
}

/* A setting as a whole number of 64ths, to see whether it has moved enough to rebuild. */
static inline int32_t hacc_ppv_quant_(float v) {
    return (int32_t)(v * HACC_PPV_QUANT_STEPS + HACC_PPV_ROUND);
}

/*
 * Move the settings in dst towards src by weight w (0 keeps dst, 1 gives src), for the
 * settings named in mask. The look numbers do not blend: they are taken from src as soon as
 * w is above 0, and only the look weight fades.
 */
static inline void hacc_ppv_mix_(hacc_ppv_settings_t *dst,
                                 const hacc_ppv_settings_t *src,
                                 uint32_t mask,
                                 float w) {
    uint32_t c;

    if (mask & HACC_PPV_SET_EXPOSURE) {
        dst->exposure = shz_lerpf(dst->exposure, src->exposure, w);
    }
    for (c = 0u; c < 3u; c++) {
        if (mask & HACC_PPV_SET_TINT) {
            dst->tint[c] = shz_lerpf(dst->tint[c], src->tint[c], w);
        }
        if (mask & HACC_PPV_SET_LIFT) {
            dst->lift[c] = shz_lerpf(dst->lift[c], src->lift[c], w);
        }
    }
    if (mask & HACC_PPV_SET_LOOK) {
        if (w > 0.0f) {
            dst->look_a = src->look_a;
            dst->look_b = src->look_b;
        }
        dst->look_weight = shz_lerpf(dst->look_weight, src->look_weight, w);
    }
    if (mask & HACC_PPV_SET_VIGNETTE) {
        dst->vignette_strength = shz_lerpf(dst->vignette_strength, src->vignette_strength, w);
        dst->vignette_radius = shz_lerpf(dst->vignette_radius, src->vignette_radius, w);
    }
    if (mask & HACC_PPV_SET_GRAIN) {
        dst->grain_strength = shz_lerpf(dst->grain_strength, src->grain_strength, w);
    }
    if (mask & HACC_PPV_SET_LETTERBOX) {
        dst->letterbox = shz_lerpf(dst->letterbox, src->letterbox, w);
    }
    if (mask & HACC_PPV_SET_FX) {
        for (c = 0u; c < HACC_PPV_FX_COUNT; c++) {
            dst->fx[c] = shz_lerpf(dst->fx[c], src->fx[c], w);
        }
    }
}

/* How strongly a volume acts on a camera at cam: its weight inside, fading to 0 outside. */
static inline float hacc_ppv_influence_(const hacc_ppv_slot_t *slot, shz_vec3_t cam) {
    const hacc_ppv_volume_t *v = &slot->volume;
    const shz_vec3_t center = shz_vec3_init(v->center[0], v->center[1], v->center[2]);
    const shz_vec3_t d = shz_vec3_sub(cam, center);
    const float blend = v->blend_radius;
    float dist2;
    float dist;

    if (v->shape == HACC_PPV_SHAPE_UNBOUND) {
        return v->weight;
    }
    if (v->shape == HACC_PPV_SHAPE_SPHERE) {
        const float radius = v->half_size[0];
        const float outer = radius + blend;

        dist2 = shz_vec3_magnitude_sqr(d);
        if (dist2 <= radius * radius) {
            return v->weight;
        }
        if (dist2 >= outer * outer) {
            return 0.0f;
        }
        dist = shz_sqrtf(dist2) - radius;
    } else {
        const shz_vec3_t half = shz_vec3_init(v->half_size[0], v->half_size[1],
                                              v->half_size[2]);
        const shz_vec3_t local = shz_vec3_init(d.x * slot->yaw_cos + d.z * slot->yaw_sin,
                                               d.y,
                                               d.z * slot->yaw_cos - d.x * slot->yaw_sin);
        const shz_vec3_t over = shz_vec3_sub(shz_vec3_abs(local), half);
        const shz_vec3_t outside = shz_vec3_maxv(over, shz_vec3_fill(0.0f));

        dist2 = shz_vec3_magnitude_sqr(outside);
        if (dist2 <= 0.0f) {
            return v->weight;
        }
        if (dist2 >= blend * blend) {
            return 0.0f;
        }
        dist = shz_sqrtf(dist2);
    }
    return v->weight * (1.0f - shz_smoothstepf(dist * slot->inv_blend_radius, 0.0f, 1.0f));
}

/* Work out which layers the settings in ppv->now need, and their colours. */
static inline void hacc_ppv_plan_(hacc_ppv_t *ppv) {
    const hacc_ppv_settings_t *s = &ppv->now;
    hacc_ppv_plan_t *plan = &ppv->plan;
    const float exposure = shz_clampf(s->exposure, 0.0f, HACC_PPV_EXPOSURE_MAX);
    const float fold = shz_fminf(exposure, 1.0f);
    const float boost = exposure - 1.0f;
    const bool direct = ppv->config.scene_tex == NULL;
    const bool grain = ppv->config.grain_tex != NULL && s->grain_strength > HACC_PPV_EPSILON;

    plan->boost_argb = hacc_ppv_pack_rgb_(boost, boost, boost);
    plan->gain_argb = hacc_ppv_pack_rgb_(s->tint[0] * fold, s->tint[1] * fold,
                                         s->tint[2] * fold);
    plan->lift_argb = hacc_ppv_pack_rgb_(s->lift[0], s->lift[1], s->lift[2]);
    plan->boost = boost > HACC_PPV_EPSILON;
    plan->gain = direct && plan->gain_argb != HACC_COL_WHITE;
    plan->lift = direct && plan->lift_argb != HACC_COL_BLACK;
    plan->bars = s->letterbox > HACC_PPV_EPSILON;
    plan->overlay = HACC_PPV_OVERLAY_NONE;
    if (grain) {
        plan->overlay = HACC_PPV_OVERLAY_GRAIN;
    } else if (s->vignette_strength > HACC_PPV_EPSILON) {
        plan->overlay = HACC_PPV_OVERLAY_VIGNETTE;
    }
}

/*
 * Rewrite the overlay's vertex colours when the vignette or the grain has moved by a 64th.
 * A vertex is darkened by strength x (its distance from the centre / radius) squared,
 * limited at the full strength. With grain, the colour weighs the grain tile and the offset
 * colour carries the rest, so the layer multiplies the picture by
 * vignette x (1 - grain + grain x tile).
 */
static inline void hacc_ppv_overlay_colours_(hacc_ppv_t *ppv) {
    const hacc_ppv_settings_t *s = &ppv->now;
    const bool grain = ppv->plan.overlay == HACC_PPV_OVERLAY_GRAIN;
    const float strength = shz_clampf(s->vignette_strength, 0.0f, 1.0f);
    const float radius = shz_fmaxf(s->vignette_radius, HACC_PPV_RADIUS_MIN);
    const float inv_r2 = shz_invf(radius * radius);
    const float g = grain ? shz_clampf(s->grain_strength, 0.0f, 1.0f) : 0.0f;
    const int32_t key_strength = hacc_ppv_quant_(strength);
    const int32_t key_radius = hacc_ppv_quant_(radius);
    const int32_t key_grain = hacc_ppv_quant_(g);
    uint32_t point_argb[HACC_PPV_GRID_POINTS];
    uint32_t point_oargb[HACC_PPV_GRID_POINTS];
    uint32_t i;

    if (key_strength == ppv->overlay_key_strength && key_radius == ppv->overlay_key_radius &&
        key_grain == ppv->overlay_key_grain) {
        return;
    }
    ppv->overlay_key_strength = key_strength;
    ppv->overlay_key_radius = key_radius;
    ppv->overlay_key_grain = key_grain;

    for (i = 0u; i < HACC_PPV_GRID_POINTS; i++) {
        const float dark = strength * shz_fminf(ppv->grid_r2[i] * inv_r2, 1.0f);
        const float vig = 1.0f - dark;
        const float tile = vig * g;
        const float rest = vig - tile;

        if (grain) {
            point_argb[i] = hacc_ppv_pack_rgb_(tile, tile, tile);
            point_oargb[i] = hacc_ppv_pack_rgb_(rest, rest, rest);
        } else {
            point_argb[i] = hacc_ppv_pack_rgb_(vig, vig, vig);
            point_oargb[i] = HACC_COL_BLACK;
        }
    }
    for (i = 0u; i < HACC_PPV_OVERLAY_VERTS; i++) {
        const uint32_t point = ppv->vert_point[i];

        ppv->overlay[i].argb = point_argb[point];
        ppv->overlay[i].oargb = point_oargb[point];
    }
}

/* Build the overlay grid once: positions, grain texture coordinates and strip order. */
static inline void hacc_ppv_overlay_build_(hacc_ppv_t *ppv) {
    const hacc_ppv_config_t *cfg = &ppv->config;
    const float inv_cols = shz_invf((float)HACC_PPV_GRID_COLS);
    const float inv_rows = shz_invf((float)HACC_PPV_GRID_ROWS);
    const float z = cfg->z_first + HACC_PPV_Z_OVERLAY;
    float u_per_px = 0.0f;
    float v_per_px = 0.0f;
    uint32_t row;
    uint32_t n = 0u;

    if (cfg->grain_tex != NULL) {
        u_per_px = shz_invf((float)cfg->grain_w);
        v_per_px = shz_invf((float)cfg->grain_h);
    }
    ppv->grain_u_per_px = u_per_px;
    ppv->grain_v_per_px = v_per_px;
    for (row = 0u; row <= HACC_PPV_GRID_ROWS; row++) {
        uint32_t col;

        for (col = 0u; col <= HACC_PPV_GRID_COLS; col++) {
            const float fx = 2.0f * (float)col * inv_cols - 1.0f;
            const float fy = 2.0f * (float)row * inv_rows - 1.0f;

            /* 0 at the centre of the picture and 1 at its corners. */
            ppv->grid_r2[row * (HACC_PPV_GRID_COLS + 1u) + col] = 0.5f * (fx * fx + fy * fy);
        }
    }
    for (row = 0u; row < HACC_PPV_GRID_ROWS; row++) {
        uint32_t k;

        for (k = 0u; k < HACC_PPV_STRIP_VERTS; k++) {
            const uint32_t col = k >> 1;
            const uint32_t point_row = row + (k & 1u);
            const float x = (float)col * inv_cols * ppv->pic_w;
            const float y = (float)point_row * inv_rows * ppv->pic_h;
            ksma_sqsend_rec_t *rec = &ppv->overlay[n];

            rec->flags = PVR_CMD_VERTEX;
            if (k == HACC_PPV_STRIP_VERTS - 1u) {
                rec->flags = PVR_CMD_VERTEX_EOL;
            }
            rec->x = x;
            rec->y = y;
            rec->z = z;
            rec->u = x * u_per_px;
            rec->v = y * v_per_px;
            rec->argb = HACC_COL_WHITE;
            rec->oargb = HACC_COL_BLACK;
            ppv->vert_point[n] = (uint8_t)(point_row * (HACC_PPV_GRID_COLS + 1u) + col);
            n++;
        }
    }
}

/* Compile the headers of the grain layer, the letterbox bars and the stretch to the screen. */
static inline void hacc_ppv_headers_(hacc_ppv_t *ppv) {
    const hacc_ppv_config_t *cfg = &ppv->config;
    pvr_poly_cxt_t cxt;

    hacc_alu_init(&ppv->alu);

    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_ONE;
    cxt.blend.dst = PVR_BLEND_ZERO;
    pvr_poly_compile(&ppv->hdr_bar, &cxt);

    if (cfg->grain_tex != NULL) {
        pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, cfg->grain_fmt, (int)cfg->grain_w,
                         (int)cfg->grain_h, cfg->grain_tex, cfg->grain_filter);
        cxt.gen.culling = PVR_CULLING_NONE;
        cxt.gen.specular = true;
        cxt.txr.env = PVR_TXRENV_MODULATE;
        cxt.txr.uv_clamp = PVR_UVCLAMP_NONE;
        cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = PVR_BLEND_ZERO;
        cxt.blend.dst = PVR_BLEND_DESTCOLOR;
        pvr_poly_compile(&ppv->hdr_grain, &cxt);
    }
    if (cfg->scene_tex != NULL) {
        hacc_fma_compile_hdr(&ppv->hdr_present, cfg->present_list,
                             PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED, (int)cfg->tex_w,
                             (int)cfg->tex_h, cfg->scene_tex, PVR_FILTER_BILINEAR);
    }
}

/*
 * Write 256 ARGB8888 colours into one palette bank, packed in the format the chip holds now.
 * Only the entries are written; the format is left as it is.
 */
static inline void hacc_ppv_write_bank_(uint32_t bank, const uint32_t table[HACC_LUT_SIZE]) {
    const uint32_t first = bank * HACC_LUT_SIZE;
    const hacc_palette_format_t fmt = hacc_palette_format_get();
    uint32_t i;

    for (i = 0u; i < HACC_LUT_SIZE; i++) {
        pvr_set_pal_entry(first + i, hacc_palette_pack_as(fmt, table[i]));
    }
}

/* A look number that was never registered shows the palette unchanged. */
static inline uint32_t hacc_ppv_look_id_(const hacc_ppv_t *ppv, uint32_t id) {
    if (id >= HACC_PPV_LOOK_MAX || (ppv->look_ready & (1u << id)) == 0u) {
        return HACC_PPV_LOOK_IDENTITY;
    }
    return id;
}

/* The current look weight as a whole number of 256ths. */
static inline uint32_t hacc_ppv_look_weight_(const hacc_ppv_t *ppv) {
    const float w = shz_clampf(ppv->now.look_weight, 0.0f, 1.0f);

    return (uint32_t)(w * (float)HACC_PPV_WEIGHT_ONE + HACC_PPV_ROUND);
}

/*
 * Set the volumes up. Call at load time, after pvr_init and after the frame's palette format
 * is set (hacc_palette_format_set), while nothing is rendering. base holds the settings that
 * apply outside every volume. With a palette this writes it to bank_a, packed in the chip's
 * palette format; the format itself is not changed.
 *
 * Returns false, with nothing written to the chip, when the picture or screen size is 0,
 * when a scene target or a grain tile is given without its texture size, or when a palette
 * is given and the two banks are the same or above 3.
 *
 * Cost: about 15 KB of main memory in ppv. No video memory of its own.
 */
static inline bool hacc_ppv_init(hacc_ppv_t *ppv,
                                 const hacc_ppv_config_t *config,
                                 const hacc_ppv_settings_t *base) {
    uint32_t i;

    if (config->scene_w == 0u || config->scene_h == 0u ||
        config->screen_w == 0u || config->screen_h == 0u) {
        return false;
    }
    if (config->scene_tex != NULL && (config->tex_w == 0u || config->tex_h == 0u)) {
        return false;
    }
    if (config->grain_tex != NULL && (config->grain_w == 0u || config->grain_h == 0u)) {
        return false;
    }
    if (config->palette != NULL &&
        (config->bank_a >= HACC_LUT_BANK_COUNT || config->bank_b >= HACC_LUT_BANK_COUNT ||
         config->bank_a == config->bank_b)) {
        return false;
    }

    ppv->config = *config;
    ppv->base = *base;
    ppv->now = *base;
    ppv->order_count = 0u;
    for (i = 0u; i < HACC_PPV_VOLUME_MAX; i++) {
        ppv->slot[i].in_use = false;
    }
    ppv->pic_w = (float)config->scene_w;
    ppv->pic_h = (float)config->scene_h;
    ppv->present_u = 1.0f;
    ppv->present_v = 1.0f;
    if (config->scene_tex != NULL) {
        ppv->present_u = shz_divf((float)config->scene_w, (float)config->tex_w);
        ppv->present_v = shz_divf((float)config->scene_h, (float)config->tex_h);
    }

    hacc_ppv_headers_(ppv);
    hacc_ppv_overlay_build_(ppv);
    /* Keys no setting can give, so the first update writes the overlay's colours. */
    ppv->overlay_key_strength = -1;
    ppv->overlay_key_radius = -1;
    ppv->overlay_key_grain = -1;

    hacc_ppv_banks_init(&ppv->banks, config->bank_a, config->bank_b);
    ppv->look_ready = 0u;
    ppv->look_dirty = false;
    ppv->shown_look_a = HACC_PPV_LOOK_IDENTITY;
    ppv->shown_look_b = HACC_PPV_LOOK_IDENTITY;
    ppv->shown_weight = 0u;
    if (config->palette != NULL) {
        shz_memcpy4(ppv->look[HACC_PPV_LOOK_IDENTITY], config->palette,
                    sizeof(ppv->look[HACC_PPV_LOOK_IDENTITY]));
        ppv->look_ready = 1u << HACC_PPV_LOOK_IDENTITY;
        hacc_ppv_write_bank_(ppv->banks.live, ppv->look[HACC_PPV_LOOK_IDENTITY]);
    }

    hacc_ppv_plan_(ppv);
    hacc_ppv_overlay_colours_(ppv);
    return true;
}

/*
 * Build look number id (1 to HACC_PPV_LOOK_MAX - 1) by passing each of the 256 palette
 * colours through grade, which is called with user. Call at load time. A look may be built
 * again later, but a look that is on screen only changes at its next cross-fade.
 * Returns false when ppv has no palette or id is out of range. Cost: 1,024 bytes of ppv are
 * filled; nothing is written to the chip.
 */
static inline bool hacc_ppv_look_register(hacc_ppv_t *ppv,
                                          uint32_t id,
                                          hacc_ppv_grade_fn grade,
                                          void *user) {
    uint32_t i;

    if (ppv->config.palette == NULL || id == HACC_PPV_LOOK_IDENTITY ||
        id >= HACC_PPV_LOOK_MAX) {
        return false;
    }
    for (i = 0u; i < HACC_LUT_SIZE; i++) {
        ppv->look[id][i] = grade(ppv->config.palette[i], user);
    }
    ppv->look_ready |= 1u << id;
    return true;
}

/*
 * Add a volume. Returns its id, or -1 when HACC_PPV_VOLUME_MAX volumes are in use. The
 * volume is copied, so the caller's copy may go.
 */
static inline int hacc_ppv_add(hacc_ppv_t *ppv, const hacc_ppv_volume_t *volume) {
    const shz_sincos_t turn = shz_sincosf(volume->yaw);
    hacc_ppv_slot_t *slot = NULL;
    uint32_t id;
    uint32_t at;
    uint32_t i;

    for (id = 0u; id < HACC_PPV_VOLUME_MAX; id++) {
        if (!ppv->slot[id].in_use) {
            slot = &ppv->slot[id];
            break;
        }
    }
    if (slot == NULL) {
        return -1;
    }
    slot->volume = *volume;
    slot->yaw_sin = turn.sin;
    slot->yaw_cos = turn.cos;
    slot->inv_blend_radius = 0.0f;
    if (volume->blend_radius > 0.0f) {
        slot->inv_blend_radius = shz_invf(volume->blend_radius);
    }
    slot->in_use = true;

    /* Keep the order list sorted by priority, lowest first. Equal ones keep their order. */
    at = ppv->order_count;
    while (at > 0u && ppv->slot[ppv->order[at - 1u]].volume.priority > volume->priority) {
        at--;
    }
    for (i = ppv->order_count; i > at; i--) {
        ppv->order[i] = ppv->order[i - 1u];
    }
    ppv->order[at] = (uint8_t)id;
    ppv->order_count++;
    return (int)id;
}

/* Remove the volume hacc_ppv_add returned id for. An id that is not in use is ignored. */
static inline void hacc_ppv_remove(hacc_ppv_t *ppv, int id) {
    uint32_t i;
    uint32_t kept = 0u;

    if (id < 0 || id >= (int)HACC_PPV_VOLUME_MAX || !ppv->slot[id].in_use) {
        return;
    }
    ppv->slot[id].in_use = false;
    for (i = 0u; i < ppv->order_count; i++) {
        if (ppv->order[i] != (uint8_t)id) {
            ppv->order[kept] = ppv->order[i];
            kept++;
        }
    }
    ppv->order_count = kept;
}

/*
 * Each frame, before drawing: blend the volumes for a camera at camera (x, y, z in world
 * units), ease the result over the time set at init, and rebuild what a moved setting needs.
 * dt is the length of the frame in seconds.
 *
 * Cost on the SH-4: one distance for each volume, about 14 blends for each volume that
 * reaches the camera, and 63 vertex colours when the vignette or the grain has moved.
 */
static inline void hacc_ppv_update(hacc_ppv_t *ppv, const float camera[3], float dt) {
    const shz_vec3_t cam = shz_vec3_init(camera[0], camera[1], camera[2]);
    hacc_ppv_settings_t target = ppv->base;
    float ease = 1.0f;
    uint32_t look_a;
    uint32_t look_b;
    uint32_t weight;
    uint32_t moved;
    uint32_t i;

    for (i = 0u; i < ppv->order_count; i++) {
        const hacc_ppv_slot_t *slot = &ppv->slot[ppv->order[i]];
        const float w = hacc_ppv_influence_(slot, cam);

        if (w > 0.0f) {
            hacc_ppv_mix_(&target, &slot->volume.settings, slot->volume.override_mask, w);
        }
    }
    if (ppv->config.ease_seconds > 0.0f) {
        ease = 0.0f;
        if (dt > 0.0f) {
            ease = dt * shz_invf(ppv->config.ease_seconds + dt);
        }
    }
    hacc_ppv_mix_(&ppv->now, &target, HACC_PPV_SET_ALL, ease);

    hacc_ppv_plan_(ppv);
    if (ppv->plan.overlay != HACC_PPV_OVERLAY_NONE) {
        hacc_ppv_overlay_colours_(ppv);
    }

    if (ppv->config.palette == NULL) {
        return;
    }
    look_a = hacc_ppv_look_id_(ppv, ppv->now.look_a);
    look_b = hacc_ppv_look_id_(ppv, ppv->now.look_b);
    weight = hacc_ppv_look_weight_(ppv);
    if (weight >= ppv->shown_weight) {
        moved = weight - ppv->shown_weight;
    } else {
        moved = ppv->shown_weight - weight;
    }
    /* A fade that has reached either end is always shown exactly. */
    if (moved != 0u && (weight == 0u || weight == HACC_PPV_WEIGHT_ONE)) {
        moved = HACC_PPV_LOOK_WEIGHT_STEP;
    }
    if (look_a != ppv->shown_look_a || look_b != ppv->shown_look_b ||
        moved >= HACC_PPV_LOOK_WEIGHT_STEP) {
        ppv->look_dirty = true;
    }
}

/*
 * Each frame, after hacc_ppv_update and before any polygon of the frame is sent: move the
 * palette banks on, and write the spare bank when the look has changed and the bank is free.
 * Cost: nothing on most frames; 256 register writes (about 32 us) plus the blend of two
 * tables on a frame that writes.
 */
static inline void hacc_ppv_emit_scene(hacc_ppv_t *ppv) {
    const uint32_t look_a = hacc_ppv_look_id_(ppv, ppv->now.look_a);
    const uint32_t look_b = hacc_ppv_look_id_(ppv, ppv->now.look_b);
    const uint32_t weight = hacc_ppv_look_weight_(ppv);
    const uint32_t *table = ppv->look_work;

    if (ppv->config.palette == NULL) {
        return;
    }
    if (!hacc_ppv_banks_step(&ppv->banks) || !ppv->look_dirty) {
        return;
    }
    if (weight == 0u) {
        table = ppv->look[look_a];
    } else if (weight == HACC_PPV_WEIGHT_ONE) {
        table = ppv->look[look_b];
    } else {
        hacc_ppv_blend_table(ppv->look_work, ppv->look[look_a], ppv->look[look_b], weight);
    }
    hacc_ppv_write_bank_(ppv->banks.spare, table);
    hacc_ppv_banks_written(&ppv->banks);
    ppv->shown_look_a = look_a;
    ppv->shown_look_b = look_b;
    ppv->shown_weight = weight;
    ppv->look_dirty = false;
}

/*
 * The palette bank to draw the world's PAL8 textures with this frame. Valid after
 * hacc_ppv_emit_scene. Keep one compiled header for each of the two banks and pick by this.
 */
static inline uint32_t hacc_ppv_look_bank(const hacc_ppv_t *ppv) {
    return ppv->banks.live;
}

/*
 * The current strength, 0 to 1, of effect number index (below HACC_PPV_FX_COUNT), blended
 * from the volumes by hacc_ppv_update. An index out of range gives 0.
 */
static inline float hacc_ppv_fx(const hacc_ppv_t *ppv, uint32_t index) {
    if (index >= HACC_PPV_FX_COUNT) {
        return 0.0f;
    }
    return shz_clampf(ppv->now.fx[index], 0.0f, 1.0f);
}

/*
 * Make the stretch to the screen draw only inside (PVR_USERCLIP_INSIDE) or outside the user
 * clip rectangle, or everywhere (PVR_USERCLIP_DISABLE, the default), for a split screen that
 * shows the picture on one half. The rectangle is set in the display list by the program.
 * Load time, or between frames.
 */
static inline void hacc_ppv_set_present_clip(hacc_ppv_t *ppv, pvr_clip_mode_t mode) {
    ppv->hdr_present.cmd = (ppv->hdr_present.cmd & ~(uint32_t)PVR_TA_CMD_USERCLIP) |
                           ((uint32_t)mode << HACC_PPV_CLIP_SHIFT);
}

/*
 * Write the look last written into both of the look's banks again, packed in the palette
 * format the chip holds now. Both, because the bank written last may be the spare one that the
 * next frame switches to. Call after hacc_palette_format_set has changed the format, while
 * the chip is idle: palette entries are not converted when the format changes.
 * Cost: 512 register writes (about 64 us).
 */
static inline void hacc_ppv_palette_rewrite(hacc_ppv_t *ppv) {
    const uint32_t weight = ppv->shown_weight;
    const uint32_t *table = ppv->look_work;

    if (ppv->config.palette == NULL) {
        return;
    }
    if (weight == 0u) {
        table = ppv->look[ppv->shown_look_a];
    } else if (weight == HACC_PPV_WEIGHT_ONE) {
        table = ppv->look[ppv->shown_look_b];
    } else {
        hacc_ppv_blend_table(ppv->look_work, ppv->look[ppv->shown_look_a],
                             ppv->look[ppv->shown_look_b], weight);
    }
    hacc_ppv_write_bank_(ppv->banks.live, table);
    hacc_ppv_write_bank_(ppv->banks.spare, table);
}

/*
 * Move the grain tile by (du, dv) texels across the picture, so the grain changes from frame
 * to frame. Rewrites the texture coordinates of the overlay's 126 vertices; call before
 * hacc_ppv_emit_post. Does nothing without a grain tile.
 */
static inline void hacc_ppv_grain_shift(hacc_ppv_t *ppv, float du, float dv) {
    const float u0 = du * ppv->grain_u_per_px;
    const float v0 = dv * ppv->grain_v_per_px;
    uint32_t i;

    if (ppv->config.grain_tex == NULL) {
        return;
    }
    for (i = 0u; i < HACC_PPV_OVERLAY_VERTS; i++) {
        ksma_sqsend_rec_t *rec = &ppv->overlay[i];

        rec->u = shz_fmaf(rec->x, ppv->grain_u_per_px, u0);
        rec->v = shz_fmaf(rec->y, ppv->grain_v_per_px, v0);
    }
}

/* Draw the two letterbox bars, each bar_h pixels high, at depth z. */
static inline void hacc_ppv_bars_(const hacc_ppv_t *ppv, float bar_h, float z) {
    hacc_sq_rect(&ppv->hdr_bar, 0.0f, 0.0f, ppv->pic_w, bar_h, z,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_BLACK, HACC_COL_BLACK);
    hacc_sq_rect(&ppv->hdr_bar, 0.0f, ppv->pic_h - bar_h, ppv->pic_w, ppv->pic_h, z,
                 0.0f, 0.0f, 1.0f, 1.0f, HACC_COL_BLACK, HACC_COL_BLACK);
}

/*
 * Draw the post layers over the picture. Call after the world, inside the open translucent
 * list of the scene that holds the picture: the scene target's, or the screen's when there
 * is no scene target. The layers land in the order sent when the list is not sorted.
 * Returns the number of layers sent, 0 to 5; the two bars count as one.
 */
static inline uint32_t hacc_ppv_emit_post(const hacc_ppv_t *ppv) {
    const hacc_ppv_plan_t *plan = &ppv->plan;
    const float w = ppv->pic_w;
    const float h = ppv->pic_h;
    const float z = ppv->config.z_first;
    uint32_t layers = 0u;

    if (plan->boost) {
        /* R0 = R0 + R0 x colour: a gain of 1 to 2. */
        hacc_sq_rect(&ppv->alu.hdr_col_2x_r0, 0.0f, 0.0f, w, h, z + HACC_PPV_Z_BOOST,
                     0.0f, 0.0f, 1.0f, 1.0f, plan->boost_argb, plan->boost_argb);
        layers++;
    }
    if (plan->gain) {
        hacc_math_mul_col_r0(&ppv->alu, w, h, z + HACC_PPV_Z_GAIN, plan->gain_argb);
        layers++;
    }
    if (plan->lift) {
        hacc_math_add_col_r0(&ppv->alu, w, h, z + HACC_PPV_Z_LIFT, plan->lift_argb);
        layers++;
    }
    if (plan->overlay != HACC_PPV_OVERLAY_NONE) {
        const pvr_poly_hdr_t *hdr = &ppv->alu.hdr_col_mul_r0;
        uint32_t sq = sh4der_sqsend_begin();

        if (plan->overlay == HACC_PPV_OVERLAY_GRAIN) {
            hdr = &ppv->hdr_grain;
        }
        sq = sh4der_sqsend_hdr(sq, hdr);
        sh4der_sqsend_end(sq);
        hacc_sq_bytes_run(ppv->overlay, sizeof(ppv->overlay));
        layers++;
    }
    if (plan->bars) {
        const float bar = shz_fminf(ppv->now.letterbox, HACC_PPV_LETTERBOX_MAX);

        hacc_ppv_bars_(ppv, bar * h, z + HACC_PPV_Z_BARS);
        layers++;
    }
    return layers;
}

/*
 * Stretch the scene target over the screen at depth z, with the tint, an exposure of up to
 * 1 and the lift applied in the same layer: screen = picture x gain + lift. Call inside the
 * open list named by present_list, in the scene that goes to the screen, once the scene
 * target has finished rendering. Does nothing when there is no scene target.
 * Cost: one textured layer over the screen.
 */
static inline void hacc_ppv_emit_present(const hacc_ppv_t *ppv, float z) {
    if (ppv->config.scene_tex == NULL) {
        return;
    }
    hacc_sq_rect_oargb(&ppv->hdr_present, 0.0f, 0.0f, (float)ppv->config.screen_w,
                       (float)ppv->config.screen_h, z, 0.0f, 0.0f, ppv->present_u,
                       ppv->present_v, ppv->plan.gain_argb, ppv->plan.lift_argb);
}

/*
 * Layer counts and chip time of the current settings, from the measured cost of one layer
 * for each pixel it covers. The stretch to the screen is included when there is a scene
 * target. The time does not include the world or the palette write.
 */
static inline hacc_ppv_cost_t hacc_ppv_cost(const hacc_ppv_t *ppv) {
    const hacc_ppv_plan_t *plan = &ppv->plan;
    const float pic_px = ppv->pic_w * ppv->pic_h;
    const float screen_px = (float)ppv->config.screen_w * (float)ppv->config.screen_h;
    const float untex_ms = pic_px * HACC_PPV_MS_PER_PX_UNTEX;
    const float tex_ms = pic_px * HACC_PPV_MS_PER_PX_TEX;
    hacc_ppv_cost_t cost = { 0u, 0u, 0.0f };

    if (plan->boost) {
        cost.untextured_layers++;
        cost.ms += untex_ms;
    }
    if (plan->gain) {
        cost.untextured_layers++;
        cost.ms += untex_ms;
    }
    if (plan->lift) {
        cost.untextured_layers++;
        cost.ms += untex_ms;
    }
    if (plan->overlay == HACC_PPV_OVERLAY_VIGNETTE) {
        cost.untextured_layers++;
        cost.ms += untex_ms;
    }
    if (plan->overlay == HACC_PPV_OVERLAY_GRAIN) {
        cost.textured_layers++;
        cost.ms += tex_ms;
    }
    if (plan->bars) {
        const float bar = shz_fminf(ppv->now.letterbox, HACC_PPV_LETTERBOX_MAX);

        cost.untextured_layers++;
        cost.ms += untex_ms * 2.0f * bar;
    }
    if (ppv->config.scene_tex != NULL) {
        cost.textured_layers++;
        cost.ms += screen_px * HACC_PPV_MS_PER_PX_TEX;
    }
    return cost;
}
#endif

#endif
