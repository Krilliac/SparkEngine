"""Author the original Sunreach hill meeting for SparkGameRacing.

Run with Python 3.11+ and an empty output directory. No input models, fonts or
pictures. All coordinates are engine metres (Y up, Z forward). The geometry
is visual only. TrackData and the vehicle roster remain authoritative.
"""

import argparse
import math
import struct
import zlib
from collections import defaultdict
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


# Diffuse swatches. The Basic renderer applies the sun, sky fill and an optional
# small emissive term. Use dark pigments for upward-facing pavement.
PALETTE = dict(
    ivory="efe8d5",
    lemon="ffc225",
    jade="00a699",
    surf="26d7c7",
    red="c72e31",
    orange="ef6333",
    porcelain="cac5af",
    shell="a4baba",
    silver="879ba4",
    shadow="1a2231",
    sash="143650",
    glass="31607a",
    teal="157980",
    carbon="101624",
    ballast="364252",
    rail="d3dce0",
    mist="9b8798",
    mauve="927387",
    plum="735c7d",
    navy="443e62",
    wine="855267",
    dusk="463950",
    lavender="a4869c",
    dawn="dd9485",
    frost="ffc7a3",
    ice="c5b3c5",
    ridge="475074",
    granite="343f61",
    boulder="233956",
    pine="152f40",
    fir="1e474c",
    needles="286150",
    sage="537158",
    moss="506240",
    clover="516f3b",
    meadow="405632",
    broom="766728",
    loam="654231",
    silt="885139",
    sand="b88047",
    clay="a46b3e",
    basalt="514942",
    pebble="685e53",
    dust="a99c85",
    trail="46433b",
    apron="293439",
    stripe="076264",
    petrol="112e36",
    fog="6e827d",
    paint="b8b8aa",
    brake="222224",
    steel="3d474c",
    skid="252528",
    skid2="29292d",
    oil="0f1119",
    spectrum="37345d",
    petrolblue="165763",
    boost="acdd31",
    mint="67c79d",
    timer="df9620",
    brass="a8772b",
    obsidian="0d1a27",
    solar="fff3bb",
)


class Model:
    def __init__(self, name):
        self.name = name
        self.points = {}
        self.normals = {}
        self.uvs = {}
        self.batches = defaultdict(list)

    @staticmethod
    def index(table, point):
        key = tuple(round(v, 5) or 0 for v in point)
        return table.setdefault(key, len(table) + 1)

    def tri(self, color, a, b, c, face=None, uv=None):
        n = cross(sub(b, a), sub(c, a))
        if math.hypot(*n) < 1.0e-6:
            raise ValueError((self.name, color, a, b, c))
        ni = self.index(self.normals, face if face else normal(n))
        vertices = []
        for i, p in enumerate((a, b, c)):
            tex = self.index(self.uvs, uv[i]) if uv else ""
            vertices.append(f"{self.index(self.points, p)}/{tex}/{ni}")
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
        intro = "# Sunreach | SparkGameRacing | tools/art/author_sunreach.py"
        obj = [intro, f"mtllib {self.name}.mtl", "o " + self.name]
        for token, table in (("v", self.points), ("vt", self.uvs), ("vn", self.normals)):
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


