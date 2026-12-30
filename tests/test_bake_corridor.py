#!/usr/bin/env python3
# HACC (Holly ACC2) - tests/test_bake_corridor.py
# HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
"""Host test for tools/bake_corridor.py. Run with: python tests/test_bake_corridor.py

Every test writes a small asset folder of its own (a tetrahedron for each hull, small parts,
small textures and a manifest that matches them), runs the tool on it and reads back the
header. The scratch folder is the TEMP folder when it is set, otherwise build/test-scratch in
this repository. Nothing is written next to the real asset folder.
"""

import contextlib
import importlib.util
import io
import itertools
import json
import math
import os
import re
import shutil
import struct
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SPEC = importlib.util.spec_from_file_location(
    "bake_corridor", os.path.join(HERE, "..", "tools", "bake_corridor.py"))
bake = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(bake)

SCRATCH = os.environ.get("TEMP") or os.path.join(HERE, "..", "build", "test-scratch")

# The layouts written here are the ones in the tool's docstring. They are repeated, not
# imported, so that a change to the tool's constants cannot hide itself from this test.
HULL = struct.Struct("<4s3I16x")
VISIBLE = struct.Struct("<4sI3fI8x")
NORMAL = struct.Struct("<4sI24x")
GROUP = struct.Struct("<3I")
DT = struct.Struct("<4sIBBBBHHI12x")

TETRA_VERTS = [(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0)]
TETRA_TRIS = [(0, 2, 1), (0, 1, 3), (0, 3, 2), (1, 2, 3)]
PIVOTS = {
    "body": (0.0, 0.0, 0.0),
    "lamp": (-0.5, 1.25, 1.5),
}
PARTS = (
    ("hb_body", "body", "body", ((0, 0, 3), (1, 3, 1))),
    ("hb_hood", "hood", "body", ((3, 0, 2),)),
    ("hb_lamp_frame", "lamp_frame", "lamp", ((0, 0, 4),)),
    ("hb_lamp_glass", "lamp_glass", "lamp", ((0, 0, 2),)),
)
TEXTURES = (
    ("hb_body", 16, 16, 1, True),
    ("hb_hood", 8, 8, 1, True),
    ("hb_lamp_frame", 8, 8, 1, True),
    ("hb_body_normal", 8, 8, 4, False),
    ("hb_hood_normal", 8, 8, 4, False),
    ("hb_glass_mask", 8, 8, 2, False),
    ("hb_glass_tinted", 8, 8, 2, False),
    ("hb_eye_glow", 8, 8, 2, False),
    ("hb_smoke_puff", 8, 8, 2, False),
)
HULL_NAMES = (
    ("hb_shadow_cage", None),
    ("hb_shadow_torso", None),
    ("hb_shadow_hood_left", None),
    ("hb_shadow_hood_right", None),
    ("hb_shadow_lantern_upper_arm", None),
    ("hb_shadow_lantern_forearm", None),
    ("hb_shadow_other_upper_arm", None),
    ("hb_shadow_other_forearm", None),
)


def round32(count):
    """The smallest multiple of 32 that is at least count."""
    return count + (-count) % 32


def pad32(data):
    """Pad with zero bytes to a multiple of 32."""
    return data + b"\0" * (round32(len(data)) - len(data))


def hull_file(verts, tris):
    """A closed hull in the .hbs layout: positions, triangles, then one edge per vertex pair."""
    edges = []
    for a, b in itertools.combinations(range(len(verts)), 2):
        shared = [t for t, tri in enumerate(tris) if a in tri and b in tri]
        edges.append((a, b, shared[0], shared[1]))
    body = HULL.pack(b"HBSC", len(verts), len(tris), len(edges))
    body += struct.pack("<%df" % (3 * len(verts)), *[c for v in verts for c in v])
    body += struct.pack("<%dH" % (3 * len(tris)), *[i for tri in tris for i in tri])
    body += struct.pack("<%dH" % (4 * len(edges)), *[i for edge in edges for i in edge])
    return pad32(body)


