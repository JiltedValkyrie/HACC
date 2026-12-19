# Screen effects on Holly: thirteen techniques as PVR passes

Who this is for: anyone planning a HACC post-processing or scene effect and needing a Holly plan with a cost.

Every design here uses HACC passes only: R0, ACC2, the virtual registers `%r2` to `%r5`, the two alpha lanes, `oargb`, the colour clamp, PAL8BPP banks, the fog table and modifier volumes. No design needs per-pixel or per-vertex shading on the SH-4. Sending vertices to the TA is the only SH-4 work.

Every cost is an estimate until it is measured on the console. The shared cost model is in [README.md](README.md).

Part A covers depth fog, height fog, ambient occlusion, god rays, water and heat haze. Part B covers outlines, rim light, colour grading, tonemapping, film grain, motion blur and depth of field.

## Part A: fog, ambient occlusion, god rays, water, heat haze

Scope: depth fog, height fog, screen-space ambient occlusion (AO), god rays, water and ocean, heat haze.
Rule: the Holly chip does all the shading. No SH-4 per-pixel or per-vertex work and no CPU fallback. Existing SH4DER-PVR numbers appear only as cost reference.
Every cost here is an ESTIMATE until measured on the console.

### 0. Cost model used by every section

Measured numbers this model comes from (SH4DER-PVR `wiki/hardware/ledger-pvr.md`, HACC `wiki/benchmarks.md`):

| Fact | Value | Source |
|---|---|---|
| Empty 640 x 480 frame | 3,150 us | PVR-001 |
| One full-screen translucent layer, 640 x 480 | +3,112 us (about 99 million blended pixels a second, 10.1 ns a pixel) | PVR-002, PVR-003 |
| Same layer into a 320 x 240 target | +771 us (10.0 ns a pixel) | PVR-004 |
| Translucent RGB565 twiddled bilinear layer, 640 x 480 | 3,989 us (13 ns a pixel) | PVR-006 |
| A target pass costs a floor of about 3.2 ms unless drawn through only the tiles it covers | 344 us against 3,256 us for the same picture | PVR-092, PVR-156 |
| Texture shrunk 16 times with no mipmaps | 21 times slower than 1:1 | PVR-008 |
| HACC bloom chain passes 96x64, 48x32, 24x16, 12x8 | 812, 249, 91, 51 us | HACC benchmarks section 5 |
| HACC cloud pass at 96 x 64 | 1,558 us for about 13 layers (the three-layer subtracts counted) | HACC benchmarks section 1 |

Model for a pass drawn through its tiles only (tilecut):

- pass cost = 50 us + layers x pixels x ns per pixel
- flat or gradient layer: 10 ns per pixel. Textured bilinear layer: 13 ns per pixel.
- Layer cost at 640 x 480 (307,200 px): 3.1 ms flat, 4.0 ms textured.
- At 320 x 240 (76,800 px): 0.78 ms flat, 1.0 ms textured.
- At 160 x 120 (19,200 px): 0.19 ms flat, 0.25 ms textured.
- At 96 x 64 (6,144 px): 0.06 ms flat, 0.08 ms textured.

Check against HACC: the bloom 96 x 64 pass (812 us) works out to about 9 textured layers, which fits its blur taps. The cloud pass is about 13 layers once its three-layer subtracts are counted, which the model puts near 0.8 ms against 1.56 ms measured. Per-polygon setup, bilinear noise reads and the render-target write-out are the likely extra cost. A noise texture shrunk without mipmaps (PVR-008) is another candidate. Neither is proven. See [05-cloud-ocean-speed.md](05-cloud-ocean-speed.md).

Two consequences used throughout:

1. Anything that needs many layers must run in a small render target, and the result is brought up to screen size once. Eight additive layers at 640 x 480 would cost about 32 ms. The same eight at 96 x 64 cost about 0.7 ms.
2. All effects that work in the low-resolution frame share one upscale. HACC's final 640 x 480 present pass measures 6.40 ms with the HUD, so effects should go before that pass, not after it.

Depth source that several effects share (the "depth image"):

- Holly cannot read its own depth buffer. A depth image is made by drawing the scene again into a small target in the opaque list, with every polygon black (or white), fog type table, and the fog colour set to the opposite colour. Per pixel the output is then `lerp(poly colour, fog colour, table(depth))`, a grey code of the depth. HACC's spec calls this the `PVR_FOG_TABLE` depth pass into `%r3`. The Z buffer picks the nearest surface, so no sorting problem arises.
- The fog table is indexed by a log scale of 1/w: 16 entries an octave, far end first (SH4DER-PVR PVR-049, reported one 6-bit step low in one reading). 128 entries therefore cover 8 octaves of depth, and the near range gets the most codes.
- A 565 target gives about 6 usable bits (PVR-042).
- Cost: the scene's triangles go to the TA again (SH-4 sends vertices, no shading) plus a tilecut pass that draws untextured, flat polygons. About 0.15 to 0.3 ms at 160 x 120.
- Unverified: whether the Impulse Engine can re-kick the last scene with a different fog type (the polygon headers hold the fog type, so a re-kick cannot change it). Plan on a real resubmit.

### 1. Depth fog

What it does: blends each pixel towards a fog colour by how far away it is.

GLSL form: `f = 1.0 - exp(-pow(d * sigma, 2.0)); color = mix(color, fogColor, f);`

HACC-ASM form: none needed. The chip does it in the pass that draws the geometry.

Maths: exponential `f = 1 - e^(-sigma d)` and exponential squared `f = 1 - e^(-(sigma d)^2)`. The second keeps the near range clear and then rises fast, like real haze.

Holly plan:
1. Fill the 128-entry fog table with the chosen curve (`hacc_fog_fill_ramp` has line, S-curve and pulse today; an exp and exp2 mode is a small addition, so ask for it as a new node).
2. Upload with `hacc_fog_upload_ramp(tbl, far_z, r, g, b)`.
3. Compile every scene polygon header with fog type table (`hacc_fog_compile_col_hdr` or the textured equivalent).
4. Re-upload a different table or colour between kicks with the Impulse Engine for time-of-day changes (table swap between kicks is listed as unverified in the spec; the colour and far depth are plain register writes).

