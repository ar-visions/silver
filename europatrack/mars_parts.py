"""Build the two Mars parts scenes in Blender. Dimensions in metres."""

import bpy
import bmesh
import sys
import time
from math import sin, cos, pi, radians
from mathutils import Vector, Matrix
from pathlib import Path

started = time.monotonic()
args = sys.argv[sys.argv.index('--') + 1:]
target = Path(args[0]).resolve()
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.context.preferences.filepaths.save_version = 0
bpy.context.preferences.edit.use_global_undo = False
paints = {}


def coat(key, color, metal=0., rough=.35, emission=0., transmission=0.):
    mat = bpy.data.materials.new(key)
    mat.use_nodes = True
    p = mat.node_tree.nodes.get('Principled BSDF').inputs
    p['Base Color'].default_value = (*color, 1)
    p['Metallic'].default_value = metal
    p['Roughness'].default_value = rough
    p['Coat Weight'].default_value = .19
    p['Coat Roughness'].default_value = .27
    p['Emission Color'].default_value = (*color, 1)
    p['Emission Strength'].default_value = emission
    p['Transmission Weight'].default_value = transmission
    if not emission and not transmission and metal > .2:
        nodes = mat.node_tree.nodes
        link = mat.node_tree.links.new
        noise = nodes.new('ShaderNodeTexNoise')
        noise.location = (-720, 270)
        noise.inputs['Scale'].default_value = 18
        noise.inputs['Detail'].default_value = 5
        coords = nodes.new('ShaderNodeTexCoord')
        coords.location = (-945, 270)
        link(coords.outputs['Object'], noise.inputs['Vector'])
        level = nodes.new('ShaderNodeValToRGB')
        level.location = (-439, 314)
        lo, hi = level.color_ramp.elements
        lo.position, hi.position = .26, .76
        lo.color = (*(v*.86 for v in color), 1)
        hi.color = (*(v*1.035 for v in color), 1)
        link(noise.outputs['Fac'], level.inputs['Fac'])
        link(level.outputs['Color'], p['Base Color'])
        roughness = nodes.new('ShaderNodeMath')
        roughness.operation = 'MULTIPLY_ADD'
        roughness.location = (-306, 30)
        roughness.inputs[1].default_value = .21
        roughness.inputs[2].default_value = rough-.075
        link(noise.outputs['Fac'], roughness.inputs[0])
        link(roughness.outputs[0],p['Roughness'])
    mat.diffuse_color = (*color, .38 if transmission else 1)
    mat['slot'] = len(paints)
    paints[key] = mat
    return mat


bone = coat('Porcelain', (.85, .70, .565), .29, .29)
red = coat('Red oxide', (.58, .051, .006), .42, .26)
coal = coat('Basalt', (.039, .034, .039), .49, .32)
iron = coat('Titanium', (.186, .163, .152), .84, .29)
seal = coat('Graphite seal', (.009, .007, .009), .13, .48)
coil = coat('Anodised copper', (.92, .134, .008), .58, .21)
bolt = coat('Bronze', (.36, .103, .025), .84, .24)
white = coat('Cold white', (.61, .83, 1.), .09, .18, 4.)
stop = coat('Ruby lens', (.428, .001, .0003), .31, .28, .42)
arrow = coat('Opal', (1., .75, .64), .1, .18, 6.1)
cyan = coat('Landing blue', (.004, .63, .88), .36, .19, 1.93)
gold = coat('Boost', (1., .57, .014), .15, .21, 4.)
violet = coat('Induction', (.52, .037, 1.), .17, .18, 3.7)
glass = coat('Smoke quartz', (.34, .198, .125), .13, .105, 0, .74)
amber = coat('Amber', (.34, .129, .002), .64, .24, .14)
floor = coat('Porcelain ground', (.575, .608, .699), 0, .68)
ink = coat('Type', (.006, .01, .022))
pieces = []
root = None
cross = Matrix.Identity(4)
scene = bpy.context.scene


def point(u, d, z):
    return cross @ Vector((-d, u, z))


def mesh(label, vertices, faces, mat, bevel, steps=3, link=True):
    data = bpy.data.meshes.new(label)
    data.from_pydata(vertices, [], faces)
    data.materials.append(mat)
    bm = bmesh.new()
    bm.from_mesh(data)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
    bm.to_mesh(data)
    bm.free()
    data.update()
    ob = bpy.data.objects.new(label, data)
    group.objects.link(ob)
    if link:
        ob.parent = root
    if bevel:
        edge = ob.modifiers.new('Edge radius', 'BEVEL')
        edge.width = bevel
        edge.segments = steps
        edge.limit_method = 'ANGLE'
        edge.angle_limit = radians(19)
        edge.harden_normals = True
        w = ob.modifiers.new('Face normals', 'WEIGHTED_NORMAL')
        w.keep_sharp = True
    return ob


def loft(label, rings, mat, bevel=.025, steps=3, loop=False):
    n = len(rings[0])
    faces = []
    for j in range(len(rings) if loop else len(rings)-1):
        a, b = n*j, n*((j+1) % len(rings))
        for i in range(n):
            k = (i+1) % n
            faces.append((a+i, a+k, b+k, b+i))
    if not loop:
        s = n*(len(rings)-1)
        faces += [tuple(reversed(range(n))), tuple(range(s, s+n))]
    return mesh(label, [p for row in rings for p in row],
                faces, mat, bevel, steps)


def poly(label, mat, near, far, path, bevel=.025, shift=(0, 0)):
    a, b = shift
    front = [point(x, near, z) for x, z in path]
    rear = [point(x+a, far, z+b) for x, z in path]
    return loft(label, [front, rear], mat, bevel)


def deck(label, mat, low, high, path, bevel=.017):
    rings = [[point(u, d, h) for u, d in path] for h in (low, high)]
    return loft(label, rings, mat, bevel)


def rect(a, b, z, top, rake=0):
    return [(a, z), (b, z), (b+rake, top), (a+rake, top)]


def box(name, mat, a, b, near, far, z, top, radius=.025, rake=0):
    return poly(name, mat, near, far, rect(a,b,z,top,rake), radius)


def inset(path, amount):
    pts = list(map(Vector, path))
    edges = [(b-a).normalized() for a,b in zip(pts, pts[1:]+pts[:1])]
    signed = sum(a.x*b.y-a.y*b.x for a,b in zip(pts, pts[1:]+pts[:1]))
    norms = [Vector((-v.y, v.x)) * (1 if signed > 0 else -1) for v in edges]
    return [p+(n+norms[i-1])*amount/(1+n.dot(norms[i-1]))
            for i,(n,p) in enumerate(zip(norms,pts))]


