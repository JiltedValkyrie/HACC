# Screenshots from a Retail Dreamcast

This page shows pictures saved from the demo programs in `examples/` while they ran on a retail Dreamcast (PowerVR2 graphics chip, `Holly 2.42`). It is for anyone who wants to see what HACC draws before building it. Each picture is the finished `640 x 480` frame, read back from the console's video memory.

All pictures on this page were captured on 2026-12-18 from the programs as they were built that day.

The box in the top-left corner of every picture is the performance display (`hacc_hud_t`, `include/hacc/ui/perf_hud.h`). It shows the processor time and the graphics chip time for a frame, memory in use, video memory in use and the frame rate. The figures quoted under each picture are the ones written on the screen in that picture. Timings from full runs are on the [Benchmarks](benchmarks.md) page.

## Shader showcase (`examples/shader_demo_60fps/main.c`)

One small 3D scene (a striped sphere, a coloured cube and a checkered floor) shown four ways. The scene is drawn into a `224 x 168` texture, a post effect is run over that texture, and the result is stretched to `640 x 480`. The bar at the bottom left names the mode.

| `1/4 RAW 3D SCENE` | `2/4 PVR2 NEON GLOW` (`include/hacc/effects/post/neon_edge.h`) |
| :---: | :---: |
| ![Shader showcase, raw scene](../docs/media/raw-60.png) | ![Shader showcase, neon glow](../docs/media/neon-60.png) |
| The scene with no effect. On screen: `CPU 0.6ms  GPU 6.9ms`, `RAM 0.4/16M  VRAM 3.7/8M  60FPS`. | Only the outlines of the shapes are left, glowing green and blue on black. On screen: `CPU 0.7ms  GPU 12.6ms`, `RAM 1.0/16M  VRAM 3.7/8M  60FPS`. |

| `3/4 PVR2 COMIC CEL` (`include/hacc/effects/post/cel_ink.h`) | `4/4 PVR2 THERMAL+BLOOM` (`include/hacc/effects/post/thermal.h`) |
| :---: | :---: |
| ![Shader showcase, comic cel](../docs/media/comic-60.png) | ![Shader showcase, thermal and bloom](../docs/media/thermal-60.png) |
| Dark ink lines are drawn around the sphere and the cube, along the sphere's stripes and along the edges of the floor squares. On screen: `CPU 0.7ms  GPU 13.3ms`, `RAM 1.0/16M  VRAM 3.7/8M  60FPS`. | The scene is redrawn in false colour, the way a heat camera shows it: the sky turns magenta, the floor squares turn red and yellow-green, and the sphere's stripes become bands of yellow, violet and magenta. The performance display's box is half see-through, so the magenta sky behind it shows through as purple. On screen: `CPU 0.7ms  GPU 10.2ms`, `RAM 1.0/16M  VRAM 3.7/8M  60FPS`. |

## Anime fight (`examples/anime_fight_60fps/main.c`)

Two cartoon-shaded fighters in a cloud sky, in a 20-second sequence of five acts. The bar at the bottom of each picture names the act.

| `ACT 1: POWER UP & CLASH` | `ACT 2: VOLUMETRIC CLOUD FIGHT` |
| :---: | :---: |
| ![Anime fight, act 1](../docs/media/hacc-fight-clash.png) | ![Anime fight, act 2](../docs/media/hacc-fight-clouds.png) |
| The two fighters meet in a bright flash, with speed lines running out from the middle of the screen. On screen: `CPU 0.4ms  GPU 15.4ms`, `RAM 0.5/16M  VRAM 3.8/8M  60FPS`. | The fighters fly side by side between cloud layers. On screen: `CPU 0.3ms  GPU 15.1ms`, `RAM 1.1/16M  VRAM 3.8/8M  60FPS`. |

| `ACT 4: MEGA FACE PUNCH!` | `ACT 5: CLOUD-SMASH FINISH` |
| :---: | :---: |
| ![Anime fight, act 4](../docs/media/hacc-fight-punch.png) | ![Anime fight, act 5](../docs/media/hacc-fight-knockback.png) |
| A close-up of the punch landing, with a white impact burst. On screen: `CPU 0.3ms  GPU 15.3ms`, `RAM 1.1/16M  VRAM 3.8/8M  60FPS`. | One fighter is knocked far into the distance, inside a ring-shaped shock wave. On screen: `CPU 0.3ms  GPU 14.8ms`, `RAM 1.1/16M  VRAM 3.8/8M  60FPS`. |

