# PBR material suite: build spec

Who this is for: the person who codes the ten materials from [03-pbr-materials.md](03-pbr-materials.md). Page 03 says what each material is and why. This page says what to build: every texture, every palette entry, every pass in order, the two ways of setting the light, and what each costs.

Terms used throughout:

- **R0** is the main colour buffer, the one the screen is made from. **ACC2** (also called R1) is the second colour buffer the PVR can blend into and out of.
- **Bump unit**: the PVR's built-in per-pixel lighting. A bump texel stores a surface direction; one 32-bit word in the polygon's offset colour (the **light word**: K1, K2, K3 and the direction Q) gives the light. Each pixel comes out as `K1 + K2 sin S + K3 cos S cos(R - Q)`, where S and R are the texel's two bytes. The chip never reads anything but that word.
- **Layer**: one draw of a surface with one header (one texture, one blend mode). A material is a list of layers drawn over the same triangles.
- **Hybrid** means the optional SH-4 layer in `include/hacc/hybrid/` rewrites the light word for each draw. **Fixed-light** means the word is worked out once at load.

Facts on this page carry one of three tags: **measured** (run on the console by HACC or SH4DER-PVR), **estimate** (worked out, not run), **probe** (a layer or blend mode nobody has tried; section 8 lists each probe). A layer that depends on a probe is marked so.

## 1. What the suite is

| Material | Textures (default pack) | Layers, hybrid | Layers, fixed light | VRAM, default pack |
|---|---|---|---|---|
| Brushed metal | VQ albedo, 128 bump, PAL4 mask | 9 | 2 | 64,853 B |
| Painted metal | VQ albedo, 64 bump, PAL4 wear mask | 12 | 2 | 40,277 B |
| Wood | VQ albedo, 128 bump | 2 | 2 | 56,661 B |
| Stone | VQ albedo, 128 bump | 2 | 2 | 56,661 B |
| Brick | VQ albedo, 256 bump | 2 | 2 | 154,965 B |
| Fabric | VQ albedo, 64 weave bump, 64 rim bump | 3 | 2 | 40,277 B |
| Ground | VQ albedo, two 64 RGB565 tiles, 128 bump | 4 | 4 | 78,517 B |
| Skin | VQ albedo, 128 bump | 3 | 2 | 56,661 B |
| Plastic | PAL4 tint, 64 bump | 4 | 2 | 10,752 B |
| Glass-like | ARGB4444 tint, two 64 bumps | 4 | 2 | 24,576 B |

The whole suite in the default pack is 584,200 B (about 570 KiB), plus the shared environment textures of 98,304 B (section 3.2), 682,504 B in all. The tallest single item is the brick bump texture at 131,072 B.

## 2. Rules that hold for every material

### 2.1 What a pass list means

Every pass list below is a table of layers in drawing order. The columns are:

| Column | Meaning |
|---|---|
| Code | The layer kind, from the catalogue in 2.3 |
| List | Opaque (O) or translucent (T) |
| Texture | What the header samples |
| Constants | Vertex colour, offset colour (oargb) and any blend colour |
| Result | What R0 or ACC2 holds afterwards |

A layer costs differently by kind. A material is a texture set mapped onto the faces of a mesh, so a layer costs only for the screen pixels those faces cover. The measured figures below are given per 10,000 covered pixels (about 3 percent of a 640 x 480 screen), with the cost of a layer over every pixel as the upper bound.

| Kind of layer | Per 10,000 covered pixels | Over all 307,200 pixels of 640 x 480 | Source |
|---|---|---|---|
| Untextured blend (subtract, double, colour multiply or add, fuse) | 0.10 ms | 3.1 ms | 3.1 ms measured at 640 x 480 (PVR-002); the same rate held at 320 x 240 (778 us) and 192 x 144 (280 us) (probe 06) |
| Textured, bilinear (albedo, mask, environment, bump) | 0.21 ms | 6.3 ms | 6.3 ms is the measured present pass of the shader and anime-fight demos; 0.61 ms measured at 192 x 144 is the same rate within 10 percent |
| Textured, point-filtered, paletted | about 0.14 ms | about 4.1 ms | Scaled from the probe 08 shell run (13.7 us a layer for each 32 x 32 tile) |

So a textured layer costs about twice an untextured one. A bump layer is a textured layer; it is counted at the bilinear figure, and the point-filtered figure is the best case (probe P5 measures it). The cost is the figure times the covered pixels divided by 10,000, plus a small set-up term (0.08 ms, from the README model, not measured). The texture size, 128 x 128 or 256 x 256, changes the video memory a material takes and not the fill cost. The costs in section 5 count opaque-list layers at the same rate as translucent ones, although the opaque list shades only visible pixels, so they are upper bounds. "t" below counts textured layers and "u" untextured ones.

One whole scene is measured: the material demo (`examples/pbr_materials`) draws a cube, a sphere and a crate in three materials at 640 x 480 with 128 x 128 textures in 5.8 to 7.1 ms of GPU time a frame, and the SH-4 spends 0.86 ms on its 936 light words (`wiki/benchmarks.md`, section 8). The run did not print how many pixels each layer covered, so it does not check the per-10,000-pixel figures above.

### 2.2 Drawing a material over 3D triangles

The layers of a material are the object's own triangles, sent again once per layer. The first layer is drawn in the opaque list, so it writes depth. Every later layer is drawn in the translucent list with the depth test set to "nearer or equal" and depth writes off. The PVR stores 1/w, so "nearer or equal" is the greater-or-equal compare. A later layer then lands only on the pixels where this surface is the nearest thing in the frame.

Three consequences:

1. Layers of different objects do not need to be interleaved in any order. Each chain touches only the pixels where its own object is nearest, so it never touches another object's pixels.
2. Layers of one object must come out in the order the pass list gives. The translucent list therefore has to keep submission order, which means switching the chip's automatic sorting of translucent polygons off: set `autosort_disabled = 1` in `pvr_init_params_t` before `pvr_init` (KallistiOS `pvr.h`). The heavenly warrior demo already does this (`examples/heavenly_warrior_60fps/main.c`, line 2279), and so do SH4DER-PVR's cloud-volume and match-light demos. HACC's other examples leave sorting on and order their layers by giving each a slightly larger depth (`HACC_ALU_LAYER_Z_STEP`), which does not work for layers that sit on the same triangles. With sorting off the program submits translucent layers in order and must also order separate translucent objects (smoke, glass) itself, back to front.
   - Measured: a second pass of the same triangles with "nearer or equal" depth and depth write off drew every pixel, with no holes and no wrong pixels (SH4DER-PVR PVR-097); and 12 redraws of a slanted receiver at exactly the depth of its opaque pass all landed, in the order sent, with every pixel right (probe 06).
   - Not measured: three or more layers of a mesh built from strips, and layers whose vertices are sent in a different order (the plane equation might differ in the last bit). A test with "greater" and depth write on, in a render-to-texture translucent pass, failed on the chip (PVR-046, PVR-127; the cause is not known). That is not this case, but it is the reason to keep write off.
   Probe P7 covers the open parts.
