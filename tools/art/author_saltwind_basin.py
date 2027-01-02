"""Author the Saltwind Basin battlefield for SparkGameRTS, in metres.

This is original geometric artwork under the repository's Spark Open License.
Python 3.10+ standard library only. Pass a scratch directory to regenerate both
Wavefront files. No source art, engine binaries, user files or network required.
"""

import argparse
from collections import defaultdict
import math
from pathlib import Path
from random import Random


# Approximate midday sRGB swatches. The basic shader applies sunlight and camera fill
# to MTL Kd, so undo the expected light here rather than baking texture dependencies.
SWATCHES = {
    "juniper": "294c46",
    "reed": "376054",
    "pine": "426c57",
    "willow": "557b59",
    "lichen": "638655",
    "sage": "718e59",
    "grass": "819654",
    "straw": "989f5b",
    "loess": "b19961",
    "alkali": "b4a369",
    "chalk": "c3b27d",
    "caliche": "dad092",
    "mud": "937d56",
    "sand": "c4a572",
    "clay": "aa865b",
    "rut": "796444",
    "shale": "465658",
    "slate": "657373",
    "flint": "8f9988",
    "pitch": "263337",
    "rim": "34484b",
    "dock": "4a5b5c",
    "hatch": "586869",
    "rail": "778a83",
    "salt": "d3cfac",
    "amber": "e5ab50",
    "signal": "74cec2",
    "rust": "be6952",
}
# Separate the surface levels for D24 at the 46 m gameplay camera. The fallback
# ground is at -50 mm and the top of the command deck is at -5 mm.
EARTH, DUST, ROAD, APRON, MARK = -0.040, -0.031, -0.023, -0.014, -0.006
FIELD = 240
RIM = 48


def move(point, vector, k=1):
    return point[0] + k * vector[0], point[1] + k * vector[1]


def direction(angle):
    return math.cos(angle), math.sin(angle)


def planar(p, height):
    return p[0], height, p[1]


def norm(v):
    n = math.hypot(*v)
    return tuple(x / n for x in v)


def fmt(n):
    return f"{n:.4f}".rstrip("0").rstrip(".") if n else "0"


