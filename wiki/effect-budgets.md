# PVR effect budgets for games

Start with **10% of the frame for all optional effects combined**. Keep 75% for the
base scene and 15% for variation and presentation. These are planning targets for a
60 Hz display. Measure each game on a Dreamcast before shipping a preset.

| PVR time per displayed frame | 60 FPS | 30 FPS |
| --- | ---: | ---: |
| Display interval | 16.67 ms | 33.33 ms |
| World, actors, required lighting, shadows, transparency and HUD | 12.50 ms | 25.00 ms |
| All optional effects together | 1.67 ms | 3.33 ms |
| Reserve for variation and presentation | 2.50 ms | 5.00 ms |
| Target total GPU time including effects | 14.17 ms | 28.33 ms |

At other refresh rates, use the actual number and duration of display intervals.
Keep a separate SH-4 budget for simulation, animation, sound, streaming and submission.
The CPU and PVR can overlap. Check elapsed time between page flips as well as both
work times. A late render start or a delayed completion event can miss a flip.

## Choose a preset

1. Run the busiest gameplay route with optional effects off. Include foliage, particles
   needed for gameplay, moving actors, camera turns and the shipping HUD.
2. Use the 99th percentile of base GPU time to estimate available headroom.
   Subtract it from the target total. Floor at zero and cap at the optional effects budget.
3. Spend up to half that allowance on the most visible effect. Share the remainder
   among the others. Make each effect cheap to skip before submitting any geometry.
4. Measure the complete preset on the same route. Check the worst frames and missed
   flips individually. A percentile can hide a recurring hitch.

| Example base GPU time | Target | Available for all optional effects |
| ---: | ---: | ---: |
| 11.00 ms | 60 FPS | 1.67 ms |
| 13.50 ms | 60 FPS | 0.67 ms |
| 26.00 ms | 30 FPS | 2.33 ms |
| 29.00 ms | 30 FPS | 0 ms. Reduce base work to recover the reserve. |

A title can deliberately give an effect more time if measured base work leaves space.
Keep the reserve until the full preset passes the worst-case route.

## Estimate work before measuring

Track both shaded area and geometry in the tile lists. These counts help compare
designs. Neither converts to a fixed number of milliseconds.

* **Shaded area.** Sum each layer's covered pixels, including overlap, and divide by
  screen pixels. Four layers over a quarter of the screen equal one screen of work by
  area. Count every texture tap submitted as a layer and include intermediate targets.
  Texture filtering, blending, depth rejection and memory traffic change the cost.
* **Tile coverage.** Count the 32 by 32 tiles touched by each submitted shape and sum
  over shapes. Also check the busiest tile. A 2-pixel-wide strip covering 480 lines
  crosses 15 tile rows. Sixteen such strips can cross the same tile in one layer.
  This is a geometric estimate. Clipping, triangle subdivision and PVR binning affect
  the actual list sizes.
* **Storage.** Reserve TA records for headers and vertices before budgeting world
  geometry. Check object list overflow separately. Include texture pitch, guard rows,
  extra buffers and temporary targets in peak VRAM. Measure the worst map transition.

For example, 960 full-height two-pixel strips at 640 by 480 give about 14,400
strip-to-tile intersections before the flat layers. The [twin-sun demo](twin-sun-bloom-guide.md)
uses 36 textured spans inside a tile-aligned 288 by 256 region, about 288 intersections.
Its six layers cover 1.44 screens by area. This reduction depends on the bounded region.
The same six layers across the entire screen still cover six screens.

## Implementation priorities

| Decision | 60 FPS starting point | 30 FPS starting point |
| --- | --- | --- |
| Grade | Use material colour or fog where compatible | Combine compatible grades in one draw |
| Bloom and shafts | Bound visible sources | Expand coverage after measuring total cost |
| Smoke and haze | Limit overlap in dense tiles | Add detail near visible silhouettes |
| Reflections | Reuse a completed target | Reduce size or update rate and check peak cost |

Start with existing scene lists. Keep optional work out of the render-done path.
When a source is late, reuse a safe completed source or skip the effect. Never sample
the active destination. An effect refreshed every fourth frame must still fit on
the frame that refreshes it. Avoid scheduling several expensive updates together.

