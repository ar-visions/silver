"""Build the Europa scenes or update the selections in the open file."""

from pathlib import Path
from math import radians
import os
import subprocess
import sys
import time
import xml.etree.ElementTree as ET
import zipfile

import bmesh
import bpy
from mathutils import Vector


SIDE = ("Road", "Road kerb", "Side lane", "Side kerb", "Plasma", "Wall")
COLUMNS = ["Centre"] + [s + k for s in ("Left ", "Right ") for k in SIDE]
SURFACES = ("base", "road", "lip", "kerb", "alternate", "plate",
            "plasma", "brace", "wall")
GUIDE = "Guide • edit the Bézier points"
GROUP = "Europa • follow the guide"
LENGTH = 32
COUNT = 24


def sections(path):
    with zipfile.ZipFile(path) as book:
        def read(name):
            return ET.fromstring(book.read(name))

        def text(element):
            return "".join(t.text or "" for t in element.iterfind(".//{*}t"))

        strings = []
        if "xl/sharedStrings.xml" in book.namelist():
            strings = [text(item) for item in read("xl/sharedStrings.xml")]
        sheets = read("xl/workbook.xml").find("{*}sheets")
        sheet = sheets.find("{*}sheet[@name='Sections']")
        if sheet is None:
            raise ValueError("The workbook needs a Sections sheet.")
        key = next(v for k, v in sheet.items() if k.endswith("}id"))
        links = read("xl/_rels/workbook.xml.rels")
        item = links.find(f"{{*}}Relationship[@Id='{key}']")
        name = item.get("Target")
        grid = read(name[1:] if name.startswith("/") else "xl/" + name)
        cells = {}
        for cell in grid.iterfind(".//{*}c"):
            value = cell.findtext("{*}v", "")
            if cell.get("r")[0] in "GM" and cell.find("{*}f") is not None:
                value = "Auto"
            elif cell.get("t") == "s":
                value = strings[int(value)]
            elif cell.get("t") == "inlineStr":
                value = text(cell)
            cells[cell.get("r")] = value.strip()
    rows = []
    for i in range(COUNT):
        row = i + 9
        if cells.get(f"B{row}") not in (str(i + 1), f"{i+1}.0"):
            raise ValueError(f"Sections B{row} must be section {i+1}.")
        parts = []
        for column in "CDEFGHIJKLMNO":
            cell = f"{column}{row}"
            name = cells.get(cell, "")
            if not name.isalpha():
                raise ValueError(f"Select a part in Sections {cell}.")
            parts.append(name)
        for column in "PR":
            cell = f"{column}{row}"
            value = cells.get(cell, "") or "0"
            try:
                degrees = float(value)
            except ValueError:
                raise ValueError(f"Enter degrees in Sections {cell}.") from None
            if not -90 <= degrees <= 90:
                raise ValueError(f"Sections {cell} must be from -90° to 90°.")
            parts.append(str(degrees))
        rows.append(",".join(parts))
    return ";".join(rows)


def generate(folder, layout=None):
    from shutil import which

    binary = folder.parent.parent.parent / "install/build/europatrack"
    if not binary.is_file() and which("silver"):
        binary = Path(which("silver")).resolve().with_name("europatrack")
    binary = Path(os.environ.get("EUROPA_GENERATOR", binary))
    if not binary.is_file():
        raise FileNotFoundError(
            "Run silver --build europatrack in the Silver project. "
            "For a moved file, set EUROPA_GENERATOR to the executable.")
    env = os.environ.copy()
    env.pop("EUROPA_ROWS", None)
    if layout is not None:
        env["EUROPA_ROWS"] = layout
    result = subprocess.run([str(binary)], text=True, env=env,
                            capture_output=True, timeout=15)
    if result.returncode:
        raise ValueError(result.stdout.strip() or result.stderr.strip())
    return iter(result.stdout.splitlines())


