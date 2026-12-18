/*
 * HACC Umbrella: Imports core, math, effects, and graph layers cleanly.
 */

#ifndef HACC_H
#define HACC_H

#include "core/types.h"
#include "core/sq.h"
#include "core/asm.h"
#include "core/pass.h"

#include "math/blend_alu.h"
#include "math/compare.h"
#include "math/sample.h"
#include "math/lut_pal.h"
#include "math/yuv_signed.h"
#include "math/trig_bump.h"
#include "math/fog_ramp.h"
#include "math/mip_blur.h"

#include "effects/cel_ink.h"
#include "effects/vol_cloud.h"
#include "effects/bloom.h"
#include "effects/neon_edge.h"
#include "effects/thermal.h"

#include "graph/node_meta.h"

#endif
