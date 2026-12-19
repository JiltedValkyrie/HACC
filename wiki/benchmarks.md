# Benchmarks (`Holly 2.42` Retail Console)

This page records what HACC's demos and hardware probes measured on a retail Sega Dreamcast. It is for anyone who wants to know what the PowerVR2 graphics chip (revision `Holly 2.42`) and the SH-4 processor spent on each effect, or who wants to repeat a run and compare.

Every number on this page was measured directly on retail Sega Dreamcast hardware (`Holly 2.42`). Emulator timings are never used.

## Which build the figures come from

| Sections | Build the figures were measured on | Runs |
| --- | --- | --- |
| 1 | The build of 2026-12-18, just before commit `727f6fd` | Two runs of the screenshot build (`make fight-shot`), which prints the same result lines as the normal build |
| 2 | The build of 2026-12-18 with the thermal mode's colour clamp held until its render has finished | One run of the screenshot build (`make demo-shot`), which prints the same result lines as the normal build |
| 3 and 4 | The build of 2026-12-18, just before commit `727f6fd` | One run of each probe |
| 5 | Commit `ca82ae1` | One run. The program has changed since: sand, shadows and mist are projected through the transform matrix, and the sand and ridge headers store strips six triangles at a time. Treat every timing row in section 5 as the figure for that older build |
| 6 | The build of 2026-12-18, just before commit `727f6fd` | Two runs of the screenshot build |
| 7 | The build of 2026-12-18, just before commit `727f6fd` | One run |

Where two runs gave different values, a table shows both, lowest first.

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
| 6 | `make heavenly-shot` | `build/hacc_heavenly_warrior_60fps_shot.elf` | `HEAVENLY VOL BAKE: ...`, `HEAVENLY CAL: ...`, three `HEAVENLY SHOT: ...` lines |
| 7 | `make probes` | `build/probe05_impulse_engine.elf` | `I1` to `I5` |

The section 5 build runs for 30 seconds, saves two screenshots through dcload and quits. `make tatooine` builds the interactive version, which prints the two `CAL` lines but not the `RUN` line.

The section 6 build draws three chosen frames, saves a screenshot of each through dcload and quits. `make heavenly` builds the interactive version (`build/hacc_heavenly_warrior_60fps.elf`), which prints the `HEAVENLY VOL BAKE` and `HEAVENLY CAL` lines and then a `HEAVENLY LIVE: ...` line with the frame count, frame rate and the last frame's CPU and GPU time.

## 1. 20-Second Parallel SH-4 + PVR2 Anime Fight (`examples/anime_fight_60fps/main.c`)

Two fighters in flat cartoon colours over a cloud backdrop, drawn in four passes each frame. The SH-4 works out the next frame while the chip draws the last pass.

Measured in two runs, both with `ta_errs = 0 0 0 0 0 0`, `opb_sw = 2458` and a clean exit to `dcload-ip`. The pass figures are the program's start-up calibration, which draws pass 3 without the performance display:

| Metric | Measured (`Holly 2.42`) |
| --- | --- |
| Pass 0 (`96 x 64` Volumetric Cloud RTT) | `1558 us` GPU (`46 us` SH-4 submit) |
| Pass 1 (`192 x 144` 3D Cel-Shaded Arena) | `1642` to `1643 us` GPU (`266` to `267 us` SH-4 submit) |
| Pass 2 (`192 x 144` Cel-Ink + Aura Bloom RTT) | `5898` to `6056 us` GPU (`44` to `46 us` SH-4 submit) |
| Pass 3 (`640 x 480` Upscale Present) | `6246` to `6403 us` GPU (`13 us` SH-4 submit) |
| **Total PVR2 GPU (`4` passes)** | **`15.50 ms`** (`15503` to `15504 us`) |
| **SH-4 Parallel Sim (overlapped inside Pass 3)** | **`1.25` to `1.26 ms`** (`1253` to `1257 us` — 100% hidden) |
| **GPU Margin Remaining After SH-4 Sim** | **`5.01` to `5.18 ms`** (`5013` to `5175 us`) |
| **Total SH-4 TA Submit** | **`0.37 ms`** (`371` to `374 us`) |
| **Live 20s Run (`1200` frames)** | **`59.9 FPS`** (`20,015` to `20,018 ms`, NTSC `59.94 Hz` lock) |

