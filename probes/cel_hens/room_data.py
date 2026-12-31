"""Import the real SH4DER-PVR room mesh and prepare its source geometry."""
# HACC Shader Language by Jilted Valkyrie, 2027. MIT License.

import json
from pathlib import Path


def parts(path):
    """Keep individual pieces such as table legs separate from the tabletop."""
    vertices = []
    groups = []
    for line in path.read_text(encoding="utf-8").splitlines():
        fields = line.split()
        if not fields:
            continue
        if fields[0] == "v":
            vertices.append(tuple(map(float, fields[1:4])))
        if fields[0] == "f":
            face = {int(x.split("/")[0]) - 1 for x in fields[1:]}
            for group in groups.copy():
                if face & group:
                    face.update(group)
                    groups.remove(group)
            groups.append(face)
    for group in groups:
        axes = list(zip(*(vertices[i] for i in group)))
        yield [min(axis) for axis in axes], [max(axis) for axis in axes]


def write_boxes(room, out):
    """AO4 handles the floor plane itself. Give the two flat walls outward thickness."""
    export = Path(room) / "export"
    manifest = json.loads((export / "room_manifest.json").read_text(encoding="utf-8"))
    with (out / "room_boxes.h").open("w", encoding="ascii") as stream:
        stream.write("static const sh4der_aobake_box_t room_boxes[] = {\n")
        for obj in manifest["objects"]:
            if obj["name"] in ("floor", "rug", "floor_border"):
                continue
            for lo, hi in parts(export / obj["file"]):
                if obj.get("surface") == "wall":
                    axis = min(range(3), key=lambda i: hi[i] - lo[i])
                    lo[axis] -= 0.02
                if any(a >= b for a, b in zip(lo, hi)):
                    continue
                low = ", ".join(f"{x:.6f}f" for x in lo)
                high = ", ".join(f"{x:.6f}f" for x in hi)
                stream.write(f"    {{ {{ {low} }}, {{ {high} }} }},\n")
        stream.write("};\n")
