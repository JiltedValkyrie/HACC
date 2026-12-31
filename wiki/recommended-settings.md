# Recommended Settings

For games, start with the [PVR effect budgets](effect-budgets.md) for 60 and 30 FPS.

This page lists the settings to start from when you build a scene with HACC: how big to make each off-screen picture, how to order the work in a frame, and the hardware rules you must follow so the PowerVR2 graphics chip (the Holly chip, revision 2.42 in a retail Dreamcast) draws correctly. It is for a programmer who has HACC building (see [Setup](setup.md)) and is writing a first demo.

Every timing quoted here is copied from [Benchmarks](benchmarks.md), which records what was measured on a retail console and with which demo. If you change a demo, measure again; do not rely on these figures for different content.

## Cel ramp shading

Start with a 64 by 8 RGB565 ramp, bilinear filtering, clamped UVs and smooth mesh normals.
The [cel ramp effect page](cel-ramp.md) covers the band settings, setup and cache refresh rules.
Sharing identical normals and retaining unchanged lighting reduced cel lighting preparation
time by roughly 20 to 30 percent in the hen demo on real hardware. The saving comes from the
renderer cache. The shared ramp helper remains unchanged. Measure each scene separately.

## Terms used on this page

| Term | Meaning |
| --- | --- |
| Pass | One scene sent to the chip: either drawn into a texture or drawn to the screen |
| Render target | A texture in video memory that a pass draws into, so a later pass can read it |
| Present pass | The last pass of a frame, which draws the finished picture to the `640 x 480` screen |
| Tile | The chip draws the screen in `32 x 32` pixel squares called tiles |
| Tile cut | Telling the chip to draw only the tiles a small render target covers (`sh4der_tilecut`, from SH4DER-PVR), so a small pass costs little |

## 1. How big to make each render target

A frame at 60 frames a second has `16.67 ms` in total. A small render target is cheap for the chip, and the picture is stretched up to the screen with bilinear filtering afterwards. These are the sizes the demos use and what each cost when measured:

| What the pass draws | Size | Measured chip time | Where it is used |
| --- | --- | --- | --- |
| Soft procedural clouds | `96 x 64` | `1.56 ms` | `examples/anime_fight_60fps` (`CLOUD_W`, `CLOUD_H`) |
| 3D scene, then an effect over it, as two passes | `192 x 144` each | `1.64 ms` and `5.95 ms` | `examples/anime_fight_60fps` (`RTT_W`, `RTT_H`) |
| 3D scene with one full-screen effect (neon edge, comic ink or thermal) | `224 x 168` | `10.10` to `13.27 ms` for the whole frame | `examples/shader_demo_60fps` (`RTT_W`, `RTT_H`) |
| Present pass that stretches the result to the screen | `640 x 480` | `6.25 ms` | `examples/anime_fight_60fps` |

With those sizes the fight demo measured `15.40 ms` of chip time across four passes and ran at `59.9` frames a second, and the three effect modes of the shader demo ran at `60.0` frames a second.

A render target lives inside a power-of-two texture: the demos put their `192 x 144` and `224 x 168` targets inside `256 x 256` textures. The tile cut for a pass must cover the picture plus its 2 spare rows (section 4), rounded up to whole tiles: `7 x 6` tiles for `224 x 168`, and `6 x 5` tiles for `192 x 144`.

## 2. How to order the work in a frame

The processor (the SH-4) and the chip can work at the same time. The chip spends several milliseconds drawing the present pass, and the processor would otherwise sit idle. Use that time to work out the next frame.

1. Draw each render target with `hacc_rtt_begin` and `hacc_rtt_end` (`include/hacc/core/pass.h`). `hacc_rtt_end` waits until the chip has finished (`sh4der_pvrx_wait_idle`) before it restores the full tile area, so each of these passes is complete before the next one reads its texture. Both routines return `false` on failure; check them as section 4 says.
2. Send the present pass.
3. Do **not** wait for the chip now. Run the next frame's movement, animation and 3D projection straight away, writing into a second copy of the frame's data so the frame being drawn is not disturbed.
4. Wait for the chip (`sh4der_pvrx_wait_idle`) at the start of the next frame, before the first pass.

