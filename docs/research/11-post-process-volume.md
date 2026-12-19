# Post-process volumes and post-process materials

Who this is for: the person who builds HACC's camera effects (bloom, grading, lens effects, whole-picture looks) and wants them driven from the world: boxes and spheres placed in a level that change the picture as the camera enters them. This page designs the volume system, the fixed order of the effects, a "look" setting for whole-picture styles, and a way for a user to build a new camera effect from HACC's own building blocks (a post-process material).

Rule: every pixel is shaded by the PVR. The SH-4 blends a few settings once per frame and writes small tables; it never touches a pixel. Costs are in milliseconds of PVR time. Layer costs are the measured ones (section 2); the costs of whole effects are estimates until each is run. The cost model is in [README.md](README.md).

## Answer in short

- A volume system is cheap. Blending the settings of several volumes is a few dozen float operations a frame on the SH-4. Everything it drives is a HACC pass, a table or a register.
- A look-up table on the finished picture is **not** possible. A palette read needs a twiddled texture (SH4DER-PVR ledger PVR-072, a Sega fact), and a render target is stored in raster order, so the picture cannot be read through a palette. Whole-picture looks therefore come from **regrading the tables the world already draws through**: the 1,024 palette entries, the codebooks of VQ textures, and the colours the SH-4 puts in vertices and in fog. That costs no pixel layers. Two looks are cross-faded by blending their tables on the SH-4.
- Gain above 1 needs no render target. A "boost" blend, `x * (1 + c)`, gives up to x2 in one untextured layer over the picture, and x4 with two. A plain modulate blend cannot go above 1.
- Chromatic aberration is three textured layers that sample the scene with slightly different zoom for red, green and blue. The edges split more than the centre already, with one quad per channel. A tessellated mesh adds a curve.
- At 640 x 480 the whole chain does not fit. The picture is drawn into a smaller target, the effects run there, and one stretch pass (6.3 ms, measured) brings it to the screen. The cheap, standard and cinematic presets cost 6.6, 13.2 and 16.6 ms in a 320 x 240 target (section 8).

## 1. Words used

- **Picture**: the colours of the frame as they stand in the main colour buffer (R0) at some point of the chain.
- **Scene target**: the render target the 3D world is drawn into. When it is smaller than the screen, one **present** pass stretches it to 640 x 480.
- **Layer**: one full-screen (or part-screen) draw with one blend. An **untextured layer** (u) costs 3.1 ms at 640 x 480, 0.78 ms at 320 x 240 and 0.28 ms at 192 x 144. A **textured layer** (t) costs 6.3 ms, about 1.6 ms and 0.61 ms. All are measured.
- **Blend kinds over the picture** `x`: **multiply** `x * c` (c up to 1), **boost** `x * (1 + c)` (up to x2), **add** `x + c`, **invert** `1 - x`. Every colour channel is 8 bits and saturates at 0 and 255. There is no value above 1.
- **Present fold**: the present pass draws the scene target with a colour and an offset colour (`oargb`): `clamp(texture * colour + offset)`. A gain of at most 1 and a lift come for free there.
- **Look**: a whole-picture style (cel, printed cartoon, watercolour, sepia, night vision). In HACC a look is a set of regraded tables (section 6).
- **Volume**, **blend radius**, **priority**: section 3.

## 2. What the chip gives a camera effect

| Tool | What it does | Cost |
|---|---|---|
| Multiply, boost, add, invert over the picture | Per-channel gain from 0 to 2, lift, negative. Gain, contrast, exposure and tint all reduce to `A * x + B` for each channel, so a whole grade is at most three layers: a multiply, a boost and an add | 1 u each |
| Present fold | A gain of at most 1 and a lift, in the present pass that is paid for anyway | 0 |
| Colour clamp register | Black crush, white clip, and with the limits crossed a hard step per channel. One value for the whole render | 0 |
| Fog table and fog colour | A 128-entry curve over depth, and a colour. With a flat table it is a free blend of everything toward the fog colour: a fade, a flash or an underwater tint, for polygons with fog switched on | 0, plus a table write |
| Mip bias per polygon | Softens a polygon's texture. Depth of field with no pass | 0 |
| Palette (PAL4 and PAL8) | A table from an 8-bit or 4-bit texel to any colour. 1,024 entries in all | 0, plus a table write |
| VQ codebook | The 256 entries a VQ texture decodes through. Rewriting it regrades that texture | 0, plus a VRAM write |
| Scene texture read | A textured layer that samples the scene target at any UV window, per vertex | 1 t |
| Alpha lane and `mask.a0` | A lerp between two pictures by a texture's alpha | 1 to 2 layers |
| Bloom chain (`hacc_bloom_wide`) | A blurred, thresholded copy built in small targets, 96 x 64 down to 12 x 8 | 1.3 ms (measured), then 1 t to add it |

