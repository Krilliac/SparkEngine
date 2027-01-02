"""The Emerald Meadows trailhead. Keep the road and the tent entrance clear."""

from math import cos, sin, tau
from random import Random
from workshop import layer, export, make, co, loft, cyl, branch, box, beam, ball, gem, diamond, pine


def tuft(rng, x, z, h, colour):
    # A tiny fan of folded leaves. Closed wedges read from either direction.
    vs = []
    fs = []
    for j in range(4):
        a = j * tau / 4 + rng.uniform(-0.28, 0.28)
        q = h * rng.uniform(0.49, 1.19)
        r = q * 0.176
        dx = cos(a)
        dz = sin(a)
        bx = x + 0.1 * q * dx
        bz = z + 0.1 * q * dz
        i = len(vs)
        vs.extend(
            (
                co(bx + dz * r, -0.018, bz - dx * r),
                co(bx - dz * r, -0.018, bz + dx * r),
                co(bx + 0.22 * q * dx, -0.018 + 0.069 * q, bz + 0.22 * q * dz),
                co(bx + 0.62 * q * dx, q, bz + 0.62 * q * dz),
            )
        )
        fs.extend([(i, i + 1, i + 2), (i + 1, i, i + 3), (i, i + 2, i + 3), (i + 2, i + 1, i + 3)])
    make("Meadow blades", vs, [tuple(reversed(face)) for face in fs], colour)


def river():
    layer("Kingfisher banks")
    rng = Random(71131)
    for s in (-1, 1):
        for i in range(81):
            x = rng.uniform(-45, 45)
            if abs(x) < 3.0:
                continue
            z = 14 + s * rng.uniform(3.14, 3.8)
            w = rng.uniform(0.26, 1.38)
            loft(
                "Bank stone",
                [
                    (x, -0.071, z, w, 0.53 * w),
                    (x + 0.09 * w, 0.088 * w, z, w, 0.52 * w),
                    (x, 0.329 * w, z, 0.681 * w, 0.37 * w),
                ],
                rng.choice(("moraine", "stone", "shale", "cairn")),
                6,
            )
            if i % 3:
                tuft(
                    rng,
                    x,
                    z + s * 0.43 * w,
                    rng.uniform(0.37, 0.91),
                    rng.choice(("straw", "rush", "fern", "mint")),
                )
            if i % 7 == 0:
                for j in range(3):
                    xx = x + rng.uniform(-0.43, 0.43)
                    y = rng.uniform(0.54, 1.04)
                    zz = z - 0.21 * s
                    cyl("Reed", xx, y * 0.5, zz, 0.026, y, "rush", 5)
                    cyl("Bullrush", xx, y, zz, 0.071, 0.24, "cedar", 6)
        for j in range(78):
            x = s * rng.uniform(2.52, 50)
            z = rng.uniform(10.69, 17.31)
            r = rng.uniform(0.25, 2.89)
            # Top face toward +Y. Shallow ripples never obscure the bridge.
            points = [(x - r, z), (x + r * 0.4, z + 0.11), (x + r, z), (x - r * 0.17, z - 0.048)]
            make(
                "Slipstream",
                [co(xx, 0.035 + (j % 5) * 0.002, zz) for xx, zz in points],
                [(0, 1, 2, 3)],
                rng.choice(("pool", "pool", "sky", "iceblue", "lake")),
            )
    export("riverbank")


