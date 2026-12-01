# one-shot deploy: blender export (glb or gltf) -> engine-ready model.
#   python3 deploy_p40b.py <export.glb|.gltf> [blend-for-creases]
# unpacks glb, patches materials for PlanePBR, strips hidden helper
# meshes + scenery, then (if a blend is given) injects edge creases.
import json, struct, sys, os, subprocess

DST = '/src/silver/foundry/flightsim/models/'
HIDDEN = os.path.join(os.path.dirname(__file__), 'hidden_meshes.txt')

src = sys.argv[1]
blend = sys.argv[2] if len(sys.argv) > 2 else None

if src.endswith('.glb'):
    d = open(src, 'rb').read()
    magic, ver, total = struct.unpack('<III', d[:12])
    assert magic == 0x46546C67, 'not a glb'
    off = 12; js = bin = None
    while off < total:
        ln, typ = struct.unpack('<II', d[off:off+8]); off += 8
        if typ == 0x4E4F534A: js = d[off:off+ln]
        elif typ == 0x004E4942: bin = d[off:off+ln]
        off += ln
    g = json.loads(js)
    g['buffers'] = [{'uri': 'p40b.bin', 'byteLength': len(bin)}]
    open(DST + 'p40b.bin', 'wb').write(bin)
else:
    g = json.load(open(src))
    binsrc = os.path.join(os.path.dirname(src), g['buffers'][0]['uri'])
    open(DST + 'p40b.bin', 'wb').write(open(binsrc, 'rb').read())
    g['buffers'][0]['uri'] = 'p40b.bin'

g['samplers'] = [{'magFilter': 9729, 'minFilter': 9987, 'wrapS': 10497, 'wrapT': 10497}]
imgs = ['textures/color.png', 'textures/cockpit-color.png',
        'textures/instruments-color.png', 'textures/honeycomb.png']
g['images'] = [{'uri': u} for u in imgs]
g['textures'] = [{'sampler': 0, 'source': i} for i in range(len(imgs))]
TEX = {'color': 0, 'cockpit': 1, 'instruments': 2, 'honeycomb': 3}

for m in g.get('materials', []):
    n = m.get('name', '').lower(); p = {}
    if 'camouflage' in n or 'skin.details' in n: p['baseColorTexture'] = {'index': TEX['color']}
    elif 'skin.cockpit' in n: p['baseColorTexture'] = {'index': TEX['cockpit']}
    elif 'instruments' in n and 'glass' not in n: p['baseColorTexture'] = {'index': TEX['instruments']}
    elif 'radiator' in n: p['baseColorTexture'] = {'index': TEX['honeycomb']}; p['metallicFactor'] = 0.6
    elif 'glass' in n:
        p['baseColorFactor'] = [0.6, 0.7, 0.75, 0.16]
        p['roughnessFactor'] = 0.35; m['alphaMode'] = 'BLEND'
    elif 'skin.inner' in n: p['baseColorFactor'] = [0.33, 0.40, 0.18, 1.0]
    elif 'duralum' in n or 'alumin' in n or 'chrome' in n or 'mirror' in n:
        p['baseColorFactor'] = [0.72, 0.73, 0.75, 1.0]; p['metallicFactor'] = 0.9; p['roughnessFactor'] = 0.35
    elif 'steel' in n: p['baseColorFactor'] = [0.50, 0.50, 0.52, 1.0]; p['metallicFactor'] = 0.8; p['roughnessFactor'] = 0.55
    elif 'black' in n: p['baseColorFactor'] = [0.05, 0.05, 0.05, 1.0]
    elif 'rubber' in n: p['baseColorFactor'] = [0.07, 0.07, 0.07, 1.0]
    elif 'yellow' in n: p['baseColorFactor'] = [0.83, 0.72, 0.10, 1.0]
    elif 'red' in n: p['baseColorFactor'] = [0.65, 0.08, 0.06, 1.0]
    elif 'white' in n: p['baseColorFactor'] = [0.88, 0.88, 0.86, 1.0]
    elif 'leather' in n or 'brown' in n: p['baseColorFactor'] = [0.34, 0.22, 0.12, 1.0]
    elif 'green' in n: p['baseColorFactor'] = [0.20, 0.30, 0.15, 1.0]
    elif 'uniform' in n or 'fabric' in n or 'fur' in n: p['baseColorFactor'] = [0.35, 0.33, 0.25, 1.0]
    elif 'skin.head' in n: p['baseColorFactor'] = [0.75, 0.60, 0.50, 1.0]
    else: p['baseColorFactor'] = [0.45, 0.45, 0.45, 1.0]
    p.setdefault('metallicFactor', 0.0)
    p.setdefault('roughnessFactor', 0.6)
    m['pbrMetallicRoughness'] = p