def rounded(path, amount, samples=4):
    out = []
    for i, p in enumerate(path):
        b = Vector(p)
        a = b.lerp(Vector(path[i-1]), min(.46,amount/(b-Vector(path[i-1])).length))
        q = Vector(path[(i+1)%len(path)])
        c = b.lerp(q, min(.46,amount/(b-q).length))
        for j in range(samples + 1):
            t = j/samples
            out.append(a.lerp(b,t).lerp(b.lerp(c,t),t))
    return out


def bezel(label, mat, path, bands, bevel=.012):
    rows = [[point(u, depth, z) for u,z in inset(path, gap)]
            for depth,gap in bands]
    return loft(label, rows, mat, bevel, 2, True)


def frame(label, mat, outer, inner, front, back, bevel=.025):
    rings = [[point(u,y,z) for u,z in line]
             for line,y in [(outer, front),(inner, front),
                            (inner, back),(outer,back)]]
    return loft(label, rings, mat, bevel, 3, True)


def cut(part, tool):
    op = part.modifiers.new('Machining', 'BOOLEAN')
    op.operation = 'DIFFERENCE'
    op.solver = 'EXACT'
    op.object = tool
    while part.modifiers[0] != op:
        part.modifiers.move(len(part.modifiers)-1,0)
    others = list(part.modifiers)[1:]
    for m in others:
        m.show_viewport = False
    deps = bpy.context.evaluated_depsgraph_get()
    result = bpy.data.meshes.new_from_object(part.evaluated_get(deps))
    if not result.polygons:
        raise ValueError(part.name)
    old, cutter = part.data, tool.data
    part.modifiers.remove(op)
    part.data = result
    for m in others:
        m.show_viewport = True
    bpy.data.objects.remove(tool, do_unlink=True)
    bpy.data.meshes.remove(cutter)
    bpy.data.meshes.remove(old)
    return part


def turn(name, mat, u, d, z, profile, n=16, axis='Z', bevel=0):
    rows = []
    for offset, radius in profile:
        row = []
        for j in range(n):
            a = j*2*pi/n
            x, y = radius*cos(a), radius*sin(a)
            if axis == 'X':
                row.append(point(u+x,d+offset,z+y))
            else:
                row.append(point(u+x,d+y,z+offset))
        rows.append(row)
    return loft(name, rows, mat, bevel, 2)


def screw(u, d, z, r=.052, axis='X'):
    out = -1 if axis == 'X' else 1
    turn('Recess ring', seal, u,d,z, [(-out*.02,1.17*r),
         (out*.007,1.17*r),(out*.015,r)], 12,axis)
    rings = []
    for radius,height in ((.89,.012),(.89,.023),(.75,.026),
                          (.42,.026),(.35,.022),(.35,.009)):
        row = []
        for i in range(12):
            a = i*pi/6
            p = r*radius
            if radius < .5 and i%2:
                p *= cos(pi/6)
            x,y = p*cos(a),p*sin(a)
            if axis=='X':
                row.append(point(u+x,d-height,z+y))
            else:
                row.append(point(u+x,d+y,z+height))
        rings.append(row)
    loft('Socket head',rings,bolt,0,loop=True)


def lamp(u, z, length, height, d, mat=white, rake=.1):
    outline = rect(u-length/2, u+length/2, z-height/2,z+height/2,rake)
    bezel('Lamp surround', iron, outline,
          [(d+.042,0),(d-.05,0),(d-.079,.032),
           (d-.079,.067),(d-.053,.085),(d+.042,.085)], .006)
    poly('Lamp seal',seal,d-.031,d+.019,inset(outline,.067),.005)
    poly('Glass strip',mat,d-.056,d-.028,inset(outline,.108),.009)


def shoe(a,b,d=-.15,back=1.63):
    p = [(a,d+.12),(a+.12,d),(b-.12,d),(b,d+.12),
         (b,back-.14),(b-.14,back),(a+.13,back),(a,back-.13)]
    deck('Foot', coal,0,.245,p,.035)
    deck('Orange isolator',red,.097,.16,inset(p,-.012),.009)
    for u in (a+.17,b-.17):
        screw(u,d+.21,.245,.053,'Z')


def shock(u,d,z,h,r=.292):
    turn('Damper shaft',iron,u,d,z,[(0,.31*r),(h,.31*r)],20)
    for t in (0,h-.141):
        turn('Ferrule',iron,u,d,z+t,[(0,r),(.14,r)],16,bevel=.021)
    pitch = (h-.248)/4
    wire = min(.426*pitch,.325*r)
    radius = r-wire
    rings = []
    for i in range(97):
        a = i*pi/12
        row = []
        for j in range(10):
            t = j*pi/5
            distance = radius+wire*cos(t)
            height = z+.124+i*pitch/24+wire*sin(t)
            row.append(point(u+distance*cos(a),d+distance*sin(a),height))
        rings.append(row)
    spring = loft('Compression spring',rings,coil,0)
    for f in spring.data.polygons:
        f.use_smooth = len(f.vertices)==4


def slash(u, z, w, h, d, count=3):
    for i in range(count):
        x = u+i*w*1.64
        box('Enamel bar',bone,x,x+w,d-.026,d+.006,z,z+h,.008,h*.69)


def chevron(u,z, size, direction, depth, mat=arrow):
    line = [(0,0),(-.83,-1),(-.18,-1),(.69,0),(-.18,1),(-.83,1)]
    def face(k):
        return [(u+x*direction*size*k,z+y*size*k) for x,y in line]
    poly('Reflector', stop, depth-.058,depth+.026,face(1.09),.022)
    poly('Opal lens',mat,depth-.093,depth-.036,face(1),.019)


def number(u,z,w,d):
    outer = [(0,.14),(.085,0),(.52,0),(.61,.09),(.61,.91),
             (.53,1),(.085,1),(0,.91)]
    def glyph(p):
        return [(u+w*(x+.26*y),z+w*y) for x,y in p]
    inner = [(.176,.222),(.215,.18),(.395,.18),(.436,.222),
             (.436,.78),(.395,.82),(.215,.82),(.176,.78)]
    frame('Sector zero',seal,glyph(outer),glyph(inner),
          d-.022,d+.003,.007)
    seven = [(.72,1),(1.28,1),(1.28,.86),(.95,0),
             (.72,0),(1.04,.82),(.72,.82)]
    poly('Sector seven',seal,d-.022,d+.003,glyph(seven),.006)


