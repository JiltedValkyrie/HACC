# Documentation

**What you learn:** how HACC splits pixel shader primitives, inline bare-metal `HACC-ASM`, `.hacc` shader sources, and UE5-style **KOSMOS Designer** node graphs.

For the full ISA and binary encoding rules, read [`docs/HACC_SPEC.md`](../docs/HACC_SPEC.md). For integer blend math laws and silicon hardware details, read [`docs/ARCHITECTURE.md`](../docs/ARCHITECTURE.md).

## 1. Layered Header Structure (`include/hacc/`)

Every header belongs strictly to one layer under [`include/hacc/hacc.h`](../include/hacc/hacc.h):

| Layer | Files | Responsibility |
| --- | --- | --- |
| `core/` | [`types.h`](../include/hacc/core/types.h), [`sq.h`](../include/hacc/core/sq.h), [`asm.h`](../include/hacc/core/asm.h), [`pass.h`](../include/hacc/core/pass.h) | Register masks, 32-byte `SQ` & `oargb` emitters, HACC-ASM opcodes/VM, RTT tilecut pass guards |
| `math/` | [`blend_alu.h`](../include/hacc/math/blend_alu.h), [`compare.h`](../include/hacc/math/compare.h), [`sample.h`](../include/hacc/math/sample.h), [`lut_pal.h`](../include/hacc/math/lut_pal.h), [`yuv_signed.h`](../include/hacc/math/yuv_signed.h), [`trig_bump.h`](../include/hacc/math/trig_bump.h), [`fog_ramp.h`](../include/hacc/math/fog_ramp.h), [`mip_blur.h`](../include/hacc/math/mip_blur.h) | Atomic Holly ALU nodes mapped 1-to-1 to visual graph math nodes |
| `effects/` | [`cel_ink.h`](../include/hacc/effects/cel_ink.h), [`vol_cloud.h`](../include/hacc/effects/vol_cloud.h), [`bloom.h`](../include/hacc/effects/bloom.h), [`neon_edge.h`](../include/hacc/effects/neon_edge.h), [`thermal.h`](../include/hacc/effects/thermal.h) | Composable UE5-style Material Functions built solely from `core/` and `math/` |
| `graph/` | [`node_meta.h`](../include/hacc/graph/node_meta.h), [`tools/hacc_nodes.json`](../tools/hacc_nodes.json) | Typed node pins, TSP layer budgets, RTT spill tracking for **KOSMOS Designer** |

Legacy compatibility shims remain at [`include/hacc_shaders.h`](../include/hacc_shaders.h) and [`include/hacc_vm.h`](../include/hacc_vm.h) forwarding to the modular headers.

## 2. Holly 2.42 Register File

| Register | Scope / Width | Hardware Role |
| --- | --- | --- |
| `%r0` | `RGB888` (`32 x 32` tile) | Primary TSP accumulation buffer |
| `%r1` (`ACC2`) | `RGB888` (`32 x 32` tile) | Secondary TSP accumulation buffer (`src_enable`/`dst_enable`) |
| `%a0` / `%a1` | `8-bit` alpha lane | `R0.a` / `ACC2.a` scalar weights (`DESTALPHA` / `INVDESTALPHA`) |
| `%o` | `RGBA8888` (`oargb`) | Single-layer pre-blend FMA: `clamp(tex * argb + oargb)` |
| `%c` | `min/max RGB888` | Inverted `PVR_COLOR_CLAMP` step comparator (`lo > hi`) |
| `%pal[0..3]` | `4 x 256 ARGB8888` | Simultaneous hardware 8-bit LUTs (divide, `sqrt`, `pow2`, ACES, cel) |
| `%fog[0..127]` | `128` floats | Hardware piecewise-linear `mix(pixel, fog_col, lut(Z))` |
| `%m` | `1-bit` per pixel | Exclusion/inclusion modifier volume selector (`flag && !inside`) |

## 3. Inline Bare-Metal `hacc_asm(...)` & `.hacc` Shaders

Shaders can be written either as surface expressions ([`shaders/cel_ink.hacc`](../shaders/cel_ink.hacc), [`shaders/vol_cloud.hacc`](../shaders/vol_cloud.hacc)) or dropped directly to CUDA PTX-style inline assembly ([`shaders/custom_inline_asm.hacc`](../shaders/custom_inline_asm.hacc)):

- `hacc_asm(...)` blocks express explicit register allocation across `%r0`, `%r1`, `%a0`, `%o`, and `%pal[0..3]`.
- At compile time, `.hacc` graphs and inline ASM blocks lower directly to zero-overhead C/`SQ` sequences (`hacc/core/sq.h`, `hacc/math/*.h`), leaving zero runtime interpreter overhead in frame loops.

## 4. KOSMOS Designer Visual Graph Contract

[`tools/hacc_nodes.json`](../tools/hacc_nodes.json) defines 26 visual nodes (`core`, `math`, `effects`, `CustomHaccAsm`) with explicit input/output pin types (`RGB`, `RGBA`, `Scalar`, `Tex`, `Mask`, `K123Q`), TSP layer counts, and RTT spill indicators. Artists wire Material Functions (`CelInk`, `VolumetricCloud`, `BrightPassBloom`, `NeonEdge`, `ThermalRemap`) identically to Unreal Engine 5 Material Graphs, while graphics programmers can drop in `CustomHaccAsm` inline nodes anywhere.
