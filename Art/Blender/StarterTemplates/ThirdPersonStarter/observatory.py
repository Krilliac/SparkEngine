"""Wayfinding instruments and the iris observatory. All distances in authored metres."""

from math import tau, sin, cos, pi
import random
from canvas import layer, make, co, export, ball, beam, box, cyl, panel, ring, gem, loft, diamond

rng = random.Random(5401)


def flare(name, x, y, z, r, tint):
    pts = []
    for i in range(8):
        a = tau * i / 8
        q = r * (0.237 if i % 2 else 1)
        pts.append((x + q * 0.69 * sin(a), y + q * cos(a)))
    panel(name, pts, z, r * 0.153, tint)


def iris(x, y, z, r):
    # Inset gradient with a pinwheel of bright rays. Visible from both sides.
    for i in range(7):
        q = r * (1 - i / 7)
        key = ["peacock", "teal", "water", "ice", "foam", "ivory", "light"][i]
        disc = cyl("Iris field", 0, 0, 0, q, 0.11 + i * 0.029, key, 48)
        disc.location = co(x, y, z)
        disc.rotation_euler[0] = pi / 2
    for side in (-1, 1):
        for i in range(10):
            a = i * tau / 10
            points = [
                (x + q * r * sin(a + d), y + q * r * cos(a + d))
                for q, d in ((0.224, 0.003), (0.519, 0.106), (0.914, 0.41), (0.847, 0.43), (0.577, 0.21))
            ]
            panel("Vortex", points, z + side * 0.164, 0.017, "foam" if i % 2 else "ice")
        for i in range(12):
            a = (i + 0.47) * tau / 12
            q = r * rng.uniform(0.496, 0.904)
            flare(
                "Starlight",
                x + q * sin(a),
                y + q * cos(a),
                z + side * 0.191,
                rng.uniform(0.064, 0.11),
                "white",
            )
        ring("Inner orbit", x, y, z + side * 0.18, r * 0.382, 0.022, "white", "wall", 36)
        diamond("North star", x, y, z + side * 0.209, 0.484, 0.97, 0.071, "honey")
        diamond("Inner flame", x, y, z + side * 0.252, 0.279, 0.612, 0.035, "light")


def cog(x, y, z, r, num):
    ring("Brass track", x, y, z, r, 0.087, "copper", "wall", 56)
    for j in range(num):
        a = tau * j / num
        r0, r1 = r + 0.04, r + (0.253 if j % 4 == 0 else 0.168)
        k = "honey" if j % 2 == 0 else "bone"
        beam(
            "Tooth",
            (x + sin(a) * r0, y + cos(a) * r0, z),
            (x + sin(a) * r1, y + cos(a) * r1, z),
            0.113,
            k,
            0.014,
        )


def base(x, z, w, h):
    for frac, dx, k in [
        (0, 1.0, "slate"),
        (0.25, 0.856, "stone"),
        (0.44, 0.788, "bone"),
        (0.68, 0.877, "copper"),
        (0.844, 0.941, "gold"),
    ]:
        height = next(end - frac for end in (0.25, 0.44, 0.68, 0.844, 1.0) if end > frac)
        box("Pedestal", x, (frac + height / 2) * h, z, w * dx, height * h, w * 0.823 * dx, k, 0.036)


layer("Amber route crystal")
for y, r, key in [(1.21, 0.444, "bronze"), (1.276, 0.458, "honey"), (1.322, 0.399, "shine")]:
    ring("Gimbal", 0, y, 0, r, 0.034, key, "flat", 20)
for i in range(4):
    a = i * pi / 2
    x, z = 0.45 * sin(a), 0.45 * cos(a)
    gem("Pivot", x, 1.272, z, 0.061, 0.198, "honey", 6)
    ball("Pin", x, 1.285, z, 0.047, 0.05, 0.047, "sun", 7, 4)
gem("Amber crystal", 0, 1.644, 0, 0.348, 1.12, "flame", 7)
for side in (-1, 1):
    gem("Reflected edge", 0.021, 1.655, 0.141 * side, 0.234, 0.949, "honey", 7)
    diamond("Heart", 0, 1.681, 0.36 * side, 0.25, 0.503, 0.021, "light")
for i in range(7):
    a = tau * i / 7
    flare("Mote", 0.518 * sin(a), rng.uniform(1.086, 2.1), 0.489 * cos(a), 0.075, "white")