Registers and LUTs: fog table 128 entries, one fog colour. No R0 or ACC2 use.

Cost: 0 extra layers; the fog is part of the TSP work the pass already does. Estimate 0 to 50 us. At 640 x 480 and at low resolution alike.

Limit: one fog colour for the whole frame. A sun-side warm tint needs one extra additive layer (a gradient quad), 3.1 ms at 640 x 480 or 0.78 ms in a 320 x 240 frame.

Reference: Inigo Quilez, "Better fog", https://iquilezles.org/articles/fog/ (found by search, not opened in full).
SH4DER-PVR reference: `wiki/effects/fogcurve.md` (fills the table with its own curves, mode 2 haze sheets; no cost figures in that page).

### 2. Height fog

What it does: fog is thicker low down (valley mist, ground haze) and thins with altitude.

GLSL form (closed form for a ray from the camera to a point):
`fog = a * exp(-b*y0) * (1 - exp(-b*dy*t)) / (b*dy); f = 1 - exp(-fog)`
with `y0` the camera height, `dy` the ray's height change and `t` the distance.

Maths: density `rho(y) = a e^(-b y)`. Integrating along the ray gives the formula above. When `dy` is near 0 it reduces to `a e^(-b y0) t`, which is plain depth fog at the camera's height.

Three Holly designs, in order of recommendation:

A. Horizon band (recommended start, no extra data).
1. Depth fog from section 1 for the distance part (free).
2. One gradient quad across the horizon band. Four vertices: alpha is highest at the horizon row and falls to 0 up the screen and down the ground. Fog colour, `SRCALPHA / INVSRCALPHA` blend.
3. For a flat ground the screen row is the ray's elevation angle, so the gradient follows the closed form closely when the camera looks level. Set the vertex alphas from pitch and camera height once per frame (four numbers).
4. Cost: one flat layer over a band 640 x 120 (76,800 px) = 0.78 ms. Two bands (a thick low one and a thin high one) = 1.6 ms. In a 320 x 240 frame the same band is 320 x 60 = 0.2 ms.
5. Limit: it fogs near and far alike along the band, so nearby objects at the horizon row get hazed. A nearby character can be drawn after it (translucent layers draw in depth order, so draw the character in the opaque list and let Z reject the band where the character is in front; the band must sit at a far depth value).

B. Valley fog on the terrain (depth and height together, one extra textured layer).
1. Draw the terrain a second time in the translucent list with a 2D fog texture `F(depth, height)` stored as alpha.
2. U is the pixel's depth and V its world height. Because the chip interpolates texture coordinates in perspective, setting each vertex's U to its camera depth and V to its world height gives the right values at every pixel (SH4DER-PVR PVR-095 showed a ramp read this way gives per-pixel depth codes, 348 of 16,384 off by one code at worst).
3. Cost: terrain area (about 50 percent of screen) x 13 ns = 2.0 ms at 640 x 480, 0.5 ms in a 320 x 240 frame, plus the TA cost of the terrain vertices again.
4. Honest flag: U and V are two extra floats per vertex. They are values the transform already has. If "no SH-4 per-vertex work" includes writing them, drop B.

C. Slab modifier volume (two-parameter polygons): scene polygons carry a fogged colour set that applies only where the pixel is inside a box. Gives a hard top edge, then use two or three nested boxes for steps. Unverified that the fog type can differ between the two parameter sets. Needs a probe before any plan.

References: Quilez fog article (above); Unreal "Exponential Height Fog", https://dev.epicgames.com/documentation/en-us/unreal-engine/exponential-height-fog-in-unreal-engine (found by search, not opened).
SH4DER-PVR reference: `wiki/effects/mist.md` stacks up to 16 full-screen sheets; its own page says fill is the cost. Layer cost for 12 sheets at 640 x 480 would be about 37 ms by the table in section 0. Design A does the same job with one band.

### 3. Screen-space ambient occlusion, lite

What it does: darkens creases and the places where objects meet a surface.

GLSL form (unsharp mask on depth, Luft et al. 2006):
`ao = saturate(k * (blur(D) - D)); color *= 1.0 - ao;` with `D` the nearness.
Hemisphere sampling (LearnOpenGL, Crytek) needs random reads of depth. Holly has no dependent texture read, so it is not an option. The unsharp mask form only needs a blur, which the chip does well (mipmap and bilinear reads).

Maths: let `N` be the nearness code (white is near). A pixel sits in a cavity when its neighbourhood is nearer than it is: `blur(N) > N`. The multiplier is `m = 255 - max(blur(N) - N, 0)`.

Trick that saves layers: `clamp255(N + (255 - blur(N)))` equals `255 - max(blur(N) - N, 0)` exactly, because when `N` is larger than the blur the sum passes 255 and clamps. This avoids the 3-layer saturating subtract.

Holly plan (depth image at 160 x 120 shown):
1. Depth pass into `%r3` (160 x 120, nearness: white polygons, black fog colour, fog table falls with depth). Scale the fog table so the useful range (say 0 to 8 m) spans most of the codes. This is the AO gain, so no gain layers are needed.
2. Box blur by down-sampling: `%r3` to 80 x 60 into `%r4`, then 40 x 30 into `%r5`. Each is one textured bilinear layer.
3. AO pass into `%r2` at 160 x 120: `mov.r0 %r5` (the 40 x 30 image read up to 160 x 120 with bilinear), `inv.r0`, `add.r0 %r3`. Three layers (two textured, one flat).
4. Apply: draw `%r2` over the frame with blend `ZERO / SRCCOLOR` (multiply). Mix it down half way with the vertex colour if the result is harsh.

Registers: R0 only; vregs `%r3`, `%r4`, `%r5`, `%r2`. No LUT.

