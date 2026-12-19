# Material nodes for KOSMOS Designer

Who this is for: the person who builds HACC's materials and effects into KOSMOS Designer's Graphs editor and FX Lab (`kosmos/source/docs/UI.md`, sections 3, 5 and 7). Every piece of a HACC material becomes a node you configure and connect, as in Unreal's material editor. A material is built once as a **master material**, and every real material (brick, stone, ground, wood, paint) is an **instance** of it that holds only parameter values and switch choices.

This page is design only. It follows the node look, pin and wiring rules of UI.md and adds the pin types, nodes and checks that materials need. The chip limits behind the connection rules come from pages 08, 09 and 11 of this folder.

Rule: nothing here shades a pixel on the SH-4. A node either becomes a PVR layer (a draw of the mesh with one header), a table, a setting of the draw, or, in the optional hybrid layer, a per-vertex or per-draw value the SH-4 writes.

## 1. Words used

- **Layer**: one draw of the whole mesh with one polygon header. The first layer of a surface is drawn in the opaque list and writes depth; every later layer is drawn in the translucent list at the same depth, with the chip's automatic sorting off (page 09, section 2.2). **t** is a textured layer, **u** an untextured one.
- **R0** is the main colour buffer. **ACC2** (also R1) is the second one. A **stream** is "the pixels so far" in one of them.
- **Light word**: the 32-bit value in a bump layer's offset colour that sets the light for that layer (page 09, section 2.4).
- **Parameter**: a named value that an instance may change. **Static switch**: a named yes-or-no choice that changes which nodes exist.
- **Master**, **instance**, **function**: section 7.
- **Node**, **pin**, **wire**, **canvas**: as UI.md defines them.

Costs are in layers and in milliseconds for each 10,000 covered pixels at 640 x 480 (about 3 percent of the screen). Rates: u 0.10 ms, t 0.21 ms, point-filtered paletted layer (p) about 0.13 ms (page 09, section 2.1). They are estimates built from measured layer figures. The sum for a mesh also pays the mesh once per layer (page 09, section 5.3).

## 2. Pin types

UI.md lists twelve pin types (Exec, Boolean, Integer, Float, Vector, Colour, Light and the rest). Materials reuse **Float**, **Colour** and **Vector** unchanged and add the types below. A material graph has no Exec pins: it describes a picture, not a sequence of steps. Colours and shapes of the new pins are for the editor's theme to choose, with the contrast rules of UI.md section 4; the shapes below are suggestions that differ from every existing shape.

| Pin type | Shown as | What it carries | Notes |
|---|---|---|---|
| Texture | Texture, with its format as a second word: RGB565, ARGB4444, VQ, PAL4, PAL8, Bump | A picture asset from the Content Browser, with its format fixed by the file | An asset pin. The format word decides what a node accepts (section 4) |
| Height map | Height map | A texture whose texels are heights: a PAL4 height texture of 16 levels, or a bump texture whose S byte is the height | A Texture pin that a node has marked as height. Only the POM node reads it |
| Mask | Mask | A per-pixel 0 to 1 value held in a texture's alpha, or in the alpha of a palette entry | The chip uses it only as a blend factor. It cannot be added or multiplied as a number |
| Colour | Colour | A constant colour (a parameter or a value), or the **vertex colour** of the mesh | One pin type; the node **Vertex colour** is where the mesh's colour enters |
| Float | Float | A constant number | A constant, folded at load. Never a per-pixel value |
| UV | UV | A texture-coordinate transform: scale, offset, and optionally a per-vertex shift | The only thing a texture node accepts for its coordinate |
| Light word | Light word | One 32-bit light word: K1, K2, K3 and the direction Q | Taken from one triangle's newest vertex, so it is one value for each triangle |
| Layer stream | Stream | "The pixels so far" in R0 or ACC2 | The pin that carries the order of layers. A Stream pin is the only one that costs |
| Extra draw | Draw | A whole-mesh draw other than a layer: an outline hull, a shadow caster | Goes to the material output's own input, not into the chain |

A Colour pin cannot be turned into a Float, a Mask or a Texture, and a Float cannot be turned into a Colour by a conversion node, because Holly has no channel mixing (section 4). A Vector pin appears only where a node asks for a direction (a light vector).

## 3. The node catalogue

Node ids follow UI.md: `family.name`, never changed once shipped. The family is `mat` for a surface material, `post` for a post-process material (page 11, section 7) and `fn` for a material function. A new node group, **Material**, with the tag "Material" in the node header, holds them (a proposal; UI.md has the groups FX, Logic, Maths, Input, Game and Events).

How to read the tables: **In** and **Out** are the node's pins. **Settings** are the values you set on the node, with range and default. **Compiles to** names the layer kind of `hacc_pbr_layer_kind_t` (`effects/material/pbr_material.h`) or the header or table made. Layers per node are t or u. VRAM is for the node's own texture.

### 3.1 Values: sources with no cost

These nodes cost nothing on the PVR. A value node can be a **parameter**: its settings gain a name, a group and a default, and an instance may change it (section 7).

