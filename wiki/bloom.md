# Screen bloom

Include `hacc/effects/post/bloom.h`. Use KallistiOS with double-buffered screen scenes,
RGB565, width 640 and a height up to 512. The texture stride register is shared by all
X32 textures. Reserve stride 640 for the lifetime of the video mode.

```c
static hacc_bloom_t bloom;

/* Once after pvr_init, while idle. Use the actual video height. */
bool ready = hacc_bloom_init(&bloom, 640, 360);

/* In the open screen translucent list, after at least one world frame. */
if (ready && previous_world_visible) {
    hacc_bloom_draw(&bloom, 44.0f, 0xffffffffu);
}
```

The draw call returns false if the state, stride or tint prevents a draw. Skip the call to
disable bloom. Reinitialise after a video mode change. There are no targets to free.
Reserve six consecutive depths starting at the supplied depth, with no other layers
interleaved. Reserve `HACC_BLOOM_ENTRIES` (362 records of 32 bytes) in the scene budget.

## Sampling

KOS selects the buffer for the preceding screen render. The CPU submits geometry while
that render may still be running. The normal KOS swap orders the screen renders.
Use the effect only in a screen scene with ordinary double buffering. Never sample the
active render destination or use a render-to-texture scene as the source.

The PVR texture view alternates two RGB565 pixels from each bank. Each screen row takes
two texture rows at stride 640. Nearest sampling selects one column from the required bank.
Bilinear filtering across a strip boundary could read the other bank.

Each 16-pixel span samples the preceding image at its two ends. Opposing vertex
colour gradients interpolate those samples in ACC2. Three layers subtract a per-channel
cutoff of about three eighths of the weighted range and clamp at zero. The last layer
adds ACC2 to the screen. With an explicit zero cutoff, `hacc_bloom_draw_cutoff` adds
the weighted samples directly in two layers.

The default covers the screen. For a known range of highlights, call
`hacc_bloom_set_rect` after initialisation with a half-open rectangle. Both horizontal
bounds must be multiples of 16, the width at least 32 and the height greater than 32.
Invalid bounds leave the current region unchanged. With a nonzero cutoff, the outer
third fades on all interior edges. Direct addition fades one horizontal span on each side
and leaves the top and bottom unfiltered. The horizontal filter can miss
highlights narrower than a span. It samples each row separately.

The RGB tint scales the effect up to half gain. The alpha byte is ignored. The preceding
frame includes any HUD and bloom it contained. Fade on camera turns and skip the first
world frame after menus or cuts. The gain limit reduces feedback but highlights can clip.
The kernel produces a short halo. Filtering precedes the cutoff, so tiny highlights can
fall below it.

## Checks

`make test-bloom-host` checks both banks at 640×360 and 640×480 and the post-process budget.
`make probe-bloom SHOT_DIR=...` builds `build/bloom.elf`. Supply a dcload screenshot folder.
Both bank captures should show dim red, white and green blocks on black. Check the white
block across the centre seam and look for stripes. Compare GPU times with bloom off and on.
The probe waits for screenshots outside the measured frames. The shader adds geometry,
tile list entries and fill work to the screen scene.