**No look-up table on the picture.** A palette texture is always twiddled (PVR-072). A render target is written in raster order. So the answer to "can PAL8BPP read the scene target as a grey index" is no. The console run confirms it (probe P1): an 8-bit palette texture is read in twiddled order even with the non-twiddled bit set in its header, and three scenes matched the twiddled reading on all 4,096 texels. A second route, reading the scene as another 16-bit format so a colour field becomes an alpha, does not work either: the target read as ARGB4444 gives its colour exactly (error 0), but its alpha cannot be used.

**Gain above 1 with no render target.** The boost blend (source colour times the picture plus the picture, `x * (1 + c)`) works on the picture in R0 directly. With `c` from 0 to 1 it gives gain 1 to 2 in one untextured layer. A second boost layer gives up to x4. The existing night-vision effect already uses this (`SH4DER_LOOK_BOOST`). Keep the total gain at 2 or less, because RGB565 shows banding above that.

**The white-multiply rule** (page 09, section 2.4) applies: a texture or layer colour of full white multiplies by `(v * 255) >> 8`, which loses one code per channel. It is not visible in a grade, and matters only where codes are compared (page 01).

## 3. The volume system

### 3.1 What a volume holds

A **volume** is a box (turned about the vertical axis only) or a sphere placed in the world. It holds:

| Field | Meaning |
|---|---|
| Shape, centre, half-size or radius, yaw | Where it is |
| Blend radius | How far outside the shape its influence fades out. 0 gives a hard edge |
| Priority | Higher wins where volumes overlap |
| Weight | Strength at full influence, 0 to 1 |
| Override mask | Which settings this volume changes. Settings not in the mask stay as lower volumes left them |
| Settings | One value for each setting (3.2) |
| Blendables | Post-process materials (section 7) with a weight each |

Outside every volume a **global default** applies. A volume can be flagged **unbound**, which makes it the default.

### 3.2 The settings

Each setting has a neutral value. A setting at neutral costs no layer.

| Setting | Neutral | Drives |
|---|---|---|
| Exposure | 1 | Gain. Up to 1 folds into the present pass; above 1 is one boost layer per x2 |
| Tint, lift (three channels each) | 1, 0 | The present fold or the overlay's vertex colour |
| Look A, look B, look weight | identity, identity, 0 | Table regrade (section 6). A saturation setting is the weight of the mono look |
| Fog colour, fog density | scene | Fog table and register |
| Bloom strength, bloom threshold | 0, 0.8 | Bloom chain and its add layer |
| Vignette strength, radius | 0, 1 | The overlay mesh's vertex colours |
| Grain strength | 0 | The overlay's alpha |
| Chromatic aberration | 0 | Zoom difference between the channels |
| Heat haze amplitude | 0 | The wobble in the resolve mesh |
| Focus distance, focus range | off | Per-polygon mip bias, chosen by the SH-4 for each draw |
| Letterbox | 0 | Two bars |

### 3.3 Blending

Each frame, from the camera position `p`:

1. For each volume, the distance `d` from `p` to the shape (0 inside). For a box, turn `p` into the box's frame with the precomputed sine and cosine of its yaw, then `d = length(max(|p| - half, 0))`. For a sphere, `d = max(|p - centre| - radius, 0)`. If `d` is beyond the blend radius, the volume is skipped (a compare of squared lengths).
2. Its weight `w = weight * (1 - smoothstep(d / blend_radius))`.
3. Start from the global default. In order of priority, lowest first, replace each setting in the volume's override mask: `s = lerp(s, volume_s, w)`.
4. Low-pass the result over a time constant of 0.1 to 0.5 s, so a cut of the camera does not pop.

Cost: about 0.3 microseconds for each volume and about 40 float lerps in all, so under 20 microseconds for 16 volumes (estimate, SH4ZAM and KOSMOS Maths routines; no hand-written maths). The cap is 16 volumes; the nearest 16 by distance count.

