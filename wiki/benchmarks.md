# Benchmarks (`Holly 2.42` Retail Console)

This page records what HACC's demos and hardware probes measured on a retail Sega Dreamcast. It is for anyone who wants to know what the PowerVR2 graphics chip (revision `Holly 2.42`) and the SH-4 processor spent on each effect, or who wants to repeat a run and compare.

Every number on this page was measured directly on retail Sega Dreamcast hardware (`Holly 2.42`). Emulator timings are never used.

## Which build the figures come from

| Sections | Recorded in commit | State today |
| --- | --- | --- |
| 1 to 4 | `9bce48a` | See the table below |
| 5 | `ca82ae1` | See the table below |

The programs have changed since those commits, and nothing on this page has been measured again. Treat a row marked "re-measure" as the figure for the old build, not for the code in the repository now.

| Program | What changed since the figures were taken | Figures |
| --- | --- | --- |
| Anime fight (section 1) | Box faces and rings are sent as 4-vertex strips, clouds use one polygon header per layer, and the maths goes through SH4ZAM | Re-measure every timing row |
| Shader demo (section 2) | The floor and sphere use tables built at load time, and the scene header stores strips six triangles at a time | Re-measure every timing row |
| Probe 04 (section 3) | Tidy only. The probe's own source compiles to the same machine code; the headers it includes were tidied and their tables compared equal on a PC | Not run again on a console |
| Probes 01 and 02 (section 4) | Tidy only. Both compile to the same machine code as before | Still the same programs |
| Twin Sun bloom (section 5) | Sand, shadows and mist are projected through the transform matrix, the sand and ridge headers store strips six triangles at a time, and the demo uses the current SH4DER-PVR names | Re-measure every timing row |

Two programs have no figures on this page: the Heavenly Warrior demo (`examples/heavenly_warrior_60fps/main.c`) and probe 05 (`probes/05_impulse_engine/main.c`). Probe 05's results are quoted in [`docs/HACC_SPEC.md`](../docs/HACC_SPEC.md), section 2.

## How to read the tables

| Term | Meaning |
| --- | --- |
| Pass | One render of the scene by the graphics chip. A demo draws several small off-screen passes and one final pass to the screen each frame. |
| RTT | Render to texture: a pass drawn into a texture in video memory, not onto the screen. |
| GPU time | How long the graphics chip took to draw a pass, as reported by KallistiOS (`pvr_get_stats`). |
| SH-4 submit | CPU time spent sending one pass's polygons to the chip. |
| Overlapped, or hidden | CPU work done while the chip is still drawing the previous pass, so it adds nothing to the length of the frame. |
| `ta_errs` | Six error counters of the tile accelerator, the part of the chip that sorts polygons into screen tiles. All zero means no polygon was dropped. |
| `opb_sw` | How many times KallistiOS switched the tile accelerator to its other set of buffers during the run. Nothing is lost at a switch, so this count is not an error. |
| `err=0` | Every pixel read back from the console matched the value worked out on the SH-4. |
| `us`, `ms` | Microseconds and milliseconds. A 60 frames-a-second frame lasts `16.67 ms`. |

## How to repeat a run

1. Build the program. [Setup](setup.md) covers the toolchain and the dependencies.
2. Send it to a console running dcload-ip: `dc-tool-ip -t <console-ip> -x build/<program>.elf`.
3. Read the result lines the program prints back through dcload. Each program ends with a `ta_errs` line, an `opb_sw` line and `clean exit`, then returns to dcload-ip by itself.

| Section | Make target | Program file | Lines to read |
| --- | --- | --- | --- |
| 1 | `make fight` | `build/hacc_anime_fight_60fps.elf` | `CAL SH4_SIM_OVR=...`, `CAL PVR2_GPU=...`, `LIVE FIGHT: ...` |
| 2 | `make demo` | `build/hacc_demo_60fps.elf` | `TIMING <mode>: ...` and `LIVE <mode>: ...` for `RAW`, `NEON`, `COMIC`, `THERMAL` |
| 3 | `make probes` | `build/probe04_alu_extended.elf` | `E1` to `E8` |
| 4 | `make probes` | `build/probe01_alu_proof.elf`, `build/probe02_shader_doors.elf` | `T3 ACC2_DOT2x100`, `T5b MULTIKICK`, `T8a SUB8` |
| 5 | `make tatooine-shot` | `build/hacc_tatooine_640_shot.elf` | `CAL RAW_640: ...`, `CAL BLOOM_640: ...`, `RUN BLOOM_640: ...` |

The section 5 build runs for 30 seconds, saves two screenshots through dcload and quits. `make tatooine` builds the interactive version, which prints the two `CAL` lines but not the `RUN` line.