| Node | Out | Settings | Compiles to |
|---|---|---|---|
| `mat.texture` | Texture | Texture asset; format read from the file; **height** flag (off) | A slot in the material's texture table (up to 4, section 5) |
| `mat.colour` | Colour | Red, green and blue (0 to 1, default 1); alpha unused | A constant, folded into a layer's vertex colour or a colour layer's argb |
| `mat.vertex_colour` | Colour | none | The mesh's own vertex colour, baked per layer at `hacc_pbr_mesh_bake` |
| `mat.scalar` | Float | Value (min and max set by the node, default 0) | A constant: a uv scale, a strength, a count |
| `mat.uv` | UV | Tiling (0.0625 to 64, default 1), offset u and v (-16 to 16, default 0), **per-vertex shift** (off) | The layer's `uv_scale`; the shift needs the hybrid layer |
| `mat.light_word` | Light word | Source: **Slot** (diffuse, specular or rim; the program sets it each frame or when the light moves) or **Fixed** (key, day, dusk, night, or K1, K2 and K3 from 0 to 255); wrap 0 to 1 (default 0.7); Q 0 to 255 | A word slot of the material for Slot; the value `HACC_PBR_WORD_*` or `hacc_bump_pack_oargb` for Fixed |
| `mat.vec3` | Vector | x, y, z | A constant direction, for POM shadows |

`mat.light_word` has a status line: **Slot** says "Needs the hybrid layer" because the SH-4 writes the word each frame; **Fixed** says "Fixed light". This is the fixed-light warning of UI.md section 5, applied to materials. A node that uses a Fixed word shows the fixed-light bar of that section.

### 3.2 Layers that start a stream

| Node | In | Out | Settings | Compiles to | Cost |
|---|---|---|---|---|---|
| `mat.base_albedo` | Texture (RGB565, VQ, ARGB4444), UV | Stream (R0) | Culling (none, clockwise, counter-clockwise; default clockwise) | `HACC_PBR_LAYER_ALBEDO`, opaque, writes depth | 1 t, 0.21 ms; VRAM of the texture (256 x 256 RGB565 131,072 B; VQ 18,432 B; 128 x 128 VQ 6,144 B) |
| `mat.base_colour` | Colour | Stream (R0) | Culling | `HACC_PBR_LAYER_COL_BASE`, opaque | 1 u, 0.10 ms; 0 B |
| `mat.second_stream` | Texture or Colour, UV | Stream (ACC2) | Source (texture or colour) | A load into ACC2, translucent | 1 t or 1 u |

A surface has exactly one base. `mat.second_stream` starts the second buffer, used for the lit-albedo plan of page 09 (section 2.5); it is optional.

### 3.3 Layers that change a stream

| Node | In | Out | Settings | Compiles to | Cost |
|---|---|---|---|---|---|
| `mat.bump` | Stream, Texture (Bump), UV, Light word | Stream | Word kind (diffuse, specular, rim; from the word node) | `HACC_PBR_LAYER_BUMP_MUL`: R0 = R0 x bump level | 1 t; bump 128 x 128 32,768 B, 64 x 64 8,192 B, 256 x 256 131,072 B |
| `mat.bump_add` | the same | Stream | Strength 0 to 1 (default 1; set in the word) | `HACC_PBR_LAYER_BUMP_ADD`: a sheen, R0 = clamp(R0 + level) | 1 t |
| `mat.bump_tint` | Stream (from the base), Texture (Bump), UV, Light word, Colour | Stream | none | `HACC_PBR_LAYER_BUMP_TINT`: R0 = colour x level; hides the layers before it | 1 t. A tinted lit surface from one bump texture and no albedo |
| `mat.multiply` | Stream, Texture or Colour, UV | Stream | none | `HACC_PBR_LAYER_TEX_MUL` or `COL_MUL` | 1 t or 1 u |
| `mat.add` | Stream, Texture or Colour, UV | Stream | Strength 0 to 1 (default 1) | `HACC_PBR_LAYER_COL_ADD`, or an add of a texture | 1 u or 1 t |
| `mat.boost` | Stream, Colour | Stream | Gain 1 to 2 (default 1.5) | The boost blend `x * (1 + c)` | 1 u. Two boosts give x4 |
| `mat.lerp` | Stream, Colour or Texture, Mask | Stream | none | A blend by the mask's alpha: source alpha, inverse source alpha | 1 t. Needs a mask with alpha |
| `mat.decal` | Stream, Texture (ARGB4444 or PAL), UV | Stream | none | A texture with its own alpha laid over the stream: source alpha, inverse source alpha | 1 t. Writes the picture's alpha, not a mask the next node can read |
| `mat.fuse` | Stream (R0), Stream (ACC2) | Stream (R0) | Mode: add or multiply | `add_r1_to_r0`, `mul r0 r1` | 1 u |
| `mat.tinted_bump` | Texture (Bump), UV, Light word, Colour | Stream | Culling | A `base_colour` plus a `bump_tint` pair: 1 u then 1 t | 1 u + 1 t, 0.31 ms |

**How the chip rounds a blend** (`mat.lerp`, `mat.decal`, and every soft POM step): `out = ((s * w) >> 8) + ((d * (256 - w)) >> 8)`, where `s` is the new colour channel, `d` the channel already in the buffer, and `w` the new colour's alpha with 255 counted as 256. The weight of the old pixel is 256 minus `w`, not 255 minus the alpha. This matched every blended sample of a console probe with no difference.

`mat.tinted_bump` is the painted material in one node; it expands to the two nodes above, so the compiler counts what they cost.

### 3.4 POM

