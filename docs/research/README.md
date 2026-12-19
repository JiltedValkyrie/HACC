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

## Cost model used on every page

All costs are estimates until they are measured on the console.

| Fact | Value | Source |
|---|---|---|
| One full-screen translucent layer at 640 x 480 | 3.1 ms (about 99 million blended pixels a second) | SH4DER-PVR ledger PVR-002 |
| The same layer into a 320 x 240 target | 0.77 ms | PVR-004 |
| One layer at other sizes | `0.08 ms + 3.1 ms x pixels / 307,200` | Fitted to the two rows above and to the HACC cloud pass |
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
| Cloud and ocean speed | The slow demos spend their time on the SH-4, ray-marching clouds and recomputing a 23,000-triangle sea. HACC's cloud and bloom run at about 6,000 pixels a layer |