def paint_sky(root, models):
    """Cylindrical gradient. Rays point north at the centre of the atlas."""
    name = "daybreak"
    w, h = 2048, 384
    lo, hi, radius = -130, 840, 820
    # The sun appears above the lower saddle from the default chase camera.
    azimuth, altitude = 0.48, 167
    keys = [
        (-150, (237, 115, 102)),
        (50, (240, 154, 111)),
        (110, (250, 182, 133)),
        (165, (242, 162, 144)),
        (224, (167, 147, 172)),
        (300, (74, 125, 168)),
        (480, (28, 87, 139)),
        (850, (10, 33, 86)),
    ]
    rng = Random(0xDA77)
    clouds = [
        (rng.uniform(-math.pi, math.pi), rng.uniform(120, 370), rng.uniform(0.065, 0.24), rng.uniform(3, 14))
        for _ in range(48)
    ]
    pixels = bytearray()
    for j in range(h):
        y = hi - (j + 0.5) / h * (hi - lo)
        for (a, p), (b, q) in zip(keys, keys[1:]):
            if a <= y <= b:
                base = mix(p, q, (y - a) / (b - a))
                break
        layer = [k for k in clouds if abs(k[1] - y) < 22]
        pixels.append(0)
        for i in range(w):
            u = (i + 0.5) / w * TAU - math.pi
            dx = (u - azimuth) * radius
            d = math.hypot(dx * 0.92, y - altitude)
            rgb = mix(base, (255, 217, 131), 0.85 * math.exp(-d / 145))
            if d < 48:
                rgb = (255, 246, 204 if y > altitude - 18 else 167)
            for x, cy, length, thickness in layer:
                nx = math.remainder(u - x, TAU) / length
                if abs(nx) > 1:
                    continue
                ny = y - cy - 3 * nx
                rim = thickness * (1 - abs(nx)) * (0.88 + 0.18 * math.sin(nx * 13))
                if -rim < ny < rim:
                    rgb = mix(rgb, (239, 177, 163) if ny > -rim * 0.6 else (255, 214, 158), 0.77)
            pixels.extend(int(round(c)) for c in rgb)

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(pixels, 9))
        + chunk(b"IEND", b"")
    )
    texture = "Textures/Racing/Sunreach/daybreak.png"
    (root / texture).parent.mkdir(exist_ok=True, parents=True)
    (root / texture).write_bytes(png)

    # The basic Windows path binds the panorama directly. Portable OBJ draws
    # can use these sky bands and the sun disc without an image material.
    sky = Model(name)
    rings = (lo, 34, 70, 103, 130, 155, 182, 211, 248, 297, 355, 430, 533, 682, hi)
    for k, (l, t) in enumerate(zip(rings, rings[1:])):
        y = (l + t) / 2
        for (a, p), (b, q) in zip(keys, keys[1:]):
            if a <= y <= b:
                color = mix(p, q, (y - a) / (b - a))
                break
        key = f"sky{k:02d}"
        PALETTE[key] = bytes(round(channel) for channel in color).hex()
        low, high = (l - lo) / (hi - lo), (t - lo) / (hi - lo)
        for i in range(96):
            u, v = i / 96, (i + 1) / 96
            a, b = u * TAU - math.pi, v * TAU - math.pi
            p, q, r, s = polar(a, radius, l), polar(a, radius, t), polar(b, radius, t), polar(b, radius, l)
            # Explicit downward shading normals suppress the moving directional highlight.
            sky.tri(key, p, q, r, (0, -1, 0), [(u, low), (u, high), (v, high)])
            sky.tri(key, p, r, s, (0, -1, 0), [(u, low), (v, high), (v, low)])
    # A narrow inset keeps the disc clear of the cylinder and inside its painted sun.
    plane = Frame(polar(azimuth, radius - 4, altitude), azimuth)

    def disc(i):
        a = TAU * i / 32
        return 44 * math.cos(a), 42 * math.sin(a)

    for i in range(32):
        face = [disc(i), (0, 0), disc(i + 1)]
        sky.tri(
            "solar",
            *(plane(x, y, 0) for x, y in face),
            face=(0, -1, 0),
            uv=[(0.5 + (azimuth + x / radius) / TAU, (altitude + y - lo) / (hi - lo)) for x, y in face],
        )
    sky.save(models)


