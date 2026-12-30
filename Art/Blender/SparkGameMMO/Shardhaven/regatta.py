"""Port customs, copper lamps and the lord mayor's regatta."""

from workshop import layer, export, box, beam, loft, diamond, gem, ball, panel, cyl, ring
from math import tau, cos, sin
from random import Random


def lantern(x, y, z, k):
    for h, r, c in [(0.33, 0.26, "brass"), (-0.33, 0.225, "oak"), (0.41, 0.141, "gold")]:
        cyl("Cup", x, y + h, z, r, 0.09, c, 8)
    loft("Glazed panels", [(x, y - 0.3, z, 0.16, 0.16), (x, y + 0.28, z, 0.24, 0.24)], k, 8)
    for sx in (-1, 1):
        for sz in (-1, 1):
            beam(
                "Brace",
                (x + sx * 0.12, y - 0.29, z + sz * 0.12),
                (x + sx * 0.17, y + 0.31, z + sz * 0.17),
                0.036,
                "brass",
            )
    gem("Drop", x, y - 0.489, z, 0.081, 0.271, "gold")


def festival():
    layer("Regatta preparations")
    random = Random(823)
    for side in (-1, 1):
        x = side * 11.5
        # Masts sit on the existing pillars, clear of the central walking route.
        z = -6
        cyl("Standard", x, 6.24, z, 0.082, 4.18, "wood", 9)
        for y in (4.32, 5.82, 7.78, 8.28):
            cyl("Ferrule", x, y, z, 0.139, 0.17, "gold", 10)
        gem("Gilt finial", x, 8.64, z, 0.202, 0.69, "gold", 8)
        beam("Yard", (x - 0.32 * side, 7.84, z), (x + 2.47 * side, 7.84, z), 0.125, "wood")
        beam("Knee", (x + side * 1.21, 7.84, z), (x, 6.48, z), 0.128, "brass")
        lantern(x + side * 2.14, 7.12, z, "light")
        beam("Chain", (x + side * 2.14, 7.73, z), (x + side * 2.14, 7.5, z), 0.064, "brass")
        tint = "teal" if side > 0 else "wine"
        xx = x + side * 0.90
        panel(
            "Pennant",
            [(xx - 0.70, 7.83), (xx + 0.7, 7.83), (xx + 0.7, 5.85), (xx, 5.17), (xx - 0.70, 5.85)],
            z - 0.11,
            0.087,
            tint,
        )
        for sign in (-1, 1):
            beam(
                "Braid",
                (xx + 0.636 * sign, 7.85, z - 0.176),
                (xx + 0.636 * sign, 5.94, z - 0.176),
                0.064,
                "gold",
            )
            beam("Braid", (xx, 5.31, z - 0.176), (xx + 0.636 * sign, 5.94, z - 0.176), 0.064, "gold")
        diamond("Post seal", xx, 6.62, z - 0.176, 0.478, 1.46, 0.091, "light")
        diamond("Wings", xx, 6.62, z - 0.195, 1.09, 0.49, 0.091, "flax")
        # The northern lantern stands join the masonry piers.
        for x0 in (side * 7.6, side * 11.5):
            y0, z0 = (4.5, 19) if abs(x0) < 10 else (4.21, -6)
            cyl("Capital", x0, y0, z0, 0.51, 0.235, "brass", 12)
        lantern(side * 7.6, 4.95, 19, "light")
        # Hanging arc attached to the facade. The area in front of the door stays clear.
        for x0 in (1.94, 5.55):
            x0 *= side
            box("Door jamb", x0, 3.97, 20.4, 0.26, 5.62, 0.43, "wood")
            for y in (1.7, 5.97, 6.42):
                box("Copper cuff", x0, y, 20.39, 0.43, 0.224, 0.53, "brass")
            beam(
                "Moulding",
                (x0, 5.18, 20.21),
                (x0 + side * (1.20 if abs(x0) < 3 else -1.2), 6.38, 20.21),
                0.21,
                "oak",
            )
        box("Lintel", side * 3.71, 3.46, 20.26, 2.59, 0.27, 0.56, "oak")
        for j in range(11):
            px = side * (2.61 + 0.224 * j)
            py = random.uniform(3.56, 3.81)
            gem("Bay leaves", px, py, 20.056, 0.198, 0.581, random.choice(["moss", "olive", "leaf"]))
            ball(
                "Nasturtium",
                px + 0.023,
                py + 0.077,
                19.924,
                0.112,
                0.1,
                0.108,
                random.choice(["gold", "clay", "silk"]),
                6,
                3,
            )
        beam("Hook", (side * 1.76, 4.97, 20.56), (side * 1.76, 4.97, 19.33), 0.112, "brass")
        lantern(side * 1.76, 4.51, 19.49, "light")
        # Flowering tubs tuck into the footprints of the existing pines.
        x0, z0 = (-22, -8) if side < 0 else (22, -7.5)
        for j in range(12):
            a = j * tau / 12
            x, z = x0 + 1.42 * cos(a), z0 + 1.42 * sin(a)
            loft("Copper riveted tub", [(x, -0.02, z, 0.294, 0.296), (x, 0.591, z, 0.367, 0.363)], "wood", 8)
            cyl("Hoop", x, 0.478, z, 0.373, 0.092, "brass", 8)
            for k in range(4):
                sx, sz = x + 0.169 * cos(k * 1.56), z + 0.17 * sin(k * 1.56)
                gem("Sage", sx, 0.704, sz, 0.198, 0.694, random.choice(["leaf", "moss", "olive"]))
                if k > 1:
                    ball(
                        "Dahlias",
                        sx,
                        0.879,
                        sz,
                        0.165,
                        0.143,
                        0.164,
                        random.choice(["silk", "bloom", "light", "gold"]),
                        6,
                        3,
                    )
    # A ring of raised petals around the shuttered crest of the old guild hall.
    ring("Crest", 0, 7.69, 20.02, 1.14, 0.104, "brass", mode="upright", n=24)
    diamond("Compass star", 0, 7.69, 19.93, 0.54, 1.61, 0.11, "gold")
    diamond("Wings", 0, 7.69, 19.89, 1.59, 0.62, 0.14, "gold")
    diamond("Emerald", 0, 7.69, 19.76, 0.384, 0.465, 0.14, "teal")
    export("regatta")


