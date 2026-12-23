"""Export Redemptor's mirrored panels and steerable round jets."""

import bpy
import numpy as np

import subdivision

scale = np.array((-1.2, -1.2, 1.2))
# Local X, Y and Z in metres before the race scale.
axis = (1.903400, -3.074, 1.709166)
shades = {
    "Redemptor": 1, "Brushed aluminium": 4, "Bright aluminium": 4,
    "Steel": 4, "Bright edge": 4, "Refractory alloy": 5,
    "Smoked titanium": 5, "Vanadium": 5, "Headlamps": 8,
    "Anodised gold": 10, "Tail": 13, "Polished aluminium": 14,
    "Satin titanium": 14, "Black nickel": 16, "Recesses": 16,
    "Ceramic": 16, "Gunmetal": 16, "Graphite": 16, "Seal": 16,
    "Carbon": 16, "Deep red": 17, "Hot ring": 18, "Filament": 18,
    "Neutral smoke": 20,
}


def section(obj):
    return obj.users_collection[0].name[:2]


def add(mesh, obj, data):
    coats = []
    for material in data.materials:
        key = material.name.partition("/")[0].strip()
        coats.append((shades[key], material.roughness))
    subdivision.add(mesh, obj, data, scale, coats)
    if section(obj) == "10" and not obj.name.endswith("Shoulder"):
        pos = mesh.pos[-1]
        pivot = mesh.detail[-1]
        pivot[:, 0] = np.copysign(axis[0], pos[:, 0])
        pivot[:, 1] = axis[1]
        # Clear the gold shroud at 9 degrees around Z.
        fit = .91
        pos[:, 0] = pivot[:, 0] + (pos[:, 0] - pivot[:, 0])*fit
        pos[:, 2] = axis[2] + (pos[:, 2] - axis[2])*fit
        normal = mesh.normal[-1]
        normal[:, 1] *= fit
        normal /= np.linalg.norm(normal, axis=1, keepdims=True)


def race_level(obj):
    if section(obj) in ("01", "09") or obj.name.endswith("Smoked glass"):
        return 2
    return 1


def fraction(obj, ice):
    group = section(obj)
    ends = obj.name.endswith
    if ice:
        if race_level(obj) == 2:
            return .029
        if obj.name.startswith("Diffuser"):
            return .12
        if ends("red rim"):
            return .28
        if ends(("Nose cowl", "Engine cover", "Spinner", "Gold shroud",
                 "Aluminium lip", "Recessed bezel", "Daylight strip",
                 "Curved louvre", "Carbon undertray", "Air channel",
                 "barrel", "turned lip", "Rim", "core",
                 "Recess", "Ruby lens")):
            return .063
        return 0
    if race_level(obj) == 2:
        return .35
    if group == "10":
        if ends(("nacelle", "locking tabs", "band recess")):
            return 0
        if "vane" in obj.name:
            return .20
        if ends(("turned lip", "Rim", "barrel", "red rim")):
            return .36
        return .13
    if group == "08":
        if ends(("Nose cowl", "Engine cover", "Spinner", "Gold shroud",
                 "Aluminium lip")):
            return .52
        return .15
    if group == "02":
        return .13
    if group == "12":
        return .08
    return .31


def export(factory, source):
    bpy.ops.wm.open_mainfile(filepath=str(source), load_ui=False)
    car = bpy.data.collections["REDEMPTOR     /     Single seat racer"]
    meshes = [o for o in car.all_objects if o.type == "MESH"]
    cabin = [o for o in meshes if section(o) == "06"]
    objects = [o for o in meshes if o not in cabin]
    for obj in objects:
        sub = next(m for m in obj.modifiers if m.type == "SUBSURF")
        sub.levels = sub.render_levels
    subdivision.export(factory, "redemptor", objects, add, fraction,
                       race_level, cabin=cabin, scale=scale)
