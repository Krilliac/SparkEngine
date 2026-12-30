"""Author Ashveil, an original vaulted sanctuary for SparkGameARPG.

Use Python 3.11 or later with an empty output directory. No input assets,
fonts or third-party libraries. Metres, +Y up. The module's Plane.obj sits
at Y=0. Stone and inlays are non-colliding relief in the first 2 cm.
"""

import argparse
import math
from collections import defaultdict
from itertools import pairwise
from pathlib import Path
from random import Random

TAU = 2 * math.pi


def add(a, b):
    return tuple(u + v for u, v in zip(a, b))


def sub(a, b):
    return tuple(u - v for u, v in zip(a, b))


def mul(a, k):
    return tuple(u * k for u in a)


def mix(a, b, t):
    return add(a, mul(sub(b, a), t))


def normal(a):
    return mul(a, 1 / math.hypot(*a))


def cross(a, b):
    x, y, z = a
    u, v, w = b
    return y * w - z * v, z * u - x * w, x * v - y * u


def polar(a, r, y):
    return math.sin(a) * r, y, math.cos(a) * r


UP = (0, 1, 0)


class Frame:
    def __init__(self, point, yaw=0, grade=0):
        self.p = point
        self.u = polar(yaw + math.pi / 2, 1, 0)
        self.v = polar(yaw, 1, grade)

    def __call__(self, x, y, z):
        return add(self.p, add((0, y, 0), add(mul(self.u, x), mul(self.v, z))))


def fmt(number):
    return f"{number:.5f}".rstrip("0").rstrip(".") if abs(number) >= 0.000005 else "0"


PALETTE = {
    "soot": "101020",
    "ink": "181327",
    "shale": "25223a",
    "basalt": "272639",
    "night": "161729",
    "blue": "1a273b",
    "silver": "84798b",
    "violet": "422c58",
    "bronze": "95643e",
    "vein": "59494c",
    "gold": "db9951",
    "ember": "ff7345",
    "candle": "ffde80",
    "glint": "fff5bf",
    "wax": "c47945",
    "rose": "da495a",
    "blood": "681c3b",
    "wine": "481633",
    "crimson": "9d2946",
    "coral": "ff5345",
    "scarlet": "d33337",
    "helm": "242137",
    "ocean": "223e59",
    "jade": "1c766f",
    "opal": "68dacc",
    "halo": "73f7ff",
    "moon": "efeaff",
    "amethyst": "8451a0",
    "quartz": "f4b3b6",
    "pearl": "ffa573",
    "pillar": "2b2942",
    "column": "423551",
    "border": "685365",
    "curve": "4b415c",
    "cap": "66566e",
    "bluegrey": "35364c",
    "tile0": "303046",
    "tile1": "36364d",
    "tile2": "2a2f42",
    "tile3": "323247",
    "tile4": "30344a",
    "tile5": "34314b",
    "carpet": "3c1633",
    "regal": "612145",
    "slab": "211f34",
    "dark": "111225",
    "floor": "312642",
    "dusk": "563162",
    "plum": "452454",
    "abyss": "100c21",
    "steel": "39405e",
    "frost": "7495b5",
    "spirit": "507294",
    "accent": "bf944f",
    "blush": "c6798a",
    "sea": "1e4652",
    "jewel": "45dbc9",
    "moss": "435644",
    "forest": "18333a",
    "emberglass": "fc9a55",
}