## 1. 20-Second Parallel SH-4 + PVR2 Anime Fight (`examples/anime_fight_60fps/main.c`)

Two fighters in flat cartoon colours over a cloud backdrop, drawn in four passes each frame. The SH-4 works out the next frame while the chip draws the last pass.

Measured with `ta_errs = 0 0 0 0 0 0`, `opb_sw = 2433`, clean exit to `dcload-ip`:

| Metric | Measured (`Holly 2.42`) |
| --- | --- |
| Pass 0 (`96 x 64` Volumetric Cloud RTT) | `1557 us` GPU (`49 us` SH-4 submit) |
| Pass 1 (`192 x 144` 3D Cel-Shaded Arena) | `1664 us` GPU (`339 us` SH-4 submit) |
| Pass 2 (`192 x 144` Cel-Ink + Aura Bloom RTT) | `5901 us` GPU (`46 us` SH-4 submit) |
| Pass 3 (`640 x 480` Upscale Present + HUD) | `6169 us` GPU (`57 us` SH-4 submit) |
| **Total PVR2 GPU (`4` passes)** | **`15.29 ms`** (`15292 us`) |
| **SH-4 Parallel Sim (overlapped inside Pass 3)** | **`1.57 ms`** (`1567 us` — 100% hidden) |
| **GPU Margin Remaining After SH-4 Sim** | **`4.63 ms`** (`4630 us`) |
| **Total SH-4 TA Submit** | **`0.49 ms`** (`493 us`) |
| **Live 20s Run (`1200` frames)** | **`59.9 FPS`** (`20,013 ms`, NTSC `59.94 Hz` lock) |

The passes use [`effects/volume/vol_cloud.h`](../include/hacc/effects/volume/vol_cloud.h) for the clouds and [`effects/post/cel_ink.h`](../include/hacc/effects/post/cel_ink.h) for the ink lines.

## 2. Multi-Shader 60 FPS Benchmark (`examples/shader_demo_60fps/main.c`)

One small 3D scene shown through four screen effects in turn. `224 x 168` tilecut RTT shader pass upscaled to `640 x 480`, `300` live frames per mode (`ta_errs = 0`):

| Mode (`640 x 480`) | SH-4 CPU Total | SH-4 Shader Pass Only | PVR2 GPU Total | Live Console FPS |
| --- | --- | --- | --- | --- |
| `1/4 RAW 3D SCENE` | `0.91 ms` | `0.000 ms` | `6.60 ms` | `60.1 FPS` (`4,989 ms`) |
| `2/4 PVR2 NEON EDGE` | `0.79 ms` | `0.035 ms` | `11.40 ms` | `60.0 FPS` (`4,998 ms`) |
| `3/4 PVR2 COMIC INK` | `0.79 ms` | `0.037 ms` | `12.24 ms` | `60.0 FPS` (`4,998 ms`) |
| `4/4 PVR2 THERMAL + BLOOM` | `0.79 ms` | `0.032 ms` | `9.87 ms` | `60.0 FPS` (`4,999 ms`) |

The mode names in the table are the ones recorded with the figures. Today the demo prints the four modes as `RAW`, `NEON`, `COMIC` and `THERMAL`, and titles them on screen `1/4 RAW 3D SCENE`, `2/4 PVR2 NEON GLOW`, `3/4 PVR2 COMIC CEL` and `4/4 PVR2 THERMAL+BLOOM`. The effects are in [`effects/post/`](../include/hacc/effects/post/): `neon_edge.h`, `cel_ink.h` and `thermal.h`.

## 3. Extended Holly ALU Verification (`probes/04_alu_extended/main.c`)

Probe 04 draws eight small tests, `E1` to `E8`, into one `32 x 32` screen tile and reads the pixels back. Each test checks one way of making the chip do arithmetic on colours (its "ALU", after the arithmetic unit of a processor).

Verified via 32-bit `ARGB8888` FB readback (`PM_RGB0888` + `CFG2 = 0x00000006`, `ta_errs = 0 0 0 0 0 0`, clean exit):

