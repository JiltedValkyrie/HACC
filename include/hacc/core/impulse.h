/*
 * HACC Core: Impulse Engine (bare-metal PVR_ISP_START micro-kick virtual registers R2..R5,
 * dual alpha lane notes, modifier-volume 2-param if/else branching, and cheap-shadow swap).
 *
 * File: include/hacc/core/impulse.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_CORE_IMPULSE_H
#define HACC_CORE_IMPULSE_H

#include <stdbool.h>
#include <stdint.h>
#include "types.h"

/* Number of virtual registers (%r2..%r5) in one bank. */
#define HACC_VREG_MAX                4u

/* Longest wait for one micro-kick to finish before it is reported as failed. */
#define HACC_IMPULSE_KICK_TIMEOUT_US 200000u

/* PVR_FB_CFG_2 values for an RGB565 and an ARGB8888 render target. */
#define HACC_IMPULSE_CFG2_565        0x00000001u
#define HACC_IMPULSE_CFG2_8888       0x00000006u

/* Bit that PVR_RENDER_ADDR needs set when the target is a texture. */
#define HACC_IMPULSE_RENDER_ADDR_TEX (1u << 24)

/* Bytes in one RGB565 pixel, and bytes in one unit of PVR_RENDER_MODULO. */
#define HACC_IMPULSE_BYTES_PER_PX    2u
#define HACC_IMPULSE_MODULO_UNIT     8u

/* A tile is 32 pixels tall: add 31 and shift by 5 to round a height up to whole tiles. */
#define HACC_IMPULSE_TILE_ROUND      31u
#define HACC_IMPULSE_TILE_SHIFT      5u

/* Bit of PVR_CHEAP_SHADOW that turns the shadow multiplier on. */
#define HACC_IMPULSE_SHADOW_EN_SHIFT 8u

/* Largest value of an 8-bit channel. */
#define HACC_IMPULSE_U8_MAX          255u

/* Floats in one modifier-volume triangle: the screen x, y, depth of its three corners. */
#define HACC_MODVOL_TRI_FLOATS       9u

/* Convert 64-bit interleaved VRAM texture address to PVR_RENDER_ADDR format (BIT 24 set). */
static inline uint32_t hacc_impulse_rtt_addr(uint32_t vram_ptr_u32, uint32_t ram_int_base) {
    return (vram_ptr_u32 - ram_int_base) | HACC_IMPULSE_RENDER_ADDR_TEX;
}

/* Compute PVR_RENDER_MODULO for 16-bit RGB565 stride in pixels (64-bit units). */
static inline uint32_t hacc_impulse_rtt_modulo_565(uint32_t stride_px) {
    return (stride_px * HACC_IMPULSE_BYTES_PER_PX) / HACC_IMPULSE_MODULO_UNIT;
}

/* Compute 32-pixel tile rows needed to cover height + 2 PVR-021 guard rows. */
static inline uint32_t hacc_impulse_tile_rows_pvr021(uint32_t h) {
    return (h + HACC_PVR021_GUARD_ROWS + HACC_IMPULSE_TILE_ROUND) >> HACC_IMPULSE_TILE_SHIFT;
}

/* Encode PVR_CHEAP_SHADOW register value: bit 8 enable, bits 7..0 scale factor. */
static inline uint32_t hacc_impulse_cheap_shadow_reg(bool enable, uint8_t scale_u8) {
    return ((enable ? 1u : 0u) << HACC_IMPULSE_SHADOW_EN_SHIFT) | (uint32_t)scale_u8;
}