class Model:
    def __init__(self, name):
        self.name = name
        self.points = {}
        self.normals = {}
        self.batches = defaultdict(list)

    @staticmethod
    def index(table, point):
        key = tuple(round(v, 5) or 0 for v in point)
        return table.setdefault(key, len(table) + 1)

    def tri(self, color, a, b, c):
        n = cross(sub(b, a), sub(c, a))
        if math.hypot(*n) < 1.0e-6:
            raise ValueError((self.name, color, a, b, c))
        ni = self.index(self.normals, normal(n))
        vertices = []
        for p in (a, b, c):
            vertices.append(f"{self.index(self.points, p)}//{ni}")
        self.batches[color].append("f " + " ".join(vertices))

    def quad(self, color, a, b, c, d):
        self.tri(color, a, b, c)
        self.tri(color, a, c, d)

    def pad(self, color, frame, x, y, z, width, length):
        a, b = x - width * 0.5, x + width * 0.5
        c, d = z - length * 0.5, z + length * 0.5
        self.quad(color, frame(a, y, c), frame(a, y, d), frame(b, y, d), frame(b, y, c))

    def block(self, color, frame, x, y, z, w, h, d):
        p = frame(x, y, z)
        self.solid(color, p, mul(frame.u, w / 2), (0, h / 2, 0), mul(frame.v, d / 2))

    def solid(self, color, p, u, v, w):
        a, b, c, d, e, f, g, h = [
            add(p, add(mul(u, x), add(mul(v, y), mul(w, z))))
            for y in (-1, 1)
            for x, z in ((-1, -1), (-1, 1), (1, 1), (1, -1))
        ]
        for side in ((a, d, c, b), (e, f, g, h), (a, b, f, e), (b, c, g, f), (c, d, h, g), (d, a, e, h)):
            self.quad(color, *side)

    def beam(self, color, a, b, width, depth=None):
        w = normal(sub(b, a))
        u = normal(cross((1, 0, 0) if abs(w[1]) > 0.97 else UP, w))
        v = cross(w, u)
        self.solid(color, mix(a, b, 0.5), mul(u, width / 2), mul(v, (depth or width) / 2), mul(sub(b, a), 0.5))

    def cone(self, base, r, h, colors, sides=5, angle=0):
        peak = add(base, (0, h, 0))
        rim = [add(base, polar(angle + i * TAU / sides, r, 0)) for i in range(sides)]
        for i, p in enumerate(rim):
            self.tri(colors[i % len(colors)], rim[i - 1], p, peak)

    def save(self, directory):
        intro = "# Ashveil | SparkGameARPG | tools/art/author_ashveil.py"
        obj = [intro, f"mtllib {self.name}.mtl", "o " + self.name]
        for token, table in (("v", self.points), ("vn", self.normals)):
            obj.extend(token + " " + " ".join(map(fmt, item)) for item in table)
        mtl = [intro]
        for color, faces in sorted(self.batches.items()):
            obj.append("usemtl " + color)
            obj.extend(faces)
            values = [fmt(n / 255) for n in bytes.fromhex(PALETTE[color])]
            mtl += ["newmtl " + color, "Kd " + " ".join(values), "d 1", "illum 1"]
        for ext, data in (("obj", obj), ("mtl", mtl)):
            (directory / f"{self.name}.{ext}").write_bytes(("\n".join(data) + "\n").encode("ascii"))
        print(
            self.name,
            len(self.points),
            "vertices",
            sum(map(len, self.batches.values())),
            "triangles",
            len(self.batches),
            "ranges",
        )


ERA = Frame((0, 0, 0))


def rings(m, p, profile, n=8, angle=0):
    """Turn a small solid, each tuple is height, outer radius, colour below this lip."""
    rows = []
    for y, r, c in profile:
        row = [add(p, polar(angle + i * TAU / n, r, y)) for i in range(n)]
        if rows:
            bottom = rows[-1]
            for i in range(n):
                m.quad(c, bottom[i - 1], bottom[i], row[i], row[i - 1])
        rows.append(row)
    for i in range(n):
        m.tri(profile[-1][2], add(p, (0, profile[-1][0], 0)), row[i - 1], row[i])


def annulus(m, color, p, inside, outside, n=32, every=1, alpha=0):
    for i in range(0, n, every):
        a, b = alpha + i * TAU / n, alpha + (i + 1) * TAU / n
        m.quad(
            color,
            add(p, polar(a, inside, 0)),
            add(p, polar(a, outside, 0)),
            add(p, polar(b, outside, 0)),
            add(p, polar(b, inside, 0)),
        )


def tile(m, color, x, z, y, size, cut):
    # Clockwise in floor coordinates, beveled corners expose the slate below.
    a = size * 0.5
    b = a - cut
    rim = [(-a, -b), (-a, b), (-b, a), (b, a), (a, b), (a, -b), (b, -a), (-b, -a)]
    verts = [(x + u, y, z + v) for u, v in rim]
    for i in range(2, len(verts)):
        m.tri(color, verts[0], verts[i - 1], verts[i])


