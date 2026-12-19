# PBR materials on Holly: ten 256 x 256 materials, PVR only

Who this is for: anyone building materials for HACC scenes. Every figure marked "estimate" is unmeasured.

The build spec with exact pass lists, constants and corrected layer counts is
[09-pbr-suite-spec.md](09-pbr-suite-spec.md). Where the two pages differ, page 09 is right.

Rule applied throughout: every pixel is lit by Holly passes. Every material is baked textures,
palette (LUT) banks, bump-unit passes, the offset colour (oargb), the colour clamp, fog table and
mip bias. The only SH-4 input is one light word per draw, and that belongs to the optional hybrid
layer (`include/hacc/hybrid/`). Section 6 says what is a PVR pass and what is a hybrid helper, and
gives the fixed-light version that needs no hybrid layer.

## 1. What Holly can and cannot do for PBR

Holly has no per-pixel lighting maths, no dependent texture read and no depth compare in the
texture unit. What it does have is listed here, with where each piece lands in a PBR model.

| PBR term | Holly mechanism | Source |
| --- | --- | --- |
| Base colour (albedo) | Baked texture: VQ, PAL8BPP or RGB565 | sh4der-pvr wiki/effects/ground.md |
| Ambient occlusion, cavity | Multiplied into the albedo at bake time (free) | standard PBR practice |
| Diffuse N.L per pixel | Bump unit: `level = K1 + K2 sin S + K3 cos S cos(R - Q)` from a stored normal and one light word in the offset colour | sh4der_bumplit.h; HACC math/trig_bump.h |
| Specular lobe (N.H) | Same bump unit with the light word set to the half vector, then a ramp: subtract a threshold, double (`shl1`) a few times | HACC_SPEC.md mnemonics |
| Specular colour F0, metalness | Palette bank (LUT) on a per-texel material index, or the tint in a pass colour | HACC lut_pal.h |
| Reflection strength (the split-sum scale and bias) | `fma`: `clamp(tex * argb + oargb)` with `argb = F0 * A`, `oargb = B` | ARCHITECTURE.md section 3.3; Karis 2013 |
| Roughness as blur of a reflection | Mip bias on a prefiltered environment texture | ARCHITECTURE.md section 3.6 |
| Toon or hard specular spot | Inverted colour clamp (`%c`), a step at one level | HACC_SPEC.md section 2 |
| Wet, dry, tinted or damaged variants | Swap the palette bank between draws, no new texture | HACC_SPEC.md `swap.pal` |
| Detail fade with distance | Fog table, no extra layer | `fog.ramp` |

Not possible on Holly:

- True Fresnel. It needs N.V per pixel with a changing view vector. The best stand-in is a
  rim from the bump unit with the light word aimed along the texture normal, then inverted. It is
  only right while the camera looks down the texture normal (floors seen from above, signs, panes).
- Per-pixel GGX or any lobe shape that depends on a moving view. The lobe is a linear ramp on
  N.H, built from the bump unit's cosine term.
- A moving light or camera without the light word changing. The bump unit works in the texture's
  own frame. See section 6.
- Normals that point below the surface. The elevation byte covers 0 to 90 degrees only.
- A sharp lobe above roughly Blinn exponent 24 (section 2). The ramp is built from 8-bit levels
  and bands before that.
- Refraction. There is no dependent read. Frosted glass is a blurred copy of the scene drawn
  through the pane. Clear refraction is out.
- Energy conservation, several lights, image-based diffuse that follows the camera. Bake
  ambient and sky light into the albedo instead.
- A bump texture that is not twiddled with bilinear filtering hangs the chip (ARCHITECTURE.md
  section 5; sh4der-pvr CORE 26). HACC's own `trig_bump.h` uses the non-twiddled format with the
  filter off, which shows hard texel blocks when magnified. For smooth results use a twiddled
  bump texture with bilinear, reported safe by skmp and not yet measured here.

## 2. How the pieces work

### 2.1 The bump unit as a one-light, per-pixel lighting engine

