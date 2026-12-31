# PAL8 Material Blending and Mip-Band LOD on Dreamcast SH-4

Status: Finalised and signed off with real Sega Dreamcast hardware captures (Base 11). This document is **project-agnostic** and defines the standard HACC character material-blending and mip-band LOD specification. *Halo 2*'s Master Chief model is used solely as the reference benchmark case study.

---

## 1. WHAT

HACC replaces multi-pass PBR texture stacking on the Dreamcast PowerVR2 with **single-pass PAL8 PBR material blending** and **per-material mip-band LOD switching**.

Instead of submitting a mesh three separate times (opaque albedo, bump map, environment map) and tripling vertex transforms and tile-list pressure, a material's static layers are quantised offline into a single 8-bit paletted (`PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_TWIDDLED`) texture accompanied by a 256-entry attribute codebook:

- `rgb[256]`: base albedo entry colour (multiplied offline by any detail or tint layer).
- `normal[256]`: tangent-space unit normal `(nx, ny, nz)` packed as signed `int8_t`.
- `mask[256]`: metallic/sheen mask (`0` = matte or organic, `> 0` = metallic bevel or armour).

At runtime, the SH-4 shades only the 256-entry palette bank once per frame (or whenever light or tuning parameters change beyond a small dirty threshold) and uploads it to PowerVR2 hardware palette RAM. All primary geometry is then submitted in **one opaque pass** (`5,202–5,370` vertices in the reference benchmark, versus `15,066` vertices for the three-pass baseline).

### Shading Tiers

| Tier | Primary Pass | Per-Vertex Cost | Glossy/Visor Slot (`MIP0–1`) | Glossy/Visor Slot (`MIP2–3+`) |
| --- | --- | --- | --- | --- |
| **`PAL 1P BUMP`** | 1-pass PAL8, per-vertex 3D `(nx,ny,nz)·L` bump + Fresnel rim + masked env | Highest CPU of the PAL8 family; sharpest close-up surface detail | Fused Opaque + Env + HW Bump | Opaque + Env only |
| **`PAL TURBO VTX`** | 1-pass PAL8, bone-local view vector + 64-entry Fresnel rim LUT + fused single-pass SQ | Fast; per-vertex `oargb` rim strictly gated by `HACC_PAL_VTX_MATTE` (`mask == 0` -> `0`) | Fused Opaque + Env + HW Bump | Opaque + Env only |
| **`PAL TURBO LUT`** | 1-pass PAL8, bone-local transform + single-pass SQ, `oargb = 0` (no rim light) | Very fast; zero per-vertex rim arithmetic | Fused Opaque + Env + HW Bump | Opaque + Env only |
| **`XFAR 1P`** | 1-pass opaque base albedo, bone-local transform, zero metallic/rim/bump | Lowest CPU and GPU cost | N/A | Opaque + Env only |

---

## 2. MIP LOD

Material tier transitions occur at **projected texture mip-band boundaries**, computed from the actor's projected screen diameter using SH4ZAM's fast reciprocal (`shz_invf`):

```text
screen_px = (2.0f * world_radius) * focal_px * shz_invf(depth)
```

Using projected diameter (`2.0 * world_radius`) instead of half-height keeps selection both **FOV/zoom-aware** and **actor-size-aware**: larger characters remain detailed farther away than smaller characters, and zoomed cameras automatically promote actors to higher tiers.

### Mip-Band Mapping

| Mip Band | Projected Diameter (`screen_px`) | Typical Distance |
| --- | --- | --- |
| **`MIP0`** | `>= 256 px` | Close-up / hero inspection / cutscenes |
| **`MIP1`** | `128 .. 255 px` | Indoor / near-combat |
| **`MIP2`** | `64 .. 127 px` | Mid-room / distant skirmish |
| **`MIP3+`** | `< 64 px` | Far background / crowd |

---

## 3. WHY

### Real Dreamcast Hardware Captures (Base 11 Reference)

All four captures below were taken directly on **real Sega Dreamcast hardware** with the Master Chief reference mesh (constant geometry, no mesh LOD swapping applied yet):

