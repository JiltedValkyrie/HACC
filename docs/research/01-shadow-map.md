# A real shadow map on the PowerVR

Who this is for: anyone who will build or review shadows in HACC. It explains how a true shadow map can be built from HACC passes alone, compares it with the other Holly shadow methods, and ends with one recommended design and a pass-by-pass plan.

Every cost is an estimate until it is measured on the console. The shared cost model is in [README.md](README.md). Rule for the whole page: every pixel is shaded and compared by Holly passes. Per-vertex and per-draw numbers from the SH-4 are allowed only in the optional hybrid layer (`include/hacc/hybrid/`). Section 4.6 marks which parts of the design are PVR passes and which are hybrid helpers, and section 4.7 gives a version that needs no hybrid layer.

## 1. The problem

A shadow map stores, for each direction of the light, how far the nearest occluder is. A pixel is in shadow when it lies farther from the light than the map says. Holly cannot do this directly:

- It cannot read its own depth buffer (SH4DER-PVR ledger PVR-083), so the map must be drawn as a colour picture.
- It has no depth-compare in the texture unit and no per-pixel lookup that depends on another lookup.
- Render targets are 16-bit (RGB565 in HACC), so a depth code has about 6 bits (SH4DER-PVR PVR-042).

So the map has to be a grey-coded picture, and the compare has to be built out of the blend unit. No one has published a depth-compare shadow map for Holly. The nearest published idea is Nintendo's low-cost shadow map patent ([US 6,664,962](https://patents.google.com/patent/US6664962)): turn the light-to-surface distance into a texture coordinate, look it up in a ramp texture to get a depth code, then compare. It also draws the map with front faces culled to avoid acne, and copies the map into a texture. The design below follows that idea with Holly's blend unit as the comparator. The mapping to Holly is derived here, not taken from a Holly source.

## 2. Building blocks

| Part | What it gives | Limit |
|---|---|---|
| Ramp texture | A depth code per pixel: a grey ramp picture whose horizontal texture coordinate `u` is the depth. Perspective-correct interpolation of `u` gives a per-pixel code | SH4DER-PVR PVR-095: on a 1,024-texel ramp about 14 percent of pixels were off by one code and none by more |
| Saturating subtract | `max(A - B, 0)` in three layers: `inv`, `add`, `inv` (ARCHITECTURE.md section 3.2, exact) | Three layers |
| Doubling | `shl1`: `clamp(x * 2)`, one layer. Six doublings turn any difference of 4 or more into 255 | A difference of exactly one level is lost (PVR-041), so a bias of at least 1 to 2 codes is needed anyway |
| Inverted colour clamp (`%c`) | A true step: with low above high, any input above the high value becomes the high value and everything else becomes the low value | It works on a polygon's output, not on R0 in place, so the difference must first be drawn into a texture |
| PAL8BPP lookup | Any 256-entry curve | Needs an 8-bit index texture. It cannot read a render target or R0, so it can only build the receiver's ramp, not do the compare |
| Fog table | A 128-entry depth curve per pixel at no layer cost | One colour per pass, 16 entries per octave of depth, so a single octave gives only 16 levels (PVR-049). The ramp texture gives 64 levels and is the better depth source |
| Modifier volume | An exact inside-or-outside test per pixel, with no depth bits and no acne | Hard edge, closed volumes only, one shadow strength per frame |

For an orthographic light (a sun), light-space depth and light-space x and y are straight-line functions of world position. Holly interpolates texture coordinates with perspective correction, so a coordinate set per vertex gives exactly the right value at every pixel. That is what lets a receiver carry "depth in the light" as `u`, or "position in the light map" as `(u, v)`, with no banding. It does not work for a spot or point light, because Holly divides by the camera's depth, not the light's. So a shadow map here means one sun.

## 3. The ways to compare, side by side

