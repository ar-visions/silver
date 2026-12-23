"""Read the saved Blender assets for the Silver driving view."""

from pathlib import Path
from time import perf_counter
from importlib import import_module
import json
import os
import struct
import sys

import bmesh
import bpy
import numpy as np

here = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(here))
import track

destination = Path(sys.argv[sys.argv.index("--") + 1]).resolve()
step_count = 128
cars = {
    "rosewing": "Rosewing/Rosewing-Swept.blend",
    "redemptor": "Red/Redemptor.blend",
    "scarab": "Scarab/Scarab.blend",
    "hornet": "Hornet/Hornet-Aurea.blend",
}
pending = {}
triangles = {}


def output(name):
    path = destination / name
    if "--cars" not in sys.argv:
        return path
    # Each Blender run writes its own files until checked.
    pending[path] = path.with_name(f".{os.getpid()}-{name}")
    return pending[path]


def field(items, attr, size, dtype=np.float32):
    data = np.empty(len(items) * size, dtype=dtype)
    items.foreach_get(attr, data)
    return data.reshape(-1, size)


class Mesh:
    def __init__(self):
        self.pos, self.normal, self.uv, self.indices = [], [], [], []
        self.detail = []
        self.vertices = self.count = 0

    def add(self, obj, section):
        mesh = obj.data
        points = field(mesh.vertices, "co", 3)
        normal = field(mesh.vertices, "normal", 3)
        tris = mesh.loop_triangles
        indices = field(tris, "vertices", 3, np.int32)
        transform = np.array(obj.matrix_world, np.float32)
        points = points @ transform[:3, :3].T + transform[:3, 3]
        normal = normal @ np.linalg.inv(transform[:3, :3])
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
        with output(name + ".glb").open("wb") as out:
            out.write(struct.pack("<4sIIII", b"glTF", 2, 28 + len(meta) + offset,
                                  len(meta), 0x4e4f534a))
            out.write(meta)
            out.write(struct.pack("<II", offset, 0x004e4942))
            out.writelines(chunks)
        triangles[name] = self.count // 3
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


def export_car(name):
    source = here.parent / cars[name]
    print(f"Exporting {name} from {source}", flush=True)
    import_module(name).export(Mesh, source)


def inputs(name):
    yield here.parent / cars[name]
    yield here / "export_play.py"
    yield here / f"{name}.py"
    if name == "hornet":
        yield here / "scarab.py"
    yield here / "subdivision.py"
    yield here / "cockpit.py"


def products(name):
    for suffix in (".glb", "-showroom.glb", "-ice.glb", "-cockpit.glb"):
        yield destination / (name + suffix)


def check_car(name):
    race = triangles[name]
    ice = triangles[name + "-ice"]
    if not race or not ice or not triangles[name + "-cockpit"]:
        raise ValueError(f"Incomplete driving meshes for {name}.")
    if triangles[name + "-showroom"] < 2_000_000:
        raise ValueError(f"Incomplete game meshes for {name}.")
    if name != "scarab" and (race > 150000 or ice > 13000):
        raise ValueError(f"{name} exceeds 150000 race or 13000 ice triangles.")
    if name in ("scarab", "rosewing") and (race < 100000 or ice >= race):
        raise ValueError(f"Check the race and reflection counts for {name}.")
    for path in products(name):
        if not pending[path].stat().st_size:
            raise ValueError(f"Empty export for {path.name}.")


def export_cars(changed):
    saved = {p: p.stat().st_mtime_ns for name in cars for p in inputs(name)}
    try:
        for name in cars:
            latest = max(saved[p] for p in inputs(name))
            if changed and all(p.is_file() and p.stat().st_size
                               and p.stat().st_mtime_ns >= latest
                               for p in products(name)):
                continue
            export_car(name)
            check_car(name)
        for path, stamp in saved.items():
            if path.stat().st_mtime_ns != stamp:
                raise RuntimeError(f"{path} changed during export. "
                                   "No files installed. Run export-cars again.")
        for path, staged in pending.items():
            staged.replace(path)
        if pending:
            print(f"Installed {len(pending)} car files in {destination}.")
        else:
            print("All four cars are up to date.")
    finally:
        for staged in pending.values():
            staged.unlink(missing_ok=True)


start = perf_counter()
destination.mkdir(parents=True, exist_ok=True)
if "--cars" in sys.argv:
    export_cars("--changed" in sys.argv)
elif "--vesper" in sys.argv:
    import vesper
    vesper.export(Mesh, here.parent / "Vesper" / "Vesper.blend")
elif any("--" + name in sys.argv for name in cars):
    for name in cars:
        if "--" + name in sys.argv:
            export_car(name)
else:
    circuit()
    if "--road" not in sys.argv:
        export_car("rosewing")
print(f"Europa game export elapsed time {perf_counter()-start:.2f} s.")