export("amber", origin=(0, 0.15, 0), scale=(1.4,) * 3)

layer("The meridian iris")
iris(0, 2.28, 0, 1.808)
for r, t, key, z in [
    (1.85, 0.116, "light", 0),
    (2.02, 0.163, "peacock", 0),
    (2.175, 0.131, "bronze", 0),
    (2.125, 0.077, "gold", -0.127),
    (2.033, 0.052, "ice", -0.172),
]:
    ring("Iris rim", 0, 2.28, z, r, t, key, "wall", 64)
cog(0, 2.28, -0.057, 2.287, 40)
for side in (-1, 1):
    x = side * 2.51
    base(x, 0, 1.01, 0.54)
    loft(
        "Buttress",
        [
            (x, 0.48, 0, 0.447, 0.411),
            (x, 1.88, 0, 0.289, 0.271),
            (x, 3.01, 0, 0.293, 0.265),
            (x, 3.355, 0, 0.401, 0.412),
        ],
        "bone",
        8,
    )
    for y, r, h, key in [
        (0.67, 0.438, 0.177, "copper"),
        (1.683, 0.389, 0.096, "slate"),
        (2.978, 0.373, 0.195, "copper"),
        (3.334, 0.444, 0.137, "gold"),
    ]:
        cyl("Band", x, y, 0, r, h, key, 8)
    gem("Light", x, 3.648, 0, 0.213, 0.831, "water", 7)
    box("Glyph", x, 1.906, -0.317, 0.206, 1.443, 0.067, "peacock", 0.017)
    for j in range(3):
        diamond("Glyph", x, 2.483 - j * 0.228, -0.368, 0.131, 0.197, 0.04, "honey")
    beam("Spoke", (side * 0.671, 4.38, 0.006), (side * 2.51, 3.058, 0.003), 0.141, "bronze", 0.015)
    for j in range(3):
        points = [
            (0.23, 4.3 + j * 0.113),
            (1.391 + j * 0.243, 4.542 + j * 0.166),
            (2.132 + j * 0.18, 4.771 + j * 0.29),
            (1.387 + j * 0.18, 4.183 + j * 0.199),
            (0.89, 4.179 + j * 0.159),
        ]
        panel(
            "Wing",
            [(side * u, v) for u, v in points],
            -0.042 + j * 0.117,
            0.127,
            ["copper", "honey", "ivory"][j],
            0.018,
        )
    for i in range(5):
        a = pi / 8 * (i - 2)
        diamond("Jewel", side * 2.078 * cos(a), 2.28 + 2.078 * sin(a), -0.207, 0.109, 0.227, 0.059, "gold")
for i in range(4):
    box(
        "Threshold",
        0,
        0.063 + i * 0.089,
        -0.637 + i * 0.246,
        4.42 - i * 0.366,
        0.126 + i * 0.027,
        0.373,
        "stone" if i % 2 else "ivory",
        0.031,
    )
diamond("Zenith", 0, 4.73, -0.169, 0.983, 1.735, 0.223, "bronze", 0.035)
diamond("Sun", 0, 4.773, -0.301, 0.668, 1.223, 0.087, "honey")
diamond("True north", 0, 4.798, -0.366, 0.398, 0.782, 0.057, "light")
export("iris", scale=(4,) * 3)

layer("Trail markers")
cyl("Base", 0, -0.019, 0, 0.291, 0.162, "slate", 8, 0.012)
cyl("Collar", 0, 0.083, 0, 0.238, 0.078, "stone", 8, 0.009)
loft(
    "Obelisk",
    [(0, 0.111, 0, 0.178, 0.189), (0, 0.639, 0, 0.131, 0.147), (0, 0.707, 0, 0.19, 0.196)],
    "linen",
    7,
)
for y, r, h, k in [
    (0.269, 0.185, 0.084, "copper"),
    (0.639, 0.191, 0.047, "teal"),
    (0.729, 0.211, 0.075, "bronze"),
]:
    cyl("Band", 0, y, 0, r, h, k, 7)
cyl("Lamp", 0, 0.883, 0, 0.139, 0.263, "ice", 8)
cyl("Cap", 0, 1.038, 0, 0.21, 0.057, "honey", 8)
gem("Tip", 0, 1.123, 0, 0.115, 0.209, "copper")
export("lamp")