The passes use [`effects/volume/vol_cloud.h`](../include/hacc/effects/volume/vol_cloud.h) for the clouds and [`effects/post/cel_ink.h`](../include/hacc/effects/post/cel_ink.h) for the ink lines.

## 2. Multi-Shader 60 FPS Benchmark (`examples/shader_demo_60fps/main.c`)

One small 3D scene shown through four screen effects in turn. `224 x 168` tilecut RTT shader pass upscaled to `640 x 480`, `300` live frames per mode. Measured in one run, which ended with `ta_errs = 0 0 0 0 0 0`, `opb_sw = 1757` and a clean exit to `dcload-ip`:

| Mode (`640 x 480`) | SH-4 CPU Total | SH-4 Shader Pass Only | PVR2 GPU Total | Live Console FPS |
| --- | --- | --- | --- | --- |
| `1/4 RAW 3D SCENE` | `730 us` | `0 us` | `6978 us` | `60.1 FPS` (`4,989 ms`) |
| `2/4 PVR2 NEON GLOW` | `770 us` | `37 us` | `11649 us` | `59.9 FPS` (`5,001 ms`) |
| `3/4 PVR2 COMIC CEL` | `778 us` | `45 us` | `14988 us` | `59.9 FPS` (`5,001 ms`) |
| `4/4 PVR2 THERMAL+BLOOM` | `764 us` | `31 us` | `10100 us` | `59.9 FPS` (`5,002 ms`) |

The GPU total is three passes added together: the 3D scene (`561 us`), the effect (`0`, `4824`, `8011` and `3254 us` for the four modes) and the stretch to the screen (`6264` to `6417 us`, which differs from mode to mode although the stretch itself is the same).

The thermal mode recolours the picture with the chip's colour clamp, which costs no extra GPU time: the clamp is a chip setting, not another layer.

The mode names in the table are the titles shown on screen. The program prints the four modes as `RAW`, `NEON`, `COMIC` and `THERMAL`. The effects are in [`effects/post/`](../include/hacc/effects/post/): `neon_edge.h`, `cel_ink.h` and `thermal.h`.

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

## 6. Heavenly Warrior, `640 x 480` (`examples/heavenly_warrior_60fps/main.c`)

An angel with a sword above a sea of clouds, drawn at full `640 x 480`. The clouds come from a block of density values (`64 x 64 x 32`) that the SH-4 fills in once at start-up. Each frame the chip draws one pass that steps through that block to shade the clouds, then the glow passes, then the main scene with the on-screen performance display.

The figures come from two runs of the screenshot build (`make heavenly-shot`). Where the two runs gave different values the table shows both, lowest first. Both runs ended with `ta_errs = 0 0 0 0 0 0`, `opb_sw = 27` and a clean exit to `dcload-ip`.

The first two tables are the start-up lines. The program times frame `300` of the demo once, before anything is shown.

| Start-up step | Printed as | Time (ms) |
| --- | --- | --- |
| Fill in the `64 x 64 x 32` cloud block on the SH-4 | `HEAVENLY VOL BAKE` | `1353` |

| Part of the frame | Printed as | GPU time (us) |
| --- | --- | --- |
| Cloud pass that steps through the cloud block | `vol_ray` | `1085` to `1089` |
| Glow passes | `bloom` | `376` |
| Main `640 x 480` scene without the performance display, average of `12` frames | `main_nohud` | `11765` to `11766` |
| Main `640 x 480` scene with the performance display, average of `12` frames | `main_hud` | `12064` |
| The performance display by itself (`main_hud` minus `main_nohud`) | `hud_disc` | `298` to `299` |

The demo subtracts `hud_disc` from the GPU time its performance display shows, so the display does not count its own cost.

The screenshot build then draws three frames of the demo and prints one `HEAVENLY SHOT` line for each. The GPU time on that line is the cloud pass, the glow passes and the main scene added together, with the performance display included.

