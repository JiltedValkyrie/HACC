# Parallax occlusion mapping on the Dreamcast

Who this is for: anyone asking whether a brick wall or a cobblestone floor can look deep and occlude itself as the view tilts, and what it costs on Holly.

Rule: pixels are shaded by Holly passes. Per-vertex and per-draw numbers from the SH-4 belong to the optional hybrid layer (`include/hacc/hybrid/`). The cost of a stacked punch-through shell is measured on the console in one tile and scaled to the screen; the other costs are estimates. The cost model is in [README.md](README.md).

## Answer in two sentences

True parallax occlusion mapping is not possible on the Dreamcast, because it needs a texture read at a coordinate worked out from another texture read, and the PowerVR cannot do that. A close imitation is possible: stacked punch-through layers, each cut by one slice of the height map, give per-pixel occlusion at the price of one pass per slice, so it is practical on part of a small render target, not on the whole screen at 640 x 480.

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

## 2. Why the ray march cannot run in the texture unit

Every ray-marching method reads a height, uses it to pick the next coordinate, and reads again. Holly cannot do this. Its texture unit has no read that depends on an earlier read (HACC's `docs/HACC_SPEC.md` section 5). The re-kick registers (the Impulse Engine) re-run the same display list with a new render address, palette, clamp or shadow scale, but they cannot change the geometry or its UV coordinates.

So the march has to happen in geometry, not in the texture unit.

## 3. The nearest thing: planar shells

A plane at depth `d_k` below the surface, textured with the same UV coordinates and cut where the height is above `d_k`, gives exactly the sample a ray would take at that depth. Holly interpolates UV coordinates with perspective correction, so each plane gives that sample for every pixel, and the planes' different positions on screen are the parallax. The depth test then keeps the nearest layer that passes, which is the first hit of the march. N planes are steep parallax mapping with N steps, per pixel, with no dependent read. SH4DER-PVR lists the same idea as M3 (`wiki/research/depth-shading-ideas.md:183`), resting on measured punch-through behaviour.

### 3.1 How a shell is drawn

1. The height map is an 8-bit index texture (PAL8BPP), 256 x 256, twiddled, point-filtered. The 8 bits are 16 colour classes times 16 height levels.
2. The palette bank gives each index its colour class and an alpha equal to its height.
3. Shell k is a quad at depth `k / N` of the relief depth, drawn in the punch-through list. The tested alpha is the texture alpha times the vertex alpha (SH4DER-PVR PVR-064), so the vertex alpha of shell k sets the threshold. One palette serves all shells. On the console, 16 vertex alphas from 233 down to 65 gave 16 different cut heights, with no holes and no faint pixels. The product of vertex alpha and palette alpha followed the model to within 1 on 4 of the 16 levels, so build the 16 alphas from a measured table, not from the formula.
4. The vertex colour of each shell darkens with depth, which gives ambient occlusion in the cracks for free.
5. The top shell is lit by the bump unit, as in [03-pbr-materials.md](03-pbr-materials.md).

For a flat wall or floor the shells are plain quads. 8 shells is 32 vertices, a few microseconds on the SH-4 (hybrid helper). A tessellated floor costs N times its vertex count.

### 3.2 How many shells

Gaps between neighbouring shells show once the shift between them exceeds about a texel. With relief depth `D`, texel size on the surface `p` and view angle `theta` from the surface normal, a rough rule is `N >= D * tan(theta) / p`. This is derived here, not from a source.

For a 256-texel tile over one metre (`p` about 4 mm) and 2 cm of relief, `D / p` is about 5, so:

| View angle | Shells needed |
|---|---|
| 60 degrees | about 9 |
| 70 degrees | about 14 |
| 80 degrees | about 28 |

So the shell count should follow the view angle: 4 for a hint, 8 as the normal case, 16 for a hero surface, with a fade to one flat layer in the distance. The count is chosen per draw (hybrid helper).

## 4. The options compared

For each option: how it looks, passes, video memory and costs. A point-filtered, paletted punch-through layer costs `0.08 ms + S x pixels / (target pixels)`, where S is the cost of one layer over the whole target. S comes from a console run of 16 stacked layers over one 32 x 32 tile: 4,325 us against 4,119 us for one layer, so each extra layer costs about 13.7 us per tile. A 640 x 480 target holds 300 such tiles, so S = 4.1 ms; 320 x 240 holds 75 tiles, S = 1.03 ms; 192 x 144 holds 27, S = 0.37 ms. The 0.08 ms set-up term is carried over from the README model and was not measured for shells. The shell rows below use this; the other rows are estimates. A surface covers 25 percent or 100 percent of the target.

| Option | Occlusion | Self-shadow | Silhouette | Grazing angle | Passes | Video memory | SH-4 cost (hybrid) |
|---|---|---|---|---|---|---|---|
| (a) Per-vertex offset: UV shifted by the view vector at each vertex | No | No | Flat | Swims and stretches | 1 | 64 to 128 KB | 1,024 vertices, 0.1 to 0.2 ms |
| (b) Planar punch-through shells, N = 8 (recommended) | Yes | Not by itself. Static ambient occlusion per layer | Flat, with slivers at isolated edges | Steps if N is too low | 8 | 65 KB plus a 1 KB palette | 32 vertices for a flat wall |
| (c) The bump unit alone | No | Lighting only | Flat | No change | 1 | 33 KB | None |
| (d) Re-kick march: one pass per step | Yes, if composited | No | As (b) | As (b) | 2 per step | 65 KB plus render registers | As (b) |
| (e) Fixed UV shift per shell, per draw | Yes | No | As (b) | A small error on large polygons | N | As (b) | N small shifts |
| (f) Baked ambient occlusion plus bump | No | No | Flat | Unchanged | 2 | 98 to 164 KB | None |
| (g) Shells with shadow layers | Yes | Yes | As (b) | As (b) | 1.25 to 1.5 times N | As (b) | A few extra |

Cost in milliseconds. The three shell rows are scaled from the one-tile measurement; the other two rows are estimates.

| Option | 640 x 480, 25 % | 640 x 480, 100 % | 320 x 240, 25 % | 320 x 240, 100 % | 192 x 144, 25 % | 192 x 144, 100 % |
|---|---|---|---|---|---|---|
| (a) per-vertex offset | 0.6 | 2.1 | 0.21 | 0.6 | 0.13 | 0.27 |
| (b) shells, N = 4 | 4.4 | 16.8 | 1.4 | 4.4 | 0.7 | 1.8 |
| (b) shells, N = 8 | 8.9 | 33.6 | 2.7 | 8.9 | 1.4 | 3.6 |
| (b) shells, N = 16 | 17.8 | 67.2 | 5.4 | 17.8 | 2.8 | 7.2 |
| (f) albedo plus bump | 1.4 | 5.1 | 0.5 | 1.4 | 0.27 | 0.62 |

Reading the table: shells at 640 x 480 are out of reach for a large surface. In a 192 x 144 or 320 x 240 scene target, which HACC stretches up once, 8 shells over a quarter of the screen cost 1.4 to 2.7 ms.

### 4.1 Notes on each option

**(a) Per-vertex offset.** The texture slides as the view moves and the surface swims. It cannot hide mortar behind a brick face. Because the PVR interpolates linearly across each triangle, only relief wider than a triangle shifts correctly, so the surface needs about one vertex per 8 to 16 texels (32 x 32 vertices for a 256 x 256 tile). It is a cheap depth hint for low relief and not a replacement for occlusion.

**(b) Shells.**
- Occlusion is per pixel: a brick face hides the mortar behind it as the view tilts.
- There is no self-shadow. A fixed light can be baked into the colour class of each layer for free. A moving light needs option (g).
- The outline of the surface is flat. The lower layers show as slivers at an isolated edge. On walls that meet other geometry, and on floors that tile, that is hardly visible.
- Use point filtering on every shell. Sega's CORE 26 note says bilinear filtering with more than 8 opaque or punch-through quads in one tile can hang the chip (PVR-071), and 8 or 16 shells stack exactly that many. With point filtering, 16 stacked shells in one tile ran on the console with every pixel right, no error from the tile accelerator and a clean exit.
- Mips of an index texture average indices, which gives wrong colours, so use a distance-based layer count instead of mipmaps.
- Many layers in one tile are not free. SH4DER-PVR measured 6,385 us for 256 sorted translucent triangles in one tile, against 82 us when spread over the screen (PVR-009). Sixteen point-filtered shells in one tile cost 206 us more than one shell, which is the figure used in the cost table. Keep N modest.

**(c) The bump unit.** It outputs a lighting level, not a texture coordinate, so it cannot offset anything. In the punch-through list it can threshold the bump level, which gives a slope mask and not a height mask (PVR-065). Use it to light the top layer.

**(d) Re-kick march.** A re-kick reuses the same display list, so every layer would land in the same place and show no parallax. To get parallax, each step must be drawn into a render register and composited by a quad with shifted UV coordinates. That is a shell with an extra render-target write and read per step, about 1.9 times the cost of (b). Not recommended.

**(e) Fixed shift per draw.** Instead of moving each shell in geometry, give shell k a constant UV shift of `k * (V.xy / V.z) * depth / N`. The cost and look are those of (b). It is exact for a small polygon and slightly wrong near the edges of a big one, where the view angle differs. Use it for small, roughly flat polygons and use the geometric shells for large floors.

**Mip bias for cracks.** A blurred copy of the height texture, taken from a higher mip level with `mipmap_bias`, drawn as a multiply layer darkens the cracks in one layer. It needs an RGB565 or ARGB4444 copy, since mips of a paletted texture are wrong.

**(f) Baked ambient occlusion plus bump.** The cheapest. Convincing shading on a flat wall, but silhouette and occlusion do not change with the view.

**(g) Shell shadows.** A dark copy of a higher shell, shifted toward the light, drawn just below the shell under it, gives a cast shadow. Two to four shadow layers usually suffice, which adds 25 to 50 percent to (b).

## 5. Recommendation

Use planar punch-through shells (b), point-filtered, with the shell count chosen per draw from the view angle (4 to 16), drawn into the small scene target so the stretch-up is paid once, and faded to one flat layer in the distance. Light the top layer with the bump unit. For small flat polygons, replace the geometric offset with the fixed shift of (e). For a distant or low-relief surface, use (f).

Fixed-light version, no hybrid layer: the per-draw shell count is the one number the SH-4 writes, so a fixed count per surface (say 8) removes it. Bake the light into each layer's colour class. The camera moves freely.

Options for the CPU-heavy or GPU-heavy game:

| Choice | SH-4 side | PVR side | Pick it when |
|---|---|---|---|
| Shell count by view angle every draw | A few instructions a draw | Fewer layers at steep angles | The PVR is the bottleneck |
| Fixed shell count | None | Always the full count | The CPU is the bottleneck |
| Geometric shells on a tessellated floor | N times the vertex count: about 0.4 to 0.7 ms for a 21 x 21 grid at N = 8 | The same layers | Large floors, where the fixed shift is wrong |
| Fixed shift per shell (e) | N small shifts | The same layers | Small flat polygons |
| Per-vertex offset (a) instead of shells | 0.1 to 0.2 ms | 1 layer instead of N | Low relief, and the PVR cannot afford shells |

## 6. Measured, and still open

Measured on the console:

1. Sixteen distinct cut heights come out of vertex alpha times palette alpha, with no holes and no faint pixels. The simple product model is off by 1 on 4 of the 16 levels, so use the measured alpha table.
2. Sixteen point-filtered punch-through layers in one tile are safe. All 1,024 pixels were right and the tile accelerator reported no error.
3. One extra layer costs about 13.7 us per 32 x 32 tile. The costs in section 4 scale this to the whole target. The cost over a larger area, and with the texture sampled by a full 3D surface, was not measured.

Open:

1. How visible the steps are at 8 and 16 layers on a real brick texture at 70 and 80 degrees.
2. HACC has no helper for the punch-through reference register. It was measured to be writable and readable (PVR-063), so one can be built.

## References

- Tatarchuk, parallax occlusion mapping: https://faculty.digipen.edu/~gherron/references/References/SurfaceDetail/Tatarchuk-POM-SI3D06.pdf and https://www.advances.realtimerendering.com/s2006/Tatarchuk-POM.pdf
- Policarpo, Oliveira and Comba, relief mapping: https://www.inf.ufrgs.br/~oliveira/RTM.html
- McGuire and McGuire, steep parallax mapping: https://page.mi.fu-berlin.de/block/htw-lehre/wise2015_2016/bel_und_rend/skripte/mcguire2005.pdf
- Kaneko, parallax mapping: https://page.mi.fu-berlin.de/block/htw-lehre/wise2015_2016/bel_und_rend/skripte/kaneko2001.pdf
- Welsh, parallax mapping with offset limiting: https://page.mi.fu-berlin.de/block/htw-lehre/wise2012_2013/bel_und_rend/skripte/welsh2004.pdf
- Relaxed cone stepping, GPU Gems 3 chapter 18: https://developer.nvidia.com/gpugems/gpugems3/part-iii-rendering/chapter-18-relaxed-cone-stepping-relief-mapping
- Lengyel and Hoppe, fur shells: https://people.csail.mit.edu/ericchan/bib/pdf/p227-lengyel.pdf and https://www.hhoppe.com/fur.pdf
- van Dongen, interior mapping: https://paperswelove.org/papers/interior-mapping-enhanced-indoor-illusion-in-games-7b28a80e/
- SH4DER-PVR: `wiki/research/depth-shading-ideas.md:183` (shells), `wiki/hardware/ledger-pvr.md` (PVR-006, 009, 060 to 065, 071), `include/sh4der_fur.h`, `sh4der_boxfur.h`, `sh4der_bumplit.h`
- HACC: `docs/HACC_SPEC.md` section 5, `math/trig_bump.h`, `math/lut_pal.h`, `core/impulse.h`, [03-pbr-materials.md](03-pbr-materials.md)
