"""Dawn behind the copper abbey. Long views use actual low-poly slopes."""

from workshop import layer, export, co, make, pine, loft, ball, beam
from random import Random
from math import sin, cos, tau


def skies():
    layer("Honey sky")
    rng = Random(20198)
    n = 96
    rad = 245.0
    vs = [co(sin(i * tau / n) * rad, y, cos(i * tau / n) * rad) for y in (-96, 223) for i in range(n + 1)]
    ob = make("Honey sky", vs, [(i, n + i + 1, n + i + 2, i + 1) for i in range(n)], "white")
    uv = ob.data.uv_layers.new(name="Latitude")
    for li, loop in enumerate(ob.data.loops):
        idx = loop.vertex_index
        uv.data[li].uv = (idx % (n + 1) / n, idx // (n + 1))
    export("honey_sky")

    layer("Long clouds")
    for i in range(13):
        x = rng.uniform(-154, 164)
        z = rng.uniform(118, 151)
        y = rng.uniform(24, 57)
        w = rng.uniform(8, 23)
        for j in range(5):
            q = 1 - abs(j - 2) * 0.26
            ball(
                "Warm cloud",
                x + (j - 2) * w * 0.56,
                y + q * 2.55,
                z,
                w * rng.uniform(0.45, 0.85),
                q * q * rng.uniform(1.12, 4.76),
                w * 0.42,
                "ivory" if j % 2 else "pale",
                8,
                4,
            )
    for i in range(11):
        x = rng.uniform(-5.61, 29.14)
        z = rng.uniform(28, 42)
        y = rng.uniform(18, 23)
        for s in (-1, 1):
            beam("Swift", (x, y, z), (x + s * 0.39, y + 0.24, z), 0.067, "walnut")
            beam("Swift", (x + s * 0.39, y + 0.24, z), (x + s * 0.92, y + 0.31, z + 0.05), 0.045, "walnut")
    export("clouds")

    layer("Valley")
    for tier, radius, count in [(0, 160, 24), (1, 96, 20), (2, 63, 25)]:
        for i in range(count):
            a = -1.45 + 3.13 * i / count
            x, z = sin(a) * radius, cos(a) * radius
            h = rng.uniform(22, 43) if tier == 0 else rng.uniform(8, 20) if tier == 1 else rng.uniform(3, 10)
            w = rng.uniform(0.11, 0.175) * radius
            m = rng.uniform(-0.26, 0.26) * w
            shoulder = (x + m, h * 0.64, z, w * 0.48, w * 0.52)
            peak = (x + m * 1.83, h, z + 0.34 * w, w * 0.052, w * 0.051)
            loft(
                "Rock face",
                [(x, -3, z, w * 1.16, w * 1.34), (x, 0.12, z, w, w), shoulder, peak],
                rng.choice(
                    [("haze", "far", "sky"), ("water", "sky", "ridge"), ("pine", "teal", "moss")][tier]
                ),
                7,
            )
            if tier == 0 and h > 26:
                loft(
                    "Snow cap",
                    [
                        (x + m, h * 0.64, z, w * 0.51, w * 0.55),
                        (peak[0], h + 0.81, peak[2], w * 0.04, w * 0.05),
                    ],
                    "snow",
                    7,
                )
    for i in range(86):
        x = rng.uniform(-49, 58)
        z = rng.uniform(40, 53)
        if i < 32:
            x = rng.choice((-1, 1)) * rng.uniform(30, 45)
            z = rng.uniform(3, 40)
        pine(x, z, rng.uniform(6, 14.1), rng.choice(("pine", "teal", "yew", "moss")))
    export("valley")