def skyline(models):
    """Three cut rock ridges. Broad peaks and snow lines recede into a hazy saddle to the northeast."""
    m = Model("ridge")
    rng = Random(2873)
    for layer, radius in enumerate((654, 505, 382)):
        n = (139, 155, 124)[layer]
        bands = [[], [], [], [], []]
        for i in range(n):
            a = TAU * i / n
            valley = math.exp(-(((a - 0.64) / 0.18) ** 2))
            comb = abs(math.sin(5 * a + layer)) ** 3 + abs(math.sin(13 * a + layer)) ** 6
            bias = 1 + 0.22 * math.cos(3 * a - 0.5)
            top = ((62, 44, 19)[layer] + comb * (41, 34, 15)[layer] + rng.uniform(-7, 10)) * bias
            top *= 1 - 0.62 * valley
            r = radius + rng.uniform(-14, 14)
            for k, (d, y) in enumerate(
                (
                    (0, top),
                    (17, top * rng.uniform(0.77, 0.94)),
                    (31, top * rng.uniform(0.50, 0.72)),
                    (52, top * 0.22),
                    (70, -15),
                )
            ):
                bands[k].append(polar(a + (0.008 * math.sin(12 * a + k) if k else 0), r - d, y))
        for j in range(4):
            for i in range(n):
                snow = j == 0 and bands[0][i][1] > (100, 91, 500)[layer]
                color = (
                    ("mist", "mauve", "plum", "wine")
                    if not layer
                    else (
                        ("plum", "ridge", "navy", "wine")
                        if layer == 1
                        else ("granite", "boulder", "navy", "ridge")
                    )
                )
                if snow:
                    color = ("ice", "frost", "lavender", "ice")
                p, q = bands[j], bands[j + 1]
                # The inward side of the ridge is visible from the circuit.
                m.tri(rng.choice(color), q[i - 1], p[i - 1], p[i])
                m.tri(rng.choice(color), q[i - 1], p[i], q[i])
    # A succession of alpine windmills breaks the near silhouette.
    for base in (-0.84, 1.44, 3.2, 4.41):
        for k, rise in enumerate((33, 45, 41, 36)):
            a = base + k * 0.125
            f = Frame(polar(a, 290, 0), a)
            m.cone(f(0, -3, 0), 2.4, rise * 1.48, ("shell", "ivory", "silver"), 7)
            m.block("porcelain", f, 0, rise, 0, 2.9, 2.5, 5.1)
            for j in range(3):
                angle = j * TAU / 3 + k * 1.12 + base

                def blade(t, z):
                    x = t * rise * 0.46
                    return f(
                        x * math.cos(angle) - z * math.sin(angle),
                        rise + x * math.sin(angle) + z * math.cos(angle),
                        -2.92,
                    )

                p, q, r, s = blade(0.04, -0.35), blade(0.07, 1.1), blade(0.86, 0.62), blade(0.86, -0.32)
                m.quad("porcelain", p, q, r, s)
                m.tri("red", s, r, blade(1, 0.45))
    m.save(models)


def trees(m, p, size, rng):
    m.cone(add(p, (0, -0.7, 0)), 0.115 * size, size, ("loam",), 4)
    a = rng.uniform(0, TAU)
    for j in range(3):
        m.cone(
            add(p, (0, (0.1 + j * 0.215) * size, 0)),
            (0.315 - 0.063 * j) * size,
            0.47 * size,
            ("pine", "fir", "needles", "fir", "sage"),
            5,
            a + j * 0.71,
        )


def banner(m, f, x, z, hue, h=8):
    m.block("rail", f, x, h * 0.5, z, 0.085, h, 0.085)
    for j, paint in enumerate((hue, "ivory", "sash", hue)):
        y = h - j * 0.68
        wave = -0.12 * math.sin(j * 0.9)
        p, q = f(x, y, z), f(x, y - 0.68, z)
        r, s = f(x + 1.25, y - 1.04, z + wave), f(x + 1.25, y - 0.36, z + wave)
        m.quad(paint, p, s, r, q)
        m.quad(paint, q, r, s, p)


def pavilion(m, f, n):
    """Cantilevered team garages, open on the track side at local -Z."""
    w = 6 * n
    for color, y, h, d in (
        ("shadow", 1.8, 5.8, 8),
        ("glass", 5.85, 2.35, 8.75),
        ("ivory", 4.74, 0.48, 10),
        ("teal", 7.42, 0.62, 10.2),
        ("ivory", 7.91, 0.36, 11.3),
    ):
        m.block(color, f, 0, y, 0, w, h, d)
    for j in range(n):
        x = (j + 0.5) * 6 - w / 2
        c = ("orange", "surf", "lemon", "rail")[j % 4]
        m.block(c, f, x, 3.87, -4.23, 5.9, 0.67, 0.6)
        m.block("ballast", f, x, 1.55, -4.1, 4.7, 3.7, 0.36)
        for s in (-1, 1):
            m.block("ivory", f, x + s * 2.65, 2, -4.3, 0.5, 5, 1)
            m.block("sash", f, x + s * 1.5, 6.1, -4.4, 0.18, 2.4, 0.24)
            m.block(c, f, x + s * 2.65, 0.55, -4.3, 0.55, 0.93, 1.1)
        m.beam("shell", f(x - 2.96, 5, -4.64), f(x + 2.96, 6.96, -4.64), 0.17)
        m.beam("porcelain", f(x, 7.9, 5), f(x, 10.3, -6), 5.95, 0.5)
        banner(m, f, x, 0, c, 13.2)