Tables are rewritten only when a setting has moved enough to matter: a fog density by 2 percent, a look weight by 1/64, a vignette or aberration by 1/64. A still camera therefore costs nothing after the first frame.

## 4. The fixed chain

The chain has five **slots**, always in this order. A setting at neutral leaves its pass out.

| Slot | Where it acts | What goes in it |
|---|---|---|
| Scene | While the world is drawn into the scene target | Fog, focus (mip bias), the look tables, the clamp register |
| In scene | Layers over the picture in the scene target, after the world, before anything reads it | Exposure boost, hurt flash, heat-vision steps |
| Resolve | Layers that read the scene target and write a second target | Heat haze, chromatic aberration (or a plain copy), then the bloom add |
| After bloom | Layers over the second target | Grade, look materials, halftone, posterise |
| Overlay | The last layers over the picture | Vignette, grain, scanlines, dots, paper, letterbox |
| Present | The stretch to the screen | Tint, lift and gains up to 1 (the present fold) |

The second target exists only when a resolve-slot pass is needed (haze, aberration or bloom). Without one, the after-bloom and overlay slots draw over the scene target and the present pass reads it, so there is no copy.

Which settings share a layer:

| Share | Result |
|---|---|
| Gain, exposure, contrast, tint, lift | One `A * x + B` for each channel: at most a multiply, a boost and an add; the multiply and the add go into the present fold, which leaves one boost layer or none |
| Vignette, grain, scanlines, dots, paper | One textured layer. The tile texture holds the grain, scanlines, dots and paper, multiplied together at load. The vignette is the vertex colour of a tessellated overlay mesh (8 x 6 quads), so the chip multiplies the two. One layer, 1 t |
| Heat haze and chromatic aberration | The same mesh, three layers. Haze adds a wobble to the vertex UVs the aberration already has |
| Focus and bloom | No share. Depth of field wants every pixel blurred, bloom only the bright ones |

## 5. The effects

Costs in the table are for the whole target, in ms: 320 x 240 and 192 x 144 scene targets (u = 0.78 and 0.28, t = 1.6 and 0.61), and 640 x 480 (u = 3.1, t = 6.3).

| Effect | Passes | 320 x 240 | 192 x 144 | 640 x 480 |
|---|---|---|---|---|
| Fog colour, density | Fog table, register | 0 | 0 | 0 |
| Focus by mip bias | A header field each draw | 0 | 0 | 0 |
| Tint, lift, exposure up to 1 | Present fold | 0 | 0 | not available, see below |
| Exposure above 1 | 1 boost (u) | 0.78 | 0.28 | 3.1 |
| Look by tables | Table writes | 0 | 0 | 0 |
| Vignette alone | Ring mesh, vertex colour, about 40 percent of the target | 0.31 | 0.11 | 1.2 |
| Grain, vignette, dots, paper | 1 t (merged) | 1.6 | 0.61 | 6.3 |
| Bloom | Chain 1.3 ms, then 1 t | 2.9 | 1.9 | 7.6 |
| Chromatic aberration | 3 t, in place of the plain copy | 4.8 | 1.8 | 18.9 |
| Heat haze | 1 t, in place of the plain copy (3 t with aberration) | 1.6 | 0.61 | 6.3 |
| Resolve copy, when something needs the second target | 1 t | 1.6 | 0.61 | 6.3 |
| Present stretch | 1 t at 640 x 480 | 6.3 | 6.3 | none |
| Letterbox | Two bars, 24 percent of the target | 0.19 | 0.07 | 0.74 |

At 640 x 480 there is no present pass, so a tint and a lift cost a layer or fold into the look tables. Anything that reads the scene target also needs a copy of the picture, since a layer cannot read and write the same target.

### 5.1 Chromatic aberration

The scene target is a texture. Three layers draw it over the same area:

1. Red: the scene, colour (1, 0, 0), opaque, with a UV window zoomed in by `1 + k`.
2. Green: the scene, colour (0, 1, 0), added, zoom 1.
3. Blue: the scene, colour (0, 0, 1), added, zoom `1 - k`.

