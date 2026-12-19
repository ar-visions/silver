"""Export Hornet's enamel panels, glass and four fixed turbines."""

import bpy
import numpy as np

import subdivision

# Turn the car to face positive Y.
scale = np.array((-1., -1., 1.))
shades = {
    "Marigold": 1, "Midnight": 22, "Twilight": 20, "Canopy": 5,
    "Carbon": 16, "Black": 15, "Graphite": 16, "Frit": 16,
    "Gunmetal": 16, "Smoked nickel": 14, "Polished steel": 4,
    "Inconel": 14, "Heat treated copper": 23, "Bronze": 23,
    "Ember": 17, "Amber": 18, "Arc": 18, "Radiator": 24,
}


def add(mesh, obj, data):
    coats = [(shades[m.name.partition("   /")[0]], m.roughness)
             for m in data.materials]
    if obj.name.startswith("Radiator   /"):
        coats = [(25 if role == 14 else role, rough) for role, rough in coats]
    elif obj.users_collection[0].name.startswith("04"):
        coats = [(16 if role == 14 else 15, rough) for role, rough in coats]
    subdivision.add(mesh, obj, data, scale, coats)


def fraction(obj, ice):
    group = obj.users_collection[0].name[:2]
    if ice:
        if group in ("01", "02", "03", "05"):
            return .032
        if obj.name.endswith("Duct"):
            return .025
        if obj.name.startswith(("Nozzle   /   Core", "Nozzle   /   Edge",
                                "Nozzle   /   Burner", "Sponson floor")):
            return .045
        return 0
    if group == "09":
        return .36 if obj.name.startswith("Number 3") else 0
    if obj.name.startswith(("Number panel", "Nose", "Crystal canopy")):
        return .64
    if obj.name.startswith(("Intake surround", "Chin intake",
                            "Radiator surround")):
        return .24
    if group in ("01", "02", "03"):
        return .32
    if group == "10":
        return .09
    if obj.name.startswith(("Stator", "Heat shield")):
        return .086
    return .16


def export(factory, source):
    bpy.ops.wm.open_mainfile(filepath=str(source), load_ui=False)
    car = bpy.data.collections["HORNET   /   Number 3"]
    # The opaque canopy hides the seat, controls and joints.
    objects = [o for o in car.all_objects if o.type == "MESH"
               and not o.users_collection[0].name.startswith(("06", "07"))
               and "glazing joint" not in o.name]
    for obj in objects:
        next(m for m in obj.modifiers if m.type == "SUBSURF").levels = 2
    subdivision.export(factory, "hornet", objects, add, fraction)
