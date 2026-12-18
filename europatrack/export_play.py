"""Read the saved Blender assets for the Silver driving view."""

from pathlib import Path
from time import perf_counter
import json
import struct
import sys

import bmesh
import bpy
import numpy as np

here = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(here))
import track
from rosewing import game_parts

destination = Path(sys.argv[sys.argv.index("--") + 1]).resolve()
step_count = 128


def field(items, attr, size, dtype=np.float32):
    data = np.empty(len(items) * size, dtype=dtype)
    items.foreach_get(attr, data)
    return data.reshape(-1, size)


class Mesh:
    def __init__(self):
        self.pos, self.normal, self.uv, self.indices = [], [], [], []
        self.detail = []
        self.vertices = self.count = 0

    def add(self, obj, section=None, *, fin=False):
        mesh = obj.data
        points = field(mesh.vertices, "co", 3)
        normal = field(mesh.vertices, "normal", 3)
        tris = mesh.loop_triangles
        indices = field(tris, "vertices", 3, np.int32)
        transform = np.array(obj.matrix_world, np.float32)
        points = points @ transform[:3, :3].T + transform[:3, 3]
        normal = normal @ np.linalg.inv(transform[:3, :3])
        if section is None:
            points[:, :2] *= -1
            normal[:, :2] *= -1
            material = mesh.materials[0]
            shade = material.name.split("  |")[0]
            code = {"Peony": 1, "Cassis": 2, "Silk": 2,
                    "Grenache": 2, "Cockpit": 3, "Platinum": 4,
                    "Titanium": 5, "Light pipe": 6}.get(shade, 0)
            # The two movable fins share the body paint.
            if fin:
                code = 7
            uv = np.full((len(points), 2), (code, material.roughness),
                         np.float32)
            layer = mesh.uv_layers.active
            if layer:
                corners = field(tris, "loops", 3, np.int32)
                coords = field(layer.data, "uv", 2)[corners.ravel()]
                coords[:, 1] = 1 - coords[:, 1]
                # A UV seam needs both copies of the vertex.
                keys = np.column_stack((indices.ravel(), coords))
                keys, remap = np.unique(keys, axis=0, return_inverse=True)
                at = keys[:, 0].astype(np.int32)
                points, normal, uv = points[at], normal[at], uv[at]
                indices = remap.reshape(-1, 3)
                self.detail.append(keys[:, 1:].astype("<f4"))
            else:
                self.detail.append(np.zeros_like(uv))
        else:
            attrs = mesh.attributes
            local = field(attrs["part_m"].data, "vector", 3)
            faces = field(tris, "polygon_index", 1, np.int32)
            roles = field(attrs["surface_id"].data, "value", 1, np.int32)
            ids = roles[faces.ravel(), 0]
            # A vertex on a cut may belong to two surfaces.
            keys = indices.astype(np.int64) + ids[:, None] * len(points)
            keys, remap = np.unique(keys.ravel(), return_inverse=True)
            surface, at = np.divmod(keys, len(points))
            indices = remap.reshape(-1, 3)
            points, normal = points[at], normal[at]
            uv = local[at, :2].copy()
            uv[:, 0] += surface * 16 + 1
            uv[:, 1] += section * track.LENGTH
        self.indices.append((indices + self.vertices).astype("<u4"))
        self.pos.append(points)
        self.normal.append(normal)
        self.uv.append(uv)
        self.vertices += len(points)
        self.count += indices.size

    def save(self, name):
        chunks, views, access = [], [], []
        offset = 0
        streams = [(self.pos, "VEC3"), (self.normal, "VEC3"),
                   (self.uv, "VEC2"), (self.indices, "SCALAR")]
        if self.detail:
            streams.append((self.detail, "VEC2"))
        for values, kind in streams:
            data = np.concatenate(values)
            if not np.isfinite(data).all():
                raise ValueError(f"Invalid coordinates in {name}")
            indices = kind == "SCALAR"
            item = dict(bufferView=len(views), type=kind,
                        componentType=5125 if indices else 5126,
                        count=data.size if indices else len(data))
            if values is self.pos:
                item.update(min=data.min(0).tolist(), max=data.max(0).tolist())
            access.append(item)
            views.append(dict(buffer=0, byteOffset=offset,
                              byteLength=data.nbytes))
            chunks.append(data.tobytes())
            offset += data.nbytes
        primitive = dict(attributes=dict(POSITION=0, NORMAL=1, TEXCOORD_0=2),
                         indices=3, mode=4)
        if self.detail:
            primitive["attributes"]["TEXCOORD_1"] = 4
        gltf = dict(asset=dict(version="2.0"), scene=0, scenes=[dict(nodes=[0])],
                    nodes=[dict(mesh=0, name=name)],
                    meshes=[dict(primitives=[primitive])],
                    accessors=access, bufferViews=views,
                    buffers=[dict(byteLength=offset)])
        meta = json.dumps(gltf).encode()
        meta += b" " * (-len(meta) % 4)
        with (destination / (name + ".glb")).open("wb") as out:
            out.write(struct.pack("<4sIIII", b"glTF", 2, 28 + len(meta) + offset,
                                  len(meta), 0x4e4f534a))
            out.write(meta)
            out.write(struct.pack("<II", offset, 0x004e4942))
            out.writelines(chunks)
        print(f"{name} has {self.vertices} vertices and {self.count//3} triangles.")


