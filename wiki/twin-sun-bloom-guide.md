# Twin Sun Late Evening Sand Planet Bloom

This guide explains how the desert demo with two suns is built, and which settings give it its look. The demo is `examples/tatooine_bloom_640/main.c`. It draws a homestead dome and moisture vaporators on a sand plain at the full `640 x 480` screen size, with a soft glow around the suns and the horizon. That glow is called bloom, and it comes from `include/hacc/effects/post/bloom.h`.

The page is for a programmer who wants to run the demo, or to reuse its bloom settings in a scene of their own. You will learn:

- how to build and run the demo,
- how the translucent list adds the glow,
- every setting the demo uses, in tables you can copy from,
- the mistakes that are easy to make.

The pictures and six-pass timings on the benchmark page cover a separate workload.

## What it looks like

Both pictures were captured from a retail Dreamcast at `640 x 480`.

| Raw Scene (Bloom + Film Grain Off) | Twin Sun Late Evening Bloom + Mist + Film Grain (`29.9 FPS`) |
| :---: | :---: |
| ![Twin Sun Sand Planet Raw](../docs/media/twin-sun-sand-planet-raw.png) | ![Twin Sun Late Evening Sand Planet Bloom](../docs/media/twin-sun-sand-planet-bloom.png) |

## Model credit and asset policy

