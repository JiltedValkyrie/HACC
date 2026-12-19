/*
 * Probe 11 (Parallax steps): hardware checks for probe P1 of
 * docs/research/08-parallax-mapping.md. Steep parallax draws a surface once per step of the
 * ray march. Every step reads one 4-bit height texture through its own 16-entry palette
 * bank, which holds the step's colour and an alpha that fades across the step, and the
 * steps are blended deepest first. Each check prints one result line.
 * A: a 4-bit palette texture drawn opaque: is each texel read where the model expects it?
 * B: one translucent step over a flat backdrop, for each of the 8 step banks: does every
 *    bank give its own alpha, rounded as hacc_chip_alpha_blend says?
 * C: 8 steps stacked over the same tiles, each with its own texture shift.
 * D: the same with a dark, shifted shadow layer under every step: 15 layers.
 * E: the chip's render time for 0, 1, 2, 4 and 8 translucent steps over two areas, and from
 *    it the cost of one step per 10,000 covered pixels.
 * F: the same times with the palette stored as 16-bit ARGB4444 instead of 32-bit ARGB8888.
 *
 * File: probes/11_parallax_steps/main.c
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#include <kos.h>
#include <sh4zam/shz_mem.h>
#include "sh4der_reset.h"
#include "sh4der_pvrx.h"
#include "sh4der_sqsend.h"
#include "hacc/hacc.h"
#include "hacc/math/chip_model.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#ifdef HACC_NETSHOT_PREFIX
#include "sh4der_netload.h"
#endif

#define PROBE_NAME       "probe11_parallax_steps"

/* The 640 x 480 screen. */
#define FB_W             640u
#define FB_H             480u

/* One read-back copies the top rows of the screen, at 4 bytes per pixel. */
#define READ_ROWS        64u
#define BYTES_PER_PX_32  4u
#define DMA_TIMEOUT_US   2000000u

/* PVR_RENDER_ADDR keeps the framebuffer offset in its low 23 bits. */
#define FB_OFFSET_MASK   0x007fffffu

/* Base of video memory in the 32-bit access area. */
#define VRAM_32_BASE     0x05000000u

/* PVR_FB_CFG_2 pixel format for a 32-bit render output. */
#define CFG2_ARGB8888    0x00000006u

#define VBUF_BYTES       (512u * 1024u)
#define OPB_OVERFLOW     3

/* The height texture: 64 x 64 texels of 4 bits, twiddled, which is 2,048 bytes. */
#define TEX_SIDE         64u
#define TEX_MASK         (TEX_SIDE - 1u)
#define TEX_PX           (TEX_SIDE * TEX_SIDE)
#define TEX_BYTES        (TEX_PX / 2u)
#define TEXEL_UV         (1.0f / 64.0f)

/* A 4-bit palette bank has 16 entries: one for each height level. */
#define LEVELS           16u
#define LEVEL_MASK       (LEVELS - 1u)
#define LEVEL_MAX        (LEVELS - 1u)

/*
 * The march has STEPS steps. Step 0 is nearest the viewer and step STEPS - 1 the deepest.
 * Step k reads through palette bank STEP_BANK0 + k and its shadow layer through
 * SHADOW_BANK0 + k, so the probe uses the 16 banks 48 to 63.
 */
#define STEPS            8u
#define DEEPEST          (STEPS - 1u)
#define STEP_BANK0       48u
#define SHADOW_BANK0     56u
#define BANKS_USED       16u

/* Alpha of level j in step k is clamp(ALPHA_PER_LEVEL * j - 255 * (STEPS - 1 - k)). */
#define ALPHA_PER_LEVEL  (17u * STEPS)
#define ALPHA_MAX        255u

/* A shadow layer's alpha is its step's alpha times 102 / 255, which is 0.4. */
#define SHADOW_NUM       102u

/* Palette colours: red rises with the height level, green falls with depth, blue names k. */
#define RED_BASE         60u
#define RED_PER_LEVEL    13u
#define BLUE_BASE        24u
#define BLUE_PER_STEP    28u

/* Each step shifts the texture by this many texels in u; a shadow adds a shift in v. */
#define SHIFT_U_PER_STEP 2u
#define SHADOW_SHIFT_V   2u