def route(scene, graph, plan):
    guide = scene["guide"].evaluated_get(graph)
    if not guide.data.splines[0].use_cyclic_u:
        raise ValueError("The track guide must be a closed loop.")
    path = guide.to_mesh()
    points = np.array([guide.matrix_world @ v.co for v in path.vertices])
    guide.to_mesh_clear()
    points = np.vstack((points, points[0]))
    length = np.r_[0., np.linalg.norm(np.diff(points, axis=0), axis=1).cumsum()]
    count = track.COUNT * step_count
    at = np.arange(count) * length[-1] / count
    centre = np.stack([np.interp(at, length, axis) for axis in points.T], axis=1)
    with (destination / "guide.bin").open("wb") as out:
        out.write(struct.pack("<iif", track.COUNT, step_count, length[-1]))
        centre.astype("<f4").tofile(out)
        for row in range(track.COUNT):
            for edge in (6, 12):
                for i, fit in enumerate(plan[row, edge][1]):
                    wall, _, _, _, pivot, angle, visible = fit
                    kerb = plan[row, edge-4][1][i]
                    out.write(struct.pack("<5f", abs(wall), abs(pivot),
                                          angle, visible, abs(kerb[0])))
    print(f"Guide length {length[-1]:.3f} m. Samples {count}.")


def road_piece(mesh, name):
    """Lengthen repeating parts on Blender's straight X/Y grid."""
    bm = bmesh.new()
    bm.from_mesh(mesh)
    remove, rings = [], []
    for root in bm.verts:
        if root.tag:
            continue
        part = [root]
        root.tag = True
        for point in part:
            for edge in point.link_edges:
                other = edge.other_vert(point)
                if not other.tag:
                    other.tag = True
                    part.append(other)

        rows = sorted({p.co.y for p in part})
        if rows[0] == 0 and rows[-1] == track.LENGTH:
            if len(rows) not in (33, 129):
                continue
            # Leave both ends and the joint at the midpoint.
            odd = set(rows[1:-1:2])
            rings.extend(e for p in part if p.co.y in odd
                         for e in p.link_edges if e.verts[0] == p
                         and e.verts[1].co.y == p.co.y)
        elif name not in ('Arrow', 'Rumble', 'Wall', 'Low', 'Rail',
                          'Vault', 'Channel'):
            continue
        elif rows[-1] <= track.LENGTH / 2:
            for p in part:
                p.co.y *= 2
        elif name == "Arrow" and rows[-1] == track.LENGTH:
            # The last plate closes the trailing chevron.
            for p in part:
                p.co.y = 2 * p.co.y - track.LENGTH
        else:
            remove.extend(part)
    if remove:
        bmesh.ops.delete(bm, geom=remove, context='VERTS')
    if rings:
        bmesh.ops.dissolve_edges(bm, edges=rings, use_verts=True)
    bm.to_mesh(mesh)
    bm.free()
    mesh.update()


def circuit():
    folder = here / "outputs" / "europa"
    scene = bpy.data.scenes["Europa"]
    bpy.context.window.scene = scene
    plan = track.arrangement(folder)
    for obj in bpy.data.scenes["Palette"].objects:
        if "palette_key" in obj:
            road_piece(obj.data, obj["palette_key"])
    for key, (name, fits) in plan.items():
        # The crop is in palette space, before the X scale.
        plan[key] = name, [(x * 1.5, w * 1.5, h, crop,
                            pivot * 1.5, angle, visible)
                           for x, w, h, crop, pivot, angle, visible in fits]
    track.apply(scene, plan, False)
    groups = [[] for _ in range(track.COUNT)]
    for obj in scene.objects:
        row = obj.get("section", obj.get("joint_section"))
        if not row or obj.hide_render:
            continue
        groups[row - 1].append(obj)
        for mod in obj.modifiers:
            if mod.type == 'SUBSURF' and mod.subdivision_type == 'SIMPLE':
                mod.show_viewport = False
    graph = bpy.context.evaluated_depsgraph_get()
    road = Mesh()
    for row, group in enumerate(groups):
        for obj in group:
            road.add(obj.evaluated_get(graph), row)
    route(scene, graph, plan)
    road.save("road")


def rosewing():
    bpy.ops.wm.open_mainfile(filepath=str(here.parent / "Rosewing" /
                                         "Rosewing.blend"), load_ui=False)
    objects = bpy.data.collections["ROSEWING   /   01"].all_objects
    for obj in objects:
        for mod in obj.modifiers:
            if mod.type == "SUBSURF":
                mod.levels = mod.render_levels
    graph = bpy.context.evaluated_depsgraph_get()
    # The race bake changes materials in the open scene.
    showroom = Mesh()
    for obj in objects:
        showroom.add(obj.evaluated_get(graph))
    showroom.save("rosewing-showroom")
    del showroom

    body, mirror = game_parts(objects, graph, destination)
    for name, parts in (("rosewing", body), ("rosewing-ice", mirror)):
        mesh = Mesh()
        for part in parts:
            name_root = part.name.partition(".")[0]
            mesh.add(part, fin=name_root == "Horizontal stabilizer")
        mesh.save(name)


start = perf_counter()
destination.mkdir(parents=True, exist_ok=True)
if "--vesper" in sys.argv:
    import vesper
    vesper.export(Mesh, here.parent / "Vesper" / "Vesper.blend")
elif "--scarab" in sys.argv:
    import scarab
    scarab.export(Mesh, here.parent / "Scarab" / "Scarab.blend")
elif "--hornet" in sys.argv:
    import hornet
    hornet.export(Mesh, here.parent / "Hornet" / "Hornet.blend")
else:
    if "--rosewing" not in sys.argv:
        circuit()
    if "--road" not in sys.argv:
        rosewing()
print(f"Europa game export elapsed time {perf_counter()-start:.2f} s.")
