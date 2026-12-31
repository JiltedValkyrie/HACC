#!/usr/bin/env python3
# HACC (Holly ACC2) - tools/bake_corridor.py
# HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
"""Bake the corridor demo's exported model into one C header.

The input is the export folder of the demon model. It holds `export/manifest.json` with
the export's counts and numbers, the shadow hulls (`.hbs`), the visible parts (`.hbv` vertices
and `.hbn` normals), and `textures/*.dt`, the KallistiOS texture files that pvrtex wrote. The
tool reads each file, checks it against the manifest and writes one C header with arrays
aligned to 32 bytes. It writes nothing else. Input files stay where they are.

Usage:
    python tools/bake_corridor.py --asset-dir <folder with export/ and textures/>
        --stage 1|2|3 --out <header>

Stages (each one adds to the one before):
  1  The shadow cage hull (`hb_shadow_cage.hbs`), the lamp pivot, the body pivot and the
     lantern light (position, colour, watts, radius).
  2  The seven body hulls, the body's shadow proxy when the manifest lists one under
     "proxies", the four visible parts (vertices, normals, groups, pivot), eight textures,
     and the eye sprite.
  3  The smoke numbers and the smoke puff texture (`hb_smoke_puff.dt`).

File layouts (all numbers little-endian, as the SH-4 reads them):

  Hull (.hbs), 32-byte header:
      tag (4 bytes, "HB" then two letters), vertex count (u32), triangle count (u32),
      edge count (u32), 16 zero bytes.
      Then vertices: three f32 each (12 bytes).
      Then triangles: three u16 indices each (6 bytes).
      Then edges: four u16 each (8 bytes): the two vertices, then the two triangles that
      share the edge.
      Padded with zero bytes to a multiple of 32. A closed hull has E = 3 T / 2.

  Visible part (.hbv), 32-byte header:
      tag, vertex count (u32), pivot (three f32, in the body's export frame), group count
      (u32), 8 zero bytes.
      Then the group table: group number, first vertex, vertex count (three u32 each, 12
      bytes a group). Padded to a multiple of 32 bytes.
      Then the vertices: 32 bytes each, eight u32 words: flags (0xe0000000 for a strip
      vertex, 0xf0000000 for the last vertex of a strip), x, y, z, u, v (f32 bit patterns),
      colour (ARGB), offset colour.
      Padded to a multiple of 32 bytes.

  Normals (.hbn), 32-byte header:
      tag, vertex count (u32), 24 zero bytes.
      Then one normal per vertex: three f32 (12 bytes). Padded to a multiple of 32 bytes.

  Texture (.dt), 32-byte header, written by KallistiOS pvrtex (utils/pvrtex/file_dctex.c):
      "DcTx" (4 bytes), total file size (u32), version (u8, 0), header size in 32-byte units
      minus one (u8, 0 means the data starts at byte 32), codebook size minus one (u8, 255
      means 256 entries, 0 when not compressed), palette size (u8, unused), width and height
      (u16 each), texture control word (u32), 12 zero bytes.
      The control word holds the PVR texture format flags: bit 31 mipmaps, bit 30 VQ, bits
      29 to 27 the pixel format (0 ARGB1555, 1 RGB565, 2 ARGB4444, 4 bump), bit 26 not
      twiddled, bit 25 stride, bit 11 partial, bits 5 to 3 the width code and bits 2 to 0 the
      height code (8 pixels is 0, 1024 pixels is 7).
      Then the data. A VQ texture has the codebook first (entries of four u16 texels, 8 bytes
      each), then one index byte for each 2 x 2 block. Any other texture is the texels, u16
      each, twiddled.
      This tool takes twiddled textures without mipmaps, stride or partial sizes only.

Output (typed arrays, all aligned to 32 bytes):
  - hull positions float[], triangle indices uint16_t[], edge records uint16_t[];
  - part vertex words uint32_t[] (eight per vertex), normals float[], groups uint32_t[]
    (three per group), pivots float[];
  - textures uint16_t[]. A VQ texture is the codebook then the index bytes packed two to a
    uint16_t in little-endian order, so its memory is exactly the file's bytes and
    pvr_txr_load can take it in one call;
  - the numbers (pivots, light, eye, smoke) float[].
Every array has a `_` count define beside it (for example CORRIDOR_HULL_CAGE_VERTS), and the
texture defines hold width, height, the PVR format flags, the byte count and the VQ flag.
"""

