"""Painterly alpenglow beyond the city. Distant mountains and the morning sky."""

from workshop import layer, export, loft, make, co, ball
from random import Random
from math import tau, sin, cos


def horizon():
    layer("Dawn over the strait")
    rng = Random(812)
    n = 128
    rad = 278
    vs = [co(sin(i * tau / n) * rad, y, cos(i * tau / n) * rad) for y in (-125, 242) for i in range(n + 1)]
    fs = [(i, n + i + 1, n + i + 2, i + 1) for i in range(n)]
    ob = make("Dawn", vs, fs, "white")
    uv = ob.data.uv_layers.new(name="Latitude")
    for li, loop in enumerate(ob.data.loops):
        idx = loop.vertex_index
        uv.data[li].uv = (idx % (n + 1) / n, idx // (n + 1))
    export("apricot_sky")
    layer("Distant ridge")
    for band, n, rad in [(0, 37, 205), (1, 31, 166), (2, 33, 133)]:
        for i in range(n):
            a = (i + rng.random() * 0.47) * tau / n
            x, z = sin(a) * rad, cos(a) * rad
            r = rng.uniform(22, 29)
            h = rng.uniform(19, 36) if not band else rng.uniform(12, 22) if band == 1 else rng.uniform(6, 16)
            tx = x + rng.uniform(-11, 11)
            tz = z + rng.uniform(-8, 8)
            peak = (tx, h, tz, 0.85, 0.81)
            middle = (tx * 0.76 + x * 0.24, h * 0.73, tz * 0.76 + z * 0.24, r * 0.33, r * 0.35)
            loft(
                "Alpine shoulder",
                [(x, -10, z, r * 1.32, r * 1.43), (x, 1.5, z, r, r), middle, peak],
                rng.choice(
                    [["sky", "haze", "far"], ["ridge", "sky", "dusk"], ["blue", "near", "last"]][band]
                ),
                7,
            )
            if band < 2 and h > 28:
                loft(
                    "Snow cap",
                    [
                        (middle[0], middle[1], middle[2], middle[3] + 0.41, middle[4] + 0.41),
                        (tx, h + 0.69, tz, 0.58, 0.62),
                    ],
                    "snow",
                    7,
                )
    # Apron beneath the meadow joins the horizon at the extra-wide travel views.
    loft("Shore bank", [(0, -5, 4, 146, 146), (0, -0.14, 4, 146, 146)], "near", 32)
    export("coast")
    layer("Near cypress copses")
    for s in (-1, 1):
        for i in range(84):
            x = s * rng.uniform(13, 72)
            z = rng.uniform(43, 65)
            if i < 30:
                x = s * rng.uniform(44, 61)
                z = rng.uniform(-10, 27)
            if x > 0 and 14 < x < 58 and z > 38:
                continue
            h = rng.uniform(3.4, 9.3)
            loft("Trunk", [(x, -0.025, z, 0.29, 0.29), (x, h * 0.54, z, 0.17, 0.17)], "wood", 5)
            r = h * rng.uniform(0.17, 0.34)
            c = rng.choice(["pine", "moss", "olive", "teal", "leaf"])
            loft(
                "Stone pine",
                [
                    (x, h * 0.19, z, r * 0.5, r * 0.54),
                    (x, h * 0.34, z, r, r),
                    (x, h * 0.74, z, r * 0.68, r * 0.62),
                    (x, h, z, 0.19, 0.21),
                ],
                c,
                7,
            )
    export("copse")