def arrangement(folder):
    lines = generate(folder, sections(folder / "Sections.xlsx"))
    plan = {}
    for line in lines:
        _, row, col, name = line.split()
        fit = [tuple(map(float, next(lines).split()[1:])) for _ in range(3)]
        if any(len(values) != 7 for values in fit):
            raise ValueError("Build europatrack with extension angles first.")
        plan[int(row), int(col)] = (name, fit)
    if set(plan) != {(i, k) for i in range(COUNT) for k in range(13)}:
        raise ValueError("Silver did not return all 312 pieces.")
    return plan


def subdivide(obj):
    modifier = obj.modifiers.new("Control cage", 'SUBSURF')
    modifier.subdivision_type = 'SIMPLE'
    modifier.levels = modifier.render_levels = 1
    modifier.show_only_control_edges = True
    modifier.show_in_editmode = True


def link(collection, name, data):
    obj = bpy.data.objects.new(name, data)
    collection.objects.link(obj)
    return obj


def palette(folder, scene):
    lines = generate(folder)
    groups = {}
    cars = {}
    for line in lines:
        tag, kind, size, span = line.split()
        if tag == "car":
            verts, faces, roles = [], [], []
            cars[kind] = (span, float(size), verts, faces, roles)
            continue
        n, count = int(size), int(span)
        start = len(verts)
        before = len(faces)
        verts.extend(tuple(map(float, next(lines).split()))
                     for i in range(n * count))
        faces.append(tuple(reversed(range(start, start + n))))
        for i in range(count - 1):
            ring = start + i * n
            for j in range(n):
                a, b = ring + j, ring + (j + 1) % n
                faces.append((a, b, b + n, a + n))
        faces.append(tuple(range(len(verts) - n, len(verts))))
        roles.extend([SURFACES.index(kind)] * (len(faces) - before))

    gap = 1.05
    left = (gap - sum(v[1] + gap for v in cars.values())) / 2
    for name, (slot, width, verts, faces, roles) in cars.items():
        if slot not in groups:
            group = bpy.data.collections.new(slot.title() + " parts")
            scene.collection.children.link(group)
            groups[slot] = group
        mesh = bpy.data.meshes.new("Car • " + name)
        mesh.from_pydata(verts, [], faces)
        mesh.attributes.new("surface_id", 'INT', 'FACE')
        mesh.attributes["surface_id"].data.foreach_set("value", roles)
        bm = bmesh.new()
        bm.from_mesh(mesh)
        bmesh.ops.recalc_face_normals(bm, faces=list(bm.faces))
        bm.to_mesh(mesh)
        bm.free()
        mesh.update()
        if slot == "middle":
            relative = mesh.attributes.new("rail_x", "FLOAT", "POINT")
            for value, vertex in zip(relative.data, mesh.vertices):
                x = vertex.co.x
                if abs(x - width / 2) <= 0.346:
                    value.value = x - width / 2
                else:
                    value.value = x if x < width / 2 else x - width
        inspection_colour(mesh)
        mesh["surface_names"] = ",".join(SURFACES)
        obj = link(groups[slot], name, mesh)
        obj.location.x = left
        obj["width_m"] = width
        obj["column_type"] = slot
        obj["palette_key"] = name
        obj.asset_mark()
        obj.asset_data.description = f"{slot.title()} • {width:g} m × 32 m"
        subdivide(obj)
        left += width + gap