def belvedere(m, f):
    """Flared timing pavilion and layered wind vanes."""
    m.block("shadow", f, 0, 6, 0, 5.7, 14, 7)
    for side in (-1, 1):
        m.beam("ivory", f(side * 2.6, -1, -3.6), f(side * 5.1, 16, -3.6), 0.88, 0.58)
        m.beam("teal", f(side * 2.1, -1, -4), f(side * 3.8, 16, -4), 0.4, 0.44)
    for i in range(3):
        y = 9.2 + i * 3.45
        m.block("glass", f, 0, y + 1.64, 0, 10 + i, 3.3, 8.7)
        m.block("sash", f, 0, y - 0.32, 0, 12.5 + i, 0.72, 9.8)
        m.block("ivory", f, 0, y + 0.2, 0, 13 + i, 0.53, 10.3)
        m.block("orange" if i == 2 else "surf", f, 0, y + 0.62, 0, 12 + i, 0.35, 9.4)
        for x in range(-5, 6, 2):
            m.block("shadow", f, x, y + 2, -4.4, 0.19, 2.7, 0.25)
    for i in range(4):
        x = (i - 1.5) * 4.6
        m.beam("rail", f(x, 18.8, 5), f(x, 21.7, -6), 4.5, 0.43)
        m.beam("red", f(x, 18.3, 4), f(x, 21.2, -5.7), 4.45, 0.52)
    m.block("sash", f, 0, 23, 1, 0.52, 7.8, 0.58)
    m.block("lemon", f, 0, 26.6, 1, 0.8, 1.8, 0.85)
    for x in (-4.4, -2.2, 2.2, 4.4):
        banner(m, f, x, -0.65, "orange" if x > 0 else "jade", 23)


def orchard(models):
    m = Model("woodlands")
    rng = Random(737)
    # At least 260 metres from each layout centre. The pass is recentered on (175,200).
    for i in range(68):
        a = i * TAU / 68
        f = Frame(polar(a, 284, 0), a)
        h = rng.uniform(8, 19)
        m.cone(f(0, -2.5, 0), 15, h, ("pine", "fir", "granite", "fir", "sage"), 6)
        for _ in range(4):
            trees(m, f(rng.uniform(-14, 14), -0.1, rng.uniform(-15, -4)), rng.uniform(7, 18), rng)
    m.save(models)


def bluff(m, p, r, h, seed):
    """Split stone columns with irregular caps and two sloping strata."""
    rng = Random(seed)
    sides = 7
    rim = []
    for i in range(sides):
        a = TAU * (i + rng.uniform(-0.14, 0.14)) / sides
        low = add(p, polar(a, r, 0))
        mid = add(p, polar(a, r * rng.uniform(0.6, 0.93), h * rng.uniform(0.3, 0.6)))
        high = add(p, polar(a, r * rng.uniform(0.28, 0.54), h * rng.uniform(0.72, 0.98)))
        rim.append((low, mid, high))
    for j, (a, b, c) in enumerate(rim):
        u, v, w = rim[j - 1]
        m.tri(rng.choice(("loam", "basalt", "pine")), u, a, v)
        m.tri(rng.choice(("boulder", "granite", "pine")), v, a, b)
        m.tri(rng.choice(("ridge", "granite", "shadow")), v, b, w)
        m.tri(rng.choice(("boulder", "granite", "basalt")), w, b, c)
        m.tri(rng.choice(("moss", "sage", "fir")), w, c, add(p, (0, h, 0)))


