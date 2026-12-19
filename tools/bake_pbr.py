#!/usr/bin/env python3
# HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
"""Bake the procedural texture sets of the PBR materials into one C header.

The tool needs no outside art: every texture comes from seeded noise, so the same command
always writes the same bytes. It makes, for brick, stone, ground and wood:

  - an albedo (colour) texture, VQ-compressed or plain RGB565, twiddled, with mipmaps,
  - a bump texture in the PowerVR bump format, twiddled, without mipmaps unless --mips is
    given,
  - a height texture for parallax layers: 16 height levels as a 4-bit palette index,
    twiddled, without mipmaps unless --height-mips is given. The program that draws the
    layers writes the palettes; none is baked here,

each at 256 x 256, 128 x 128 and 64 x 64, plus the two 64 x 64 tiles the ground multiplies in
and a 64 x 64 dome used to check which way the bump lighting faces.

Which size to load: by default the bump and height textures have no mipmaps, so a texture
drawn with more than about one texel to a screen pixel makes the chip read texels it then
throws away, and the texture cache misses on every pixel. Pick the size with pick_size():
the largest size whose texels per screen pixel, side * tiles_across / screen_pixels_across,
is at most 1. A cube face about 190 pixels across with the texture repeated 3 times across
it wants 64.

Usage:
    python tools/bake_pbr.py --out build/pbr_baked.h [--preview DIR]
        [--materials brick,stone,ground,wood] [--size 64|128|256|all] [--albedo vq|rgb565]
        [--bump-height] [--mips] [--height-mips]

Layouts, and where each was taken from:
  - Twiddled order (y in the low bit of each bit pair): tools/bake_tatooine.py,
    make_twiddle_table; the same order KallistiOS utils/vqenc/vqenc.c uses.
  - RGB565 mip chain (3 texels of padding, then 1 x 1 up to the full size):
    include/hacc/math/mip_blur.h and KallistiOS utils/pvrtex/pvr_texture.c, MipMapOffset.
  - VQ with mipmaps (2,048-byte codebook of 256 twiddled 2 x 2 blocks, one byte for the
    1 x 1 level, then one index a block for 2 x 2 up to the full size, each level twiddled):
    KallistiOS utils/pvrtex/pvr_texture.c, MipMapOffset with vq set, and
    utils/vqenc/vqenc.c, copy_codebook and save.
  - Bump and 4-bit mip chains (--mips, --height-mips): the RGB565 layout above, which
    probes/14_mip_bump_pal4/main.c (mip_offset, build_bump_chain, build_pal4_chain) ran on
    the chip; 4-bit chains use the same texel offsets at half a byte a texel.
  - Bump texel (elevation S in the high byte, direction R in the low byte):
    include/hacc/math/trig_bump.h, hacc_bump_pack_texel.
  - 4-bit palette index texture (two texels a byte in twiddled order, the first in the low
    four bits): KallistiOS utils/pvrtex/pvr_texture.c, the PT_PALETTE_4B case.
"""

import argparse
import math
import os
import struct
import sys
import zlib

import numpy as np

MATERIALS = ("brick", "stone", "ground", "wood")
SIZES = (256, 128, 64)
FULL = 256                 # every field is generated at this size, then halved for 128 and 64
MAX_TEXELS_PER_PIXEL = 1.0  # pick_size: at most this many texels to a screen pixel
TILE_SIDE = 64             # ground detail tile, ground macro tile and the dome
VALUES_PER_LINE = 12
ALIGN_BYTES = 32

VQ_CODES = 256
VQ_CODEBOOK_BYTES = VQ_CODES * 4 * 2
VQ_ITERATIONS = 14
MIP_PAD_TEXELS = 3

# Key light of the previews and of the albedo brightness correction: 50 degrees above the
# surface. Q is the light's direction round the texture, 256 steps to a turn.
KEY_ELEVATION_DEG = 50.0
PREVIEW_Q = 224            # light from the upper right of the picture
BUMP_LEVEL_MAX = 255.0

# Diffuse wrap factor h of each material (how much of the light depends on the bump).
WRAP_H = {"brick": 0.8, "stone": 0.7, "ground": 0.4, "wood": 0.45}
# Relief depth g of each material at 256 x 256.
RELIEF_G = {"brick": 4.0, "stone": 5.0, "ground": 3.5, "wood": 1.5}

GROUND_DETAIL_UV_SCALE = 4.0
GROUND_MACRO_UV_SCALE = 0.25
GROUND_BASE_GAIN = 1.25    # makes up for the detail and macro multiplies

AO_STRENGTH = 0.6
# Materials that darken their cavities less: their recesses get dark from the lighting.
AO_STRENGTH_OVERRIDE = {"stone": 0.2}
AO_BLUR_RADIUS = 4         # texels at 256 x 256
AO_DEPTH_GAIN = 2.0

SEEDS = {"brick": 1100, "stone": 2200, "ground": 3300, "wood": 4400}

# Brick: mortar joint width and the bevel round each brick, in texels at 256 x 256. The
# joint is wide enough that a parallax recess a little deeper than it still shows its floor.
BRICK_JOINT = 6
BRICK_BEVEL = 3.0

# Dry stone: rounded cobbles with wide, deep gaps between them.
STONE_CELLS = 5            # stones along one side of the tile, before merging
STONE_GAP = 0.055          # half the width of a gap, in cell widths
STONE_ROUND_RADIUS = 4     # texels at 256 x 256; larger rounds the stone corners more
STONE_ROUND_PASSES = 3
STONE_EDGE = 0.5           # level of the rounded stone mask where a stone ends
STONE_SHOULDER = 0.30      # cell widths from the edge of a stone to the top of its dome
STONE_FOOT = 0.18          # height of a stone at its edge, above the gap floor
STONE_TOP_MIN = 0.82       # each stone's top lies between this and 1
STONE_DENTS = 0.08         # depth of the small dents on a stone's face
STONE_GAP_COLOUR = (0.30, 0.27, 0.23)    # dark earth on the floor of the gaps
STONE_GAP_GRAIN = 0.25    # how much the earth's brightness varies
STONE_COLOURS = (
    (0.44, 0.44, 0.43),    # grey
    (0.36, 0.40, 0.46),    # blue-grey
    (0.37, 0.43, 0.37),    # green-grey
    (0.50, 0.38, 0.38),    # red-pink
    (0.48, 0.46, 0.35),    # yellowish
)