def windsail(x, z, y, sign, k):
    pts = [
        (x, y),
        (x + sign * 0.836, y + 0.126),
        (x + sign * 1.327, y - 0.026),
        (x + sign * 1.079, y - 0.23),
        (x + sign * 1.302, y - 0.47),
        (x + sign * 0.771, y - 0.352),
        (x, y - 0.488),
    ]
    panel("Wind vane", pts, z, 0.054, k, 0.011)
    for j in range(2):
        diamond(
            "Fletching", x + sign * (0.237 + j * 0.292), y - 0.18, z - 0.035, 0.141, 0.285, 0.041, "shine"
        )


def column(x, z, h, w):
    base(x, z, w * 1.632, 0.696)
    loft(
        "Limestone",
        [
            (x, 0.685, z, w * 0.674, w * 0.66),
            (x, h * 0.43, z, w * 0.564, w * 0.557),
            (x, h * 0.804, z, w * 0.498, w * 0.519),
            (x, h - 0.191, z, w * 0.596, w * 0.584),
        ],
        "bone",
        8,
    )
    box("Ceramic inset", x, h * 0.558, z - w * 0.515, w * 0.654, h * 0.571, 0.115, "peacock", 0.024)
    for j in range(4):
        diamond(
            "Rosette",
            x,
            h * 0.649 - j * 0.233,
            z - w * 0.59,
            w * 0.229,
            0.226,
            0.059,
            "honey" if j == 0 else "ice",
        )
    for y, r, key in [
        (0.809, 0.74, "bronze"),
        (h * 0.774, 0.618, "stone"),
        (h * 0.871, 0.672, "honey"),
        (h - 0.151, 0.799, "bone"),
    ]:
        cyl("Belt", x, y, z, w * r, 0.184, key, 8, 0.014)
    box("Crown", x, h, z, w * 1.663, 0.237, w * 1.563, "slate", 0.037)


