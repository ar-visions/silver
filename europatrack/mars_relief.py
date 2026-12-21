"""Generate the Valles Marineris terrain fields in metres."""

from pathlib import Path

import numpy as np
from PIL import Image


textures = Path(__file__).resolve().parents[1] / "europaplay/textures"


def smooth(t):
    t = np.clip(t, 0, 1)
    return t * t * (3 - 2 * t)


class Field:
    def __init__(self, seed, width, height, step):
        self.rng = np.random.default_rng(seed)
        self.step = step
        self.width = width
        self.height = height
        self.x = np.arange(0, width, step, dtype="f")[None, :]
        self.y = np.arange(0, height, step, dtype="f")[:, None]

    def noise(self, width, height=None, dx=0, dy=0):
        # Whole cycles keep height and slope periodic.
        cols = round(self.width / width)
        rows = round(self.height / (height or width))
        grid = self.rng.random((rows, cols), dtype="f") * 2 - 1
        x = (self.x + dx) * (cols / self.width)
        y = (self.y + dy) * (rows / self.height)
        u = smooth(x - np.floor(x))
        v = smooth(y - np.floor(y))
        i = np.floor(x).astype("i") % cols
        j = np.floor(y).astype("i") % rows
        right = (i + 1) % cols
        bottom = (j + 1) % rows
        a = grid[j, i] * (1 - u) + grid[j, right] * u
        b = grid[bottom, i] * (1 - u) + grid[bottom, right] * u
        return a * (1 - v) + b * v

    def gullies(self, z, wind):
        rows, cols = z.shape
        # Spread each cell's load down the fall line.
        def blur(h, step):
            return (2*h + np.roll(h, step, -1) + np.roll(h, -step, -1))/4

        slope = blur(blur(z, 2), 4)
        cross = np.roll(slope, 2, 1) - np.roll(slope, -2, 1)
        drift = 0.91 * np.tanh(1.34 * cross + wind)
        load = np.ones(cols, dtype="f")
        cuts = np.empty_like(z)
        # Start a second tile above the seam.
        for i in range(-rows, rows):
            right = load * np.maximum(drift[i], 0)
            left = load * np.maximum(-drift[i], 0)
            load += np.roll(left, -1) + np.roll(right, 1) - right - left
            load = 0.972 * blur(load, 1) + 0.028
            cuts[i] = load
        cut = blur(blur(cuts, 2), 1)
        valley = blur(blur(blur(cut, 3), 6), 12)
        return np.log1p(cut) + 1.72 * np.log1p(valley)

    def relief(self, name, z, span):
        # Only the mesh carries the longest slopes.
        z -= z.mean()
        shade = np.zeros_like(z)
        low = z
        for step in (1, 2, 4, 8, 16, 32, 64):
            mean = sum(np.roll(low, shift, axis)
                       for axis in (0, 1) for shift in (-step, step)) / 4
            shade += (low - mean) / (step * self.step)
            low = (low + mean) * 0.5
            if step == 32:
                detail = z - low

        def slope(axis):
            return (np.roll(detail, 1, axis) - np.roll(detail, -1, axis)
                    ) / (2 * self.step)

        # Check the horizon in four directions.
        sky = np.zeros_like(z)
        for axis in (0, 1):
            for sign in (-1, 1):
                horizon = np.zeros_like(z)
                for step in (2, 5, 11, 23, 43, 83):
                    rise = np.roll(z, sign * step, axis) - z
                    horizon = np.maximum(horizon, rise / (step*self.step))
                sky += np.arctan(horizon) / (2 * np.pi)
        cavity = 0.73 - 0.57 * sky + 0.18 * shade
        channels = (0.5 + 0.28 * slope(1), 0.5 + 0.28 * slope(0),
                    0.5 + z / span, cavity)
        data = np.stack(channels, axis=-1)
        data = np.rint(255 * np.clip(data, 0, 1)).astype("uint8")
        Image.fromarray(data).save(textures / f"mariner-{name}.png")