3. Each extra layer sends the whole mesh again. The vertex cost of a material is its triangle count times its layer count. Use the full chains on large, simple surfaces: walls, floors, props with a few hundred triangles. A character with thousands of triangles should use the fixed-light version.

The existing screen-space headers (`hacc_alu_t`, `hacc_sampler_t`) set the depth compare to ALWAYS and order layers by a z step (`HACC_ALU_LAYER_Z_STEP`). The surface versions below keep the same blend modes with the compare changed. Build them by giving the existing init functions a depth-mode parameter, not by copying them.

### 2.3 The layer catalogue

Each code is one polygon header. "Exists" means a header with this blend mode is already built in `blend_alu.h` or `sample.h` (with the screen-space depth compare). "New" means it must be built. All headers set `culling = NONE` and `specular = true` (the offset bit) for the bump kinds. The bump headers use `PVR_TXRFMT_BUMP`, twiddled, bilinear filter, UV clamp off (the textures tile). The twiddled bump with bilinear is reported safe; probe P4 checks it.

| Code | Layer | List | Blend (source / destination) | Buffer written | Header |
|---|---|---|---|---|---|
| A | Albedo. R0 = texture | O | none; texture REPLACE | R0 | New (surface depth) |
| AM | Albedo times a vertex colour. R0 = texture x colour | O | none; texture MODULATE | R0 | New |
| SL | Specular level. R0 = bump level | O | none; bump DECAL, black vertex colour | R0 | New; probe P1 |
| SS | Specular step. SL with the inverted colour clamp: R0 = lo or hi | O | as SL, `color_clamp = true` | R0 | New; probe P10 |
| Dm | Diffuse multiply. R0 = R0 x level | T | ZERO / source colour | R0 | New; probe P1 |
| Dm1 | The same into ACC2. R1 = R1 x level | T | ZERO / source colour, destination select ACC2 | ACC2 | New; probe P1 |
| B | Boost. R0 = R0 + level | T | ONE / ONE | R0 | New; probe P1 |
| LA | Load albedo. R1 = texture | T | ONE / ZERO, destination select ACC2 | ACC2 | Exists (`hdr_r1_load`), surface depth |
| SUB | Subtract a constant, three layers. R0 = max(R0 - t, 0) | T | invert, add t, invert | R0 | Exists (`hacc_math_sub_col_r0`), surface depth |
| X2 | Double. R0 = clamp(2 x R0) | T | DESTCOLOR / ONE | R0 | Exists (`hacc_math_shl1_r0`), surface depth |
| M | Mask. R0 = R0 x texture x vertex colour | T | ZERO / source colour; texture MODULATE | R0 | New (the existing `hdr_mul_r0` is REPLACE and carries no vertex colour); probe P11 |
| F | Fuse. R0 = R0 + ACC2 | T | ONE / ONE, source select ACC2 | R0 | Exists (`hacc_math_add_r1_to_r0`), surface depth |
| TA | Texture add. R0 = R0 + texture x colour | T | ONE / ONE; texture MODULATE | R0 | Exists (`hdr_mod_add_r0`), surface depth |
| EA | Environment add. As TA, with the environment texture and a per-draw mip bias | T | ONE / ONE | R0 | As TA |
| Dt | Texture multiply. R0 = R0 x texture | T | ZERO / source colour | R0 | Exists (`hdr_mul_r0`), surface depth |
| W | Colour multiply. R0 = R0 x colour | T | ZERO / source colour; untextured | R0 | Exists (`hacc_math_mul_col_r0`), surface depth |
| L | Colour lift. R0 = clamp(R0 + colour) | T | ONE / ONE; untextured | R0 | Exists (`hacc_math_add_col_r0`), surface depth |
| GT | Glass tint. Blend a tinted texture over R0 by its alpha | T | SRCALPHA / INVSRCALPHA | R0 | New |
| HS | Highlight step. Add the specular step to R0 | T | ONE / ONE, `color_clamp = true` | R0 | New; probes P1, P10 |

Where the spec chain sits, and why. A moving highlight needs a chain of layers (a bump level, a subtract, some doublings, a mask) that does not disturb the lit albedo. Page 03 put the chain in ACC2, which needs a doubling blend on ACC2 that nobody has tried. This page swaps the roles. The **specular chain runs in R0**, where the doubling header already exists. The **lit albedo is built in ACC2** (layers LA and Dm1) and is added back at the end (layer F). This works because an opaque surface hides whatever R0 held behind it, so the chain may overwrite R0 on the surface's own pixels. The only new blend modes are the bump ones (P1), which every design here needs anyway.

### 2.4 The light word

All words are packed with `hacc_bump_pack_oargb(k1, k2, k3, q)` into the offset colour of each vertex. Q is the light's direction round the texture, as a byte (256 = a full turn), measured in the texture's own frame. `e` is the light's height above the surface in that frame.

| Word | K1 | K2 | K3 | Use |
|---|---|---|---|---|
| Diffuse, wrap factor h | `255 (1 - h)` | `255 h sin e` | `255 h cos e` | Dm, Dm1: level = `(1 - h) + h N.L` |
| Specular, strength s | 0 | `255 s sin e_h` | `255 s cos e_h` | SL, SS, B: level = `s N.H`, with `e_h` and Q taken from the half vector |
| Rim, strength s | 0 | `255 s` | 0 | RIM: level = `s sin S`, read with the complement bump (3.1) |

Rounded values for common cases:

| Case | e | h or s | K1 | K2 | K3 |
|---|---|---|---|---|---|
| Key light, wood, stone, brick, fabric, ground | 50 degrees | h 0.6 | 102 | 117 | 98 |
| Key light, skin | 50 degrees | h 0.5 | 128 | 98 | 82 |
| Day preset | 60 degrees | h 0.6 | 102 | 133 | 77 |
| Dusk preset | 12 degrees | h 0.7 | 77 | 37 | 175 |
| Night preset | 35 degrees | h 0.35 | 166 | 51 | 73 |
| Specular, half vector at 70 degrees | 70 degrees | s 1 | 0 | 240 | 87 |

Limits of the chip's bump unit, from SH4DER-PVR's runs:

