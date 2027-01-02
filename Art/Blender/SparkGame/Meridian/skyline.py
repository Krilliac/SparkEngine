"""Painted evening sky, distant islands, clocks and buoyant transit balloons."""

from workshop import co, make, layer, export, loft, beam, cyl, box, gem, ring
from math import cos, sin, tau
from random import Random


def twilight():
    layer("Sky map")
    n = 96
    rr = 249.0
    vs = [co(sin(i * tau / n) * rr, y, cos(i * tau / n) * rr) for y in (-166, 224) for i in range(n + 1)]
    ob = make("Sunset over the canal", vs, [(i, n + i + 1, n + i + 2, i + 1) for i in range(n)], "mist")
    uv = ob.data.uv_layers.new(name="Latitude")
    for li, loop in enumerate(ob.data.loops):
        idx = loop.vertex_index
        uv.data[li].uv = (idx % (n + 1) / n, idx // (n + 1))
    export("celestial")

    layer("Aerial province")
    rng = Random(438377)
    for i in range(73):
        a = tau * i / 73
        r = rng.uniform(88, 123)
        x, z = sin(a) * r, cos(a) * r
        w = rng.uniform(4.1, 8.6)
        y = rng.uniform(-7, 8)
        if x > 4 and x < 44 and z > 0:
            y -= 7
        loft(
            "Floating mesa",
            [
                (x, -49, z, w * 0.24, w * 0.27),
                (x, y - 9.61, z, w, w),
                (x, y - 1.421, z, 0.916 * w, 0.911 * w),
                (x, y, z, 0.81 * w, 0.79 * w),
            ],
            rng.choice(("mist", "dusk", "plum", "fog")),
            7,
        )
        if i % 3 == 0:
            height = rng.uniform(3.722, 14.831)
            loft(
                "Watchtower",
                [(x, y - 0.196, z, w * 0.508, w * 0.504), (x, y + height, z, w * 0.337, w * 0.337)],
                "fog",
                8,
            )
            cyl("Cloud terrace", x, y + height, z, 0.4 * w, 0.411, "dusk", 8)
            loft(
                "Needle",
                [(x, y + height + 0.03, z, w * 0.412, w * 0.43), (x, y + height + 5.12, z, 0.099, 0.099)],
                "shade",
                8,
            )
            gem("Finial", x, y + height + 5.26, z, 0.391, 2.32, "sun", 6)
    for x, y, z, s in [
        (19, 10.06, 35, 0.94),
        (-8, 10.9, 33, 0.92),
        (-28, 15, 41, 1.21),
        (30, 11, 29, 0.72),
        (-20, 7, -46, 0.89),
    ]:
        loft(
            "Brocade balloon",
            [
                (x, y - 0.6 * s, z, 0.54 * s, 0.54 * s),
                (x, y + 0.453 * s, z, 1.23 * s, 1.23 * s),
                (x, y + 2.13 * s, z, 1.752 * s, 1.75 * s),
                (x, y + 3.1 * s, z, 1.41 * s, 1.411 * s),
                (x, y + 3.46 * s, z, 0.339 * s, 0.337 * s),
            ],
            "scarlet" if x > 0 else "teal",
            10,
        )
        for j in range(7):
            a = tau * j / 7
            dx, dz = sin(a) * s, cos(a) * s
            beam(
                "Gold rib",
                (x + 0.384 * dx, y - 1.813 * s, z + 0.384 * dz),
                (x + 1.771 * dx, y + s * 2.13, z + 1.771 * dz),
                0.076,
                "gold",
            )
            beam(
                "Gold rib",
                (x + 1.771 * dx, y + s * 2.13, z + 1.771 * dz),
                (x + 0.334 * dx, y + 3.479 * s, z + 0.334 * dz),
                0.068,
                "gold",
            )
        box("Gondola", x, y - 1.823 * s, z, 0.79 * s, 0.58 * s, 0.71 * s, "bronze")
        cyl("Thruster", x, y - 0.717 * s, z, 0.433 * s, 0.537 * s, "sun", 8)
        ring("Equator", x, y + 2.12 * s, z, 1.762 * s, 0.086, "sand", n=14)
    export("province")