def guide(scene):
    path = bpy.data.curves.new("Europa • 768 m", "CURVE")
    path.dimensions = '3D'
    path.resolution_u = 96
    path.twist_mode = 'Z_UP'
    spline = path.splines.new("BEZIER")
    coords = [(135, -44, 0), (139, 26, 0), (110, 88, 1),
              (47, 105, 4), (-22, 69, 6), (-92, 86, 4),
              (-143, 56, 0), (-140, -16, 0), (-86, -48, 0),
              (-32, -45, 1), (30, -95, 3), (99, -100, 2)]
    spline.bezier_points.add(len(coords) - 1)
    spline.use_cyclic_u = True
    for p, co in zip(spline.bezier_points, coords):
        p.co = co
        p.handle_left_type = p.handle_right_type = 'AUTO'
    obj = link(scene.collection, GUIDE, path)
    bpy.context.view_layer.update()
    factor = COUNT * LENGTH / spline.calc_length()
    for p, co in zip(spline.bezier_points, coords):
        p.co = Vector(co) * factor
    obj.hide_render = True
    obj.show_in_front = True
    obj.color = (0.1, 0.75, 1, 1)
    return obj


def bend_group():
    tree = bpy.data.node_groups.new(GROUP, 'GeometryNodeTree')
    tree.is_modifier = True

    def socket(label, kind, direction='INPUT'):
        return tree.interface.new_socket(name=label, in_out=direction,
                                         socket_type="NodeSocket" + kind)

    socket("Geometry", "Geometry", 'OUTPUT')
    socket("Geometry", "Geometry")
    socket("Guide", "Object")
    socket("Section", "Float")
    socket("Overlap", "Vector")
    socket("Panel", "Object")
    socket("Cropped", "Bool")
    for label in ("Entry", "Body", "Exit"):
        s = socket(label, "Vector")
        s.description = "Offset in metres, width scale, height scale"
        joint = socket(label + " joint", "Vector")
        joint.description = "Pivot X in metres, turn in degrees, open width in metres"

    def node(kind, label, x, y):
        n = tree.nodes.new(kind)
        n.location = (x * 220, y * 200)
        n.label = label
        n.width = 172
        return n

    def wire(src, n, port):
        if isinstance(src, (int, float, tuple)):
            n.inputs[port].default_value = src
        else:
            tree.links.new(src, n.inputs[port])

    def math(op, a, b, x, y, label=""):
        n = node('ShaderNodeMath', label, x, y)
        n.operation = op
        wire(a, n, 0)
        wire(b, n, 1)
        return n.outputs[0]

    def vec(op, a, b, x, y, label=""):
        n = node('ShaderNodeVectorMath', label, x, y)
        n.operation = op
        wire(a, n, 0)
        wire(b, n, 3 if op == 'SCALE' else 1)
        return n.outputs[0]

    def split(src, label, x, y):
        n = node('ShaderNodeSeparateXYZ', label, x, y)
        wire(src, n, 0)
        return n.outputs

    def blend(a, b, start, x, y, label):
        ramp = node('ShaderNodeMapRange', label, x, y)
        ramp.interpolation_type = 'SMOOTHSTEP'
        ramp.clamp = True
        wire(pos['Y'], ramp, 0)
        wire(start, ramp, 1)
        wire(start + LENGTH / 2, ramp, 2)
        mix = node("ShaderNodeMix", label, x + 1, y)
        mix.data_type = 'VECTOR'
        wire(ramp.outputs[0], mix, 0)
        wire(a, mix, 4)
        wire(b, mix, 5)
        return mix.outputs[1]

    feed = node("NodeGroupInput", "Silver section", -1, 1).outputs
    position = node('GeometryNodeInputPosition', "Straight car", -1, -1)
    pos = split(position.outputs[0], "Local metres", 0, -1)
    first = blend(feed["Entry"], feed["Body"], 0, 1, 0, "Entry to body")
    shape = blend(first, feed["Exit"], 16, 3, 0, "Body to exit")
    offset, width, height = split(shape, "Fit across track", 5, 0)
    fraction = math('DIVIDE', pos['Y'], LENGTH, 1, 2, "Within section")
    along = math('ADD', fraction, feed["Section"], 2, 2)
    factor = math('DIVIDE', along, COUNT, 3, 2, "Distance along loop")
    info = node("GeometryNodeObjectInfo", "Bézier guide", 3, 4)
    info.transform_space = 'RELATIVE'
    wire(feed["Guide"], info, 0)
    frame = node("GeometryNodeSampleCurve", "Track direction", 5, 3)
    frame.mode = 'FACTOR'
    wire(info.outputs["Geometry"], frame, "Curves")
    wire(factor, frame, "Factor")
    forward = frame.outputs["Tangent"]
    side = vec("CROSS_PRODUCT", forward, (0, 0, 1), 6, 3, "Level across X")
    unit = node("ShaderNodeVectorMath", "Right", 7, 3)
    unit.operation = 'NORMALIZE'
    wire(side, unit, 0)
    right = unit.outputs[0]
    up = vec('CROSS_PRODUCT', right, forward, 8, 3, "Up")
    span = math('MULTIPLY', pos["X"], width, 6, 0)
    x = math('ADD', span, offset, 7, 0, "Across track")
    floor = math('LESS_THAN', pos["Z"], -0.35, 5, -2, "Underside")
    scale = node("GeometryNodeSwitch", "Keep the base level", 6, -2)
    scale.input_type = 'FLOAT'
    wire(floor, scale, "Switch")
    wire(height, scale, "False")
    wire(1, scale, "True")
    level = math('MULTIPLY', pos["Z"], scale.outputs[0], 7, -2, "Height")
    begin, end, _ = split(feed["Overlap"], "Overlapping ends", 3, -4)
    gap = math('SUBTRACT', LENGTH, pos["Y"], 3, -5)
    head = math('SUBTRACT', begin, pos["Y"], 4, -4)
    tail = math('SUBTRACT', end, gap, 4, -5)
    bias = math('MAXIMUM', head, tail, 5, -4)
    bias = math('MAXIMUM', bias, 0, 6, -4)
    bias = math('MULTIPLY', bias, 0.0004, 7, -4, "Clear the other kerb")
    z = math('SUBTRACT', level, bias, 8, -2)
    rail = node("GeometryNodeInputNamedAttribute", "Rail profile", 7, -6)
    rail.data_type = "FLOAT"
    rail.inputs["Name"].default_value = "rail_x"
    ratio = math("DIVIDE", offset, -0.56, 6, -6)
    gauge = math("MINIMUM", ratio, 1, 7, -8, "Full rail width")
    delta = math("SUBTRACT", gauge, width, 8, -7)
    shift = math("MULTIPLY", delta, rail.outputs["Attribute"], 9, -6)
    x = math("ADD", x, shift, 9, -2, "Keep the rail centred")
    across = vec("SCALE", right, x, 9, 1)
    lift = vec("SCALE", up, z, 8, -1)
    delta = vec("ADD", across, lift, 10, 0)
    entering = blend(feed["Entry joint"], feed["Body joint"], 0,
                     2, -10, "Incoming hinge")
    joint = blend(entering, feed["Exit joint"], 16, 4, -10, "Outgoing hinge")
    pivot, angle, visible = split(joint, "Extension joint", 6, -10)
    ease = node("ShaderNodeMapRange", "Flat at overlap", 7, -10)
    ease.interpolation_type = 'SMOOTHSTEP'
    ease.clamp = True
    wire(visible, ease, "Value")
    wire(1.0, ease, "From Max")
    degrees = math('MULTIPLY', angle, ease.outputs[0], 8, -10)
    turn = math('MULTIPLY', degrees, radians(1), 9, -10, "Radians")
    origin = vec("SCALE", right, pivot, 11, -3, "Outside road kerb")
    rotate = node("ShaderNodeVectorRotate", "Extension about local Y", 12, 0)
    rotate.rotation_type = "AXIS_ANGLE"
    wire(delta, rotate, "Vector")
    wire(origin, rotate, "Center")
    wire(forward, rotate, "Axis")
    fixed = node("GeometryNodeInputNamedAttribute", "Joint only", 9, -8)
    fixed.data_type = 'FLOAT'
    fixed.inputs["Name"].default_value = "joint_fixed"
    direction = math("MULTIPLY", pivot, turn, 10, -10)
    rising = math("LESS_THAN", direction, 0, 11, -10)
    still = math("MULTIPLY", rising, fixed.outputs[0], 12, -8)
    moving = math("SUBTRACT", 1, still, 13, -8)
    wire(math("MULTIPLY", turn, moving, 14, -8), rotate, "Angle")
    point = vec("ADD", frame.outputs["Position"], rotate.outputs[0], 13, 1)
    place = node('GeometryNodeSetPosition', "Bend car", 14, 3)
    panel = node("GeometryNodeObjectInfo", "Partial panel", 6, 6)
    wire(feed["Panel"], panel, "Object")
    select = node("GeometryNodeSwitch", "Panel to use", 8, 5)
    select.input_type = "GEOMETRY"
    wire(feed["Cropped"], select, "Switch")
    wire(feed["Geometry"], select, "False")
    wire(panel.outputs["Geometry"], select, "True")
    source = node("GeometryNodeStoreNamedAttribute", "Source metres", 9, 5)
    source.data_type = 'FLOAT_VECTOR'
    source.domain = 'POINT'
    source.inputs["Name"].default_value = "part_m"
    wire(select.outputs[0], source, "Geometry")
    wire(position.outputs[0], source, "Value")
    wire(source.outputs[0], place, "Geometry")
    wire(point, place, "Position")
    mirrored = math("LESS_THAN", width, 0, 10, -1, "Left column")
    flip = node("GeometryNodeFlipFaces", "Left normals", 15, 3)
    wire(place.outputs[0], flip, "Mesh")
    wire(mirrored, flip, "Selection")
    output = node("NodeGroupOutput", "Track", 16, 3)
    wire(flip.outputs[0], output, "Geometry")
    return tree


