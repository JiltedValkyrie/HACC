# Benchmarks (`Holly 2.42` Retail Console)

Every number on this page was measured directly on retail Sega Dreamcast hardware (`Holly 2.42`). Emulator timings are never used.

## 1. 20-Second Parallel SH-4 + PVR2 Anime Fight (`examples/anime_fight_60fps/main.c`)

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

## 2. Multi-Shader 60 FPS Benchmark (`examples/shader_demo_60fps/main.c`)

`224 x 168` tilecut RTT shader pass upscaled to `640 x 480`, `300` live frames per mode (`ta_errs = 0`):

| Mode (`640 x 480`) | SH-4 CPU Total | SH-4 Shader Pass Only | PVR2 GPU Total | Live Console FPS |
| --- | --- | --- | --- | --- |
| `1/4 RAW 3D SCENE` | `0.91 ms` | `0.000 ms` | `6.60 ms` | `60.1 FPS` (`4,989 ms`) |
| `2/4 PVR2 NEON EDGE` | `0.79 ms` | `0.035 ms` | `11.40 ms` | `60.0 FPS` (`4,998 ms`) |
| `3/4 PVR2 COMIC INK` | `0.79 ms` | `0.037 ms` | `12.24 ms` | `60.0 FPS` (`4,998 ms`) |
| `4/4 PVR2 THERMAL + BLOOM` | `0.79 ms` | `0.032 ms` | `9.87 ms` | `60.0 FPS` (`4,999 ms`) |

## 3. Extended Holly ALU Verification (`probes/04_alu_extended/main.c`)

Verified via 32-bit `ARGB8888` FB readback (`PM_RGB0888` + `CFG2 = 0x00000006`, `ta_errs = 0 0 0 0 0 0`, clean exit):

| Probe | Hardware Mechanism | Verified Output (`Holly 2.42`) |
| --- | --- | --- |
| `E1 PAL_DIV` | `PAL8BPP` reciprocal bank + `mul` (`2` layers) | `err=0` over `1024` px (`a=100, b=93 -> 68`) |
| `E2 PAL_4BANK` | `4 x 256` `ARGB8888` LUT banks (`sqrt`, `pow2`, `ACES`, `cel4`) | `err=0` over `1024` px (`samples=183,86,160,170`) |
| `E3 OARGB_FMA` | Single-layer `clamp(tex * argb + oargb)` via 32B `SQ` | `err=0` over `1024` px (`px0_r=64`, `px31_r=191`) |
| `E4 ALPHA_LANE` | `R0.a` scalar mask (`DESTALPHA` + `INVDESTALPHA` lerp) | `err=0` (`r@x0=136`, `r@x16=198`, `r@x31=255`) |
| `E5 YUV_SIGNED` | Direct `PVR_TXRFMT_YUV422` signed `U/V` (`-128..+127`) 3x3 matrix | Offset-128 `UYVY` exact (`808080`, `07dc00`) |
| `E6 BUMP_LIGHT` | `K1 + K2*sin(S) + K3*cos(S)*cos(R - Q)` (`FILTER_NONE`) | `x=0,8,16,24,31 -> 48 164 48 0 27` |
| `E7 FOG_RAMP` | `128`-entry hardware piecewise fog LUT (`PVR_FOG_TABLE`) | `z=near..far R -> 233 79 14 0` |
| `E8 MIP_BIAS` | Pre-blurred mip chain + `mipmap_bias` (`0.25` vs `3.75`) | `sharp=0000ff`, `blur=ff0000` |

## 4. Micro-Benchmarks (`probes/01_alu_proof` – `03_shader_vm`)

- `2`-reg `ACC2` dot product `((A * k(B)) >> 8) * k(C) >> 8`: **`err=0`** against SH-4 reference.
- `3`-layer saturating subtract `max(A - B, 0)`: **`err=0`** against SH-4 reference.
- Multi-kick `PVR_ISP_START` shader re-execution (`32 x 32` tile): **`65 us` per kick** with zero TA geometry resubmission.

## 5. Native `640 x 480` Twin Sun Late Evening Bloom (`examples/tatooine_bloom_640/main.c`)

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

Recommended setup parameters: [Twin Sun Late Evening Sand Planet Bloom](twin-sun-bloom-guide.md).