import argparse
import json
import math
import os
import struct
import sys

ALIGN_BYTES = 32
ROW_LIMIT = 96
STAGE_CHOICES = (1, 2, 3)
DEFAULT_STAGE = 1

HULL_HEADER = struct.Struct("<4s3I16x")
VISIBLE_HEADER = struct.Struct("<4sI3fI8x")
NORMAL_HEADER = struct.Struct("<4sI24x")
GROUP_ENTRY = struct.Struct("<3I")
DT_HEADER = struct.Struct("<4sIBBBBHHI12x")
assert HULL_HEADER.size == 32 and VISIBLE_HEADER.size == 32
assert NORMAL_HEADER.size == 32 and DT_HEADER.size == 32 and GROUP_ENTRY.size == 12

VERTEX_WORDS = 8
NORMAL_BYTES = 12
HULL_VERTEX_BYTES = 12
HULL_TRI_BYTES = 6
HULL_EDGE_BYTES = 8
TRI_CORNERS = 3
EDGE_VALUES = 4
DT_FLAG_MIP = 1 << 31
DT_FLAG_VQ = 1 << 30
DT_FLAG_NONTWIDDLED = 1 << 26
DT_FLAG_STRIDE = 1 << 25
DT_FLAG_PARTIAL = 1 << 11
DT_FORMAT_SHIFT = 27
DT_FORMAT_MASK = 0x7
DT_FORMAT_FLAGS_MASK = 0x7C000000
DT_SIZE_CODE_MASK = 0x7
DT_WIDTH_CODE_SHIFT = 3
DT_MIN_SIDE = 8
DT_MAX_SIDE = 1024
DT_CODEBOOK_ENTRY_BYTES = 8
DT_CODEBOOK_TEXELS = 4
DT_FORMATS = {0: "ARGB1555", 1: "RGB565", 2: "ARGB4444", 4: "BUMP"}
BUMP_FORMAT = 4
NORMAL_LENGTH_TOLERANCE = 1e-3
PIVOT_TOLERANCE = 1e-4
STRIP_FLAG = 0xE0000000
LAST_FLAG = 0xF0000000

# Hulls: stage, manifest name, C key.
HULLS = (
    (1, "hb_shadow_cage", "cage"),
    (2, "hb_shadow_torso", "torso"),
    (2, "hb_shadow_hood_left", "hood_left"),
    (2, "hb_shadow_hood_right", "hood_right"),
    (2, "hb_shadow_lantern_upper_arm", "lantern_upper_arm"),
    (2, "hb_shadow_lantern_forearm", "lantern_forearm"),
    (2, "hb_shadow_other_upper_arm", "other_upper_arm"),
    (2, "hb_shadow_other_forearm", "other_forearm"),
)

# Shadow proxies, baked only when manifest.json lists them under "proxies": stage, manifest
# name, C key. A proxy is a closed hull in the body's frame, inset inside the visible skin by
# at least PROXY_MIN_INSET everywhere (the manifest's inset_min_surface), so its volume can be
# sent without caps.
PROXIES = (
    (2, "hb_proxy_body", "proxy_body"),
)
PROXY_MIN_INSET = 0.01

# Visible parts: stage, file stem, C key, manifest pivot key.
PARTS = (
    (2, "hb_body", "body", "body"),
    (2, "hb_hood", "hood", "body"),
    (2, "hb_lamp_frame", "lamp_frame", "lamp"),
    (2, "hb_lamp_glass", "lamp_glass", "lamp"),
)