Cost, 160 x 120 depth and AO:
- depth pass about 0.3 ms (flat polygons, tilecut)
- down-sample passes: 0.11 + 0.07 = 0.18 ms
- AO pass: 19,200 x (13 + 10 + 13 ns) + 50 us = 0.74 ms
- subtotal 1.2 ms
- apply layer: 1.0 ms in a 320 x 240 frame, 4.0 ms at 640 x 480
- totals: about 2.2 ms (320 x 240 frame), about 5.2 ms (640 x 480 frame)

Known flaw: bright halos on far surfaces next to a near edge, because the blur mixes in the near surface. Keep the blur radius small (the 40 x 30 level is about 16 screen pixels at 640 x 480) and apply the result at half strength. An inverted colour clamp is only a two-level step (output is `lo` below the threshold, `hi` above it), so it cannot do a graded range check.

Cheaper options:
- Baked AO in vertex colours (no frame cost) for static meshes.
- Contact shadow for characters: a flattened modifier volume under the foot with `PVR_CHEAP_SHADOW` scale around 0.7. No layers (the PVR-044 measurement showed a modifier volume cost not visible at 3,151 us). Recommended for moving things; use the screen AO for static scenery and props.

References: Luft, Colditz, Deussen, "Image Enhancement by Unsharp Masking the Depth Buffer", SIGGRAPH 2006 (from memory; not opened here). LearnOpenGL SSAO, https://learnopengl.com/Advanced-Lighting/SSAO (found by search).
SH4DER-PVR reference: `sh4der_ao.h` screen cavity works from the previous frame's luma grid on the SH-4, and sky AO with K = 4 directions measured +10.0 ms of frame in the town (PVR-135, SH4-073; 9.8 ms of it on the SH-4). Ledger figures only; not an option here.

### 4. God rays

What it does: streaks of light run from the sun through gaps in clouds, leaves or buildings.

GLSL form (GPU Gems 3 chapter 13):
```
uv = pixel; delta = (uv - sunUV) * density / N; illum = 1.0
for i in 0..N: uv -= delta; s = tex(mask, uv) * illum * weight; sum += s; illum *= decay
out = sum * exposure
```

HACC-ASM form: a chain of zoomed additive copies,
`mov.r0 %r2; add.r0 zoom(%r2, s1); ...` where each zoom is a quad whose UV rectangle is scaled about the sun point.

Maths: the loop above sums `weight * decay^i * M(sun + (uv - sun) * (1 - i d))`. A zoom about the sun point is a scaled UV rectangle, which Holly does for free by the vertex UVs. A sum of N copies would need N additive layers. Doubling cuts that to log2(N): pass j adds a copy zoomed by `s^(2^j)` with weight `w^(2^j)` to the result of the previous pass. Three passes give 8 taps `sum_{k=0..7} w^k Z(s^k)`, the same as the 8-tap loop.

Holly plan (96 x 64 to 128 x 96 working size; the rays are soft):
1. Mask into `%r2`. Option 1 (cheaper if the depth image from section 3 exists): the sky is the far end of the depth image, so mask = depth with the near codes cut off. Option 2: threshold the scene: `sub.r0` (3 layers) then `shl1.r0` twice. About 5 or 6 layers either way.
2. Three doubling passes, ping-ponging `%r3` and `%r4`: each is `mov.r0 prev` then one additive copy zoomed about the sun, with the weight in the vertex colour. Two layers a pass, six in all.
3. Tint: `fma.r0` with `oargb` gives the sun colour, 1 layer.
4. Composite additive (`ONE / ONE`) over the frame with mip-bias set for a soft upscale.

Registers: R0 and vregs `%r2`, `%r3`, `%r4`. Zoom factors and weights are quad vertex data, no LUT.

Cost:
- at 96 x 64: (6 mask + 6 doubling + 1 tint) x 6,144 x 13 ns = 1.0 ms, plus 5 passes x 50 us = 0.25 ms, total 1.3 ms
- at 128 x 96: 2.1 ms + 0.25 = 2.4 ms
- composite: whole screen 4.0 ms at 640 x 480; only the sun-side 40 percent of the screen 1.6 ms; 1.0 ms in a 320 x 240 frame
- totals: about 2.9 to 5.3 ms at 640 x 480, about 2.3 ms in a 320 x 240 frame (96 x 64 working size)

Limits: sun off screen means skip the whole chain (0 cost). Rays only reach as far as the largest zoom copy, so keep the sun inside the frame or fade the weight as it leaves.

References: GPU Gems 3, chapter 13, https://developer.nvidia.com/gpugems/gpugems3/part-ii-light-and-shadows/chapter-13-volumetric-light-scattering-post-process (found by search; summary matches the loop above).
SH4DER-PVR reference: `wiki/effects/glow.md` draws 1 to 6 scaled copies of an 80 x 60 map about the sun (the same zoom idea, on a map the SH-4 builds from the frame read). No cost is given there. `shafts.md` is the dark twin of this effect.

### 5. Water and ocean surface

What it does: waves that catch the light, mirror the sky more at a low angle, show deeper colour with depth, and carry foam.

GLSL form:
```
n = normalize(sum of scrolling normal maps)
F = F0 + (1 - F0) * pow(1 - dot(n, v), 5.0)       // Schlick, F0 = 0.02 for water
color = mix(waterColor, skyReflection(reflect(-v, n)), F) + sun * pow(max(dot(n, h), 0.0), shine)
```

Maths: Gerstner waves `x' = x + (Q A) D_x cos(k D . x - w t), y = A sin(k D . x - w t)` (GPU Gems chapter 1) give the sharp crest shape. On Holly the wave shape comes from textures, not from moving vertices.