def start(code, name):
    global root, group, cross
    cross = Matrix.Identity(4)
    group = bpy.data.collections.new(code+'   '+name)
    scene.collection.children.link(group)
    root = bpy.data.objects.new(code+' | '+name,None)
    root.empty_display_size = .18
    group.objects.link(root)
    root['part'] = code
    root['title'] = name
    pieces.append(root)


def prow(last=6.1):
    shoe(.045,2.19)
    box('Shock tray',coal,.61,last,.09,1.42,.212,.475,.04)
    box('Rear spine',coal,.96,last,.99,1.38,.445,2.75,.056,.83)
    for x in (2.898,3.574,4.251):
        shock(x,.396,.452,1.24,.302)
    poly('Headlamp tub', coal,.09,1.26,
         [(.38,.813),(1.23,.57),(2.31,1.71),(3.53,2.6),
          (.74,2.6),(.33,1.41)],.058, (.13,0))
    poly('Lower return',bone,.05,1.5,[(.3,.24),(1.72,.24),
         (1.77,.64),(.76,.996),(.51,.933)],.042)
    poly('Recessed mask',seal,.018,.104,
         [(.555,1.32),(2.511,1.32),(3.48,2.55),(.94,2.55)],.036)
    lamp(2.069,2.174,1.99,.443,.019,white,.24)
    lamp(1.794,1.666,1.881,.445,.019,white,.24)
    jaw = [(1.275,.241),(1.931,.241),(2.415,1.24),(2.608,1.38),
           (3.15,1.48),(4.64,1.49),(5.42,2.069),(3.57,2.28),
           (2.55,1.644),(2.227,1.488)]
    poly('Curved shock arch',bone,-.126,.33,jaw,.049, (.035,.015))
    screw(1.82,-.126,.505,.073)
    hood = [(.635,2.387),(.712,2.57),(1.46,3.356),(2.045,3.654),
            (3.37,3.788),(4.88,3.56),(3.62,2.649)]
    brow = poly('Brow',bone,-.132,1.44,hood,.042,(.36,-.085))
    cheek = [(2.758,1.551),(4.224,3.134),(4.84,3.68),
             (6.19,3.72),(6.83,3.61),(7.944,3.139),
             (6.34,1.613),(4.982,1.549)]
    poly('Number plate',bone,-.178,.626,cheek,.067,(.12,-.055))
    poly('Shoulder facet',bone,-.273,-.164,
         [(3.258,1.712),(4.393,3.08),(4.917,3.572),(6.091,3.582),
          (6.512,3.527),(7.705,3.122),(6.253,1.69)],.047,(.051,-.012))
    poly('Crown insert',coal,.046,1.339,[(2.12,3.56),(2.73,3.826),
         (4.36,3.902),(6.77,3.902),(7.34,3.509),(6,3.21)],.041)
    poly('Skid insert',iron,-.173,.106,[(.556,.265),(1.061,.264),
         (1.162,.522),(.654,.788)],.039)
    box('Access hatch',iron,2.99,5.778,.219,1.173,3.882,3.927,.017)
    box('Ridge lock',seal,3.197,4.849,.415,.981,3.918,3.961,.017)
    for u in (3.387,4.604,5.411):
        screw(u,.77,3.967 if u<5 else 3.93,.076,'Z')
    for i in range(3):
        u = 2.283+.27*i
        cut(brow,box('Tool',seal,u,u+.137,-.246,.097,
                     3.265,3.478,0,.169))
        box('Vent back',seal,u-.019,u+.164,.051,.125,
            3.249,3.49,.007,.169)
    screw(4.31,-.275,2.064)
    screw(6.72,-.275,3.149)


def strata():
    start('A','Strata wall')
    shoe(10.12,11.96)
    box('Bump stop',coal,5.12,11.836,.32,1.41,.24,3.31,.061)
    prow()
    number(4.389,1.96,1.335,-.275)
    poly('Undershield',iron,.007,1.37,[(5.249,.239),(8.996,.239),
         (9.505,.497),(8.274,.915),(6.045,.903)],.029)
    poly('Heel',coal,-.007,1.436,[(8.566,.721),(9.271,.242),
         (11.743,.242),(11.859,1.523),(9.386,1.37)],.043)
    lamp(10.651,.617,1.647,.406,-.008,rake=.229)
    poly('Undercut',bone,-.074,1.44,
         [(4.071,.333),(4.46,.26),(5.347,.322),(6.69,1.232),
          (7.137,1.572),(5.327,1.537)],.037,(.192,.017))
    poly('Side return',bone,-.084,1.447,
         [(5.464,.414),(8.831,.718),(9.684,1.371),
          (11.83,1.384),(11.88,2.012),(8.15,2.032),(5.85,1.482)],.036)
    poly('Shoulder',red,-.135,1.38,[(5.913,1.404),
         (8.17,1.957),(11.883,1.937),(11.89,3.191),
         (7.882,3.229)],.042,(.037,-.02))
    poly('White ridge',bone,-.171,1.488,
         [(6.24,3.085),(11.892,3.085),(12,3.251),
          (11.576,3.765),(7.261,3.83),(6.592,3.735)],.038)
    box('Crown',coal,7.274,11.291,.018,1.41,3.682,3.949,.049,.197)
    slash(8.66,2.149,.268,.717,-.135)
    box('Sill plate',iron,6.73,8.662,-.11,.16,.731,.938,.018,.31)
    for u in (7.123,8.47):
        screw(u,-.112,.834)
    for x in (7.667,8.969,10.683):
        screw(x,.653,3.95,.078,'Z')
    for u,d,z in [(10.132,-.171,3.281),(11.617,-.171,3.224),
                  (11.564,-.084,1.632),(7.319,-.084,1.505)]:
        screw(u,d,z)


def arch_frame(a,b,base,top,depth=1.34):
    width = b-a
    slope = 1.967
    outer = rect(a,b-slope,base,top,slope)
    inset_run = min(.428,width*.094)
    hole = rounded([(a+inset_run+.23,base+.314),
                    (b-slope-.32,base+.314),
                    (b-.731,top-.49),
                    (a+slope+.141,top-.49)],.68,6)
    outline = rounded(outer,.204,6)
    frame('Bridge casting',bone,outline,hole,.074,depth,.012)
    bezel('Aperture lining',red,hole,
          [(.161,-.038),(.166,.061),(.415,.221),
           (1.199,.221),(1.283,.107),(1.28,-.038)],.028)
    for x in (a+.549,b-2.23):
        screw(x,.074,base+.194,.068)