def costumes():
    for k, (cape, x) in enumerate([("teal", -3), ("wine", 0), ("navy", 3)]):
        layer("Guild attire " + cape)
        z = -20
        # Open sides reveal the actor's class hue. These accessories share their owner's pose.
        for side in (-1, 1):
            sx = x + side * 0.109
            box("Boot", sx, 0.152, z + 0.028, 0.185, 0.302, 0.253, "wood", 0.025)
            box("Buckle", sx, 0.259, z, 0.194, 0.052, 0.227, "gold")
            sx = x + side * 0.268
            ball("Epaulette", sx, 1.505, z, 0.167, 0.128, 0.156, "brass", 7, 4)
            ball("Glove", sx, 0.987, z, 0.099, 0.111, 0.124, "oak", 7, 4)
            box("Cuff", sx, 1.117, z, 0.162, 0.063, 0.174, "gold")
            box("Sleeve edging", sx + side * 0.056, 1.26, z, 0.022, 0.41, 0.135, cape)
            box("Leg binding", x + side * 0.149, 0.518, z, 0.054, 0.431, 0.197, "wood")
        panel(
            "Coat tails",
            [(x - 0.233, 1.51), (x + 0.233, 1.51), (x + 0.326, 0.536), (x, 0.369), (x - 0.319, 0.526)],
            z - 0.161,
            0.062,
            cape,
        )
        diamond("Stitch", x, 1.12, z - 0.221, 0.28, 0.439, 0.08, "gold")
        loft("Mantle", [(x, 1.36, z, 0.322, 0.215), (x, 1.578, z, 0.267, 0.188)], cape, 9)
        box("Belt", x, 1.05, z, 0.445, 0.089, 0.295, "wood")
        box("Brass", x, 1.05, z + 0.163, 0.12, 0.115, 0.045, "gold")
        box("Tabard", x, 1.193, z + 0.158, 0.284, 0.344, 0.048, "ivory")
        diamond("Badge", x, 1.23, z + 0.197, 0.165, 0.228, 0.034, cape)
        box("Face", x, 1.666, z + 0.10, 0.27, 0.215, 0.101, "peach", 0.035)
        for side in (-1, 1):
            box("Eye", x + side * 0.055, 1.661, z + 0.156, 0.022, 0.054, 0.015, "ink")
            box("Lock", x + side * 0.132, 1.702, z, 0.049, 0.182, 0.261, "wood")
        cyl("Brim", x, 1.775, z, [0.305, 0.229, 0.254][k], 0.083, "brass", 10)
        loft(
            "Hat",
            [
                (x, 1.76, z, 0.214, 0.214),
                (x, 1.874, z, 0.19, 0.185),
                (x - 0.044, 1.984 + 0.18 * k, z, 0.057, 0.048),
            ],
            cape,
            9,
        )
        gem("Plume", x + 0.109, 1.952, z, 0.05, 0.334, "light")
        export(("trader", "watch", "ranger")[k], (x, 0, z))