| Mip Band | Tier | Vertices | CPU (`us`) | GPU (`us`) | FPS | Real Hardware Capture |
| --- | --- | ---: | ---: | ---: | ---: | --- |
| **`MIP0 NEAR`** | `PAL` (`PAL 1P BUMP`) | `5,202` | `7,302` | `609` | `60.0` | ![MIP0 NEAR PAL](../media/chief_hw_mip0_pal.jpg) |
| **`MIP1 NEAR`** | `TURBO VTX` (`PAL TURBO VTX`) | `5,370` | `3,722` | `614` | `60.0` | ![MIP1 NEAR TURBO VTX](../media/chief_hw_mip1_turbo_vtx.jpg) |
| **`MIP2 FAR`** | `TURBO LUT` (`PAL TURBO LUT`) | `5,280` | `2,358` | `273` | `60.0` | ![MIP2 FAR TURBO LUT](../media/chief_hw_mip2_turbo_lut.jpg) |
| **`MIP3+ XFAR`** | `XFAR 1P` | `5,280` | `1,979` | `188` | `60.0` | ![MIP3+ XFAR 1P](../media/chief_hw_mip3_xfar.jpg) |

For comparison against the unblended three-pass baseline measured on the same Dreamcast hardware (Build 06):

- **`Old multipass` (3-pass PBR):** `15,066` vertices, **`22,986 us` CPU**, **`3,736 us` GPU**, **`32.4 FPS`**.
- Moving from `Old multipass` to `XFAR 1P` reduces CPU time by **11.6x** (`22,986 -> 1,979 us`) and GPU time by **19.9x** (`3,736 -> 188 us`). Even at full close-up quality (`PAL 1P BUMP`), CPU drops **3.1x** (`22,986 -> 7,302 us`) and GPU drops **6.1x** (`3,736 -> 609 us`) at a locked **60.0 FPS**.

> **Note on Geometry LODs:** Pairing mip-band material LOD with actual geometry LOD swaps at the same MIP stages multiplies both SH-4 vertex-transform and PVR2 tile-list savings even further. Even with constant geometry (`5,202–5,370` vertices), the real hardware evidence above is clear.

### Why This Pipeline Fits PowerVR2 + SH-4

1. **Eliminates SH-4 store-queue saturation:** Traditional 3-pass PBR triples both vertex transforms and store-queue (`ksma_sqsend`) writes (`15,066` vs `5,202–5,370` vertices).
2. **Protects PVR2 tile-list and vertex-buffer budgets:** Dropping the visor's translucent hardware bump pass from `MIP2` onward (retaining only opaque + environment reflection) removes overlapping translucent layers where micro-bump detail is sub-pixel.
3. **Masks LOD transitions at mip boundaries:** Stepping down shader complexity at the same thresholds as texture mipmaps hides visual pop, especially when `PAL TURBO VTX` drops rim lighting at `MIP1` in gameplay while keeping it active in cutscenes.
4. **Removes mirrored UV-seam reflection cliffs:** Coincident vertices along mirrored UV seams (such as the centreline of a character visor) split their normals when recomputed by vertex index alone (`dot = 0.930`, a 21.6-degree normal crease producing a 43-degree reflection cliff). Welding accumulated face normals across coincident 3D positions (`1e-4` tolerance) per material slot restores `min_dot = 1.000000`.

---

## 4. RECOMMENDED SETTINGS

### Standard Three-Preset Character LOD Matrix

| Mip Band | `Performance` | `Balanced` (Default) | `Fidelity` | Visor / Glossy Slot Rule |
| --- | --- | --- | --- | --- |
| **`MIP0`** (`>= 256 px`) | `PAL TURBO LUT` | `PAL TURBO VTX` | Hero: `PAL 1P BUMP`<br>Non-Hero: `PAL TURBO VTX` | Fused Opaque + Env + HW Bump |
| **`MIP1`** (`128..255 px`) | `PAL TURBO LUT` | Gameplay: `PAL TURBO LUT`<br>Cutscene: `PAL TURBO VTX` | `PAL TURBO VTX` | Fused Opaque + Env + HW Bump |
| **`MIP2`** (`64..127 px`) | `PAL TURBO LUT` | `PAL TURBO LUT` | `PAL TURBO LUT` | Opaque + Env only |
| **`MIP3+`** (`< 64 px`) | `XFAR 1P` | `XFAR 1P` | `XFAR 1P` | Opaque + Env only |

