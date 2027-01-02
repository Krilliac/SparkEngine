"""Cloud Finch, fast mail cutter moored at the western pylon."""

from workshop import box, beam, panel, ring, loft, ball, diamond, layer, export, co, make
from math import sin, cos, tau, radians


def cutter():
    layer("Cloud Finch")
    # Hull and bag share the ship's station lines, from stern to prow.
    x, y, z = -44, 19.47, 55
    stations = [
        (-12, 0.12),
        (-11, 0.48),
        (-9, 0.76),
        (-6, 0.92),
        (-3, 0.99),
        (1, 1),
        (5, 0.93),
        (8, 0.78),
        (10, 0.52),
        (11.2, 0.13),
    ]

    def pt(a, r, i, b=0):
        t = tau * i / 20
        return co(x + a, y + (r * 4.08 + b) * cos(t), z + (r * 3.85 + b) * sin(t))

    def band(name, left, right, i, c, offset=0):
        v = [pt(a, r, j, offset) for a, r, j in [(*left, i), (*left, i + 1), (*right, i + 1), (*right, i)]]
        # Direction around +X then along +X gives an outward normal.
        make(name, v, [(0, 1, 2, 3)], c)

    for k, (a, b) in enumerate(zip(stations, stations[1:])):
        for i in range(20):
            key = ["pale", "warm", "edge", "ivory", "ivory", "ivory", "warm", "flax", "clay", "wine"][
                min(i, 19 - i)
            ]
            if k in [0, 8]:
                key = "gold"
            elif k in [1, 7]:
                key = "teal"
            elif i in (3, 16):
                key = "silk"
            elif i in (7, 12):
                key = "gold"
            band("Stitched linen", a, b, i, key)
        if k in (2, 3, 6, 7):
            for i in range(20):
                band("Compression rib", (a[0] - 0.12, a[1]), (a[0] + 0.12, a[1]), i, "brass", 0.065)
    for a in (-12, 11.2):
        ball("Finial", x + a, y, z, 0.52, 0.58, 0.59, "brass", 10, 4)
    for side in (-1, 1):
        dz = z + side * 3.84
        diamond("Mail service livery", x - 0.33, y, dz, 5.8, 4.9, 0.24, "brass")
        diamond("Parcel enamel", x - 0.33, y, dz + 0.14 * side, 5.34, 4.42, 0.28, "teal")
        diamond("Four point star", x - 0.33, y, dz + 0.30 * side, 1.16, 3.32, 0.11, "light")
        diamond("Wings", x - 0.33, y, dz + 0.31 * side, 3.86, 1.36, 0.12, "flax")
        for a in (-6, -3, 1, 5):
            beam(
                "Harness",
                (x + a, y - 2.81, z + side * 2.36),
                (x + a * 0.74, y - 5.74, z + side * 1.29),
                0.14,
                "lead",
            )
        for a in (-7.7, 7.7):
            beam(
                "Fin stay",
                (x + a, y - 1.25, z + side * 2.6),
                (x + a * 0.64, y - 5.62, z + side * 1.24),
                0.11,
                "lead",
            )
    for side in (-1, 1):
        panel(
            "Tailplane",
            [
                (x - 11.8, y + side * 0.7),
                (x - 15.1, y + side * 4.84),
                (x - 12.45, y + side * 4.81),
                (x - 8.9, y + side * 2.67),
            ],
            z,
            0.32,
            "silk",
        )
        beam("Spar", (x - 11.8, y + side * 0.7, z), (x - 15.1, y + side * 4.84, z), 0.30, "brass")
        beam("Gilt fringe", (x - 15.1, y + side * 4.84, z), (x - 12.45, y + side * 4.81, z), 0.26, "gold")
    loft(
        "Carvel keel",
        [
            (x - 0.35, y - 8.43, z, 2.7, 0.5),
            (x - 0.21, y - 8, z, 5, 0.92),
            (x, y - 6.61, z, 7.45, 1.62),
            (x, y - 6.3, z, 7.8, 1.76),
        ],
        "wood",
        14,
    )
    for offset, r, d, c in [
        (-7.42, 6.28, 1.29, "copper"),
        (-6.63, 7.56, 1.69, "brass"),
        (-6.36, 7.84, 1.82, "gold"),
        (-5.58, 5.6, 1.58, "oak"),
    ]:
        loft("Gunwale", [(x, y + offset - 0.106, z, r, d), (x, y + offset + 0.106, z, r, d)], c, 14)
    loft("Bridge", [(x, y - 6.41, z, 5.42, 1.59), (x, y - 5.68, z, 5.31, 1.51)], "teal", 14)
    for a in range(-4, 5):
        dz = z - 1.59 * (1 - (a / 5.86) ** 2) ** 0.5
        box("Cabin lights", x + a, y - 5.98, dz, 0.52, 0.40, 0.23, "light")
        box("Cargo hold", x + a, y - 6.98, dz + 0.06, 0.31, 0.24, 0.22, "flax")
    beam("Figurehead", (x + 6.31, y - 6.79, z), (x + 9.75, y - 5.59, z), 0.29, "gold")
    panel("Bow pennon", [(x + 9.7, y - 5.62), (x + 8.02, y - 5.4), (x + 9, y - 6.59)], z, 0.12, "silk")
    # Eye of the existing boom ring after scale 1.55 and world yaw 155 degrees.
    r = 4.15 * 1.55
    hook = (-31 - r * cos(radians(155)), 8.5 * 1.55 - 0.9, 39 + r * sin(radians(155)))
    for a in (4.75, 7.23):
        cleat = (x + a, y - 6.70, z - 0.96)
        sag = tuple((v + w) * 0.5 for v, w in zip(cleat, hook))
        sag = (sag[0], sag[1] - 1.24, sag[2])
        beam("Warp", hook, sag, 0.09, "wood")
        beam("Warp", sag, cleat, 0.09, "wood")
    export("cloud_finch")
