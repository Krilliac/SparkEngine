"""The cider road. Buildings, traceable landmarks and the three staffed tour sets."""

import math
from math import sin, cos, tau, pi
import random as rng
import canvas
from canvas import layer, export, box, beam, ball, cyl, ring, loft, gem, panel, diamond, donor
from author_io import dump

rng.seed(8419)
solids = []


def place(name, func, *args):
    start = len(canvas.collection.objects)
    func(*args)
    canvas.bpy.context.view_layer.update()
    points = []
    for ob in list(canvas.collection.objects)[start:]:
        for vertex in ob.data.vertices:
            p = ob.matrix_world @ vertex.co
            points.append((-p.x, p.z, p.y))

    def limits(rows):
        return [round(f(row), 4) for f in (min, max) for row in zip(*rows)]

    solids.append(
        dict(
            label=name,
            assembly=canvas.collection.name,
            whole=limits(points),
            foot=limits([p for p in points if p[1] <= 2.3]),
        )
    )


def light(x, y, z):
    box("Amber", x, y, z, 0.224, 0.353, 0.213, "lit", 0.014)
    for step in (-1, 1):
        box("Cap", x, y + step * 0.195, z, 0.295, 0.057, 0.277, "brass", 0.012)
        box("Post", x + step * 0.119, y, z - 0.095, 0.031, 0.34, 0.031, "plank")
    cyl("Lantern roof", x, y + 0.257, z, 0.158, 0.074, "gold", 6)


def tree(x, z, h, kind):
    palettes = [
        ("russet", "redleaf", "apricot", "flame"),
        ("fern", "moss", "lime", "grass"),
        ("brick", "berry", "rose", "apricot"),
        ("pine", "tarn", "moss", "fern"),
    ]
    shades = palettes[kind]
    drift = rng.choice([-1, 1]) * 0.071 * h
    loft(
        "Cider bark",
        [
            (x, 0, z, h * 0.106, h * 0.09),
            (x - drift * 0.53, h * 0.21, z, h * 0.054, h * 0.066),
            (x + drift * 0.59, h * 0.463, z, h * 0.041, h * 0.037),
            (x + drift, h * 0.828, z, h * 0.011, h * 0.012),
        ],
        "beam",
        7,
    )
    for j in range(7):
        a = tau * j / 7
        r = h * rng.uniform(0.149, 0.298)
        xx = x + r * sin(a)
        zz = z + r * cos(a)
        y = h * rng.uniform(0.51, 0.744)
        beam("Bough", (x, h * 0.35, z), (xx, y, zz), h * 0.058, "bark")
        ball("Foliage", xx, y, zz, h * 0.174, h * 0.181, h * 0.2, shades[j % 3], 7, 4)
        ball(
            "Sunlit leaves",
            xx + h * 0.032,
            y + h * 0.12,
            zz - h * 0.03,
            h * 0.101,
            h * 0.104,
            h * 0.109,
            shades[2 + j % 2],
            7,
            3,
        )
        if kind in (0, 1):
            for k in range(3):
                ball(
                    "Fruit",
                    xx + 0.234 * k - 0.176,
                    y - 0.043 * k,
                    zz - h * 0.167,
                    0.077,
                    0.093,
                    0.073,
                    "ruby" if k != 1 else "honey",
                    6,
                    3,
                )
    ball("Leaf crown", x + drift, h * 0.818, z, h * 0.222, h * 0.208, h * 0.2, shades[2], 8, 4)
    for j in range(5):
        a = j * tau / 5
        ball(
            "Hedge",
            x + h * 0.112 * sin(a),
            h * 0.052,
            z + h * 0.116 * cos(a),
            h * 0.099,
            h * 0.086,
            h * 0.102,
            "moss" if j % 2 else "fern",
            7,
            3,
        )


def window(x, y, z, k):
    box("Window", x, y, z, 0.65, 0.793, 0.097, "beam", 0.015)
    box("Glow", x, y, z - 0.054, 0.561, 0.677, 0.068, "flame")
    for i in [-1, 1]:
        box("Shutter", x + i * 0.449, y, z - 0.046, 0.196, 0.748, 0.082, k, 0.011)
        box("Light bar", x + i * 0.096, y, z - 0.097, 0.034, 0.709, 0.039, "plank")
    box("Lintel", x, y + 0.454, z - 0.044, 0.844, 0.088, 0.22, "oak")
    box("Crossbar", x, y, z - 0.097, 0.591, 0.037, 0.049, "plank")
    box("Window box", x, y - 0.421, z - 0.124, 0.811, 0.145, 0.275, "plank", 0.014)
    for i in range(5):
        ball(
            "Herbs",
            x + 0.144 * i - 0.287,
            y - 0.288,
            z - 0.156,
            0.125,
            0.089,
            0.134,
            "fern" if i % 2 else "lime",
            6,
            3,
        )
        ball(
            "Flower",
            x + 0.144 * i - 0.287,
            y - 0.236,
            z - 0.255,
            0.055,
            0.057,
            0.059,
            ("pearl", "poppy", "flame")[i % 3],
            6,
            3,
        )


