/*
 * HACC Umbrella: Imports core, math, effects, and graph layers cleanly.
 *
 * File: include/hacc/hacc.h
 * HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
 */

#ifndef HACC_H
#define HACC_H

#include "core/types.h"
#include "core/sq.h"
#include "core/asm.h"
#include "core/asm_text.h"
#include "core/pass.h"
#include "core/impulse.h"
#include "core/palette_format.h"
#include "core/punch_through.h"

#include "math/blend_alu.h"
#include "math/compare.h"
#include "math/sample.h"
#include "math/lut_pal.h"
#include "math/yuv_signed.h"
#include "math/trig_bump.h"
#include "math/fog_ramp.h"
#include "math/mip_blur.h"

#include "effects/post/cel_ink.h"
#include "effects/material/cel_shade.h"
#include "effects/material/cel_outline.h"
#include "effects/material/pbr_material.h"
#include "effects/volume/vol_cloud.h"
#include "effects/post/bloom_wide.h"
#include "effects/post/neon_edge.h"
#include "effects/post/thermal.h"
#include "effects/post/ppv.h"

#include "ui/perf_hud.h"

#include "graph/node_meta.h"

#endif