A bump texel is 16 bits: the high byte S is the normal's elevation above the surface (0 lies in
the surface, 255 points straight out), the low byte R is its direction round the surface
(256 = one full turn). The offset colour of the polygon carries K1, K2, K3 and Q. The chip gives
each pixel `K1 + K2 sin S + K3 cos S cos(R - Q)` in 255ths.

- Diffuse: K1 = 255 (1 - h), K2 = 255 h sin e, K3 = 255 h cos e, where e is the light's
  elevation in the texture frame and Q its direction. That is `(1 - h) + h N.L`. Use h about 0.6
  for stone and wood (half-Lambert feel), 0.5 for skin.
- Specular: K1 = 0, K2 = 255 sin e_h, K3 = 255 cos e_h, with e_h and Q now the half vector
  between light and view. The level is N.H.
- Rim or sheen: K1 = 0, K2 = 255, K3 = 0 gives `sin S` = N.V when the view runs down the texture
  normal. Inverting it (`255 - level`) gives `1 - N.V`.

### 2.2 Turning N.H into a glossy lobe (estimate)

Blinn-Phong `cos^n` falls to half at `x = 0.69 / n` where `x = 1 - cos`. A linear ramp
`clamp((N.H - t) / w)` with width `w = 1.39 / n` matches that half point. On Holly:
subtract `t = 1 - w` (the three-layer saturating subtract), then double `log2(1 / w)` times.

| Roughness r | alpha = r^2 | Blinn n = 2/alpha^2 - 2 | Ramp width w | Gain | Doubles | Layers (bump + sub 3 + doubles) |
| --- | --- | --- | --- | --- | --- | --- |
| 0.80 | 0.64 | 2.9 | 0.48 | 2 | 1 | 5 |
| 0.70 | 0.49 | 6.3 | 0.22 | 4 | 2 | 6 |
| 0.60 | 0.36 | 13 | 0.11 | 8 | 3 | 7 |
| 0.50 | 0.25 | 30 | 0.046 | 16 | 4 | 8 |
| 0.40 or less | 0.16 | 76 | 0.018 | 55 | 6 | 10 |

Rough materials (r 0.75 and up) skip the subtract and multiply the bump level by itself n times
instead (the power chain of page 09, section 2.5, which needs a probe), which costs `n + 1` layers. The bump level on its
own is a flat bright haze, not a highlight. Below r 0.5 the ramp
spans fewer than 12 levels of an 8-bit value and shows visible bands. For r 0.5 and below,
bake the highlight into the albedo for a fixed light, or build a hard spot with the colour-clamp step (page 09, section 2.5; one layer if the clamp acts on the bump output, three if not).

This is an estimate of the look, not a measured match. The chip's cosine is close to a true
cosine but not equal; allow a few codes (sh4der_bumplit.h comment).

### 2.3 Accumulator plan for a specular chain

The chain needs its own accumulator. This page first put it in ACC2 (`%r1`) with the lit albedo in R0; page 09 swaps the roles (chain in R0, lit albedo in ACC2) so that every doubling uses a header that already exists.

1. `mov.r1`: the bump level (spec word) into ACC2.
2. `sub.r1 t`: three layers.
3. Doubling: the table in HACC_SPEC.md lists `shl1.r0` only. For ACC2 either `add.r1` of the same
   source twice or a probe of `shl1.r1`. Needs a probe before relying on it.
4. `mul.r1` by the material mask through a LUT bank (this is where metalness and F0 colour enter).
5. `add.r0.r1`: add the highlight to the lit albedo.

### 2.4 Roughness and metalness through a LUT (the "material mask")

One PAL8 or PAL4 texture, the material mask, holds an index per texel. A palette bank turns the
index into an ARGB colour: the specular colour (F0, so metals get their tint, plastics grey 0x0a
to 0x30) and its strength. Metalness m becomes `F0 = lerp(0.04, albedo, m)`. The bake also turns
the albedo diffuse into `albedo * (1 - m)`. Because the palette is a table, wear (paint chipped
off bare metal) is one more index value, not a new pass.