Holly plan, flat water plane (all PVR work, no per-vertex wave maths):
1. Base: the sky mirrored (a flipped UV on the sky picture, free). Opaque, 1 textured layer. Optional wobble: a coarse grid of quads whose UV offsets are precomputed frames that the SH-4 only copies out unchanged (no maths in the frame); 16 x 8 cells is 144 vertices.
2. Fresnel: a textured translucent layer whose V coordinate is the screen row. A flat plane's view angle depends only on the row, so a 1D ramp texture holds the Schlick curve exactly. 1 layer. The ramp also blends in the water colour.
3. Depth tint: the fog table with a deep-water fog colour. Absorption goes with path length, which is distance for a flat plane. 0 layers.
4. Sun glitter: two bump-format layers (`PVR_TXRFMT_BUMP`, `K1 + K2 sin(S) + K3 cos(S) cos(R - Q)` in one pass, light direction `Q` from the sun azimuth in the offset colour). Each layer uses a tiling ripple normal map; scroll them in different directions and scales by animating the UVs. Add both. 2 layers. Non-twiddled bump maps need `PVR_FILTER_NONE`.
5. Foam and crest: one textured translucent layer, a white foam texture scrolling over the surface. A PAL8BPP bank with a threshold shape (`cel4`-like steps) on a wave-height texture gives hard foam edges. 1 layer.

Registers and LUTs: R0 for the sky base and Fresnel mix; bump layers add into R0; palette bank 0 for foam steps; fog table for tint.

Cost (water covering the lower half of the frame, 5 layers):
- at 640 x 480: 153,600 px x 5 x 13 ns = 10 ms. Too much.
- inside a 320 x 240 frame (water is 320 x 120 = 38,400 px): 2.5 ms, brought up by the frame upscale at no extra layer
- a nearer-water-only version (bump layers confined to the near third of the water): about 1.8 ms at 320 x 240

Limits: no real displacement of silhouettes (the horizon stays flat). A boat's wake or a rock needs a small foam sprite drawn on top. The reflection is the sky only; nothing else is mirrored.

References: GPU Gems chapter 1, https://developer.nvidia.com/gpugems/GPUGems/gpugems_ch01.html (found by search). Schlick Fresnel is standard (`F0 + (1 - F0)(1 - cos)^5`).
SH4DER-PVR reference: `demo/OCEAN.md` and `wiki/effects/water.md`. The ocean demo samples Gerstner waves at every vertex of a mesh up to 23,040 triangles (11,737 vertices) and sends them to the TA; `OCEAN.md` states that 33.3 ms was not yet measured on a console, so there is no ledger figure to quote. Its cost sits in vertex work and TA volume, not in pixel fill. Where its time goes is explained in 05-cloud-ocean-speed.md.

### 6. Heat haze and refraction

What it does: air above a fire or hot ground shimmers; things seen through it ripple.

GLSL form: `uv' = uv + A * (tex(noise, uv * f + t).xy * 2.0 - 1.0) * mask; color = tex(scene, uv');`

Maths: refraction in screen space is sampling the frame at a slightly wrong place. A scrolling noise supplies the offset and a mask limits it to the hot area.

Holly has no dependent UV read, so two substitutes:

1. Low-frequency wobble: a grid of quads over the hot region with the frame as the texture. Each vertex has a UV offset taken from a precomputed table of offset frames (looped, say 16 frames). The SH-4 copies the frame's table to the TA unchanged. A 16 x 6 cell grid is 119 vertices. The chip interpolates the offsets between vertices, so the ripple is smooth. 1 layer.
2. High-frequency shimmer: blend two copies of the frame shifted a few texels apart in opposite directions, weighted by a scrolling noise map. In HACC form (`R0.a` scalar lane verified in E4 of the probes):
```
mov.r0 %r0, copy_A        ; frame shifted +d
(write the noise texture into R0.a)
mask.a0 copy_B            ; frame shifted -d, blended by R0.a: lerp(A, B, noise)
```
3 layers. Per pixel the result flickers between two offsets, which reads as shimmer.

Registers: R0 and its alpha lane `%a0`; frame in a vreg or the low-res frame texture.

Draw order: draw the haze layers in the translucent list of the same scene as the opaque world, sampling last frame's picture. The opaque world's Z test then removes haze pixels where something nearer stands in front. The one-frame delay is not visible for a haze, which is soft.

Cost for a hot strip 640 x 120 (76,800 px):
- wobble only: 1 layer, 1.0 ms at 640 x 480 or 0.25 ms in a 320 x 240 frame (strip 320 x 60)
- wobble and shimmer: 4 layers, 4.0 ms at 640 x 480 or 1.0 ms in a 320 x 240 frame

References: GameDev.net ShaderLab, "Heat Haze Distortion", https://gamedev.net/shaderlab/38-heat-haze-distortion/ ; SFML wiki heat haze shader, https://github.com/SFML/SFML/wiki/Source:-HeatHazeShader (both found by search, not opened in full).
SH4DER-PVR reference: `wiki/effects/warp.md` (mesh warp with texture, "mesh" and "pixel" send variants) and `uvwarp.md` (a w x h table of UV offsets, up to 256 x 256 cells). Neither lists a cost.

### 7. Summary table

Cost per effect, ESTIMATE. "Native" = drawn at 640 x 480 final size. "Low-res" = built in a 320 x 240 frame or 96 x 64 target, then upscaled once by the frame present that is already needed.

| Effect | Recommended design | Native 640 x 480 | Low-res route |
|---|---|---|---|
| Depth fog | Fog table in the scene pass | 0 to 0.05 ms | the same |
| Height fog | Table plus horizon gradient band | 0.8 ms (1 band) | 0.2 ms |
| Height fog, valley | 2D fog texture on terrain | 2.0 ms | 0.5 ms |
| AO lite | Depth unsharp mask, shared depth image | 5.2 ms | 2.2 ms |
| Contact AO | Cheap-shadow modifier volume | about 0 | about 0 |
| God rays | Zoom doubling at 96 x 64 | 2.9 to 5.3 ms | 2.3 ms |
| Water | 5 layers on the lower half | 10 ms | 2.5 ms |
| Heat haze | Wobble grid, optional shimmer | 1.0 to 4.0 ms | 0.25 to 1.0 ms |

If all are used together, the shared pieces are: one depth image (AO, rays, fog gating), and one low-res frame whose single upscale (about 6 ms with HUD) carries the rest. The low-res column adds to about 8 ms, which fits a 60 fps frame beside the roughly 6 ms present pass.