HEIGHT_LEVELS = 16         # levels in a height texture: one 4-bit palette index a texel


# ---------------------------------------------------------------------------------------
# Building blocks
# ---------------------------------------------------------------------------------------

def smoothstep(edge0, edge1, x):
    """0 below edge0, 1 above edge1, a smooth cubic rise between."""
    t = np.clip((x - edge0) / (edge1 - edge0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def lerp(a, b, t):
    return a + (b - a) * t


def pn(n, f, seed, fx=None):
    """Value noise, 0 to 1, n x n texels: an f x f grid of random values (fx columns if
    given), joined by cubic interpolation and wrapping at the edges so the result tiles."""
    fy = int(f)
    fx = int(fx if fx is not None else f)
    grid = np.random.default_rng(seed).random((fy, fx))
    u = (np.arange(n) + 0.5) * fx / n
    v = (np.arange(n) + 0.5) * fy / n
    x0 = np.floor(u).astype(int) % fx
    y0 = np.floor(v).astype(int) % fy
    x1 = (x0 + 1) % fx
    y1 = (y0 + 1) % fy
    tx = u - np.floor(u)
    ty = v - np.floor(v)
    tx = tx * tx * (3.0 - 2.0 * tx)
    ty = (ty * ty * (3.0 - 2.0 * ty))[:, None]
    top = lerp(grid[y0][:, x0], grid[y0][:, x1], tx)
    bottom = lerp(grid[y1][:, x0], grid[y1][:, x1], tx)
    return lerp(top, bottom, ty)


def fbm(n, f0, octaves, seed, x_stretch=1):
    """Sum of octaves of pn: frequency f0 * 2^j, weight 0.5^j, scaled back to 0 to 1.
    x_stretch divides the frequency along x, which stretches the pattern that way."""
    total = np.zeros((n, n))
    weight_sum = 0.0
    for j in range(octaves):
        f = f0 * (1 << j)
        weight = 0.5 ** j
        total += weight * pn(n, f, seed + 17 * j, fx=max(1, f // x_stretch))
        weight_sum += weight
    return total / weight_sum


def worley_cells(n, f, seed):
    """Distance from each texel to the nearest (F1) and second-nearest (F2) of the random
    points of a wrapping f x f grid, one point a cell, in cell widths, and the number of
    the cell (0 to f * f - 1) whose point is nearest."""
    points = np.random.default_rng(seed).random((f, f, 2))
    u = (np.arange(n) + 0.5) * f / n
    px, py = np.meshgrid(u, u)
    cx = np.floor(px).astype(int)
    cy = np.floor(py).astype(int)
    f1 = np.full((n, n), 1e9)
    f2 = np.full((n, n), 1e9)
    cell = np.zeros((n, n), dtype=np.int64)
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            gx = cx + dx
            gy = cy + dy
            point = points[gy % f, gx % f]
            d = np.hypot(gx + point[..., 0] - px, gy + point[..., 1] - py)
            f2 = np.minimum(f2, np.maximum(f1, d))
            cell = np.where(d < f1, (gy % f) * f + gx % f, cell)
            f1 = np.minimum(f1, d)
    return f1, f2, cell


def worley(n, f, seed):
    """F1 and F2 of worley_cells, without the cell numbers."""
    f1, f2, _ = worley_cells(n, f, seed)
    return f1, f2


def box_blur_wrap(field, radius):
    """Mean over a (2 radius + 1) square, wrapping at the edges."""
    total = np.zeros_like(field)
    for d in range(-radius, radius + 1):
        total += np.roll(field, d, axis=0)
    rows = total / (2 * radius + 1)
    total = np.zeros_like(field)
    for d in range(-radius, radius + 1):
        total += np.roll(rows, d, axis=1)
    return total / (2 * radius + 1)


def texels_per_pixel(side, tiles_across, screen_pixels_across):
    """How many texels of a side x side texture fall on one screen pixel when the texture
    repeats tiles_across times over something screen_pixels_across pixels wide."""
    return side * tiles_across / max(screen_pixels_across, 1e-9)


def pick_size(tiles_across, screen_pixels_across):
    """The largest baked size with at most MAX_TEXELS_PER_PIXEL texels to a screen pixel at
    the expected on-screen width, or the smallest size when even that one is too dense."""
    for side in SIZES:
        if texels_per_pixel(side, tiles_across, screen_pixels_across) <= MAX_TEXELS_PER_PIXEL:
            return side
    return SIZES[-1]


def halve(field):
    """Average each 2 x 2 block. Works on a height field or an RGB picture."""
    return 0.25 * (field[0::2, 0::2] + field[1::2, 0::2] + field[0::2, 1::2] +
                   field[1::2, 1::2])


def resize_to(field, n):
    while field.shape[0] > n:
        field = halve(field)
    return field


# ---------------------------------------------------------------------------------------
# Bump encoding and lighting
# ---------------------------------------------------------------------------------------

def normals_from_height(height, g):
    """Surface normals of a wrapping height field. g is the relief depth for a 256-texel
    tile; a smaller tile of the same pattern gets the same slopes."""
    n = height.shape[0]
    scale = g * n / FULL
    dx = 0.5 * (np.roll(height, -1, axis=1) - np.roll(height, 1, axis=1))
    dy = 0.5 * (np.roll(height, -1, axis=0) - np.roll(height, 1, axis=0))
    nx = -scale * dx
    ny = -scale * dy
    nz = np.ones_like(height)
    length = np.sqrt(nx * nx + ny * ny + nz * nz)
    return nx / length, ny / length, nz / length


def encode_bump(nx, ny, nz):
    """Normals to 16-bit bump texels: S = elevation of the normal above the surface in the
    high byte (255 stands straight out), R = the direction it leans in the low byte, 256
    steps to a turn from the texture's u axis towards its v axis (v runs down the image)."""
    s = np.rint(np.arcsin(np.clip(nz, 0.0, 1.0)) * 255.0 / (math.pi / 2.0)).astype(np.int64)
    r = np.rint(np.arctan2(ny, nx) * 256.0 / (2.0 * math.pi)).astype(np.int64) % 256
    flat = (np.abs(nx) < 1e-9) & (np.abs(ny) < 1e-9)
    r = np.where(flat, 0, r)
    return ((s << 8) | r).astype(np.uint16)


def diffuse_word(h, elevation_deg=KEY_ELEVATION_DEG):
    """K1, K2, K3 of the diffuse light word for wrap factor h: level = (1 - h) + h N.L."""
    e = math.radians(elevation_deg)
    k1 = int(round(255.0 * (1.0 - h)))
    k2 = int(round(255.0 * h * math.sin(e)))
    k3 = int(round(255.0 * h * math.cos(e)))
    return k1, k2, k3


def face_on_level(h):
    """Brightness the diffuse word gives a flat, face-on texel, 0 to 1."""
    k1, k2, _ = diffuse_word(h)
    return (k1 + k2) / 255.0


def bump_level(texels, k1, k2, k3, q):
    """The chip's formula K1 + K2 sin S + K3 cos S cos(R - Q), clamped to 0..255."""
    s = (texels >> 8).astype(np.float64) * (math.pi / 2.0) / 255.0
    r = (texels & 0xFF).astype(np.float64)
    angle = (r - q) * (2.0 * math.pi / 256.0)
    level = k1 + k2 * np.sin(s) + k3 * np.cos(s) * np.cos(angle)
    return np.clip(level, 0.0, BUMP_LEVEL_MAX)


# ---------------------------------------------------------------------------------------
# Material recipes. Each returns a height field (0 to 1) and an RGB colour field (0 to 1),
# both 256 x 256 and tiling.
# ---------------------------------------------------------------------------------------

def recipe_brick(seed):
    n = FULL
    brick_w, brick_h, joint, bevel = 64, 32, BRICK_JOINT, BRICK_BEVEL
    y, x = np.mgrid[0:n, 0:n]
    row = y // brick_h
    shifted = (x + (row % 2) * (brick_w // 2)) % n
    col = shifted // brick_w
    xs = shifted % brick_w
    ys = y % brick_h
    half = joint // 2
    edge = np.minimum(np.minimum(xs - half, brick_w - 1 - half - xs),
                      np.minimum(ys - half, brick_h - 1 - half - ys)) + 0.5
    face = np.clip(edge / bevel, 0.0, 1.0)
    on_brick = edge > 0.0
    height = 0.1 + 0.9 * face
    height = height + np.where(on_brick, 0.08 * (fbm(n, 64, 3, seed) - 0.5), 0.0)
    height = np.clip(height, 0.0, 1.0)

    shade = np.random.default_rng(seed + 1).random((n // brick_h, n // brick_w))[row, col]
    light = np.array([0.55, 0.22, 0.15])
    dark = np.array([0.42, 0.17, 0.12])
    brick = lerp(dark, light, shade[..., None]) * (0.92 + 0.16 * pn(n, 64, seed + 2))[..., None]
    mortar = np.array([0.62, 0.60, 0.55]) * (0.88 + 0.24 * pn(n, 128, seed + 3))[..., None]
    colour = np.where(on_brick[..., None], brick, mortar)
    return height, colour


def stone_dome(f1, f2):
    """How far each texel is up its stone's dome, 0 at the stone's edge to 1 on top, and
    whether it is on a stone at all. Blurring the hard cell shapes and cutting the result
    again rounds their corners."""
    edge = 0.5 * (f2 - f1)                      # distance to the cell's edge, cell widths
    soft = np.where(edge > STONE_GAP, 1.0, 0.0)
    for _ in range(STONE_ROUND_PASSES):
        soft = box_blur_wrap(soft, STONE_ROUND_RADIUS)
    on_stone = soft > STONE_EDGE
    inner = np.clip((edge - STONE_GAP) / STONE_SHOULDER, 0.0, 1.0)
    corner = np.clip((soft - STONE_EDGE) / (1.0 - STONE_EDGE), 0.0, 1.0)
    rise = np.where(on_stone, np.minimum(inner, corner), 0.0)
    return np.sqrt(1.0 - (1.0 - rise) ** 2), on_stone


def recipe_stone(seed):
    """Rounded cobbles of varied size and colour, domed, with wide gaps at height 0."""
    n = FULL
    f1, f2, cell = worley_cells(n, STONE_CELLS, seed)
    dome, on_stone = stone_dome(f1, f2)
    rng = np.random.default_rng(seed + 1)
    stones = STONE_CELLS * STONE_CELLS
    top = lerp(STONE_TOP_MIN, 1.0, rng.random(stones))[cell]
    dents = STONE_DENTS * (fbm(n, 16, 3, seed + 2) - 0.5) * dome
    face = STONE_FOOT + (top - STONE_FOOT - 0.5 * STONE_DENTS) * dome + dents
    height = np.clip(np.where(on_stone, face, 0.0), 0.0, 1.0)

    pick = rng.permutation(stones) % len(STONE_COLOURS)
    tone = 0.88 + 0.24 * rng.random(stones)
    base = np.array(STONE_COLOURS)[pick[cell]] * tone[cell][..., None]
    # Mottled grain: broad blotches, fine speckle and a few pale flecks.
    blotch = fbm(n, 12, 3, seed + 3)
    speckle = pn(n, 128, seed + 4)
    flecks = smoothstep(0.80, 0.95, pn(n, 96, seed + 5))
    grain = 0.75 + 0.35 * blotch + 0.20 * (speckle - 0.5)
    stone = base * grain[..., None] + 0.10 * flecks[..., None]
    earth_grain = 1.0 + STONE_GAP_GRAIN * (fbm(n, 32, 3, seed + 6) - 0.5)
    earth = np.array(STONE_GAP_COLOUR) * earth_grain[..., None]
    colour = np.where(on_stone[..., None], stone, earth)
    return height, np.clip(colour, 0.0, 1.0)


def recipe_ground(seed):
    n = FULL
    f1, _ = worley(n, 24, seed)
    # Pebbles lie in patches, not evenly, so the tile does not read as a dot pattern.
    patch = smoothstep(0.38, 0.62, fbm(n, 4, 3, seed + 3))
    pebble = smoothstep(0.0, 1.0, 1.0 - np.clip(f1, 0.0, 1.0)) * patch
    height = 0.6 * fbm(n, 6, 4, seed + 1) + 0.4 * pebble
    ramp = fbm(n, 6, 4, seed + 2)
    light = np.array([0.36, 0.26, 0.17])
    dark = np.array([0.24, 0.17, 0.11])
    grey = np.array([0.44, 0.41, 0.36])
    colour = lerp(dark, light, ramp[..., None])
    colour = lerp(colour, grey, (0.75 * smoothstep(0.5, 0.9, pebble))[..., None])
    return height, colour * GROUND_BASE_GAIN


def recipe_wood(seed):
    n = FULL
    rings = 9
    y = (np.arange(n) + 0.5)[:, None] * np.ones((1, n))
    v = y + 14.0 * fbm(n, 4, 3, seed)
    p = (v * rings / n) % 1.0
    drop_at = 0.85
    shaped = np.where(p < drop_at, (p / drop_at) ** 1.6, (1.0 - p) / (1.0 - drop_at))
    pores = fbm(n, 32, 3, seed + 1, x_stretch=8)
    height = np.clip(0.6 * shaped + 0.2 * pores, 0.0, 1.0)
    early = np.array([0.62, 0.43, 0.24])
    late = np.array([0.36, 0.22, 0.11])
    streak = fbm(n, 64, 2, seed + 2, x_stretch=16)
    colour = lerp(early, late, shaped[..., None]) * (0.9 + 0.2 * streak)[..., None]
    return height, colour


RECIPES = {"brick": recipe_brick, "stone": recipe_stone, "ground": recipe_ground,
           "wood": recipe_wood}


def shade_albedo(height, colour, h, ao_strength=AO_STRENGTH):
    """Albedo steps 1 and 2: darken the cavities by ao_strength (0 none, 1 full), then divide
    by the brightness the diffuse word gives a face-on texel, so the lit result keeps the
    intended brightness."""
    radius = max(1, AO_BLUR_RADIUS * height.shape[0] // FULL)
    below = np.maximum(box_blur_wrap(height, radius) - height, 0.0)
    ao = np.clip(1.0 - AO_DEPTH_GAIN * below, 0.0, 1.0)
    shaded = colour * lerp(1.0, ao, ao_strength)[..., None]
    return np.clip(shaded / face_on_level(h), 0.0, 1.0)


def ground_tiles(seed):
    """The two 64 x 64 tiles the ground multiplies in: fine grain and slow colour drift."""
    n = TILE_SIDE
    grain = 0.6 + 0.4 * fbm(n, 16, 3, seed + 10)
    detail = np.repeat(grain[..., None], 3, axis=2)
    macro = np.stack([0.75 + 0.25 * fbm(n, 3, 3, seed + 20 + c) for c in range(3)], axis=2)
    return detail, macro


def dome_normals(n):
    """A hemisphere: the normal leans outwards from the centre and lies flat at the rim."""
    c = (np.arange(n) + 0.5) * 2.0 / n - 1.0
    x, y = np.meshgrid(c, c)
    r2 = x * x + y * y
    inside = r2 < 1.0
    nz = np.where(inside, np.sqrt(np.clip(1.0 - r2, 0.0, 1.0)), 1.0)
    return np.where(inside, x, 0.0), np.where(inside, y, 0.0), nz


# ---------------------------------------------------------------------------------------
# Texture encoders
# ---------------------------------------------------------------------------------------

def make_twiddle_table(side):
    """For each texel in row order, its index in the PowerVR twiddled order."""
    bits = int(round(math.log2(side)))
    coords = np.arange(side * side, dtype=np.uint32)
    x = coords & (side - 1)
    y = coords >> bits
    idx = np.zeros_like(coords)
    for b in range(bits):
        idx |= ((y >> b) & 1) << (2 * b)
        idx |= ((x >> b) & 1) << (2 * b + 1)
    return idx


def twiddle(values):
    """Reorder a square array from row order to twiddled order."""
    side = values.shape[0]
    flat = values.reshape(-1)
    out = np.empty_like(flat)
    out[make_twiddle_table(side)] = flat
    return out


def dither_channel(channel, levels):
    """Error-diffusion (Floyd-Steinberg) quantising of one 0..1 channel to levels codes."""
    height, width = channel.shape
    rows = channel.tolist()
    top = levels - 1
    out = np.empty((height, width), dtype=np.uint16)
    for y in range(height):
        row = rows[y]
        below = rows[y + 1] if y + 1 < height else None
        codes = [0] * width
        for x in range(width):
            value = row[x]
            code = int(value * top + 0.5)
            code = 0 if code < 0 else (top if code > top else code)
            codes[x] = code
            err = value - code / top
            if x + 1 < width:
                row[x + 1] += err * 0.4375
            if below is not None:
                if x > 0:
                    below[x - 1] += err * 0.1875
                below[x] += err * 0.3125
                if x + 1 < width:
                    below[x + 1] += err * 0.0625
        out[y] = codes
    return out


def to_rgb565(rgb, dither=True):
    """A 0..1 RGB picture to row-order RGB565 texels."""
    if dither:
        r = dither_channel(rgb[..., 0], 32)
        g = dither_channel(rgb[..., 1], 64)
        b = dither_channel(rgb[..., 2], 32)
    else:
        r = np.rint(np.clip(rgb[..., 0], 0, 1) * 31).astype(np.uint16)
        g = np.rint(np.clip(rgb[..., 1], 0, 1) * 63).astype(np.uint16)
        b = np.rint(np.clip(rgb[..., 2], 0, 1) * 31).astype(np.uint16)
    return ((r << 11) | (g << 5) | b).astype(np.uint16)


def rgb565_to_float(texels):
    """Row-order RGB565 texels back to a 0..1 RGB picture, as the chip widens them."""
    r5 = (texels >> 11) & 31
    g6 = (texels >> 5) & 63
    b5 = texels & 31
    r = ((r5 << 3) | (r5 >> 2)) / 255.0
    g = ((g6 << 2) | (g6 >> 4)) / 255.0
    b = ((b5 << 3) | (b5 >> 2)) / 255.0
    return np.stack([r, g, b], axis=-1)


def mip_levels(rgb):
    """The picture and every halved copy of it down to 1 x 1, smallest first."""
    levels = [rgb]
    while levels[-1].shape[0] > 1:
        levels.append(halve(levels[-1]))
    return levels[::-1]


def encode_rgb565_mips(rgb):
    """Twiddled RGB565 with mipmaps: 3 texels of padding, then 1 x 1 up to the full size.
    Returns the uint16 texels and the top level as the chip will show it."""
    parts = []
    shown = None
    for level in mip_levels(rgb):
        texels = to_rgb565(level, dither=level.shape[0] > 2)
        parts.append(twiddle(texels))
        shown = rgb565_to_float(texels)
    pad = np.full(MIP_PAD_TEXELS, parts[0][0], dtype=np.uint16)
    return np.concatenate([pad] + parts), shown


def blocks_of(rgb):
    """A picture as one 12-value row per 2 x 2 block: its four texels in the order
    (0,0), (0,1), (1,0), (1,1) as (x, y), which is the twiddled order inside a block."""
    a = rgb[0::2, 0::2]
    b = rgb[1::2, 0::2]
    c = rgb[0::2, 1::2]
    d = rgb[1::2, 1::2]
    side = a.shape[0]
    return np.concatenate([a, b, c, d], axis=2).reshape(side * side, 12)


def nearest_code(blocks, codebook):
    """Index of the closest codebook entry for every block."""
    d = ((blocks * blocks).sum(axis=1)[:, None] + (codebook * codebook).sum(axis=1)[None, :]
         - 2.0 * blocks @ codebook.T)
    return d.argmin(axis=1), d.min(axis=1)


def train_codebook(blocks, seed):
    """256 representative 2 x 2 blocks, by k-means from a seeded start."""
    rng = np.random.default_rng(seed)
    codebook = blocks[rng.choice(len(blocks), VQ_CODES, replace=False)].copy()
    for _ in range(VQ_ITERATIONS):
        index, dist = nearest_code(blocks, codebook)
        counts = np.bincount(index, minlength=VQ_CODES)
        sums = np.zeros_like(codebook)
        np.add.at(sums, index, blocks)
        used = counts > 0
        codebook[used] = sums[used] / counts[used][:, None]
        empty = np.flatnonzero(~used)
        if len(empty):
            worst = np.argsort(dist)[::-1][:len(empty)]
            codebook[empty] = blocks[worst]
    return codebook


def encode_vq_mips(rgb, seed):
    """VQ, twiddled, with mipmaps: the codebook, one byte for the 1 x 1 level, then one
    index a 2 x 2 block for every level from 2 x 2 up, each level twiddled. Returns the
    bytes and the top level as the chip will show it."""
    codebook = train_codebook(blocks_of(rgb), seed)
    code565 = to_rgb565(codebook.reshape(VQ_CODES, 4, 3), dither=False)
    shown_codes = rgb565_to_float(code565).reshape(VQ_CODES, 12)
    out = [code565.astype("<u2").tobytes()]
    shown = None
    for level in mip_levels(rgb):
        side = level.shape[0]
        if side == 1:
            # The 1 x 1 level shows the first texel of the entry it names.
            d = ((shown_codes[:, 0:3] - level.reshape(1, 3)) ** 2).sum(axis=1)
            out.append(bytes([int(d.argmin())]))
            continue
        index, _ = nearest_code(blocks_of(level), shown_codes)
        half = side // 2
        out.append(twiddle(index.reshape(half, half).astype(np.uint8)).tobytes())
        if side == rgb.shape[0]:
            texels = shown_codes[index].reshape(half, half, 4, 3)
            shown = np.zeros((side, side, 3))
            shown[0::2, 0::2] = texels[:, :, 0]
            shown[1::2, 0::2] = texels[:, :, 1]
            shown[0::2, 1::2] = texels[:, :, 2]
            shown[1::2, 1::2] = texels[:, :, 3]
    return np.frombuffer(b"".join(out), dtype=np.uint8).copy(), shown


def height_levels(height):
    """A height field as whole levels 0 to HEIGHT_LEVELS - 1. The field's lowest point
    becomes level 0 and its highest the top level, so every texture uses the full range."""
    low = height.min()
    span = max(height.max() - low, 1e-9)
    top = HEIGHT_LEVELS - 1
    return np.rint((height - low) * (top / span)).astype(np.uint8)


def pack_pal4(levels):
    """Row-order 4-bit palette indices to twiddled bytes: two texels a byte, the first of
    each pair in the low four bits."""
    ordered = twiddle(levels.astype(np.uint8))
    return (ordered[0::2] | (ordered[1::2] << 4)).astype(np.uint8)


def unpack_pal4(packed, side):
    """The row-order indices a packed 4-bit texture holds, as the chip reads them."""
    count = side * side
    ordered = np.empty(count, dtype=np.uint8)
    ordered[0::2] = packed[:count // 2] & 0x0F
    ordered[1::2] = packed[:count // 2] >> 4
    return ordered[make_twiddle_table(side)].reshape(side, side)


# Height levels in a bump-format height texture, which the parallax stage's bump compare
# (hacc_pbr_pom_t.compare = HACC_PBR_POM_COMPARE_BUMP) reads.
BUMP_HEIGHT_LEVELS = 128

# The height level the chip gives each elevation angle S, as measured. The same table as
# hacc_pbr_pom_bump_height_of_s in include/hacc/effects/material/pbr_material.h: keep the
# two identical.
BUMP_HEIGHT_OF_S = np.array([
      0,   1,   2,   3,   4,   5,   6,   7,   7,   8,   9,  10,  11,  12,  13,  14,
     14,  15,  16,  17,  18,  19,  20,  21,  21,  22,  23,  24,  25,  26,  27,  28,
     28,  29,  30,  31,  31,  32,  33,  34,  34,  35,  36,  37,  38,  39,  39,  40,
     40,  41,  42,  43,  44,  45,  45,  46,  46,  47,  48,  49,  49,  50,  51,  52,
     52,  53,  53,  54,  55,  56,  56,  57,  57,  58,  59,  60,  60,  61,  62,  62,
     62,  63,  64,  65,  65,  66,  67,  67,  67,  68,  69,  69,  70,  71,  71,  72,
     72,  73,  73,  74,  74,  75,  76,  76,  76,  77,  78,  78,  79,  79,  80,  80,
     80,  81,  82,  82,  83,  83,  84,  84,  84,  85,  85,  86,  86,  87,  87,  88,
     88,  89,  89,  90,  90,  91,  91,  92,  93,  93,  94,  94,  95,  95,  96,  96,
     97,  97,  98,  98,  99,  99, 100, 100, 101, 101, 102, 102, 102, 103, 103, 104,
    104, 105, 105, 106, 106, 106, 107, 107, 108, 108, 109, 109, 109, 110, 110, 110,
    111, 111, 112, 112, 112, 113, 113, 113, 114, 114, 114, 115, 115, 115, 115, 116,
    116, 117, 117, 117, 117, 118, 118, 118, 119, 119, 119, 120, 120, 120, 120, 120,
    121, 121, 121, 122, 122, 122, 122, 122, 123, 123, 123, 123, 123, 124, 124, 124,
    124, 125, 125, 125, 125, 125, 125, 125, 126, 126, 126, 126, 126, 126, 126, 126,
    127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127,
], dtype=np.uint8)

# The S code of each height level: the smallest S whose measured level reaches it.
S_OF_BUMP_HEIGHT = np.searchsorted(BUMP_HEIGHT_OF_S, np.arange(BUMP_HEIGHT_LEVELS),
                                   side="left").astype(np.uint16)


def bump_height_levels(height):
    """A height field as whole levels 0 to BUMP_HEIGHT_LEVELS - 1: the lowest point is 0,
    the highest the top level."""
    low = height.min()
    span = max(height.max() - low, 1e-9)
    top = BUMP_HEIGHT_LEVELS - 1
    return np.rint((height - low) * (top / span)).astype(np.uint8)


def encode_bump_height(levels):
    """Row-order height levels to 16-bit bump texels: S (upper byte) holds the level, R is 0."""
    return (S_OF_BUMP_HEIGHT[levels].astype(np.uint16) << 8).astype(np.uint16)


def pad_to_align(values):
    """Pad an array with zeros so its byte size is a multiple of 32."""
    item = values.dtype.itemsize
    extra = (-len(values) * item) % ALIGN_BYTES
    if extra == 0:
        return values
    return np.concatenate([values, np.zeros(extra // item, dtype=values.dtype)])


# ---------------------------------------------------------------------------------------
# Baking
# ---------------------------------------------------------------------------------------

class Texture:
    """One baked texture: the padded array that goes in the header and what describes it."""

    def __init__(self, name, values, side, fmt, mips, used_bytes):
        self.name = name
        self.values = pad_to_align(values)
        self.side = side
        self.fmt = fmt
        self.mips = mips
        self.used_bytes = used_bytes          # bytes the chip reads, before padding

    @property
    def padded_bytes(self):
        return len(self.values) * self.values.dtype.itemsize


FMT_VQ = "(PVR_TXRFMT_RGB565 | PVR_TXRFMT_VQ_ENABLE | PVR_TXRFMT_TWIDDLED)"
FMT_565 = "(PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED)"
FMT_BUMP = "(PVR_TXRFMT_BUMP | PVR_TXRFMT_TWIDDLED)"
FMT_PAL4 = "(PVR_TXRFMT_PAL4BPP | PVR_TXRFMT_TWIDDLED)"


def bake_albedo(name, rgb, albedo_format, seed):
    if albedo_format == "vq":
        values, shown = encode_vq_mips(rgb, seed)
        fmt = FMT_VQ
    else:
        values, shown = encode_rgb565_mips(rgb)
        fmt = FMT_565
    used = len(values) * values.dtype.itemsize
    return Texture(name, values, rgb.shape[0], fmt, True, used), shown


def normal_mip_levels(normals):
    """The normals and every halved copy down to 1 x 1, smallest first. Each level averages
    the 2 x 2 normals above it and scales the result back to unit length, so a rough patch
    flattens as it shrinks, the way its lighting averages on screen."""
    nx, ny, nz = normals
    levels = [(nx, ny, nz)]
    while nx.shape[0] > 1:
        nx, ny, nz = halve(nx), halve(ny), halve(nz)
        length = np.maximum(np.sqrt(nx * nx + ny * ny + nz * nz), 1e-12)
        nx, ny, nz = nx / length, ny / length, nz / length
        levels.append((nx, ny, nz))
    return levels[::-1]


def mip_chain(parts, dtype):
    """Twiddled mip levels (smallest first) as one chain: MIP_PAD_TEXELS texels of padding
    holding the 1 x 1 value, then each level where the one before ends. The same layout as
    probes/14_mip_bump_pal4/main.c, mip_offset, which ran on the chip."""
    pad = np.full(MIP_PAD_TEXELS, parts[0][0], dtype=dtype)
    return np.concatenate([pad] + [part.astype(dtype) for part in parts])


def mip_chain_texels(side):
    """Texels in a whole mip chain of a side x side texture, padding included."""
    count = MIP_PAD_TEXELS
    while side >= 1:
        count += side * side
        side //= 2
    return count


def bake_bump(name, normals, mips=False):
    """The bump texture of a set of normals, and its top level in row order. With mips, the
    texture is a whole twiddled mip chain (see normal_mip_levels and mip_chain)."""
    texels = encode_bump(*normals)
    side = texels.shape[0]
    if not mips:
        return Texture(name, twiddle(texels), side, FMT_BUMP, False, side * side * 2), texels
    parts = [twiddle(encode_bump(*level)) for level in normal_mip_levels(normals)]
    chain = mip_chain(parts, np.uint16)
    return Texture(name, chain, side, FMT_BUMP, True, len(chain) * 2), texels


def height_mip_levels(height):
    """Height levels for every mip level, smallest first. Each level halves the field and is
    quantised against the full-size field's range, so a level index means the same height in
    every mip level."""
    low = height.min()
    span = max(height.max() - low, 1e-9)
    top = HEIGHT_LEVELS - 1
    fields = mip_levels(height)
    return [np.rint((f - low) * (top / span)).astype(np.uint8) for f in fields]


def pack_pal4_chain(texels):
    """4-bit indices already in chain order to bytes: two texels a byte, the first of each
    pair in the low four bits."""
    return (texels[0::2] | (texels[1::2] << 4)).astype(np.uint8)


def bake_height(name, height, mips=False):
    """The 4-bit height texture of a height field, and its levels in row order. With mips,
    the texture is a whole twiddled mip chain at half a byte a texel. Probe 14 checked levels
    6, 5 and 4 of such a chain on the chip; levels 3 to 0 (8 x 8 and smaller) are not checked
    there."""
    levels = height_levels(height)
    side = levels.shape[0]
    if not mips:
        return Texture(name, pack_pal4(levels), side, FMT_PAL4, False, side * side // 2), levels
    parts = [twiddle(level) for level in height_mip_levels(height)]
    chain = pack_pal4_chain(mip_chain(parts, np.uint8))
    return Texture(name, chain, side, FMT_PAL4, True, len(chain)), levels


def bake_bump_height(name, height):
    """The bump-format height texture of a height field (twiddled, no mipmaps), and its
    levels in row order."""
    levels = bump_height_levels(height)
    side = levels.shape[0]
    texels = encode_bump_height(levels)
    return Texture(name, twiddle(texels), side, FMT_BUMP, False, side * side * 2), levels


def bake_material(material, sizes, albedo_format, bump_height=False, mips=False,
                  height_mips=False):
    """Bake one material at every wanted size. Returns its textures and preview sheets.
    With bump_height set, each size also gets a bump-format height texture (_bheight).
    mips gives the bump texture a mip chain, height_mips the 4-bit height texture."""
    seed = SEEDS[material]
    height_full, colour_full = RECIPES[material](seed)
    h = WRAP_H[material]
    ao = AO_STRENGTH_OVERRIDE.get(material, AO_STRENGTH)
    textures = []
    sheets = {}
    for n in sizes:
        height = resize_to(height_full, n)
        colour = resize_to(colour_full, n)
        albedo, shown = bake_albedo(f"pbr_{material}_{n}_albedo",
                                    shade_albedo(height, colour, h, ao), albedo_format, seed + n)
        bump, texels = bake_bump(f"pbr_{material}_{n}_bump",
                                 normals_from_height(height, RELIEF_G[material]), mips)
        relief, levels = bake_height(f"pbr_{material}_{n}_height", height, height_mips)
        textures += [albedo, bump, relief]
        if bump_height:
            bheight, _ = bake_bump_height(f"pbr_{material}_{n}_bheight", height)
            textures.append(bheight)
        sheets[f"{material}_{n}"] = preview_sheet(shown, texels, h)
        sheets[f"{material}_{n}_height"] = height_picture(levels)
    return textures, sheets


def bake_ground_tiles():
    detail, macro = ground_tiles(SEEDS["ground"])
    out = []
    for name, rgb in (("pbr_ground_detail", detail), ("pbr_ground_macro", macro)):
        values, _ = encode_rgb565_mips(rgb)
        out.append(Texture(name, values, TILE_SIDE, FMT_565, True, len(values) * 2))
    return out


# ---------------------------------------------------------------------------------------
# Previews
# ---------------------------------------------------------------------------------------

def write_png(path, rgb):
    """Write a 0..1 RGB picture as an 8-bit PNG."""
    data = np.rint(np.clip(rgb, 0.0, 1.0) * 255.0).astype(np.uint8)
    height, width, _ = data.shape
    raw = b"".join(b"\x00" + data[y].tobytes() for y in range(height))

    def chunk(tag, body):
        crc = zlib.crc32(tag + body) & 0xFFFFFFFF
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", crc)

    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
                chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def bump_as_normal_map(texels):
    """The bump texels decoded and shown the way a normal map is usually coloured."""
    s = (texels >> 8).astype(np.float64) * (math.pi / 2.0) / 255.0
    r = (texels & 0xFF).astype(np.float64) * (2.0 * math.pi / 256.0)
    nx = np.cos(s) * np.cos(r)
    ny = np.cos(s) * np.sin(r)
    nz = np.sin(s)
    return np.stack([0.5 + 0.5 * nx, 0.5 + 0.5 * ny, 0.5 + 0.5 * nz], axis=2)


def preview_sheet(albedo, texels, h):
    """Four pictures side by side: the albedo as the chip shows it, the bump as a normal
    map, the bump lit by the key light, and the albedo times that light."""
    k1, k2, k3 = diffuse_word(h)
    level = bump_level(texels, k1, k2, k3, PREVIEW_Q) / 255.0
    grey = np.repeat(level[..., None], 3, axis=2)
    return np.concatenate([albedo, bump_as_normal_map(texels), grey, albedo * grey], axis=1)


def height_picture(levels):
    """The height levels as a grey picture, level 0 black and the top level white."""
    grey = levels.astype(np.float64) / (HEIGHT_LEVELS - 1)
    return np.repeat(grey[..., None], 3, axis=2)


# ---------------------------------------------------------------------------------------
# Header
# ---------------------------------------------------------------------------------------

def emit_array(lines, tex):
    ctype = "uint8_t" if tex.values.dtype == np.uint8 else "uint16_t"
    digits = 2 if ctype == "uint8_t" else 4
    lines.append(f"static const {ctype} {tex.name}[{len(tex.values)}]")
    lines.append("    __attribute__((aligned(32), unused)) = {")
    values = tex.values.tolist()
    for i in range(0, len(values), VALUES_PER_LINE):
        chunk = ", ".join(f"0x{v:0{digits}x}" for v in values[i:i + VALUES_PER_LINE])
        lines.append(f"    {chunk},")
    lines.append("};")
    lines.append("")


def emit_texture_constants(lines, tex):
    upper = tex.name.upper()
    lines.append(f"#define {upper}_W     {tex.side}")
    lines.append(f"#define {upper}_H     {tex.side}")
    lines.append(f"#define {upper}_FMT   {tex.fmt}")
    lines.append(f"#define {upper}_MIPS  {1 if tex.mips else 0}")
    lines.append(f"#define {upper}_BYTES {tex.padded_bytes}u")
    lines.append("")


def write_header(path, textures, materials, command, bump_height=False):
    lines = [
        "/*",
        " * PBR material textures for HACC. Generated file: do not edit and do not commit.",
        " * Made by:",
    ]
    for word in command.split():
        lines.append(f" *     {word[:90]}")
    lines += [
        " *",
        " * Every array is aligned to 32 bytes and padded to a multiple of 32 bytes; _BYTES is",
        " * the padded size. _FMT is the KallistiOS texture format, and _MIPS is 1 when the",
        " * texture carries mipmaps. Albedo textures already have the brightness of the diffuse",
        " * light word divided out, so albedo times the bump level gives the intended colour.",
        " */",
        "#ifndef HACC_PBR_BAKED_H",
        "#define HACC_PBR_BAKED_H",
        "",
        "#include <stdint.h>",
        "",
        "/* Height of the key light above the surface that the K values below are for. */",
        f"#define PBR_KEY_ELEVATION_DEG {KEY_ELEVATION_DEG:.1f}f",
        "",
    ]
    for material in materials:
        upper = material.upper()
        k1, k2, k3 = diffuse_word(WRAP_H[material])
        lines.append(f"/* {material}: diffuse wrap factor and its light word constants. */")
        lines.append(f"#define PBR_{upper}_WRAP_H {WRAP_H[material]:.2f}f")
        lines.append(f"#define PBR_{upper}_K1     {k1}")
        lines.append(f"#define PBR_{upper}_K2     {k2}")
        lines.append(f"#define PBR_{upper}_K3     {k3}")
        lines.append("")
    lines.append("/* Height levels in a _height texture: a 4-bit palette index a texel. */")
    lines.append(f"#define PBR_HEIGHT_LEVELS {HEIGHT_LEVELS}")
    lines.append("")
    if bump_height:
        lines.append("/* Height levels in a _bheight texture: the bump elevation S a texel. */")
        lines.append(f"#define PBR_BUMP_HEIGHT_LEVELS {BUMP_HEIGHT_LEVELS}")
        lines.append("")
    if "ground" in materials:
        lines.append("/* How many times the ground's detail and macro tiles repeat per base UV. */")
        lines.append(f"#define PBR_GROUND_DETAIL_UV_SCALE {GROUND_DETAIL_UV_SCALE:.2f}f")
        lines.append(f"#define PBR_GROUND_MACRO_UV_SCALE  {GROUND_MACRO_UV_SCALE:.2f}f")
        lines.append("")
    for tex in textures:
        emit_texture_constants(lines, tex)
    for tex in textures:
        emit_array(lines, tex)
    lines.append("#endif")
    too_long = [line for line in lines if len(line) > 100]
    if too_long:
        raise SystemExit(f"header line over 100 characters: {too_long[0][:60]}...")
    folder = os.path.dirname(os.path.abspath(path))
    os.makedirs(folder, exist_ok=True)
    with open(path, "w", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


def print_vram_table(textures, materials, sizes):
    print("VRAM bytes (what the chip reads / padded to 32):")
    for tex in textures:
        print(f"  {tex.name:<28} {tex.used_bytes:>8} / {tex.padded_bytes:>8}")
    by_name = {tex.name: tex for tex in textures}
    for material in materials:
        for n in sizes:
            total = sum(by_name[f"pbr_{material}_{n}_{kind}"].used_bytes
                        for kind in ("albedo", "bump", "height"))
            if material == "ground":
                total += by_name["pbr_ground_detail"].used_bytes
                total += by_name["pbr_ground_macro"].used_bytes
            print(f"  {material} {n} set total: {total}")
    print(f"  everything: {sum(tex.used_bytes for tex in textures)}")


def bake_all(materials, sizes, albedo_format, bump_height=False, mips=False,
             height_mips=False):
    """Bake every texture. Returns the textures in header order and the preview sheets."""
    textures = []
    sheets = {}
    for material in materials:
        made, made_sheets = bake_material(material, sizes, albedo_format, bump_height, mips,
                                          height_mips)
        textures += made
        sheets.update(made_sheets)
    if "ground" in materials:
        textures += bake_ground_tiles()
    dome, dome_texels = bake_bump("pbr_dome_bump", dome_normals(TILE_SIDE))
    textures.append(dome)
    white = np.ones((TILE_SIDE, TILE_SIDE, 3))
    sheets["dome"] = preview_sheet(white, dome_texels, 0.6)
    return textures, sheets


def main(argv=None):
    parser = argparse.ArgumentParser(description="Bake the PBR material textures for HACC.")
    parser.add_argument("--out", default="build/pbr_baked.h", help="header to write")
    parser.add_argument("--preview", default=None, help="folder for preview PNG pictures")
    parser.add_argument("--materials", default=",".join(MATERIALS),
                        help="comma-separated list from: " + ", ".join(MATERIALS))
    parser.add_argument("--size", default="all", choices=("64", "128", "256", "all", "both"),
                        help="one size, or all of them (both is the old name for all)")
    parser.add_argument("--albedo", default="vq", choices=("vq", "rgb565"))
    parser.add_argument("--bump-height", action="store_true",
                        help="also bake a bump-format height texture (_bheight) for each "
                             "material and size, for the parallax stage's bump compare")
    parser.add_argument("--mips", action="store_true",
                        help="give each material's bump texture a whole mip chain")
    parser.add_argument("--height-mips", action="store_true",
                        help="give each material's 4-bit height texture a whole mip chain")
    args = parser.parse_args(argv)

    materials = [m for m in args.materials.split(",") if m]
    unknown = [m for m in materials if m not in MATERIALS]
    if unknown:
        parser.error("unknown material: " + ", ".join(unknown))
    sizes = list(SIZES) if args.size in ("all", "both") else [int(args.size)]

    textures, sheets = bake_all(materials, sizes, args.albedo, args.bump_height, args.mips,
                                args.height_mips)
    command = "python tools/bake_pbr.py " + " ".join(argv if argv is not None else sys.argv[1:])
    write_header(args.out, textures, materials, command.strip(), args.bump_height)
    print_vram_table(textures, materials, sizes)
    if args.preview:
        os.makedirs(args.preview, exist_ok=True)
        for name, sheet in sheets.items():
            write_png(os.path.join(args.preview, f"pbr_{name}.png"), sheet)
    print(f"wrote {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
