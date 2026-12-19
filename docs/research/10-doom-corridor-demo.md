# Corridor demo: stencil shadows from a swinging lantern

Who this is for: whoever builds the demo that shows off modifier-volume shadows (the "stencil shadows" of [07-stencil-shadows.md](07-stencil-shadows.md)). It fixes the scene, the passes, the model budget, the frame budget and the rules the demo must keep. Costs are estimates unless the text says measured. The cost model is in the [README](README.md).

## 1. The scene

A long stone corridor in the style of a first-person shooter from the 1990s. A hooded figure carrying a lantern glides down it. The lantern is the only light that casts shadows, so the shadows move with the figure and swing with the lantern.

| Part | What it is | Role |
|---|---|---|
| Corridor | 36 units long, 6 wide, 5 high, in six segments of 6 units. Stone walls, floor and ceiling with ribs. | Shadow receiver |
| Pillars | A square pillar at each segment joint, on both sides: 14 in all. Metal bands. | Receiver and shadow caster |
| Door frame | Three boxes at the far end, metal. | Receiver and shadow caster |
| The demon (Hell Bearer) | A hooded torso that floats on a cloud of dark smoke, with a lantern in one hand and two chains. It has no legs, no skeleton and no animation as bought, so it glides. | Shadow caster, lit by the lantern |
| The lantern | A frame with four corner posts, a solid roof and a solid base, with four glass panes on the sides only. The light is inside it, so it leaves sideways through the panes. | Light, four posts that throw bar-shaped shadows, and a roof and base that block the light up and down |
| The smoke | A dense, nearly black cloud under the torso, 1.78 x 1.73 x 1.33 units. | Volume effect |

Units are the model's own (one unit is about a third of the demon's height of 2.88). The demon glides along the corridor's centre line at 0.4 units a second (from z = 2 to z = 26 over the 60 second run), bobs by 0.1 unit, and the lantern swings like a pendulum from the hand through 25 degrees each side with a period of about 1.5 seconds. The model has four rigid parts: body with hood, lantern, and two chains. The swing is a rotation of the lantern part about the hand.

What each shadow looks like:

- The lantern sits in front of the body and below the holding hand. The light leaves it only sideways, through the four panes, as four wedges of light with the shadow bars of the corner posts in them. They sweep over the walls and floor as the lantern swings. The solid roof and base would leave the ceiling straight above and the floor straight below dark. The demo does this with the light's falloff at each corridor vertex (section 2.2, no volumes), so those patches stay unlit. The arm and hand are above the roof and add no shadow of their own.
- The body and hood throw a shadow down the corridor behind the demon, with the ragged hem of the hood as its outline.
- The four corner posts of the lantern throw four bars of shadow outwards in all directions, so bars sweep across the walls as the lantern swings. This is the signature shot.
- Each pillar throws a long shadow along the wall and floor that rotates as the lantern passes.

## 2. How the picture is built