# Textures: stage, file stem, C key.
TEXTURES = (
    (2, "hb_body", "body"),
    (2, "hb_hood", "hood"),
    (2, "hb_lamp_frame", "lamp_frame"),
    (2, "hb_body_normal", "body_normal"),
    (2, "hb_hood_normal", "hood_normal"),
    (2, "hb_glass_mask", "glass_mask"),
    (2, "hb_glass_tinted", "glass_tinted"),
    (2, "hb_eye_glow", "eye_glow"),
    (3, "hb_smoke_puff", "smoke_puff"),
)
BUMP_TEXTURES = ("body_normal", "hood_normal")

SMOKE_SPRITE_COUNT = 16


class BakeError(Exception):
    """A missing file or a file that does not match its layout or the manifest."""


def require(condition, message):
    """Raise BakeError with message unless condition holds."""
    if not condition:
        raise BakeError(message)


def round_up(value, unit=ALIGN_BYTES):
    """The smallest multiple of unit that is at least value."""
    return (value + unit - 1) // unit * unit


def load_manifest(asset_dir):
    """Read export/manifest.json. Raises BakeError when it is missing."""
    path = os.path.join(asset_dir, "export", "manifest.json")
    require(os.path.isfile(path), f"missing manifest: {path}")
    with open(path, "r", encoding="utf-8") as f:
        return json.load(f)


def manifest_value(manifest, *keys):
    """Follow a chain of keys into manifest.json, failing with the full key path."""
    node = manifest
    for key in keys:
        require(isinstance(node, dict) and key in node,
                "manifest.json has no " + ".".join(str(k) for k in keys))
        node = node[key]
    return node


def read_file(path):
    """The whole file as bytes. Raises BakeError when it is missing."""
    require(os.path.isfile(path), f"missing file: {path}")
    with open(path, "rb") as f:
        return f.read()


def unpack_values(code, data, offset, count, path):
    """count little-endian values of one struct code, read from data at offset."""
    size = struct.calcsize("<" + code)
    require(offset + size * count <= len(data),
            f"{path}: file ends early (needs {offset + size * count} bytes, has {len(data)})")
    return struct.unpack_from(f"<{count}{code}", data, offset)


def check_padded_length(path, data, exact):
    """The file must hold exactly `exact` bytes of content, padded with zeros to 32 bytes."""
    require(len(data) == round_up(exact),
            f"{path}: {len(data)} bytes, layout needs {round_up(exact)} "
            f"({exact} bytes of content, padded to 32)")


def check_manifest_bytes(path, data, entry, key):
    """The file length must equal the manifest's byte count for this file."""
    expected = manifest_value(entry, key)
    require(len(data) == expected, f"{path}: {len(data)} bytes, manifest says {expected}")


def check_finite(path, values):
    """Every value must be a finite number."""
    for value in values:
        require(math.isfinite(value), f"{path}: a value is not finite")


def parse_hull(path, data, entry):
    """Read one .hbs hull and check it. Returns (positions, triangles, edges) as tuples."""
    require(len(data) >= HULL_HEADER.size, f"{path}: shorter than its 32-byte header")
    tag, vert_count, tri_count, edge_count = HULL_HEADER.unpack_from(data, 0)
    require(tag[:2] == b"HB", f"{path}: tag {tag!r} is not an HB tag")
    check_manifest_bytes(path, data, entry, "bytes")
    for key, value in (("vertices", vert_count), ("tris", tri_count), ("edges", edge_count)):
        expected = manifest_value(entry, key)
        require(value == expected, f"{path}: {key} is {value}, manifest says {expected}")
    tri_at = HULL_HEADER.size + HULL_VERTEX_BYTES * vert_count
    edge_at = tri_at + HULL_TRI_BYTES * tri_count
    check_padded_length(path, data, edge_at + HULL_EDGE_BYTES * edge_count)
    positions = unpack_values("f", data, HULL_HEADER.size, TRI_CORNERS * vert_count, path)
    check_finite(path, positions)
    triangles = unpack_values("H", data, tri_at, TRI_CORNERS * tri_count, path)
    edges = unpack_values("H", data, edge_at, EDGE_VALUES * edge_count, path)
    check_hull_topology(path, vert_count, triangles, edges)
    return positions, triangles, edges


