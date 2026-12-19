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


class HeightTexture(unittest.TestCase):
    def test_pack_puts_the_first_texel_in_the_low_bits(self):
        # Twiddled order of a 2 x 2 texture is (0,0) (0,1) (1,0) (1,1) as (x, y).
        levels = np.array([[1, 2], [3, 4]], dtype=np.uint8)
        self.assertEqual(bake.pack_pal4(levels).tolist(), [0x31, 0x42])

    def test_unpack_gives_the_levels_back(self):
        levels = (np.arange(64, dtype=np.uint8).reshape(8, 8) * 7) % 16
        packed = bake.pack_pal4(levels)
        self.assertEqual(len(packed), 32)
        self.assertTrue(np.array_equal(bake.unpack_pal4(packed, 8), levels))

    def test_levels_use_the_full_range_and_keep_the_order(self):
        height = np.array([[0.25, 0.35], [0.55, 0.75]])
        levels = bake.height_levels(height)
        self.assertEqual(levels.min(), 0)
        self.assertEqual(levels.max(), bake.HEIGHT_LEVELS - 1)
        self.assertEqual(levels.tolist(), [[0, 3], [9, 15]])

    def test_every_material_has_a_full_range_height_texture(self):
        textures, _ = bake.bake_all(list(bake.MATERIALS), [128], "rgb565")
        by_name = {tex.name: tex for tex in textures}
        for material in bake.MATERIALS:
            tex = by_name[f"pbr_{material}_128_height"]
            self.assertEqual(tex.used_bytes, 128 * 128 // 2)
            self.assertEqual(tex.padded_bytes % 32, 0)
            self.assertFalse(tex.mips)
            levels = bake.unpack_pal4(tex.values, 128)
            self.assertEqual(sorted(set(levels.reshape(-1).tolist()))[0], 0, material)
            self.assertEqual(int(levels.max()), bake.HEIGHT_LEVELS - 1, material)


def header_bump_height_table():
    """The 256 values of hacc_pbr_pom_bump_height_of_s's table in pbr_material.h."""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "include", "hacc",
                        "effects", "material", "pbr_material.h")
    with open(path, encoding="utf-8") as f:
        text = f.read()
    start = text.index("hacc_pbr_pom_bump_height_of_s(uint32_t s)")
    body = text[text.index("{", text.index("height[", start)) + 1:]
    body = body[:body.index("}")]
    return [int(word) for word in body.replace(",", " ").split()]


class BumpHeightTexture(unittest.TestCase):
    def test_round_trip_through_the_measured_table(self):
        height = np.linspace(0.0, 1.0, 64 * 64).reshape(64, 64)
        tex, levels = bake.bake_bump_height("t", height)
        texels = bake.encode_bump_height(levels)
        self.assertEqual(levels.min(), 0)
        self.assertEqual(levels.max(), bake.BUMP_HEIGHT_LEVELS - 1)
        self.assertTrue(np.all(texels & 0xFF == 0))
        back = bake.BUMP_HEIGHT_OF_S[texels >> 8]
        self.assertTrue(np.array_equal(back, levels))
        self.assertEqual(tex.used_bytes, 64 * 64 * 2)
        self.assertEqual(tex.fmt, bake.FMT_BUMP)
        self.assertFalse(tex.mips)

    def test_table_matches_the_material_header(self):
        self.assertEqual(header_bump_height_table(), bake.BUMP_HEIGHT_OF_S.tolist())

    def test_only_baked_when_asked(self):
        plain, _ = bake.bake_all(["wood"], [64], "rgb565")
        self.assertFalse(any(tex.name.endswith("_bheight") for tex in plain))
        with_bump, _ = bake.bake_all(["wood"], [64], "rgb565", bump_height=True)
        names = [tex.name for tex in with_bump]
        self.assertIn("pbr_wood_64_bheight", names)
        self.assertEqual(names, [tex.name for tex in plain][:3] + ["pbr_wood_64_bheight"]
                         + [tex.name for tex in plain][3:])