def visible_file(count, groups, pivot, seed):
    """A visible part in the .hbv layout. Vertex words are patterned from the seed."""
    body = VISIBLE.pack(b"HBBD", count, *pivot, len(groups))
    body += b"".join(GROUP.pack(*g) for g in groups)
    body = pad32(body)
    words = []
    for i in range(count):
        flags = 0xF0000000 if i == count - 1 else 0xE0000000
        words.extend([flags, seed + i, seed * 2 + i, seed * 3 + i, i, seed, 0xFFFFFFFF, 0])
    body += struct.pack("<%dI" % len(words), *words)
    return pad32(body)


def normals_file(count, seed):
    """Unit normals in the .hbn layout."""
    body = NORMAL.pack(b"HBNM", count)
    values = []
    for i in range(count):
        angle = 0.3 * (i + seed)
        values.extend([math.cos(angle), math.sin(angle), 0.0])
    body += struct.pack("<%df" % len(values), *values)
    return pad32(body)


def dt_file(width, height, fmt, vq, seed):
    """A .dt texture in the KallistiOS layout: 32-byte header, then the data."""
    control = (fmt << 27) | ((width.bit_length() - 4) << 3) | (height.bit_length() - 4)
    entries = 256
    if vq:
        control |= 1 << 30
        count = entries * 8 + width * height // 4
        payload = bytes((seed * 7 + i * 13) & 0xFF for i in range(count))
    else:
        payload = bytes((seed * 5 + i * 3) & 0xFF for i in range(width * height * 2))
    total = round32(DT.size + len(payload))
    head = DT.pack(b"DcTx", total, 0, 0, entries - 1 if vq else 0, 0, width, height, control)
    return pad32(head + payload)


def manifest_for(files):
    """The manifest entries that describe the files written by make_assets."""
    return {
        "pivots_in_body_frame": {k: list(v) for k, v in PIVOTS.items()},
        "visible": {
            stem: {
                "bytes": files["visible"][stem][0],
                "normal_bytes": files["visible"][stem][1],
                "records": files["visible"][stem][2],
                "light_groups": [{"group": g, "first": f, "count": c}
                                 for g, f, c in files["groups"][stem]],
            }
            for stem in files["visible"]
        },
        "hulls": {
            name: {"bytes": size, "vertices": 4, "tris": 4, "edges": 6}
            for name, size in files["hulls"].items()
        },
        "eye_sprite": {"centre": [0.0, 1.8, 0.4], "radius": 0.044},
        "lantern_light": {"position": [-0.4, 1.0, 1.3], "colour": [0.42, 0.1, 0.09],
                          "watts": 77.0, "radius": 0.159},
        "smoke": {
            "vol_cloud_centre": [0.0, -0.1, -0.1],
            "vol_cloud_size": [1.78, 1.33, 1.72],
            "fallback_sprites": [[0.01 * i, 0.02 * i, -0.03 * i] for i in range(16)],
            "fallback_sprite_size": 0.45,
        },
    }


def make_assets(root):
    """Write a full synthetic asset folder under root and return its path."""
    asset = os.path.join(root, "final")
    export = os.path.join(asset, "export")
    textures = os.path.join(asset, "textures")
    os.makedirs(export)
    os.makedirs(textures)
    files = {"hulls": {}, "visible": {}, "groups": {}}
    for name, _ in HULL_NAMES:
        data = hull_file(TETRA_VERTS, TETRA_TRIS)
        files["hulls"][name] = len(data)
        with open(os.path.join(export, name + ".hbs"), "wb") as f:
            f.write(data)
    for seed, (stem, key, pivot_key, groups) in enumerate(PARTS, start=1):
        count = sum(c for _, _, c in groups)
        hbv = visible_file(count, groups, PIVOTS[pivot_key], seed)
        hbn = normals_file(count, seed)
        files["visible"][stem] = (len(hbv), len(hbn), count)
        files["groups"][stem] = groups
        with open(os.path.join(export, stem + ".hbv"), "wb") as f:
            f.write(hbv)
        with open(os.path.join(export, stem + ".hbn"), "wb") as f:
            f.write(hbn)
    for seed, (stem, width, height, fmt, vq) in enumerate(TEXTURES, start=1):
        with open(os.path.join(textures, stem + ".dt"), "wb") as f:
            f.write(dt_file(width, height, fmt, vq, seed))
    with open(os.path.join(export, "manifest.json"), "w", encoding="utf-8") as f:
        json.dump(manifest_for(files), f)
    return asset


