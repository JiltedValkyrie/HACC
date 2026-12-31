# HACC Wiki

HACC (Holly ACC2) is a C header library for per-pixel effects on the Sega Dreamcast. It runs them on the console's PowerVR2 graphics chip, known as Holly, by blending layers of polygons into the chip's two colour buffers. HACC calls the second buffer ACC2, and that is where the name comes from.

This wiki is for programmers who build Dreamcast software with KallistiOS and want to use HACC, or want to see what it does before they try it. You do not need to know the PowerVR2 chip in detail to start.

> HACC is MIT licensed ([`../LICENSE`](../LICENSE)). See [License and Credit](license-and-credit.md) for the credit line and the notices of the libraries it uses.

## Where to start

1. Read [License and Credit](license-and-credit.md) for the credit line.
2. Follow [Setup](setup.md) to run the tests on your PC and build the demos for the console.
3. Read [Documentation](documentation.md) to learn how the library is laid out and how to call it.

## Wiki pages

| Page | What you get from it |
| --- | --- |
| [Setup](setup.md) | How to run the tests on a PC (`make test-host`), fetch the libraries the Dreamcast programs need (`make deps`), build the demos and hardware test programs (`make all`), and send one to a console. |
| [Documentation](documentation.md) | How the headers in `include/hacc/` are organised, what each group is for, and how to write a short program for the chip as assembly text with `hacc_asm`. |
| [PVR effect budgets](effect-budgets.md) | Share GPU time across effects at 60 or 30 FPS. |
| [Cel ramp shading](cel-ramp.md) | Colour bands, recommended settings and lighting cache guidance. |
| [Recommended Settings](recommended-settings.md) | The settings that are known to work on a console, and the hardware faults to steer around. |
| [Tactical Thermal & NVG Visor](tac_thermal.md) | Zero-readback dual-bank `PAL8BPP` thermal imaging and phosphor night-vision ramps with grain/scanline overlay. |
| [Depth-Gated Depth of Field](dof_depth.md) | Hardware ISP Z-gated Depth of Field using a separate blur target, plus radial scope focus ring. |
| [Searchlight Cone](searchlight_cone.md) | Sweeping volumetric searchlight cone, ground ellipse, and stealth containment helper. |
| [Volumetric Cloud Horizon](cloud_horizon.md) | Async high-altitude cloud-sea and concentric horizon skirt presets (`96 x 64` or `0` B reused). |
| [Canopy Lightshafts & Fog-Gas](canopy_shafts.md) | Zero-VRAM additive canopy lightshaft ribbons and soft grounded dust/fog-gas fade helper. |
| [PS2 Post-Process Chain](ps2_post_chain.md) | Non-blocking VRAM-gated post-process coordinator with PVR-072-safe exposure split and vignette. |
| [Surface Materials](pbr-materials.md) | How to give a mesh a lit material (brick, stone, ground, wood, painted): baking the textures, building a material, setting the light and drawing it, with the rules the chip sets. |
| [Material Blend & 3-Tier LOD](material-blend-lod.md) | Dynamic masked `PAL8BPP` palette shading, single-pass fused diffuse+env shading, and the recommended 3-tier distance LOD (`PALETTE_BUMP` / `PALETTE_FLAT` / `FLAT_OPAQUE` + per-slot `FUSED` lock) with retail Dreamcast benchmarks. |
| [Screen bloom](bloom.md) | Sample the preceding screen in the translucent list. |
| [Twin Sun Bloom Guide](twin-sun-bloom-guide.md) | A worked example: the settings and steps behind the `640 x 480` desert demo with two suns and a soft glow around bright areas (bloom). |
| [Screenshots](screenshots.md) | Pictures captured from a retail Dreamcast running the demos. |
| [Benchmarks](benchmarks.md) | CPU and GPU times measured on a console, and the results of the hardware test programs. |
| [License and Credit](license-and-credit.md) | The MIT licence, the credit line to add to your project, and the terms of the libraries HACC depends on. |

## What is in the repository

All paths are from the top of the repository.

| Path | What it holds |
| --- | --- |
| `include/hacc/hacc.h` | The one header to include. It brings in `core/`, `math/`, `effects/`, `ui/` and `graph/`. |
| `include/hacc/core/` | Shared types, the routines that send polygons to the chip, off-screen render passes, and the assembly instruction set, including the `hacc_asm` text parser (`asm_text.h`). |
| `include/hacc/math/` | One arithmetic operation of the chip in each header: blending, lookup tables, fog, texture sampling and others. |
| `include/hacc/effects/` | Finished effects built from `core/` and `math/`, in three groups: `post/` (whole-screen passes), `material/` (cartoon shading, outlines and lit surface materials) and `volume/` (clouds). |
| `include/hacc/ui/` | The on-screen performance display that every demo shows. |
| `include/hacc/graph/` | Descriptions of each operation as a node, with a cost estimate, for a visual node editor. |
| `include/hacc/hybrid/` | Optional helpers that run on the SH-4 CPU for each vertex or triangle: a cartoon colour, a cloud colour, an outline push and the light value for bump-mapped materials. `hacc.h` does not include them; a program that wants them includes them itself. |
| `examples/` | Five demos for the console. |
| `probes/` | Ten test programs that check the chip's arithmetic and drawing rules on real hardware. |
| `tests/` | The tests that run on a PC. |
| `tools/bake_pbr.py` | Makes the textures of the surface materials on a PC. |
| `docs/language/examples/` | Sample `.hacc` shader files. They show the planned shader language. Nothing compiles them yet; the code that runs is the C in `include/hacc/`. |

## Reference documents

- Language and register reference: [`docs/HACC_SPEC.md`](../docs/HACC_SPEC.md)
- The chip's arithmetic rules: [`docs/ARCHITECTURE.md`](../docs/ARCHITECTURE.md)
- Node list for a visual editor, as JSON: [`tools/hacc_nodes.json`](../tools/hacc_nodes.json)
- Page map for AI tools: [llms.txt](llms.txt)