Everything is drawn into one 640 x 480 render. Pixel work is on the PVR, per-vertex and per-draw work is on the SH-4 (the hybrid layer, `include/hacc/hybrid/`). The lantern is the only light, so the whole scene needs one lighting pass, and this uses option A of page 07: two-parameter polygons. The corridor surfaces are drawn in two-parameter mode: where no shadow volume covers a pixel the polygon shows the first parameter set (the lantern's light, from the bump unit); where a volume covers it the polygon shows the second set (ambient only). Probe 07 measured this on the console, including a bump light word in either set. The cheap-shadow bit stays off for the whole render.

### 2.1 Pass list for one frame

| # | List | What is drawn | Result |
|---|---|---|---|
| 1 | Opaque | Corridor surfaces, two-parameter polygons. Set 0: the stone or metal bump texture with this polygon's lantern light word. Set 1: a flat ambient colour. | R0 = lantern light, grey, black-to-ambient in shadow |
| 2 | Opaque | The demon, first send: VQ textures, vertex colours lit by the lantern on the SH-4 | R0 = demon, depth written |
| 3 | Modifier (opaque) | Shadow volumes: the demon's hulls, the lantern cage, the pillars and the door frame | The shadow flag for pass 1 |
| 4 | Translucent | Corridor again: the stone and metal colour texture times a per-vertex tint and falloff | R0 = light times colour |
| 5 | Translucent | The demon, second send: the body bump texture with the lantern word per body group, multiplied in | R0 = demon with fine relief lit by the lantern |
| 6 | Translucent | Smoke, back to front: baked cloud slices, or the sprite fallback (section 5) | Smoke over the scene |
| 7 | Translucent | Lamp glass and the red eye, added | Emissive parts |
| 8 | Translucent | Lamp glow: core, inner halo, outer halo, added | Glow |
| 9 | Translucent | The telemetry HUD | HUD |

Passes 1 to 3 are in the opaque lists, so the chip works out hidden surfaces first and shades only what is visible. Passes 4 to 9 use the translucent list in submission order (`autosort_disabled = 1` in `pvr_init_params_t`, as the heavenly warrior demo does), and the layers of the corridor and the demon use the "nearer or equal" depth compare with no depth write so they land only on their own surface (page 09, section 2.2). Twelve such layers over one receiver, in the order sent, were measured right on the console (probe 06); the demo uses two layers on the corridor and one on the demon. The accumulation buffer ACC2 is not used.

Why the corridor multiply is a layer on the corridor and not a full-screen quad: a full-screen multiply would also darken the demon's pixels, because the demon's pixels are in the same colour buffer. A layer drawn on the corridor's own triangles touches only corridor pixels.

### 2.2 The lantern light on the corridor

Each corridor polygon gets one light word from the hybrid helper of page 09 (section 4.1), worked out from the direction from the polygon to the lantern in the polygon's own frame. Only polygons within 14 units of the lantern and facing it need a new word each frame.

| Surface | Set 0 (lit) | Set 1 (in shadow) |
|---|---|---|
| Stone (walls, floor, ceiling) | Diffuse word: ambient floor K1 = 20, wrap h about 0.9, so level = 0.08 + 0.9 N.L, from the stone bump texture (page 09, section 6.4) | Flat ambient, `0x14` per channel |
| Metal (pillar bands, door frame) | Specular word with the inverted colour clamp (the one-layer step of page 09, section 2.5): the ambient value below the threshold, full above it | The same flat ambient |

For metal this gives a hard glint where the lantern's reflection falls, and dark metal everywhere else. That is the right look for a metal with no diffuse reflection. The ambient colour comes through the multiply of pass 4 and loses one step per channel in the chip (measured in probe 07), which is not visible.

The falloff with distance is not in the light word, because the word is one value per polygon and the light would step from polygon to polygon. It is the vertex colour of pass 4, which Gouraud shading blends smoothly across each polygon. The vertex colour is the lantern's red-orange tint (0.42, 0.106, 0.086, scaled to full range) times `1 / (1 + d^2 / 36)`, floored at 0.35 so distant corridor does not vanish. The flicker is a global scale on this colour. The cost is one colour computation for each corridor vertex in range, about 1,200 vertices.

The lantern's roof and base are solid, so the light leaves only sideways. The same vertex colour carries a second factor for that: `1 - smoothstep(0.55, 0.8, |sin e|)`, where `e` is the elevation of the vertex above or below the lantern, so the ceiling straight above and the floor straight below get no lantern light, with a soft edge at corridor-vertex resolution. It costs one more multiply for each vertex and no volume. The factor scales the colour of pass 4, so the polygons keep the ambient floor and the bump pass's shading, but the lantern's red-orange tint fades out. For a crisp edge, the roof and base plates (24 triangles) can be added as shadow casters instead (section 2.3).

Corridor polygons are quads of about 1.5 units, so a near light is faceted by at most a few degrees from one quad to the next. The bump texture's per-texel relief hides the steps.

### 2.3 Shadow volumes

The light is a point inside the lantern. All volumes are extruded away from it and closed with a cap at the far end, which lies 0.3 unit beyond the nearest wall, floor or ceiling along that ray. Volumes OR together, so overlapping volumes never darken twice.

| Caster | Shape | Triangles (before extrusion) | When built |
|---|---|---|---|
| Torso and head | One closed hull | 214 | Each frame, from the lantern's position |
| Hood with its ragged hem | Two closed halves, left and right | 180 | Each frame |
| Lantern arm and hand | Two closed pieces, cut at the elbow | 120 | Each frame |
| The other arm and hand | Two closed pieces, cut at the elbow | 78 | Each frame |
| Lantern cage | Four corner posts | 48 | Each frame. The light is inside the cage, so each post throws a wedge outwards. Option: add the roof and base plates (24 triangles) for a crisp dark cone above and below, in place of the vertex falloff. |
| Pillars (14) | Boxes, 12 triangles each | 168 | Edge list at load; silhouette each frame |
| Door frame | Three boxes | 36 | Edge list at load; silhouette each frame |

For each caster the SH-4 finds the silhouette edges (the edges between a face that faces the light and one that does not), emits the front faces as the near cap, a quad of two triangles per silhouette edge as the sides, and the far cap. The demon's 640 hull triangles come to about 950 volume triangles, and the pillars and door frame about 160 more, so about 1,100 volume triangles a frame (estimate). The volume triangles are 32-byte packets.

Rules that make the volumes right:

1. Each hull is closed, and as close to convex as the shape allows. A hull whose extruded outline overlaps itself gives holes, because the chip counts the overlap twice (page 07). The measured volume of each hull against the volume of its convex hull is 0.52 for the torso, 0.23 for the hood, 0.36 for the lantern arm and 0.26 for the other arm. The three low ones are split into halves, each closed, with the same total triangle count: the hood into a left and a right half (90 triangles each), and each arm at the elbow (60 and 60, 40 and 40). Halves of one caster overlap only at the cut, and separate volumes add together, so the overlap does no harm. That makes seven hulls: torso and head (214), two hood halves (90 each), the lantern arm as upper arm and forearm with hand (60 and 60) and the other arm the same way (40 and 38). Measured against their convex hulls, the pieces are 0.52, 0.25, 0.25, 0.83, 0.46, 0.73 and 0.48; the hood halves stay low because the hood is a thin shell. The torso stays whole; the first console run of the volumes checks all seven.
2. The caster itself is not a receiver. The demon is drawn in ordinary single-parameter polygons and ignores the shadow flag, so it needs no push-in of the near cap to avoid self-shadow acne.
3. Near plane. The chip does not clip volumes against the near plane, so a volume that reaches the camera gives a dark wedge across the screen. For each volume the SH-4 tests it against the near plane. If the camera is outside it and no face crosses the plane, the volume goes out unchanged. If a face crosses the plane, the SH-4 clips that triangle to the plane and adds triangles on the plane that close the shape (the clip-and-cap routine of page 07, section 3). The hybrid helper is `include/hacc/hybrid/volume_clip_cap.h` (new). Cost: tens of triangles for a volume, about 0.1 ms a frame. The cage's wedges are the volumes most likely to reach the camera, because they point in all directions.
4. If the camera is inside a volume (for example in line with a cage post), the helper draws one screen-covering rectangle at the nearest depth inside that volume's list. This flips every pixel's parity. It is measured on the console to flip the result back, but only with a plain volume, not with a real volume the camera is inside, so it is a fallback and not the plan.
5. The camera path keeps the camera out of the four post wedges except for a few frames. If the frame goes over budget, the four post volumes are dropped first (a missing bar is less noticeable than a flipped wall).

### 2.4 The demon's own lighting

The demon is not a shadow receiver. A two-parameter vertex is 64 bytes against 32, so making the demon a receiver would double its vertex data: about 1.19 MB for one send of 17,500 triangles, 2.4 MB for two sends, which with the corridor does not fit the 2.5 MB vertex buffer. The demon uses ordinary vertices, 595 KB a send as budgeted. Only the corridor's first pass uses the 64-byte vertex: about 2,400 vertices, 154 KB, plus 77 KB for pass 4.

- **One vertex stream for both sends.** The demon keeps one vertex stream in RAM: the 40-byte stream of the lit mesh kernel, 1.01 MB for 25,142 vertices. Both sends build their vertices from it. The 32-byte vertex files and the normal files of the export (section 5.4) are read at load, turned into that stream and freed.
- **First send (pass 2).** The SH-4 lights each vertex from the lantern (the lit mesh path, `ksma_meshr_lit_send_ta`) with a warm tint and falloff, plus a dim ambient. Result: a smooth lit torso, arm and hood underside facing the lantern, dark elsewhere.
- **Second send (pass 5).** The same 17,500 triangles, drawn in the translucent list with a diffuse word for each of eight groups (head, chest, belly, hood front, hood back, arm, hand, other arm). The six body groups use the body's bump texture. The hood has its own UVs, so its two groups are drawn as two more draws with a bump texture of their own, 128 x 128, 32,768 B. The word is rewritten each frame from the lantern direction in each group's frame. This multiplies the lit colour by per-pixel relief: veins, ribs, cloth wrinkles that the decimation lost. It is the diffuse layer of page 09 (code Dm). One word per group is an approximation for a close lantern, because the direction varies across a group; the vertex lighting in the first send carries the large-scale falloff.

Option: drop the second send. This saves 3 to 7 ms of CPU and about 3.6 ms of GPU, and loses the fine relief.

## 3. The lamp glow

New effect, `hacc_fx_lamp_glow` (a new header in `include/hacc/effects/volume/`). It uses only PVR passes. One texture serves all layers: a 64 x 64 radial falloff (RGB565, 8,192 B) that is white in the middle and falls smoothly to black, close to a Gaussian.

| Layer | Size on screen | Colour (vertex) | Purpose |
|---|---|---|---|
| Core | 0.5 unit across | Warm white, `(1.0, 0.86, 0.6)` | The hot centre |
| Inner halo | 1.5 units | Orange, `(0.9, 0.35, 0.15)` | The bright bloom around it |
| Outer halo | 3.5 units | The lantern's red, `(0.42, 0.10, 0.08)` | The wide red glow on the smoke and walls |

Each is a camera-facing quad centred on the lantern, drawn in the translucent list with ONE / ONE add and the depth test on, so corridor pillars and the demon's own body hide it. The lantern's posts also cut it, which gives a caged look.

Flicker. The vertex colours are scaled each frame by `f(t) = 1 + 0.08 sin(7.3 t) + 0.05 sin(13.1 t + 1.2) + 0.03 sin(29 t + 2.6)`, and the inner halo's size by `1 + 0.5 (f - 1)`. The same `f` scales the light colour of passes 1 and 4, so the walls and glow flicker together. Three sines are enough: no table is needed.

Cost. Each layer is a textured, bilinear layer, which costs 6.3 ms over the whole screen at 640 x 480 (measured, the stretch pass of the other demos). The outer halo covers roughly 17 percent of the screen at six units from the camera: about 1.1 ms. The core and inner halo together add about 0.4 ms. The glass panes (4 panes, 8 triangles) and the red eye (a 32 x 32 additive sprite, 2 triangles) are drawn in pass 7 and cost about 0.2 ms. The total is about 1.7 ms.

The bloom chain in `bloom_wide.h` is not reused. A full-screen bloom costs a full-screen textured layer for the add (6.3 ms at 640 x 480) and its downsample and blur passes. The halo quads give the same soft glow for about a quarter of the cost. A build switch, `CORRIDOR_GLOW_BLOOM`, adds the bloom chain on a bright-only 80 x 60 target, with its final add drawn only over the lamp's surroundings (about a third of the screen), for comparison: estimated at +3 ms. It is off by default.

## 4. The smoke

The smoke is a dense, nearly black cloud with a lumpy edge, about 0.62 of the demon's height wide. The body is buried 0.58 deep in it. The lantern is above and in front of it, so the lantern lights its top and front edge. (The brief said "lit from below"; the model puts the light 0.45 above the cloud's top, so the lit side is the upper front.)