# gun breeches: the artist's graph uses the instruments map as a
# detail MASK over near-black; as albedo it reads white. force black.
blackd = next((i for i, m in enumerate(g['materials'])
               if 'black.details' in m['name'].lower()), None)
instm = set(i for i, m in enumerate(g['materials'])
            if 'instrument' in m['name'].lower() and 'glass' not in m['name'].lower())
if blackd is not None:
    for n in g['nodes']:
        nm = (n.get('name') or '').lower()
        if 'mesh' in n and '.gun' in nm:
            for p in g['meshes'][n['mesh']]['primitives']:
                if p.get('material') in instm: p['material'] = blackd

hid = set()
if os.path.exists(HIDDEN):
    hid = set(open(HIDDEN).read().split('\n'))
hid |= {'Grass', 'Ground'}
def is_junk(nm):
    return (nm in hid or nm.startswith('T.') or nm.startswith('X.')
            or nm.startswith('HLP') or nm.startswith('000.')
            or nm.startswith('E.') or nm == 'Target'
            or 'Deform' in nm or nm.endswith('.Curve')
            or 'belt' in nm.lower())
# meshes wearing the artist's 'Artifical' marker are helpers too
art = set(i for i, m in enumerate(g.get('materials', []))
          if 'artif' in m.get('name', '').lower()
          or 'belt' in m.get('name', '').lower())
def art_only(mi):
    prims = g['meshes'][mi]['primitives']
    return all(p.get('material') in art for p in prims)
# nodes outside the scene graph never render in blender but our
# engine draws every meshed node — strip the orphans too
reach = set()
def walk(i):
    reach.add(i)
    for c in g['nodes'][i].get('children', []): walk(c)
for r in g['scenes'][0]['nodes']: walk(r)
drop = 0
for i, n in enumerate(g['nodes']):
    if 'mesh' not in n: continue
    if is_junk(n.get('name', '')) or art_only(n['mesh']) or i not in reach:
        del n['mesh']; drop += 1

out = DST + 'p40b.gltf'
json.dump(g, open(out, 'w'), separators=(',', ':'))
print(f'deployed {out}: {len(g["nodes"])} nodes, stripped {drop} hidden meshes')

if blend:
    subprocess.run(['blender', '-b', blend, '--python',
        os.path.join(os.path.dirname(__file__), 'inject_creases.py'), '--', out])

# ---- merge static meshes by material ----------------------------
# ~950 meshes = ~950 pipelines = CPU-bound frames. static parts
# sharing (material, attribute set) collapse into one primitive,
# baked into world space; animated subtrees stay separate nodes.
import numpy as np

def _local(n):
    m = np.eye(4)
    if 'matrix' in n: return np.array(n['matrix']).reshape(4, 4).T
    if 'rotation' in n:
        x, y, z, w = n['rotation']
        m[:3, :3] = np.array([
            [1-2*(y*y+z*z), 2*(x*y-w*z), 2*(x*z+w*y)],
            [2*(x*y+w*z), 1-2*(x*x+z*z), 2*(y*z-w*x)],
            [2*(x*z-w*y), 2*(y*z+w*x), 1-2*(x*x+y*y)]])
    if 'scale' in n: m[:3, :3] *= np.array(n['scale'])
    if 'translation' in n: m[:3, 3] = n['translation']
    return m

