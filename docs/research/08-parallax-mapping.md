# Parallax occlusion mapping on the Dreamcast

Who this is for: anyone asking whether a brick wall or a cobblestone floor can look deep and occlude itself as the view tilts, and what it costs on Holly.

Rule: pixels are shaded by Holly passes. Per-vertex and per-draw numbers from the SH-4 belong to the optional hybrid layer (`include/hacc/hybrid/`). Costs are given per 10,000 covered pixels (about 3 percent of a 640 x 480 screen), because the surface is a texture on a mesh and pays only for the pixels it covers. The stacked punch-through layer is measured on the console in one tile and scaled; every other cost is an estimate. The cost model is in [README.md](README.md).

## Answer in two sentences

Exact parallax occlusion mapping is not possible on the Dreamcast, because it reads a height texture at a coordinate worked out from an earlier read, and the PowerVR has no such read. Steep parallax mapping, the same ray march taken in fixed steps, is possible: one layer per step, each layer reading the height texture at its own shifted coordinate and cutting or fading itself by a per-layer palette, drawn deepest first so the nearest hit wins, at 0.13 to 0.21 ms per layer per 10,000 covered pixels.

## 1. What parallax occlusion mapping does

A flat surface is drawn with a height map. For each pixel, the view ray is walked down through the height field until it meets the surface, and the texture is read at the point where it lands. Bricks then hide the mortar behind them as the camera moves, and the surface looks deep. The family of methods:

| Method | What it does | Limit | Reference |
|---|---|---|---|
| Parallax mapping (Kaneko 2001) | One shift: `uv' = uv + h * V.xy / V.z` | No occlusion, swims at shallow angles | https://page.mi.fu-berlin.de/block/htw-lehre/wise2015_2016/bel_und_rend/skripte/kaneko2001.pdf |
| Offset limiting (Welsh 2004) | `uv' = uv + h * V.xy`, no divide | Stable, but flatter at shallow angles | https://page.mi.fu-berlin.de/block/htw-lehre/wise2012_2013/bel_und_rend/skripte/welsh2004.pdf |
| Steep parallax (McGuire 2005) | Walk the ray in N fixed steps, take the first step under the surface | N reads in a chain | https://page.mi.fu-berlin.de/block/htw-lehre/wise2015_2016/bel_und_rend/skripte/mcguire2005.pdf |
| Relief mapping (Policarpo 2005) | Steep steps, then a binary search | Reads depend on the last read | https://www.inf.ufrgs.br/~oliveira/RTM.html |
| Parallax occlusion mapping (Tatarchuk 2006) | Linear search plus a solve between two samples, fading to bump mapping with distance, and soft self-shadows | Reads depend on the last read | https://www.advances.realtimerendering.com/s2006/Tatarchuk-POM.pdf |
| Cone stepping | Big steps guided by a second texture | A second texture and chained reads | https://developer.nvidia.com/gpugems/gpugems3/part-iii-rendering/chapter-18-relaxed-cone-stepping-relief-mapping |
| Shells (Lengyel 2001, Hoppe) | Stacked layers, each cut by a height slice | One draw per layer | https://people.csail.mit.edu/ericchan/bib/pdf/p227-lengyel.pdf |
| Interior mapping (van Dongen 2008) | Fake rooms behind a window by ray-plane tests | Boxes only | https://paperswelove.org/papers/interior-mapping-enhanced-indoor-illusion-in-games-7b28a80e/ |

All of these references were seen only as search results.

## 2. What Holly can and cannot do

