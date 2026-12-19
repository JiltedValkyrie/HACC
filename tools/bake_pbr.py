#!/usr/bin/env python3
# HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
"""Bake the procedural texture sets of the PBR materials into one C header.

The tool needs no outside art: every texture comes from seeded noise, so the same command
always writes the same bytes. It makes, for brick, stone, ground and wood:

  - an albedo (colour) texture, VQ-compressed or plain RGB565, twiddled, with mipmaps,
  - a bump texture in the PowerVR bump format, twiddled, without mipmaps,

each at 256 x 256 and at 128 x 128, plus the two 64 x 64 tiles the ground multiplies in and
a 64 x 64 dome used to check which way the bump lighting faces.

Usage:
    python tools/bake_pbr.py --out build/pbr_baked.h [--preview DIR]
        [--materials brick,stone,ground,wood] [--size 128|256|both] [--albedo vq|rgb565]

Layouts, and where each was taken from:
  - Twiddled order (y in the low bit of each bit pair): tools/bake_tatooine.py,
    make_twiddle_table; the same order KallistiOS utils/vqenc/vqenc.c uses.
  - RGB565 mip chain (3 texels of padding, then 1 x 1 up to the full size):
    include/hacc/math/mip_blur.h and KallistiOS utils/pvrtex/pvr_texture.c, MipMapOffset.
  - VQ with mipmaps (2,048-byte codebook of 256 twiddled 2 x 2 blocks, one byte for the
    1 x 1 level, then one index a block for 2 x 2 up to the full size, each level twiddled):
    KallistiOS utils/pvrtex/pvr_texture.c, MipMapOffset with vq set, and
    utils/vqenc/vqenc.c, copy_codebook and save.
  - Bump texel (elevation S in the high byte, direction R in the low byte):
    include/hacc/math/trig_bump.h, hacc_bump_pack_texel.
"""

import argparse
import math
import os
import struct
import sys
import zlib

import numpy as np

MATERIALS = ("brick", "stone", "ground", "wood")
SIZES = (256, 128)
FULL = 256                 # every field is generated at this size, then halved for 128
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
AO_BLUR_RADIUS = 4         # texels at 256 x 256
AO_DEPTH_GAIN = 2.0

SEEDS = {"brick": 1100, "stone": 2200, "ground": 3300, "wood": 4400}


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


def worley(n, f, seed):
    """Distance from each texel to the nearest (F1) and second-nearest (F2) of the random
    points of a wrapping f x f grid, one point a cell, in cell widths."""
    points = np.random.default_rng(seed).random((f, f, 2))
    u = (np.arange(n) + 0.5) * f / n
    px, py = np.meshgrid(u, u)
    cx = np.floor(px).astype(int)
    cy = np.floor(py).astype(int)
    f1 = np.full((n, n), 1e9)
    f2 = np.full((n, n), 1e9)
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            gx = cx + dx
            gy = cy + dy
            point = points[gy % f, gx % f]
            d = np.hypot(gx + point[..., 0] - px, gy + point[..., 1] - py)
            f2 = np.minimum(f2, np.maximum(f1, d))
            f1 = np.minimum(f1, d)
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
    brick_w, brick_h, joint, bevel = 64, 32, 4, 2.0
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


def recipe_stone(seed):
    n = FULL
    f1, f2 = worley(n, 5, seed)
    crack = smoothstep(0.0, 0.25, f2 - f1)        # 0 in a crack, 1 on a stone face
    height = 0.7 * fbm(n, 8, 6, seed + 1) + 0.3 * crack
    ramp = fbm(n, 8, 4, seed + 2)
    light = np.array([0.42, 0.40, 0.37])
    dark = np.array([0.25, 0.24, 0.22])
    colour = lerp(dark, light, ramp[..., None]) * (0.6 + 0.4 * crack)[..., None]
    return height, colour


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


def shade_albedo(height, colour, h):
    """Albedo steps 1 and 2: darken the cavities, then divide by the brightness the diffuse
    word gives a face-on texel, so the lit result keeps the intended brightness."""
    radius = max(1, AO_BLUR_RADIUS * height.shape[0] // FULL)
    below = np.maximum(box_blur_wrap(height, radius) - height, 0.0)
    ao = np.clip(1.0 - AO_DEPTH_GAIN * below, 0.0, 1.0)
    shaded = colour * lerp(1.0, ao, AO_STRENGTH)[..., None]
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


def bake_albedo(name, rgb, albedo_format, seed):
    if albedo_format == "vq":
        values, shown = encode_vq_mips(rgb, seed)
        fmt = FMT_VQ
    else:
        values, shown = encode_rgb565_mips(rgb)
        fmt = FMT_565
    used = len(values) * values.dtype.itemsize
    return Texture(name, values, rgb.shape[0], fmt, True, used), shown


def bake_bump(name, normals):
    texels = encode_bump(*normals)
    side = texels.shape[0]
    return Texture(name, twiddle(texels), side, FMT_BUMP, False, side * side * 2), texels


def bake_material(material, sizes, albedo_format):
    """Bake one material at every wanted size. Returns its textures and preview sheets."""
    seed = SEEDS[material]
    height_full, colour_full = RECIPES[material](seed)
    h = WRAP_H[material]
    textures = []
    sheets = {}
    for n in sizes:
        height = resize_to(height_full, n)
        colour = resize_to(colour_full, n)
        albedo, shown = bake_albedo(f"pbr_{material}_{n}_albedo",
                                    shade_albedo(height, colour, h), albedo_format, seed + n)
        bump, texels = bake_bump(f"pbr_{material}_{n}_bump",
                                 normals_from_height(height, RELIEF_G[material]))
        textures += [albedo, bump]
        sheets[f"{material}_{n}"] = preview_sheet(shown, texels, h)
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


def write_header(path, textures, materials, command):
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
                        for kind in ("albedo", "bump"))
            if material == "ground":
                total += by_name["pbr_ground_detail"].used_bytes
                total += by_name["pbr_ground_macro"].used_bytes
            print(f"  {material} {n} set total: {total}")
    print(f"  everything: {sum(tex.used_bytes for tex in textures)}")


def bake_all(materials, sizes, albedo_format):
    """Bake every texture. Returns the textures in header order and the preview sheets."""
    textures = []
    sheets = {}
    for material in materials:
        made, made_sheets = bake_material(material, sizes, albedo_format)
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
    parser.add_argument("--size", default="both", choices=("128", "256", "both"))
    parser.add_argument("--albedo", default="vq", choices=("vq", "rgb565"))
    args = parser.parse_args(argv)

    materials = [m for m in args.materials.split(",") if m]
    unknown = [m for m in materials if m not in MATERIALS]
    if unknown:
        parser.error("unknown material: " + ", ".join(unknown))
    sizes = list(SIZES) if args.size == "both" else [int(args.size)]

    textures, sheets = bake_all(materials, sizes, args.albedo)
    command = "python tools/bake_pbr.py " + " ".join(argv if argv is not None else sys.argv[1:])
    write_header(args.out, textures, materials, command.strip())
    print_vram_table(textures, materials, sizes)
    if args.preview:
        os.makedirs(args.preview, exist_ok=True)
        for name, sheet in sheets.items():
            write_png(os.path.join(args.preview, f"pbr_{name}.png"), sheet)
    print(f"wrote {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
