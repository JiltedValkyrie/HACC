# Setup

This page shows how to run the HACC tests on a PC, build the Dreamcast demos and hardware probes, add HACC to your own project, and run a build on a console. It is for a programmer who has not built HACC before.

HACC is MIT licensed. [License and Credit](license-and-credit.md) has the credit line to add to your project.

## 1. Run the tests on your PC

The tests need no Dreamcast toolchain and no extra library. You need `make`, a C compiler (`gcc` by default) and Python 3 (`python3` by default).

```sh
make test-host
```

This does two things:

1. It runs [`tools/check_forbidden_calls.py`](../tools/check_forbidden_calls.py), first on its own built-in samples and then on the source tree. The check fails if code under `include/`, `examples/`, `probes/` or `tests/` calls `memcpy`, `memmove`, `memset`, `pvr_prim` or a `<math.h>` function.
2. It compiles [`tests/test_hacc_asm.c`](../tests/test_hacc_asm.c) and [`tests/test_hacc_dc_stub.c`](../tests/test_hacc_dc_stub.c) into `build/test_hacc_asm` and runs it.

A passing run ends with these lines (the file count grows as files are added):

```text
check_forbidden_calls: self-test 12/12 pass
check_forbidden_calls: 38 files scanned, 0 forbidden calls, allowance 0
test_hacc_asm: ALL 14 SUITES PASS
```

`make check-forbidden` runs step 1 by itself.

## 2. Build the Dreamcast demos and probes

A Dreamcast program is built as an ELF file, which is what you send to the console.

### What you need