bin_data = bytearray(open(DST + 'p40b.bin', 'rb').read())
world = [None] * len(g['nodes'])
def _walk(i, p):
    world[i] = p @ _local(g['nodes'][i])
    for c in g['nodes'][i].get('children', []): _walk(c, world[i])
for r in g['scenes'][0]['nodes']: _walk(r, np.eye(4))

def _lc(nm): return (nm or '').lower()
def _animated_root(nm):
    n = _lc(nm)
    if 'axis.' in n: return False
    return ('.hub' in n or 'elevator axis' in n or 'rudder axis' in n
            or 'aileron axis' in n or '.l.gear' in n or '.r.gear' in n
            or 'gear.tail' in n)
anim = set()
def _mark(i):
    anim.add(i)
    for c in g['nodes'][i].get('children', []): _mark(c)
for i, n in enumerate(g['nodes']):
    if _animated_root(n.get('name', '')): _mark(i)

CTYPE = {5126: ('<f4', 4), 5125: ('<u4', 4), 5123: ('<u2', 2), 5121: ('<u1', 1)}
NCOMP = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4}
def _read(ai):
    a = g['accessors'][ai]
    bv = g['bufferViews'][a['bufferView']]
    dt, csz = CTYPE[a['componentType']]
    nc = NCOMP[a['type']]
    off = bv.get('byteOffset', 0) + a.get('byteOffset', 0)
    stride = bv.get('byteStride', 0) or csz * nc
    out = np.zeros((a['count'], nc), dtype=dt)
    for k in range(a['count']):
        out[k] = np.frombuffer(bin_data, dt, nc, off + k * stride)
    return out

buckets = {}
for i, n in enumerate(g['nodes']):
    if 'mesh' not in n or i in anim or world[i] is None: continue
    ok = True
    for p in g['meshes'][n['mesh']]['primitives']:
        for ai in p['attributes'].values():
            if g['accessors'][ai]['componentType'] != 5126: ok = False
    if not ok: continue
    for p in g['meshes'][n['mesh']]['primitives']:
        ind = _read(p['indices']).reshape(-1)
        pairable = len(ind) % 6 == 0
        if pairable:
            for t in range(0, len(ind), 6):
                a3, b3 = set(ind[t:t+3]), set(ind[t+3:t+6])
                if len(a3 & b3) != 2:
                    pairable = False; break
        key = (p.get('material', 0), tuple(sorted(p['attributes'].keys())), pairable)
        buckets.setdefault(key, []).append((i, p))
    n['_merged'] = True

def _append(arr):
    a = np.ascontiguousarray(arr)
    off = len(bin_data)
    bin_data.extend(a.tobytes())
    g['bufferViews'].append({'buffer': 0, 'byteOffset': off, 'byteLength': a.nbytes})
    return len(g['bufferViews']) - 1

merged_prims = 0
new_meshes = []
for (mat, attrs, pairable), items in buckets.items():
    data = {k: [] for k in attrs}
    idx = []
    base = 0
    for i, p in items:
        M = world[i]
        R = M[:3, :3]
        Rn = np.linalg.inv(R).T
        cnt = None
        for k in attrs:
            v = _read(p['attributes'][k])
            cnt = len(v)
            if k == 'POSITION':
                v = v @ R.T + M[:3, 3]
            elif k == 'NORMAL':
                v = v @ Rn.T
                v /= np.maximum(np.linalg.norm(v, axis=1, keepdims=True), 1e-9)
            elif k == 'TANGENT':
                t3 = v[:, :3] @ R.T
                t3 /= np.maximum(np.linalg.norm(t3, axis=1, keepdims=True), 1e-9)
                v = np.concatenate([t3, v[:, 3:4]], axis=1)
            data[k].append(v.astype('<f4'))
        ind = _read(p['indices']).reshape(-1).astype('<u4')
        idx.append(ind + base)
        base += cnt
    prim = {'attributes': {}, 'mode': 4, 'material': mat}
    for k in attrs:
        allv = np.concatenate(data[k])
        bvi = _append(allv)
        acc = {'bufferView': bvi, 'componentType': 5126, 'count': len(allv),
               'type': {1: 'SCALAR', 2: 'VEC2', 3: 'VEC3', 4: 'VEC4'}[allv.shape[1]]}
        if k == 'POSITION':
            acc['min'] = [float(x) for x in allv.min(0)]
            acc['max'] = [float(x) for x in allv.max(0)]
        g['accessors'].append(acc)
        prim['attributes'][k] = len(g['accessors']) - 1
    alli = np.concatenate(idx)
    bvi = _append(alli)
    g['accessors'].append({'bufferView': bvi, 'componentType': 5125,
                           'count': len(alli), 'type': 'SCALAR'})
    prim['indices'] = len(g['accessors']) - 1
    new_meshes.append({'name': f'merged.{merged_prims}', 'primitives': [prim]})
    merged_prims += 1