### 4.1 What the heavenly warrior demo does that the anime fight demo does not

Both demos use the volume cloud code in `vol_cloud.h`. They use different parts of it.

| | Heavenly warrior | Anime fight |
|---|---|---|
| Cloud model | A real 3D block of density, 64 x 64 x 32 cells, with a flat base and a billowing top | Flat layers of 2D noise, scrolled |
| Light | Baked once: for each cell the bake walks six steps towards the sun and adds the density in the way, so thick cloud shades itself. A "powder" term brightens thin edges. | One fixed brightness per layer: a few weighted layers and a cut. No self-shadow. |
| Colour | A ramp from blue-grey shadow to warm white, written as ARGB4444 with a 2 x 2 x 2 ordered dither that hides the 4-bit steps | Grey weights |
| Depth | 14 slices back to front, tinted towards sky-blue with distance, plus one world slice that passes in front of and behind the scenery | Six banks of quads on the screen |
| Result | Shaded volume: lit tops, dark undersides, parallax as the camera moves | Flat sheet |

Neither demo uses the lobe shading helper `cloud_lobe_vtx.h`. That header colours the vertices of a cloud built from solid lobes. It is not in the code path of either demo, so the heavenly warrior look does not depend on it.

### 4.2 The design (first choice)

Use the heavenly warrior method on a small volume that moves with the demon.

