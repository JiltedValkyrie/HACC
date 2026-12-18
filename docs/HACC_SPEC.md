# HACC Language & Architecture Specification

> Wiki: [`../wiki/README.md`](../wiki/README.md) | License: [`../LICENSE`](../LICENSE) (**NOT MIT**; complete repository use only — see [`../AGENTS.md`](../AGENTS.md))

HACC (Holly ACC2) is a layered pixel-shader language, inline bare-metal assembly syntax, and visual node-graph compiler target for the **Sega Dreamcast PowerVR2 (CLX2 / Holly)** GPU.

## 1. Architectural Rules (No Monoliths)

Every header in `include/hacc/` belongs strictly to one layer:

1. **`core/`**: Types, register masks, store-queue (`SQ`) packet emitters, bare-metal HACC-ASM opcodes, and tilecut RTT pass boundaries. Never depends on `math/` or `effects/`.
2. **`math/`**: Atomic Holly ALU operations (`blend_alu.h`, `lut_pal.h`, `yuv_signed.h`, `trig_bump.h`, `fog_ramp.h`, `mip_blur.h`, `compare.h`, `sample.h`). Every visual math node in **KOSMOS Designer** maps 1-to-1 to a function here.
3. **`effects/`**: Composable Unreal-style **Material Functions** (`cel_ink.h`, `vol_cloud.h`, `bloom.h`, `neon_edge.h`, `thermal.h`) built from `core/` and `math/` primitives.
4. **`graph/`**: Visual graph descriptors (`node_meta.h`), pin types, and live GPU layer/microsecond budget estimators for **KOSMOS Designer**.

## 2. Holly 2.42 Register File

| Register | Width / Scope | Role |
| --- | --- | --- |
| `%r0` | `RGB888` (`32 x 32` tile) | Primary TSP pixel accumulation buffer |
| `%r1` (`ACC2`) | `RGB888` (`32 x 32` tile) | Secondary TSP accumulation buffer |
| `%a0` | `8-bit` (`R0.a`) | Scalar alpha lane in `R0` (`DESTALPHA` / `INVDESTALPHA`) |
| `%a1` | `8-bit` (`ACC2.a`) | Scalar alpha lane in `ACC2` |
| `%o` | `RGBA8888` (`oargb`) | Single-pass offset color: `clamp(tex * argb + o)` before blend |
| `%c` | `min/max RGB888` | Hardware `PVR_COLOR_CLAMP` comparator (`lo > hi` -> step) |
| `%z` | `float32` tile depth | Per-tile Z test + alpha-test (`PT_POLY`) scalar mask |
| `%m` | `1-bit` per pixel | Exclusion/inclusion modifier volume bit (`select(m ? B : A)`) |
| `%pal[0..3]` | `4 x 256` `ARGB8888` | Hardware scalar/nonlinear LUT banks (`PAL8BPP` divide, sqrt, ACES) |
| `%fog[0..127]` | `128` floats | Hardware piecewise-linear `mix(pixel, fog_col, lut(Z))` |

Exact Holly TSP arithmetic:
- Multiply weights normalize `255 -> 256` (`k(x) = x + (x == 255)`).
- Two-term blend shifts each product right by 8 independently before sum:
  `out = clamp255((s * k(sw) + d * k(dw)) >> 8)`.

## 3. Bare-Metal HACC-ASM & CUDA PTX-Style Inline Syntax

HACC supports GLSL-like `.hacc` surface expressions alongside inline bare-metal `hacc_asm(...)` blocks inspired by NVIDIA PTX inline assembly:

```c
hacc_asm(
    "mov.r0   %r0, %1;"
    "fma.r0   %r0, %1, %2, %3;"
    "lut.pal8 %r1, %4, bank0;"
    "mul.r0.r1 %0, %r0, %r1;"
    : "=r0"(out)
    : "tex"(texA), "c"(gain), "o"(bias), "tex"(texB)
);
```

Core HACC-ASM mnemonics:

| Mnemonic | Semantics | Holly Silicon Path |
| --- | --- | --- |
| `mov.r0 dst, tex` | Load texture into `R0` | `OP_POLY`, `REPLACE` |
| `fma.r0 dst, tex, argb, oargb` | `clamp(tex * argb + oargb)` in 1 layer | `cxt.gen.specular = true` + `oargb` |
| `mul.r0 src` | `R0 = (R0 * k(src)) >> 8` | `ZERO, DESTCOLOR` (`R0`) |
| `add.r0 src` | `R0 = clamp(R0 + src)` | `ONE, ONE` (`R0`) |
| `sub.r0 src` | `R0 = max(R0 - src, 0)` | `INVDEST` + `ADD` + `INVDEST` |
| `inv.r0` | `R0 = 255 - R0` | `INVDESTCOLOR, ZERO` (`R0`) |
| `shl1.r0` | `R0 = clamp(R0 * 2)` | `DESTCOLOR, ONE` (`R0`) |
| `mov.r1 tex` | Load texture into `ACC2` | `ONE, ZERO` (`dst=ACC2`) |
| `mul.r1 src` | `ACC2 = (ACC2 * k(src)) >> 8` | `ZERO, DESTCOLOR` (`dst=ACC2`) |
| `add.r1 src` | `ACC2 = clamp(ACC2 + src)` | `ONE, ONE` (`dst=ACC2`) |
| `inv.r1` | `ACC2 = 255 - ACC2` | `INVDESTCOLOR, ZERO` (`dst=ACC2`) |
| `add.r0.r1` | `R0 = clamp(R0 + ACC2)` | `ONE, ONE` (`src=ACC2, dst=R0`) |
| `mul.r0.r1` | `R0 = (R0 * k(ACC2)) >> 8` | `ZERO, DESTCOLOR` (`src=ACC2, dst=R0`) |
| `sub.r0.r1` | `R0 = max(R0 - ACC2, 0)` | `inv.r0` -> `add.r0.r1` -> `inv.r0` |
| `mask.a0 src` | Broadcast `R0.a` as weight | `DESTALPHA` / `INVDESTALPHA` |
| `div.pal8 num, denom` | `num * recip_lut[denom]` | `PAL8BPP` bank LUT + `ZERO, DESTCOLOR` |
| `mat3.yuv tex` | Signed `U/V` (`-128..+127`) 3x3 decode | `PVR_TXRFMT_YUV422` |
| `bump.trig tex, k123q` | `K1 + K2*sin(S) + K3*cos(S)*cos(R-Q)` | `PVR_TXRFMT_BUMP` + `FILTER_NONE` |
| `fog.ramp z` | Smooth 128-entry curve lookup | `PVR_FOG_TABLE` |
| `mip.bias tex, d` | Variable mip-level blur (`d_adjust`) | `PVR_MIPMAP_ENABLE` + `mipmap_bias` |
| `clamp.step lo, hi` | Inverted clamp comparator (`lo > hi`) | `PVR_COLOR_CLAMP_MIN/MAX` |
| `mod.sel A, B` | `flag && !inside` per-pixel mux | Modifier volume 2-param |
| `spill.rtt dst_tex` | Flush `R0` to tilecut RTT (`R2..Rk`) | `sh4der_tilecut` + `begin_rtt` |

## 4. KOSMOS Designer Visual Graph Rules

1. Every `.hacc` file or KOSMOS Designer node graph lowers **at build time** to a flat sequence of `include/hacc/` calls or `hacc_asm_insn_t` packets — zero runtime parser or bytecode overhead in the game loop.
2. **Register Allocation**: The graph compiler assigns the active chain to `%r0`, spills parallel sub-branches (such as edge blur, sun-marched optical depth, or bright-pass threshold) to `%r1` (`ACC2`), uses `%a0` / `%o` for zero-cost masks/offsets, and only emits a tilecut `spill.rtt` when > 2 full RGB intermediates are live simultaneously.
3. **Material Functions**: `effects/` headers expose fixed pin contracts (matching `tools/hacc_nodes.json`) so artists wire effects visually in KOSMOS Designer just like Unreal Engine 5 Material Functions, while programmers can drop into a `CustomHaccAsm` node anywhere.