Roughness per texel scales the strength only. Lobe width is shared by the whole draw. A material
with two very different roughnesses (paint over bare metal) needs two spec chains.

Palette budget: the chip holds 1024 palette entries in total: 4 PAL8 banks or 64 PAL4 banks,
shared by every material on screen (HACC lut_pal.h uses 4 banks of 256 ARGB8888). Ten
materials do not each get a bank. Plan: PAL4 masks (16 levels, 16 entries each) for most
materials, PAL8 only where the albedo itself is paletted.

### 2.5 Reflection and matcap

Holly has no sphere-map unit. A normal-to-UV lookup costs per-vertex SH-4 work, so a live matcap
on a turning object is outside the rule. Three PVR-only forms remain:

1. Baked reflection in the albedo, for a fixed camera and fixed light (the "anime fight" arena
   and any view-model). Highest quality and 1 layer.
2. A planar or world-mapped environment layer: an ordinary texture whose UVs are the world
   position, computed once at load. It reads as a sky reflection on floors, water, windows and
   panels, and holly's perspective-correct mapping gives it parallax for free. One layer.
3. A prefiltered environment texture with mip bias as roughness. Prefilter a panorama into a
   mip chain with GGX (Karis 2013). Mip level = r * (levels - 1). The strength is
   `fma(tex, F0 * A, B)`. A and B come from the split-sum lookup image in Karis 2013 at the
   material's typical N.V (about 0.7). Typical A 0.75 to 0.95, B 0.02 to 0.08 for r 0.3 to 0.7
   (estimate, read from the published figure, not computed here).

Matcap libraries (reference only): github.com/nidorx/matcaps. Its README says the images were
collected from many sites with unclear authorship, so do not ship them. Make the environment and
matcap textures in-house, from a CC0 HDRI (Poly Haven) or by painting.

## 3. Formats and VRAM for one 256 x 256 texture

Mip chains add one third. PVR twiddled is required for mipmaps and for bilinear bump.

| Format | No mips | With mips (estimate, plus a few bytes) | Notes |
| --- | --- | --- | --- |
| RGB565 / ARGB4444 / ARGB1555 | 131,072 B | 174,762 B | ARGB4444 gives a 4-bit alpha mask |
| PAL8BPP | 65,536 B | 87,381 B | Palette is in CRAM, bank-limited |
| PAL4BPP | 32,768 B | 43,691 B | 16 colours, 64 banks |
| VQ (RGB565 codebook) | 18,432 B (2,048 codebook + 16,384 indices) | 23,893 B | About 7:1 against RGB565 |
| Bump (S, R), 16 bits | 131,072 B | not documented | Twiddled for bilinear; no mips assumed |
| Bump 128 x 128 | 32,768 B | not documented | Half size, fine for most relief |
| Bump 64 x 64 | 8,192 B | not documented | Tiled, repeating |
| YUV422 | 131,072 B | n/a | No saving over RGB565; its signed chroma is used by HACC for other tricks |

Whether a bump texture can be VQ-compressed is not documented in the sources read. Do not
assume it. A bump texture stored as 128 x 128 or 64 x 64 and tiled is the safe saving.

## 4. Cost model (estimate)

Measured data to anchor on (wiki/benchmarks.md): a 640 x 480 pass of the Twin Sun demo with mist,
hotspots, grain and HUD costs 22.3 ms for roughly 5 layers, or about 4.5 ms per full-screen layer
(14 ns per pixel-layer). The cloud pass (96 x 64 RTT, about 10 layers) costs 1.56 ms for about
61,000 pixel-layers: 25 ns, the tile overhead of a small target roughly doubles it.

- Estimate used below: 12 ns per pixel-layer on a large target (a 640 x 480 layer about 3.7 ms),
  20 ns on small ones.
- A bump layer may cost more than a textured layer. The sources do not give a figure. Probe it
  before trusting these numbers.

Cost per 10,000 screen pixels (about 100 x 100) is `layers x 0.12 ms`. This is the estimate
made before the console runs. The measured rates, 0.10 ms for an untextured layer and 0.21 ms
for a textured one per 10,000 covered pixels, and the cost of each material, are in
[09-pbr-suite-spec.md](09-pbr-suite-spec.md) section 5. A material costs only for the pixels its
mesh covers; it does not need a small render target.