def crop_volume(scene, widths):
    label = "Panel limits " + " ".join(f"{w:g}" for w in widths)
    if label in scene.objects:
        return scene.objects[label]

    def edge(y):
        a, b = widths[:2] if y < 16 else widths[1:]
        t = (y if y < 16 else y - 16) / 16
        t = min(1, max(0, t))
        return a + (b - a) * t * t * (3 - 2 * t)

    verts, faces = [], []
    for j in range(-1, 130):
        y = j * 0.25
        end = edge(y) + 0.0001
        n = len(verts)
        verts.extend([(-1, y, -1), (end, y, -1), (end, y, 1), (-1, y, 1)])
        if n:
            for i in range(4):
                a, b = n + i, n + (i + 1) % 4
                faces.append((a, b, b - 4, a - 4))
    faces.extend([(0, 1, 2, 3), (n+3, n+2, n+1, n)])
    mesh = bpy.data.meshes.new(label)
    mesh.from_pydata(verts, [], faces)
    mesh.update()
    obj = link(bpy.data.collections["Panel limits"], label, mesh)
    obj.hide_render = True
    obj.hide_set(True, view_layer=scene.view_layers[0])
    obj.display_type = 'WIRE'
    return obj


def trim_panel(scene, obj, name, fit):
    limits = tuple(v[3] for v in fit)
    if name not in ("Wide", "Arrow", "Apron") or min(limits) >= limits[1]:
        return None
    label = name + " crop " + " ".join(f"{v:g}" for v in limits)
    if label in scene.objects:
        panel = scene.objects[label]
        if panel.data != obj.data:
            panel.data = obj.data
        return panel
    mask = crop_volume(scene, limits)
    panel = link(bpy.data.collections["Panel limits"], label, obj.data)
    panel.hide_render = True
    panel.hide_set(True, view_layer=scene.view_layers[0])
    crop = panel.modifiers.new("Visible panel", "BOOLEAN")
    crop.operation = 'INTERSECT'
    crop.solver = 'EXACT'
    crop.use_self = True
    crop.object = mask
    subdivide(panel)
    return panel


