# Surface Materials

This page explains how to give a 3D object a lit surface material with HACC: brick, stone, ground, wood or a painted surface whose bumps catch a moving light. It is for a programmer who has HACC building (see [Setup](setup.md)) and already draws a mesh with KOSMOS Maths.

A material here is a small set of tiling textures, `128 x 128` or `256 x 256` texels, mapped onto the faces of a mesh, plus a list of layers. A layer is the whole mesh drawn once with one texture and one blend rule. The first layer is drawn as an ordinary opaque surface. Every later layer draws the same triangles again on top, and the graphics chip (the PowerVR2) combines it with what is already there: multiply by the lighting, multiply by a fine grain, add a sheen. A material is never a pass over the whole screen. It costs the chip only the pixels the object covers.

The lighting comes from the chip's bump mapping. A bump texture stores, for each texel, which way the surface faces there. One 32-bit value per triangle, called the light word here, tells the chip where the light is. The chip then works out a brightness for every pixel by itself.

The demo is [`examples/pbr_materials/main.c`](../examples/pbr_materials/main.c). Pictures of it are on the [Screenshots](screenshots.md) page and its timings on the [Benchmarks](benchmarks.md) page, section 8.

## What you need

| Part | Where | What it does |
| --- | --- | --- |
| Material routines | [`include/hacc/effects/material/pbr_material.h`](../include/hacc/effects/material/pbr_material.h), included by `hacc/hacc.h` | Uploads the textures, builds one polygon header per layer, and sends a mesh once per layer |
| Light word helper (optional) | [`include/hacc/hybrid/bump_light_word.h`](../include/hacc/hybrid/bump_light_word.h), not included by `hacc/hacc.h` | Works out the light word of each triangle on the SH-4 from a light direction. Leave it out if your light never moves |
| Texture baker | [`tools/bake_pbr.py`](../tools/bake_pbr.py) | Makes every texture from seeded noise on a PC and writes them as one C header |
| Mesh routines | KOSMOS Maths `ksma_mesh.h` and `ksma_mesh_ram.h`, fetched with SH4DER-PVR | Holds the mesh as triangle strips and sends it to the chip |

## The layer kinds

Each kind is one value of `hacc_pbr_layer_kind_t`. "R0" below is the colour the chip has built so far for a pixel.

| Kind | Drawn in | What the layer does | Texture |
| --- | --- | --- | --- |
| `HACC_PBR_LAYER_ALBEDO` | Opaque list | Draws the surface colour texture. This is the first layer of a textured material and the one that sets the depth | Colour |
| `HACC_PBR_LAYER_COL_BASE` | Opaque list | Draws one flat colour. The first layer of a material that has no colour texture | None |
| `HACC_PBR_LAYER_BUMP_MUL` | Translucent list | R0 = R0 x brightness. The brightness is what the bump texture gives under the layer's light word | Bump |
| `HACC_PBR_LAYER_TEX_MUL` | Translucent list | R0 = R0 x texture, with the mesh's texture coordinates multiplied by the layer's own scale. Use it for fine grain and for slow colour drift | Colour |
| `HACC_PBR_LAYER_BUMP_ADD` | Translucent list | R0 = R0 + brightness, limited at white. A soft sheen | Bump |
| `HACC_PBR_LAYER_BUMP_TINT` | Translucent list | R0 = colour x brightness. A lit surface in one flat colour with no colour texture. It replaces what the earlier layers drew, so put it straight after the opaque layer | Bump |
| `HACC_PBR_LAYER_COL_MUL` | Translucent list | R0 = R0 x colour | None |
| `HACC_PBR_LAYER_COL_ADD` | Translucent list | R0 = R0 + colour, limited at white | None |

Every layer sends the whole mesh again, so a material's cost in vertices is the mesh's vertex count times its layer count. A material holds at most `12` layers (`HACC_PBR_LAYERS_MAX`) and `4` textures (`HACC_PBR_TEXTURES_MAX`).

## The materials provided

| Material | Filled by | Layers, in order |
| --- | --- | --- |
| Brick, dry stone, plain wood | `hacc_pbr_def_surface` | Colour texture, then multiply by the bump brightness. `2` layers |
| Ground | `hacc_pbr_def_ground` | Colour texture; multiply by a fine grain tile repeated `4` times across the base; multiply by a slow colour drift that repeats once every `4` base tiles; multiply by the bump brightness. `4` layers |
| Painted | `hacc_pbr_def_painted` | Flat opaque base, then one tinted lit layer in the colour you give. `2` layers and no colour texture |