def dial(m, x, z, r, color):
    f = Frame((x, 0, z))
    n = 32
    for j in range(n):
        m.tri(
            "night",
            f(0, 0.011, 0),
            add(f.p, polar(j * TAU / n, r, 0.011)),
            add(f.p, polar((j + 1) * TAU / n, r, 0.011)),
        )
    for rel, width, c, step in (
        (1, 0.055, "bronze", 1),
        (0.91, 0.022, "accent", 1),
        (0.80, 0.044, color, 2),
        (0.66, 0.016, "border", 1),
    ):
        annulus(m, c, f(0, 0.014, 0), r * (rel - width), r * rel, n, step)
    for j in range(8):
        side = Frame((x, 0, z), j * TAU / 8)
        m.quad(
            color,
            side(0, 0.017, 0.59 * r),
            side(-0.072 * r, 0.017, 0.86 * r),
            side(0, 0.017, 1.105 * r),
            side(0.072 * r, 0.017, 0.86 * r),
        )


def paving(models):
    m = Model("pavement")
    rng = Random(501)
    # Match the existing slab [-16,16] x [-27,9] and the aisle centred on X=0.
    for i in range(16):
        for j in range(18):
            x, z = i * 2 - 15, j * 2 - 26
            color = "tile" + str(rng.randint(0, 5))
            tile(m, color, x, z, 0.006, 1.955, 0.15)
            if i and j:
                f = Frame((x - 1, 0, z - 1), TAU / 8)
                m.pad("bronze" if i % 2 == 0 and j % 2 == 0 else "border", f, 0, 0.008, 0, 0.135, 0.135)
            if rng.random() < 0.32:
                f = Frame((x, 0, z), rng.choice((0, TAU / 4, TAU / 2)))
                m.tri("basalt", f(0.97, 0.008, 0.34), f(0.97, 0.008, 0.2), f(0.22, 0.008, -0.05))
    for side in (-1, 1):
        f = ERA
        for edge in (1.85, 7.75, 14.9):
            m.pad("slab", f, edge * side, 0.009, -9, 0.57, 35.94)
            m.pad("bronze", f, (edge + 0.175) * side, 0.012, -9, 0.083, 35.94)
            m.pad("vein", f, (edge - 0.175) * side, 0.012, -9, 0.07, 35.94)
            for i in range(17):
                z = i * 2 - 25
                k = Frame((edge * side, 0, z), TAU / 8)
                m.pad("accent" if i % 2 == 0 else "border", k, 0, 0.013, 0, 0.22, 0.22)
        for z in (-24.2, 6.6):
            m.pad("slab", f, side * 4.75, 0.0095, z, 5.3, 0.53)
            m.pad("bronze", f, side * 4.75, 0.011, z, 5.3, 0.08)
        for x, z in ((3.5, 0.4), (3.2, -13)):
            # Dark inlaid seats give existing braziers a warm footprint.
            for r, c, h in ((1.21, "slab", 0.009), (0.94, "vein", 0.010), (0.69, "bronze", 0.012)):
                tile(m, c, x * side, z, h, 2 * r, 0.53 * r)
    dial(m, 0, 0, 1.48, "opal")
    dial(m, 0, -4.5, 1.44, "coral")
    dial(m, 0, -10.5, 2.38, "amethyst")
    for x, z, r in ((-5.6, -7.4, 1.38), (5.9, -8.7, 1.22), (8, 2, 2.61)):
        annulus(m, "accent", (x, 0.016, z), r, r + 0.13, 32)
    for x, z in ((-4, -3), (4, -3.5), (-4.6, -10), (3.5, -11)):
        annulus(m, "border", (x, 0.015, z), 0.64, 0.76, 12)
    for s in (-1, 1):
        for j in range(22):
            x, z = 1.25 * s, j * 1.46 - 24.5
            if min(abs(z - v) for v in (0, -4.5, -10.5)) < 1.6:
                continue
            m.pad("gold", Frame((x, 0, z), TAU / 8), 0, 0.012, 0, 0.18, 0.18)
    # Fill the void below the intact slab with a sunken basalt plinth.
    for depth, w, h, c in (
        (-0.32, 32.65, 0.52, "pillar"),
        (-0.72, 33.5, 0.31, "border"),
        (-2, 34.2, 2.25, "slab"),
        (-3.1, 35, 0.28, "bronze"),
        (-9, 36, 11.5, "soot"),
    ):
        m.block(c, ERA, 0, depth, -9, w, h, w + 4)
    for x in (-12, -6, 0, 6, 12):
        for i in range(8):
            m.block(
                "basalt" if i % 2 == 0 else "pillar", ERA, x, -0.24 - i * 0.29, 9.3 + i * 0.54, 5.95, 0.42, 0.64
            )
    m.save(models)