- The highest level it ever returned was 252, not 255 (measured). Every constant below that depends on the top of the range uses 252.
- Its curve differs from the cosine formula by 1.5 to 4.9 codes (measured, one console). The specular ramp in 2.5 is the part that suffers, because it spans so few codes.
- A negative level reads 0 (measured). A sum of K constants above 255 clamps at full white and does not wrap (measured, P3).
- Wherever a full-white value is multiplied, the chip gives `(v x 255) >> 8`, one code less than v: a texture times a white vertex colour, the white source colour of the invert layer, and the copy a doubling adds (a doubling gives `v + ((v x 255) >> 8)`, about `2v - 1`). Blend weights themselves are promoted, so a weight of 255 counts as 256 (`docs/ARCHITECTURE.md`, section 3, law 1). Over a chain of three doublings the output is about 7 codes low at the top. The shift is the same as lowering the subtract constant `t` by about one code, which is what probe P8 measures. A value of one 5-bit step drawn through a white multiply into an RGB565 target stores as 0, so keep small values out of a multiplied path.
- The light word is one value per triangle: the chip takes it from the offset colour of the newest vertex it has been sent, and does not interpolate it (PVR-045, PVR-047). So all three vertices of a triangle must carry the same word, and the offset bit (`gen.specular`) must be set in every bump header, or the light from the last polygon that set it persists across tiles and renders (PVR-048). On a curved or large surface the light steps from triangle to triangle, so tessellate where the highlight must move smoothly.

### 2.5 The specular ramp

The bump level is `N.H`. A glossy highlight is a steep rise near 1. Build it by subtracting a threshold `t` and doubling `n` times. Choosing `t = 252 - 255 / 2^n` makes the ramp end at exactly full brightness at the top of the chip's range.

| Doublings n | Roughness | Blinn exponent (estimate) | Subtract t | Colour for SUB | Output steps | Layers (SL + SUB 3 + n) |
|---|---|---|---|---|---|---|
| 1 | 0.8 | 3 | 125 | `0xff7d7d7d` | 2 codes | 5 |
| 2 | 0.7 | 6 | 188 | `0xffbcbcbc` | 4 codes | 6 |
| 3 | 0.6 | 13 | 220 | `0xffdcdcdc` | 8 codes | 7 |
| 4 | 0.5 | 30 | 236 | `0xffececec` | 16 codes | 8 |

"Output steps" is how coarsely the highlight rises: each output code is `2^n` times a source code, so n = 4 shows bands about 6 percent of full brightness wide. Do not go past n = 4. For anything glossier, use the one-layer step (SS) or bake the highlight.

The chip's 1.5 to 4.9 code error moves the real position of `t` by about as much. At n = 3 the ramp is 32 codes wide and tolerates it. At n = 4 it is 16 codes wide, so the highlight can come out 30 percent narrower or wider. Probe P8 measures the offset and gives a per-chip correction to `t`.

The step (SS, HS) uses the colour clamp registers: with the low limit above the high limit the clamp gives a step, one value below a level and another above it. These registers are global for the kick, so every step-lit material in one render shares one threshold and one pair of values.

**The step is one layer only if the clamp acts on the bump unit's own output** (probe P10). The clamp is known to act on a texture's colour, and to work on a translucent polygon (probe 06). Whether it still acts after the bump unit has made the level is not known. If it does not, a step costs three: draw the level into a render target (SL, one layer), draw that target back through the clamp, which acts on a texture, and then use the result (one layer to draw, one to fuse). Count the step as one layer in the pass lists below, and as three in the fallback.

**The power chain for rough materials.** A rough highlight (roughness 0.7 and over, Blinn exponent below about 8) does not need a subtract. Multiplying the level by itself gives `N.H^2`, and again `N.H^4`, so `k` multiplications give the exponent `2^k` for `k` layers, and a flat bright haze becomes a soft lobe. Rough wood or stone with a visible sheen: `k = 2` or 3. The chip's top level of 252 means the peak falls to `0.988^(2^k)` (0.91 at k = 3), which one doubling restores. This needs the multiply of a buffer by itself, which is a polygon that reads the second buffer (ACC2) as source and writes it as destination at once. That combination is not tried (probe P13), and it forces the chain into ACC2. If P13 passes, the chain for roughness 0.5 is k = 5 against SUB (3) plus 4 doublings, and saves 2 layers.

### 2.6 The two versions of every material

The pass lists differ only in where the light word comes from, with one exception.

| Version | Light word | Highlight | SH-4 work |
|---|---|---|---|
| Hybrid | Rewritten every draw (every polygon for a surface with several orientations) by the helper in 4.1 | Live, from the chain in 2.5 | The helper, about 1 us a word (estimate) |
| Fixed light | Worked out once at load for each draw, or chosen from the presets in 2.4 | Baked into the albedo for one light and one camera angle | None per frame |

For five materials (wood, stone, brick, ground, and skin without its optional chain) the hybrid and fixed-light layer lists are identical. For brushed metal, painted metal, plastic, fabric and glass the fixed-light version drops the live chain and uses the baked albedo plus a diffuse multiply (2 layers). The camera may move freely in both versions: the bump unit works in the texture's frame, not the camera's. Only the baked highlight is tied to one view.

## 3. Parts built once and shared

### 3.1 Bump texture conventions

- Format `PVR_TXRFMT_BUMP`, twiddled, 16 bits a texel. The high byte S is the elevation of the surface normal above the surface (0 lies flat in it, 255 stands straight out). The low byte R is the direction the normal leans, 256 steps to a turn, measured from the texture's u axis.
- Encode a normal `(nx, ny, nz)` as `S = round(asin(nz) x 255 / (pi / 2))` and `R = round(atan2(ny, nx) x 256 / (2 pi)) mod 256`. A normal pointing below the surface becomes `S = 0`.
- **Orientation test.** Before baking anything, bake a dome (a hemisphere normal field) at 64 x 64 and draw it with a light word whose Q is a known angle. The bright side must face that way. The sign of `ny` depends on whether the image's v axis runs up or down, and the helper's Q must use the same sign. The dome is the shared check for the whole suite.
- **Converting with `pvrtex -f NORMAL`.** The KallistiOS tool gives the same S, within 2 codes, but its R is the negative of the R above, to within 14 codes, and it applies no flip of the v axis. A dome baked as Blender bakes one (green is +V, pointing up), converted with `pvrtex`, lights the side facing away from the light at Q = 64 and 192. So either convert the normal map with the formulas above, with `ny` taken as the direction along the image's v axis (down the texture), or negate R after `pvrtex`. The light word's Q is then measured from the u axis towards the v axis, with v running down the texture, the frame of UVs written as `1 - v`.
- **Complement bump** (for RIM). The same texture with `S' = asin(sqrt(1 - nz^2))` and `R = 0`. With the rim word the chip then returns `s x sin S' = s x sqrt(1 - nz^2)`, which is large where the surface leans away and zero where it faces the viewer. This gives a rim in a single layer, with no inversion. It is a rim only where the surface's own normals lean (curved glass, cloth edges). A flat pane has none.
- Sizes: 64 x 64 is 8,192 B, 128 x 128 is 32,768 B, 256 x 256 is 131,072 B. Point-filtered twiddled bump textures at all three sizes, the 64 x 64 one tiled, are measured exact (P4). Bilinear on a twiddled bump texture and mipmaps on a bump texture are untested (P4). Do not use them: draw the 64 and 128 sizes tiled and point-filtered instead.

