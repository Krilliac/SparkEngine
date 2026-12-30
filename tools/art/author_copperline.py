"""Author Copperline, an original circuit foundry for SparkGameVisualScript.

Python 3.11+, standard library. Pass an empty destination directory.
World units are metres, +Y up. Mesh origins preserve the authored script transforms.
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
    "carbon": "0b1521",
    "seal": "121928",
    "black": "151a24",
    "silk": "27354a",
    "rail": "263243",
    "lapis": "26435c",
    "tile0": "1b3044",
    "tile1": "20394b",
    "tile2": "1f394f",
    "tile3": "243a4c",
    "tile4": "2d3d54",
    "steel": "4f6884",
    "rim": "809bab",
    "frost": "adc4ca",
    "chalk": "e5dfd3",
    "snow": "e3fbfd",
    "ocean": "085786",
    "river": "1483b3",
    "volt": "19c6df",
    "cyan": "63fcf7",
    "aqua": "23eac4",
    "glass": "08324b",
    "copper": "995035",
    "terra": "bd5427",
    "saffron": "fc9248",
    "gold": "ffb438",
    "yolk": "f9da68",
    "core": "fff5b6",
    "blaze": "f74534",
    "red": "ca2830",
    "ash": "762a3a",
    "crimson": "8a2a27",
    "pink": "ff9286",
    "violet": "4d4470",
    "moss": "126253",
    "mint": "21eaa3",
    "lime": "90ffb8",
    "cross": "e3fff0",
    "ochre": "613a31",
    "rouge": "e5582a",
    "indigo": "28365f",
    "glacier": "5782aa",
    "storm": "151d32",
    "dusk": "293049",
    "deep": "10172a",
    "trench": "050b15",
    "maple": "b96a35",
    "white": "e8eef2",
    "sienna": "885832",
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
        intro = "# Copperline | SparkGameVisualScript | tools/art/author_copperline.py"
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


UNIT = Frame((0, 0, 0))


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


def trace(m, color, y, width, points):
    """Etched ribbon through the route's world-space control points."""
    for (x, z), (u, v) in pairwise(points):
        h = math.hypot(u - x, v - z)
        f = Frame(((x + u) * 0.5, y, (z + v) * 0.5), math.atan2(u - x, v - z))
        m.pad(color, f, 0, 0, 0, width, h + 0.005)