1. **Density.** A new bake function, `hacc_fx_vol_cloud_bake_blob3d` (in `vol_cloud.h`), writes a 64 x 64 x 16 block. The shape is an ellipsoid (1.78 x 1.73 x 1.33 in model units, narrowing to 0.7 of its width at the bottom and top slices), whose radius is displaced by 3D noise with lobes about 0.2 unit across (about one ninth of the width, or 7 cells). The density is high so that the inside saturates to full alpha within about 0.1 unit of the edge: the cloud is solid, the shape comes from the edge.
2. **Lighting.** The bake lights each cell for a lantern placed where the lantern hangs at rest in the cloud's own frame, and for the torso above the cloud as an occluder (a box over the top rear), so the back of the cloud is already in the body's shadow. It uses the existing sun-march and powder terms with the lantern as a point source, and a colour ramp (`hacc_cloud_ramp_t`) from near-black `(0.03, 0.025, 0.025)` through `(0.2, 0.05, 0.04)` to the lantern's red-orange `(0.55, 0.14, 0.10)` on the lit rim. A faint floor of 0.065 grey is added so the cloud is never pure black (the source model's own emission). The alpha is the density.
3. **Slices.** Ten slices of 64 x 64 ARGB4444 (8,192 B each, 81,920 B) perpendicular to the corridor axis. A second stack, perpendicular to the width, is used when the camera is more than 40 degrees round (another 81,920 B). Each slice stores its tight bounding box at bake, so a slice is drawn as a quad over that box only, not the whole slice: on average about 60 percent of the full area.
4. **Drawing.** Each slice is a 3D quad in the cloud's frame, drawn in the translucent list with SRCALPHA / INVSRCALPHA, depth test on, depth write off, back to front for the camera. The depth test makes the slices wrap around the body's buried waist and be hidden by the demon's nearer parts and the corridor. The SH-4 chooses the stack and the order by the sign of the view direction.
5. **Following the demon.** The cloud's frame is the body's frame plus the bob. It does not trail (the model's cloud is static and symmetric).
6. **Swirl.** Each slice's texture coordinates are rotated about the cloud's axis by `a(k, t) = 12 degrees x sin(0.5 t + 0.35 k)`, so neighbouring slices turn by different amounts and the lobes seem to churn slowly. This is 40 vertices a frame on the SH-4. The turn is small because the lighting is baked, and a large turn would move the lit side.
7. **Flicker and shadows.** The slices' vertex colour is the flicker `f(t)`. The cloud is not a receiver of the stencil shadows: the receivers are opaque, and a two-parameter translucent polygon failed in an earlier SH4DER-PVR build. As a cheap stand-in, the SH-4 tests the cloud's centre against the pillar volumes each frame and dims the vertex colour by up to 40 percent while the centre is inside one, eased over about 0.3 s. This costs a few plane tests.

Cost, estimated at 640 x 480 (the cloud covers about 8 percent of the screen, 25,000 pixels, at six units): 10 slices at about 60 percent of that area is 150,000 pixel-layers. A bilinear textured layer costs 20.5 ns a pixel at this size (6.3 ms over 307,200 pixels, measured), which makes 3.1 ms, plus layer set-up of 0.2 to 1.3 ms. **Total 3.3 to 4.4 ms. Set the limit at 4.0 ms.** Point filtering the slices would cost about 2.0 ms plus set-up, but magnifies a 64 x 64 slice about 2.6 times and shows blocks.

VRAM: 82 KB for the first stack, 164 KB with the second.

### 4.3 The fallback: sprites

16 camera-facing quads (32 triangles), each with a 64 x 64 ARGB4444 puff texture (8,192 B) arranged over the same ellipsoid, drawn back to front in the translucent list with the same depth test. Each sprite covers about 0.45 unit, about 75 x 75 pixels; 16 of them are 90,000 pixel-layers, 1.8 ms plus 0.1 to 0.5 ms of set-up: **1.9 to 2.3 ms**. The puff texture is lit warm on its upper left (the lantern side) and near-black elsewhere, and the sprites' vertex colour carries the flicker. The look is flatter: no self-shadow depth and no parallax inside the cloud.

### 4.4 The switch

One build setting, `CORRIDOR_SMOKE`, takes the values `CLOUD` (the default) and `SPRITES`. Passes and memory are otherwise the same, so the console run measures both. The demo measures the smoke pass by drawing the hero shot for 16 frames with the pass and 16 without it, and prints the difference. If the cloud's figure is more than 4.0 ms, the build uses `SPRITES`.

### 4.5 A third way

A cloud built from solid lobes, drawn in the opaque list and coloured per vertex by `cloud_lobe_vtx.h` with the lantern as the sun, matches this smoke's description best (opaque, near-black, cauliflower edge). 20 lobes of 32 triangles is 640 triangles and about 0.2 ms of SH-4 vertex work. It would be lit by the moving lantern every frame, sort exactly with the body through the depth buffer and cost no translucent overdraw. It is not what was asked for and is not designed here, but it is the option to consider if both the cloud and the sprites look wrong.

## 5. The model budget

Source: `third_party/assets/3d/characters/hell-bearer/hell-bearer.blend`, 310 MB, bought, git-ignored, never committed. The baked textures and meshes made from it are derived from a licensed model, so they stay out of git. For now they stay in the scratch folder `J:\dev\kosmos-scratch\hacc-cortana\final`, and nothing is copied into `third_party/assets` until a decision is made on the licence for baked copies. That decision is pending. The demo disc cannot be built from the baked files until it is made.

### 5.1 The model as bought

About 1,049,000 triangles with no modifiers applied and about 2,153,000 with them. No skeleton, no skin weights, no animation. The lantern's glass has 72 triangles in the base mesh, on the four sides only (four panes from Z 1.873 to 2.174 in the model's units); the roof and base are solid metal. The lantern is not emissive; the glow comes from a point light at its centre, red-orange, `(0.42, 0.106, 0.086)`, 77 W, radius 0.159. A red eye sphere under the hood is emissive.