def arch(f, m, x0, r, y, z, color, depth=0.36, width=0.46):
    """Two dressed ribs meet at the raised tip of a pointed arch."""
    for side in (-1, 1):

        def rib(i, sign=side):
            return f(x0 + sign * r * (1 - (i / 7) ** 2), y + 1.47 * r * (i / 7) ** 0.9, z)

        for i in range(7):
            m.beam(color if i != 6 else "bronze", rib(i), rib(i + 1), depth, width)
        m.block("border", f, x0 + r * side, y / 2, z, width, y, depth)


def buttress(m, f, x, z, h, r):
    rings(
        m,
        f(x, 0, z),
        [
            (-1.2, 1.24 * r, "shale"),
            (0.16, 1.24 * r, "shale"),
            (0.45, 1.11 * r, "cap"),
            (1.1, 1.11 * r, "slab"),
            (1.18, 0.95 * r, "bronze"),
            (1.43, 0.91 * r, "border"),
            (h - 1, 0.78 * r, "pillar"),
            (h - 0.6, 1.06 * r, "column"),
            (h - 0.18, 1.1 * r, "bronze"),
            (h, 0.99 * r, "border"),
        ],
    )
    m.cone(f(x, h, z), 1.1 * r, 2 * r, ("basalt", "shale", "column", "night"), 8)
    m.cone(f(x, h + 1.83 * r, z), 0.22 * r, 1.14 * r, ("bronze", "accent"), 5)
    for s in (-1, 1):
        m.block("curve", f, x + s * 0.35 * r, h * 0.52, z + 0.70 * r, 0.15 * r, h - 2.2, 0.28 * r)
        m.block("bronze", f, x + s * 0.35 * r, h * 0.52, z + 0.86 * r, 0.075 * r, h - 2.72, 0.07 * r)


def banner(m, f, x, h, z):
    w = 1.74
    m.beam("gold", f(x - w * 0.68, h, z), f(x + w * 0.68, h, z), 0.15)
    for s in (-1, 1):
        m.beam("bronze", f(x + s * 0.89, h + 0.39, z - 1), f(x + s * 0.89, h, z), 0.069)
    for j in range(5):
        left = w * (-0.5 + j / 5)
        right = left + w / 5
        q = lambda t, v: f(x + t, h - v, z + 0.18 * math.sin(4 * t) + 0.04 * v)
        bottom = lambda t: 4.86 - 1.45 * abs(t)
        pts = (q(left, 0), q(left, bottom(left)), q(right, bottom(right)), q(right, 0))
        m.quad("wine" if j == 1 else "blood" if j in (2, 4) else "crimson", *pts)
        m.quad(
            "gold",
            q(left, bottom(left)),
            q(left, bottom(left) + 0.11),
            q(right, bottom(right) + 0.11),
            q(right, bottom(right)),
        )
    for side in (-1, 1):
        m.beam("accent", f(x, h - 1.3, z + 0.4), f(x + side * 0.5, h - 2.15, z + 0.4), 0.10)
        m.beam("accent", f(x, h - 3.25, z + 0.4), f(x + side * 0.5, h - 2.15, z + 0.4), 0.10)
    m.beam("pearl", f(x, h - 0.9, z + 0.41), f(x, h - 3.73, z + 0.41), 0.09)