### 8. Unverified assumptions needing a probe

1. Fog type on a re-kicked scene cannot change; a real second submit is assumed.
2. Fog-table swap between kicks (the spec verifies colour clamp, palette base, render address and cheap shadow only).
3. `lerp` through the `R0.a` lane with a noise texture written into alpha first (E4 verifies a scalar lerp, not an alpha write from a texture).
4. Two-parameter modifier volumes carrying their own fog type (height fog design C).
5. Depth precision of 6 bits (PVR-042) is enough for AO without banding after the blur.
6. The cost model above: 13 ns for textured layers and 50 us a pass. Only the cloud pass disagrees (2x slower than predicted).

## Part B: outlines, rim light, grading, tonemap, grain, motion blur, depth of field

Scope: outlines, rim light, colour grading with look-up tables, tonemapping, film grain, motion blur, depth of field.
Rule: every design uses HACC passes only (R0, ACC2, the RTT virtual registers %r2..%r5, alpha lanes, `oargb`, colour clamp, PAL8BPP banks, fog table, modifier volumes). No SH-4 per-pixel or per-vertex work. Existing SH4DER-PVR numbers are cost reference only.
Every cost is an ESTIMATE until measured on the console.

### 0. Cost model used for every estimate

Fill-rate figures come from two sources.

- SH4DER-PVR `wiki/limits/budgets.md` (measured, PVR-002, PVR-004): one full-screen translucent layer costs about 3.1 ms at 640 x 480 and about 0.77 ms at 320 x 240.
- HACC `wiki/benchmarks.md`: the 96 x 64 cloud pass is 1558 us for about 11 layers, which is about 0.14 ms a layer. So a small pass has a fixed cost per layer of roughly 0.08 ms on top of the pixel cost.

Assumed layer cost: `0.08 ms + 3.1 ms x (pixels / 307200)`.

| Target size | Pixels | One layer (estimate) |
|---|---|---|
| 640 x 480 | 307200 | 3.1 ms (measured) |
| 320 x 240 | 76800 | 0.77 ms (measured) |
| 192 x 144 | 27648 | 0.36 ms |
| 96 x 64 | 6144 | 0.14 ms |

The 3.2 ms per-pass floor that SH4DER-PVR measured for render targets does not apply when the pass is cut to its tiles (`sh4der_tilecut`, SH4DER-PVR PVR-092). HACC always cuts, which is why its small passes are fast.

Layer counts, from `include/hacc/math/blend_alu.h`: `inv`, `shl1`, `add_col`, `mul_col`, `add r1`, `mul r1` are one layer each. `sub_col`, `sub r1` and `thresh` are three layers each (invert, add, invert). A texture load into R0 or R1 is one layer. `blur2_to_r1` is two layers.

Two facts decide most of the designs below.

1. Full-screen layers at 640 x 480 are 3.1 ms each, so anything of more than two layers has to run in a low-resolution render target and be upscaled by the present pass.
2. The present pass (the upscale quad) is free grading: it computes `clamp(tex * argb + oargb)` with the texture, the quad's colour and the offset colour in one layer that is paid for anyway.

Two silicon facts limit the techniques.

- The blend maths is 8-bit unsigned and saturating. There is no HDR. A "tonemap" is an LDR shaping curve.
- A palette look-up (PAL8BPP) reads an 8-bit index texture. The scene render target is RGB565. Section 3 says what this means and what to probe.

### 1. Outlines from depth and object edges

What it does: draws a dark line where the picture jumps in depth or changes object.

GLSL form (Saito and Takahashi 1990, Sobel/Roberts on G-buffers): sample depth at the pixel and its neighbours, `edge = saturate(k * (abs(d0 - d1) + abs(d0 - d2)))`, then `colour *= 1 - edge`. A normal edge adds `1 - dot(n0, n1)`.
PTX-like form: `sub r1, d0, d1; abs; mul k; sub 1; mul colour`.
Reference: Saito and Takahashi, "Comprehensible rendering of 3-D shapes", SIGGRAPH 1990: https://www.cs.princeton.edu/courses/archive/fall00/cs597b/papers/saito90.pdf (found by search; I did not read the Sobel details in it).

Holly form. HACC's existing `cel_ink.h` takes the scene itself, blurs it with two taps (`blur2_to_r1`, one tap shifted by minus (du, dv), one by plus (du, dv)), subtracts, doubles twice, inverts and multiplies. It finds colour edges, one sided, along one diagonal. Depth and object edges need a clean source, because textures and lighting add false edges to a colour image.

Depth source. Draw the scene again, in black and untextured, into a render target (`%r3`) with `PVR_FOG_TABLE` enabled and a white fog colour. The result is `mix(black, white, table(z))`, which is exactly the table value. The 128-entry table is free to shape, so one pass gives the depth ramp, a stepped depth, or a V-shaped curve for depth of field (section 7). This is the method already named in `docs/HACC_SPEC.md` section 5. It costs one more geometry submission of the same vertices, with no per-vertex maths. If that resubmission is not acceptable, the cheaper substitute is an object-ID pass (one flat colour per object), which finds silhouettes but not creases.

Edge pass, one sided so the line lands on the far side of the silhouette:

1. `R0 = depth` (far is white).
2. `R1 = blur2(depth)`. A background pixel next to an object has `R0 > R1`; an object pixel has `R0 < R1`.
3. `R0 = sub(R0, R1)`: three layers. Only the background side survives, so the outline sits outside the object.
4. `shl1` twice: gain of four.
5. Multiply the scene by `1 - edge`: `inv` then `mul` with the scene texture, or one layer with source factor ZERO and destination factor INVSRCCOLOR if the edge texture is drawn straight into the scene target.

Registers: R0 and R1 only. Render targets: depth `%r3` (RGB565 grey, `h + 2` rows for the PVR-021 hold-back), edge result can stay on chip.