/* Clamp an 8-bit scalar channel to [lo, hi]. */
static inline uint8_t hacc_impulse_clamp_u8(uint8_t v, uint8_t lo, uint8_t hi) {
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

/* Portable Holly 2.42 4-register expression: sat((r0 * kbyte(r1)) >> 8 + sat_sub(r2, r3)). */
static inline uint8_t hacc_impulse_eval_vreg4_u8(uint8_t r0, uint8_t r1, uint8_t r2, uint8_t r3) {
    const uint32_t k1 = (uint32_t)r1 + (r1 == HACC_IMPULSE_U8_MAX);
    const uint32_t mul = ((uint32_t)r0 * k1) >> 8;
    const uint32_t diff = (r2 > r3) ? ((uint32_t)r2 - (uint32_t)r3) : 0u;
    const uint32_t sum = mul + diff;

    if (sum > HACC_IMPULSE_U8_MAX) {
        return (uint8_t)HACC_IMPULSE_U8_MAX;
    }
    return (uint8_t)sum;
}

/* Portable modifier-volume 1-bit hardware if/else selector. */
static inline uint8_t hacc_impulse_modvol_select_u8(uint8_t outside_val,
                                                    uint8_t inside_val,
                                                    bool inside) {
    if (inside) {
        return inside_val;
    }
    return outside_val;
}

#ifdef _arch_dreamcast
#include <kos.h>
#include <arch/timer.h>
#include <dc/asic.h>
#include "sq.h"
#include "lib_compat.h"
#include "pass.h"
#include "sh4der_pvrx.h"
#include "sh4der_tilecut.h"

/* Virtual VRAM register backed by RGB565 NONTWIDDLED texture with PVR-021 h+2 guard rows. */
typedef struct hacc_vreg {
    pvr_ptr_t tex;
    uint32_t  w;
    uint32_t  h;
    uint32_t  stride_px;
    uint32_t  render_addr;
    uint32_t  render_mod;
    uint32_t  bytes;
} hacc_vreg_t;

/* The virtual registers in use, in order from %r2. */
typedef struct hacc_vreg_bank {
    hacc_vreg_t reg[HACC_VREG_MAX];
    uint32_t    count;
} hacc_vreg_bank_t;

/* Bare-metal PVR_ISP_START micro-kick controller saving/restoring Holly state. */
typedef struct hacc_impulse {
    uint32_t                 old_ra;
    uint32_t                 old_ra2;
    uint32_t                 old_rm;
    uint32_t                 old_cx;
    uint32_t                 old_cy;
    uint32_t                 old_cfg2;
    uint32_t                 old_cmin;
    uint32_t                 old_cmax;
    uint32_t                 old_shadow;
    asic_evt_handler_entry_t prev_evt;
    bool                     active;
} hacc_impulse_t;

/* Counts finished renders. The render-done interrupt adds one for each. */
static volatile uint32_t hacc_impulse_kick_done_ = 0u;

static inline void hacc_impulse_evt_cb_(uint32_t code, void *data) {
    (void)code;
    (void)data;
    hacc_impulse_kick_done_++;
}

/* Mark a virtual register as holding no texture. */
static inline void hacc_vreg_clear_(hacc_vreg_t *vr) {
    vr->tex = NULL;
    vr->w = 0u;
    vr->h = 0u;
    vr->stride_px = 0u;
    vr->render_addr = 0u;
    vr->render_mod = 0u;
    vr->bytes = 0u;
}

/*
 * Allocate a w x h virtual register in video memory: RGB565, not twiddled, with the
 * PVR-021 guard rows added. Returns true on success. Returns false and clears vr when
 * video memory is full.
 */
static inline bool hacc_vreg_alloc(hacc_vreg_t *vr, uint32_t w, uint32_t h) {
    const uint32_t bytes = w * (h + HACC_PVR021_GUARD_ROWS) * HACC_IMPULSE_BYTES_PER_PX;
    pvr_ptr_t tex = pvr_mem_malloc(bytes);

    if (!tex) {
        hacc_vreg_clear_(vr);
        return false;
    }
    vr->tex = tex;
    vr->w = w;
    vr->h = h;
    vr->stride_px = w;
    vr->render_addr = hacc_impulse_rtt_addr((uint32_t)(uintptr_t)tex, PVR_RAM_INT_BASE);
    vr->render_mod = hacc_impulse_rtt_modulo_565(w);
    vr->bytes = bytes;
    return true;
}

/* Free a virtual VRAM register and clear its descriptor. */
static inline void hacc_vreg_free(hacc_vreg_t *vr) {
    if (vr->tex) {
        pvr_mem_free(vr->tex);
    }
    hacc_vreg_clear_(vr);
}

/* Compile a point-sampled RGB565 NONTWIDDLED header reading a virtual VRAM register. */
static inline void hacc_vreg_compile_hdr(pvr_poly_hdr_t *hdr,
                                         const hacc_vreg_t *vr,
                                         pvr_list_t list,
                                         pvr_blend_mode_t src,
                                         pvr_blend_mode_t dst,
                                         bool src_acc2,
                                         bool dst_acc2) {
    pvr_poly_cxt_t cxt;
    const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;

    pvr_poly_cxt_txr(&cxt, list, fmt, (int)vr->w, (int)vr->h, vr->tex, PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.txr.env = PVR_TXRENV_MODULATE;
    cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    if (list == PVR_LIST_TR_POLY) {
        cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = src;
        cxt.blend.dst = dst;
        cxt.blend.src_enable = src_acc2 ? PVR_BLEND_ENABLE : PVR_BLEND_DISABLE;
        cxt.blend.dst_enable = dst_acc2 ? PVR_BLEND_ENABLE : PVR_BLEND_DISABLE;
    }
    pvr_poly_compile(hdr, &cxt);
}

/* Begin bare-metal micro-kick mode: save PVR state and hook TSP render-done IRQ. */
static inline void hacc_impulse_begin(hacc_impulse_t *imp) {
    imp->old_ra = PVR_GET(PVR_RENDER_ADDR);
    imp->old_ra2 = PVR_GET(PVR_RENDER_ADDR_2);
    imp->old_rm = PVR_GET(PVR_RENDER_MODULO);
    imp->old_cx = PVR_GET(PVR_PCLIP_X);
    imp->old_cy = PVR_GET(PVR_PCLIP_Y);
    imp->old_cfg2 = PVR_GET(PVR_FB_CFG_2);
    imp->old_cmin = PVR_GET(PVR_COLOR_CLAMP_MIN);
    imp->old_cmax = PVR_GET(PVR_COLOR_CLAMP_MAX);
    imp->old_shadow = PVR_GET(PVR_CHEAP_SHADOW);

    sh4der_pvrx_wait_hook(0);
    imp->prev_evt = asic_evt_set_handler(ASIC_EVT_PVR_RENDERDONE_TSP,
                                         hacc_impulse_evt_cb_, NULL);
    imp->active = true;
}

/* Hot-swap global COLOR_CLAMP min/max registers between micro-kicks. */
static inline void hacc_impulse_set_clamp(uint32_t min_rgb, uint32_t max_rgb) {
    PVR_SET(PVR_COLOR_CLAMP_MIN, min_rgb);
    PVR_SET(PVR_COLOR_CLAMP_MAX, max_rgb);
}

/* Hot-swap global PVR_CHEAP_SHADOW enable and scale between micro-kicks. */
static inline void hacc_impulse_set_cheap_shadow(bool enable, uint8_t scale_u8) {
    PVR_SET(PVR_CHEAP_SHADOW, hacc_impulse_cheap_shadow_reg(enable, scale_u8));
}

/*
 * Render the last submitted scene again into virtual register dst, without sending the
 * geometry a second time. Call it between hacc_impulse_begin and hacc_impulse_end.
 * kick_us_out, when not null, receives the time the render took in microseconds. Returns
 * true on success, or false when the render did not finish within
 * HACC_IMPULSE_KICK_TIMEOUT_US.
 */
static inline bool hacc_impulse_kick_rtt(hacc_impulse_t *imp,
                                         const hacc_vreg_t *dst,
                                         uint32_t *kick_us_out) {
    uint32_t before;
    uint64_t t0;
    uint64_t t1;
    bool ok = true;

    (void)imp;
    PVR_SET(PVR_RENDER_ADDR, dst->render_addr);
    PVR_SET(PVR_RENDER_ADDR_2, dst->render_addr);
    PVR_SET(PVR_RENDER_MODULO, dst->render_mod);
    PVR_SET(PVR_PCLIP_X, ((dst->w - 1u) << 16) | 0u);
    PVR_SET(PVR_PCLIP_Y, (((dst->h + HACC_PVR021_GUARD_ROWS) - 1u) << 16) | 0u);
    PVR_SET(PVR_FB_CFG_2, HACC_IMPULSE_CFG2_565);

    before = hacc_impulse_kick_done_;
    t0 = timer_us_gettime64();
    PVR_SET(PVR_ISP_START, PVR_ISP_START_GO);
    while (hacc_impulse_kick_done_ == before) {
        if ((timer_us_gettime64() - t0) >= HACC_IMPULSE_KICK_TIMEOUT_US) {
            ok = false;
            break;
        }
    }
    t1 = timer_us_gettime64();
    if (kick_us_out) {
        *kick_us_out = (uint32_t)(t1 - t0);
    }
    return ok;
}

/*
 * The registers one render reads: where its tile matrix and parameters are, where it writes,
 * its clip, its background plane and its pixel format. Saving them before a render that is
 * not KallistiOS's own and loading them back afterwards leaves KallistiOS's set-up as it was.
 */
typedef struct hacc_impulse_kick_regs {
    uint32_t tile_matrix;
    uint32_t param_base;
    uint32_t render_addr;
    uint32_t render_addr2;
    uint32_t render_mod;
    uint32_t pclip_x;
    uint32_t pclip_y;
    uint32_t fb_cfg2;
    uint32_t bg_cfg;
    uint32_t bg_z;
} hacc_impulse_kick_regs_t;

/* Read the render registers into r. Safe in an interrupt handler. */
static inline void hacc_impulse_regs_save(hacc_impulse_kick_regs_t *r) {
    r->tile_matrix = PVR_GET(PVR_ISP_TILEMAT_ADDR);
    r->param_base = PVR_GET(PVR_ISP_VERTBUF_ADDR);
    r->render_addr = PVR_GET(PVR_RENDER_ADDR);
    r->render_addr2 = PVR_GET(PVR_RENDER_ADDR_2);
    r->render_mod = PVR_GET(PVR_RENDER_MODULO);
    r->pclip_x = PVR_GET(PVR_PCLIP_X);
    r->pclip_y = PVR_GET(PVR_PCLIP_Y);
    r->fb_cfg2 = PVR_GET(PVR_FB_CFG_2);
    r->bg_cfg = PVR_GET(PVR_BGPLANE_CFG);
    r->bg_z = PVR_GET(PVR_BGPLANE_Z);
}

/* Write the render registers from r without starting a render. Safe in an interrupt handler. */
static inline void hacc_impulse_regs_load(const hacc_impulse_kick_regs_t *r) {
    PVR_SET(PVR_ISP_TILEMAT_ADDR, r->tile_matrix);
    PVR_SET(PVR_ISP_VERTBUF_ADDR, r->param_base);
    PVR_SET(PVR_RENDER_ADDR, r->render_addr);
    PVR_SET(PVR_RENDER_ADDR_2, r->render_addr2);
    PVR_SET(PVR_RENDER_MODULO, r->render_mod);
    PVR_SET(PVR_PCLIP_X, r->pclip_x);
    PVR_SET(PVR_PCLIP_Y, r->pclip_y);
    PVR_SET(PVR_FB_CFG_2, r->fb_cfg2);
    PVR_SET(PVR_BGPLANE_CFG, r->bg_cfg);
    PVR_SET(PVR_BGPLANE_Z, r->bg_z);
}

/*
 * Start a render from parameters already in video memory and return at once: no wait and no
 * change of interrupt handler. The caller learns of the end through the render-done event
 * and must not start another render, or let KallistiOS start one, before it. Safe in an
 * interrupt handler.
 */
static inline void hacc_impulse_kick_async(const hacc_impulse_kick_regs_t *r) {
    hacc_impulse_regs_load(r);
    PVR_SET(PVR_ISP_START, PVR_ISP_START_GO);
}

/* End bare-metal micro-kick mode: restore saved PVR registers and IRQ hooks. */
static inline void hacc_impulse_end(hacc_impulse_t *imp) {
    if (!imp->active) {
        return;
    }
    PVR_SET(PVR_RENDER_ADDR, imp->old_ra);
    PVR_SET(PVR_RENDER_ADDR_2, imp->old_ra2);
    PVR_SET(PVR_RENDER_MODULO, imp->old_rm);
    PVR_SET(PVR_PCLIP_X, imp->old_cx);
    PVR_SET(PVR_PCLIP_Y, imp->old_cy);
    PVR_SET(PVR_FB_CFG_2, imp->old_cfg2);
    PVR_SET(PVR_COLOR_CLAMP_MIN, imp->old_cmin);
    PVR_SET(PVR_COLOR_CLAMP_MAX, imp->old_cmax);
    PVR_SET(PVR_CHEAP_SHADOW, imp->old_shadow);

    asic_evt_set_handler(ASIC_EVT_PVR_RENDERDONE_TSP,
                         imp->prev_evt.hdl, imp->prev_evt.data);
    sh4der_pvrx_wait_hook(1);
    imp->active = false;
}

/* Submit a 2-triangle modifier volume rectangle covering [x0..x1] x [y0..y1] at z_front. */
static inline void hacc_modvol_submit_rect(pvr_list_t mod_list,
                                           float x0,
                                           float y0,
                                           float x1,
                                           float y1,
                                           float z_front) {
    pvr_mod_hdr_t mh_other __attribute__((aligned(32)));
    pvr_mod_hdr_t mh_last __attribute__((aligned(32)));
    pvr_modifier_vol_t mv0 __attribute__((aligned(32)));
    pvr_modifier_vol_t mv1 __attribute__((aligned(32)));

    pvr_mod_compile(&mh_other, mod_list, PVR_MODIFIER_OTHER_POLY, PVR_CULLING_NONE);
    pvr_mod_compile(&mh_last, mod_list, PVR_MODIFIER_INCLUDE_LAST_POLY, PVR_CULLING_NONE);

    mv0.flags = PVR_CMD_VERTEX_EOL;
    mv0.ax = x0;
    mv0.ay = y0;
    mv0.az = z_front;
    mv0.bx = x1;
    mv0.by = y0;
    mv0.bz = z_front;
    mv0.cx = x0;
    mv0.cy = y1;
    mv0.cz = z_front;
    mv0.d1 = 0u;
    mv0.d2 = 0u;
    mv0.d3 = 0u;
    mv0.d4 = 0u;
    mv0.d5 = 0u;
    mv0.d6 = 0u;

    mv1.flags = PVR_CMD_VERTEX_EOL;
    mv1.ax = x1;
    mv1.ay = y0;
    mv1.az = z_front;
    mv1.bx = x1;
    mv1.by = y1;
    mv1.bz = z_front;
    mv1.cx = x0;
    mv1.cy = y1;
    mv1.cz = z_front;
    mv1.d1 = 0u;
    mv1.d2 = 0u;
    mv1.d3 = 0u;
    mv1.d4 = 0u;
    mv1.d5 = 0u;
    mv1.d6 = 0u;

    hacc_sq_bytes_run(&mh_other, sizeof(mh_other));
    hacc_sq_bytes_run(&mv0, sizeof(mv0));
    hacc_sq_bytes_run(&mh_last, sizeof(mh_last));
    hacc_sq_bytes_run(&mv1, sizeof(mv1));
}

/* Submit an untextured 2-parameter modifier-affected quad via store queues. hdr must sit on
   32 bytes. */
static inline void hacc_modvol_sq_rect_pcm(const pvr_poly_mod_hdr_t *hdr,
                                           float x0,
                                           float y0,
                                           float x1,
                                           float y1,
                                           float z,
                                           uint32_t argb_out,
                                           uint32_t argb_in) {
    pvr_vertex_pcm_t v[4] __attribute__((aligned(32)));

    v[0].flags = PVR_CMD_VERTEX;
    v[0].x = x0;
    v[0].y = y0;
    v[0].z = z;
    v[0].argb0 = argb_out;
    v[0].argb1 = argb_in;
    v[0].d1 = 0u;
    v[0].d2 = 0u;

    v[1].flags = PVR_CMD_VERTEX;
    v[1].x = x1;
    v[1].y = y0;
    v[1].z = z;
    v[1].argb0 = argb_out;
    v[1].argb1 = argb_in;
    v[1].d1 = 0u;
    v[1].d2 = 0u;

    v[2].flags = PVR_CMD_VERTEX;
    v[2].x = x0;
    v[2].y = y1;
    v[2].z = z;
    v[2].argb0 = argb_out;
    v[2].argb1 = argb_in;
    v[2].d1 = 0u;
    v[2].d2 = 0u;

    v[3].flags = PVR_CMD_VERTEX_EOL;
    v[3].x = x1;
    v[3].y = y1;
    v[3].z = z;
    v[3].argb0 = argb_out;
    v[3].argb1 = argb_in;
    v[3].d1 = 0u;
    v[3].d2 = 0u;

    hacc_sq_bytes_run(hdr, sizeof(*hdr));
    hacc_sq_bytes_run(v, sizeof(v));
}

/* Submit a textured 2-parameter modifier-affected quad via store queues. hdr must sit on
   32 bytes. */
static inline void hacc_modvol_sq_rect_tpcm(const pvr_poly_mod_hdr_t *hdr,
                                            float x0,
                                            float y0,
                                            float x1,
                                            float y1,
                                            float z,
                                            float u0,
                                            float v0,
                                            float u1,
                                            float v1,
                                            uint32_t argb_out,
                                            uint32_t argb_in) {
    pvr_vertex_tpcm_t v[4] __attribute__((aligned(32)));

    v[0].flags = PVR_CMD_VERTEX;
    v[0].x = x0;
    v[0].y = y0;
    v[0].z = z;
    v[0].u0 = u0;
    v[0].v0 = v0;
    v[0].argb0 = argb_out;
    v[0].oargb0 = 0u;
    v[0].u1 = u0;
    v[0].v1 = v0;
    v[0].argb1 = argb_in;
    v[0].oargb1 = 0u;
    v[0].d1 = 0u;
    v[0].d2 = 0u;
    v[0].d3 = 0u;
    v[0].d4 = 0u;

    v[1].flags = PVR_CMD_VERTEX;
    v[1].x = x1;
    v[1].y = y0;
    v[1].z = z;
    v[1].u0 = u1;
    v[1].v0 = v0;
    v[1].argb0 = argb_out;
    v[1].oargb0 = 0u;
    v[1].u1 = u1;
    v[1].v1 = v0;
    v[1].argb1 = argb_in;
    v[1].oargb1 = 0u;
    v[1].d1 = 0u;
    v[1].d2 = 0u;
    v[1].d3 = 0u;
    v[1].d4 = 0u;

    v[2].flags = PVR_CMD_VERTEX;
    v[2].x = x0;
    v[2].y = y1;
    v[2].z = z;
    v[2].u0 = u0;
    v[2].v0 = v1;
    v[2].argb0 = argb_out;
    v[2].oargb0 = 0u;
    v[2].u1 = u0;
    v[2].v1 = v1;
    v[2].argb1 = argb_in;
    v[2].oargb1 = 0u;
    v[2].d1 = 0u;
    v[2].d2 = 0u;
    v[2].d3 = 0u;
    v[2].d4 = 0u;

    v[3].flags = PVR_CMD_VERTEX_EOL;
    v[3].x = x1;
    v[3].y = y1;
    v[3].z = z;
    v[3].u0 = u1;
    v[3].v0 = v1;
    v[3].argb0 = argb_out;
    v[3].oargb0 = 0u;
    v[3].u1 = u1;
    v[3].v1 = v1;
    v[3].argb1 = argb_in;
    v[3].oargb1 = 0u;
    v[3].d1 = 0u;
    v[3].d2 = 0u;
    v[3].d3 = 0u;
    v[3].d4 = 0u;

    hacc_sq_bytes_run(hdr, sizeof(*hdr));
    hacc_sq_bytes_run(v, sizeof(v));
}

/*
 * Fill one textured two-parameter vertex. Both parameter sets take the same texture
 * coordinate (u, v). Each set has its own base colour and offset colour.
 */
static inline void hacc_modvol_tpcm_vtx_(pvr_vertex_tpcm_t *v,
                                         uint32_t flags,
                                         float x,
                                         float y,
                                         float z,
                                         float u,
                                         float tv,
                                         uint32_t argb_out,
                                         uint32_t oargb_out,
                                         uint32_t argb_in,
                                         uint32_t oargb_in) {
    v->flags = flags;
    v->x = x;
    v->y = y;
    v->z = z;
    v->u0 = u;
    v->v0 = tv;
    v->argb0 = argb_out;
    v->oargb0 = oargb_out;
    v->u1 = u;
    v->v1 = tv;
    v->argb1 = argb_in;
    v->oargb1 = oargb_in;
    v->d1 = 0u;
    v->d2 = 0u;
    v->d3 = 0u;
    v->d4 = 0u;
}

/*
 * Submit a textured two-parameter modifier-affected quad through the store queues, with an
 * offset colour for each parameter set. Use it when a set carries a bump light word, which
 * lives in the offset colour. hacc_modvol_sq_rect_tpcm has the same layout with both offset
 * colours zero. Sends one header and four 64-byte vertices. The quad covers [x0..x1] x
 * [y0..y1] at depth z, and its corners take the texture coordinates (u0, v0) .. (u1, v1).
 * hdr must sit on 32 bytes.
 */
static inline void hacc_modvol_sq_rect_tpcm_oargb(const pvr_poly_mod_hdr_t *hdr,
                                                  float x0,
                                                  float y0,
                                                  float x1,
                                                  float y1,
                                                  float z,
                                                  float u0,
                                                  float v0,
                                                  float u1,
                                                  float v1,
                                                  uint32_t argb_out,
                                                  uint32_t oargb_out,
                                                  uint32_t argb_in,
                                                  uint32_t oargb_in) {
    pvr_vertex_tpcm_t v[4] __attribute__((aligned(32)));

    hacc_modvol_tpcm_vtx_(&v[0], PVR_CMD_VERTEX, x0, y0, z, u0, v0,
                          argb_out, oargb_out, argb_in, oargb_in);
    hacc_modvol_tpcm_vtx_(&v[1], PVR_CMD_VERTEX, x1, y0, z, u1, v0,
                          argb_out, oargb_out, argb_in, oargb_in);
    hacc_modvol_tpcm_vtx_(&v[2], PVR_CMD_VERTEX, x0, y1, z, u0, v1,
                          argb_out, oargb_out, argb_in, oargb_in);
    hacc_modvol_tpcm_vtx_(&v[3], PVR_CMD_VERTEX_EOL, x1, y1, z, u1, v1,
                          argb_out, oargb_out, argb_in, oargb_in);

    hacc_sq_bytes_run(hdr, sizeof(*hdr));
    hacc_sq_bytes_run(v, sizeof(v));
}

/* Copy one HACC_MODVOL_TRI_FLOATS triangle into a modifier-volume record. */
static inline void hacc_modvol_fill_tri_(pvr_modifier_vol_t *mv, const float *t) {
    mv->flags = PVR_CMD_VERTEX_EOL;
    mv->ax = t[0];
    mv->ay = t[1];
    mv->az = t[2];
    mv->bx = t[3];
    mv->by = t[4];
    mv->bz = t[5];
    mv->cx = t[6];
    mv->cy = t[7];
    mv->cz = t[8];
    mv->d1 = 0u;
    mv->d2 = 0u;
    mv->d3 = 0u;
    mv->d4 = 0u;
    mv->d5 = 0u;
    mv->d6 = 0u;
}

/*
 * Submit a closed modifier volume of count triangles through the store queues. tris holds
 * HACC_MODVOL_TRI_FLOATS floats a triangle, the screen x, y and depth of its three corners in
 * the order pvr_modifier_vol_t uses. The first triangle follows mh_other and the last follows
 * mh_last. The triangles between them take mh_other too, because the chip keeps the last
 * header it was given. With count 1 only mh_last is sent. Each triangle is a pvr_modifier_vol_t,
 * which is 64 bytes: two 32-byte store-queue bursts. mh_other and mh_last must sit on 32 bytes,
 * like every block sent by store queue. Call it inside
 * pvr_list_begin(PVR_LIST_OP_MOD) and pvr_list_finish(). count 0 sends nothing.
 */
static inline void hacc_modvol_submit_tris(const pvr_mod_hdr_t *mh_other,
                                           const pvr_mod_hdr_t *mh_last,
                                           const float *tris,
                                           uint32_t count) {
    uint32_t i;

    for (i = 0u; i < count; i++) {
        pvr_modifier_vol_t mv __attribute__((aligned(32)));

        if (i == 0u && count > 1u) {
            hacc_sq_bytes_run(mh_other, sizeof(*mh_other));
        }
        if (i + 1u == count) {
            hacc_sq_bytes_run(mh_last, sizeof(*mh_last));
        }
        hacc_modvol_fill_tri_(&mv, &tris[i * HACC_MODVOL_TRI_FLOATS]);
        hacc_sq_bytes_run(&mv, sizeof(mv));
    }
}
#endif

#endif
