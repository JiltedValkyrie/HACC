# Material Blend & 3-Tier Distance LOD

This page documents HACC's hybrid material-blending headers and the recommended 3-tier distance LOD strategy for Dreamcast PowerVR2 scenes: dynamic masked `PAL8BPP` palette shading, single-pass fused diffuse+environment shading, and distance-based layer shedding.

Traditional multi-pass PBR draws every mesh 3+ times (albedo, bump, environment/specular), multiplying both SH-4 vertex transform cost and PowerVR2 fillrate. By combining dynamic `PAL8BPP` palette updates, single-transform vertex reuse, and distance LOD, complex skinned characters run at **59.9 FPS** on retail Dreamcast hardware at **2.2x–2.7x** lower CPU cost and **19%–38%** lower GPU cost than 3-pass PBR.

## Headers

None of these are included automatically by `include/hacc/hacc.h`; include the ones you need:

| Header | Purpose |
| --- | --- |
| [`include/hacc/hybrid/material_lod.h`](../include/hacc/hybrid/material_lod.h) | 3-tier distance LOD selector (`HACC_MAT_TIER_PALETTE_BUMP`, `HACC_MAT_TIER_PALETTE_FLAT`, `HACC_MAT_TIER_FLAT_OPAQUE`) plus per-slot `HACC_MAT_TIER_FUSED` lock for mirrors/visors |
| [`include/hacc/hybrid/palette_blend.h`](../include/hacc/hybrid/palette_blend.h) | Pre-baked 256-entry `hacc_pal_lut_t`, masked per-entry metallic/specular `mask[256]`, `PAL8BPP` header compiler, and fast per-frame bank updater |
| [`include/hacc/hybrid/fused_blend.h`](../include/hacc/hybrid/fused_blend.h) | Single-pass SH4ZAM/Kosmaths fused diffuse + environment reflection shading (`hacc_fused_shade_vtx`) for mirror/chrome slots |

## Recommended 3-Tier Distance LOD

Select the shading tier per object (and per material slot) with `hacc_mat_lod_select_slot()` and `hacc_mat_lod_use_bump()`:

| Distance Band | Tier Enum | Passes | What Runs |
| --- | --- | :---: | --- |
| **Close** (`dist < near_end_m`) | `HACC_MAT_TIER_PALETTE_BUMP` | 2 (1 OP + 1 TR bump) | Masked `PAL8BPP` S3 dynamic palette + hardware `MUL2_R0` bump |
| **Medium** (`near_end_m <= dist < mid_end_m`) | `HACC_MAT_TIER_PALETTE_FLAT` | 1 (OP only) | Masked `PAL8BPP` S3 dynamic palette, bump OFF |
| **Far+** (`dist >= mid_end_m`) | `HACC_MAT_TIER_FLAT_OPAQUE` | 1 (OP only) | All extra layers OFF — flat grey-shaded opaque base only |
| **Locked Mirror / Visor Slot** (Close & Medium) | `HACC_MAT_TIER_FUSED` | 2–3 | Single-pass fused diffuse + full-RGB environment map (keeps visors/chrome crisp; drops to `FLAT_OPAQUE` at Far+) |

### Why `PALETTE_FLAT` beats `FUSED` for Medium Distance

Measured on a retail Dreamcast (Master Chief LOD0: 2,719 vertices, 3,086 triangles, 5,098 strip vertices/pass, Visor slot locked to Fused + Bump + EnvMap):

| Mode | Bump | CPU (us) | GPU (us) | FPS | Speedup vs Regular |
| --- | :---: | :---: | :---: | :---: | :---: |
| Regular (3-pass PBR) | ON | 12,402 | 6,098 | 52.5 | 1.0x |
| Fused (2-pass diffuse+env + bump) | ON | 11,253 | 4,959 | 59.9 | 1.1x |
| Palette Flat (Base) | OFF | 6,245 | 3,752 | 59.9 | 2.0x |
| **Palette Flat (S3 Fast)** | **OFF** | **4,555** | **3,766** | **59.9** | **2.7x** |
| Palette Bump (Base) | ON | 7,724 | 4,885 | 59.9 | 1.6x |
| **Palette Bump (S3 Fast)** | **ON** | **5,680** | **4,926** | **59.9** | **2.2x** |

`Palette Flat S3` is **2.5x faster on CPU** (`4.56 ms` vs `11.25 ms`) and **24% faster on GPU** (`3.77 ms` vs `4.96 ms`) than Fused, making it the recommended Medium-range tier while reserving `HACC_MAT_TIER_FUSED` for small reflective material slots (visors, chrome, glass).

## Masked Palette Shading (`mask[256]`)

When a mesh combines metallic painted plates with matte black or rubber surfaces in one `PAL8BPP` texture, never add environment sheen uniformly across all 256 palette entries — it washes dark/matte regions out.

Bake a per-entry `uint8_t mask[256]` (for example from a color-change / specular mask texture clamped to `0..1`):
- `mask[i] == 0`: **zero** environment sheen added (undersuit/rubber stays deep charcoal-black).
- `mask[i] == 255`: full metallic environment sheen using `hacc_pal_env_cfg_t`.

Build the 32-byte aligned `hacc_pal_lut_t` once at load time with `hacc_pal_lut_build()`, then update the active PVR palette bank each frame with `hacc_pal_shade_bank()`.

## S3 Fast-Path Checklist (Single-Transform Reuse)

To achieve the S3 timings above without changing visual output:

1. **Transform unique vertices once per frame** (`ksma_meshr_send_ram` on the fast path or `ksma_project_vertices` once on the clipped path) and reuse those projected `(x, y, z, u, v)` records for both the OP base pass and the TR bump/env passes via `ksma_sqsend_vtx_oargb`.
2. **Use `SH4-023` cache phase separation**: offset source vertex/normal buffers and destination projected buffers by `8 KiB mod 16 KiB` (`_Alignas(32)`) and prefetch 4 records ahead with `SHZ_PREFETCH`.
3. **Transform lights into object space once per frame** (`R^T`) and batch diffuse lighting with `ksma_light2_pass` over L1-resident 64-vertex runs.
4. **Update only active palette banks** via pre-baked `hacc_pal_lut_t` (`hacc_pal_shade_bank`).