def cottage(x, z, w, h, k, kk, style):
    d = w * 0.855
    front = z - d / 2
    box("Foundation", x, 0.191, z, w + 0.119, 0.382, d + 0.11, "slate", 0.049)
    box("Lower storey", x, 1.177, z, w, 1.768, d, "plaster")
    box("Overhang", x, 2.067, z, w + 0.382, 0.191, d + 0.281, "beam", 0.029)
    box("Upper storey", x, (h + 2.109) * 0.5, z, w + 0.236, h - 2.109, d + 0.135, "china")
    rise = w * 0.472
    panel(
        "Gable",
        [(x - w * 0.5 - 0.102, h - 0.009), (x + w * 0.5 + 0.102, h - 0.009), (x, h + rise)],
        z,
        d + 0.113,
        "plaster",
    )
    for side in (-1, 1):
        for j in (-1, 1):
            box(
                "Corner post",
                x + side * (w / 2 - 0.047),
                h * 0.49,
                z + j * (d / 2 - 0.013),
                0.217,
                h,
                0.253,
                "beam",
            )
        box(
            "Gable post",
            x + side * w * 0.213,
            (h + 2.09) * 0.5,
            front - 0.107,
            0.116,
            h - 2.002,
            0.129,
            "plank",
        )
        beam(
            "Gable truss",
            (x, h + rise, front - 0.16),
            (x + side * (w * 0.5 + 0.152), h - 0.081, front - 0.16),
            0.131,
            "plank",
        )
        beam(
            "Gable brace",
            (x + side * w * 0.22, h - 0.016, front - 0.138),
            (x + side * w * 0.46, 2.239, front - 0.135),
            0.109,
            "plank",
        )
        for i in range(9):
            frac = (i + 0.50) / 9
            xx = x + side * frac * (w * 0.5 + 0.442)
            yy = h + rise + 0.145 - frac * (rise + 0.311)
            slope = math.atan2(rise + 0.311, w * 0.5 + 0.442)
            width = math.hypot(rise + 0.311, w * 0.5 + 0.442) / 9
            roof = box("Shingle", xx, yy, z, width, 0.121, d + 0.951, kk if i % 3 == 2 else k, 0.012)
            roof.rotation_euler[1] = -side * slope
        beam(
            "Bargeboard",
            (x, h + rise + 0.22, front - 0.504),
            (x + side * (w / 2 + 0.475), h - 0.16, front - 0.504),
            0.134,
            "beam",
        )
        box("Eaves", x + side * (w / 2 + 0.38), h - 0.116, z, 0.168, 0.178, d + 1.096, "oak", 0.021)
        window(x + side * w * 0.282, 1.184, front - 0.057, kk)
        window(x + side * w * 0.215, 2.834, front - 0.145, k)
        for i in range(3):
            box(
                "Timber", x + side * (w * 0.5 + 0.032), 1.17, z + (i - 1) * 1.061, 0.106, 1.719, 0.089, "beam"
            )
        beam(
            "Diagonal brace",
            (x + side * (w * 0.5 + 0.027), 0.43, z + 1.06),
            (x + side * (w * 0.5 + 0.027), 1.89, z),
            0.114,
            "beam",
        )
        beam(
            "Diagonal brace",
            (x + side * (w * 0.5 + 0.027), 0.43, z - 1.06),
            (x + side * (w * 0.5 + 0.027), 1.89, z),
            0.114,
            "beam",
        )
        for i in range(2):
            box(
                "Side frame",
                x + side * (w * 0.5 + 0.141),
                2.826,
                z - 0.68 + i * 1.477,
                0.113,
                0.894,
                0.741,
                "beam",
            )
            box(
                "Side light",
                x + side * (w * 0.5 + 0.201),
                2.858,
                z - 0.68 + i * 1.477,
                0.012,
                0.68,
                0.586,
                "wheat",
            )
            box(
                "Side bar",
                x + side * (w * 0.5 + 0.213),
                2.858,
                z - 0.68 + i * 1.477,
                0.014,
                0.73,
                0.064,
                "oak",
            )
    box("Ridge", x, h + rise + 0.171, z, 0.188, 0.181, d + 1.061, kk, 0.018)
    box("Bound", x, h, front - 0.127, w + 0.271, 0.119, 0.114, "beam")
    box("Gable centre", x, h + rise * 0.471, front - 0.135, 0.141, rise * 0.991, 0.16, "beam")
    diamond("Cider sign", x, h + 0.589, front - 0.247, 0.718, 0.817, 0.112, k, 0.019)
    diamond("Cider light", x, h + 0.582, front - 0.316, 0.451, 0.524, 0.065, "wheat")
    for j in range(4):
        box(
            "Plank door",
            x - 0.32 + 0.215 * j,
            0.845,
            front - 0.083,
            0.208,
            1.69,
            0.144,
            "plank" if j % 2 else "oak",
        )
    box("Door beam", x, 1.757, front - 0.184, 1.186, 0.149, 0.284, "beam", 0.022)
    box("Threshold", x, 0.104, front - 0.216, 1.304, 0.208, 0.527, "porch", 0.022)
    for j in (-1, 1):
        box("Door frame", x + j * 0.511, 0.918, front - 0.146, 0.143, 1.814, 0.214, "beam")
    ring("Latch", x + 0.201, 0.858, front - 0.18, 0.083, 0.027, "gold", "wall", 12)
    light(x - 0.696, 1.585, front - 0.273)
    box("Chimney", x + w * 0.296, h + rise - 0.558, z + 0.557, 0.538, 2.101, 0.573, "tile")
    box("Cowl", x + w * 0.296, h + rise + 0.499, z + 0.557, 0.679, 0.189, 0.678, "plank")
    if style:
        beam("Spit", (x + 1.019, 2.231, front), (x + 1.019, 2.242, front - 0.928), 0.077, "beam")
        box("Hanging sign", x + 1.019, 1.877, front - 0.761, 0.574, 0.548, 0.095, "oak", 0.023)
        diamond("Lantern sign", x + 1.019, 1.89, front - 0.829, 0.381, 0.44, 0.064, "wheat")