Brick, stone and wood differ in their textures and in how far the light wraps round the surface, a number from `0` to `1` that you pass when you work out a light word: `HACC_PBR_WRAP_BRICK` (`0.8`), `HACC_PBR_WRAP_STONE` (`0.7`), `HACC_PBR_WRAP_WOOD` (`0.45`), `HACC_PBR_WRAP_GROUND` (`0.4`). With wrap `h` the brightness of a texel is `(1 - h) + h x (how directly it faces the light)`, so a low value leaves more of the surface evenly lit.

To build your own material, clear a `hacc_pbr_material_def_t`, fill its textures, and add layers in drawing order with `hacc_pbr_def_add_layer`. The design notes in [`docs/research/09-pbr-suite-spec.md`](../docs/research/09-pbr-suite-spec.md) describe further materials (metal, plastic, fabric, skin, glass) that are not built yet.

## How to use it

### 1. Bake the textures on a PC

```
python tools/bake_pbr.py --albedo rgb565 --out build/pbr_baked.h
```

| Option | Values | Meaning |
| --- | --- | --- |
| `--out` | A path | The C header to write. The default is `build/pbr_baked.h` |
| `--albedo` | `rgb565`, `vq` | The format of the colour textures. `rgb565` is plain 16-bit colour with mipmaps, and is what the demo loads. `vq` is the chip's compressed format, about seven times smaller; the tool writes it, but the demo does not load it |
| `--size` | `128`, `256`, `both` | Which texture sizes to write |
| `--materials` | A comma-separated list of `brick`, `stone`, `ground`, `wood` | Which materials to write |
| `--preview` | A folder | Also writes PNG pictures of each texture, to judge the look on the PC |

The tool needs Python with `numpy`. The `Makefile` runs it for you as `$(PYTHON) tools/bake_pbr.py`, so `PYTHON` must name a Python that has `numpy`; if the shell you build in has none, run the command above once with one that does and leave the header in the build folder.

The header holds each texture as a constant array on a 32-byte boundary, already in the order the chip reads (twiddled, with its mipmaps where it has them), and constants for its size and format. For example the `128 x 128` brick set is `pbr_brick_128_albedo` and `pbr_brick_128_bump`, with `PBR_BRICK_128_ALBEDO_W`, `_H`, `_FMT`, `_MIPS` and `_BYTES`. Include `<kos.h>` before it.

### 2. Start the graphics chip with the right settings

| Setting in `pvr_init_params_t` | Value | Why |
| --- | --- | --- |
| `autosort_disabled` | `1` | The chip must draw translucent polygons in the order you send them, or the layers of a material come out in the wrong order |
| `opb_sizes` | Opaque and translucent lists enabled. The demo uses `PVR_BINSIZE_16` and `PVR_BINSIZE_32` | The first layer goes in the opaque list, the rest in the translucent list |
| `vertex_buf_size` | Room for every mesh once per layer. The demo uses 1 MB | Each layer stores the mesh in the vertex buffer again |
| `opb_overflow_count` | `3` | See [Recommended Settings](recommended-settings.md), section 4 |

### 3. Build each material once, at load time

Describe each texture with a `hacc_pbr_texture_src_t`, fill a definition, and call `hacc_pbr_material_init`:

```c
static const hacc_pbr_texture_src_t brick_albedo = {
    pbr_brick_128_albedo, PBR_BRICK_128_ALBEDO_BYTES, PBR_BRICK_128_ALBEDO_FMT,
    PBR_BRICK_128_ALBEDO_W, PBR_BRICK_128_ALBEDO_H, PVR_FILTER_BILINEAR, true
};
static const hacc_pbr_texture_src_t brick_bump = {
    pbr_brick_128_bump, PBR_BRICK_128_BUMP_BYTES, PBR_BRICK_128_BUMP_FMT,
    PBR_BRICK_128_BUMP_W, PBR_BRICK_128_BUMP_H, PVR_FILTER_NONE, false
};
static hacc_pbr_material_t brick;

static bool load_brick(void) {
    hacc_pbr_material_def_t def;

    hacc_pbr_def_surface(&def, &brick_albedo, &brick_bump, PVR_CULLING_NONE);
    return hacc_pbr_material_init(&brick, &def);
}
```