### 5.2 Targets

| Part | Triangles | Texture |
|---|---|---|
| Body: torso, ribs in the outline, face, two hands | 11,000 | 512 x 512 VQ, 66 KB |
| Hood with folds and ragged hem | 3,000 | 256 x 256 VQ, 18 KB |
| Lantern frame and handle | 1,600 | 256 x 256 VQ, 18 KB |
| Lantern glass, four panes, each with the full 0 to 1 UV square | 8 | One 64 x 64 glow texture shared by the four panes, as a grey mask and a copy tinted by the light colour, ARGB4444, 16 KB |
| Chains: 34 links | 1,600 | 64 x 64 RGB565, 8 KB |
| Eye sprite | 2 | 32 x 32, 2 KB |
| Smoke, sprite fallback only | 32 | 64 x 64 ARGB4444, 8 KB |
| **Visible model** | **17,210** (17,242 with the sprites) | **about 136 KB** |
| Body bump texture for pass 5 | | 256 x 256 BUMP, 131,072 B |
| Hood bump texture for pass 5 | | 128 x 128 BUMP, 32,768 B |
| Shadow stand-in (section 2.3) | 640 | none |

Cap: 20,000 visible triangles. With the volume cloud, the 32 sprite triangles come out of the budget.

### 5.3 Bake-down steps