def board(models):
    m = Model("motherboard")
    noise = Random(307)
    # The 60 x 34 slab top is -.040. The kit's raised logic traces start at -.038.
    # Thin relief sits above the slab, leaving 3 cm under the trace tops.
    for i in range(30):
        for j in range(17):
            x, z = 2 * i - 17, 2 * j - 10
            tile(m, "tile" + str(noise.randint(0, 4)), x, z, -0.032, 1.961, 0.176)
            if i and j:
                tile(m, "steel" if (i + j) % 4 else "rim", x - 1, z - 1, -0.029, 0.17, 0.05)
            if i % 3 == 0 and j % 2 == 0:
                m.pad("rail", UNIT, x, -0.029, z + 0.68, 0.87, 0.12)
                for k in range(3):
                    m.pad("steel", UNIT, x - 0.24 + k * 0.24, -0.027, z + 0.68, 0.112, 0.061)
    for side in (-1, 1):
        # High-current trunks cross the slab outside the play route.
        x = 13.15 * side
        for dx, c, w in ((0, "carbon", 0.92), (-0.29, "steel", 0.092), (0.29, "copper", 0.125)):
            m.pad(c, UNIT, x + dx, -0.026 if dx == 0 else -0.024, 6, w, 33.9)
        for i in range(11):
            k = Frame((x, 0, 3 * i - 9), TAU / 8)
            m.pad("terra", k, 0, -0.021, 0, 0.28, 0.28)
            m.pad("yolk", k, 0, -0.019, 0, 0.124, 0.124)
        for z in (-9.7, 20.05):
            m.pad("black", UNIT, side * 6.53, -0.025, z, 12.1, 0.55)
            for x0 in range(24):
                f = Frame((side * (0.87 + x0 * 0.49), 0, z), side * TAU / 9)
                m.pad("maple" if x0 % 6 else "saffron", f, 0, -0.021, 0, 0.16, 0.6)
        # Cool and hot buses are visually distinct even with bloom disabled.
        for j in range(4):
            g = 0.29 * j
            chain = [
                (side * (12.2 - g), -9.33),
                (side * (12.2 - g), 2.31 - g),
                (side * (10.7 - g), 3.81 - g),
                (side * (10.7 - g), 5.36 - g),
                (side * (11.65 - g), 6.31 - g),
                (side * (11.65 - g), 12.5 - g),
                (side * (9.42 - g), 14.73 - g),
                (side * (9.42 - g), 18.37),
            ]
            trace(m, "ocean" if side < 0 else "copper", -0.023, 0.126, chain)
            if j == 0:
                trace(m, "volt" if side < 0 else "saffron", -0.020, 0.058, chain)
            for u, v in (chain[0], chain[-1]):
                annulus(m, "rim", (u, -0.015, v), 0.072, 0.117, 8)
        for j in range(8):
            x0 = 15.1 * side
            z = 4 * j - 8
            tile(m, "black", x0, z, -0.023, 2.1, 0.29)
            for k in range(6):
                m.pad("steel", UNIT, x0, -0.019, z - 0.68 + k * 0.27, 1.46, 0.105)
    # Distinct objective sockets mark a five-pickup route around the machine core and router.
    for i in range(5):
        x, z = 5 * i - 10, 8 + 4 * (i % 2)
        tile(m, "carbon", x, z, -0.016, 2.29, 0.66)
        annulus(m, "maple", (x, -0.011, z), 1.03, 1.09, 16)
        for side in (-1, 1):
            f = Frame((x, 0, z), TAU * 0.25 * side)
            m.pad("yolk", f, 0, -0.009, 1.17, 0.52, 0.124)
    for i in range(6):
        x = i * 5 - 10
        chain = [(x - 1.7, -7.35), (x - 1.7, -4.8), (x - 0.58, -3.68), (x - 0.58, -2.44)]
        trace(m, "carbon", -0.021, 0.26, chain)
        trace(m, "steel", -0.019, 0.092, chain)
    # Two branches converge on the courier's spawn line like a circuit symbol.
    for side, color in [(-1, "ocean"), (1, "copper")]:
        chain = [
            (side * 8.25, -6.77),
            (side * 8.25, -5.08),
            (side * 6.72, -3.55),
            (side * 3.14, -3.55),
            (side * 2.21, -4.48),
            (side * 1.52, -4.48),
        ]
        trace(m, "carbon", -0.017, 0.285, chain)
        trace(m, color, -0.014, 0.096, chain)
        for u, w in (chain[0], chain[-1]):
            annulus(m, "rim", (u, -0.012, w), 0.147, 0.223, 12)
        for n in range(2):
            m.pad(color, UNIT, side * (1.9 + n * 0.26), -0.009, -4.48, 0.13, 0.19)
    tile(m, "black", 0, -4.48, -0.016, 2.37, 0.54)
    annulus(m, "steel", (0, -0.012, -4.48), 0.777, 0.865, 16)
    trace(m, "cyan", -0.008, 0.151, [(-0.47, -4.08), (-0.03, -4.86), (0.398, -4.08)])
    for u, w in ((-0.47, -4.08), (0.398, -4.08), (-0.03, -4.86)):
        annulus(m, "snow", (u, -0.005, w), 0.074, 0.151, 12)
    for x, z, c in ((0, 0, "cyan"), (-5, -5, "mint")):
        tile(m, "black", x, z, -0.014, 2.56, 0.48)
        for r, width, col in ((1.23, 0.074, "steel"), (0.97, 0.063, c)):
            annulus(m, col, (x, -0.010, z), r, r + width, 24)
        for j in range(4):
            f = Frame((x, 0, z), TAU / 4 * j)
            m.pad(c, f, 0, -0.007, 1.34, 0.43, 0.12)
    for sign in (-1, 1):
        for i in range(10):
            x = 15.2 + 2.5 * i
            z = 5 + 7 * sign
            f = Frame((x, 0, z), sign * TAU / 8)
            m.pad("ash", f, 0, -0.017, 0, 0.48, 0.48)
            m.pad("blaze", f, 0, -0.014, 0, 0.182, 0.182)
    m.save(models)


def contact(models):
    """One lamp per collectible. The shell drives tint and brightness from script state."""
    m = Model("contact")
    annulus(m, "frost", (0, -0.006, 0), 0.75, 0.878, 24)
    annulus(m, "white", (0, -0.006, 0), 0.90, 0.974, 24, 2)
    for j in range(4):
        f = Frame((0, 0, 0), j * TAU / 4)
        m.pad("white", f, 0, -0.005, 0.554, 0.16, 0.251)
    m.pad("snow", UNIT, 0, -0.004, 0, 0.38, 0.38)
    m.save(models)


