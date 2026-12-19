# What the sound chip can do for graphics

This page is for anyone asking whether the Dreamcast's sound chip (the AICA) can take work off the SH-4 or the PVR. It lists what the chip really is, how data gets to and from it, what that leaves free beside the in-house sound library (dc-audiolab), and which ideas survive. Every cost is an estimate until it is measured on the console. Where a number was measured, the table says so.

## Short answer

1. The chip has two programmable parts: a slow ARM7 processor and a 128-step signal processor (the DSP). Both can only touch the chip's own 2 MB of sound RAM and its registers. Neither can reach main RAM, video memory or the PVR.
2. Everything the chip makes has to cross the G2 bus to be of use. Measured, that bus moves about 5 MB/s each way. In one 60 Hz frame that is about 83 KB if the bus does nothing else.
3. The DSP has real arithmetic power (about 5.6 million multiply-adds a second). The ARM7 does not: it ran about 1.4 million instructions a second in the one test that measured it.
4. Per-frame work on meshes, textures, shadow maps or display lists is killed by the bus, not by the chip. For vertex transforms and particles, the DSP could do the sums, but moving the data costs ten to forty times what the SH-4 would spend doing the same job.
5. Three things are worth keeping:
   - **Sound RAM as a cold store.** About 1.7 MB of sound RAM is free beside the music driver. The SH-4 can fill it at load time and a background G2 DMA can copy a texture or table from it straight into video memory without using the CPU. This costs no DSP steps, no voices and no ARM7 time, so it runs beside dc-audiolab as it is.
   - **Audio-driven visuals.** The SH-4 can read a level from the DSP's output registers (two 4-byte reads a frame) to pulse a bloom or a light with the music.
   - **Slow background simulation on the ARM7** (a few hundred particles or similar at a low rate). Possible, but it needs a combined music-plus-compute driver that does not exist yet and saves almost nothing. Not recommended.

## 1. The chip, in plain terms

| Part | What it is | Source of the facts |
|---|---|---|
| Sound RAM | 2 MB of 16-bit memory on the chip. The ARM7, the 64 voices, the DSP and the SH-4 all use it. | Sega system architecture document (SysArc), section 4.2.2.4, Table 4-9 |
| ARM7 | The chip's own small processor (an ARM7DI). It runs the sound driver. | SysArc 4.2.2 |
| DSP | A fixed program of up to 128 steps that runs once for every audio sample, 44,100 times a second. | dc-audiolab `wiki/hardware/ledger-aica.md` (rows AICA-030 to AICA-040) |
| Voices | 64 sample players. Each plays PCM or ADPCM from sound RAM through pitch, envelope and filter, and can send to the DSP. | ledger AICA-001 |
| G2 bus | The 16-bit, 25 MHz bus that connects the chip to the rest of the console. | SysArc 1.3, 4.2 |

Paths: dc-audiolab is at `S:\Workspace\dc-homebrew\dc-audiolab`. SysArc is `D:\Workspace-Claude\dc-homebrew\sh4der-pvr\third_party\sega-docs\DreamcastDevBoxSystemArchitecture.pdf`. The SH4DER-PVR chip ledger is `D:\Workspace-Claude\dc-homebrew\sh4der-pvr\wiki\hardware\ledger-aica.md`, and its research page is `wiki\research\sound-chip-precompute.md` in the same repository. The Flycast and MAME emulator sources were read for the DSP's behaviour.