### Locked Base Character Material Defaults

| Parameter | Default Value | Notes |
| --- | --- | --- |
| `METALLIC` | `0.35` | Metallic surface gain |
| `RIM LIGHT` | `0.10` | Fresnel silhouette rim strength (gated to metallic parts) |
| `BUMP` | `0.25` | Tangent-space bump normal strength |
| `AMBIENT` | `0.10` | Metallic ambient floor (matte/organic parts keep standard diffuse) |
| `VISOR GOLD` | `1.00` | Fused glossy/visor environment gain |
| `RIM RGB` | `(55, 180, 120)` | Subtle cool-green metallic bevel rim |

### Correctness Rules

- **Per-part metallic gating:** Evaluate metallic status per material part (never per actor slot) so metallic armour cannot leak rim or dark metallic shading onto matte or organic surfaces.
- **Per-vertex mask gating:** Mark `mask == 0` vertices with `HACC_PAL_VTX_MATTE` so matte undersuits and gloves emit `oargb = 0` under `PAL TURBO VTX`.
- **Visor retention on `XFAR 1P`:** Keep reflective visor geometry rendered on `MIP3+` (`XFAR 1P`) using opaque + environment reflection only (no hardware bump TR pass from `MIP2` onward).
- **Position-welded smooth normals:** Weld accumulated face normals across coincident 3D positions within `1e-4` per material slot in offline mesh bakers (`visor_seam_min_dot >= 0.9999`).

---

## 5. SETUP

### 1. HACC Headers (`include/hacc/hybrid/`)

- **`palette_blend.h`**:
  - Build the 64-entry rim LUT once per frame (or on tuning change) with `hacc_pal_rim_lut_build(&lut, &tune)`.
  - Shade the 256-entry palette bank with `hacc_pal_shade_entries_split()` / `hacc_pal_shade_bank_split()` so matte/organic entries (`mask == 0`) preserve readable diffuse while metallic entries apply tuned parameters.
  - Compile the turbo polygon header with `hacc_pal_hdr_compile_turbo()` (`PVR_SPECULAR_ENABLE`).
  - Submit geometry via `hacc_pal_turbo_lut_send()` (`oargb = 0`) or `hacc_pal_turbo_vtx_send_strip()` / `hacc_pal_turbo_vtx_send_indexed()` (per-vertex `oargb` rim).
- **`material_lod.h`**:
  - Compute projected screen diameter with `hacc_mip_screen_px(world_radius, focal_px, depth)`.
  - Resolve the active tier with `hacc_char_lod_eval_ctx(preset, world_radius, focal_px, depth, is_hero, is_cutscene)` (or `hacc_char_lod_eval(...)` for gameplay).
  - Query extra visor/detail layer eligibility with `hacc_mip_visor_bump_enabled(band)` (returns `true` for `MIP0–1`, `false` for `MIP2+`).

### 2. Engine / Designer Integration

- Mark reflective glass/visor material slots as **Fused** so the compiler preserves per-vertex environment reflection on `MIP0–1` and drops only the hardware bump TR pass from `MIP2` onward.
- Expose the eight base character tuning defaults (`metallic`, `rim_light`, `bump`, `ambient`, `visor_gold`, `rim_r`, `rim_g`, `rim_b`) on your project's video-tuning configuration asset.

### 3. Hardware Alignment and Submission Rules

- Align all store-queue vertex buffers, palette banks, and `hacc_pal_rim_lut_t` instances to **32 bytes** (`__attribute__((aligned(32)))`).
- Submit geometry strictly through `ksma_sqsend` / `hacc_pal_turbo_*_send` store-queue paths (never `pvr_prim`, `pvr_dr_target`, `memcpy`, `memmove`, or `memset`).
- Upload textures through KallistiOS `pvr_txr_load` and never run DMA channel 2 during disc reads or streamed audio.