def connector_mesh():
    mesh = bpy.data.meshes.new("Underside of the joint")
    # The ends tuck inside the adjoining 36 cm decks.
    section = [(-.012, -.008), (-.003, -.004), (.003, -.004),
               (.012, -.008), (.012, -.351), (.002, -.358),
               (-.002, -.358), (-.012, -.351)]
    n = len(section)
    verts = [(x, y, z) for y in range(LENGTH + 1) for x, z in section]
    faces = [tuple(reversed(range(n))), tuple(range(n*LENGTH, len(verts)))]
    for i in range(0, LENGTH*n, n):
        for j in range(n):
            a, b = i + j, i + (j+1) % n
            faces.append((a, b, b+n, a+n))
    mesh.from_pydata(verts, [], faces)
    fixed = mesh.attributes.new("joint_fixed", "FLOAT", "POINT")
    fixed.data.foreach_set("value", [float(x < 0) for x, y, z in verts])
    mesh.attributes.new("surface_id", "INT", "FACE")
    mesh["surface_names"] = ",".join(SURFACES)
    inspection_colour(mesh)
    mesh.update()
    return mesh


def apply(scene, layout, create):
    masters = {o["palette_key"]: o for o in bpy.data.scenes["Palette"].objects
               if "palette_key" in o}
    curve = scene["guide"]
    group = bpy.data.node_groups[GROUP]
    ports = {s.name: s.identifier for s in group.interface.items_tree
             if s.in_out == 'INPUT'}
    objects = {(o["section"] - 1, o["slot"]): o for o in scene.objects
               if "section" in o and "slot" in o}
    missing = set(name for name, fit in layout.values()) - masters.keys()
    if missing:
        raise ValueError("Missing palette objects " + ", ".join(missing))
    if not create and set(objects) != set(layout):
        raise ValueError("The section objects have changed. Check the slots.")
    if create:
        sleeve = connector_mesh()
        root = bpy.data.collections.new("Track • 24 sections")
        scene.collection.children.link(root)
        scene.collection.children.link(bpy.data.collections.new("Panel limits"))
    hinges = {(o["joint_section"] - 1, o["joint"]): o for o in scene.objects
              if "joint_section" in o and "joint" in o}
    for (row, col), (name, fit) in layout.items():
        key = f"{row+1:02} • {COLUMNS[col]} • {name}"
        mesh = masters[name].data
        if create:
            if col == 0:
                section = bpy.data.collections.new(f"Section {row+1:02}")
                root.children.link(section)
            obj = link(section, key, mesh)
            obj["section"] = row + 1
            obj["slot"] = col
            obj["column"] = COLUMNS[col]
            obj["palette_key"] = name
            subdivide(obj)
            modifier = obj.modifiers.new("Follow guide", 'NODES')
            modifier.node_group = group
        else:
            obj = objects[row, col]
            if obj.name != key:
                obj.name = key
            if obj.data != mesh:
                obj.data = mesh
                obj["palette_key"] = name
            modifier = next(m for m in obj.modifiers if m.type == 'NODES'
                            and m.node_group == group)
        vacant = fit[1][3] == 0
        if obj.hide_viewport != vacant or obj.hide_render != vacant:
            obj.hide_viewport = obj.hide_render = vacant
        panel = trim_panel(scene, obj, name, fit)
        if create or modifier[ports["Panel"]] != panel:
            modifier[ports["Cropped"]] = panel is not None
            modifier[ports["Panel"]] = panel
        parts = [(obj, modifier)]
        if col in (3, 9):
            if create:
                label = f"{row+1:02} • {COLUMNS[col]} joint"
                hinge = link(section, label, sleeve)
                hinge["joint_section"] = row + 1
                hinge["joint"] = col
                subdivide(hinge)
                follow = hinge.modifiers.new("Follow guide", 'NODES')
                follow.node_group = group
            else:
                hinge = hinges[row, col]
                follow = next(m for m in hinge.modifiers if m.type == 'NODES'
                              and m.node_group == group)
            hinge.hide_viewport = hinge.hide_render = vacant
            parts.append((hinge, follow))
        for part, mod in parts:
            if create or mod[ports["Guide"]] != curve:
                mod[ports["Guide"]] = curve
            overlap = [5.0 if name == "Rumble" and fit[k][3] == 0 else 0.0
                       for k in (0, 2)]
            mod[ports["Overlap"]] = (*overlap, 0.0)
            mod[ports["Section"]] = float(row)
            for port, value in zip(("Entry", "Body", "Exit"), fit):
                mod[ports[port]] = value[:3]
                mod[ports[port + " joint"]] = value[4:]
            part.update_tag()
    bpy.context.view_layer.update()