def vent(m, f, x, y, z, w, h):
    m.block("carbon", f, x, y, z, w, h, 0.14)
    for i in range(5):
        m.block("steel", f, x, y + h * (0.36 - 0.18 * i), z + 0.083, w * 0.88, h * 0.08, 0.106)


def reactor(m, x, z, r, h, edge):
    hot = "cyan" if edge == "volt" else "gold"
    rings(
        m,
        (x, 0, z),
        [
            (-1.4, r * 1.29, "carbon"),
            (0.47, r * 1.29, "rail"),
            (0.56, r * 1.27, "steel"),
            (0.78, r * 1.26, "carbon"),
            (0.91, r * 1.03, edge),
            (h * 0.58, r, "lapis"),
            (h * 0.65, r * 1.14, "carbon"),
            (h * 0.71, r * 1.145, "rim"),
            (h * 0.81, r * 0.87, edge),
            (h * 0.94, r * 0.89, "black"),
            (h, r, "steel"),
        ],
        12,
    )
    for i in range(8):
        f = Frame((x, 0, z), TAU * i / 8)
        m.block("steel", f, 0, h * 0.43, r * 0.992, r * 0.16, h * 0.41, r * 0.15)
        m.block("rail", f, 0, h * 0.34, r * 1.09, r * 0.35, h * 0.32, r * 0.145)
        m.block(edge, f, 0, h * 0.37, r * 1.17, r * 0.11, h * 0.17, r * 0.07)
    for r0, r1, c in ((0.07, 0.33, hot), (0.41, 0.64, "black"), (0.68, 0.78, edge), (0.84, 0.94, "carbon")):
        annulus(m, c, (x, h + 0.011, z), r * r0, r * r1, 16)
    annulus(m, hot, (x, h + 0.021, z), r * 0.405, r * 0.593, 24, 2)


def foundry(models):
    m = Model("gantries")
    # Cable drums, ribbed columns and trusses all stand beyond the interaction lane.
    for sign in (-1, 1):
        x = 15.7 * sign
        for i, z in enumerate((-7, -1, 6, 13.0, 19.4)):
            if sign > 0 and 0 < z < 15:
                continue
            edge = "volt" if sign < 0 else "terra"
            if i % 2:
                reactor(m, x, z, 1.2, 4.2, edge)
            else:
                f = Frame((x, 0, z), -sign * TAU / 4)
                for h, w, c in (
                    (0.42, 3.3, "steel"),
                    (1.20, 2.88, "black"),
                    (2.55, 2.56, "terra"),
                    (3.81, 2.50, "silk"),
                    (4.54, 2.84, "carbon"),
                ):
                    m.block(c, f, 0, h, 0, w, 1.21, w * 0.8)
                vent(m, f, 0, 2.53, 1.052, 1.93, 0.87)
                m.block("saffron", f, 0, 4.65, 1.16, 2.31, 0.145, 0.18)
                for j in range(4):
                    m.block("steel", f, 0, 5.15, j * 0.34 - 0.5, 2.2, 0.19, 0.18)
                for side in (-1, 1):
                    m.block("steel", f, 1.07 * side, 2, 0.94, 0.16, 3.67, 0.37)
                    m.block("gold", f, 1.08 * side, 2.14, 1.15, 0.118, 1.46, 0.057)
                    m.block("black", f, 1.36 * side, 2.4, 0, 0.21, 2.19, 1.02)
            m.block("black", UNIT, x, -0.41, z, 4, 0.8, 5.77)
    for sign in (-1, 1):
        f = Frame((sign * 10.65, 0, 21.19), TAU / 2)
        for side in (-1, 1):
            x = side * 3.67
            m.block("black", f, x, 3.75, 0, 0.67, 7.5, 1.31)
            m.block("terra", f, x, 3.67, 0.69, 0.53, 5.98, 0.13)
            m.block("saffron", f, x, 2.2, 0.77, 0.16, 2.68, 0.08)
            m.beam("steel", f(x, 4.72, 0.05), f(x - side * 2, 7.15, 0.05), 0.48)
            m.block("steel", f, x, 0.77, 0, 1.32, 1.54, 1.69)
        m.block("carbon", f, 0, 7.45, 0, 9.5, 1.13, 1.42)
        m.block("terra", f, 0, 7.53, 0.65, 9.16, 0.74, 0.18)
        for j in range(11):
            g = Frame(f(j * 0.73 - 3.65, 7.54, 0.81))
            m.beam("gold" if j % 3 else "black", g(-0.14, -0.24, 0), g(0.14, 0.24, 0), 0.22)
        for side in (-1, 1):
            m.block("saffron", f, 4.1 * side, 8.13, 0, 0.31, 0.25, 0.32)
        # Suspended cable drum with a visible central coil.
        x = sign * 1.4
        for side in (-1, 1):
            m.block("rim", f, x + side * 0.5, 5.5, 0, 0.074, 3, 0.074)
        m.block("rail", f, x, 4.20, 0, 2.03, 0.44, 1.12)
        m.block("volt", f, x, 4.17, 0.57, 1.26, 0.13, 0.15)
        reactor(m, sign * 10.72, 20.21, 1.27, 3.46, "terra")
    # A central run of outgoing conductors behind the existing arch.
    for i in range(9):
        x = (i - 4) * 1.09
        m.block("rail", UNIT, x, 1.13, 22.12, 0.98, 2.26, 1.26)
        m.block("steel", UNIT, x, 2.44, 22.12, 0.99, 0.36, 1.66)
        m.block("volt", UNIT, x, 2.27, 21.26, 0.69, 0.14, 0.12)
    # The foreground drop is low enough for a clear line of sight to the health pickup.
    for i in range(15):
        x = i * 4 - 16
        m.block("seal", UNIT, x, -0.79, -11.32, 3.97, 1.54, 1.69)
        m.block("steel", UNIT, x, -0.13, -11.23, 3.79, 0.36, 0.36)
        m.block("terra", UNIT, x, -0.14, -11.74, 3.85, 0.36, 0.54)
        m.block("gold", UNIT, x, -0.04, -11.54, 1.39, 0.12, 0.23)
    m.save(models)


