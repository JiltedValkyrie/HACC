# Material blend textures

Run `py -3 probes/material_blend/bake.py` from the HACC root. It writes
`build/blend_baked.h` with 128 x 128 source albedos, the brick bump map, the
50/50 mix, and the studio environment map. All PVR albedos use RGB565,
twiddled order, and a mip chain.

`pbr_brick_128_albedo` and `pbr_stone_128_albedo` come from the existing HACC
material recipes. `pbr_brick_128_bump` keeps the brick surface bump for each
cube mode. `pbr_brick_stone_128_albedo` averages the decoded RGB565 brick and
stone texels at equal weight, then encodes the result as RGB565 with mips.
The averaging step does not rescale either source.

`pbr_studio_128_albedo` is a 128 x 128 sphere-map reflection texture. It has
a dark blue field, three soft white studio strips, and three small glints. Its
shape and colors come from `studio_environment` in `bake.py`. `studio_rgb`
stores the same decoded RGB565 map in row-major `uint32_t` values as
`0x00RRGGBB` for reflection lookup.

`blend_indices` stores one 8-bit palette index per texel in twiddled order.
`blend_rgb` stores 256 `0x00RRGGBB` colors from the decoded
`pbr_brick_stone_128_albedo`. `blend_normal` stores the matching 256 unit XYZ
brick normals as three floats each. Offline deterministic clustering uses all
six values (RGB and XYZ) to choose each shared palette entry.
For the current bake, color RMSE is 3.856 8-bit levels and maximum channel
error is 32.219 levels. Normal angular RMSE is 1.310 degrees and maximum
angular error is 16.107 degrees.

| Texture or lookup | Bytes used | Padded bytes |
| --- | ---: | ---: |
| Brick albedo | 43,696 | 43,712 |
| Stone albedo | 43,696 | 43,712 |
| Brick bump | 32,768 | 32,768 |
| Brick-stone mix albedo | 43,696 | 43,712 |
| Studio albedo | 43,696 | 43,712 |
| `studio_rgb` (RAM) | 65,536 | 65,536 |
| `blend_indices` | 16,384 | 16,384 |
| `blend_rgb` (RAM) | 1,024 | 1,024 |
| `blend_normal` (RAM) | 3,072 | 3,072 |
