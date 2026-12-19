# Bloom without losing the CPU and chip overlap

HACC Shader Language by Jilted Valkyrie, 2027. MIT License.

This page is for anyone running HACC's wide bloom (`include/hacc/effects/post/bloom_wide.h`)
inside a game that keeps the CPU and the PowerVR chip busy at the same time. It explains
why the bloom makes such a game wait, and compares the ways to stop that wait. It is a
design draft. Nothing in it has run on the console yet.

## 1. Why the bloom makes the game wait

A game that keeps both processors busy works like this. While the chip draws frame N
(about 25 ms in the measured game), the CPU builds frame N+1 by sending polygons to the
chip's tile accelerator (TA), the unit that sorts polygons into 32 x 32 pixel tiles.
KallistiOS keeps two TA buffers: the one the chip is drawing from, and one being filled.

The bloom is five small render-to-texture scenes. Each scene needs one of those two TA
buffers. On top of that, each pass in `include/hacc/core/pass.h` waits until the chip is
idle (`sh4der_pvrx_wait_idle`, line 118), because it changes two things the whole chip
shares: the output format register `PVR_FB_CFG_2`, and the tile table that limits the
render to the small target (`sh4der_tilecut`). Neither may change while another render
is running.

So the first bloom pass waits for frame N to finish drawing, about 25 ms. In the measured
game the frame went from 34.1 ms to 54.2 ms, with 24.2 ms of the CPU's frame spent
waiting. The bloom's own chip time is only 0.9 ms.

What KallistiOS does, from `pvr_irq.c` and `pvr_scene.c`:

