"""Sample the smooth Vesper panels at their control points."""

import bpy
import numpy as np

# Each pair sets the number of spans along the panel axes.
panels = {
    "Hood": (8, 6), "Front fender": (12, 12),
    "Door shoulder": (12, 8), "Front apron": (4, 16),
    "Rear haunch": (8, 7), "Front valance": (8, 5),
    "Door": (8, 5), "Rear quarter": (8, 5),
    "Titanium arch": (5, 17), "Swept sill inlay": (9, 2),
    "Side sill": (10, 3), "Aft sill": (10, 3),
    "Undertray": (6, 1), "Chin splitter": (4, 8),
    "Front inlet": (2, 8), "Side inlet": (4, 5),
    "Crystal canopy": (9, 12), "Quarter glass": (3, 4),
    "Engine bay  /  side walls": (3, 5),
    "Engine bay  /  jet mounts": (3, 3),
    "Diffuser  /  exit ramp": (3, 5),
    "Obsidian headlamp well": (9, 2),
    "White running light": (10, 1),
    "Hood and lamp seals": (4, 4), "Arch gasket": (3, 11),
    "Apron gasket": (4, 3),
}
roles = {1: 1, 2: 1, 3: 2, 4: 4, 5: 4, 6: 5, 7: 5,
         12: 3, 13: 3, 15: 2, 16: 6, 17: 8, 18: 8, 31: 21}
scale = np.array((-1.35, -1.35, 1.35))


def add(mesh, points, normals, faces, shades, mirror=True):
    keys = np.asarray(faces) + len(points)*np.asarray(shades)[:, None]
    unique, at = np.unique(keys.ravel(), return_inverse=True)
    shade, vertex = np.divmod(unique, len(points))
    pos = points[vertex] * scale
    normal = normals[vertex] * np.sign(scale)
    uv = np.column_stack((shade, np.full(len(vertex), .26)))
    idx = at.reshape(-1, 4)[:, [0, 1, 2, 0, 2, 3]].reshape(-1, 3)
    idx = idx[(idx != np.roll(idx, 1, axis=1)).all(axis=1)]
    # Some panel grids run from the outside toward the centre.
    a, b, c = pos[idx].transpose(1, 0, 2)
    axis = np.cross(b - a, c - a)
    reverse = (axis * normal[idx].sum(axis=1)).sum(axis=1) < 0
    idx[reverse] = idx[reverse, ::-1]
    for side in ((1, -1) if mirror else (1,)):
        orient = (side, 1, 1)
        mesh.pos.append((pos * orient).astype("<f4"))
        mesh.normal.append((normal * orient).astype("<f4"))
        mesh.uv.append(uv.astype("<f4"))
        mesh.detail.append(np.zeros(uv.shape, "<f4"))
        tris = idx[:, ::side]
        mesh.indices.append((tris + mesh.vertices).astype("<u4"))
        mesh.vertices += len(vertex)
        mesh.count += idx.size


def grid(verts, rows, cols, shade):
    for i, end in zip(rows, rows[1:]):
        for j, edge in zip(cols, cols[1:]):
            yield (verts[i, j], verts[end, j], verts[end, edge],
                   verts[i, edge]), shade(i, j)


def back(ice):
    # The engine sides join the wing at the same vertices.
    wing = np.arange(132, 660).reshape(16, 33)
    rail = np.vstack((np.arange(132).reshape(12, 11), wing[0, 6:17]))
    rows = [0, 3, 5, 7, 10, 11, 12, 13, 15]
    cols = [0, 3, 6, 8, 10, 12, 14, 16, 18, 21, 24, 26, 28, 30, 32]
    if ice:
        rows = [0, 5, 11, 12, 15]
        cols = [0, 6, 12, 16, 18, 24, 28, 32]
    edges = [v - 6 for v in cols if 6 <= v <= 16]
    yield from grid(rail, range(0, 13, 6 if ice else 2), edges,
                    lambda i, j: 1)

    def paint(i, j):
        if j < 18:
            return {10: 2, 11: 6, 12: 2, 13: 0}.get(i, 1)
        return 1

    yield from grid(wing, rows, cols, paint)


def hatch(obj, ice):
    glass = np.arange(72).reshape(6, 12)
    yield from grid(glass, [0, 2, 5], [0, 2, 5], lambda i, j: 3)
    for group in obj.vertex_groups:
        if not group.name.startswith(("Top slat ", "Rear slat ")):
            continue
        points = [v.index for v in obj.data.vertices
                  if any(g.group == group.index for g in v.groups)]
        blade = np.asarray(points).reshape(7, 12)
        rows = [0, 6] if ice else [0, 2, 6]
        cols = [0, 5] if ice else [0, 3, 5, 7]
        yield from grid(blade, rows, cols,
                        lambda i, j: 5 if j == 5 else 0)