### 3.2 The environment texture and its roughness chain

One texture serves every glossy material that reflects the sky.

- Contents: a sky and horizon image, painted in-house or made from a CC0 sky photograph. It is not a copy of the scene. A material that reflects the scene itself needs a render-to-texture capture (page 02).
- **Roughness chain (default): three separate pre-blurred textures.** 128 x 128, RGB565, twiddled, bilinear, no mip map, 32,768 B each, 98,304 B together. They are the same image blurred by 0, 2 and 4 texels (sharp, medium, rough). A draw picks the nearest one to its roughness (below 0.3 sharp, 0.3 to 0.6 medium, above 0.6 rough). This is robust because the chip adds a mip bias to the level it picks from the surface's size on screen, so a bias on a far surface blurs more than on a near one, and a blur that should be constant would change with distance.
- **Roughness chain (option): one mip-mapped texture.** 256 x 256, RGB565, twiddled, full chain stored smallest first (`hacc_mip_level_offset_texels`), 174,768 B, header from `hacc_mip_compile_hdr`. Each level is the box-filtered half of the one above, which is a blur twice as wide. The bias values run from `PVR_MIPBIAS_0_25` (1) to `PVR_MIPBIAS_3_75` (15) in quarter-level steps, with `PVR_MIPBIAS_NORMAL` (4) the same as no bias (KallistiOS `pvr.h`). Roughness maps to about `round(24 x r)` steps. Use it only where the surface stays at one distance. The range of bias values on the chip is documented; whether the blur follows is probe P12.
- Mapping: the texture coordinates are the world position of each vertex, scaled, worked out once at load. This reads as a sky reflection on a floor, pane or panel. It is not a true reflection and does not follow a turning object.
- Strength: the layer's vertex colour is the weight. Set it to `F0 x A + B`, with A and B read from the split-sum figure at N.V about 0.7: A 0.75 to 0.95 and B 0.02 to 0.08 for roughness 0.3 to 0.7 (estimate, read off a published figure).

### 3.3 Palette layout

The chip has 1024 palette entries: 4 banks of 256 for 8-bit palettes, or 64 banks of 16 for 4-bit ones. Bank `b` of the 8-bit kind is the same memory as 4-bit banks `16 b` to `16 b + 15`. HACC's own tables (`lut_pal.h`: divide, square root, power of two, tone map, cel ramp) use the 8-bit banks, and probe 04 fills all four.

**Layout P (default).** The suite takes 8-bit bank 3, which is 4-bit banks 48 to 63, and HACC's tables keep banks 0 to 2. Banks in use:

| 4-bit bank | Name | Entries (index 0 to 15) | Used by |
|---|---|---|---|
| 48 | Strength, linear | Grey `v = round(255 i / 15)`, all channels equal | Brushed metal wear mask |
| 49 | Strength, squared | Grey `v = round(255 (i / 15)^2)` | Painted-metal wear mask, plastic and skin sheen masks |
| 50 | Tint A | Base colour x `0.55 + 0.45 i / 15` | Plastic colour A (32 x 32 tint) |
| 51 | Tint B | The same for colour B | Plastic colour B |
| 52 to 63 | Free | | Other tints, scene use |

The two kinds of bank are the same memory, so they overlap: 4-bit bank number `n` lies inside 8-bit bank `n / 16` (rounded down). A frame that uses 8-bit bank 3 for a table cannot also use 4-bit banks 48 to 63 for something else.

A mask texel is an index into one of the two strength banks. The mask layer M multiplies R0 by the palette grey and by the layer's vertex colour, so one bank serves every metal. The **tint of a metal's reflection** (steel, copper, gold) is the vertex colour of its M layer. Metals need no banks of their own.

If HACC's tables need all four 8-bit banks in the same render, use **layout N**: no palette in the suite. Masks become 128 x 128 ARGB4444 (32,768 B each, instead of 8,192 B), and plastic tints become 32 x 32 ARGB4444 (2,048 B). That adds 24,576 B for the metal and painted-metal masks and 3,584 B for the plastic tint and mask. Mixing 4-bit and 8-bit banks in one frame is not tested (P9).

### 3.4 The texture generator

Every texture is made by a generator that needs no outside art. It is an offline tool (it is not part of the library), written in Python with numpy, and it writes the files the console loads. Three building blocks cover all ten materials:

| Block | Meaning |
|---|---|
| `pn(f, seed)` | Value noise on an `f x f` grid of random values, cubic interpolation, wrapping at the edges so the texture tiles |
| `fbm(f0, k, seed)` | Sum of `k` octaves of `pn`: frequency `f0 2^j`, weight `0.5^j` |
| `worley(f, seed)` | Distance to the nearest and second-nearest random point on a wrapping `f x f` grid (F1 and F2) |

Every material starts from a height field `H` in 0 to 1 and a colour field. The normal comes from the height by central differences with wrap: `n = normalize(-g dH/dx, -g dH/dy, 1)`, where `g` sets the relief depth. The bump texel then follows the encoding in 3.1. A scale `g` of 2 to 6 suits 256-pixel tiles.

Albedo steps, in order:

1. Colour field times `lerp(1, AO, 0.6)`, where AO is the cavity term (`1 - H` blurred).
2. Divide by the mean level the diffuse word gives a face-on surface (about 0.86 for the key word), then clamp to 1. The bump multiply darkens, and this keeps the lit result at the intended brightness.
3. Convert to RGB565 with error diffusion. For VQ, encode with a 256-entry codebook of 2 x 2 blocks, 2,048 B of codebook plus one byte per block, then build the mip chain and twiddle it.
4. In the fixed-light version, bake the highlight (2.6) before step 3.

Alternative sources with no copyrighted art: a procedural material built in Blender's shader nodes and baked to 256 x 256 colour and normal maps, or a CC0 set from ambientCG or Poly Haven (both CC0, so the bake may ship). Feed the baked normal map into the same encoding.

## 4. The hybrid helper

### 4.1 Contract

A new header, `include/hacc/hybrid/bump_light_word.h`, with these functions. All use SH4ZAM, with KOSMOS Maths filling any gap (arcsine and two-argument arctangent are the two to check for). Nothing here is per pixel and nothing is per vertex: it writes one 32-bit word per polygon.

| Function | Inputs | Output |
|---|---|---|
| Tangent frame | The polygon's u axis, v axis and normal, in object space. Built once at load and stored. | Three unit vectors |
| Diffuse word | Light direction in object space, the frame, wrap factor h, brightness 0 to 1 | A packed offset colour |
| Specular word | Light direction, view direction, the frame, strength s | A packed offset colour |
| Attenuation | A packed word and a factor 0 to 1 | The same word with K1, K2 and K3 scaled |