def pit(models):
    m = Model("casting")
    m.pad("trench", UNIT, 0, -34, 0, 312, 311)
    for y, w, h, c in (
        (-0.89, 60.8, 1.65, "carbon"),
        (-2.38, 61.5, 1.3, "rail"),
        (-3.17, 61.6, 0.25, "copper"),
        (-14, 62, 21.4, "trench"),
    ):
        m.block(c, UNIT, 12, y, 6, w, h, w - 26)
    # Parallel molten channels under the service bridges.
    for z in (-17.7, 29.7):
        m.block("storm", UNIT, 12, -6.9, z, 113, 2, 11)
        for j in range(5):
            m.pad(
                ("crimson", "rouge", "saffron", "terra", "ash")[j],
                UNIT,
                12,
                -5.84,
                z + j * 0.88 - 1.76,
                112,
                0.847,
            )
        for i in range(20):
            f = Frame((i * 5.6 - 39, 0, z))
            m.block("carbon", f, 0, -3.9, 0, 1.38, 0.54, 11)
            m.block("steel", f, 0, -3.59, 0, 0.54, 0.27, 11)
            m.beam("rail", f(0, -3.74, -3.4), f(5.62, -3.74, 3.4), 0.38)
    for j in range(8):
        z = j * 4.2 - 8.69
        reactor(m, -22.7, z, 1.8, 4.2 + j % 3 * 1.49, "terra" if j % 2 else "volt")
        m.block("carbon", UNIT, -22.7, -7, z, 6.31, 13.6, 4.18)
    rng = Random(41)
    for i in range(56):
        if i < 33:
            x = (i - 16) * 6.31
            z = rng.uniform(39, 60)
        else:
            x = rng.uniform(-46, -33)
            z = (i - 44) * 6.31
        f = Frame((x, 0, z), TAU * 0.5)
        w = rng.uniform(3.8, 6.7)
        top = rng.uniform(1, 18)
        m.block("storm", f, 0, (top - 35) * 0.5, 0, w, top + 35, w)
        m.block("indigo", f, 0, top, 0, w * 1.08, 1.31, w * 1.08)
        m.block("lapis", f, 0, top + 0.85, 0, w * 0.71, 0.69, w * 0.77)
        m.block("steel", f, 0, top + 2, 0, w * 0.52, 2.33, w * 0.53)
        m.block("rail", f, 0, top + 3.65, 0, w * 0.65, 1.26, w * 0.68)
        m.block("volt" if i % 3 else "saffron", f, 0, top + 3.47, w * 0.345, w * 0.52, 0.27, 0.14)
        for k in range(3):
            m.block("copper" if i % 2 else "glacier", f, 0.27 * w * (k - 1), top - 3, w * 0.503, 0.41, 3.47, 0.21)
            m.block("saffron", f, 0.27 * w * (k - 1), top + 4.28, 0, 0.39, 0.29, 0.38)
    m.save(models)