`mat.pom` is the steep-parallax stack of page 08. It starts a stream.

| Pin or setting | Type | Range, default | What it does |
|---|---|---|---|
| Heightmap | Height map | PAL4 of 16 levels, 128 x 128 or 256 x 256 | The relief |
| Height ratio | Float | 0.005 to 0.2 of the tile width, default 0.04 | How deep the relief is, as a share of the tile |
| Steps | Float (whole) | 4 to 16, default 8 | The number of layers |
| Reference plane | Float | 0 to 1, default 0.5 | Where the surface sits in the height range: 0 pushes the relief into the surface, 1 raises it out |
| Tiling | UV | 0.0625 to 64, default 1 | How often the height texture repeats |
| Shadows | Switch | off | Adds the dark layers between steps (page 08, section 3.7); one for every second step |
| Light vector | Vector | any direction, default straight down | The direction of the shadow shift. Needed only when Shadows is on |
| Geometry | Choice | Planes or Shifted UVs, default Planes | Planes need no hybrid layer; Shifted UVs need the hybrid layer and give no phantom planes |
| Colour ramp | Palette | 2 to 16 stops | The colour of each height level, darkened for each step of depth |
| Soft edges | Switch | on | Translucent faded layers (soft) against punch-through (hard) |

Unreal's POM node returns a UV that other texture nodes read. Holly has no read at a computed coordinate, so **this node returns a stream, and no UV**. A wire from it into a UV pin is refused (section 4.1, M05). The colour comes from the height ramp, so brick, stone, cobble and gravel suit it; a surface with free colour uses hard shells (the hard setting uses a PAL8 texture of 16 colour classes times 16 heights).

Compiles to: N layers of the page 08 stack; palette banks of 16 entries, one for each layer and, with Shadows, one for each shadow layer; Cost: Steps x 0.21 ms (soft) or x 0.13 ms (hard) for each 10,000 covered pixels, and with Shadows 1.5 times that. VRAM: the PAL4 texture, 32,768 B at 256 x 256, 8,192 B at 128 x 128. The palette bank count is shown on the node (for example "8 of 16 banks"). The cost note names the Planes limit: phantom planes cut through an object that touches the surface.

### 3.5 Tables, bands and outlines

| Node | In | Out | Settings | Compiles to | Cost |
|---|---|---|---|---|---|
| `mat.palette_lut` | Texture (PAL4 or PAL8), UV | Stream (R0), as a base | Bank 0 to 3 for PAL8, 0 to 63 for PAL4; ramp: linear, sqrt, square, ACES, 1 over x, or a gradient of 2 to 16 stops | An index texture drawn through a bank filled at load (`hacc_lut_fill_*`, `hacc_lut_upload_bank`) | 1 p, 0.13 ms. PAL8 65,536 B at 256 x 256; PAL4 32,768 B. The bank is shown and counted |
| `mat.cel_bands` | Texture (PAL8 index of the light level), UV | Stream (R0), as a base | Bands 2 to 8 (default 3); bank 0 to 3; colour for each band | `hacc_fx_cel_lut_*`: an opaque textured layer through a banded ramp | 1 p, 0.13 ms |
| `mat.cel_bands_vertex` | Colour, Light word | Colour | Bands 2 to 8 (default 3) | The baked bands in vertex colour (`cel_shade_vtx.h`), hybrid | 0 layers; SH-4 per vertex |
| `mat.outline` | none | Draw | Mode: **Hull** or **Ink**; width 0.2 to 8 (default 1.5); colour | Hull: the extruded back faces of the mesh (`outline_extrude.h`), hybrid, one more send of the mesh. Ink: not a surface effect; it is the post effect `cel_ink`, 9 layers, so it belongs in a post material | Hull: 1 send of the mesh, no pixel layer. Ink: see page 11 |

`mat.palette_lut` and `mat.cel_bands` are bases: they replace `mat.base_albedo`, so a surface has only one of the three. A palette bank is global (page 09, section 3.3): the editor keeps one table of which material uses which bank and refuses an overlap (M08).

### 3.6 Fog

`mat.fog` has no pins. It sets the polygon header's fog mode for every layer of the material.

| Setting | Range, default |
|---|---|
| Mode | Off, Table, Per vertex; default Table |

Compiles to the header's fog bits. The fog table and colour belong to the level or to a post-process volume (page 11, section 2), not to the material. Cost: no layers. The node's note says that a translucent layer is fogged by the same table and that fog colour is one global value.

### 3.7 The material output

`mat.output` is the end of a surface graph.

| Pin or setting | Type | What it does |
|---|---|---|
| Base stream | Stream | The final R0. Required. The first layer behind it must be a base (opaque) |
| Extra draw | Draw | Optional: an outline hull or similar. Any number may be listed |
| Culling | Choice | Overrides the culling of the base nodes. None, clockwise, counter-clockwise |
| Domain | Choice | **Surface** (default) or **Post process** (section 3.8) |
| Max layers | whole number | Display only: the layer count of the compiled graph against 12 |

The outputs of the compile (section 6.1) are on the node: layers (t and u), ms for each 10,000 covered pixels, VRAM, palette banks, light word slots. Unreal's output has many inputs (base colour, normal, roughness). HACC has one stream input, because a HACC material is an ordered list of draws and has no separate channels.

### 3.8 Post-process materials

