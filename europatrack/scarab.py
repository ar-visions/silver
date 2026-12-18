"""Export Scarab's panels, fin and two steerable turbines for Europa."""

import bpy
import numpy as np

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


def vectors(items, field):
    data = np.empty((len(items), 3), np.float32)
    items.foreach_get(field, data.ravel())
    return data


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
    faces = np.empty((len(data.loop_triangles), 3), np.int32)
    data.loop_triangles.foreach_get("vertices", faces.ravel())
    ids = np.empty(len(faces), np.int32)
    data.loop_triangles.foreach_get("material_index", ids)
    # Two enamel finishes share a colour but differ in gloss.
    count = len(data.vertices)
    keys = faces + count*ids[:, None]
    unique, index = np.unique(keys.ravel(), return_inverse=True)
    slot, vertex = np.divmod(unique, count)
    transform = np.array(obj.matrix_world)
    points = vectors(data.vertices, "co")[vertex]
    pos = (points @ transform[:3, :3].T + transform[:3, 3])*scale
    if "smooth" in data.attributes:
        source = vectors(data.attributes["smooth"].data, "vector")
    else:
        source = vectors(data.vertices, "normal")
    normal = source[vertex] @ np.linalg.inv(transform[:3, :3])
    normal *= np.sign(scale)
    normal /= np.linalg.norm(normal, axis=1, keepdims=True)
    uv = np.asarray(coats, "<f4")[slot]
    tris = index.reshape(-1, 3)
    a, b, c = pos[tris].transpose(1, 0, 2)
    axis = np.cross(b - a, c - a)
    alignment = (axis * normal[tris].sum(axis=1)).sum(axis=1)
    tris[alignment < 0] = tris[alignment < 0, ::-1]
    mesh.pos.append(pos.astype("<f4"))
    mesh.normal.append(normal.astype("<f4"))
    mesh.uv.append(uv)
    mesh.detail.append(np.full(uv.shape, pivot, "<f4"))
    mesh.indices.append((tris + mesh.vertices).astype("<u4"))
    mesh.vertices += len(pos)
    mesh.count += tris.size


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


def simplified(objects):
    for obj in objects:
        obj.modifiers[-1].levels = 1
    graph = bpy.context.evaluated_depsgraph_get()
    for obj in objects:
        data = bpy.data.meshes.new_from_object(obj.evaluated_get(graph))
        # Keep the smooth normals through edge collapses.
        normal = vectors(data.vertices, "normal")
        attr = data.attributes.new("smooth", "FLOAT_VECTOR", "POINT")
        attr.data.foreach_set("vector", normal.ravel())
        copy = bpy.data.objects.new(obj.name, data)
        bpy.context.scene.collection.objects.link(copy)
        reduce = copy.modifiers.new("Europa", "DECIMATE")
        yield obj, copy, reduce


def export(factory, source):
    bpy.ops.wm.open_mainfile(filepath=str(source), load_ui=False)
    car = bpy.data.collections["SCARAB   /   Single seat racer"]
    # The cockpit is hidden behind opaque glass in the game.
    objects = [o for o in car.all_objects if o.type == "MESH"
               and not o.users_collection[0].name.startswith("07")]
    fin = next(o for o in objects if o.name.startswith("FIN   /"))
    for obj in objects:
        obj.modifiers[-1].levels = obj.modifiers[-1].render_levels
    graph = bpy.context.evaluated_depsgraph_get()
    showroom = factory()
    for obj in objects:
        add(showroom, obj, obj.evaluated_get(graph).data, fin)
    showroom.save("scarab-showroom")
    del showroom

    parts = list(simplified(objects))
    for name in ("scarab", "scarab-ice"):
        mesh = factory()
        for obj, copy, reduce in parts:
            reduce.ratio = fraction(obj, name == "scarab-ice")
        graph = bpy.context.evaluated_depsgraph_get()
        for obj, copy, reduce in parts:
            if reduce.ratio:
                add(mesh, obj, copy.evaluated_get(graph).data, fin)
        mesh.save(name)
