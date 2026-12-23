"""Export Rosewing's panels, steerable jets and tail surfaces."""

from functools import partial

import bpy

import subdivision

scale = (-1, -1, 1)
shades = {
    "Peony": 1, "Cassis": 2, "Grenache": 2, "Cockpit": 20,
    "Platinum": 4, "Titanium": 5, "Light pipe": 6,
    "Carbon": 0, "Ceramic": 16, "Rubber": 16,
}
elevators = ("Horizontal stabilizer", "Flap hinge", "Wingtip joint",
             "Elevator root")


def group(obj):
    return obj.users_collection[0].name[:2]


def coat(material):
    family, _, finish = material.name.partition("  |  ")
    role = 7 if finish == "Hot centre" else shades[family]
    if material.use_nodes:
        for node in material.node_tree.nodes:
            if node.type == "BSDF_PRINCIPLED":
                return role, node.inputs["Roughness"].default_value
    return role, material.roughness


def add(mesh, obj, data, rudder):
    coats = [coat(m) for m in data.materials]
    pivot = (0, 0)
    if obj == rudder or obj.parent == rudder:
        origin = rudder.matrix_world.translation
        pivot = (-origin.x, -origin.y)
    elif obj.name.startswith(elevators):
        # Horizontal hinges use local Y and Z in metres.
        pivot = (-2.56, .54)
    subdivision.add(mesh, obj, data, scale, coats, pivot)
    # Each mirrored nozzle turns about its own bearing.
    for mod in obj.modifiers:
        if mod.type == "HOOK" and mod.name.startswith("Thrust bearing."):
            origin = mod.object.matrix_world.translation
            side = mesh.pos[-1][:, 0] * origin.x < 0
            mesh.detail[-1][side] = (-origin.x, -origin.y)
    if obj.name == "Core glow" and not (mesh.detail[-1][:, 1] < 0).all():
        raise ValueError("Both Rosewing jet cores need steering pivots.")


def race_level(obj):
    if group(obj) == "01" and obj.name != "Under panel seals":
        return 2
    if obj.name in ("Swept dorsal spine", "Aft spine cradle"):
        return 2
    return 1


def fraction(obj, ice):
    part = obj.name
    section = group(obj)
    if ice:
        if section == "01" and part != "Under panel seals":
            return .05
        if part in ("Upper lip", "Lower lip", "Neon ribbon",
                    "Crystal canopy", "Horizontal stabilizer",
                    "Vertical stabilizer", "Rudder inset",
                    "Swept dorsal spine", "Aft spine cradle",
                    "Sculpted nacelle", "Nozzle jacket", "Exhaust rim",
                    "Throat", "Core glow", "Rear fuselage", "Centre keel",
                    "Engine collar", "Rudder bearing", "Rudder spindle",
                    "Scalloped intake surround", "Air well"):
            return .071
        if section == "03" or part.startswith("Intake blade"):
            return .08
        return 0

    if part in ("Crystal canopy", "Vertical stabilizer", "Rudder inset",
                "Horizontal stabilizer", "Scalloped intake surround"):
        return 1
    if part in ("Under panel seals", "Belly pan", "Recessed cockpit tub"):
        return .10
    if part.startswith(("Jacket flute", "Nozzle bolt", "Rim key",
                        "Iris leaf", "Radial brace")):
        return .09
    if part in ("Sculpted nacelle", "Exhaust rim", "Nozzle jacket",
                "Swept dorsal spine", "Aft spine cradle"):
        return .55
    return {"01": .64, "02": .38, "03": .42, "04": .38, "05": .21,
            "08": .29, "09": .19, "10": .10}[section]


def export(factory, source):
    bpy.ops.wm.open_mainfile(filepath=str(source), load_ui=False)
    car = bpy.data.collections["ROSEWING   /   01"]
    rudder = car.all_objects["Vertical stabilizer"]
    rudder.rotation_euler.z = 0
    meshes = [o for o in car.all_objects if o.type == "MESH"]
    cabin = [o for o in meshes if group(o) in ("06", "07")]
    objects = [o for o in meshes if o not in cabin]
    for obj in objects:
        sub = next(m for m in obj.modifiers if m.type == "SUBSURF")
        sub.levels = sub.render_levels
    subdivision.export(factory, "rosewing", objects,
                       partial(add, rudder=rudder), fraction, race_level,
                       cabin=cabin, scale=scale)
