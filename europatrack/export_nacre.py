"""Export Nacre's editable wall groups in track metres."""

from pathlib import Path
import struct
import sys

import bmesh
import bpy

sys.path.insert(0, str(Path(__file__).resolve().parent))
from palette_uv import face_coordinates

target = Path(sys.argv[sys.argv.index('--')+1])
groups = ('open_edge', 'wall_start', 'wall_continuation',
          'wall_end_cap', 'turn_marker')
scene = bpy.data.scenes['01 Barriers']
parts = {o['id']: o for o in scene.objects if 'id' in o}
output = bytearray(struct.pack('<II', 0x5243414E, len(groups)))

def profile_map(mesh):
    # The sloped end pieces repeat one profile along Y.
    corner = mesh.verts.layers.float.new("corner")
    rings = {}
    for v in mesh.verts:
        rings.setdefault(round(v.co.y, 5), []).append(v)
    if min(rings) != 0 or max(rings) != 12:
        return None
    count = len(rings[0])
    if count < 3 or any(len(row) != count for row in rings.values()):
        return None
    for row in rings.values():
        for i, v in enumerate(row):
            v[corner] = i

    caps = {y: face_coordinates([v.co for v in rings[y]]) for y in (0, 12)}

    def encode(v):
        i = round(v[corner])
        # Odd profiles need a second axis to close the loop.
        code = 1 + i % 2 + (2 if i and count % 2 else 0)
        y = v.co.y
        axes = caps[y](v.co) if y in caps else 0
        return axes | (round(255 * y / 12) << 8), code

    return encode


for name in groups:
    root = parts[name]
    points = {}
    indices = []
    for child in root.children:
        if child.name.split('.')[0].endswith(('  Socket', '  Drive slot')):
            continue
        mesh = bmesh.new()
        mesh.from_mesh(child.data)
        mesh.transform(child.matrix_parent_inverse @ child.matrix_basis)
        profile = profile_map(mesh)
        encode = face_coordinates([v.co for v in mesh.verts])
        # Long faces need cuts to follow the road on Y.
        for y in range(2,12,2):
            bmesh.ops.bisect_plane(mesh,
                geom=mesh.verts[:]+mesh.edges[:]+mesh.faces[:],
                plane_co=(0,y,0),plane_no=(0,1,0),dist=1e-5)
        bmesh.ops.triangulate(mesh,faces=mesh.faces[:])
        paint = child.active_material
        shader = paint.node_tree.nodes['Principled BSDF'].inputs
        strength = shader['Emission Strength'].default_value
        tint = paint.diffuse_color[:3]
        metal = shader['Metallic'].default_value
        rg = round(4095*tint[0]) + 4096*round(4095*tint[1])
        for face in mesh.faces:
            for v in face.verts:
                x,y,z = v.co
                uv, corner = profile(v) if profile else (encode(v.co), 0)
                row = struct.pack('<8f', -x, y, z, -1-uv,
                                  rg, tint[2], metal + 2*corner, strength)
                indices.append(points.setdefault(row,len(points)))
        mesh.free()
    assert indices and len(indices)%3==0
    output.extend(struct.pack('<II',len(points),len(indices)))
    output.extend(b''.join(points))
    output.extend(struct.pack(f'<{len(indices)}I',*indices))
    print(name,len(points),'vertices and',len(indices)//3,'triangles')
target.write_bytes(output)
