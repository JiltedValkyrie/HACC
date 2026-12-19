# Moving a project to the current bloom

This page is for a project that took HACC at an early commit and now wants the current bloom (the
wide bloom with its edge fix, and the retained bloom that keeps the frame time of a game with no
bloom). It lists every header that moved or went away since that early layout, and what to
change in your includes.

## Header moves

The early layout kept every effect directly under `include/hacc/effects/`. The effects are now
sorted into folders, so only the path changes. The function names are the same unless the table
says otherwise.

| Early path | Current path |
|---|---|
| `hacc/effects/bloom_wide.h` | `hacc/effects/post/bloom_wide.h` |
| `hacc/effects/cel_ink.h` | `hacc/effects/post/cel_ink.h` |
| `hacc/effects/neon_edge.h` | `hacc/effects/post/neon_edge.h` |
| `hacc/effects/thermal.h` | `hacc/effects/post/thermal.h` |
| `hacc/effects/vol_cloud.h` | `hacc/effects/volume/vol_cloud.h` |
| `hacc/effects/bloom.h` | removed, use `hacc/effects/post/bloom_wide.h` |
| `hacc_shaders.h` | removed, include `hacc/hacc.h` |
| `hacc_vm.h` | removed, include `hacc/core/asm.h` and `hacc/math/blend_alu.h` |

New headers for the bloom itself:

| Header | What it is |
|---|---|
| `hacc/effects/post/bloom_retained.h` | The retained bloom: records the bloom passes once, then replays them after each main render |
| `hacc/core/impulse.h` | Holds the asynchronous kick that the retained bloom needs (this file existed before and has grown) |
| `hacc/core/lib_compat.h` | Two small helpers that let the bloom build on older SH4DER-PVR and KOSMOS Maths versions |
| `hacc/core/frame_order.h` | Frame order for a game that builds its whole frame in RAM first; not needed for the retained bloom |

## Changes in behaviour

- `hacc_rtt_begin` and `hacc_rtt_end` in `hacc/core/pass.h` now return `bool`. The retained bloom
  does not use them.
- `hacc/effects/post/bloom_wide.h` no longer samples past its picture. The garbage along the
  right and bottom edges is gone. It also fades the bloom out over a border at the screen edge:
  `hacc_bloom_wide_set_feather(px)`, 16 pixels by default, 0 switches it off.
- Include `hacc/effects/post/bloom_retained.h` directly. `hacc/hacc.h` pulls in other headers that need a newer SH4DER-PVR and KOSMOS Maths than an early pin has.

## What the retained bloom needs from your game

- A render-done hook (`sh4der_pvrx_wait_hook(1)`) and the OP and TR lists.
- A private video memory block of 57,920 bytes whose parameter base sits on a 1 MB boundary.
- Frame time stays at the game's own frame time: in the console test it was 33.3 ms with the
  bloom on and 33.4 ms with it off. The old blocking bloom took 69 ms in the same test.

The set-up, the per-frame calls and the pitfalls are in [retained-bloom.md](retained-bloom.md).
