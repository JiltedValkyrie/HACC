# Retained bloom: adding it to a game

This page is for programmers who want to add HACC's retained bloom to a KallistiOS game. It covers what to call at load, what to call each frame, what the render-done hook needs, how much video memory it takes, and what can go wrong. The code is one header, `include/hacc/effects/post/bloom_retained.h`. The test program `probes/17_bloom_retained/main.c` uses every call on this page and is the working example.

## What it does and why

A normal bloom draws its blur passes as extra render-to-texture scenes every frame. In KallistiOS, each new scene waits until the chip starts rendering the scene before it. So one extra scene a frame makes the CPU wait for the GPU, and a game that built frame N+1 while the chip drew frame N loses that overlap. In the test program, a blocking bloom of this kind took the frame from 33.4 ms to 69.0 ms.

The retained bloom draws the same passes without a scene of its own:

1. At load time, the passes go once through the tile accelerator into a small private block of video memory. They stay there.
2. Each frame, the game rewrites only the light discs (the bright spots the bloom spreads out) in that block, by store queue.
3. When the chip finishes the game's screen render, the bloom's render-done handler holds the event back from KallistiOS and renders the stored passes one after another. Then it restores the render registers and passes the event on. KallistiOS carries on as if nothing ran.
4. The game draws the finished bloom over the screen as one translucent quad.

The bloom the game draws is one frame old. In the test program, a frame with the retained bloom took 33.3 ms, the same as with no bloom.

## What you need

- KallistiOS with its default double-buffered vertex buffer.
- SH4DER-PVR, KOSMOS Maths and SH4ZAM on the include path. The bloom builds against SH4DER-PVR 9b938004 and against a2059d3.
- SH4DER-PVR's render-done wait (`sh4der_pvrx_wait_hook`), switched on.
- One bloom only. The header keeps one handler and one watchdog.

## Video memory

| Item | Size |
|---|---|
| The private block | About 57 KB, taken from the texture pool by `hacc_bloomret_init` |
| Your bloom targets | One RGB565 texture per pass, which you allocate. The test program uses five 128 x 64 targets, 16 KB each |

You do not place the private block. Init finds room for it in the texture pool and frees it again in `hacc_bloomret_stop`.

## Setting it up at load

1. Allocate one target texture per pass with `pvr_mem_malloc`. Each target is RGB565, not twiddled.
2. Compile one polygon header per pass, all in the translucent list, with culling off, depth compare ALWAYS and depth write off:
   - Pass 0 draws the light discs. Use an untextured header with blend ONE, ONE, so overlapping discs add up.
   - Each later pass draws one quad that reads the target before it. Use a textured header on that earlier target, with the bilinear filter, UV clamp and blend ONE, ZERO.
   - The composite header reads the last target, with blend ONE, ONE, so the bloom adds onto the screen.
3. Fill an array of `hacc_bloomret_pass_t`, one entry per pass:

   | Field | Meaning |
   |---|---|
   | `tex` | This pass's target |
   | `tex_stride_px` | Target width in pixels |
   | `tex_h` | Target height in pixels |
   | `w`, `h` | The area the pass draws, at most 96 x 64 |
   | `hdr` | The header from step 2 |
   | `u1`, `v1` | For passes after 0: the earlier pass's `w` and `h` divided by its target size. For pass 0: 0 |

4. With KallistiOS idle (no scene open, no render running), call `hacc_bloomret_init(&fx, passes, n, presort)`. Pass 1 to 5 passes in `n`. Set `presort` to true when KallistiOS runs with autosort disabled. On false, `fx.diag` holds the failing step and the values behind it. Nothing is held after a failure.
5. Call `sh4der_pvrx_wait_hook(1)`, then `hacc_bloomret_start(&fx)`, then `hacc_bloomret_set_enabled(&fx, true)`. The bloom starts switched off, so the last call is needed.

## Each frame

1. Between scenes, call `hacc_bloomret_set_discs(&fx, discs, n)`. Each `hacc_bloomret_disc_t` holds a centre `x`, `y` and a `radius` in pass 0's pixels, plus a colour `argb`. Up to 52 discs; unused slots are drawn at zero size. Never call it inside an open list.
2. Inside your translucent list, call `hacc_bloomret_composite(&fx, &hdr_comp, x0, y0, x1, y1, z, argb)` to draw the bloom over the screen. For the whole screen, use 0, 0, 640, 480.

There is no per-frame scene or wait to add. The replay runs from the render-done interrupt.

## The render-done hook

From `hacc_bloomret_start` to `hacc_bloomret_stop`, the bloom's handler must be first in the render-done chain. It calls SH4DER-PVR's handler, which calls KallistiOS's.

- Start the bloom after `sh4der_pvrx_wait_hook(1)`, and stop it before `sh4der_pvrx_wait_hook(0)`.
- Install no other render-done handler while the bloom runs. A handler added on top would see the render end before the bloom has replayed.
- Do not start or stop the bloom while a render is in flight.

## Safety: the watchdog

A vertical blank handler watches each replay. If a pass has run longer than 3 ms and the chip has not signalled its end, the watchdog:

1. resets the renderer;
2. restores the registers;
3. passes the held event on, so the game keeps running;
4. switches the bloom off for the rest of the run.

`hacc_bloomret_faults(&fx)` above 0 means this happened, and `fx.fault_pass` and `fx.fault_us` say which pass ran and for how long. `hacc_bloomret_replays(&fx)` counts the replays that finished.

## Shutting down

1. Call `hacc_bloomret_stop(&fx)`. It switches the bloom off, waits up to 50 ms for a running replay, takes the handlers off and frees the private block.
2. Then call `sh4der_pvrx_wait_hook(0)`.
3. Free your target textures.

## Pitfalls

- **One frame behind.** The bloom on screen comes from the frame before. On a fast camera cut it trails by one frame.
- **Pass size.** Each pass is at most 96 x 64 pixels. Larger passes fail in init with `HACC_BLOOMRET_FAIL_ARGS`.
- **KallistiOS must be idle at init.** Init uses the tile accelerator itself, then sets KallistiOS's registers back.
- **Disc updates are not synchronised.** A replay running while `hacc_bloomret_set_discs` writes may draw a mix of old and new discs for that one frame.
- **Aligned data.** Anything HACC sends by store queue must sit on 32 bytes. An unaligned access hangs real hardware, even though emulators allow it.
- **Include the header directly.** Include `hacc/effects/post/bloom_retained.h`, not `hacc/hacc.h`. Some other HACC effects still need newer library versions than 9b938004.