def guard():
    start('B','Arch rail')
    for a,b in [(.018,1.66),(5.06,6.88),(9.014,10.666)]:
        shoe(a,b)
    box('Lower chord',coal,.21,10.387,.224,1.26,.221,.434,.051)
    arch_frame(.192,6.834,.25,3.502)
    arch_frame(5.265,11.938,.25,3.502)
    poly('Rail nose',coal,.155,1.269,[(.645,1.289),(1.468,2.991),
         (1.967,3.523),(2.716,3.523),(2.018,2.962)],.039)
    for j in (2.384,7.209):
        box('Light crown',coal,j,j+4.033,.068,1.398,3.337,3.816,.037,.264)
        box('Top clamp',bone,j+3.944,j+4.47,-.057,1.52,3.316,3.844,.052,.26)
        for x in (j+.832,j+2.945):
            lamp(x,3.583,1.133,.357,.063,rake=.188)
        screw(j+4.25,.4,3.846,.076,'Z')


def runway():
    start('C','Landing curb')
    for j in range(3):
        x = j*3.76
        shoe(x+.04,x+1.72)
        poly('Low rail',coal,.156,1.417,
             [(x+.514,.237),(x+4.36,.237),(x+4.415,1.872),
              (x+1.896,1.872),(x+.592,.631)],.069)
        lamp(x+2.555,1.076,2.991,.845,.121,cyan,.43)
        poly('Skid collar',bone,-.053,1.529,[(x+.085,.303),
             (x+.371,.223),(x+1.977,1.513),(x+2.419,1.739),
             (x+2.527,1.95),(x+1.397,1.95)],.044)
        screw(x+1.606,-.053,1.613)
    poly('Outer end',bone,-.04,1.573,[(11.49,.24),(11.924,.34),
         (12,1.28),(11.84,1.744),(11.632,1.894),(11.34,1.894)],.058)
    shoe(10.614,11.98)
    lamp(1.297,.567,1.073,.359,.079,rake=.21)


def marker():
    start('D','Turn marker')
    shoe(.074,3.88)
    shoe(9.768,11.453)
    box('Track foot',coal,.396,10.482,.168,1.482,.212,.644,.046)
    panel = [(1.608,.522),(10.338,.522),(11.942,3.99),
             (4.18,3.789),(2.58,2.65)]
    poly('Sign body',coal,.176,1.354,panel,.08)
    bezel('Armoured frame',iron,panel,
          [(.11,.045),(.025,.18),(.127,.339),(.23,.339),(.23,.03)])
    poly('Dark red panel',stop,.136,.19,inset(panel,.341),.026)
    for u in (5.3,7.279,9.258):
        chevron(u,2.16,1.131,1,.12)
    poly('Shoe cover',bone,-.182,1.553,
         [(.163,.252),(.35,.748),(1.537,.786),(3.935,.735),
          (5.337,.455),(4.791,.179),(2,.186)],.049)
    poly('Raked cowl',coal,-.026,1.341,
         [(.22,.222),(1.766,.222),(1.781,.489),(2.727,2.54),
          (4.221,3.661),(4.487,3.935),(2.094,3.933),
          (.374,1.517)],.052)
    poly('Swept rail',bone,-.141,1.475,
         [(.203,.69),(.357,1.793),(1.867,3.856),(2.27,4.019),
          (10.936,4.237),(11.653,4.14),(11.941,3.875),
          (4.245,3.664),(2.3,3.671),(2.052,3.556),
          (.615,1.531),(.392,.654)],.042)
    lamp(2.712,3.277,1.05,.389,-.055,rake=.297)
    lamp(9.925,.452,1.233,.339,.14,rake=.179)
    poly('Heel inlay',iron,-.221,-.162,
         [(2.269,.253),(2.84,.6),(4.39,.563),(4.923,.392)],.022)
    poly('Locking shoe',coal,.182,1.264,
         [(7.746,4.078),(10.42,4.145),(10.098,4.343),
          (8.104,4.293)],.023)
    for u,d,z in [(1.52,-.185,.608),(4.381,-.224,.417),
                  (5.15,-.14,3.86),(11.217,-.14,4.015)]:
        screw(u,d,z,.063)


def cave():
    start('E','Cave wall')
    shoe(.012,1.584)
    shoe(10.56,11.98)
    poly('Plinth',coal,-.026,1.545,[(.087,.199),(.31,.704),
         (11.621,.704),(11.961,.24),(11.817,.154),(.224,.139)],.053)
    for u in (2.948,9.467):
        lamp(u,.444,1.795,.416,-.025,rake=.24)
    shell = [(.31,.617),(11.636,.617),(11.925,3.964),
             (3.42,3.964),(2.213,3.624),(.698,1.803)]
    poly('Display back',coal,.129,1.39,shell,.077)
    bezel('Screen seal',seal,shell,
          [(.171,0),(.031,.043),(.041,.20),(.192,.222)],.021)
    poly('Diffuser plate',stop,.075,.17,inset(shell,.228),.044)
    for x in (3.469,6.486,9.417):
        chevron(x,2.262,1.174,-1,.058)
    for x in (4.957,7.919,10.928):
        poly('Optical partition',seal,.018,.118,
             [(x+.62,1.012),(x-.423,2.257),(x+.82,3.557),
              (x+.747,3.557),(x-.494,2.257),(x+.55,1.012)],.006)
    poly('Leading edge',red,-.048,1.177,
         [(.487,.679),(1.053,.659),(2.742,3.421),(1.884,3.11)],.061)
    poly('Top brow',bone,-.162,1.511,
         [(.311,1.56),(.674,2.679),(1.398,3.686),(1.932,4.053),
          (2.566,4.196),(9.253,4.196),(8.097,3.821),(3.312,3.738),
          (2.712,3.674),(2.203,3.459),(.54,1.587)],.062)
    box('Cap inlay',coal,6.318,10.817,.016,1.476,4.152,4.309,.034,.35)
    cover = poly('Louvred cap',bone,-.213,1.574,
         [(6.34,3.807),(7.60,4.073),(8.641,4.35),
          (11.29,4.35),(11.997,3.939),(11.925,3.685),(8.38,3.693)],.038)
    for i in range(3):
        a = 9.231+.421*i
        cut(cover,box('Tool',seal,a,a+.229,-.392,1.759,
                      3.793,4.252,0,.389))
    box('Vent well',seal,9.102,11.04,.114,.228,3.757,4.283,.011,.385)
    poly('Scoop return',bone,-.204,-.113,
         [(.411,2.02),(.894,3.006),(1.521,3.733),(2.003,3.983),
          (5.807,4.06),(5.222,3.878),(2.537,3.798),(1.704,3.413)],.028)
    for a in (2.161,3.477,6.033):
        screw(a,-.206 if a < 5 else -.162,3.948)
    screw(11.425,-.214,3.924,.078)
    for a in (.634,5.66,6.34,11.144):
        screw(a,-.029,.431,.057)