Method for the diffuse word: rotate the unit light vector into the frame (three dot products), `e = asin(z)`, `Q = atan2(y, x)`, then form K1, K2, K3 from the table in 2.4. Scale all three by brightness. A point light uses the direction from the polygon's centre to the light and an attenuation of `1 / (1 + d^2 / r^2)`, folded into the brightness. A specular word uses the half vector `normalize(L + V)` in place of L.

Limits: the light word is one value per polygon, so a large polygon lit by a near light shows one flat direction. A near light needs polygons about one light-distance or less across. The direction Q has 256 steps (1.4 degrees), which is finer than the chip's own error.

Cost: about 1 us a word, or 0.3 to 0.6 ms for 300 polygons and one light with both a diffuse and a specular word (estimate, SH4ZAM tables not timed).

### 4.2 Options

| Choice | SH-4 side | PVR side | Pick it when |
|---|---|---|---|
| Helper every polygon, every frame | About 1 us a word | None extra | The light or the object moves freely |
| Helper every draw (one word for the whole object) | Tens of words a frame | None extra | The object is small or far, so one direction does |
| Preset words (day, dusk, night) | A table lookup | None extra | A few lighting states are enough |
| Word fixed at load | None | None extra | Nothing moves |
| Highlight baked, no chain | None | Saves 5 to 10 layers | One light and one camera angle (metal, plastic, glass) |
| Fewer doublings (rougher look) | None | One layer fewer per doubling | The PVR is the limit |
| Fresnel weight per draw | A dot product and a power per draw | None extra | Glass or paint seen from a changing angle; scales the vertex colour of EA |

## 5. What a material costs

A material is a 128 x 128 or 256 x 256 texture set mapped onto the faces of a mesh. It is not a full-screen pass. Its cost has two parts, both paid once for every layer:

- **Pixels**: the screen pixels the mesh covers, times the per-pixel rate of each layer (section 2.1).
- **Vertices**: the mesh sent again for each layer (section 2.2): the SH-4 work to send it and the PVR's triangle set-up.

The texture size changes the video memory (section 1), not either cost.

### 5.1 Cost per 10,000 covered pixels

10,000 pixels is about 3 percent of a 640 x 480 screen. Textured layers are 0.21 ms and untextured layers 0.10 ms per 10,000 pixels. "t" is textured layers, "u" untextured.

| Material | Hybrid | Fixed light |
|---|---|---|
| Brushed metal | 3t 6u: 1.2 ms (EA adds 0.21) | 2t: 0.42 ms |
| Painted metal | 4t 8u: 1.6 ms | 2t: 0.42 ms |
| Wood | 2t: 0.42 ms (3 layers 0.63 ms) | the same |
| Stone | 2t: 0.42 ms (wet, 3t 1u: 0.73 ms) | the same |
| Brick | 2t: 0.42 ms | the same |
| Fabric | 3t: 0.63 ms | 2t: 0.42 ms |
| Ground | 4t: 0.84 ms | the same |
| Skin | 2t 1u: 0.52 ms (hero sheen, 4t 7u: 1.5 ms) | 2t: 0.42 ms |
| Plastic | 3t 1u: 0.73 ms | 2t: 0.42 ms |
| Glass-like | 4t: 0.84 ms (frosted, 5t: 1.0 ms) | 2t: 0.42 ms |

The cost of a draw is the figure times the covered pixels divided by 10,000. A material that covers every pixel of a 640 x 480 screen would cost 30.7 times the figure, for example 12.6 ms for a two-layer material. That is the upper bound, not the working figure.

### 5.2 Worked examples at 640 x 480

| Example | Covered pixels | Material | Pixel cost |
|---|---|---|---|
| A crate covering 5 percent of the screen | 15,360 | Wood, 2t | 0.65 ms |
| A character covering 15 percent | 46,080 | Skin, hybrid 2t 1u | 2.4 ms (fixed light 1.9 ms; hero sheen 7.1 ms) |
| A corridor wall covering 40 percent | 122,880 | Brick, 2t | 5.2 ms |

The counts are visible pixels. A layer over pixels hidden by a nearer surface is not shaded when the depth test rejects it (estimate; probe P7 includes the check). The opaque first layer is shaded only where it is visible.

### 5.3 Vertex cost per layer

Each layer sends the whole mesh again. The figures come from the corridor demo model: 17,210 triangles at 1.45 sent vertices per triangle (about 24,900 vertices) cost the SH-4 3.5 to 7.7 ms a send, and the PVR's triangle set-up is about 3.6 ms (page 10, section 6; both estimates). The rates are about 0.20 to 0.45 us a triangle on the SH-4 and 0.21 us a triangle on the PVR. The two overlap, so a layer costs about the larger.

| Mesh | SH-4 send, each layer | PVR set-up, each layer | Three layers |
|---|---|---|---|
| 1,000 triangles | 0.20 to 0.45 ms | about 0.21 ms | 0.6 to 1.4 ms |
| 17,500 triangles | 3.5 to 7.9 ms | about 3.6 ms | 11 to 24 ms |

A mesh of 1,000 triangles pays little for extra layers. A mesh of 17,500 triangles pays more for the extra sends than for the pixels, so a high-triangle character should use the fixed-light version (2 layers), or send the full mesh once and the extra layers on a simplified mesh of the same surface.

## 6. The ten materials

Each material gives its textures, its palette use, its passes for the hybrid and fixed-light versions, its memory and its cost. The texture recipes use the blocks in 3.4. Texture sizes assume the default pack. Where a bigger texture is worth it for a hero surface, the note says so.

### 6.1 Brushed metal (steel, aluminium, copper, gold)

Textures:

| Texture | Format | Size | Contents |
|---|---|---|---|
| Albedo | VQ, twiddled, mips | 256 x 256, 23,893 B | The reflected colour. F0 colour, darkened by AO. A bright horizon band high up, dark band low down. |
| Bump | BUMP, twiddled | 128 x 128, 32,768 B (hero: 256, 131,072 B) | Brush streaks. R leans along v only, S wobbles by a few codes. |
| Mask | PAL4, bank 48 | 128 x 128, 8,192 B | Wear: index 15 clean, lower indices worn or dull. |

Recipe. Streaks: `H = pn` sampled with 2 cells across x and 128 across y, plus `0.3 fbm(64, 3)`. Set `g` high in y and zero in x so the normals lean along the streak and the highlight shows the anisotropy. Albedo: F0 colour (steel 0.56 0.57 0.58, aluminium 0.91 0.92 0.92, copper 0.95 0.64 0.54, gold 1.00 0.77 0.34) times `0.9 + 0.1 H`, times a horizon band `1 + 0.4 exp(-((y - 0.35) / 0.12)^2) - 0.3 y`. Mask: threshold `fbm(8, 4)` into 16 levels, with the top level taking 60 percent of texels.