class RecessColour(unittest.TestCase):
    """Gaps and mortar keep a colour of their own, so the lighting can show their depth."""

    def baked_brightness(self, material, recess):
        height, colour = bake.RECIPES[material](bake.SEEDS[material])
        ao = bake.AO_STRENGTH_OVERRIDE.get(material, bake.AO_STRENGTH)
        albedo = bake.shade_albedo(height, colour, bake.WRAP_H[material], ao)
        return albedo.mean(axis=2)[recess(height)].mean()

    def test_stone_gap_floor_is_dark_earth_not_black(self):
        level = self.baked_brightness("stone", lambda height: height <= 0.0)
        self.assertGreaterEqual(level, 0.25)
        self.assertLessEqual(level, 0.35)

    def test_brick_mortar_is_not_dark(self):
        level = self.baked_brightness("brick", lambda height: height < 0.1 + 1e-9)
        self.assertGreaterEqual(level, 0.25)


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

    def test_64_set(self):
        textures, _ = bake.bake_all(["brick"], [64], "rgb565")
        by_name = {tex.name: tex for tex in textures}
        texels = 3 + sum(s * s for s in (1, 2, 4, 8, 16, 32, 64))
        self.assertEqual(by_name["pbr_brick_64_albedo"].used_bytes, texels * 2)
        self.assertEqual(by_name["pbr_brick_64_bump"].used_bytes, 64 * 64 * 2)
        self.assertEqual(by_name["pbr_brick_64_height"].used_bytes, 64 * 64 // 2)


class SizeChoice(unittest.TestCase):
    def test_texels_per_pixel(self):
        self.assertAlmostEqual(bake.texels_per_pixel(64, 3, 192), 1.0)
        self.assertAlmostEqual(bake.texels_per_pixel(128, 1, 64), 2.0)

    def test_pick_size(self):
        # A face 190 pixels across with 3 repeats: even 64 is a hair over 1, so 64.
        self.assertEqual(bake.pick_size(3, 190), 64)
        # One repeat over 200 pixels: 256 is too dense, 128 fits.
        self.assertEqual(bake.pick_size(1, 200), 128)
        self.assertEqual(bake.pick_size(1, 600), 256)


def level_offset(j):
    """Texel at which mip level j starts, as probes/14_mip_bump_pal4/main.c mip_offset."""
    return bake.MIP_PAD_TEXELS + sum(4 ** i for i in range(j))


def rough_normals(side):
    """Normals of a seeded random height field of the given size."""
    rng = np.random.default_rng(7)
    return bake.normals_from_height(rng.random((side, side)), 4.0)


class MipChains(unittest.TestCase):
    # Whole chains rounded up to 32 bytes, from probe 14 (CHAIN_TEXELS_64/128/256 and
    # PAL4_CHAIN_BYTES), which ran on the chip.
    PROBE_CHAIN_TEXELS = {64: 5472, 128: 21856, 256: 87392}
    PROBE_PAL4_CHAIN_BYTES_64 = 2752

    def test_chain_sizes_match_probe_14(self):
        for side, texels in self.PROBE_CHAIN_TEXELS.items():
            tex, _ = bake.bake_bump("t", rough_normals(side), mips=True)
            self.assertEqual(len(tex.values), texels)
            self.assertEqual(tex.used_bytes, bake.mip_chain_texels(side) * 2)
            self.assertTrue(tex.mips)
        height = np.random.default_rng(3).random((64, 64))
        tex, _ = bake.bake_height("h", height, mips=True)
        self.assertEqual(tex.padded_bytes, self.PROBE_PAL4_CHAIN_BYTES_64)

    def test_level_offsets(self):
        normals = rough_normals(64)
        tex, _ = bake.bake_bump("t", normals, mips=True)
        levels = bake.normal_mip_levels(normals)
        for j, level in enumerate(levels):
            expect = bake.twiddle(bake.encode_bump(*level))
            start = level_offset(j)
            got = tex.values[start:start + 4 ** j]
            self.assertTrue(np.array_equal(got, expect), f"level {j}")
        # The padding holds the 1 x 1 value.
        self.assertTrue(np.all(tex.values[:bake.MIP_PAD_TEXELS] == tex.values[level_offset(0)]))

    def test_pal4_level_offsets(self):
        height = np.random.default_rng(5).random((64, 64))
        tex, levels = bake.bake_height("h", height, mips=True)
        packed = tex.values
        texels = np.empty(len(packed) * 2, dtype=np.uint8)
        texels[0::2] = packed & 0x0F
        texels[1::2] = packed >> 4
        for j, level in enumerate(bake.height_mip_levels(height)):
            start = level_offset(j)
            self.assertTrue(np.array_equal(texels[start:start + 4 ** j], bake.twiddle(level)))
        self.assertTrue(np.array_equal(bake.height_mip_levels(height)[-1], levels))

    def test_flat_bump_stays_flat_at_every_level(self):
        flat = bake.normals_from_height(np.zeros((128, 128)), 4.0)
        tex, _ = bake.bake_bump("t", flat, mips=True)
        used = tex.values[:bake.mip_chain_texels(128)]
        self.assertTrue(np.all(used == used[0]))
        self.assertEqual(int(used[0]) >> 8, 255)

    def test_normals_stay_unit_length(self):
        for level in bake.normal_mip_levels(rough_normals(256)):
            length = np.sqrt(level[0] ** 2 + level[1] ** 2 + level[2] ** 2)
            self.assertLess(float(np.abs(length - 1.0).max()), 1e-9)

    def test_off_by_default(self):
        tex, _ = bake.bake_bump("t", rough_normals(64))
        self.assertFalse(tex.mips)
        self.assertEqual(len(tex.values), 64 * 64)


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
