"""Paint the horizon in shallow, overlapping ridges and dot the meadow with asters."""

from math import pi, tau, cos, sin, atan2
import random as rng

import canvas, highstreet
from canvas import layer, make, loft, co, export

rng.seed(8418)
canvas.collection = highstreet.main
# No solid scenic prop inside the navigable square. The camera can trail 9 m to the south.
for k, colour in enumerate(("darkleaf", "peak", "distant")):
    for i in range(22):
        angle = (i + rng.uniform(0.13, 0.86)) * tau / 22
        r = 51 + 21 * k + rng.uniform(-2, 7)
        x, z = r * sin(angle), r * cos(angle)
        h = rng.uniform(9, 16) * (1 + k * 0.612)
        if z > 0 and abs(x) < 56:
            h *= 0.21 + 0.431 * min(1, abs(x - 7) / 46)
        else:
            h *= 0.672
        w = rng.uniform(11, 15) * (1 + k * 0.67)
        # Keep even the widest, diagonal foothills outside the walking square and full boom.
        clearance = min(
            (25 + 1.29 * w) / max(0.001, abs(sin(angle))),
            ((34 if z < 0 else 25) + w) / max(0.001, abs(cos(angle))),
        )
        x, z = max(r, clearance) * sin(angle), max(r, clearance) * cos(angle)
        loft(
            "Uplands",
            [
                (x, -4, z, w * 1.29, w),
                (x - 1, h * 0.33, z, w, w * 0.74),
                (x + 1, h * 0.858, z, w * 0.42, w * 0.32),
                (x - 1, h, z, 0.143, 0.14),
            ],
            colour,
            8,
        )
        if k == 2 and i % 2:
            loft(
                "Snow",
                [(x + 1, h * 0.858, z, w * 0.422, w * 0.323), (x - 1, h + 0.04, z, 0.148, 0.145)],
                "cloud",
                8,
            )
for j in range(128):
    a = tau * (j + rng.random()) / 128
    radius = (27.25 + rng.random() * 6) / max(abs(sin(a)), abs(cos(a)))
    x, z = radius * sin(a), radius * cos(a)
    if z < -22:
        z -= 9
    h = rng.uniform(3.484, 7.824)
    if z > 0 and abs(x) < 11:
        h *= 0.646
    w = rng.uniform(1.15, 2.84)
    colour = rng.choice(["fern", "tarn", "moss", "darkleaf", "pine"])
    loft(
        "Grove",
        [
            (x, -1.35, z, w, w),
            (x, h * 0.25, z, w * 0.79, w * 0.79),
            (x, h * 0.42, z, w, w),
            (x - 0.17, h, z, 0.067, 0.036),
        ],
        colour,
        7,
    )
# Ground cover is batched by hue so the visual layers do not add thousands of objects.
foliage = {}


def leaf(shade, pts):
    v, f = foliage.setdefault(shade, ([], []))
    f.append(tuple(range(len(v), len(v) + len(pts))))
    v.extend(co(*p) for p in pts)


for x, z in [
    (-5.29, 1.09),
    (-5.22, -1.77),
    (-5.14, 3.74),
    (-3.7, -3.07),
    (4.94, -1.49),
    (5.72, 1.226),
    (2.336, -3.48),
    (6.021, 4.7),
    (-3.194, 5.172),
    (-8.3, 1.702),
    (8.1, 2.126),
    (-5.25, 6.73),
    (-7.22, -2.779),
    (-2.49, -7.104),
    (3.79, -4.93),
] + [(rng.uniform(-19, 19), rng.choice([-1, 1]) * rng.uniform(12, 21)) for i in range(107)]:
    petal = rng.choice(["cream", "cream", "sun", "gold", "poppy", "iris"])
    for i in range(12):
        u, v = x + rng.uniform(-0.51, 0.51), z + rng.uniform(-0.36, 0.36)
        h = rng.uniform(0.09, 0.284)
        for j in range(4):
            a = rng.random() * tau
            w = h * 0.215
            dx, dz = cos(a) * w, sin(a) * w
            leaf(
                rng.choice(["fern", "lime", "moss", "grass"]),
                [
                    (u - dx, 0.004, v - dz),
                    (u + dx, 0.004, v + dz),
                    (u + dz * 2, h * rng.uniform(0.5, 1.13), v - dx * 2),
                ],
            )
        if i % 4 == 0:
            for j in range(5):
                a = tau * j / 5
                dx, dz = cos(a) * 0.053, sin(a) * 0.053
                leaf(
                    petal,
                    [
                        (u, h * 0.68, v),
                        (u + dx + dz * 0.58, h * 0.73, v + dz - dx * 0.58),
                        (u + dx * 0.86, h * 0.91, v + dz * 0.86),
                        (u + dx - dz * 0.58, h * 0.73, v + dz + dx * 0.58),
                    ],
                )
for key, (v, f) in foliage.items():
    make("Wildflowers", v, f, key)
export("inn", origin=(-1.4, 0, 10))
layer("Cider sky and meadow")


def mapped(label, points, faces, coords):
    mesh = make(label, [co(*p) for p in points], faces, "cream").data
    uv = mesh.uv_layers.new(name="Paint")
    for i, loop in enumerate(mesh.loops):
        uv.data[i].uv = coords[loop.vertex_index]


mapped(
    "Green",
    [(-34, 0, -34), (-34, 0, 34), (34, 0, 34), (34, 0, -34)],
    [(0, 1, 2, 3)],
    [(0, 0.2), (0, 1), (1, 1), (1, 0.2)],
)
vertices = []
uv = []
faces = []
for i in range(129):
    u = i / 128
    a = (u - 0.5) * tau
    for y, v in ((-16, 0.001), (92, 0.199)):
        vertices.append((126 * sin(a), y, 126 * cos(a)))
        uv.append((u, v))
    if i < 128:
        faces.append((2 * i, 2 * i + 1, 2 * i + 3, 2 * i + 2))
mapped("Sky", vertices, faces, uv)
export("valley", uv=True)