/* Colour channels of one ARGB8888 pixel. */
#define ALPHA_SHIFT      24u
#define RED_SHIFT        16u
#define GREEN_SHIFT      8u
#define CHANNEL_MASK     0xffu
#define RGB_MASK         0x00ffffffu
#define NIBBLE_SHIFT     4u

/* The flat colour behind the single step of check B. */
#define BACKDROP_ARGB    0xff4080c0u

/*
 * Largest difference from a model that still counts as a match. The chip's rounding is known
 * (hacc_chip_alpha_blend, so model_each matches with max_d 0); the tolerance stays at 1 so
 * the comparison model model_sum, which is one code off in places, keeps the counts of the
 * first console run.
 */
#define BLEND_TOLERANCE  1u

/* Depths: a larger value is nearer the camera. */
#define Z_BACK           1.0f
#define Z_LAYER          2.0f
#define Z_LAYER_STEP     0.25f

/* A stack is one opaque layer, then at most one shadow and one step for each other step. */
#define STACK_MAX        (2u * STEPS - 1u)

/* Check E: frames timed for each case, and the pixels the cost is quoted for. */
#define COST_FRAMES      5u
#define COST_CASES       5u
#define COST_PER_PX      10000u
#define COST_SMALL_SIDE  256u

#ifdef HACC_NETSHOT_PREFIX
/* The screenshot shows a stack 256 pixels square, each texel 4 pixels wide. */
#define SHOT_FRAMES      3u
#define SHOT_SIDE        256u
#define SHOT_TEXELS      64u
#endif

/* One layer of a stack: its palette bank and its texture shift in texels. */
typedef struct stack_layer {
    uint32_t bank;
    uint32_t du;
    uint32_t dv;
} stack_layer_t;

/* How a picture compares with a model. */
typedef struct match {
    uint32_t err;
    uint32_t max_d;
} match_t;

/* One way the chip might round an alpha blend of source s over destination d. */
typedef uint32_t (*blend_fn_t)(uint32_t s, uint32_t d, uint32_t a);

static uint32_t fb_rows[READ_ROWS * FB_W] __attribute__((aligned(32)));
static uint32_t got[TEX_PX];
static uint32_t model_sum[TEX_PX];
static uint32_t model_each[TEX_PX];

static uint8_t  ram_idx[TEX_BYTES] __attribute__((aligned(32)));
static uint32_t pal[BANKS_USED][LEVELS];

static pvr_ptr_t      vram_idx;
static pvr_poly_hdr_t hdr_flat;
static pvr_poly_hdr_t hdr_base;
static pvr_poly_hdr_t hdr_layer[BANKS_USED];

/* The numbers of translucent steps that check E times. */
static const uint32_t COST_LAYERS[COST_CASES] = { 0u, 1u, 2u, 4u, 8u };

/*
 * False once a wait for the chip or a read-back has failed. Every check then does nothing,
 * so no more scenes are sent to a chip that did not finish.
 */
static bool chip_ok = true;

/* Print which check saw the failure and stop all later checks. */
static void chip_fail(const char *check) {
    printf("%s: chip wait or read-back FAILED\n", check);
    chip_ok = false;
}

/* Print the line that names a scene before it is sent, so a stop is traceable in the log. */
static void announce(const char *tag) {
    printf("%s: sending\n", tag);
    fflush(stdout);
}

static uint32_t abs_diff(uint32_t a, uint32_t b) {
    return (a > b) ? (a - b) : (b - a);
}

static uint32_t red_of(uint32_t argb) {
    return (argb >> RED_SHIFT) & CHANNEL_MASK;
}

/* Largest difference between the three colour channels of two ARGB8888 pixels. */
static uint32_t rgb_max_diff(uint32_t a, uint32_t b) {
    uint32_t shift;
    uint32_t worst = 0u;

    for (shift = 0u; shift <= RED_SHIFT; shift += GREEN_SHIFT) {
        const uint32_t d = abs_diff((a >> shift) & CHANNEL_MASK, (b >> shift) & CHANNEL_MASK);

        if (d > worst) {
            worst = d;
        }
    }
    return worst;
}

/*
 * The height level stored at texel (x, y), with both coordinates wrapped to the texture.
 * Along row 0 the level rises by one every four texels, so texel (4 * j, 0) holds level j.
 */