A material whose domain is **Post process** uses the nodes below and the nodes of 3.3 that work on a stream (multiply, add, boost, lerp, decal, fuse, and `mat.palette_lut` reading an index texture). The surface-only nodes (`base_albedo`, `bump`, `bump_tint`, `pom`) are refused in it (M11).

| Node | In | Out | Settings | Compiles to | Cost |
|---|---|---|---|---|---|
| `post.picture` | none | Stream (R0) | none | R0 already holds the picture (the "in place" start) | 0 |
| `post.scene` | UV window | Stream | UV window: zoom 0.5 to 2 (default 1), offset; replace or add | A textured layer sampling the scene target | 1 t |
| `post.output` | Stream | none | **Slot**: In scene, Resolve, After bloom, Overlay (default After bloom); **Weight** 0 to 1 (default 1); priority -8 to 8 (default 0); weight mode: fold into colours, scale a parameter, cross-fade (default fold) | A material entry for the post-process chain (page 11, sections 4 and 7) | The sum of the chain |

The weight of `post.output` is the weight of page 11, section 7.2. A volume's blendables list holds the compiled material and sets this weight.

### 3.9 The hacc_asm node

`mat.asm` is Unreal's Custom node: a few lines of `hacc_asm` text that the graph compiles as they stand.

| Pin or setting | Type | Range, default |
|---|---|---|
| Stream in | Stream | optional; when absent the first statement loads a texture |
| Input 1 to 4 | Texture or Colour | up to 4, named `%1` to `%4` in the text; their pin names are editable |
| Stream out | Stream | R0 |
| Text | multi-line | at most 32 statements (`HACC_ASM_PROG_MAX`); at most 4 operands a statement |
| In place | Switch | off; on means R0 already holds the stream |

The node's text is parsed in the editor by the same parser the console build uses (`core/asm_text.h`), so the editor shows the error at once as line and column, with the message the parser gives. Each statement is one layer (`mov.r0`, `mul.r0`, `add.r0`, `sub.r0` is 3, `inv.r0`, `shl1.r0`, `fma.r0`, `lut.pal8`), and the node shows the count and the cost: statements that load a texture are t, the rest u. A program may not use more than one bump unit statement, and the node refuses statements the compiler cannot place (M15).

### 3.10 Switches, functions and parameters

| Node | In | Out | Settings | What it does |
|---|---|---|---|---|
| `mat.switch` | **A** and **B**, the same type | The same type | **Name**, group, default (off) | A **static switch**. At compile time the graph keeps the A branch when the switch is on, the B branch when it is off. The other branch is deleted, with every node only it fed |
| `mat.function` | The function's inputs | The function's outputs | The function asset; its promoted parameters | A call: the function's graph is copied into the material at compile (section 7.3) |
| `fn.input`, `fn.output` | | | Name, type, default, order | The entry and exit of a function graph |

## 4. The connection rules

A wire joins two pins of the same type (UI.md section 5). Colour to Colour, Texture to Texture and so on. The rules below add what Holly cannot do. A refused join shows one line beside the pointer, in lower case, as UI.md asks.

1. **No channel mixing.** Holly blends each colour channel on its own. No node takes the red of one colour, and no node makes a colour from three floats. A Colour pin does not go into a Float pin, a Mask pin or a Float parameter, and the reverse. Message: "a colour does not go into a float". The way round it is to author the mask as a texture (the alpha of a texture or a palette entry), or to keep the value a Colour all the way.
2. **A Mask is only a blend factor.** It goes only into `mat.lerp` and `mat.decal`. It cannot be added to, multiplied or compared. Message: "a mask goes only into a lerp".
3. **A texture is read at a coordinate that is fixed per vertex.** The coordinate of a texture node comes from a UV pin: a constant scale and offset, or a per-vertex shift. It never comes from another texture or from the picture, and the POM node has no UV output. Message: "a texture cannot be read at a coordinate from another texture".
4. **One bump texture and one light word for each layer.** A bump node takes one Bump texture and one Light word. Two light words cannot be added or blended, and a bump texture cannot be mixed with another in one layer. Two bump layers one after another are fine; they are two layers. Message: "one bump texture and one light word to a layer".
5. **A light word goes only into a bump node.** Message: "a light word goes only into a bump layer".
6. **A bump layer needs a light word.** An unwired word pin is a problem (the graph saves, but no game code is made). Message: "this bump layer has no light word".
7. **A stream goes one way.** A Stream output may go to one input only, because a layer changes the pixels as they are and cannot be undone. Two outputs from one stream pin are refused. Message: "a stream goes to one node only". To use the pixels twice, build a second stream with `mat.second_stream` (ACC2) and join the two with `mat.fuse`.
8. **At most two streams.** R0 and ACC2. A third base or second stream is refused. Message: "only two streams fit: R0 and ACC2".
9. **The first layer is a base.** A surface starts with `mat.base_albedo`, `mat.base_colour`, `mat.palette_lut`, `mat.cel_bands` or `mat.pom`. These are the only nodes with no Stream input. A multiply or a bump with no stream behind it is refused. `mat.bump_tint` replaces the picture, so everything before it is wasted work; the editor shows a warning on the layers it hides.
10. **Format checks.** A base accepts RGB565, VQ and ARGB4444. A bump node accepts only Bump. A palette node accepts only PAL4 or PAL8. A POM height map accepts only PAL4 (soft) or PAL8 (hard). A decal accepts a texture with alpha: ARGB4444, ARGB1555 or a palette with alpha. Message: "a PAL8 texture does not go into a bump layer".
11. **Domains do not mix.** Post nodes work in a post-process material; surface nodes work in a surface. Message: "a scene read needs a post-process material".
12. **No loops.** The graph must be acyclic. Message: "these nodes feed each other".
13. **A function never calls itself.** Directly or through another function. Message: "a function cannot call itself".

