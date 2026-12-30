"""Lantern Post. Original solid models in metres, +Y up, local -Z forward.
Run Python 3.12 with --out pointing to a scratch Assets directory.
All geometry, materials and the lettering in the companion script are original.
"""

import argparse
from collections import defaultdict
from math import cos, sin, sqrt, tau
from pathlib import Path

palette = dict(
    night="241935",
    indigo="383365",
    blue="3360a7",
    ice="84edff",
    mint="32e4cf",
    deep="0c5757",
    jade="118f84",
    plum="61315f",
    violet="8c4eae",
    lilac="ed96ff",
    coal="170e28",
    eye="fcffff",
    ivory="ffe6b0",
    russet="8b3840",
    coral="f35052",
    peach="ff9365",
    brown="823630",
    brass="c56730",
    saffron="ffb43b",
    light="fff48d",
)
faces = defaultdict(list)


def minus(a, b):
    return tuple(i - j for i, j in zip(a, b))


def dot(a, b):
    return sum(i * j for i, j in zip(a, b))


def unit(n):
    length = sqrt(dot(n, n))
    if length < 1e-7:
        raise ValueError("Degenerate primitive")
    return tuple(i / length for i in n)


def cross(a, b):
    x, y, z = a
    u, v, w = b
    return y * w - z * v, z * u - x * w, x * v - y * u


def loft(color, rings):
    """Closed stack of equal-sided convex sections with flat-shaded bevels."""
    count = len(rings[0])
    centre = tuple(
        sum(c) / (len(rings) * count) for c in zip(*(p for row in rings for p in row))
    )

    def tri(a, b, c):
        normal = unit(cross(minus(b, a), minus(c, a)))
        if dot(normal, minus(a, centre)) < 0:
            b, c = c, b
            normal = tuple(-n for n in normal)
        faces[color].append((normal, (a, b, c)))

    for row in (rings[0], rings[-1]):
        for j in range(1, count - 1):
            tri(row[0], row[j], row[j + 1])
    for a, b in zip(rings, rings[1:]):
        for j in range(count):
            tri(a[j - 1], b[j - 1], b[j])
            tri(b[j], a[j], a[j - 1])


def plate(c, x, y, z, w, h, d, n=8, r=0, bevel=0.13):
    """Enamel oval with a chamfered rim, facing the player."""

    def ring(q, t):
        row = []
        for i in range(n):
            a = tau * i / n
            u, v = w * q * cos(a) / 2, h * q * sin(a) / 2
            row.append(
                (
                    x + u * cos(r) - v * sin(r),
                    y + v * cos(r) + u * sin(r),
                    z + t * d / 2,
                )
            )
        return row

    loft(c, [ring(1 - bevel, -1), ring(1, -0.55), ring(1, 0.55), ring(1 - bevel, 1)])


def seal(c, x, y, z, w, h, d, n=10):
    """Rounded faceted volume."""
    loft(
        c,
        [
            [
                (
                    x + q * w * 0.5 * cos(tau * i / n),
                    y + y0 * h * 0.5,
                    z + q * d * 0.5 * sin(tau * i / n),
                )
                for i in range(n)
            ]
            for y0, q in [
                (-1, 0.56),
                (-0.62, 0.88),
                (-0.12, 1),
                (0.58, 0.88),
                (1, 0.57),
            ]
        ],
    )


def bar(c, x, y, z, w, h, d, r=0):
    row = []
    for u, v in [(-w, -h), (w, -h), (w, h), (-w, h)]:
        row.append(
            (x + 0.5 * (u * cos(r) - v * sin(r)), y + 0.5 * (v * cos(r) + u * sin(r)))
        )
    loft(c, [[(a, b, z + t * d * 0.5) for a, b in row] for t in [-1, 1]])


def facet(c, points, z, depth):
    loft(c, [[(x, y, z + t * depth * 0.5) for x, y in points] for t in [-1, 1]])


def band(c, x, y, z, rx, rz, h, n=12):
    loft(
        c,
        [
            [
                (x + rx * cos(tau * i / n), y + t * h * 0.5, z + rz * sin(tau * i / n))
                for i in range(n)
            ]
            for t in [-1, 1]
        ],
    )


