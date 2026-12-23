"""Export Scarab's panels, fin and two steerable turbines for Europa."""

from functools import partial

import bpy
import numpy as np

import subdivision

scale = np.array((-1.2, -1.2, 1.2))
enamel, canopy = 19, 20
shades = {"Verde": enamel, "Neutral smoke": canopy, "Satin titanium": 4,
          "Black nickel": 5, "Porcelain": 8, "Sunflower": 10,
          "Vermilion": 11, "Brake lamp": 13,
          "Recesses": 15, "Rubber": 15}
metal = {"Satin titanium", "Steel", "Polished aluminium", "Bright edge"}


def role(material, jet, fin):
    name = material.name.split("   /")[0]
    if jet:
        if name == "Core":
            return 18 if "radiant" in material.name else 17
        return 14 if name in metal else 16
    if fin and name not in ("Vermilion", "Brake lamp"):
        return 12
    return shades.get(name, 0)


def add(mesh, obj, data, fin):
    joint = obj
    while joint.parent and joint != fin and joint.type != "EMPTY":
        joint = joint.parent
    moving = joint == fin or joint.name.startswith("Thrust bearing")
    coats = []
    for material in data.materials:
        shade = role(material, moving and joint != fin, joint == fin)
        rough = material.roughness if shade in (enamel, canopy) else .26
        coats.append((shade, rough))
    pivot = (0, 0)
    if moving:
        pivot = np.array(joint.matrix_world.translation)[:2]*scale[:2]
    subdivision.add(mesh, obj, data, scale, coats, pivot)


def fraction(obj, ice):
    group = obj.users_collection[0].name[:2]
    if ice:
        if group in ("01", "06") or obj.name.startswith("FIN"):
            return .072
        if group == "02" or obj.name.startswith("Jet   /   barrel"):
            return .046
        if obj.name.startswith(("Yellow slat", "Jet   /   core")):
            return .038
        return 0
    if group in ("01", "03", "06") or obj.name.startswith("FIN"):
        return .63
    if group == "09":
        return .18 if "vane" in obj.name else .32
    if group == "10" or "prisms" in obj.name:
        return .07
    return .28


def export(factory, source):
    bpy.ops.wm.open_mainfile(filepath=str(source), load_ui=False)
    car = bpy.data.collections["SCARAB   /   Single seat racer"]
    meshes = [o for o in car.all_objects if o.type == "MESH"]
    cabin = [o for o in meshes if o.users_collection[0].name.startswith("07")]
    objects = [o for o in meshes if o not in cabin]
    fin = next(o for o in objects if o.name.startswith("FIN   /"))
    for obj in objects:
        obj.modifiers[-1].levels = obj.modifiers[-1].render_levels
    subdivision.export(factory, "scarab", objects, partial(add, fin=fin),
                       fraction, cabin=cabin, scale=scale)