def vault(models):
    m = Model("ambulatory")
    # Raised galleries beyond the back and west edges. Front cutaway keeps all actors in sight.
    for f in (Frame((0, 0, -27.9)), Frame((-16.9, 0, -9), TAU / 4)):
        m.block("soot", f, 0, -1.05, -1, 37, 1.98, 6)
        for j in range(-3, 4):
            h = 6.7 if abs(j) < 2 else 5.3
            x = j * 5.7
            arch(f, m, x, 2.62, h, -0.54, "pillar", 1.08, 0.82)
            arch(f, m, x, 2.45, h, -0.04, "curve", 0.45, 0.22)
            arch(f, m, x, 2.24, h - 0.1, -0.22, "bronze", 0.17, 0.09)
            m.block("shale", f, x, 0.42, -1, 5.66, 0.94, 2.1)
            m.block("cap", f, x, 1, -0.86, 5.66, 0.19, 2.55)
            for k in range(4):
                m.block("curve", f, x + k * 0.95 - 1.425, 1.57, -0.8, 0.29, 1.11, 0.37)
            m.block("border", f, x, 2.14, -0.78, 5.5, 0.17, 0.56)
            for k in (-1, 1):
                m.beam("column", f(x + k * 0.94, 2.15, -0.8), f(x + k * 0.94, h + 2, -0.8), 0.19)
            m.block("basalt", f, x, 1.85, -2.31, 5.67, 4.23, 0.5)
        for i in range(-4, 4):
            x = (i + 0.5) * 5.7
            buttress(m, f, x, 0.24, 9.4 if abs(x) < 11 else 8.6, 0.94)
            if i % 2:
                banner(m, f, x, 8.4, 1.33)
    # Truncated piers and guard stones describe the right and front boundary without hiding the fight.
    f = Frame((15.94, 0, -9), -TAU / 4)
    for i in range(8):
        z = 4.43 * (i - 3.5)
        m.block("pillar", f, z, 0.285, 0.28, 4.35, 0.56, 0.71)
        m.block("border", f, z, 0.65, 0.26, 4.42, 0.18, 0.8)
        rings(
            m,
            f(z + 2.21, 0, 0.31),
            [
                (-0.04, 0.55, "soot"),
                (0.6, 0.55, "pillar"),
                (0.83, 0.57, "bronze"),
                (1.32, 0.44, "column"),
                (1.56, 0.47, "cap"),
            ],
        )
    for x in (-14, -10, -6, 6, 10, 14):
        m.block("pillar", ERA, x, 0.24, 8.75, 3.95, 0.48, 0.62)
        m.block("border", ERA, x, 0.56, 8.71, 4, 0.16, 0.82)
        m.block("bronze", ERA, x, 0.625, 8.31, 3.92, 0.12, 0.07)
    m.save(models)


def brazier(m, p, h):
    r = 0.39 * h
    rings(
        m,
        p,
        [
            (0, 0.96 * r, "slab"),
            (0.17 * h, 0.96 * r, "vein"),
            (0.34 * h, 0.55 * r, "gold"),
            (0.73 * h, 0.42 * r, "column"),
            (0.88 * h, 0.89 * r, "bronze"),
            (0.98 * h, 1.12 * r, "accent"),
            (1.03 * h, 1.13 * r, "gold"),
            (1.09 * h, 0.92 * r, "ember"),
        ],
    )
    for i in range(5):
        a = i * TAU / 5
        m.cone(
            add(p, polar(a, r * 0.48, h * 1.02)), r * 0.43, h * (0.4 + 0.14 * (i % 2)), ("ember", "wax", "candle")
        )
    m.cone(add(p, (0, h * 1.09, 0)), r * 0.49, h * 0.88, ("glint", "candle", "ember"))


def lanterns(models):
    m = Model("pilgrims")
    rng = Random(753)
    for x, z in (
        (-7.68, -3.3),
        (-7.88, -17.9),
        (-11.8, -7.1),
        (-11.8, 2.1),
        (-4.85, 2.61),
        (4.12, 3.55),
        (-3.55, -15),
        (3.55, -15),
        (6.1, -3.6),
    ):
        brazier(m, (x, 0, z), 1.1)
        for _ in range(5):
            p = add((x, 0, z), polar(rng.uniform(0, TAU), rng.uniform(0.63, 1.02), 0))
            t = rng.uniform(0.23, 0.61)
            rings(m, p, [(0, 0.095, "wax"), (t, 0.092, "candle")], 5)
            m.cone(add(p, (0, t, 0)), 0.068, 0.21, ("glint", "candle", "ember"))
    for x in (-9.67, 9.67):
        for z in (-16.8, -1.4, 6.6):
            f = Frame((x, 0, z))
            rings(
                m,
                f.p,
                [
                    (0, 0.57, "pillar"),
                    (0.24, 0.57, "column"),
                    (0.37, 0.49, "bronze"),
                    (2.4, 0.27, "shale"),
                    (2.5, 0.36, "bronze"),
                    (2.61, 0.36, "gold"),
                ],
            )
            m.cone(f(0, 2.61, 0), 0.26, 0.73, ("opal", "halo", "jade"), 5)
    m.save(models)