## 5. The ten materials

Light word used in all rows unless stated: light elevation 50 degrees, so diffuse
K1 = 102, K2 = 117, K3 = 98 (h = 0.6) and the spec word for a view along the normal has half
vector elevation 70 degrees, so K1 = 0, K2 = 240, K3 = 87. Q is the light's direction byte in the
texture frame.

How to read "layers": albedo draw, then the bump multiply, then any spec chain, then the glass or
sheen extras. The cost column is estimate ms per 10,000 pixels.

Bake source for all of them: a CC0 PBR set (Color, NormalGL, Roughness, Metalness, AO,
Displacement) from ambientCG (https://ambientcg.com, categories such as Metal, Wood, Rock, Bricks,
Fabric, Ground, Plastic) or Poly Haven (https://polyhaven.com/textures). Both are CC0, so the
baked results can ship. Category URLs are the pattern of the sites; specific asset names need
choosing by eye and were not opened for this note.

Common bake steps:

1. Albedo = Colour x lerp(1, AO, 0.6). For metals use Colour as F0 and drop the diffuse.
2. Normal to bump texel: `S = asin(nz) * (2 / pi) * 255`, `R = atan2(ny, nx) * 256 / 2pi`
   (the same convention as sh4der_bumplit_texel). Flip the green channel if the source is
   DirectX style. Any normal below the surface is clamped to S = 0.
3. Roughness map to the ramp table in section 2.2 (the tile's mean) and a per-texel strength in
   the mask LUT.
4. Metalness map to `F0 = lerp(0.04, albedo, m)` in the mask LUT.

### 5.1 Brushed metal (steel, aluminium, copper)

- Albedo: F0 colour darkened by AO, with a baked horizon band (a soft bright strip high, dark
  strip low) so it reads as a reflection. Steel 0.56 0.57 0.58, aluminium 0.91 0.92 0.92,
  copper 0.95 0.64 0.54, gold 1.00 0.77 0.34.
- Metalness 1: no diffuse layer. All colour is the baked reflection plus spec.
- Roughness 0.35 to 0.6, so spec chain of 7 to 10 layers when the highlight must move, or one
  baked highlight for a fixed light. The bump texture carries the brush streaks: the direction
  byte R varies along the streak, giving an anisotropic look without extra maths.
- Spec colour (mask LUT): F0 tint at strength 220 of 255. oargb = B about (10, 10, 10).
- Formats: albedo VQ with mips 23,893 B, bump 256 x 256 131,072 B. Total 154,965 B. Budget pack
  with a 128 x 128 bump: 56,661 B.
- Passes: albedo 1 + spec chain 7 to 10. Fixed light: 2 layers.
- Cost: 0.24 to 1.2 ms per 10,000 pixels.
- Reference: https://ambientcg.com/list?category=Metal ; Filament metal values
  https://google.github.io/filament/Materials.html

### 5.2 Painted metal (car paint, enamel)

- Albedo: flat paint colour, with edge wear and dirt as a darkened second index in a PAL4 mask.
- Metalness 0. Diffuse: bump word h 0.6. Clear coat: a second spec chain, F0 0.04 (grey 0x0a
  to 0x28 in the LUT), roughness 0.45 to 0.55 so 8 layers; keep the chain optional.
- The bump texture is a smooth 64 x 64 orange-peel normal: nearly flat, small S wobble.
- Formats: albedo VQ with mips 23,893 B + bump 64 x 64 8,192 B = 32,085 B. With wear mask PAL4
  32,768 B: 64,853 B.
- Passes: albedo 1 + diffuse multiply 1 + clear coat 8 = 10 (fixed light: 3).
- Cost: 1.2 ms per 10,000 pixels with the full clear coat. Use only on hero pieces.
- Reference: Filament clear coat section, https://google.github.io/filament/Materials.html

### 5.3 Wood

- Albedo: grain colour with AO; flatten any baked directional light out of the source (use
  the diffuse-only or "Color" map).
- Metalness 0, roughness 0.6 to 0.75. Diffuse bump h 0.45 (grain relief is shallow). Spec: no
  chain, a single bump layer with gain 1 and warm-white tint (1.0, 0.9, 0.8) at strength 40.
- Formats: albedo VQ with mips 23,893 B + bump 256 x 256 131,072 B = 154,965 B. Budget: bump
  128 x 128, 56,661 B.
- Passes: albedo 1 + bump multiply 1 + spec 1 = 3.
- Cost: 0.36 ms per 10,000 pixels.
- Reference: https://ambientcg.com/list?category=Wood ; https://polyhaven.com/textures/wood

### 5.4 Stone (granite, slate, rock)

- Albedo: grey-brown colour with a baked cavity. PAL8 works: stone has few distinct tones.
  A PAL8 albedo also gives a wet variant by swapping the palette bank, darker and slightly more
  saturated, with no new texture.
- Metalness 0, roughness 0.8. Bump h 0.7, strong relief. Spec: one layer, grey 25 strength.
- Formats: PAL8 with mips 87,381 B + bump 256 131,072 B = 218,453 B. Budget: VQ albedo 23,893 B +
  bump 128 32,768 B = 56,661 B.
- Passes: albedo 1 + bump multiply 1 + spec 1 = 3.
- Cost: 0.36 ms per 10,000 pixels. Wet variant: same cost, bank swap only.
- Reference: https://ambientcg.com/list?category=Rock ; https://polyhaven.com/textures/rock

### 5.5 Brick and mortar

- Albedo: brick red-brown with colour variation per brick, light mortar. Few colours, so VQ at
  full 256 holds it well.
- Metalness 0, roughness 0.9. The mortar joint is the main normal feature: deep, sharp edge in
  the bump. Bump h 0.8. No spec chain.
- Formats: albedo VQ with mips 23,893 B + bump 256 131,072 B = 154,965 B. Budget: bump 128
  gives 56,661 B but softens the joint; keep 256 for brick.
- Passes: albedo 1 + bump multiply 1 = 2.
- Cost: 0.24 ms per 10,000 pixels.
- Reference: https://ambientcg.com/list?category=Bricks

### 5.6 Plastic

- Albedo: flat saturated colour. A 32 x 32 PAL4 tint (512 B) is enough, or no texture at all.
- Metalness 0, roughness 0.3 to 0.5, F0 0.04 (grey 0x0a to 0x30). Lobe is sharp, so bake it for
  a fixed light; for a moving highlight use the spec chain of page 09 (11 layers with the base and diffuse).
- Bump 64 x 64, very subtle texture (grain), or none.
- Formats: PAL4 tint 512 B + bump 64 x 64 8,192 B = 8,704 B.
- Passes: 4 with the hard step (page 09, section 6.9), or 11 with the ramp chain; 2 baked.
- Cost: 0.36 to 1.2 ms per 10,000 pixels.
- Reference: https://ambientcg.com/list?category=Plastic

### 5.7 Fabric (cloth, canvas, leather-like cloth)

- Albedo: weave colour, AO baked into the thread gaps.
- Metalness 0, roughness 1. No specular highlight. Instead a sheen from the rim formula
  (section 2.1): bump word K2 = 255, then `inv`, then additive with a pale tint at strength 35.
  One extra layer for the rim plus one for the invert.
- Bump: a 64 x 64 weave tile (8,192 B), repeated. h 0.5.
- Formats: albedo VQ with mips 23,893 B + bump 64 x 64 8,192 B = 32,085 B. A 256 woven bump
  131,072 B only for close-up.
- Passes: albedo 1 + bump multiply 1 + rim 1 = 3, with the complement bump texture of page 09 (sections 3.1 and 6.6); 4 with the invert.
- Cost: 0.48 ms per 10,000 pixels. Sheen is correct only for faces near the texture normal.
- Reference: https://polyhaven.com/textures/fabric ; sheen in Filament Materials guide

### 5.8 Skin

- Albedo: bake a soft warm ambient into it: shadows go red, not grey. VQ bands visibly on skin,
  so use RGB565 with mips for hero faces (174,762 B) and VQ for crowd.
- Metalness 0, roughness 0.55, F0 0.028 (broad, weak, oily on nose and forehead through a PAL4
  mask). Diffuse bump with wrap: h 0.5 so K1 = 128, giving the soft terminator.
- Subsurface-lite: `fma` oargb = (38, 10, 5) lifts the darkest area warm, so the shadow edge is red
  rather than black. Costs no extra layer.
- Bump 128 x 128 pores 32,768 B.
- Formats: hero: RGB565 mips 174,762 B + bump 128 32,768 B + mask PAL4 32,768 B = 240,298 B.
  Crowd: VQ 23,893 B + bump 128 32,768 B = 56,661 B.
- Passes: albedo 1 + bump multiply 1 + oily spec 1 = 3.
- Cost: 0.36 ms per 10,000 pixels.
- Reference: https://polyhaven.com/textures/ (skin is not in the CC0 sets: paint it, or use a
  photo-free procedural base); sh4der-pvr wiki/effects/sss.md for the idea of warm transmission.
  True subsurface needs a back light and per-vertex terms, so it stays out.

### 5.9 Glass-like (window, bottle, visor)

- Albedo: ARGB4444 tint at alpha 3 to 6 of 15, so it blends over the scene
  (SRCALPHA / INVSRCALPHA).
- Metalness 0, roughness 0.05 to 0.2: the highlight is a baked streak. Reflection:
  a world-mapped environment layer (section 2.5, form 2), additive, strength about 30.
- Fresnel stand-in: the rim from the bump unit with a smooth normal bump (64 x 64 holding a
  curved normal field), inverted, added as the edge opacity. Valid when the camera looks down
  the texture normal.
- Frosted variant: draw a quarter-size blurred copy of the scene behind it (the bloom downsample
  chain in HACC bloom_wide.h) through the pane. One layer. Clear glass has no refraction.
- Formats: ARGB4444 64 x 64 8,192 B + bump 64 x 64 8,192 B = 16,384 B, plus a shared env texture.
- Passes: 4 (tint, environment, rim, highlight step; page 09, section 6.10).
- Cost: 0.6 ms per 10,000 pixels, all translucent.
- Reference: Filament refraction and transmission, https://google.github.io/filament/Materials.html

### 5.10 Ground (dirt, gravel, grass, paving)

- Albedo: a large tile with mips (essential, ground is seen at a slant). To break tiling add a
  second 64 x 64 detail tile drawn at four times the repeat and multiplied (so 2x: result is 2 x
  detail x base), and a 64 x 64 macro-colour texture at one quarter repeat.
- Metalness 0, roughness 0.9. Bump 128 x 128 at low strength h 0.4.
- Detail fades with distance through the fog table, no layer.
- Formats: albedo VQ with mips 23,893 B + detail 64 x 64 RGB565 with mips 10,923 B + macro
  10,923 B + bump 128 32,768 B = 78,507 B.
- Passes: albedo 1 + detail multiply 1 + macro 1 + bump multiply 1 = 4.
- Cost: 0.48 ms per 10,000 pixels. Ground covers a lot of screen: at 320 x 240 as a half-resolution
  render target, 4 layers cost about 1.5 ms.
- Reference: https://ambientcg.com/list?category=Ground ; sh4der-pvr include/sh4der_ground.h
  (64 x 64 procedural paving, 8,192 B, shipped in the library).

## 6. The light word: PVR passes, hybrid helper, fixed-light version

The bump unit reads its light from four bytes in the polygon's offset colour (the "light word":
K1, K2, K3 and the direction Q). The word is in the texture's own frame, so a moving light or a
turning object changes it.