There is no picture of act 3 (Ki Blast Counter); the screenshot build does not save one.

## Heavenly warrior (`examples/heavenly_warrior_60fps/main.c`)

An angel with a sword, seen from behind, flies over a sea of clouds towards a floating citadel and fights dark-winged demons. The angel, the demons and the citadel are shaded in flat cartoon colour bands. The clouds come from a block of cloud density that is baked into textures at start-up (`include/hacc/effects/volume/vol_cloud.h`). The white corner marks in the middle of the screen are the aiming reticle.

| Frame 140 (`act1_hero`) | Frame 560 (`act2_combat`) |
| :---: | :---: |
| ![Heavenly warrior, frame 140](../docs/media/hacc-heavenly-act1-hero.png) | ![Heavenly warrior, frame 560](../docs/media/hacc-heavenly-act2-combat.png) |
| The angel banks to the left under a bright sun. The citadel floats on the right and a red rift hangs in the sky. On screen: `CPU 0.4ms  GPU 13.3ms`, `RAM 0.6/16M  VRAM 3.9/8M  60FPS`. | The reticle sits on a demon ahead of the angel, with a second demon in front of the citadel. On screen: `CPU 0.4ms  GPU 13.6ms`, `RAM 1.2/16M  VRAM 3.9/8M  60FPS`. |

| Frame 980 (`act3_clouds`) |
| :---: |
| ![Heavenly warrior, frame 980](../docs/media/hacc-heavenly-act3-clouds.png) |
| The angel flies straight at the citadel with a demon in the reticle and cloud banks on both sides. On screen: `CPU 0.5ms  GPU 13.5ms`, `RAM 1.2/16M  VRAM 3.9/8M  60FPS`. |

## Twin Sun sand planet (`examples/tatooine_bloom_640/main.c`)

A desert homestead under two suns, drawn directly at `640 x 480`. This program is a technical demo. The second picture adds a wide glow around bright areas (bloom, `include/hacc/effects/post/bloom_wide.h`), haze near the ground and film grain.

| Scene with the bloom switched off | Scene with bloom, haze and film grain |
| :---: | :---: |
| ![Twin Sun sand planet, bloom off](../docs/media/twin-sun-sand-planet-raw.png) | ![Twin Sun sand planet, bloom on](../docs/media/twin-sun-sand-planet-bloom.png) |
| On screen: `CPU 6.7ms  GPU 23.6ms`, `RAM 3.0/16M  VRAM 7.6/8M  42FPS`. | The suns and the horizon glow and the picture is grainy. On screen: `CPU 6.7ms  GPU 23.7ms`, `RAM 3.5/16M  VRAM 7.6/8M  30FPS`. |