class Mesh:
    """Positions and normals are shared across material batches."""

    def __init__(self):
        self.random = Random(0x51ABE)
        self.points = {}
        self.normals = {}
        self.faces = defaultdict(list)
        self.reserve = []
        self.lanes = []
        self.markings = []

    def tri(self, color, a, b, c):
        a, b, c = (tuple(round(t, 4) for t in v) for v in (a, b, c))
        ex, ey, ez = (y - x for x, y in zip(a, b))
        fx, fy, fz = (y - x for x, y in zip(a, c))
        nx, ny, nz = ey * fz - ez * fy, ez * fx - ex * fz, ex * fy - ey * fx
        if ny < 0:  # Positive Y winding on every walkable surface.
            b, c = c, b
            nx, ny, nz = -nx, -ny, -nz
        if math.hypot(nx, ny, nz) < 0.00001:
            raise ValueError((a, b, c))
        normal = tuple(round(t, 4) for t in norm((nx, ny, nz)))
        ni = self.normals.setdefault(normal, len(self.normals) + 1)
        corners = [self.points.setdefault(p, len(self.points) + 1) for p in (a, b, c)]
        self.faces[color].append((corners, ni))

    def face(self, color, points, height):
        v = [planar(p, height) for p in points]
        for i in range(2, len(v)):
            self.tri(color, v[0], v[i - 1], v[i])

    def box(self, color, center, length, width, angle=0, height=MARK):
        u = direction(angle)
        v = -u[1], u[0]
        self.face(
            color,
            [
                move(move(center, u, a * length / 2), v, b * width / 2)
                for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1))
            ],
            height,
        )

    def band(self, center, radius, radii, palette, sides, height, angle=0, squared=False):
        # Contiguous rings with clipped corners, no stacked coplanar decals.
        u, v = radius
        self.reserve.append((center, max(radius)))
        shape = [direction(i * math.tau / sides + angle) for i in range(sides)]
        if squared:
            # The command deck spans a rectangle. Keep the apron visible at its corners.
            shape = [
                (1, 0.78),
                (0.78, 1),
                (-0.78, 1),
                (-1, 0.78),
                (-1, -0.78),
                (-0.78, -1),
                (0.78, -1),
                (1, -0.78),
            ]
            sides = len(shape)
        prev = None
        for scale, color in zip(radii, palette, strict=True):
            rim = [move(center, (u * x, v * z), scale) for x, z in shape]
            for i in range(sides):
                p = [rim[i - 1], rim[i]]
                p += [prev[i], prev[i - 1]] if prev else [center]
                self.face(color, p, height)
            prev = rim

    def write(self, output):
        output.mkdir(exist_ok=True, parents=True)
        header = "# Saltwind Basin | SparkGameRTS | tools/art/author_saltwind_basin.py\n"
        obj = [header, "mtllib saltwind_basin.mtl\no Saltwind_Basin\n"]
        mtl = [header]
        for x, y, z in self.points:
            obj.append(f"v {fmt(x - FIELD / 2)} {fmt(y)} {fmt(z - FIELD / 2)}\n")
        for x, y, z in self.normals:
            obj.append(f"vn {fmt(x)} {fmt(y)} {fmt(z)}\n")
        for name, rgb in SWATCHES.items():
            if not self.faces[name]:
                raise ValueError("unused material " + name)
            obj.append(f"usemtl {name}\n")
            channels = [int(rgb[i : i + 2], 16) / (255 * k) for i, k in zip((0, 2, 4), (1.37, 1.32, 1.22))]
            mtl.append(f"newmtl {name}\nKd {' '.join(map(fmt, channels))}\nd 1\nillum 1\n")
            for (a, b, c), n in self.faces[name]:
                obj.append(f"f {a}//{n} {b}//{n} {c}//{n}\n")
        if set(self.faces) != set(SWATCHES):
            raise ValueError("unmapped material")
        (output / "saltwind_basin.obj").write_bytes("".join(obj).encode("ascii"))
        (output / "saltwind_basin.mtl").write_bytes("".join(mtl).encode("ascii"))


def climate(x, z):
    # Long curving strata interspersed with dry, wind-scoured high points.
    return (
        4.6
        + 1.38 * math.sin(0.095 * x + 0.046 * z)
        + 1.17 * math.cos(0.141 * z - 0.042 * x)
        + 0.84 * math.sin(0.218 * x + 0.053 * z + math.cos(0.2 * z))
        + 0.5 * math.cos(0.39 * z - 0.18 * x)
        + 0.55 * math.sin(0.036 * x - 0.069 * z)
    )


