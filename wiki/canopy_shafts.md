# Canopy Lightshafts & Grounded Fog-Gas (`canopy_shafts.h`)

`include/hacc/effects/volume/canopy_shafts.h` evaluates animated additive canopy lightshaft
ribbons and soft grounded dust or fog-gas fade weights using SH4ZAM only (zero `<math.h>`), with
zero extra VRAM by sharing an existing `64 x 64` soft-alpha sprite or mist texture.

## Recommended settings

- **Shaft count:** `5` ribbons (`20` vertices total), tint `0xD4E69E`, `alpha_base = 0.28`,
  `alpha_span = 0.16`, `min_vis = 0.35`.
- **Blend:** Additive (`PVR_BLEND_SRCALPHA`, `PVR_BLEND_ONE`) for shafts via
  `hacc_canopy_shaft_build_cxt()`; translucent (`PVR_BLEND_INVSRCALPHA`) for dust/fog-gas via
  `hacc_canopy_gas_build_cxt()`.
- **Overlap:** Zero RTT passes and zero mid-frame waits; draw inside `PVR_LIST_TR_POLY` with depth
  write disabled.
- **Cost:** `0` KB extra VRAM when sharing a resident `64 x 64` soft texture.
