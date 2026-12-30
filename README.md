# HACC (Holly ACC2)

HACC is a C header library that makes the **Sega Dreamcast** graphics chip do per-pixel arithmetic, the kind of work a pixel shader does on newer hardware. It comes with demos, hardware test programs and a host test.

The Dreamcast's graphics chip is the PowerVR2 (also called CLX2 or Holly; this page calls it the PVR). It has no programmable shaders. It does have a blender that combines each new polygon layer with what is already in the tile it is drawing, and it has two places to keep that running result: the main accumulation buffer and a second one, which the hardware calls `ACC2`. HACC treats those two buffers as two registers, `%r0` and `%r1`, and each blended layer as one instruction: load, multiply, add, subtract, invert. Stacking layers builds a small program that runs for every pixel, inside the chip, with no per-pixel work on the CPU.

HACC is MIT licensed. See [License and credit](#license-and-credit) for the credit line and the notices of the libraries it uses.

## What is in the repository

| Part | What it is |
| --- | --- |
| Header library ([`include/hacc/`](include/hacc/hacc.h)) | The register operations, ready-made effects (ink outlines, bloom, neon edges, a thermal look, volumetric clouds, cartoon colour bands, lit surface materials), and an on-screen performance display |
| Assembly text ([`include/hacc/core/asm_text.h`](include/hacc/core/asm_text.h)) | `hacc_asm(...)` reads a program written as text, such as `"mul.r0 %r0, %1;"`, once at load time and builds the instruction list that is drawn each frame |
| Demos ([`examples/`](examples/)) | Five Dreamcast programs: a four-mode shader showcase, an anime fight, a flying angel scene with clouds, a 640 x 480 desert scene with bloom, and three objects in bump-mapped surface materials |
| Hardware probes ([`probes/`](probes/)) | Ten Dreamcast programs that draw test patterns, read the picture back and print what the chip really computed |
| Host test ([`tests/test_hacc_asm.c`](tests/test_hacc_asm.c)) | Runs on a PC. It checks the CPU reference model of the chip's arithmetic, the lookup tables, the assembly text parser and the performance display |
| Sample shader files ([`docs/language/examples/`](docs/language/examples/)) | Three `.hacc` files that show a planned shader language. Nothing compiles them yet; the C headers are the code that runs |
| Node catalogue ([`tools/hacc_nodes.json`](tools/hacc_nodes.json)) | 26 node descriptions (inputs, outputs, registers used, layer count) for a visual graph editor, KOSMOS Designer. This repository holds the catalogue and a cost estimator, not a graph compiler |

Besides the two on-chip registers, HACC can keep intermediate pictures in up to four off-screen textures (`%r2` to `%r5`, the virtual registers in [`include/hacc/core/impulse.h`](include/hacc/core/impulse.h)). It also uses these chip features as arithmetic: the offset colour for a multiply-add in one layer, 256-entry palettes as lookup tables (divide, square root, tone curve), YUV textures for a signed 3 x 3 matrix, bump-map textures for a sine and cosine lighting term, the fog table as a 128-entry curve, and mipmap bias as a blur. [`docs/HACC_SPEC.md`](docs/HACC_SPEC.md) lists every operation.

## Quick start

### Run the host test

You need `gcc` and `python3` on your PATH. No Dreamcast tools are needed.

```sh
make test-host
```

This first runs [`tools/check_forbidden_calls.py`](tools/check_forbidden_calls.py), which fails if library, demo or test code calls `memcpy`, `memmove`, `memset`, `pvr_prim` or a `<math.h>` function. It then builds and runs the test, which ends with:

```
test_hacc_asm: ALL 14 SUITES PASS
```

### Build the Dreamcast programs

You need [KallistiOS](https://github.com/KallistiOS/KallistiOS) and its `sh-elf` compiler. On Windows the build runs in the MSYS2 MINGW64 shell. Set up the shell, then fetch the libraries and build:

```sh
source /path/to/KallistiOS/environ.sh
export KOS_CC_BASE=/path/to/toolchains/dc/sh-elf
export PATH=/mingw64/bin:$KOS_CC_BASE/bin:$PATH

make deps
make demo fight heavenly probes
```

`make deps` runs [`tools/fetch_deps.sh`](tools/fetch_deps.sh). It fetches SH4DER-PVR at commit `a2059d3` into `third_party/`, together with the KOSMOS Maths (`e119f73`) and SH4ZAM (`60eda9e`) commits that SH4DER-PVR pins, and builds them. To use a checkout you already have and have built, skip `make deps` and pass its folder:

```sh
make demo fight heavenly probes SH4DER_PVR_DIR=/path/to/sh4der-pvr
```

Every program is written to `build/`:

| Make target | File in `build/` | Source |
| --- | --- | --- |
| `demo` | `hacc_demo_60fps.elf` | [`examples/shader_demo_60fps/`](examples/shader_demo_60fps/main.c) |
| `fight` | `hacc_anime_fight_60fps.elf` | [`examples/anime_fight_60fps/`](examples/anime_fight_60fps/main.c) |
| `heavenly` | `hacc_heavenly_warrior_60fps.elf` | [`examples/heavenly_warrior_60fps/`](examples/heavenly_warrior_60fps/main.c) |
| `tatooine` | `hacc_tatooine_640.elf` | [`examples/tatooine_bloom_640/`](examples/tatooine_bloom_640/main.c) |
| `pbr` | `hacc_pbr_materials.elf` | [`examples/pbr_materials/`](examples/pbr_materials/main.c) |
| `probes` | `probe01_alu_proof.elf`, `probe02_shader_doors.elf`, `probe03_shader_vm.elf`, `probe04_alu_extended.elf`, `probe05_impulse_engine.elf`, `probe06_shadow_map.elf`, `probe07_modvol_light.elf`, `probe08_parallax_shells.elf`, `probe09_bump_layers.elf`, `probe10_ppv_palette.elf` | [`probes/`](probes/) |

Plain `make` (the `all` target) builds all 15 files. The desert scene (`tatooine`) needs more than the others:

- Its models and textures are not part of this repository (see [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)). They must be in `third_party/assets/3d/tatooine`.
- [`tools/bake_tatooine.py`](tools/bake_tatooine.py) turns them into `build/tatooine_baked.h`. The script needs Python with `numpy`, `Pillow` and `pyfqmr`. Make runs it with `python3`; pass `PYTHON=...` to use another interpreter.

Without those, build the other eight with `make demo fight heavenly probes` as shown above.

The Makefile also has `demo-shot`, `fight-shot`, `heavenly-shot` and `tatooine-shot`. They build versions of the demos that save screenshots to the PC and quit. [Setup](wiki/setup.md) explains how to send a program to a console.

## Writing a pixel program as text

`hacc_asm` takes the program text, a program to fill, and the inputs the text refers to as `%1`, `%2` and so on. Call it once at load time, then draw the program every frame.

```c
#include "hacc/hacc.h"

hacc_asm_prog_t prog;

if (!hacc_asm("mov.r0    %r0, %1;"          /* r0 = texture A               */
              "fma.r0    %r0, %1, %2, %3;"  /* r0 = A * gain + bias         */
              "lut.pal8  %r1, %4, bank0;"   /* r1 = texture B through a LUT */
              "mul.r0.r1 %0, %r0, %r1;",    /* output = r0 * r1             */
              &prog,
              HACC_ASM_IN_TEX(texA, PVR_TXRFMT_RGB565), HACC_ASM_IN_C(gain),
              HACC_ASM_IN_O(bias), HACC_ASM_IN_TEX(texB, 0))) {
    printf("%lu:%lu: %s\n", (unsigned long)prog.err.line,
           (unsigned long)prog.err.col, prog.err.msg);
}

hacc_asm_exec_quad(prog.insn, prog.count, w, h);    /* every frame */
```

If the text has a mistake, `hacc_asm` returns `false` and `prog.err` holds the line, the column and a message. The mnemonics and the input macros are listed in [`docs/HACC_SPEC.md`](docs/HACC_SPEC.md), section 3.

## How the code is laid out

[`include/hacc/hacc.h`](include/hacc/hacc.h) includes every layer in this table except `hybrid/`.

| Folder | Holds |
| --- | --- |
| [`include/hacc/core/`](include/hacc/core/types.h) | [`types.h`](include/hacc/core/types.h) (colours and register masks), [`sq.h`](include/hacc/core/sq.h) (sends rectangles to the chip through the SH-4 store queues, its fast path for 32-byte writes), [`asm.h`](include/hacc/core/asm.h) (the instruction list, a CPU reference for it and the code that draws it), [`asm_text.h`](include/hacc/core/asm_text.h) (the text parser), [`pass.h`](include/hacc/core/pass.h) (starts and ends a render to a texture), [`impulse.h`](include/hacc/core/impulse.h) (the virtual registers `%r2` to `%r5`) |
| [`include/hacc/math/`](include/hacc/math/blend_alu.h) | One header for each kind of operation: [`blend_alu.h`](include/hacc/math/blend_alu.h), [`compare.h`](include/hacc/math/compare.h), [`sample.h`](include/hacc/math/sample.h), [`lut_pal.h`](include/hacc/math/lut_pal.h), [`yuv_signed.h`](include/hacc/math/yuv_signed.h), [`trig_bump.h`](include/hacc/math/trig_bump.h), [`fog_ramp.h`](include/hacc/math/fog_ramp.h), [`mip_blur.h`](include/hacc/math/mip_blur.h) |
| [`include/hacc/effects/`](include/hacc/effects/) | Ready-made effects in three groups. `post/` works on a finished picture: [`cel_ink.h`](include/hacc/effects/post/cel_ink.h), [`bloom.h`](include/hacc/effects/post/bloom.h), [`neon_edge.h`](include/hacc/effects/post/neon_edge.h), [`thermal.h`](include/hacc/effects/post/thermal.h). `volume/` is the clouds: [`vol_cloud.h`](include/hacc/effects/volume/vol_cloud.h). `material/` is the cartoon look: [`cel_shade.h`](include/hacc/effects/material/cel_shade.h), [`cel_outline.h`](include/hacc/effects/material/cel_outline.h) |
| [`include/hacc/graph/`](include/hacc/graph/node_meta.h) | [`node_meta.h`](include/hacc/graph/node_meta.h): node and pin descriptions, and an estimate of layers and GPU time for a list of nodes |
| [`include/hacc/ui/`](include/hacc/ui/perf_hud.h) | [`perf_hud.h`](include/hacc/ui/perf_hud.h): the performance display every demo draws in the top-left corner (CPU and GPU time, memory, frame rate, two graphs), with its font in [`saira_bold_20.h`](include/hacc/ui/saira_bold_20.h) |
| [`include/hacc/hybrid/`](include/hacc/hybrid/) | Optional helpers that run on the SH-4 CPU once for each vertex or triangle: [`cel_shade_vtx.h`](include/hacc/hybrid/cel_shade_vtx.h), [`cel_ramp.h`](include/hacc/hybrid/cel_ramp.h) (toon ramp looked up by the light at every pixel), [`cloud_lobe_vtx.h`](include/hacc/hybrid/cloud_lobe_vtx.h), [`outline_extrude.h`](include/hacc/hybrid/outline_extrude.h) and [`bump_light_word.h`](include/hacc/hybrid/bump_light_word.h), which works out the light value of a bump-mapped triangle. `hacc.h` does not include them; include the one you need |

Outside `include/`:

| Path | Holds |
| --- | --- |
| [`examples/`](examples/) | The five demos |
| [`probes/`](probes/) | The ten hardware probes, `01_alu_proof` to `10_ppv_palette` |
| [`tests/test_hacc_asm.c`](tests/test_hacc_asm.c) | The host test |
| [`tools/`](tools/) | [`check_forbidden_calls.py`](tools/check_forbidden_calls.py), [`fetch_deps.sh`](tools/fetch_deps.sh), [`hacc_nodes.json`](tools/hacc_nodes.json), and the bakers for the font ([`bake_saira_font.py`](tools/bake_saira_font.py)) the desert scene ([`bake_tatooine.py`](tools/bake_tatooine.py)) and the surface materials ([`bake_pbr.py`](tools/bake_pbr.py)) |
| [`docs/HACC_SPEC.md`](docs/HACC_SPEC.md), [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) | The registers, every operation and its exact arithmetic, and the chip limits the code works around |
| [`docs/language/examples/`](docs/language/examples/) | The sample `.hacc` files: [`cel_ink.hacc`](docs/language/examples/post/cel_ink.hacc), [`vol_cloud.hacc`](docs/language/examples/volume/vol_cloud.hacc), [`custom_inline_asm.hacc`](docs/language/examples/asm/custom_inline_asm.hacc) |
| [`docs/research/`](docs/research/README.md) | Design studies: which further effects could run on the chip, and reviews of the cel shading and of demo speed |

## Wiki

| Page | Covers |
| --- | --- |
| [Wiki home](wiki/README.md) | Index of the pages below, and a map for AI tools ([`wiki/llms.txt`](wiki/llms.txt)) |
| [Setup](wiki/setup.md) | Host test, fetching the libraries, building, and sending a program to a console |
| [Documentation](wiki/documentation.md) | The header layers, the optional `hybrid/` layer, `hacc_asm`, the sample `.hacc` files and the node catalogue |
| [Recommended settings](wiki/recommended-settings.md) | Texture sizes for off-screen passes, the chip limits to stay inside, and running SH-4 work while the chip draws |
| [Surface materials](wiki/pbr-materials.md) | Giving a mesh a lit material: baking the textures, building a material, setting the light and drawing it |
| [Twin Sun bloom guide](wiki/twin-sun-bloom-guide.md) | Settings and pitfalls for the 640 x 480 desert scene with bloom |
| [Benchmarks](wiki/benchmarks.md) | Timings and frame rates measured on a console |
| [Screenshots](wiki/screenshots.md) | Pictures captured from a console |
| [License and credit](wiki/license-and-credit.md) | The MIT licence, the credit line and the terms of the libraries HACC uses |

## Measured on a console

The figures in this section were measured on a retail Dreamcast (chip revision Holly 2.42). The anime fight, the shader showcase and the surface materials figures each come from one run. [Benchmarks](wiki/benchmarks.md) has more figures.

Terms used below: an **RTT pass** renders to a texture, not to the screen. **GPU time** is how long the chip took to draw a pass. **TA errors** are faults reported by the chip's tile accelerator, the part that receives polygons; all six counters were zero in the anime fight and probe 04 runs.

### Anime fight: 20 seconds at 60 frames a second

[`examples/anime_fight_60fps/main.c`](examples/anime_fight_60fps/main.c) draws each frame in four passes. While the chip draws the last pass, the SH-4 works out the next frame, so that work costs no frame time.

| Pass | Size | What it draws | GPU time |
| --- | --- | --- | --- |
| 0 | 96 x 64 RTT | Cloud layer: two octaves of noise lit from the sun's direction, with the cloud shadowing itself (Beer-Lambert), using `ACC2` | `1.56 ms` (`0.05 ms` CPU) |
| 1 | 192 x 144 RTT | The fight: jointed 3D fighters in three cartoon light bands, depth-tested clouds, aura flames, sparks and shockwaves | `1.64 ms` |
| 2 | 192 x 144 RTT | Black ink outlines from a three-tap edge detect in `ACC2`, bright-pass bloom, and a two-frame negative flash on impact | `5.95 ms` |
| 3 | 640 x 480 screen | One quad that scales the picture up, plus the on-screen text | `6.25 ms` |

| Measurement | Value |
| --- | --- |
| Total GPU time, four passes | `15.40 ms` (`15400 us`) |
| SH-4 time to simulate the next frame, all inside pass 3 | `1.25 ms` (`5.02 ms` of pass 3 left over) |
| SH-4 time to submit all polygons | `0.37 ms` |
| 20 second run (`1200` frames) | `59.9 FPS` (`20,018 ms`; NTSC video is `59.94 Hz`) |

| `ACT 1: POWER UP & CLASH` | `ACT 2: VOLUMETRIC CLOUD FIGHT` |
| :---: | :---: |
| ![Act 1, power up and clash](docs/media/hacc-fight-clash.png) | ![Act 2, volumetric cloud fight](docs/media/hacc-fight-clouds.png) |

| `ACT 4: MEGA FACE PUNCH!` | `ACT 5: CLOUD-SMASH FINISH` |
| :---: | :---: |
| ![Act 4, mega face punch](docs/media/hacc-fight-punch.png) | ![Act 5, cloud-smash finish](docs/media/hacc-fight-knockback.png) |

### Shader showcase: four modes

[`examples/shader_demo_60fps/main.c`](examples/shader_demo_60fps/main.c) renders a 3D scene to a 224 x 168 texture, runs one effect over it, and scales the result to 640 x 480. Each mode ran for 300 frames.

| Mode | SH-4 CPU, total | SH-4 CPU, effect pass only | GPU, total | Frame rate over 300 frames |
| --- | --- | --- | --- | --- |
| `1/4` Raw 3D scene | `0.73 ms` | `0.000 ms` | `6.82 ms` | `60.0 FPS` (`4,994 ms`) |
| `2/4` Neon edges | `0.77 ms` | `0.037 ms` | `12.45 ms` | `60.0 FPS` (`4,995 ms`) |
| `3/4` Comic ink | `0.77 ms` | `0.039 ms` | `13.27 ms` | `60.0 FPS` (`4,998 ms`) |
| `4/4` Thermal and bloom | `0.77 ms` | `0.033 ms` | `10.10 ms` | `60.0 FPS` (`4,999 ms`) |

| `1/4 RAW 3D SCENE` | `2/4 PVR2 NEON GLOW` (`ACC2`) |
| :---: | :---: |
| ![Raw 3D scene](docs/media/raw-60.png) | ![Neon glow](docs/media/neon-60.png) |

| `3/4 PVR2 COMIC CEL` (`ACC2 * R0`) | `4/4 PVR2 THERMAL+BLOOM` (colour clamp and `ACC2`) |
| :---: | :---: |
| ![Comic cel](docs/media/comic-60.png) | ![Thermal and bloom](docs/media/thermal-60.png) |

### Surface materials: brick, stone, ground, wood and paint

[`examples/pbr_materials/main.c`](examples/pbr_materials/main.c) draws a cube, a sphere and a rounded crate at 640 x 480, each in one of five materials. A material is a list of layers drawn over the object's own triangles, and its bumps are lit for each pixel by the chip's bump mapping. The demo shows five sets of three materials; the figures are from one run of its screenshot build. [Surface Materials](wiki/pbr-materials.md) explains how to use the materials in a program.

| Measurement | Value |
| --- | --- |
| GPU time for a frame, lowest and highest of the five sets | `5.82 ms` to `7.12 ms` |
| SH-4 time for a frame | `1.26 ms` to `1.41 ms` |
| Of that, working out the light value of every triangle (`936` a frame) | `0.86 ms` |
| Video memory held by the five materials at 128 x 128 | `336,000` bytes |

| `SET 1/5 BRICK STONE GROUND` | `SET 3/5 GROUND WOOD PAINT` |
| :---: | :---: |
| ![Brick cube, stone sphere, ground crate](docs/media/hacc-pbr-brick-stone-ground.png) | ![Ground cube, wooden sphere, painted crate](docs/media/hacc-pbr-ground-wood-paint.png) |

### Probe 04: eight arithmetic checks

[`probes/04_alu_extended/main.c`](probes/04_alu_extended/main.c) draws each operation on a small test tile, reads it back and compares it with the expected values. `err=0` means every pixel matched. The run reported no TA errors and returned to the loader.

| Check | What the chip is asked to do | Result printed |
| --- | --- | --- |
| `E1 PAL_DIV` | Divide: a palette holding reciprocals, then a multiply (2 layers) | `err=0` over `1024` px (`a=100, b=93 -> 68`) |
| `E2 PAL_4BANK` | Four 256-entry palettes in use at once (square root, square, ACES tone curve, four cartoon bands) | `err=0` over `1024` px (`samples=183,86,160,170`) |
| `E3 OARGB_FMA` | `clamp(tex * argb + oargb)` in one layer | `err=0` over `1024` px (`px0_r=64`, `px31_r=191`) |
| `E4 ALPHA_LANE` | Blend two values by the alpha stored in `R0` (`DESTALPHA` and `INVDESTALPHA`) | `err=0` (`r@x0=136`, `r@x16=198`, `r@x31=255`) |
| `E5 YUV_SIGNED` | 3 x 3 matrix with signed inputs (`-128..+127`) through a `YUV422` texture | Offset-128 `UYVY` exact (`808080`, `07dc00`) |
| `E6 BUMP_LIGHT` | `K1 + K2*sin(S) + K3*cos(S)*cos(R - Q)` through a bump-map texture, unfiltered | `x=0,8,16,24,31 -> 48 164 48 0 27` |
| `E7 FOG_RAMP` | A 128-entry curve through the fog table | `z=near..far R -> 233 79 14 0` |
| `E8 MIP_BIAS` | Pick a sharper or blurrier mipmap level with the mipmap bias (`0.25` against `3.75`) | `sharp=0000ff`, `blur=ff0000` |

## License and credit

HACC is released under the MIT License ([`LICENSE`](LICENSE)). You may use, copy, modify and sell it, in whole or in part, as long as you keep the licence notice.

Please add this line to your project's credits:

> HACC Shader Language by Jilted Valkyrie, 2027. MIT License.

### Dependency Notices ([`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md))

- **[SH4DER-PVR](https://github.com/JiltedValkyrie/SH4DER-PVR)**: Copyright (c) 2026 Jilted Valkyrie (**NOT MIT**; governed by its own `LICENSE`; may not be sold standalone as shading/effect source, library, plugin, or package).
- **[KOSMOS Maths (`kosmaths`)](https://github.com/JiltedValkyrie/kosmaths)**: MIT License, Copyright (c) 2026 Jilted Valkyrie (a separate bridge repository to SH4ZAM; not owned by, maintained by, endorsed by, or affiliated with Falco Girgis or the SH4ZAM project).
- **[SH4ZAM](https://github.com/gyrovorbis/sh4zam)**: MIT License, Copyright (c) 2025, 2026 Falco Girgis and SH4ZAM Contributors.
- **[KallistiOS](https://github.com/KallistiOS/KallistiOS)**: Linked Dreamcast SDK under its own license.