The three results add to a picture whose red and blue are shifted away from the centre. A zoom is linear in distance from the centre, so the shift is zero in the middle and largest at the edges: the edges split more than the centre with a single quad for each channel. A tessellated mesh (9 x 7 vertices) lets the shift follow a curve such as `k * r^2`, so the centre stays clean over a wider area, and lets the heat-haze wobble share the mesh. Each vertex has three UV pairs; the SH-4 recomputes 189 pairs when the strength changes (a few microseconds). The vertex colours of the three layers are the per-channel gains, so the tint folds in for free.

A strength of `k = 0.01` at a 320 x 240 target moves the edge by about 1.6 pixels, which is 3 pixels on the screen after the stretch.

### 5.2 Exposure, contrast and saturation

- Exposure up to 1, tint and lift: the present fold.
- Exposure above 1: one boost layer, and a second above x2.
- Contrast about a mid-point: the same `A * x + B`, so no more layers than above. An S-curve costs 6 layers (page 02, section 4) and is not in the standard presets.
- Saturation: no layer. Holly cannot mix colour channels, so a picture cannot be desaturated by passes. The world is desaturated by blending the identity look toward the mono look (section 6).

### 5.3 Depth of field

The free form is the mip bias per polygon. The SH-4 sets a code on each draw from the polygon's distance to the focus distance (SH4DER-PVR `sh4der_dofmip.h`; `hacc_mip_compile_hdr`). Textures need mips. A blurred band over the screen (page 02, section 7) costs 1 t plus its own chain.

## 6. Looks

### 6.1 How a look is applied

A look changes the colour tables the world already draws through:

| Table | How many | Regraded by |
|---|---|---|
| Palettes (PAL4 and PAL8) | 1,024 entries, 4 KB | The grade function on each entry |
| VQ codebooks | 256 entries of 2 x 2 texels, 2 KB per texture | The grade function, then a write to VRAM |
| Vertex colours and light colours | In the SH-4's lighting | The same function on the light colour |
| Fog colour, clear colour | A few values | The same function |

The grade function takes a colour and gives a colour. It is built at load, so any function is possible: posterise brightness into bands and keep the hue, snap to the nearest of eight inks, lift the blacks, map brightness to a ramp. The cost per pixel is zero. Per look, the cost is the table write.

