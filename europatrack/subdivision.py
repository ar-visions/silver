"""Share the smooth panel normals across Europa car exports."""

import bpy
import numpy as np

import cockpit


def vectors(items, field):
    data = np.empty((len(items), 3), np.float32)
    items.foreach_get(field, data.ravel())
    return data


def add(mesh, obj, data, scale, coats, pivot=(0, 0)):
    faces = np.empty((len(data.loop_triangles), 3), np.int32)
    data.loop_triangles.foreach_get("vertices", faces.ravel())
    ids = np.empty(len(faces), np.int32)
    data.loop_triangles.foreach_get("material_index", ids)
    # Material boundaries need a vertex on each side.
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


def simplified(objects, race_level=None):
    for obj in objects:
        sub = next(m for m in obj.modifiers if m.type == "SUBSURF")
        sub.levels = race_level(obj) if race_level else 1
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


def export(factory, name, objects, append, fraction, race_level=None,
           *, cabin, scale):
    graph = bpy.context.evaluated_depsgraph_get()
    showroom = factory()
    for obj in objects:
        append(showroom, obj, obj.evaluated_get(graph).data)
    showroom.save(name + "-showroom")
    del showroom

    parts = list(simplified(objects, race_level))
    for ice in (False, True):
        mesh = factory()
        for obj, copy, reduce in parts:
            reduce.ratio = fraction(obj, ice)
        graph = bpy.context.evaluated_depsgraph_get()
        for obj, copy, reduce in parts:
            if reduce.ratio:
                append(mesh, obj, copy.evaluated_get(graph).data)
        mesh.save(name + "-ice" if ice else name)
        if not ice:
            cockpit.export(factory, name, mesh, cabin, scale, add)