| Probe | What it tests | Hardware Mechanism | Verified Output (`Holly 2.42`) |
| --- | --- | --- | --- |
| `E1 PAL_DIV` | Divide one value by another | `PAL8BPP` reciprocal bank + `mul` (`2` layers) | `err=0` over `1024` px (`a=100, b=93 -> 68`) |
| `E2 PAL_4BANK` | Four lookup tables in use at once | `4 x 256` `ARGB8888` LUT banks (`sqrt`, `pow2`, `ACES`, `cel4`) | `err=0` over `1024` px (`samples=183,86,160,170`) |
| `E3 OARGB_FMA` | Multiply and add in one layer | Single-layer `clamp(tex * argb + oargb)` via 32B `SQ` | `err=0` over `1024` px (`px0_r=64`, `px31_r=191`) |
| `E4 ALPHA_LANE` | Blend between two values using stored alpha | `R0.a` scalar mask (`DESTALPHA` + `INVDESTALPHA` lerp) | `err=0` (`r@x0=136`, `r@x16=198`, `r@x31=255`) |
| `E5 YUV_SIGNED` | A 3x3 matrix with negative inputs | Direct `PVR_TXRFMT_YUV422` signed `U/V` (`-128..+127`) 3x3 matrix | Offset-128 `UYVY` exact (`808080`, `07dc00`) |
| `E6 BUMP_LIGHT` | Sine and cosine lighting from a bump map | `K1 + K2*sin(S) + K3*cos(S)*cos(R - Q)` (`FILTER_NONE`) | `x=0,8,16,24,31 -> 48 164 48 0 27` |
| `E7 FOG_RAMP` | A curve looked up by depth | `128`-entry hardware piecewise fog LUT (`PVR_FOG_TABLE`) | `z=near..far R -> 233 79 14 0` |
| `E8 MIP_BIAS` | Choosing a sharper or blurrier texture level | Pre-blurred mip chain + `mipmap_bias` (`0.25` vs `3.75`) | `sharp=0000ff`, `blur=ff0000` |

The C routines for these mechanisms are in [`include/hacc/math/`](../include/hacc/math/).

## 4. Micro-Benchmarks (`probes/01_alu_proof` – `03_shader_vm`)

Probes 01 to 03 print their tests as `T1` to `T16`. The three results kept here come from probe 01 (`T3`, `T5b`) and probe 02 (`T8a`). `ACC2` is the chip's second accumulation buffer, which HACC uses as a second register.

- `T3`, `2`-reg `ACC2` dot product `((A * k(B)) >> 8) * k(C) >> 8`: **`err=0`** against SH-4 reference.
- `T8a`, `3`-layer saturating subtract `max(A - B, 0)`: **`err=0`** against SH-4 reference.
- `T5b`, multi-kick `PVR_ISP_START` shader re-execution (`32 x 32` tile): **`65 us` per kick** with zero TA geometry resubmission. A kick tells the chip to draw the polygons it already holds once more, so the SH-4 does not send them again.

## 5. Native `640 x 480` Twin Sun Late Evening Bloom (`examples/tatooine_bloom_640/main.c`)

A desert scene with two suns, drawn at full `640 x 480` with a soft glow around the bright parts. The glow is built in five small passes (`Pass 0..4`); `Pass 5` draws the scene and adds the glow. The SH-4 lights the next frame's large meshes while the chip draws `Pass 5`.

Measured over `30` seconds on retail Dreamcast (`ta_errs = 0 0 0 0 0 0`, `opb_sw = 2708`, clean exit to `dcload-ip`):

| Metric | Measured (`Holly 2.42`) |
| --- | --- |
| Raw `640 x 480` Calibration (`Pass 5` only) | `4.93 ms` CPU (`4,931 us`), `11.48 ms` GPU (`11,480 us`) |
| Bloom `Pass 0..4` (`96x64` -> `48x32` -> `24x16` -> `12x8` -> `48x32`) | `813 us` + `248 us` + `92 us` + `50 us` + `130 us` = `1.33 ms` GPU |
| Bloom `Pass 5` (`640 x 480` + Mist + Hotspots + Grain + HUD) | `22.29 ms` GPU (`HUD_GPU_DISCOUNT = 472 us`) |
| **SH-4 Parallel Hero 2-Light (`16,223` verts)** | **`10.52 ms`** (`10,522 us` — 100% hidden behind `Pass 5`) |
| **Total SH-4 Serial Submit (`Pass 0..5`)** | **`6.75 ms`** (`6,754 us`) |
| **Total Discounted GPU (`6` passes)** | **`23.74 ms`** (`23,739 us`) |
| **Live 30s Run (`900` frames)** | **`29.9 FPS`** (`30,018 ms` wall time, `3.6 / 16 MB` RAM, `7.6 / 8 MB` VRAM) |

`HUD_GPU_DISCOUNT` is the GPU time the on-screen performance display itself costs. The demo measures it once and subtracts it, so "Discounted GPU" is the scene without the display. The glow passes use [`effects/post/bloom_wide.h`](../include/hacc/effects/post/bloom_wide.h).

Recommended setup parameters: [Twin Sun Late Evening Sand Planet Bloom](twin-sun-bloom-guide.md).
