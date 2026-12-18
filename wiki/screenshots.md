# Screenshots (Retail Dreamcast `Holly 2.42`)

All captures below were recorded directly from real `Holly 2.42` Dreamcast hardware via `sh4der_netshot_files`.

## 20-Second Parallel SH-4 + PVR2 Anime Fight (`examples/anime_fight_60fps/main.c`)

Four render passes per frame at locked `59.9 FPS` (`15.29 ms` GPU, `1.57 ms` SH-4 physics/projection overlapped inside Pass 3):

| Act 1: Power Up & Clash (`ACC2` Aura + Cel-Ink) | Act 2: Volumetric Cloud Dogfight (`FBM` + Beer-Lambert) |
| :---: | :---: |
| ![Act 1 Clash](../docs/media/hacc-fight-clash.png) | ![Act 2 Volumetric Cloud Fight](../docs/media/hacc-fight-clouds.png) |

| Act 4: Mega Face Punch (`ACC2` Bloom + Cel-Ink) | Act 5: Cloud-Smash Knockback |
| :---: | :---: |
| ![Act 4 Mega Face Punch](../docs/media/hacc-fight-punch.png) | ![Act 5 Cloud-Smash Finish](../docs/media/hacc-fight-knockback.png) |

## Multi-Shader 60 FPS Showcase (`examples/shader_demo_60fps/main.c`)

Full `224 x 168` tilecut RTT shader passes upscaled cleanly to `640 x 480`:

| `1/4` Raw 3D Scene (`60.1 FPS`, `6.60 ms` GPU) | `2/4` PVR2 Neon Edge (`60.0 FPS`, `11.40 ms` GPU) |
| :---: | :---: |
| ![Raw 3D Scene 60 FPS](../docs/media/raw-60.png) | ![PVR2 Neon Edge 60 FPS](../docs/media/neon-60.png) |

| `3/4` PVR2 Comic Ink (`60.0 FPS`, `12.24 ms` GPU) | `4/4` PVR2 Thermal + Bloom (`60.0 FPS`, `9.87 ms` GPU) |
| :---: | :---: |
| ![PVR2 Comic Ink 60 FPS](../docs/media/comic-60.png) | ![PVR2 Thermal Bloom 60 FPS](../docs/media/thermal-60.png) |

## Twin Sun Late Evening Sand Planet Bloom (`examples/tatooine_bloom_640/main.c`)

Native `640 x 480` cinema preset (`29.9 FPS`, `23.74 ms` GPU, `6.75 ms` serial CPU, `10.52 ms` overlapped SH-4) combining `hacc_bloom_wide_t`, dual-bank `sh4der_mist` desert haze, `sh4der_torch` hotspots, opposite top-down fill lighting, and `sh4der_lens` film grain (`3D` source models/textures by **[rajafauzan on CGTrader](https://www.cgtrader.com/designers/rajafauzan)**, not redistributed):

| Raw `640 x 480` Scene | Twin Sun Late Evening Bloom + Mist + Film Grain (`29.9 FPS`) |
| :---: | :---: |
| ![Twin Sun Sand Planet Raw](../docs/media/twin-sun-sand-planet-raw.png) | ![Twin Sun Late Evening Sand Planet Bloom](../docs/media/twin-sun-sand-planet-bloom.png) |

Full configuration guide: [Twin Sun Late Evening Sand Planet Bloom](twin-sun-bloom-guide.md).

For exact millisecond breakdowns and silicon ALU measurements behind these captures, see [Benchmarks](benchmarks.md).