def run_tool(asset, stage, out):
    """Run the tool quietly. Returns the header text."""
    with contextlib.redirect_stdout(io.StringIO()):
        bake.main(["--asset-dir", asset, "--stage", str(stage), "--out", out])
    with open(out, "r", encoding="utf-8") as f:
        return f.read()


def array_values(text, name):
    """Read the values of one array back from the header, as ints or floats."""
    pattern = (r"static const (\w+) " + re.escape(name)
               + r"\[(\d+)\]\s*__attribute__\(\(aligned\(32\), unused\)\) = \{(.*?)\};")
    match = re.search(pattern, text, re.S)
    if match is None:
        raise AssertionError("array not found: " + name)
    count = int(match.group(2))
    tokens = [t.strip() for t in match.group(3).replace("\n", " ").split(",") if t.strip()]
    values = [int(t, 16) if t.startswith("0x") else float(t.rstrip("f")) for t in tokens]
    if len(values) != count:
        raise AssertionError(f"{name}: {len(values)} values, declared {count}")
    return match.group(1), values


def single_precision(value):
    """The float32 value nearest to value."""
    return struct.unpack("<f", struct.pack("<f", value))[0]


class BakeCorridor(unittest.TestCase):
    def setUp(self):
        os.makedirs(SCRATCH, exist_ok=True)
        self.root = tempfile.mkdtemp(dir=SCRATCH)
        self.asset = make_assets(self.root)
        self.out = os.path.join(self.root, "out", "corridor_baked.h")

    def tearDown(self):
        shutil.rmtree(self.root, ignore_errors=True)

    def bake(self, stage):
        return run_tool(self.asset, stage, self.out)

    def failing_bake(self, stage):
        with contextlib.redirect_stdout(io.StringIO()):
            with self.assertRaises(SystemExit) as caught:
                bake.main(["--asset-dir", self.asset, "--stage", str(stage),
                           "--out", self.out])
        return str(caught.exception)

    def test_stage1_has_cage_and_numbers_only(self):
        text = self.bake(1)
        self.assertIn("#define CORRIDOR_BAKED_STAGE 1", text)
        self.assertIn("#define CORRIDOR_HULL_CAGE_VERTS 4", text)
        self.assertIn("#define CORRIDOR_HULL_CAGE_TRIS 4", text)
        self.assertIn("#define CORRIDOR_HULL_CAGE_EDGES 6", text)
        self.assertIn("corridor_hull_cage_positions[12]", text)
        self.assertIn("corridor_hull_cage_triangles[12]", text)
        self.assertIn("corridor_hull_cage_edges[24]", text)
        self.assertIn("corridor_lamp_pivot[3]", text)
        self.assertIn("corridor_body_pivot[3]", text)
        self.assertIn("corridor_lantern_light_position[3]", text)
        self.assertIn("corridor_lantern_light_colour[3]", text)
        self.assertNotIn("corridor_part_", text)
        self.assertNotIn("corridor_tex_", text)
        self.assertNotIn("corridor_hull_torso", text)

    def test_stage2_adds_body_hulls_parts_and_textures(self):
        text = self.bake(2)
        self.assertIn("#define CORRIDOR_BAKED_STAGE 2", text)
        self.assertIn("corridor_hull_torso_positions[12]", text)
        self.assertIn("corridor_part_body_words[32]", text)
        self.assertIn("corridor_part_body_normals[12]", text)
        self.assertIn("corridor_tex_body[", text)
        self.assertIn("corridor_tex_eye_glow[", text)
        self.assertIn("corridor_eye_centre[3]", text)
        self.assertNotIn("corridor_tex_smoke_puff", text)
        self.assertNotIn("corridor_smoke", text)

    def add_proxy(self, inset):
        """Write a tetrahedron as the body proxy and list it in the manifest."""
        export = os.path.join(self.asset, "export")
        data = hull_file(TETRA_VERTS, TETRA_TRIS)
        with open(os.path.join(export, "hb_proxy_body.hbs"), "wb") as f:
            f.write(data)
        path = os.path.join(export, "manifest.json")
        with open(path, "r", encoding="utf-8") as f:
            manifest = json.load(f)
        manifest["proxies"] = {"hb_proxy_body": {"bytes": len(data), "vertices": 4, "tris": 4,
                                                 "edges": 6, "inset_min_surface": inset}}
        with open(path, "w", encoding="utf-8") as f:
            json.dump(manifest, f)

    def test_proxy_is_optional(self):
        self.assertNotIn("PROXY_BODY", self.bake(2))

    def test_listed_proxy_is_baked(self):
        self.add_proxy(0.02)
        text = self.bake(2)
        self.assertIn("#define CORRIDOR_HULL_PROXY_BODY_TRIS 4", text)
        self.assertIn("corridor_hull_proxy_body_edges[24]", text)

    def test_shallow_proxy_is_refused(self):
        self.add_proxy(0.005)
        message = self.failing_bake(2)
        self.assertIn("inset_min_surface", message)

    def test_stage3_adds_smoke(self):
        text = self.bake(3)
        self.assertIn("#define CORRIDOR_BAKED_STAGE 3", text)
        self.assertIn("corridor_smoke_centre[3]", text)
        self.assertIn("corridor_smoke_sprites[48]", text)
        self.assertIn("#define CORRIDOR_SMOKE_SPRITE_COUNT 16", text)
        self.assertIn("corridor_tex_smoke_puff[", text)

    def test_arrays_hold_the_file_bytes(self):
        text = self.bake(3)
        export = os.path.join(self.asset, "export")
        textures = os.path.join(self.asset, "textures")
        with open(os.path.join(export, "hb_shadow_torso.hbs"), "rb") as f:
            data = f.read()
        verts = struct.unpack_from("<12f", data, 32)
        _, got = array_values(text, "corridor_hull_torso_positions")
        self.assertEqual([single_precision(v) for v in got], list(verts))
        with open(os.path.join(export, "hb_body.hbv"), "rb") as f:
            hbv = f.read()
        # The body has two groups, so its group table is 24 bytes and the vertices start at
        # the next 32-byte boundary, byte 64.
        _, words = array_values(text, "corridor_part_body_words")
        self.assertEqual(words, list(struct.unpack_from("<%dI" % len(words), hbv, 64)))
        with open(os.path.join(export, "hb_body.hbn"), "rb") as f:
            hbn = f.read()
        _, normals = array_values(text, "corridor_part_body_normals")
        self.assertEqual([single_precision(v) for v in normals],
                         list(struct.unpack_from("<%df" % len(normals), hbn, 32)))
        with open(os.path.join(textures, "hb_body.dt"), "rb") as f:
            dt = f.read()
        payload = dt[32:32 + 256 * 8 + 16 * 16 // 4]
        _, texels = array_values(text, "corridor_tex_body")
        self.assertEqual(struct.pack("<%dH" % len(texels), *texels), payload)
        with open(os.path.join(textures, "hb_eye_glow.dt"), "rb") as f:
            dt = f.read()
        _, glow = array_values(text, "corridor_tex_eye_glow")
        self.assertEqual(struct.pack("<%dH" % len(glow), *glow), dt[32:32 + 8 * 8 * 2])

    def test_texture_defines(self):
        text = self.bake(2)
        self.assertIn("#define CORRIDOR_TEX_BODY_W 16", text)
        self.assertIn("#define CORRIDOR_TEX_BODY_FMT 0x48000000", text)
        self.assertIn("#define CORRIDOR_TEX_BODY_VQ 1", text)
        self.assertIn("#define CORRIDOR_TEX_BODY_CODEBOOK_BYTES 2048", text)
        self.assertIn("#define CORRIDOR_TEX_BODY_BYTES 2112", text)
        self.assertIn("#define CORRIDOR_TEX_EYE_GLOW_VQ 0", text)
        self.assertIn("#define CORRIDOR_TEX_BODY_NORMAL_FMT 0x20000000", text)
        self.assertIn("#define CORRIDOR_TEX_GLASS_MASK_FMT 0x10000000", text)

    def test_layout_of_lines_and_alignment(self):
        text = self.bake(3)
        self.assertTrue(all(len(line) <= 100 for line in text.split("\n")))
        arrays = re.findall(r"^static const \w+ \w+\[\d+\]$", text, re.M)
        aligned = re.findall(r"aligned\(32\), unused", text)
        self.assertEqual(len(arrays), len(aligned))
        self.assertGreater(len(arrays), 40)
        self.assertNotIn("const void", text)

    def test_only_the_out_file_is_written(self):
        before = sorted(os.path.relpath(os.path.join(d, f), self.asset)
                        for d, _, names in os.walk(self.asset) for f in names)
        self.bake(3)
        after = sorted(os.path.relpath(os.path.join(d, f), self.asset)
                       for d, _, names in os.walk(self.asset) for f in names)
        self.assertEqual(before, after)
        self.assertTrue(os.path.isfile(self.out))

    def test_output_is_repeatable(self):
        first = self.bake(3)
        second_out = os.path.join(self.root, "again", "corridor_baked.h")
        second = run_tool(self.asset, 3, second_out)
        self.assertEqual(first, second)

    def test_truncated_hull_is_refused(self):
        path = os.path.join(self.asset, "export", "hb_shadow_cage.hbs")
        with open(path, "rb") as f:
            data = f.read()
        with open(path, "wb") as f:
            f.write(data[:-32])
        message = self.failing_bake(1)
        self.assertIn("hb_shadow_cage.hbs", message)

    def test_hull_count_must_match_manifest(self):
        import json
        path = os.path.join(self.asset, "export", "manifest.json")
        with open(path, "r", encoding="utf-8") as f:
            manifest = json.load(f)
        manifest["hulls"]["hb_shadow_cage"]["vertices"] = 5
        with open(path, "w", encoding="utf-8") as f:
            json.dump(manifest, f)
        message = self.failing_bake(1)
        self.assertIn("vertices is 4, manifest says 5", message)

    def test_hull_edge_must_sit_on_its_triangles(self):
        path = os.path.join(self.asset, "export", "hb_shadow_cage.hbs")
        with open(path, "rb") as f:
            data = bytearray(f.read())
        # The first edge record sits after the vertices and triangles. Point its first
        # triangle at a triangle that does not hold both of its vertices.
        edge_at = 32 + 12 * 4 + 6 * 4
        v0, v1, t0, t1 = struct.unpack_from("<4H", data, edge_at)
        wrong = next(t for t in range(4) if v0 not in TETRA_TRIS[t] or v1 not in TETRA_TRIS[t])
        struct.pack_into("<H", data, edge_at + 4, wrong)
        with open(path, "wb") as f:
            f.write(bytes(data))
        message = self.failing_bake(1)
        self.assertIn("is not on its two triangles", message)

    def test_mipmapped_texture_is_refused(self):
        path = os.path.join(self.asset, "textures", "hb_eye_glow.dt")
        with open(path, "rb") as f:
            data = bytearray(f.read())
        control = struct.unpack_from("<I", data, 16)[0] | (1 << 31)
        struct.pack_into("<I", data, 16, control)
        with open(path, "wb") as f:
            f.write(bytes(data))
        message = self.failing_bake(2)
        self.assertIn("mipmapped", message)

    def test_normal_must_be_unit_length(self):
        path = os.path.join(self.asset, "export", "hb_body.hbn")
        with open(path, "rb") as f:
            data = bytearray(f.read())
        struct.pack_into("<3f", data, 32, 2.0, 0.0, 0.0)
        with open(path, "wb") as f:
            f.write(bytes(data))
        message = self.failing_bake(2)
        self.assertIn("normal 0 has length", message)

    def test_missing_asset_folder_is_refused(self):
        missing = os.path.join(self.root, "no-such-folder")
        with contextlib.redirect_stdout(io.StringIO()):
            with self.assertRaises(SystemExit) as caught:
                bake.main(["--asset-dir", missing, "--stage", "1", "--out", self.out])
        self.assertIn("asset folder not found", str(caught.exception))
        self.assertFalse(os.path.exists(self.out))


if __name__ == "__main__":
    unittest.main(verbosity=2)
