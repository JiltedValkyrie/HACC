# HACC (Holly ACC2)

Custom 2-register pixel shader language, inline bare-metal `HACC-ASM`, UE5-style node-graph compiler target for **KOSMOS Designer**, reusable shader library, and real-hardware verification suite for the **Sega Dreamcast PowerVR2 (CLX2 / Holly)** GPU.

HACC turns Holly's pixel blender into a programmable 2-register ALU (`R0` + `ACC2`) with scalar alpha lanes (`R0.a`/`ACC2.a`), single-layer `oargb` FMA, `PAL8BPP` LUT banks, signed `YUV422` matrix decode, trig bump lighting, 128-entry fog ramps, and mip-bias blur — all executing directly inside GPU tile memory at **locked 60 FPS** with **parallel SH-4 + PVR2 execution**.

## 20-Second Locked 60 FPS Anime Fight (`SH-4` + `PVR2` Parallel Overlap)

Measured on retail Dreamcast hardware (`Holly 2.42`, `ta_errs = 0 0 0 0 0 0`, [examples/anime_fight_60fps/main.c](examples/anime_fight_60fps/main.c)):
- **Pass 0 (`96 x 64` Volumetric Cloud Shader RTT)**: Sun-marched 2-octave FBM noise + Beer-Lambert self-shadowing (`ACC2`) in `1.56 ms` GPU (`0.05 ms` CPU).
- **Pass 1 (`192 x 144` 3D Cel-Shaded Arena)**: Articulated 3D fighters, 3-band anime cel lighting, depth-tested mid-air volumetric clouds, aura flames, sparks, shockwaves (`1.66 ms` GPU).
- **Pass 2 (`192 x 144` Cel-Ink + Aura Bloom RTT)**: 2-tap diagonal edge-extract black anime ink outlines (`ACC2`) + bright-pass bloom + 2-frame impact negative flash (`5.90 ms` GPU).
- **Pass 3 (`640 x 480` Present) // SH-4 Parallel Overlap**: Single opaque quad upscale + bold BIOS-font HUD (`6.17 ms` GPU) — while Holly rasterizes Pass 3, SH-4 simulates the next frame's kinematics & 3D projection (`1.57 ms` SH-4 compute **100% hidden inside PVR2 Pass 3**).

| Metric | Measured (`Holly 2.42` Console) |
| --- | --- |
| Total PVR2 GPU (`Cloud + Scene + Cel-Ink + Present`) | `15.29 ms` (`1557 + 1664 + 5901 + 6169 us`) |
| SH-4 Parallel Sim (`100%` overlapped in Pass 3) | `1.57 ms` (`4.63 ms` GPU margin left after sim) |
| SH-4 TA Submit Total | `0.49 ms` |
| Live 20s Run (`1200` frames) | `59.9 FPS` (`20,013 ms`, NTSC `59.94 Hz` lock) |

| Act 1: Power Up & Clash | Act 2: Volumetric Cloud Dogfight |
| :---: | :---: |
| ![Act 1 Clash](docs/media/hacc-fight-clash.png) | ![Act 2 Volumetric Cloud Fight](docs/media/hacc-fight-clouds.png) |

| Act 4: Mega Face Punch (`ACC2` Bloom + Cel-Ink) | Act 5: Cloud-Smash Knockback |
| :---: | :---: |
| ![Act 4 Mega Face Punch](docs/media/hacc-fight-punch.png) | ![Act 5 Cloud-Smash Finish](docs/media/hacc-fight-knockback.png) |

## Multi-Shader Benchmark (`Holly 2.42`, `224 x 168` RTT -> `640 x 480`)

