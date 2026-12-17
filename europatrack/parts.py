"""Build the two editable Coil road hardware sheets in Blender."""

import sys
from collections import defaultdict
from pathlib import Path

import bpy
from mathutils import Vector

from math import cos, pi, radians, sin

OUT = Path(__file__).parent / "outputs" / "europa" / "Coil-parts.blend"
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.context.preferences.filepaths.save_version = 0
bpy.context.preferences.edit.use_global_undo = False


def finish(name, colour, metal=0, rough=.36, light=0):
    mat = bpy.data.materials.new(name)
    mat.diffuse_color = (*colour, 1)
    mat.use_nodes = True
    nodes = mat.node_tree.nodes
    bs = nodes.get("Principled BSDF")
    bs.inputs["Base Color"].default_value = (*colour, 1)
    bs.inputs["Metallic"].default_value = metal
    bs.inputs["Roughness"].default_value = rough
    if light:
        bs.inputs["Emission Color"].default_value = (*colour, 1)
        bs.inputs["Emission Strength"].default_value = light
    if metal > .4:
        tex = nodes.new("ShaderNodeTexNoise")
        tex.location = (-470, -190)
        tex.inputs["Scale"].default_value = 1
        tex.inputs["Detail"].default_value = 2
        xyz = nodes.new("ShaderNodeTexCoord")
        xyz.location = (-930, -145)
        mul = nodes.new("ShaderNodeVectorMath")
        mul.operation = 'MULTIPLY'
        mul.location = (-700, -145)
        mul.inputs[1].default_value = (340, 3, 340)
        bump = nodes.new("ShaderNodeBump")
        bump.location = (-240, -130)
        bump.inputs["Strength"].default_value = .26
        bump.inputs["Distance"].default_value = .00125
        link = mat.node_tree.links.new
        link(xyz.outputs["Object"], mul.inputs[0])
        link(mul.outputs[0], tex.inputs[0])
        link(tex.outputs["Fac"], bump.inputs["Height"])
        link(bump.outputs[0], bs.inputs["Normal"])
    return mat


black = finish("Rubber seals", (.009, .011, .016), .1)
iron = finish("Black oxide", (.047, .053, .071), .69, .31)
coal = finish("Graphite", (.084, .089, .105), .81, .322)
navy = finish("Indigo black", (.028, .052, .097), .73, .27)
zinc = finish("Titanium", (.222, .237, .27), .86, .29)
silver = finish("Brushed silver", (.72, .736, .77), .9, .26)
bright = finish("Polished nickel", (.83, .846, .924), .99, .195)
ivory = finish("Ceramic", (.88, .852, .806), .29, .32)
red = finish("Ruby", (1., .001, .004), light=5)
cyan = finish("Glacier blue", (.003, .62, 1.), light=6)
amber = finish("Amber", (1., .24, .002), light=5)
yellow = finish("Safety yellow", (1., .45, .004), .25)
glass = finish("Glass", (.51, .849, .962), .04, .083)
glass.diffuse_color = (.15, .84, 1, .3)
bs = glass.node_tree.nodes.get("Principled BSDF")
bs.inputs["Transmission Weight"].default_value = .93
bs.inputs["IOR"].default_value = 1.46
paper = finish("Porcelain floor", (.711, .73, .783), 0, .476)
floor_bs = paper.node_tree.nodes.get("Principled BSDF")
floor_bs.inputs["Specular IOR Level"].default_value = .12
ink = finish("Letters", (.006, .011, .019), .12, 1)
ink_bs = ink.node_tree.nodes.get("Principled BSDF")
ink_bs.inputs["Specular IOR Level"].default_value = 0
parts = defaultdict(list)


# Track X runs across the plate, Y along it, in metres.
def xyz(u, v, h):
    return (-v, u, h)


def solid(name, pts, faces, mat, radius):
    parts[(name, mat, radius)].append(([xyz(*p) for p in pts], faces))


def sweep(name, rings, mat, radius=.012):
    n = len(rings[0])
    pts = sum(rings, [])
    end = len(pts)
    faces = [tuple(reversed(range(n))), tuple(range(end-n, end))]
    for k in range(n, end, n):
        for i in range(n):
            a = k+i
            b = k+(i+1) % n
            faces.append((a-n, b-n, b, a))
    solid(name, pts, faces, mat, radius)