| Need | Notes |
| --- | --- |
| [KallistiOS](https://github.com/KallistiOS/KallistiOS) and its `sh-elf` toolchain | Provides the `kos-cc` and `kos-ar` commands once its `environ.sh` is loaded |
| `git` and network access | Only for `make deps` |
| The three libraries below | Fetched and built by `make deps`, or taken from a checkout you already have |

`make deps` runs [`tools/fetch_deps.sh`](../tools/fetch_deps.sh). It fetches SH4DER-PVR at a fixed commit into `third_party/`, which git ignores. KOSMOS Maths and SH4ZAM come from the commits SH4DER-PVR itself records as submodules, so the three always match.

| Library | Repository | Commit | License note |
| --- | --- | --- | --- |
| `SH4DER-PVR` | `JiltedValkyrie/SH4DER-PVR` | `a2059d3` | **NOT MIT** (`SH4DER-PVR/LICENSE`) |
| `kosmaths` (KOSMOS Maths) | `JiltedValkyrie/kosmaths` | `e119f73` | MIT (bridge to SH4ZAM; separate project) |
| `sh4zam` (SH4ZAM) | `gyrovorbis/sh4zam` | `60eda9e` | MIT (Falco Girgis / SH4ZAM Contributors) |

### Steps

On Windows, use the **MSYS2 MINGW64** shell. Replace the two paths with your own.

1. Load the KallistiOS settings:

   ```sh
   source /path/to/KallistiOS/environ.sh
   ```

2. Point `KOS_CC_BASE` at your `sh-elf` toolchain, and put the host tools first and the toolchain second on `PATH`:

   ```sh
   export KOS_CC_BASE=/path/to/toolchains/dc/sh-elf
   export PATH=/mingw64/bin:$KOS_CC_BASE/bin:$PATH
   ```

3. Fetch and build the libraries:

   ```sh
   make deps
   ```

   If `kos-cc` is not on `PATH`, this only fetches the sources and tells you to load `environ.sh` and run it again. Running it again when everything is in place does nothing.

4. Build:

   ```sh
   make -k all
   ```

   The ELF files appear in `build/`. The `-k` flag lets `make` carry on with the other programs if one cannot be built. That matters for the Tatooine demo, which needs art that is not in this repository (see the next section).

### Make targets

| Command | Builds |
| --- | --- |
| `make demo` | `build/hacc_demo_60fps.elf`, the shader showcase (`examples/shader_demo_60fps`) |
| `make fight` | `build/hacc_anime_fight_60fps.elf` (`examples/anime_fight_60fps`) |
| `make heavenly` | `build/hacc_heavenly_warrior_60fps.elf` (`examples/heavenly_warrior_60fps`) |
| `make tatooine` | `build/hacc_tatooine_640.elf` (`examples/tatooine_bloom_640`) |
| `make pbr` | `build/hacc_pbr_materials.elf`, the surface materials demo (`examples/pbr_materials`) |
| `make probes` | `build/probe01_alu_proof.elf`, `probe02_shader_doors.elf`, `probe03_shader_vm.elf`, `probe04_alu_extended.elf`, `probe05_impulse_engine.elf`, `probe06_shadow_map.elf`, `probe07_modvol_light.elf`, `probe08_parallax_shells.elf`, `probe09_bump_layers.elf`, `probe10_ppv_palette.elf` |
| `make all` | All 15 ELF files above |
| `make demo-shot`, `fight-shot`, `heavenly-shot`, `tatooine-shot`, `pbr-shot` | The same demo built to save screenshots to your PC and quit. The file name ends in `_shot.elf`. Not part of `all` |
| `make deps` | The three libraries |
| `make test-host` | The PC tests from section 1 |
| `make check-forbidden` | The forbidden-call check by itself |
| `make clean` | Deletes `build/` |

### Make variables

Set a variable on the command line, for example `make demo SH4DER_PVR_DIR=/path/to/sh4der-pvr`.

| Variable | Default | Meaning |
| --- | --- | --- |
| `SH4DER_PVR_DIR` | `third_party/sh4der-pvr` | SH4DER-PVR checkout to build against. Point it at your own checkout to skip `make deps`. That checkout must already hold `build/libsh4der_core.a` and `third_party/sh4zam/build/libsh4zam.a` |
| `DEPS_DIR` | `third_party` | Folder `make deps` fetches into |
| `OUT_DIR` | `build` | Folder for everything that is built |
| `HOST_CC` | `gcc` | Compiler for `make test-host` |
| `PYTHON` | `python3` | Python used by the forbidden-call check and the Tatooine baker |
| `SHOT_DIR` | A folder on the author's PC | Where the `-shot` builds save pictures. Set it to `/pc/<a folder on your PC>` (see section 5) |

## 3. The Tatooine demo needs your own art

The Tatooine demo draws 3D models and textures that are not distributed with HACC. `make tatooine` first runs [`tools/bake_tatooine.py`](../tools/bake_tatooine.py), which reads the art and writes `build/tatooine_baked.h`, and then compiles the demo.

To build it you need:

1. The art pack in `third_party/assets/3d/tatooine/`: the OBJ file and its `TEXTURE/` folder. [Twin Sun Bloom Guide](twin-sun-bloom-guide.md) names the pack and its author.
2. A Python that has the `numpy`, `Pillow` and `pyfqmr` packages. If `python3` in your shell does not have them, pass one that does: `make tatooine PYTHON=/path/to/python`.

Without the art, build the other eight programs with `make -k all`, or with `make demo fight heavenly probes`.

## 4. Add HACC to your project

You can vendor HACC into your tree, add it as a git submodule, or fetch it as a pinned dependency. [License and Credit](license-and-credit.md) has the credit text.

1. Keep the HACC folder inside your tree with `LICENSE` and `THIRD_PARTY_NOTICES.md`.
2. Add these folders to your compiler's include path, as HACC's own `Makefile` does:

   | Include path | For |
   | --- | --- |
   | `<hacc>/include` | HACC |
   | `<sh4der-pvr>/include` | SH4DER-PVR |
   | `<sh4der-pvr>/third_party/sh4zam/include` | SH4ZAM |
   | `<sh4der-pvr>/third_party/kosmaths/include` | KOSMOS Maths |

3. Include `hacc/hacc.h`. It brings in the `core/`, `math/`, `effects/`, `ui/` and `graph/` headers.
4. Include optional SH-4 helpers directly. For example, use `#include "hacc/hybrid/cel_ramp.h"`
   for per-pixel cel shading. The other headers include `cel_shade_vtx.h`, `cloud_lobe_vtx.h`
   and `outline_extrude.h`. The main `hacc/hacc.h` header omits this directory.
5. Compile with `kos-cc` and link `libsh4der_core.a` and `libsh4zam.a`.
6. Add the HACC credit and the dependency notices to your project's credits or third-party notices.

[Documentation](documentation.md) describes the headers.

[Cel ramp shading](cel-ramp.md) covers ramp setup and the renderer cache used by the hen demo.

## 5. Run a build on a Dreamcast

You need a Dreamcast with a Broadband Adapter running `dcload-ip`, and `dc-tool-ip` on your PC. The console shows its IP address on screen.

```sh
dc-tool-ip -t <console-ip> -x build/hacc_anime_fight_60fps.elf
```

- Press START to leave a demo. The probes run their tests, print the results in the `dc-tool-ip` window and end by themselves.
- Every demo and probe shuts the graphics chip down and returns from `main()`, so the console goes back to `dcload-ip` and is ready for the next program without a reset.
- Run only one `dc-tool-ip` at a time. Close the old one before you send the next program.

### Saving screenshots from a demo

A `-shot` build saves pictures to your PC through `dc-tool-ip`. A path that starts with `/pc/` on the console is a path on the PC, on the drive `dc-tool-ip` was started from.

1. Pick a folder on your PC, create it, and build with it: `make demo-shot SHOT_DIR=/pc/path/to/folder`.
2. Start `dc-tool-ip` from the drive that folder is on, and send the `_shot.elf` file.

The pictures arrive as raw 16-bit files. `tools/shot565.py` in the SH4DER-PVR repository turns them into PNG files.

## Pitfalls

- **`make test-host` fails to compile in Git Bash on Windows.** Git Bash puts its own `mingw64` folder ahead of MSYS2's on `PATH`, and the MSYS2 `gcc` then stops without a message. Run the command in the MSYS2 MINGW64 shell.
- **"Missing Dreamcast demo dependencies".** The two library files were not found. Run `make deps` with `environ.sh` loaded, or pass `SH4DER_PVR_DIR`.
- **`make all` stops at the Tatooine demo.** The art pack or a Python package is missing. See section 3.
- **`make tatooine` runs the baker again and fails.** `make` rebuilds `build/tatooine_baked.h` whenever `tools/bake_tatooine.py` is newer than it. Pass a `PYTHON` that has the three packages.
- **A `-shot` build saves nothing.** `SHOT_DIR` still has its default, the folder does not exist, or `dc-tool-ip` was started from another drive.