| Mode (`640 x 480` output) | SH-4 CPU Total | SH-4 Shader Pass Only | PVR2 GPU Total | Live Console FPS (`300` frames) |
| --- | --- | --- | --- | --- |
| `1/4 RAW 3D SCENE` | `0.91 ms` | `0.000 ms` | `6.60 ms` | `60.1 FPS` (`4,989 ms`) |
| `2/4 PVR2 NEON EDGE` | `0.79 ms` | `0.035 ms` | `11.40 ms` | `60.0 FPS` (`4,998 ms`) |
| `3/4 PVR2 COMIC INK` | `0.79 ms` | `0.037 ms` | `12.24 ms` | `60.0 FPS` (`4,998 ms`) |
| `4/4 PVR2 THERMAL + BLOOM` | `0.79 ms` | `0.032 ms` | `9.87 ms` | `60.0 FPS` (`4,999 ms`) |

| Raw 3D Scene (60 FPS) | PVR2 Neon Edge Shader (`ACC2`, 60 FPS) |
| :---: | :---: |
| ![Raw 3D Scene 60 FPS](docs/media/raw-60.png) | ![PVR2 Neon Edge 60 FPS](docs/media/neon-60.png) |

| PVR2 Comic Ink Shader (`ACC2 * R0`, 60 FPS) | PVR2 Thermal + Bloom (`COLOR_CLAMP + R1`, 60 FPS) |
| :---: | :---: |
| ![PVR2 Comic Ink 60 FPS](docs/media/comic-60.png) | ![PVR2 Thermal Bloom 60 FPS](docs/media/thermal-60.png) |

## Extended Holly ALU Verification (`probes/04_alu_extended/main.c`)

Verified on retail `Holly 2.42` (`ta_errs = 0 0 0 0 0 0`, clean exit):

| Probe | Hardware Mechanism | Verified Output (`Holly 2.42`) |
| --- | --- | --- |
| `E1 PAL_DIV` | `PAL8BPP` reciprocal bank + `mul` (2 layers) | `err=0` over `1024` px (`a=100, b=93 -> 68`) |
| `E2 PAL_4BANK` | 4 simultaneous `256`-entry `ARGB8888` LUT banks (`sqrt`, `pow2`, `ACES`, `cel4`) | `err=0` over `1024` px (`samples=183,86,160,170`) |
| `E3 OARGB_FMA` | Single-layer `clamp(tex * argb + oargb)` via 32B `SQ` | `err=0` over `1024` px (`px0_r=64`, `px31_r=191`) |
| `E4 ALPHA_LANE` | `R0.a` scalar mask driving `DESTALPHA` + `INVDESTALPHA` lerp | `err=0` (`r@x0=136`, `r@x16=198`, `r@x31=255`) |
| `E5 YUV_SIGNED` | `PVR_TXRFMT_YUV422` signed `U/V` (`-128..+127`) 3x3 matrix decode | Offset-128 `UYVY` exact (`808080`, `07dc00`) |
| `E6 BUMP_LIGHT` | `K1 + K2*sin(S) + K3*cos(S)*cos(R - Q)` (`FILTER_NONE`) | `x=0,8,16,24,31 -> 48 164 48 0 27` |
| `E7 FOG_RAMP` | 128-entry hardware piecewise fog LUT (`PVR_FOG_TABLE`) | `z=near..far R -> 233 79 14 0` |
| `E8 MIP_BIAS` | Pre-blurred mip chain + `mipmap_bias` (`0.25` vs `3.75`) | `sharp=0000ff`, `blur=ff0000` |

## Shader Language, Inline HACC-ASM & KOSMOS Designer Nodes

HACC separates bare-metal GPU primitives, composable Material Functions, and node-graph metadata cleanly across four layers (`include/hacc/hacc.h`):