Layers: 2 (blur) + 3 (sub) + 2 (gain) + 2 (apply) = 9, or 7 with the destination-factor trick.
Plus the depth pass: a re-draw of the scene as black polygons. Estimate 1.7 ms at 192 x 144 (the arena pass measured 1642 us with lighting and textures, so this is a safe upper bound).

| Resolution | Edge layers | Depth pass | Total (estimate) |
|---|---|---|---|
| 192 x 144 | 9 x 0.36 = 3.2 ms | 1.7 ms | 4.9 ms |
| 320 x 240 | 9 x 0.77 = 6.9 ms | 2.0 ms | 8.9 ms |
| 640 x 480 | 9 x 3.1 = 27.9 ms | 3.0 ms | 31 ms, not viable |

Line width is one low-resolution pixel (3.3 px at 192 x 144 upscaled to 640). That fits a toon look. A thin line needs the 320 x 240 target.

Improvements over the existing `cel_ink`:
- Symmetric edge: also compute `R1 - R0` and add. +4 layers, thicker line on both sides.
- Two diagonals (a second `blur2` rotated 90 degrees): lines in every direction, +5 layers. The one-diagonal version misses edges that run along the tap direction.
- Keep the inverted hull (`cel_outline.h`) for characters: it costs almost no pixels. Use the depth edge for terrain, props and the places hulls cannot cover (intersections, the horizon).

Normal edges are not possible without per-vertex normals in colour (SH-4 work) or baked normals that rotate with objects. Do not offer them.

### 2. Rim light

What it does: brightens the edge of a surface that faces away from the camera, or toward a back light.