def courier(models):
    m = Model("courier")
    f = UNIT
    # Luminous backpack, offset radio aerial and two articulated thrusters.
    rings(
        m,
        (0, 0, 0),
        [
            (-0.51, 0.28, "carbon"),
            (-0.24, 0.33, "steel"),
            (0.11, 0.42, "river"),
            (0.19, 0.32, "frost"),
            (0.29, 0.20, "carbon"),
        ],
        8,
    )
    rings(
        m,
        (0, 0, 0),
        [
            (0.24, 0.23, "black"),
            (0.29, 0.37, "ocean"),
            (0.48, 0.47, "glass"),
            (0.66, 0.45, "lapis"),
            (0.70, 0.46, "cyan"),
            (0.86, 0.35, "chalk"),
            (0.95, 0.21, "frost"),
        ],
        8,
        TAU / 16,
    )
    m.block("carbon", f, 0, 0.49, 0.395, 0.61, 0.21, 0.145)
    m.block("aqua", f, 0, 0.506, 0.476, 0.45, 0.08, 0.044)
    m.block("chalk", f, 0, 0.44, -0.413, 0.43, 0.23, 0.12)
    for side in (-1, 1):
        m.block("river", f, 0.2 * side, 0.075, -0.321, 0.352, 0.54, 0.335)
        m.block("chalk", f, 0.2 * side, 0.084, -0.456, 0.318, 0.36, 0.137)
        m.beam("ocean", f(0, -0.01, -0.54), f(0.26 * side, 0.15, -0.54), 0.076)
        m.block("terra", f, 0.42 * side, 0.49, 0.03, 0.19, 0.32, 0.31)
        m.block("gold", f, 0.53 * side, 0.46, 0.031, 0.07, 0.158, 0.21)
        m.beam("carbon", f(0.38 * side, 0.01, 0), f(0.64 * side, -0.24, 0.08), 0.182)
        rings(
            m,
            (0.55 * side, 0, 0),
            [(-0.11, 0.154, "rail"), (0.04, 0.203, "volt"), (0.181, 0.19, "chalk"), (0.231, 0.137, "frost")],
            6,
        )
        m.block("steel", f, 0.656 * side, -0.317, 0.08, 0.21, 0.26, 0.265)
        m.block("carbon", f, 0.66 * side, -0.489, 0.094, 0.23, 0.14, 0.27)
        m.block("cyan", f, 0.66 * side, -0.34, -0.056, 0.103, 0.11, 0.06)
        rings(
            m,
            (0.23 * side, 0, 0),
            [
                (-0.87, 0.086, "cyan"),
                (-0.68, 0.131, "volt"),
                (-0.66, 0.177, "black"),
                (-0.55, 0.193, "steel"),
                (-0.44, 0.149, "black"),
                (-0.306, 0.15, "river"),
            ],
            6,
        )
        m.block("copper", f, 0.224 * side, -0.512, -0.19, 0.111, 0.216, 0.08)
    m.beam("steel", f(-0.27, 0.15, -0.39), f(-0.57, 1, -0.31), 0.052)
    m.block("gold", f, -0.57, 1, -0.31, 0.112, 0.147, 0.107)
    m.pad("river", f, 0, 0.954, 0, 0.203, 0.234)
    m.save(models)