def features(m, route, start, rng):
    """Place structures beyond the driving and chase-camera corridors."""
    f = start
    if route == 0:
        belvedere(m, Frame(f(42, 0, 38), -0.84))
        pavilion(m, Frame(f(-43, 0, 29), -1.42, 0), 5)
        pavilion(m, Frame(f(32, 0, 75), 0.69), 8)
        pavilion(m, Frame((-21, 0, 155)), 9)
        belvedere(m, Frame((-231, 0, 19), -1.4))
        # The glass footbridge spans the garages, away from the racing line.
        for i in range(12):
            x = i * 8 - 49
            m.block("glass", f, x, 8.6, 148, 8.05, 3.5, 4)
            m.block("rail", f, x, 10.5, 148, 8, 0.38, 4.4)
            m.block("rail", f, x, 6.6, 148, 8, 0.48, 4.4)
            m.beam("rail", f(x - 4, 6.7, 145.8), f(x + 4, 10.5, 145.8), 0.25)
            if i % 3 == 0:
                m.block("sash", f, x, 3, 148, 2, 7, 2)
        for base, size in (
            ((25, 0, 0), 64),
            ((-65, 0, 8), 42),
            ((-159, 0, -150), 17),
            ((178, 0, 129), 12),
            ((201, 0, -99), 23),
            ((-108, 0, 161), 16),
        ):
            for _ in range(19):
                p = add(base, polar(rng.random() * TAU, size * rng.random(), -0.15))
                trees(m, p, rng.uniform(6, 14), rng)
    elif route == 1:
        belvedere(m, Frame((40, 0, -22), 2.45))
        pavilion(m, Frame((-18, 0, 46), -0.1), 5)
        pavilion(m, Frame((191, 0, 438), -0.35), 7)
        for center in (
            (46, 0, 97),
            (116, 0, 22),
            (174, 0, 164),
            (318, 0, 80),
            (237, 0, 241),
            (416, 0, 238),
            (318, 0, 387),
            (158, 0, 333),
        ):
            for i in range(12):
                p = add(center, polar(rng.random() * TAU, 25 * rng.random(), -1))
                bluff(m, p, rng.uniform(5, 14), rng.uniform(7, 26), 579 + i + center[0])
                trees(m, add(p, (6, 0, 5)), rng.uniform(14, 32), rng)
    else:
        pavilion(m, Frame((22, 0, 100), -0.25), 9)
        belvedere(m, Frame((-98, 0, -8), 1.1))
        belvedere(m, Frame((93, 0, 5), -1.94))
        for base in ((0, 0, 147), (88, 0, -135), (-214, 0, -12), (-77, 0, 127), (203, 0, 16), (-41, 0, -115)):
            for _ in range(16):
                trees(m, add(base, polar(rng.random() * TAU, 21 * rng.random(), -0.1)), rng.uniform(4, 15), rng)


def tracks():
    circuit = [(200 * math.cos(i * TAU / 24), 0, 120 * math.sin(i * TAU / 24)) for i in range(24)]
    climb = [
        (0, 0, 0),
        (50, 2, 30),
        (120, 5, 80),
        (180, 10, 60),
        (220, 15, 100),
        (280, 20, 150),
        (320, 18, 200),
        (350, 12, 260),
        (300, 8, 310),
        (250, 5, 350),
        (200, 2, 380),
        (150, 0, 400),
    ]
    eight = [(-160 * math.sin(t * TAU / 32), 0, 80 * math.sin(t * TAU / 16)) for t in range(32)]
    return circuit, climb, eight


def segment(p, q):
    dx, dy, dz = sub(q, p)
    length = math.hypot(dx, dz)
    return Frame(p, math.atan2(dx, dz), dy / length), length