Every ray-marching method reads a height, uses it to pick the next coordinate, and reads again. Holly cannot do this. Its texture unit has no read that depends on an earlier read (HACC's `docs/HACC_SPEC.md` section 5), so the number of steps cannot depend on the height found, and the final colour cannot be read at a hit point worked out per pixel.

Holly can do the other half of the march. A layer is a draw of the surface with its own UV coordinates, its own palette and its own blend. If every layer is one step, the work that a shader does inside its loop becomes the work of one layer:

| Step of the march | One layer does it by |
|---|---|
| Move the sample point along the ray | A per-vertex UV shift, or a surface plane moved down, in the layer's own vertices |
| Read the height there | The height texture, point-filtered, read at the layer's UV |
| Compare the height with the ray's depth | The layer's own palette: each layer picks a different palette bank, so the compare is a table lookup |
| Keep only the first hit | Drawing deepest first, so a nearer hit overwrites a deeper one |

The ray's depth at step k is the same for every pixel, so the compare needs no subtraction of two textures. A fixed threshold per layer is what a palette gives for free.

## 3. Steep parallax as stacked layers

Take N steps, number them 0 (nearest the viewer, at the top of the relief) to N-1 (the deepest). Step k sits at a fraction `z_k = (k + 0.5) / N` of the relief depth below the top.

### 3.1 The height texture and the per-layer palette

1. The height map is a 4-bit index texture (PAL4BPP), 256 x 256 or 128 x 128, twiddled, point-filtered. Its 16 values are 16 height levels. 256 x 256 takes 32,768 B and 128 x 128 takes 8,192 B.
2. Each layer uses its own 16-entry palette bank. Entry j of bank k holds a colour and an alpha:
   - alpha: `clamp(N * (H_j - (1 - z_k)) + 0.5, 0, 1)`, where `H_j = j / 15` is the height of level j. The layer is solid where the material reaches this plane by half a step or more, empty where it falls half a step short, and fades across the one step between. That fade is what hides the stairs between steps (section 3.4).
   - colour: a ramp over the height levels (mortar dark, brick light, say), darkened a little for each step of depth. That gives ambient occlusion in the cracks for free.
3. Palette banks are 16 entries each, 64 in all. A layer needs one. 8 steps use 8 banks and 16 steps use 16. The PBR suite keeps banks 48 to 63 (page 09, section 3.3), so a surface with 16 steps takes all of them. 8 steps leave 8 free.
4. The deepest layer has alpha 1 for every level and is drawn in the opaque list. All other layers are drawn in the translucent list.

The height map holds only the height, so the colour of a layer comes from the height level, not from a separate albedo texture. That suits brick, stone, cobble and gravel, whose colour tracks their height. A surface with free colour (a painted tile) can use the 8-bit version of the old shells instead: a PAL8 texture of 16 colour classes times 16 heights, a vertex alpha for each layer, and the punch-through list. It cuts hard and cannot fade (section 4, option b1).

### 3.2 Where the layers sit

There are two ways to give each layer its shifted coordinate.

| Way | What is drawn | What it needs | Limit |
|---|---|---|---|
| **Planes** | Layer k is the surface moved down along its normal by `z_k * relief depth`, with the surface's own UV coordinates. The chip's perspective-correct UVs produce the parallax | Nothing view-dependent: N copies of the mesh at fixed offsets, so it works in the fixed-light version | Phantom planes sit inside the wall, so another object that touches the wall cuts through the stack at the contact line, and the deepest plane, which writes depth, sits one relief depth behind the surface |
| **Shifted UVs** | All layers lie on the real surface, at the same depth. Layer k's UV at each vertex is shifted by `z_k * relief depth * V.xy / V.z` (V is the vector from the vertex to the eye) | One view vector per vertex per layer (hybrid helper); a floor or wall of big triangles needs tessellating, because V.xy / V.z is not linear across a triangle | Exact only for small triangles. Needs the same-depth layering of page 09, section 2.2 (measured for 12 layers) |

Use planes for a wall or floor of a few large quads with no hybrid layer. Use shifted UVs where objects touch the surface or the surface is curved.

Drawing: the deepest layer goes first in the opaque list. Every other layer goes in the translucent list with automatic sorting off (`autosort_disabled = 1`), submitted deepest first, with the depth compare "nearer or equal" and depth write off.

### 3.3 No hit mask is needed

Drawing deepest first with ordinary alpha blending (source alpha, inverse source alpha) makes the nearest solid layer cover everything behind it. That is "first hit wins" with no extra storage. An alpha-lane hit mask, described in section 3.5, does the same job with more layers.

### 3.4 Soft edges: the nearest thing to the interpolating step

Exact parallax occlusion mapping takes the last step above the surface and the first step under it, and works out where the ray crossed between them. A pure steep march with hard cuts shows its steps as bands, because the position of every brick edge jumps by one step of shift from one layer to the next.

The fading alpha of section 3.1 gives a cheap version of the crossing. In the gap between two steps, the nearer layer is partly transparent and the deeper layer shows through it, by the amount the surface falls short of the nearer plane. The edge therefore slides between its two step positions instead of jumping. It does not move the sampled texel (the colour is still read at the step's own coordinate), so a texture with fine detail still shows steps, and only the edge of the relief is smoothed.

Cost of the softness: a translucent blended layer in place of a punch-through one. Probe 06 and the demos give 0.21 ms per layer per 10,000 covered pixels for a textured layer, against 0.13 ms measured for a stacked punch-through layer. Whether a point-filtered paletted translucent layer matches the cheaper figure is not measured.

### 3.5 The other ordering: front to back with a hit mask

An approach that mirrors the shader loop keeps a record of "a hit has already happened" in the alpha channel of the second buffer (ACC2) and draws steps nearest first. Per step it needs these layers:

1. Read the hit mask A of the pixel and write `w = alpha_k * (1 - A)` into ACC2, using the inverse destination alpha of the main buffer as the factor. This needs the blend to read an alpha from the other buffer; probe P2 checks it.
2. Add the step's colour times `w` to the main buffer, and `w` to A. The blend multiplies the colour by the source alpha, and the alpha channel by the same factor, so A would receive `w * w` and not `w`. A third layer or a different encoding is needed.

That is two or three layers per step against one in the back-to-front order, for the same picture. Draw order replaces the mask. Use this order only if the layers have to be front to back for another reason.

### 3.6 Can the bump unit do the compare?

The bump unit's output is `clamp(K1 + K2 sin S + K3 cos S cos(R - Q))` ([09-pbr-suite-spec.md](09-pbr-suite-spec.md) section 3.1), with S and R the texel's two bytes and the K word set for each layer for free. With the height stored in S and R zero, the output is a ramp in the height: K1 moves it (the ray's depth), and K2 and K3 set the slope (the fade). That is a saturating subtract with a gain, in one layer, with an 8-bit height and no palette bank. The result goes into the colour channels, though, not the alpha channel, so it can darken what is behind (multiply by one minus the level) but cannot gate a colour layer. A step then takes two layers (carve, then add a colour that is the same for the whole layer) instead of one. It costs more layers and more memory (a bump texture is 16 bits a texel: 131,072 B at 256 x 256), and saves only the palette banks. Choose it when 16 height levels are too few. Probe P6 measures the ramp.

### 3.7 Self-shadow

A dark layer between two steps puts the shadow of the upper step on the lower one. Shadow layer k is drawn after layer k+1 and before layer k, on the same plane as layer k (plane or UV) but with its UV shifted toward the light by `(z_{k+1} - z_k) * relief depth * L.xy / L.z`. Its palette has the same alpha as layer k's palette, scaled to 0.4 or so, and a black colour. Where layer k is solid, the layer below is darkened at the place the light-side shift hides it.

- One shadow layer per step adds 100 percent. One per two steps adds 50 percent.
- The shadow layers each take a palette bank of their own. 8 steps with 4 shadow layers use 12 banks.
- A fixed light is baked into the colour ramp and costs nothing. A moving light needs the shadow layers and a light-dependent UV shift (hybrid helper).

### 3.8 How many steps

Gaps between neighbouring steps show once the shift between them exceeds about a texel. With relief depth `D`, texel size on the surface `p` and view angle `theta` from the surface normal, a rough rule is `N >= D * tan(theta) / p`. This is derived here, not from a source. For a 256-texel tile over one metre (`p` about 4 mm) and 2 cm of relief, `D / p` is about 5, so:

| View angle | Steps needed with hard cuts | With soft edges |
|---|---|---|
| 60 degrees | about 9 | about 5 |
| 70 degrees | about 14 | about 7 |
| 80 degrees | about 28 | about 14 |

The soft column halves the count because the fade hides a gap of a step (estimate, not seen on a screen). Choose the count per draw: 4 for a hint, 8 as the normal case, 16 for a hero surface, with a fade to one flat layer in the distance. The count is chosen per draw (hybrid helper). A fixed count removes that SH-4 work.

## 4. The options compared

Each layer in the table is a draw of the surface covering the pixels given. Costs are per 10,000 covered pixels.

| Option | Occlusion | Self-shadow | Edges | Layers | Video memory | Per 10,000 pixels |
|---|---|---|---|---|---|---|
| (a) Per-vertex UV shift, one layer | No | No | Flat | 1 | 33 to 131 KB | 0.21 ms |
| (b1) Hard shells: PAL8 height, vertex alpha per layer, punch-through, depth test | Yes | No | Steps show | N | 65 KB plus 1 KB palette | 0.13 ms times N |
| (b2) Soft layers: PAL4 height, one palette bank per layer, translucent, deepest first | Yes | Optional, 1.5 to 2 times N | Faded between steps | N | 33 KB plus N banks | 0.14 to 0.21 ms times N |
| (b3) Soft layers with the bump unit as the compare | Yes | Optional | Faded | 2 N | 131 KB | 0.42 ms times N |
| (c) The bump unit alone | No | Lighting only | Flat | 1 | 33 KB | 0.21 ms |
| (d) Front to back with a hit mask | Yes | No | Faded | 2 to 3 N | As (b2) | 0.42 to 0.63 ms times N |
| (f) Baked ambient occlusion plus bump | No | No | Flat | 2 | 98 to 164 KB | 0.42 ms |

Totals for N = 4, 8 and 16 steps:

| Option | N = 4 | N = 8 | N = 16 |
|---|---|---|---|
| (b1) hard shells | 0.52 ms | 1.0 ms | 2.1 ms |
| (b2) soft layers | 0.6 to 0.8 ms | 1.1 to 1.7 ms | 2.2 to 3.4 ms |
| (b2) with a shadow layer for every second step | 0.8 to 1.3 ms | 1.7 to 2.5 ms | 3.4 to 5.0 ms |
| (b3) bump compare | 1.7 ms | 3.4 ms | 6.7 ms |

Worked examples at 640 x 480, soft layers, N = 8, no shadow:

| Surface | Covered pixels | Pixel cost |
|---|---|---|
| A crate side, 5 percent of the screen | 15,360 | 1.7 to 2.6 ms |
| A floor patch, 10 percent | 30,720 | 3.4 to 5.2 ms |
| A corridor wall, 40 percent, N = 4 | 122,880 | 6.9 to 10 ms |

A wall that covers 40 percent of the screen at 8 steps would take 14 to 21 ms. Cut the count with distance, or draw such a wall with option (f).

Vertex cost, which adds to every layer: a flat wall or floor of one quad costs 4 vertices a layer, which is a few microseconds for the whole stack. A tessellated floor of 21 x 21 vertices costs 441 vertices a layer, 0.4 to 0.7 ms at N = 8 (estimate, hybrid helper). The shifted-UV way needs a view vector for each of those vertices; the plane way sends the same vertex stream moved down along the normal.

### 4.1 Notes on the options

**Point filtering.** Use point filtering on every layer. Sega's CORE 26 note says bilinear filtering with more than 8 opaque or punch-through quads in one tile can hang the chip (PVR-071), and 8 or 16 layers stack that many. With point filtering, 16 stacked punch-through layers in one tile ran on the console with every pixel right, no error from the tile accelerator and a clean exit. Stacked translucent layers are not measured (probe P1).

**Mips.** Mips of an index texture average indices, which gives wrong colours, so use a distance-based layer count instead of mipmaps.

**Many layers in a tile.** SH4DER-PVR measured 6,385 us for 256 sorted translucent triangles in one tile, against 82 us when spread over the screen (PVR-009). With sorting off the chip does not sort the layers, which should remove most of that cost (estimate, probe P1 measures it). Keep N modest.

**The bump unit.** It outputs a lighting level, not a texture coordinate, so it cannot offset anything. Use it to light the top layer: a single bump layer on the top of the stack, with the light word of page 09.

**Re-kick march.** A re-kick reuses the same display list, so every layer would land in the same place and show no parallax. Not useful for this.

**Mip bias for cracks.** A blurred copy of the height texture, taken from a higher mip level with `mipmap_bias`, drawn as a multiply layer darkens the cracks in one layer. It needs an RGB565 or ARGB4444 copy, since mips of a paletted texture are wrong.

## 5. Recommendation

Use soft stacked layers (b2): PAL4 height, one palette bank per layer, translucent, drawn deepest first, with the layer count chosen per draw from the view angle and the covered pixels (4 to 16). Use planes for large flat surfaces and shifted UVs for curved or contact-heavy ones. Light the top layer with the bump unit. For a hard-edged, free-colour surface, use hard shells (b1). For a distant or low-relief surface, use (f).

Budget rule: at 640 x 480, 8 soft steps cost about 1.7 ms per 10,000 covered pixels at most. A scene that gives parallax 4 ms of PVR time can have it over about 23,000 pixels (7 percent of the screen) at 8 steps, or 47,000 pixels (15 percent) at 4 steps.

Fixed-light version, no hybrid layer: planes with a fixed step count, the light baked into each palette's colour ramp. The camera moves freely, and the SH-4 sends the same vertex stream for each layer.

Options for the CPU-heavy or GPU-heavy game:

| Choice | SH-4 side | PVR side | Pick it when |
|---|---|---|---|
| Layer count by view angle and distance every draw | A few instructions a draw | Fewer layers at steep angles | The PVR is the bottleneck |
| Fixed layer count | None | Always the full count | The CPU is the bottleneck |
| Shifted UVs on a tessellated floor | One view vector per vertex per layer: 0.4 to 0.7 ms for 21 x 21 vertices at N = 8 | The same layers | Curved or contact-heavy surfaces |
| Planes | None (the same vertex stream moved down) | The same layers | Large flat surfaces |
| Hard shells (b1) | The same | 35 to 40 percent fewer pixel cycles | Free colour, or the PVR is the bottleneck |
| Self-shadow layers | A light-shifted UV per layer | 50 to 100 percent more layers | A moving light |
| Per-vertex UV shift (a) | 0.1 to 0.2 ms | 1 layer instead of N | Low relief |

## 6. Measured, and still open

Measured on the console:

1. Sixteen distinct cut heights come out of vertex alpha times palette alpha in the punch-through list, with no holes and no faint pixels. The simple product model is off by 1 on 4 of the 16 levels, so use the measured alpha table.
2. Sixteen point-filtered punch-through layers in one tile are safe. All 1,024 pixels were right and the tile accelerator reported no error.
3. One extra punch-through layer costs about 13.7 us per 32 x 32 tile, 0.13 ms per 10,000 pixels. The cost over a larger area, and with the texture sampled by a full 3D surface, was not measured.
4. Twelve redraws of a slanted receiver at the depth of its opaque pass all landed, in the order sent (probe 06). That is the layering the soft layers need.

Probes for the stacked soft layers, in the order to run them:

| Probe | What it settles |
|---|---|
| P1 | Eight and sixteen PAL4 point-filtered translucent layers over one 32 x 32 tile and over a full-screen quad: no hang, every pixel right, and the time for each. Gives the real cost of a soft layer against 0.13 ms and 0.21 ms |
| P2 | One palette bank per layer: draw layers with banks 0 to 7 and check each takes its own alpha. Then whether a blend factor can read the alpha of the other buffer (needed only for section 3.5) |
| P3 | Alpha steps: a 16-level ramp texture through 8 banks gives the fade of section 3.1, each pixel within one code of the model |
| P4 | Planes: an opaque deepest plane and translucent planes above it with "nearer or equal" depth and sorting off, on a perspective floor: no holes, no wrong order, no z-fighting at the edge of the floor |
| P5 | Shifted UVs: the same on one plane, with per-vertex UV shifts, on a tessellated floor, and the error of the shift across a large triangle |
| P6 | The bump unit as a ramp: a height texture in S with R zero, light words with different K1 and K2, and the level read back for each of the 16 heights |
| P7 | Shadow layers: one dark layer between two steps, shifted toward the light, and the picture compared with a model |
| P8 | A brick height map at 60, 70 and 80 degrees with 4, 8 and 16 steps, hard and soft: how the steps look |

The punch-through reference register has no HACC helper. It was measured to be writable and readable (PVR-063), so one can be built.

## References

- Tatarchuk, parallax occlusion mapping: https://faculty.digipen.edu/~gherron/references/References/SurfaceDetail/Tatarchuk-POM-SI3D06.pdf and https://www.advances.realtimerendering.com/s2006/Tatarchuk-POM.pdf
- Policarpo, Oliveira and Comba, relief mapping: https://www.inf.ufrgs.br/~oliveira/RTM.html
- McGuire and McGuire, steep parallax mapping: https://page.mi.fu-berlin.de/block/htw-lehre/wise2015_2016/bel_und_rend/skripte/mcguire2005.pdf
- Kaneko, parallax mapping: https://page.mi.fu-berlin.de/block/htw-lehre/wise2015_2016/bel_und_rend/skripte/kaneko2001.pdf
- Welsh, parallax mapping with offset limiting: https://page.mi.fu-berlin.de/block/htw-lehre/wise2012_2013/bel_und_rend/skripte/welsh2004.pdf
- Relaxed cone stepping, GPU Gems 3 chapter 18: https://developer.nvidia.com/gpugems/gpugems3/part-iii-rendering/chapter-18-relaxed-cone-stepping-relief-mapping
- Lengyel and Hoppe, fur shells: https://people.csail.mit.edu/ericchan/bib/pdf/p227-lengyel.pdf and https://www.hhoppe.com/fur.pdf
- van Dongen, interior mapping: https://paperswelove.org/papers/interior-mapping-enhanced-indoor-illusion-in-games-7b28a80e/
- SH4DER-PVR: `wiki/research/depth-shading-ideas.md:183` (shells), `wiki/hardware/ledger-pvr.md` (PVR-006, 009, 060 to 065, 071, 092), `include/sh4der_fur.h`, `sh4der_boxfur.h`, `sh4der_bumplit.h`
- HACC: `docs/HACC_SPEC.md` section 5, `math/trig_bump.h`, `math/lut_pal.h`, `core/impulse.h`, [03-pbr-materials.md](03-pbr-materials.md), [09-pbr-suite-spec.md](09-pbr-suite-spec.md)

## Palette entry format and step cost

A step through a palette in ARGB8888 costs about 200 us per 10,000 covered pixels. The same step with the palette in ARGB4444 costs 53 to 95 us. Use 4444 palettes for step stacks; the grading tables then have 4 bits per channel. The cause is not stated in the hardware documents available here, and the cost of RGB565 and ARGB1555 palettes has not been measured. A probe that renders the same stack with each of the four palette formats settles it.

## How the chip rounds a soft step

A translucent step blends as `out = ((s * w) >> 8) + ((d * (256 - w)) >> 8)`, where `s` is the step's colour channel, `d` the channel already in the buffer, and `w` the step's alpha with 255 counted as 256. The old pixel's weight is 256 minus `w`, not 255 minus the alpha. This matched every blended sample of a console probe and every pixel of the 8-layer and 15-layer stacks. A host preview of a step stack uses this formula.
