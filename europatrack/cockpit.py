"""Build the driver mesh with the controls from the saved car."""

import bpy
import numpy as np


def material(car, part, mat):
    name = mat.name
    if part.startswith(("Scale", "Flight mode", "Status")):
        return 37
    if part.startswith("Trim switch"):
        return 39
    if part == "Gauge" or part.startswith("Gauge."):
        return 40
    if part == "Instrument glass" and car == "redemptor":
        return 41
    if part.startswith("Rev counter"):
        return 42
    if part == "Console / Dial":
        return 43
    if part in ("Instrument glass", "Display", "Touch panel"):
        return 38
    if "switch" in part.lower() and "plate" not in part:
        return 35
    if "grip" in part.lower() or "Leather rim" in part:
        return 34
    if part == "Steering yoke":
        return 34
    if part in ("Yoke / pad", "Control hub", "Console / Yoke"):
        return 33
    if "Yoke" in part:
        return 32
    if name.startswith(("Black nickel", "Titanium", "Basalt")):
        return 32
    if name.startswith(("Silk", "Light pipe", "Grenache")):
        return 36
    if name.startswith(("Rubber", "Seal", "Graphite", "Seat", "Ash",
                        "Alcantara", "Leather")):
        return 31
    return 30


def windshield(mesh, skin):
    # Keep the nose and seals, omitting the opaque outer glass.
    points = np.concatenate(skin.pos)
    coats = np.concatenate(skin.uv)
    tris = np.concatenate(skin.indices)
    keep = (coats[tris[:, 0], 0] != 20)
    keep &= (points[tris, 1].max(axis=1) > -1.4)
    keep &= (points[tris, 2].max(axis=1) > .4)
    used, index = np.unique(tris[keep].ravel(), return_inverse=True)
    mesh.pos.append(points[used])
    mesh.normal.append(np.concatenate(skin.normal)[used])
    mesh.uv.append(coats[used])
    mesh.detail.append(np.zeros((len(used), 2), "<f4"))
    mesh.indices.append(index.reshape(-1, 3).astype("<u4"))
    mesh.vertices = len(used)
    mesh.count = index.size


def export(factory, name, skin, cabin, scale, add):
    mesh = factory()
    windshield(mesh, skin)
    for obj in cabin:
        sub = next(m for m in obj.modifiers if m.type == "SUBSURF")
        close = any(k in obj.name.lower() for k in ("yoke", "grip"))
        sub.levels = min(2 if close else 1, sub.render_levels)
    graph = bpy.context.evaluated_depsgraph_get()
    controls = []
    meters = []
    hub = None
    for obj in cabin:
        part = " ".join(obj.name.split())
        data = obj.evaluated_get(graph).data
        coats = [(material(name, part, m), m.roughness)
                 for m in data.materials]
        add(mesh, obj, data, scale, coats)
        pos, uv, detail = mesh.pos[-1], mesh.uv[-1], mesh.detail[-1]
        role = uv[0, 0]
        if role == 33:
            uv[:, 1] = np.ptp(pos[:, 2]) * .5
        if role in (39, 40, 41):
            plane = pos[:, [0, 1 if role == 39 else 2]]
            if role != 41:
                plane[:, 0] = abs(plane[:, 0])
            detail[:] = 2 * (plane - plane.min(0)) / np.ptp(plane, 0) - 1
            if role == 40:
                detail[:, 0] *= np.sign(pos[:, 0])
        if role == 42:
            meters.append((pos[:, 0], uv))
        if role == 43:
            uv[:, 1] = pos[:, 0] / abs(pos[:, 0]).max()
        if part in ("Control hub", "Yoke / centre", "Console / Yoke"):
            hub = pos
        if part.startswith(("Yoke /", "Thumb switch")) or part in (
                "Control hub", "Steering yoke", "Console / Yoke",
                "Console / Grip"):
            controls.append((pos, detail))
    if meters:
        along = np.concatenate([axis for axis, _ in meters])
        for axis, uv in meters:
            uv[:, 1] = (axis.mean() - along.min()) / np.ptp(along)
    if hub is None or len(controls) < 2:
        raise ValueError(f"Missing steering assembly in {name}.")
    # Rosewing has independent left and right columns.
    twin = name == "rosewing"
    if twin:
        hub = hub[hub[:, 0] > 0]
    x, y, z = (hub.min(0) + hub.max(0)) * .5
    for pos, pivots in controls:
        pivots[:, 0] = np.copysign(x, pos[:, 0]) if twin else x
        pivots[:, 1] = z
    print(f"{name} steering axis along Y at X {x:.3f} m, Z {z:.3f} m")
    mesh.save(name + "-cockpit")
