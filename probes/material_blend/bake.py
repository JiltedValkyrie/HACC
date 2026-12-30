# HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
"""Bake source materials, a 50/50 brick-stone albedo, and a studio reflection map."""

from __future__ import annotations

import argparse
from pathlib import Path
import sys

import numpy as np


REPOSITORY_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPOSITORY_ROOT))

from tools import bake_pbr


MATERIAL_NAMES = ("brick", "stone")
STUDIO_MATERIAL_NAME = "studio"
BLEND_WEIGHT = 0.5
DEFAULT_SIZE = 128
DEFAULT_OUTPUT = REPOSITORY_ROOT / "build" / "blend_baked.h"
PALETTE_SIZE = 256
PALETTE_SEED = 6200
PALETTE_ITERATIONS = 14


def studio_environment(size):
    """Make a sphere-map texture with a navy field, soft boxes, and small glints."""
    u = (np.arange(size, dtype=np.float64) + 0.5) / size
    v = (np.arange(size, dtype=np.float64) + 0.5) / size
    map_u, map_v = np.meshgrid(u * 2.0 - 1.0, 1.0 - v * 2.0)
    rgb = np.empty((size, size, 3), dtype=np.float64)
    rgb[...] = (0.012, 0.035, 0.09)

    for center, width, level in ((-0.62, 0.075, 0.92),
                                 (0.04, 0.125, 0.68),
                                 (0.63, 0.045, 0.98)):
        distance = np.abs(map_u - center)
        strip = level * np.exp(-((distance / width) ** 2))
        vertical = 0.76 + 0.24 * np.sqrt(np.maximum(0.0, 1.0 - map_v * map_v))
        rgb += (strip * vertical)[..., None]

    for center_u, center_v, radius, level in (
        (-0.78, 0.35, 0.045, 0.70),
        (0.34, 0.13, 0.035, 0.85),
        (0.86, -0.35, 0.050, 0.74),
    ):
        du = map_u - center_u
        dv = map_v - center_v
        glint = level * np.exp(-((du * du + dv * dv) / (radius * radius)))
        rgb += glint[..., None]

    return np.clip(rgb, 0.0, 1.0)


def pack_rgb888(rgb):
    """Pack a decoded RGB texture as row-major 0x00RRGGBB values."""
    channels = np.rint(np.clip(rgb, 0.0, 1.0) * 255.0).astype(np.uint32)
    return ((channels[..., 0] << 16) |
            (channels[..., 1] << 8) |
            channels[..., 2]).reshape(-1)


def nearest_palette(features, centers):
    """Return each feature's nearest center index and squared distance."""
    distance = ((features * features).sum(axis=1)[:, None] +
                (centers * centers).sum(axis=1)[None, :] -
                2.0 * features @ centers.T)
    indices = distance.argmin(axis=1)
    return indices, distance.min(axis=1)


def cluster_palette(features):
    """Build deterministic 256-entry cluster centers and nearest indices."""
    rng = np.random.default_rng(PALETTE_SEED)
    centers = features[rng.choice(len(features), PALETTE_SIZE, replace=False)].copy()
    for _ in range(PALETTE_ITERATIONS):
        indices, distance = nearest_palette(features, centers)
        counts = np.bincount(indices, minlength=PALETTE_SIZE)
        sums = np.zeros_like(centers)
        np.add.at(sums, indices, features)
        used = counts > 0
        centers[used] = sums[used] / counts[used, None]
        empty = np.flatnonzero(~used)
        if len(empty):
            worst = np.argsort(distance)[::-1][:len(empty)]
            centers[empty] = features[worst]
    indices, distance = nearest_palette(features, centers)
    return centers, indices, distance


def blend_palette(mixed, normals, size):
    """Cluster mixed RGB and brick normal XYZ into a twiddled 8-bit index map."""
    nx, ny, nz = normals
    normal_map = np.stack((nx, ny, nz), axis=-1)
    normal_features = 0.5 * (normal_map + 1.0)
    features = np.concatenate((mixed, normal_features), axis=2).reshape(-1, 6)
    centers, indices, _ = cluster_palette(features)
    palette_normals = 2.0 * centers[:, 3:6] - 1.0
    lengths = np.sqrt((palette_normals * palette_normals).sum(axis=1))
    palette_normals /= np.maximum(lengths[:, None], 1e-12)
    color_palette = pack_rgb888(centers[:, :3].reshape(16, 16, 3))
    index_map = bake_pbr.twiddle(indices.reshape(size, size).astype(np.uint8))

    selected = centers[indices]
    color_error = (selected[:, :3] - features[:, :3]) * 255.0
    source_normals = normal_map.reshape(-1, 3)
    selected_normals = palette_normals[indices]
    dots = np.sum(source_normals * selected_normals, axis=1)
    angle = np.degrees(np.arccos(np.clip(dots, -1.0, 1.0)))
    errors = {
        "color_rmse_8bit": float(np.sqrt(np.mean(color_error * color_error))),
        "color_max_error_8bit": float(np.max(np.abs(color_error))),
        "normal_rmse_degrees": float(np.sqrt(np.mean(angle * angle))),
        "normal_max_degrees": float(np.max(angle)),
    }
    return index_map, color_palette, palette_normals, errors


