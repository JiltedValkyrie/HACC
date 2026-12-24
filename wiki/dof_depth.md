# Depth-Gated Depth of Field (`dof_depth.h`)

Hardware ISP Z-gated Depth of Field and radial scope focus helper for PowerVR2, requiring
zero CPU readback and zero separate depth texture.

## How it works

1. Requires a separate 128×64 blurred scene texture.
2. Emits a full-screen translucent quad placed at `inv_z = 1 / focal_far_m` with
   `PVR_DEPTHCMP_GREATER` and `PVR_DEPTHWRITE_DISABLE`.
3. PowerVR2's hardware Z-test automatically leaves foreground subjects sharp while blending
   the blurred RTT onto distant background tiles.
4. For binoculars/sniper scopes, `hacc_dof_scope_alpha()` smoothly fades blur from `0` inside
   `scope_inner_r` to `blur_alpha` outside `scope_outer_r`.

## Recommended settings

- `focal_far_m = 14.0f` (cutscenes), `25.0f` (open vistas).
- `blur_alpha = 0.65f`.
- `scope_inner_r = 0.42f`, `scope_outer_r = 0.92f`.

## Budget

| Resource | Cost |
|---|---|
| VRAM | 16 KB for the blur texture |
| Fill-rate (640×480) | ~2.0–3.5 ms on out-of-focus tiles |
| CPU readback | 0 bytes |