def rectangle(l, r, b, t):
    return [(l, b), (r, b), (r, t), (l, t)]


def plate(name, poly, near, far, mat, radius=.012):
    rings = [[(u, v, z) for u, z in poly] for v in (far, near)]
    sweep(name, rings, mat, radius)


def panel(name, poly, bottom, top, mat, radius=.012):
    rings = [[(u, v, z) for u, v in poly] for z in (bottom, top)]
    sweep(name, rings, mat, radius)


def box(name, l, r, near, far, b, t, mat, radius=.012):
    panel(name, rectangle(l, r, near, far), b, t, mat, radius)


def circle(x, y, r, n=32):
    return [(x+r*cos(2*pi*i/n), y+r*sin(2*pi*i/n)) for i in range(n)]


def tube(name, l, r, v, z, radius, mat):
    profile = circle(v, z, radius)
    sweep(name, [[(u, y, h) for y, h in profile] for u in (l, r)],
          mat, .008)


def screw(u, v, h, top=False):
    for mat, r, n, lo, hi in [(black, .058, 24, -.002, .004),
                               (bright, .043, 24, .002, .009),
                               (iron, .024, 6, .008, .010)]:
        if top:
            panel("Socket screws", circle(u, v, r, n),
                  h+lo, h+hi, mat, .0014)
        else:
            plate("Socket screws", circle(u, h, r, n),
                  v-hi, v-lo, mat, .0014)


def lamp(u, v, h, w, span, colour, top=False):
    for mat, rim, depth, bevel in [(zinc, .084, .013, .009),
                                    (black, .071, .024, .01),
                                    (iron, .033, .035, .008),
                                    (colour, 0, .04, .012)]:
        a = w*.5+rim
        b = span*.5+rim
        if top:
            box("Recessed light", u-a, u+a, v-b, v+b,
                h-.012, h+depth, mat, bevel)
        else:
            box("Recessed light", u-a, u+a, v-depth,
                v+.012, h-b, h+b, mat, bevel)


def arrows(u, v, h, sign=1, scale=1, top=False):
    width = 2 if top else 3
    for i in range(width):
        mid = (i-(width-1)*.5)*.46
        shape = [(-.25, -.49), (-.04, -.49), (.28, 0),
                 (-.04, .49), (-.25, .49), (.06, 0)]
        if sign < 0:
            shape.reverse()
        if top:
            pts = [(u+scale*(mid+x), v+scale*z) for x, z in shape]
            panel("Road arrows", pts, h, h+.009, ivory, .003)
        else:
            pts = [(u+scale*(mid+sign*x), h+scale*z) for x, z in shape]
            plate("Signal arrows", pts, v-.019, v+.001, amber, .006)


def foot(u, w=.76, depth=.81, height=.087):
    box("Foot gasket", u-w/2, u+w/2, -depth/2, depth/2,
        0, height, iron, .02)
    for side in (-1, 1):
        for end in (-1, 1):
            screw(u+side*(w/2-.084), end*(depth/2-.09), height, True)


def rail_post(u, colour):
    foot(u)
    outside = [(-.262, -.318), (.262, -.318), (.262, .318),
               (-.262, .318)]
    sweep("Cast stanchion", [[(u+x*k, y*k, z) for x, y in outside]
          for k, z in [(1, .08), (1, .18), (.61, 1.55)]], iron, .047)
    for h in (.54, 1.31):
        for hand in (-1, 1):
            x = .27-.069*h
            a, b = sorted([u+hand*(x-.05), u+hand*(x+.065)])
            tube("Ferrule", a, b, 0, h, .143, black)
            tube("End cap", a+.012, b-.012, 0, h, .13, zinc)
    lamp(u, -.304, .397, .212, .405, colour)
    screw(u, -.221, 1.368)


def rails(l, r):
    for height in (.54, 1.31):
        tube("Seamless tube", l, r, 0, height, .094, bright)


