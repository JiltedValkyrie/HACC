#!/usr/bin/env python3
# HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
"""Host test for tools/bake_pbr.py. Run with: python tests/test_bake_pbr.py"""

import importlib.util
import math
import os
import sys
import tempfile
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
SPEC = importlib.util.spec_from_file_location(
    "bake_pbr", os.path.join(HERE, "..", "tools", "bake_pbr.py"))
bake = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(bake)


def one_texel(nx, ny, nz):
    """Encode one normal and return its (S, R) bytes."""
    texel = int(bake.encode_bump(np.array([[nx]]), np.array([[ny]]), np.array([[nz]]))[0, 0])
    return texel >> 8, texel & 0xFF


class BumpEncoding(unittest.TestCase):
    def test_known_normals(self):
        half = math.sqrt(0.5)
        self.assertEqual(one_texel(0.0, 0.0, 1.0), (255, 0))      # straight out
        self.assertEqual(one_texel(1.0, 0.0, 0.0), (0, 0))        # flat, along +u
        self.assertEqual(one_texel(0.0, 1.0, 0.0), (0, 64))       # flat, along +v
        self.assertEqual(one_texel(-1.0, 0.0, 0.0), (0, 128))     # flat, along -u
        self.assertEqual(one_texel(0.0, -1.0, 0.0), (0, 192))     # flat, along -v
        self.assertEqual(one_texel(half, 0.0, half), (128, 0))    # 45 degrees up (127.5)
        self.assertEqual(one_texel(0.0, 0.0, -1.0)[0], 0)         # below the surface

    def test_dome_is_lit_from_the_light_side(self):
        n = bake.TILE_SIDE
        texels = bake.encode_bump(*bake.dome_normals(n))
        # Light along +u (Q = 0): the right side of the dome must be the bright one.
        level = bake.bump_level(texels, 0, 0, 255, 0)
        self.assertGreater(level[n // 2, n - 8], level[n // 2, 7] + 100.0)
        # Light along +v (Q = 64): the lower side, since v runs down the image.
        level = bake.bump_level(texels, 0, 0, 255, 64)
        self.assertGreater(level[n - 8, n // 2], level[7, n // 2] + 100.0)

    def test_flat_field_gives_flat_normals(self):
        nx, ny, nz = bake.normals_from_height(np.full((8, 8), 0.5), 4.0)
        self.assertTrue(np.all(bake.encode_bump(nx, ny, nz) == 0xFF00))


class Twiddle(unittest.TestCase):
    def test_two_by_two(self):
        # Row order (0,0) (1,0) / (0,1) (1,1) as (x, y); twiddled order has y in the low bit.
        values = np.array([[10, 11], [12, 13]], dtype=np.uint16)
        self.assertEqual(bake.twiddle(values).tolist(), [10, 12, 11, 13])

    def test_four_by_four(self):
        values = np.arange(16, dtype=np.uint16).reshape(4, 4)
        self.assertEqual(bake.twiddle(values).tolist(),
                         [0, 4, 1, 5, 8, 12, 9, 13, 2, 6, 3, 7, 10, 14, 11, 15])


class Tiling(unittest.TestCase):
    def assert_tiles(self, field, name):
        """The step across the wrap must be no larger than the largest step inside."""
        for axis in (0, 1):
            inner = np.abs(np.diff(field, axis=axis)).max()
            first = np.take(field, 0, axis=axis)
            last = np.take(field, -1, axis=axis)
            self.assertLessEqual(np.abs(first - last).max(), inner + 1e-9, name)

    def test_building_blocks(self):
        self.assert_tiles(bake.pn(64, 8, 1), "pn")
        self.assert_tiles(bake.fbm(64, 4, 3, 2), "fbm")
        f1, f2 = bake.worley(64, 5, 3)
        self.assert_tiles(f1, "worley F1")
        self.assert_tiles(f2, "worley F2")

    def test_material_heights(self):
        for material in bake.MATERIALS:
            height, colour = bake.RECIPES[material](bake.SEEDS[material])
            self.assertEqual(height.shape, (bake.FULL, bake.FULL))
            self.assertEqual(colour.shape, (bake.FULL, bake.FULL, 3))
            self.assertGreaterEqual(height.min(), 0.0)
            self.assertLessEqual(height.max(), 1.0)
            if material != "brick":       # brick has hard edges inside as well as across
                self.assert_tiles(height, material)


class Layout(unittest.TestCase):
    def test_sizes(self):
        textures, _ = bake.bake_all(["wood", "ground"], [128], "vq")
        by_name = {tex.name: tex for tex in textures}
        for tex in textures:
            self.assertEqual(tex.padded_bytes % 32, 0, tex.name)
            self.assertGreaterEqual(tex.padded_bytes, tex.used_bytes, tex.name)
        # VQ with mipmaps: codebook, one byte for 1 x 1, then (side / 2)^2 for each level.
        index_bytes = 1 + sum((s // 2) ** 2 for s in (2, 4, 8, 16, 32, 64, 128))
        self.assertEqual(by_name["pbr_wood_128_albedo"].used_bytes, 2048 + index_bytes)
        self.assertEqual(by_name["pbr_wood_128_bump"].used_bytes, 128 * 128 * 2)
        # RGB565 with mipmaps: 3 texels of padding, then every level from 1 x 1.
        texels = 3 + sum(s * s for s in (1, 2, 4, 8, 16, 32, 64))
        self.assertEqual(by_name["pbr_ground_detail"].used_bytes, texels * 2)
        self.assertEqual(by_name["pbr_dome_bump"].used_bytes, 64 * 64 * 2)

    def test_rgb565_albedo_size(self):
        textures, _ = bake.bake_all(["wood"], [128], "rgb565")
        texels = 3 + sum(s * s for s in (1, 2, 4, 8, 16, 32, 64, 128))
        self.assertEqual(textures[0].used_bytes, texels * 2)

    def test_vq_top_level_decodes_close_to_the_source(self):
        rgb = np.repeat(bake.fbm(64, 4, 3, 9)[..., None], 3, axis=2)
        _, shown = bake.encode_vq_mips(rgb, 5)
        self.assertLess(np.abs(shown - rgb).mean(), 0.03)


class Repeatable(unittest.TestCase):
    def test_same_bytes_twice(self):
        with tempfile.TemporaryDirectory(dir=os.environ.get("TEMP")) as folder:
            paths = [os.path.join(folder, name) for name in ("a.h", "b.h")]
            for path in paths:
                bake.main(["--out", path, "--materials", "stone", "--size", "128"])
            with open(paths[0], "rb") as f:
                first = f.read()
            with open(paths[1], "rb") as f:
                second = f.read()
            # The two files differ only in the output path named in the comment.
            strip = lambda data: [line for line in data.split(b"\n") if b".h" not in line]
            self.assertEqual(strip(first), strip(second))
            self.assertTrue(all(len(line) <= 100 for line in first.split(b"\n")))


if __name__ == "__main__":
    sys.stdout = open(os.devnull, "w")     # the tool prints its VRAM table; keep it quiet
    unittest.main(argv=[sys.argv[0]], verbosity=1)
