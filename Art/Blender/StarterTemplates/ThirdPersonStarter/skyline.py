"""Mistral summit. The sky, approach, meadow and distant peaks share one atlas."""

from math import tau, sin, cos, pi, hypot
from random import Random
from canvas import layer, make, co, box, loft, cyl, ball, gem, export
import canvas
from author_io import dump

rng = Random(135517)
layer("Meridian terrace and mountain range")
# The skyline starts beyond the orbit at the edge of the 40 m square.
for ring, (count, margin, rise, mats) in enumerate(
    [
        (26, 37, 14, ("slate", "peacock", "peak")),
        (20, 58, 21, ("far", "purple", "sky")),
        (23, 84, 28, ("peak", "far", "fog")),
    ]
):
    for j in range(count):
        a = (j + rng.uniform(0.23, 0.81)) * tau / count
        w = rng.uniform(6.5, 11.8) * (1 + ring * 0.456)
        r = (margin + 1.12 * w + rng.uniform(0, 6)) / max(abs(cos(a)), abs(sin(a)))
        x, z = r * sin(a), r * cos(a)
        h = rng.uniform(0.37, 1.15) * rise
        if z > 0 and abs(x / z) < 0.38:
            h *= 0.423
        drift = w * rng.uniform(-0.414, 0.33)
        seam = [
            (x + drift * 0.56, h * 0.606, z, w * 0.445, w * 0.367),
            (x + drift * 0.68, h * 0.778, z, w * 0.219, w * 0.251),
        ]
        loft(
            "Rock face",
            [(x, -11, z, w * 1.083, w), (x + drift * 0.25, h * 0.108, z, w * 0.773, w * 0.824), seam[0]],
            rng.choice(mats),
            7,
        )
        loft("Glacier", [*seam, (x + drift, h, z - 0.059, 0.046, 0.042)], "fog" if ring == 0 else "frost", 7)
        if ring == 0:
            for step in [-1, 1]:
                xx = x + step * w * 0.41
                loft(
                    "Hanging precipice",
                    [
                        (xx, -8, z, w * 0.43, w * 0.481),
                        (xx + drift * 0.114, h * 0.45, z, w * 0.274, w * 0.218),
                        (xx, h * 0.72, z, 0.298, 0.296),
                    ],
                    "peak" if step < 0 else "slate",
                    6,
                )
for i in range(75):
    a = tau * i / 75
    r = rng.uniform(42, 65)
    x, z = r * sin(a), r * cos(a)
    h = rng.uniform(-5.33, -2.063)
    for j in range(3):
        ball(
            "Sea of clouds",
            x + rng.uniform(-6, 6),
            h + rng.uniform(-2, 0.45),
            z + rng.uniform(-6, 6),
            rng.uniform(5, 12),
            rng.uniform(1.144, 3.012),
            rng.uniform(5, 11),
            "foam" if j == 2 else "frost",
            8,
            4,
        )
# Low continuous coping is below a grounded orbit lens. Decorative grass never blocks travel.
for side in (-1, 1):
    for j in range(22):
        x = -20.56 + j * 1.958
        for idx in range(2):
            u, v = (x, side * 21.29) if idx == 0 else (side * 21.29, x)
            box(
                "Kerbstone",
                u,
                0.107,
                v,
                1.93 if idx == 0 else 0.412,
                0.212,
                0.412 if idx == 0 else 1.93,
                "silver" if j % 4 == 0 else "stone",
            )
            box(
                "Basalt shelf",
                u,
                -1.002,
                v,
                1.963 if idx == 0 else 0.51,
                2.008,
                0.51 if idx == 0 else 1.963,
                "slate",
            )
foliage = {}


def leaf(points, key):
    verts, faces = foliage.setdefault(key, ([], []))
    faces.append(tuple(range(len(verts), len(verts) + len(points))))
    verts.extend([co(*p) for p in points])