- **Visual Graph & Material Functions (`tools/hacc_nodes.json`, `include/hacc/graph/node_meta.h`)**: 26-node UE5-style catalog for **KOSMOS Designer** covering `core` IO, `math` ALU nodes, `effects` Material Functions (`CelInk`, `VolumetricCloud`, `BrightPassBloom`, `NeonEdge`, `ThermalRemap`), and `CustomHaccAsm` inline assembly nodes with pin types, register allocations, layer counts, and RTT spill tracking.
- **GLSL-Style `.hacc` + Inline `hacc_asm(...)` (`docs/language/examples/`, `include/hacc/core/asm_text.h`)**: Sample surface-expression `.hacc` sources (`cel_ink.hacc`, `vol_cloud.hacc`, `custom_inline_asm.hacc`), and in C the CUDA PTX-style `hacc_asm(text, &prog, inputs...)`, which reads assembly text once at load time and builds a `hacc_asm_insn_t` program for Holly TSP / `SQ` packets, so no text is parsed in the frame loop.

## Repository Layout

- [`include/hacc/hacc.h`](include/hacc/hacc.h): Umbrella header that pulls in all modules.
- [`include/hacc/core/`](include/hacc/core/types.h): [`types.h`](include/hacc/core/types.h), [`sq.h`](include/hacc/core/sq.h), [`asm.h`](include/hacc/core/asm.h), [`pass.h`](include/hacc/core/pass.h) — register file, 32-byte `SQ` emitters, HACC-ASM opcodes & interpreter, RTT tilecut pass guards.
- [`include/hacc/math/`](include/hacc/math/blend_alu.h): [`blend_alu.h`](include/hacc/math/blend_alu.h), [`compare.h`](include/hacc/math/compare.h), [`sample.h`](include/hacc/math/sample.h), [`lut_pal.h`](include/hacc/math/lut_pal.h), [`yuv_signed.h`](include/hacc/math/yuv_signed.h), [`trig_bump.h`](include/hacc/math/trig_bump.h), [`fog_ramp.h`](include/hacc/math/fog_ramp.h), [`mip_blur.h`](include/hacc/math/mip_blur.h).
- [`include/hacc/effects/`](include/hacc/effects/): `post/` (cel_ink, bloom_wide, neon_edge, thermal), `volume/` (vol_cloud), `material/` (cel_shade, cel_outline).
- [`include/hacc/graph/node_meta.h`](include/hacc/graph/node_meta.h) & [`tools/hacc_nodes.json`](tools/hacc_nodes.json): KOSMOS Designer node schemas and TSP budget metadata.
- [`include/hacc/effects/`](include/hacc/effects/) is the C code that runs. [`docs/language/examples/`](docs/language/examples/) holds sample `.hacc` files written in the shader language; nothing compiles them yet: [`cel_ink.hacc`](docs/language/examples/post/cel_ink.hacc), [`vol_cloud.hacc`](docs/language/examples/volume/vol_cloud.hacc), [`custom_inline_asm.hacc`](docs/language/examples/asm/custom_inline_asm.hacc).
- [`examples/anime_fight_60fps/main.c`](examples/anime_fight_60fps/main.c) & [`examples/shader_demo_60fps/main.c`](examples/shader_demo_60fps/main.c): Locked 60 FPS Dreamcast demos.
- [`probes/`](probes/04_alu_extended/main.c): Retail hardware probes `01_alu_proof`, `02_shader_doors`, `03_shader_vm`, `04_alu_extended`.
- [`tests/test_hacc_asm.c`](tests/test_hacc_asm.c): Portable host reference & HACC-ASM test suite.
- [`docs/HACC_SPEC.md`](docs/HACC_SPEC.md) & [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md): Language specification, ISA semantics, arithmetic laws, and silicon errata guardrails.

## Documentation & Wiki

