# HACC (Holly ACC2)

Custom 2-register pixel shader language, reusable shader library, bytecode VM, and real-hardware proof suite for the **Sega Dreamcast PowerVR2 (CLX2 / Holly)** GPU.

HACC turns Holly's fixed-function pixel blender into a programmable 2-register ALU (`R0` + `ACC2`) running custom per-pixel math directly inside GPU tile memory at **locked 60 FPS** — including **parallel SH-4 + PVR2 execution** where the SH-4 simulates physics and 3D projection while Holly rasterizes the display frame.

## 20-Second Locked 60 FPS Anime Fight (`SH-4` + `PVR2` Parallel Overlap)

Measured on retail Dreamcast hardware (`Holly 2.42`, `ta_errs = 0 0 0 0 0 0`, [examples/anime_fight_60fps/main.c](examples/anime_fight_60fps/main.c)):
- **Pass 0 (`96 x 64` Volumetric Cloud Shader RTT)**: Sun-marched 2-octave FBM noise + Beer-Lambert self-shadowing (`ACC2`) in `1.56 ms` GPU (`0.05 ms` CPU).
- **Pass 1 (`192 x 144` 3D Cel-Shaded Arena)**: Articulated 3D fighters, 3-band anime cel lighting, depth-tested mid-air volumetric clouds, aura flames, sparks, shockwaves (`1.66 ms` GPU).
- **Pass 2 (`192 x 144` Cel-Ink + Aura Bloom RTT)**: 2-tap diagonal edge-extract black anime ink outlines (`ACC2`) + bright-pass bloom + 2-frame impact negative flash (`6.06 ms` GPU).
- **Pass 3 (`640 x 480` Present) // SH-4 Parallel Overlap**: Single opaque quad upscale + bold BIOS-font HUD (`6.01 ms` GPU) — while Holly rasterizes Pass 3, SH-4 simulates the next frame's kinematics & 3D projection (`1.56 ms` SH-4 compute **100% hidden inside PVR2 Pass 3**).

| Metric | Measured (`Holly 2.42` Console) |
| --- | --- |
| Total PVR2 GPU (`Cloud + Scene + Cel-Ink + Present`) | `15.29 ms` (`1559 + 1663 + 6056 + 6014 us`) |
| SH-4 Parallel Sim (`100%` overlapped in Pass 3) | `1.56 ms` (`4.48 ms` GPU wait left after sim) |
| SH-4 TA Submit Total | `0.50 ms` |
| Live 20s Run (`1200` frames) | `59.9 FPS` (`20,012 ms`, NTSC `59.94 Hz` lock) |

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

## Reusable Shader Library (`include/hacc_shaders.h`)

- **`hacc_vol_cloud_t`**: 2-octave FBM wind-scrolling noise + sky cutoff + sun-marched optical depth (`ACC2`) + self-shadowing (`max(R0 - ACC2, 0)`) + warm sun tint & sky ambient.
- **`hacc_cel_ink_t`**: 2-tap diagonal bilinear edge extract (`ACC2`) -> inverted black ink multiply onto scene + bright-pass aura glow (`ACC2`) + optional single-pass impact negative flash.
- **`hacc_bloom_t`**: Standalone `ACC2` thresholded bright-pass bloom.
- **`hacc_neon_edge_t`**: Standalone `ACC2` tinted edge-detection shader.

## Repository Layout

- [`include/hacc_vm.h`](include/hacc_vm.h): HACC 2-register (`R0`, `ACC2`) bytecode VM and exact Holly 2.42 reference evaluator.
- [`include/hacc_shaders.h`](include/hacc_shaders.h): Reusable PVR2 shaders (Volumetric Clouds, Anime Cel-Ink, Bright-Pass Bloom, Neon Edge).
- [`examples/anime_fight_60fps/main.c`](examples/anime_fight_60fps/main.c): 20-second locked 60 FPS parallel SH-4 + PVR2 DBZ-style aerial fight demo.
- [`examples/shader_demo_60fps/main.c`](examples/shader_demo_60fps/main.c): 4-mode locked 60 FPS shader showcase (`A` / `R` skips shader, `START` exits).
- [`probes/01_alu_proof/main.c`](probes/01_alu_proof/main.c), [`02_shader_doors`](probes/02_shader_doors/main.c), [`03_shader_vm`](probes/03_shader_vm/main.c): Retail Dreamcast silicon verification probes.
- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md): Hardware register semantics, arithmetic laws, and silicon errata guardrails.

## Building

Requires a Dreamcast [KallistiOS](https://github.com/KallistiOS/KallistiOS) environment (`environ.sh` sourced) plus `SH4DER-PVR` and `SH4ZAM`:

```sh
make SH4DER_PVR_DIR=/path/to/sh4der-pvr
```

Outputs in `build/`:
- `hacc_demo_60fps.elf`
- `hacc_anime_fight_60fps.elf`
- `probe01_alu_proof.elf`
- `probe02_shader_doors.elf`
- `probe03_shader_vm.elf`

## License

MIT License — see [`LICENSE`](LICENSE) and [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