The fields of the texture description are the data, its size in bytes, its format, its width and height, its filter, and whether it holds mipmaps. `hacc_pbr_material_init` uploads the textures and returns `false`, with nothing left allocated, if a texture is not on a 32-byte boundary, video memory is full, or a bump layer is given a texture it cannot use. `brick.vram_bytes` then holds the video memory the material took. Free a material with `hacc_pbr_material_shutdown`.

### 4. Dress each mesh in the material, at load time

A mesh is a KOSMOS Maths `ksma_mesh_t` (from `ksma_mesh_bake` or `ksma_mesh_adopt`). Dressing it writes one copy of its vertices for each layer, into memory you provide:

```c
static ksma_meshr_blk_t storage[BLOCKS];   /* 32-byte blocks */
static hacc_pbr_mesh_t wall;

const uint32_t need = hacc_pbr_mesh_blocks(&brick, mesh.send_count);
bool ok = hacc_pbr_mesh_bake(&wall, &brick, &mesh, storage, need);
```

`hacc_pbr_mesh_blocks` tells you how many 32-byte blocks the mesh needs in this material. `hacc_pbr_mesh_bake` returns `false` if you give it fewer. The memory must stay in place for as long as the mesh is drawn.

### 5. Set the light

Each bump layer shows a light word. After the bake every word is `0`, which is black, so set them before the first frame.

**A light that does not move.** Give the whole mesh one word:

```c
hacc_pbr_mesh_set_word(&wall, &brick, HACC_PBR_WORD_DIFFUSE, HACC_PBR_WORD_KEY(q));
```

`q` is the direction of the light round the texture, in `256` steps to a full turn, measured from the direction in which the texture coordinate `u` grows towards the direction in which `v` grows. `HACC_PBR_WORD_KEY`, `_DAY`, `_DUSK` and `_NIGHT` are ready-made words for a light `50`, `60`, `12` and `35` degrees above the surface. One word suits a flat wall or a small, distant object.

**A light that moves, or a curved object.** Work out one word for each triangle with the optional helper:

1. At load time, build a `hacc_bump_frame_t` for each triangle with `hacc_bump_frame_make`. It takes three directions in the object's own space: the direction in which `u` grows across the triangle, the direction in which `v` grows, and the direction the triangle faces. The demo's `triangle_frame` shows how to get the first two from a triangle's positions and texture coordinates.
2. Keep the frames in the order the mesh sends its vertices, one for each vertex sent. The chip lights a triangle with the word of the last vertex sent for it, so entry `i` is the frame of the triangle that vertex `i` completes. The first two vertices of each strip complete no triangle; their entries are not used.
3. Each frame, bring the light direction into the object's own space (turn it back through the object's rotation), then fill an array of words and store it:

```c
hacc_bump_diffuse_words(frames, mesh.send_count, light_in_object_space,
                        HACC_PBR_WRAP_BRICK, 1.0f, words);
hacc_pbr_mesh_set_words(&wall, &brick, HACC_PBR_WORD_DIFFUSE, words);
```

The last number before `words` is the brightness of the light, `0` to `1`. The helper also has `hacc_bump_specular_words` for a highlight, `hacc_bump_diffuse_words_point` for a light at a position with a falloff, and single-word forms of each.

### 6. Draw, every frame

1. Load the transform matrix for the object (view times world).
2. Check that the object is wholly in front of the camera and inside the chip's guard band: `ksma_mesh_classify` must return `KSMA_MESH_FAST`. If it does not, do not draw the object this frame. The material routines do not clip.
3. Fold the projection into the matrix with `ksma_meshr_xmtrx_apply`, and keep a copy of the result.
4. Inside the opaque list, between `sh4der_sqsend_begin` and `sh4der_sqsend_end`, call `hacc_pbr_draw_opaque`.
5. Inside the translucent list, load the kept matrix again and call `hacc_pbr_draw_layers` the same way.
6. Send everything else that belongs in the translucent list after the materials, in the order it should appear: text, the performance display, smoke.

```c
pvr_list_begin(PVR_LIST_OP_POLY);
/* steps 1 to 3 */
sq = sh4der_sqsend_begin();
sq = hacc_pbr_draw_opaque(&wall, &brick, sq);
sh4der_sqsend_end(sq);
pvr_list_finish();

pvr_list_begin(PVR_LIST_TR_POLY);
shz_xmtrx_load_4x4(&kept_matrix);
sq = sh4der_sqsend_begin();
sq = hacc_pbr_draw_layers(&wall, &brick, sq);
sh4der_sqsend_end(sq);
/* text and other translucent things go here */
pvr_list_finish();
```

