"""Export the saved Mars palette in track coordinates."""

import bpy
import bmesh
import math
import struct
import sys
import time
from pathlib import Path
from mathutils import Vector
from mathutils.bvhtree import BVHTree

sys.path.insert(0, str(Path(__file__).resolve().parent))
from palette_uv import face_coordinates

started = time.monotonic()
target = Path(sys.argv[sys.argv.index('--') + 1]).resolve()
# Keep the packed mesh order compatible with Mariner.ag.
barriers = (
    'strata_wall', 'arch_rail', 'landing_curb', 'turn_marker',
    'cave_wall', 'dust_screen', 'rumble_strip', 'rail_transition',
    'fork_divider', 'open_edge',
)
shoulders = (
    'basalt_deck', 'rim_deck', 'cave_deck', 'dust_grate',
    'launch_deck', 'landing_deck', 'taper', 'plasma_channel',
    'mirrored_pair',
)
details = ('wall_number', 'deck_number', 'dust_glass')
assets = {name: dict(points={}, faces=[])
          for name in barriers + shoulders + details}
parts = set()
faults = []
meshes = 0


def fit_hardware(ob, part, local):
    # Keep the hardware round when extending the housings.
    name = ob.name.split('.')[0]
    centre = local.translation.y
    ratio = 1.
    if name in ('Ferrule', 'Damper shaft', 'Compression spring'):
        centre, ratio = 3.574, 12 / 21
    if part == 'wall_number':
        centre, ratio = 5.44, .22
    if name in ('Reflector', 'Opal lens', 'Optical partition'):
        ratio = .52
    if ratio != 1.:
        local.translation.y = centre+(local.translation.y-centre)*ratio
        for i in range(3):
            local[1][i] *= ratio
    return local


directions = []
for i in range(36):
    t = 2.39996323*i
    z = (i+.5)/18-1
    r = math.sqrt(1-z*z)
    directions.append(Vector((r*math.cos(t),r*math.sin(t),z)))


def triangles(data, bm):
    # Straight corners can collapse in packed UVs.
    thin = {tri.polygon_index for tri in data.loop_triangles
            if tri.area < 1e-7}
    for tri in data.loop_triangles:
        if tri.polygon_index not in thin:
            yield tri.material_index, tri.loops
    if not thin:
        return
    source = bm.faces.layers.int.new('source')
    bm.faces.ensure_lookup_table()
    for i in thin:
        bm.faces[i][source] = i + 1
    bmesh.ops.triangulate(bm, faces=[bm.faces[i] for i in sorted(thin)],
                          ngon_method='BEAUTY')
    for face in bm.faces:
        if not face[source]:
            continue
        poly = data.polygons[face[source] - 1]
        loops = dict(zip(poly.vertices, poly.loop_indices))
        yield poly.material_index, [loops[v.index] for v in face.verts]


def occlusion(points,ids):
    rows = [struct.unpack('<8f',p) for p in points]
    faces = list(zip(*[iter(ids)]*3))
    tree = BVHTree.FromPolygons([p[:3] for p in rows],faces,
                                all_triangles=True)
    cast = tree.ray_cast
    for p in rows:
        normal = Vector(p[5:])
        pos = Vector(p[:3]) + normal*.002
        sample = 0.
        weight = 0.
        if p[3] < 7 or p[3] == 14:
            for ray in directions:
                w = normal.dot(ray)
                if w <= 0:
                    continue
                weight += w
                _, hit, _, distance = cast(pos, ray, .83)
                # Mirroring X reverses the face normals.
                if hit is not None and hit.dot(ray) > 0:
                    sample += w*(1-distance/.83)**2
        shade = sample/weight if weight else 0.
        if p[4] < 0:
            # Store shade after the material index.
            yield struct.pack('<8f', *p[:3], p[3]+.25*shade, *p[4:])
        else:
            yield struct.pack('<8f', *p[:4], shade, *p[5:])


