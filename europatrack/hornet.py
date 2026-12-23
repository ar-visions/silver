"""Export Hornet Aurea and its three steerable Scarab jets."""

import bpy
import numpy as np

import scarab
import subdivision


shades = {
    "Marigold": (1, .16), "Smoke": (20, .085), "Porcelain": (8, .21),
    "Garnet": (13, .21), "Palladium": (4, .22), "Silk": (16, .29),
    "Charcoal": (16, .51), "Rubber": (16, .46), "Graphite": (16, .235),
    "Basalt": (16, .27), "Ash": (16, .42), "Shadow": (16, .5),
    "Citrine": (8, .21),
}


def group(obj):
    return obj.users_collection[0].name[:2]


def turbine(obj):
    return obj.parent and obj.parent.name.startswith("Thrust bearing")


def add(mesh, obj, data):
    if turbine(obj):
        origin = np.array(obj.parent.matrix_world.translation)
        pivot = origin[:2]*scarab.scale[:2]
        coats = [(scarab.role(m, True, False), .26) for m in data.materials]
    else:
        pivot = (0, 0)
        coats = [shades[m.name.partition("   /")[0]] for m in data.materials]
    subdivision.add(mesh, obj, data, scarab.scale, coats, pivot)


def race_level(obj):
    return 2 if group(obj) in ("01", "02", "03", "07") else 1


def fraction(obj, ice):
    if turbine(obj):
        if ice:
            if obj.name.endswith(("barrel", "turned lip", "core", "red rim")):
                return .083
            return 0
        if "vane" in obj.name:
            return .12
        if obj.name.endswith(("barrel", "turned lip")):
            return .33
        if obj.name.endswith(("nacelle", "ball joint", "locking tabs")):
            return .054
        return .11

    if ice:
        return {"01": .04, "02": .044, "03": .08, "04": .055, "05": .057,
                "06": .07, "07": .046, "09": .078, "10": .05}.get(group(obj), 0)
    if group(obj) == "08":
        return 0
    return {"01": .67, "02": .63, "03": .81, "04": .7, "05": .92,
            "06": .74, "07": .45, "09": .53, "10": .52, "11": .28}[group(obj)]


def export(factory, source):
    bpy.ops.wm.open_mainfile(filepath=str(source), load_ui=False)
    car = bpy.data.collections["HORNET    /    Aurea"]
    objects = [o for o in car.all_objects if o.type == "MESH"]
    control = next(o for o in car.all_objects if o.name.startswith("Steering "))
    control.rotation_euler.z = 0
    if len({o.parent for o in objects if turbine(o)}) != 3:
        raise ValueError("Hornet requires three separate jet pivots.")
    for obj in objects:
        sub = next(m for m in obj.modifiers if m.type == "SUBSURF")
        sub.levels = sub.render_levels
    cabin = [o for o in objects if group(o) == "08"]
    subdivision.export(factory, "hornet", objects, add, fraction, race_level,
                       cabin=cabin, scale=scarab.scale)