def sill():
    for u in (-3.13, 3.13):
        foot(u, .97, 1.12)
    outline = [(-3.52, .074), (3.47, .074), (3.47, 1.13),
               (-2.52, 1.13), (-3.52, .322)]
    plate("Spine", outline, -.414, .45, iron, .043)
    strip = [(-3.55, .13), (-3.41, .13), (-3.41, .32),
             (-2.41, 1.01), (3.5, 1.01), (3.5, 1.23),
             (-2.54, 1.23), (-3.55, .37)]
    plate("Raked cap", strip, -.504, .502, silver, .031)
    for i in range(3):
        l = -2.5+1.985*i
        r = l+1.966
        box("Sill cassette", l, r, -.44, -.408, .12, 1.012, coal)
        lamp((l+r)/2, -.44, .57, 1.031, .14, red)
        for u in (l+.102, r-.102):
            for z in (.229, .91):
                screw(u, -.44, z)
            screw(u, -.347, 1.23, True)


def open_rail():
    rails(-3.27, 3.27)
    for at in (-3.26, 0, 3.26):
        rail_post(at, cyan)


def curb(rumble=False):
    count = 6 if rumble else 3
    box("Curb base", -3.58, 3.58, -.56, .56, 0, .073, iron)
    slope = .38
    for i in range(count):
        l = -3.5+7*i/count+.009
        r = -3.5+7*(i+1)/count-.009
        section = [(-.53, .069), (.53, .069), (.397, .585),
                   (-.412, .278), (-.53, .184)]
        mat = ivory if rumble and i % 2 == 0 else coal
        sweep("Curb segment", [[(u, v, h) for v, h in section]
              for u in (l, r)], mat, .027)
        for u in [l+.116, r-.116]:
            for v in [-.314, .28]:
                screw(u, v, .441+slope*v, True)
        if rumble:
            for j in range(5):
                u = l+.247+.167*j
                pts = [(x, v, z+.436+slope*v) for z in (0, .026)
                       for x, v in rectangle(u-.033, u+.033, -.25, .23)]
                sweep("Grip bars", [pts[:4], pts[4:]], zinc, .009)
        else:
            mid = (l+r)/2
            for depth, w, h, m in [(.021, .511, .17, black),
                                    (.037, .425, .102, cyan)]:
                q = rectangle(mid-w, mid+w, -h, h)
                sweep("Inset lens", [[(u, v, .44+slope*v+z)
                      for u, v in q] for z in (-.003, depth)], m)


def fin():
    for u in (-3.11, 2.31):
        foot(u, .9, .89)
    plate("Silver wing", [(-3.48, .073), (2.43, .073),
          (3.48, 2.18), (-2.43, 2.18)], -.302, .302, silver, .044)
    plate("Arrow panel", [(-.89, .235), (2.19, .235),
          (3.072, 2.024), (-.006, 2.024)], -.334, -.299, iron, .015)
    for mid in (-2.56, -2.04, -1.52):
        pts = [(mid, .625), (mid+.156, .625),
               (mid+.635, 1.625), (mid+.48, 1.625)]
        plate("Exhaust slot", pts, -.311, -.3, black, .004)
    for u, z in [(-3.16, .246), (-2.32, 1.997),
                 (2.274, .246), (3.17, 1.997), (-1.034, .24),
                 (-.17, 1.993)]:
        screw(u, -.303, z)
    arrows(1.106, -.335, 1.128, scale=1.035)


def cavern():
    box("Foot", -3.56, 3.56, -.4, .4, .0, .139, iron, .025)
    box("Wall core", -3.485, 3.485, -.264, .263, .135, 2.495, zinc)
    for i in range(3):
        l = -3.353+2.242*i
        r = l+2.219
        box("Wall plate", l, r, -.344, -.258, .452, 2.486, iron, .02)
        box("Lamp housing", l, r, -.343, -.26, .142, .438, coal)
        for u in (l+.095, r-.095):
            for z in (.569, 2.37):
                screw(u, -.344, z)
        lamp((l+r)/2, -.343, .284, 1.06, .069, red)
        arrows((l+r)/2, -.344, 1.46, -1, .817)
    for u in (-3.427, 3.427):
        box("Corner extrusion", u-.07, u+.07, -.355, .35,
            .139, 2.51, coal, .02)