Status words used below: **measured** (a reading on a console), **documented** (Sega's document), **reported** (an emulator's source or a third party's notes), **disputed** (sources disagree), **open** (nobody knows), **estimate** (arithmetic from the above).

### 1.1 The ARM7

| Fact | Status | Source |
|---|---|---|
| A three-instruction loop (add, store to sound RAM, branch) ran 471,606 times a second, so about 1.41 million instructions a second. About 48 ARM clocks a loop, so wait states on sound RAM are large. It is a loop rate, not a general speed figure. | measured, one run on one console | dc-audiolab ledger AICA-007, AICA-008; `third_party/katam4ri/LEDGER.md` KAT-001, KAT-002 |
| Clock is 22.5792 MHz (Flycast). The 45 MHz figure on an emulator spec page is the chip's core clock (45.1584 MHz), and the ARM runs at half of it. The measured loop rate above matches 22.5792 MHz at 48 clocks a loop to within 0.3 percent, which supports this reading. Wait states on sound RAM are still unproven. | reported, supported by one measurement | ledger AICA-005; Flycast `core/build.h:117-121` |
| No divide, no floating point, no 64-bit multiply, no halfword loads. A multiply costs about 11 instructions, a dot product about 42, a divide about 141 to 260, a square root about 157. | reported (counted from source) | ledger AICA-009, AICA-105, AICA-106; `third_party/ARM7fold/README.md` |
| A ball-pit physics solver ran correctly on the ARM7 (its result hash matched the host) but was 70 to 95 times slower per contact than the SH-4. 32 balls took 297.7 ms a step. | measured | katam4ri LEDGER KAT-016, KAT-019 to KAT-023 |
| A small physics tick plus a mixer on the ARM7 used about 0.7 percent of its time. | estimate from measured ticks | ledger AICA-100 to AICA-102 |
| The ARM7 sees sound RAM and the chip's registers. Nothing else was found in any source: no main RAM, no video memory, no PVR. | documented | SysArc Table 4-8; Flycast `core/hw/arm7/arm_mem.h` |
| Wait states on sound RAM: no source gives a count. The cost with 36 voices playing is not known. | open | ledger AICA-006; katam4ri Q28 |

### 1.2 The DSP

| Fact | Status | Source |
|---|---|---|
| 128 steps a sample, no branches, no loops. 44,100 passes a second gives 5.64 million steps a second. One step is about 177 ns. | documented, arithmetic | ledger AICA-030, AICA-031; Flycast `dsp_interp.cpp:38`; MAME `aicadsp.cpp:95` |
| One step does `result = ((X x Y) >> 12) + B`. X is 24-bit, Y is 13-bit, the sum is 26-bit. So one multiply-add a step, and data times data is allowed. | reported | katam4ri `spike/aicadsp/README.md:16`; Flycast `dsp_interp.cpp:74-150` |
| Sound-RAM reads and writes happen on odd steps only. That is 64 memory slots a sample, 2.8 million a second. Reads land two steps later. One NULLDC3 report says even-step writes work too. | documented, disputed for even steps | ledger AICA-033; Flycast `dsp_interp.cpp:152`; MAME `aicadsp.cpp:294` |
| A memory word is 16 bits. By default it is a packed float with about 11 bits of precision, which is fine for audio and wrong for exact data. With the NOFL flag set, it is a plain signed 16-bit value (read gives the word shifted up 8 bits, write gives the value shifted down 8). MAME implements NOFL. Flycast does not. Whether the console honours it is open. | reported, open | ledger AICA-115; MAME `aicadsp.cpp:296-304`; Flycast `dsp_interp.cpp:161` |
| Memory address: either a ring that moves back one word every sample (ring mode), or a fixed table of up to 64K words from the ring base (TABLE mode), where a computed 12-bit value can pick the word. TABLE mode on the console is untested. AICAflow refuses it. | reported, open | Flycast `dsp_interp.cpp:163-195`; ledger AICA-035; `third_party/AICAflow/docs/dsp.md` |
| The ring is 8K, 16K, 32K or 64K words (16 to 128 KB), and there is one ring base for the whole DSP. The base unit is 2 KB per Flycast, MAME and the Corlett notes; Sega's text also says 8 KB in another section. | disputed | ledger AICA-034, AICA-113 |
| Tables: coefficients 128 x 13 bit, address bases 64 x 16, program 128 x 64, working memory (TEMP) 128 x 24, input latches (MEMS) 32 x 24, voice mix inputs (MIXS) 16 x 20, outputs (EFREG) 16 x 16. The SH-4 and ARM7 can read and write all of them. | documented | ledger AICA-032, AICA-040, AICA-112, AICA-121 |
| The only ways data enters the DSP: the 16-bit memory window, the voice mix inputs, the coefficients and address bases, and the 24-bit latches that the CPU writes. A CPU write to a mix input is lost, because the chip clears them every sample. | reported | Flycast `sgc_if.cpp:1557`; MAME `aicadsp.cpp:323` |
| The only ways data leaves the DSP: memory writes, and the 16 output registers, which go to the mixer and which the SH-4 can also read. | reported | MAME `aica.cpp:1038` |
| Whether the DSP computes when its send level is zero or when memory access for voices is blocked. | open | ledger AICA-038, AICA-039 |
| Real units run reverb programs correctly (ping-pong, multitap, diffusion, large room) using ring reads and writes in the float format. | reported by AICAflow, audio-level evidence, not a bit-exact data check | `third_party/AICAflow/docs/release-check.md` |

### 1.3 The bus

| Path | Rate | Status | Source |
|---|---|---|---|
| G2 ceiling (16 bits at 25 MHz) | 50 MB/s | arithmetic | SysArc 4.2 |
| G2 DMA, main RAM to sound RAM | 5.7 MB/s, flat from 4 KB to 512 KB | measured | SH4DER-PVR ledger AICA-020 |
| G2 DMA, sound RAM to main RAM | 4.9 to 5.0 MB/s | measured | AICA-021 |
| G2 DMA, sound RAM to video memory | 5.0 MB/s (32 KB in 6,511 us, every byte right, address given as 0x04000000 plus an offset). A KOS comment says only system memory is allowed, but the console copied it. | measured, one run | AICA-023 |
| SH-4 store-queue write into sound RAM | 7.5 MB/s | measured | AICA-022 |
| SH-4 read of sound RAM, 4 bytes at a time | 2.5 MB/s (about 1.6 us a read) | measured | AICA-022 |
| Sega's own figure for the AICA DMA | 11.3 and 14.4 MB/s | unconfirmed (seen only as a scrambled search snippet) | AICA-024 |
| A CPU read of the chip stops the CPU bus, the root bus and G2, and "sometimes takes 16 us". Writes should come in runs of at most eight. | documented | SysArc 4.2.2.3 |
| The SH-4 may touch the chip only in 4-byte units. | documented | SysArc 4.2.2.1 |
| While a G2 DMA runs, the CPU must not read the chip unless the DMA is suspended first. | documented | SysArc Fig. 4-2 |
| The chip is never a bus master. It cannot read main RAM or video memory itself, and one G2 device cannot copy to another. | documented | SysArc 4.2.1 |

Reading these together, a result made by the chip reaches the PVR by one of three routes, and nothing in any source offers a fourth:

1. The SH-4 reads it from sound RAM at 2.5 MB/s.
2. A G2 DMA copies it to main RAM at about 5 MB/s.
3. A G2 DMA copies it straight into video memory at about 5 MB/s (measured once).

Data going in uses the store queue at 7.5 MB/s or a G2 DMA at 5.7 MB/s. The DMA runs in the background and the SH-4 keeps 99 to 100 percent of a register-loop meanwhile (AICA-020).

### 1.4 What the bus allows in one frame

| Quantity | Value (estimate unless stated) |
|---|---|
| Samples in one 60 Hz frame | 735 |
| DSP steps a frame, whole program | 94,080 |
| DSP memory slots a frame | 47,040 |
| Bus bytes a frame at 5 MB/s, bus idle otherwise | about 83 KB |
| ARM7 instructions a frame at 1.41 million a second | about 23,500 |
| Bus time for one byte | about 200 ns, which is about 40 SH-4 cycles |

The last row sets a rule. A job on the chip only pays for itself if the SH-4 would otherwise spend much more than about 40 cycles on every byte that crosses the bus, counting bytes in and bytes out. Most graphics jobs spend one to three cycles a byte.

## 2. Sharing with the sound library (dc-audiolab)

dc-audiolab is the in-house sound library. It uses the stock KallistiOS (KOS) ARM7 driver and one fixed DSP program: a mono reverb with a sign-only surround encode. All the DSP facts below come from its sources and wiki. Nobody has run its DSP program on a console and recorded a result (`wiki/methods/dsp-probe-safety.md:41`, `wiki/status/maturity.md:27-29`), so every "free" figure assumes the program works as designed.

### 2.1 Used and free

| Resource | Total | Used by dc-audiolab | Free | Source |
|---|---|---|---|---|
| DSP steps | 128 | 44 | 84 | `src/core/al_dsp_data.h:21`, `tools/knockgen.py:139-245`, ledger AICA-093, AICA-120 |
| DSP memory slots a sample | 64 | 14 | about 50 | `wiki/modules/al-dsp.md:115` |
| Coefficients | 128 | 44 | 84 (a step reads the coefficient with its own number) | `al_rooms.h:72` |
| Address bases | 64 | 14 | 50 | `al_dsp_data.h:22` |
| Working memory (TEMP) | 128 | slots 0 to 13 | about 114 | `knockgen.py:141` |
| Input latches (MEMS) | 32 | 7 | 25 | `knockgen.py:155` |
| Mix inputs (MIXS) | 16 | 4 | 12 | `al_dsp_data.h:24` |
| Output registers (EFREG) | 16 | 2 (left and right, written every sample) | 14 | `al_dsp.c:68`, `al-dsp.md:115` |
| DSP ring | 128 KB at most | 64 KB at `RING_A` 0x30000 (a second candidate at 0xC0000 is tried at boot); the biggest preset uses 11,035 of 32,768 words | about 43 KB inside it for the biggest preset | `al_dsp.c:28-32`, `knockgen.py:244` |
| Sound RAM | 2 MB | driver and queues (below 0x30000) and the ring | about 1.75 to 1.8 MB (estimate from the allocator, not measured) | `docs/AUDIO.md:28`, ledger AICA-094 |
| Voices | 64 | 36 in the pool (12 sounds x 3), 7 ambient beds, 3 spike channels | 18 | `wiki/modules/al-pool.md:29, 44, 77` |
| ARM7 time | 100 percent | The stock driver's share was never measured. dc-audiolab runs no code of its own on the ARM7. | unknown | `wiki/research/inhouse-dsp-plan.md:23` |
| Bus | about 83 KB a frame | Register shadow writes only when a value changes. A room change writes up to 192 table words and a 512-store program load. | most of it | `wiki/modules/al-shadow.md:19` |

### 2.2 What would collide

1. **One ring for the whole DSP.** There is one ring base and one ring length. A second program cannot have its own ring. Its data must sit inside dc-audiolab's ring (which the library clears at every room change, taking about 64 ms) or inside the TABLE-mode window of up to 128 KB starting at the ring base, just past the 64 KB ring. A compute job that works in that window needs the allocator to keep the 64 KB after the ring free. TABLE mode is untested on the chip.
2. **One program image.** The library loads its 44 steps and zeroes the other 84 steps (`aica_reg.h:126-128`). A second job has to be merged into the same program, and the library's loader has to be told to keep it. dc-audiolab must not be edited from this repository, so this needs a change on their side.
3. **Room changes reset everything.** On a room change the library stops the DSP, clears the ring, reloads coefficients and address bases and restarts (`al_dsp.h:158-160`). Any job state in the ring, in TEMP or in MEMS is lost. A job that must survive has to keep its state in sound RAM outside the ring, or accept the loss.
4. **The watchdog reads EFREG 0 and 1** and can shut the outputs down and restart the program (`al_dsp.h:150-154`). A job that stays off those two registers is invisible to it. Using EFREG 2 to 15 is safe from it.
5. **The ARM7 driver.** dc-audiolab starts voices through the stock KOS driver commands and depends on what that driver writes (`wiki/modules/al-pool.md:20, 32`, `wiki/modules/al-shadow.md:20`). Every other project in the pinned third-party folder replaces the stock driver (katam4ri's `arm7phys/README.md:44`, AICAflow's `firmware/aicaflow.drv`). Loading a second ARM7 program wipes the first. The only design for both together is a combined driver (katam4ri THESIS Profile 2, a paper design, not built), which would have to keep the KOS command format. The stock KOS driver is a 3,360-byte program at address 0. Its main loop never sleeps: each pass it reads all 64 voice positions, polls the command queue at 0x10000, then waits about 2.5 ms. A timer interrupt at about 4,410 Hz only bumps a clock word at 0x21000. The driver has no hook for a second job.
6. **G2 lock-ups.** A G2 DMA and CPU writes to the chip must not overlap. KOS's `g2_lock()` suspends the DMA channels while it holds the lock (`kernel/arch/dreamcast/include/dc/g2bus.h:146-190`). dc-audiolab's audio thread is the only writer of the chip's registers and takes that lock (`wiki/modules/al-shadow.md:22`). A background DMA out of sound RAM is paused for each audio write, so it can run beside the library but will slow down when the audio thread is busy. One report says a G2 DMA close behind another can hang some units (SH4DER-PVR ledger-bus-dma BUS-045, unconfirmed), and one says a disc read hung during a PVR DMA queue copy (BUS-060, one console).

### 2.3 How the SH-4 would talk to a job

dc-audiolab's mailbox (`src/core/al_mbox.h`) is a lock-free ring between two SH-4 threads, not a link to the ARM7. The game loop posts events and the audio thread pops them. A new job from HACC would either add an event type there for the audio thread to act on, or take `g2_lock` from another thread and obey the 8-write rule. The katam4ri driver has an ARM7 mailbox of 16 words at 0x10000 and a 256-slot spawn ring (`arm7phys/README.md:46-81`), but it polls and does not use the chip's interrupt line.

## 3. The jobs, one by one

Each job says what goes in, what comes out, a cost (estimate), and whether it can run beside dc-audiolab's DSP program and voice pool.

### 3.1 Sound RAM as a cold store for textures and tables (recommended)

- **What.** At start-up the SH-4 writes rarely used data into free sound RAM: textures, palette banks, lookup tables, bump maps, cutscene frames. When one is needed, a G2 DMA copies it into video memory in the background.
- **In.** Load time, store queue at 7.5 MB/s: 1.7 MB takes about 0.23 s (estimate). Or G2 DMA at 5.7 MB/s: about 0.30 s.
- **Out.** G2 DMA to video memory at 5.0 MB/s (measured once). Texture sizes in sound RAM: a 256 x 256 RGB565 texture is 128 KB (26 ms, about 1.6 frames); an 8-bit paletted one is 64 KB (13 ms); a 4-bit one is 32 KB (6.5 ms, measured). A vector-quantised 256 x 256 is about 6 KB plus mip maps.
- **Capacity.** About 1.75 MB: thirteen 128 KB textures, or about 28 8-bit ones, or hundreds of compressed ones. That is about 10 percent more than the console's 16 MB of main RAM, which matters because the project's RAM is tight.
- **Cost to the frame.** None on the SH-4 once the DMA is set up. The DMA uses bus time but the SH-4 keeps running. The bus carries about 83 KB a frame at most, so even the biggest texture swaps in over about two frames. It cannot serve a texture needed this frame.
- **Beside dc-audiolab.** Yes, as it is. It uses no DSP step, voice, MIXS bus or ARM7 time. It needs a reserved span of sound RAM and a promise that the audio samples leave it free. The audio thread's own writes will pause the DMA for short spans.
- **Compared with the standard swap path.** The DMA from main RAM to video memory (SH4DER-PVR's PVR DMA) is faster than 5 MB/s, so a texture that fits in main RAM should stay there. Sound RAM only helps for data that does not fit.
- **Open.** The measurement of the video-memory destination is one run on one console. The reverse (video memory to sound RAM) was not measured, so evicting to sound RAM should go through main RAM. Repeat the copy while a disc read and a PVR DMA are active.

### 3.2 Audio-driven visuals (cheap, recommended)

- **What.** The beat or loudness of the music drives a visual: bloom strength, a light pulse, a fog colour.
- **How.** The SH-4 reads one or two DSP output registers per frame. The library already reads EFREG 0 and 1 every millisecond for its watchdog (`al_dsp.c:68`, `wiki/modules/al-dsp.md:57`). HACC can ask the library for the value it already holds and make no read of its own. Those two registers carry the reverb output, so the level follows the whole mix with its reverb tail. For a dry level, add two or three DSP steps that route a mix input to a spare output register with its level set to silent. That change needs a new DSP program in dc-audiolab.
- **Cost.** Each read of the chip is about 1.6 us and can stall the console for up to 16 us. Two reads a frame is at most 32 us (estimate).
- **Beside dc-audiolab.** Yes if it reuses the values the library already holds. A dry-level tap needs two or three steps, one mix input and one output register from the free pool, and a change to their program.
- **Open.** The library's reverb has no recorded console result, so what the register value looks like is unknown.

### 3.3 Vertex transforms and skinning (killed by the bus)

- **DSP version.** A transform of 16-bit fixed-point positions by a 3 x 3 matrix and an offset takes about 12 steps a vertex (three multiply-adds and an offset for each of three coordinates). With 84 free steps that is about 7 vertices a sample, or about 5,000 a frame (upper bound, estimate). The data would be laid out as three streams (all x, all y, all z) so the ring's walking address does the indexing. The matrix lives in the 13-bit coefficients, which would limit its precision to about one part in 4,096. The SH-4 can change coefficients while the DSP runs, but not in step with the sample clock.
- **Bus.** 5,000 vertices x 6 bytes is 30 KB in and 30 KB out, 12 ms of the 16.7 ms frame. The SH-4 still has to convert the 16-bit results to the PVR's floating-point vertex format and write them to the display list, which costs about what the original transform cost.
- **The SH-4 alternative.** An SH4ZAM matrix-vector transform costs about 10 to 20 SH-4 cycles a vertex (estimate). Five thousand vertices is about 0.25 to 0.5 ms.
- **ARM7 version.** One multiply is about 11 instructions, so a vertex is well over 100 instructions. Five thousand vertices is over 500,000 instructions, which is 20 frames of ARM7 time.
- **Verdict.** The DSP can do the sums. The bus makes the chip lose by about 25 to 1. No.
- **Beside dc-audiolab.** It would need about 84 steps, which is all that is free. No room for anything else.

### 3.4 Particles and animation on the DSP (killed by the bus)

- **What fits.** A particle update (position plus velocity, gravity, no collision) needs about 12 memory slots with the state held in sound RAM. With 50 free slots that is about 4 particles a sample, or about 3,000 a frame (upper bound, estimate). The state never crosses the bus.
- **Bus.** The SH-4 still needs positions to build quads: 3,000 x 6 bytes is 18 KB a frame, 3.6 ms of bus time, plus the conversion to floats.
- **The SH-4 alternative.** With SH4ZAM a particle update is tens of cycles, so 3,000 particles is well under 0.5 ms (estimate).
- **No branches.** The DSP cannot test for collision or death, so a particle that leaves a box needs saturation tricks or an SH-4 pass.
- **Verdict.** No for anything a frame that the SH-4 can do in under a millisecond.

### 3.5 Particles and small simulations on the ARM7 (possible, little to gain)

- **Speed.** About 23,500 instructions a frame. A particle update with loads and stores is about 25 instructions, so about 900 particles at 60 Hz or about 4,500 at 12 Hz, if the ARM7 does nothing else (estimate, from a store-loop figure; memory-light code may run faster).
- **Result.** The ball-pit test shows the real ratio: 70 to 95 times slower than the SH-4 per contact.
- **Data path.** Results come back through a G2 DMA, 6 bytes a particle. The ARM7 cannot send them anywhere itself.
- **Driver.** It needs the combined driver in section 2.2, point 5, and an ARM7 time budget that nobody has measured.
- **Verdict.** It works for slow, ambient motion (dust, drifting snow, background fish) at 10 to 15 Hz, and saves well under a millisecond a frame. The combined driver is much more work than the saving. Not recommended.

### 3.6 Decompression (killed by the ARM7 speed and the data shape)

- **ARM7 decompressor.** A simple LZ decoder is about 10 to 20 instructions an output byte, which is about 70 to 140 KB/s at the measured rate (estimate). The bus moves 5 MB/s. The ARM7 is 35 to 70 times too slow, and the SH-4 decodes at many MB/s.
- **Voice as decompressor.** A voice can play 4-bit ADPCM into a mix bus, and the DSP can write the result to sound RAM. It decodes one value a sample per voice (at most 16 mix buses). The output goes through the voice's envelope, volume and pan, so it is not bit-exact. ADPCM is a lossy delta code for audio, not for pixels. SH4DER-PVR's research page rates the idea "low use" (idea S4).
- **Verdict.** No.

### 3.7 Noise, ramps, palettes and the fog table (no gain)

- **Sizes.** HACC's fog table has 128 entries and a palette bank has 256 entries. These are a few KB at most.
- **Cost on the SH-4.** Building one takes tens of thousands of cycles at most (estimate), a small fraction of a millisecond, once at load time.
- **On the ARM7.** About 10 instructions an entry, so about 7 ms for a 1,024-entry table. It would then cross the bus, 0.2 ms for 1 KB.
- **On the DSP.** A multiply-and-wrap step can run a random-number generator and write 64 words a sample, about 5.6 MB/s. That is faster than the bus can carry it.
- **Verdict.** No. The SH-4 builds these faster than the chip can deliver them.

### 3.8 Image filters and a shadow map on the DSP (killed by the bus, or no use at load time)

- **Per frame.** A 256 x 256 RGB565 map is 128 KB, more than the 83 KB a frame the bus can carry one way. The SH4DER-PVR page records the same finding: "a per-frame shadow map through sound RAM does not fit a frame" (ledger AICA-025). The shadow-map page (`01-shadow-map.md`) does the compare in the PVR, which needs no bus.
- **At load time.** A one-axis blur over a 128 x 128 map is about 12 to 15 ms of DSP time (SH4DER-PVR page, idea S1). The SH-4 can do that blur at load time in a similar time, so the chip gains nothing, and the result still has to cross the bus.
- **Verdict.** No.

### 3.9 A second display-list builder (impossible)

The ARM7 and the DSP cannot reach the PVR or the TA (tile accelerator), the unit that takes display lists. Only the SH-4 can write the display list. Moving a list's worth of data through sound RAM costs 28 to 32 ms for 158 KB. No.

### 3.10 A lookup service for sine, cosine and similar (no gain)

A TABLE-mode read can return a computed index in one step, but each result comes back to the SH-4 through a register read (up to 16 us stall) or a DMA. SH4ZAM's own sine and cosine take a handful of cycles. No.

## 4. Summary

| Job | Data in | Data out | Cost (estimate) | Verdict | Beside dc-audiolab |
|---|---|---|---|---|---|
| Cold store for textures and tables (3.1) | 1.7 MB at load | 5 MB/s DMA to video memory | no SH-4 time; 26 ms for 128 KB in the background | Yes | Yes, as it is; needs reserved sound RAM |
| Audio-driven visuals (3.2) | none | two 4-byte reads a frame | 32 us a frame at most | Yes | Yes from existing values; a dry tap needs 2 to 3 steps |
| Vertex transform on the DSP (3.3) | 30 KB a frame | 30 KB a frame | 12 ms of bus to save 0.3 ms | No | Takes all free steps |
| Particles on the DSP (3.4) | state stays inside | 18 KB a frame | 3.6 ms of bus to save under 0.5 ms | No | About 50 memory slots |
| Particles on the ARM7 (3.5) | few | 6 B a particle | about 900 at 60 Hz | Not worth it | Needs a combined driver |
| Decompression (3.6) | file data | file data | 35 to 70 times too slow | No | n/a |
| Noise, ramps, palettes, fog table (3.7) | none | 1 to 4 KB | SH-4 does it faster | No | n/a |
| Image filters and shadow map (3.8) | 128 KB | 128 KB | more than one frame of bus | No | n/a |
| Second display-list builder (3.9) | | | the chip cannot reach the TA | Impossible | n/a |
| Sine and cosine service (3.10) | | | register stalls | No | n/a |

## 5. Things to settle on a console before any chip job

| Question | Why it matters | Where it is open |
|---|---|---|
| Repeat the sound RAM to video memory DMA, at 4 KB, 32 KB and 128 KB, with a disc read running, with a PVR DMA running, and with the audio thread writing | The cold store (3.1) relies on one measured run | SH4DER-PVR ledger AICA-023, BUS-060 |
| Does a DMA from video memory to sound RAM work | Would let textures be evicted without a trip through main RAM | not measured |
| Does the DSP honour NOFL (a 16-bit word round trip through a DSP step) | Every non-audio use of the DSP needs exact 16-bit data | ledger AICA-115 |
| Does a muted DSP still compute and write | Decides whether a job can run silently beside the reverb | AICA-038 |
| Ring base unit, 2 KB or 8 KB | A wrong base writes a 64 KB lap over somebody else's sound RAM | AICA-034 |
| TABLE mode on the chip | Needed for a data window beside the ring | `wiki/modules/al-dsp.md:19` |
| ARM7 wait states and clock, with and without voices and SH-4 bus traffic | Every ARM7 number on this page rests on one loop | AICA-005, AICA-006 |
| Cost of a read of EFREG from the SH-4 inside a running frame | The audio-driven visuals (3.2) assume 1.6 us | not measured in a frame |

Any DSP probe has to follow dc-audiolab's rules: zero the program first, zero both rings, use one unique marker, and judge from ring data only (`wiki/methods/dsp-probe-safety.md:14-20`).

## 6. References

- dc-audiolab (`S:\Workspace\dc-homebrew\dc-audiolab`): `wiki/hardware/ledger-aica.md`, `wiki/modules/al-dsp.md`, `al-pool.md`, `al-shadow.md`, `wiki/methods/dsp-probe-safety.md`, `wiki/open-questions.md`, `wiki/status/maturity.md`, `docs/AUDIO.md`, `src/core/al_dsp.h`, `al_dsp.c`, `al_dsp_data.h`, `al_pool.h`, `al_mbox.h`, `aica_reg.h`, `tools/knockgen.py`.
- katam4ri (under dc-audiolab `third_party/katam4ri`): `LEDGER.md`, `THESIS.md` sections 5.4 and 7, `spike/arm7phys/README.md`, `spike/aicadsp/README.md`.
- AICAflow (under dc-audiolab `third_party/AICAflow`, also github.com/dfchil/AICAflow): `README.md`, `docs/dsp.md`, `docs/memory.md`, `docs/release-check.md`.
- ARM7fold (under dc-audiolab `third_party/ARM7fold`): `README.md`.
- SH4DER-PVR: `wiki/hardware/ledger-aica.md`, `wiki/hardware/ledger-bus-dma.md`, `wiki/research/sound-chip-precompute.md`.
- Sega Dreamcast development box system architecture document: sections 1.3, 2.6.6, 4.2, 4.2.1, 4.2.2, 8.4.5.
- Flycast: `core/hw/aica/dsp.cpp`, `dsp_interp.cpp`, `sgc_if.cpp`, `aica_if.cpp`; `core/hw/arm7/arm7.h`, `arm_mem.h`; `core/build.h`.
- MAME: `src/devices/sound/aicadsp.cpp`, `aica.cpp`.
- KallistiOS: `kernel/arch/dreamcast/include/dc/g2bus.h`, `hardware/g2bus.c`, `hardware/g2dma.c`, `sound/arm/aica_cmd_iface.h`.