| Part | Work | Belongs to |
| --- | --- | --- |
| Albedo draw, bump multiply, spec chain, rim, palette bank, environment layer, fog fade | Every pixel of every material | PVR passes |
| Material tables | Palette banks, ramps, mask indices, built at load | Load-time tables |
| Light word update | One 32-bit value per draw, from the light direction in the object's frame (a rotation and an arcsine) | Hybrid helper (per draw) |
| Sun turning (time of day) | Only the direction byte Q changes, one byte per draw | Hybrid helper (per draw) |

The helper does no per-pixel and no per-vertex work. It writes one constant into each draw.

### Fixed-light version, no hybrid layer

Use this when the light and the object do not turn.

1. Compute the light word once at load for each material instance and store it in the polygon's
   header. Nothing changes per frame.
2. The camera may move freely. The bump unit works in the texture's frame, not the camera's.
3. For a baked highlight (metal, plastic, glass), bake it into the albedo for that light. This is
   the highest-quality form and costs one layer.
4. Keep a small number of preset light words (for example a day, a dusk and a night word) and
   choose one per draw from the table. That gives some change over time with no per-frame maths.
5. Costs in section 5 hold for both versions, because the layer counts do not change.

### Options: where the light word comes from

| Choice | SH-4 side | PVR side | Pick it when |
| --- | --- | --- | --- |
| Hybrid helper rewrites the word every draw | A rotation and an arcsine per draw, estimated at a microsecond or less with SH4ZAM; about 0.1 ms for 100 draws | None extra | The light or the object turns freely |
| Preset words (day, dusk, night) chosen per draw | A table index | None extra | The CPU is the bottleneck and a few lighting states are enough |
| Light word fixed at load | None | None extra | Nothing turns |
| Time of day by swapping a palette bank between kicks | None | A palette write and one scene kick per extra state, about 1.3 ms at 192 x 144 for a full scene (from the cel review) | The PVR has room and many materials share one lighting change |
| Highlight baked into the albedo | None | None extra, and it saves the 7 to 10 layers of a moving highlight | Metal, plastic and glass under one fixed light |
| Fewer spec layers (a rougher look) | None | Each doubling removed saves one layer | The PVR is the bottleneck |