def screen():
    start('F','Dust screen')
    shoe(.057,2.499)
    shoe(10.237,11.98)
    box('Sill',iron,.516,11.822,.087,1.311,.193,.736,.047)
    box('Seal',seal,1.3,11.562,.349,.724,.661,.842,.029)
    poly('Smoked glass',glass,.415,.564,
         [(1.11,.777),(10.677,.777),(11.452,3.765),(1.96,3.765)],.032)
    box('Screen header',coal,1.924,11.42,.313,.737,3.71,3.871,.04)
    for a in (.315,10.14):
        poly('Wind brace',coal,.163,1.489,
             [(a,.255),(a+.87,.239),(a+1.819,3.46),
              (a+1.524,3.951),(a+.915,3.925)],.053)
        poly('Ceramic brace',bone,-.148,.298,
             [(a,.22),(a+.507,.22),(a+1.5,3.43),(a+1.443,3.957),
              (a+1.063,4.041),(a+.84,3.935)],.051)
        screw(a+.338,-.149,.534)
        screw(a+1.163,-.149,3.801)
    poly('Service badge',red,-.118,.44,[(.922,.258),(1.259,1.371),
         (2.889,1.37),(3.535,.88),(2.972,.25)],.041)
    slash(1.42,.576,.202,.521,-.119)
    screw(2.919,-.118,.79)
    box('Skid',bone,2.961,6.26,-.067,.128,.207,.809,.032,.613)
    vents = box('Drain',red,6.086,9.927,-.071,.232,.242,.819,.024,.536)
    for i in range(5):
        a = 6.719+.648*i
        cut(vents,box('Tool',seal,a,a+.41,-.2,.34,.352,.716,0,.29))
    for x in (1.287,11.144):
        box('Crown jaw',iron,x,x+.323,-.202,.563,3.766,4.036,.044,.023)
        screw(x+.177,-.206,3.864,.07)
    box('Drain baffle',seal,6.50,10.021,.076,.125,.276,.762,.01)


def rumble():
    start('G','Rumble strip')
    box('Underside',seal,.02,11.98,.084,1.986,.032,.259,.018)
    for i in range(6):
        a = .0715+2*i
        width = 1.857
        color = red if i%2 else bone
        outline = [(-.323,.049),(-.286,.162),(.573,.848),
                   (.649,.876),(1.67,.876),(1.74,.84),
                   (2.032,.322),(2.06,.078)]
        pad = loft('Rumble casting',[[point(u,d,z) for d,z in outline]
                   for u in (a,a+width)],color,.008)
        slant = .276
        for j in range(5):
            u = a+.177+.34*j-slant*.5
            hole = rect(u,u+.131,.659,1.642,slant)
            cut(pad,deck('Tool',seal,.68,.968,rounded(hole,.039,2),0))
        for shift in (.012,.091):
            x = (a+width+shift) % 12
            loft('Bellows',[[point(t,d+.02,z-.039) for d,z in outline]
                 for t in (x,x+.041)],coal,.008,2)
        for end in (.082,1.775):
            screw(a+end,1.15,.876,.043,'Z')
    for part in root.children:
        for v in part.data.vertices:
            v.co.z = .035+.7*(v.co.z-.035)


def transition():
    start('H','Rail transition')
    shoe(9.021,10.629)
    prow(5.83)
    number(4.11,2.177,1.108,-.275)
    poly('Joiner',red,-.061,1.316,[(5.572,1.439),(7.381,1.479),
         (8.66,3.574),(7.357,3.524)],.041)
    poly('Shoe return',bone,-.13,1.432,[(4.132,.301),(5.44,1.49),
         (7.39,1.49),(6.328,.258)],.034)
    box('Bottom strap',iron,4.656,6.308,-.175,1.081,.187,.543,.031,.356)
    poly('Relay',red,-.314,-.046,[(5.05,1.534),(6.232,2.53),
         (7.73,2.53),(7.181,1.534)],.035)
    slash(5.913,1.723,.197,.586,-.315)
    box('Arch foot',iron,6.27,9.877,.296,1.152,.113,.386,.051)
    arch_frame(5.962,11.917,.243,3.502)
    box('Top rail',coal,6.529,11.4,.11,1.357,3.395,3.811,.043,.277)
    box('Insulator',bone,6.789,7.547,.004,1.443,3.361,3.858,.047,.29)
    lamp(8.521,3.584,1.229,.355,.089,rake=.23)
    lamp(10.535,3.584,1.003,.355,.089,rake=.23)


def divider():
    global cross
    start('I','Fork divider')
    for hand in (-1,1):
        cross = Matrix.Translation((0,6,0)) @ Matrix.Rotation(
            radians(35*hand),4,'Z') @ Matrix.Diagonal((1,hand,1,1))
        shoe(3.542,6.195)
        box('Crash bar',coal,.661,6.141,.062,1.318,.212,.799,.055)
        poly('Wing box',coal,.089,1.361,[(.635,.771),(6.074,.741),
             (6.222,3.528),(.313,3.618)],.051)
        poly('Corner lens',stop,.008,.106,[(1.24,1.012),
             (5.82,1.012),(5.91,3.328),(.623,3.297)],.038)
        for x in (2.583,4.219):
            chevron(x,2.196,.912,1,.013)
        lamp(3.693,.493,2.197,.406,.06,rake=.243)
        poly('Tip casting',bone,-.168,1.48,[(.04,3.128),
             (.66,3.096),(1.375,3.343),(5.991,3.351),
             (6.263,3.537),(6.098,3.829),(1.282,3.826),
             (.738,3.692),(.026,3.614)],.069)
        poly('Damper guide',bone,-.199,.51,[(.582,.385),(1.481,.659),
             (1.315,1.558),(.747,3.329),(.226,3.446)],.059)
        screw(5.881,-.171,3.602,.08)
    cross = Matrix.Identity(4)
    shoe(5.143,6.857,-.639,1.181)
    poly('Bridge saddle',bone,-.85,.947,
         [(5.27,3.16),(5.68,2.92),(6.32,2.92),(6.73,3.16),
          (6.974,3.516),(5.026,3.516)],.086)
    box('Top yoke',coal,5.422,6.578,-.64,1.223,3.447,3.665,.061)
    shock(6,-.178,.663,2.262,.56)
    for z in (.236,2.793):
        turn('Shock seat',bone,6,-.179,z,[(0,.669),(.517,.669)],24,bevel=.091)
        turn('Seat rim',iron,6,-.179,z+.183,[(0,.696),(.071,.696)],24,bevel=.01)


