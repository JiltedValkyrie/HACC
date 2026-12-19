# Documentation

**What you learn:** how HACC splits pixel shader primitives, inline bare-metal `HACC-ASM`, `.hacc` shader sources, and UE5-style **KOSMOS Designer** node graphs.

For the full ISA and binary encoding rules, read [`docs/HACC_SPEC.md`](../docs/HACC_SPEC.md). For integer blend math laws and silicon hardware details, read [`docs/ARCHITECTURE.md`](../docs/ARCHITECTURE.md).

## 1. Layered Header Structure (`include/hacc/`)

Every header belongs strictly to one layer under [`include/hacc/hacc.h`](../include/hacc/hacc.h):

| Layer | Files | Responsibility |
| --- | --- | --- |
| `core/` | [`types.h`](../include/hacc/core/types.h), [`sq.h`](../include/hacc/core/sq.h), [`asm.h`](../include/hacc/core/asm.h), [`pass.h`](../include/hacc/core/pass.h) | Register masks, 32-byte `SQ` & `oargb` emitters, HACC-ASM opcodes/VM, RTT tilecut pass guards |
| `math/` | [`blend_alu.h`](../include/hacc/math/blend_alu.h), [`compare.h`](../include/hacc/math/compare.h), [`sample.h`](../include/hacc/math/sample.h), [`lut_pal.h`](../include/hacc/math/lut_pal.h), [`yuv_signed.h`](../include/hacc/math/yuv_signed.h), [`trig_bump.h`](../include/hacc/math/trig_bump.h), [`fog_ramp.h`](../include/hacc/math/fog_ramp.h), [`mip_blur.h`](../include/hacc/math/mip_blur.h) | Atomic Holly ALU nodes mapped 1-to-1 to visual graph math nodes |
| `effects/` | `post/` (screen passes: `cel_ink.h`, `bloom_wide.h`, `neon_edge.h`, `thermal.h`), `volume/` (`vol_cloud.h`), `material/` (surface toon shading: `cel_shade.h`, `cel_outline.h`) | Composable Material Functions built solely from `core/` and `math/` |
| `graph/` | [`node_meta.h`](../include/hacc/graph/node_meta.h), [`tools/hacc_nodes.json`](../tools/hacc_nodes.json) | Typed node pins, TSP layer budgets, RTT spill tracking for **KOSMOS Designer** |

Include `hacc/hacc.h` or the specific header.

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

Sample `.hacc` files live in `docs/language/examples/`. They show the shader language; nothing compiles them yet. The C code that runs is in `include/hacc/effects/`.

Shaders can be written either as surface expressions ([`docs/language/examples/post/cel_ink.hacc`](../docs/language/examples/post/cel_ink.hacc), [`docs/language/examples/volume/vol_cloud.hacc`](../docs/language/examples/volume/vol_cloud.hacc)) or dropped directly to CUDA PTX-style inline assembly ([`docs/language/examples/asm/custom_inline_asm.hacc`](../docs/language/examples/asm/custom_inline_asm.hacc)):

- In C, `hacc_asm(text, &prog, inputs...)` (`include/hacc/core/asm_text.h`) reads assembly text once at load time and builds a `hacc_asm_insn_t` program. Run the program every frame with `hacc_asm_exec_quad(prog.insn, prog.count, w, h)`.
- In the text, `%r0` and `%r1` are the two accumulation registers, `%0` is the output (`%r0`), and `%1`, `%2`, ... are the inputs you list after `&prog` with `HACC_ASM_IN_TEX`, `HACC_ASM_IN_C`, `HACC_ASM_IN_O` or `HACC_ASM_IN_VREG`.
- If the text has a mistake, `hacc_asm` returns `false` and `prog.err` holds the line, the column and a message.
- The text is never parsed in the frame loop. The full mnemonic list is in [`docs/HACC_SPEC.md`](../docs/HACC_SPEC.md), section 3.

```c
hacc_asm_prog_t prog;

if (!hacc_asm("mov.r0    %r0, %1;"
              "fma.r0    %r0, %1, %2, %3;"
              "lut.pal8  %r1, %4, bank0;"
              "mul.r0.r1 %0, %r0, %r1;",
              &prog,
              HACC_ASM_IN_TEX(texA, PVR_TXRFMT_RGB565), HACC_ASM_IN_C(gain),
              HACC_ASM_IN_O(bias), HACC_ASM_IN_TEX(texB, 0))) {
    printf("%lu:%lu: %s\n", (unsigned long)prog.err.line,
           (unsigned long)prog.err.col, prog.err.msg);
}
```

## 4. KOSMOS Designer Visual Graph Contract

[`tools/hacc_nodes.json`](../tools/hacc_nodes.json) defines 26 visual nodes (`core`, `math`, `effects`, `CustomHaccAsm`) with explicit input/output pin types (`RGB`, `RGBA`, `Scalar`, `Tex`, `Mask`, `K123Q`), TSP layer counts, and RTT spill indicators. Artists wire Material Functions (`CelInk`, `VolumetricCloud`, `BrightPassBloom`, `NeonEdge`, `ThermalRemap`) identically to Unreal Engine 5 Material Graphs, while graphics programmers can drop in `CustomHaccAsm` inline nodes anywhere.