| Method | Self-shadowing | Soft edge | Depth precision | PVR-only | Cost (estimate) | Verdict |
|---|---|---|---|---|---|---|
| A. Ramp compare with the blend unit (recommended) | Yes | Yes, by mask filtering | 6 bits | Yes | About 12 layers over the receivers, plus the map pass | Real shadow map. Map, layers and compare measured on the console (flat quads) |
| B. Bump-unit compare (SH4DER-PVR chain, measured) | Yes | Possible | 8 | No: the receivers must be cut into depth bands by the SH-4 | Map 3.3 ms, mask 5 to 10 ms, screen layer 6.5 ms | Measured, but the banding is SH-4 vertex work |
| C. Silhouette map (SH4DER-PVR Route A) | No | Yes | None | Yes | Map 375 us tile-cut at 128 x 128, plus one multiply layer | Cheap ground shadows from a few casters |
| D. Modifier volumes and cheap shadow | No self-shadow, no acne | No (hard) | Exact | Yes, once the SH-4 has sent the volume vertices | Almost nothing in fill | Best for characters and anything small |
| E. Blob shadows | No | Yes | None | Yes | A few triangles | Fallback only |

Method D and method A can run in the same frame, because the cheap-shadow scale and the mask multiply are separate.

## 4. Recommended design: ramp-compare sun shadow map

One sun. One shadow map. A compare chain that runs in a small render target, then one multiply layer. Four passes.

### 4.1 Pass plan

**Pass 0, the shadow map** (once per frame, tile-cut):

1. Target: `M x M` RGB565, non-twiddled, `M + 2` rows (PVR-021), dither off (PVR-022), `M` of 128 or 256.
2. Clear to the farthest code, so empty space never shadows.
3. Draw every caster in the opaque list from the sun, orthographic, with the **front faces culled**, so the map holds the depth of each caster's back face. A lit front surface then sits in front of the stored depth and cannot shadow itself, which removes most acne (the patent's own method).
4. Each vertex carries `u = (depth - near) / (far - near)`. The pixel is textured from a 64-step grey ramp, point-filtered. The ISP's own depth test picks the nearest surface.
5. Keep the 1/w of every vertex of one polygon the same, to within about one part in a thousand. The chip corrects the ramp's texture coordinate for perspective with the same 1/w the depth test uses, so a ramp coordinate comes out linear across a polygon only if 1/w hardly changes across it. An orthographic sun gives this when every caster vertex is sent with one fixed 1/w. The console run used flat, screen-aligned quads.

**Pass 1, the compare mask** (once per frame, at a quarter of the scene area to start with):

1. Target: the mask register `%r2`, RGB565, `h + 2` rows. A half-size target (for example 96 x 72 for a 192 x 144 scene) costs a quarter as much and gives a soft edge when it is stretched up (section 6).
2. Opaque list: draw the receivers in black. This writes the camera's depth, so only visible receiver pixels survive the translucent layers.
3. Translucent list, receivers drawn again for each layer. Each layer redraws the same triangles. The depth test is "less or equal" and nothing writes depth, so each layer passes where the opaque pass of the identical triangles is visible.