1. In a working copy, apply every modifier (2,153,000 triangles) and split the mesh into five parts: body, hood, lantern frame, glass, chains. Keep the eye. Delete the smoke volume and its displaced sphere: it is replaced by the cloud.
2. Decimate each part towards its target with the Collapse decimator, protecting the face, fingers, the hood's hem, and the lantern's posts with a vertex group so they keep their edges. Clean up by hand where the silhouette breaks. The chains are rebuilt: 34 links at about 48 triangles, not decimated.
3. Unwrap into three atlases: body (512), hood (256), lantern (256). Chain, glass and eye get one small texture each.
4. Bake from the original high-detail mesh onto the low mesh: base colour with ambient occlusion multiplied in, and a tangent-space normal map for the body only. Bake the glass and eye's emission into their colour textures.
5. Convert the body's normal map into bump texels with the encoding of page 09, section 3.1 (`S = asin(nz)`, `R = atan2(ny, nx)`), 256 x 256, twiddled. Check it with the orientation dome.
6. Encode the three large colour textures as VQ (a 256-entry codebook of 2 x 2 blocks), twiddle them. No mipmaps for now.
7. Build the shadow stand-in separately in Blender from boxes and spheres, one closed hull for each of the five groups, fitted to the decimated body, and decimate each hull to its count. Check each is closed (no open edges), outward-facing and with no overlapping faces inside a hull. Export for each hull the positions, the triangle indices and, for each edge, the two triangles that share it, so the SH-4 can find silhouettes without searching.
8. Export the visible parts as vertex streams ordered into strips (`sh4der_dense_strip6`), one file per rigid part, with a pivot at the hand for the lantern and at the hand's grip for each chain. Check the strip build's real vertex count: the measured figure for the visible model is 1.45 sent vertices for each triangle, about 24,900 vertices a send.

### 5.4 Export format

One file for each of these parts: body, hood, lantern frame, lantern glass, and each of the two chains. The body and hood share the body's pivot, and the frame and glass share the lantern's. All numbers are little-endian, as the SH-4 reads them.