def drone(models):
    m = Model("sentry")
    f = UNIT
    # Counter-rotating vane motif with a bright downward-looking lens.
    rings(
        m,
        (0, 0, 0),
        [
            (0.34, 0.096, "blaze"),
            (0.66, 0.203, "saffron"),
            (0.79, 0.296, "black"),
            (0.98, 0.53, "ash"),
            (1.21, 0.62, "blaze"),
            (1.32, 0.54, "red"),
            (1.4, 0.37, "black"),
            (1.59, 0.25, "saffron"),
            (1.64, 0.17, "core"),
        ],
        10,
    )
    m.block("black", f, 0, 1.147, -0.55, 0.71, 0.33, 0.217)
    m.block("blaze", f, 0, 1.131, -0.674, 0.48, 0.186, 0.044)
    m.block("snow", f, 0, 1.15, -0.71, 0.185, 0.088, 0.023)
    annulus(m, "blaze", (0, 0.061, 0), 0.87, 0.915, 24, 2)
    for j in range(3):
        arm = Frame((0, 0, 0), j * TAU / 3)
        m.beam("carbon", arm(0.03, 0.94, 0.33), arm(0, 1.12, 0.92), 0.184)
        m.beam("red", arm(-0.19, 0.79, 1.08), arm(0.13, 1.53, 0.71), 0.224, 0.31)
        m.beam("blaze", arm(-0.14, 0.81, 1.17), arm(0.23, 1.67, 0.83), 0.164, 0.22)
        m.beam("ash", arm(0.21, 1.61, 0.82), arm(0.31, 1.86, 0.715), 0.12)
        m.beam("rim", arm(-0.18, 0.8, 1.12), arm(-0.24, 0.47, 0.87), 0.096)
        m.block("gold", arm, 0.22, 1.65, 0.86, 0.132, 0.12, 0.177)
    m.save(models)


def token(models):
    m = Model("token")
    # The graph spins around Y at scale .5 and bobs between Y=.2 and .8.
    # Use a low local edge of -.31 so the rotating lip always clears the deck.
    centre = 0.60
    n = 12

    def point(i, r, z):
        return math.cos(TAU * i / n) * r, centre + math.sin(TAU * i / n) * r, z

    for i in range(n):
        m.quad(
            "saffron" if i % 2 else "gold",
            point(i, 0.91, -0.22),
            point(i + 1, 0.91, -0.22),
            point(i + 1, 0.91, 0.22),
            point(i, 0.91, 0.22),
        )
    for side in (-1, 1):
        for i in range(n):
            a, b = (i, i + 1) if side == 1 else (i + 1, i)
            for inside, outside, depth, c in ((0.61, 0.749, 0.281, "saffron"), (0.75, 0.91, 0.239, "core")):
                m.quad(
                    c,
                    point(a, inside, side * depth),
                    point(a, outside, side * depth),
                    point(b, outside, side * depth),
                    point(b, inside, side * depth),
                )
            m.tri("copper", (0, centre, side * 0.22), point(a, 0.91, side * 0.22), point(b, 0.91, side * 0.22))
        g = Frame((0, centre, side * 0.262), 0 if side == 1 else TAU / 2)
        m.beam("yolk", g(0.27, 0.48, 0), g(-0.18, -0.02, 0), 0.22, 0.105)
        m.beam("core", g(-0.22, -0.02, 0), g(0.20, 0.01, 0), 0.17, 0.118)
        m.beam("yolk", g(0.18, 0.03, 0), g(-0.29, -0.5, 0), 0.22, 0.105)
    m.save(models)


def remedy(models):
    m = Model("fieldkit")
    f = UNIT
    for y, w, h, c in (
        (0.067, 1.4, 0.13, "moss"),
        (0.176, 1.55, 0.096, "mint"),
        (0.47, 1.42, 0.54, "chalk"),
        (0.722, 1.59, 0.12, "moss"),
        (0.87, 1.52, 0.169, "mint"),
        (0.998, 1.41, 0.136, "ocean"),
    ):
        m.block(c, f, 0, y, 0, w, h, w * 0.82)
    for s in (-1, 1):
        m.block("moss", f, 0.541 * s, 0.45, 0, 0.142, 0.84, 1.31)
        m.block("black", f, 0.55 * s, 0.47, -0.64, 0.11, 0.28, 0.14)
        m.block("mint", f, 0.55 * s, 0.45, -0.712, 0.084, 0.21, 0.037)
        m.block("glass", f, 0.74 * s, 0.551, 0, 0.15, 0.24, 0.94)
    for a in (0, TAU / 4):
        g = Frame((0, 1.084, 0), a)
        m.pad("lime", g, 0, 0, 0, 0.31, 1.014)
    m.block("moss", f, 0, 0.483, -0.614, 0.245, 0.56, 0.083)
    m.block("moss", f, 0, 0.483, -0.614, 0.635, 0.19, 0.086)
    m.save(models)


def generate(root):
    models = root / "Assets/Models/VisualScript/Copperline"
    models.mkdir(parents=True, exist_ok=False)
    for fn in (board, contact, foundry, pit, courier, drone, token, remedy):
        fn(models)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="Empty output directory for generated Assets")
    args = parser.parse_args()
    if args.output.exists() and any(args.output.iterdir()):
        parser.error("Choose an empty output directory")
    generate(args.output)
