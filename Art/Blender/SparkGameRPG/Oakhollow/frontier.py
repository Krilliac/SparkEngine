"""Four encounter spaces share a central, clear party and combat lane."""

from workshop import (
    layer,
    export,
    loft,
    branch,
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
from town import roost, leaves
from math import sin, cos, tau, pi
from random import Random


def glade(seed, undergrowth="sage", magic="iceblue"):
    rng = Random(seed)
    for i in range(114):
        angle = rng.random() * tau
        r = rng.uniform(5.16, 16.2)
        x, z = 1 + sin(angle) * r, 1.8 + cos(angle) * r
        if abs(x - 1.08) < 2.85 and z < 2:
            continue
        scale = rng.uniform(0.29, 1.21)
        stone(x, 0.01, z, scale, rng.choice(["cairn", "yew", undergrowth]))
        for _ in range(2):
            k = x + rng.uniform(-0.82, 0.82)
            v = z + rng.uniform(-0.64, 0.64)
            gem(
                "Delphinium",
                k,
                scale * 0.71,
                v,
                0.125,
                scale * 1.21,
                rng.choice([magic, "willow", undergrowth]),
            )
    for i in range(110):
        x = rng.uniform(-8, 21)
        z = rng.uniform(5, 24)
        r = rng.uniform(0.024, 0.078)
        gem("Firefly", x, rng.uniform(0.29, 9.16), z, r, r * 2.84, magic, 4)


def forest():
    layer("Thornwood • hart shrine")
    rng = Random(8751)
    for i in range(69):
        x, z = rng.uniform(-29, 41), rng.uniform(22, 37)
        if i < 14:
            x, z = rng.choice((-1, 1)) * rng.uniform(12, 27), rng.uniform(1, 23)
        pine(x, z, rng.uniform(11, 27), rng.choice(["yew", "pine", "moss", "teal"]))
    glade(522, "moss", "honey")
    x, z = 3.17, 13.3
    for i in range(4):
        cyl("Chancel", x, 0.22 + i * 0.42, z, 4.41 - i * 0.47, 0.44, "cairn" if i % 2 else "sage", 16)
    for s in (-1, 1):
        branch(
            "Antler",
            [
                (x, 0.95, z, 1.27),
                (x + s * 2.32, 3.55, z, 0.72),
                (x + s * 4.71, 5.23, z, 0.51),
                (x + s * 5.23, 8.3, z, 0.34),
                (x + s * 4.17, 10.6, z, 0.071),
            ],
            "brass",
            8,
        )
        for i in range(3):
            branch(
                "Gilded tines",
                [
                    (x + s * (2.36 + i), 3.46 + 0.85 * i, z, 0.425),
                    (x + s * (2.75 + i * 0.61), 5.11 + 1.05 * i, z, 0.25),
                    (x + s * (2.31 + i * 0.61), 6.44 + 1.44 * i, z, 0.044),
                ],
                "gold",
            )
        for i in range(4):
            u = x + s * (7.65 + 2.41 * i)
            v = z + (-1) ** i * 3.16
            h = rng.uniform(6.2, 12.7)
            branch(
                "Hawthorn", [(u, 0, v, 0.99), (u - 0.7, h * 0.52, v, 0.71), (u + 0.41, h, v, 0.52)], "bark"
            )
            leaves(u, h, v, 4.93, rng, ("pine", "moss", "leaf", "lime"))
    gem("Fey heart", x, 5.02, z - 0.56, 1.09, 5.35, "magic")
    ring("Oak pact", x, 5.26, z - 0.58, 2.24, 0.13, "gold", "vertical")
    ring("Oak pact", x, 5.26, z - 0.58, 1.93, 0.051, "magic", "vertical")
    for i in range(12):
        a = i * tau / 12
        gem("Seed", x + sin(a) * 2.24, 5.26 + cos(a) * 2.24, z - 0.72, 0.175, 0.53, "lemon")
    export("thornwood")


def crypt():
    layer("Shadow Crypt • ledger of the dead")
    rng = Random(604)
    x, z = 5.77, 19
    box("North wall", x, 8, z + 11, 110, 39, 2, "ink")
    for s in (-1, 1):
        box("Aisle wall", x + s * 29, 8, 11, 1.16, 47, 80, "midnight")
    box("Vault", x, 26, z, 105, 2, 91, "walnut")
    for i in range(5):
        v = z + 6 - i * 5.43
        for s in (-1, 1):
            u = x + s * 12.06
            cyl("Pillar", u, 6.95, v, 1.32, 14.03, "slate", 8)
            for y in (0.62, 1.61, 12.85, 13.88):
                cyl("Capital", u, y, v, 1.74, 0.68, "cairn", 8)
                cyl("Astragal", u, y + 0.32, v, 1.76, 0.13, "brass", 8)
            beam("Flying rib", (u, 13.76, v), (x, 21.9, v), 1.25, "ridge")
            if i < 4:
                box("Votive shelf", u - s * 1.61 + 0.57, 1.44, v - 0.85, 2.21, 0.23, 0.86, "brass", 0.042)
                beam("Bracket", (u, 0.41, v - 0.62), (u - s * 1.61 + 0.57, 1.41, v - 0.85), 0.21, "slate")
                for j in range(3):
                    cyl("Votive", u - s * 1.61 + j * 0.57, 1.89, v - 0.85, 0.18, 0.71, "chalk", 7)
                    gem("Blue fire", u - s * 1.61 + j * 0.57, 2.38, v - 0.85, 0.129, 0.51, "iceblue")
    for s in (-1, 1):
        for j in range(9):
            u = x + s * (8.33 + 2.32 * j)
            box("Wall spine", u, 10.4, z + 8.55, 0.86, 20.8, 1.01, "lead")
            diamond("Seal", u, 6.4, z + 7.87, 0.75, 2.1, 0.28, "iceblue")
    for i in range(6):
        u = x + 9.23
        z0 = z + 5 - i * 5.17
        box("Side altar", u, 0.52, z0, 1.78, 1.04, 2.63, "slate", 0.11)
        box("Side altar", u, 1.08, z0, 1.96, 0.22, 2.79, "cairn", 0.039)
        gem("Quartz shard", u, 1.91, z0, 0.52, 1.78, "iceblue")
    ring("Soul gate", x, 7.46, z, 6.2, 0.83, "cairn", "vertical", 48)
    for r in (3.81, 4.14, 5.71):
        ring("Glyph", x, 7.46, z - 0.81, r, 0.11, "iceblue" if r < 4 else "brass", "vertical")
    for i in range(20):
        a = tau * i / 20
        u = x + 5 * sin(a)
        b = 7.46 + 5 * cos(a)
        diamond("Stone tablet", u, b, z - 0.54, 1.35, 1.73, 0.43, "lavender")
        diamond("Seal", u, b, z - 0.77, 0.43, 0.84, 0.09, "magic")
    gem("The key", x, 7.46, z, 1.28, 5.04, "iceblue")
    for i in range(11):
        box(
            "Steps",
            x,
            0.19 + i * 0.38,
            z - 9 + i * 0.89,
            10.8 - i * 0.41,
            0.41,
            0.91,
            "slate" if i % 2 else "blue",
            0.052,
        )
    for i in range(77):
        u = rng.choice((-1, 1)) * rng.uniform(4.84, 14.93) + 1
        v = rng.uniform(-4.35, 14)
        r = rng.uniform(0.19, 0.78)
        stone(u, 0, v, r)
        if i % 2:
            gem("Quartz", u, 0.74 * r, v, 0.4 * r, 2.42 * r, "pansy")
    export("crypt")


def castle():
    layer("Thornwall • broken banners")
    rng = Random(110)
    x, z = 4.42, 18
    for s in (-1, 1):
        for i in range(3):
            u, v = x + s * (6.7 + 9.4 * i), z + 2.6 * i
            h = 10.5 - i * 1.41
            roost(u, 0, v, 3.17, h, "midnight", "cairn", False)
            box("Curtain wall", u + s * 4.71, h * 0.33, v + 1.34, 6, h * 0.66, 3.96, "blue", 0.063)
            for j in range(4):
                box("Merlon", u + s * (2.48 + 1.45 * j), h * 0.66 + 0.51, v + 0.13, 0.89, 1.04, 1.44, "cairn")
            box("Bracket", u, 8, v - 3.2, 2.53, 0.134, 1.83, "bark")
            panel(
                "Banner",
                [
                    (u - 1.17, 8),
                    (u + 1.17, 8),
                    (u + 1.17, 3.51),
                    (u + 0.34, 4),
                    (u, 2.53),
                    (u - 0.64, 3.41),
                    (u - 1.17, 2.76),
                ],
                v - 3.96,
                0.09,
                "crimson",
            )
            diamond("House badge", u, 5.89, v - 3.27, 1.36, 2.07, 0.14, "apricot")
        for i in range(3):
            u = x + s * (7.58 + 0.63 * i)
            v = z - 5.61 - 4.74 * i
            box("Buttress", u, 2.43, v, 1.34, 4.86, 1.42, "cairn", 0.074)
            box("Capital", u, 4.83, v, 1.88, 0.53, 1.99, "stone", 0.06)
            gem("Iron brazier", u, 5.29, v, 1.1, 1.22, "walnut")
            for j in range(6):
                r = tau * j / 6
                gem(
                    "Ember",
                    u + sin(r) * 0.46,
                    6.22,
                    v + cos(r) * 0.46,
                    0.33,
                    rng.uniform(1.4, 2.27),
                    "cider" if j % 2 else "lemon",
                )
    for i in range(14):
        u = x + (i - 6.5) * 0.65
        box("Iron grille", u, 4.5, z, 0.24, 9, 0.29, "ink")
    for j in range(5):
        box("Reinforced straps", x, 0.85 + j * 1.65, z - 0.12, 9.77, 0.24, 0.38, "bark")
    box("Portcullis", x, 10, z, 11, 3.31, 4.86, "cairn", 0.14)
    for i in range(9):
        box("Merlon", x + (i - 4) * 1.23, 12.19, z - 1.66, 0.86, 1.27, 1.11, "cairn")
    ring("Crown", x, 10.44, z - 2.67, 1.35, 0.15, "gold", "vertical")
    diamond("House badge", x, 10.44, z - 2.67, 1.34, 2.41, 0.21, "rose")
    for i in range(48):
        a = rng.uniform(-0.94, 1.84)
        stone(
            1 + sin(a) * rng.uniform(6.8, 12.18),
            0,
            1.2 + cos(a) * rng.uniform(5.51, 12.13),
            rng.uniform(0.11, 1.11),
        )
    export("thornwall")


def bog():
    layer("Mirefen • lantern ferry")
    rng = Random(7443)
    glade(1275, "yew", "magic")
    box("Dark water", 2, 0.03, 27, 104, 0.041, 39, "sea")
    for i in range(29):
        x = rng.uniform(-16, 39)
        z = rng.uniform(13, 34)
        if abs(x - 6) < 7 and z < 25:
            continue
        h = rng.uniform(6, 15)
        branch(
            "Willow",
            [(x, 0, z, 0.71), (x - 1.21, h * 0.45, z, 0.64), (x + 0.71, h * 0.91, z, 0.31), (x, h, z, 0.23)],
            "walnut",
        )
        ball("Willow leaves", x, h, z, 3.61, 1.4, 3.13, "pine" if i % 2 else "sage", 9, 4)
        for j in range(10):
            a = tau * j / 10
            u = x + sin(a) * 2.85
            v = z + cos(a) * 2.63
            l = rng.uniform(2.12, 5.6)
            loft(
                "Draped willow",
                [
                    (u, h - l, v, 0.058, 0.061),
                    (u + 0.22, h - 0.65, v, 0.37, 0.37),
                    (u, h + 0.16, v, 0.29, 0.31),
                ],
                "sage" if j % 3 else "willow",
                5,
            )
    for s in (-1, 1):
        for i in range(24):
            x = 4.5 + s * (2.21 + i * 0.93)
            z = 7.48 + rng.uniform(-1.16, 1.22)
            stone(x, 0, z, rng.uniform(0.34, 0.98), "yew" if i % 3 else "sage")
            gem("Reeds", x, 0.76, z - 0.36, 0.143, 1.54, "willow")
    for i in range(11):
        box(
            "Duckboards",
            4.3 + i * 0.14,
            0.398,
            7.61 + i * 0.73,
            3.19,
            0.26,
            0.68,
            "grain" if i % 2 else "bark",
            0.06,
        )
    x, z = 6.11, 17.51
    cyl("Pilings", x, 1.16, z, 4.76, 2.34, "bark", 10)
    roost(x, 2.26, z, 2.83, 4.74, "plum", "sage", False)
    for j in range(11):
        a = j * tau / 11
        u = x + 4.63 * sin(a)
        v = z + 4.63 * cos(a)
        cyl("Fishing pole", u, 2.37, v, 0.146, 4.71, "bark", 7)
        lantern(u, 4.7, v, 0.36, "magic")
    for i in range(75):
        u = rng.uniform(-16, 25)
        v = rng.uniform(8.47, 24)
        cyl("Lotus pad", u, 0.076, v, rng.uniform(0.24, 0.81), 0.049, "yew", 9)
        if i % 4 == 0:
            gem("Lotus", u, 0.32, v, 0.34, 0.67, "blush")
    export("mirefen")
