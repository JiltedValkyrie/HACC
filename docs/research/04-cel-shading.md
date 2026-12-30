# Cel shading and outlines on Holly: review and improvements

Who this is for: anyone working on toon looks in HACC. Costs are estimates until measured on the console.

Rule: shading and outlines must be HACC passes only. No SH-4 per-vertex or
per-face shading, no CPU fallback. Everything below is rated by what the PowerVR can do alone.

## 1. What exists

| Piece | File:line | What it does | PVR only? |
|---|---|---|---|
| Three-band ramp and rim | `include/hacc/effects/material/cel_shade.h:82-99` (`hacc_cel_shade_rgb`) | The SH-4 picks a band colour from N.L and a rim colour from N.V, one colour per vertex or face | No. SH-4 shading |
| Palette ramp | `cel_shade.h:109-147` (`hacc_fx_cel_lut_*`), `math/lut_pal.h:128-141` (`hacc_lut_fill_cel`) | An 8-bit paletted texture drawn through a grey stepped palette bank | Yes, but unused (see bugs) |
| Inverted-hull outline | `material/cel_outline.h:34-41` (`hacc_outline_extrude_vtx`), `:50-74` (headers) | The SH-4 pushes each vertex along its normal. Headers cull clockwise faces | Extrusion is SH-4 work |
| Screen ink | `post/cel_ink.h:79-118` | Scene minus a three-tap blur, times 2 or 4 (the ink gain), inverted and multiplied onto the scene in two layers or in one. Then a glow pass, skipped when the glow threshold is white | Yes |
| Neon edge | `post/neon_edge.h:47-66` | Same edge maths, tinted | Yes |
| Step comparator | `math/compare.h:28-54` | Inverted colour clamp: a step | Yes, never used for toon |

Demo use: `anime_fight_60fps` draws flat colours per triangle with `PVR_SHADE_FLAT`
(`main.c:330`) and runs `hacc_fx_cel_ink_emit` as pass 2 (`main.c:1315`), with ink gain 2X
and the one-layer multiply.
`heavenly_warrior_60fps` calls `hacc_cel_shade_rgb` per face (`main.c:407`) and builds its
outline with `hacc_outline_extrude_vtx` per cube corner (`main.c:570`). Both are SH-4 shading
and SH-4 extrusion, so both break the new rule. `shader_demo_60fps` uses `cel_ink` only,
with ink gain 4X, the two-layer multiply and a white bloom threshold (`main.c:472`).

## 2. What it costs (from `wiki/benchmarks.md`)

In the anime fight `cel_ink_emit` is 1 opaque layer plus 13 translucent layers: 3 blur taps,
3 for the subtract, 1 doubling, 1 multiply and 5 for the glow (count from `cel_ink.h:90-117`).
It ran at 192 x 144 (27,648 px) in 5,954 us. That is 5,954 us / (27,648 x 14) = 15.4 ns per
pixel per layer, including the pass overhead. The estimates below use 14 ns per pixel-layer,
so they are about a tenth low.
Estimates, not measurements:

| Size | One layer |
|---|---|
| 192 x 144 | 0.39 ms |
| 320 x 240 | 1.08 ms |
| 640 x 480 | 4.3 ms (the 640 x 480 present pass measured 6.2 ms, about 20 ns/px) |

Ink alone (without the glow) is 9 layers with one doubling and the one-layer multiply, about
3.5 ms at 192 x 144, and 11 layers with two doublings and the two-layer multiply. The glow is
5 more.
So a full-screen layer at 640 x 480 is out of budget; edge work stays at 192 x 144 or 320 x 240.

## 3. Findings and bugs in the existing code

1. **Blind direction of a two-tap blur (resolved).** `hacc_math_blur2_to_r1`
   (`math/sample.h:179`) samples at (-du,-dv) and (+du,+dv). With du = dv that is one diagonal.
   An edge that runs along that diagonal gives the same value on both taps, so an ink made
   from it is zero and lines at that angle vanish. `cel_ink.h` and `neon_edge.h` use
   `hacc_math_blur3_to_r1` (`math/sample.h:231`): three taps 120 degrees apart, which has no
   such direction.
2. **One-sided edges.** R0 = max(scene - blur, 0) only fires on the brighter side of an edge.
   Fine for a line along a silhouette against a dark sky, wrong for a dark object on a bright
   sky: the line lands on the sky.
