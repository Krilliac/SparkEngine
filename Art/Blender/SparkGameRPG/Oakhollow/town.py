"""Village of bells. The orchard wraps a copper roost and a hillside abbey."""

from workshop import (
    layer,
    export,
    branch,
    loft,
    beam,
    box,
    cyl,
    gem,
    ring,
    diamond,
    panel,
    lantern,
    ball,
    stone,
    pine,
)
from random import Random
from math import sin, cos, tau


def leaves(x, y, z, size, rng, palette=("maple", "cider", "apricot", "lemon")):
    shift = rng.random() * 6
    for i in range(7):
        angle = shift + tau * i / 6
        r = 0.64 if i < 6 else 0
        u = x + sin(angle) * size * r
        v = z + cos(angle) * size * r
        w = size * rng.uniform(0.46, 0.76)
        h = size * (rng.uniform(-0.09, 0.08) if r else 0.24)
        tone = 1 + int(i % 3 == 1) if r else 3
        loft(
            "Autumn leaves",
            [
                (u, y + h - 0.49 * w, v, w * 0.28, w * 0.3),
                (u - 0.09 * w, y + h - 0.14 * w, v, w * 0.93, w * 0.78),
                (u + 0.08 * w, y + h + 0.21 * w, v, w, w * 0.94),
                (u - 0.14 * w, y + h + 0.52 * w, v, w * 0.64, w * 0.67),
                (u, y + h + 0.64 * w, v, w * 0.15, w * 0.18),
            ],
            palette[tone],
            7,
        )
        if i % 2 == 0:
            ball("Leaf shadow", u, y + h - 0.24 * w, v, w * 0.81, w * 0.36, w * 0.76, palette[tone - 1], 7, 3)


def roost(x, y, z, w, h, roof="teal", wall="chalk", flag=True):
    # Conical towers share copper flashing with the clock face.
    cyl("Lantern tower", x, y + h * 0.49, z, w, h * 0.98, wall, 12)
    for i in range(12):
        a = tau * i / 12
        sx = sin(a)
        sz = cos(a)
        box(
            "Walnut post",
            x + sx * w * 0.97,
            y + h * 0.5,
            z + sz * w * 0.97,
            0.095 * w,
            0.99 * h,
            0.1 * w,
            "bark",
            rot=360 * i / 12,
        )
        if i % 2 == 0:
            u = x + sx * w
            v = z + sz * w
            box("Narrow window", u, y + 0.63 * h, v, 0.27 * w, 0.46 * h, 0.27 * w, "walnut", rot=360 * i / 12)
            box(
                "Golden glass",
                u + sx * w * 0.062,
                y + 0.64 * h,
                v + sz * w * 0.062,
                0.13 * w,
                0.32 * h,
                0.18 * w,
                "honey",
                rot=360 * i / 12,
            )
    for t, r, c in [(0.05, 1.15, "bark"), (0.25, 1.04, "grain"), (0.97, 1.13, "bark")]:
        cyl("Wall plate", x, y + h * t, z, w * r, 0.09 * h, c, 12)
    cy = y + h
    for i in range(3):
        r = (1.44 - 0.38 * i) * w
        ty = cy + i * 0.57 * w
        cyl("Metal eave", x, ty, z, r, 0.108 * w, "brass", 12)
        loft(
            "Slate tiles",
            [
                (x, ty + 0.03 * w, z, r * 1.034, r * 1.034),
                (x, ty + 0.14 * w, z, r * 0.86, r * 0.86),
                (
                    x,
                    ty + (0.8 if i < 2 else 1.34) * w,
                    z,
                    r * (0.41 if i < 2 else 0.053),
                    r * (0.41 if i < 2 else 0.053),
                ),
            ],
            roof,
            12,
        )
    cy += 2.45 * w
    gem("Roof finial", x, cy, z, 0.17 * w, 0.53 * w, "gold")
    if flag:
        cyl("Pennant", x, cy + 0.59 * w, z, 0.032 * w, 1.12 * w, "brass", 7)
        panel(
            "Gathering ribbon",
            [
                (x, cy + w),
                (x + w * 0.78, cy + w * 1.12),
                (x + w * 1.74, cy + w * 0.84),
                (x + w * 1.31, cy + w * 0.73),
                (x + w * 1.75, cy + w * 0.44),
                (x + w * 0.77, cy + w * 0.66),
                (x, cy + w * 0.51),
            ],
            z,
            0.04,
            "crimson",
        )
        diamond("Thread", x + 0.48 * w, cy + 0.81 * w, z - 0.024, 0.26 * w, 0.32 * w, 0.04, "lemon")