def basin(m):
    random = m.random
    palette = list(SWATCHES)[:9]
    columns = list(range(-RIM, FIELD + RIM + 1, 4))
    grid = []
    for z in columns:
        row = []
        for x in columns:
            px = x if x in (columns[0], columns[-1]) else x + random.uniform(-1.1, 1.1)
            pz = z if z in (columns[0], columns[-1]) else z + random.uniform(-1.1, 1.1)
            # Only outside the 96x96 playfield can the horizon rise into hills.
            edge = max(-px, -pz, px - FIELD, pz - FIELD)
            rise = max(0, edge - 7) * (
                0.18
                + 0.05 * random.random()
                + 0.07 * math.cos(0.11 * (x + z))
                + 0.05 * math.sin(0.19 * (x - z))
            )
            row.append((px, EARTH + rise, pz))
        grid.append(row)
    for j in range(1, len(columns)):
        for i in range(1, len(columns)):
            cell = [grid[j - 1][i - 1], grid[j][i - 1], grid[j][i], grid[j - 1][i]]
            if random.random() < 0.5:
                cell.append(cell.pop(0))
            for a, b, c in ((0, 1, 2), (0, 2, 3)):
                p, q, r = cell[a], cell[b], cell[c]
                x, z = [(p[k] + q[k] + r[k]) / 3 for k in (0, 2)]
                tone = int(climate(x, z) + random.uniform(-0.58, 0.58))
                color = palette[max(0, min(tone, len(palette) - 1))]
                # Two dry washes cut past the central road. Bleached, passable
                # gravel streaks share the terrain mesh, with no water or cliffs.
                cross = x + z + 7 * math.sin(0.11 * x + 2) + 3 * math.sin(0.32 * z)
                wash = min(abs(cross - 186), abs(cross - 300)) + random.uniform(-2.4, 2.4)
                if wash < 13:
                    color = ("caliche", "chalk", "alkali", "loess", "straw")[max(0, int(wash / 2.7))]
                if max(p[1], q[1], r[1]) > 2:
                    elevation = (p[1] + q[1] + r[1]) / 3 + random.uniform(-1.1, 1.1)
                    color = "shale" if elevation < 5 else ("slate" if elevation < 10 else "flint")
                m.tri(color, p, q, r)

    # A coarse perimeter backs the near ridge at the far corners of the camera.
    # Keep the same inner vertices, then progressively reduce detail off-map.
    horizon_rng = Random(0xF1A7)
    loop = grid[0][:-1] + [row[-1] for row in grid[:-1]] + grid[-1][:0:-1] + [row[0] for row in grid[:0:-1]]
    for margin in (60, 85, 120, 180, 240):
        outer = []
        for x, _, z in loop:
            extent = max(abs(x - FIELD / 2), abs(z - FIELD / 2))
            scale = (FIELD / 2 + margin) / extent
            height = 9 + 3 * math.sin(0.11 * x + 0.09 * z) + horizon_rng.uniform(0, 1.5)
            outer.append(((x - FIELD / 2) * scale + FIELD / 2, height, (z - FIELD / 2) * scale + FIELD / 2))
        for i in range(len(loop)):
            tone = "shale" if outer[i][1] < 10 else "slate"
            m.tri(tone, loop[i - 1], loop[i], outer[i])
            m.tri(tone, outer[i], outer[i - 1], loop[i - 1])
        loop = outer


def ribbon(m, points, widths, tones, height, radius=1):
    m.lanes.extend((p, q, radius * widths[-1]) for p, q in zip(points, points[1:]))
    # Miter joins keep the shoulders continuous around bends.
    edge = [norm((q[0] - p[0], q[1] - p[1])) for p, q in zip(points, points[1:])]
    rows = []
    for i, point in enumerate(points):
        u, v = edge[max(0, i - 1)], edge[min(i, len(edge) - 1)]
        k = radius / (1 + u[0] * v[0] + u[1] * v[1])
        lateral = (-(u[1] + v[1]) * k, (u[0] + v[0]) * k)
        rows.append([move(point, lateral, w) for w in widths])
    for start, end in zip(rows, rows[1:]):
        for i, color in enumerate(tones):
            m.face(color, [start[i], start[i + 1], end[i + 1], end[i]], height)


def trail(m, points, width):
    ribbon(
        m,
        points,
        [-1, -0.83, -0.5, -0.39, 0.39, 0.5, 0.83, 1],
        ["mud", "clay", "rut", "sand", "rut", "clay", "mud"],
        DUST,
        width,
    )


def avenue(m, points):
    ribbon(
        m,
        points,
        [-3.4, -3.1, -2.48, -2.25, -2.1, 2.1, 2.25, 2.48, 3.1, 3.4],
        ["rut", "slate", "pitch", "salt", "shale", "salt", "pitch", "slate", "rut"],
        ROAD,
    )
    for a, b in zip(points, points[1:]):
        length = math.dist(a, b)
        angle = math.atan2(b[1] - a[1], b[0] - a[0])
        for k in range(1, round(length / 4.8)):
            c = move(a, direction(angle), length * k / round(length / 4.8))
            m.markings.append((c, angle))


