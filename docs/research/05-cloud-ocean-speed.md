# Where the time goes: SH4DER-PVR cloud and ocean against HACC cloud and bloom

Purpose: explain why the SH4DER-PVR demos are slow. Not a design to copy: HACC stays PVR-only.
All SH4DER-PVR numbers are estimates unless marked measured. No console timing of the cloud march exists
(sh4der-pvr wiki/open-questions.md:219, Q51). The ocean's own source says the full-quality look runs at
8 frames a second (demo/ocean.c:257).

## Fill-rate yardstick (measured, sh4der-pvr wiki/hardware/ledger-pvr.md:36)
One full-screen translucent layer at 640 x 480 costs about 3.11 ms (307,200 px), so Holly blends about 99 Mpx/s.
Opaque textured full screen is about 2.0 ms (wiki/research/apex-render.md:135).
Rule used below: GPU ms = pixels x layers / 99,000.

## HACC cloud (examples/anime_fight_60fps, benchmarks.md section 1)
- Renders at 96 x 64 = 6,144 px into a render texture (anime_fight_60fps/main.c:39, :1147-1155), then the picture is
  drawn up to the screen as one texture.
- Layers in hacc_fx_vol_cloud_emit (vol_cloud.h:622-646): 1 opaque + noise add 1 + subtract 3 + double 1 + sun-side
  load 1 + add 1 + subtract 3 + multiply 1 + sky add 1 = about 13 (the subtract is 3 layers: ARCHITECTURE.md section 3.2).
- Fill estimate: 6,144 x 13 = 79,900 px-layers = 0.81 ms. Measured: 1,557 us GPU, 49 us SH-4 submit
  (benchmarks.md). The 2x gap is per-polygon and tile setup, bilinear texture fetch and the render-texture write-out.
- The SH-4 sends about 13 rectangles (13 x 32-byte store-queue packets, a few hundred bytes). No per-pixel SH-4 work.

## HACC bloom (benchmarks.md section 5, bloom_wide.h)
- Passes 0 to 4: 96x64, 48x32, 24x16, 12x8, 48x32 = 6,144 + 1,536 + 384 + 96 + 1,536 = 9,696 px per layer set.
  Measured 1.33 ms total GPU for the five passes. Tiny render textures make it cheap.
- The expensive part is the final 640 x 480 pass: 22.29 ms GPU (HUD discount 472 us), about 7 full-screen layers
  (22.29 / 3.11). The whole demo runs 29.9 FPS, not 60.
- Raw 640 x 480 pass alone: 11.48 ms GPU (about 3.7 layers). The anime fight present pass: 6.17 ms (about 2 layers).

So: HACC is fast when the work runs at 96 x 64 to 192 x 144 and is then upscaled, and slow (22 ms) when it runs
at native 640 x 480. HACC pays the same 3.1 ms per full-screen layer as anyone.

## SH4DER-PVR cloud volume (demo/cloudvolume.c, include/sh4der_cloudvolume.h)
- What it does: the SH-4 ray-marches every pixel of a small buffer (default 128 x 96, up to 256 x 192; presets
  at demo/cloudvolume.c:102-110) with 16 steps (up to 64 with 3 light samples in CINEMA), then packs the result
  into a texture (cv_pack) and uploads it with pvr_txr_load (:773-774) before the PVR draws one quad.
- Per-ray cost constants in the demo's own cost model (cloudvolume.c:826-832): ray set-up 110 cycles, each march
  sample 42 (empty-air skip 16, hit 38, noise read 52), per pixel pack 14. SH-4 runs at 200 MHz.
- Estimate, 128 x 96, spread 2 (half the pixels per frame), 16 steps: 6,144 rays x (110 + 14 + 16 x ~45)
  = about 5.2 M cycles = about 26 ms. Spread 1 doubles it (about 52 ms). The 256 x 192 CINEMA preset with 48 steps and
  3 light samples is far beyond one frame (estimate: several hundred ms). The page says it itself:
  "The march is where this effect spends its processor time" (wiki/effects/cloudvolume.md, Pitfalls).
- The demo also draws a sea under the clouds (SEA A and C): the full ocean mesh is recomputed by the SH-4 and then
  every vertex is rotated by the roll in a second loop (cloudvolume.c:722-731), on top of the march.
- PVR side: a sky mesh, the water (opaque, fog table), then translucent: streak layer, one cloud quad turned by roll,
  sun, HUD. About 1 to 3 full-screen translucent layers = about 3 to 9 ms (estimate). The PVR is not the limit.