def rim(c, y, rx, rz, b, h, n=24):
    for i in range(n):
        loft(
            c,
            [
                [
                    (q * rx * cos(a), y + t * h * 0.5, q * rz * sin(a))
                    for a, q in [
                        (tau * i / n, 1),
                        (tau * (i + 1) / n, 1),
                        (tau * (i + 1) / n, b),
                        (tau * i / n, b),
                    ]
                ]
                for t in [-1, 1]
            ],
        )


def export(folder, name):
    """Stable vertex, normal and material ordering. UVs follow the dominant plane."""
    v, vt, vn = {}, {}, {}

    def item(table, coords):
        key = " ".join(f"{round(k, 6) or 0:.6f}" for k in coords)
        return table.setdefault(key, len(table) + 1)

    obj = []
    mtl = []
    for c, batch in sorted(faces.items()):
        obj.append(f"usemtl {c}")
        mtl.append(
            f"newmtl {c}\nKd "
            + " ".join(f"{x / 255:.6f}" for x in bytes.fromhex(palette[c]))
            + "\nillum 1"
        )
        for n, tri in batch:
            index = item(vn, n)
            major = max(range(3), key=lambda i: abs(n[i]))
            row = []
            for p in tri:
                uv = tuple(0.5 + 0.35 * p[i] for i in range(3) if i != major)
                row.append(f"{item(v, p)}/{item(vt, uv)}/{index}")
            obj.append("f " + " ".join(row))
    data = [f"mtllib {name}.mtl", f"o {name}"]
    for key, table in [("v", v), ("vt", vt), ("vn", vn)]:
        data.extend(f"{key} {k}" for k in table)
    (folder / (name + ".obj")).write_bytes(
        ("\n".join(data + obj) + "\n").encode("ascii")
    )
    (folder / (name + ".mtl")).write_bytes(("\n".join(mtl) + "\n").encode("ascii"))
    faces.clear()


def note(x, y, z, s):
    # Letter folded from ivory stock, brass piping and a split wax seal.
    for c, w, h, d, dz in [
        ("night", 0.93, 0.64, 0.13, 0),
        ("saffron", 0.88, 0.59, 0.14, -0.016),
        ("ivory", 0.8, 0.51, 0.09, -0.05),
    ]:
        bar(c, x, y, z + s * dz, w * s, h * s, d * s)
    facet(
        "brass",
        [
            (x - 0.39 * s, y + 0.245 * s),
            (x + 0.39 * s, y + 0.245 * s),
            (x, y - 0.129 * s),
        ],
        z - 0.108 * s,
        0.02 * s,
    )
    facet(
        "light",
        [
            (x - 0.38 * s, y + 0.245 * s),
            (x + 0.38 * s, y + 0.245 * s),
            (x, y - 0.07 * s),
        ],
        z - 0.129 * s,
        0.018 * s,
    )
    plate("russet", x, y - 0.06 * s, z - 0.15 * s, 0.22 * s, 0.22 * s, 0.06 * s)
    plate("coral", x, y - 0.04 * s, z - 0.18 * s, 0.17 * s, 0.17 * s, 0.03 * s)
    plate("light", x, y - 0.04 * s, z - 0.2 * s, 0.092 * s, 0.095 * s, 0.02 * s, 4)


