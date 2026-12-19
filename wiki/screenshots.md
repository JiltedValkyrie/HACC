# Screenshots from a Retail Dreamcast

This page shows pictures saved from the demo programs in `examples/` while they ran on a retail Dreamcast (PowerVR2 graphics chip, `Holly 2.42`). It is for anyone who wants to see what HACC draws before building it. Each picture is the finished `640 x 480` frame, read back from the console's video memory.

The pictures show each program as it was when the picture was taken. The demos have changed since then: the current builds draw a different timing display in the top-left corner and send their geometry in a different way, so a new capture will not match these pixel for pixel. The times and frame rates quoted under each picture are the ones written on the screen in that picture. Measured figures are on the [Benchmarks](benchmarks.md) page.

## Anime fight (`examples/anime_fight_60fps/main.c`)

Two cartoon-shaded fighters in a cloud sky, in a 20-second sequence of five acts. Each frame is drawn in four render passes. The bar at the top of every picture reads `SH4 1.56ms(OVR)  GPU 15.29ms  60 FPS`, and the box at the bottom names the act.

| Act 1: Power Up & Clash | Act 2: Volumetric Cloud Fight |
| :---: | :---: |
| ![Anime fight, act 1](../docs/media/hacc-fight-clash.png) | ![Anime fight, act 2](../docs/media/hacc-fight-clouds.png) |
| The two fighters meet in a white flash, with speed lines running out from the middle of the screen. | The fighters fly side by side between cloud layers. |

| Act 4: Mega Face Punch | Act 5: Cloud-Smash Finish |
| :---: | :---: |
| ![Anime fight, act 4](../docs/media/hacc-fight-punch.png) | ![Anime fight, act 5](../docs/media/hacc-fight-knockback.png) |
| A close-up of the punch landing, with a white impact burst. | One fighter is knocked far into the distance, inside a ring-shaped shock wave. |

There is no picture of act 3 (Ki Blast Counter).

## Shader showcase (`examples/shader_demo_60fps/main.c`)

One small 3D scene (a striped sphere, a coloured cube and a checkered floor) shown four ways. The scene is drawn into a `224 x 168` texture, a post effect is run over that texture, and the result is stretched to `640 x 480`. The top bar of each picture names the mode and gives the CPU time, GPU time and frame rate for that mode.

| Mode 1 of 4: the scene with no effect | Mode 2 of 4: neon edges (`effects/post/neon_edge.h`) |
| :---: | :---: |
| ![Shader showcase, raw scene](../docs/media/raw-60.png) | ![Shader showcase, neon edges](../docs/media/neon-60.png) |
| On screen: `CPU 0.91ms  GPU 6.60ms  60 FPS`. | Only the outlines of the shapes are left, glowing on black. On screen: `CPU 0.79ms  GPU 11.40ms  60 FPS`. |

| Mode 3 of 4: comic ink (`effects/post/cel_ink.h`) | Mode 4 of 4: thermal colours and bloom (`effects/post/thermal.h`) |
| :---: | :---: |
| ![Shader showcase, comic ink](../docs/media/comic-60.png) | ![Shader showcase, thermal](../docs/media/thermal-60.png) |
| Dark ink lines are drawn around the cube and along the edges of the floor squares. On screen: `CPU 0.79ms  GPU 12.24ms  60 FPS`. | Brightness is mapped to a false-colour ramp of pink, yellow and blue. On screen: `CPU 0.79ms  GPU 9.87ms  60 FPS`. |

The current program titles modes 2 and 3 `PVR2 NEON GLOW` and `PVR2 COMIC CEL`; the pictures show the earlier titles.

## Twin Sun sand planet (`examples/tatooine_bloom_640/main.c`)

A desert homestead under two suns, drawn directly at `640 x 480`. The second picture adds a wide glow around bright areas (bloom, `effects/post/bloom_wide.h`), drifting haze near the ground and film grain. The box in the top-left corner of both pictures is the performance display (`hacc_hud_t`, `include/hacc/ui/perf_hud.h`).

| Scene with the bloom switched off | Scene with bloom, haze and film grain |
| :---: | :---: |
| ![Twin Sun sand planet, bloom off](../docs/media/twin-sun-sand-planet-raw.png) | ![Twin Sun sand planet, bloom on](../docs/media/twin-sun-sand-planet-bloom.png) |
| On screen: `CPU 6.9ms  GPU 23.6ms`, `RAM 3.0/16M  VRAM 7.6/8M  42FPS`. | The suns and the horizon glow and the picture is grainy. On screen: `CPU 6.7ms  GPU 23.7ms`, `RAM 3.6/16M  VRAM 7.6/8M  30FPS`. |

The 3D models and textures in this scene are by **[rajafauzan on CGTrader](https://www.cgtrader.com/designers/rajafauzan)**. They are not redistributed with HACC.

The settings behind this scene are explained in the [Twin Sun Late Evening Sand Planet Bloom guide](twin-sun-bloom-guide.md).

## Programs with no picture here

`examples/heavenly_warrior_60fps/main.c` has no picture on this page yet. Its screenshot build saves three frames, named `act1_hero`, `act2_combat` and `act3_clouds`.

## How the pictures are taken

Each demo has a second build that draws a few fixed frames, saves each one to a file on the PC and then returns to the loader. The files travel over the same network link that loaded the program (dcload-ip).

| Program | Make target | Files it saves |
| --- | --- | --- |
| Anime fight | `make fight-shot` | `fight-clash`, `fight-clouds`, `fight-punch`, `fight-knockback` |
| Shader showcase | `make demo-shot` | `raw-60`, `neon-60`, `comic-60`, `thermal-60` |
| Heavenly warrior | `make heavenly-shot` | `act1_hero`, `act2_combat`, `act3_clouds` |
| Twin Sun sand planet | `make tatooine-shot` | `raw`, `bloom` |

1. Build the target. The folder the files go to is the `SHOT_DIR` setting in the `Makefile`; it is a path as the console sees the PC, starting with `/pc/`. Each program adds its own prefix to the file names, for example `shader_demo-raw-60.raw`.
2. Send the `_shot.elf` file from `build/` to the console with `dc-tool-ip`, started from the drive that the `/pc/` path points into. The [Setup](setup.md) page covers sending a program.
3. Wait for the program to finish. It saves each frame as a 16-bit `.raw` file and then gives the console back to the loader. The Twin Sun build keeps drawing after its first picture and saves the second one when START is pressed or after 30 seconds.
4. Turn the `.raw` files into PNG pictures with `python tools/shot565.py <files or folder>`. That tool is in the SH4DER-PVR repository's `tools/` folder, not in HACC.

Inside the program, the saving is done by two calls from the SH4DER-PVR network test kit: `sh4der_netshot_files(prefix)` once at start-up, and `sh4der_netshot(name)` after each frame to keep.

For the timing tables behind these scenes, see [Benchmarks](benchmarks.md).