def gulf(models):
    m = Model("eclipse")
    # A stepped violet sky behind a moonlit city seen through the aisle.
    centre = (0, 0, -9)
    f = Frame(centre)
    n = 48
    bands = [
        (-130, "abyss"),
        (-34, "abyss"),
        (-22, "night"),
        (-16, "plum"),
        (-11, "dusk"),
        (-6, "violet"),
        (-1, "amethyst"),
        (4, "blush"),
        (9, "quartz"),
        (24, "spirit"),
        (101, "ocean"),
    ]
    for i in range(n):
        a, b = TAU * i / n, TAU * (i + 1) / n
        for (y, _), (height, c) in pairwise(bands):

            def ray(t, h):
                return add(centre, polar(t, 115, h))

            m.quad(c, ray(a, y), ray(a, height), ray(b, height), ray(b, y))
        m.tri("abyss", f(0, -29, 0), add(centre, polar(a, 117, -29)), add(centre, polar(b, 117, -29)))
    rng = Random(316)
    for i in range(58):
        a = TAU * i / 58
        r = rng.uniform(60, 92)
        f = Frame(add(centre, polar(a, r, 0)), a + math.pi)
        h = rng.uniform(-7, 10) + 4 * math.sin(5 * a)
        w = rng.uniform(2.6, 5.6)
        m.block("night", f, 0, (h - 30) * 0.5, 0, w, h + 30, w)
        m.block("blue", f, 0, h - 0.22, 0, w * 1.2, 0.54, w * 1.2)
        m.cone(f(0, h, 0), w * 0.74, rng.uniform(3, 10), ("shale", "ink", "blue"), 5)
        for k in range(3):
            m.block("pearl" if i % 3 else "opal", f, (k - 1) * w * 0.21, h - 1.9, w * 0.51, 0.23, 1.24, 0.14)
    # The bridge beyond the arches continues the silhouette past the sanctuary.
    f = Frame((-32, 0, -5), math.pi / 2)
    for i in range(-5, 6):
        x = i * 7.4
        y = -1.9
        m.block("slab", f, x, y, 0, 7.5, 1.08, 3.21)
        m.block("cap", f, x, y + 0.58, 0, 7.5, 0.24, 3.47)
        m.block("pillar", f, x, -16.3, 0, 2.4, 28.8, 3.6)
        for side in (-1, 1):
            m.beam("curve", f(x, -7, 1.1), f(x + side * 3.71, y - 0.4, 1.1), 1.08, 1.46)
        brazier(m, f(x, y + 0.7, 1.08), 1.4)
    for x, z in ((-23, 9), (-27, -25), (-41, 19), (-33, -41), (26, -31), (21, -50), (0, -49)):
        f = Frame((x, 0, z))
        h = rng.uniform(3, 11)
        m.block("night", f, 0, -15, 0, 5.74, 30, 5.71)
        buttress(m, f, 0, 0, h, 2.94)
    m.save(models)