def grid(m, start, route):
    f = Frame(start.p, math.atan2(start.v[0], start.v[2]))
    if route == 1:
        m.pad("skid2", f, 0, -0.004, -9, 12, 18)
        m.pad("apron", f, 0, -0.055, -9, 24, 18)
        for side in (-1, 1):
            m.pad("paint", f, side * 5.7, 0.005, -9, 0.17, 18)
            m.pad("stripe", f, side * 7.455, -0.021, -9, 1.65, 18)
            m.pad("fog", f, side * 8.375, -0.025, -9, 0.19, 18)
            m.pad("paint", f, side * 11.89, -0.015, -9, 0.22, 18)
            m.pad("moss", f, side * 13.3, -0.068, -9, 2.6, 18)
            m.pad("meadow", f, side * 16.4, -0.082, -9, 3.6, 18)
            m.pad("clover", f, side * 20.1, -0.1, -9, 3.8, 18)

    # The starting boxes follow RacingRaceFlow, two across with six metres per rank.
    # Keep the checker clear of the front tyres at the start line.
    def grid_paint(color, x, lift, z, width, length):
        lo, hi = z - length / 2, z + length / 2
        if not start.v[1] or hi <= 0:
            m.pad(color, f, x, lift, z, width, length)
            return
        # The flat apron meets the grade at z=0. Splitting there keeps the
        # side bars on the surface instead of bridging or cutting into it.
        if lo < 0:
            m.pad(color, f, x, lift, lo / 2, width, -lo)
            lo = 0
        m.pad(color, start, x, lift, (lo + hi) / 2, width, hi - lo)

    for r in range(3):
        for side in (-1, 1):
            x, z = 2.25 * side, -6 * r
            for s in (-1, 1):
                grid_paint("paint", x + s * 1.24, 0.031, z, 0.12, 4.65)
                grid_paint("timer", x + s * 0.92, 0.034, z + 2.25, 0.65, 0.15)
                grid_paint("paint", x + s * 1.04, 0.036, z - 2.29, 0.51, 0.12)
            grid_paint("paint", x, 0.032, z + 2.24, 1.4, 0.13)
    for j in range(3):
        for i in range(28):
            m.pad("paint" if (i + j) % 2 else "oil", start, (i - 13.5) * 0.4, 0.041, 2.75 + j * 0.4, 0.4, 0.4)


def hazards(m):
    # The painted limits refer to the in-game XZ radii. Players can still steer around each hazard.
    f = Frame((3, 0, 120), -math.pi / 2)
    for j, (r, c) in enumerate(((3.9, "oil"), (3.4, "spectrum"), (2.85, "petrolblue"), (2.45, "oil"))):
        rim = []
        h = 0.037 + j * 0.005
        for i in range(25):
            a = TAU * i / 25
            d = r * (0.85 + 0.11 * math.sin(5 * a) + 0.04 * math.cos(8 * a))
            rim.append(f(d * math.cos(a), h, d * math.sin(a)))
        for i in range(25):
            m.tri(c, f(0, h, 0), rim[i], rim[i - 1])
    f = Frame((0, 0, -120), math.pi / 2)
    m.pad("petrol", f, 0, 0.033, 0, 3.7, 4.48)
    for side in (-1, 1):
        m.pad("mint", f, side * 1.81, 0.038, 0, 0.115, 4.48)
        for j in range(3):
            z = j * 1.3 - 1.8
            pts = [
                f(0, 0.048, z + 0.88),
                f(0, 0.048, z + 1.35),
                f(1.63 * side, 0.048, z + 0.47),
                f(1.63 * side, 0.048, z),
            ]
            m.quad("boost", *(pts if side == 1 else reversed(pts)))


def hillside(m, f, length, p, q, extent, route, rng):
    # Shoulders and grading meet at the bisector of each bend. Their outer edge
    # is the surface query's half-width, twice the visual centre ribbon radius.
    def at(t, x, y):
        return add(f(0, y, t * length), mul(mix(p, q, t), x))

    def strip(c, a, b, y, end_y=None):
        h = y if end_y is None else end_y
        m.quad(c, at(0, a, y), at(1, a, y), at(1, b, h), at(0, b, h))

    strip("apron", -extent, extent, -0.055)
    for sign in (-1, 1):
        x = extent * sign
        v = extent * 0.5

        def ribbon(c, a, b, y):
            left, right = sorted((sign * a, sign * b))
            strip(c, left, right, y)

        ribbon("stripe", v + 0.63, v + 2.28, -0.021)
        ribbon("fog", v + 2.28, v + 2.47, -0.025)
        ribbon("paint", extent - 0.22, extent, -0.015)
        ribbon("moss", extent, extent + 2.6, -0.068)
        ribbon("meadow", extent + 2.6, extent + 6.2, -0.082)
        ribbon("clover", extent + 6.2, extent + 10, -0.1)
        if route == 1:
            # Close the mountain road down to the run-off slab, including the high bridge.
            a, b = at(0, x + sign * 10, -0.1), at(1, x + sign * 10, -0.1)
            c, d = at(1, x + sign * 18, 0), at(0, x + sign * 18, 0)
            c, d = (c[0], -0.32, c[2]), (d[0], -0.32, d[2])
            poly = [a, b, c, d]
            m.quad("sage", *(poly if sign > 0 else reversed(poly)))
        # Angular hatching lends the side lane a sense of speed.
        for j in range(max(1, int(length / 4))):
            t = (j + 0.45) * 4 / length
            shape = [
                at(t, sign * (v + 0.76), -0.006),
                at(t + 0.39 / length, sign * (v + 0.76), -0.006),
                at(t + 1.45 / length, sign * (v + 2.16), -0.006),
                at(t + 1.06 / length, sign * (v + 2.16), -0.006),
            ]
            m.quad("teal", *(shape if sign > 0 else reversed(shape)))
        # Delineate the existing outer barrier at the circuit bends without adding new obstacles.
        if route == 0:
            if sign > 0 and f.p[0] < 189:
                for y, c, h in ((0.45, "ballast", 0.54), (0.83, "rail", 0.19), (1.1, "rail", 0.17)):
                    m.beam(c, at(0, x + 0.31 + 2, y), at(1, x + 0.31 + 2, y), 0.25, h)
                for j in range(int(length / 5)):
                    m.block("steel", f, x + 2.54, 0.5, (j + 0.5) * 5, 0.21, 1.34, 0.21)
        for j in range(int(length / 4)):
            t = (j + rng.random()) * 4 / length
            d = extent + rng.uniform(3.5, 9.7)
            a = at(t, sign * d, -0.070)
            b = at(t + 0.42 / length, sign * (d + 0.28), -0.070)
            c = at(t + 0.64 / length, sign * d, -0.070)
            m.tri(rng.choice(("moss", "meadow", "broom")), a, c if sign > 0 else b, b if sign > 0 else c)


