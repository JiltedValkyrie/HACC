# HACC Language & Architecture Specification

> Wiki: [`../wiki/README.md`](../wiki/README.md) | License: [`../LICENSE`](../LICENSE) (**NOT MIT**; complete repository use only, see [`../AGENTS.md`](../AGENTS.md))

HACC (Holly ACC2) is a layered pixel-shader language, inline bare-metal assembly syntax, and visual node-graph compiler target for the **Sega Dreamcast PowerVR2 (CLX2 / Holly)** GPU.

## 1. Architectural Rules (No Monoliths)

Every header in `include/hacc/` belongs strictly to one layer:

1. **`core/`**: Types, register masks, store-queue (`SQ`) packet emitters, bare-metal HACC-ASM opcodes, tilecut RTT pass boundaries (`pass.h`), and the Impulse Engine (`impulse.h`: bare-metal `PVR_ISP_START` micro-kick virtual register bank `R2..R5` and modifier-volume 2-parameter branching). Never depends on `math/` or `effects/`.
2. **`math/`**: Atomic Holly ALU operations (`blend_alu.h`, `lut_pal.h`, `yuv_signed.h`, `trig_bump.h`, `fog_ramp.h`, `mip_blur.h`, `compare.h`, `sample.h`). Every visual math node in **KOSMOS Designer** maps 1-to-1 to a function here.
3. **`effects/`**: Composable Unreal-style **Material Functions** (`effects/post/` for full-screen passes: `cel_ink.h`, `bloom_wide.h`, `neon_edge.h`, `thermal.h`; `effects/volume/vol_cloud.h`; `effects/material/` for toon shading on the graphics chip: the palette-ramp shader in `cel_shade.h` and the ink-hull polygon headers in `cel_outline.h`) built from `core/` and `math/` primitives.
4. **`graph/`**: Visual graph descriptors (`node_meta.h`), pin types, and live GPU layer/microsecond budget estimators for **KOSMOS Designer**.
5. **`hybrid/`** (optional): Helpers that run on the SH-4 once for each vertex or each draw, never for each pixel. `cel_shade_vtx.h` gives a vertex its three-band toon colour (`hacc_cel_shade_rgb`, `hacc_cel_palette_t`), `cloud_lobe_vtx.h` colours a vertex of a cloud built from shaded lobes (`hacc_fx_vol_cloud_shade_lobe_vtx`, `hacc_cloud_ramp_t`), and `outline_extrude.h` pushes a vertex out along its normal to build an ink hull (`hacc_outline_extrude_vtx`). `hacc/hacc.h` does not include this layer and nothing in `core/`, `math/`, `effects/` or `graph/` depends on it: include the header you want yourself, for example `#include "hacc/hybrid/cel_shade_vtx.h"`.

All per-pixel work runs on the graphics chip through `core/`, `math/` and `effects/`. The SH-4 only prepares vertices and draws, and `hybrid/` is where HACC's own helpers for that live.

## 2. Holly 2.42 6-Register File

HACC exposes **6 RGB registers** (`%r0..%r5`), **2 independent scalar alpha lanes** (`%a0`, `%a1`, for 8 on-chip scalar channels total), and a **1-bit hardware branch predicate** (`%m`), scalable beyond 6 RGB registers when VRAM budget allows:

| Register | Width / Scope | Backing / Role |
| --- | --- | --- |
| `%r0` | `RGB888` (`32 x 32` tile) | On-chip primary TSP accumulation buffer |
| `%r1` (`ACC2`) | `RGB888` (`32 x 32` tile) | On-chip secondary TSP accumulation buffer |
| `%r2..%r5` | `RGB565` (`w x (h + 2)`) | Virtual VRAM register bank (`hacc_vreg_t`, `HACC_VREG_MAX = 4` default) via Impulse Engine micro-kicks |
| `%a0` | `8-bit` (`R0.a`) | On-chip scalar alpha lane in `R0` (`DESTALPHA` / `INVDESTALPHA`) |
| `%a1` | `8-bit` (`ACC2.a`) | On-chip independent scalar alpha lane in `ACC2` (`dst_acc2` / `src_acc2`) |
| `%o` | `RGBA8888` (`oargb`) | Single-pass offset color: `clamp(tex * argb + o)` before blend |
| `%c` | `min/max RGB888` | Hardware `PVR_COLOR_CLAMP` comparator (`lo > hi` -> step) |
| `%z` | `float32` tile depth | Per-tile Z test + alpha-test (`PT_POLY`) scalar mask |
| `%m` | `1-bit` per pixel | Exclusion/inclusion modifier volume bit (`select(m ? B : A)`) + `PVR_CHEAP_SHADOW` multiplier |
| `%pal[0..3]` | `4 x 256` `ARGB8888` | Hardware scalar/nonlinear LUT banks (`PAL8BPP` divide, sqrt, pow2, ACES) |
| `%fog[0..127]` | `128` floats | Hardware piecewise-linear `mix(pixel, fog_col, lut(Z))` |