def raiment(models, hero):
    """Armour around the common hero_proxy. Front +Z, camera sees the hero's cloak from -Z."""
    m = Model("pilgrim" if hero else "warden")
    f = ERA
    bright, edge, trim = ("opal", "gold", "bronze") if hero else ("rose", "pearl", "blood")
    for s in (-1, 1):
        # Two flared pauldrons and an articulated outer plate.
        rings(
            m,
            (s * 0.47, 0, 0),
            [
                (1.18, 0.15, "steel"),
                (1.29, 0.235, trim),
                (1.39, 0.27, edge),
                (1.53, 0.246, "ocean" if hero else "helm"),
                (1.62, 0.152, bright),
                (1.68, 0.086, edge),
            ],
            6,
        )
        m.cone(f(s * 0.51, 1.615, 0), 0.105, 0.25, ("gold", "pearl", "bronze"))
        m.block("steel", f, s * 0.16, 0.33, 0.02, 0.24, 0.33, 0.263)
        m.block(trim, f, s * 0.16, 0.45, 0.02, 0.26, 0.07, 0.27)
        m.beam(edge, f(s * 0.26, 1.45, 0.256), f(0, 1.15, 0.35), 0.067)
    rings(
        m,
        (0, 0, 0),
        [
            (1.59, 0.172, "helm"),
            (1.75, 0.197, "ocean" if hero else "blood"),
            (1.79, 0.215, edge),
            (1.9, 0.16, "steel"),
            (1.99, 0.065, edge),
        ],
    )
    m.block(bright, f, 0, 1.713, 0.189, 0.265, 0.055, 0.067)
    if hero:
        # Heavy split cloak with an embroidered chevron.
        for s in (-1, 1):
            p = (
                f(0, 1.49, -0.358),
                f(s * 0.37, 1.454, -0.308),
                f(s * 0.48, 0.23, -0.48),
                f(s * 0.06, 0.125, -0.69),
            )
            m.quad("jade" if s > 0 else "sea", *(p if s > 0 else reversed(p)))
            m.beam("gold", p[2], p[3], 0.059)
            m.beam("bronze", p[1], p[2], 0.057)
            m.beam("opal", f(s * 0.32, 1.17, -0.432), f(0, 0.72, -0.585), 0.079)
            m.beam("gold", f(s * 0.24, 1.25, -0.42), f(0, 1.02, -0.518), 0.064)
        m.beam("gold", f(0, 1.12, -0.55), f(0, 0.45, -0.684), 0.05)
        m.cone(f(0, 1.94, 0), 0.12, 0.44, ("halo", "jade", "opal"))
        m.beam("bronze", f(0.55, 0.68, 0.16), f(0.95, 1.43, 0.53), 0.086)
        m.beam("gold", f(0.63, 1.37, 0.5), f(1.24, 1.18, 0.41), 0.14)
        p, q, r, s = (f(0.94, 1.31, 0.48), f(1.08, 1.52, 0.54), f(1.37, 2.7, 1.11), f(0.89, 1.54, 0.54))
        for edgepoint in (q, s):
            m.tri("halo", p, edgepoint, r)
            m.tri("opal", r, edgepoint, p)
        m.beam("moon", p, r, 0.085)
    else:
        # High horn silhouette and split scarlet pennant over the bone-coloured gorget.
        for s in (-1, 1):
            a, b, c = f(s * 0.125, 1.80, 0), f(s * 0.37, 2.04, -0.04), f(s * 0.38, 2.35, -0.09)
            m.beam("pearl", a, b, 0.119)
            m.beam("bronze", b, c, 0.084)
            m.beam("gold", f(s * 0.33, 0.96, 0.244), f(s * 0.42, 0.47, 0.29), 0.055)
            m.tri("crimson", f(0, 1, 0.34), f(0.33 * s, 0.99, 0.29), f(0.19 * s, 0.31, 0.354))
            m.tri("blood", f(0.19 * s, 0.31, 0.354), f(0.33 * s, 0.99, 0.29), f(0, 1, 0.34))
        m.beam("rose", f(-0.77, 0.2, 0.23), f(-0.58, 2.25, 0.23), 0.105)
        m.block("bronze", f, -0.57, 2.17, 0.23, 0.42, 0.156, 0.29)
        m.cone(f(-0.57, 2.23, 0.23), 0.25, 0.47, ("scarlet", "ember", "pearl"), 6)
    m.save(models)


def generate(root):
    models = root / "Models/ARPG/Ashveil"
    models.mkdir(parents=True, exist_ok=False)
    paving(models)
    vault(models)
    gulf(models)
    lanterns(models)
    raiment(models, True)
    raiment(models, False)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="Empty output directory for generated Assets")
    args = parser.parse_args()
    if args.output.exists() and any(args.output.iterdir()):
        parser.error("Choose an empty output directory")
    generate(args.output / "Assets")
