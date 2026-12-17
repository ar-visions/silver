"""Bake Rosewing's render surfaces onto the game mesh."""

from math import cos, pi, sin, tau
from time import perf_counter

import bpy
import numpy as np
from mathutils import Vector


SIZE = 2048
TRIANGLES = 8000
# The car image and jets each use two triangles.
SCREEN_TRIANGLES = 4


def select(parts):
    bpy.ops.object.select_all(action="DESELECT")
    for part in parts:
        part.select_set(True)
    bpy.context.view_layer.objects.active = parts[0]


def snapshot(obj, graph):
    evaluated = obj.evaluated_get(graph)
    mesh = bpy.data.meshes.new_from_object(evaluated)
    part = bpy.data.objects.new(obj.name, mesh)
    part.matrix_world = evaluated.matrix_world
    return part


def joined(parts, name):
    base = bpy.data.objects.new(name, bpy.data.meshes.new(name))
    for obj in [base, *parts]:
        if not obj.users_collection:
            bpy.context.collection.objects.link(obj)
    select([base, *parts])
    bpy.ops.object.join()
    return base


def surface(name, vertices, faces, material):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(vertices, [], faces)
    mesh.materials.append(material)
    return bpy.data.objects.new(name, mesh)


def simplify(part, limit):
    if not part.users_collection:
        bpy.context.collection.objects.link(part)
    mod = part.modifiers.new("Game mesh", "DECIMATE")
    mod.ratio = limit / len(part.data.loop_triangles)
    mod.use_collapse_triangulate = True
    mod.use_symmetry = True
    return snapshot(part, bpy.context.evaluated_depsgraph_get())


def hull(source, paint):
    # Cast inwards to keep only the outermost skin.
    origin = Vector((0, -0.2, 0.47))
    columns, rows = 192, 96
    radius = np.zeros((rows + 1, columns))
    directions = []
    bpy.context.view_layer.update()
    for i in range(rows + 1):
        angle = pi * (i / rows - 0.5)
        ring = []
        for j in range(columns):
            theta = tau * j / columns
            ray = Vector((cos(angle) * sin(theta),
                          -cos(angle) * cos(theta), 0.27 * sin(angle)))
            ray.normalize()
            ring.append(tuple(ray))
            hit, p, _, _ = source.ray_cast(
                origin + ray * 5, -ray, distance=5)
            if hit:
                radius[i, j] = (p - origin).length
        directions.append(ring)

    # Fill narrow panel gaps before reducing the mesh.
    for _ in range(2):
        around = np.pad(radius, ((1, 1), (0, 0)), mode="edge")
        samples = [np.roll(around[i:i+rows+1], j, axis=1)
                   for i in range(3) for j in (-1, 0, 1)]
        radius = np.maximum(radius, np.median(samples, axis=0))
    if not radius.all():
        raise ValueError("Open gap in Rosewing skin")
    points = np.array(origin) + radius[:, :, None] * directions
    verts = [points[0, 0], *points[1:-1].reshape(-1, 3), points[-1, 0]]

    def at(i, j):
        if i == 0:
            return 0
        if i == rows:
            return len(verts) - 1
        return 1 + (i - 1) * columns + j % columns

    faces = []
    for i in range(rows):
        for j in range(columns):
            quad = at(i, j), at(i, j+1), at(i+1, j+1), at(i+1, j)
            faces.append(tuple(dict.fromkeys(quad)))
    return surface("Hull", verts, faces, paint)


def engines(material, profile, sides=32):
    # Each pair is distance along Y and radius in metres.
    verts, faces = [], []
    for sign in (-1, 1):
        previous = None
        for y, r in profile:
            if r == 0:
                center = len(verts)
                verts.append((sign * 0.698, y, 0.655))
                faces.extend((previous[i-1], previous[i], center)
                             for i in range(sides))
                break
            ring = []
            for i in range(sides):
                theta = tau * i / sides
                ring.append(len(verts))
                verts.append((sign * 0.698 + r*cos(theta),
                              y, 0.655 - r*sin(theta)))
            if previous:
                for i in range(sides):
                    faces.append((previous[i-1], previous[i],
                                  ring[i], ring[i-1]))
            previous = ring
    return surface("Engines", verts, faces, material)