In the fight demo this hid `1.25 ms` of processor work inside the `6.25 ms` present pass, and the chip still had `5.02 ms` to spare. The figures are in [Benchmarks](benchmarks.md), section 1.

## 3. Large 3D scenes

HACC's effects are a few full-screen rectangles per pass, so they cost the processor very little: the shader demo measured `0.033` to `0.039 ms` for its effect pass. The 3D scene that feeds the effects is where processor time goes once it grows from a few hundred triangles to a full game level.

For that geometry use KOSMOS Maths (`kosmaths`, fetched with SH4DER-PVR as described in [Setup](setup.md)):

| Need | Header |
| --- | --- |
| Send a stored mesh to the chip, transformed by the SH-4's matrix instructions | `ksma_mesh_ram.h`, `ksma_mesh.h` (the `KSMA_MESH_STRIPS` form) |
| The same with one light worked out per vertex | `ksma_mesh_ram_lit.h` |
| Skip objects outside the view before any matrix work | `ksma_planes6_cull_batch` (`ksma_planes.h`) |
| Skinned characters | `ksma_skin.h`, `ksma_seam_pair.h` |

HACC also has a small optional layer of per-vertex and material-blend helpers that run on the SH-4, in `include/hacc/hybrid/` (cartoon shading of one vertex, colouring one vertex of a cloud, pushing a vertex outwards for an ink outline, the light value of one bump-mapped triangle, and the 3-tier `PAL8BPP` / fused material-blend LOD helpers in [Material Blend & 3-Tier LOD](material-blend-lod.md)). `hacc/hacc.h` does not include them; include the header you need yourself. For characters and hero meshes, use `HACC_MAT_TIER_PALETTE_BUMP` close up, `HACC_MAT_TIER_PALETTE_FLAT` at medium distance, and `HACC_MAT_TIER_FLAT_OPAQUE` (all extra layers off) at far+ distance, with `slot_lock_fused` for small mirror/visor slots.

## 4. Hardware rules you must follow

Each row is a rule the demos and probes follow. Two of them carry the reference number they have in SH4DER-PVR's list of measured hardware behaviour (`PVR-021`, `PVR-227`), because HACC's source comments and other pages use the same numbers.

