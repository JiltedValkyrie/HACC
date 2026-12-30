# HACC Architecture Notes (Verified on Holly 2.42)

> Wiki: [`../wiki/README.md`](../wiki/README.md) | License: [`../LICENSE`](../LICENSE) (MIT)

HACC treats the Dreamcast PowerVR2 (CLX2 / Holly) Texture and Shading Processor (TSP) as a two-register SIMD pixel ALU with auxiliary scalar, offset, LUT, matrix, trig, fog, and mip-bias datapaths executing inside internal tile memory at zero SH-4 per-pixel cost.

## 1. Layered Header Architecture (`include/hacc/`)

Code is partitioned into four non-circular layers under `include/hacc/hacc.h`, plus one optional layer that you include yourself (see [HACC_SPEC.md](HACC_SPEC.md)):

- **`core/` (`types.h`, `sq.h`, `asm.h`, `pass.h`)**: Register masks, store-queue (`SQ`) 32-byte packet emitters (including `ksma_sqsend_rec_t` for `oargb`), inline `HACC-ASM` bytecode/VM ops, and tilecut RTT pass guards.
- **`math/` (`blend_alu.h`, `compare.h`, `sample.h`, `lut_pal.h`, `yuv_signed.h`, `trig_bump.h`, `fog_ramp.h`, `mip_blur.h`)**: Atomic Holly ALU operations matching **KOSMOS Designer** graph nodes 1-to-1.
- **`effects/` (`post/` for screen effects, `volume/` for clouds, `material/` for surface toon shading)**: Composable UE5-style Material Functions built purely from `core/` and `math/`.
- **`graph/` (`node_meta.h`, `tools/hacc_nodes.json`)**: Machine-readable node schemas, typed pins, and GPU TSP/VRAM budget metadata for KOSMOS Designer.
- **`hybrid/` (`cel_shade_vtx.h`, `cel_ramp.h`, `cloud_lobe_vtx.h`, `outline_extrude.h`)**: Optional SH-4 helpers that run once for each vertex or draw (toon bands in the vertex colour, the light as a toon ramp coordinate, cloud lobe colour, ink-hull extrusion). Not included by `hacc/hacc.h`, and never needed by the four layers above, which do all per-pixel work on the graphics chip.

## 2. Register Model

- **`R0` (`src`/`dst` accumulation buffer)**: Primary 32-bit RGBA per-pixel tile accumulator inside Holly ISP/TSP (`R0.a` serves as an 8-bit scalar lane via `PVR_BLEND_DESTALPHA` / `PVR_BLEND_INVDESTALPHA`).
- **`ACC2` (secondary accumulation register)**: Activated via KallistiOS `cxt.blend.src_enable` / `cxt.blend.dst_enable` (bits targeting the alternate accumulator instead of `R0`).
- **`oargb` (`cxt.gen.specular = true`)**: Single-layer offset FMA `clamp(tex * argb + oargb)` before blending (`0` extra passes).
- **`PAL8BPP` (`4 x 256` `ARGB8888`)**: Four simultaneous hardware 8-bit LUT banks for per-pixel divide (`A * recip_lut[B]`), `sqrt`, `pow2`, ACES filmic tonemap, and cel stepping.
- Instructions compile to translucent (`PVR_LIST_TR_POLY`) full-screen or tilecut quads submitted via SH-4 store queues.

## 3. Exact Hardware Arithmetic Laws

All integer arithmetic properties below were verified against SH-4 reference models on retail `Holly 2.42` (`probes/01_alu_proof` through `probes/04_alu_extended`):

1. **8-bit Normalization (`k(x)`)**:
   - Multiply factors map `255` to `256`: `k(x) = x + (x == 255)`.
   - Two-term blend shifts each product right by 8 independently before summing:
     `out = clamp255((s * k(src_w) + d * k(dst_w)) >> 8)`.
   - Only a weight is promoted, never a colour: multiplying a value `v` by a full-white colour gives `(v * 255) >> 8`, one step low for every `v` from `1` to `255`. This holds for a texture times a white vertex colour (`PVR_TXRENV_MODULATE`), for a white source colour times a blend weight (the invert layer), and for the copy a doubling adds, so `shl1` gives `v + ((v * 255) >> 8)` (measured by `probes/05_impulse_engine`, where alpha `40` reads back `3f`, `probes/06_shadow_map` and `probes/07_modvol_light`).
   - `ACC2` dot-product `acc2_load(A); acc2_mul(B); mul_r0(C);` yields `(A * k(B)) >> 8 * k(C) >> 8` (`err=0` against SH-4 reference).
2. **Saturating Subtraction (`max(A - B, 0)`)**:
   - Using `INVDESTCOLOR` (`255 - x`) around additive blend:
     `inv(R0) -> add(B) -> inv(R0)` computes `max(R0 - B, 0)` cleanly in 3 layers (`err=0`).
3. **Single-Pass `oargb` FMA & `R0.a` Scalar Lerp**:
   - Submitting 32-byte `SQ` quads with `cxt.gen.specular = true` evaluates `clamp(tex * argb + oargb)` at `err=0`.
   - `DESTALPHA` + `INVDESTALPHA` blends across `R0` and `ACC2`/texture using `R0.a` as an 8-bit scalar weight (`err=0`).
4. **8-bit LUT Divide & Nonlinear Curves (`PAL8BPP` + `PVR_PAL_ARGB8888`)**:
   - Hardware palette lookups evaluate arbitrary nonlinear curves (`sqrt`, `pow2`, `ACES`, `cel4`) and two-layer reciprocal divide `A * lut[B]` (`err=0` across `1024` pixels).
