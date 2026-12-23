# Sweeping Volumetric Searchlight Cone (`searchlight_cone.h`)

`include/hacc/effects/volume/searchlight_cone.h` computes sweeping volumetric searchlight cone
axes, ground-plane ellipse intersections, stealth cone containment tests, and 16-segment frustum
ring vertices on the SH-4 using SH4ZAM only (zero `<math.h>`).

## Recommended settings

- **Half-angle:** `0.2618f` (15 degrees).
- **Segments:** `16` (avoid `> 24` on scenes with multiple towers).
- **Range:** `28.0f`–`30.0f` m.
- **Cost:** 0 KB VRAM, ~60 SH-4 cycles per searchlight per frame.
- **Do:** share `hacc_searchlight_contains_point()` between visual ground illumination and stealth
  detection so players see the exact danger zone.
