"""Export the editable world-space control points only."""

import struct
import sys
from pathlib import Path

import bpy

order = ("Approach", "Rim", "Lip", "Drop", "Cavern", "Return")
curves = {}
for obj in bpy.context.scene.objects:
    name = obj.get("section")
    if name is None:
        continue
    if name not in order or name in curves:
        raise ValueError(f"Unexpected or duplicate section on {obj.name}")
    splines = obj.data.splines
    if len(splines) != 1 or splines[0].type != "BEZIER" or splines[0].use_cyclic_u:
        raise ValueError(f"{name} needs one open Bézier spline")
    points = splines[0].bezier_points
    if len(points) < 2:
        raise ValueError(f"{name} needs at least two anchors")
    curves[name] = (obj.matrix_world, points)

target = Path(sys.argv[sys.argv.index("--") + 1])
target.parent.mkdir(parents=True, exist_ok=True)
data = bytearray()
for name in order:
    matrix, points = curves[name]
    data.extend(struct.pack("<i", len(points)))
    for point in points:
        for v in (point.handle_left, point.co, point.handle_right):
            data.extend(struct.pack("<3f", *(matrix @ v)))
target.write_bytes(data)
print(f"Exported {len(curves)} curves from {Path(bpy.data.filepath).name} to {target}")