def courier(species):
    # An amber owl, a plum hare and a jade fox. Their satchels double as flight baskets.
    owl = species == "oriole"
    hare = species == "thistle"
    main, mid, trim = (
        ("brown", "brass", "saffron")
        if owl
        else (("plum", "violet", "lilac") if hare else ("deep", "jade", "mint"))
    )
    seal(main, 0, -0.082, 0, 0.86, 0.75, 0.68)
    seal(mid, 0, -0.07, -0.03, 0.8, 0.68, 0.71)
    # Tail, travel case and straps, visible as visitors turn.
    seal(trim, 0, -0.21, 0.32, 0.47, 0.46, 0.59, 8)
    bar("night", 0, -0.025, 0.384, 0.59, 0.49, 0.26)
    bar(main, 0, -0.02, 0.412, 0.55, 0.44, 0.235)
    bar("brass", 0, 0.01, 0.541, 0.53, 0.1, 0.045)
    for s in [-1, 1]:
        bar("saffron", 0.17 * s, -0.025, 0.545, 0.054, 0.45, 0.05)
        seal("night", s * 0.176, -0.44, -0.08, 0.195, 0.183, 0.23, 8)
        seal("brass", s * 0.176, -0.437, -0.118, 0.165, 0.151, 0.21, 8)
        # Rolled flight chart with ivory end caps on the back.
        bar("brass", s * 0.18, 0.246, 0.432, 0.073, 0.175, 0.17)
        plate("ivory", s * 0.371, 0.226, 0.43, 0.084, 0.16, 0.19, 6)
    bar("ivory", 0, 0.239, 0.429, 0.68, 0.131, 0.13)
    for s in [-1, 1]:
        bar("brass", s * 0.183, 0.239, 0.429, 0.056, 0.171, 0.163)

    # Scarf and articulated wing hubs.
    band("night", 0, 0.026, 0, 0.445, 0.405, 0.155)
    band("coral" if not hare else "blue", 0, 0.043, 0, 0.453, 0.42, 0.108)
    for s in [-1, 1]:
        seal("saffron", s * 0.39, 0, 0, 0.21, 0.22, 0.21, 8)
        facet(
            "coral",
            [(0.25 * s, 0.09), (0.79 * s, -0.095), (0.6 * s, -0.23)],
            0.22,
            0.069,
        )
    note(0, -0.178, -0.421, 0.56)

    # Mask inset and brow tufts.
    seal(main, 0, 0.32, -0.028, 1.08, 0.64, 0.85, 12)
    seal(mid, 0, 0.371, -0.038, 1.055, 0.607, 0.852, 12)
    for s in [-1, 1]:
        if hare:
            plate("plum", 0.26 * s, 0.797, 0.03, 0.27, 0.79, 0.18, 8, -0.37 * s)
            plate("lilac", 0.26 * s, 0.797, -0.05, 0.184, 0.681, 0.115, 8, -0.37 * s)
            plate("peach", 0.26 * s, 0.807, -0.106, 0.094, 0.54, 0.045, 8, -0.37 * s)
        else:
            h = 0.76 if owl else 0.92
            facet(
                main,
                [(s * 0.101, 0.51), (s * 0.60, h), (s * 0.429, 0.279)],
                -0.021,
                0.35,
            )
            facet(
                trim,
                [(s * 0.181, 0.51), (s * 0.554, h - 0.064), (s * 0.406, 0.398)],
                -0.211,
                0.075,
            )
            facet(
                "peach" if not owl else "ivory",
                [(s * 0.252, 0.515), (s * 0.485, h - 0.119), (s * 0.39, 0.47)],
                -0.255,
                0.038,
            )
        plate("ivory", s * 0.199, 0.315, -0.333, 0.572, 0.449, 0.302, 10, 0.16 * s)
        plate(main, s * 0.214, 0.329, -0.46, 0.312, 0.347, 0.069, 10)
        if owl:
            plate("saffron", s * 0.214, 0.329, -0.5, 0.282, 0.31, 0.053, 10)
        plate(
            "coal", s * 0.214, 0.33, -0.525, 0.217 if owl else 0.189, 0.245, 0.062, 10
        )
        plate("eye", s * 0.214 - 0.04, 0.377, -0.561, 0.079, 0.094, 0.039, 8)
        plate(trim, s * 0.214 + 0.048, 0.278, -0.561, 0.049, 0.052, 0.026, 6)
        plate("peach", s * 0.349, 0.2, -0.48, 0.126, 0.056, 0.051, 8, 0.2 * s)
        plate(trim, s * 0.278, 0.543, -0.344, 0.482, 0.124, 0.138, 6, s * 0.306)
    plate("night", 0, 0.235, -0.512, 0.192, 0.174, 0.129, 4)
    plate("saffron" if owl else "coral", 0, 0.248, -0.551, 0.149, 0.132, 0.077, 4)
    plate("saffron", 0, 0.595, -0.375, 0.231, 0.219, 0.118, 4)
    plate("light", 0, 0.602, -0.432, 0.133, 0.138, 0.073, 4)
    if owl:
        # A navy postmaster cap.
        band("night", 0, 0.68, -0.125, 0.447, 0.435, 0.064)
        band("indigo", 0, 0.766, -0.097, 0.38, 0.32, 0.117)
        band("saffron", 0, 0.729, -0.097, 0.387, 0.326, 0.039)
        plate("light", 0, 0.768, -0.42, 0.154, 0.13, 0.06, 4)
    elif not hare:
        for s in [-1, 1]:
            facet(
                "mint",
                [(s * 0.317, 0.259), (s * 0.646, 0.312), (s * 0.491, 0.137)],
                -0.173,
                0.129,
            )