Prefer large contiguous shapes and interpolated vertex weights where the image allows.
Wider sampling can lose thin highlights. Compare stills and camera motion before
accepting that trade. Restricting bloom to known sources also excludes unexpected
highlights elsewhere in the image.

## Choosing HACC or SH4DER-PVR

Both libraries send work to the PVR. SH4DER-PVR also offers effects whose inputs,
geometry or texture data are prepared on the SH-4. Budget the CPU preparation, the
PVR draw, memory and any transfer separately. A software-driven effect still needs
PVR time to display its result.

| Desired result | HACC starting point | SH4DER-PVR alternative | Budget and limitations |
| --- | --- | --- | --- |
| Glow around known lights | `effects/post/bloom.h` | `sh4der_bloom.h` mesh halos | SH-4 builds vertex levels. PVR blends geometry. No scene readback. It covers selected sources. |
| Glow from the rendered scene | `effects/post/bloom.h` | `sh4der_glow.h` and `sh4der_frame.h` | SH-4 reads and processes a sampled screen grid, builds maps and uploads textures. PVR draws the glow. Budget readback, upload and temporal feedback. |
| Exposure and colour grade | `effects/post/lut/virtuous_glare_lut.h` | `sh4der_look.h` | SH-4 evaluates the scene and solves the grade. PVR applies the result. Budget any screen sampling and screen layers. |
| Sun shafts | `effects/volume/canopy_shafts.h` | `sh4der_shafts.h` | SH-4 prepares a shade map. The PVR draws it. Its 128 by 64 texture needs 16 KiB VRAM. Budget map preparation and upload. |
| Depth of field | `effects/post/dof_depth.h` | `sh4der_dofmip.h` or `sh4der_focus.h` | Mip bias softens suitable mipmapped textures. Focus uses a separate image and mask. Neither provides the same per-pixel scene blur. |
| Volumetric haze | `effects/volume/vol_cloud.h` | `sh4der_mist.h` or `sh4der_cloudvolume.h` | Sheets and baked clouds shift work toward preparation and transparent geometry. Limit overlapping slices and account for texture memory. |
| Thermal or night vision | `effects/post/tac_thermal.h` | `sh4der_visor.h` | The visor uses a small source image and effect textures. Budget source acquisition, processing and upload alongside the overlay. |
| Surface lighting | `effects/material/pbr_material.h` | KOSMOS Maths normal lighting with SH4DER-PVR | SH-4 lights vertices and submits geometry. PVR interpolates their colours. Detail depends on mesh density and light count. |
| Screen grain or vignette | HACC post layers | `sh4der_lens.h` or `sh4der_film.h` | Budget texture preparation and translucent screen coverage. Combining compatible overlays can reduce draw work. |

Use the library pages for setup, ownership, update order and measurements. Start at
the [SH4DER-PVR effect index](../../../SH4DER-PVR/wiki/effects/README.md) and
[HACC effect documentation](documentation.md). The mesh halo cannot extract
unexpected bright pixels. Mip-based depth of field changes material texture detail.
Choose these when those visual differences suit the scene.

For a hybrid preset, first measure the base scene. Add one candidate at a time and
record SH-4 time, PVR time, transfer time, memory and presentation intervals.
Compare the complete preset on the same hardware route. Update-rate reductions can
lower average CPU work while leaving a refresh-frame spike. Never assume that moving
work to the SH-4 makes it free or that the CPU and GPU remain overlapped.

## Verify the cost

Use the same camera, animation, lighting, grain and HUD for both runs. Warm up texture
history after toggles. Record GPU time with the effect off and on, CPU submission time,
scene waits, flip intervals, TA errors and peak memory. Keep screenshot transfers and
debug printing outside measured windows. Repeat with every effect enabled together.

If the combined preset misses presentation deadlines, reduce coverage first, then
overlap and taps. Disable the least important effect if needed. Pick a stable preset
per scene. For adaptive settings, downgrade on sustained pressure and require a longer
period of spare time before restoring quality.

Use [console benchmarks](benchmarks.md) for workload examples. Flycast can check the
picture with framebuffer emulation and per-pixel sorting enabled. Its GPU timings
cannot establish a Dreamcast budget.