5. **Signed `YUV422` Matrix Decode & Trig Bump**:
   - Direct `PVR_TXRFMT_YUV422 | PVR_TXRFMT_NONTWIDDLED` reads offset-128 chroma (`UYVY`) into Holly's signed 3x3 decode (`Y + 1.371*V`, `Y - 0.698*V - 0.336*U`, `Y + 1.732*U`).
   - `PVR_TXRFMT_BUMP` with `PVR_TXRENV_DECAL` and black base vertex (`0xff000000`) computes `K1 + K2*sin(S) + K3*cos(S)*cos(R - Q)` in a single pass.
6. **Inverted `PVR_COLOR_CLAMP`, Fog Table & Mip-Bias**:
   - When `PVR_COLOR_CLAMP_MIN > PVR_COLOR_CLAMP_MAX` per channel, silicon evaluates `out = (c > hi) ? hi : ((c < lo) ? lo : c)`.
   - `PVR_FOG_TABLE` evaluates custom 128-entry depth curves per pixel inside any pass (`0` extra layers), and `mipmap_bias` selects pre-filtered mip levels cleanly.
7. **32-bit Target & Multi-Kick Re-execution**:
   - Calling `vid_set_mode(DM_640x480, PM_RGB0888)` before `pvr_init()` reserves full 32-bit framebuffer storage for `PVR_FB_CFG_2 = 0x00000006` (`ARGB8888`, `B,G,R,X` byte order) without aliasing VRAM textures.
   - Re-triggering `PVR_ISP_START` with updated `PVR_RENDER_ADDR` / palette swaps re-executes the TSP shader across tiles with zero TA geometry resubmission (`65 us` per `32 x 32` kick).

## 4. HACC-ASM Core Opcodes (`include/hacc/core/asm.h`)

| Opcode / Mnemonic | Register Semantics | Holly Silicon Path |
| --- | --- | --- |
| `HACC_OP_LOAD_TEX` (`mov.r0`) | `R0 = tex` | `OP_POLY`, `REPLACE` |
| `HACC_OP_MUL_TEX` (`mul.r0`) | `R0 = (R0 * k(tex)) >> 8` | `ZERO, DESTCOLOR` (`R0`) |
| `HACC_OP_ADD_TEX` (`add.r0`) | `R0 = clamp(R0 + tex)` | `ONE, ONE` (`R0`) |
| `HACC_OP_SUB_TEX` (`sub.r0`) | `R0 = max(R0 - tex, 0)` | `INVDEST` + `ADD` + `INVDEST` |
| `HACC_OP_FMA_OARGB` (`fma.r0`) | `clamp(tex * argb + oargb)` | `cxt.gen.specular = true` (`oargb`) |
| `HACC_OP_ACC2_LOAD` (`mov.r1`) | `ACC2 = tex` | `ONE, ZERO` (`dst=ACC2`) |
| `HACC_OP_ACC2_MUL` (`mul.r1`) | `ACC2 = (ACC2 * k(tex)) >> 8` | `ZERO, DESTCOLOR` (`dst=ACC2`) |
| `HACC_OP_ACC2_ADD_R0` (`add.r0.r1`) | `R0 = clamp(R0 + ACC2)` | `ONE, ONE` (`src=ACC2, dst=R0`) |
| `HACC_OP_ACC2_MUL_R0` (`mul.r0.r1`) | `R0 = (R0 * k(ACC2)) >> 8` | `ZERO, DESTCOLOR` (`src=ACC2, dst=R0`) |
| `HACC_OP_MASK_ALPHA` (`mask.a0`) | Broadcast `R0.a` weight lerp | `DESTALPHA` / `INVDESTALPHA` |

Full inline PTX-style assembly syntax and KOSMOS Designer node rules live in [HACC_SPEC.md](HACC_SPEC.md).

## 5. Silicon Errata Guardrails

- **PVR-021 (RTT last-32-bytes holdback)**: Allocate and render RTT passes at least 2 scanlines taller (`H + 2`) than sampled UV bounds.
- **PVR-227 (`opb_overflow_count`)**: Set `opb_overflow_count = 3` in `pvr_init_params_t`.
- **Non-twiddled bump maps**: Must use `PVR_FILTER_NONE`; bilinear filtering on non-twiddled bump hangs Holly 2.42.
- **32-bit vs 64-bit VRAM**: Never point 32-bit linear `PVR_RENDER_ADDR` at a 64-bit interleaved `pvr_mem_malloc()` block, and initialize `PM_RGB0888` when using 32-bit display FB readback.
- **Modifier volumes**: Exclusion volumes follow `flag && !inside` on `Holly 2.42`.

## 6. Parallel SH-4 + PVR2 Overlap Pattern

When running multi-pass PVR2 shaders, all earlier RTT passes must call `sh4der_pvrx_wait_idle()` before `sh4der_tilecut_end()`, whereas the final full-screen `640 x 480` present pass uses the un-cut full screen tile table:

1. Kick final `640 x 480` screen pass (`sh4der_pvrx_scene_begin()` -> submit -> `sh4der_pvrx_scene_finish()`).
2. Do **not** wait immediately — run SH-4 physics, kinematics, and 3D projection for frame `N + 1` into a double-buffered RAM vertex array while Holly ISP rasterizes Pass 3 (`~6 ms`).
3. Call `sh4der_pvrx_wait_idle()` before starting frame `N + 1`'s tilecut RTTs.

On `Holly 2.42`, `1.25 ms` of SH-4 animation and projection work overlaps inside the `6.40 ms` display pass (`5.18 ms` GPU margin left over), achieving locked `59.9 FPS` (`60 Hz` NTSC) with 4 render passes per frame.