def walls():
    field = Field(714, 512, 256, 0.25)
    noise = field.noise
    # The gullies fork where the rock changes resistance.
    bend = 31 * noise(128, 124) + 9 * noise(43, 82)
    strata = 6 * noise(103, 92) + 1.3 * noise(26, 40)
    face = noise(53, 106, bend, strata)
    split = bend + 7 * face + 1.7 * noise(16, 37, bend)
    z = 6.7 * face
    z += 4.6 * noise(27, 85, split)
    for width, length, depth in ((26, 96, 6.8), (12, 51, 3.7),
                                 (5, 31, 1.75), (2.4, 17, 0.65),
                                 (1, 5, 0.18)):
        fold = noise(width, length, split, strata)
        gully = 1 - smooth(abs(fold) / 0.56)
        z -= depth * gully * (0.57 + 0.4 * face)
        split = split + width * 0.11 * fold
    veins = field.gullies(z, 0.9 * noise(55, 45) + 0.7 * noise(8, 19))
    strata += 1.3 * noise(13, 17, split)
    ledge = smooth(0.6 + 0.94 * noise(28, 14, split, strata))
    z -= (1.37 + ledge * 0.93) * (veins - 1.7)
    z += 2.25 * noise(12, 17, split, strata) * ledge
    fault = noise(17, 2.8, split, strata)
    z += (0.12 + 0.44 * ledge) * fault
    z += 0.14 * noise(4, 1.5, split, strata)
    z += 0.27 * noise(1.3, 2.4) + 0.096 * noise(0.62, 0.95)
    field.relief("walls", z, 40)


def talus():
    field = Field(379, 160, 160, 0.15625)
    noise = field.noise
    warp = 5 * noise(26) + 0.8 * noise(5)
    sand = smooth(0.51 + 0.8 * noise(34, 54, warp))
    z = 1.3 * noise(20, 30, warp) + 0.47 * noise(8, 6, warp)
    z += sand * 0.19 * noise(1.9, 14, warp * 0.35)
    # Fields of broken rock thin out into smooth drift.
    for width, height in ((6, 2.1), (2.8, 0.88), (1.1, 0.39),
                          (0.55, 0.13)):
        block = noise(width, width * 0.86, warp * 0.22)
        flank = smooth((block - 0.22) * 1.37)
        z += (1 - sand * 0.87) * height * (flank + 0.24 * block)
    # The sand buries small stones on each fan.
    y, x = np.indices((37, 37)) - 18
    for _ in range(3400):
        i, j = field.rng.integers(0, z.shape)
        if field.rng.random() < sand[i, j]:
            continue
        size = 2 + 14 * field.rng.random()**3
        radius = np.hypot(x + y*field.rng.uniform(-0.5, 0.5),
                          y*field.rng.uniform(1, 1.6))
        stone = smooth((1 - radius / size) * 1.28)
        z[(y+i) % z.shape[0], (x+j) % z.shape[1]] += 0.083 * size * stone
    z += 0.07 * noise(0.36) + 0.024 * noise(0.18)
    field.relief("talus", z, 10)


def basin():
    field = Field(2149, 4096, 4096, 2)
    noise = field.noise
    x = field.x - 2048
    y = field.y - 2048
    bend = 57 * noise(281, 417) + 14 * noise(69, 133)
    reach = 38 * noise(95, 186) + 7 * noise(31, 63)
    u = x - 86 - 143 * np.sin(y / 392) + bend
    v = y + 0.32 * x + reach
    silt = noise(124, 208, reach, bend)
    z = -404 + 24 * noise(420) + 10 * silt + 3 * noise(39)
    # Leave detached remnants in the wash.
    ledge = np.hypot(u / 188, (v + 175) / 975)
    ledge = np.minimum(ledge, np.hypot((u + 460) / 148,
                                      (v + 918) / 359))
    ledge = np.minimum(ledge, np.hypot((u - 274) / 196,
                                      (v - 1100) / 385))
    ledge += 0.12 * noise(68, 110, reach) + 0.05 * noise(35)
    crest = 120 + 36 * noise(215) + 21 * silt
    z += crest * (0.68 * smooth((1.15 - ledge) / 0.48)
                  + 0.32 * smooth((1.69 - ledge) / 0.97))
    z += 19 * smooth((0.65 - ledge) / 0.12)
    skirts = smooth((1.82 - ledge) / 0.68)
    fissures = abs(noise(56, 18, 0.31 * reach, 0.27 * bend))
    z -= skirts * (24 * fissures + 10 * noise(24, 13))
    apron = smooth((abs(x + bend) - 435) / 664)
    ribs = abs(noise(95, 32, bend, reach * 0.43))
    z += apron * (90 + 48 * noise(251) - 30 * ribs)
    z -= 32 * smooth(1 - abs(u + 316 + 75 * silt) / 131)
    rubble = smooth(0.39 + 1.42 * noise(139, 267, bend))
    z += rubble * (15 * noise(19, 16, reach * 0.24)
                   + 5 * noise(11) + 31 * abs(noise(51, 43)))
    islands = smooth((noise(54, 78, bend, reach) - 0.52) / 0.42)
    z += islands * (17 + 24 * rubble)
    z -= 52 * smooth((541 - np.hypot(x + 500, y - 1000)) / 266)
    assert z.min() > -550 and z.max() < -125
    data = np.rint((z + 550) * (65535 / 425)).astype("uint16")
    Image.fromarray(data).save(textures / "mariner-basin.png")


if __name__ == "__main__":
    walls()
    talus()
    basin()
