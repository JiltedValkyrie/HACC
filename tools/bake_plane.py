#!/usr/bin/env python3
# HACC (Holly ACC2) - tools/bake_plane.py
# HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
"""Bake the plane demo's exported meshes and textures into one C header.

The input is the asset folder. It holds the four meshes (`pl_body.plm`, `pl_engine_left.plm`,
`pl_engine_right.plm`, `pl_terrain.plm`), `manifest.json` with the counts the exporter wrote, and
`textures/*.dt`, the KallistiOS texture files that pvrtex wrote. The tool reads each file, checks it
against the manifest and the texture header, and writes one C header. It writes nothing else.

Usage:
    python tools/bake_plane.py --asset-dir <folder with the .plm files, manifest.json, textures/>
        --out <header> [--terrain-bump 512|256] [--body-bump 512|256]

The bump texture sizes are chosen here. A smaller bump map (256) costs less when a texel covers
less than one screen pixel, so both default to 256. The engine bump map has one size, 128.

Mesh layout (`.plm`, little-endian), 32-byte header:
    tag (4 bytes: PLBD, PLEL, PLER or PLTR), record count (u32), strip list length in u16
    entries (u32), triangle count (u32), 16 zero bytes.
    Then the records: five f32 each (x, y, z, u, v), 20 bytes.
    Then the strip list: u16 values. Each strip is a count n, then n record indices.
    Padded with zero bytes to a multiple of 32.

Texture layout (`.dt`), 32-byte header, written by KallistiOS pvrtex:
    "DcTx", total file size (u32), version (u8), header size (u8), codebook size minus one (u8),
    palette size (u8), width and height (u16 each), texture control word (u32), 12 zero bytes.
    The control word holds the PVR format flags: bit 31 mipmaps, bit 30 VQ, bits 29 to 27 the
    pixel format (1 RGB565, 4 bump), bit 26 not twiddled.
    The data after the header is copied as it is. pvrtex writes it in the order pvr_txr_load
    reads it, so no reordering is done. For a VQ texture with mipmaps the data is the 2048-byte
    codebook, one index byte for the 1 x 1 level, then one index byte per 2 x 2 block for every
    level from 2 x 2 up to the full size, each level twiddled. The file may pad that with up to
    31 zero bytes.

Output (all arrays aligned to 32 bytes):
  - for each mesh part, `ksma_mesh_vtx_t` records, a `uint16_t` strip list and the counts;
  - for each texture, its bytes as `uint8_t`, and the width, height, format flags, byte count,
    mipmap flag and VQ flag as defines.
"""

import argparse
import json
import os
import struct
import sys

PART_TAGS = {
    "body": b"PLBD",
    "engine_left": b"PLEL",
    "engine_right": b"PLER",
    "terrain": b"PLTR",
}

MESH_HEADER_BYTES = 32
MESH_RECORD_BYTES = 20
DT_HEADER_BYTES = 32
ALIGN = 32

VQ_CODEBOOK_BYTES = 2048
CTL_MIPMAPS = 1 << 31
CTL_VQ = 1 << 30
CTL_NOT_TWIDDLED = 1 << 26
CTL_FORMAT_SHIFT = 27
CTL_FORMAT_MASK = 0x7
FORMAT_RGB565 = 1
FORMAT_BUMP = 4

BUMP_SIZES = (256, 512)
ENGINE_BUMP_SIZE = 128

VERTEX_ARGB = 0xFFFFFFFF
VERTEX_CMD = 0
VERTEX_SPARE = 0


def pad_to(data, align=ALIGN):
    """Return the bytes padded with zeros to a multiple of `align`."""
    extra = (-len(data)) % align
    return data + bytes(extra)


def read_file(path):
    """Read a whole file, or stop with a message that names it."""
    try:
        with open(path, "rb") as handle:
            return handle.read()
    except OSError as err:
        sys.exit(f"cannot read {path}: {err}")