def treehouse():
    layer("Acorn sanctuary")
    rng = Random(311)
    x, z = 23.1, 14.35
    loft(
        "Earth beneath the oak",
        [(x, -0.31, z, 6.45, 4.1), (x, 0.89, z, 5.55, 3.31), (x, 1.26, z, 3.18, 2.41)],
        "moss",
        13,
    )
    for i in range(12):
        a = tau * i / 12
        s = sin(a)
        c = cos(a)
        branch(
            "Great fluted roots",
            [
                (x + s * 6.38, -0.05, z + c * 4.19, 0.16),
                (x + s * 3.9, 1.15, z + c * 2.63, 0.58),
                (x + s * 1.72, 2.67, z + c * 1.77, 0.83),
                (x + s * 0.48, 6.86, z + c * 0.71, 0.68),
            ],
            "bark" if i % 3 else "walnut",
        )
    loft(
        "Old sentinel oak",
        [
            (x, 0, z, 3.08, 2.63),
            (x - 0.7, 4, z, 2.01, 2.1),
            (x + 0.34, 8, z, 1.91, 1.78),
            (x + 0.48, 11, z, 1.68, 1.48),
            (x - 0.14, 15, z, 0.94, 0.84),
            (x - 0.45, 17, z, 0.38, 0.41),
        ],
        "bark",
        13,
    )
    for i, (dx, h, dz, r) in enumerate(
        [
            (-9, 12, -0.3, 3.58),
            (-7.3, 15.2, 3.1, 3.71),
            (-3.65, 17.6, 1.67, 4.05),
            (0.8, 19, 2.7, 4.34),
            (5.0, 17.7, -2.6, 4.38),
            (9, 14.9, -0.46, 3.83),
            (10.2, 11.3, -1.81, 3.15),
            (5.4, 11.6, 4.79, 3.66),
            (-0.67, 14.56, 5.81, 3.97),
        ]
    ):
        q = (x + dx, h, z + dz)
        branch(
            "Crooked branch",
            [
                (x, max(3.51, h - 9.16), z, 1.25),
                (x + 0.19 * dx, h - 5.94, z + 0.26 * dz, 0.82),
                (x + 0.47 * dx, h - 3.46, z + 0.52 * dz, 0.61),
                (x + 0.86 * dx, h - 2.53, z + 0.84 * dz, 0.42),
                (*q, 0.18),
            ],
            "bark" if i % 2 else "grain",
        )
        leaves(*q, r, rng)
        for s in (-1, 1):
            branch(
                "Fork",
                [
                    (x + 0.86 * dx, h - 2.53, z + 0.84 * dz, 0.31),
                    (x + dx + s * r * 0.43, h - 1.86, z + dz, 0.21),
                    (x + dx + s * r * 0.74, h, z + dz + 0.11, 0.055),
                ],
                "walnut",
            )
        if i in (0, 1, 3, 5, 6):
            for j in range(3):
                u = q[0] - 1.46 + j * 1.46
                v = q[2] - 1.37
                a = q[1] - rng.uniform(3.27, 6.58)
                beam("Wax cord", (u, a, v), (u, q[1], v), 0.042, "bark")
                lantern(u, a, v, rng.uniform(0.22, 0.39))
    for i in range(100):
        u = rng.uniform(11.7, 34.4)
        v = rng.uniform(10, 18.5)
        y = rng.uniform(4.78, 14.7)
        diamond(
            "Windfall",
            u,
            y,
            v,
            rng.uniform(0.061, 0.18),
            rng.uniform(0.12, 0.34),
            0.037,
            rng.choice(["cider", "lemon", "gold"]),
        )
    a, b = x - 0.32, z - 2.39
    cyl("Circular porch", a, 7.38, b, 3.19, 0.48, "bark", 18)
    cyl("Balcony trim", a, 7.64, b, 3.25, 0.14, "gold", 18)
    for i in range(18):
        angle = tau * i / 18
        c = cos(angle)
        s = sin(angle)
        beam(
            "Cantilever",
            (a + s * 3.07, 7.25, b + c * 3.07),
            (x + s * 1.21, 4.86, z + c * 1.32),
            0.24,
            "grain",
        )
        cyl("Railing", a + s * 3.08, 8.13, b + c * 3.08, 0.081, 0.86, "bark", 7)
    ring("Oak handrail", a, 8.53, b, 3.08, 0.11, "grain", n=18)
    roost(a, 7.68, b, 2.02, 3.86, "teal")
    roost(a + 2.53, 7.62, b + 0.86, 0.82, 2.72, "roof", "edge", False)
    for i in range(36):
        q = tau * i / 36
        cyl("Step", x + 3.13 * sin(q), 0.61 + i * 0.188, z + 2.77 * cos(q), 0.81, 0.238, "oak", 8)
    export("acorn_roost")