for n in g['nodes']:
    if n.pop('_merged', False): del n['mesh']
for m in new_meshes:
    g['meshes'].append(m)
    g['nodes'].append({'name': m['name'], 'mesh': len(g['meshes']) - 1})
    ni = len(g['nodes']) - 1
    g['scenes'][0]['nodes'].append(ni)

g['buffers'][0]['byteLength'] = len(bin_data)
open(DST + 'p40b.bin', 'wb').write(bin_data)
json.dump(g, open(out, 'w'), separators=(',', ':'))
print(f'merged: {merged_prims} buckets from static parts; bin {len(bin_data)//1024}k')

# ---- synthesized firewall -------------------------------------
# the artist never modeled the bulkhead (the cowl hides it); the
# real P-40 has a steel firewall ahead of the pedals. one chromate
# plate closes the cockpit's forward view.
fw_mat = next((i for i, m in enumerate(g['materials'])
               if 'skin.inner' in m['name'].lower()), 0)
fx0, fx1 = -0.90, 0.90
fy0, fy1 = -0.70, 1.05
fz = 4.70
pos = np.array([[fx0, fy0, fz], [fx1, fy0, fz], [fx1, fy1, fz], [fx0, fy1, fz]], '<f4')
nrm = np.array([[0, 0, 1]] * 4, '<f4')
uvq = np.array([[0.1, 0.1]] * 4, '<f4')
tanq = np.array([[1, 0, 0, 1]] * 4, '<f4')
idxq = np.array([0, 2, 1, 0, 3, 2], '<u4')
prim = {'attributes': {}, 'mode': 4, 'material': fw_mat}
for key, arr in (('POSITION', pos), ('NORMAL', nrm), ('TEXCOORD_0', uvq), ('TANGENT', tanq)):
    bvi = _append(arr)
    acc = {'bufferView': bvi, 'componentType': 5126, 'count': len(arr),
           'type': {2: 'VEC2', 3: 'VEC3', 4: 'VEC4'}[arr.shape[1]]}
    if key == 'POSITION':
        acc['min'] = [float(x) for x in arr.min(0)]
        acc['max'] = [float(x) for x in arr.max(0)]
    g['accessors'].append(acc)
    prim['attributes'][key] = len(g['accessors']) - 1
bvi = _append(idxq)
g['accessors'].append({'bufferView': bvi, 'componentType': 5125, 'count': 6, 'type': 'SCALAR'})
prim['indices'] = len(g['accessors']) - 1
g['meshes'].append({'name': 'firewall', 'primitives': [prim]})
g['nodes'].append({'name': 'firewall', 'mesh': len(g['meshes']) - 1})
g['scenes'][0]['nodes'].append(len(g['nodes']) - 1)
g['buffers'][0]['byteLength'] = len(bin_data)
open(DST + 'p40b.bin', 'wb').write(bin_data)
json.dump(g, open(out, 'w'), separators=(',', ':'))
print('firewall added')
