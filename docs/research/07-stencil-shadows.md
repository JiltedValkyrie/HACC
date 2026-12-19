# DOOM 3 style shadow volumes and lighting on Holly

Who this is for: anyone deciding how to do hard, exact shadows and several lights on the PowerVR, and anyone comparing that with the shadow map in [01-shadow-map.md](01-shadow-map.md).

DOOM 3 draws a shadow volume for each light, counts it into a stencil buffer, and then adds that light's bump-mapped lighting only where the stencil says the pixel is lit. Holly has no stencil buffer, but it has modifier volumes, which are a one-bit stencil built into the chip. This page maps each part of the DOOM 3 method onto Holly, with costs.

Rule: pixels are shaded by Holly passes. Per-vertex work on the SH-4 (finding silhouettes, extruding volumes, near-plane clipping) belongs to the optional hybrid layer (`include/hacc/hybrid/`). Every cost is an estimate until it is measured on the console. The cost model is in [README.md](README.md).

## Short answer

- Holly can do the shadow volumes themselves, exactly and at almost no fill cost. A modifier volume gives a per-pixel inside test with no depth bits, no bias and no acne.
- Holly's modifier volumes cannot do depth-fail (a blend-register method that can is on page 13). They count volume faces in front of the nearest surface and keeps only the parity (odd or even). That is DOOM 3's older depth-pass method, which breaks when the camera is inside a volume or a volume crosses the near plane. The fix is extra work on the SH-4: clip each volume to the near plane and close it with a cap.
- There is one flag per pixel per render. It cannot say which light shadowed a pixel, so each shadow-casting light needs its own kick (one render of the receivers with that light's volumes).
- Lighting each light per pixel is possible with the bump unit, at about 4 layers per light over the area the light covers. A light covering a quarter of the screen costs about 0.6 ms at 192 x 144, 1.1 ms at 320 x 240 and 3.4 ms at 640 x 480 (estimates).
- Pick volumes for a few close casters, point lights and hard exact edges. Pick the shadow map for one sun over a large scene with many casters and soft edges.

## 1. What DOOM 3 does

1. Draw the scene's depth once.
2. For each light, in turn:
   1. Limit the work to the rectangle the light reaches (the scissor).
   2. For each caster, find its silhouette as seen from the light: an edge between a triangle that faces the light and one that does not. A triangle faces the light when `n . L + d > 0`.
   3. Extrude each silhouette edge away from the light to infinity, which makes a closed side wall. Add a front cap (the lit triangles in place) and a back cap (the unlit triangles pushed to infinity).
   4. Draw the volume with colour writes off. Back faces add one to the stencil where the depth test fails, and front faces subtract one (depth-fail, "Carmack's reverse"). A pixel is in shadow where the count is not zero.
   5. Draw the lit surface again with the light's bump, diffuse and specular terms, only where the stencil is zero, adding the result into the frame.
3. Add the ambient term and the textures.

Costs Carmack quotes: up to three times the caster's triangles per shadowing light (under two times with care), bare positions only, and fill spent only on depth and stencil. Static casters with a static light can use volumes built in advance.

Sources: Carmack's note on shadow volumes (https://fabiensanglard.net/doom3_documentation/CarmackOnShadowVolumes.txt), Everitt and Kilgard, "Practical and Robust Stenciled Shadow Volumes" (https://www.nvidia.com/docs/IO/8230/GDC2003_ShadowVolumes.pdf), Sanglard's renderer review (https://fabiensanglard.net/doom3/renderer.php), and the DOOM 3 BFG technical note (https://www.quaddicted.com/webarchive/mrelusive.com_20170131/publications/papers/DOOM-3-BFG-Technical-Note.pdf). All four were read.

## 2. How each part maps onto Holly

| DOOM 3 part | Holly equivalent | Belongs to |
|---|---|---|
| Stencil buffer | One flag bit per pixel per render, kept inside the chip, for two "areas" (area 0 outside, area 1 inside) | PVR |
| Draw a volume | Send its triangles in the modifier list, the last one marked "last in volume" (32 bytes a triangle, no strips) | PVR, after SH-4 submission |
| Increment and decrement count | XOR of one parity bit for each volume face in front of the nearest surface | PVR |
| Depth-fail | Not available with modifier volumes: the compare mode of volume triangles is fixed at "strictly greater". Possible with translucent layers counting in ACC2, 7 volumes deep at most (page 13) | possible, see page 13 |
| Camera inside a volume | Needs a clip to the near plane and a cap polygon, or a full-screen quad at the nearest depth that flips the parity | Hybrid helper (or a probe-checked trick) |
| Silhouette edges and extrusion | Per frame on the SH-4 for moving lights and casters. Built in advance for static ones | Hybrid helper, or load-time data |
| Where the stencil says lit, add the light | Two-parameter polygons (one parameter set per area) or a mask pass, then per-pixel lighting by the bump unit | PVR passes |
| Several lights | One kick per shadow-casting light | PVR passes plus hybrid volumes per light |
| Scissor per light | Tile-cut pass over the light's rectangle | PVR |

### 2.1 How Holly evaluates a volume (from the hardware sources)

- Each volume triangle is tested with "strictly greater" depth against the nearest opaque surface in that pixel (stored as 1/w, so "greater" means nearer the camera). A triangle in front of the surface toggles one parity bit. After the volume's last triangle, odd parity becomes "inside" and is combined into the pixel's flag: an inclusion volume sets `flag = flag OR inside`. (skmp's chip model `polly2-rtl/docs/spec/isp.md` sections 10.2 and 11.2, Flycast `gldraw.cpp:384-440`; both are reports, not Sega text. Sega's manual says the same in outline, section 3.4.5.)
- The Sega manual and the reports agree that volumes OR together, so two overlapping volumes never darken twice.
- Overlapping faces inside one volume cancel by parity. A caster whose extruded silhouette overlaps itself gives holes, so split a non-convex caster into convex pieces, or use a shadow proxy built from convex pieces.
- The result changes one thing: which "area" each polygon pixel uses. There are two ways to use that, chosen by one register (`PVR_CHEAP_SHADOW`, bit 8) for the whole render:

| Mode | Register bit 8 | What an inside pixel gets | Works with bump polygons |
|---|---|---|---|
| Two-parameter (parameter selection) | off (the KOS default) | Every polygon carries two complete parameter sets, so texture, colour, blend, fog and clamp may differ between lit and shadowed | Yes, measured: either set may carry the bump light word |
| Intensity (cheap shadow) | on | The base and offset colour are multiplied by one scale, 0 to 1 | No: it would scale the bump constants |

The register can be rewritten between `PVR_ISP_START` kicks without sending geometry again (measured: 53 us a kick at 32 x 32).

- Exclusion volumes (`flag AND inside`) are unsettled: Sega's text and its formula disagree, and HACC's architecture page records a third reading. Build on inclusion volumes only.
- Volumes ought to be closed. Sega requires a closed shape for three-dimensional areas.
- The TA does not clip volumes against the near plane. The KallistiOS example `modifier_volume_zclip` clips each triangle to the view and adds cover triangles, which is the cap work in section 3.
- Opaque volumes cost about as much as the same number of polygons. Translucent-list volumes work only with chip-sorted translucency, cost more, and gave a black frame in two tests. Do not use them.
- Measured so far, one console, small tests: an inclusion volume gave an exact mask (11,008 pixels, none wrong) with no visible cost; a flat two-parameter rectangle chose the right set in all 1,024 pixels; the cheap-shadow scale changed between kicks as expected.
- Measured on the console (Holly 2.42, cheap shadow off, every pixel compared with a reference the chip drew itself): a 32 x 32 opaque two-parameter polygon whose outside set is a non-twiddled, point-filtered bump texture with a light word and whose inside set is a flat colour. With no volume, all 1,024 pixels took the outside set. With a volume over one half, each half took the right set, with no errors. With the two sets swapped, so the bump light is the inside set, again no errors, so either set can carry the light word. One extra screen-covering rectangle in a volume put every pixel inside, and added to the half-covering volume it swapped the two halves with no errors. The program ended cleanly with no tile accelerator errors.
- Two details from the same run. A flat ambient colour of `402060` came back as `3f1f5f`, because the chip's multiply by a white texel loses one step per channel, so allow a one-step darkening on the ambient set. The bump value differed from the SH-4 formula by up to 8 on 205 of 1,024 pixels, more than the 1.5 to 4.9 codes measured earlier; the cause is not found.
- Never measured: volumes at the scale of a town, scale 0 on white polygons, two-parameter bump polygons with cheap shadow switched on, volumes cut by the near plane, exclusion volumes, translucent polygons or volumes, and the two sets carrying different bump light words at once.

## 3. Depth-pass, the near plane and the camera inside a volume

For a closed volume, a ray from the camera to a surface crosses the volume's faces in pairs, so the parity of faces in front of the surface equals the parity behind it. That is why the depth-pass method is right when the camera is outside every volume.

It goes wrong in two cases:

1. **The camera is inside the volume.** The faces in front of a surface are then one short, so pixels inside the shadow look lit and pixels outside look shadowed.
2. **A volume face crosses the near plane.** That face is cut off, so the count is again one short, and a dark wedge appears across the screen.

DOOM 3 avoids both by counting faces behind the surface (depth-fail) and capping the volume. Modifier volumes cannot count behind (page 13 does it with blending instead), so the cure is on the SH-4 (hybrid helper):

- Clip each volume triangle to the near plane and add triangles on that plane that close the shape (the KallistiOS zclip example does this). Estimated cost: tens of triangles for a character, on top of the volume itself.
- Or leave a volume out when the camera is inside it, if the game can tell (a cheap box test per caster).
- A trick: draw one screen-covering rectangle at the nearest depth, inside the volume list, for a volume the camera is in. It toggles parity for every pixel and so flips the result back. It costs two triangles instead of a clip. The flip itself is measured to work (section 2.1). What is not tested is the full case: a real volume with the camera inside it, which also has faces cut by the near plane.
- Fixed-light, static scenes can avoid the problem by design: keep the volumes of static casters out of places the camera can reach, as DOOM 3's own level design does.

Self-shadowing should need no extra work if the volume is built from the caster's back faces and a front cap pushed slightly inside the caster, which stops the caster shadowing its own lit side (derived from the parity rule, not tested). A face exactly at the surface depth does not count, because the test is strict.

## 4. Per-light lighting

Facts that decide the design:

1. There is one flag per pixel per render. A render can separate "shadowed by this light's volumes" from "not". It cannot hold which of several lights shadowed a pixel.
2. The flag acts only through the two modes above.
3. The bump unit gives the per-pixel light level for one light per layer, from a stored normal and a light word in the offset colour (`K1 + K2 sin S + K3 cos S cos(R - Q)`; see [03-pbr-materials.md](03-pbr-materials.md)).
4. A render target accumulates only by reading the previous target as a texture, which costs one add layer.

### 4.1 Option A: two-parameter polygons, one kick per light

Each receiver carries two parameter sets. Area 0 (outside every volume, so lit) uses the bump texture with this light's word. Area 1 (inside a volume, so shadowed) uses a flat ambient colour or an ambient-only texture. One kick over the light's tiles gives that light's contribution, which is then added into an accumulation target.

- Layers over the light's pixels: 1 for the kick and 1 to add, so 2.
- Where it stands: it works. The console test in section 2.1 drew a two-parameter polygon with a bump light word in either set and got every pixel right, with cheap shadow off. Two-parameter polygons had failed in one SH4DER-PVR probe build. The likely cause was that build switching the cheap-shadow bit on, so the chip read a two-parameter polygon with the wrong vertex layout; that explanation is derived from the register description and was not tested, but the new run is consistent with it.
- What it needs from the program: cheap shadow off for the whole render, so option A cannot share a render with the cheap-shadow scale of option B. The vertex format is the two-parameter one, which makes each vertex larger (section 5.1).
- Not yet tested: both sets carrying different bump light words, a bump set on a 3D polygon with perspective, and a volume cut by the near plane. It halves the cost of the mask method below and removes its extra render pass.

### 4.2 Option B: mask kick, then light layers (uses only verified parts)

For each light:

1. **Mask kick**, tile-cut to the light's rectangle: draw the receivers as flat white polygons in the opaque list, send this light's volumes, and set the cheap-shadow scale to 0. Result in a render register: white where lit, black where shadowed. White is a vertex colour, so the scale applies.
2. **Light layers**, over the same rectangle: draw the receivers with the bump unit and this light's word (1 layer for diffuse, 2 to 9 more for a specular lobe), multiply by the mask (1 layer), and add into the accumulation target (1 layer).
3. **Once at the end:** multiply the accumulation by the albedo and add ambient (2 layers over the whole target).

It never uses exclusion volumes, two-parameter polygons or translucent volumes. Open points: whether scale 0 is pure black (the measured test used 0.5), and a probe that no volume outside the rectangle costs chip time.

### 4.3 Option C: vertex light plus one darkness

The SH-4 lights the vertices. The volumes of all shadow casters darken by one scale. No per-light attribution: a shadowed pixel loses all light. It costs the PVR nothing extra. Pick it when the CPU has room and the PVR does not.

## 5. Cost

GPU costs use the model `0.08 ms + 3.1 ms x pixels / 307,200` per layer and the layer counts of option B. "Covers" is the share of the target the light reaches. All values are estimates.

| Target | Covers | Diffuse light, 4 layers | With specular, 10 layers |
|---|---|---|---|
| 640 x 480 | a quarter | 3.4 ms | 8.6 ms |
| 640 x 480 | all of it | 12.7 ms | 31.8 ms |
| 320 x 240 | a quarter | 1.1 ms | 2.7 ms |
| 320 x 240 | all of it | 3.4 ms | 8.6 ms |
| 192 x 144 | a quarter | 0.6 ms | 1.5 ms |
| 192 x 144 | all of it | 1.4 ms | 3.6 ms |

Add two full layers once for the albedo multiply and ambient (6.4 ms at 640 x 480, 1.7 ms at 320 x 240, 0.7 ms at 192 x 144) and about 0.05 ms for each extra pass. Option A is half of the diffuse column.

The tile cut is what makes a light cheap. Only the tiles the light's rectangle touches are drawn, and the 3.2 ms floor of an uncut pass does not apply (SH4DER-PVR PVR-092).

**Lights per frame.** With 8 ms set aside for lights, and diffuse lights covering a quarter of the target, about 2 lights fit at 640 x 480, 7 at 320 x 240 and 13 at 192 x 144. Lights that cover the whole target allow none at 640 x 480, 2 at 320 x 240 and 5 at 192 x 144. Lights that cast no shadow skip the mask and cost 3 layers.

### 5.1 SH-4 cost of the volumes (hybrid helper)

Estimates built from measured vertex numbers (143 to 154 ns to send a built vertex, 21 to 58 cycles to project one, from SH4DER-PVR `wiki/methods/vertex-performance.md`):

| Case | SH-4 cost | Volume triangles |
|---|---|---|
| Character of 2,000 triangles, moving light and mesh, everything computed per frame | about 0.7 to 0.95 ms | about 2,300 |
| The same character with a 250-triangle shadow proxy | about 0.12 ms | about 290 |
| Room of 2,000 to 5,000 triangles, moving light, edge list and plane equations built in advance | 0.2 to 0.75 ms, plus the volumes sent | thousands, so use proxies |
| Props with simple volumes (20 boxes or hexagonal prisms) | about 0.11 ms | about 400 |
| Static light and static casters, volumes built in advance | about 0.27 us per volume triangle to project and send | 1,000 triangles: 0.27 ms |

Rules of thumb:

- A volume triangle is one 32-byte packet, so 2,300 triangles is about 74 KB of the TA's input per frame.
- A textured vertex in two-parameter mode is 64 bytes, two 32-byte records, against 32 bytes for an ordinary textured vertex; an untextured one stays at 32 bytes (SH4DER-PVR `demo/mvshaft`). So a receiver mesh costs twice the vertex data in option A. Use two-parameter mode on the receivers only (walls, floors, props the light falls on) and keep casters, which need no second parameter set, in ordinary vertices.
- SH4DER-PVR's own prisms have at most 28 triangles and a scene holds at most 40, so about 1,120 volume triangles was its worst case.
- With several lights the SH-4 volume work, not the PVR, limits the count first. Five lights over three casters each is 1.5 to 14 ms of SH-4 time if the volumes are rebuilt every frame. Build volumes in advance for static casters and keep shadow proxies small.
- Chip time for a volume triangle is its first stage only, estimated at about 16 clocks per triangle per tile it touches, plus nothing for pixels. A big volume across many tiles costs more than a small one. No large scene has been timed.

## 6. Options: where the work goes

| Choice | SH-4 side | PVR side | Pick it when |
|---|---|---|---|
| Find silhouettes and extrude every frame | 0.7 to 0.95 ms for a 2,000-triangle character | Fill is small either way | The light or the caster moves and the game has CPU room |
| Precomputed volumes (static light, static casters) | 0.27 us a triangle to project and send | None extra | Nothing about the light moves |
| Moving light on a static caster: precomputed edge list, facing test per frame | 0.2 to 0.75 ms for a room | None extra | The light moves but the room does not |
| Proxy volumes (a coarse caster) | About an eighth of the cost, 0.12 ms for a character | Fewer triangles in the bins | The CPU is the bottleneck, and the shadow shape may be coarse |
| Clip and cap the volume on the SH-4 | Tens of triangles per volume | None extra | The camera may enter a volume |
| Mask blur for a soft edge | None | A few layers at mask size, or half-size mask and bilinear stretch | The PVR has room and hard edges look wrong |
| Option A (two parameters) against option B (mask kick) | Larger vertices (section 5.1) | 2 layers a light against 4 | The PVR is the bottleneck and the scene needs no cheap-shadow scale |
| Option C (vertex light, one darkness) | Per-vertex lighting for every vertex | Nothing extra | The PVR is the bottleneck and the CPU is free |

## 7. Volumes against the shadow map

| | Ramp-compare shadow map (01) | Volumes (this page) |
|---|---|---|
| Lights | One sun | Any point or spot light |
| Edge | Soft, by filtering the mask | Hard, exact to the pixel. Softening needs a blurred mask |
| Depth precision | 6 bits, 16 to 31 cm a step | Exact |
| Bias and acne | A bias of 2 codes, front faces culled | None. Coplanar faces need care |
| Self-shadowing | Yes | Yes, if the volume is built from the caster's back faces |
| PVR cost | 12 layers over the receivers in a half-size target, about 1.7 ms at 192 x 144 | A mask kick and 3 more layers a light, about 0.6 ms at 192 x 144 for a quarter-size light |
| SH-4 work | Light-space numbers for each receiver vertex | Silhouette and extrusion: 0.1 to 0.9 ms a caster set, or none if built in advance |
| Cost grows with | The receivers in the light's reach | The casters, and the number of lights |
| Geometry limits | None | Closed volumes, convex pieces, camera and near-plane handling |
| Evidence | Map, layers and compare measured on the console with flat quads (page 01, section 8) | Inclusion volumes measured exact; option A (two parameters with a bump set) measured exact on a flat test; the mask-kick lighting not yet run |

**Pick volumes** when there are a few close casters, point lights or spot lights, or when edges must be exact. They are also the better choice for characters, because the shadow map's 6-bit depth is too coarse for something small.

**Pick the shadow map** for one sun over a large scene with many casters, when soft edges matter, or when the SH-4 has no room for silhouette work.

**Use both** when they fit: the sun's map for the world, volumes for the hero's lamp and the hero's own shadow. The mask kick and the cheap-shadow scale of option B are separate from the map's compare chain.

## 8. Open questions and probes

1. Cheap-shadow scale 0 on white polygons: is it pure black?
2. Option A on a perspective 3D polygon, with different bump light words in the two sets. (The flat version is measured; section 2.1.)
3. A volume cut by the near plane: does clipping and a cap on the SH-4 give the right result with the camera inside a real volume? (The parity flip by a screen-covering rectangle is measured.)
4. A tile-cut mask kick: do volumes outside the rectangle still cost chip time?
5. Volumes at the scale of a town. SH4DER-PVR built this test and has not run it.
6. Does the cheap-shadow scale touch the constants of a bump polygon? It only matters if bump polygons are drawn with the flag on.

## References

- Carmack, shadow volumes: https://fabiensanglard.net/doom3_documentation/CarmackOnShadowVolumes.txt
- Everitt and Kilgard, GDC 2003: https://www.nvidia.com/docs/IO/8230/GDC2003_ShadowVolumes.pdf
- Sanglard, DOOM 3 renderer: https://fabiensanglard.net/doom3/renderer.php
- DOOM 3 BFG technical note: https://www.quaddicted.com/webarchive/mrelusive.com_20170131/publications/papers/DOOM-3-BFG-Technical-Note.pdf
- Sega Dreamcast Dev.Box System Architecture, sections 3.4.5, 3.7.9 (modifier volumes), via `D:\Workspace-Claude\dc-homebrew\sh4der-pvr\third_party\sega-docs\`
- skmp's chip model, `third_party/skmp/polly2-rtl/docs/spec/isp.md` sections 10.2 and 11.2
- Flycast `core/rend/gles/gldraw.cpp:384-440`
- KallistiOS `examples/dreamcast/pvr/modifier_volume`, `modifier_volume_tex`, `modifier_volume_zclip`
- SH4DER-PVR: `include/sh4der_modbox.h`, `wiki/effects/modbox.md`, `wiki/research/pvr-fixed-function-hacks.md`, `wiki/hardware/ledger-pvr.md` (PVR-009, 044, 050, 092), `wiki/methods/vertex-performance.md`
- HACC: `include/hacc/core/impulse.h` (modifier-volume and cheap-shadow helpers), `wiki/benchmarks.md` section 7 (modifier-volume probe), `include/hacc/hybrid/`