def chapel():
    layer("The high autumn abbey")
    # Hill rises behind the existing gatehouse. Do not bury the portal.
    x, z = 1.6, 35
    for i in range(3):
        r = 15.36 - 2.45 * i
        y = i * 2.02
        loft(
            "Hillside",
            [(x, y - 0.41, z, r * 1.08, r * 0.73), (x - 0.65, y + 1.61, z, r, r * 0.71)],
            ["cairn", "blue", "stone"][i],
            15,
        )
        loft(
            "Terrace", [(x - 0.58, y + 1.6, z, r, 0.72 * r), (x - 0.58, y + 1.98, z, r, 0.72 * r)], "sage", 18
        )
    for dx, dz, w, h in [
        (-6.4, -1.3, 1.67, 8.2),
        (-2.81, 2.61, 1.81, 10.41),
        (1, 2.45, 2.25, 12.81),
        (5.37, 1.04, 1.73, 9.61),
        (8.22, -1.83, 1.19, 7.04),
        (-1.55, -2.3, 1.47, 6.52),
    ]:
        roost(x + dx, 5.83, z + dz, w, h, "slate", "edge")
    for u in (-4.66, 2.74):
        box("Scriptorium", x + u, 8.63, z, 6.28, 5.61, 4.37, "edge", 0.09)
        panel("Steep gables", [(x + u - 3.24, 11.41), (x + u, 14.24), (x + u + 3.24, 11.41)], z, 4.53, "teal")
        for i in range(5):
            box("Lancet", x + u + i * 1.14 - 2.28, 8.87, z - 2.23, 0.55, 2.41, 0.21, "bark")
    for s in (-1, 1):
        for i in range(6):
            u = 6.8 + s * (10.54 + 3.26 * i)
            v = 21 + s * 0.85 + i * 0.92
            wall = 5.5 + 1.32 * sin(i)
            box("Rampart", u, wall * 0.5, v, 3.54, wall, 2.35, "cairn", 0.07, rot=-16 * s)
            box("Coping", u, wall, v, 3.63, 0.3, 2.57, "stone", rot=-16 * s)
            for j in (-1, 0, 1):
                box(
                    "Merlon",
                    u + j * 1.07,
                    wall + 0.5,
                    v + s * j * 0.32,
                    0.65,
                    0.95,
                    2.09,
                    "cairn",
                    rot=-16 * s,
                )
    export("abbey")


