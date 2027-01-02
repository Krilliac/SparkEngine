"""A low dawn sky beyond the existing high pass, with a ring of glaciated peaks."""

from workshop import layer, export, make, co, loft, ball, beam
from math import sin, cos, tau
from random import Random


def morning():
    layer("Sunrise")
    n = 96
    rr = 720.0
    vs = [co(sin(i * tau / n) * rr, y, cos(i * tau / n) * rr) for y in (-164, 530) for i in range(n + 1)]
    ob = make("Dawn gradient", vs, [(i, n + i + 1, n + i + 2, i + 1) for i in range(n)], "haze")
    uv = ob.data.uv_layers.new(name="Latitude")
    for li, loop in enumerate(ob.data.loops):
        idx = loop.vertex_index
        uv.data[li].uv = (idx % (n + 1) / n, idx // (n + 1))
    export("dawn")

    layer("Glacier skyline")
    rng = Random(92571)
    for j in range(68):
        a = tau * j / 68
        rr = rng.uniform(471, 537)
        x = sin(a) * rr
        z = cos(a) * rr
        w = rng.uniform(45, 95)
        h = rng.uniform(25, 63)
        # Leave the notch directly above the arch open for the sun.
        if -0.12 <= a <= 0.28:
            h *= 0.58
        k = rng.uniform(-0.36, 0.36) * w
        upper = (x + k, h * 0.62, z, w * 0.45, w * 0.5)
        peak = (x + k * 1.58, h, z + w * 0.035, w * 0.065, w * 0.061)
        loft(
            "Weathered ridge",
            [(x, -44, z, w * 1.39, w * 1.21), (x, h * 0.237, z, w, w), upper, peak],
            rng.choice(("haze", "sky", "water", "ice")),
            7,
        )
        if h > 36:
            loft(
                "Ice field",
                [
                    (upper[0], upper[1], z, w * 0.48, w * 0.53),
                    (peak[0], h + 1.5, peak[2], w * 0.061, w * 0.055),
                ],
                "ice",
                7,
            )
    for i in range(19):
        a = rng.uniform(-1.25, 1.29)
        x = sin(a) * 561
        z = cos(a) * 561
        y = rng.uniform(57, 103)
        if 23 < x < 132:
            continue
        w = rng.uniform(34, 79)
        for j in range(3):
            xoff = w * 0.31 * (j - 1)
            ball(
                "Pink cirrus",
                x + xoff,
                y + 3 - j,
                z,
                w * (0.49 if j != 1 else 0.63),
                rng.uniform(1.5, 4.1),
                w * 0.28,
                "pale" if j < 2 else "cloud",
                7,
                3,
            )
    # One closed silhouette inside the far snow line. Keep its crest low over the road.
    for j in range(36):
        a = tau * j / 36
        x = sin(a) * 202
        z = cos(a) * 202
        h = rng.uniform(8.1, 22.5)
        w = rng.uniform(29, 44)
        loft(
            "Foothill",
            [
                (x, -26, z, w * 1.09, w),
                (x, h * 0.31, z, w * 0.93, w * 0.8),
                (x + w * 0.21, h, z, w * 0.274, w * 0.247),
            ],
            rng.choice(("back", "fig", "aqua", "moraine")),
            7,
        )
    n = 42
    pts = [co(86, 58, 609)] + [
        co(86 + 14.78 * cos(tau * j / n), 58 + 14.78 * sin(tau * j / n), 609) for j in range(n)
    ]
    make("Morning sun", pts, [(0, 1 + (j + 1) % n, j + 1) for j in range(n)], "ivory")
    export("glaciers")