def screen():
    def arc(name, l, r, thickness, z, top, mat):
        rings = []
        for i in range(25):
            h = z+(top-z)*i/24
            centre = -.032-.688*(h/2.423)**2
            rings.append([(u, centre+v, h)
                          for u, v in rectangle(l, r, -thickness, thickness)])
        sweep(name, rings, mat, min(.025, thickness*.5))

    box("Glazing shoe", -3.5, 3.5, -.209, .205, .03, .291, iron, .025)
    for u in (-3.33, 0, 3.33):
        foot(u, .54, .69, .068)
        arc("Arch", u-.139, u+.139, .157, .165, 2.482, coal)
        for h in (.489, 2.361):
            screw(u, -.189-.688*(h/2.423)**2, h)
        box("Arch footing", u-.209, u+.209, -.247, .209,
            .064, .343, zinc, .023)
        lamp(u, -.249, .202, .215, .114, cyan)
    for u in (-3.33, 0):
        arc("Slumped glass", u+.13, u+3.2, .031, .249, 2.417, glass)
        for h in (.316, 2.39):
            y = -.032-.688*(h/2.423)**2
            tube("Edge gasket", u+.09, u+3.24, y, h, .055, zinc)
            tube("Fibre", u+.091, u+3.24, y-.044, h, .016, cyan)


def transition():
    foot(-3.22, .85, .85)
    rail_post(.31, amber)
    rail_post(3.253, amber)
    rails(.31, 3.253)
    pts = [(-3.501, .081), (.148, .081), (.148, .42),
           (-.925, 1.526), (-3.501, 1.526)]
    plate("Sloping rail cap", pts, -.307, .31, silver, .024)
    pts = [(-3.434, .11), (.082, .11), (.082, .364),
           (-1.012, 1.394), (-3.434, 1.394)]
    plate("Sloping face", pts, -.331, -.299, iron, .015)
    box("Joint", -1.296, -1.265, -.341, -.321, .12, 1.389, black)
    for u in (-3.304, -1.406, -1.139, -.092):
        for z in [.224, 1.287] if u < -1 else [.224]:
            screw(u, -.331, z)


def divider():
    for sign in (-1, 1):
        outline = [(0, 0), (3.26, 1.476), (3.26, 2.02), (0, .553)]
        for b, h, mat, name in [(.011, .381, iron, "Fascia"),
                                (.395, 1.285, coal, "Deflector"),
                                (1.286, 1.374, silver, "Bright edge")]:
            p = [(sign*x, v) for x, v in outline]
            panel(name, p if sign > 0 else p[::-1], b, h, mat, .026)
        previous = set(parts)
        with_rotation = defaultdict(list)
        for n in range(2):
            lamp(sign*(.984+1.61*n), 0, .212, 1.266, .115, amber)
        arrows(sign*1.908, 0, .841, sign, .774)
        for u in (.313, 3.418):
            for h in (.526, 1.137):
                screw(sign*u, 0, h)
        for key in set(parts)-previous:
            for verts, faces in parts.pop(key):
                for i, (x, y, z) in enumerate(verts):
                    verts[i] = (.911*x-sign*.412*y,
                                sign*.412*x+.911*y, z)
                with_rotation[key].append((verts, faces))
        for key, data in with_rotation.items():
            parts[(key[0]+(" R" if sign > 0 else " L"), *key[1:])] = data
    plate("Nose guard", [(-.121, .387), (.121, .387),
          (.331, 1.302), (-.331, 1.302)], -.059, .38, silver, .021)


def channel(l=-3.494, r=3.494, v=-1.08):
    profile = [(v, .024), (v+.51, .024), (v+.51, .58),
               (v, .58), (v, .488), (v+.381, .488),
               (v+.381, .123), (v, .123)]
    sweep("C section", [[(u, y, z) for y, z in profile]
          for u in (l, r)], silver, .019)
    box("Inner channel", l, r, v+.291, v+.384,
        .119, .491, black, .014)