for west in (True, False):
    layer("West arcade" if west else "East gallery")
    sign = -1 if west else 1
    pigment = "blue" if west else "red"
    height = 4.621 if west else 4.572
    for i in (-1, 1):
        x = i * 1.327
        h = height + (0.209 if i == sign else 0)
        column(x, 0, h, 0.84)
        if i == sign:
            for frac, w, tint in [(0, 1.246, "stone"), (0.259, 1.018, "peacock"), (0.482, 0.723, "honey")]:
                box("Drum", x, h + 0.221 + frac, 0, w, 0.264, w, tint, 0.033)
            cyl("Mast", x, h + 1.184, 0, 0.064, 1.104, "copper", 8)
            windsail(x, 0, h + 1.521, sign, pigment)
            ball("Finial", x, h + 1.729, 0, 0.111, 0.137, 0.111, "shine", 7, 5)
        else:
            gem("Crystal finial", x, h + 0.345, 0, 0.22, 0.632, "water")
    for i in range(13):
        a = i * pi / 13 + 0.012
        b = (i + 1) * pi / 13 - 0.012
        r = 1.056
        R = 1.478
        pts = [(rr * cos(q), height - 0.938 + rr * sin(q)) for rr, q in ((r, a), (r, b), (R, b), (R, a))]
        panel("Arch stone", pts, 0, 0.812, "ivory" if i % 2 else "stone", 0.026)
    for i in (-1, 1):
        box("Truss", i * 0.936, height - 0.172, -0.259, 0.744, 0.342, 0.533, "copper", 0.033)
        beam(
            "Brace",
            (i * 0.591, height + 0.172, -0.152),
            (i * 1.458, height - 0.803, -0.151),
            0.191,
            "oak",
            0.025,
        )
    diamond("Arch seal", 0, height + 0.406, -0.419, 0.483, 0.886, 0.194, "bronze", 0.021)
    diamond("Tile", 0, height + 0.406, -0.539, 0.291, 0.527, 0.078, pigment)
    beam("Cord", (-1.155, height - 0.107, 0), (1.155, height - 0.107, 0), 0.041, "umber")
    for i in range(7):
        x = (i - 3) * 0.314
        y = height - 0.103
        panel(
            "Banner",
            [(x - 0.134, y), (x + 0.134, y), (x + 0.127, y - 0.57), (x, y - 0.716), (x - 0.127, y - 0.57)],
            0,
            0.048,
            pigment if i % 2 else "linen",
        )
    # The two ruined gateways now shelter survey desks. No false passage under a solid arch.
    box("Map desk", 0, 0.491, 0, 1.834, 0.982, 0.742, "oak", 0.044)
    box("Counter", 0, 1.017, -0.045, 1.923, 0.155, 0.961, "copper", 0.031)
    for i in range(7):
        box("Cabinet trim", (i - 3) * 0.229, 0.49, -0.393, 0.193, 0.788, 0.047, "buff" if i % 2 else "bronze")
    if west:
        mapboard = box("Chart", 0, 1.452, -0.018, 1.513, 0.887, 0.109, "linen", 0.018)
        for dx in (-0.74, 0.74):
            box("Frame", dx, 1.458, -0.076, 0.074, 0.939, 0.098, "peacock")
        for j in range(5):
            xx = (j - 2) * 0.26
            diamond(
                "Summit",
                xx,
                1.379 + 0.081 * (j % 2),
                -0.081,
                0.335,
                0.46 - 0.021 * j,
                0.048,
                "teal" if j % 2 else "cobalt",
            )
        ball("Rising sun", -0.327, 1.703, -0.107, 0.087, 0.092, 0.033, "flame", 7, 4)
        box("Rail", 0, 1.936, -0.037, 1.584, 0.09, 0.147, "honey")
    else:
        ring("Instrument", 0, 1.764, 0, 0.594, 0.084, "copper", "wall", 21)
        ring("Altitude", 0, 1.764, 0, 0.514, 0.029, "honey", "wall", 21)
        gem("North needle", 0, 1.764, 0, 0.132, 0.71, "water")
        for side in (-1, 1):
            beam("Strut", (side * 0.32, 1.081, 0), (side * 0.518, 1.442, 0), 0.054, "slate")
        beam("Axis", (-0.576, 1.764, 0), (0.576, 1.764, 0), 0.043, "gold")
    for i in range(12):
        x = sign * rng.uniform(1.682, 2.271)
        ball(
            "Ruin stone",
            x,
            rng.uniform(0.082, 0.224),
            rng.uniform(-0.684, 0.629),
            rng.uniform(0.142, 0.426),
            rng.uniform(0.193, 0.462),
            0.348,
            "slate" if i % 2 else "stone",
            7,
            4,
        )
    export("west" if west else "east", scale=((2.5 if west else 2.7),) * 3)

layer("Tour beacon")
base(0, 0, 1.234, 0.548)
cyl("Socket", 0, 0.642, 0, 0.366, 0.188, "peacock", 10)
ring("Compass", 0, 0.734, 0, 0.444, 0.036, "honey")
export("plinth")
layer("Tour meridian")
ring("Heading", 0, 0.68, 0, 0.566, 0.049, "bronze", "wall", 24)
ring("Sun track", 0, 0.68, 0, 0.469, 0.029, "gold", "wall", 24)
gem("Azimuth", 0, 0.68, 0, 0.199, 0.594, "ice", 8)
for x in (-0.523, 0.523):
    diamond("Pin", x, 0.68, 0, 0.165, 0.165, 0.209, "shine")
cyl("Support", 0, 0.089, 0, 0.097, 0.178, "gold", 8)
export("instrument")
layer("Tour shelter")
for sign in (-1, 1):
    for z in (-0.619, 0.619):
        x = sign * 1.197
        cyl("Post", x, 1.113, z, 0.081, 2.226, "oak", 8)
        for yy in (0.126, 1.933, 2.162):
            cyl("Join", x, yy, z, 0.111, 0.123, "honey", 8)
    for i in range(7):
        roof = box(
            "Canvas",
            sign * 0.693,
            2.273,
            -0.963 + i * 0.321,
            1.596,
            0.094,
            0.321,
            "linen" if i % 2 else "red",
        )
        roof.rotation_euler[1] = -sign * 0.431
    box("Bench", sign * 0.567, 0.322, 0.412, 0.932, 0.178, 0.414, "oak", 0.016)
    for j in (-1, 1):
        box("Foot", sign * 0.567 + j * 0.362, 0.122, 0.412, 0.165, 0.244, 0.414, "umber")
box("Ridge", 0, 2.569, 0, 0.174, 0.091, 2.321, "bronze")
export("shelter")
