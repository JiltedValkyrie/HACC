# Shader research pages

These pages work out which shader techniques can run on the Dreamcast's PowerVR chip (Holly) as HACC passes. They cover a shadow map, a set of post-processing and scene effects, a PBR material suite, a review of the cel shading, and an explanation of why some other demos run slowly.

Every pixel is shaded by the PVR, and nothing falls back to the CPU for per-pixel work. Per-vertex and per-draw numbers from the SH-4 (light-space coordinates, a light word) are allowed only in the optional hybrid layer, `include/hacc/hybrid/`. Pages 01 and 03 mark which parts of each design are PVR passes and which are hybrid helpers, and give a fixed-light version that needs no hybrid layer. Hardware laws are in [`../ARCHITECTURE.md`](../ARCHITECTURE.md) and [`../HACC_SPEC.md`](../HACC_SPEC.md). Measured numbers are in [`../../wiki/benchmarks.md`](../../wiki/benchmarks.md).

| Page | What it answers |
|---|---|
| [01-shadow-map.md](01-shadow-map.md) | How to get a true shadow map on Holly, with one recommended design and a pass plan |
| [02-screen-effects.md](02-screen-effects.md) | Thirteen effects (fog, ambient occlusion, god rays, water, heat haze, outlines, rim light, grading, tonemap, grain, motion blur, depth of field) with a Holly plan and a cost for each |
| [03-pbr-materials.md](03-pbr-materials.md) | Ten 256 x 256 materials, how PBR maps onto Holly, formats and video memory |
| [04-cel-shading.md](04-cel-shading.md) | What the existing cel shading and outline code do, what is wrong with it, and eight ranked improvements |
| [05-cloud-ocean-speed.md](05-cloud-ocean-speed.md) | Where the time goes in the SH4DER-PVR cloud and ocean demos, and why HACC's cloud and bloom are fast |
| [06-aica-compute.md](06-aica-compute.md) | What the sound chip (ARM7 and DSP) can do for graphics, how data gets in and out, and how it shares with the sound library |
| [07-stencil-shadows.md](07-stencil-shadows.md) | DOOM 3 style shadow volumes and per-light lighting on Holly modifier volumes: what maps, what does not, the cost per light, and when to pick volumes or the shadow map |
| [08-parallax-mapping.md](08-parallax-mapping.md) | Whether parallax occlusion mapping is possible on the Dreamcast, how steep parallax runs as stacked layers, the cost per covered pixel and the probes |
| [09-pbr-suite-spec.md](09-pbr-suite-spec.md) | Build spec for the ten materials of page 03: textures, palettes, the pass list of each material, light words, VRAM and cost at three target sizes, and the probes to run first |
| [10-doom-corridor-demo.md](10-doom-corridor-demo.md) | Design of the corridor demo: a swinging lantern casting modifier-volume shadows, the lamp glow, the smoke, the model budget and the frame budget at 30 frames a second |
| [11-post-process-volume.md](11-post-process-volume.md) | Post-process volumes in the style of Unreal's: settings blended by camera position, the fixed order of the camera effects, whole-picture looks by table regrade, post-process materials, three presets with their costs |
| [12-material-nodes.md](12-material-nodes.md) | Material nodes for the KOSMOS Designer: pin types, one node for each HACC layer kind, connection rules and compile errors, master material with instances and plug-in functions, compile walk with cost readout, JSON file formats |
| [13-register-stencil.md](13-register-stencil.md) | Counting shadow volumes behind the surface (depth-fail) in the ACC2 blend register: how, the console check, 10 ns per layer-pixel, and the seven-volume limit |
| [15-mip-lod-material-blending.md](15-mip-lod-material-blending.md) | Single-pass PAL8 PBR material blending and mip-band LOD switching on PowerVR2: real Dreamcast hardware measurements, recommended three-preset matrix, visor rules and setup guide |

## Cost model used on every page

All costs are estimates until they are measured on the console.