| Item | Rule |
|---|---|
| Axes | Right-handed, Y up, the model facing +Z. From Blender (X, Y, Z) write (X, Z, -Y) |
| Scale | The model's own units, no scaling. The demo applies one scale constant at load |
| Winding | Front faces counter-clockwise seen from outside. The demo sets the culling mode to match |
| Origin of each part | The part's pivot, so each part's vertices are relative to it. Pivots: body at the waist cut, lantern at the handle grip (1.644, -1.426, 2.497 in Blender), each chain at its top link |
| Header | 32 bytes: a four-byte tag, the vertex count (u32), the pivot in the body's frame (three f32, already in the export axes), the number of groups (u32) and 8 bytes of zero |
| Group table | After the header, one entry for each group: group number (u32), first vertex (u32), vertex count (u32). Padded to 32 bytes. A strip never crosses a group, because the second send gives each group its own light word. Groups are numbered across the files: 0 head, 1 chest, 2 belly, 3 hood front, 4 hood back, 5 arm, 6 hand, 7 other arm. The body file holds 0, 1, 2, 5, 6 and 7, the hood file holds 3 and 4, and every other part is one group numbered 0 |
| Vertex | 32 bytes, the layout of a PowerVR vertex record: flags (u32), x, y, z (f32), u, v (f32), colour (u32, ARGB, white unless an ambient-occlusion tint is baked), offset colour (u32, zero). Flags are `0xE0000000` for a strip vertex and `0xF0000000` for the last vertex of a strip |
| Normals | A second file of the same part, with one normal (three f32) for each vertex, in the same order. The first send lights every vertex on the SH-4 from these. The loader reads the two files, builds the lit kernel's own 40-byte stream (section 2.4), which both sends use, and frees the files |
| Strips | As long as the mesh allows: the more triangles in a strip, the fewer vertices are sent. The header flag `sh4der_dense_strip6` is separate: it tells the tile accelerator to store a strip in pieces of six triangles, and does not limit the strip length |
| Alignment | Each file is a multiple of 32 bytes. The demo loads it to a 32-byte aligned buffer |
| Textures | Twiddled, VQ for the three large colour textures, as in 5.3. UV origin at the top left, V pointing down, as the chip reads them |

Hulls for the shadow volumes are a separate file for each of the five groups: a header with the vertex, triangle and edge counts, the vertices as three f32 each, the triangle indices as u16 triples, and for each edge four u16 values: its two vertices, then the two triangles that share it.

## 6. Frame budget

Chosen: **30 frames a second (33.3 ms) at 640 x 480.** The model of 17,500 triangles is sent twice. Figures are estimates built from the model report and the page 07 and page 09 numbers. The GPU work for the demon is limited by triangle set-up, not by pixels: 17,500 triangles over about 22,750 triangle-tile pairs at 16 chip clocks each is about 3.6 ms a send (a guess from the volume-triangle estimate in page 07, not measured for textured triangles).

### 6.1 SH-4 time

| Work | ms |
|---|---|
| The demon, two sends of about 24,900 vertices (3.5 to 7.7 ms each) | 7.0 to 15.4 |
| Corridor sends: pass 1 (two-parameter vertices) and pass 4 | 1.0 |
| Light words and vertex tints for the corridor | 0.6 |
| Shadow volumes: hull silhouettes, pillars, near-plane test and clip | 0.7 |
| Smoke slice set-up and swirl | 0.1 |
| Glow, eye, glass, HUD sample | 0.3 |
| Movement, camera and the lantern's swing | 0.5 |
| **Total** | **10.2 to 18.6** |

### 6.2 PVR time at 640 x 480

Layer rates are the measured ones: 6.3 ms for a textured bilinear layer over the whole screen, 3.1 ms for an untextured one (page 09, section 2.1).

| Work | ms |
|---|---|
| Corridor pass 1: textured bump layer over about 70 percent of the screen | 4.4 |
| Corridor pass 4: textured colour layer over the same pixels | 4.4 |
| The demon, two sends (limited by triangle set-up, not pixels; the pixel cost is about 3 ms) | 7.3 |
| Shadow volumes (about 1,100 triangles, mostly long) | 2.4 |
| Smoke: cloud 3.3 to 4.4, sprites 1.9 to 2.3 | 1.9 to 4.4 |
| Lamp glow, glass, eye | 1.7 |
| HUD | 0.5 |
| **Total** | **22.6 to 25.1** |

Result: a frame takes about 23 to 25 ms of PVR time and 10 to 19 ms of SH-4 time, which overlap. That leaves 8 to 10 ms spare in a 33.3 ms frame. The spare is the margin for the estimates above, which carry the biggest unknowns: the set-up cost of the demon, the cost of the long volumes, and the cloud.

### 6.3 Smaller target and 60 frames a second

A 320 x 240 target divides the pixel terms by four, but the picture must then be stretched to 640 x 480 with one bilinear textured layer, which costs 6.3 ms (measured). The demon's set-up cost does not shrink. So the saving is about 5 ms, not 15.

| Setting | PVR ms | SH-4 ms | Verdict |
|---|---|---|---|
| 640 x 480, 30 fps, 2 sends | 23 to 25 | 10.2 to 18.6 | Fits, 8 to 10 ms spare. **Chosen** |
| 320 x 240 stretched, 30 fps, 2 sends | 18 to 20 (corridor 2.3, demon 7.3, volumes 1.2, smoke 0.5 to 1.1, glow 0.5, HUD 0.5, stretch 6.3) | 10.2 to 18.6 | Fits, 13 to 15 ms spare; the shadow edges are softened by the stretch |
| 320 x 240 stretched, 60 fps, 1 send of 10,000 triangles, no second send | about 14 | 6.2 to 10.1 | Fits in 16.7 ms by about 2.7 ms: thin |
| 640 x 480, 60 fps | over 17 | | Does not fit: the corridor layers and the volumes alone are 11 ms |