What a look does **not** reach: textures that have no table (ARGB4444 sprites, the HUD, which is drawn after the post chain), and the product of light and albedo, which is graded only as well as its two inputs are. Light bands, such as the steps of a toon shade, come from the lighting side (the baked bands of `cel_shade_vtx.h`, or the bump unit's clamp step), not from the table.

### 6.2 Cross-fading two looks

A volume sets look A, look B and a weight. Each frame the SH-4 blends the stored tables: `entry = lerp(A, B, w)` for 1,024 palette entries and for the codebooks of the graded textures. For 1,024 entries and 20 codebooks this is about 44 KB of lerps and writes, estimated at 0.1 to 0.5 ms and only while the weight moves. The palette part is measured: 128 us for the 1,024 entries.

**Rule: write the spare bank, switch to it the next frame, and never write the bank that is being drawn.** The chip reads the palette while it renders. The console run (probe P5, six full-screen palette layers, a render of 40 ms) shows what a write during a render does: it takes effect from the next tile on, so writes a quarter, a half and three quarters of the way through the render split the picture cleanly at tile rows 5, 10 and 15, with no tile holding both old and new colours. A write after the scene is handed over but before the render starts lands fully new. A write to a bank that the render does not use leaves the picture untouched. Writing 1,024 entries costs 128 us. So keep two banks for each look table, draw with one, write the other, and point the polygons at it for the next frame. Codebooks in VRAM follow the same rule with two copies of the texture during a fade.

### 6.3 The looks

| Look | Table contents (built at load) | Layers beyond the tables | Cost, 320 x 240 target | What else it needs |
|---|---|---|---|---|
| Cel | Brightness in 3 or 4 bands for each entry, hue kept | Ink edges: `cel_ink` (9 layers, about 8.9 ms at 320 x 240, page 02) or the baked hull outline (no layers) | 0 with the hull outline | Light bands from the lighting side. The hull outline needs the hybrid layer |
| Printed cartoon, soft | Each entry snapped to the nearest of 8 inks | Dots and paper in the merged overlay tile (1 t); paper tint in the present fold | 1.6 | A 32 x 32 dot tile, 2 KB |
| Printed cartoon, halftone | The same inks | A post material (section 7.4): 1 t + 7 u | 7.1 | The dot tile |
| Watercolour | Blacks lifted by 0.08, contrast compressed, 30 percent desaturated, soft pastels | Bleed: a blurred copy blended over the sharp picture (the bloom chain at threshold 0, 1.3 ms, then 1 t), and the paper tile in the overlay | 2.9 | A 64 x 64 paper tile, 8 KB |
| Sepia, mono | Brightness through a sepia or grey ramp | None | 0 | Light colours graded by the same function |
| Night vision | Brightness through a green ramp | The boost and the overlay of section 7.5 if the whole picture, not only the textures, must turn green | 0 or 2.4 | See 7.5 |
| Thermal | None. Heat comes from brightness of the finished picture | `hacc_fx_thermal`: 2 t + 4 u | 6.3 | The existing thermal effect |
| Underwater, dusk, day for night | A tint and a lift on every entry | The fog table and the present fold | 0 | Fog colour set by the volume |
| 16-colour retro | Each entry snapped to a fixed 16-colour palette | None | 0 | Vertex colours graded the same way |

### 6.4 Table look against a per-effect route

The cel LUT shader (`hacc_fx_cel_lut_*`, `effects/material/cel_shade.h`) draws an index texture through a palette bank that holds a banded ramp. It costs one opaque, point-filtered, paletted layer over the pixels it covers, about 0.13 ms for each 10,000 covered pixels (page 08), 1.0 ms for the whole of a 320 x 240 target. A table look costs no layer: the textures are drawn anyway.

| | Table look | Per-effect route |
|---|---|---|
| Pixel cost | 0 | One layer over what it covers |
| Bands what | The colours of textures | Whatever the index texture holds, including a baked light level |
| Cross-fade | A table lerp on the SH-4 | Two draws, or a table lerp too |
| Reaches lit result | Only through the inputs | Yes, if the lit level is in the index |

The table look is cheaper everywhere it applies. The per-effect route is the one that bands light, so a cel look uses both: the table for colour and the per-effect route (or the lighting bands) for shade.

## 7. Post-process materials

### 7.1 What it is

A **post-process material** is a camera effect built from the same blocks as surface materials: the blend operations of `math/blend_alu.h`, the sampler, the material functions of `effects/`, the table looks and, for a program in text, `hacc_asm`. It names a slot of the chain (section 4) and lists its passes in order. A volume lists materials with a weight each, as its **blendables**, so a material arrives with the volume. This follows the way Unreal sets a material's domain to post process and adds it to a volume's blendables.

```c
typedef enum hacc_ppm_slot {
    HACC_PPM_IN_SCENE,
    HACC_PPM_RESOLVE,
    HACC_PPM_AFTER_BLOOM,
    HACC_PPM_OVERLAY
} hacc_ppm_slot_t;

typedef struct hacc_ppm {
    hacc_ppm_slot_t slot;
    hacc_ppm_pass_t pass[HACC_PPM_PASS_MAX];
    uint32_t        pass_count;
    float           param[HACC_PPM_PARAM_MAX];
    hacc_ppm_cost_t cost;
} hacc_ppm_t;
```

A pass has an operation, a texture and its UV window, a constant colour and an offset colour, a mesh (the full quad or a grid), and a flag saying whether the weight scales its colour or a parameter. The operations are the ones the blend headers already have: load or sample, multiply, boost, add, subtract (3 layers), invert, double, and the table lookup (`lut.pal8`, for index textures the material owns). A material written as `hacc_asm` text compiles to the same pass list: each of `mov.r0`, `mul.r0`, `add.r0`, `sub.r0`, `inv.r0`, `shl1.r0` and `fma.r0` is one entry. Two extensions to the text form are needed: a texture operand with a UV window, and a flag for a material that works on the picture in place (R0 already holds the picture, with no load).

### 7.2 Blending two weights, and the weight of a material

A material's weight `w` (0 to 1) is the product of the volume's weight and the material's own weight in the volume's blendables list. When two volumes carry the same material, the weights blend with the rule of 3.3.

- **Linear passes** (multiply by `c`, boost by `c`, add `c`): the weight folds into the colour for free. Multiply becomes `c' = 1 - w * (1 - c)`, boost and add become `c' = w * c`. At `w = 0` the pass does nothing and is left out.
- **Parameter passes** (a zoom, an offset, a threshold): the weight scales the parameter, so `k' = w * k`.
- **A pass that replaces the picture** (a posterise, a halftone, a look that must stay a clean cross-fade): the material draws into its own target, and one more layer blends that target over its input by `w` (`mask.a0`, 1 t, plus a second target of the scene's size, 153,600 B at 320 x 240). This is the true alpha cross-fade between the material's output and its input. It is the exception because of its cost.

A material at weight below 1/255 is left out.

### 7.3 Cost rules

Each pass is priced from the table in section 5:

| Pass | Cost |
|---|---|
| Multiply, boost, add, invert, double | 1 u, over the area it covers |
| Texture sample, overlay, copy | 1 t, over the area it covers |
| Subtract, threshold | 3 u (invert, add, invert) |
| Blur of two taps | 2 |
| Cross-fade by weight | 1 t |
| Table lookup on an index texture | about 0.13 ms for each 10,000 covered pixels |

`hacc_ppm_cost` adds these up for the current target size and returns the layer counts and the milliseconds. `hacc_ppv_cost` adds the materials of the current blend plus the built-in effects and the present pass. A budget can be set (`hacc_ppv_set_budget_ms`): when the sum goes over it, passes are dropped in this order until it fits: heat haze, chromatic aberration, look materials, bloom, grain. Vignette, tint and exposure up to 1 are never dropped, because they cost nothing or almost nothing.

### 7.4 Worked example: printed cartoon, halftone

The look tables snap every colour to eight inks. The material then turns tone into dots. Slot: after bloom. It works on the picture in place.

| Pass | Operation | What R0 holds afterwards | Cost |
|---|---|---|---|
| 1 | Invert | 1 - tone | 1 u |
| 2 | Add the dot tile (a 32 x 32 tile repeated over the screen; texture UV window larger than 1) | (1 - tone) + dots | 1 t |
| 3 | Invert | max(0, tone - dots): above 0 where the tone is higher than the dot's height | 1 u |
| 4 to 6 | Double three times | The same, times 8, saturated: a hard dot | 3 u |
| 7 | Multiply by (paper - ink) | Paper-ink where there is no dot | 1 u |
| 8 | Add ink | Ink where the dot is, paper elsewhere | 1 u |

Eight layers: 1 t + 7 u. At 320 x 240: 1.6 + 7 x 0.78 = 7.1 ms. At 192 x 144: 0.61 + 7 x 0.28 = 2.6 ms. At 640 x 480: 28 ms, so not at that size. The dots are 2 screen pixels at the 320 x 240 scale, which suits a printed look. The threshold works for each colour channel on its own, so the dots show in colour. Omitting passes 4 to 6 gives soft dots in 5 layers (1 t + 4 u, 4.7 ms at 320 x 240).

Written as `hacc_asm`:

```
inv.r0;
add.r0   %1;
inv.r0;
shl1.r0; shl1.r0; shl1.r0;
mul.r0   %2;
add.r0   %3;
```

with `%1` the dot tile and `%2`, `%3` the paper-minus-ink and the ink colours. The cheap alternative is the merged overlay tile of section 4: 1.6 ms, with dots of one size everywhere and no dependence on tone.

### 7.5 Worked example: chromatic aberration

Slot: resolve. It reads the scene.

| Pass | Operation | Colour | UV window | Weight acts on |
|---|---|---|---|---|
| 1 | Sample the scene, opaque | (1, 0, 0) | zoom `1 + k` | `k` |
| 2 | Sample the scene, add | (0, 1, 0) | zoom 1 | none |
| 3 | Sample the scene, add | (0, 0, 1) | zoom `1 - k` | `k` |

3 t. In `hacc_asm` it needs the UV-window operand of 7.1. It replaces the plain copy of the resolve slot, so over a copy it adds 2 t: 3.2 ms at 320 x 240, 1.2 ms at 192 x 144.

### 7.6 Worked example: night vision

Night vision is a gain and a green tint, with noise, scanlines and a vignette. All of it is drawn over the picture after the world, with no copy of the picture and no second target.

| Pass | Slot | Operation | Cost |
|---|---|---|---|
| 1 | In scene | Boost by (0.8, 0.8, 0.8): gain 1.8 | 1 u |
| 2 | Overlay | Multiply by the overlay tile (grain and scanlines, 64 x 64) with the vertex colour of the overlay mesh: the green tint (0.35, 1.0, 0.35) times the vignette | 1 t |
| 3 | Present | The tint and lift fold, with the lift (0, 0.06, 0.02) | 0 |

At a 320 x 240 target: 0.78 + 1.6 = 2.4 ms, plus the present stretch (6.3 ms) paid by every low target. At 640 x 480 there is no present, so the lift is one more layer: 3.1 + 6.3 + 3.1 = 12.5 ms, or 9.4 ms without the lift.

The framebuffer version in SH4DER-PVR (`sh4der_visor`, NIGHT) draws, over the picture at 640 x 480: the grade as a multiply, a boost and an add (3 u, 9.3 ms), a grain tile (1 t, 6.3 ms), a scanline tile (1 t, 6.3 ms) and a vignette mesh (about 40 percent of the screen as 1 u, 1.2 ms): 23.1 ms. The post-material version costs 9.4 to 12.5 ms at the same size and 2.4 ms in a 320 x 240 target. The saving is in the layout, not a new trick: the tint rides on the overlay's vertex colour, the grain and the scanlines share a tile, and the vignette is that tile's vertex colour. The boost is the only layer that needs gain above 1, and it needs no render target.

## 8. Presets

The three presets set the default settings and the passes that exist. "Scene extra" is not included; the totals are post work only.

| Preset | Contains |
|---|---|
| Cheap | Fog, focus by mip bias, a look by tables, tint and exposure up to 1 by the fold, a vignette ring |
| Standard | Cheap, but with the merged overlay (vignette, grain) in place of the ring, an exposure boost, and bloom (a resolve copy, the chain and the add) |
| Cinematic | Standard, with chromatic aberration in place of the copy (and haze if used), and letterbox bars |

| Preset | 320 x 240 target | 192 x 144 target | 640 x 480 direct |
|---|---|---|---|
| Cheap | 6.6 ms (ring 0.31 + present 6.3) | 6.4 ms | 1.2 ms (ring only; tint by the look tables) |
| Standard | 13.2 ms (copy 1.6, chain 1.3, add 1.6, boost 0.78, overlay 1.6, present 6.3) | 9.7 ms | 23.3 ms (copy 6.3, chain 1.3, add 6.3, boost 3.1, overlay 6.3) |
| Cinematic | 16.6 ms (Standard + 3.2 + 0.19) | 11.0 ms | 36.6 ms: over a 33.3 ms frame |

The present stretch is the largest single item, 6.3 ms at any scene target size. The scene itself is drawn in a smaller target in the first two columns, which saves its own pixel cost. A game that cannot afford the stretch uses Cheap at 640 x 480, or draws its look through the tables and the fold only.

## 9. API

```c
typedef struct hacc_ppv_settings {
    float    exposure;
    float    tint[3];
    float    lift[3];
    uint16_t look_a;
    uint16_t look_b;
    float    look_weight;
    float    fog_color[3];
    float    fog_density;
    float    bloom_strength;
    float    bloom_threshold;
    float    vignette_strength;
    float    vignette_radius;
    float    grain_strength;
    float    aberration;
    float    haze_amplitude;
    float    focus_distance;
    float    focus_range;
    float    letterbox;
} hacc_ppv_settings_t;

typedef struct hacc_ppv_volume {
    hacc_ppv_shape_t    shape;
    float               center[3];
    float               half_size[3];
    float               yaw;
    float               blend_radius;
    int16_t             priority;
    float               weight;
    uint32_t            override_mask;
    hacc_ppv_settings_t settings;
    hacc_ppm_t         *blendable[HACC_PPV_BLENDABLE_MAX];
    float               blendable_weight[HACC_PPV_BLENDABLE_MAX];
} hacc_ppv_volume_t;

typedef struct hacc_ppv hacc_ppv_t;

/* Load time: the scene target size, the present target, and the default settings. */
void hacc_ppv_init(hacc_ppv_t *ppv, const hacc_ppv_target_t *target,
                   const hacc_ppv_settings_t *global_default);

/* Add a volume. Returns its id, or -1 when 16 are in use. */
int  hacc_ppv_add(hacc_ppv_t *ppv, const hacc_ppv_volume_t *volume);
void hacc_ppv_remove(hacc_ppv_t *ppv, int id);

/* Each frame, before drawing: blend the volumes for this camera position, ease the
   result over time, and rebuild only the tables and meshes whose settings moved. */
void hacc_ppv_update(hacc_ppv_t *ppv, const float camera[3], float dt);

/* Each frame, three calls in this order. */
void hacc_ppv_emit_scene(hacc_ppv_t *ppv);     /* slot Scene: fog, clamp, look tables */
void hacc_ppv_emit_post(hacc_ppv_t *ppv);      /* slots In scene to Overlay */
void hacc_ppv_emit_present(hacc_ppv_t *ppv);   /* the stretch and the fold */

/* Layers and milliseconds for the current blend; a budget drops passes in the order of 7.3. */
hacc_ppv_cost_t hacc_ppv_cost(const hacc_ppv_t *ppv);
void hacc_ppv_set_budget_ms(hacc_ppv_t *ppv, float ms);
```

`hacc_ppv_update` is the only call that works from the camera. The three `emit` calls draw from what it left, and cost nothing but their passes. Looks are registered with `hacc_ppv_look_register(&ppv, id, grade_fn)`, which builds the tables for that look at load time and keeps them for the cross-fade.

## 10. Probes to run first

| Probe | What it settles |
|---|---|
| P1 (done) | A palette read of the scene target is not possible: PAL8 is always read in twiddled order, even with the non-twiddled flag. Read as ARGB4444 the target gives exact colour, and no usable alpha. The run reports PAL8 only; PAL4 is a palette texture too, and Sega's rule that palette textures are twiddled covers it |
| P2 | The boost blend over R0: `x * (1 + c)` for c = 0.8 on all 256 grey levels, the codes it gives, the banding in RGB565 at gain 1.8, and a second boost for x4 |
| P3 | Chromatic aberration: three textured layers with different UV windows, replace then add. The error from the white-multiply loss, the cost of a textured layer at 320 x 240 against the 1.6 ms estimate, and the 9 x 7 mesh |
| P4 | The merged overlay: a 64 x 64 tile times the Gouraud vertex colour of an 8 x 6 mesh, in a multiply blend. How the vignette looks and what it costs against 1 t |
| P5 (done for palettes) | A palette write during a render takes effect from the next tile on; 1,024 entries take 128 us. Still to measure: the time to rewrite 20 codebooks, and the two-bank switch in a real scene |
| P6 | A flat fog table as a free lerp toward a colour: the codes, and which polygon types it reaches |
| P7 | The look tables: the cel, printed and watercolour grade functions on a real textured scene, to see what the lighting side still has to supply |
| P8 | The halftone material of 7.4 at 320 x 240: the dot size, the colour fringes from the per-channel threshold, and the cost against 7.1 ms |
| P9 | The bloom of the previous frame added during the scene (no resolve copy): whether the feedback stays stable at a strength under 1 |
| P10 | The 640 x 480 cost of the present stretch with the fold colour and offset, against the plain stretch |

## References

- SH4DER-PVR, night vision and thermal visor: `wiki/effects/visor.md`, `include/sh4der_visor.h`; colour grade and eye: `wiki/effects/look.md`, `include/sh4der_look.h`; palette textures always twiddled: `wiki/hardware/ledger-pvr.md` (PVR-072); render target as a bump texture: PVR-070
- HACC: `include/hacc/effects/post/thermal.h`, `bloom_wide.h`, `cel_ink.h`; `effects/material/cel_shade.h`; `math/blend_alu.h`, `math/lut_pal.h`; `core/asm_text.h`; `hybrid/cel_shade_vtx.h`
- Pages in this folder: [01-shadow-map.md](01-shadow-map.md) (the white-multiply rule), [02-screen-effects.md](02-screen-effects.md) (outlines, grading, tonemap, grain, depth of field), [04-cel-shading.md](04-cel-shading.md), [08-parallax-mapping.md](08-parallax-mapping.md) (cost of a paletted layer), [09-pbr-suite-spec.md](09-pbr-suite-spec.md) (layer costs)
- Unreal Engine post-process volumes and post-process materials (the model for the volumes and blendables): https://dev.epicgames.com/documentation/en-us/unreal-engine/post-process-effects-in-unreal-engine (address from memory, not opened)

## Palette entry format

A paletted layer costs about 200 us per 10,000 covered pixels with an ARGB8888 palette and 53 to 95 us with ARGB4444. Grading tables therefore default to 4444, which holds 4 bits per channel, and a scene picks 8888 only when the gradient needs the extra precision and the layer count is small. RGB565 and ARGB1555 palettes have not been measured; a probe over all four formats settles it.