3. **Luminance is the wrong edge source for toon.** Every cel band boundary is a luminance
   step, so the ink draws lines inside the shading, and two neighbours with equal luma get no
   line at all. Toon ink should come from depth, material or painted lines, not from shading.
4. **Soft, fat lines.** The ink is made at 192 x 144 with a 1.4 texel offset (`main.c:1306`)
   and then bilinear-stretched to 640 x 480. A line is about 4.7 px wide with a soft edge.
   The weight also changes with contrast (gain x4 then clamp), so faint edges are thin.
5. **`hacc_outline_cfg_t` is unused** (`cel_outline.h:23-27`). `max_dist` and `ink_argb` do
   nothing anywhere in the repo.
6. **`hdr_outline_cw` is compiled but never drawn with** (`heavenly_warrior main.c:200, 1624`).
   The demo's ink is plain triangles pushed 6 percent deeper (`INK_DEPTH_SCALE`, line 100).
   So the culled-hull header has had no test.
7. **`hacc_fx_cel_lut_*` is unused by any example.** Only `probes/04` and a test call
   `hacc_lut_fill_cel`. The header uses `PVR_TXRENV_REPLACE` (`lut_pal.h:181`), so vertex
   colour cannot tint it, and the ramp is grey with equal-width bands, so thresholds and
   colour cannot be set.
8. **Per-vertex band colour interpolates.** If `hacc_cel_shade_rgb` is used per vertex with
   Gouraud shading, the PVR blends between bands and the edge is a soft gradient across the
   triangle, not a hard cel edge. The demos hide this by using one flat colour per triangle,
   which then makes band edges follow triangle edges. `hybrid/cel_ramp.h` avoids both: the
   chip blends the light instead of the band and looks the ramp up at every pixel
   ([picture](../media/cel-ramp.png), drawn in Flycast: the same mesh and light both ways).
9. **Duplicate constants.** `HACC_CEL_LUT_ENTRIES` and `HACC_CEL_BANK_MASK`
   (`cel_shade.h:25-28`) repeat `HACC_LUT_SIZE` and `HACC_LUT_BANK_MASK` (`lut_pal.h:21-23`).
10. **Colour clamp is an inverted step with a coupling.** From `compare.h:28-36`: with lo > hi,
    an input above hi gives hi, every other input gives lo. So the threshold and the "above"
    output level are the same number. Anything above gives a darker value than anything
    below. For ink this is exactly right (edge strong -> dark). For lit/shadow bands a remap
    layer is needed afterwards.

## 4. Technique survey (what the best toon looks use)

| Technique | Source | Notes |
|---|---|---|
| 1D ramp indexed by N.L | Lake et al., NPAR 2000 | Painted ramp lets artists set colour per band |
| 2D ramp, second axis = detail/distance | Barla et al., X-Toon, NPAR 2006 | Same lookup, one more axis |
| Hand-set shadow threshold per model (vertex colour and a painted threshold map) | Motomura, GDC 2015 | Artists control where the shadow edge falls, not a lighting formula |
| Painted inner lines in a texture, outer line by hull | Motomura, GDC 2015 | Inner lines cost nothing at run time |
| Inverted hull, width from vertex colour, smoothed normals baked | Arc System Works tutorial | Hull is a mesh, so the GPU draws it |
| Screen-space edges from depth, normal or ID buffers | Roystan, Golus | Needs those buffers |
| Face shadow by SDF threshold texture | Genshin-style shaders | The light angle sweeps a threshold over a baked distance texture |
| Hatching by tonal art maps | Praun et al., 2001 | Stroke textures chosen by tone |
| Rim and specular bands | TF2 (Mitchell et al., 2007) uses a rim term and warped ramp | Bands, not gradients |
| Halftone | comic look | Tiled dot texture multiplied into shadow |

## 5. Ranked improvements (PVR only)

"SH-4 need" counts what the SH-4 must do per frame beyond what it does today. Layers are
translucent full-screen layers. Costs are estimates at 14 ns per pixel-layer.

### 1. Close the ink blind spot (rank 1: biggest visible fix, trivial)
- Status: in the code as `hacc_math_blur3_to_r1`. Three taps 120 degrees apart at 1.5 times
  (du, dv), weighted 0x56, 0x55 and 0x55 (sum 0x100), accumulated into ACC2 with
  `hdr_acc2_mod_load` once and `hdr_acc2_mod_add` twice. The pixel lies inside the triangle
  of the taps, so an edge at any angle puts at least one tap on its far side.