| Rule | What to do | What goes wrong otherwise |
| --- | --- | --- |
| Spare rows under every render target (`PVR-021`) | Make the texture at least 2 rows taller than the picture and render that taller area. `HACC_PVR021_GUARD_ROWS` (`include/hacc/core/types.h`) is `2`; `hacc_rtt_begin` and `hacc_vreg_alloc` add it for you, and `hacc_impulse_tile_rows_pvr021(h)` gives the number of tile rows to cover | The chip holds back the last 32 bytes of each render and only writes them at the next render, so without spare rows the end of the bottom row holds stale pixels |
| Overflow room for the chip's tile lists (`PVR-227`) | Set `opb_overflow_count` to `3` in `pvr_init_params_t`. Every demo does (`OPB_OVERFLOW`) | With no overflow room, polygons go missing from busy tiles and the chip's error counts do not show it |
| Bump-map textures that are not twiddled | Use `PVR_FILTER_NONE`, never bilinear. `include/hacc/math/trig_bump.h` sets this | Bilinear filtering on a non-twiddled bump texture hangs the chip |
| Bump filter on materials | Keep point filtering, the default: side by side on the console, bilinear looks the same at normal distance. Bilinear works on twiddled bump textures at 64, 128 and 256 (probe 14) and is switched on with `hacc_pbr_material_set_bump_filter`. On the brick cube up close it costs 3% more on the bump layer with a mipmapped bump texture (baked with `--mips`), and about 17% more without one (1.76 against 1.50 ms) | Bilinear everywhere spends GPU time for little visible gain; bilinear on a bump texture that is not twiddled hangs the chip, so the setter refuses it |
| Bump-map lighting | Draw with `PVR_TXRENV_DECAL` and a black base colour (`0xff000000`), as `trig_bump.h` does | A white base colour gives flat white instead of the lit result |
| Bump level is in alpha | The chip puts the brightness of a bump texel in the texel's alpha, not in its colour. To multiply the picture by the bump light, draw the bump layer in the decal environment over a black base, or blend by its alpha. [Surface Materials](pbr-materials.md) lists the layer kinds that do this for you | In `PVR_TXRENV_MODULATE` the layer's colour is the vertex colour alone, so a white bump layer comes out flat white and a multiply by it changes nothing ([Benchmarks](benchmarks.md), section 12) |
| Cutting out by a bump-map texture | In the punch-through list, the chip keeps a texel when its bump level `A = K1 + B(S)` is at least the punch-through reference (equal is kept). Plan the cut from `A`, not from the grey read back, which is `A - 1`. Measured with `K2 = 128` and `K1` up to `128` (probe 13) | A cut planned from the read-back grey keeps one level more than expected, so a whole block of texels on the boundary stays |
| Layers drawn over a mesh | Send exactly the same triangles, with the same vertex positions, in every layer of a surface. The order of the strips and of the vertices inside them may differ | A later layer that is tested against the depth of the first one leaves holes or seams wherever its triangles differ |
| Exact values read from a texture | When a texel must reach the picture unchanged, such as a depth code in a shadow map, draw the polygon with `PVR_TXRENV_REPLACE`, which outputs the texel alone ([Benchmarks](benchmarks.md), section 9) | A multiply by a white vertex colour is not the identity: it gives `(v * 255) >> 8`, one step low ([`docs/ARCHITECTURE.md`](../docs/ARCHITECTURE.md), section 3) |
| Predicting a translucent layer exactly | For normal alpha blending (`PVR_BLEND_SRCALPHA` over `PVR_BLEND_INVSRCALPHA`) the chip counts an alpha of 255 as 256, gives the picture underneath 256 minus that, drops the low 8 bits of each product and adds them: `((src * a) >> 8) + ((dst * (256 - a)) >> 8)`. White at alpha 128 over black gives 127, black at alpha 128 over white gives 127, and white at alpha 128 over white gives 254, not 255. Alpha 255 gives the layer's colour exactly. `include/hacc/math/chip_model.h` holds this rule and the white multiply as functions for probes and host tests (probe 11 matched every pixel of an 8-layer and a 15-layer stack) | A model that rounds once after adding both products, or weights the picture underneath by 255 minus alpha, is one code off in places, and the error grows by up to one code with each layer stacked |
| Layers in two vertex formats | A surface whose first layer uses the 64-byte two-parameter vertex (`pvr_vertex_tpcm_t`) and whose later layers use the 32-byte vertex (`pvr_vertex_t`) does not always get the same depth from both, even when x, y and 1/z are identical. On surfaces seen nearly edge-on the two differ by a hair, and a later layer with the "greater or equal" test fails on diagonal stripes of pixels that look like z-fighting. Send the later layers' 1/z multiplied by 1.001 (0.1 % nearer): `HACC_LAYER_DEPTH_FORMAT_MIX_BIAS`, applied with `hacc_layer_depth_later_inv_z` and set by `HACC_LAYER_DEPTH_SURFACE_MIXED_INIT` in `include/hacc/math/layer_depth.h`. It removed every stripe on the console at no cost. Layers sent in the same format with the same triangles land exactly and need no bias | A detail standing less than 0.1 % of its distance in front of a surface behind it also takes that surface's later layer: 0.01 units at z = 10, 0.06 units at z = 60. Keep trim at least that far proud |
| Results of `hacc_rtt_begin` and `hacc_rtt_end` | Check both. If `hacc_rtt_begin` returns `false`, draw nothing for that pass. If `hacc_rtt_end` returns `false`, stop drawing and shut down in the normal way (`pvr_shutdown`). [Documentation](documentation.md) has the details | A pass drawn after a failed `hacc_rtt_begin` covers the whole screen's tile area, not the texture's. After a failed `hacc_rtt_end` the chip has not finished the pass or its tile tables are not restored |
| Reading the picture back at 32 bits per pixel | Call `vid_set_mode(DM_640x480, PM_RGB0888)` before `pvr_init()`. Probes 02, 03 and 04 do | With a 16-bit screen mode the 32-bit picture overlaps video memory handed out by `pvr_mem_malloc()` and corrupts textures |
| Two views of video memory | Never point the 32-bit `PVR_RENDER_ADDR` at a block from `pvr_mem_malloc()`, which is addressed through the 64-bit interleaved view | The two views lay bytes out differently, so the picture lands in the wrong place |
| `YUV422` textures holding signed values | Store each chroma byte as the signed value plus 128 (`HACC_YUV_CHROMA_ZERO` in `include/hacc/math/yuv_signed.h`) | The chip reads chroma bytes `0..255` as `-128..+127`; a byte stored without the offset decodes to the wrong colour |
| Mipmapped twiddled `RGB565` textures | Leave 3 texels (6 bytes) of padding before the `1 x 1` level (`HACC_MIP_CHAIN_PAD_TEXELS` in `include/hacc/math/mip_blur.h`) | The chip's layout for a twiddled mip chain starts with that padding; without it the levels do not sit where the chip reads them |
| Sending polygons | Send through the store queues with `hacc_sq_rect` and `hacc_sq_rect_oargb` (`include/hacc/core/sq.h`); never call `pvr_prim`. For the one-layer multiply-and-add, the header needs `cxt.gen.specular = true` so the chip reads the offset colour | `pvr_prim` is slow, and without the specular bit the offset colour is ignored |
| Dual-bank `PAL8BPP` thermal / NVG visor (`include/hacc/effects/post/tac_thermal.h`) | Upload cold/NVG ramp to palette bank `2` and hot ramp to bank `3`, build the `64 x 64` `ARGB4444` grain + 4 px scanline tile once at load time (`hacc_tac_visor_build_grain`), and restore original world palettes on exit. See [Tactical Thermal & NVG Visor](tac_thermal.md) | Overwriting banks `0` or `1` breaks UI/fonts that share them, and CPU frame readback stalls the console |
| Palette lookup tables | There are 4 banks of 256 entries (`HACC_LUT_BANK_COUNT` in `include/hacc/math/lut_pal.h`). A bank number above 3 wraps round | A fifth table overwrites the first |
| Performance display in demos | Every demo in `examples/` draws `hacc_hud_t` (`include/hacc/ui/perf_hud.h`), stops its processor timer before the display is drawn, and subtracts the display's own chip cost with `hacc_hud_set_gpu_discount` | The numbers on screen would include the cost of showing them |

