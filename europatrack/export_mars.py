"""Export the saved Mars palette in track coordinates."""

import bpy
import bmesh
import numpy as np
import math
import struct
import sys
import time
from pathlib import Path
from mathutils import Matrix, Vector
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
walls = ('strata_start',) + barriers[1:-1] + (
    'strata_middle', 'strata_end', 'open_edge')
assets = {name: dict(points={}, faces=[])
          for name in walls + shoulders + details}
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
        if part == 'strata_wall':
            ratio *= joint / 12
    if part == 'wall_number':
        centre, ratio = 5.44, .22 * joint / 12
    if name in ('Reflector', 'Opal lens', 'Optical partition'):
        ratio = .52
    if ratio != 1.:
        local.translation.y = centre+(local.translation.y-centre)*ratio
        for i in range(3):
            local[1][i] *= ratio
    return local


# Split the saved wall through all six continuous panels.
joint = 9.75
rails = {'Crown', 'White ridge', 'Shoulder', 'Side return',
         'Heel', 'Bump stop'}


def wall_section(mesh, local, role):
    data = mesh.copy()
    data.transform(local)
    bm = bmesh.new()
    bm.from_mesh(data)
    geom = list(bm.verts) + list(bm.edges) + list(bm.faces)
    cut = bmesh.ops.bisect_plane(bm, geom=geom, plane_co=(0, joint, 0),
                                plane_no=(0, 1, 0), clear_outer=role != 'end',
                                clear_inner=role == 'end')
    rim = [e for e in cut['geom_cut'] if isinstance(e, bmesh.types.BMEdge)]
    if role == 'middle':
        corners = {tuple(v.co) for e in rim for v in e.verts}
        if len(corners) != 4:
            raise ValueError(f'{mesh.name} has {len(corners)} joining corners')
        x, _, z = np.mean(list(corners), axis=0)
        ring = sorted(corners, key=lambda p: math.atan2(p[2]-z, p[0]-x))
        bm.clear()
        ends = [[bm.verts.new((a, y, b)) for a, _, b in ring]
                for y in (0., 12.)]
        a, b = ends
        for end in ends:
            bm.faces.new(end)
        for i in range(len(a)):
            bm.faces.new((a[i-1], a[i], b[i], b[i-1]))
        bmesh.ops.recalc_face_normals(bm, faces=list(bm.faces))
    else:
        bmesh.ops.holes_fill(bm, edges=rim)
        for v in bm.verts:
            if role == 'start':
                v.co.y *= 12 / joint
            else:
                v.co.y = 0 if abs(v.co.y-joint) < 1e-5 else 12 + 2*(v.co.y-12)
    bm.to_mesh(data)
    bm.free()
    data.update()
    return data


def wall_models(ob, label, local):
    if label in rails:
        for role in ('start', 'middle', 'end'):
            yield role, wall_section(ob.data, local, role), Matrix.Identity(4)
        return
    if label == 'Enamel bar':
        local[1] *= 1.75
        local.translation.y += 6 - 1.75*9.48
        role = 'middle'
    elif local.translation.y > joint:
        local[1] *= 2
        local.translation.y -= 12
        role = 'end'
    else:
        local[1] *= 12 / joint
        role = 'start'
    yield role, ob.data, local


def headlamp(batch, ob, local):
    # The four outer corners carry the baked lamp housing.
    ids = []
    for v, uv in zip(ob.data.vertices[4:8], (0, 255, 65535, 65280)):
        p = local @ v.co
        row = struct.pack('<8f', -p.x, p.y, p.z, 7, -1-(2 << 16)-uv,
                          -1, 0, 0)
        ids.append(batch['points'].setdefault(row, len(batch['points'])))
    batch['faces'].extend(ids[i] for i in (0, 1, 2, 0, 2, 3))