def inspection_colour(mesh):
    colours = ((.04, .054, .078), (.21, .27, .34), (.48, .55, .67),
               (.69, .091, .067), (.82, .845, .88), (.14, .17, .23),
               (.50, .32, .93), (.081, .13, .195), (.245, .31, .38))
    layer = mesh.color_attributes.new(name="Review", type="BYTE_COLOR",
                                      domain="CORNER")
    roles = mesh.attributes["surface_id"].data
    for face, role in zip(mesh.polygons, roles):
        colour = (*colours[role.value], 1)
        for index in face.loop_indices:
            layer.data[index].color = colour


def camera(collection, name, at, direction, lens, scale=0):
    data = bpy.data.cameras.new(name)
    obj = link(collection, name, data)
    obj.location = at
    obj.rotation_euler = Vector(direction).to_track_quat('-Z', 'Y').to_euler()
    data.passepartout_alpha = 1
    data.lens = lens
    data.clip_end = 1500
    data.display_size = 0.5
    if scale:
        data.type = 'ORTHO'
        data.ortho_scale = scale
    return obj


def track_views(scene):
    from bisect import bisect
    from math import sin, cos

    views = bpy.data.collections.new("Review • frames 1 to 6")
    scene.collection.children.link(views)
    graph = bpy.context.evaluated_depsgraph_get()
    path = scene["guide"].evaluated_get(graph)
    points = [v.co.copy() for v in path.to_mesh().vertices]
    path.to_mesh_clear()
    points.append(points[0])
    lengths = [0]
    for a, b in zip(points, points[1:]):
        lengths.append(lengths[-1] + (b - a).length)

    def point(at):
        d = at % lengths[-1]
        j = bisect(lengths, d)
        f = (d - lengths[j-1]) / (lengths[j] - lengths[j-1])
        return points[j-1].lerp(points[j], f)

    def shot(name, at, x, h, pitch, yaw, lens):
        t = (point(at + 0.5) - point(at - 0.5)).normalized()
        r = t.cross(Vector((0, 0, 1))).normalized()
        up = r.cross(t)
        p, a = radians(pitch), radians(yaw)
        look = (t * cos(a) - r * sin(a)) * cos(p) - up * sin(p)
        return camera(views, name, point(at) + x * r + h * up, look, lens)

    cameras = [
        shot("Two banked extensions", 89, 9, 17, 37, 30, 29),
        shot("Side lane", 88.76, 8.43, 1.82, 14.7, 1.1, 22.4),
        shot("Centre channel", 304, 0, 1.32, 11.8, 1.3, 23.5),
        shot("Side lane exit", 205, -4, 9, 32, -32, 31),
        camera(views, "Complete loop", (140, -350, 430),
               (-140, 350, -430), 45, 382),
        shot("Flat middle and two hinges", 101, 0, 2.5, 5, 7, 19)]
    for i, obj in enumerate(cameras, 1):
        scene.timeline_markers.new(obj.name, frame=i).camera = obj
    scene.frame_end = len(cameras)
    scene.camera = cameras[0]