## 5. Twin-sun desert at 640 × 480

The demo samples the preceding screen. See [screen bloom](bloom.md) for constraints.

These are the values the demo uses. The complete tables, the pass-by-pass breakdown and the pitfalls are in the [Twin Sun bloom guide](twin-sun-bloom-guide.md).

| Stage | Setting |
| --- | --- |
| Screen bloom | Depths 36 to 41, tint `0xff503828u` |
| Sun hotspots and discs | Two `sh4der_torch_boost_mesh_core` hotspots at depths `45.0f` and `46.0f`; sun discs whose edge runs from `0.94` to `1.03` of the disc radius, at depth `47.0f`; thin horizon streaks at depth `47.5f` |
| Two lights on the main dome and the near vaporator | Sun direction `(0.34, 0.48, 0.81)` and an opposite fill from above `(-0.26, 0.84, -0.47)`, both worked out with `shz_vec3_dot2`. The lit vertices are built in RAM while the chip draws the present pass, then copied to the chip with `shz_sq_memcpy32_1` |
| Two layers of haze (`sh4der_mist`) | A horizon bank (`4` slices, `z = 12.2`, opacity `0.38`) and a ground bank near the camera (`3` slices, `z = 2.2`, top at `y = 0.62`, opacity `0.40`), sharing one `64 x 64` `ARGB4444` noise texture (`8 KB`) |
| Film grain (`sh4der_lens`) | One `64 x 64` grain tile from `sh4der_lens_grain_make`, moved with `SH4DER_LENS_MOVE_JUMP`, drawn once at strength `0.08` and depth `100.0f`, under the performance display at depth `200.0f` |

## Pitfalls

- **A render target read by the next pass must be finished first.** If you end a pass yourself instead of using `hacc_rtt_end`, wait for the chip before you restore the full tile area.
- **Do not wait for the chip right after the present pass.** That throws away the time section 2 uses for the next frame.
- **Allocate the spare rows, not just render them.** `hacc_rtt_begin` renders `h + 2` rows; the texture you pass must be at least that tall. The demos round the texture height up to a power of two, which already leaves room.
- **Timings belong to the content that was measured.** More polygons, larger targets or more layers change them. Measure your own scene on a console.
