# Documentation

This page is for a C programmer who is new to HACC. It explains what HACC is made of, which header holds what, the names HACC gives to the parts of the graphics chip, and how to write a small pixel program as text and run it.

HACC makes the Dreamcast's graphics chip (the PowerVR2, also called Holly or the PVR) do arithmetic on every pixel. The chip has no programmable shaders. What it does have is blending: each polygon it draws is combined with what is already in the picture by a fixed rule, such as add or multiply. HACC treats one full-screen rectangle drawn with one blend rule (a **layer**) as one arithmetic step, and stacks layers to build effects such as bloom, ink outlines and colour remapping.

For the exact arithmetic of each blend rule and the hardware limits, read [`docs/ARCHITECTURE.md`](../docs/ARCHITECTURE.md). For the full list of text mnemonics, read [`docs/HACC_SPEC.md`](../docs/HACC_SPEC.md), section 3. To build and run the code, read [Setup](setup.md).

## What exists today

| Part | Where | State |
| --- | --- | --- |
| C headers you call | [`include/hacc/`](../include/hacc/) | Working code. The demos in `examples/` are built from it |
| Text parser for pixel programs (`hacc_asm`) | [`include/hacc/core/asm_text.h`](../include/hacc/core/asm_text.h) | Working code. Reads the text once at load time |
| Sample shader files (`.hacc`) | [`docs/language/examples/`](../docs/language/examples/) | Samples of a planned shader language. Nothing compiles them yet |
| Node catalogue for a visual editor | [`tools/hacc_nodes.json`](../tools/hacc_nodes.json) | Data only. No tool in this repository reads it |

There is no compiler in this repository that turns `.hacc` files or node graphs into C. To use HACC you include the headers and call their functions.

## The headers, layer by layer

Each header belongs to one layer. A layer only uses the layers above it in this table.

| Layer | Headers | What it holds |
| --- | --- | --- |
| `core/` | [`types.h`](../include/hacc/core/types.h), [`sq.h`](../include/hacc/core/sq.h), [`asm.h`](../include/hacc/core/asm.h), [`asm_text.h`](../include/hacc/core/asm_text.h), [`pass.h`](../include/hacc/core/pass.h), [`impulse.h`](../include/hacc/core/impulse.h) | Shared types and colours; rectangles sent to the chip through the SH-4's store queues (`hacc_sq_rect`); pixel programs and their text parser; drawing into a texture (`hacc_rtt_begin`, `hacc_rtt_end`, which both return `false` on failure; see below); virtual registers and re-running a scene without sending it again (`hacc_vreg_alloc`, `hacc_impulse_kick_rtt`) |
| `math/` | [`blend_alu.h`](../include/hacc/math/blend_alu.h), [`compare.h`](../include/hacc/math/compare.h), [`sample.h`](../include/hacc/math/sample.h), [`lut_pal.h`](../include/hacc/math/lut_pal.h), [`yuv_signed.h`](../include/hacc/math/yuv_signed.h), [`trig_bump.h`](../include/hacc/math/trig_bump.h), [`fog_ramp.h`](../include/hacc/math/fog_ramp.h), [`mip_blur.h`](../include/hacc/math/mip_blur.h), [`layer_depth.h`](../include/hacc/math/layer_depth.h) | One arithmetic step each: add, multiply, subtract, invert, threshold, texture sampling, lookup tables, colour-matrix decode, bump lighting, fog curves and blur by mip level. `layer_depth.h` holds the depth settings of a stack of layers: over the whole screen (`HACC_LAYER_DEPTH_SCREEN_INIT`) or over the triangles of a 3D surface (`HACC_LAYER_DEPTH_SURFACE_INIT`). `hacc_alu_init_depth`, `hacc_sampler_init_opts` and `hacc_bump_compile_hdr_opts` build the same polygon headers as `hacc_alu_init`, `hacc_sampler_init` and `hacc_bump_compile_hdr` with those settings and a filter, culling mode and blend of your choice |
| `effects/` | `post/`: [`cel_ink.h`](../include/hacc/effects/post/cel_ink.h), [`bloom.h`](../include/hacc/effects/post/bloom.h), [`neon_edge.h`](../include/hacc/effects/post/neon_edge.h), [`thermal.h`](../include/hacc/effects/post/thermal.h). `material/`: [`cel_shade.h`](../include/hacc/effects/material/cel_shade.h), [`cel_outline.h`](../include/hacc/effects/material/cel_outline.h), [`pbr_material.h`](../include/hacc/effects/material/pbr_material.h). `volume/`: [`vol_cloud.h`](../include/hacc/effects/volume/vol_cloud.h) | Finished effects built from `core/` and `math/`. `post/` works on a finished picture. `material/` works on the surface of a mesh: cartoon shading done by the chip (a lookup-table shader and the polygon headers for ink outlines), and lit surface materials such as brick, stone, ground and wood, drawn as layers over the mesh's own triangles (see [Surface Materials](pbr-materials.md)). `volume/` is clouds |
| `ui/` | [`perf_hud.h`](../include/hacc/ui/perf_hud.h) | An on-screen panel that shows CPU time, GPU time, memory and frame rate |
| `graph/` | [`node_meta.h`](../include/hacc/graph/node_meta.h) | A C description of a node and `hacc_graph_estimate_us`, which estimates the GPU time of a chain of nodes. The estimate is a planning figure, not a measurement |
| `hybrid/` | [Optional headers](../include/hacc/hybrid/) | SH-4 lighting and outlines |