static uint32_t level_at(uint32_t x, uint32_t y) {
    return (((x & TEX_MASK) >> 2) + 3u * ((y & TEX_MASK) >> 3)) & LEVEL_MASK;
}

/* The alpha of height level j in step k: 0 below the step, 255 above, a fade between. */
static uint32_t step_alpha(uint32_t k, uint32_t j) {
    const uint32_t rise = ALPHA_PER_LEVEL * j;
    const uint32_t start = ALPHA_MAX * (DEEPEST - k);

    if (rise <= start) {
        return 0u;
    }
    if (rise - start > ALPHA_MAX) {
        return ALPHA_MAX;
    }
    return rise - start;
}

/* The colour of height level j in step k, as 0x00RRGGBB. */
static uint32_t step_rgb(uint32_t k, uint32_t j) {
    const uint32_t red = RED_BASE + RED_PER_LEVEL * j;
    const uint32_t green = (red * (2u * STEPS - k)) / (2u * STEPS);
    const uint32_t blue = BLUE_BASE + BLUE_PER_STEP * k;

    return (red << RED_SHIFT) | (green << GREEN_SHIFT) | blue;
}

/* Fill the palette tables: 8 step banks, then 8 black shadow banks at 0.4 of the alpha. */
static void build_tables(void) {
    uint32_t j;
    uint32_t k;

    for (k = 0u; k < STEPS; k++) {
        for (j = 0u; j < LEVELS; j++) {
            const uint32_t alpha = (k == DEEPEST) ? ALPHA_MAX : step_alpha(k, j);
            const uint32_t shadow = (alpha * SHADOW_NUM) / ALPHA_MAX;

            pal[k][j] = (alpha << ALPHA_SHIFT) | step_rgb(k, j);
            pal[STEPS + k][j] = shadow << ALPHA_SHIFT;
        }
    }
}

/* An ARGB8888 palette entry as the 16-bit ARGB4444 value with the same top bits. */
static uint32_t entry_as_4444(uint32_t argb) {
    uint32_t shift;
    uint32_t out = 0u;

    for (shift = 0u; shift <= ALPHA_SHIFT; shift += GREEN_SHIFT) {
        const uint32_t top = ((argb >> shift) & CHANNEL_MASK) >> NIBBLE_SHIFT;

        out |= top << (shift / 2u);
    }
    return out;
}

/*
 * Set the palette format and write the 16 banks in it. Call only while the chip is idle:
 * a palette write during a render changes the tiles drawn after it.
 */
static void upload_tables(bool as_4444) {
    uint32_t b;
    uint32_t j;

    pvr_set_pal_format(as_4444 ? PVR_PAL_ARGB4444 : PVR_PAL_ARGB8888);
    for (b = 0u; b < BANKS_USED; b++) {
        for (j = 0u; j < LEVELS; j++) {
            const uint32_t entry = as_4444 ? entry_as_4444(pal[b][j]) : pal[b][j];

            pvr_set_pal_entry((STEP_BANK0 + b) * LEVELS + j, entry);
        }
    }
}

/* Build the height texture, two texels a byte with the even texel in the low half, and load it. */
static void load_texture(void) {
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < TEX_SIDE; y++) {
        for (x = 0u; x < TEX_SIDE; x += 2u) {
            const uint32_t pair = level_at(x, y) | (level_at(x + 1u, y) << NIBBLE_SHIFT);

            ram_idx[(y * TEX_SIDE + x) / 2u] = (uint8_t)pair;
        }
    }
    pvr_txr_load_ex(ram_idx, vram_idx, TEX_SIDE, TEX_SIDE, PVR_TXRLOAD_4BPP);
}

/* Build the opaque untextured header of the flat backdrop. */
static void compile_flat_hdr(void) {
    pvr_poly_cxt_t cxt;

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    pvr_poly_compile(&hdr_flat, &cxt);
}

/*
 * Build a header that reads the height texture, point-filtered and repeating, through 4-bit
 * palette bank bank. The texture setting is "replace", so the layer's colour and alpha are
 * the palette entry's, untouched by the vertex colour. A translucent layer is blended by
 * that alpha over what is there, passes where it is nearer or equal, and writes no depth.
 */