Hybrid passes (roughness 0.6, n = 3):

| # | Code | List | Texture | Constants | Result |
|---|---|---|---|---|---|
| 1 | SL | O | Bump | Specular word s = 1 | R0 = N.H |
| 2 to 4 | SUB | T | none | `0xffdcdcdc` | R0 = N.H minus 220 |
| 5 to 7 | X2, X2, X2 | T | none | none | R0 times 8, clamped |
| 8 | M | T | Mask | Vertex colour = F0 tint x 220 / 255 | R0 = highlight in the metal's colour |
| 9 | TA | T | Albedo | Vertex colour `0xffffffff` | R0 = highlight plus reflected colour |

Add layer EA after 9 for a sky reflection (10 layers), using the medium environment texture for roughness 0.6.

Fixed-light passes: A (albedo with the highlight baked), then Dm (bump multiply, h 0.6) for the streak shading. 2 layers.

Cost per 10,000 covered pixels: hybrid 9 layers (3 textured, 6 untextured) 1.2 ms; EA adds 0.21 ms. Fixed light 0.42 ms. Memory 64,853 B (fixed light: 56,661 B, no mask).

### 6.2 Painted metal (car paint, enamel)

Textures:

| Texture | Format | Size | Contents |
|---|---|---|---|
| Albedo | VQ, twiddled, mips | 256 x 256, 23,893 B | Flat paint colour with edge wear and dirt |
| Bump | BUMP, twiddled | 64 x 64, 8,192 B | Orange peel, almost flat. S within 8 codes of 255 |
| Wear mask | PAL4, bank 49 | 128 x 128, 8,192 B | Index 6 dull paint, 9 clean paint, 15 chipped metal |

Recipe: orange peel `H = fbm(24, 2)`, `g` small. Wear mask from `worley(12)` edges plus `fbm(16, 3)`: scratch and chip positions take 15, dirt takes 6, the rest 9.

Hybrid passes (clear coat roughness 0.5, n = 4):

| # | Code | List | Texture | Constants | Result |
|---|---|---|---|---|---|
| 1 | LA | T | Albedo | White | ACC2 = paint |
| 2 | Dm1 | T | Bump | Diffuse word h 0.6 | ACC2 = lit paint |
| 3 | SL | O | Bump | Specular word s 1 | R0 = N.H |
| 4 to 6 | SUB | T | none | `0xffececec` | R0 = N.H minus 236 |
| 7 to 10 | X2 x 4 | T | none | none | R0 times 16, clamped |
| 11 | M | T | Wear mask | Vertex colour `0xff303030` for paint highlight (F0 0.04 to 0.19) | R0 = clear-coat highlight, strong where chipped |
| 12 | F | T | none | none | R0 = highlight plus lit paint |

Layers 3 to 12 draw over the surface's own pixels only, so layer 3 (opaque) overwrites R0 there. Keep the whole clear coat for hero pieces.

Fixed-light passes: A (paint with the highlight baked), Dm. 2 layers.

Cost per 10,000 covered pixels: hybrid 12 layers (4 textured, 8 untextured) 1.6 ms. Fixed light 0.42 ms. Memory 40,277 B (fixed light 32,085 B).

### 6.3 Wood

Textures: albedo VQ 256 mips 23,893 B; bump 128 x 128 BUMP 32,768 B (hero: 256, 131,072 B). No palette.

Recipe: grain coordinate `v = y + 14 fbm(4, 3)`; ring profile `p = frac(v x 9 / 256)`, shaped as a slow rise and a sharp drop; height `H = 0.6 p + 0.2 fbm(32, 3)` sampled stretched along x for pores. Albedo ramps from light early-wood (0.62 0.43 0.24) to dark late-wood (0.36 0.22 0.11) by `p`, with streak noise on top. Grain relief is shallow, so `g` is low.

Passes (hybrid and fixed light):

| # | Code | List | Texture | Constants | Result |
|---|---|---|---|---|---|
| 1 | A | O | Albedo | none | R0 = wood colour |
| 2 | Dm | T | Bump | Diffuse word h 0.45 | R0 = lit wood |

Option: B after layer 2 with the specular word at strength 0.16 gives a faint broad sheen, which reads as extra relief shading and not as a highlight (3 layers).

Cost per 10,000 covered pixels: 2 layers 0.42 ms (3 layers 0.63 ms). Memory 56,661 B.

### 6.4 Stone

Textures: albedo VQ 256 mips 23,893 B; bump 128 x 128 32,768 B (hero: 256). Albedo as an 8-bit palette (87,381 B with mips) is possible and allows a wet look by swapping the palette, but it takes a whole 8-bit bank. This page uses VQ albedo (layout P).

Recipe: `H = 0.7 fbm(8, 6) + 0.3 smoothstep(F2 - F1 of worley(5))` so cracks run in the cell boundaries; `g` high. Albedo ramps between grey-brown (0.42 0.40 0.37) and (0.25 0.24 0.22) by `fbm(8, 4)`, darker in cracks.

Passes (hybrid and fixed light):

| # | Code | List | Texture | Constants | Result |
|---|---|---|---|---|---|
| 1 | A | O | Albedo | none | R0 = stone colour |
| 2 | Dm | T | Bump | Diffuse word h 0.7 | R0 = lit stone |

Wet variant (2 more layers, 4 in all): W with `0xffa8a09a` darkens and warms the stone, then B with the specular word at strength 0.25 adds a broad wet sheen.

Cost per 10,000 covered pixels: 2 layers 0.42 ms (wet, 4 layers, 0.73 ms). Memory 56,661 B.

### 6.5 Brick and mortar

Textures: albedo VQ 256 mips 23,893 B; bump 256 x 256 BUMP 131,072 B (the mortar joint needs the resolution). 154,965 B in all.

Recipe: bricks 64 x 32 pixels with a 4-pixel mortar joint, every second row shifted by half a brick (4 brick columns, 8 rows). Height: brick face 1, bevelled 2 pixels at the edges, mortar 0.1, plus `0.08 fbm(64, 3)` on the faces. Colour: each brick takes a random shade between (0.55 0.22 0.15) and (0.42 0.17 0.12), seeded by its row and column; mortar is (0.62 0.60 0.55) with grain.

Passes (hybrid and fixed light): as stone, with h 0.8. No highlight.

Cost per 10,000 covered pixels: 2 layers 0.42 ms. Memory 154,965 B.

### 6.6 Fabric

Textures:

| Texture | Format | Size | Contents |
|---|---|---|---|
| Albedo | VQ, twiddled, mips | 256 x 256, 23,893 B | Weave colour, AO in the gaps |
| Weave bump | BUMP, twiddled | 64 x 64, 8,192 B | Plain weave |
| Rim bump | BUMP, twiddled | 64 x 64, 8,192 B | The complement of the weave (3.1) |

Recipe: thread pitch 8 pixels. `warp = 0.5 + 0.5 sin(2 pi x / 8)`, `weft = 0.5 + 0.5 sin(2 pi y / 8)`. Where `(floor(x/8) + floor(y/8))` is even take `warp`, else `weft`. Add `0.05 fbm(128, 2)` for fibres. Albedo is a base colour times `0.7 + 0.3 H`, with a random tint per thread.

Hybrid passes:

| # | Code | List | Texture | Constants | Result |
|---|---|---|---|---|---|
| 1 | A | O | Albedo | none | R0 = cloth colour |
| 2 | Dm | T | Weave bump | Diffuse word h 0.5 | R0 = lit cloth |
| 3 | B | T | Rim bump | Rim word s 0.14 (K2 = 35) | R0 = lit cloth plus sheen |

The sheen is right only on faces that look toward the texture normal. Cloth has no real highlight, so this one rim layer is the whole specular.

Fixed-light passes: layers 1 and 2. 2 layers.

Cost per 10,000 covered pixels: hybrid 3 layers 0.63 ms; fixed light 0.42 ms. Memory 40,277 B (fixed light 32,085 B).

### 6.7 Ground (dirt, gravel, grass, paving)

Textures:

| Texture | Format | Size | Contents |
|---|---|---|---|
| Base | VQ, twiddled, mips | 256 x 256, 23,893 B | The ground colour, seen at a slant, so mips are essential |
| Detail | RGB565, twiddled, mips | 64 x 64, 10,928 B | Fine grain, values 0.6 to 1.0 |
| Macro | RGB565, twiddled, mips | 64 x 64, 10,928 B | Slow colour drift, values 0.75 to 1.0 per channel |
| Bump | BUMP, twiddled | 128 x 128, 32,768 B | Pebbles |

Recipe: pebbles `H = 0.6 fbm(6, 4) + 0.4 smoothstep(1 - F1 of worley(24))` so each Worley cell is a rounded bump. Base is a brown ramp by `fbm(6, 4)` with lighter grey in the pebbles, brightened by 1.25 to make up for the two multiplies below. Detail is `fbm(16, 3)` mapped to 0.6 to 1.0. Macro is `fbm(3, 3)` mapped to 0.75 to 1.0.

Passes (hybrid and fixed light; the word is the only thing that differs):

| # | Code | List | Texture | Constants | Result |
|---|---|---|---|---|---|
| 1 | A | O | Base | UV as given | R0 = ground |
| 2 | Dt | T | Detail | UV x 4 | R0 = ground times grain |
| 3 | Dt | T | Macro | UV x 0.25 | R0 = ground times colour drift |
| 4 | Dm | T | Bump | Diffuse word h 0.4 | R0 = lit ground |

Each Dt layer sends the vertices again with its own UVs. The grain fades with distance through the fog table at no extra layer.

Cost per 10,000 covered pixels: 4 layers 0.84 ms. Ground often covers half the screen or more, which is 15 times that figure (13 ms at half coverage), so give it the fixed-light chain or fewer layers in the distance. Memory 78,517 B.

### 6.8 Skin

Textures: albedo VQ 256 mips 23,893 B (crowd) or RGB565 256 mips 174,768 B (hero face; VQ shows bands on skin); bump 128 x 128 BUMP 32,768 B (pores); optional sheen mask PAL4 bank 49, 128 x 128, 8,192 B.

Recipe: pores `H = 0.5 smoothstep(1 - F1 of worley(48))` with `0.3 fbm(24, 3)`; low `g`. Albedo is a base tone (0.80 0.60 0.50) with `0.1 fbm(6, 3)` mottling, and the darker regions biased red so a baked shadow looks warm, not grey.

Hybrid passes:

| # | Code | List | Texture | Constants | Result |
|---|---|---|---|---|---|
| 1 | A | O | Albedo | none | R0 = skin |
| 2 | Dm | T | Bump | Diffuse word h 0.5 (K1 128) | R0 = lit skin, soft terminator |
| 3 | L | T | none | `0xff260a05` | R0 = lit skin with a warm lift in shadow |

The lift is a constant, so it warms everything slightly and tints the shadows most.

Optional oily sheen (roughness 0.55, n = 3), 8 more layers, for a hero face only: replace layer 1 with LA, layer 2 with Dm1, then SL, SUB (3), X2 x 3, M with the sheen mask and vertex colour `0xff202020`, and F. The count is 11.

Fixed-light passes: layers 1 and 2 with the warm shadow baked into the albedo. 2 layers.

Cost per 10,000 covered pixels: hybrid 3 layers (2 textured, 1 untextured) 0.52 ms; fixed light 0.42 ms; the 11-layer hero sheen 1.5 ms. Memory: crowd 56,661 B; hero 215,728 B.

### 6.9 Plastic

Textures: tint PAL4, bank 50 or 51, 32 x 32, 512 B (or no texture: draw A as a vertex colour); bump 64 x 64 BUMP 8,192 B; no mask needed because the step carries the strength.

Recipe: tint is the base colour scaled by bank entries 0 to 15 (0.55 to 1.0) in an index pattern of `0.1 fbm(4, 2)`. Bump is `H = 0.05 fbm(48, 2)`, tiny relief.

Hybrid passes (roughness 0.4, hard highlight):

| # | Code | List | Texture | Constants | Result |
|---|---|---|---|---|---|
| 1 | LA | T | Tint | White | ACC2 = plastic colour |
| 2 | Dm1 | T | Bump | Diffuse word h 0.6 | ACC2 = lit plastic |
| 3 | SS | O | Bump | Specular word s 1; clamp low 0, high 48 (strength 0.19), step at the chosen N.H | R0 = 0 or 48 |
| 4 | F | T | none | none | R0 = lit plastic plus highlight |

For a soft highlight use layers SL, SUB, X2 in place of SS (n = 3 or 4), 3 + n more layers.

Fixed-light passes: A (colour with the highlight baked) and Dm. 2 layers.

Cost per 10,000 covered pixels: hybrid 4 layers (3 textured, 1 untextured) 0.73 ms with the step as one layer, and 2 layers more if the step needs the fallback of section 2.5; fixed light 0.42 ms. Memory 10,752 B (512 B tint, 8,192 B bump, 2,048 B optional mask).

### 6.10 Glass-like (window, bottle, visor)

Textures:

| Texture | Format | Size | Contents |
|---|---|---|---|
| Tint | ARGB4444 | 64 x 64, 8,192 B | Pale glass colour at alpha 3 to 6 of 15, with fine streaks |
| Highlight bump | BUMP, twiddled | 64 x 64, 8,192 B | A smooth normal field (a dome or a bottle profile) |
| Rim bump | BUMP, twiddled | 64 x 64, 8,192 B | The complement of the same field (3.1) |