640 x 480 is chosen because the stretch eats most of what the smaller target saves, and because the demo's point is the hard, exact edge of a volume shadow, which the stretch would blur. The 60 fps row needs the model decimated to 10,000 triangles and no per-pixel relief pass. It is a different model budget, not a setting.

## 7. Demo rules

- **HUD.** A `hacc_hud_t` in the top-left corner, sampled every 100 ms with `hacc_hud_sample`, showing CPU ms, GPU ms, RAM, VRAM, FPS and the two graphs, in Saira Bold 20. The HUD's draw pass is left out of the scene's CPU time and its GPU cost discounted with `hacc_hud_set_gpu_discount`.
- **Ends by itself.** The demo runs 60 seconds (1,800 frames at 30 fps), or until START is pressed. The camera path: 15 seconds ahead of the demon looking back (the signature shot), 10 seconds beside it as it passes a pillar, 10 seconds behind it looking down the corridor at the shadows ahead, 10 seconds close on the lantern and the smoke, 15 seconds pulling back.
- **Screenshots.** One call to `sh4der_netshot_files("/pc/j/dev/kosmos-scratch/pvr-shots/corridor-")` at the start, then `sh4der_netshot` at six named points: `front`, `cage-bars`, `pillar`, `behind`, `smoke`, `pullback`.
- **Shutdown.** After the last frame: stop the sound and any thread, `sh4der_pvrx_wait_idle`, `sh4der_pvrx_wait_hook(0)`, `pvr_shutdown`, shut the DMA queue down, and return from `main`, so the console is back in dcload-ip with no one touching it. A menu, if any, has a quit entry that ends the same way. Do not call `sh4der_netload_start`.
- **Review before sending.** Check what the code does to the hardware, how it ends, and what could freeze the console before the first send.

## 8. Options for CPU-heavy and PVR-heavy games

| Choice | SH-4 side | PVR side | Pick it when |
|---|---|---|---|
| Hybrid lantern word for every corridor polygon each frame | About 0.4 ms | None extra | The lantern moves (the demo) |
| One light word for a whole wall segment | Tens of words | None extra | The CPU is the limit; light shows faceting |
| Shadow stand-ins for the demon (640 triangles) against the full model | 0.7 ms for volumes | Volumes about 2.4 ms | Always; the full model as a caster is out of reach |
| Drop the cage volumes (48 triangles) | Saves 0.1 ms | Saves about 0.2 ms | The camera passes through the cage wedges, or the frame is over |
| Drop the demon's second send | Saves 3 to 7 ms | Saves about 3.6 ms of set-up and about 1.6 ms of pixels | The frame is over budget |
| Smoke: cloud against sprites | Same | 3.3 to 4.4 against 1.9 to 2.3 ms | The cloud is over 4.0 ms |
| Glow bloom chain on a small target | Small | About +3 ms | Spare time and the halo looks too small |
| Static lantern (no swing, no glide) | Pillar volumes built once, no light words per frame | The same | A fixed-light version for testing the passes |
| Receivers as ordinary polygons with a baked light and no stencil (no hybrid) | None | Saves the volumes, 2.4 ms | A fallback: the shadows are lost, which is the point of the demo |

## 9. What to measure first

1. A bump set on a perspective 3D polygon in two-parameter mode, with a twiddled bilinear bump texture (probe 07 measured a flat polygon with a non-twiddled point-filtered one).
2. Layers of the corridor on its own triangles with "nearer or equal" depth, in submission order (page 09, probes P1 and P7).
3. A volume that crosses the near plane, clipped and capped on the SH-4, with the camera outside and then inside it.
4. The cost of 1,100 volume triangles that span many tiles.
5. The demon's two sends on the chip: its set-up time.
6. The cloud pass and the sprite pass on the hero shot, with and without, as section 4.4 describes.

## 10. References

- [07-stencil-shadows.md](07-stencil-shadows.md): volumes, two-parameter mode, near-plane cap, the probe 07 results.
- [09-pbr-suite-spec.md](09-pbr-suite-spec.md): the light word, the stone and metal materials, layer order, the diffuse layer used in pass 5.
- HACC: `include/hacc/effects/volume/vol_cloud.h`, `include/hacc/hybrid/cloud_lobe_vtx.h`, `examples/heavenly_warrior_60fps/main.c`, `examples/anime_fight_60fps/main.c`.
- SH4DER-PVR: `wiki/methods/vertex-performance.md` (vertex throughput), `demo/mvshaft` (two-parameter vertices).