- A four-tap blur (taps at (-d,-d), (+d,+d), (+d,-d), (-d,+d), each weighted 0x40) also
  closes the blind spot but costs one layer more, which the 60 fps frame of the fight and
  the comic mode does not have.
- Cost: +1 layer over two taps.
- VRAM: none. SH-4 need: none.
- Ref: https://roystan.net/articles/outline-shader/ (Roberts cross, four diagonal taps)

### 2. Hard ink by the colour-clamp step (rank 2)
- Idea: write the edge difference to a render target, then draw it with the clamp enabled and
  lo = 0xff, hi = 0x18. Edge strength above 0x18 becomes 0x18 (near black ink), everything
  else becomes 0xff. Multiply onto the scene. Line weight no longer depends on contrast, and
  the lines are crisp.
- Pass plan: pass A (existing taps + subtract) to a 192 x 144 RGB565 target (guard rows
  H + 2). Pass B: scene as opaque layer, then one translucent multiply layer that samples
  pass A through a header with `color_clamp = true`. This replaces `shl1, shl1, inv, mul`
  (4 layers) with one clamp multiply (1 layer), at the cost of one render-target boundary
  (about 100-200 us from `benchmarks.md` pass 1 numbers).
- Cost: -3 layers = -1.2 ms at 192 x 144, +0.2 ms pass boundary. Net about -1.0 ms.
- VRAM: 192 x 146 x 2 = 56 KB. SH-4 need: none.
- Risk: the clamp acts on the colour of the polygon being drawn, not on R0, so the edge
  image must be a texture first. Needs a probe to confirm the clamp acts on translucent
  polygons before blending (the repo has it only on opaque, `sample.h:92-96`).
- Ref: HACC `docs/ARCHITECTURE.md` section 3 law 6.

### 3. Take edges from depth, paint inner lines into textures (rank 3)
- Idea: stop inking luminance. Depth edges give silhouettes and big creases; painted lines
  in the albedo give face, hand and cloth detail (Xrd does this). Removes the ink inside
  cel bands (finding 3) and costs zero for inner lines.
- Pass plan: kick the scene once (colour). Re-kick the same TA data with `PVR_FOG_TABLE` set
  to a 128-entry black-to-white ramp and fog mode "table replaces colour" into `%r3` (the
  design in `HACC_SPEC.md` section 5; no geometry resubmit). Run the layer-1 tap pattern on
  `%r3`. Then step it (item 2) and multiply onto the colour scene.
- Cost: re-kick about 1.3 ms at 192 x 144 (pass 1 measured 1,664 us, opaque only cheaper);
  edge layers as item 1 and 2: 8 layers = 3.1 ms. Total about 4.4 ms at 192 x 144, against
  3.9 ms today. More expensive, but the ink is correct.
- VRAM: one more 192 x 146 RGB565 target, 56 KB. SH-4 need: none.
- Limits: RGB565 depth is 5-6 bits, so set the fog ramp to cover only the character's depth
  range, or edges of nearby surfaces merge. Verify fog mode in a probe first.
- Ref: SH4DER-PVR `wiki/effects/depthfade.md` (the same scene-depth-as-picture idea).

### 4. Baked inverted hull (rank 4)
- Idea: the hull is a second static mesh, pushed out along smoothed normals at export time,
  so the SH-4 does nothing per frame except submit it like any mesh. Width is baked as
  vertex colour (thin at joints, thick on the outer silhouette). Ink colour is the vertex
  colour too: a darkened albedo, not pure black, as in Xrd.
- Pass plan: draw the hull in the opaque list with `hacc_outline_compile_hdr` culling front
  faces (check the mesh winding: the header culls clockwise, `cel_outline.h:50-59`), depth
  compare greater with depth write, before the model.
- Cost: GPU small, a thin ring of pixels. TA submit about doubles for the model.
- VRAM: hull mesh doubles the vertex data. SH-4 need: only the submit.
- Replaces: `hacc_outline_extrude_vtx` and the `INK_DEPTH_SCALE` trick in the demo.
- Ref: https://gdcvault.com/play/1022031/GuiltyGearXrd-s-Art-Style-The (talk) and
  https://docswell.com/s/ASW_Academy/5LVY67-GG-Toonline-Eng (line control)