def road(models, route, points):
    m = Model(("sunset", "pass", "crossover")[route])
    rng = Random(1680 + route)
    loop = route != 1
    extent = (14, 12, 12)[route]
    n = len(points) - int(not loop)
    segments = [segment(points[i], points[(i + 1) % len(points)]) for i in range(n)]

    def bisector(index):
        if not loop and index in (0, n):
            return segments[0 if index == 0 else -1][0].u
        a, b = segments[index - 1][0].u, segments[index % n][0].u
        return mul(add(a, b), 1 / (1 + sum(i * j for i, j in zip(a, b))))

    for i, (f, length) in enumerate(segments):
        p, q = bisector(i), bisector(i + 1)
        hillside(m, f, length, p, q, extent, route, rng)
        # Segment midpoint is the transition used by GetSurfaceAt.
        if route == 1:
            for half in range(2):
                surface = {4: "clay", 5: "clay", 6: "pebble"}.get(i + half)
                if surface:
                    z = length * (0.25 + half * 0.5)
                    m.pad(surface, f, 0, 0.027, z, extent, length * 0.5)
                    for s in (-1, 1):
                        m.pad("silt" if surface == "clay" else "basalt", f, s * 2.1, 0.033, z, 1.05, length * 0.5)
                    for _ in range(47):
                        x, a = rng.uniform(-5.8, 5.8), z + rng.uniform(-0.24, 0.24) * length
                        m.tri(
                            "sand" if surface == "clay" else "dust",
                            f(x, 0.037, a),
                            f(x + 0.095, 0.037, a + 0.34),
                            f(x + rng.uniform(0.16, 0.32), 0.037, a),
                        )
        # Short clean ends avoid overlaps at bends. Do not stripe across the other leg of the eight.
        begin = 21 if route == 2 and i % 16 == 0 else 2
        end = length - (21 if route == 2 and i % 16 == 15 else 2)
        v = extent / 2
        if end <= begin:
            continue
        for sign in (-1, 1):
            m.pad("paint", f, sign * (v - 0.32), 0.043, (begin + end) / 2, 0.165, end - begin)
            for j in range(int((end - begin) / 2.1)):
                if j % 2 == 1:
                    continue
                z = begin + (j + 0.5) * 2.1
                c = "paint" if z < length * 0.5 else "red"
                m.pad(c, f, sign * (v + 0.425), 0.066, z, 0.84, 2.08)
            for j in range(int((end - begin) / 7)):
                z = begin + (j + 0.5) * 7
                m.pad("paint", f, sign * (v - 1.01), 0.044, z, 0.11, 2.5)
        if route != 1:
            for j in range(3):
                x, z = rng.uniform(-3.3, 3.3), rng.uniform(begin + 2, end - 2)
                for s in (-1, 1):
                    m.pad("skid", f, x + s * 0.87, 0.018 + 0.002 * j, z, 0.19, min(4, end - begin))
    grid(m, segments[0][0], route)
    if route == 1:
        f, length = segments[-1]
        # The mountain finish is at the far gate. Show the existing end cap too.
        for j in range(3):
            for i in range(28):
                m.pad(
                    "paint" if (i + j) % 2 else "oil",
                    f,
                    (i - 13.5) * 0.4,
                    0.049,
                    length - 2.9 + j * 0.4,
                    0.4,
                    0.4,
                )
        end = Frame(points[-1], math.atan2(f.v[0], f.v[2]))
        m.pad("apron", end, 0, -0.053, 6, 24, 12)
        for side in (-1, 1):
            m.pad("stripe", end, side * 8, -0.024, 6, 2, 12)
            m.pad("paint", end, side * 11.9, -0.012, 6, 0.19, 12)
        for i in range(3):
            m.pad("paint", end, 0, -0.021, 9 + i * 1.1, 11.2, 0.35)
    if route == 0:
        hazards(m)
    m.save(models)
    scenery = Model(("summit", "switchback", "festival")[route])
    features(scenery, route, Frame(points[0], math.atan2(segments[0][0].v[0], segments[0][0].v[2])), rng)
    scenery.save(models)