def landing(m, center, size, signal):
    # Each pad sits below the kit pivot. Sunken edge grooves, paired beacons and
    # corner bars frame each real building without adding fake playable structures.
    x, z = center
    w, d = size
    wide = w > 14
    m.band(
        center,
        (w, d),
        [0.73, 0.79, 0.87, 0.91, 1],
        ["dock", "hatch", "rim", "rail", "pitch"],
        8,
        APRON,
        math.pi / 8,
        squared=wide,
    )
    offset = 0.93 if wide else 0.775
    for side in (-1, 1):
        for i in (-1, 0, 1):
            m.box(signal, (x + i * 0.18 * w, z + side * offset * d), 0.12 * w, 0.043 * d)
            m.box("pitch", (x + side * offset * w, z + i * 0.17 * d), 0.052 * w, 0.108 * d)
        if wide:
            # Dock stripes sit 11 mm above the live 25 m x 21 m deck, outside
            # the command center's 10 m x 10 m foundation.
            for i in range(-4, 5):
                m.box("hatch", (x + side * 9.2, z + i * 1.93), 4.9, 1.79, height=0.006)
            for i in range(-2, 3):
                m.box("rim", (x + side * 6.23, z + i * 3.65), 0.26, 3.1, height=0.006)
            for i in (-4.8, 4.8):
                m.box("salt", (x + i, z + side * 8.2), 0.18, 3.0, height=0.006)
            for i in range(-3, 4):
                m.box("amber", (x + 1.07 * i, z + side * 6.65), 0.42, 1.04, 0.6, height=0.006)
            m.box("rim", (x, z + side * 9.5), 7.9, 0.26, height=0.006)
            continue
        for corner in (-1, 1):
            m.box(
                "amber",
                (x + side * 0.53 * w, z + corner * 0.53 * d),
                0.22 * w,
                0.036 * d,
                -math.pi / 4 * side * corner,
            )


def yards(m):
    # Roads link the actual 2.5 m start cells, with a continuous central transit
    # loop. No unit or opponent position is read at runtime.
    trunk = [
        (40, 45),
        (63, 66),
        (88, 84),
        (105, 105),
        (120, 120),
        (135, 135),
        (152, 156),
        (177, 174),
        (200, 195),
    ]
    avenue(m, trunk)
    for mirror in (False, True):
        signal = "rust" if mirror else "signal"

        def point(p):
            return (FIELD - p[0], FIELD - p[1]) if mirror else p

        def route(points):
            return [point(p) for p in points]

        barracks = (75, 45) if mirror else (77.5, 47.5)
        minerals = (35, 72.5) if mirror else (32.5, 72.5)
        gas = (87.5, 35) if mirror else (90, 37.5)
        avenue(m, route([(63, 66), (72, 56), barracks]))
        trail(m, route([(63, 66), (57, 70), (51, 71), (43, 69), minerals]), 2.1)
        trail(m, route([barracks, (83, 42), gas]), 1.8)
        trail(m, route([(63, 66), (59, 78), (65, 87), (72.5, 90), (88, 84)]), 1.62)
        trail(
            m,
            route(
                [(88, 84), (108, 76), (122, 77), (142, 89), (150, 103), (152, 120), (147, 131), (135, 135)]
            ),
            2.25,
        )
        landing(m, point(barracks), (7.65, 6.4), signal)
        landing(m, point((63, 66)), (6.35, 6.35), signal)
        landing(m, point((88, 84)), (5.25, 5.25), signal)
        landing(m, point((40, 45)), (14.8, 12.8), signal)
        for site in (minerals, gas):
            m.band(
                point(site),
                (4.56, 3.57),
                [0.55, 0.64, 0.82, 1],
                ["juniper", "pine", "reed", "juniper"],
                10,
                APRON,
            )
        if not mirror:
            for site, dimensions in [
                ((42.5, 65), (7.9, 7.45)),
                ((72.5, 90), (5.9, 5.9)),
                ((85, 60), (5.4, 5.4)),
                ((75, 70), (4.3, 4.3)),
            ]:
                landing(m, site, dimensions, signal)
    m.band(
        (120, 120),
        (10, 10),
        [0.45, 0.55, 0.64, 0.9, 0.94, 1],
        ["hatch", "pitch", "amber", "dock", "rail", "pitch"],
        16,
        APRON,
    )
    # Asymmetric splits around a central expansion joint.
    for side in (-1, 1):
        for k in range(3):
            c = move(
                move((120, 120), direction(math.pi / 4), (1.18 + 0.72 * k) * side),
                direction(-math.pi / 4),
                0.3 * side,
            )
            m.box("rim", c, 5.6 - 0.68 * k, 0.4, -math.pi / 4)
    for center, angle in m.markings:
        if all(math.dist(center, q) > radius + 0.8 for q, radius in m.reserve):
            m.box("amber", center, 1.68, 0.19, angle, MARK)
    for k in range(12):
        angle = k * math.tau / 12
        m.box("salt", move((120, 120), direction(angle), 7.7), 1.8, 0.26, angle + math.pi / 2)