def append_palette_data(path, studio_rgb, indices, colors, normals, size):
    """Append aligned studio and mixed-material arrays to the texture header."""
    expected_pixels = size * size
    assert len(studio_rgb) == expected_pixels, (
        f"studio_rgb length {len(studio_rgb)} != {expected_pixels}"
    )
    assert len(indices) == expected_pixels, (
        f"indices length {len(indices)} != {expected_pixels}"
    )
    assert len(colors) == PALETTE_SIZE, (
        f"colors length {len(colors)} != {PALETTE_SIZE}"
    )
    assert len(normals) == PALETTE_SIZE, (
        f"normals length {len(normals)} != {PALETTE_SIZE}"
    )

    lines = [
        "",
        "/* Decoded studio albedo for row-major reflection lookup. */",
        f"_Alignas(32) static const uint32_t studio_rgb[{len(studio_rgb)}]",
        "    __attribute__((unused)) = {",
    ]
    for start in range(0, len(studio_rgb), 8):
        row = studio_rgb[start:start + 8]
        lines.append("    " + ", ".join(f"0x{value:08x}u" for value in row) + ",")
    lines += [
        "};",
        "",
        "/* Twiddled palette indices for the mixed albedo and brick normals. */",
        f"_Alignas(32) static const uint8_t blend_indices[{len(indices)}]",
        "    __attribute__((unused)) = {",
    ]
    for start in range(0, len(indices), 12):
        row = indices[start:start + 12]
        lines.append("    " + ", ".join(f"0x{value:02x}u" for value in row) + ",")
    lines += [
        "};",
        "",
        "/* 0x00RRGGBB colors for the decoded mixed albedo. */",
        f"_Alignas(32) static const uint32_t blend_rgb[{len(colors)}]",
        "    __attribute__((unused)) = {",
    ]
    for start in range(0, len(colors), 8):
        row = colors[start:start + 8]
        lines.append("    " + ", ".join(f"0x{value:08x}u" for value in row) + ",")
    lines += [
        "};",
        "",
        "/* Unit normal vectors paired with blend_rgb entries. */",
        f"_Alignas(32) static const float blend_normal[{len(normals)}][3]",
        "    __attribute__((unused)) = {",
    ]
    for normal in normals:
        values = ", ".join(f"{value:.9f}f" for value in normal)
        lines.append(f"    {{ {values} }},")
    lines += ["};", "#endif", ""]
    with path.open("r", encoding="utf-8") as header:
        content = header.read()
    content = content.rsplit("#endif", 1)[0]
    with path.open("w", encoding="utf-8", newline="\n") as header:
        header.write(content + "\n".join(lines))


def bake_textures(size):
    """Bake brick and stone sources, their albedo mix, and the studio environment."""
    textures = []
    shown_albedos = {}

    for name in MATERIAL_NAMES:
        seed = bake_pbr.SEEDS[name]
        height_full, colour_full = bake_pbr.RECIPES[name](seed)
        height = bake_pbr.resize_to(height_full, size)
        colour = bake_pbr.resize_to(colour_full, size)
        ao = bake_pbr.AO_STRENGTH_OVERRIDE.get(name, bake_pbr.AO_STRENGTH)
        normals = bake_pbr.normals_from_height(height, bake_pbr.RELIEF_G[name])
        albedo, shown = bake_pbr.bake_albedo(
            f"pbr_{name}_{size}_albedo",
            bake_pbr.shade_albedo(height, colour, bake_pbr.WRAP_H[name], ao),
            "rgb565",
            seed + size,
        )
        textures.append(albedo)
        if name == "brick":
            bump, _ = bake_pbr.bake_bump(
                f"pbr_{name}_{size}_bump",
                normals,
            )
            textures.append(bump)
            brick_normals = normals
        shown_albedos[name] = shown

    mixed = (shown_albedos["brick"] * BLEND_WEIGHT +
             shown_albedos["stone"] * BLEND_WEIGHT)
    mixed_texture, mixed_shown = bake_pbr.bake_albedo(
        f"pbr_brick_stone_{size}_albedo", mixed, "rgb565", bake_pbr.SEEDS["brick"] + size
    )
    textures.append(mixed_texture)
    studio_texture, studio_shown = bake_pbr.bake_albedo(
        f"pbr_{STUDIO_MATERIAL_NAME}_{size}_albedo",
        studio_environment(size),
        "rgb565",
        bake_pbr.SEEDS["brick"] + size,
    )
    textures.append(studio_texture)
    indices, colors, palette_normals, errors = blend_palette(
        mixed_shown, brick_normals, size
    )
    studio_rgb = pack_rgb888(studio_shown)
    return (textures, list(MATERIAL_NAMES), studio_rgb, indices, colors,
            palette_normals, errors)


def main() -> int:
    """Write the generated header for the material blend probe."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--size", type=int, default=DEFAULT_SIZE, choices=(DEFAULT_SIZE,))
    parser.add_argument("--out", type=Path, default=DEFAULT_OUTPUT)
    args = parser.parse_args()

    textures, materials, studio_rgb, indices, colors, normals, errors = bake_textures(
        args.size
    )
    command = f"python probes/material_blend/bake.py --size {args.size} --out {args.out}"
    bake_pbr.write_header(args.out, textures, materials, command)
    append_palette_data(args.out, studio_rgb, indices, colors, normals, args.size)
    for texture in textures:
        print(
            f"{texture.name}: {texture.used_bytes} used, "
            f"{texture.padded_bytes} padded bytes"
        )
    print(f"wrote {args.out}")
    print(f"palette color RMSE: {errors['color_rmse_8bit']:.3f} 8-bit levels")
    print(f"palette max color error: {errors['color_max_error_8bit']:.3f} 8-bit levels")
    print(f"palette normal RMSE: {errors['normal_rmse_degrees']:.3f} degrees")
    print(f"palette max normal error: {errors['normal_max_degrees']:.3f} degrees")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
