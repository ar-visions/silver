"""Run with blender -b --factory-startup -P europatrack/bake_palette.py."""

from math import cos, pi, sin
from pathlib import Path
import struct
import zlib

import bpy
import numpy as np
from mathutils.bvhtree import BVHTree


target = Path(__file__).resolve().parents[1] / 'europaplay/textures'
size, pad = 512, 16
pitch = .256 / (size - 2 * pad)
scene = bpy.data.scenes.new('Palette hardware')
bpy.context.window.scene = scene


def rounded(x, y, radius):
    for i, (u, v) in enumerate(((1, 1), (-1, 1), (-1, -1), (1, -1))):
        for j in range(17):
            angle = (i + j / 16) * pi / 2
            yield (u * (x - radius) + radius * cos(angle),
                   v * (y - radius) + radius * sin(angle))


def head(radius, hexagon):
    for i in range(96):
        angle = i * pi / 48
        r = radius
        if hexagon:
            r *= cos(pi / 6) / cos(angle % (pi / 3) - pi / 6)
        yield r * cos(angle), r * sin(angle)


def casting(name, centre, outline, rings):
    points, faces, finish = [], [], []
    for radius, z, tone, mask in rings:
        ring = list(outline(radius))
        start = len(points)
        count = len(ring)
        points.extend((centre[0] + x, centre[1] + y, z) for x, y in ring)
        if start:
            for i in range(count):
                a, b = start + i, start + (i + 1) % count
                faces.append((a - count, b - count, b, a))
                finish.append((tone, mask))
    faces.append(tuple(range(start, len(points))))
    finish.append((tone, mask))
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(points, [], faces)
    mesh.update()
    obj = bpy.data.objects.new(name, mesh)
    scene.collection.objects.link(obj)
    return points, faces, finish


def plate():
    # Only the gap between the two bevels is dark.
    gap, radius = .009, .063
    floor = -radius - .008
    corner = gap + radius + .027
    rings = [(-pad * pitch, floor, 16, 0), (gap, floor, 16, 0)]
    for i in range(25):
        a = i * pi / 48
        rings.append((gap + radius * (1 - cos(a)), radius * (sin(a) - 1),
                      153 + round(41 * sin(2 * a)), 0))
    return casting('Rolled edge', (.4, .4),
                   lambda d: rounded(.4 - d, .4 - d, corner - d), rings)


def screw():
    # The hex socket floor sits below the head.
    rings = [(.062, .0001, 135, 0), (.059, .001, 130, 0),
             (.055, .004, 198, 50), (.053, .004, 242, 80),
             (.049, .0003, 65, 100), (.045, .0002, 13, 230),
             (.043, .003, 60, 235), (.041, .006, 147, 240),
             (.038, .008, 197, 255), (.035, .009, 218, 255),
             (.023, .009, 158, 255), (.021, .008, 162, 255),
             (.018, .005, 81, 255), (.016, .0003, 31, 255),
             (.015, .0003, 11, 255)]
    return casting('Counterbore and hex socket', (.13, .13),
                   lambda r: head(r, r <= .023), rings)


def lamp():
    rings = [(0, 0, 153, 0), (.007, -.009, 78, 0),
             (.012, -.012, 21, 0), (.016, -.007, 35, 0),
             (.021, .002, 94, 0), (.025, .006, 181, 0),
             (.029, .007, 233, 0), (.033, .007, 182, 0),
             (.038, .004, 122, 0), (.043, -.005, 67, 0),
             (.051, -.023, 26, 0), (.062, -.025, 18, 0),
             (.068, -.021, 53, 0), (.073, -.016, 123, 15),
             (.078, -.013, 144, 172), (.084, -.012, 153, 255)]
    return casting('Lens and gasket', (.4, .4),
                   lambda d: rounded(.4 - d, .4 - d, .099 - d), rings)


def tread():
    rings = [(0, 0, 153, 0), (.004, .002, 171, 0),
             (.008, .002, 218, 0), (.012, -.001, 145, 0),
             (.017, -.011, 89, 0), (.021, -.017, 46, 0),
             (.026, -.019, 52, 0), (.03, -.019, 81, 0)]
    return casting('Grip groove', (.044, .4),
                   lambda d: rounded(.044 - d, .4 - d, .04 - d), rings)


def bake(*items):
    vertices, faces, values = [], [], []
    for points, polygons, finish in items:
        base = len(vertices)
        vertices.extend(points)
        faces.extend(tuple(i + base for i in face) for face in polygons)
        values.extend(finish)
    cast = BVHTree.FromPolygons(vertices, faces).ray_cast
    pixels = np.empty((size, size, 4), np.uint8)
    pixels[:] = (128, 128, 153, 0)
    for j in range(size):
        y = (j + .5 - pad) * pitch
        for i in range(size):
            x = (i + .5 - pad) * pitch
            hit, n, face, _ = cast((x, y, .1), (0, 0, -1))
            if hit is not None:
                pixels[j, i] = (round(128 + 127 * n.x),
                                round(128 + 127 * n.y), *values[face])
    return pixels


def chunk(kind, data):
    return (struct.pack('>I', len(data)) + kind + data
            + struct.pack('>I', zlib.crc32(kind + data)))


def write(path, pixels):
    # Keep all four channels linear, including zero alpha.
    h, w = pixels.shape[:2]
    header = struct.pack('>2I5B', w, h, 8, 6, 0, 0, 0)
    rows = b''.join(b'\0' + row.tobytes() for row in pixels)
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header)
                     + chunk(b'IDAT', zlib.compress(rows, 9))
                     + chunk(b'IEND', b''))
    print(path, w, 'by', h, 'pixels')


edge = plate()
sheet = np.vstack((np.hstack((bake(edge), bake(edge, screw()))),
                   np.hstack((bake(lamp()), bake(tread())))))
write(target / 'palette-normal.png', sheet)