## 7. Recommended suite and next steps

1. Ship tier 1 first: albedo plus bump multiply, fixed light word, for wood, stone, brick, fabric,
   ground, skin. Two to four layers each, the cheapest and the closest match to PBR diffuse.
2. Ship tier 2 for plastic, painted metal and metal: a spec chain, optional per material.
3. Probes needed before any of this is relied on, each a small `probes/` test:
   a. Bump with decal and black base into a RGB565 target: grey level, and its curve against a true
      cosine (the sh4der-pvr probe already measured a 3-code offset).
   b. `shl1` on ACC2.
   c. Bump layer cost per pixel against a plain textured layer.
   d. Twiddled bump with bilinear: azimuth seam at the 255 to 0 wrap.
   e. VQ bump texture.
   f. PAL4 mask with 64 banks together with PAL8 banks in use.
4. Bake pipeline: an offline tool (not part of the library) that reads the CC0 maps and writes the
   VQ albedo, bump texels, mask index plus its bank table. Not written; no code in this note.

## 8. References

- Filament materials guide: https://google.github.io/filament/Materials.html
- Karis, Real Shading in Unreal Engine 4 (SIGGRAPH 2013), split-sum and prefiltered environment map:
  https://neil3d.github.io/reading/assets/slides/s2013_pbs_epic_slides.pdf
- Burley, Physically Based Shading at Disney (2012): not opened for this note; look it up by title
  at media.disneyanimation.com.
- ambientCG, CC0: https://ambientcg.com
- Poly Haven, CC0: https://polyhaven.com/license
- MatCap collection (licence unclear, reference only): https://github.com/nidorx/matcaps
- Dreamcast bump unit, `K1 + K2 sin S + K3 cos S cos(R - Q)`: sh4der-pvr wiki/effects/bumplit.md and
  wiki/research/pvr-fixed-function-hacks.md (trick 4 and scene 3), which cite the PowerVR
  hardware manual pp.118 to 120.
- HACC: include/hacc/math/trig_bump.h, lut_pal.h, docs/ARCHITECTURE.md, docs/HACC_SPEC.md.