def deck(style):
    channel()
    box("Deck core", -3.5, 3.5, -.647, 1.115, .024, .512, iron, .024)
    box("Outer seam", -3.511, 3.511, .93, 1.16, .027, .622, iron)
    for i in range(3):
        l = -3.478+i*2.32
        r = l+2.299
        mid = (l+r)/2
        m = {"K": silver, "L": iron, "N": navy, "R": zinc}.get(style, coal)
        if style == "J":
            a, b = (.304 if i else 0), (.304 if i < 2 else 0)
            pts = [(l, -.92), (r, -.92), (r, -.304),
                   (r-b, .023), (r-b, .512), (l-a, .512),
                   (l-a, .023), (l, -.304)]
            panel("Graphite plate", pts, .503, .622, m, .01)
        else:
            box("Deck panel", l, r, -.916, .516, .508, .62, m)
        outer = iron if style in "KONM" else m
        box("Service strip", l, r, .535, 1.012, .509, .621, outer)
        for u in (l+.114, r-.114):
            for v in (-.796, .394, 1.084):
                if style != "J" or v > .61:
                    screw(u, v, .622, True)
        if style == "J":
            if i:
                lamp(mid, .772, .623, 1.061, .139, red, True)
            else:
                for n in range(3):
                    u = l+.16+n*.474
                    pts = [(u, -.75), (u+.246, -.75),
                           (u+.936, .411), (u+.69, .411)]
                    panel("Grid slashes", pts, .622, .629, ivory, .002)
        if style == "K":
            lamp(mid, .761, .621, .269, .237, cyan, True)
            box("Separator", l, l+.432, .539, 1.012,
                .621, .642, silver, .006)
        if style == "M":
            for j in range(15):
                u = l+.084+.151*j
                box("Drain bars", u-.031, u+.031, .535, 1,
                    .62, .68, zinc, .008)
            for a in range(15):
                for b in range(8):
                    x = l+.149+.141*a
                    y = -.777+.165*b
                    skew = -.046 if (a+b) % 2 else .046
                    pts = [(x-.014, y-.052), (x+.02, y-.052),
                           (x+.02+skew, y+.052), (x-.014+skew, y+.052)]
                    panel("Diamond tread", pts, .62, .646, zinc, .007)
        if style == "N":
            for n in range(-1, 2):
                lamp(mid+n*.312, -.176, .622, .139, .603, cyan, True)
        if style == "O":
            arrows(mid, -.212, .623, scale=.94, top=True)
            for j in range(3):
                u = l+j*.764
                pts = [(u, .54), (u+.372, .54),
                       (u+.76, 1.011), (u+.388, 1.011)]
                panel("Caution stripe", pts, .621, .63, yellow, .004)
    if style == "L":
        lamp(0, .709, .622, 6.746, .082, red, True)
    for end in (-3.449, 3.449):
        box("End plate", end-.061, end+.061, -.642,
            1.121, .015, .577, zinc, .018)


def taper():
    channel()
    def edge(u):
        return 1.137-(u+3.5)*.233
    panel("Taper", [(-3.5, -.64), (3.5, -.64),
          (3.5, edge(3.5)), (-3.5, edge(-3.5))], .024, .535, iron)
    for i in range(3):
        a = -3.489+i*2.33
        b = a+2.312
        poly = [(a, -.922), (b, -.922), (b, edge(b)), (a, edge(a))]
        panel("Taper plate", poly, .525, .62, zinc)
        for u in (a+.112, b-.112):
            for v in (-.798, edge(u)-.135):
                screw(u, v, .62, True)


def pair():
    for sign in (-1, 1):
        saved = dict(parts)
        parts.clear()
        deck("R")
        for key, meshes in parts.items():
            for verts, faces in meshes:
                for i, (x, y, z) in enumerate(verts):
                    x = sign*(1.956-x)
                    verts[i] = (.454*x-.891*y*.902, .891*x+.454*y*.902, z)
                if sign > 0:
                    faces[:] = [tuple(reversed(f)) for f in faces]
        for key, value in saved.items():
            parts[key].extend(value)


def linked(group, label, data):
    obj = bpy.data.objects.new(label, data)
    group.objects.link(obj)
    return obj


