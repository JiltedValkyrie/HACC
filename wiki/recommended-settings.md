# Recommended Settings & Hardware Guardrails

All recommendations below are grounded in retail `Holly 2.42` console runs (`probes/01_alu_proof` through `probes/04_alu_extended` and the 60 FPS demos).

## 1. RTT Resolution & Budget Targets (`60 Hz` Lock)

| Pass Type | Proven Resolution | Typical GPU Cost (`Holly 2.42`) | Notes |
| --- | --- | --- | --- |
| Procedural noise / volumetric clouds | `96 x 64` (bilinear upscale) | `~1.56 ms` | Smooth multi-octave clouds look clean filtered into scene (`Pass 0`) |
| 3D scene + post-process shader (complex multi-pass) | `192 x 144` (`Pass 1 + Pass 2`) | `~1.66 ms` + `~5.90 ms` | Leaves margin under `16.67 ms` with `640 x 480` present (`~6.17 ms`) |
| Single post-process shader (Edge / Comic Ink / Thermal) | `224 x 168` RTT | `~9.87 – 12.24 ms` total | Full 60 FPS (`60.0 – 60.1 FPS`) including `640 x 480` present |

## 2. Parallel SH-4 + PVR2 Overlap Pattern

Never call `sh4der_pvrx_wait_idle()` right after kicking the final `640 x 480` display pass:

1. Wait on `sh4der_pvrx_wait_idle()` before ending each earlier `sh4der_tilecut` RTT pass (`Pass 0..2`).
2. Kick the final un-cut `640 x 480` present pass (`Pass 3`).
3. Immediately run next frame's SH-4 kinematics, physics, and 3D projection into a double-buffered RAM array while Holly rasterizes `Pass 3`.
4. Call `sh4der_pvrx_wait_idle()` at the start of frame `N + 1`.

On `anime_fight_60fps`, this hides `1.57 ms` of SH-4 work 100% inside the `6.17 ms` GPU present pass, with `4.63 ms` GPU idle margin remaining.

## 3. Dense 3D Scene Pairing (`kosmaths`)

HACC pixel shaders spend only `0.03 – 0.05 ms` on the SH-4 (2 to 10 fullscreen quads per pass). Once the 3D scene feeding HACC scales from hundreds of triangles to full game environments:
- Use [`kosmaths`](setup.md#2-dreamcast-toolchain--opt-in-pinned-dependencies) `ksma_mesh_ram.h` / `ksma_mesh_ram_lit.h` / `ksma_mesh.h` (`KSMA_MESH_STRIPS`) for XMTRX + FSRRA straight-to-TA streaming.
- Use `ksma_planes6_cull_batch` before matrix setup, and `ksma_skin.h` / `ksma_seam_pair.h` for skinned characters.

## 4. Mandatory Silicon Errata & Driver Rules

| Rule | Exact Setting | Reason |
| --- | --- | --- |
| **PVR-021 (RTT holdback)** | Allocate/render RTT `H + 2` scanlines tall | Prevents last-32-byte RTT holdback corruption when sampling bottom edges |
| **PVR-227 (`opb_overflow_count`)** | `opb_overflow_count = 3` in `pvr_init_params_t` | Prevents TA OPB tile overflow dropouts |
| **Non-twiddled `BUMP` filter** | Enforce `PVR_FILTER_NONE` on `PVR_TXRFMT_BUMP \| NONTWIDDLED` | Bilinear filter on non-twiddled bump hangs `Holly 2.42` |
| **Bump `DECAL` base color** | Submit black base vertex (`0xff000000`) under `PVR_TXRENV_DECAL` | White base collapses `1*I + 1*(1-I)` to flat `255` instead of `cos(R - Q)` |
| **32-bit `ARGB8888` FB readback** | Call `vid_set_mode(DM_640x480, PM_RGB0888)` before `pvr_init()` | Without `PM_RGB0888`, 16-bit FB aliases `pvr_mem_malloc()` VRAM and corrupts textures |
| **32-bit vs 64-bit VRAM** | Never aim 32-bit linear `PVR_RENDER_ADDR` at 64-bit interleaved `pvr_mem_malloc()` | Hardware tile stride / swizzle mismatch |
| **Direct `YUV422` chroma encoding** | Pack `offset-128` `UYVY` bytes (`u_s + 128`, `v_s + 128`) | Direct `PVR_TXRFMT_YUV422` expects offset-binary chroma in `0..255` mapped to `-128..+127` |
| **Mipmap `1x1` offset (twiddled RGB565)** | Include `3`-texel (`6`-byte) hardware pad before level `0` (`1x1`) | Matches Holly twiddled mipmap stride layout cleanly |
| **SQ / `oargb` packets** | 32-byte aligned `ksma_sqsend_rec_t` with `cxt.gen.specular = true` | Avoids `pvr_prim` cache thrashing and delivers single-layer FMA |

## 5. Preset: Twin Sun Late Evening Sand Planet Bloom (`640 x 480` @ `30 FPS`)

Recommended cinema preset verified on `Holly 2.42` (`examples/tatooine_bloom_640/main.c` + `include/hacc/effects/post/bloom_wide.h`, `29.9 FPS`, `23.74 ms` GPU, `6.75 ms` serial CPU, `10.52 ms` overlapped SH-4):

| Stage | Recommended Setting |
| --- | --- |
| **Multi-octave HACC Bloom** | `96 x 64` extract (`thr = 0xffa49492u`), 3 symmetric 5-tap Gaussian octaves (`48x32 -> 24x16 -> 12x8`, `w_center = 0x44444242u`, `w_corner = 0x2f2f2d2du`, `du = 0.75/tw`), merge (`0x7264605au / 0x947c7670u / 0xb8948a82u`), composite at `z = 40.0f` |
| **Hotspots & Sun Limbs** | 2x `sh4der_torch_boost_mesh_core` (`z = 45..46`), crisp discs (`r0 = 0.94, r1 = 1.03`, `z = 47.0f`), drifted horizon wisps (`z = 47.5f`) |
| **2-Light Hero Fill** | Backlit key `(0.34, 0.48, 0.81)` + opposite top-down fill `(-0.26, 0.84, -0.47)` via `shz_vec3_dot2`, overlapped with `Pass 5` using `shz_dcache_alloc_line` + `shz_sq_memcpy32_1` |
| **Dual Volumetric Haze** | Horizon bank (`4` slices, `z = 12.2`, `opacity = 0.38`) + near-camera ground bank (`3` slices, `z = 2.2`, `top_y = 0.62`, `opacity = 0.40`) sharing `8 KB` `ARGB4444` noise |
| **35mm Film Grain** | `sh4der_lens_grain_make` (`64 x 64`, `8 KB`), `SH4DER_LENS_MOVE_JUMP`, drawn once with `amp = 0.08`, `neutral = 0` at `z = 100.0f` (under HUD `z = 200.0f`) |

Full parameter tables, hardware breakdown, and pitfalls: [Twin Sun Late Evening Sand Planet Bloom](twin-sun-bloom-guide.md).