The 3D models and textures in this scene are by **[rajafauzan on CGTrader](https://www.cgtrader.com/designers/rajafauzan)**. They are not redistributed with HACC.

The settings behind this scene are explained in the [Twin Sun Late Evening Sand Planet Bloom guide](twin-sun-bloom-guide.md).

## Surface materials (`examples/pbr_materials/main.c`)

A cube, a sphere and a crate with rounded edges turn slowly under one light. Each object wears one of five materials: brick, stone, ground, wood, or a painted surface with round dimples. Every material is a list of layers drawn over the object's own triangles, and the bumps are lit for each pixel by the chip's bump mapping, so they brighten and darken as the object turns ([Surface Materials](pbr-materials.md)). The scene is drawn directly at `640 x 480` with `128 x 128` textures. The bar at the bottom left names the set of three materials on screen, from the left object to the right one. The bar at the bottom right lists the buttons: `A:NEXT  B:LIGHT  START:END`.

| `SET 1/5 BRICK STONE GROUND` | `SET 2/5 STONE GROUND WOOD` |
| :---: | :---: |
| ![Surface materials, brick, stone and ground](../docs/media/hacc-pbr-brick-stone-ground.png) | ![Surface materials, stone, ground and wood](../docs/media/hacc-pbr-stone-ground-wood.png) |
| A brick cube, a stone sphere and a ground crate. On screen: `CPU 1.4ms  GPU 7.2ms`, `RAM 1.1/16M  VRAM 3.9/8M  60FPS`. | A stone cube, a ground sphere and a wooden crate. On screen: `CPU 1.4ms  GPU 7.0ms`, `RAM 1.7/16M  VRAM 3.9/8M  60FPS`. |

| `SET 3/5 GROUND WOOD PAINT` | `SET 4/5 WOOD PAINT BRICK` |
| :---: | :---: |
| ![Surface materials, ground, wood and paint](../docs/media/hacc-pbr-ground-wood-paint.png) | ![Surface materials, wood, paint and brick](../docs/media/hacc-pbr-wood-paint-brick.png) |
| A ground cube, a wooden sphere and a painted crate. The paint is one flat orange-red colour; the dimples are a small bump texture repeated across each face. On screen: `CPU 1.3ms  GPU 6.6ms`, `RAM 1.7/16M  VRAM 3.9/8M  60FPS`. | A wooden cube, a painted sphere and a brick crate. On screen: `CPU 1.3ms  GPU 6.1ms`, `RAM 1.7/16M  VRAM 3.9/8M  60FPS`. |

| `SET 5/5 PAINT BRICK STONE` |
| :---: |
| ![Surface materials, paint, brick and stone](../docs/media/hacc-pbr-paint-brick-stone.png) |
| A painted cube, a brick sphere and a stone crate. On screen: `CPU 1.3ms  GPU 6.0ms`, `RAM 1.7/16M  VRAM 3.9/8M  60FPS`. |

## How the pictures are taken

Each demo has a second build that draws a few fixed frames, saves each one to a file on the PC and then returns to the loader. The files travel over the same network link that loaded the program (dcload-ip).

| Program | Make target | Program file in `build/` | File name prefix | Frames it saves |
| --- | --- | --- | --- | --- |
| Shader showcase | `make demo-shot` | `hacc_demo_60fps_shot.elf` | `shader_demo-` | `raw-60`, `neon-60`, `comic-60`, `thermal-60` |
| Anime fight | `make fight-shot` | `hacc_anime_fight_60fps_shot.elf` | `anime_fight-` | `fight-clash`, `fight-clouds`, `fight-punch`, `fight-knockback` |
| Heavenly warrior | `make heavenly-shot` | `hacc_heavenly_warrior_60fps_shot.elf` | `heavenly-` | `act1_hero`, `act2_combat`, `act3_clouds` |
| Twin Sun sand planet | `make tatooine-shot` | `hacc_tatooine_640_shot.elf` | `tatooine-` | `raw`, `bloom` |
| Surface materials | `make pbr-shot` | `hacc_pbr_materials_shot.elf` | `pbr-` | `brick-stone-ground`, `stone-ground-wood`, `ground-wood-paint`, `wood-paint-brick`, `paint-brick-stone` |

1. Pick a folder on your PC and create it. Build the target with `SHOT_DIR` set to that folder as the console sees it, which is a path starting with `/pc/`: for example `make demo-shot SHOT_DIR=/pc/path/to/folder`. The default `SHOT_DIR` in the `Makefile` is a folder on one particular PC, so always set your own.
2. Send the `_shot.elf` file to the console with `dc-tool-ip`, started from the drive that the `/pc/` path points into. The [Setup](setup.md) page covers sending a program.
3. Wait for the program to finish. It saves each frame as a 16-bit `.raw` file named prefix, frame name, `.raw` (for example `shader_demo-raw-60.raw`), and then gives the console back to the loader. The Twin Sun build keeps drawing after its first picture and saves the second one when START is pressed or after 30 seconds.
4. Turn the `.raw` files into PNG pictures with `python tools/shot565.py <files or folder>`. That tool is in the SH4DER-PVR repository's `tools/` folder, not in HACC.

Inside the program, the saving is done by two calls from the SH4DER-PVR network test kit: `sh4der_netshot_files(prefix)` once at start-up, and `sh4der_netshot(name)` after each frame to keep.

For the timing tables behind these scenes, see [Benchmarks](benchmarks.md).