def open_edge():
    start('S', 'Open edge')
    # The local origin sits at the driveable edge.
    section = [(-.85, .048), (-.73, .175), (.105, .175),
               (.255, .025), (.255, -.284), (.143, -.421),
               (.143, -2.278), (.036, -2.506), (-.477, -2.84),
               (-1.142, -2.84), (-1.142, -1.71), (-.62, -1.13),
               (-.62, -.21), (-.85, -.21)]
    loft('Edge sill', [[point(u, d, z) for d, z in section]
                       for u in (0, 12)], coal, 0)
    box('Outside bead', iron, 0, 12, .102, .274, -.271, .04, .017)
    box('Lower flange', iron, 0, 12, -.63, .095, -2.64, -2.43, .036)
    for a in (0, 4, 8):
        b = a + 4
        box('Edge binding', iron, a+.008, b-.008,
            -.805, -.594, .071, .189, .018)
        box('Steel coping', bone, a+.008, b-.008,
            -.532, .103, .132, .21, .025)
        for u in (a+.117, b-.117):
            screw(u, -.216, .21, .057, 'Z')
        plate = [(a+.042, -.46), (b-.068, -.46),
                 (b-.438, -1.86), (b-.793, -2.264),
                 (a+.049, -2.264)]
        poly('Edge armour', iron, .126, .209, plate, .019)
        poly('Recessed cheek', coal, .207, .223,
             inset(plate, .154), .007)
        poly('Edge brace', bone, .133, .238,
             [(b-.523, -2.262), (b-.036, -.587),
              (b-.036, -1.484), (b-.238, -2.262)], .012)


def studio(name, builders, elevation):
    global group,scene,root
    if pieces:
        scene = bpy.data.scenes.new(name)
        bpy.context.window.scene = scene
    scene.name = name
    start_index = len(pieces)
    for func in builders:
        func()
        bpy.context.view_layer.update()
        for ob in root.children:
            pivot = sum(map(Vector,ob.bound_box),Vector()) / 8
            ob.data.transform(Matrix.Translation(-pivot))
            ob.location = pivot
    group = bpy.data.collections.new('Photography | '+name)
    scene.collection.children.link(group)
    alpha = radians(28)
    elev = radians(elevation)
    side = Vector((sin(alpha),cos(alpha),0))
    near = Vector((cos(alpha),-sin(alpha),0))
    up = Vector((0,0,1))
    towards = near*cos(elev)+up*sin(elev)
    sky = up*cos(elev)-near*sin(elev)
    base = 1.4 if start_index == 0 else .15
    target_point = up*base
    cam = bpy.data.cameras.new(name)
    cam.type = 'ORTHO'
    cam.ortho_scale = 40.6
    cam.clip_end = 400
    obj = bpy.data.objects.new('Contact sheet',cam)
    rows = (len(builders)+2)//3
    obj.location = target_point+towards*83-sky*((rows-3)*4.45)
    obj.rotation_euler = (-towards).to_track_quat('-Z','Y').to_euler()
    group.objects.link(obj)
    scene.camera = obj
    path = Path('/usr/share/fonts/truetype/noto')
    path /= 'NotoSansDisplay-ExtraCondensedBold.ttf'
    face = None
    if path.is_file():
        face = bpy.data.fonts.load(str(path),check_existing=True)
        if not face.packed_file:
            face.pack()
    for i,part in enumerate(pieces[start_index:]):
        line = 1-i//3
        center = side*((i%3-1)*13.36)-near*(line*8.9/sin(elev))
        middle = -1.71 if start_index else -.76
        if part['part'] == 'I':
            middle = -2.11
        if part['part'] == 'Q':
            middle = -.72
        if part['title'] == 'Open edge':
            center += side*13.36
            part.location = center - Vector((0,6,-2.84))
        else:
            part.location = center - Vector((middle,6,0))
        title = bpy.data.curves.new(part.name,'FONT')
        title.body = part['part']+'    '+part['title'].upper()
        title.align_x = 'CENTER'
        title.align_y = 'CENTER'
        if face:
            title.font = face
        title.size = .84 if face else .52
        title.space_character = 1.1
        title.materials.append(ink)
        label = bpy.data.objects.new('Label '+part['part'],title)
        label.location = center+up*base-sky*3.82+towards*13
        label.rotation_euler = obj.rotation_euler
        label.visible_shadow = False
        group.objects.link(label)
    ground = mesh('Backdrop',[(-160,-160,0),(160,-160,0),
                 (160,160,0),(-160,160,0)],[(0,1,2,3)],floor,0,link=False)
    ground.location.z = -.009
    world = bpy.data.worlds.new('Studio '+name)
    scene.world = world
    world.use_nodes = True
    back = world.node_tree.nodes.get('Background')
    back.inputs[0].default_value = (.63,.68,.82,1)
    back.inputs[1].default_value = .47
    for j in (-1,0,1):
        pos = near*(j*8.9/sin(elev))
        for direction,energy,w,h,color in (
            (near*9-side*6+up*16,3900,27,6,(1,.94,.89)),
            (-near*6+up*12,4300,35,3,(.85,.9,1)),
            (side*19+up*9+near*2,2200,7,13,(1,.82,.65))):
            lampdata = bpy.data.lights.new('Softbox','AREA')
            lampdata.shape = 'RECTANGLE'
            lampdata.energy = energy
            lampdata.size = w
            lampdata.size_y = h
            lampdata.color = color
            key = bpy.data.objects.new('Softbox',lampdata)
            key.location = pos+direction
            key.rotation_euler = (-direction).to_track_quat('-Z','Y').to_euler()
            group.objects.link(key)
    group.hide_select = True
    for thing in group.objects:
        thing.hide_set(True)
    scene.render.engine = 'CYCLES'
    scene.cycles.samples = 24
    scene.cycles.use_denoising = True
    scene.cycles.max_bounces = 5
    scene.render.resolution_x = 2304
    scene.render.resolution_y = 512*rows
    scene.render.resolution_percentage = 100
    scene.view_settings.view_transform = 'AgX'
    scene.view_settings.look = 'AgX - High Contrast'
    scene.view_settings.exposure = -.38
    scene.unit_settings.system = 'METRIC'
    print(name, len(scene.objects),'objects, elapsed',
          round(time.monotonic()-started,3),'seconds',flush=True)


