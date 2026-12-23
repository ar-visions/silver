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


def slices(triangle):
    # Share all 48 bend stations with the race shader.
    front = triangle
    low, high = min(p[1] for p in front),max(p[1] for p in front)
    for i in range(math.floor(low*4)+1, math.ceil(high*4)):
        plane = i*.25
        lower, upper = [], []
        for a,b in zip(front, front[1:]+front[:1]):
            if a[1] <= plane:
                lower.append(a)
            if a[1] >= plane:
                upper.append(a)
            if (a[1]-plane)*(b[1]-plane) < 0:
                left,right = (a,b) if a[1]<b[1] else (b,a)
                f = (plane-left[1])/(right[1]-left[1])
                p = tuple(x+f*(y-x) for x,y in zip(left,right))
                lower.append(p)
                upper.append(p)
        yield lower
        front = upper
    yield front


def fit_hardware(ob, part, local):
    # Keep the hardware round when extending the housings.
    name = ob.name.split('.')[0]
    centre = local.translation.y
    ratio = 1.
    if name in ('Socket head', 'Recess ring'):
        ratio = .20 if part in barriers else .44
        if part == 'open_edge':
            ratio = 1/3
        if part == 'rumble_strip':
            ratio = .32
    if name in ('Ferrule', 'Damper shaft', 'Compression spring'):
        centre, ratio = 3.574, .20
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
        yield struct.pack('<8f',*p[:4],shade,*p[5:])


for scene in bpy.data.scenes:
    bpy.context.window.scene = scene
    deps = bpy.context.evaluated_depsgraph_get()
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
            part = name
            if ob.name.startswith('Sector '):
                part = ('wall_number' if name == 'strata_wall'
                        else 'deck_number')
            if ob.data.materials[0].name == 'Smoke quartz':
                part = 'dust_glass'
            batch = assets[part]
            indices, points = batch['faces'], batch['points']
            result = ob.evaluated_get(deps)
            data = result.to_mesh()
            meshes += 1
            bm = bmesh.new()
            bm.from_mesh(data)
            bad = sum(not e.is_manifold for e in bm.edges)
            area = min(face.calc_area() for face in bm.faces)
            volume = bm.calc_volume(signed=True)
            if bad or area < 1e-12 or volume <= 0:
                faults.append((piece.name,ob.name,bad,area,volume))
            bm.free()
            if name == 'rail_transition' and part == 'deck_number':
                result.to_mesh_clear()
                continue
            local = fit_hardware(ob, part, result.matrix_local.copy())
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
            for tri in data.loop_triangles:
                paint = data.materials[tri.material_index]['slot']
                face = [lookup[i] for i in tri.loops]
                for poly in slices(face):
                    corners = []
                    for x,y,z,a,b,c in poly:
                        row = struct.pack('<8f',x,y,z,paint,0,a,b,c)
                        corners.append(points.setdefault(row,len(points)))
                    for i in range(1,len(corners)-1):
                        t = corners[0],corners[i],corners[i+1]
                        if len(set(t))==3:
                            indices.extend(t)
            result.to_mesh_clear()

missing = set(barriers + shoulders) - parts
if missing:
    raise ValueError(f'Missing models {sorted(missing)}')
print('Collections',len(parts),'evaluated meshes',meshes)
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
