"""North exchange and guild streets, beyond the playable promenade."""

from workshop import box, beam, panel, ring, loft, cyl, gem, ball, diamond, layer, export, co, make
from math import sin, cos, tau, pi
from random import Random


def lancet(x, y, z, w, h, trim="edge", pane="light"):
    for off, f, k in ((0, 1, trim), (0.15, 0.79, "wood"), (0.26, 0.61, pane)):
        panel(
            "Lancet",
            [
                (x - w * f * 0.5, y - h * f * 0.5),
                (x + w * f * 0.5, y - h * f * 0.5),
                (x + w * f * 0.5, y + h * f * 0.25),
                (x, y + h * f * 0.5),
                (x - w * f * 0.5, y + h * f * 0.25),
            ],
            z - off,
            0.18,
            k,
        )
    box("Mullion", x, y - 0.12, z - 0.4, w * 0.072, h * 0.72, 0.11, "wood")
    box("Transom", x, y + 0.22, z - 0.39, w * 0.72, 0.112, 0.14, "wood")


def tower(x, z, h, r, roof, spire=True):
    name = "Exchange"

    def octagon(y, a, b, w, mat):
        loft(name, [(x, y, z, a, a), (x, y + w, z, b, b)], mat, 8)

    octagon(-0.06, r * 1.19, r, h, "chalk")
    for height in [h * 0.44, h * 0.61, h - 0.65, h - 0.21]:
        octagon(height, r * 1.13, r * 1.14, 0.33, "brass" if height > h - 0.7 else "wood")
    for j in range(8):
        t = (j + 0.5) * tau / 8
        beam(
            "Piers",
            (x + r * 1.18 * sin(t), 0.02, z + r * 1.18 * cos(t)),
            (x + r * sin(t), h, z + r * cos(t)),
            r * 0.13,
            "oak",
        )
        if spire:
            beam(
                "Gallery post",
                (x + r * 1.19 * sin(t), h, z + r * 1.19 * cos(t)),
                (x + r * 1.19 * sin(t), h + r * 0.87, z + r * 1.19 * cos(t)),
                r * 0.123,
                "gold",
            )
    if spire:
        octagon(h - 0.13, r * 1.3, r * 1.3, 0.27, "edge")
        octagon(h, r * 0.82, r * 0.78, r * 0.82, "lake")
        octagon(h + r * 0.14, r * 1.24, r * 1.24, r * 0.143, "wood")
        octagon(h + r * 0.57, r * 1.25, r * 1.25, r * 0.095, "gold")
        h += r * 0.8
    octagon(h, r * 1.43, r * 0.87, r * 0.47, roof)
    octagon(h, r * 1.43, r * 1.43, 0.12, "brass")
    octagon(h + r * 0.47, r * 0.87, r * 0.41, r * 0.86, roof)
    octagon(h + r * 1.24, r * 0.57, r * 0.51, r * 0.24, "gold")
    octagon(h + r * 1.48, r * 0.52, r * 0.035, r * 1.11, "teal")
    ball("Finial", x, h + 2.58 * r, z, 0.13 * r, 0.17 * r, 0.13 * r, "gold", 8, 4)
    if r > 2.25:
        beam("Gonfalon staff", (x, h + 2.54 * r, z), (x, h + 3.52 * r, z), 0.123, "brass")
        y = h + 3.42 * r
        panel(
            "Split tail pennant",
            [
                (x, y),
                (x + r * 0.67, y - 0.08),
                (x + r * 1.3, y + 0.11),
                (x + r * 1.04, y - 0.5),
                (x + r * 1.25, y - 1),
                (x + r * 0.7, y - 1.23),
                (x, y - 1.09),
            ],
            z,
            0.082,
            "silk",
        )
        diamond("Lozenge", x + r * 0.39, y - 0.6, z - 0.06, 0.58, 0.86, 0.07, "gold")


def exchange():
    layer("Bell exchange")
    x = 0
    z = 53
    r = 2.42
    h = 15.7
    tower(x, z, h, r, "roof")
    face = z - 2.55
    for ax in (-1, 1):
        tower(ax * 5.51, z - 1.4, 12.06, 1.85, "clay", False)
        lancet(ax * 5.51, 9.4, z - 3.3, 1.21, 3.65)
    for y in (9.8, 15.36):
        box("Clock moulding", 0, y, face, 5.74, 0.4, 0.71, "wood")
    for q in (-1, 1):
        box("Corner quoin", q * 2.55, 12.65, face, 0.5, 5.61, 0.64, "brass")
    cy = 12.65
    ball("Midnight dial", 0, cy, face - 0.1, 2.53, 2.53, 0.42, "navy", 24, 12)
    ring("Clock bezel", 0, cy, face - 0.38, 2.26, 0.213, "gold", mode="upright", n=28)
    ring("Clock fillet", 0, cy, face - 0.49, 1.54, 0.078, "brass", mode="upright", n=26)
    for j in range(12):
        a = tau * j / 12
        beam(
            "Hour mark",
            (sin(a) * 1.73, cy + cos(a) * 1.73, face - 0.54),
            (sin(a) * 2.06, cy + cos(a) * 2.06, face - 0.54),
            0.19,
            "flax",
        )
    for t, l in [(0.94, 1.74), (-0.9, 1.32)]:
        beam("Hands", (0, cy, face - 0.59), (l * sin(t), cy + l * cos(t), face - 0.59), 0.2, "ivory")
    diamond("Sun pin", 0, cy, face - 0.77, 0.62, 0.77, 0.27, "gold")
    for side in (-1, 1):
        # Covered stone arcades leave the open plaza and walking area free.
        box("Arcade cornice", 10.8 * side, 6.3, 41, 10.6, 1.8, 3.4, "chalk")
        box("Long eave", 10.8 * side, 7.17, 41, 10.96, 0.49, 4.1, "roof")
        for i in range(5):
            x = side * (5.78 + i * 2.52)
            box("Pier", x, 2.74, 39.9, 0.66, 5.65, 0.72, "chalk")
            box("Impost", x, 4.2, 39.9, 1.1, 0.42, 1.13, "edge")
            if i < 4:
                pts = [(x, 5.54), (x + side * 2.53, 5.54)]
                for j in range(9):
                    a = j * pi / 8
                    pts.append((x + side * (1.26 + 1.26 * cos(a)), 4.0 + 1.27 * sin(a)))
                panel("Arcade arch", pts, 39.9, 0.66, "edge")
    export("exchange")