Verified Holly 2.42 hardware characteristics (`probes/05_impulse_engine`):
- **Dual scalar alpha (`I1`):** `%a0` (`R0.a`) and `%a1` (`ACC2.a`) are independent 8-bit lanes in silicon (`a0=0x3f`, `a1_dst=0xbf`, `a1_src=0xa8` for `0xe0 * 0xc0 >> 8`, `a0_after=0x3f`). Writing `%a1` leaves `%a0` intact.
- **Virtual register backing (`%r2..%r5`):** `hacc_vreg_alloc()` allocates `RGB565 | NONTWIDDLED` textures with `PVR-021` `h + 2` guard rows (`w * (h + 2) * 2` bytes), `PVR_RENDER_ADDR` / `PVR_RENDER_ADDR_2` formatted with `BIT(24)` set (`((ptr - PVR_RAM_INT_BASE) | (1u << 24))`), and `PVR_RENDER_MODULO = (stride_px * 2) / 8`.
- **Impulse micro-kick latency (`I5`):** Zero-resubmit `PVR_ISP_START` kicks measure `51 us/kick` at `32 x 32` (`2.1 KB`/reg) and `97 us/kick` at `64 x 64` (`8.5 KB`/reg).
- **Zero-resubmit MMIO hot-swaps (`I2`, `I3`, `I4`):** Between `PVR_ISP_START` kicks inside `hacc_impulse_begin()`..`hacc_impulse_end()`, HACC swaps `PVR_RENDER_ADDR`/`_2`, `PVR_COLOR_CLAMP_MIN/MAX`, `PVR_PALETTE_TABLE_BASE` (`PAL8BPP` CRAM banks), and `PVR_CHEAP_SHADOW` (`(enable << 8) | scale_u8`) with zero TA geometry resubmission.

Exact Holly TSP arithmetic:
- Multiply weights normalize `255 -> 256` (`k(x) = x + (x == 255)`).
- Two-term blend shifts each product right by 8 independently before sum:
  `out = clamp255((s * k(sw) + d * k(dw)) >> 8)`.

## 3. Bare-Metal HACC-ASM & Impulse Engine Syntax

HACC supports GLSL-like `.hacc` surface expressions alongside inline bare-metal `hacc_asm(...)` blocks inspired by NVIDIA PTX inline assembly. `hacc_asm` (`include/hacc/core/asm_text.h`) reads the assembly text once, at load time, and builds a `hacc_asm_insn_t` program. The program then runs every frame with `hacc_asm_exec_quad` or `hacc_asm_emit_quad`, so no text is parsed in the frame loop.

```c
hacc_asm_prog_t prog;

if (!hacc_asm("mov.r0    %r0, %1;"
              "fma.r0    %r0, %1, %2, %3;"
              "lut.pal8  %r1, %4, bank0;"
              "mul.r0.r1 %0, %r0, %r1;",
              &prog,
              HACC_ASM_IN_TEX(texA, PVR_TXRFMT_RGB565), HACC_ASM_IN_C(gain),
              HACC_ASM_IN_O(bias), HACC_ASM_IN_TEX(texB, 0))) {
    printf("%lu:%lu: %s
", (unsigned long)prog.err.line,
           (unsigned long)prog.err.col, prog.err.msg);
}

hacc_asm_exec_quad(prog.insn, prog.count, w, h);    /* every frame */
```

How the text binds to C values:

| In the text | Meaning |
| --- | --- |
| `%r0`, `%r1` | The two on-chip accumulation registers |
| `%0` | The program output, which is always `%r0` |
| `%1`, `%2`, ... | The inputs listed after `&prog`, in order |
| `255`, `0xff808080` | A number written in place of a colour or offset input |
| `bank0`..`bank3` | A `PAL8BPP` palette bank |

| Input macro | Binds |
| --- | --- |
| `HACC_ASM_IN_TEX(tex, fmt)` | A texture pointer and its `PVR_TXRFMT_*` format |
| `HACC_ASM_IN_C(argb)` | A constant colour: a source, or the `fma.r0` scale |
| `HACC_ASM_IN_O(oargb)` | The constant offset that `fma.r0` adds |
| `HACC_ASM_IN_VREG(vr)` | The `RGB565` texture behind a virtual register (`hacc_vreg_t`, `%r2..%r5`) |

