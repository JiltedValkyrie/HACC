# Twin Sun Late Evening Sand Planet Bloom

Recommended hardware settings and pipeline guide for achieving a **Twin Sun Late Evening Sand Planet Bloom** scene at native `640 x 480` on retail Sega Dreamcast (`Holly 2.42`) at locked `29.9 FPS`.

## Hardware Captures (`640 x 480`, `Holly 2.42`)

| Raw Scene (Bloom + Film Grain Off) | Twin Sun Late Evening Bloom + Mist + Film Grain (`29.9 FPS`) |
| :---: | :---: |
| ![Twin Sun Sand Planet Raw](../docs/media/twin-sun-sand-planet-raw.png) | ![Twin Sun Late Evening Sand Planet Bloom](../docs/media/twin-sun-sand-planet-bloom.png) |

## Model Credit & Asset Policy

- **3D Models & PBR Textures:** Homestead dome, moisture vaporators, and desert source artwork featured in these captures by **[rajafauzan on CGTrader](https://www.cgtrader.com/designers/rajafauzan)**.
- **No Redistribution:** No third-party 3D models, textures, or baked headers are distributed in this repository (`third_party/` is gitignored).
- **Build-Time Conversion:** Place your own pack under `third_party/assets/3d/tatooine/` and run `make tatooine`, which invokes `tools/bake_tatooine.py` to generate build-time RGB565 twiddled textures and `ksma_meshr_lit` triangle-strip streams.

## Pipeline Architecture (6 PVR Passes + Parallel SH-4)

The effect runs `examples/tatooine_bloom_640/main.c` + `include/hacc/effects/post/bloom_wide.h` using five compact tilecut RTT passes to gather wide multi-octave bloom and one native `640 x 480` final pass:

| Pass | Resolution (`Tex Stride`) | Role | Measured `Holly 2.42` GPU |
| --- | --- | --- | --- |
| `Pass 0` | `96 x 64` (`128 x 64`) | Sky source + horizon flare + soft suns + dome silhouette occluder + threshold extract (`hacc_bloom_wide_extract`) | `813 us` |
| `Pass 1` | `48 x 32` (`64 x 32`) | Octave 1: 5-tap symmetric circular Gaussian (`hacc_bloom_wide_blur1`) | `248 us` |
| `Pass 2` | `24 x 16` (`32 x 32`) | Octave 2: 5-tap symmetric circular Gaussian (`hacc_bloom_wide_blur2`) | `92 us` |
| `Pass 3` | `12 x 8` (`32 x 32`) | Octave 3: 5-tap symmetric wide Gaussian (`hacc_bloom_wide_blur3`) | `50 us` |
| `Pass 4` | `48 x 32` (`64 x 32`) | Merge all 3 Gaussian octaves into single `48 x 32` bloom sheet (`hacc_bloom_wide_combine`) | `130 us` |
| `Pass 5` | `640 x 480` | Full 3D scene + 2 mist banks + blowing sand + bloom composite + torch hotspots + crisp sun discs + film grain + HUD | `22,292 us` (`HUD_GPU_DISCOUNT = 472 us`) |

## Recommended Settings

### 1. Multi-Octave HACC Bloom (`include/hacc/effects/post/bloom_wide.h`)

- **Tileable active UV bounds (`hacc_bloom_wide_init`):** `umax = w / tw`, `vmax = h / th`, tap spacing `du = 0.75f / tw`, `dv = 0.75f / th`.
- **Symmetric 5-tap blur (`hacc_bloom_wide_blur1` .. `_blur3`):**
  - Center weight: `w_center = 0x44444242u` (`(0..umax, 0..vmax)`)
  - Four symmetric corners: `w_corner = 0x2f2f2d2du` at `(-du,-dv)..(umax-du,vmax-dv)`, `(+du,-dv)..(umax+du,vmax-dv)`, `(-du,+dv)..(umax-du,vmax+dv)`, `(+du,+dv)..(umax+du,vmax+dv)`
- **Bloom extract (`hacc_bloom_wide_extract`):** `thr = 0xffa49492u`, `gain = 0u`, `z = 10.0f`.
- **Pass 0 horizon saddle flare & soft suns:**
  - Localized horizon saddle flare: `center = (365, 330)`, `radius = (150, 52)`, core `0xfff8e0d4u`, edge `0x00ffc8b4u`
  - Upper primary sun (soft bloom feeder): `center = (332, 146)`, `radius = 42`, `0xffffffffu -> 0xfffff2e4u -> 0x00ffd8c8u`
  - Lower secondary sun (soft bloom feeder): `center = (434, 236)`, `radius = 31`, `0xffffece0u -> 0xffffd6c4u -> 0x00f8bca8u`
  - Silhouette occluder mask (`hdr_occ_lit`): warm dark shadow factor `(0.05, 0.03, 0.02)` prevents dome backlighting from leaking halo behind solid geometry.
- **3-octave merge (`hacc_bloom_wide_combine`):** `c_mid = 0x7264605au`, `c_lo = 0x947c7670u`, `c_ultra = 0xb8948a82u`.
- **Pass 5 additive bloom composite (`hacc_bloom_wide_composite`):** `z = 40.0f`, `col_top = 0xffffede6u`, `col_bot = 0xffffdfd6u`.

### 2. Additive Hotspots, Crisp Sun Discs & Horizon Wisps (`Pass 5`)

Over-the-bloom highlights keep crisp late-evening sun limbs visible despite heavy horizon glow:

- **Targeted additive hotspots (`sh4der_torch_boost_mesh_core`, mode `hdr_torch[1]`):**
  - Upper sun corona boost (`z = 45.0f`): `(332, 146)`, extent `165 x 140`, `core = 0.40, r = 0.80, g = 0.68, b = 0.30`
  - Horizon saddle boost (`z = 46.0f`): `(380, 326)`, extent `210 x 92`, `core = 0.52, r = 0.86, g = 0.72, b = 0.28`
- **Crisp limb-trimmed sun discs (`z = 47.0f`, `40` segments):**
  - Upper sun (`r = 43`, `r0_frac = 0.94`, `r1_frac = 1.03`): `0xffffffffu -> 0xfffffce8u -> 0x00ffead0u`
  - Lower sun (`r = 32`, `r0_frac = 0.94`, `r1_frac = 1.03`): `0xfffff4e2u -> 0xffffe4c8u -> 0x00ffcab4u`
- **Lower sun cloud wisps (`z = 47.5f`):** 3 soft translucent ovals drifting gently (`sway = 4.0f * sin(0.25f * t)`).

### 3. Late-Evening Sky Gradient & Hardware Linear Fog

- **Pass 5 sky band stops (`y = 0, 195, 356, 480`):** `0xffd2849au -> 0xfff0bcc8u -> 0xfffeece8u -> 0xff1e100cu`
- **Pass 0 bloom-source sky stops:** `0xff241418u -> 0xff52343cu -> 0xffa88682u -> 0xff000000u`
- **PVR hardware fog table:** `pvr_fog_table_color(1.0f, 0.98f, 0.84f, 0.84f)` and `pvr_fog_table_linear(10.5f, 58.0f)`

### 4. Two-Light Hero Shading (Backlit Key + Opposite Top-Down Float Fill)

Evaluating two directional lights keeps the dramatic backlit twin-sun silhouette while revealing front/top surface relief:

- **World light directions:**
  - Key sun (backlit behind horizon): `(0.34f, 0.48f, 0.81f)`
  - Opposite top-down float fill: `(-0.26f, 0.84f, -0.47f)`
- **Per-material weights (`shz_vec3_dot2`):**
  - Homestead stucco (`dome_stucco`): `kd_sun = 0.84`, `kd_fill = 0.38`, `amb = 0.14`, tint `(1.00, 0.78, 0.68)`
  - Homestead metalwork (`dome_metal`): `kd_sun = 0.68`, `kd_fill = 0.34`, `amb = 0.16`, tint `(0.92, 0.74, 0.68)`
  - Foreground moisture vaporator (`vaporator`): `kd_sun = 0.62`, `kd_fill = 0.34`, `amb = 0.16`, tint `(0.92, 0.74, 0.68)`

### 5. Dual-Bank Volumetric Desert Haze (`sh4der_mist`) & Blowing Sand

Both banks share one `64 x 64` `ARGB4444` noise texture (`8 KB` VRAM, `seed = 7`, `PVR_FILTER_BILINEAR`):

| Parameter | Distant Horizon Dust Bank | Near-Camera Ground Haze Bank |
| --- | --- | --- |
| `z` / `depth` | `12.2` / `32.0` | `2.2` / `8.8` |
| `half_width` / `tile` | `26.0` / `10.0` | `9.5` / `6.5` |
| `base_y` .. `top_y` (`feather`) | `-0.18` .. `2.40` (`2.00`) | `-0.50` .. `0.62` (`0.58`) |
| `slices` / `opacity` | `4` / `0.38` | `3` / `0.40` |
| `near_fade` | `4.2` | `0.9` |
| `drift` / `seethe` (`seed`) | `0.03` / `0.04` (`11`) | `0.055` / `0.03` (`29`) |
| Vertex RGB tint | `(0.99, 0.83, 0.77)` | `(0.95, 0.74, 0.66)` |

- **Blowing sand particles:** `28` translucent soft streaks across depth `2.6 .. 21.1`, `0x00e0b694u`, alpha `0x12 .. 0x26`.

### 6. 35mm Film Grain (`sh4der_lens`), Spinners & Handheld Wind Camera

- **Film grain:** `sh4der_lens_grain_make(&film_grain, 64, 1, SH4DER_LENS_GRAIN_SEED, SH4DER_LENS_GRAIN_MONO)` (`8 KB` VRAM), `SH4DER_LENS_MOVE_JUMP`, drawn at `z = 100.0f` (`amp = 0.08f`, `neutral = 0`) beneath the telemetry HUD (`z = 200.0f`).
- **Shoulder-mounted wind camera shake (`compute_handheld_shake`):** 3 inharmonic sine waves (`yaw_px` `±0.41 px` scaled `0.012` m, `pitch_px` `±0.26 px` scaled `0.008` m).
- **Animated anemometers:** `4` rotating wind spinners driven by hierarchical SH4ZAM `XMTRX` chains (`shz_xmtrx_translate(spin_px, spin_py, spin_pz)` + `shz_xmtrx_rotate_y(spin_angle)`).

### 7. Parallel SH-4 + PVR2 Overlap (`29.9 FPS` Lock)

- Kick `Pass 5` with `sh4der_pvrx_scene_finish()`.
- Immediately run `prepare_hero_frame(&next_full)` (`16,223` hero vertices into ~`507 KB` 32B-aligned RAM buffers via `SHZ_PREFETCH` + `shz_dcache_alloc_line`) **while Holly renders `Pass 5`**.
- Call `sh4der_pvrx_wait_idle()` after `prepare_hero_frame` returns; on next frame, stream pre-lit records into TA FIFO with `shz_sq_memcpy32_1`.
- Console result (`30,018 ms`, `900` frames): `6.75 ms` serial CPU, `10.52 ms` overlapped SH-4 (`100%` hidden behind `23.74 ms` GPU), `3.6 / 16 MB` RAM, `7.6 / 8 MB` VRAM, `ta_errs = 0 0 0 0 0 0`.

## Pitfalls & Guardrails

1. **Zero cumulative UV drift on gaussian blur:** Always use pure symmetric offsets (`umax = w / tw`, `du = 0.75f / tw`, `[-du .. umax-du]` paired with `[+du .. umax+du]`); subtracting half-texels on `umax` shifts multi-octave halos diagonally off the sun discs.
2. **Respect `KSMA_MESHR_EOL_BIT` mask semantics:** `KSMA_MESHR_EOL_BIT` is a bitmask (`1u`), not a shift count, and words must be read as `uint32_t` before masking `(p[3] & KSMA_MESHR_EOL_BIT) << KSMA_MESHR_EOL_SHIFT`. Treating `p[3]` as `float` or right-shifting strips EOL flags and tears geometry across objects.
3. **Preserve thin multi-part geometry during decimation:** Simplify thin detached spinner blades per connected component (`decimate_part_per_component`) with `preserve_border=True`; global decimation collapses whole paddles.
4. **Stay inside the `33.33 ms` 30 Hz fill envelope:** Use `neutral = 0` (1 fullscreen layer instead of 2, saving `~3.5 ms` GPU) and keep total mist slices `<= 7` across both depth banks at `640 x 480`.
5. **Preserve HUD sort order:** Keep film grain `z = 100.0f` strictly below `hacc_hud_draw` at `z = 200.0f`.