| Page | Covers |
| --- | --- |
| [Wiki Home](wiki/README.md) | Main index and AI tool map ([`wiki/llms.txt`](wiki/llms.txt)) |
| [Setup](wiki/setup.md) | Host tests (`make test-host`), pinned demo deps (`make deps`), `dc-tool-ip` usage |
| [Screenshots](wiki/screenshots.md) | Retail Dreamcast (`Holly 2.42`) frame captures across modes and anime fight acts |
| [Documentation](wiki/documentation.md) | 4-layer headers (`include/hacc/`), inline `hacc_asm(...)`, KOSMOS Designer nodes |
| [Recommended Settings](wiki/recommended-settings.md) | Proven RTT targets, `PVR-021`/`PVR-227` guardrails, SH-4 + PVR2 overlap, `kosmaths` pairing |
| [Benchmarks](wiki/benchmarks.md) | Measured `Holly 2.42` console timings, 60 FPS lock runs, `E1..E8` ALU checks |
| [License & Credit](wiki/license-and-credit.md) | Whole-repository rule, no single-file use, attribution text, dependency terms |

## Building & Testing

Run portable host unit tests with zero external dependencies (requires `gcc` or `clang`):

```sh
make test-host
```

Build all Dreamcast demos and hardware probes (requires [KallistiOS](https://github.com/KallistiOS/KallistiOS) `environ.sh` sourced). Fetch the pinned `SH4DER-PVR` (`a2059d3`), `kosmaths` (`e119f73`), and `sh4zam` (`60eda9e`) build dependencies on demand with `make deps`:

```sh
make deps
make
```

To point at an existing local checkout instead of fetching into `third_party/`:

```sh
make SH4DER_PVR_DIR=/path/to/sh4der-pvr
```

Targeted builds (`make demo`, `make fight`, `make probes`) output ELFs into `build/`:
- `hacc_demo_60fps.elf`
- `hacc_anime_fight_60fps.elf`
- `probe01_alu_proof.elf`
- `probe02_shader_doors.elf`
- `probe03_shader_vm.elf`
- `probe04_alu_extended.elf`

## License, Usage & Protections

HACC (Holly ACC2) is Copyright (c) 2026 Jilted Valkyrie ([GitHub](https://github.com/JiltedValkyrie)). **HACC is NOT MIT.** Its terms are governed by [`LICENSE`](LICENSE) and [`AGENTS.md`](AGENTS.md) ("Read first").

- **Whole repository only (humans & AI agents):** Never copy, extract, lift, port, translate, paraphrase, or use any single file, header, routine, `.hacc` shader, inline ASM snippet, or node definition out of HACC on its own. Any project incorporating HACC must redistribute or pin/fetch the **complete HACC repository** intact with `LICENSE`, `AGENTS.md`, `THIRD_PARTY_NOTICES.md`, and all per-file headers preserved.
- **No standalone resale:** The original implementation, or substantially similar derivatives, may not be sold as standalone shader language, shading, or effect source code, libraries, plugins, or software packages. Larger commercial products (games, engines, applications) incorporating the complete HACC repository are expressly permitted.
- **Mandatory credit line** (add to your project's credits, acknowledgments, or third-party notices section):

> HACC (Holly ACC2), Copyright (c) 2026 Jilted Valkyrie, under the terms of its LICENSE file (not MIT; complete-repository distribution, not sold standalone).

### Dependency Notices ([`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md))

- **[SH4DER-PVR](https://github.com/JiltedValkyrie/SH4DER-PVR)**: Copyright (c) 2026 Jilted Valkyrie (**NOT MIT**; governed by its own `LICENSE`; may not be sold standalone as shading/effect source, library, plugin, or package).
- **[KOSMOS Maths (`kosmaths`)](https://github.com/JiltedValkyrie/kosmaths)**: MIT License, Copyright (c) 2026 Jilted Valkyrie (a separate bridge repository to SH4ZAM; not owned by, maintained by, endorsed by, or affiliated with Falco Girgis or the SH4ZAM project).
- **[SH4ZAM](https://github.com/gyrovorbis/sh4zam)**: MIT License, Copyright (c) 2025, 2026 Falco Girgis and SH4ZAM Contributors.
- **[KallistiOS](https://github.com/KallistiOS/KallistiOS)**: Linked Dreamcast SDK under its own license.