def distance(p, a, b):
    d = b[0] - a[0], b[1] - a[1]
    t = sum((x - y) * z for x, y, z in zip(p, a, d)) / (d[0] ** 2 + d[1] ** 2)
    return math.dist(p, move(a, d, max(0, min(t, 1))))


def scree(m):
    # Low, scattered shale and tussocks. Do not place vertical scenery through
    # the pads or on the lanes. Limit the relief to 12 mm above the grid so
    # the 40 mm selection ring of a moving squad stays readable anywhere.
    rng = m.random
    for _ in range(580):
        x, z = rng.uniform(-4, 244), rng.uniform(-4, 244)
        p = x, z
        if any(math.dist(p, q) < r + 2.9 for q, r in m.reserve):
            continue
        if any(distance(p, a, b) < r + 2.9 for a, b, r in m.lanes):
            continue
        stone = rng.random() < 0.23
        dry = climate(x, z) > 5.35
        if stone:
            angle = rng.uniform(0, math.tau)
            scale = rng.uniform(0.63, 1.16)
            shadow = "rut" if dry else "juniper"
            for i in range(rng.randint(2, 5)):
                center = move(p, direction(angle + i * 2.38), 0.74 * math.sqrt(i) * scale)
                r = scale * rng.uniform(0.6, 1.1) / math.sqrt(1 + 0.48 * i)
                rim = [
                    move(center, direction(k * math.tau / 5 + angle), r * rng.uniform(0.69, 1.1))
                    for k in range(5)
                ]
                top = planar(move(center, (0.15, 0.04)), min(0.012, 0.04 * r))
                for k in range(5):
                    tone = rng.choice(("flint", "slate", "shale", "shale"))
                    a, b = rim[k - 1], rim[k]
                    m.tri(tone, planar(a, EARTH), planar(b, EARTH), top)
                    if (b[1] - a[1]) * 0.37 > (b[0] - a[0]) * 0.51:
                        m.face(shadow, [a, b, move(b, (0.37, 0.51)), move(a, (0.37, 0.51))], DUST)
        for i in range(8 if not stone else 4):
            center = move(p, direction(rng.uniform(0, math.tau)), rng.uniform(1.7 if stone else 0.2, 2.44))
            h = rng.uniform(0.001, 0.012)
            tone = rng.choice(("loess", "sand", "straw")) if dry else rng.choice(("lichen", "grass", "straw"))
            m.tri(
                tone,
                planar(move(center, (-0.2, 0.14)), EARTH),
                planar(move(center, (0.25, 0.12)), EARTH),
                planar(move(center, (0.45, -0.42)), h),
            )
            m.tri(
                "juniper" if not dry else "rut",
                planar(move(center, (-0.39, 0.14)), EARTH),
                planar(move(center, (0.06, 0.12)), EARTH),
                planar(move(center, (-0.29, -0.47)), h * 0.83),
            )


def make_basin(output):
    mesh = Mesh()
    basin(mesh)
    yards(mesh)
    scree(mesh)
    mesh.write(output)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="Destination directory for OBJ and MTL")
    make_basin(parser.parse_args().output)