| Fact | Value | Source |
|---|---|---|
| One full-screen untextured translucent layer at 640 x 480 | 3.1 ms (about 99 million blended pixels a second) | SH4DER-PVR ledger PVR-002 |
| The same layer into 320 x 240, 192 x 144 and 96 x 72 targets | 778 us, 280 us and 70 us | Probe 06, measured |
| One textured bilinear layer at 640 x 480 | 6.3 ms, about twice an untextured one (0.61 ms at 192 x 144) | Measured in the shader and anime-fight demos |
| One stacked point-filtered, paletted punch-through layer | 13.7 us for each 32 x 32 tile (4.1 ms at 640 x 480) | Probe 08, measured in one tile and scaled |
| One layer at other sizes | `0.08 ms + 3.1 ms x pixels / 307,200` (untextured) | Fitted to the first two rows; the 0.08 ms term is not measured |
| Layer counts | `inv`, `shl1`, `add`, `mul`, texture loads: 1. `sub` and a threshold: 3 (invert, add, invert) | `include/hacc/math/blend_alu.h` |
| A render pass cut to its own tiles | No 3.2 ms floor | SH4DER-PVR PVR-092 |

The pages differ slightly in the per-pixel figure they use (10 to 14 ns a pixel-layer). The spread is within what the fit allows. Replace the model with measured numbers when the first probes run.

Rule that falls out of the model: do effects that need many layers in a small render target, then stretch the result up once. At 640 x 480 each extra layer costs 3.1 ms, so nothing with more than two layers fits there.

## Results in one place

| Job | Recommendation |
|---|---|
| Shadow map | One sun. A 128 or 256 map drawn through a depth ramp, a twelve-layer compare in a half-size target, one multiply layer. About 1.7 ms at 192 x 144. Modifier volumes for characters. Four probes first |
| Effects | Free first: depth fog by fog table, grading by the present quad and the clamp, depth of field by mip bias. Then low-resolution effects at 192 x 144 or 320 x 240 |
| PBR | The bump unit is a one-light per-pixel lighting engine. Start with albedo plus bump multiply for wood, stone, brick, fabric, ground and skin |
| Cel shading | Fix the one-diagonal ink blur first. Then take ink from depth and bake the outline hull |
| Sound chip compute | The G2 bus (about 5 MB/s each way) kills per-frame vertex, texture and shadow work. Keep two uses: free sound RAM as a cold texture store fed to video memory by background DMA, and audio-driven visuals from a DSP output register |
| Stencil-style shadows | Holly counts volume faces by parity (depth-pass only), so the camera inside a volume or a volume across the near plane needs clipping and caps on the SH-4. Two-parameter polygons with a bump light word in either set are measured exact, so one light costs 2 layers. Use volumes for a few close casters and point lights, the shadow map for a sun |
| Parallax mapping | Exact POM is not possible (no dependent texture read). Steep parallax is: one layer per step, a 4-bit height texture, one palette bank per layer as the compare, drawn deepest first so the nearest hit wins, with faded edges between steps. 0.13 ms (hard, measured in one tile) to 0.21 ms (soft, estimate) per layer per 10,000 covered pixels: 8 steps over a crate side (5 percent of the screen) cost 1.7 to 2.6 ms |
| Cloud and ocean speed | The slow demos spend their time on the SH-4, ray-marching clouds and recomputing a 23,000-triangle sea. HACC's cloud and bloom run at about 6,000 pixels a layer |
| PBR build spec | Every material is the same mesh drawn once per layer: an opaque base, then translucent layers at depth compare `GEQUAL` with automatic sorting off. The highlight chain runs in R0 and the lit albedo in ACC2. Light word is one per triangle, not interpolated. A material costs only for the pixels its mesh covers: 0.10 ms (untextured) or 0.21 ms (textured) per layer per 10,000 covered pixels, plus the mesh sent once per layer. A crate over 5 percent of the screen costs about 0.65 ms, a character over 15 percent about 2.4 ms, a corridor wall over 40 percent about 5.2 ms |
| Corridor demo | Moving lantern, modifier-volume shadows with two-parameter polygons, a baked-slice smoke cloud with a sprite fallback, a lamp glow of three additive quads. 30 fps at 640 x 480 is estimated at 23 to 25 ms of PVR time and 10 to 19 ms of SH-4 time |
| Post-process volumes | A volume blends a few settings on the SH-4 each frame. No look-up table on the finished picture is possible (palette textures are always twiddled), so looks regrade the palettes, VQ codebooks, light and fog colours, with no pixel layers, and two looks cross-fade by a table blend. Gain above 1 needs no render target (a boost blend, up to x2 a layer). Chromatic aberration is 3 textured layers. Presets in a 320 x 240 target: cheap 6.6 ms, standard 13.2 ms, cinematic 16.6 ms, each including the 6.3 ms stretch |