def wing(s):
    # Separate local pivot at the brass brooch. The far tips lead each downstroke.
    for i in reversed(range(3)):
        w = 0.39 + 0.13 * i
        y = 0.12 * i - 0.19
        # Feather plates use two convex lozenges for the pale blade and satin lining.
        a = [
            (0.008, y * 0.33),
            (0.16, y - 0.117),
            (w, y + 0.006),
            (w + 0.082, y + 0.252),
        ]
        for k, c, z in [
            (1, "night", 0.05 * i),
            (0.89, "saffron", 0.05 * i - 0.046),
            (0.77, "ivory", 0.05 * i - 0.081),
        ]:
            cx = sum(x for x, v in a) / len(a)
            cy = sum(v for x, v in a) / len(a)
            facet(
                c,
                [(s * (cx + k * (x - cx)), cy + k * (v - cy)) for x, v in a],
                z,
                0.052,
            )
    plate("brass", s * 0.064, 0, -0.037, 0.226, 0.226, 0.22)
    plate("light", s * 0.064, 0, -0.153, 0.148, 0.148, 0.075, 4)


def waylight():
    # A miniature awning lantern. The stem and collar remain visible from a high chase camera.
    band("night", 0, -0.177, 0, 0.151, 0.151, 0.074, 8)
    band("brass", 0, -0.132, 0, 0.19, 0.19, 0.041, 8)
    seal("light", 0, 0.015, 0, 0.412, 0.337, 0.412, 8)
    for i in range(4):
        x, z = 0.168 * cos(tau * i / 4), 0.168 * sin(tau * i / 4)
        bar("brass", x, 0.005, z, 0.033, 0.294, 0.033)
    band("saffron", 0, 0.168, 0, 0.206, 0.206, 0.037, 8)
    band("night", 0, 0.212, 0, 0.23, 0.23, 0.062, 8)
    band("brass", 0, 0.262, 0, 0.132, 0.132, 0.071, 8)
    seal("light", 0, 0.334, 0, 0.116, 0.139, 0.116, 8)
    seal("saffron", 0, -0.284, 0, 0.087, 0.144, 0.087, 6)


def sigil():
    # Narrow faction halo. Keep the inset open so the original paving remains visible.
    rim("night", 0.023, 1.07, 1.07, 0.898, 0.031, 32)
    rim("eye", 0.045, 1.035, 1.035, 0.956, 0.02, 32)
    for i in range(4):
        x, z = 1.02 * cos(tau * i / 4), 1.02 * sin(tau * i / 4)
        band("night", x, 0.057, z, 0.178, 0.178, 0.035, 4)
        band("eye", x, 0.087, z, 0.118, 0.118, 0.035, 4)


def shadow():
    band("night", 0, 0.018, 0, 0.493, 0.357, 0.019, 16)
    rim("brass", 0.035, 0.464, 0.334, 0.91, 0.014, 16)
    band("plum", 0, 0.034, 0, 0.34, 0.233, 0.012, 12)


def generate(destination):
    folder = destination / "Models" / "Lumenreach" / "Post"
    folder.mkdir(parents=True, exist_ok=True)
    for visitor in ("oriole", "thistle", "fen"):
        courier(visitor)
        export(folder, visitor)
    for s in [-1, 1]:
        wing(s)
        export(folder, "left" if s < 0 else "right")
    waylight()
    export(folder, "waylight")
    sigil()
    export(folder, "sigil")
    shadow()
    export(folder, "stamp")
    note(0, 0, 0, 1)
    export(folder, "letter")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", type=Path, required=True)
    generate(parser.parse_args().out)