Recipe: a dome `n = (x, y, sqrt(1 - x^2 - y^2))` for a bottle or visor, or the sum of two slow tilts for window panes. The tint is (0.85 0.95 0.90) at alpha 4 of 15 with `0.1 fbm(32, 2)` streaks.

Hybrid passes (all in the translucent list; glass writes no depth in the first layer, so the opaque scene behind it stays visible):

| # | Code | List | Texture | Constants | Result |
|---|---|---|---|---|---|
| 1 | GT | T | Tint | White | R0 = scene tinted by glass |
| 2 | EA | T | Sharp environment texture | Vertex colour = Fresnel weight (about 30 / 255) | R0 plus sky reflection |
| 3 | B | T | Rim bump | Rim word s 0.5 | R0 plus edge brightening |
| 4 | HS | T | Highlight bump | Specular word s 1; clamp low 0, high 200 | R0 plus a hard highlight |

For frosted glass add a layer between 1 and 2: a quarter-size blurred copy of the scene, drawn through the pane (the downsample chain in `bloom_wide.h`), 5 layers. Clear refraction is not possible.

Fixed-light passes: GT with the streak baked into the tint, then EA. 2 layers.

Cost per 10,000 covered pixels: hybrid 4 layers 0.84 ms; frosted 1.0 ms; fixed light 0.42 ms. Memory 24,576 B plus the shared environment textures.

## 7. Build order

1. The surface-depth variants of the existing headers, and the layer-order and equal-depth test (probe P7).
2. The bump headers (SL, Dm, B) and the orientation dome (3.1). This resolves P1, P2, P6 and fixes the sign of Q.
3. Materials with two layers and no palette: wood, stone, brick. Ground adds two texture multiplies (Dt).
4. The hybrid helper (4.1) and a test that a moving light sweeps a lit highlight across a stone wall.
5. The palette banks and the mask header M (P9, P11), then brushed metal, then painted metal and plastic.
6. Glass, fabric and skin.
7. The generator (3.4) comes first for all of these, since every step needs textures. The generator needs only the encodings in 3.1, so it can be written and checked on the PC while the headers are built.

## 8. What to probe before relying on it

Each is a small console test with a single pass or fail reading. Everything marked "probe" in this page comes from this list.

| # | Question | Needed by |
|---|---|---|
| P1 | Does a bump polygon in the translucent list draw with ZERO / source colour into R0, into ACC2, and with ONE / ONE into R0? Is the level right? Only an opaque-list bump into a 565 target and an additive bump into destination alpha are measured. | Dm, Dm1, B, HS |
| P2 | Are the three colour channels of a bump layer equal under DECAL and under MODULATE? | All bump layers |
| P3 | Does a K sum above 255 clamp or wrap? Is the output linear in the K scale (s = 0.5 gives half)? | Strength scaling in B, RIM, SS |
| P4 | Does a 128 x 128 or 256 x 256 twiddled bump texture work with bilinear? Mipmaps on it? A 64 x 64 tiled one? | All bump textures |
| P5 | What does a full-coverage bump layer cost against a textured layer on the same quad, point-filtered and bilinear? | The cost model |
| P6 | Does a bump polygon on a perspective 3D triangle give the right level? With a non-white vertex colour? Does the orientation dome light the way the helper expects? | All materials |
| P7 | Do three or more layers of one strip-built mesh with the greater-or-equal compare land without gaps or z-fighting, with the vertices sent in a different order, and with autosort off? (Two layers and 12 layers of a quad are measured.) | Every multi-layer surface |
| P8 | What are the chip's levels around `t` for n = 3 and 4? What correction to the subtract constant does it need? | SUB, X2 |
| P9 | Do 4-bit banks 48 to 63 work while 8-bit banks 0 to 2 hold tables? | Layout P |
| P10 | Does the inverted colour clamp step a bump level? In the opaque list and in the translucent list? | SS, HS |
| P11 | Does a PAL4 texture times a vertex colour multiply R0 correctly in MODULATE? | M |
| P12 | Does a mip bias on the mip-mapped environment texture blur by the amount expected, at two distances? | EA, mip-mapped option |
| P13 | Can one polygon read ACC2 as source and write it as destination at once (square ACC2)? | The power chain |

Probe 09 (`probes/09_bump_layers`) has run P1, P2, P3, P6, P7 and the point-filtered part of P4 on the console. Its result lines are in `wiki/benchmarks.md`, section 12.

- **P1, measured.** A translucent bump polygon multiplies R0 and ACC2 and adds to R0 with no pixel different from the SH-4 model.
- **P2, measured.** The three channels are equal under DECAL. The bump level is the texel's alpha, not its colour: under MODULATE the layer's colour is the vertex colour alone (a white layer reads `fefefe` at every level), so MODULATE must not be used for a bump multiply. Use DECAL over a black vertex colour, or MODULATE blended by source alpha for a tinted lit layer (within 1 code of the model).
- **P3, measured.** A K sum above 255 clamps at 255 and does not wrap. Halving the K constants halves the level, within 2 codes.
- **P4, measured for point filtering only.** Twiddled bump textures of 64 x 64 tiled, 128 x 128 and 256 x 256 match the model exactly with `PVR_FILTER_NONE`. Bilinear and mipmaps were not run.
- **P6, measured.** A bump polygon in perspective matches the model on every pixel, also with the texture axes swapped. The dome is brightest on the right at Q = 0, the bottom at 64, the left at 128 and the top at 192, with v running down the texture.
- **P7, measured.** Twelve layers of a strip-built mesh with autosort off land on every pixel with the strips sent in the same order, with rows bottom-up and with vertices reversed. Every layer must send the same triangles.

## 9. References

- [03-pbr-materials.md](03-pbr-materials.md): the reasoning, the roughness ramp table, and the sources for each material.
- [02-screen-effects.md](02-screen-effects.md) and [08-parallax-mapping.md](08-parallax-mapping.md): render-to-texture capture and stacked layers over a surface.
- Filament materials guide: https://google.github.io/filament/Materials.html
- Karis, Real Shading in Unreal Engine 4 (SIGGRAPH 2013), split-sum and prefiltered environment map: https://neil3d.github.io/reading/assets/slides/s2013_pbs_epic_slides.pdf
- ambientCG (CC0): https://ambientcg.com ; Poly Haven (CC0): https://polyhaven.com/license
- Bump unit: SH4DER-PVR `wiki/effects/bumplit.md` and `include/sh4der_bumplit.h`; HACC `include/hacc/math/trig_bump.h`, `blend_alu.h`, `sample.h`, `lut_pal.h`, `mip_blur.h`.
