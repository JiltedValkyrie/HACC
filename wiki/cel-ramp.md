# Cel ramp shading

Cel ramp shading gives a surface distinct shadow, midtone and highlight colours. The SH-4
calculates a light level at each vertex. The PVR interpolates that level across each triangle
and samples a small colour ramp for every pixel.

Contribution: [Evil Frenchie](https://github.com/JiltedValkyrie/HACC/pull/1).

Include [`hacc/hybrid/cel_ramp.h`](../include/hacc/hybrid/cel_ramp.h) directly. The main
`hacc/hacc.h` header omits this optional helper.

## Recommended starting settings

| Setting | Starting value |
| --- | --- |
| Ramp | 64 by 8 RGB565 texels, 1 KiB of VRAM |
| Filtering | Bilinear with both UV axes clamped |
| Band thresholds | `mid_thr = 0.34f`, `lit_thr = 0.72f` |
| Transition width | `soft = 0.0f` for the minimum one-texel transition |
| Vertex coordinates | Signed light level in `u`, `HACC_CEL_RAMP_V` in `v` |
| Normals and light | Unit vectors in the same coordinate space |
| Geometry | Smooth normals where bands should cross curved surfaces |
| Submission | KOSMOS Maths fast strips with verified PVR backface culling |
| Compiler | `-O2 -ffast-math -std=gnu11 -Wall -Wextra` |

The hen demo uses shadow `0x677797`, midtone `0xBCC9DD` and highlight `0xFFFFFF`. Adjust these
colours to suit the material. The thresholds use a light scale from zero to one.

Every transition spans at least `1/64` of that scale. Keep the outer transitions between the
first and last texel centres, `1/128` and `127/128`, to retain pure shadow and highlight texels.

A flat face with identical normals at every corner receives one light level. Adding more
triangles alone will not make bands cross that face. Use a curved mesh and smooth normals.

## Set up and draw

1. Build the colour samples with `hacc_cel_ramp_bands`, then call `hacc_cel_ramp_split`.
2. Allocate `HACC_CEL_RAMP_BYTES` of VRAM. Upload with `hacc_cel_ramp_load` during loading.
   Keep the source aligned to 32 bytes. Wait for the PVR before replacing a texture in use.
3. Compile the opaque header with `hacc_cel_ramp_compile_hdr`. Choose culling for the mesh's
   verified winding. The helper enables bilinear filtering, UV clamp and additive colour.
4. Calculate `hacc_cel_ramp_tint` once per surface colour. Use its `argb` and `oargb` values
   on the surface's vertices.
5. Supply `u = hacc_cel_ramp_u(normal, to_light)` and `v = HACC_CEL_RAMP_V` at each vertex.
   Preserve negative `u` values. The PVR clamps after interpolation, which keeps boundaries
   correctly placed on triangles that cross the light terminator.
6. Submit the existing mesh strips through the fast KOSMOS Maths path.

The ramp occupies the polygon's texture slot. This path suits materials with a solid base
colour. It uses one opaque pass and does not add an outline. Each ramp can be shared by
multiple objects and tinted for different surface colours.

## Reduce repeated lighting work

The shared ramp helper does not provide a lighting cache. The renderer must own the cache
and refresh it when its inputs change. The implementation in
[`birds.h`](../probes/cel_hens/birds.h) provides a worked example.

First, group vertices whose local normals are exactly equal in the representation used for
lighting. At import time, store the index of the first vertex with each normal. Compute its
rotated normal and light coordinate once, then copy the result to matching vertices. The
hen importer compares the signed-byte normal components written to the mesh, without an
approximate tolerance. Keep vertices separate where UVs or other attributes require it.

Second, retain the lighting results while the inputs remain unchanged. In the hen demo,
the directional light stays fixed and the rigid mesh only rotates through bearing and
peck angle. Those two angles therefore determine when lighting needs refreshing. Walking
changes the vertex positions without changing their light coordinates.

Use these refresh rules when adapting the cache.

- Refresh when the object rotates or the light direction changes.
- Refresh when animation, deformation or mesh replacement changes the local normals.
- Refresh when the normal transform changes, including changes to non-uniform scale.
- For a point or spot light, position can change the direction to the light. Include object
  and light movement in the refresh conditions, or calculate lighting per vertex again.
- A view-dependent rim or specular term also needs the camera direction in its cache inputs.
- Colour or ramp changes require refreshed tints or texture data as appropriate. Keep those
  updates separate from the normal and light-coordinate cache.

The rounded hen has 432 vertices and 186 distinct packed normals. Sharing them reduces the
normal transforms and dot products to 186 when lighting changes. An unchanged orientation
skips that lighting update entirely. Projection, mesh submission and PVR sampling still run.

## Measured result and how to compare

The hen demo showed roughly 20 to 30 percent less CPU time for preparing cel lighting on
real Dreamcast hardware. This is a scene-specific result from the renderer's lighting cache.
The shared `hacc_cel_ramp_u` routine and the PVR ramp sampling code remained unchanged.
This figure does not describe a whole-frame FPS improvement or a guaranteed saving elsewhere.

Build the probe with `make cel-hens` from a KallistiOS shell. Set `SH4DER_PVR_DIR` if the
dependency lives outside the default location. The demo starts with the cached path alone.
Press D-pad Left to enable the paired comparison and D-pad Up to toggle the metrics panel.

The comparison in [`metrics.h`](../probes/cel_hens/metrics.h) runs both paths on the same
eight poses, alternates execution order and averages 60 pairs. `OLD` and `NEW` show lighting
time in microseconds for all eight hens. `SAVE` shows the signed time and percentage saved.
Positive values indicate a reduction. Projection, shared trigonometry, PVR submission and
output comparison fall outside those timers.

The comparison checks ramp coordinates and feather normals after timing. A mismatch appears
on screen. The host test also matched 28,800 poses across 3,600 movement steps. Run equivalent
checks for the light types and animation used in the target scene.

Paired comparison adds CPU work because it executes both paths. Switch back to `NEW ONLY`
when measuring normal frame time. Keep the mesh, poses, ramp and compiler settings identical
when comparing implementations, and measure the result on hardware.
