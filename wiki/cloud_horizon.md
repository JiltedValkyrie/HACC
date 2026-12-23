# Volumetric Cloud Horizon (`cloud_horizon.h`)

`include/hacc/effects/volume/cloud_horizon.h` computes high-altitude cloud-sea and concentric
horizon skirt parameters to blend flat cloud or ground deck edges during flight and skydive scenes
using SH4ZAM only (zero `<math.h>`).

## Presets

- `HACC_CLOUD_HORIZON_C130_NIGHT` (`0x1F2C36`, haze `0x283640`, fog `40`–`260` m)
- `HACC_CLOUD_HORIZON_SUNRISE` (`0xE6B982`, haze `0xD8B07C`, fog `45`–`420` m)
- `HACC_CLOUD_HORIZON_HALO_OVERCAST` (`0xB8C2A8`, haze `0xC2CCB4`, fog `35`–`210` m)

## Recommended settings

- **RTT size:** `96 x 64` RGB565 (`128 x 64` stride = `16,384` B worst case), or `0` B when
  reusing an existing cloud or mist target.
- **Overlap:** Always schedule with `async_kick = true`, `one_frame_lag = true`, and
  `sync_wait_midframe = false` so the SH-4 never stalls mid-frame.
- **Skirt rings:** `3` concentric rings (`PVR_LIST_TR_POLY`, `PVR_UVCLAMP_V`, depth write off).
- **Do:** call `hacc_cloud_horizon_make_plan()` before allocating a standalone RTT so tight
  cutscene VRAM budgets stay safe.