| Event | What KallistiOS does |
|---|---|
| First list of a scene (or, in DMA mode, the scene's finish) | `pvr_wait_ready`: waits until the scene before it has *started* rendering. That scene then gives up its TA buffer |
| All lists of a scene received | Starts its render at once if the chip is free. A screen scene must also wait for the previous screen picture to be shown. A render-to-texture scene does not |
| Render done (`ASIC_EVT_PVR_RENDERDONE_TSP`) | Marks the chip free. If the render went to the screen, marks the picture ready to show. Then starts the next waiting render, if allowed |
| Vertical blank | Shows the finished picture, then starts a waiting screen render |

Any scene added to the frame takes one of the two TA buffers. While frame N renders for
25 ms, only one scene can be registered, so either the bloom or frame N+1 has to wait.
The order of the scenes does not change that.

## 2. The options

| Option | Holds? | Why |
|---|---|---|
| A. The game builds its frame in RAM, then sends it in one burst after frame N is drawn; the bloom runs in that gap | yes | The TA is used only when the chip is idle, so nothing waits for a 25 ms render |
| B. The stages are kept as finished TA data in a private buffer and re-rendered from the render-done interrupt | yes | No TA use each frame and no KallistiOS scene. The game changes nothing |
| C. One render-to-texture scene a frame, placed somewhere in KallistiOS's queue | no | Any extra scene takes a TA buffer while frame N renders. Either it or frame N+1 waits up to one whole render. One scene instead of five cuts the five waits to one, but that one is still up to 25 ms |
| D. The stage quads in the game's own scene, in tile rows below the screen | no, as asked | The tile count (`PVR_TILEMAT_CFG`) and the layout of every list's object pointer blocks come from the screen's 20 x 15 tiles (`pvr_buffers.c`). Extra rows move every list's blocks and run into the overflow area. A variant that keeps the stages in a list the game does not use, removed from KallistiOS's tile tables, would work, but it needs a free list and edits to KallistiOS's tables |
| E. A third TA buffer | no | KallistiOS has exactly two, so this would mean changing KallistiOS |
| F. KallistiOS's DMA mode alone | no | It builds the scene in RAM, but the wait moves to `pvr_scene_finish`, and there are still only two buffers |

The measured game does not appear to use DMA mode: its log reports "2048 KB vertex
buffer x2" in video memory, and a vertex buffer of 92 to 368 KB a frame.

## 3. Option A: build in RAM, send after the render

The game prepares frame N+1 as finished TA records in RAM, with KOSMOS Maths' RAM-stream
kernels (`ksma_mesh_ram`, `ksma_meshr_*`). It touches no TA buffer while frame N renders.
When frame N has been drawn, it runs the bloom, then sends the prepared frame in one burst
through the store queues (`ksma_meshr_send_ta`, `sh4der_sqsend`).

One 33.3 ms frame, with vertical blanks at 0, 16.7 and 33.3 ms (times in ms):

```
           0        5        10       15       20       25  26  28  30   33.3
CPU      |== game logic, frame N+1 built into RAM =========|b  |=burst|   |
TA       |                                                 |b  |=N+1==|   |
ISP/TSP  |== render N ======================================|bl|       |idle|N+1..
vblank   ^                 ^                                               ^ show N, start N+1
```

- **Who registers when:** the bloom registers at about 25 ms. Frame N+1's burst follows
  until about 28 to 30 ms (94 to 357 KB, at 142 to 311 ns a vertex, is about 1.5 to 3.5
  ms).
- **Who renders when:** render N from 0 to 25 ms. The bloom right after it, under 1 ms,
  because a render-to-texture scene does not wait for the picture to be shown. Render N+1
  starts at the next vertical blank, as today.
- **Who waits:** nobody waits for a 25 ms render. The CPU waits only for the bloom's own
  passes, about 0.9 ms. If the CPU's preparation of N+1 takes longer than render N, as in
  the measured game (CPU 30 ms, chip 25 ms), it does not even wait for render N.
- **What it costs:**
  - RAM for one frame's records, up to 357 KB in the measured game.
  - The CPU writes each record to RAM and reads it back to send it, about 1 to 2 ms a
    frame for 357 KB. That matters in a game whose CPU is already the slower side.
  - The chip is idle during the burst, about 1.5 to 3.5 ms, inside the 8 ms it is idle
    today.
  - The game's whole drawing path has to move to RAM streams.
- **HACC changes:** almost none. Today's bloom works when it is called at that point.
  `pass.h` can wait only for the TA to be ready (`sh4der_pvrx_wait_ready_poll`) where a
  full idle wait is not needed. The format register and the tile cut still need the chip
  idle, which it is at that point.

## 4. Option B: the stages kept as finished TA data, kicked from the render-done interrupt

The game changes nothing. HACC renders the bloom in the gap after the game's render, with
no TA use each frame.

**Set-up, once at start-up:**
1. Use the TA once, aimed at a private area of video memory, to register the five stage
   quads into one atlas target of 256 x 128 (19 tiles, each stage with its 2 guard rows).
   Save KallistiOS's TA registers first, and swap the list-done interrupt handlers so
   KallistiOS does not count this run. Then restore the registers and restart the TA
   (`PVR_TA_INIT`).
2. Write one private tile table (region array) for each stage. Each covers only that
   stage's tiles and points at the private object pointer blocks.
3. Test with one kick and a bounded wait before the mode is switched on.

**Each frame, in the render-done interrupt:**
1. HACC's handler takes `ASIC_EVT_PVR_RENDERDONE_TSP` in place of KallistiOS's handler.
   It keeps KallistiOS's handler to call later.
2. If the render that finished went to a texture (`PVR_RENDER_ADDR` bit 24 set), pass the
   event straight on.
3. If it went to the screen, save the registers listed below, point the extract stage's
   texture word at that frame buffer (one 32-bit write in video memory), set the atlas
   registers and kick stage 1 with `PVR_ISP_START`.
4. Each stage's render-done kicks the next stage.
5. After stage 5, restore every saved register, then call KallistiOS's handler with the
   render-done code.
6. KallistiOS has seen nothing until then. It still believes its render is running, so it
   cannot start another render on top of the bloom, at vertical blank or anywhere else.

**Registers saved and restored:** `PVR_ISP_TILEMAT_ADDR`, `PVR_ISP_VERTBUF_ADDR`,
`PVR_RENDER_ADDR`, `PVR_RENDER_ADDR_2`, `PVR_RENDER_MODULO`, `PVR_PCLIP_X`, `PVR_PCLIP_Y`,
`PVR_FB_CFG_2`, `PVR_BGPLANE_CFG`, `PVR_BGPLANE_Z` and `PVR_TEXTURE_MODULO`. KallistiOS
writes the first eight again at every render start anyway, in `pvr_begin_queued_render`.

One 33.3 ms frame (times in ms):

```
           0        5        10       15       20       25 26           33.3
CPU      |== game logic and registration of N+1 (unchanged, never waits) ==========|
TA       |== N+1 =============================================================|
ISP/TSP  |== render N ======================================|kick 1-5|  idle  |N+1..
IRQ      |                                                 ^done N   ^pass done on to KallistiOS
vblank   ^                 ^                                                   ^ show N
```

- **Who waits:** nobody.
- **What changes for KallistiOS:** its render-done arrives about 0.9 ms later. The picture
  slips one vertical blank only when render N would have finished in the last 0.9 ms
  before one.
- **What it costs:**
  - Chip about 0.9 ms a frame.
  - CPU a few microseconds in each of six interrupts.
  - Video memory: the atlas, 64 KB, plus the kept TA data and tile tables, about 8 KB.
- **What could freeze the chip, and the guard for each:**

| Risk | Guard |
|---|---|
| A kick while the chip is busy | Kick only from a render-done interrupt. KallistiOS cannot start a render meanwhile, because it has not seen its own render finish |
| A bad tile table or bad TA data | Built by the TA itself, then checked with one bounded test kick before switching on |
| A kick that never finishes, so KallistiOS never hears its render is done | A vertical-blank watchdog: after 5 ms it gives up, restores the registers, passes the event on and switches the mode off |
| The interrupt handlers left swapped at exit | Switch the mode off, wait (bounded) until no kick is in flight, put the handler back, then the usual `sh4der_pvrx_wait_idle`, `sh4der_pvrx_wait_hook(0)` and `pvr_shutdown` |

- **Freshness:** each stage reads the one before it in the same gap, so the bloom shown
  in frame N+1 comes from frame N, one frame late as today. The two guard rows per stage
  take the chip's late write of each render's last 32 bytes.

## 5. Which to ship

Option A needs no new chip trick. In HACC it is a call placed at the right moment plus a
lighter wait in `pass.h`, but it moves the whole game's drawing path onto RAM streams.
It also costs about 1 to 2 ms more CPU each frame, on the side that is already the slower
one in the measured game.

Option B costs the game nothing and the CPU nothing. It puts the risk in HACC: a TA run at
start-up, kept TA data, and interrupt handlers taken over from KallistiOS.

If the game can move its sends to RAM streams, A is the safer first step. If it cannot, or
if the extra CPU time costs it frames, B is the one that gives the full overlap back.

## 6. API sketch for option B

| Call | Job |
|---|---|
| `hacc_bloom_kick_init(&bk, atlas, stage sizes)` | Allocate the atlas, run the one-off TA registration, write the tile tables, test one kick |
| `hacc_bloom_kick_install(&bk)` / `_remove(&bk)` | Take over, or give back, the render-done handler and the vertical-blank watchdog |
| `hacc_bloom_kick_composite(&bk, list)` | Called inside the game's own scene: sends the final bloom quad, which reads the atlas |

Today's blocking calls stay for demos. The edge fix and the edge feather from the
`bloom_wide.h` work go into both modes.

## 7. The retained bloom as built, and why it is safe

The code is `include/hacc/effects/post/bloom_retained.h`; probe 17 (`probes/17_bloom_retained/`)
measures it. The passes are sent once at load time through the tile accelerator into a private
block of about 29 KB, whose parameter base sits on a 1 MB boundary. Each frame they are replayed
from the render-done event of the screen render, and only the disc vertices are rewritten, by
store queue. Three things make this safe; each is read from KallistiOS's source
(`kernel/arch/dreamcast/hardware/pvr/`).

### KallistiOS cannot start a render while the replay runs

- `pvr_render_lists` (`pvr_irq.c`) starts a render only when `render_busy` is 0.
  `render_busy` goes to 0 only in KallistiOS's handler for `ASIC_EVT_PVR_RENDERDONE_TSP`.
- The replay handler sits above that handler and passes the event on only after the last pass.
  Until then `render_busy` stays 1, so neither the vertical blank nor a list-done event can
  start render N+1.
- `render_completed` is also set only when KallistiOS sees the event. So the flip to frame N
  and the start of render N+1 move to the first vertical blank after the replay ends. When the
  render ends more than about 3 ms before a vertical blank, this costs nothing. Otherwise the
  frame slips by one vertical blank.
- The private block is outside both of KallistiOS's buffer sets. The tile accelerator keeps
  filling KallistiOS's other set during the replay, because the replay uses only the renderer's
  registers.
- At load time the tile accelerator is pointed at the private block, in the band engine's
  register order. After the list is in, `pvr_sync_reg_buffer` loads KallistiOS's registers
  back. KallistiOS is idle at that moment, and its list-done handler is swapped out for the
  capture, so its list count is not touched.

### The held event always goes back

| Path | What releases the event |
|---|---|
| Every pass ends in time | The last pass's render-done, after the registers are loaded back |
| A pass ends late, for example while interrupts were held off | Nothing: the pass ended, so the chain goes on; lateness alone is not a fault |
| A pass never ends, or its interrupt is lost | The vertical blank watchdog, when the pass has run over 3 ms and the chip shows no pending render-done (at most one field, 16.7 ms, after the limit): reset of the renderer, fault, bloom off |
| The program stops during a replay | `hacc_bloomret_stop` waits up to 50 ms, by which time the watchdog has released it; if not, it resets the renderer, loads the registers back and passes the event on |

A fault prints one line in the probe and keeps the bloom off for the rest of the run. A
render-done that arrives within 1 ms of a watchdog reset is dropped, so a late pass cannot cause an
extra flip.

### The game's screen set-up does not change the replay

The replay uses its own tile matrices: 3 x 2 tiles for each pass, with translucent bins of 32
words in the private block. None of it depends on KallistiOS's screen size, bin sizes or
overflow count. The same block works under 640 x 480 and 320 x 240, and under bins of 32 with 6
overflow blocks. The screen render's tile matrix, parameter base, target, clip, modulo,
background and pixel format are saved when its render-done arrives and loaded back before the
event is passed on.

### What is checked at load rather than assumed

Each disc slot is captured with its own marker colour on each corner. The loader finds every
marker in the captured parameters. It accepts the capture only when every slot shows one header
and four 16-byte vertices with the expected corner positions, all slots the same size and one
after another. Anything else leaves the bloom off.