def wordmark(models):
    """Slanted vector lettering on the unused front panel of the existing gantry."""
    m = Model("sunreach")
    paths = {
        "S": [[(5, 6), (1, 6), (0, 5), (0, 3.8), (1, 3), (4, 3), (5, 2.2), (5, 1), (4, 0), (0, 0)]],
        "U": [[(0, 6), (0, 1), (1, 0), (4, 0), (5, 1), (5, 6)]],
        "N": [[(0, 0), (0, 6), (5, 0), (5, 6)]],
        "R": [[(0, 0), (0, 6), (4, 6), (5, 5), (5, 4), (4, 3), (0, 3)], [(2.5, 3), (5, 0)]],
        "E": [[(5, 6), (0, 6), (0, 0), (5, 0)], [(0, 3), (4, 3)]],
        "A": [[(0, 0), (0, 3), (1.8, 6), (5, 6), (5, 0)], [(0, 2.5), (5, 2.5)]],
        "C": [[(5, 6), (1, 6), (0, 5), (0, 1), (1, 0), (5, 0)]],
        "H": [[(0, 0), (0, 6)], [(0, 3), (5, 3)], [(5, 0), (5, 6)]],
    }
    # 7 x 0.9 metre panel, centre at 6.30. Do not obscure the lamps or score tower.
    for j, letter in enumerate("SUNREACH"):

        def point(p):
            x, y = p
            return (j - 3.5) * 0.606 + (x - 2.5) * 0.081 + (y - 3) * 0.019, 6.3 + (y - 3) * 0.087, -0.472

        for path in paths[letter]:
            for a, b in zip(path, path[1:]):
                start, end = point(a), point(b)
                d = normal(sub(end, start))
                t = mul(d, 0.035)
                n = (d[1] * 0.051, -d[0] * 0.051, 0)
                start, end = sub(start, t), add(end, t)
                m.quad("obsidian", sub(start, n), sub(end, n), add(end, n), add(start, n))
    for side in (-1, 1):
        for i, c in enumerate(("ivory", "lemon", "red")):
            x = (-3.27 if side < 0 else 2.61) + i * 0.236
            m.quad(c, (x - 0.13, 6, -0.48), (x + 0.02, 6.6, -0.48), (x + 0.20, 6.6, -0.48), (x + 0.05, 6, -0.48))
    m.save(models)


def generate(root):
    models = root / "Models/Racing/Sunreach"
    models.mkdir(exist_ok=False, parents=True)
    paint_sky(root, models)
    wordmark(models)
    skyline(models)
    orchard(models)
    for route, points in enumerate(tracks()):
        road(models, route, points)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="An empty directory that receives the new Assets tree")
    args = parser.parse_args()
    if args.output.exists() and any(args.output.iterdir()):
        parser.error("Choose a new output directory")
    generate(args.output / "Assets")
