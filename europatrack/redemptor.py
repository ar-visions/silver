"""Export Redemptor's mirrored panels and steerable round jets."""

import bpy
import numpy as np

import subdivision

scale = np.array((-1.2, -1.2, 1.2))
hinge = np.array((1.376, 2.550))*scale[:2]
shades = {
    "Candy apple": 1, "Socket": 4, "Steel": 4, "Bright edge": 4,
    "Porcelain": 8, "Brake lamp": 13, "Polished aluminium": 14,
    "Satin titanium": 14, "Refractory alloy": 5, "Basalt": 5,
    "Black nickel": 16, "Moulded carbon": 16, "Recesses": 16,
    "Rubber": 16, "Ceramic": 16, "Obsidian": 16, "Deep red": 17,
    "Hot ring": 18, "Filament": 18, "Neutral smoke": 20,
}


def add(mesh, obj, data):
    coats = []
    for material in data.materials:
        key = material.name.partition("/")[0].strip()
        role = shades[key]
        if obj.name.startswith("Tail ") and role == 18:
            role = 13
        coats.append((role, material.roughness))
    subdivision.add(mesh, obj, data, scale, coats)
    pos = mesh.pos[-1]
    if obj.users_collection[0].name.startswith("09"):
        if "heat shield" not in obj.name:
            # Mirror puts both nozzles in the same mesh.
            pivot = mesh.detail[-1]
            pivot[:, 0] = np.copysign(hinge[0], pos[:, 0])
            pivot[:, 1] = hinge[1]
    elif obj.name.endswith("upper middle") and "smooth" in data.attributes:
        # Leave the roots seated as the barrels turn.
        rear = np.clip((pos[:, 1]/scale[1] - 2.46)/.2, 0, 1)
        pos[:, 0] *= 1 - .03*rear


def race_level(obj):
    return 2 if obj.modifiers[-1].type == "SOLIDIFY" else 1


def fraction(obj, ice):
    group = obj.users_collection[0].name[:2]
    if ice:
        if race_level(obj) == 2:
            return .07
        if obj.name.endswith("red rim"):
            return .5
        if group == "06" or obj.name.endswith(
                ("barrel", "turned lip", "white blade",
                 "lens", "aerofoil", "Rear enclosure", "Undertray",
                 "black return")):
            return .09
        return 0
    if race_level(obj) == 2:
        return 1
    if group == "09":
        # The moving liner replaces the buried fixed sleeves.
        if obj.name.endswith(("nacelle", "heat shield.001")):
            return 0
        if "vane" in obj.name:
            return .24
        if "locking tabs" in obj.name:
            return .10
        if obj.name.endswith(("pilot light", "ruby inset", "inner coil",
                              "core", "arc ring", "recessed inner bowl",
                              "band recess", "ceramic liner", "heat shield")):
            return .11
        return .35
    if obj.name.endswith(("inner rebate", "seam backing")):
        return .08
    if obj.name.startswith("Blade seat"):
        return .1
    if group == "08" and obj.name.startswith("Tail "):
        return .4
    if group in ("02", "10"):
        return .18
    if group in ("03", "04", "05"):
        return .48
    return .72


def export(factory, source):
    bpy.ops.wm.open_mainfile(filepath=str(source), load_ui=False)
    car = bpy.data.collections["RED    /    Mirrored racer"]
    objects = [o for o in car.all_objects if o.type == "MESH"
               and not o.users_collection[0].name.startswith("07")]
    for obj in objects:
        sub = next(m for m in obj.modifiers if m.type == "SUBSURF")
        sub.levels = sub.render_levels
        if obj.name.endswith(("barrel", "turned lip", "throat",
                              "arc ring", "red rim")):
            sub.levels = max(3, sub.levels)
    subdivision.export(factory, "redemptor", objects, add, fraction,
                       race_level)