def read_mesh(path, tag, manifest_part):
    """Read one `.plm` file, check it against the manifest, and return its parts."""
    data = read_file(path)
    if len(data) < MESH_HEADER_BYTES:
        sys.exit(f"{path}: shorter than the 32-byte header")
    if data[:4] != tag:
        sys.exit(f"{path}: tag {data[:4]!r}, expected {tag!r}")
    records, strip_len, tris = struct.unpack_from("<III", data, 4)
    if data[16:32] != bytes(16):
        sys.exit(f"{path}: header padding is not zero")

    records_end = MESH_HEADER_BYTES + records * MESH_RECORD_BYTES
    strips_end = records_end + strip_len * 2
    if len(data) < strips_end:
        sys.exit(f"{path}: file ends before the strip list")
    if len(data) - strips_end >= ALIGN:
        sys.exit(f"{path}: more than 31 bytes after the strip list")

    checks = (
        ("records", records, manifest_part["records"]),
        ("tris", tris, manifest_part["tris"]),
    )
    for name, got, want in checks:
        if got != want:
            sys.exit(f"{path}: {name} is {got}, manifest says {want}")

    fields = struct.iter_unpack("<5f", data[MESH_HEADER_BYTES:records_end])
    vertices = list(fields)
    strips = list(struct.unpack_from(f"<{strip_len}H", data, records_end))
    check_strips(path, strips, records, manifest_part["strips"])
    return vertices, strips


def check_strips(path, strips, records, want_strips):
    """Walk the strip list: every strip has at least 3 indices, all in range."""
    pos = 0
    count = 0
    while pos < len(strips):
        n = strips[pos]
        if n < 3:
            sys.exit(f"{path}: strip {count} has {n} vertices, needs at least 3")
        pos += 1
        for index in strips[pos:pos + n]:
            if index >= records:
                sys.exit(f"{path}: strip {count} uses record {index}, only {records} exist")
        pos += n
        count += 1
    if pos != len(strips):
        sys.exit(f"{path}: strip list ends in the middle of a strip")
    if count != want_strips:
        sys.exit(f"{path}: {count} strips, manifest says {want_strips}")


def read_texture(path, want_w, want_h, want_fmt, want_vq, want_mips):
    """Read one `.dt` file. Return its control word, size and data bytes, after the checks."""
    data = read_file(path)
    if len(data) < DT_HEADER_BYTES or data[:4] != b"DcTx":
        sys.exit(f"{path}: not a DcTx texture")
    total = struct.unpack_from("<I", data, 4)[0]
    if total != len(data):
        sys.exit(f"{path}: header says {total} bytes, file is {len(data)}")
    width, height = struct.unpack_from("<HH", data, 12)
    control = struct.unpack_from("<I", data, 16)[0]
    if (width, height) != (want_w, want_h):
        sys.exit(f"{path}: {width}x{height}, expected {want_w}x{want_h}")
    fmt = (control >> CTL_FORMAT_SHIFT) & CTL_FORMAT_MASK
    if fmt != want_fmt:
        sys.exit(f"{path}: pixel format {fmt}, expected {want_fmt}")
    if control & CTL_NOT_TWIDDLED:
        sys.exit(f"{path}: not twiddled, the chip reads only twiddled textures here")
    is_vq = bool(control & CTL_VQ)
    if is_vq != want_vq:
        sys.exit(f"{path}: VQ flag is {is_vq}, expected {want_vq}")
    has_mips = bool(control & CTL_MIPMAPS)
    if has_mips != want_mips:
        sys.exit(f"{path}: mipmap flag is {has_mips}, expected {want_mips}")

    body = data[DT_HEADER_BYTES:]
    need = expected_bytes(width, height, is_vq, has_mips)
    if len(body) < need or len(body) - need >= ALIGN:
        sys.exit(f"{path}: data is {len(body)} bytes, expected {need} plus padding under 32")
    return control, body