def piece_models(piece, name):
    for ob in piece.children:
        if ob.type != 'MESH' or ob.hide_render:
            continue
        label = ob.name.split('.')[0]
        if label in ('Socket head', 'Recess ring', 'Rail nose'):
            continue
        if name in ('strata_wall', 'rail_transition'):
            if label in ('Lamp seal', 'Glass strip'):
                continue
        part = name
        if ob.name.startswith('Sector '):
            part = 'wall_number' if name == 'strata_wall' else 'deck_number'
        if ob.data.materials[0].name == 'Smoke quartz':
            part = 'dust_glass'
        local = fit_hardware(ob, part, ob.matrix_parent_inverse @ ob.matrix_basis)
        if name == 'strata_wall':
            for role, data, transform in wall_models(ob, label, local):
                key = 'strata_' + role if part == name else part
                yield ob, key, data, transform
        else:
            yield ob, part, ob.data, local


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


# Each texel stores the slope and light on a rolled edge.
side = 1536
atlas = np.empty((side, side, 4), np.uint8)
atlas[:] = (128, 128, 153, 0)
skyline = np.zeros(side, np.int32)
placements = {}


def bake_outline(coords, data, lookup, faces, rim):
    loops = [i for f in faces for i in f.loop_indices]
    ids = [data.loops[i].vertex_index for i in loops]
    lines = {}
    for f in faces:
        ring = list(f.vertices)
        for a, b in zip(ring, ring[1:] + ring[:1]):
            if (b, a) in lines:
                del lines[b, a]
            else:
                lines[a, b] = None
    points = np.zeros((len(data.vertices), 3))
    points[ids] = np.array([lookup[i][:3] for i in loops]) * (1, 1.75, 1)
    edges = np.array(list(lines))
    steps = points[edges[:, 1]] - points[edges[:, 0]]
    lengths = np.linalg.norm(steps, axis=1)
    u = steps[lengths.argmax()] / lengths.max()
    perp = steps - (steps @ u)[:, None] * u
    v = perp[np.linalg.norm(perp, axis=1).argmax()]
    u *= np.sign(u[np.abs(u).argmax()])
    v *= np.sign(v[np.abs(v).argmax()])
    uv = points @ np.stack((u, v / np.linalg.norm(v)), axis=1)
    uv -= uv[ids].min(axis=0)
    start, end = uv[edges[:, 0]], uv[edges[:, 1]]
    area = .5 * np.sum(start[:, 0]*end[:, 1] - start[:, 1]*end[:, 0])
    width = min(rim, .46 * abs(area) / lengths.sum())
    rate, pad = 40, 6
    w, h = np.ceil(uv[ids].max(axis=0)*rate).astype(int) + 2*pad
    boundary = np.column_stack((start, end))
    # Both sides of the same outline share one bake.
    shape = np.rint(boundary*1000).astype(int).reshape(-1, 2, 2)
    contour = tuple(sorted(tuple(sorted((tuple(a), tuple(b))))
                           for a, b in shape))
    key = (rim, w, h, contour)
    if key in placements:
        left, top = placements[key]
    else:
        heights = np.lib.stride_tricks.sliding_window_view(skyline, w)
        left = heights.max(axis=1).argmin()
        top = heights[left].max()
        if top + h > side:
            raise ValueError('Mars wall normal map is full')
        skyline[left:left+w] = top + h
    xy = np.rint(2 * (uv[ids]*rate + (left+pad, top+pad))).astype(int)
    for i, (x, y) in zip(loops, xy):
        coords[i] = 2 + x + 4096*y
    if key in placements:
        return
    placements[key] = left, top
    x = (np.arange(w)[None, :] + .5 - pad) / rate
    y = (np.arange(h)[:, None] + .5 - pad) / rate
    best = np.full((h, w), np.inf)
    normal = np.zeros((h, w, 2))
    for (a, b), (dx, dy) in zip(start, end-start):
        length = math.hypot(dx, dy)
        t = np.clip(((x-a)*dx + (y-b)*dy) / length**2, 0, 1)
        dist = (x-a-t*dx)**2 + (y-b-t*dy)**2
        normal[dist < best] = np.sign(area) * np.array((dy, -dx)) / length
        np.minimum(best, dist, out=best)
    d = np.sqrt(best)
    tilt = np.clip(1 - d/width, 0, 1)
    block = atlas[top:top+h, left:left+w]
    block[:, :, :2] = np.rint(128 + 127*tilt[:, :, None]*normal)
    block[:, :, 2] = 153 + 82*tilt*np.sqrt(1-tilt**2)
    block[:, :, 3] = 0