Include the hybrid headers for the effects you use.

- [`cel_shade_vtx.h`](../include/hacc/hybrid/cel_shade_vtx.h) selects a band per vertex with
  `hacc_cel_shade_rgb`.
- [`cel_ramp.h`](../include/hacc/hybrid/cel_ramp.h) supplies the light coordinate with
  `hacc_cel_ramp_u` and the surface colours with `hacc_cel_ramp_tint`.
  See [Cel ramp shading](cel-ramp.md) for setup, recommended settings and lighting caches.
  Contribution: [Evil Frenchie](https://github.com/JiltedValkyrie/HACC/pull/1).
- [`cloud_lobe_vtx.h`](../include/hacc/hybrid/cloud_lobe_vtx.h) shades cloud vertices with
  `hacc_fx_vol_cloud_shade_lobe_vtx`.
- [`outline_extrude.h`](../include/hacc/hybrid/outline_extrude.h) expands the outline mesh with
  `hacc_outline_extrude_vtx`.
- [`bump_light_word.h`](../include/hacc/hybrid/bump_light_word.h) packs per-triangle lighting
  with `hacc_bump_diffuse_words` and `hacc_bump_specular_words`.

[`include/hacc/hacc.h`](../include/hacc/hacc.h) includes every layer except `hybrid/`. Include a `hybrid/` header yourself when you want it:

```c
#include "hacc/hacc.h"
#include "hacc/hybrid/cel_shade_vtx.h"
```

Most effects follow the same pattern: an `init` function you call once at load time, and an `emit` function you call each frame while a scene is open (for example `hacc_fx_cel_ink_init` and `hacc_fx_cel_ink_emit`). The demos in [`examples/`](../examples/) show complete programs.

Drawing into a texture can fail, and the two routines say so. `hacc_rtt_begin` returns `false` when the chip's tile area could not be cut down to the size of the texture; nothing has been changed then, and you must draw nothing for that pass. `hacc_rtt_end` returns `false` when the chip did not finish the pass in time or its tile tables could not be put back, with the reason in the pass's `fault` field. After that, stop drawing and shut the program down in the normal way (`pvr_shutdown`); the demos print one line and do this.

The parts that draw need the Dreamcast toolchain and its libraries; see [Setup](setup.md). The reference functions that model the chip's arithmetic on the CPU, such as `hacc_fma_ref_u8` and `hacc_asm_eval_u8`, also build on a PC with no extra library, and so does the text parser.

## The registers

HACC's documents describe the chip as if it had registers, because that makes a stack of layers read like a short program. A register here is a place the chip keeps a value for every pixel between layers. Each one is a real feature of the chip.

| Name | What it is on the chip | Size | How you reach it from C |
| --- | --- | --- | --- |
| `%r0` | The main colour buffer of the tile being drawn. The chip draws the screen in tiles of 32 x 32 pixels, and every layer blends into this buffer | 8 bits each for red, green, blue | Every drawing function writes here unless told otherwise |
| `%r1` (`ACC2`) | A second colour buffer for the same tile (the chip calls it the secondary accumulation buffer). A layer can write to it or read from it instead of `%r0`, so two results can be kept at once | 8 bits each for red, green, blue | The `_r1` functions in `math/blend_alu.h` and `math/sample.h` |
| `%r2`..`%r5` | Virtual registers: textures in video memory that a scene is rendered into, then sampled by a later layer | 16-bit colour (RGB565) | `hacc_vreg_alloc`, `hacc_impulse_kick_rtt` in `core/impulse.h` |
| `%a0`, `%a1` | The alpha channel of `%r0` and of `%r1`. Each can hold one extra 8-bit value per pixel, used as a blend weight | 8 bits | `hacc_math_alpha_lerp_col_r0`, `hacc_math_alpha_lerp_acc2_r0` |
| `%o` | The offset colour of a polygon. The chip computes `clamp(texture * colour + offset)` in one layer | 8 bits each for alpha, red, green, blue | `hacc_sq_rect_oargb`, `hacc_fma_compile_hdr` |
| `%c` | The chip's colour clamp: a lowest and a highest colour applied to every pixel. With the lowest set above the highest it acts as a threshold | Two colours | `hacc_clamp_step_set`, `hacc_clamp_open` in `math/compare.h`. The chip reads the clamp when it renders a scene, not when polygons are sent, so keep it set until that render has finished (after `hacc_rtt_end`) and open it only then. The thermal effect sets it in `hacc_fx_thermal_emit`; call `hacc_fx_thermal_end` after the render to open it |
| `%pal[0..3]` | Four palette banks. A palette bank is a table of 256 colours; an 8-bit texture drawn through it replaces each value by the table entry, which gives any one-input function such as divide, square root or a tone curve | 4 tables of 256 colours | `hacc_lut_fill_*`, `hacc_lut_upload_bank` in `math/lut_pal.h` |
| `%fog[0..127]` | The chip's fog table: 128 entries that mix each pixel towards a fog colour by its depth | 128 values | `hacc_fog_fill_ramp`, `hacc_fog_upload_ramp` in `math/fog_ramp.h` |
| `%z` | The depth of each pixel. The chip tests against it but a layer cannot read it as a colour | One value per pixel | Depth settings of the polygon header |
| `%m` | One bit per pixel that says whether the pixel is inside a modifier volume (a closed shape sent to the chip). A polygon can carry two colours or textures and the bit picks one | 1 bit | `hacc_modvol_submit_rect`, `hacc_modvol_sq_rect_pcm` in `core/impulse.h` |

## Writing a pixel program as text

A pixel program is a list of layers. You can build the list by hand from the `HACC_ASM_` macros in [`core/asm.h`](../include/hacc/core/asm.h), or write it as text and let `hacc_asm` build it. The text form looks like assembly: one statement per layer, each ending in `;`.

```c
#include <stdio.h>
#include "hacc/hacc.h"

static hacc_asm_prog_t prog;

/* Call once at load time. scene_tex and glow_tex are 256 x 256 RGB565 textures. */
static bool build_program(pvr_ptr_t scene_tex, pvr_ptr_t glow_tex) {
    const int fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED;

    if (!hacc_asm("mov.r0 %r0, %1;"      /* R0 = scene texture       */
                  "mul.r0 %r0, %2;"      /* R0 = R0 * tint colour    */
                  "add.r0 %r0, %3;",     /* R0 = R0 + glow texture   */
                  &prog,
                  HACC_ASM_IN_TEX(scene_tex, fmt),
                  HACC_ASM_IN_C(0xffc0a080u),
                  HACC_ASM_IN_TEX(glow_tex, fmt))) {
        printf("%lu:%lu: %s\n", (unsigned long)prog.err.line,
               (unsigned long)prog.err.col, prog.err.msg);
        return false;
    }
    return true;
}

/* Call each frame. Draws the program over a 256 x 256 rectangle as its own scene. */
static void draw_program(void) {
    hacc_asm_exec_quad(prog.insn, prog.count, 256.0f, 256.0f);
}
```

How the text binds to your C values:

| In the text | Meaning |
| --- | --- |
| `%r0`, `%r1` | The two colour buffers |
| `%0` | The result of the program, which is always `%r0` |
| `%1`, `%2`, ... | The inputs you list after `&prog`, in order |
| `255`, `0xff808080` | A number written in place of a colour input |
| `bank0`..`bank3` | A palette bank |

| Input macro | What it binds |
| --- | --- |
| `HACC_ASM_IN_TEX(tex, fmt)` | A texture pointer and its `PVR_TXRFMT_*` format |
| `HACC_ASM_IN_C(argb)` | A constant colour |
| `HACC_ASM_IN_O(oargb)` | The constant offset colour that `fma.r0` adds |
| `HACC_ASM_IN_VREG(vr)` | The texture behind a virtual register (`hacc_vreg_t`) |

Things to know:

- **Parsing happens once.** `hacc_asm` builds an array of at most 32 instructions (`HACC_ASM_PROG_MAX`). Nothing reads the text again while frames are drawn.
- **Mistakes are reported, not fatal.** On a mistake `hacc_asm` returns `false`, leaves `prog.count` at 0, and fills `prog.err` with an error code, the line and column of the bad word (both count from 1) and a message.
- **Register operands may be left out.** Each mnemonic already fixes the buffers it uses, so `mul.r0 %r0, %2;` and `mul.r0 %2;` are the same statement.
- **Two ways to run a program.** `hacc_asm_exec_quad` opens a scene, draws the program and waits for the chip to finish. `hacc_asm_emit_quad` only sends the layers, for use inside a scene you opened yourself; it begins and finishes the opaque and the translucent polygon lists, so neither may be open or already finished. Both exist only in a Dreamcast build.
- **The size is also the texture size.** The width and height you pass are used for the rectangle and for every texture in the program, so they must be a texture size the chip accepts.
- **Not every mnemonic is an instruction.** The text accepts `mov`, `mul`, `add`, `sub`, `inv` and `shl1` on `.r0`; `mov`, `mul`, `add` and `inv` on `.r1`; `add.r0.r1`, `mul.r0.r1`, `sub.r0.r1`; `fma.r0`; `lut.pal8` and `div.pal8`. The other mnemonics in the specification, such as `kick.vreg`, `swap.clamp`, `fog.ramp` and `mod.sel`, name C functions. The parser refuses them with `HACC_ASM_ERR_UNSUPPORTED`; call the function instead. [`docs/HACC_SPEC.md`](../docs/HACC_SPEC.md), section 3, lists both groups.

## Sample `.hacc` shader files

The files in [`docs/language/examples/`](../docs/language/examples/) sketch a shader language in the style of GLSL: [`post/cel_ink.hacc`](../docs/language/examples/post/cel_ink.hacc), [`volume/vol_cloud.hacc`](../docs/language/examples/volume/vol_cloud.hacc) and [`asm/custom_inline_asm.hacc`](../docs/language/examples/asm/custom_inline_asm.hacc). They show how an effect could be written. Nothing in this repository compiles them. The effects that run are the C headers in `include/hacc/effects/`.

## The node catalogue

[`tools/hacc_nodes.json`](../tools/hacc_nodes.json) describes 26 nodes for a visual graph editor called KOSMOS Designer. The editor is not part of this repository, and no tool here reads the file.

| Group | Nodes | Examples |
| --- | --- | --- |
| Input and output | 3 | `SceneColor`, `TextureSample`, `ShaderOutput` |
| Arithmetic | 17 | `Add`, `Multiply`, `OffsetFMA`, `PalSqrt`, `FogTableRamp`, `Blur2Tap` |
| Finished effects | 5 | `MF_CelInk`, `MF_VolumetricCloud`, `MF_NeonEdge`, `MF_ThermalBloom`, `MF_WideCinemaBloom` |
| Text program | 1 | `CustomHaccAsm` |

Each node lists its input and output pins with their types (`float`, `vec2`, `vec3`, `vec4`, `sampler2D`, `bool`), the header that implements it, the registers it uses, how many layers it draws, and whether it needs its own render-to-texture pass.

## Licence

HACC is MIT licensed. [License & Credit](license-and-credit.md) has the credit line to add to your project.