def palette_view(scene):
    labels = bpy.data.collections.new("Part labels")
    scene.collection.children.link(labels)
    for obj in tuple(scene.objects):
        font = bpy.data.curves.new(obj.name + " label", "FONT")
        font.body = obj.name
        font.size = 0.53
        font.align_x = 'CENTER'
        font.align_y = 'CENTER'
        label = link(labels, obj.name + " label", font)
        label.location = (obj.location.x + obj["width_m"] / 2, -1.1, 0)
        label.rotation_euler.x = 0.9
        label.hide_select = True
    scene.camera = camera(labels, "Palette overview", (0, -28, 35),
                          (0, 43.8, -35), 45, 45)


def studio(shading):
    shading.light = 'STUDIO'
    shading.studio_light = 'paint.sl'
    shading.color_type = 'VERTEX'
    shading.background_type = 'WORLD'
    shading.show_cavity = True
    shading.cavity_type = 'BOTH'
    shading.curvature_ridge_factor = 1.05
    shading.curvature_valley_factor = 1.25
    shading.cavity_ridge_factor = 1.6
    shading.cavity_valley_factor = 1.45
    shading.show_shadows = True
    shading.shadow_intensity = 0.34


def presentation(scene, library):
    track_views(scene)
    palette_view(library)
    for target in (scene, library):
        target.render.engine = "BLENDER_WORKBENCH"
        target.render.resolution_x = 1672
        target.render.resolution_y = 941
        target.render.resolution_percentage = 100
        target.world = bpy.data.worlds.new(target.name + " backdrop")
        target.world.color = (.015, .021, .036)
        target.view_settings.view_transform = 'Standard'
        target.display.render_aa = '8'
        target.display.matcap_ssao_distance = 0.56
        target.display.matcap_ssao_samples = 32
        studio(target.display.shading)
    for screen in bpy.data.screens:
        for area in screen.areas:
            if area.type != 'VIEW_3D':
                continue
            space = area.spaces.active
            if space.shading.type == "SOLID":
                studio(space.shading)
            space.clip_end = 1600
            view = space.region_3d
            view.view_distance = 230
            view.view_rotation = (1, 0, 0, 0)
            view.view_perspective = 'ORTHO'
            if screen.name == 'Layout':
                view.view_perspective = 'CAMERA'
                view.view_camera_zoom = 16
                space.overlay.show_overlays = False
    obj = scene["guide"]
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)