### 5. Light bands by the clamp step (rank 5)
- Static scenery and characters with painted light: bake the light into vertex colour at load.
  Draw with Gouraud shading and `color_clamp` on. The PVR steps the interpolated colour per
  pixel, so band edges are smooth iso-lines, not triangle edges (fixes finding 8). Two bands
  per kick. The step output is {threshold colour, lo colour}; a per-channel tint of the input
  gives the lit colour (threshold x tint), and lo is free. A third band needs a second kick
  through the Impulse engine (`swap.clamp`, 65 us per 32 x 32 kick at the measured rate).
- Dynamic light with zero SH-4 work: depth emboss. R0 = 0.5 + k x (D(x + L) - D(x - L)),
  where D is the depth target of item 3 and L is the light direction in screen space. That is
  `blur2` with its taps along L, then the clamp step. A directional N.L from depth alone.
- Cost: static path 0 extra layers (the clamp rides on the scene pass). Emboss: 6 layers
  = 2.3 ms at 192 x 144. SH-4 need: none (static) or none (emboss).
- Risk: emboss is 5-6 bit depth, expect stair-steps. Needs a probe.
- Ref: Lake et al. https://dl.acm.org/doi/10.1145/340916.340918

### 6. Coloured, hot-swappable ramp (rank 6)
- Idea: paint the albedo as an 8-bit index texture (`PAL8BPP`) so each material is a palette
  range. A bank holds a lit palette; swapping bank contents between kicks (`swap.pal`) gives
  a shadow palette, a hit-flash palette or a night palette for zero geometry cost. Make
  `hacc_lut_fill_cel` take an ARGB colour list and thresholds (equal-width grey bands now).
  X-Toon's second axis fits: index = material x light, 256 entries, 16 x 16.
- Cost: no layers; each extra palette needs a kick of the scene (about 1.3 ms at 192 x 144),
  so use it for two-state looks (lit and shadow) or flash effects only.
- VRAM: 8-bit index 256 x 256 = 64 KB per material, 4 KB for 4 banks of ARGB8888 palette.
- Check: `pvr_set_pal_format` is called on every upload (`lut_pal.h:154`), so all banks stay
  ARGB8888.
- Ref: Barla et al. X-Toon, NPAR 2006 (citation only; paper not fetched).

### 7. Sun-side rim band from a shifted mask (rank 7)
- Idea: the rim light on the side facing the light, as a band of fixed width. R0 = M(x) -
  M(x + s L), where M is the depth or object mask target and L the light direction on
  screen. That is the ink machinery with its two taps along the light, tinted and added.
- Pass plan: `sample_op` M, `sample` shifted into R1, `sub_r1_from_r0` (3), step (item 2),
  `mul_col` (tint), `add_r0` onto the scene.
- Cost: about 8 layers = 3.1 ms at 192 x 144. VRAM: reuses the item 3 target.
  SH-4 need: none (light direction is a constant).
- Ref: https://www.advances.realtimerendering.com/s2007/Mitchell-IllustrativeRenderingInTF2(Siggraph07%20Course%20Notes).pdf

### 8. Halftone shadows and face-shadow threshold (rank 8)
- Halftone: where the band target is dark, multiply by a tiled 8 x 8 dot texture drawn as a
  full-screen rectangle with UV 0..N (repeat). 2 layers: 0.8 ms at 192 x 144. Texture
  8 x 8 x 2 = 128 B. A hatching version stacks 3 tiled stroke textures by clamp-stepped tone
  (Praun et al.): 3-6 layers.
- Face shadow (Genshin style): bake a 256 x 256 distance-field map of the face shadow for
  light angles. Draw it with a colour set to the light angle and pass it through the clamp
  step. The only SH-4 value is one colour word for the head; there is no per-vertex work.
  1 layer on the face quad: tiny.
- Refs: https://gfx.cs.princeton.edu/proj/hatching and
  https://github.com/NoiRC256/URPSimpleGenshinShaders

## 6. Suggested build order

1 (a quick fix), then 3 with 4 (correct ink, no per-frame SH-4 hull), then 2 (crisp ink),
then 5 (bands), then 6, 7, 8. Remove `hacc_cel_shade_rgb` from the examples once 5 exists,
as it is SH-4 shading.

## 7. Sources not opened

The Motomura handout (`https://www.ggxrd.com/Motomura_Junya_GuiltyGearXrd.pdf`) and the TF2
notes are cited from search results only, not opened. Golus's outline article was not found by
search. Treat the Xrd details in section 4 as secondary. No web fetch tool was available.