| Frame | Printed as | GPU time for the whole frame (us) |
| --- | --- | --- |
| `140` | `act1_hero` | `13633` to `13650` |
| `560` | `act2_combat` | `13894` to `13906` |
| `980` | `act3_clouds` | `13811` to `13875` |

No frame rate or CPU time is recorded for this demo. Only the interactive build prints them (the `HEAVENLY LIVE` line), and it was not one of the runs.

## 7. Re-running a Scene Into Extra Registers (`probes/05_impulse_engine/main.c`)

Probe 05 draws five tests, `I1` to `I5`, into a `32 x 32` tile and reads the pixels back. They check the chip features HACC uses to get more working registers than the two the chip has (`R0`, the picture being drawn, and `ACC2`, its second accumulation buffer). An extra register is a small texture that a scene is rendered into (`R2` to `R5`). A kick tells the chip to draw the polygons it already holds once more, here into a different register and with one chip setting changed, so the SH-4 sends no polygons again.

Measured in one run, which ended with `ta_errs = 0 0 0 0 0 0`, `opb_sw = 9` and a clean exit to `dcload-ip`. Pixel values are printed in hexadecimal, and all are the blue channel.

| Test | What it tests | Printed result |
| --- | --- | --- |
| `I1 DUAL_ALPHA` | `R0` and `ACC2` each keep their own alpha value. Four renders read the alpha back as a colour | `a0=3f(want 40) a1_dst=bf(c0 if own) a1_src=a8(a8 if own) a0_after=3f(want 40)` |
| `I2 MULTIKICK_SPILL` | A ramp is rendered into `R2`, then one kick renders it again into `R3` with a different colour clamp. The final picture works out `(R0 * R1) + max(R2 - R3, 0)` and every pixel is compared with the SH-4's answer | `fired=1 k_r3_us=56 err=0/1024 max_d=0 s4=64 s28=a6` |
| `I3 PAL_HOTSWAP` | One palette-indexed texture is rendered into `R2`, then three kicks render it into `R3`, `R4` and `R5`, with a different 256-colour palette loaded before each | `fired=1/1/1 us=64/62/63 err=0/0/0/0` |
| `I4 MODVOL_BRANCH` | A modifier volume (a shape that marks which pixels are inside it) picks one of two colours for each pixel. Then a shadowed scene in `R2` is rendered again into `R3` by one kick with a different shadow strength | `if_else_err=0/1024 sh_fired=1 sh_us=53 r2(L/R)=fe/7a r3(L/R)=fe/38` |
| `I5 VREG4_BENCH` | The average time of one kick over `20` kicks, at two register sizes | `32x32=51 us/kick 64x64=97 us/kick` |

What the labels in the printed results mean:

| Label | Meaning |
| --- | --- |
| `a0`, `a0_after` | The alpha stored in `R0`, read before and after `ACC2` is written. The program stores `40`; both readings came back `3f`, one step lower |
| `a1_dst`, `a1_src` | The alpha stored in `ACC2`, read two ways. `c0` and `a8` are the values expected if `ACC2` has an alpha of its own; the readings were `bf` and `a8` |
| `fired`, `sh_fired` | `1` means the kick ran. `I3` prints one value for each of its three kicks |
| `k_r3_us`, `us`, `sh_us` | Time of one kick, in microseconds. `I3` prints its three kicks in the order `R3`, `R4`, `R5` |
| `err=0/1024` (`I2`) | Pixels out of `1024` that differ from the SH-4's answer |
| `max_d` | The largest difference found on any pixel |
| `s4`, `s28` | The result at `x = 4` and `x = 28` on row `16` |
| `err=0/0/0/0` (`I3`) | For `R2`, `R3`, `R4` and `R5` in turn, the pixels that differ from the palette's value by more than `8` |
| `if_else_err=0/1024` | Pixels out of `1024` that got the wrong one of the two colours |
| `r2(L/R)`, `r3(L/R)` | The lit left half (`x = 4`) and the shadowed right half (`x = 24`) of each register on row `16`. `R2` was rendered with shadow strength `80` and `R3` with `40` |
| `us/kick` | Microseconds for one kick |

The routines for kicks and extra registers are in [`include/hacc/core/`](../include/hacc/core/).
