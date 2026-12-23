# Tactical Thermal & NVG Visor (`tac_thermal.h`)

Zero-readback, full-resolution (640x480) dual-bank `PAL8BPP` thermal imaging and phosphor
night-vision renderer for PowerVR2.

## How it works

- **Thermal mode (`HACC_TAC_VISOR_THERMAL`):** loads a 256-entry cold-band ramp (deep navy,
  olive-grey, cyan, teal) into palette bank 2 and a 256-entry hot-band ramp (amber, orange,
  red, white-hot) into palette bank 3. World geometry selects bank 2; warm actors, wildlife,
  fire, and mines select bank 3.
- **Night-vision mode (`HACC_TAC_VISOR_NVG`):** loads a piecewise-linear phosphor-green ramp
  with 8x shadow boost below index 32 into palette bank 2, intended to pair with retained
  bloom halos on bright light sources.
- **Grain & scanline overlay:** one load-time 64x64 `ARGB4444` tile carrying phosphor grain
  and horizontal scanlines every 4 px, drawn once across the screen in the translucent list.

## Recommended settings

- `cold_bank = 2`, `hot_bank = 3` (keeps banks 0 and 1 free for HUD fonts and UI).
- `scanline_step = 4` px, `grain_alpha ~ 0x26` (~15%).
- `nvg_shadow_boost = 8.0f`, `nvg_knee = 0.125f` (index 31 maps to green level 192).
- Build the grain tile once at load time with `hacc_tac_visor_build_grain()` into a 32-byte
  aligned buffer and upload with `pvr_txr_load()`.

## Budget

| Resource | Cost |
|---|---|
| VRAM | 2 KB (64x64 `ARGB4444` grain/scanline tile; 8,192 B source RAM) |
| Palette RAM | 512 entries (banks 2 and 3) |
| Fill-rate (640x480) | ~3.1 ms (single translucent overlay quad) |
| CPU readback | 0 bytes |

## Pitfalls

- Restore original world palette banks immediately when exiting visor mode.
- Do not overwrite palette banks 0 or 1 if HUD fonts or primary menus share them.
- Never fall back to framebuffer CPU readback for thermal tinting on real hardware.
