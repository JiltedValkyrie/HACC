/* Draw two feather shells over the body and tail.
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */
#ifndef CEL_HENS_FEATHERS_H
#define CEL_HENS_FEATHERS_H
#include <sh4der_fur.h>
#include "birds.h"

#define COAT_SIZE 32u
#define COAT_LAYERS 2u
#define BODY_ROWS 18u
#define TAIL_ROWS 12u

static pvr_ptr_t coat_tex;
static pvr_poly_hdr_t coat_hdr;
static sh4der_fur_shell_t coat[COAT_LAYERS];
/* Keep both layers in RAM so the SH-4 can prepare them while the PVR renders. */
static ksma_sqsend_rec_t coats[HEN_COUNT][COAT_LAYERS][TAIL_START + TAIL_VERTS];
static bool feathers_init(void) {
    static uint16_t pixels[COAT_SIZE * COAT_SIZE] __attribute__((aligned(32)));
    sh4der_fur_params_t params;
    sh4der_fur_init(&params);
    params.shells = COAT_LAYERS + 1u;
    params.length = 0.063f;
    params.sway = 0.006f;
    for (unsigned i = 0; i < COAT_LAYERS; ++i) {
        if (!sh4der_fur_shell(&coat[i], &params, i + 1u)) {
            return false;
        }
    }
    coat_tex = pvr_mem_malloc(sizeof pixels);
    if (!coat_tex) {
        return false;
    }
    sh4der_fur_texture(pixels, COAT_SIZE * COAT_SIZE, 0x48454e31u, 66u);
    pvr_txr_load(pixels, coat_tex, sizeof pixels);
    pvr_poly_cxt_t ctx;
    pvr_poly_cxt_txr(&ctx, PVR_LIST_TR_POLY, PVR_TXRFMT_ARGB4444 | PVR_TXRFMT_TWIDDLED,
                     COAT_SIZE, COAT_SIZE, coat_tex, PVR_FILTER_NEAREST);
    ctx.gen.culling = PVR_CULLING_CW;
    ctx.txr.env = PVR_TXRENV_MODULATEALPHA;
    ctx.depth.write = PVR_DEPTHWRITE_DISABLE;
    pvr_poly_compile(&coat_hdr, &ctx);
    return true;
}

/* Extrude along the same smooth normals used for the ramp. Each face has its own UV grid. */
static void coat_part(unsigned h, unsigned layer, unsigned first, unsigned width) {
    ksma_sqsend_rec_t *strands = coats[h][layer];
    const sh4der_fur_shell_t *shell = &coat[layer];
    const float step = shz_invf((float)(width - 1u));
    const float shift = layer * 0.25f;
    const unsigned count = 6u * width * width;
    for (unsigned j = 0; j < count; ++j) {
        const unsigned i = first + j;
        const ksma_sqsend_rec_t *skin = &birds_vtx_[h * PSM_TOWN_HEN_V + i];
        const shz_vec3_t n = coat_normals[h][i];
        const float horizontal = az_cos * n.x - az_sin * n.z;
        const float forward = az_sin * n.x + az_cos * n.z;
        const float rise = n.y * shell->puff - shell->droop;
        const float along = forward * shell->puff;
        const float pixels = 64.0f * zoom;
        strands[i].x = skin->x + pixels * horizontal * shell->puff;
        strands[i].y = skin->y + pixels * (0.57735027f * along - 0.81649658f * rise);
        strands[i].z = skin->z + 1.41421356f * along + rise;
        strands[i].u = (j % width) * step + shift;
        strands[i].v = ((j / width) % width) * step + shift;
        const uint32_t grey = (uint32_t)(150.0f + 105.0f * shz_saturatef(skin->u));
        strands[i].argb = sh4der_fur_argb_rgb(shell, grey, 0xfffaf3u);
    }
}

static void feathers_prepare(void) {
    for (unsigned h = 0; h < HEN_COUNT; ++h) {
        for (unsigned layer = 0; layer < COAT_LAYERS; ++layer) {
            coat_part(h, layer, 0, 4);
            coat_part(h, layer, TAIL_START, 3);
        }
    }
}

static void feathers_draw(void) {
    uint32_t sq = ksma_sqsend_begin();
    sq = ksma_sqsend_hdr(sq, &coat_hdr);
    for (unsigned h = 0; h < HEN_COUNT; ++h) {
        for (unsigned layer = 0; layer < COAT_LAYERS; ++layer) {
            const ksma_sqsend_rec_t *strands = coats[h][layer];
            sq = ksma_sqsend_model_batch(sq, strands, psm_town_hen_sv, BODY_ROWS, 8);
            sq = ksma_sqsend_model_batch(sq, strands, psm_town_hen_sv + MEDIUM_START,
                                         TAIL_ROWS, 6);
        }
    }
    ksma_sqsend_end(sq);
}

static void feathers_shutdown(void) {
    if (coat_tex) {
        pvr_mem_free(coat_tex);
    }
}
#endif
