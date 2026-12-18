/*
 * Compatibility shim: forwards to modular hacc/hacc.h headers.
 */

#ifndef HACC_SHADERS_H
#define HACC_SHADERS_H

#include "hacc/hacc.h"

#ifdef _arch_dreamcast
typedef hacc_fx_vol_cloud_t hacc_vol_cloud_t;
typedef hacc_fx_cel_ink_t   hacc_cel_ink_t;
typedef hacc_fx_bloom_t     hacc_bloom_t;
typedef hacc_fx_neon_edge_t hacc_neon_edge_t;

#define hacc_shdr_send_rect hacc_sq_rect
#define hacc_vol_cloud_init hacc_fx_vol_cloud_init
#define hacc_vol_cloud_emit hacc_fx_vol_cloud_emit
#define hacc_cel_ink_init   hacc_fx_cel_ink_init
#define hacc_cel_ink_emit   hacc_fx_cel_ink_emit
#define hacc_bloom_init     hacc_fx_bloom_init
#define hacc_bloom_emit     hacc_fx_bloom_emit
#define hacc_neon_edge_init hacc_fx_neon_edge_init
#define hacc_neon_edge_emit hacc_fx_neon_edge_emit
#endif

#endif