def expected_bytes(width, height, is_vq, has_mips):
    """Bytes of texture data that pvr_txr_load reads for this size and layout."""
    if not is_vq and not has_mips:
        return width * height * 2
    if not is_vq:
        # RGB565 mip chain: the texels of every level from 1 x 1 up, 3 texels of padding.
        total = 0
        side = 1
        while side <= width:
            total += side * side * 2
            side *= 2
        return total + 3 * 2
    if not has_mips:
        return VQ_CODEBOOK_BYTES + (width // 2) * (height // 2)
    total = VQ_CODEBOOK_BYTES + 1
    side = 2
    while side <= width:
        total += (side // 2) * (side // 2)
        side *= 2
    return total


def bump_file(stem, side):
    """The file name of a bump map: 512 has no size suffix, 256 has _256."""
    return f"{stem}.dt" if side == 512 else f"{stem}_{side}.dt"


def c_float(value):
    """A float literal that holds the same 32-bit value as `value`."""
    rounded = struct.unpack("<f", struct.pack("<f", value))[0]
    text = f"{rounded:.9g}"
    # A whole number needs a decimal point before the f suffix ("1.0f", not "1f").
    if "." not in text and "e" not in text and "n" not in text:
        text += ".0"
    return text + "f"


def emit_mesh(lines, name, vertices, strips):
    """Write the records as ksma_mesh_vtx_t initialisers and the strip list as uint16_t."""
    upper = name.upper()
    lines.append(f"#define {upper}_VTX_COUNT {len(vertices)}u")
    lines.append(f"#define {upper}_STRIP_LEN {len(strips)}u")
    lines.append(f"static const ksma_mesh_vtx_t {name}_vtx[{upper}_VTX_COUNT] = {{")
    for x, y, z, u, v in vertices:
        lines.append(
            f"    {{ {c_float(x)}, {c_float(y)}, {c_float(z)}, {c_float(u)}, {c_float(v)}, "
            f"0x{VERTEX_ARGB:08X}u, {VERTEX_CMD}u, {VERTEX_SPARE}u }},")
    lines.append("};")
    lines.append(f"static const uint16_t {name}_strips[{upper}_STRIP_LEN] "
                 "__attribute__((aligned(32))) = {")
    for start in range(0, len(strips), 16):
        chunk = strips[start:start + 16]
        lines.append("    " + ", ".join(str(value) for value in chunk) + ",")
    lines.append("};")
    lines.append("")


def emit_texture(lines, name, control, body):
    """Write the texture bytes and its format defines."""
    upper = name.upper()
    lines.append(f"#define {upper}_CONTROL 0x{control:08X}u")
    lines.append(f"#define {upper}_BYTES {len(body)}u")
    lines.append(f"static const uint8_t {name}_data[{upper}_BYTES] "
                 "__attribute__((aligned(32))) = {")
    for start in range(0, len(body), 32):
        chunk = body[start:start + 32]
        lines.append("    " + ", ".join(f"0x{b:02X}" for b in chunk) + ",")
    lines.append("};")
    lines.append("")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    parser.add_argument("--asset-dir", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--terrain-bump", type=int, default=256, choices=BUMP_SIZES)
    parser.add_argument("--body-bump", type=int, default=256, choices=BUMP_SIZES)
    args = parser.parse_args()

    root = args.asset_dir
    manifest = json.loads(read_file(os.path.join(root, "manifest.json")))
    parts = manifest["parts"]

    lines = [
        "/* Generated by tools/bake_plane.py. Do not edit. */",
        "/* HACC Shader Language by Jilted Valkyrie, 2027. MIT License. */",
        "#ifndef PLANE_BAKED_H",
        "#define PLANE_BAKED_H",
        "",
        "#include <stdint.h>",
        '#include "ksma_mesh.h"',
        "",
        f"#define PLANE_TERRAIN_BUMP {args.terrain_bump}",
        f"#define PLANE_BODY_BUMP {args.body_bump}",
        "",
    ]

    for name, tag in PART_TAGS.items():
        key = name
        filename = f"pl_{name}.plm"
        vertices, strips = read_mesh(os.path.join(root, filename), tag, parts[key])
        emit_mesh(lines, f"plane_{name}", vertices, strips)

    tex = os.path.join(root, "textures")
    albedo_specs = (
        ("plane_body_albedo", "pl_body.dt", 512, FORMAT_RGB565, True, True),
        ("plane_engine_albedo", "pl_engine.dt", 256, FORMAT_RGB565, True, True),
        ("plane_terrain_albedo", "pl_terrain.dt", 512, FORMAT_RGB565, True, True),
    )
    bump_specs = (
        ("plane_body_bump", bump_file("pl_body_normal", args.body_bump), args.body_bump),
        ("plane_engine_bump", "pl_engine_normal.dt", ENGINE_BUMP_SIZE),
        ("plane_terrain_bump", bump_file("pl_terrain_normal", args.terrain_bump), args.terrain_bump),
    )
    for name, filename, side, fmt, vq, mips in albedo_specs:
        control, body = read_texture(os.path.join(tex, filename), side, side, fmt, vq, mips)
        emit_texture(lines, name, control, body)
    for name, filename, side in bump_specs:
        control, body = read_texture(os.path.join(tex, filename), side, side,
                                     FORMAT_BUMP, False, False)
        emit_texture(lines, name, control, body)

    lines.append("#endif /* PLANE_BAKED_H */")
    lines.append("")
    with open(args.out, "w", encoding="utf-8", newline="\n") as handle:
        handle.write("\n".join(lines))


if __name__ == "__main__":
    main()