def booth(x, z, colour):
    for s in [-1, 1]:
        box("Leg", x + s * 1.207, 1.09, z, 0.131, 2.181, 0.149, "beam")
        beam("Brace", (x + s * 1.214, 1.271, z), (x + s * 0.626, 2.061, z), 0.097, "beam")
    for j in range(9):
        px = x - 0.32 * 4 + 0.32 * j
        tile = colour if j % 2 == 0 else "pearl"
        awning = box("Striped canvas", px, 1.996, z - 0.02, 0.321, 0.09, 1.7, tile)
        awning.rotation_euler[0] = 0.219
        box("Valance", px, 1.733, z - 0.832, 0.32, 0.213, 0.082, tile, 0.021)
    box("Counter", x, 0.464, z - 0.27, 2.436, 0.927, 0.834, "plank", 0.028)
    for i in range(6):
        box("Slat", x - 0.997 + i * 0.397, 0.427, z - 0.703, 0.343, 0.823, 0.041, "oak")
    for j in range(3):
        box("Tray", x - 0.744 + j * 0.744, 0.933, z - 0.329, 0.697, 0.182, 0.618, "honey", 0.015)
        for k in range(5):
            xx = x - 0.938 + j * 0.744 + 0.094 * k
            ball(
                "Apple",
                xx,
                1.067 + 0.036 * (k % 2),
                z - 0.437 + 0.101 * (k % 2),
                0.115,
                0.137,
                0.142,
                ["lime", "poppy", "flame"][j],
                6,
                4,
            )
    light(x - 1.167, 1.377, z - 0.427)


def strings(a, b, y, z, n):
    # The cord and pennants affect the boom without closing the street below.
    solids.append(
        dict(
            label="Bunting",
            assembly=canvas.collection.name,
            whole=[a, y - 0.9, z - 0.046, b, y + 0.06, z + 0.046],
            foot=None,
        )
    )
    for anchor in (a, b):
        place("Bunting post", box, "Oak pole", anchor, y / 2, z, 0.091, y + 0.16, 0.091, "plank", 0.012)
        ball("Gilt finial", anchor, y + 0.137, z, 0.116, 0.151, 0.116, "gold", 6, 4)
    point = lambda u: (a + (b - a) * u, y - 1.93 * u * (1 - u), z)
    for i in range(n):
        x0, y0, _ = point(i / n)
        x1, y1, _ = point((i + 1) / n)
        beam("Braid", (x0, y0, z), (x1, y1, z), 0.027, "beam")
        panel(
            "Pennant",
            [(x0 + 0.046, y0), (x1 - 0.046, y1), ((x0 + x1) / 2, (y0 + y1) / 2 - 0.367)],
            z,
            0.032,
            ["brick", "gold", "teal", "paper"][i % 4],
        )


