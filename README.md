# HACC (Holly ACC2)

Custom 2-register pixel shader language, bytecode VM, and hardware proof suite for the **Sega Dreamcast PowerVR2 (CLX2 / Holly)** GPU.

HACC turns Holly's fixed-function pixel blender into a programmable 2-register ALU (`R0` + `ACC2`) running custom per-pixel math directly inside GPU tile memory at **locked 60 FPS** with **zero CPU pixel work**.

## Locked 60 FPS Real-Hardware Showcase (`Holly 2.42`)

3-pass pipeline measured on retail Dreamcast hardware (`ta_errs = 0 0 0 0 0 0`):
- **Pass 1 (`224 x 168` 3D RTT)**: Lit sphere, orbiting cube, perspective checker floor (`7 x 6` tilecut).
- **Pass 2 (`224 x 168` HACC Shader RTT)**: Custom `ACC2` / `INVDEST` / `COLOR_CLAMP` shader pass inside a second tilecut RTT.
- **Pass 3 (`640 x 480` Present)**: Single opaque quad upscale + point-filtered bold BIOS-font HUD.

| Mode (`640 x 480` output) | SH-4 CPU Total | SH-4 Shader Pass Only | PVR2 GPU Total | Live Console FPS (`300` frames) |
| --- | --- | --- | --- | --- |
| `1/4 RAW 3D SCENE` | `0.91 ms` | `0.000 ms` | `6.60 ms` | `60.1 FPS` (`4,989 ms`) |
| `2/4 PVR2 NEON EDGE` | `0.79 ms` | `0.035 ms` | `11.40 ms` | `60.0 FPS` (`4,998 ms`) |
| `3/4 PVR2 COMIC INK` | `0.79 ms` | `0.037 ms` | `12.24 ms` | `60.0 FPS` (`4,998 ms`) |
| `4/4 PVR2 THERMAL + BLOOM` | `0.79 ms` | `0.032 ms` | `9.87 ms` | `60.0 FPS` (`4,999 ms`) |

### Real Console Captures

| Raw 3D Scene (60 FPS) | PVR2 Neon Edge Shader (`ACC2`, 60 FPS) |
| :---: | :---: |
| ![Raw 3D Scene 60 FPS](docs/media/raw-60.png) | ![PVR2 Neon Edge 60 FPS](docs/media/neon-60.png) |

| PVR2 Comic Ink Shader (`ACC2 * R0`, 60 FPS) | PVR2 Thermal + Bloom (`COLOR_CLAMP + R1`, 60 FPS) |
| :---: | :---: |
| ![PVR2 Comic Ink 60 FPS](docs/media/comic-60.png) | ![PVR2 Thermal Bloom 60 FPS](docs/media/thermal-60.png) |

## Repository Layout

- [`include/hacc_vm.h`](include/hacc_vm.h): Header-only HACC 2-register shader bytecode VM (`R0`, `ACC2`) and exact Holly 2.42 reference evaluator.
- [`examples/shader_demo_60fps/main.c`](examples/shader_demo_60fps/main.c): Live 60 FPS 3D + 4-shader Dreamcast showcase (`A` / `R` skips shader, `START` returns cleanly to `dcload-ip`).
- [`probes/01_alu_proof/main.c`](probes/01_alu_proof/main.c): Silicon ALU, FMA, LUT, `ACC2` dot2, inverted clamp comparator, and `PVR_ISP_START` multi-kick proof.
- [`probes/02_shader_doors/main.c`](probes/02_shader_doors/main.c): `ARGB8888` writeback, bump trig LUT, saturating `SUB8`, `ARGMAX`, and fog LUT proof.
- [`probes/03_shader_vm/main.c`](probes/03_shader_vm/main.c): Holly blend rounding law, HACC bytecode VM validation, `128 x 130` 5-tap 2D Laplacian, YUV macroblock transform, and modifier-volume select proof.
- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md): Hardware register semantics, arithmetic laws, and silicon errata guardrails.

## Building

Requires a Dreamcast [KallistiOS](https://github.com/KallistiOS/KallistiOS) environment (`environ.sh` sourced) plus `SH4DER-PVR` and `SH4ZAM`:

```sh
make SH4DER_PVR_DIR=/path/to/sh4der-pvr
```

Outputs in `build/`:
- `hacc_demo_60fps.elf`
- `probe01_alu_proof.elf`
- `probe02_shader_doors.elf`
- `probe03_shader_vm.elf`

## License

MIT License — see [`LICENSE`](LICENSE) and [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