- **3D models and PBR textures:** the homestead dome, the moisture vaporators and the desert source artwork in these captures are by **[rajafauzan on CGTrader](https://www.cgtrader.com/designers/rajafauzan)**.
- **No redistribution:** this repository contains no third-party 3D models, no textures and no baked headers. The folders `third_party/` and `build/` are ignored by git.
- **You bring the model pack:** the demo only builds when you have placed your own copy of the pack on your machine, as the next section describes.

## Building and running the demo

You need the Dreamcast toolchain and the pinned dependencies first. [Setup](setup.md) covers both.

1. Put the model pack in `third_party/assets/3d/tatooine/`. The build expects the file `tatooine-lite-pack.obj` there, and a `TEXTURE/` folder with the pack's `BaseColor`, `Normal`, `Height`, `Roughness` and `Metallic` PNG files for the building set `BLD_SP_01` and the prop set `PRP_SP_01`.
2. Make sure your Python has `numpy`, `Pillow` and `pyfqmr`. The converter, `tools/bake_tatooine.py`, needs all three. If the Python that `make` finds does not have them, name another one with `make tatooine PYTHON=/path/to/python`.
3. Run `make tatooine`. This does two things:
   - It runs the converter, which writes `build/tatooine_baked.h`. That header holds six meshes as triangle strips, three textures (two `512 x 512` and one `256 x 256` sand texture, all RGB565) with the lighting detail already painted in, and the points the spinning parts turn around.
   - It compiles `build/hacc_tatooine_640.elf`.
4. Send the program to the console as [Setup](setup.md) describes, for example `dc-tool-ip -t <console-ip> -x build/hacc_tatooine_640.elf`.

`make all` builds this demo too, so it needs the baked header as well. The converter only runs again when `tools/bake_tatooine.py` is newer than the header.

### Buttons

| Button | What it does |
| --- | --- |
| A | Toggles bloom while keeping the other effects unchanged. |
| B | Shows and hides the performance display in the top-left corner. |
| X | Freezes or resumes the camera, animation and film grain. |
| START | Quits to the loader. |

For matching photos, press X to freeze the view and B to hide the display. Photograph
the scene, press A, let the glow settle for several frames, then take the second photo.
Bloom starts enabled.

The startup GPU row compares eight frames per setting with the same view and no HUD.
OFF and ON show the means in milliseconds. ADD shows the increase, floored at zero.
The live graphs track the current mode. Read timings on the console.

### The screenshot build

`make tatooine-shot` builds `build/hacc_tatooine_640_shot.elf` for dcload.
It saves two views at the same scene time with the HUD hidden. The first has bloom off
and the second has bloom on. Both use the same grain and lighting. Set `SHOT_DIR` to
the screenshot folder. After capture the demo measures the animated scene for 30 seconds
or until START. Use the interactive `tatooine` target for an SD card.

For a Flycast preview, enable framebuffer emulation and per-pixel transparency sorting.
The DirectX 11 per-pixel renderer supports the secondary accumulation buffer. The regular
DirectX 11 renderer can wash out the image even with framebuffer emulation enabled.

## How a frame is built
The demo draws one scene. [Screen bloom](bloom.md) uses depths 36 to 41 and tint `0xff503828u`.
Only the area between (224, 64) and (512, 320) around the two suns receives bloom.
The other effects cover their normal areas.

## Settings

All values below are the ones in `examples/tatooine_bloom_640/main.c`. Colours are written as `0xAARRGGBB`. Screen positions are in `640 x 480` pixels. Depth values (`z`) only decide what is drawn in front of what: a larger number is nearer the viewer.

### Sky, fog and suns on the screen

| Item | Value |
| --- | --- |
| Sky colours at rows `0`, `195`, `356`, `480` | `0xffd2849au`, `0xfff0bcc8u`, `0xfffeece8u`, `0xff1e100cu` |
| Fog colour | `pvr_fog_table_color(1.0f, 0.98f, 0.84f, 0.84f)` |
| Fog range | `pvr_fog_table_linear(10.5f, 58.0f)` |
| Extra brightness at the upper sun (`sh4der_torch_boost_mesh_core`, header `hdr_torch[1]`, `z = 45.0f`) | centre `(332, 146)`, extent `165 x 140`, core `0.40`, colour `(0.80, 0.68, 0.30)` |
| Extra brightness at the horizon dip (`z = 46.0f`) | centre `(380, 326)`, extent `210 x 92`, core `0.52`, colour `(0.86, 0.72, 0.28)` |
| Sharp upper sun disc (`z = 47.0f`, `40` segments) | radius `43`, inner edge at `0.94` and outer edge at `1.03` of the radius, colours `0xffffffffu`, `0xfffffce8u`, `0x00ffead0u` |
| Sharp lower sun disc (`z = 47.0f`, `40` segments) | radius `32`, same edges, colours `0xfffff4e2u`, `0xffffe4c8u`, `0x00ffcab4u` |
| Cloud wisps across the lower sun (`z = 47.5f`) | three soft ovals that sway sideways by `4.0f * sin(0.25f * t)` pixels |

Both settings draw the sharp discs, hotspots and wisps at the same depths.

### Lighting the dome and the near vaporator

The three largest meshes are lit by two lights: the sun, which sits behind them, and a weaker fill light from above on the other side, which keeps the front faces from going black. The brightness of a vertex is `ambient + sun + fill`, capped at 1, and the chip multiplies it by the header's face colour (the tint).

| Light | Direction (world space) |
| --- | --- |
| Sun | `(0.34, 0.48, 0.81)` |
| Fill | `(-0.26, 0.84, -0.47)` |

| Mesh | Sun strength | Fill strength | Ambient | Tint |
| --- | --- | --- | --- | --- |
| Dome stucco | `0.84` | `0.38` | `0.14` | `(1.00, 0.78, 0.68)` |
| Dome metalwork | `0.68` | `0.34` | `0.16` | `(0.92, 0.74, 0.68)` |
| Near vaporator | `0.62` | `0.34` | `0.16` | `(0.92, 0.74, 0.68)` |

The two vaporators on the horizon and the four spinning parts use the sun alone, sent with `ksma_meshr_lit_send_ta`. The far vaporators use sun strength `0.24` and ambient `0.18`.

### Mist and blowing sand

The mist is two banks of flat, see-through slices from SH4DER-PVR (`sh4der_mist`): one far away along the horizon and one low on the ground near the camera. Both use one `64 x 64` ARGB4444 noise texture (8 KB of video memory, noise seed `7`, bilinear filtering).

| Setting | Horizon dust bank | Near ground haze bank |
| --- | --- | --- |
| `z` (distance to the bank) | `12.2` | `2.2` |
| `depth` | `32.0` | `8.8` |
| `half_width` | `26.0` | `9.5` |
| `tile` | `10.0` | `6.5` |
| `base_y` to `top_y` | `-0.18` to `2.40` | `-0.50` to `0.62` |
| `feather` | `2.00` | `0.58` |
| `slices` | `4` | `3` |
| `opacity` | `0.38` | `0.40` |
| `near_fade` | `4.2` | `0.9` |
| `drift` | `0.03` | `0.055` |
| `seethe` | `0.04` | `0.03` |
| `seed` | `11` | `29` |
| Colour | `(0.99, 0.83, 0.77)` | `(0.95, 0.74, 0.66)` |

Blowing sand is 28 thin see-through streaks between distance `2.6` and `21.1`, colour `0x00e0b694u`, with alpha from `0x12` to `0x26`.

### Film grain, camera shake and spinning parts

| Item | Setting |
| --- | --- |
| Film grain (`sh4der_lens`) | `sh4der_lens_grain_make(&film_grain, SH4DER_LENS_GRAIN_TILE, 1, SH4DER_LENS_GRAIN_SEED, SH4DER_LENS_GRAIN_MONO)`: a `64`-texel tile, moved with `SH4DER_LENS_MOVE_JUMP`. Drawn at `z = 100.0f` with amplitude `0.08f` and `neutral = 0`. |
| Performance display | Drawn last, at `z = 200.0f`, in front of the grain. |
| Camera shake (`compute_handheld_shake`) | Three sine waves of unrelated speeds on each axis. The view moves by at most `0.41` pixel sideways and `0.26` pixel up and down; the camera position moves by `0.012` and `0.008` world units for each pixel. |
| Spinning parts | Four: the wind vane on the dome and the wind cups on each of the three vaporators. Each turns around its own pivot with `shz_xmtrx_translate(spin_px, spin_py, spin_pz)` followed by `shz_xmtrx_rotate_y(spin_angle)`. |

### Sending the geometry

| What | How it is sent |
| --- | --- |
| Dome, vaporators, spinning parts | Baked triangle strips, with headers made by `sh4der_dense_lit_header`. The chip stores these strips in pieces of six triangles, which takes less of its vertex memory. |
| Sand and horizon ridge | Long strips built each frame. Their headers (`hdr_sand`, `hdr_ridge`) get the same six-triangle setting from `sh4der_dense_strip6`. |
| Sand, shadows under the dome and vaporator, blowing sand, mist | Each point goes through the SH-4's transform matrix (`load_point_matrix`, then `project_point`), the same way the mesh vertices do. |
| Vertex memory guard | Reserve `HACC_BLOOM_ENTRIES` before budgeting geometry. |

## Preparing the next frame while the chip draws

The dome stucco, the dome metalwork and the near vaporator have 16,223 vertices between them. Transforming and lighting them is the most expensive work the SH-4 does, so the demo does it while the chip is busy drawing:

1. Finish the scene with `sh4der_pvrx_scene_finish()`. The chip starts drawing.
2. At once, call `prepare_hero_frame(&next_full)` with the camera of the **next** frame. It transforms and lights the three meshes into buffers in RAM (about 507 KB, aligned to 32 bytes), using `SHZ_PREFETCH` and `shz_dcache_alloc_line` to keep the memory traffic low.
3. Call `sh4der_pvrx_wait_idle()` to wait for the chip.
4. In the next frame, copy the ready vertices to the chip with `shz_sq_memcpy32_1`, 32 bytes at a time.

How much time this hides behind the chip's drawing is recorded on the [Benchmarks](benchmarks.md) page.

## Pitfalls

1. Keep depths 36 through 41 clear of other translucent layers.
2. **Read the end-of-strip flag as an integer.** In a baked mesh record the flag is bit 0 of word 3 (`KSMA_MESHR_EOL_BIT` is the mask `1u`, not a shift count). Read the word as `uint32_t`, mask it, then shift it into place: `(p[3] & KSMA_MESHR_EOL_BIT) << KSMA_MESHR_EOL_SHIFT`. Reading it as a `float`, or shifting right, loses the flag and joins separate objects with stray triangles.
3. **Simplify thin detached parts one piece at a time.** The converter reduces the triangle count of each mesh. For the spinner blades it does this for each connected piece separately and keeps the open edges (`decimate_part_per_component`, `preserve_border=True`). Simplifying them as one mesh collapses whole blades.
4. **Watch the full-screen see-through layers.** Every layer that covers the whole screen costs drawing time. Keep the film grain at `neutral = 0`, which draws one full-screen layer instead of two (about `3.5 ms` of chip time saved), and keep the mist at 7 slices or fewer across both banks at `640 x 480`.
5. **Keep the performance display in front.** The film grain is at `z = 100.0f` and `hacc_hud_draw` at `z = 200.0f`. If the grain moves in front, the numbers get grainy.
6. **Editing the converter triggers a new conversion.** If `tools/bake_tatooine.py` is newer than `build/tatooine_baked.h`, the next build runs the converter again, and that needs the model pack and the Python packages listed above.
