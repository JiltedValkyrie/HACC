"""Build the living room and town hen directly from SH4DER-PVR source assets."""
# HACC Shader Language by Jilted Valkyrie, 2027. MIT License.

from pathlib import Path
import runpy
import subprocess
import sys
from math import sqrt
from room_data import write_boxes


def facing(mesh, a, b, c):
    """Compare geometric winding with the town generator's outward face normal."""
    u = [x - y for x, y in zip(mesh.p[b], mesh.p[a])]
    v = [x - y for x, y in zip(mesh.p[c], mesh.p[a])]
    return sum(
        mesh.n[a][i] * (u[j] * v[k] - u[k] * v[j])
        for i, j, k in ((0, 1, 2), (1, 2, 0), (2, 0, 1))
    )


def rounded_point(q, axes, radius):
    """Project a cube onto a rounded box and scale its normal by the inverse extents."""
    delta = [v - max(radius - 1, min(1 - radius, v)) for v in q]
    length = sqrt(sum(v * v for v in delta))
    unit = [v / length for v in delta]
    xyz = []
    normal = []
    for v, d, n, (lo, hi) in zip(q, delta, unit, axes):
        xyz.append((lo + hi + (hi - lo) * (v - d + radius * n)) / 2)
        normal.append(n / (hi - lo))
    length = sqrt(sum(v * v for v in normal))
    return xyz, [v / length for v in normal]


def add_face(mesh, strips, axes, colour, axis, side, steps, radius):
    """Duplicate seam vertices for local coat UVs. Adjacent normals remain identical."""
    start = len(mesh.p)
    width = steps + 1
    for y in range(width):
        for x in range(width):
            q = [0, 0, 0]
            q[axis] = side
            q[(axis + 1) % 3] = side * (2 * y - steps) / steps
            q[(axis + 2) % 3] = (2 * x - steps) / steps
            point, normal = rounded_point(q, axes, radius)
            mesh.p.append(point)
            mesh.n.append(normal)
            mesh.c.append(colour)
    for row in range(steps):
        strip = []
        for x in range(width):
            i = start + row * width + x
            strip.extend((i, i + width))
        for j in range(len(strip) - 2):
            a, b, c = strip[j:j + 3]
            if j % 2:
                a, b = b, a
            if facing(mesh, a, b, c) <= 0:
                raise ValueError("Hen winding failed")
        strips.append(strip)


def round_hen(mesh):
    """Preserve the seven source boxes' bounds, palette and pose pivot."""
    points, colours = mesh.p, mesh.c
    if len(points) != 140:
        raise ValueError("Unexpected town hen topology")
    mesh.p, mesh.n, mesh.c = [], [], []
    strips = []
    # Body, head, tail, comb, legs, beak. Each group shares a strip length.
    for part, steps in ((0, 3), (1, 3), (4, 2), (2, 2), (5, 2), (6, 2), (3, 1)):
        first = part * 20
        axes = [(min(a), max(a)) for a in zip(*points[first:first + 20])]
        radius = (0.93, 0.78, 0.45, 0.28, 0.68, 0.32, 0.32)[part]
        for axis in range(3):
            for side in (-1, 1):
                add_face(mesh, strips, axes, colours[first], axis, side, steps, radius)
    triangles = sum(len(strip) - 2 for strip in strips)
    assert triangles == 420 and len(mesh.p) == 432
    print(f"Verified {len(strips)} strips, {triangles} outward triangles")
    return strips


def light_sources(mesh, out):
    """Index the first occurrence of each signed-byte normal used by write_screen."""
    first = {}
    indices = []
    for i, normal in enumerate(mesh.n):
        key = tuple(round(x * 127) for x in normal)
        indices.append(first.setdefault(key, i))
    with (out / "hen_light.h").open("w", encoding="ascii") as stream:
        stream.write("static const uint16_t light_source[PSM_TOWN_HEN_V] = {\n")
        for start in range(0, len(indices), 16):
            stream.write("    " + ", ".join(map(str, indices[start:start + 16])) + ",\n")
        stream.write("};\n")
    print(f"{len(first)} distinct normals across {len(indices)} hen vertices")


def bake_hen(psm, out):
    """Use the town generator's mover without generating unrelated town scenery."""
    town = runpy.run_path(str(psm / "tools/bake_town.py"))
    palette = town["Palette"]()
    mesh, caster = town["movers"](palette)[1]
    fmt = town["c_floats"]
    source = out / "hen_mesh.h"
    with source.open("w", encoding="ascii") as stream:
        stream.write(f"static const float psm_town_pal[{len(palette.cols)}][3] = {{\n")
        stream.write(fmt(palette.cols) + "\n};\n")
        strips = round_hen(mesh)
        light_sources(mesh, out)
        town["write_screen"](stream, "psm_town_hen", mesh, strips)
        for key, name, dtype, spec in (
            ("p", "cv", "float", "%.4ff"),
            ("t", "ct", "unsigned short", "%d"),
        ):
            count = f"PSM_TOWN_HEN_{name.upper()}"
            stream.write(f"#define {count} {len(caster[key])}u\n")
            stream.write(f"static const {dtype} psm_town_hen_{name}[{count}][3] = {{\n")
            stream.write(fmt(caster[key], spec) + "\n};\n")
    subprocess.run([sys.executable, psm / "hero/tools/hero_hens.py", source, out], check=True)


def main():
    psm = Path(sys.argv[1]) / "demo/psm"
    out = Path(sys.argv[2])
    out.mkdir(parents=True, exist_ok=True)
    ao = psm / "ao"
    subprocess.run(
        [sys.executable, ao / "room_import.py", "--room", ao / "room", "--out", out],
        check=True,
    )
    write_boxes(ao / "room", out)
    bake_hen(psm, out)


if __name__ == "__main__":
    main()