for scene in bpy.data.scenes:
    bpy.context.window.scene = scene
    for piece in scene.objects:
        if 'part' not in piece:
            continue
        name = '_'.join(piece['title'].lower().split())
        if name not in barriers + shoulders or name in parts:
            raise ValueError(f'Unknown or duplicate model {name}')
        parts.add(name)
        for ob in piece.children:
            if ob.type != 'MESH' or ob.hide_render:
                continue
            if ob.name.split('.')[0] in ('Socket head', 'Recess ring'):
                continue
            part = name
            if ob.name.startswith('Sector '):
                part = ('wall_number' if name == 'strata_wall'
                        else 'deck_number')
            if ob.data.materials[0].name == 'Smoke quartz':
                part = 'dust_glass'
            batch = assets[part]
            indices, points = batch['faces'], batch['points']
            data = ob.data
            meshes += 1
            bm = bmesh.new()
            bm.from_mesh(data)
            if ob.name.split('.')[0] == 'Compression spring':
                # Keep 12 of the 24 rings per turn.
                count = max(len(face.verts) for face in bm.faces)
                last = len(bm.verts) // count - 1
                loops = [e for e in bm.edges
                         if all(v.index // count < last and
                                (v.index // count) % 2 for v in e.verts)]
                bmesh.ops.dissolve_edges(bm, edges=loops, use_verts=True)
                data = data.copy()
                bm.to_mesh(data)
                data.update()
            bad = sum(not e.is_manifold for e in bm.edges)
            area = min(face.calc_area() for face in bm.faces)
            volume = bm.calc_volume(signed=True)
            if bad or area < 1e-12 or volume <= 0:
                faults.append((piece.name,ob.name,bad,area,volume))
            if name == 'rail_transition' and part == 'deck_number':
                bm.free()
                continue
            local = ob.matrix_parent_inverse @ ob.matrix_basis
            local = fit_hardware(ob, part, local)
            norms = local.to_3x3().inverted().transposed()
            data.calc_loop_triangles()
            corners = data.corner_normals
            lookup = []
            for loop in data.loops:
                v = local @ data.vertices[loop.vertex_index].co
                n = (norms @ corners[loop.index].vector).normalized()
                if not all(math.isfinite(a) for a in (*v,*n)):
                    raise ValueError(ob.name)
                lookup.append((-v.x, v.y, v.z, -n.x, n.y, n.z))
            coords = [0] * len(lookup)
            if part not in shoulders:
                whole = face_coordinates([v[:3] for v in lookup])
                for face in data.polygons:
                    loops = face.loop_indices
                    encode = whole if face.use_smooth else face_coordinates(
                        [lookup[i][:3] for i in loops])
                    for i in loops:
                        coords[i] = -1 - encode(lookup[i])
            first = len(indices)
            for slot, loops in triangles(data, bm):
                paint = data.materials[slot]['slot']
                for i in loops:
                    x,y,z,a,b,c = lookup[i]
                    box = coords[i]
                    row = struct.pack('<8f',x,y,z,paint,box,a,b,c)
                    indices.append(points.setdefault(row,len(points)))
            bm.free()
            if len(indices) - first != 3*len(data.loop_triangles):
                raise ValueError(f'Triangle count changed in {ob.name}')

missing = set(barriers + shoulders) - parts
if missing:
    raise ValueError(f'Missing models {sorted(missing)}')
print('Collections',len(parts),'source meshes',meshes)
if faults:
    for row in faults[:15]:
        print('Part, object, open edges, smallest face area, volume',row)
    raise ValueError(f'{len(faults)} invalid solids')
print('All solids closed, positive volume, finite coordinates')
from io import BytesIO

with BytesIO() as handle:
    handle.write(struct.pack('<II',0x4d415253,len(assets)))
    for name, batch in assets.items():
        points = batch['points']
        ids = batch['faces']
        count = len(points)
        if not count or max(ids) >= count or len(ids)%3:
            raise ValueError(f'Invalid mesh for {name}')
        handle.write(struct.pack('<II',count,len(ids)))
        handle.write(b''.join(occlusion(points,ids)))
        handle.write(struct.pack('<%sI' % len(ids),*ids))
        rows = [struct.unpack('<8f',p) for p in points]
        if min(a[1] for a in rows)<-.001 or max(a[1] for a in rows)>12.001:
            raise ValueError(f'Outside 12 m on local Y in {name}')
        print(name, count, 'points',len(ids)//3,'triangles',
              'X, Y, Z ranges in metres',
              [(round(min(a),3),round(max(a),3))
               for a in list(zip(*rows))[:3]],flush=True)
    target.write_bytes(handle.getvalue())
print(target,target.stat().st_size,'bytes, elapsed',
      round(time.monotonic()-started,3),'seconds')