def create_scenes(folder, plan):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.name = "Europa"
    library = bpy.data.scenes.new("Palette")
    palette(folder, library)
    scene["guide"] = guide(scene)
    bend_group()
    apply(scene, plan, True)
    presentation(scene, library)
    return scene


def main():
    start = time.perf_counter()
    create = bpy.app.background and "--create" in sys.argv
    if create:
        folder = Path(__file__).resolve().parent / "outputs" / "europa"
    else:
        folder = Path(bpy.data.filepath).parent
    plan = arrangement(folder)
    if create:
        scene = create_scenes(folder, plan)
        text = bpy.data.texts.new("Refresh.py")
        text.write(Path(__file__).read_text())
        text.cursor_set(0, character=0)
        for area in bpy.data.screens["Scripting"].areas:
            if area.type == "TEXT_EDITOR":
                area.spaces.active.text = text
        bpy.context.preferences.filepaths.save_version = 0
        bpy.ops.wm.save_as_mainfile(filepath=str(folder / "Europa.blend"),
                                    compress=True)
    else:
        if bpy.context.mode != 'OBJECT':
            raise ValueError("Return to Object Mode before changing parts.")
        apply(bpy.data.scenes["Europa"], plan, False)
    elapsed = time.perf_counter() - start
    print(f"Europa placed {len(plan)} pieces. Elapsed time {elapsed:.3f} s.")


if __name__ == "__main__":
    main()