Each statement is a mnemonic, its operands separated by commas, and a closing `;`. A mnemonic already fixes its registers, so the register operands may be left out all together: `mul.r0 %r0, %2;` and `mul.r0 %2;` build the same instruction. Only `lut.pal8` needs its destination, because the destination picks the register.

`hacc_asm` returns `true` on success. On a mistake it returns `false`, leaves `prog.count` at `0`, and fills `prog.err` with an error code (`HACC_ASM_ERR_*`), the line and column of the bad word (both start at 1), and a message. A program holds at most `HACC_ASM_PROG_MAX` (32) instructions.

6-register Impulse Engine multi-kick pattern (`(R0 * R1) + sat_sub(R2, R3)`):

```c
hacc_impulse_begin(&imp);
hacc_impulse_set_clamp(0x00404040u, 0x00808080u);   /* swap.clamp */
hacc_impulse_kick_rtt(&imp, &vr_r3, &kick_us);      /* kick.vreg %r3 (zero TA resubmit) */
hacc_impulse_end(&imp);

hacc_asm("mov.r0    %r0, %1;"          /* R0 = 200 */
         "mul.r0    %r0, %2;"          /* R0 = (200 * 128) >> 8 */
         "mov.r1    %r1, %3;"          /* R1 = sample(%r2) */
         "inv.r1    %r1;"
         "add.r1    %r1, %4;"          /* R1 = inv(R2) + sample(%r3) */
         "inv.r1    %r1;"              /* R1 = sat_sub(R2, R3) */
         "add.r0.r1 %0, %r0, %r1;",    /* R0 = (R0 * R1) + sat_sub(R2, R3) */
         &prog,
         HACC_ASM_IN_C(200), HACC_ASM_IN_C(128),
         HACC_ASM_IN_VREG(vr_r2), HACC_ASM_IN_VREG(vr_r3));
```

Mnemonics that `hacc_asm` text accepts. `src` is a texture input, a colour input or a number. The operands in square brackets are the register operands a statement may leave out.

| Mnemonic | Semantics | Holly Silicon Path |
| --- | --- | --- |
| `mov.r0 [%r0,] src` | Load `src` into `R0` | `OP_POLY`, `REPLACE` |
| `fma.r0 [%r0,] tex, argb, oargb` | `clamp(tex * argb + oargb)` in 1 layer | `cxt.gen.specular = true` + `oargb` |
| `mul.r0 [%r0,] src` | `R0 = (R0 * k(src)) >> 8` | `ZERO, DESTCOLOR` (`R0`) |
| `add.r0 [%r0,] src` | `R0 = clamp(R0 + src)` | `ONE, ONE` (`R0`) |
| `sub.r0 [%r0,] src` | `R0 = max(R0 - src, 0)` | `INVDEST` + `ADD` + `INVDEST` |
| `inv.r0 [%r0]` | `R0 = 255 - R0` | `INVDESTCOLOR, ZERO` (`R0`) |
| `shl1.r0 [%r0]` | `R0 = clamp(R0 * 2)` | `DESTCOLOR, ONE` (`R0`) |
| `mov.r1 [%r1,] src` | Load `src` into `ACC2` | `ONE, ZERO` (`dst=ACC2`) |
| `mul.r1 [%r1,] src` | `ACC2 = (ACC2 * k(src)) >> 8` | `ZERO, DESTCOLOR` (`dst=ACC2`) |
| `add.r1 [%r1,] src` | `ACC2 = clamp(ACC2 + src)` | `ONE, ONE` (`dst=ACC2`) |
| `inv.r1 [%r1]` | `ACC2 = 255 - ACC2` | `INVDESTCOLOR, ZERO` (`dst=ACC2`) |
| `add.r0.r1 [%0, %r0, %r1]` | `R0 = clamp(R0 + ACC2)` | `ONE, ONE` (`src=ACC2, dst=R0`) |
| `mul.r0.r1 [%0, %r0, %r1]` | `R0 = (R0 * k(ACC2)) >> 8` | `ZERO, DESTCOLOR` (`src=ACC2, dst=R0`) |
| `sub.r0.r1 [%0, %r0, %r1]` | `R0 = max(R0 - ACC2, 0)` | `inv.r0` -> `add.r0.r1` -> `inv.r0` |
| `lut.pal8 dst, tex, bankN` | Load `tex` through palette bank `N` into `dst` (`%r0` or `%r1`) | `PAL8BPP` bank LUT; `mov.r0` or `mov.r1` |
| `div.pal8 [%0, %r0,] tex` | `R0 = R0 * recip_lut[tex]`; the bank comes from the format of `tex` | `PAL8BPP` bank LUT + `ZERO, DESTCOLOR` |