def save():
    bpy.context.window.scene = bpy.data.scenes['01 Barriers']
    for screen_data in bpy.data.screens:
        for area in screen_data.areas:
            if area.type == 'VIEW_3D':
                space = area.spaces.active
                space.overlay.show_overlays = False
                space.shading.color_type = 'MATERIAL'
                space.shading.show_cavity = True
                space.shading.cavity_type = 'BOTH'
                space.region_3d.view_perspective = 'CAMERA'
                space.region_3d.view_camera_zoom = 10
    bpy.ops.wm.save_as_mainfile(filepath=str(target),compress=True)


studio('01 Barriers',[strata,guard,runway,marker,cave,screen,
                       rumble,transition,divider,open_edge],21)

def bed():
    deck('Base',coal,.015,.44,rect(.025,11.975,.119,3.322),.07)
    deck('Cell',seal,.358,.841,rect(.113,11.88,.26,3.174),.05)
    for a in (0,11.562):
        box('End casting',iron,a,a+.438,.053,3.361,.06,.911,.049)
        for d in (.139,3.215):
            box('Wrap',bone,a,a+.438,d-.125,d+.125,.08,.989,.055)
    for d in (.041,3.185):
        poly('Orange truss',red,d,d+.189,
             [(.238,.127),(1.521,.127),(2.74,.74),(5.435,.727),
              (4.97,.533),(2.772,.539),(1.532,.029),(.236,.029)],.012)
        poly('Aft rib',red,d,d+.191,
             [(6.526,.034),(8.862,.034),(10.212,.642),(11.599,.646),
              (11.598,.751),(10.146,.769),(8.691,.174),(6.526,.17)],.017)
        poly('Cantilever',bone,d-.022,d+.211,
             [(.037,.134),(.304,.091),(.565,.646),(4.219,.615),
              (5.357,.32),(6.535,.32),(7.83,.662),
              (11.452,.662),(11.741,.25),(11.959,.231),
              (11.959,.965),(.037,.966)],.033)
    for x,z in ((1.07,.411),(6.272,.495),(10.973,.411)):
        box('Socket',coal,x-.641,x+.61,.109,.497,z-.233,z+.217,.031)
        lamp(x,z,1.06,.353,.102,rake=.181)
    poly('Fascia recess',seal,-.014,.115,
         [(5.265,.378),(5.843,.765),(7.284,.765),(6.657,.379)],.014)
    lamp(6.105,.55,1.235,.317,-.029,rake=.245)
    for u in (.247,11.741):
        for d in (.166,3.248):
            screw(u,d,1.017,.083,'Z')
    for a in (.044,11.889):
        box('Access end',coal,a,a+.067,.347,3.041,.148,.811,.029)
    for u in (.292,11.669):
        for z in (.24,.667):
            screw(u,.018,z,.042)


def trim_edges():
    for d in (0,3.063):
        for a,b in [(.03,3.354),(3.373,8.042),(8.061,11.972)]:
            deck('Edge cap',bone,.868,1.019,
                 [(a,d+.025),(b,d+.025),(b,d+.333),(a,d+.333)],.022)
            screw(a+.193,d+.134,1.019,.057,'Z')


def panel_run(a=.346,b=3.044):
    first = [(0.047,b),(0.047,a)]
    for u in (3.82,7.909,11.95):
        end = [(u,a),(u,b)]
        deck('Access panel',coal,.821,1.008,first+end,.017)
        first = [(x+.017,y) for x,y in reversed(end)]
        for v in (a+.143,b-.14):
            screw(u-.302,v,1.01,.052,'Z')


def hatch(u,d,z):
    panel = [(u,d),(u+.604,d),(u+.68,d+.085),(u+.68,d+.41),
             (u+.066,d+.41),(u,d+.347)]
    deck('Access gasket',seal,z-.03,z+.013,panel,.006)
    deck('Inspection cover',iron,z+.003,z+.036,inset(panel,.031),.01)
    for x in (u+.094,u+.585):
        screw(x,d+.215,z+.036,.038,'Z')


def basalt():
    start('J','Basalt deck')
    bed()
    deck('Joint bed',seal,.82,.969,rect(.01,11.99,.023,3.38),.009)

    def join(u):
        return .613+.208*sin(2*pi*u/12)

    def strip(name, mat, left, right, top, a, b):
        rings = []
        for i in range(17):
            u = a + (b-a)*i/16
            start = left(join(u))
            end = right(join(u))
            rings.append([point(u,d,z) for d,z in
                          ((start,.955),(end,.955),(end,top),(start,top))])
        loft(name, rings, mat, .009, 2)

    for i in range(3):
        a, b = 4*i+.012, 4*i+3.988
        strip('Inner lip',iron,lambda q:.016,lambda q:.108,1.012,a,b)
        strip('Porcelain apron',bone,lambda q:.115,lambda q:q,1.026,a,b)
        strip('Rolled seam',iron,lambda q:q+.012,lambda q:q+.064,1.016,a,b)
        strip('Running plate',coal,lambda q:q+.076,
              lambda q:1.137+.38*(q-.613),1.009,a,b)
        strip('Bead',iron,lambda q:1.148+.38*(q-.613),
              lambda q:1.204+.38*(q-.613),1.017,a,b)
        strip('Kerb return',bone,lambda q:1.214+.38*(q-.613),
              lambda q:1.334+.17*(q-.613),1.026,a,b)
        strip('Red inlay',red,lambda q:1.345+.17*(q-.613),
              lambda q:1.50+.17*(q-.613),1.022,a,b)
        strip('Kerb seat',bone,lambda q:1.509+.17*(q-.613),
              lambda q:1.804,1.026,a,b)
        deck('Outer apron',coal,.955,1.008,rect(a,b,1.818,3.38),.012)
        for u in (a+.165,b-.165):
            screw(u,join(u)-.099,1.026,.041,'Z')
            screw(u,1.036+.38*(join(u)-.613),1.009,.039,'Z')
            screw(u,1.703,1.026,.041,'Z')
    for u in (1.54,7.54):
        for j in range(2):
            at = u+j*.308
            mid = .878+.69*(join(at)-.613)
            deck('Oxide slash',red,1.004,1.016,
                 rect(at,at+.105,mid-.088,mid+.088,.136),.004)


def rim_deck():
    global cross
    start('K','Rim deck')
    bed()
    trim_edges()
    deck('Inset fascia',bone,.816,1.006,
         [(.051,.348),(5.157,.348),(9.482,3.036),(.051,3.036)],.023)
    deck('Red infill',red,.816,1.006,
         [(5.19,.348),(11.952,.348),(11.952,3.036),(9.519,3.036)],.024)
    cross = Matrix.Translation((0,0,1.006)) @ Matrix.Rotation(-pi/2,4,'Y')
    number(1.314,.943,1.633,0)
    slash(8.147,.87,.395,1.314,0)
    cross = Matrix.Identity(4)
    hatch(.196,1.48,1.006)
    hatch(11.101,1.48,1.006)


