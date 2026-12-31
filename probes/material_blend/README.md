<!-- HACC Shader Language by Jilted Valkyrie, 2027. MIT License. -->
# Material blending on a moving cube

Run `build/hacc_material_blend.elf` with dcload. All maps live in the ELF.
Start quits at any time. A repeats all four cases from the results screen.

From the HACC root, source KallistiOS environ.sh in an MSYS2 shell, then run

```sh
export PYTHON=/c/Users/jilte/AppData/Local/Python/pythoncore-3.14-64/python.exe
make -j6 -f probes/material_blend/blend.mk material-blend \
    SH4DER_PVR_DIR=/e/Workspace/dc-homebrew/sh4der-pvr PYTHON="$PYTHON"
```

Set PYTHON to a local Python executable. The baker needs NumPy.
The [texture notes](textures.md) describe the source maps and studio lighting.

## Read the comparison

Each row uses the same cube and camera sweep. A pass submits twelve six-vertex
strips (72 vertices). The columns count cube vertices submitted before PVR culling.

| Case | Bump | Vertices | How the material reaches the screen |
| --- | --- | ---: | --- |
| Regular (Layered) | ON | 288 | HACC brick, half-alpha stone, bump pass, additive studio map |
| Fused | ON | 144 | Preblended RGB565 with studio sheen in offset color, bump pass |
| Palette | OFF | 72 | PAL8 chooses a flat-shaded lit entry per texel (hoisted sheen) |
| Palette | ON | 72 | PAL8 chooses a per-normal lit entry per texel |

Regular extends the stock HACC surface with stone, bump, and reflection draws.
Fused preblends brick and stone into RGB565 and folds studio sheen into vertex
offset color on its own stream copy, then applies the HACC bump pass.

HACC converts slopes into unit normals, then packs elevation and azimuth into
the two bytes of a native bump texel. That texture occupies the sampler for
its pass. The bump layer multiplies color already drawn at the same depth.

**Palette** trades precision and SH-4 time for one geometry pass. At bake time
each texel gets an index based on its blended RGB and brick normal XYZ.
At runtime the SH-4 lights 256 representatives per axis, including studio
reflection from the normal and the view ray at face center. With bump OFF, the
reflection sheen is hoisted once per face with zero per-entry float math. With
bump ON, each codebook normal is shaded against the world light and reflected.
The PVR filters the lit colors selected by the texture while vertex colors stay
white. This uses three headers and three 24-vertex sends. Opposite faces share
a bank because only one can face the eye. The fourth bank stays free.
The palette path uses no mip chain. Look for shimmer, color bands, and jumps
in the highlights. It approximates the normal map and bypasses the bump unit.

## Timing

Each case pairs 12 bare and visible frames to estimate HUD overhead. Then it
shows 180 frames with the HUD, followed by the same 180 poses with no UI.
The bare sweep feeds the chart and dcload CSV. CPU counts setup, lighting,
palette writes, projection setup and submission through the open translucent
list. GPU uses the completed PVR render time. FPS includes waits. The bars
share one scale in microseconds. A frame timing failure stops the test.
The cube uses KSMA_MESH_STRIPS and checks KSMA_MESH_FAST before projection.
All geometry headers use six-vertex strips and PVR_CULLING_CW.

The resident cube textures use 218.75 KiB of VRAM including upload padding.
The studio lookup and palette representatives use 68 KiB of RAM in addition
to the embedded texture data. The vertex buffer setting is 512 KiB.
HUD, framebuffers and driver allocations are separate.