def assemble(scene, name, position):
    group = bpy.data.collections.new(name)
    scene.collection.children.link(group)
    group.instance_offset = position
    group.asset_mark()
    group.asset_data.description = name + " • local Y follows the road"
    root = linked(group, name, None)
    root.empty_display_size = .21
    root.location = position
    if name.startswith("I"):
        root.rotation_euler.z = radians(-26)
    for (label, mat, radius), pieces in parts.items():
        vertices, faces = [], []
        for verts, polys in pieces:
            n = len(vertices)
            vertices.extend(verts)
            faces.extend([tuple(i+n for i in f) for f in polys])
        data = bpy.data.meshes.new(name[0]+"  "+label)
        data.from_pydata(vertices, [], faces)
        data.update()
        if data.validate():
            raise ValueError(f"Invalid mesh in {name} {label}")
        data.materials.append(mat)
        obj = linked(group, data.name, data)
        obj.parent = root
        bevel = obj.modifiers.new("Machined edges", 'BEVEL')
        bevel.width = radius
        bevel.segments = 3
        bevel.harden_normals = True
        bevel.angle_limit = radians(26)
        weighted = obj.modifiers.new("Normals", 'WEIGHTED_NORMAL')
        weighted.keep_sharp = True
        if mat == glass or label in ("Arch", "Seamless tube"):
            for face in data.polygons:
                face.use_smooth = True
    print(f"{name} has {len(parts)} editable groups")
    parts.clear()