### 4.1 Problems the compiler finds, and what they say

The editor shows each in the Problems bar (UI.md section 5): an error stops the build of the material; a warning does not.

| Code | Kind | When | The line it shows |
|---|---|---|---|
| M01 | error | A colour joined to a float, mask or texture | "A colour does not go into a float." |
| M02 | error | Two bump textures or two light words in one layer | "One bump texture and one light word to a layer." |
| M03 | error | A loop | "These nodes feed each other." |
| M04 | error | A stream goes to two nodes, or a third stream | "A stream goes to one node only." / "Only two streams fit." |
| M05 | error | A UV expected, another type given (POM output, texture colour) | "A texture cannot be read at a coordinate from another texture." |
| M06 | error | More than 12 layers | "This material needs 14 layers. The most is 12." |
| M07 | error | More than the most textures (4, section 5) | "This material needs 5 textures. The most is 4." |
| M08 | error | Palette banks all used, or one used twice | "No palette bank is free." / "Bank 2 is used by two materials." |
| M09 | error | The first layer is not a base, or two bases | "A material starts with one base layer." |
| M10 | warning | Translucent layers and the project's chip sorting on | "This material needs automatic sorting off. Set it in Project settings." |
| M11 | error | A surface node in a post material, or the reverse | "A scene read needs a post-process material." |
| M12 | error | An input pin with no wire and no value | "This input has no value." |
| M13 | error | A mask or decal with a texture that has no alpha | "This texture has no alpha." |
| M14 | warning | `bump_tint` hides earlier layers; a switch with one branch unused | "These layers are hidden by the tinted layer." |
| M15 | error | A hacc_asm parse error | "Line 3, column 7: <the parser's message>." |
| M16 | warning | A material over the project's layer budget | "This material costs 4.1 ms over 20,000 pixels." |
| M17 | error | A parameter name used twice in one master | "Two parameters are called Detail." |
| M18 | error | A function plugged into a point it does not allow | "Rim light cannot go after the base." |

A node with a problem is outlined on the canvas, and a click on the line selects it.

## 5. Limits that the compiler checks

| Limit | Value | Where it comes from |
|---|---|---|
| Layers in one material | 12 | `HACC_PBR_LAYERS_MAX` |
| Textures in one material | 4 now; 6 proposed | `HACC_PBR_TEXTURES_MAX`; a ground with detail, macro, bump and a height map needs 5 |
| Statements in a `mat.asm` | 32 | `HACC_ASM_PROG_MAX` |
| Palette banks | PAL8 4, PAL4 64 | One table shared by all materials and by the look tables of page 11 |
| Streams | 2 | R0 and ACC2 |
| Static switches in one master | 16 | 65,536 permutations at the most; the editor warns above 8 |
| Depth of an instance chain | 8 | Section 7.4 |
| Function nesting | 4 | Section 7.3 |

## 6. How a graph compiles

The compiler is the same code in the editor (for the cost readout and the problem list) and in the build (for the game). It takes a master or an instance and returns a **compiled material**.

1. **Resolve the instance.** Follow the instance's parent chain to its master. Each parameter takes the value from the nearest instance that sets it, else the master's default. Switches resolve the same way.
2. **Expand functions.** Each `mat.function` is replaced by a copy of the function's nodes, with their ids prefixed by the call's id. Parameters that the function promotes appear in the material under the name `call.parameter`.
3. **Resolve static switches.** Each `mat.switch` is replaced by the wire from its chosen input to its output. Every node that only the other branch fed is deleted. A switch whose chosen input is unwired is an error (M12).
4. **Check types.** Every wire is checked against section 4. Format checks use the asset's real format.
5. **Fold constants.** Colour, Float, UV, Light word and Vector nodes with only constant inputs are evaluated at load. Nothing of them reaches a layer.
6. **Walk the streams.** From the material output, follow the Stream input back to the base, recording each node in order: a topological walk of one path. A `mat.fuse` joins two paths; the compiler lists the ACC2 path first, then the R0 path, then the fuse. Each node becomes zero or more passes.
7. **Allocate.** Texture slots are given in first-use order, reusing a slot when the same asset appears twice. Palette banks are taken from the global table. Light word slots (diffuse, specular, rim) are numbered.
8. **Check the totals.** Layers, textures, banks, streams (section 5).
9. **Emit.** For a surface: a `hacc_pbr_material_def_t` (its textures and its layers in order), a list of word slots, and the per-layer palette banks. For a post material: a pass list of `hacc_ppm_t` (page 11) or the `hacc_asm` text. The file is written next to the graph as `<name>.hmat.bin` with a text twin for diffs.
10. **Cost.** Sum the passes (below).

Compiled materials are cached by the hash of the master's contents, the instance's resolved switch set and the formats of its textures. Changing a scalar or a colour parameter does not rebuild: it is a value written at load, or pushed live (FX Lab Push, UI.md section 8). Changing a switch or a texture's format rebuilds.