def streets():
    layer("Brokers row")
    rand = Random(7809)

    def house(x, z, w, h, k):
        wall = ["edge", "chalk", "stone", "warm"][k % 4]
        roof = ["roof", "clay", "teal", "brick", "lead"][k % 5]
        box("Merchant building", x, h * 0.5 - 0.045, z, w - 0.19, h, 5.32, wall)
        for sign in (-1, 1):
            xx = x + sign * w * 0.5
            for offset in (-1.45, 1.45):
                box("Projecting post", xx, -0.015 + h * 0.5, z + offset, 0.25, h, 0.27, "wood")
            for yy in (h * 0.29, h * 0.77):
                box("Window side", xx, yy, z, 0.26, 1.95, 1.53, "wood")
                box("Glazed pane", xx + sign * 0.16, yy, z, 0.09, 1.46, 0.94, "lake")
                box("Transom", xx + sign * 0.2, yy, z, 0.12, 0.14, 1.24, "wood")
        for yy in (h * 0.51, h, h - 0.36):
            box("Storey", x, yy, z, w, 0.26, 5.62, "wood")
        front = z - 2.69
        panel("Gable", [(x - w * 0.49, h - 0.1), (x + w * 0.49, h - 0.1), (x, h + w * 0.45)], z, 5.42, wall)
        for side in (-1, 1):
            sx = x + side * w * 0.5
            panel(
                "Pitched tile",
                [
                    (sx + side * 0.4, h - 0.23),
                    (sx + side * 0.4, h + 0.19),
                    (x, h + w * 0.49 + 0.41),
                    (x, h + w * 0.49 - 0.02),
                ],
                z,
                6.11,
                roof,
            )
            box("Eave", sx + side * 0.25, h - 0.1, z, 0.45, 0.29, 6.25, "brass")
            beam(
                "Gable moulding",
                (sx + 0.26 * side, h - 0.05, z - 3.11),
                (x, h + w * 0.5 + 0.11, z - 3.11),
                0.27,
                "edge",
            )
            for xx in (0.16, 0.455):
                box("Beam", x + side * w * xx, h * 0.51, front, 0.25, h + 0.06, 0.38, "wood")
            for yy in (h * 0.29, h * 0.77):
                xx = x + w * 0.304 * side
                box("Wooden window", xx, yy, front, 1.32, 2.09, 0.49, "wood")
                box(
                    "Lit pane",
                    xx,
                    yy,
                    front - 0.28,
                    0.87,
                    1.68,
                    0.17,
                    rand.choice(["light", "glass", "lake"]),
                )
                box("Transom", xx, yy + 0.19, front - 0.39, 0.97, 0.153, 0.11, "wood")
        box("Roof beam", x, h + w * 0.49 + 0.23, z, 0.37, 0.36, 6.47, "gold")
        diamond("Gable vent", x, h + w * 0.16, front - 0.12, 1.02, 1.54, 0.44, "teal")
        if k % 3:
            xx = x - w * 0.35
            box("Chimney", xx, h + 1, z + 1, 0.85, 3.78, 0.84, "brick")
            box("Lintel", xx, h + 2.82, z + 1, 1.18, 0.43, 1.1, "edge")

    for side in (-1, 1):
        for i in range(8):
            if side > 0 and i >= 4:
                continue
            x = side * (4 + i * 8.1)
            house(x, rand.uniform(61, 73), 8.15, rand.uniform(5.5, 10.3), rand.randrange(21))
        for i in range(4):
            x = side * (54.7 + i * 8.1)
            house(x, rand.uniform(26, 34), 8.1, rand.uniform(6.2, 9.2), rand.randrange(15))
        for index, z in enumerate((-7, 9, 21)):
            house(side * 49.3, z, 7.3, rand.uniform(7, 10.3), index)
        if side < 0:
            tower(-55.42, 47, 11.1, 2.84, "brick", False)
        tower(side * 72.4, 51, 12.5, 2.12, "teal", True)
    export("brokers_row")
