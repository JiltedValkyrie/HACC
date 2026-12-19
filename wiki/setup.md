# Setup

**What you learn:** how to build host tests, fetch pinned Dreamcast demo dependencies, integrate HACC as a whole repository, and run probes/demos cleanly on retail hardware.

## 1. Host Reference Tests (Zero Dependencies)

No Dreamcast SDK or external library is required to compile and run the HACC-ASM and Holly reference unit tests on a PC (`gcc` or `clang`):

```sh
make test-host
```

This builds and executes `tests/test_hacc_asm.c` (`test_hacc_asm: ALL 11 SUITES PASS`, `0` warnings).

## 2. Dreamcast Toolchain & Opt-In Pinned Dependencies

Building the Dreamcast demos and hardware probes requires [KallistiOS](https://github.com/KallistiOS/KallistiOS) with `environ.sh` sourced in your shell.

HACC ships [`tools/fetch_deps.sh`](../tools/fetch_deps.sh) so contributors and users who only inspect headers or run `make test-host` do not have to clone extra submodules. To fetch the exact verified upstream dependency pins into `third_party/` (gitignored) and compile `libsh4zam.a` and `libsh4der_core.a`:

```sh
make deps
make
```

`tools/fetch_deps.sh` fetches SH4DER-PVR at a pinned commit, then fetches KOSMOS Maths and SH4ZAM at the commits SH4DER-PVR itself pins as submodules, so the three always match:

| Dependency | Repository | Pinned Commit | License Note |
| --- | --- | --- | --- |
| `SH4DER-PVR` | `JiltedValkyrie/SH4DER-PVR` | `a2059d3` | **NOT MIT** (`SH4DER-PVR/LICENSE`) |
| `kosmaths` | `JiltedValkyrie/kosmaths` | `e119f73` | MIT (bridge to SH4ZAM; separate project) |
| `sh4zam` | `gyrovorbis/sh4zam` | `60eda9e` | MIT (Falco Girgis / SH4ZAM Contributors) |

Re-running `make deps` is idempotent and skips cloning/building when pins and `.a` archives already match.

To point at an existing local checkout instead of `third_party/`:

```sh
make SH4DER_PVR_DIR=/path/to/sh4der-pvr
```

Targeted build recipes (`build/`):
- `make demo`: `build/hacc_demo_60fps.elf`
- `make fight`: `build/hacc_anime_fight_60fps.elf`
- `make probes`: `build/probe01_alu_proof.elf`, `probe02_shader_doors.elf`, `probe03_shader_vm.elf`, `probe04_alu_extended.elf`

## 3. Adding HACC to Your Project

HACC may only be incorporated as the **complete repository** (vendored intact, git submodule, or pinned dependency via `tools/fetch_deps.sh`). Never copy individual headers, snippets, or `.hacc` files out on their own (see [License and Credit](license-and-credit.md)).

1. Keep the full HACC repository directory intact inside your tree (or vendor/submodule it) with `LICENSE`, `AGENTS.md`, `THIRD_PARTY_NOTICES.md`, and all headers unchanged.
2. Add `<hacc>/include` to your compiler include path and include `<hacc/hacc.h>` (or specific `<hacc/core/...>`, `<hacc/math/...>`, `<hacc/effects/...>` headers from that complete checkout).
3. Link `libsh4der_core.a` and `libsh4zam.a` alongside KallistiOS (`kos-cc`).
4. Add required HACC and dependency attributions to your project's credits / third-party notices.

## 4. Running on Retail Dreamcast Hardware

Send ELFs to a Broadband-Adapter Dreamcast running `dcload-ip`:

```sh
dc-tool-ip -t <console-ip> -x build/hacc_anime_fight_60fps.elf
```

All HACC examples and probes flush PVR idle state (`sh4der_pvrx_wait_idle`), clear wait hooks (`sh4der_pvrx_wait_hook(0)`), shut down PVR cleanly (`pvr_shutdown()`), and return from `main()` so `dcload-ip` resumes automatically without resetting the console.
