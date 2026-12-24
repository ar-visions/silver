"""Local surface coordinates shared by the two Blender exporters."""


def face_coordinates(points):
    bounds = [(min(axis), max(axis)) for axis in zip(*points)]

    def encode(p):
        # Three bytes fit exactly in one float.
        code = 0
        for i, (lo, hi) in enumerate(bounds):
            if hi - lo > 1e-5:
                t = (p[i] - lo) / (hi - lo)
                byte = round(255 * max(0, min(1, t)))
                code |= byte << (8 * i)
        return code

    return encode