## Rules the hardware sets

Each rule below was checked on a retail console by one of the test programs in `probes/`; their results are on the [Benchmarks](benchmarks.md) page.

| Rule | Reason |
| --- | --- |
| Every layer must send the same triangles as the first layer | A later layer is only drawn where its depth equals the depth the first layer wrote. The same three corners always give the same depth. A quad split along its other diagonal is two different triangles, and the layer goes missing wherever they lie behind the first ones. The order of the strips, and the order of the corners inside a triangle, do not matter |
| The translucent layers must use the very matrix the opaque layer used | A matrix rebuilt from slightly different numbers gives slightly different depths. Keep a copy and load it again |
| A bump layer is drawn with the texture setting "decal" and a black base colour, never "modulate" | The chip puts the brightness of a bump texel in the texel's alpha, not in its colour. Decal with a black base turns that alpha into a grey level. Under modulate the colour is just the vertex colour and the brightness is lost. `hacc_pbr_material_init` sets this for you. The tinted lit layer is the one layer that uses modulate: it blends by that alpha on purpose |
| Bump textures are twiddled and read without filtering (`PVR_FILTER_NONE`) | Bilinear filtering of a bump texture that is not twiddled stops the chip. `hacc_bump_compile_hdr_opts` refuses to build that header. The materials read twiddled bump textures unfiltered as well, which is the only bump setting the probes cover |
| All three corners of a triangle carry the same light word, and the header has its offset-colour bit set | The chip takes one word per triangle, from the last vertex sent, and does not blend it across the triangle. On a curved surface the light therefore steps from triangle to triangle; use more triangles where it must move smoothly |
| An object must be wholly in front of the near plane and inside the guard band | The fast way of sending a mesh once per layer does not clip. Check with `ksma_mesh_classify` each frame |
| With sorting off, you order the rest of the translucent list yourself | The chip no longer sorts translucent polygons by depth. Send the materials' layers first, then other translucent things from back to front |

## The bump texture convention

A bump texel is 16 bits. The high byte is how far the surface direction stands out of the surface: `0` lies flat in it, `255` points straight out. The low byte is the direction it leans, `256` steps to a full turn, measured from the direction in which `u` grows towards the direction in which `v` grows, with `v` running down the picture. `tools/bake_pbr.py` writes this, and the light word's direction `q` is measured the same way.

If you make bump textures from normal maps with another tool, check the result against this convention. KallistiOS's `pvrtex` with `-f NORMAL` keeps the first byte but turns the direction the other way round, so a light along `v` then lights the wrong side.

## Memory

Video memory for one material, with plain RGB565 colour textures with mipmaps, as the demo loads them:

| Material | `128 x 128` set | `256 x 256` set |
| --- | --- | --- |
| Brick, stone or wood (colour `43,712` or `174,784` bytes, bump `32,768` or `131,072` bytes) | `76,480` bytes | `305,856` bytes |
| Ground (the same, plus two `64 x 64` tiles of `10,944` bytes each) | `98,368` bytes | `327,744` bytes |
| Painted (one `64 x 64` bump tile) | `8,192` bytes | `8,192` bytes |

A bump texture has no mipmaps, so a `256 x 256` one drawn small on screen shimmers; pick the size whose texels come out near one screen pixel each.

Main memory: each layer of each dressed mesh keeps `32` bytes for every vertex the mesh sends, plus one 32-byte block. A mesh that sends `500` vertices in a two-layer material takes about `32 KB`. The optional helper keeps `36` bytes per vertex sent for the frames and `4` for the words.

## Pitfalls

- **Light words start at black.** A mesh that was dressed but never given a word draws black where its bump layer multiplies.
- **A material's first layer must be an opaque kind.** Without `HACC_PBR_LAYER_ALBEDO` or `HACC_PBR_LAYER_COL_BASE` nothing writes the depth the later layers test against.
- **A tinted lit layer hides the layers before it.** It replaces the colour on the object's own pixels.
- **Colour layers ignore the culling mode.** The culling mode in a material definition applies to textured layers; the untextured kinds always draw both sides.
- **The cost grows with the mesh.** Four layers on a mesh of thousands of triangles sends it four times. Keep many-layer materials for walls, floors and simple props.
- **Sorting is switched off for the whole program.** Any translucent object that relied on the chip's depth sorting must now be sent in order by you.