def beacon(obj):
    # Only the rear half of the lamp is exposed.
    points = [obj.matrix_world @ v.co for v in obj.data.vertices]
    sides = len(obj.data.polygons[-1].vertices)
    verts = []
    for i in range(0, len(points), sides):
        for j in range(4):
            verts.append(points[i + j*sides//6])
    faces = [(i, i+1, i+5, i+4) for i in range(len(verts)-4)
             if i % 4 != 3]
    return surface("Beacon", verts, faces, obj.data.materials[0])


def coating(material):
    # Reserve the top of the range for illuminated strips.
    key = material.name.split("  |")[0]
    level = {"Light pipe": 1, "Peony": 0.7, "Grenache": 0.29,
             "Cassis": 0.29, "Titanium": 0.16, "Platinum": 0.65}
    amount = level.get(key, 0.04)
    material.use_nodes = True
    tree = material.node_tree
    tree.nodes.clear()
    shader = tree.nodes.new("ShaderNodeEmission")
    shader.inputs[0].default_value = (amount, amount, amount, 1)
    output = tree.nodes.new("ShaderNodeOutputMaterial")
    tree.links.new(shader.outputs[0], output.inputs[0])


def bake(pairs, path):
    low, high = zip(*pairs)
    for part in low:
        bpy.context.collection.objects.link(part)
    select(low)
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.uv.smart_project(island_margin=0.003, area_weight=0.5)
    bpy.ops.object.mode_set(mode="OBJECT")

    # Keep rays on their own panel across narrow seams.
    copies = [part.copy() for part in low]
    for i, (part, source) in enumerate(zip(copies, high)):
        offset = Vector((i % 10 * 9, i // 10 * 9, 0))
        part.location += offset
        source.location += offset
    target = joined(copies, "Game surface")
    source = joined(high, "Render surface")
    material = bpy.data.materials.new("Baked normals")
    material.use_nodes = True
    target.data.materials.clear()
    target.data.materials.append(material)
    image = bpy.data.images.new("Rosewing", SIZE, SIZE, alpha=True,
                                is_data=True)
    image.alpha_mode = "CHANNEL_PACKED"
    tree = material.node_tree
    node = tree.nodes.new("ShaderNodeTexImage")
    node.image = image
    tree.nodes.active = node
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.samples = 1
    select([target, source])
    setup = dict(use_selected_to_active=True, cage_extrusion=0.063,
                 max_ray_distance=0.16, margin=8, use_clear=True)
    # The game turns Blender's car 180 degrees around Z.
    bpy.ops.object.bake(type="NORMAL", normal_space="OBJECT",
                        normal_r="NEG_X", normal_g="NEG_Y",
                        **setup)
    pixels = np.empty(SIZE*SIZE*4, np.float32)
    image.pixels.foreach_get(pixels)
    for mat in source.data.materials:
        coating(mat)
    bpy.ops.object.bake(type="EMIT", **setup)
    coat = np.empty_like(pixels)
    image.pixels.foreach_get(coat)
    pixels[3::4] = coat[::4]
    image.pixels.foreach_set(pixels)
    image.filepath_raw = str(path)
    image.file_format = "PNG"
    image.save()


def game_parts(objects, graph, destination):
    start = perf_counter()
    objects = {obj.name: obj for obj in objects}
    names = list(objects)

    def group(first, last):
        return names[names.index(first):names.index(last) + 1]

    def original(name):
        return snapshot(objects[name], graph)

    def material(name):
        return objects[name].data.materials[0]

    # The canopy is opaque. Close the opening at its rim.
    glass = objects["Crystal canopy"]
    sides = len(glass.data.polygons[-1].vertices)
    rim = [glass.matrix_world @ v.co for v in glass.data.vertices[:sides]]
    deck = surface("Deck", rim, [range(len(rim))], material("Underfloor"))
    panels = group("Beak", "Crown reveal")
    panels += group("Sculpted nacelle", "Engine collar")
    panels += group("Flush collar", names[-1])
    panels.append("Rear fuselage")
    skin = joined([deck] + [original(n) for n in panels], "Outer skin")
    shell = hull(skin, material("Beak"))

    pairs = []
    reflected = [simplify(shell.copy(), 502)]
    trim = group("Stabilizer light surround", "Fin panel line.002")
    trim += group("Rudder seal", "Rudder top seam")
    for name, limit, mirror, details in [
        ("Crystal canopy", 630, 116,
         group("Black ceramic border", "Canopy bow.002")),
        ("Saddle", 128, 0, []),
        ("Centre keel", 142, 42, []),
        ("Tail insert", 60, 0, group("Tail louvre", "Tail louvre.004")),
        ("Swept dorsal spine", 376, 56, []),
        ("Vertical stabilizer", 414, 72, trim),
        ("Tail light bezel", 88, 0, []),
        ("Horizontal stabilizer", 358, 80,
         group("Flap hinge", "Elevator root.001")),
    ]:
        high = original(name)
        low = simplify(high, limit)
        if mirror:
            reflected.append(simplify(low.copy(), mirror))
        if details:
            high = joined([high] + [original(n) for n in details], name)
        pairs.append((low, high))

    drive = group("Nozzle jacket", "Core glow")
    profile = [(2.42, .497), (2.67, .538), (2.70, .508),
               (2.86, .502), (3.00, .461), (3.15, .416),
               (3.19, .392), (3.19, .334), (3.08, .30),
               (3.01, .21), (3.05, .083), (3.07, 0)]
    barrel = engines(material("Nozzle jacket"), profile)
    reflected.append(engines(material("Nozzle jacket"),
                             [profile[0], profile[6], profile[-1]], 16))
    pairs.append((barrel, joined([original(n) for n in drive], "Drives")))
    ring = engines(material("Turned lip.001"), [(2.69, .524), (2.71, .51)])
    parts = [ring, beacon(objects["Tail beacon"])]
    parts.extend(low for low, _ in pairs)
    used = SCREEN_TRIANGLES + sum(len(obj.data.loop_triangles)
                                  for obj in parts + reflected)
    body = simplify(shell, TRIANGLES - used)
    parts.append(body)
    pairs.append((body, skin))
    total = used + len(body.data.loop_triangles)
    if total > TRIANGLES:
        raise ValueError(f"Rosewing uses {total} triangles per frame. "
                         f"The limit is {TRIANGLES}.")
    ready = perf_counter()
    print(f"Rosewing mesh elapsed time {ready-start:.2f} s.")
    bake(pairs, destination / "rosewing-normal.png")
    print(f"Rosewing bake elapsed time {perf_counter()-ready:.2f} s.")
    return parts, reflected