- Order of work per frame (cloudvolume.c:725-799): march + pack, build sky, update sea, THEN
  sh4der_pvrx_wait_idle (:771), THEN the texture upload (:773), THEN submit. The march of frame N does overlap
  the PVR render of frame N-1, but the texture upload cannot start until the PVR finishes N-1, and the PVR cannot
  start N until the upload and submit are done. Frame time is roughly SH-4 march time + upload + submit; the PVR
  is idle for most of it. Target 24 fps (CV_FRAME_US 41,667, :91); an AUTO lock steps to slower
  field counts when work does not fit (:741-746).
- Texture upload per frame: 64 KB (PAL8 256 x 256) or 128 KB (RGB565). Small next to the march.
- Overdraw: the PVR is a tile deferred renderer, opaque overdraw is free; translucent overdraw is what costs.

## SH4DER-PVR ocean (demo/ocean.c, ocean_scene.h, OCEAN.md, include/sh4der_water.h)
- Original mesh: 120 x 96 quads = 23,040 triangles, 11,737 vertices, rebuilt on the SH-4 every frame
  (OCEAN.md: "every vertex is recomputed each frame"). Per vertex the SH-4 does four swell sines, three ripple
  waves, normal, Fresnel, reflection UV, crest transmission, sun visibility.
- On top of that the SH4DOW sweep: a 112 x 144 cell (16,128 cells) heightfield sweep towards the sun each frame.
  The doc's host-ratio table gives the scene update cost: 100 % with SH4DOW on versus 46.4 % with it off at the
  full mesh (OCEAN.md, table in the Presets section). So the shadow sweep alone is over half of the CPU work.
- Triangle data to the TA: about 885 KB strips + 77 KB sky per frame (OCEAN.md estimate, 3,840 six-triangle blocks
  x 236 B + 384 sky blocks x 204 B), about 962 KB through the TA. TA buffer is 1,536 KB x 2.
- PVR work is small: two opaque textured, fogged meshes (PVR-009: 4,080 opaque triangles spread over the screen
  = 588 us, so 23,040 about 3.3 ms), opaque screen fill about 2 ms, optional halo 1 translucent layer about 3.1 ms.
  Estimate about 6 to 9 ms. The PVR is not the limit.
- Stated by the authors: "the QUALITY look is 8 frames a second" (ocean.c:257); the timed run drops to the
  PERFORMANT preset (2,016 triangles, SH4DOW off) for that reason. OCEAN.md says a stable 33.3 ms is not
  measured. Q38 in open-questions.md is still open.
- Ocean wait pattern (ocean.c:296-307): scene update on SH-4, then wait_idle, then optional env upload, then
  submit. Same serial shape as the cloud.

## Verdict on the guess that HACC is fast because the PVR never waits on the SH-4
"HACC is fast because the PVR never waits on the SH-4." Mostly the wrong cause, with a true piece inside it.

1. The true piece: in the SH4DER demos the PVR does wait on the SH-4. The SH-4 spends most of the frame (an
   estimated 26 ms for the cloud march, most of 125 ms for the ocean) producing pixels or vertices, and the
   PVR, which would finish in 3 to 9 ms, sits idle until the data arrives. HACC removes that: the SH-4 only sends
   a few dozen rectangles (49 us submit for the cloud, 339 us for the arena).
2. The real cause is where the pixels are made. SH4DER builds a cloud with the SH-4 (per-pixel ray marching, 16+
   steps) and a sea with the SH-4 (per-vertex shading of 11.7k vertices, plus a 16k-cell shadow sweep). The SH-4
   has about 200 M cycles a second against Holly's 99 M blended pixels a second, so per-pixel work on
   the SH-4 is a bad trade. HACC lets Holly's blend unit do the per-pixel work.
3. The second cause is size. HACC cloud and bloom run at 96 x 64 and similar, about 6k pixels per layer, then
   upscale. One 640 x 480 layer is 307k pixels, 50 times more. HACC's own native 640 x 480 bloom pass takes
   22.29 ms (benchmarks.md section 5), so HACC is not fast when it works at full resolution.
4. Overlap is not the difference. HACC's SH-4/PVR overlap (ARCHITECTURE.md section 6) hides 1.57 ms of SH-4 work.
   That helps, but it is tiny next to a 26 ms march. SH4DER also overlaps the march with the previous frame's
   render; its problem is that the march is longer than the render, so overlap cannot hide it.

Short form: guess is partly right in direction (the SH-4 is the bottleneck in SH4DER) but wrong in mechanism.
Cause 1: SH-4 per-pixel and per-vertex work. Cause 2: small render textures in HACC.

## Limits of this note
- No SH4DER cloud march time exists on a console; 26 ms is an estimate from the demo's own cycle constants.
- Ocean 8 fps is from a source comment, not a recorded measurement.
- HACC layer counts are by reading vol_cloud.h, not by profiling.
