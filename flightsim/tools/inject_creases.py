# inject blender edge creases into a gltf's mesh extras.
# gltf has no crease concept; trinity's subdiv reads these back.
#   blender -b model.blend --python inject_creases.py -- model.gltf
import bpy, json, sys

argv = sys.argv[sys.argv.index('--') + 1:]
gltf_path = argv[0]
g = json.load(open(gltf_path))

# crease edges per mesh datablock AND object name (exporters differ)
creases = {}
for ob in bpy.data.objects:
    if ob.type != 'MESH':
        continue
    me = ob.data
    ca = getattr(me, 'edge_creases', None)
    if ca is None:
        continue
    out = []
    for e, cv in zip(me.edges, ca.data):
        if cv.value > 0.5:
            v0 = me.vertices[e.vertices[0]].co
            v1 = me.vertices[e.vertices[1]].co
            # blender Z-up -> gltf Y-up: (x, z, -y)
            out += [v0.x, v0.z, -v0.y, v1.x, v1.z, -v1.y]
    if out:
        creases[me.name] = out
        creases[ob.name] = out

hit = 0
for m in g.get('meshes', []):
    key = m.get('name')
    if key in creases:
        m.setdefault('extras', {})['crease'] = [round(v, 6) for v in creases[key]]
        hit += 1
json.dump(g, open(gltf_path, 'w'), separators=(',', ':'))
print(f'creases: {len(set(map(id, creases.values())))} meshes in blend, {hit} gltf meshes tagged')