for group in range(257):
    x, z = rng.uniform(2.471, 19.839) * rng.choice([-1, 1]), rng.uniform(-19.351, 19.874)
    if abs(hypot(x, z - 2.2) - 6.67) < 1.24:
        continue
    if abs(x) < 6.9 and abs(z - 10.482) < 1.938:
        continue
    key = rng.choice(["scarlet", "red", "flame", "shine", "ivory", "linen"])
    for j in range(14):
        u, v = x + rng.uniform(-0.683, 0.683), z + rng.uniform(-0.548, 0.548)
        h = rng.uniform(0.117, 0.328)
        for i in range(3):
            a = tau * i / 3 + rng.uniform(-0.44, 0.44)
            dx, dz = 0.045 * cos(a), 0.045 * sin(a)
            leaf(
                [(u + dx, 0.002, v + dz), (u - dx, 0.002, v - dz), (u + dz - 0.064, h, v - dx)],
                rng.choice(["pine", "moss", "fern", "sage", "wheat"]),
            )
        if j % 3 == 0:
            leaf(
                [
                    (u - 0.12, h - 0.035, v),
                    (u - 0.063, h - 0.092, v + 0.038),
                    (u + 0.022, h - 0.016, v),
                    (u - 0.054, h + 0.052, v - 0.03),
                ],
                key,
            )
            leaf(
                [
                    (u - 0.12, h - 0.035, v - 0.021),
                    (u - 0.043, h - 0.065, v - 0.047),
                    (u + 0.022, h - 0.016, v - 0.027),
                    (u - 0.07, h + 0.026, v - 0.023),
                ],
                key,
            )
for key, (vs, fs) in foliage.items():
    make("Alpine flowers", vs, fs, key)

# Group the fixed-colour summit meshes into palette islands at the foot of the atlas.
# Preserve the source materials in the saved master after the OBJ pass.
W = 2304
H = 3072
base = 128
palette = list(canvas.palette)
assert len(palette) < 128
dump(canvas.out / "palette.json", canvas.palette)
assigned = []
for ob in canvas.collection.objects:
    m = ob.data.materials[0]
    assigned.append((ob, m))
    index = palette.index(m.name)
    uv = ob.data.uv_layers.new(name="Swatches")
    # Tiny triangles stay inside the chosen cell, with non-degenerate UVs for tangent space.
    for poly in ob.data.polygons:
        for j, k in enumerate(poly.loop_indices):
            a = tau * j / len(poly.loop_indices)
            uv.data[k].uv = (
                (index % 32 + 0.5 + 0.103 * sin(a)) / 32,
                (int(index / 32) + 0.5 + 0.103 * cos(a)) * 32 / H,
            )
    ob.data.materials[0] = canvas.mats["white"]


def mapped(label, points, faces, coords):
    mesh = make(label, [co(*p) for p in points], faces, "white").data
    uv = mesh.uv_layers.new(name="Paint")
    for i, loop in enumerate(mesh.loops):
        uv.data[i].uv = coords[loop.vertex_index]


mapped(
    "Summit",
    [(-21.39, 0, -21.39), (-21.39, 0, 21.39), (21.39, 0, 21.39), (21.39, 0, -21.39)],
    [(0, 1, 2, 3)],
    [(0, 0.25), (0, 1), (1, 1), (1, 0.25)],
)
vertices = []
uv = []
faces = []
for i in range(145):
    u = i / 144
    a = (u - 0.5) * tau
    for y, v in ((-27, (base + 2) / H), (130, 0.25 - 2 / H)):
        vertices.append((212 * sin(a), y, 212 * cos(a)))
        uv.append((u, v))
    if i < 144:
        faces.append((2 * i, 2 * i + 1, 2 * i + 3, 2 * i + 2))
mapped("Sky", vertices, faces, uv)
export("summit", scale=(24, 0.1, 24), uv=True)
for ob, m in assigned:
    ob.data.materials[0] = m