layer("West orchard")
place("Orchard house", cottage, -7.7, 4.58, 4.077, 3.642, "roof", "teal", 1)
place("Amber tree", tree, -5.741, 0.12, 4.266, 0)
place("West apple", tree, -10.288, 0.682, 6.144, 3)
place("Harvest sign", donor, "quest_signpost", -4.596, 0, 2.637, 0.89, 145)
place("Wishing well", donor, "village_well", -2.213, 0, 5.704, 0.816, 184)
place("Store", donor, "village_cottage", -9.565, 0, 10.716, 1.193, 153, {"RPG_thatch": "rose"})
place("Golden tree", tree, -6.821, 7.358, 5.483, 1)
place("West barrel", donor, "barrel", -5.861, 0, 1.965, 0.92, 151)
place("Honey tent", booth, -9.186, -4.271, "teal")
place("Cider grove", tree, -14.16, -6.81, 6.71, 0)
place("Pear grove", tree, -12.88, -14.64, 5.12, 1)
place("Mill lane", donor, "village_cottage", -18, 0, -0.93, 1.56, 121)
export("orchard", origin=(-7.2, 0, 4.5))

layer("East orchard")
place("Baker", cottage, 8.953, 5.536, 4.475, 3.612, "tile", "brick", 0)
place("Bright tree", tree, 6.921, 0.267, 4.191, 1)
place("Rowan", tree, 11.435, 1.891, 6.372, 2)
place("Spice tent", booth, 4.103, 7.955, "brick")
place("Golden apple", tree, 7.992, 10.43, 6.481, 0)
place("East barrel", donor, "barrel", 6.253, 0, 3.056, 0.853, 169)
place("Wayside", donor, "rpg_sunspire_gazebo", 14.9, 0, 8.275, 0.86, 199)
place("Gathering", tree, 16.88, -3.94, 6.735, 1)
place("Beech", tree, 13.242, -12.76, 5.93, 0)
place("Smithy", donor, "village_cottage", 11.5, 0, -5.42, 1.591, 224)
place("East tent", booth, 11.39, -10.05, "tile")
export("bakery", origin=(7.2, 0, 4))

layer("High street")
place("Inn", cottage, -2.886, 12.56, 3.956, 3.558, "brick", "rose", 1)
place(
    "Harvest mill",
    donor,
    "rpg_harvest_windmill",
    2.14,
    0,
    14.461,
    0.707,
    189,
    {"RPG_thatch": "wheat", "RPG_flame": "brick", "RPG_stone": "plaster", "RPG_iron": "tile"},
)
place(
    "Citadel",
    donor,
    "rpg_citadel_gatehouse",
    -6.738,
    0,
    20.31,
    0.883,
    180,
    {"RPG_stone": "pewter", "RPG_iron": "slate", "RPG_flame": "brick"},
)
place("Millside", tree, 4.956, 12.421, 4.145, 1)
place("Copper tree", tree, -1.347, 8.728, 3.83, 2)
place("Cellar", donor, "village_cottage", 8.769, 0, 17.887, 1.403, 188, {"RPG_thatch": "teal"})
place("Malt", donor, "barrel", -1.726, 0, 9.911, 0.828, 146)
place("Orchard tent", booth, -4.651, 8.593, "teal")
place("Waysign", donor, "quest_signpost", 2.166, 0, 6.651, 0.759, 186)
place("Hearth", donor, "hearth_brazier", -3.569, 0, 5.854, 0.847, 166)
place("Back road", donor, "village_cottage", -15.273, 0, 16.584, 1.31, 148)
place("Watch lodge", donor, "village_cottage", 18.161, 0, 15.714, 1.51, 231)
strings(-5.95, -0.812, 3.686, 7.273, 13)
strings(2.04, 6.19, 3.945, 7.357, 11)
dump(canvas.out / "footprints.json", solids)

main = canvas.collection
layer("Tour fruit stall")
booth(0, 0, "brick")
export("stall")
layer("Tour shrine")
donor("oath_altar", 0, 0, 0, 1, 180)
cyl("Votive socket", 0, 1.07, 0, 0.391, 0.09, "brass", 12, 0.009)
export("altar")
layer("Tour shelter")
donor("village_cottage", 0, 0, 0, 1, 180, {"RPG_thatch": "teal"})
export("shelter")