def meadow():
    layer("Prairie grasses")
    a = 64
    vertices = [co(x, -0.007, z + 16) for z in (-a, a) for x in (-a, a)]
    obj = make("Camp basin", vertices, [(0, 2, 3, 1)], "camp")
    uv = obj.data.uv_layers.new(name="Camp survey")
    for li, loop in enumerate(obj.data.loops):
        idx = loop.vertex_index
        uv.data[li].uv = (idx % 2, idx // 2)
    export("watershed")

    layer("Wildflowers")
    rng = Random(45719)
    # Uneven sweeps, with a return of colour after the bridge.
    clear = [
        (-6.75, -8.5, 3.36),
        (-10, 5, 3.5),
        (-3, 1, 1.43),
        (-8, -3, 2.07),
        (-11, -1, 2.17),
        (10, -5, 2.12),
        (6, -1, 1.92),
        (9, 6, 3.37),
        (15, 7, 2.43),
        (14, 3, 2.19),
        (9, 21, 2.97),
    ]
    for i in range(127):
        s = rng.choice((-1, 1))
        mid = s * rng.uniform(2.28, 24 if i < 93 else 41)
        line = rng.uniform(-21, 9.42) if i < 93 else rng.uniform(19.21, 52)
        h = rng.uniform(0.22, 0.62)
        flower = rng.choice(("apricot", "silk", "honey", "ivory", "pansy"))
        for j in range(rng.randrange(3, 7)):
            x = mid + rng.uniform(-1.95, 1.95)
            z = line + rng.uniform(-1.15, 1.15)
            if abs(x) < 2.12 or (0 < x < 13 and 0.74 < z < 3.39):
                continue
            if any((x - a) ** 2 + (z - b) ** 2 < r**2 for a, b, r in clear):
                continue
            tuft(rng, x, z, h, rng.choice(("fern", "olive", "moss", "mint", "rush", "wheat")))
            if j % 3 == 0 and i % 2 == 1:
                cyl("Stem", x, h * 0.61, z, 0.024, h * 1.23, "moss", 4)
                gem("Alpine blooms", x, h * 1.26, z, h * 0.273, h * 0.576, flower, 5)
    export("flowers")

    layer("Western larches and pinewood")
    for i in range(62):
        s = rng.choice((-1, 1))
        x = s * rng.uniform(7, 56)
        z = rng.uniform(34, 72)
        if i < 37:
            x = s * rng.uniform(24, 51)
            z = rng.uniform(-12, 32)
        if 9 < z < 19 or ((x + 27) ** 2 + (z - 32) ** 2 < 131 or (x - 24) ** 2 + (z - 54) ** 2 < 93):
            continue
        pine(x, z, rng.uniform(4.07, 10), rng.choice(("pine", "yew", "teal", "moss")))
    for x, z, h in [
        (10.77, -13.11, 4.31),
        (13.59, -16.81, 5.63),
        (18.25, -11.38, 7.13),
        (-12.72, -16.4, 5.23),
        (-10.17, -11.25, 4.29),
        (22, 18.52, 5.21),
        (25, 24.11, 4.28),
        (18.27, 25.19, 6.52),
        (-18.29, 18.46, 5.26),
    ]:
        pine(x, z, h, "wheat")
    export("pinewood")


def road():
    layer("Road base")
    vs = [co(x, 0.035, z) for z in (-0.5, 0.5) for x in (-0.5, 0.5)]
    ob = make("Wheel ruts", vs, [(0, 2, 3, 1)], "ground")
    uv = ob.data.uv_layers.new(name="Wagon track")
    for li, loop in enumerate(ob.data.loops):
        idx = loop.vertex_index
        uv.data[li].uv = (idx % 2, idx // 2)
    export("roadbed")

    layer("The pilgrims' track")
    rng = Random(87913)
    # Flat flagstones within a boot sole of ground level. Stop at both ramps.
    for i in range(148):
        z = -33 + i * 0.77
        if 3.23 < z < 24.57:
            continue
        for s in (-1, 1):
            if rng.random() < 0.27:
                continue
            x = s * rng.uniform(0.68, 1.38)
            zz = z + rng.uniform(-0.113, 0.113)
            stone = rng.choice(("gravel", "grit", "foot", "stair"))
            w = rng.uniform(0.287, 0.658)
            lo = 0.025 if 1 < z < 3 else 0.007
            h = lo + rng.uniform(0.004, 0.012)
            loft(
                "Worn ochre flag",
                [(x, -0.012, zz, w, 0.27), (x, h, zz, w * 0.91, 0.238)],
                stone,
                6,
                off=0.29 * (i % 6),
            )
            if i % 2:
                x = s * rng.uniform(1.31, 1.93)
                z1 = z + rng.uniform(-0.226, 0.226)
                r = rng.uniform(0.077, 0.191)
                loft(
                    "Gravel",
                    [(x, -0.025, z1, r, r * 0.719), (x + 0.011, h + 0.051, z1, r * 0.716, r * 0.51)],
                    rng.choice(("scree", "stone", "gravel")),
                    5,
                )
    for i in range(10):
        x = 2.34 + i * 0.96
        z = 2 + rng.uniform(-0.19, 0.19)
        loft(
            "Steps to camp",
            [(x, 0, z, 0.493, 0.773), (x, 0.023, z, 0.428, 0.695)],
            rng.choice(("gravel", "grit", "foot")),
            7,
        )
    # The original bevelled slabs remain the walkable tops. Place deep stone
    # abutments underneath and two pale edge guides on the same 22 percent grade.
    for d in (-1, 1):
        for s in (-1, 1):
            x = s * 1.651
            for j in range(8):
                z = 14 + d * (9.625 - 0.75 * j)
                h = 0.22 * (0.375 + 0.75 * j)
                beam(
                    "Edge stone",
                    (x, h - 0.106, z + d * 0.366),
                    (x, h + 0.055, z - d * 0.366),
                    0.141,
                    "scree" if j % 3 else "stone",
                )
                if j:
                    box(
                        "Approach wall",
                        x * 0.965,
                        (h - 0.094) * 0.5,
                        z,
                        0.271,
                        h - 0.093,
                        0.769,
                        "stone" if j % 2 else "cairn",
                    )
    export("trail")

    layer("Red kite survey post")
    loft(
        "Footing",
        [(0, -0.011, 0, 0.43, 0.429), (0, 0.233, 0, 0.399, 0.36), (0, 0.417, 0, 0.272, 0.269)],
        "stone",
        8,
    )
    cyl("Waypost", 0, 1.495, 0, 0.111, 2.71, "bark", 8)
    for y in (0.57, 1.46, 2.74):
        cyl("Brass collar", 0, y, 0, 0.146, 0.077, "gold", 8)
    gem("Plumb bob", 0, 3.005, 0, 0.174, 0.421, "iceblue", 8)
    for i, s in enumerate((-1, 1)):
        y = 1.836 + 0.504 * i
        box("Trail board", 0.201 * s, y, -0.124, 1.372, 0.329, 0.094, "teal" if s < 0 else "sienna", 0.032)
        for side in (-1, 1):
            beam(
                "Painted chevron",
                (0.534 * s, y + side * 0.109, -0.186),
                (0.732 * s, y, -0.186),
                0.042,
                "flax",
            )
        diamond("Waypoint", 0, y, -0.187, 0.266, 0.204, 0.053, "flax")
    branch(
        "Scarlet streamer",
        [
            (0, 2.68, 0, 0.067),
            (0.467, 2.606, -0.076, 0.112),
            (0.841, 2.773, 0.044, 0.095),
            (1.414, 2.716, -0.148, 0.02),
        ],
        "plume",
        5,
    )
    export("waypost")