def wall_coordinates(data, lookup, name):
    foot = name in ('Foot', 'Orange isolator')
    rim = .052 if foot else .378
    angle = .68 if foot else .88
    rings = {'Bridge casting': 4, 'Aperture lining': 6}.get(name)
    if rings:
        count = len(data.vertices) // rings
    coords = [0] * len(lookup)
    adjacent = {}
    for face in data.polygons:
        for edge in face.edge_keys:
            adjacent.setdefault(edge, []).append(face.index)
    seen = set()
    for face in data.polygons:
        if face.index in seen:
            continue
        seen.add(face.index)
        group = [face]
        for f in group:
            for edge in f.edge_keys:
                for j in adjacent[edge]:
                    other = data.polygons[j]
                    if (j not in seen and other.material_index == f.material_index
                            and face.normal.dot(other.normal) > .99999):
                        seen.add(j)
                        group.append(other)
        if any(len(f.vertices) != 4 for f in group):
            bake_outline(coords, data, lookup, group, rim)
            continue
        for f in group:
            # Ignore joins along a curved strip of metal.
            codes = (0, 255, 65535, 65280)
            for i, edge in enumerate(f.edge_keys):
                if rings:
                    join = edge[0] % count == edge[1] % count
                else:
                    join = any(f.normal.dot(data.polygons[j].normal) > angle
                               for j in adjacent[edge] if j != f.index)
                if join:
                    # U follows the bend, V spans the face.
                    codes = (127 << 8, 127 << 8 | 255,
                             128 << 8 | 255, 128 << 8)
                    if rings:
                        codes = tuple(c | 1 << 16 for c in codes)
                    if i % 2:
                        codes = codes[1:] + codes[:1]
                    break
            for i, code in zip(f.loop_indices, codes):
                coords[i] = -1 - code
    return coords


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
        if p[4] != 0:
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
        for ob, part, data, local in piece_models(piece, name):
            batch = assets[part]
            indices, points = batch['faces'], batch['points']
            if (name in ('strata_wall', 'rail_transition')
                    and ob.name.startswith('Lamp surround')):
                headlamp(batch, ob, local)
                continue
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
            if part in ('strata_start', 'strata_middle', 'strata_end',
                        'arch_rail', 'landing_curb',
                        'dust_screen', 'rail_transition', 'fork_divider'):
                coords = wall_coordinates(data, lookup, ob.name.split('.')[0])
            elif part not in shoulders:
                whole = face_coordinates([v[:3] for v in lookup])
                for face in data.polygons:
                    loops = face.loop_indices
                    encode = whole if face.use_smooth else face_coordinates(
                        [lookup[i][:3] for i in loops])
                    for i in loops:
                        coords[i] = -1 - encode(lookup[i])
            first = len(indices)
            omitted = 0
            for slot, loops in triangles(data, bm):
                if (part in ('strata_middle', 'strata_end')
                        and all(lookup[i][1] == 0 for i in loops)):
                    omitted += 1
                    continue
                paint = data.materials[slot]['slot']
                for i in loops:
                    x,y,z,a,b,c = lookup[i]
                    box = coords[i]
                    row = struct.pack('<8f',x,y,z,paint,box,a,b,c)
                    indices.append(points.setdefault(row,len(points)))
            bm.free()
            if len(indices) - first != 3*(len(data.loop_triangles)-omitted):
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
    handle.write(struct.pack('<I', 0x45474445))
    handle.write(atlas.tobytes())
    print('Wall normals use', skyline.max(), 'of', side, 'rows')
    target.write_bytes(handle.getvalue())
print(target,target.stat().st_size,'bytes, elapsed',
      round(time.monotonic()-started,3),'seconds')