static void compile_pal4_hdr(pvr_poly_hdr_t *hdr, pvr_list_t list, uint32_t bank) {
    pvr_poly_cxt_t cxt;
    const int fmt = PVR_TXRFMT_PAL4BPP | PVR_TXRFMT_TWIDDLED | PVR_TXRFMT_4BPP_PAL((int)bank);

    pvr_poly_cxt_txr(&cxt, list, fmt, (int)TEX_SIDE, (int)TEX_SIDE, vram_idx, PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_REPLACE;
    if (list == PVR_LIST_TR_POLY) {
        cxt.gen.alpha = PVR_ALPHA_ENABLE;
        cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
        cxt.depth.comparison = PVR_DEPTHCMP_GEQUAL;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = PVR_BLEND_SRCALPHA;
        cxt.blend.dst = PVR_BLEND_INVSRCALPHA;
    }
    pvr_poly_compile(hdr, &cxt);
}

static void compile_headers(void) {
    uint32_t b;

    compile_flat_hdr();
    compile_pal4_hdr(&hdr_base, PVR_LIST_OP_POLY, STEP_BANK0 + DEEPEST);
    for (b = 0u; b < BANKS_USED; b++) {
        compile_pal4_hdr(&hdr_layer[b], PVR_LIST_TR_POLY, STEP_BANK0 + b);
    }
}

/* End the open scene and wait for the chip. Returns false if the wait fails. */
static bool scene_end(const char *check) {
    if (sh4der_pvrx_scene_finish() < 0 || sh4der_pvrx_wait_idle() != 0) {
        chip_fail(check);
        return false;
    }
    return true;
}

/* Copy the top-left TEX_SIDE x TEX_SIDE pixels of the screen into got. */
static bool read_corner(const char *check) {
    const uint32_t sof = PVR_GET(PVR_RENDER_ADDR) & FB_OFFSET_MASK;
    const pvr_ptr_t fb = (pvr_ptr_t)(uintptr_t)(VRAM_32_BASE | sof);
    uint32_t y;

    if (sh4der_pvrx_vram_download(fb_rows, fb, READ_ROWS * FB_W * BYTES_PER_PX_32,
                                  SH4DER_PVRX_AREA_32, SH4DER_PVRX_END_POLL,
                                  DMA_TIMEOUT_US) != 0) {
        chip_fail(check);
        return false;
    }
    for (y = 0u; y < TEX_SIDE; y++) {
        shz_memcpy4(&got[y * TEX_SIDE], &fb_rows[y * FB_W], TEX_SIDE * sizeof(uint32_t));
    }
    return true;
}

/*
 * Draw one quad of w x h pixels in the top-left corner at layer depth index. It shows
 * tex_w x tex_h texels of the height texture, starting at texel (du, dv).
 */
static void layer_quad(const pvr_poly_hdr_t *hdr,
                       uint32_t w,
                       uint32_t h,
                       uint32_t tex_w,
                       uint32_t tex_h,
                       const stack_layer_t *shift,
                       uint32_t index) {
    const float u0 = (float)shift->du * TEXEL_UV;
    const float v0 = (float)shift->dv * TEXEL_UV;
    const float u1 = u0 + (float)tex_w * TEXEL_UV;
    const float v1 = v0 + (float)tex_h * TEXEL_UV;

    hacc_sq_rect(hdr, 0.0f, 0.0f, (float)w, (float)h, Z_LAYER + Z_LAYER_STEP * (float)index,
                 u0, v0, u1, v1, HACC_COL_WHITE, HACC_COL_WHITE);
}

/*
 * A blend the chip does not use, kept for comparison: both products added before the low
 * 8 bits are dropped, with the destination weight 255 minus alpha, promoted. The chip's own
 * rule is hacc_chip_alpha_blend, which gives model_each.
 */
static uint32_t blend_sum(uint32_t s, uint32_t d, uint32_t a) {
    return (s * hacc_kbyte(a) + d * hacc_kbyte(ALPHA_MAX - a)) >> 8;
}

/* Blend the three colour channels of palette entry src over pixel dst. */
static uint32_t blend_rgb(uint32_t src, uint32_t dst, blend_fn_t blend) {
    const uint32_t a = src >> ALPHA_SHIFT;
    uint32_t shift;
    uint32_t out = 0u;

    for (shift = 0u; shift <= RED_SHIFT; shift += GREEN_SHIFT) {
        const uint32_t s = (src >> shift) & CHANNEL_MASK;
        const uint32_t d = (dst >> shift) & CHANNEL_MASK;

        out |= blend(s, d, a) << shift;
    }
    return out;
}

/* Fill every pixel of model with one colour. */
static void model_fill(uint32_t *model, uint32_t rgb) {
    uint32_t i;

    for (i = 0u; i < TEX_PX; i++) {
        model[i] = rgb;
    }
}

/* Put one layer on the model of a 1:1 corner picture. An opaque layer has no blend. */
static void model_layer(uint32_t *model, const stack_layer_t *layer, blend_fn_t blend) {
    uint32_t x;
    uint32_t y;

    for (y = 0u; y < TEX_SIDE; y++) {
        for (x = 0u; x < TEX_SIDE; x++) {
            const uint32_t level = level_at(x + layer->du, y + layer->dv);
            const uint32_t entry = pal[layer->bank - STEP_BANK0][level];
            uint32_t *px = &model[y * TEX_SIDE + x];

            if (blend) {
                *px = blend_rgb(entry, *px, blend);
            } else {
                *px = entry & RGB_MASK;
            }
        }
    }
}

/* Compare got with model: pixels further off than BLEND_TOLERANCE and the largest difference. */
static match_t compare(const uint32_t *model) {
    match_t m = { 0u, 0u };
    uint32_t i;

    for (i = 0u; i < TEX_PX; i++) {
        const uint32_t d = rgb_max_diff(got[i], model[i]);

        if (d > BLEND_TOLERANCE) {
            m.err++;
        }
        if (d > m.max_d) {
            m.max_d = d;
        }
    }
    return m;
}

/* Print how got compares with the chip's blend (model_each) and the comparison model. */
static void report_models(const char *tag) {
    const match_t sum = compare(model_sum);
    const match_t each = compare(model_each);

    printf("%s: model_sum err=%lu max_d=%lu, model_each err=%lu max_d=%lu, of %lu\n",
           tag, (unsigned long)sum.err, (unsigned long)sum.max_d, (unsigned long)each.err,
           (unsigned long)each.max_d, (unsigned long)TEX_PX);
}

/*
 * A: the height texture drawn once, opaque, through the deepest step's bank. Pass is err=0
 * with max_d=0: each pixel is the palette colour of the level the model has at that texel,
 * which shows where the chip finds each 4-bit texel and that it uses bank 55.
 */
static void run_a_opaque(void) {
    static const char tag[] = "A PAL4_OPAQUE";
    const stack_layer_t base = { STEP_BANK0 + DEEPEST, 0u, 0u };
    match_t m;

    if (!chip_ok) {
        return;
    }
    model_layer(model_sum, &base, NULL);
    announce(tag);
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    layer_quad(&hdr_base, TEX_SIDE, TEX_SIDE, TEX_SIDE, TEX_SIDE, &base, 0u);
    pvr_list_finish();
    if (!scene_end(tag) || !read_corner(tag)) {
        return;
    }
    m = compare(model_sum);
    printf("%s: err=%lu/%lu max_d=%lu first=%06lx\n", tag, (unsigned long)m.err,
           (unsigned long)TEX_PX, (unsigned long)m.max_d, (unsigned long)(got[0] & RGB_MASK));
}

/* Print the alpha of each level in step k and the red the chip drew for it. */
static void print_levels(const char *tag, uint32_t k) {
    uint32_t j;

    printf("  %s alpha:", tag);
    for (j = 0u; j < LEVELS; j++) {
        printf(" %02lx", (unsigned long)(pal[k][j] >> ALPHA_SHIFT));
    }
    printf("\n  %s red:  ", tag);
    for (j = 0u; j < LEVELS; j++) {
        printf(" %02lx", (unsigned long)red_of(got[4u * j]));
    }
    printf("\n");
}

/* Draw step k alone over the flat backdrop, read it back and report it. */
static void bank_case(uint32_t k) {
    const stack_layer_t layer = { STEP_BANK0 + k, 0u, 0u };
    char tag[24];

    snprintf(tag, sizeof(tag), "B BANK %lu", (unsigned long)(STEP_BANK0 + k));
    model_fill(model_sum, BACKDROP_ARGB & RGB_MASK);
    model_fill(model_each, BACKDROP_ARGB & RGB_MASK);
    model_layer(model_sum, &layer, blend_sum);
    model_layer(model_each, &layer, hacc_chip_alpha_blend);
    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    hacc_sq_rect(&hdr_flat, 0.0f, 0.0f, (float)TEX_SIDE, (float)TEX_SIDE, Z_BACK,
                 0.0f, 0.0f, 1.0f, 1.0f, BACKDROP_ARGB, BACKDROP_ARGB);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    layer_quad(&hdr_layer[k], TEX_SIDE, TEX_SIDE, TEX_SIDE, TEX_SIDE, &layer, 0u);
    pvr_list_finish();
    if (scene_end(tag) && read_corner(tag)) {
        report_models(tag);
        print_levels(tag, k);
    }
}

/*
 * B: one translucent step over a flat colour, once for each step bank 48 to 55. Pass is
 * model_each err=0 with max_d 0 in every bank: each bank then gave its own alpha, rounded as
 * hacc_chip_alpha_blend says. The two extra lines list the 16 alphas of the bank and the red
 * the chip drew for each level.
 */
static void run_b_banks(void) {
    uint32_t k;

    if (chip_ok) {
        announce("B BANKS");
    }
    for (k = 0u; k < STEPS && chip_ok; k++) {
        bank_case(k);
    }
}

/*
 * List the layers of a stack in drawing order into out and return how many there are. The
 * deepest step comes first and is opaque. Each nearer step k follows, shifted by
 * SHIFT_U_PER_STEP texels for every step it lies above the deepest; with shadows, its dark
 * shadow layer is drawn just before it, shifted a further SHADOW_SHIFT_V texels in v.
 */
static uint32_t build_stack(bool shadows, stack_layer_t out[STACK_MAX]) {
    uint32_t n = 0u;
    uint32_t i;

    out[n++] = (stack_layer_t){ STEP_BANK0 + DEEPEST, 0u, 0u };
    for (i = 1u; i < STEPS; i++) {
        const uint32_t k = DEEPEST - i;
        const uint32_t du = SHIFT_U_PER_STEP * i;

        if (shadows) {
            out[n++] = (stack_layer_t){ SHADOW_BANK0 + k, du, SHADOW_SHIFT_V };
        }
        out[n++] = (stack_layer_t){ STEP_BANK0 + k, du, 0u };
    }
    return n;
}

/*
 * Queue a stack as a square of side pixels in the top-left corner that shows texels x texels
 * of the height texture: the first layer in the opaque list, the others in the translucent
 * list in the order given.
 */
static void queue_stack(const stack_layer_t *layers, uint32_t count, uint32_t side,
                        uint32_t texels) {
    uint32_t i;

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    layer_quad(&hdr_base, side, side, texels, texels, &layers[0], 0u);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    for (i = 1u; i < count; i++) {
        layer_quad(&hdr_layer[layers[i].bank - STEP_BANK0], side, side, texels, texels,
                   &layers[i], i);
    }
    pvr_list_finish();
}

#ifdef HACC_NETSHOT_PREFIX
/* Draw the stack enlarged a few times so it is on screen, then save a screenshot of it. */
static void save_stack_shot(const char *tag, const char *name, const stack_layer_t *layers,
                            uint32_t count) {
    uint32_t i;

    for (i = 0u; i < SHOT_FRAMES; i++) {
        queue_stack(layers, count, SHOT_SIDE, SHOT_TEXELS);
        if (!scene_end(tag)) {
            return;
        }
    }
    sh4der_netshot(name);
}
#endif

/* Draw a stack 1:1 in the corner, read it back and compare it with both blend models. */
static void stack_case(const char *tag, const char *shot_name, bool shadows) {
    stack_layer_t layers[STACK_MAX];
    const uint32_t count = build_stack(shadows, layers);
    uint32_t i;

    if (!chip_ok) {
        return;
    }
    model_layer(model_sum, &layers[0], NULL);
    model_layer(model_each, &layers[0], NULL);
    for (i = 1u; i < count; i++) {
        model_layer(model_sum, &layers[i], blend_sum);
        model_layer(model_each, &layers[i], hacc_chip_alpha_blend);
    }
    announce(tag);
    queue_stack(layers, count, TEX_SIDE, TEX_SIDE);
    if (!scene_end(tag) || !read_corner(tag)) {
        return;
    }
    printf("%s: layers=%lu\n", tag, (unsigned long)count);
    report_models(tag);
#ifdef HACC_NETSHOT_PREFIX
    save_stack_shot(tag, shot_name, layers, count);
#else
    (void)shot_name;
#endif
}

/*
 * C and D: whole stacks over the same four tiles. C is the 8 steps, one opaque and seven
 * translucent. D adds a shadow layer under each translucent step: 15 layers, through all 16
 * banks. Pass is a chip that finishes and model_each err=0 with max_d 0: the chip's rounding
 * is exact in every layer. The comparison model model_sum is one code off in some layers, and
 * those errors add up over the stack; a wrong order or a wrong bank gives a max_d of tens.
 */
static void run_cd_stacks(void) {
    stack_case("C STACK8", "stack8", false);
    stack_case("D STACK15_SHADOW", "stack15-shadow", true);
}

/*
 * Render one frame of the cost scene and return the chip's render time in us: an opaque
 * layer of w x h pixels and layers translucent steps over it, the texture repeating.
 */
static bool cost_frame(const char *tag, uint32_t w, uint32_t h, uint32_t layers, uint32_t *us) {
    const stack_layer_t no_shift = { STEP_BANK0, 0u, 0u };
    pvr_stats_t st;
    uint32_t i;

    sh4der_pvrx_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    layer_quad(&hdr_base, w, h, w, h, &no_shift, 0u);
    pvr_list_finish();
    pvr_list_begin(PVR_LIST_TR_POLY);
    for (i = 0u; i < layers; i++) {
        layer_quad(&hdr_layer[i % STEPS], w, h, w, h, &no_shift, i + 1u);
    }
    pvr_list_finish();
    if (!scene_end(tag)) {
        return false;
    }
    *us = 0u;
    if (pvr_get_stats(&st) == 0) {
        *us = (uint32_t)(st.rnd_last_time / HACC_NS_PER_US);
    }
    return true;
}

/* Sort the COST_FRAMES times into rising order. */
static void sort_times(uint32_t t[COST_FRAMES]) {
    uint32_t i;
    uint32_t j;

    for (i = 1u; i < COST_FRAMES; i++) {
        const uint32_t v = t[i];

        for (j = i; j > 0u && t[j - 1u] > v; j--) {
            t[j] = t[j - 1u];
        }
        t[j] = v;
    }
}

/*
 * Time COST_FRAMES frames of one cost scene and print the shortest and the middle time.
 * Returns the middle time in *median; false if the chip did not finish.
 */
static bool cost_case(const char *tag, uint32_t w, uint32_t h, uint32_t layers,
                      uint32_t *median) {
    uint32_t t[COST_FRAMES];
    uint32_t i;

    for (i = 0u; i < COST_FRAMES; i++) {
        if (!cost_frame(tag, w, h, layers, &t[i])) {
            return false;
        }
    }
    sort_times(t);
    *median = t[COST_FRAMES / 2u];
    printf("%s: area=%lux%lu steps=%lu render_us min=%lu median=%lu\n", tag,
           (unsigned long)w, (unsigned long)h, (unsigned long)layers, (unsigned long)t[0],
           (unsigned long)*median);
    return true;
}

/*
 * Time the cost scene over w x h pixels with each step count and print the cost of a step:
 *   us_per_step_per_10k = (median(steps) - median(0)) * 10000 / (steps * w * h)
 * The page's estimate is 140 to 210. A render time of 0 means the chip's timer gave nothing.
 */
static void cost_area(const char *tag, uint32_t w, uint32_t h) {
    uint32_t median[COST_CASES];
    uint32_t c;

    if (!chip_ok) {
        return;
    }
    announce(tag);
    for (c = 0u; c < COST_CASES; c++) {
        if (!cost_case(tag, w, h, COST_LAYERS[c], &median[c])) {
            return;
        }
    }
    printf("%s: area=%lux%lu us_per_step_per_10k_px:", tag, (unsigned long)w, (unsigned long)h);
    for (c = 1u; c < COST_CASES; c++) {
        const uint32_t extra = (median[c] > median[0]) ? (median[c] - median[0]) : 0u;
        const uint64_t scaled = (uint64_t)extra * COST_PER_PX;
        const uint32_t per = (uint32_t)(scaled / ((uint64_t)COST_LAYERS[c] * w * h));

        printf(" steps%lu=%lu", (unsigned long)COST_LAYERS[c], (unsigned long)per);
    }
    printf("\n");
}

/*
 * E: the cost of a translucent step, over a 256 x 256 square and then over the whole
 * screen. The whole-screen case with 8 steps is the heaviest scene of the probe.
 */
static void run_e_cost(void) {
    cost_area("E COST_SMALL", COST_SMALL_SIDE, COST_SMALL_SIDE);
    cost_area("E COST_SCREEN", FB_W, FB_H);
}

/*
 * F: the whole-screen cost again with the palette stored as ARGB4444, to show whether the
 * 32-bit palette format makes a step dearer. The ARGB8888 tables are put back afterwards.
 */
static void run_f_cost_4444(void) {
    if (!chip_ok || sh4der_pvrx_wait_idle() != 0) {
        return;
    }
    upload_tables(true);
    cost_area("F COST_SCREEN_PAL4444", FB_W, FB_H);
    if (sh4der_pvrx_wait_idle() == 0) {
        upload_tables(false);
    }
}

/*
 * Run every check. The screen renders in 32-bit colour so read-backs are exact. The checks
 * run from the lightest scene to the heaviest. The render format and the palette format are
 * put back only after the chip is known to be idle.
 */
static void run_checks(void) {
    const uint32_t saved_cfg2 = PVR_GET(PVR_FB_CFG_2);
    const uint32_t saved_pal_cfg = PVR_GET(PVR_PALETTE_CFG);

    if (sh4der_pvrx_wait_idle() != 0) {
        chip_fail("start");
        return;
    }
    PVR_SET(PVR_FB_CFG_2, CFG2_ARGB8888);
    build_tables();
    upload_tables(false);
    load_texture();
    compile_headers();
    run_a_opaque();
    run_b_banks();
    run_cd_stacks();
    run_e_cost();
    run_f_cost_4444();
    if (sh4der_pvrx_wait_idle() == 0) {
        PVR_SET(PVR_FB_CFG_2, saved_cfg2);
        PVR_SET(PVR_PALETTE_CFG, saved_pal_cfg);
    }
}

/* Print the chip's error counts for the whole run. */
static void print_ta_errors(void) {
    sh4der_pvrx_ta_t ta_now;
    uint32_t i;

    sh4der_pvrx_ta_errors(&ta_now);
    printf(PROBE_NAME ": ta_errs=");
    for (i = 0u; i < SH4DER_PVRX_TA_EVENTS; i++) {
        printf(" %lu", (unsigned long)ta_now.n[i]);
    }
    printf(" opb_sw=%lu\n", sh4der_pvrx_ta_opb_switches());
}

int main(void) {
    pvr_init_params_t params = {
        .opb_sizes = { PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_32, PVR_BINSIZE_0,
                       PVR_BINSIZE_0 },
        .vertex_buf_size = VBUF_BYTES,
        .autosort_disabled = 1,
        .opb_overflow_count = OPB_OVERFLOW
    };

    sh4der_reset_install();
    vid_set_mode(DM_640x480, PM_RGB0888);
    if (pvr_init(&params) != 0) {
        printf(PROBE_NAME ": pvr_init FAILED\n");
        vid_set_mode(DM_640x480, PM_RGB565);
        return 1;
    }
    sh4der_pvrx_wait_hook(1);
    sh4der_pvrx_ta_errors_hook(1);
    pvr_set_bg_color(0.0f, 0.0f, 0.0f);
#ifdef HACC_NETSHOT_PREFIX
    sh4der_netshot_files(HACC_NETSHOT_PREFIX);
#endif

    vram_idx = pvr_mem_malloc(TEX_BYTES);
    if (vram_idx) {
        run_checks();
    } else {
        printf(PROBE_NAME ": VRAM alloc FAILED\n");
    }

    sh4der_pvrx_wait_idle();
    print_ta_errors();
    if (vram_idx) {
        pvr_mem_free(vram_idx);
    }
    sh4der_pvrx_ta_errors_hook(0);
    sh4der_pvrx_wait_hook(0);
    pvr_shutdown();
    vid_set_mode(DM_640x480, PM_RGB565);
    printf(PROBE_NAME ": clean exit\n");
    return 0;
}