The mnemonics below name operations that are C calls, not instructions in a `hacc_asm_insn_t` program. `hacc_asm` text refuses them with `HACC_ASM_ERR_UNSUPPORTED`; call the function in the right-hand column instead.

| Mnemonic | Semantics | Holly Silicon Path |
| --- | --- | --- |
| `mask.a0 src` | Broadcast `R0.a` as weight | `DESTALPHA` / `INVDESTALPHA` (`R0`) |
| `mask.a1 src` | Broadcast `ACC2.a` as weight | `DESTALPHA` / `INVDESTALPHA` / `SRCALPHA` (`ACC2`) |
| `mat3.yuv tex` | Signed `U/V` (`-128..+127`) 3x3 decode | `PVR_TXRFMT_YUV422` |
| `bump.trig tex, k123q` | `K1 + K2*sin(S) + K3*cos(S)*cos(R-Q)` | `PVR_TXRFMT_BUMP` + `FILTER_NONE` |
| `fog.ramp z` | Smooth 128-entry curve lookup | `PVR_FOG_TABLE` |
| `mip.bias tex, d` | Variable mip-level blur (`d_adjust`) | `PVR_MIPMAP_ENABLE` + `mipmap_bias` |
| `clamp.step lo, hi` | Inverted clamp comparator (`lo > hi`) | `PVR_COLOR_CLAMP_MIN/MAX` |
| `mod.sel A, B` | `m ? B : A` per-pixel mux | `hacc_modvol_sq_rect_pcm` / `_tpcm`, `hacc_modvol_submit_rect` |
| `spill.rtt dst_vr` | Flush scene pass into virtual reg (`%r2..%r5`) | `sh4der_tilecut` + `pvr_scene_begin_rtt` (`h + 2`) |
| `kick.vreg dst_vr` | Re-run last TA scene into `%r2..%r5` (no resubmit) | `hacc_impulse_kick_rtt` (`PVR_ISP_START` + `BIT(24)`) |
| `swap.clamp min, max` | Hot-swap `PVR_COLOR_CLAMP_MIN/MAX` between kicks | `hacc_impulse_set_clamp` |
| `swap.pal bank, tbl` | Hot-swap `PAL8BPP` CRAM LUT bank between kicks | `hacc_lut_upload_bank` (`PVR_PALETTE_TABLE_BASE`) |
| `swap.shadow en, s` | Hot-swap `PVR_CHEAP_SHADOW` multiplier between kicks | `hacc_impulse_set_cheap_shadow` |

## 4. KOSMOS Designer Visual Graph Rules

1. Every `.hacc` file or KOSMOS Designer node graph lowers **at build time** to a flat sequence of `include/hacc/` calls or `hacc_asm_insn_t` packets, with zero runtime parser or bytecode overhead in the game loop.
2. **6-Register Allocation:** The graph compiler assigns the active chain to `%r0`, parallel sub-branches to `%r1` (`ACC2`), independent scalar weights and masks to `%a0`/`%a1`, constant scale-bias to `%o`, hardware `if/else` selects to `%m`, and multi-stage intermediates (clean scene buffer in `%r2`, depth/blur/Sobel/threshold/DoF passes in `%r3..%r5`) to the `hacc_vreg_t` bank.
3. **Material Functions:** `effects/` headers expose fixed pin contracts (matching `tools/hacc_nodes.json`) so artists wire effects visually in KOSMOS Designer just like Unreal Engine 5 Material Functions, while programmers can drop into a `CustomHaccAsm` node anywhere.

## 5. Silicon Boundaries

- **No per-pixel dependent UV lookup:** Holly TSP cannot evaluate `sample(R2, uv + R3.xy)` in a single tap. Screen-space distortion uses a displaced UV quad grid or weighted multi-tap offsets.
- **Private ISP Z-buffer:** Hardware depth is not directly texture-sampleable. Depth-aware effects (DoF, depth outlines, edge-aware fog) render a `PVR_FOG_TABLE` black-to-white depth pass into a virtual register (`%r3`).
- **Virtual register precision:** `%r2..%r5` store `RGB565` (`PVR_FB_CFG_2 = 0x00000001u`, no dither). Keep high-precision single-pass arithmetic on-chip in `%r0`/`%r1` (`RGB888`) whenever possible.
- **Mandatory `PVR-021` guard rows:** Every virtual register allocates `h + 2` rows, and tilecut height must cover `hacc_impulse_tile_rows_pvr021(h) = (h + 2 + 31) >> 5` (e.g., `32 -> 2` tile rows, `64 -> 3` tile rows).