def spans(length, count):
    samples = np.linspace(0, length - 1, min(length, count + 1))
    return samples.round().astype(int)


def surface(obj, mode):
    data = obj.data
    name = obj.name.partition(".")[0]
    mats = [roles.get(int(m.name.split()[0]), 0) for m in data.materials]
    seal = obj.users_collection[0].name.startswith("11")
    panel = "Panel thickness in mm" in obj
    # Keep the sealed diffuser behind both sets of slats.
    if name == "Engine bay  /  light box" or (mode == "showroom" and not seal):
        # Keep the rim and omit the hidden inner sheet.
        inside = len(data.vertices)//2 if panel else len(data.vertices)
        for poly in data.polygons:
            if min(poly.vertices) < inside or name.startswith("Back  /"):
                yield tuple(poly.vertices), mats[poly.material_index]
        return
    ice = mode == "ice"
    if name.startswith("Back  /"):
        yield from back(ice)
        return
    if name == "Rear window and slats":
        yield from hatch(obj, ice)
        return
    size = panels.get(name, panels.get(name.partition("  /")[0]))
    if seal:
        if ice:
            return
        if not size:
            size = (6, 7) if mode == "showroom" else (4, 3)
    if name == "Intake  /  swept vane" and not ice:
        size = (2, 3)
    if not size:
        return
    width = max(data.polygons[0].vertices) - 1
    count = len(data.vertices)
    if panel:
        count //= 2
    verts = np.arange(count).reshape(-1, width)
    along, across = size
    if ice:
        along, across = max(1, round(along*.38)), max(1, round(across*.38))
    rows, cols = spans(len(verts), along), spans(width, across)

    def paint(i, j):
        if name == "Crystal canopy" and (i == 0 or j == 0):
            return 3
        return mats[data.polygons[i*(width-1) + j].material_index]

    yield from grid(verts, rows, cols, paint)


def engines(mesh, mode):
    # One turned shell per engine. The shader draws the vanes.
    segments = {"showroom": 48, "race": 24, "ice": 12}[mode]
    profile = [(2.19, .322), (2.335, .334), (2.375, .324), (2.489, .281),
               (2.498, .241), (2.418, .188), (2.397, .113), (2.435, .095),
               (2.44, 0)]
    if mode == "ice":
        profile = [profile[i] for i in (0, 1, 4, -1)]
    points, normals, faces = [], [], []
    angles = np.arange(segments)*2*np.pi/segments
    for i, (depth, radius) in enumerate(profile):
        dy, dr = np.subtract(profile[min(i+1, len(profile)-1)],
                             profile[max(i-1, 0)])
        if not radius:
            dy, dr = 0, -1
        for a in angles if radius else [0.]:
            x, z = np.cos(a), np.sin(a)
            points.append((.943 + radius*x, depth, .528 + radius*z))
            normals.append((dy*x, -dr, dy*z))
        if i:
            for j in range(segments):
                k = (j + 1) % segments
                base = i*segments
                faces.append((base-segments+j, base+(j if radius else 0),
                              base+(k if radius else 0), base-segments+k))
    normal = normals / np.linalg.norm(normals, axis=1)[:, None]
    add(mesh, np.asarray(points), normal, faces, [9]*len(faces))


def export(factory, source):
    bpy.ops.wm.open_mainfile(filepath=str(source), load_ui=False)
    graph = bpy.context.evaluated_depsgraph_get()
    car = bpy.data.collections["VESPER   /   Hover coupé"]
    meshes = {mode: factory() for mode in ("race", "ice", "showroom")}
    for obj in car.all_objects:
        if obj.type != "MESH":
            continue
        if obj.users_collection[0].name[:2] in ("07", "08", "09"):
            continue
        # Subdivision keeps the cage vertices first.
        smooth = obj.evaluated_get(graph).data.vertices
        count = len(obj.data.vertices)
        points = np.array([obj.matrix_world @ smooth[i].co
                           for i in range(count)])
        normals = np.array([smooth[i].normal for i in range(count)])
        mirror = any(m.type == "MIRROR" for m in obj.modifiers)
        for mode, mesh in meshes.items():
            parts = list(surface(obj, mode))
            if parts:
                faces, shades = zip(*parts)
                add(mesh, points, normals, faces, shades, mirror)
    for mode, mesh in meshes.items():
        engines(mesh, mode)
        print(f"Vesper {mode} uses {mesh.count//3} triangles.")
    total = (meshes["race"].count + meshes["ice"].count)//3 + 4
    if total > 8000 or meshes["showroom"].count > 35000*3:
        raise ValueError("Vesper exceeds the triangle limit.")
    for mode, mesh in meshes.items():
        mesh.save("vesper" if mode == "race" else "vesper-" + mode)