| Layer | Texture and coordinates | Operation | Result |
|---|---|---|---|
| 1 | Receiver ramp (the map's ramp shifted by the bias), `u` = receiver depth in the light | `mov.r1` | ACC2 = receiver depth minus bias |
| 2 | none | `inv.r1` | ACC2 = 255 minus that |
| 3 | The shadow map, `(u, v)` = receiver position in the light map, point-filtered | `add.r1` | ACC2 = 255 minus receiver depth plus map depth |
| 4 | none | `inv.r1` | ACC2 = `max(receiver depth - bias - map depth, 0)`: nonzero only in shadow |
| 5 | none | `add.r0.r1` | R0 = that difference |
| 6 to 11 | none | `shl1.r0`, six times | R0 = 255 where any shadow, 0 where lit |
| 12 | none | `inv.r0` | R0 = 255 lit, 0 shadowed; this is the mask |

The bias costs no layer: it is built into the receiver's ramp, which is the map's ramp moved by 2 codes. The mask is written to `%r2`.

**Pass 2, soften** (optional): sample `%r2` with four offset taps and average them (four layers at the mask size), or skip it and let the bilinear stretch of Pass 3 do the work.

**Pass 3, apply** (inside the normal scene pass): one translucent layer over the receivers that draws `%r2` stretched to the scene size and multiplies the lit scene by it. The shadow colour is set with `fma`: `argb` scales the strength and `oargb` adds a floor and tint, so a shadow can be a cool dark blue instead of black. No extra layer.

### 4.2 Resolution, memory and cost

Target sizes include the two guard rows. Costs are estimates at the shared model (`0.08 ms + 3.1 ms x pixels / 307,200` per layer). The layers only cost where receivers are drawn, so "typical" assumes receivers cover half the mask.

| Scene size | Mask size | Map size | Map pass | Compare, 12 layers (worst / typical) | Apply | Total typical | VRAM |
|---|---|---|---|---|---|---|---|
| 192 x 144 | 96 x 72 | 128 x 128 | 0.4 ms | 1.8 / 0.9 ms | 0.36 ms | about 1.7 ms | 33 KB map + 14 KB mask + ramps |
| 192 x 144 | 192 x 144 | 256 x 256 | 1.5 ms | 4.3 / 2.2 ms | 0.36 ms | about 4.1 ms | 132 KB + 56 KB + ramps |
| 320 x 240 | 160 x 120 | 256 x 256 | 1.5 ms | 3.3 / 1.7 ms | 0.77 ms | about 4.0 ms | 132 KB + 39 KB + ramps |
| 320 x 240 | 320 x 240 | 512 x 256 | 3 ms | 9.2 / 4.6 ms | 0.77 ms | about 8.4 ms | 263 KB + 155 KB + ramps |

Memory sizes: a map is `M x (M + 2) x 2` bytes (128: 33,280; 256: 132,096; 512 x 256: 263,168). A 512 x 512 map is out, because KallistiOS draws render targets only to row 479. Each ramp is a small strip texture, about 4 to 16 KB. HACC's 640 x 480 bloom demo already uses 7.6 of 8 MB of video memory, so the map is a real budget line there.

The map pass estimate comes from SH4DER-PVR's measured 375 us for a 128 x 128 silhouette map cut to its tiles (PVR-092), scaled by area.

For the 60 fps arena (about 15.3 ms of Holly time today), the first row fits the budget left over after the SH-4 overlap. The larger rows are for a 30 fps scene or a still shot.

### 4.3 Depth precision, bias and acne

- Codes: 6 usable bits in the green channel, so the depth window is split into 64 steps. Red and blue only have 5 bits, so on a pixel whose depth sits within one code of the threshold they can fire a step early or late. The effect is a thin tinted line on the shadow edge at contact points. A fallback is to put the same 5-bit code in all channels, which is colour-neutral but gives 32 levels. The console run (probe 06) confirmed it: 32 pixels at the edge, where the green and red channels disagreed, exactly as an integer model of 5-bit red and blue predicts. The cure below needs no change; the run also found a second effect, in the next bullet.
- Every multiply by a full-white value loses one code: a texture times a white vertex colour gives `(v x 255) >> 8`, and so does the white source of the invert layer and the copy that a doubling adds. Depth codes 1 to 15 of 64 came out one code low (code 10 read back as 9), and a value of one 5-bit step drawn through a white multiply into an RGB565 target was stored as 0. If the map and the receiver ramp both go through the same multiply they shift together and the compare still works, as it did on the console. Mixing one multiplied path with one that is not costs one code, half the bias. The cure is measured: draw the map pass and the receiver ramp with the texture-only environment (`PVR_TXRENV_REPLACE`, no multiply by the vertex colour). In a second console run every check gave zero errors: the 256 x 256 map through the ramp (all 64 codes exact, where the multiply lost one code on codes 1 to 15), the culled box reading code 10 as drawn, the 64 x 64 compare chain with the map, the receiver ramp and the map read all in replace mode, and the inverted colour clamp step fed from a replace-mode register. The multiply runs still matched the model with the white-multiply rule in it, so the rule stands. Use replace for the map pass and the receiver ramp, and the bias no longer has to absorb a lost code.
- Step size: a 20 m window gives 31 cm per step. A 2-step bias then pulls the shadow about 60 cm away from the caster ("peter-panning"). Fit the window tightly to the casters and the receivers that matter, and snap the map to whole texels as the camera moves so the edge does not shimmer.
- A window of 10 m gives 16 cm per step. That suits a character and the ground at its feet. A whole street needs a coarser window, and that is where precision runs out.
- Acne control, in order of strength: front-face culling in the map pass (above), the ramp bias (2 codes), and receivers that are not also casters (the ground, never drawn into the map).
- Equal depth is undecided on the chip (PVR-046), so the bias must always be at least one code. With the replace environment the 2-code bias is a margin for the 5-bit channels and the depth precision of the map, and it no longer pays for a lost code.

### 4.4 Filtering

Do not blur the depth map. Averaging depths and then comparing is not the same as averaging compare results, and it moves shadows (NVIDIA GPU Gems chapter 11). Blur the result of the compare, the 0-to-255 mask:

1. Half-size mask, stretched with bilinear filtering: free, gives about a 2-pixel edge.
2. Four offset taps of the mask, averaged: four layers at mask size.
3. Down-sample the mask through the bloom chain (`bloom_wide.h`) and add it back: a wide penumbra, 0.3 to 1.3 ms.

Variance shadow maps, which store depth and its square so the map itself can be blurred, are not planned: squaring needs a lookup table or an extra multiply pass, and nothing says it fits in 6 bits.

### 4.5 Fallback finish: the inverted clamp

The clamp works on a translucent polygon (measured, probe 06: low 255, high 2), so layers 5 to 12 can shrink. Draw the difference from layer 4 into `%r2`, then draw `%r2` once through the inverted clamp with low = 255 and high = 2. Any difference above 2 becomes 2 (shadow), and zero becomes 255 (lit). That replaces seven layers with one extra render-target boundary (about 0.1 to 0.2 ms), and the result is a clean step. Doubling inside ACC2 also works, so the difference need not be moved to R0 first.

### 4.6 What is PVR passes and what is the hybrid helper

| Part | Work | Belongs to |
|---|---|---|
| Shadow map drawing (Pass 0) | Ramp-textured casters, front faces culled, nearest surface kept | PVR pass |
| Compare chain (Pass 1, layers 1 to 12) | Ramp read, saturating subtract, doublings, invert in ACC2 and R0 | PVR passes |
| Soften and apply (Passes 2 and 3) | Mask taps, bilinear stretch, multiply with `fma` tint | PVR passes |
| Ramp textures and the bias | Built once at load by table fill, bias is an offset in the receiver ramp | Load-time table, no per-frame work |
| Light matrix and map fit | One orthographic matrix per frame, fitted to the casters and snapped to whole texels | Hybrid helper (per draw) |
| Receiver coordinates | Per vertex: ramp `u`, map `u` and `v` from the light matrix, written into the TA vertices of each receiver draw | Hybrid helper (per vertex) |
| Caster ramp coordinate | Per vertex: depth in the light, written into the TA vertices of Pass 0 | Hybrid helper (per vertex) |
| Mask strength and tint | One colour pair per frame | Hybrid helper (per draw) |

The helper does no per-pixel work. It writes three numbers into each vertex it sends. All pixels are compared on the chip.

### 4.7 Fixed-light version, no hybrid layer

Use this when the sun does not move and the receivers do not move.

1. At load, compute for each static receiver vertex its ramp `u` and map `(u, v)` once, and store them in the vertex list. No per-frame transform remains.
2. Bake the map once at load, with the static casters, and keep it. Pass 0 then costs nothing per frame. Its memory stays resident: 33 KB for a 128 map, 132 KB for a 256 map.
3. Run Passes 1 to 3 each frame as in section 4.1. They depend only on the camera, which the chip handles through its own vertex transform.
4. Moving casters and moving receivers (characters, doors, vehicles) cannot take part in this version. Give them modifier volumes (section 5) with a pre-extruded volume per pose, or a blob. A moving camera is fine.

Costs in the version above drop by the map pass: about 1.3 ms at 192 x 144 (mask 96 x 72) and 2.5 ms at 320 x 240 (mask 160 x 120). These are estimates.

### 4.8 Options: where the work goes

A game that is heavy on the SH-4 but light on the PVR can move work to the PVR, and the reverse. Each row is an opt-in. SH-4 costs are estimates of 0.1 to 0.2 ms per thousand vertices sent (a matrix transform and three stores per vertex, then the send). PVR costs use the model in [README.md](README.md).

| Choice | SH-4 side | PVR side | Pick it when |
|---|---|---|---|
| Moving casters and receivers through the hybrid helper (section 4.6) | Light-space numbers for each vertex, and receivers sent up to four times: about 0.8 to 1.6 ms for 2,000 receiver vertices | Full compare chain, 12 layers over the receivers | The CPU has room and shadows must include self-shadowing and receivers that move |
| Moving casters through modifier volumes (section 5) | Vertices of a pre-built volume per caster, transformed like any mesh: about 0.1 to 0.3 ms for a character | Almost no fill; one strength per frame; hard edge | The CPU is the bottleneck, or the casters are small |
| Static scene baked at load (section 4.7) | None per frame | Passes 1 to 3 only | Nothing about the sun or the receivers moves |
| Mask size: full or half of the scene | None | Half costs a quarter as much and gives a soft edge | The PVR is the bottleneck |
| Finish by the inverted clamp (section 4.5) instead of six doublings | None | Seven layers fewer, one more render-target boundary | The PVR is the bottleneck and the probe passes |
| Softening taps or the bloom chain (section 4.4) | None | 0 to 4 layers at mask size, or 0.3 to 1.3 ms | The PVR has room |
| Culling hidden receivers | Done on the SH-4 (a bounding-box test per object) | Or let the TA clip and the tile Z test reject them, at the price of their fill | Use the PVR when the CPU is the bottleneck. Measure it: nothing here is measured |

There is no way to make the PVR compute the receiver light-space coordinates itself, because Holly has no vertex program. The PVR can only take over the work around them: culling, rejecting hidden pixels, and the compare.

## 5. The fallback and companion: modifier volumes

For characters, props and anything whose size is below the depth step, use modifier volumes (shadow volumes the chip tests itself) with the cheap-shadow scale.

1. Draw the receivers as modifier receivers.
2. Draw each caster's closed shadow volume, extruded along the sun, in the modifier list.
3. Set `PVR_CHEAP_SHADOW` (`hacc_impulse_set_cheap_shadow`) to the shadow strength. It multiplies the colour of every receiver pixel inside a volume.

It is exact, has no acne, and costs almost no fill (PVR-044: no cost visible in one test). It has a hard edge, one strength per frame (the scale can be changed between kicks), and the volumes must be closed. The two-parameter and exclusion modes failed on one console, so use the include-only mode. The town-scale modifier-volume test in the SH4DER-PVR repo was built and never run, so its cost at scale is unknown.

## 6. Why not the other ideas

- Fog-table depth in the map pass: the table gives only 16 levels per octave of depth and one fog colour per pass. The ramp texture gives 64 levels and is exact for a sun.
- PAL8BPP for the compare: it cannot read a render target, so it cannot see the map.
- Bump compare: measured and working, but the bump unit's value `Q` is one number per polygon, so receivers must be cut into depth bands by the SH-4 (692 to 2,464 vertices, 0.7 to 3.2 ms in the SH4DER-PVR measurements). That is per-vertex work.
- Cascaded maps: a second map with its own compare chain doubles the cost. Prefer one map that follows the player.

## 7. Risks and open questions

1. Layers redrawn over an opaque pass of the same triangles pass the depth test every time: measured, 12 translucent redraws of a slanted receiver at exactly the depth of the opaque pass with "nearer or equal", all 1,024 pixels right, in the order sent, pixels behind an occluder untouched. The pushed-forward fallback also passed and is not needed.
2. `shl1` works on ACC2 (measured). The plan above still moves the difference into R0 first, which is no longer necessary.
3. The hybrid helper's vertex cost. Each frame it transforms each moving receiver vertex by the sun matrix and writes three numbers (depth, map x, map y), and the receivers are sent up to four times (opaque prepass, ramp layer, map layer, normal draw). Casters in Pass 0 are sent once with a ramp coordinate each. That cost is in the SH-4's budget, not the PVR's, and is unmeasured. The fixed-light version in section 4.7 avoids it for static receivers.
4. Colour fringe at the edge from the 5-bit red and blue channels: measured, 32 pixels in a 64 x 64 mask, all at the edge.
5. The map pass tested flat screen-aligned quads only. Perspective casters need the constant 1/w of Pass 0.
6. The evidence is one console and one run.

## 8. Probes: what was measured, what is left

Probe 06 ran on the console (one console, one run, clean exit, no tile accelerator errors).

| Probe | Result |
|---|---|
| S1 map | A 64-step grey ramp drawn into a 256 x 256 RGB565 target gave one rising depth code every 4 pixels, no dither, no code more than one step off. 808 us for the target (8 x 9 tiles). Culling one winding kept the other face as predicted: `PVR_CULLING_CW` removes quads wound clockwise on screen. A 64 x 64 map pass took 93 us. |
| S2 layers | 12 translucent redraws of a slanted receiver at exactly the depth of its opaque prepass, depth test "nearer or equal": all 1,024 pixels right, layers in the order sent, ACC2 kept its value, pixels behind an occluder untouched. |
| S3 compare | A 64 x 64 mask from 12 layers (receiver ramp into ACC2, saturating subtract of the map, six doublings, invert), with the 2-code bias built into the receiver ramp: no wrong pixel further than one code from the shadow edge, 32 fringe pixels at the edge from the 5-bit channels. The mask pass took 595 us. |
| S4 cost and clamp | Doubling works inside ACC2. The inverted colour clamp (low 255, high 2) works on a translucent polygon, so one layer can replace the six doublings and the invert. One full-size untextured add layer: 70 us at 96 x 72, 280 us at 192 x 144, 778 us at 320 x 240. |

Measured layer cost replaces the fitted model for small targets: 70 us at 96 x 72 is about half what the model gives, so the compare-chain figures in section 4.2 are on the high side at 96 x 72 and about right from 192 x 144 up. A textured layer costs about twice an untextured one (6.3 ms against 3.1 ms at 640 x 480, measured in the other demos); layers 1 and 3 of the chain are textured.

Still to run: a map with perspective casters, a map fitted to a real scene, and the one-layer clamp finish inside the full chain.

## References

- Nintendo, low-cost graphics system shadow mapping patent: https://patents.google.com/patent/US6664962
- NVIDIA GPU Gems, chapter 11, shadow map antialiasing: https://developer.nvidia.com/gpugems/gpugems/part-ii-lighting-and-shadows/chapter-11-shadow-map-antialiasing
- NVIDIA GDC 2008, soft shadow mapping: https://developer.download.nvidia.com/presentations/2008/GDC/GDC08_SoftShadowMapping.pdf
- Microsoft, common techniques to improve shadow depth maps (bias, texel snapping, cascades): https://learn.microsoft.com/en-us/windows/win32/dxtecharts/common-techniques-to-improve-shadow-depth-maps
- Fixed-function recipe, depth in alpha then alpha test: https://community.khronos.org/t/shadowmapping-without-gl-depth-texture/41285
- KallistiOS cheap shadow scale: https://kos-docs.dreamcast.wiki/group__pvr__global.html
- KallistiOS fog table: https://kos-docs.dreamcast.wiki/group__pvr__fog.html
- Variance shadow maps: https://developer.download.nvidia.com/whitepapers/2007/SDK10/VarianceShadowMapping.pdf
- SH4DER-PVR notes: `wiki/shadows/bump-compare-chain.md`, `wiki/effects/psm-route-a.md`, `wiki/hardware/ledger-pvr.md` (PVR-021, 022, 041, 042, 044, 046, 049, 083, 092, 095)
- HACC: `include/hacc/math/fog_ramp.h`, `math/compare.h`, `math/lut_pal.h`, `core/impulse.h`, `core/pass.h`, `docs/ARCHITECTURE.md` sections 3 and 5

The web references were found from search results and were not read in full.
