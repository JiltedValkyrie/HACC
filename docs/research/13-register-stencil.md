# Counting shadow volumes in a blend register

Holly's modifier volumes keep one bit per pixel: the parity of the volume faces in front of the nearest surface. That is the depth-pass method of page 07, and it needs SH-4 clipping and caps when the camera is inside a volume. This page describes a second way to mark shadow that counts faces behind the surface instead (depth-fail, as DOOM 3 does), using only translucent layers and the second accumulation buffer (ACC2). It is for programmers choosing a shadow method for a few casters, such as a character's own hulls.

## How it works

Holly blending cannot add or subtract a small number, but it can multiply what is in a buffer by the source colour or by itself. So the count is kept as a power of two.

1. **Start.** A layer over the receivers writes 128 into ACC2 (`ONE` / `ZERO`, destination ACC2).
2. **Halve on back faces.** Each shadow volume is drawn with front faces culled, depth compare `LESS` (only where the face lies behind the surface), blend `ZERO` / `DESTCOLOR` into ACC2. Each back face behind the surface halves the value.
3. **Double on front faces.** The same volume with back faces culled, same depth compare, blend `DESTCOLOR` / `ONE` into ACC2. Each front face behind the surface doubles the value.
4. **Use.** A pixel ends at `128 >> k`, where k is the number of volumes the pixel is inside. A pixel outside every volume keeps 128. To shade with it, multiply the lit picture by ACC2 and then by 2, so 128 gives full light and 64 or less gives shadow. (The probe below adds ACC2 to a black screen instead, to read the count itself.)

A volume that lies wholly behind the surface halves and then doubles, so it cancels. A volume the camera stands in has no front face in front of the camera, and its back face behind the surface still halves, so the camera inside a volume needs no cap.

## Measured on the console

Probe 16 (`probes/16_register_stencil`) draws a floor and four boxes. It checks seven regions with the camera outside and the same seven with the camera inside box A, reading each region back every frame for 1000 frames.

| Region | Expected | Result |
|---|---|---|
| Outside every box | 128 | Exact |
| Inside A, or inside B | 64 | Exact |
| Inside A and B | 32 | Exact |
| Inside A, B and C | 16 | Exact |
| Box D, wholly behind the floor | 128 | Exact |
| Inside A, with D behind | 64 | Exact |
| All of the above, camera inside A | Same values | Exact |

Every region matched on every frame: 0 mismatches.

**Cost: 10 ns per layer-pixel**, flat from 1 to 8 pairs of full-screen layers. A volume costs its halving layer plus its doubling layer, each over the pixels its faces cover. A volume covering 10 percent of a 640 x 480 screen costs about 2 x 30,720 x 10 ns = 0.6 ms of chip time.

## Limits and pitfalls

- **Seven halvings at most.** ACC2 is 8 bits, so after 7 halvings the value is 1 and an eighth makes it 0, which no doubling can undo. Every back face behind the surface counts, including those of volumes that lie wholly behind it, because all halving layers are drawn before any doubling layer. Keep the number of volumes behind any pixel at 7 or fewer.
- **The halving layers must all come before the doubling layers**, or a doubling can saturate at 255 before the halving it should cancel.
- **ACC2 is shared.** Anything else that keeps a value in ACC2 across these layers is overwritten.
- **Cost grows with screen area, not triangles.** Two layers per volume over every pixel its faces cover. For large volumes, such as a column's shadow down a corridor, the one-bit modifier volume is cheaper. This method suits small volumes, such as a character's own hulls, where the camera may be inside one.