def check_hull_topology(path, vert_count, triangles, edges):
    """Indices in range, no degenerate triangle, and every edge sits on its two triangles."""
    tri_count = len(triangles) // TRI_CORNERS
    corners = []
    for t in range(tri_count):
        tri = triangles[TRI_CORNERS * t:TRI_CORNERS * t + TRI_CORNERS]
        require(max(tri) < vert_count, f"{path}: triangle {t} uses a vertex past {vert_count}")
        require(len(set(tri)) == TRI_CORNERS, f"{path}: triangle {t} is degenerate")
        corners.append(set(tri))
    require(2 * (len(edges) // EDGE_VALUES) == TRI_CORNERS * tri_count,
            f"{path}: {len(edges) // EDGE_VALUES} edges do not close {tri_count} triangles")
    seen = set()
    for e in range(len(edges) // EDGE_VALUES):
        v0, v1, t0, t1 = edges[EDGE_VALUES * e:EDGE_VALUES * e + EDGE_VALUES]
        require(max(v0, v1) < vert_count and max(t0, t1) < tri_count,
                f"{path}: edge {e} has an index out of range")
        require(t0 != t1, f"{path}: edge {e} lists one triangle twice")
        pair = (min(v0, v1), max(v0, v1))
        require(pair not in seen, f"{path}: edge {e} is listed twice")
        seen.add(pair)
        require({v0, v1} <= corners[t0] and {v0, v1} <= corners[t1],
                f"{path}: edge {e} is not on its two triangles")


def parse_visible(path, data, normals_path, normals, entry, pivot):
    """Read one .hbv part and its .hbn normals. Returns a dict of the parts of the file."""
    require(len(data) >= VISIBLE_HEADER.size, f"{path}: shorter than its 32-byte header")
    tag, count, px, py, pz, group_count = VISIBLE_HEADER.unpack_from(data, 0)
    require(tag[:2] == b"HB", f"{path}: tag {tag!r} is not an HB tag")
    check_manifest_bytes(path, data, entry, "bytes")
    expected = manifest_value(entry, "records")
    require(count == expected, f"{path}: {count} vertices, manifest says {expected}")
    for axis, value, want in zip("xyz", (px, py, pz), pivot):
        require(abs(value - want) <= PIVOT_TOLERANCE,
                f"{path}: pivot {axis} is {value}, manifest says {want}")
    groups_end = VISIBLE_HEADER.size + GROUP_ENTRY.size * group_count
    vertices_at = round_up(groups_end)
    check_padded_length(path, data, vertices_at + VERTEX_WORDS * 4 * count)
    groups = []
    for g in range(group_count):
        groups.append(GROUP_ENTRY.unpack_from(data, VISIBLE_HEADER.size + GROUP_ENTRY.size * g))
    manifest_groups = [(item["group"], item["first"], item["count"])
                       for item in manifest_value(entry, "light_groups")]
    require(groups == manifest_groups, f"{path}: group table does not match the manifest")
    cursor = 0
    for _, first, size in groups:
        require(first == cursor, f"{path}: group starts at {first}, expected {cursor}")
        cursor += size
    require(cursor == count, f"{path}: groups cover {cursor} of {count} vertices")
    words = unpack_values("I", data, vertices_at, VERTEX_WORDS * count, path)
    flags = set(words[0::VERTEX_WORDS])
    require(flags <= {STRIP_FLAG, LAST_FLAG}, f"{path}: a vertex has flags outside the strip set")
    normal_values = parse_normals(normals_path, normals, count, entry)
    return {"count": count, "groups": groups, "words": words, "normals": normal_values}


def parse_normals(path, data, count, entry):
    """Read one .hbn normal file. Each normal must be unit length."""
    require(len(data) >= NORMAL_HEADER.size, f"{path}: shorter than its 32-byte header")
    tag, n = NORMAL_HEADER.unpack_from(data, 0)
    require(tag[:2] == b"HB", f"{path}: tag {tag!r} is not an HB tag")
    require(n == count, f"{path}: {n} normals, the vertex file has {count}")
    check_manifest_bytes(path, data, entry, "normal_bytes")
    check_padded_length(path, data, NORMAL_HEADER.size + NORMAL_BYTES * n)
    values = unpack_values("f", data, NORMAL_HEADER.size, 3 * n, path)
    check_finite(path, values)
    for i in range(n):
        x, y, z = values[3 * i:3 * i + 3]
        length = math.sqrt(x * x + y * y + z * z)
        require(abs(length - 1.0) <= NORMAL_LENGTH_TOLERANCE,
                f"{path}: normal {i} has length {length:.6f}")
    return values


def parse_texture(path, data):
    """Read one .dt texture and check its header and size. Returns a dict."""
    require(len(data) >= DT_HEADER.size, f"{path}: shorter than its 32-byte header")
    magic, chunk, version, header_size, codebook, _, width, height, control = (
        DT_HEADER.unpack_from(data, 0))
    require(magic == b"DcTx", f"{path}: magic {magic!r} is not DcTx")
    require(chunk == len(data), f"{path}: header says {chunk} bytes, file has {len(data)}")
    require(len(data) % ALIGN_BYTES == 0, f"{path}: length is not a multiple of 32")
    require(version == 0, f"{path}: version {version} is not 0")
    data_at = ALIGN_BYTES * (header_size + 1)
    for side, code_at in ((width, DT_WIDTH_CODE_SHIFT), (height, 0)):
        require(DT_MIN_SIDE <= side <= DT_MAX_SIDE and side & (side - 1) == 0,
                f"{path}: side {side} is not a power of two from 8 to 1024")
        code = side.bit_length() - 4
        have = (control >> code_at) & DT_SIZE_CODE_MASK
        require(have == code, f"{path}: size code {have} does not match side {side}")
    require(control & DT_FLAG_MIP == 0, f"{path}: mipmapped textures are not handled")
    require(control & DT_FLAG_NONTWIDDLED == 0, f"{path}: only twiddled textures are handled")
    require(control & DT_FLAG_STRIDE == 0, f"{path}: stride textures are not handled")
    require(control & DT_FLAG_PARTIAL == 0, f"{path}: partial textures are not handled")
    fmt = (control >> DT_FORMAT_SHIFT) & DT_FORMAT_MASK
    require(fmt in DT_FORMATS, f"{path}: pixel format {fmt} is not handled")
    texel_count = width * height
    if control & DT_FLAG_VQ:
        entries = codebook + 1
        index_count = texel_count // 4
        payload = entries * DT_CODEBOOK_ENTRY_BYTES + index_count
        require(index_count % 2 == 0, f"{path}: index bytes are not an even count")
    else:
        entries = 0
        payload = texel_count * 2
    check_padded_length(path, data, data_at + payload)
    body = data[data_at:data_at + payload]
    words = list(struct.unpack_from(f"<{payload // 2}H", body, 0))
    return {
        "width": width,
        "height": height,
        "fmt": control & DT_FORMAT_FLAGS_MASK,
        "vq": bool(control & DT_FLAG_VQ),
        "fmt_id": fmt,
        "codebook_bytes": entries * DT_CODEBOOK_ENTRY_BYTES,
        "payload_bytes": payload,
        "words": words,
    }


def c_float(value):
    """A C float literal that reads back as the same 32-bit float."""
    try:
        single = struct.unpack("<f", struct.pack("<f", float(value)))[0]
    except OverflowError as err:
        raise BakeError(f"value {value} does not fit a float") from err
    require(math.isfinite(single), f"value {value} is not finite")
    text = "%.9g" % single
    if "." not in text and "e" not in text:
        text += ".0"
    return text + "f"


def c_hex(width):
    """A hex literal of width digits, for unsigned integer arrays."""
    return lambda value: f"0x{value:0{width}x}"


class Header:
    """Collects the lines of the header and a table of what each array holds."""

    def __init__(self, stage):
        self.stage = stage
        self.lines = []
        self.table = []

    def comment(self, text):
        """A one-line comment."""
        self.lines.append(f"/* {text} */")

    def blank(self):
        """An empty line."""
        self.lines.append("")

    def define(self, name, value):
        """A #define with a value written as it is."""
        self.lines.append(f"#define {name} {value}")

    def array(self, ctype, name, items, text_of, size_bytes):
        """One typed array, aligned to 32 bytes, with its byte size noted in the table."""
        require(len(items) > 0, f"{name}: nothing to write")
        self.lines.append(f"static const {ctype} {name}[{len(items)}]")
        self.lines.append("    __attribute__((aligned(32), unused)) = {")
        row = "   "
        for item in items:
            token = " " + text_of(item) + ","
            if len(row) + len(token) > ROW_LIMIT:
                self.lines.append(row)
                row = "   "
            row += token
        if row.strip():
            self.lines.append(row)
        self.lines.append("};")
        self.blank()
        self.table.append((name, len(items), size_bytes))

    def floats(self, name, values):
        """A float array."""
        self.array("float", name, values, c_float, 4 * len(values))

    def u16s(self, name, values):
        """A uint16_t array."""
        self.array("uint16_t", name, values, c_hex(4), 2 * len(values))

    def u32s(self, name, values):
        """A uint32_t array."""
        self.array("uint32_t", name, values, c_hex(8), 4 * len(values))

    def text(self):
        """The whole header as one string, with a final newline."""
        return "\n".join(self.lines) + "\n"


def emit_numbers(out, name, values):
    """Write a short float array of a manifest entry."""
    out.floats(name, [float(v) for v in values])


def emit_hull(out, key, positions, triangles, edges):
    """One shadow hull: positions, triangle indices and edge records."""
    upper = key.upper()
    out.define(f"CORRIDOR_HULL_{upper}_VERTS", len(positions) // TRI_CORNERS)
    out.define(f"CORRIDOR_HULL_{upper}_TRIS", len(triangles) // TRI_CORNERS)
    out.define(f"CORRIDOR_HULL_{upper}_EDGES", len(edges) // EDGE_VALUES)
    out.floats(f"corridor_hull_{key}_positions", positions)
    out.u16s(f"corridor_hull_{key}_triangles", triangles)
    out.u16s(f"corridor_hull_{key}_edges", edges)


def emit_part(out, key, part, pivot):
    """One visible part: vertex words, normals, group table and pivot."""
    upper = key.upper()
    groups = [value for entry in part["groups"] for value in entry]
    out.define(f"CORRIDOR_PART_{upper}_VERTS", part["count"])
    out.define(f"CORRIDOR_PART_{upper}_GROUPS", len(part["groups"]))
    out.u32s(f"corridor_part_{key}_words", list(part["words"]))
    out.floats(f"corridor_part_{key}_normals", part["normals"])
    out.u32s(f"corridor_part_{key}_groups", groups)
    out.floats(f"corridor_part_{key}_pivot", pivot)


def emit_texture(out, key, tex):
    """One texture: its size, PVR format flags, byte count and the data words."""
    upper = key.upper()
    out.define(f"CORRIDOR_TEX_{upper}_W", tex["width"])
    out.define(f"CORRIDOR_TEX_{upper}_H", tex["height"])
    out.define(f"CORRIDOR_TEX_{upper}_FMT", f"0x{tex['fmt']:08x}")
    out.define(f"CORRIDOR_TEX_{upper}_BYTES", tex["payload_bytes"])
    out.define(f"CORRIDOR_TEX_{upper}_CODEBOOK_BYTES", tex["codebook_bytes"])
    out.define(f"CORRIDOR_TEX_{upper}_VQ", 1 if tex["vq"] else 0)
    out.u16s(f"corridor_tex_{key}", tex["words"])


def gather_stage(asset_dir, stage, manifest):
    """Read every file the stage needs. Returns the list of (kind, key, data...) records."""
    export_dir = os.path.join(asset_dir, "export")
    tex_dir = os.path.join(asset_dir, "textures")
    records = {"hulls": [], "proxies": [], "parts": [], "textures": []}
    for hull_stage, name, key in HULLS:
        if hull_stage > stage:
            continue
        path = os.path.join(export_dir, name + ".hbs")
        entry = manifest_value(manifest, "hulls", name)
        records["hulls"].append((key, path, read_file(path), entry))
    proxies = manifest.get("proxies", {})
    for proxy_stage, name, key in PROXIES:
        if proxy_stage > stage or name not in proxies:
            continue
        entry = proxies[name]
        inset = manifest_value(entry, "inset_min_surface")
        require(inset >= PROXY_MIN_INSET,
                f"manifest proxies.{name}.inset_min_surface is {inset}, "
                f"needs at least {PROXY_MIN_INSET}")
        path = os.path.join(export_dir, name + ".hbs")
        records["proxies"].append((key, path, read_file(path), entry))
    pivots = manifest_value(manifest, "pivots_in_body_frame")
    for part_stage, stem, key, pivot_key in PARTS:
        if part_stage > stage:
            continue
        hbv_path = os.path.join(export_dir, stem + ".hbv")
        hbn_path = os.path.join(export_dir, stem + ".hbn")
        entry = manifest_value(manifest, "visible", stem)
        records["parts"].append((key, hbv_path, read_file(hbv_path), hbn_path,
                                 read_file(hbn_path), entry,
                                 manifest_value(pivots, pivot_key)))
    for tex_stage, stem, key in TEXTURES:
        if tex_stage > stage:
            continue
        path = os.path.join(tex_dir, stem + ".dt")
        records["textures"].append((key, path, read_file(path)))
    return records


PREAMBLE = (
    "/*",
    " * Corridor demo data baked from the exported model. Generated file: do not edit.",
    " * Made by tools/bake_corridor.py, stage {stage}. Include it once per program.",
    " * Arrays are aligned to 32 bytes. Positions and normals are float. Vertex words and",
    " * group tables are uint32_t. Textures and hull indices are uint16_t.",
    " */",
    "#ifndef HACC_CORRIDOR_BAKED_H",
    "#define HACC_CORRIDOR_BAKED_H",
    "",
    "#include <stdint.h>",
    "",
    "#define CORRIDOR_BAKED_STAGE {stage}",
    "",
)


def build_header(asset_dir, stage):
    """Read the asset folder for one stage and return (header text, table of arrays)."""
    manifest = load_manifest(asset_dir)
    records = gather_stage(asset_dir, stage, manifest)
    out = Header(stage)
    out.lines.extend(line.format(stage=stage) for line in PREAMBLE)
    out.comment("Stage 1: the shadow cage hull, the pivots and the lantern light.")
    out.blank()
    emit_hull_block(out, records)
    pivots = manifest_value(manifest, "pivots_in_body_frame")
    emit_numbers(out, "corridor_lamp_pivot", manifest_value(pivots, "lamp"))
    emit_numbers(out, "corridor_body_pivot", manifest_value(pivots, "body"))
    light = manifest_value(manifest, "lantern_light")
    emit_numbers(out, "corridor_lantern_light_position", manifest_value(light, "position"))
    emit_numbers(out, "corridor_lantern_light_colour", manifest_value(light, "colour"))
    out.define("CORRIDOR_LANTERN_LIGHT_WATTS", c_float(manifest_value(light, "watts")))
    out.define("CORRIDOR_LANTERN_LIGHT_RADIUS", c_float(manifest_value(light, "radius")))
    out.blank()
    if stage >= 2:
        emit_stage2(out, manifest, records)
    if stage >= 3:
        emit_stage3(out, manifest, records)
    out.lines.append("#endif")
    return out.text(), out.table


def emit_hull_block(out, records):
    """Write each hull the stage uses, with a comment that names its file."""
    for key, path, data, entry in records["hulls"]:
        positions, triangles, edges = parse_hull(path, data, entry)
        out.comment(f"Shadow hull {key}, from {os.path.basename(path)}.")
        emit_hull(out, key, positions, triangles, edges)
        out.blank()


def emit_stage2(out, manifest, records):
    """Stage 2: the visible parts, the textures and the eye sprite."""
    out.comment("Stage 2: visible parts, textures and the eye sprite.")
    out.blank()
    for key, path, data, entry in records["proxies"]:
        positions, triangles, edges = parse_hull(path, data, entry)
        out.comment(f"Shadow proxy {key}, from {os.path.basename(path)}, inset "
                    f"{manifest_value(entry, 'inset_min_surface')} inside the skin.")
        emit_hull(out, key, positions, triangles, edges)
        out.blank()
    for key, hbv_path, hbv, hbn_path, hbn, entry, pivot in records["parts"]:
        part = parse_visible(hbv_path, hbv, hbn_path, hbn, entry, pivot)
        emit_part(out, key, part, pivot)
    for key, path, data in records["textures"]:
        if key == "smoke_puff":
            continue
        tex = parse_texture(path, data)
        if key in BUMP_TEXTURES:
            require(tex["fmt_id"] == BUMP_FORMAT, f"{path}: a normal map must be BUMP")
        out.comment(f"Texture {key}: {DT_FORMATS[tex['fmt_id']]}, {tex['width']} x "
                    f"{tex['height']}, {'VQ' if tex['vq'] else 'plain'}.")
        emit_texture(out, key, tex)
    eye = manifest_value(manifest, "eye_sprite")
    emit_numbers(out, "corridor_eye_centre", manifest_value(eye, "centre"))
    out.define("CORRIDOR_EYE_RADIUS", c_float(manifest_value(eye, "radius")))
    out.blank()


def emit_stage3(out, manifest, records):
    """Stage 3: the smoke numbers and the smoke puff texture."""
    out.comment("Stage 3: smoke numbers and the smoke puff texture.")
    out.blank()
    smoke = manifest_value(manifest, "smoke")
    emit_numbers(out, "corridor_smoke_centre", manifest_value(smoke, "vol_cloud_centre"))
    emit_numbers(out, "corridor_smoke_size", manifest_value(smoke, "vol_cloud_size"))
    sprites = manifest_value(smoke, "fallback_sprites")
    require(len(sprites) == SMOKE_SPRITE_COUNT,
            f"manifest smoke.fallback_sprites has {len(sprites)} entries, want "
            f"{SMOKE_SPRITE_COUNT}")
    flat = []
    for index, sprite in enumerate(sprites):
        require(len(sprite) == 3, f"manifest smoke sprite {index} is not three numbers")
        flat.extend(float(v) for v in sprite)
    out.define("CORRIDOR_SMOKE_SPRITE_COUNT", SMOKE_SPRITE_COUNT)
    out.define("CORRIDOR_SMOKE_SPRITE_SIZE",
               c_float(manifest_value(smoke, "fallback_sprite_size")))
    out.floats("corridor_smoke_sprites", flat)
    for key, path, data in records["textures"]:
        if key != "smoke_puff":
            continue
        tex = parse_texture(path, data)
        emit_texture(out, key, tex)


def write_output(path, text):
    """Write the header. This is the only file the tool writes."""
    folder = os.path.dirname(os.path.abspath(path))
    os.makedirs(folder, exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def print_table(table):
    """Print each array with its element count and byte size."""
    total = 0
    for name, count, size in table:
        total += size
        print(f"  {name:<40} {count:>8} items {size:>9} bytes")
    print(f"  {'total array bytes':<40} {'':>8}       {total:>9} bytes")


def main(argv=None):
    """Command line entry. Returns 0 on success; a problem ends with a message and status 1."""
    parser = argparse.ArgumentParser(description="Bake the corridor demo data for HACC.")
    parser.add_argument("--asset-dir", required=True,
                        help="folder that holds export/ and textures/")
    parser.add_argument("--stage", type=int, choices=STAGE_CHOICES, default=DEFAULT_STAGE,
                        help="1 cage and numbers, 2 body and parts, 3 smoke")
    parser.add_argument("--out", required=True, help="C header to write")
    args = parser.parse_args(argv)
    if not os.path.isdir(args.asset_dir):
        raise SystemExit(f"bake_corridor: asset folder not found: {args.asset_dir}")
    try:
        text, table = build_header(args.asset_dir, args.stage)
    except BakeError as err:
        raise SystemExit(f"bake_corridor: {err}")
    write_output(args.out, text)
    print(f"stage {args.stage}: wrote {args.out}")
    print_table(table)
    return 0


if __name__ == "__main__":
    sys.exit(main())