### 6.1 The cost readout for the Budget panel

The compile returns this record. The Budget panel (UI.md section 7) uses it for each material and sums it for the level.

| Field | Meaning | Source word in the panel |
|---|---|---|
| `layers_t`, `layers_u`, `layers_p` | Layers by kind | Calculated |
| `ms_per_10k` | `0.21 t + 0.10 u + 0.13 p` for each 10,000 covered pixels, and for a POM the step count times its rate | Estimate |
| `ms_mesh_per_layer` | For each 1,000 triangles: 0.20 to 0.45 ms on the SH-4 and 0.21 ms on the PVR, for each layer | Estimate |
| `vram_bytes` | The textures of the compiled material | Calculated |
| `palette_banks` | Banks taken, as a list | Calculated |
| `word_slots` | The light word slots the program must fill | Calculated |
| `needs_hybrid` | True if any node needs the hybrid layer (a Slot word, per-vertex UV shift, hull outline) | Calculated |
| `translucent_layers` | Layers in the translucent list, which the "See-through layers" row counts | Calculated |

The panel multiplies `ms_per_10k` by the pixels the mesh covers (the Viewport's estimate, in tens of thousands) and adds the vertex cost for the mesh's triangle count. The label says Estimate until the library records a measured result for the layer kinds used. A row added by the panel names the biggest material. In the FX Lab the readout sits under the sliders, with each change reflected at once.

## 7. Master materials, instances and functions

### 7.1 The master

A **master material** is an ordinary surface graph with two additions:

- **Parameters.** Any value node can be marked a parameter. It gets a name, a group (shown as a heading in Properties), a default, an order, and for a number a minimum and maximum (the FX Lab slider range). A texture parameter fixes the format family the instance may supply (a bump parameter accepts only Bump).
- **Static switches.** `mat.switch` nodes with names. Their names are shared across the master.

The master holds the whole chain a family of materials needs, with the optional parts behind switches:

```
base:        albedo texture (parameter)         or  base colour (switch Painted)
detail:      multiply by a detail tile           (switch Detail)
macro:       multiply by a slow colour drift      (switch Macro)
bump:        bump multiply, light word (Slot)    or  tinted bump (switch Painted)
pom:         stack replacing the base             (switch POM)
shadows:     shadow layers of the POM            (switch Shadows, needs POM)
sheen:       bump add, specular word              (switch Sheen)
fog:         the polygon header's fog             (switch Fog)
```

A shipped master named **Surface** covers the existing materials (section 9).

### 7.2 Instances and what compiles away

An **instance** is a file that names its parent and lists the parameters and switches it changes. It has no graph, and the editor refuses to add a node to it.

A static switch never leaves a trace in a compiled instance. The compile of step 3 removes the unselected branch and everything only it fed, so an instance with Detail off has no detail layer, no detail texture and no draw for it. It pays for exactly the layers of its switch set. The cost readout of the master shows the range, for example "2 to 9 layers"; each instance shows its own count.

A parameter value never removes a layer. A detail strength of 0 still draws the detail multiply. Where an instance should pay nothing, it uses the switch; a number that tends to neutral does not change the cost. The editor shows this beside any parameter that a layer depends on, as a hint: "Use the switch to take this layer out".

An instance that differs only in values (the red brick and the grey brick) shares the compiled layer list and headers with its siblings, and holds its own textures and constants. The cache of section 6 keys on the switch set, so the two do not compile twice.

### 7.3 Material functions

A **material function** is a small graph saved on its own, with `fn.input` and `fn.output` nodes and its own parameters and switches. It is a reusable piece of the chain with a stream in and a stream out (or values). A function is expanded inline at compile; nothing is called at runtime and nothing is shared. A function may call another to depth 4, never itself.

Functions shipped with HACC, built from the same nodes:

| Function | In | Out | What it holds |
|---|---|---|---|
| `LitBase` | Albedo, bump, light word | Stream | The two-layer base of page 09 |
| `DetailMultiply` | Stream, texture, tiling | Stream | `mat.multiply` with a tile UV |
| `MacroDrift` | Stream, texture, tiling | Stream | The slow drift multiply |
| `PaintedSurface` | Bump, colour, light word | Stream | `mat.tinted_bump` |
| `WetSheen` | Stream, bump, word | Stream | A bump add with the specular word |
| `RimLight` | Stream, bump, word | Stream | The one-layer rim of page 09, section 3.1 |

#### Plug-in points: adding an effect without editing the master

An extra effect (wet sheen, dirt, rim light, emissive glow) is a function that plugs into the master's chain at a **named plug-in point**. The master marks each point with a `mat.slot` node: a stream goes in and the same stream comes out, and the node holds an ordered list of functions. An instance adds functions to a slot; the master's graph is never edited.

| Plug-in point | Where it sits in the chain | What suits it |
|---|---|---|
| `AfterBase` | Straight after the base layer (albedo, colour or POM), before any bump | Dirt, stains, decals, a colour tint, a detail multiply |
| `AfterLighting` | After the bump layer has lit the surface | Wet sheen (bump add), rim light, a specular add |
| `BeforeFog` | After every other layer, before the header's fog mode takes effect | Emissive glow (an add that the light cannot dim), a final boost |

A base replacement, such as POM, is not a plug-in: it uses the master's `POM` switch (section 7.1), because it replaces the first layer instead of changing a stream. A function that needs the stream and a light word takes the word from the instance's own word slot.

How a plugged-in function joins the instance:

1. At compile (section 6, step 2) each function in a slot is expanded in list order, so the slot's wire runs through each function's input and output in turn.
2. Its layers, textures, palette banks and word slots are added to the instance's totals and checked against the limits of section 5. The cost readout lists the function by name, so the Budget panel shows what each addition costs: for example "Wet sheen: 1 t, 0.21 ms per 10,000 pixels, 8,192 B".
3. A function parameter appears in the instance's Properties under the function's name, like any other group.
4. An instance with an empty slot pays nothing for it. An empty slot compiles to a plain wire.
5. Order matters: layers run in the slot's list order and the three points run in the order above. A function states which points it may use (a rim light is not allowed at `AfterBase`, because the surface is not lit yet); the editor refuses the rest (M18).

The file format of an instance gains one field (section 7.5):

```json
"functions": {
  "AfterLighting": [
    { "function": "fn.wet_sheen", "overrides": { "Strength": 0.6 } }
  ]
}
```

A child instance inherits its parent's list and may append, but not remove, a function; to remove one, the parent must change.

A function parameter appears on the calling material under the call's name, so a material with two `DetailMultiply` calls shows two Detail groups. A function that is changed changes every material that calls it; the editor lists the materials that use it before the change is saved.

### 7.4 Instances of instances

An instance may name another instance as its parent. The parameters it does not list come from the parent, which gets them from its own parent, up to the master. Rules:

- The nearest value wins. A value set in an instance hides the parent's value for that instance and its children.
- A switch can be overridden the same way, and an override of a switch rebuilds the compiled material of the instance and of its children.
- The chain is at most 8 deep and has no loop.
- In Properties an inherited value is dim with "from <the parent>" and a **Change it here** button. A changed value has the changed marker and **Use the parent value again**. This is the usual pattern for inherited values in an editor.
- A parameter that the master removes later stays in an instance's file as a stale override; it is listed and ignored, with a warning ("The master has no parameter Detail Tiling").

### 7.5 File formats

All four kinds of file are JSON, UTF-8, one object. Fields and their order are fixed; unknown fields are kept when a file is saved, so a newer file does not lose data in an older editor. KOSMOS reads and writes them; HACC's build reads them through the same compiler.

Common header:

| Field | Meaning |
|---|---|
| `format` | `"hacc.material"`, `"hacc.instance"`, `"hacc.function"` or `"hacc.post"` |
| `version` | Format version, a whole number, 1 |
| `id` | A stable id, a string, never changed |
| `name` | A name for the person |
| `library` | The HACC library version it was made with, as a date |

A master:

```json
{
  "format": "hacc.material",
  "version": 1,
  "id": "mat.surface",
  "name": "Surface",
  "library": "2027-01-10",
  "domain": "surface",
  "parameters": [
    { "name": "Albedo", "group": "Textures", "type": "texture",
      "formats": ["rgb565", "vq"], "node": "n1" },
    { "name": "Bump", "group": "Textures", "type": "texture",
      "formats": ["bump"], "node": "n2" },
    { "name": "DetailTiling", "group": "Detail", "type": "float",
      "min": 1, "max": 16, "default": 4, "node": "n6" }
  ],
  "switches": [
    { "name": "Detail", "group": "Detail", "default": false, "node": "n5" },
    { "name": "Painted", "group": "Base", "default": false, "node": "n9" }
  ],
  "nodes": [
    { "id": "n1", "type": "mat.texture", "pos": [40, 40],
      "settings": { "asset": "", "height": false } },
    { "id": "n3", "type": "mat.base_albedo", "pos": [260, 40],
      "settings": { "culling": "cw" } },
    { "id": "n8", "type": "mat.output", "pos": [900, 40],
      "settings": { "culling": "cw" } }
  ],
  "wires": [
    { "from": "n1.texture", "to": "n3.texture" },
    { "from": "n3.stream", "to": "n8.stream" }
  ]
}
```

An instance:

```json
{
  "format": "hacc.instance",
  "version": 1,
  "id": "mat.brick_red",
  "name": "Brick, red",
  "library": "2027-01-10",
  "parent": "mat.brick",
  "overrides": {
    "Albedo": { "asset": "textures/brick_red_albedo.dt" },
    "WrapBrick": 0.8
  },
  "switches": { "Detail": true }
}
```

`parent` is the id of a master or another instance, resolved through the project's material index. `overrides` and `switches` name parameters and switches of the master. `functions` (section 7.3) lists the functions plugged into each slot. An instance holds no nodes and no wires.

A function has `format` `hacc.function`, the same `nodes` and `wires`, and `inputs` and `outputs` lists (name, type, default). A post-process material has `format` `hacc.post` and the same body as a master, with `domain` `"post"` and a `post.output` node.

Node and pin names are the stable ids of sections 3 and 2. Positions are for the editor only and do not change the compile. Asset references are paths in the project, relative, with forward slashes.

The compiled file, `<name>.hmat.bin`, is a build product and is not stored in git.

## 8. FX Lab and Properties

- A master opens as a graph in the Graphs panel. An instance opens in Properties as its parameter list (by group), with its switches as check boxes, and in FX Lab with sliders for every number parameter that has a minimum and maximum, a number box for the rest, and a colour button for colours.
- A slider, number box or colour pushes its value at once (FX Lab Push) without a rebuild. A switch or a texture's format shows "needs a rebuild" beside it and rebuilds the instance when changed.
- The FX Lab test scene shows the instance on a sphere, a plane and a box, lit by a Slot light the editor moves, so the word slots are filled in the preview. The preview is the PC's approximation; the status line keeps "Preview only" (UI.md section 6) and adds, for a POM node, "Parallax is roughly drawn in this preview".
- Each node tied to a library part carries the readiness pips and the fixed-light line of UI.md section 5. The pips come from the maturity file; a node with no entry draws none.

## 9. Our existing code and what changes

`effects/material/pbr_material.h` already is the compiled form. Its layer kinds are the surface nodes of section 3.3:

| Existing | Node | Notes |
|---|---|---|
| `HACC_PBR_LAYER_ALBEDO` | `mat.base_albedo` | no change |
| `HACC_PBR_LAYER_COL_BASE` | `mat.base_colour` | no change |
| `HACC_PBR_LAYER_BUMP_MUL` | `mat.bump` | no change |
| `HACC_PBR_LAYER_BUMP_ADD` | `mat.bump_add` | no change |
| `HACC_PBR_LAYER_BUMP_TINT` | `mat.bump_tint` | no change |
| `HACC_PBR_LAYER_TEX_MUL` | `mat.multiply` (texture) | no change |
| `HACC_PBR_LAYER_COL_MUL` | `mat.multiply` (colour) | no change |
| `HACC_PBR_LAYER_COL_ADD` | `mat.add` (colour) | no change |
| `hacc_pbr_def_surface` | Master `Surface`, all switches off | wood, stone, brick |
| `hacc_pbr_def_ground` | `Surface` with Detail and Macro on | `HACC_PBR_GROUND_DETAIL_UV` 4 and `HACC_PBR_GROUND_MACRO_UV` 0.25 are the defaults of the tiling parameters |
| `hacc_pbr_def_painted` | `Surface` with Painted on | `mat.tinted_bump` |
| `HACC_PBR_WRAP_*`, `HACC_PBR_WORD_*` | The `wrap` setting of `mat.light_word` and its Fixed presets | The five names stay |

Nothing is rewritten. The compile **emits** a `hacc_pbr_material_def_t`, so `hacc_pbr_material_init`, the mesh bake, the word setters and the draw calls are unchanged. The three `hacc_pbr_def_*` helpers stay as hand-written shortcuts; a test checks that the compile of the matching instance gives an identical definition.

What has to be added, and nothing else:

1. **New layer kinds**: `BOOST`, `LERP`, `DECAL`, `FUSE`, `PAL` (paletted index), `POM_STEP` (a paletted layer with a per-layer bank and a vertex alpha) and `LOAD_ACC2`. Each is a small addition to the kind switch in `hacc_pbr_compile_layers_`.
2. **A palette bank for each layer**: a `bank` field in `hacc_pbr_layer_def_t`.
3. **A larger texture table**: `HACC_PBR_TEXTURES_MAX` from 4 to 6, because a ground with detail, macro, bump and a height map needs five.
4. **A loader** that fills a definition from the compiled file: `hacc_pbr_def_load`.
5. **A way to set a parameter on a built material** (a colour, a uv scale) without rebuilding: a small setter on the layer, so FX Lab Push works.

The cost fields of 6.1 are computed from the definition, so the build and the editor agree.

## 10. Probes and open points

| Item | What it settles |
|---|---|
| Layers other than the existing kinds | Page 09 probes P1 to P13 cover most of them (boost, lerp, decal, ACC2). Run those before the new kinds ship |
| POM | Page 08 probes P1 to P8 before `mat.pom` is more than a design |
| Static switch count | The permutation cache is checked against a master with 16 switches |
| Library maturity | The nodes carry no pips until the library's maturity file lists them |
| Group colour | The group colour and pin colours for the new types are for the theme to choose |
| Mip bands (open idea) | Inside one flat triangle the chip's mip level changes only with depth, because the texture mapping is affine apart from the perspective divide. So the boundaries between levels are smooth depth contours that cross triangle edges. Each level of a chain can hold its own data, and probe 14 showed each level picked exactly. That gives free per-pixel bands by distance from the camera, suited to a rim term or a distance fade. It cannot follow the light, so it does not smooth N.L |

## References

- `kosmos/source/docs/UI.md` sections 3 (panels), 5 (graphs and nodes), 7 (Budget panel), 8 (FX Lab Push), and `NODE_CATALOGUE.md` (node ids)
- HACC: `include/hacc/effects/material/pbr_material.h`, `cel_shade.h`, `cel_outline.h`; `hybrid/bump_light_word.h`, `hybrid/outline_extrude.h`, `hybrid/cel_shade_vtx.h`; `core/asm_text.h`; `math/blend_alu.h`, `math/lut_pal.h`
- Pages in this folder: [08-parallax-mapping.md](08-parallax-mapping.md) (POM stack), [09-pbr-suite-spec.md](09-pbr-suite-spec.md) (layers, light word, palette layout), [11-post-process-volume.md](11-post-process-volume.md) (post materials)
- Unreal Engine's master materials, material instances and material functions are the model for sections 7.1 to 7.4.
