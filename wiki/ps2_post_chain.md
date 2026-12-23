# Non-Blocking PS2 Post-Process Chain (`ps2_post_chain.h`)

`include/hacc/effects/post/ps2_post_chain.h` coordinates optional Dreamcast post-process passes
into one VRAM-gated, overlap-safe plan that composes existing HACC modules without duplicating
them: `bloom_retained.h`, `dof_depth.h`, `tac_thermal.h`, UV shimmer, radial vignette, and a
PVR-072-safe exposure split.

## Recommended settings

- **Overlap rule:** Every RTT pass runs asynchronously with 1-frame lag
  (`sync_waits_midframe == 0`). Never insert synchronous mid-frame waits.
- **PVR-072 rule:** `pal8_rtt_lut_allowed == false`. Never sample a `PAL8BPP` LUT on a raster RTT.
- **Exposure split:** Use `hacc_ps2_grade_from_exposure()` to fold `gain <= 1.0` into a multiply
  pass and emit one boost pass (`x * (1 + c)`) only when `gain > 1.0`.
- **Vignette:** `inner_r = 0.55`, `outer_r = 1.0`, `strength = 0.22` on a single 4-edge strip
  overlay (`16` vertices, `0` KB VRAM).
- **Optional VRAM budgets:** Bloom `84,032` B, standalone DoF `16,384` B (`0` B when sharing the
  bloom RTT), visor grain tile `8,192` B, shimmer `32,768` B.