GLSL form: `rim = pow(1 - saturate(dot(N, V)), p); colour += rim * rimColour * lightMask`. Based on Fresnel-style grazing-angle reflection (Schlick's approximation). I did not find or verify a reference URL for this; treat the formula as textbook.

Holly has no per-pixel normal. The workable PVR-only form is an image-space inner rim: the band just inside a silhouette that faces the light.

1. Reuse the depth target of section 1.
2. Take the two taps along the screen-space direction toward the light, not diagonal: `R1 = blur2(depth)` with `(du, dv)` pointing at the light.
3. `R0 = sub(R1, R0)` (the swapped sign of the outline). It is positive on object pixels whose neighbour toward the light is background: exactly the silhouette edge that faces the light.
4. `shl1` once or twice for gain.
5. `mul_col` by the rim colour, then `add` into the scene: `add_r1_to_r0` or `add` with the scene as source.

Layers on top of the outline pass: depth reload 1, blur 2, sub 3, gain 1, tint 1, add 1 = 9 layers alone, or 5 more when the outline already has the blurred depth (the registers are overwritten, so a reload is still needed: plan for +7).
Estimate at 192 x 144: 9 x 0.36 = 3.2 ms (+ the shared depth pass). At 320 x 240: 6.9 ms.

Cheaper rim, static scenery only: bake the rim into vertex colour at load. It needs no per-frame work and is correct only while the object does not turn. Say so wherever it is used.

### 3. Colour grading with look-up tables

What it does: remaps colour by a curve or table: warm shadows, teal highlights, a mood.

GLSL form (GPU Gems 2 chapter 24): `colour = texture3D(lut, scene.rgb).rgb`, with a 16 or 32 cube. Reference: https://developer.nvidia.com/gpugems/GPUGems2/gpugems2_chapter24.html (confirmed by search).
PTX-like form: `tex.3d` with the pixel colour as coordinates.

Holly has no dependent texture read, so a 3D LUT is impossible. Four tiers, from free to costly:

| Tier | What it gives | Holly form | Cost |
|---|---|---|---|
| A. Present-pass fold | Per-channel gain up to 1 and per-channel lift: tint, fade, dim | The present quad's colour is the gain, `oargb` is the lift: `clamp(tex * argb + oargb)` | 0 extra layers |
| B. Colour clamp | Black crush, white clip, a hard toe and shoulder | `hacc_clamp_step_set` (global register, per kick) | 0 layers |
| C. Palette grade | Any 256-entry remap, any colour, of every palette-textured polygon | Bake the grade into the 4 x 256 ARGB palette banks at load and when the grade changes (`hacc_lut_upload_bank`); `swap.pal` hot swaps a bank between kicks | 0 layers; a 256-entry table write |
| D. Gain above 1 and contrast | `(x - 0.25) * 2` style contrast | `sub_col` (3) + `shl1` (1), at low resolution | 4 layers |

Tier C is the closest Holly gets to a 3D LUT, but only for content that uses 8-bit palette textures. A grade is then a re-bake of up to 1024 table entries. That is table preparation, not per-pixel work.

Screen-space LUT (gradient map). `PAL8BPP` needs an 8-bit index. The scene is RGB565. Two open questions for a probe (suggest `probes/06_pal_readback`), both UNVERIFIED:
1. Can PAL8BPP read a non-twiddled texture at all? HACC's probes only use twiddled index textures.
2. If it can: an RGB565 grey pixel has its 8-bit grey value (almost) in its high byte. Reading the render target as an 8-bit texture of twice the width with nearest filtering would hit that byte at every pixel centre, and the palette would then turn grey into any colour. That would make a one-layer gradient map and a one-layer ACES curve (`hacc_lut_fill_aces`) possible on a grey or luma image.
Until a probe confirms this, do not plan on it. Without it, the existing LUT banks serve index-texture content only (cel ramps, fog-like ramps in textures, the divide table), not the finished scene.

Saturation and hue need luma, and Holly cannot mix channels. Without the palette read-back, saturation changes are out. A render of the scene in grey (a second pass with grey textures) is the only PVR-only luma source.

Recommended: tiers A and B always, tier C for palette-textured assets, tier D only at 192 x 144 or 320 x 240.
Estimate for tier D: 4 layers = 1.4 ms at 192 x 144, 3.1 ms at 320 x 240, 12.4 ms at 640 x 480.
SH4DER-PVR has the same ideas as full-screen layers (`sh4der_look.h`, `sh4der_clampblend.h`); `clampblend` says its subtract is three full-screen layers and should be kept to a small target. Same conclusion.

### 4. Tonemapping

What it does: squeezes a high-range image into the display range with a soft toe and shoulder.

GLSL form: ACES fit (Narkowicz), `y = x(2.51x + 0.03) / (x(2.43x + 0.59) + 0.14)`; Reinhard `y = x / (1 + x)`; Hable filmic. HACC already holds the ACES constants in `lut_pal.h` (`HACC_LUT_ACES_A..E`).
References: Narkowicz's post, https://knarkowicz.wordpress.com/2016/01/06/aces-filmic-tone-mapping-curve/ (address from memory; the search did not return it, so unverified; the coefficients match the search note at https://scrapbox.io/0b5vr/ACES_Filmic_Tonemapping); MJP, "A Closer Look at Tone Mapping", https://therealmjp.github.io/posts/a-closer-look-at-tone-mapping (found by search); Hable, GDC 2010 "Uncharted 2: HDR Lighting" (found by search as slides, no direct link verified).

On Holly the input is already 8 bits and clipped, so there is nothing to compress. What the player sees as "filmic" is the S-curve: a gentle toe and a soft shoulder. Real HDR needs light values above 1 kept in a buffer; the tile buffer and RGB565 targets cannot.

PVR-only forms:
- Shoulder `1 - (1 - x)^2`, which is `2x - x^2`: `inv`, load `1 - x` into R1, `mul` (square), `inv`. About 6 layers (load R0 1, inv 1, load R1 1, inv R1 1, mul 1, inv 1).
- Toe `x^2`: load R0, load R1, `mul`: 3 layers.
- A full S-curve is a blend of the two weighted by `x`; that needs the scalar lane (`mask.a0`) loaded with `x`, and I did not find a one-layer way to load a colour into the alpha lane. Use the shoulder alone plus the colour clamp for the toe.
- ACES on index content: `hacc_lut_fill_aces` into a bank, one layer (see section 3 for the open question on the scene).
- Exposure: free, in the present quad's colour and `oargb`.

Estimate for the shoulder: 6 layers = 2.2 ms at 192 x 144, 4.6 ms at 320 x 240, 18.6 ms at 640 x 480 (not viable).
Recommendation: lighting authored to fit 0..1 with the clamp doing the toe and shoulder (free), exposure folded into the present quad. Add the 6-layer shoulder only in the low-resolution target and only for scenes with blown-out light.

### 5. Film grain

What it does: adds fine random noise so flat areas look like film.

GLSL form: `colour += (hash(uv + frame) - 0.5) * amount`; Jimenez's version scales the grain by brightness so it is strongest in mid-tones. Reference: Jimenez, "Next Generation Post Processing in Call of Duty: Advanced Warfare": https://www.iryoku.com/next-generation-post-processing-in-call-of-duty-advanced-warfare/ (the talk is confirmed; the search did not show what it says about grain, so I make no claim about its method).

Holly form: one grey noise tile, drawn as a multiply layer: `R0 = R0 * tile`, where the tile holds values of about 0.94 to 1.0. The tile repeats across the screen; its UV origin jumps by a random offset each frame, which costs nothing. SH4DER-PVR's `sh4der_lens` does the same with its grain tile (`SH4DER_LENS_GRAIN_AMP` 0.06); its note says an optional second layer keeps average brightness, because a multiply-only grain darkens the picture by amp x (1 - tile average).

Cost: one layer, or two with the brightness-neutral add.
Where to put it: inside the low-resolution render target, before the upscale. The grain then arrives enlarged by the upscale (2 to 3 pixels), which is close to the look of 16 mm grain, and costs 0.36 ms at 192 x 144 against 3.1 ms at 640 x 480.

| Resolution | One layer | Neutral (two layers) |
|---|---|---|
| 192 x 144 | 0.36 ms | 0.72 ms |
| 320 x 240 | 0.77 ms | 1.5 ms |
| 640 x 480 | 3.1 ms | 6.2 ms |

VRAM: one 64 x 64 or 128 x 128 tile, 8 to 32 KB (RGB565 or ARGB4444).

### 6. Motion blur

What it does: smears moving things along their motion.

GLSL form (GPU Gems 3 chapter 27): a velocity buffer, then N taps along each pixel's velocity: `sum += texture(scene, uv + v * t_i) / N`. Reference: https://developer.nvidia.com/gpugems/gpugems3/part-iv-image-effects/chapter-27-motion-blur-post-processing-effect (found by search).
PTX-like form: a loop of `tex` and `fma`.

Holly cannot move a lookup by a per-pixel velocity. Three PVR-only forms, all with the same velocity across the whole screen:

1. Temporal trail (cheapest). Keep last frame's result in a virtual register. Each frame: `R0 = lerp(new, history, a)` with a vertex alpha, then write the result to the other virtual register (ping-pong). One blended layer plus the kick that writes the new history. Shift the history's UV by a constant to follow a camera turn (SH4DER-PVR's `sh4der_taa.h` has the same shift). Limit: the history is RGB565, so low bits are lost every frame; keep `a` at 0.5 or below and expect slight banding.
2. Constant-offset taps. For a pan: K layers, each the same quad with the UVs shifted by `t_i * v`. For a speed or zoom blur: K layers with the UVs scaled about the centre. For a roll: K layers with the corner UVs rotated. Blend each layer with alpha `1 / (i + 1)`, so the screen holds a running average. This costs K layers of the target.
3. Object trails: draw the object's last-frame silhouette with the history texture (a ghost). Only worth it for hero objects.

Estimates:

| Form | 192 x 144 | 320 x 240 | 640 x 480 |
|---|---|---|---|
| Temporal trail, 1 layer | 0.36 ms | 0.77 ms | 3.1 ms |
| 4 taps | 1.4 ms | 3.1 ms | 12.4 ms |

VRAM: two RGB565 targets with the two guard rows: 192 x 144 is about 108 KB; 320 x 240 about 308 KB; 640 x 480 about 1.2 MB (too much; the tatooine demo already uses 7.6 of 8 MB).
Recommendation: the temporal trail at 320 x 240 or smaller.
SH4DER-PVR's `sh4der_trail.h` draws up to three shifted copies of the front buffer (its default `SH4DER_TRAIL_COPIES` 3); it is the same method as form 2, reading the screen instead of a virtual register.

### 7. Depth of field

What it does: keeps one distance sharp and softens the rest.

GLSL form (GPU Gems 3 chapter 28, Hammon, Infinity Ward): from depth, compute a circle of confusion `coc = saturate(abs(z - focus) / range)` (stronger on the near side), blend between the sharp scene and one or two blurred copies by `coc`. Reference: https://developer.nvidia.com/gpugems/gpugems3/part-iv-image-effects/chapter-28-practical-post-process-depth-field (found by search; the chapter's details were not fetched).
PTX-like form: `sub; abs; mul; lerp(sharp, blur, coc)`.

Three Holly forms, cheapest first.

A. Per-polygon mip bias, zero layers. Each polygon's header carries a mip bias (a quarter level a step). Pick the bias from the polygon's distance from the focus. The textures need mipmaps. Only textures soften; outlines and flat colour stay sharp. SH4DER-PVR's `sh4der_dofmip.h` computes the codes (12 codes, 4 to 15, batch by code). HACC's `hacc_mip_compile_hdr` is the same switch. Cost: no pass, no copy, no extra video memory.

B. Focus band or disc by vertex alpha, one or two layers. Draw a downscaled, blurred copy of the scene over the screen with a static mesh whose vertex alpha is 0 in the sharp zone and rises outside it. The Gouraud interpolation of alpha makes the ramp for free. The blurred copy is the low end of the bloom chain (`hacc_bloom_wide_*`, 96 x 64 down to 12 x 8), run with the bright-pass threshold at 0. Layers: 1 for the blend. At 320 x 240 that is 0.77 ms plus about 1.3 ms for the chain (measured for the bloom chain in `wiki/benchmarks.md`). The sharp zone is fixed on the screen (tilt-shift, a close-up disc), not tied to scene depth.

C. True depth-driven blend. Needs the depth target of section 1, with the fog table loaded as a V-shaped curve, so the grey value is already `coc`. Then, with the blurred copy from B:
1. `R0 = coc` (texture load), `inv R0` gives `1 - coc`.
2. `R0 = R0 * sharp scene` (`mul` with the scene texture).
3. `R1 = coc` (load), `R1 = R1 * blurred scene` (`mul` with the blurred copy).
4. `R0 = R0 + R1` (`add_r1_to_r0`).
Layers: 1 + 1 + 1 + 1 + 1 + 1 = 6. Plus the blur chain (1.3 ms) and the depth pass (1.7 to 2 ms).

| Form | 192 x 144 | 320 x 240 | 640 x 480 |
|---|---|---|---|
| A. mip bias | 0 | 0 | 0 |
| B. alpha band | 0.36 + 1.3 = 1.7 ms | 0.77 + 1.3 = 2.1 ms | 3.1 + 1.3 = 4.4 ms |
| C. depth blend | 2.2 + 1.3 + 1.7 = 5.2 ms | 4.6 + 1.3 + 2.0 = 7.9 ms | 18.6 + 1.3 + 3.0 = 23 ms, not viable |

Limits of C: the blur is one fixed softness (no per-pixel radius), near objects do not bleed over far ones, and the 565 targets can band. Recommendation: A everywhere (it is free), B for dialogue and menus, C only for a hero scene at 192 x 144.

### 8. Summary table, all estimates

| Technique | Layers | 192 x 144 | 320 x 240 | 640 x 480 | Best form |
|---|---|---|---|---|---|
| Depth outline | 9 + depth pass | 4.9 ms | 8.9 ms | no | 192 x 144 target, keep hull for characters |
| Rim light | 9 (7 more with outline) | 3.2 ms | 6.9 ms | no | light-direction taps on the shared depth target |
| Grade, present fold | 0 | 0 | 0 | 0 | present quad colour and `oargb` |
| Grade, contrast | 4 | 1.4 ms | 3.1 ms | 12.4 ms | low res only |
| Grade, palette | 0 | 0 | 0 | 0 | palette-textured assets only |
| Tonemap, shoulder | 6 | 2.2 ms | 4.6 ms | no | clamp first, shoulder only if needed |
| Film grain | 1 (2 neutral) | 0.36 ms | 0.77 ms | 3.1 ms | inside the low-res target |
| Motion blur, trail | 1 | 0.36 ms | 0.77 ms | 3.1 ms | temporal history in a virtual register |
| Motion blur, 4 taps | 4 | 1.4 ms | 3.1 ms | 12.4 ms | pans and zoom only |
| DoF, mip bias | 0 | 0 | 0 | 0 | everywhere |
| DoF, alpha band | 1 + chain | 1.7 ms | 2.1 ms | 4.4 ms | dialogue, menus |
| DoF, depth blend | 6 + chain + depth | 5.2 ms | 7.9 ms | no | hero scene only |

### 9. Open questions and checks for the console

1. Can PAL8BPP read a non-twiddled texture? Can an RGB565 render target be read as an 8-bit texture of twice the width to get a grey index? (Sections 3, 4.) One small probe answers both and unlocks one-layer ACES, gradient map and saturation.
2. Does the fog table colour-mix path give an exact `mix(0, white, table(z))` with a black untextured polygon? `E7 FOG_RAMP` in `wiki/benchmarks.md` verified the table on a coloured polygon, not this case.
3. Can the colour of a depth target be turned into the R0 alpha lane (`%a0`) in one layer? If yes, DoF form C drops from 6 layers to 3 and the S-curve tonemap becomes possible.
4. Layer costs above are fitted from two sources; measure one 192 x 144 layer and one 320 x 240 layer in a tilecut pass to replace the model.
5. The edge and rim sign conventions (far is white) assume the fog table ramps from black near to white far. Check on the console before building on it.