def stage(scene, deck_view):
    scene.render.engine = 'CYCLES'
    scene.cycles.samples = 32
    scene.cycles.max_bounces = 7
    scene.cycles.use_denoising = True
    scene.render.resolution_x = 1536
    scene.render.resolution_y = 1024
    scene.render.resolution_percentage = 100
    scene.render.image_settings.file_format = 'PNG'
    scene.unit_settings.system = 'METRIC'
    scene.view_settings.view_transform = 'Khronos PBR Neutral'
    scene.view_settings.look = 'None'
    scene.view_settings.exposure = -.55
    scene.world = bpy.data.worlds.new("Softbox")
    scene.world.use_nodes = True
    bg = scene.world.node_tree.nodes.get("Background")
    bg.inputs[0].default_value = (.61, .64, .74, 1)
    bg.inputs[1].default_value = .32
    scene.use_nodes = True
    tree = scene.node_tree
    tree.nodes.clear()
    source = tree.nodes.new("CompositorNodeRLayers")
    source.scene = scene
    source.location = (-340, 0)
    glare = tree.nodes.new("CompositorNodeGlare")
    glare.glare_type = 'FOG_GLOW'
    glare.quality = 'HIGH'
    glare.inputs["Threshold"].default_value = 1.12
    glare.inputs["Strength"].default_value = .49
    glare.inputs["Size"].default_value = .52
    final = tree.nodes.new("CompositorNodeComposite")
    final.location = (285, 0)
    tree.links.new(source.outputs[0], glare.inputs[0])
    tree.links.new(glare.outputs[0], final.inputs[0])
    studio = bpy.data.collections.new("Studio")
    scene.collection.children.link(studio)
    mesh = bpy.data.meshes.new("Ground")
    mesh.from_pydata([(x, y, -.008) for x, y in rectangle(-150, 150, -150, 150)],
                     [], [(0, 1, 2, 3)])
    mesh.materials.append(paper)
    linked(studio, "Ground", mesh)
    azimuth = radians(27 if deck_view else 26)
    tilt = radians(34 if deck_view else 23)
    right = Vector((sin(azimuth), cos(azimuth), 0))
    forward = Vector((-cos(azimuth), sin(azimuth), 0))
    vertical = Vector((0, 0, 1))
    camera = linked(studio, "Parts", bpy.data.cameras.new("Parts"))
    camera.data.type = 'ORTHO'
    camera.data.ortho_scale = 24.28
    camera.location = 58*(vertical*sin(tilt)-forward*cos(tilt))
    camera.rotation_euler = (-camera.location).to_track_quat('-Z', 'Y').to_euler()
    scene.camera = camera
    for label, p, width, height, power, colour in [
            ("Key", (6, -8, 16), 11, 24, 3020, (1, .89, .83)),
            ("Reflection", (-18, 2, 15), 4.25, 33, 3900, (.86, .912, 1)),
            ("Rim", (3, 14, 12), 15, 5, 2470, (.91, .936, 1)),
            ("Fill", (20, -1, 7), 23, 6, 1460, (1, 1, 1))]:
        light = linked(studio, label, bpy.data.lights.new(label, 'AREA'))
        light.location = p
        light.data.shape = 'RECTANGLE'
        light.data.size = width
        light.data.size_y = height
        light.data.energy = power
        light.data.color = colour
        light.rotation_euler = (-Vector(p)).to_track_quat('-Z', 'Y').to_euler()
    cases = [("A   Red sill", sill, 1.24), ("B   Open rail", open_rail, 1.55),
             ("C   Runway curb", curb, .56), ("D   Rim fin", fin, 2.18),
             ("E   Cavern wall", cavern, 2.51), ("F   Glass screen", screen, 2.5),
             ("G   Rumble strip", lambda: curb(True), .56),
             ("H   Rail transition", transition, 1.55),
             ("I   Fork divider", divider, 1.39)]
    if deck_view:
        cases = [(c+"   "+label, lambda c=c: deck(c), .62) for c, label in zip(
            "JKLMNO", ["Graphite deck", "Rim deck", "Cavern deck", "Walkway",
                       "Light tiles", "Turn deck"])]
        cases += [("P   Taper", taper, .62), ("Q   Inner edge", channel, .58),
                  ("R   Mirrored pair", pair, .62)]
    labels = bpy.data.collections.new("Captions")
    scene.collection.children.link(labels)
    for i, (name, build, h) in enumerate(cases):
        build()
        x = (i % 3-1)*7.94
        y = (1-i//3)*5.23+.383
        base = right*x + forward*((y-h*.5*cos(tilt))/sin(tilt))
        if name.startswith("I"):
            base -= forward*.988
        if name.startswith("Q"):
            base -= Vector((.84, 0, 0))
        if name.startswith("D"):
            base += forward*.3
        if name.startswith("R"):
            base += forward*.492
        assemble(scene, name, base)
        text = bpy.data.curves.new(name, 'FONT')
        text.body = name.upper()
        text.align_x = 'CENTER'
        text.align_y = 'CENTER'
        text.size = .329
        text.offset = .009
        text.space_character = 1.109
        text.materials.append(ink)
        caption = linked(labels, name+"  title", text)
        caption.rotation_euler = camera.rotation_euler
        caption.scale.x = .851
        caption.scale.y = 1.166
        caption.location = right*x+forward*((y-2.41)/sin(tilt))
        caption.location += camera.location.normalized()*4
        caption.visible_shadow = False
    for obj in studio.objects:
        obj.hide_select = True
    for obj in labels.objects:
        obj.hide_select = True


barriers = bpy.context.scene
barriers.name = "01   Barriers"
decks = bpy.data.scenes.new("02   Decks")
stage(barriers, False)
stage(decks, True)
bpy.context.window.scene = barriers
for area in bpy.context.screen.areas:
    if area.type == 'VIEW_3D':
        view = area.spaces.active
        view.region_3d.view_perspective = 'CAMERA'
        view.region_3d.view_camera_zoom = 8
        view.overlay.show_overlays = False
        view.shading.color_type = 'MATERIAL'
        view.shading.light = 'STUDIO'
        view.shading.show_cavity = True
        view.shading.show_shadows = True
        view.shading.show_specular_highlight = True
bpy.context.view_layer.update()
args = sys.argv[sys.argv.index("--")+1:] if "--" in sys.argv else []
if args:
    OUT = Path(args[0]).resolve()
elif OUT.exists():
    raise FileExistsError(f"Choose an output file after -- to replace {OUT}")
bpy.ops.wm.save_as_mainfile(filepath=str(OUT), compress=True)
if len(args) > 1:
    dest = Path(args[1])
    prefs = bpy.context.preferences.addons["cycles"].preferences
    devices = prefs.get_devices_for_type("OPTIX")
    gpu = any(d.type == 'OPTIX' for d in devices)
    if gpu:
        prefs.compute_device_type = 'OPTIX'
        for d in devices:
            d.use = d.type == 'OPTIX'
    for scene, title in [(barriers, "Coil-barriers"),
                         (decks, "Coil-decks")]:
        if gpu:
            scene.cycles.device = 'GPU'
        scene.render.filepath = str(dest / (title+".png"))
        bpy.ops.render.render(scene=scene.name, write_still=True)