def lanes():
    layer("Amber lantern lane")
    rng = Random(576)
    for x, z, h in [
        (-12, 8, 7),
        (-10.1, 14.6, 8.9),
        (14.1, 16, 6.5),
        (19, -1.1, 6.44),
        (-7.6, -5.1, 5.38),
        (10.6, -4.31, 4.61),
        (-19, 1, 8),
        (27, 4, 6.63),
    ]:
        branch(
            "Sycamore",
            [(x, 0, z, 0.49), (x - 0.28, h * 0.45, z, 0.32), (x + 0.32, h * 0.69, z, 0.25), (x, h, z, 0.11)],
            "bark",
        )
        leaves(x, h, z, h * 0.37, rng, ("oak", "maple", "cider", "apricot"))
        for s in (-1, 1):
            branch(
                "Crook",
                [
                    (x - 0.18, h * 0.33, z, 0.26),
                    (x + 0.19 * s * h, h * 0.62, z, 0.14),
                    (x + 0.29 * s * h, h * 0.78, z, 0.096),
                ],
                "bark",
            )
            leaves(x + 0.28 * s * h, h * 0.76, z, h * 0.2, rng)
    for x, z in [
        (-4.48, -4.29),
        (6.33, -4.32),
        (9.6, 1.2),
        (12.2, 3.52),
        (10.2, 10.9),
        (-3.8, 1.8),
        (-1.78, 11.08),
    ]:
        cyl("Lamp foot", x, 0.28, z, 0.29, 0.56, "cairn", 8)
        cyl("Fluted post", x, 1.59, z, 0.092, 2.86, "walnut", 8)
        box("Crossbar", x, 2.84, z, 1.43, 0.109, 0.13, "bark", 0.018)
        for s in (-1, 1):
            lantern(x + s * 0.55, 2.48, z, 0.27)
        gem("Head", x, 3.14, z, 0.14, 0.48, "gold")
    # Braided strings leave a clear view into the altar arch.
    for x, y, z, u, v, w in [
        (8, 4.32, 7.02, 17.22, 6.09, 7.06),
        (10.2, 2.8, 10.9, 19.84, 8.33, 12.1),
        (-5.02, 4.75, 6.31, -1.2, 4.75, 7.34),
    ]:
        prev = (x, y, z)
        for i in range(1, 13):
            t = i / 12
            p = (x + t * (u - x), y + t * (v - y) - 0.95 * sin(t * tau / 2), z + t * (w - z))
            beam("Bunting cord", prev, p, 0.036, "walnut")
            if i % 3 == 0 and i < 12:
                lantern(p[0], p[1] - 0.234, p[2], 0.229)
            else:
                panel(
                    "Bunting",
                    [(prev[0], prev[1]), (p[0], p[1]), ((p[0] + prev[0]) / 2, p[1] - 0.56)],
                    (p[2] + prev[2]) / 2,
                    0.057,
                    ["rose", "teal", "lemon"][i % 3],
                )
            prev = p
    for i in range(56):
        a = rng.uniform(-0.85, 1.89)
        x, z = 1.55 + sin(a) * rng.uniform(6.22, 10.37), 1.19 - cos(a) * rng.uniform(6.16, 10.78)
        if -0.86 < x < 3.44 or (8.5 < x < 10.5 and z > -0.47):
            continue
        r = rng.uniform(0.32, 1.08)
        stone(x, 0, z, r, rng.choice(["sage", "moss", "lichen", "olive", "yew"]))
        for j in range(3):
            u = x + r * rng.uniform(-1, 1)
            v = z + r * rng.uniform(-1, 1)
            tone = rng.choice(["rose", "apricot", "lemon", "pansy"])
            beam("Reed", (u, 0.05, v), (u + 0.068, r * 1.16, v), 0.039, "olive")
            ball("Foxglove", u + 0.068, 1.16 * r, v, 0.092, 0.145, 0.092, tone, 5, 3)
    # Low split rails frame the southern road without crossing the village sight line.
    for s in (-1, 1):
        for i in range(7):
            u = 1.21 + s * (3.54 + 1.61 * i)
            v = -8.96 + 0.55 * i
            cyl("Fence stake", u, 0.634, v, 0.144, 1.26, "bark", 7)
            gem("Post cap", u, 1.312, v, 0.168, 0.228, "grain")
            if i:
                for h in (0.42, 0.94):
                    beam("Split oak", (u, h, v), (u - 1.61 * s, h, v - 0.55), 0.137, "grain")
        for i in range(23):
            u = 1.55 + s * rng.uniform(5, 15)
            v = rng.uniform(-10.7, -6.31)
            r = rng.uniform(0.23, 0.81)
            ball(
                "Dogwood",
                u,
                r * 0.52,
                v,
                r,
                r * 0.76,
                r * 0.91,
                rng.choice(["moss", "olive", "sage", "lichen", "yew"]),
                7,
                4,
            )
            for j in (-1, 1):
                ball(
                    "Berries",
                    u + r * 0.3 * j,
                    r * 1.17,
                    v + r * 0.23,
                    0.105,
                    0.113,
                    0.137,
                    rng.choice(["crimson", "blush", "apricot"]),
                    6,
                    3,
                )
    for s in (-1, 1):
        for i in range(16):
            pine(
                rng.uniform(17.78, 39) * s,
                rng.uniform(-5, 1),
                rng.uniform(3.13, 7.88),
                rng.choice(["moss", "pine", "yew"]),
            )

    export("lanes")