def cave_deck():
    start('L','Cave deck')
    bed()
    trim_edges()
    panel_run(.466,2.39)
    hatch(.158,1.157,1.008)
    hatch(11.122,1.157,1.008)
    box('Light bed',seal,.033,11.96,2.424,3.073,.814,.931,.034)
    for u in range(3):
        a = .283+3.826*u
        box('Red light',stop,a,a+3.812,2.574,2.931,.927,.977,.022)
        box('Core',arrow,a+.014,a+3.798,2.718,2.789,.963,.981,.007)
    box('Front trim',iron,.051,11.961,.326,.457,.818,.979,.019)


def grate():
    start('M','Dust grate')
    bed()
    trim_edges()
    for x in (.029,10.546):
        deck('End panel',coal,.826,1.003,rect(x,x+1.425,.34,3.047),.028)
    for j in range(9):
        a = 1.471+j*1.007
        box('Filter well',red,a,a+.977,.375,3.026,.836,.866,.012)
        for i in range(6):
            y = .473+i*.441
            box('Filter',coil,a,a+.948,y,y+.056,.865,.911,.009)
        outline = [(a,.351),(a+.561,.351),(a+1.032,3.051),
                   (a+.468,3.051)]
        deck('Louvre',coal,.922,1.015,outline,.022)
    for u in (.81,11.16):
        for d in (.532,2.794):
            screw(u,d,1.004,.07,'Z')


def launch():
    start('N','Launch deck')
    bed()
    trim_edges()
    for u in (0,4,8):
        deck('Amber diffuser',amber,.846,.917,rect(u+.033,u+3.967,
             .345,3.044),.027)
        for j in range(5):
            x = u+.132+.761*j
            for direction in (-1,1):
                a = x + (.668 if direction < 0 else 0)
                deck('Lens lattice',bolt,.911,.953,
                     rect(a,a+.042,.4,3.008,.668*direction),.009)
        x = u+1.037
        deck('Gold chevron',gold,.936,.992,
             [(x,.497),(x+.754,.497),(x+1.926,1.699),
              (x+.754,2.904),(x,2.904),(x+1.126,1.699)],.016)
        for i in range(5):
            for d in (.502,2.902):
                screw(u+.504+i*.76,d,.945,.044,'Z')
        for d in (.441,2.944):
            screw(u+.184,d,.938,.081,'Z')


def landing():
    start('O','Landing deck')
    bed()
    trim_edges()
    for x in (0,4,8):
        deck('Touchdown pad',coal,.837,1.002,
             rect(x+.033,x+3.967,.803,2.577),.03)
        for z in (x+1.308,x+1.901,x+2.497):
            deck('Recovery light',white,.994,1.013,rect(z,z+.239,1.127,2.274),.005)
    for d in (.321,2.579):
        box('Recess',iron,.043,11.945,d,d+.49,.801,.906,.016)
        box('Blue strip',cyan,.176,11.794,d+.107,d+.37,.891,.976,.025)
        box('Glass ridge',white,.177,11.794,d+.227,d+.274,.938,.982,.012)


def taper():
    start('P','Taper')
    bed()
    panel_run()
    trim_edges()
    for ob in root.children:
        for vert in ob.data.vertices:
            vert.co.x *= 1-.783*vert.co.y/12
        if ob.modifiers:
            ob.modifiers[0].width *= .26
    for u in (1.18,1.662,2.149):
        deck('Warning stripe',red,1.007,1.027,
             rect(u,u+.283,.542,1.281,.721),.009)


def channel():
    start('Q','Plasma channel')
    bed()
    for ob in root.children:
        for vert in ob.data.vertices:
            vert.co.x *= .461
        if ob.modifiers:
            ob.modifiers[0].width *= .45
    for d in (.017,1.29):
        box('Channel trim',bone,.047,11.972,d,d+.266,.831,1.084,.039)
    box('Recess',seal,.081,11.939,.294,1.286,.771,.865,.036)
    box('Conduit',violet,.14,11.851,.532,1.039,.857,.937,.033)
    box('Core',white,.156,11.831,.746,.819,.929,.951,.008)
    for u in (.028,3.909,7.79,11.638):
        box('Clamp',iron,u,u+.326,0,1.574,.944,1.125,.025)
        for d in (.143,1.436):
            screw(u+.167,d,1.125,.057,'Z')


def pair():
    start('R','Mirrored pair')
    for j in (0,1):
        a = .067+j*1.912
        sense = 1 if not j else -1
        def mirror(d):
            return a+(d if not j else 1.49-d)
        box('Outer rail',coal,.124,11.91,a+.08,a+1.409,.111,.811,.054)
        d = min(mirror(0),mirror(.134))
        box('Edge',bone,.027,11.976,d,d+.135,.576,1,.027)
        for i in range(3):
            x = .036+i*4
            box('Lid',coal,x,x+3.923,a+.065,a+1.434,.75,.993,.023)
            screw(x+.342,mirror(.273),.994,.051,'Z')
            w = min(mirror(1.379),mirror(1.49))
            box('Outer seam',iron,x,x+3.946,w,w+.111,.41,1,.024)
            poly('Side tie',red,d+.008,d+.119,[(x,.091),
                (x+1.496,.091),(x+2.87,.66),(x+2.591,.66),
                (x+1.479,.239),(x,.239)],.011)
        for edge in (.019,11.518):
            box('Lock',iron,edge,edge+.44,a+.036,a+1.48,.06,.338,.047)
            for v in (.041,1.165):
                box('Return',bone,edge,edge+.43,a+v,a+v+.307,
                    .082,.946,.051)
        for u in (1.157,5.634,10.895):
            lamp(u,.41,1.028,.343,d+.071,rake=.169)
        ribs = []
        for i in range(23):
            u = .037+11.91*i/22
            v = .434+.33*cos(u*.536)
            ribs.append([point(u,mirror(v+y),z) for y,z in
                         ((0,.922),(.308,.922),(.308,1.041),(0,1.041))])
        loft('Waist',ribs,bone,.016)
        for x in (.28,.69,1.1):
            deck('Slash',red,.987,1.017,rect(x,x+.158,
                 mirror(.187),mirror(.61),.361),.01)


studio('02 Shoulders',[basalt,rim_deck,cave_deck,grate,launch,
                       landing,taper,channel,pair],34)
save()
