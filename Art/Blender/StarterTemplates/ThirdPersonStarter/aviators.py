"""The Kestrel survey, with an expedition pack that stays readable from the chase camera."""

from math import pi, tau, sin, cos
from canvas import layer, export, ball, beam, box, cyl, panel, ring, gem, loft, diamond, make, co


def wing(x, y, z, side, size, tint):
    for i in range(3):
        points = [
            (0.05, 0.01 - i * 0.059),
            (0.213, 0.098 - i * 0.069),
            (0.308 - i * 0.03, 0.154 - i * 0.094),
            (0.222 - i * 0.031, 0.049 - i * 0.082),
            (0.052, -0.038 - i * 0.071),
        ]
        panel(
            "Flight feather",
            [(x + dx * size * side, y + dy * size) for dx, dy in points],
            z,
            0.038 * size,
            tint,
            0.004,
        )


def compass(x, y, z, s, side=1):
    # Gold instrument with two nested bezels and a split compass needle.
    for radius, depth, key in ((0.216, 0.013, "copper"), (0.193, 0.028, "gold"), (0.171, 0.042, "navy")):
        obj = cyl("Nav dial", 0, 0, 0, radius * s, 0.029 * s, key, 24)
        obj.location = co(x, y, z + depth * s * side)
        obj.rotation_euler[0] = pi / 2
    ring("Bezel", x, y, z + 0.061 * s * side, 0.169 * s, 0.017 * s, "shine", "wall", 24)
    for i in range(8):
        a = tau * i / 8
        diamond(
            "Index",
            x + sin(a) * s * 0.129,
            y + cos(a) * s * 0.129,
            z + 0.067 * s * side,
            0.02 * s,
            0.034 * s,
            0.024 * s,
            "bone",
        )
    for sign in (-1, 1):
        panel(
            "Needle",
            [
                (x - 0.047 * s, y + 0.013 * s),
                (x + 0.047 * s, y - 0.013 * s),
                (x + sign * 0.053 * s, y + sign * 0.151 * s),
            ],
            z + 0.078 * s * side,
            0.024 * s,
            "scarlet" if sign > 0 else "ice",
        )
    ball("Pivot", x, y, z + 0.087 * s * side, 0.028 * s, 0.028 * s, 0.028 * s, "gold", 8, 4)


def torso(lead, jacket, neck, belt, skin):
    cyl("Ground contact", 0, 0.002, 0, 0.344, 0.004, "slate", 18)
    cyl("Contact centre", 0, 0.005, 0, 0.279, 0.004, "dusk", 18)
    for side in (-1, 1):
        x = 0.158 * side
        z = 0.104 * side
        box("Tread", x, 0.042, z + 0.061, 0.206, 0.084, 0.359, "ink", 0.022)
        box("Boot", x, 0.132, z + 0.043, 0.212, 0.15, 0.331, "leather", 0.034)
        box("Spat", x, 0.132, z + 0.202, 0.197, 0.098, 0.08, "copper", 0.023)
        for i in range(3):
            box("Grip", x, 0.031, z - 0.04 + 0.077 * i, 0.214, 0.031, 0.041, "coal")
        beam("Calf", (x, 0.145, z), (x + 0.026 * side, 0.474, z - 0.027), 0.182, "umber", 0.023)
        for yy, radius, key in (
            (0.245, 0.118, "copper"),
            (0.278, 0.12, "bronze"),
            (0.375, 0.122, "bone"),
            (0.406, 0.124, "linen"),
        ):
            cyl("Boot band", x + 0.012 * side, yy, z - 0.015, radius, 0.037, key, 9, 0.005)
        box("Buckle", x + 0.012 * side, 0.251, z + 0.096, 0.094, 0.052, 0.021, "gold")
        beam("Breeches", (x + 0.021 * side, 0.433, z - 0.015), (side * 0.11, 0.829, 0), 0.201, "navy", 0.035)
        ball("Kneecap", x + 0.022 * side, 0.471, z + 0.05, 0.095, 0.086, 0.116, "slate", 8, 4)
        beam(
            "Shoulder strap",
            (side * 0.198, 1.25, -0.178),
            (side * 0.204, 1.241, 0.193),
            0.067,
            "leather",
            0.012,
        )
        beam("Harness", (side * 0.197, 1.254, 0.197), (side * 0.166, 0.849, 0.17), 0.054, "oak", 0.009)
        box("Buckle", side * 0.19, 1.087, 0.214, 0.081, 0.065, 0.037, "honey", 0.008)
        lower = (side * 0.411, 0.826, 0.141 if lead else 0.066)
        elbow = (side * 0.396, 1.001, -0.013)
        beam("Upper sleeve", (side * 0.264, 1.169, 0.005), elbow, 0.218, jacket, 0.031)
        ball("Shoulder", side * 0.283, 1.183, 0, 0.141, 0.106, 0.173, belt, 9, 4)
        ball("Sleeve seam", *elbow, 0.121, 0.105, 0.129, jacket, 8, 4)
        beam("Glove", elbow, lower, 0.185, "umber", 0.019)
        cyl("Cuff", side * 0.411, 0.929, lower[2] * 0.45, 0.117, 0.074, "oak", 9, 0.009)
        cyl("Wristband", side * 0.411, 0.914, lower[2] * 0.55, 0.12, 0.033, "gold", 9)
        ball("Mitten", *lower, 0.092, 0.109, 0.113, "leather", 8, 5)
        ball(
            "Thumb",
            lower[0] - side * 0.06,
            lower[1] + 0.013,
            lower[2] + 0.064,
            0.054,
            0.052,
            0.068,
            "buff",
            7,
            4,
        )
    loft(
        "Flight coat",
        [
            (0, 0.63, 0, 0.36, 0.247),
            (0, 0.862, 0, 0.267, 0.206),
            (0, 1.18, -0.028, 0.336, 0.23),
            (0, 1.283, 0, 0.23, 0.149),
        ],
        jacket,
        10,
    )
    loft("Facings", [(0, 0.637, 0, 0.361, 0.252), (0, 0.687, 0, 0.353, 0.249)], belt, 10)
    cyl("Belt", 0, 0.833, 0, 0.28, 0.085, "umber", 11)
    box("Clasp", 0, 0.829, 0.274, 0.151, 0.091, 0.037, "gold", 0.011)
    for side in (-1, 1):
        box("Travel pouch", 0.264 * side, 0.774, 0.114, 0.126, 0.172, 0.194, "oak", 0.019)
        box("Flap", 0.266 * side, 0.804, 0.216, 0.119, 0.089, 0.017, "buff")
        ball("Snap", 0.261 * side, 0.788, 0.224, 0.021, 0.021, 0.014, "shine", 6, 3)
    for i in range(3):
        diamond("Button", 0, 0.952 + i * 0.087, 0.198, 0.037, 0.047, 0.03, "gold")
    cyl("Collar", 0, 1.332, 0, 0.156, 0.201, skin, 10)
    for yy, r, key in [(1.274, 0.291, neck), (1.331, 0.267, neck), (1.373, 0.23, belt)]:
        cyl("Scarf", 0, yy, -0.009, r, 0.088, key, 11, 0.012)


def face(hair, skin, hat):
    ball("Hair silhouette", 0, 1.613, -0.047, 0.286, 0.305, 0.242, hair, 12, 7)
    ball("Face", 0, 1.559, 0.065, 0.255, 0.245, 0.23, skin, 12, 7)
    ball("Nose", 0, 1.516, 0.294, 0.035, 0.041, 0.036, "warm", 8, 4)
    for sign in (-1, 1):
        ball("Ear", sign * 0.235, 1.531, 0.038, 0.059, 0.095, 0.068, skin, 7, 4)
        box("Eye", sign * 0.099, 1.563, 0.277, 0.047, 0.074, 0.022, "ink", 0.009)
        box("Highlight", sign * 0.099 + 0.005, 1.582, 0.291, 0.014, 0.016, 0.009, "white")
        beam("Brow", (sign * 0.059, 1.614, 0.281), (sign * 0.161, 1.636, 0.244), 0.026, hair)
        ball("Cheek", sign * 0.173, 1.515, 0.239, 0.041, 0.022, 0.016, "blush", 7, 4)
        beam("Smile", (0, 1.463, 0.277), (sign * 0.047, 1.472, 0.269), 0.014, "umber")
        for j in range(2):
            x = 0.178 + 0.041 * j
            loft(
                "Wind swept fringe",
                [
                    (sign * x, 1.622 - 0.129 * j, 0.217 - 0.073 * j, 0.008, 0.011),
                    (sign * x, 1.69, 0.162 - 0.061 * j, 0.089, 0.104),
                    (sign * 0.081, 1.795, 0.101, 0.127, 0.106),
                ],
                hair,
                8,
            )
        if hat:
            diamond("Earring", sign * 0.268, 1.425, 0.078, 0.047, 0.127, 0.041, "gold")
    for j in range(7):
        a = tau * (j - 3) / 16
        x, z = 0.231 * sin(a), -0.235 * cos(a)
        loft(
            "Wind blown locks",
            [
                (x - 0.021, 1.394 + 0.031 * (j % 3), z - 0.044, 0.017, 0.018),
                (x + 0.023, 1.577, z, 0.089, 0.086),
                (x + 0.051, 1.756, z + 0.04, 0.112, 0.078),
            ],
            hair if j % 2 else "high",
            7,
        )


def goggles(y):
    cyl("Goggle strap", 0, y, -0.014, 0.301, 0.073, "leather", 12)
    for side in (-1, 1):
        x = side * 0.126
        for z, r, key in (
            (0.219, 0.128, "bronze"),
            (0.247, 0.114, "gold"),
            (0.273, 0.094, "peacock"),
            (0.289, 0.073, "teal"),
        ):
            obj = cyl("Flight lens", 0, 0, 0, r, 0.034, key, 14, 0.008)
            obj.location = co(x, y, z)
            obj.rotation_euler[0] = pi / 2
        beam("Specular slash", (x - 0.051, y + 0.005, 0.311), (x - 0.007, y + 0.051, 0.312), 0.017, "ice")
        box("Temple", side * 0.274, y, 0.128, 0.062, 0.07, 0.071, "copper", 0.012)
    box("Bridge", 0, y, 0.263, 0.051, 0.063, 0.067, "honey", 0.009)


def expedition_pack():
    box("Pack", 0, 1.021, -0.292, 0.558, 0.61, 0.311, "bronze", 0.056)
    box("Folded canvas", 0, 1.028, -0.443, 0.505, 0.517, 0.079, "oak", 0.034)
    box("Protective flap", 0, 1.172, -0.489, 0.527, 0.225, 0.081, "buff", 0.031)
    for side in (-1, 1):
        box("Vertical strap", side * 0.195, 1.001, -0.527, 0.054, 0.547, 0.056, "leather", 0.01)
        box("Buckle", side * 0.194, 0.886, -0.553, 0.078, 0.079, 0.027, "gold", 0.006)
        wing(0, 1.068, -0.536, side, 0.981, "honey")
    compass(0, 1.053, -0.534, 0.875, -1)
    beam("Rolled map", (-0.331, 1.308, -0.326), (0.331, 1.308, -0.326), 0.157, "linen", 0.032)
    for side in (-1, 1):
        box("Map loop", side * 0.179, 1.308, -0.327, 0.051, 0.186, 0.183, "leather", 0.015)
        box("Brass fitting", side * 0.179, 1.306, -0.424, 0.045, 0.052, 0.024, "gold")
    beam("Spyglass", (0.341, 0.83, -0.226), (0.339, 1.326, -0.287), 0.102, "copper", 0.016)
    for y in [0.891, 1.23, 1.296]:
        cyl("Fitting", 0.336, y, -0.279, 0.082, 0.034, "gold", 9)
    ball("Flask", -0.338, 0.859, -0.285, 0.103, 0.132, 0.09, "blue", 8, 5)
    cyl("Stopper", -0.339, 0.983, -0.284, 0.058, 0.079, "honey", 8)


def windsock():
    points = [
        (-0.11, 1.341, -0.181, 0.063),
        (-0.343, 1.418, -0.28, 0.071),
        (-0.513, 1.539, -0.352, 0.092),
        (-0.748, 1.481, -0.407, 0.085),
        (-0.927, 1.577, -0.441, 0.063),
    ]
    for i, (p, q) in enumerate(zip(points, points[1:])):
        (x, y, z, w), (X, Y, Z, W) = p, q
        pts = [co(x, y - w, z), co(X, Y - W, Z), co(X, Y + W, Z), co(x, y + w, z)]
        back = [(a, b + 0.019, c) for a, b, c in pts]
        make(
            "Silk in the west wind",
            pts + back,
            [(3, 2, 1, 0), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)],
            "cherry" if i == 1 else "scarlet",
        )
    panel(
        "Forked end",
        [(-0.907, 1.637), (-1.144, 1.699), (-1.014, 1.604), (-1.13, 1.552), (-0.901, 1.514)],
        -0.445,
        0.026,
        "scarlet",
    )
    panel(
        "Lower ribbon",
        [(-0.194, 1.37), (-0.423, 1.262), (-0.756, 1.332), (-0.651, 1.207), (-0.396, 1.146), (-0.154, 1.27)],
        -0.236,
        0.025,
        "red",
    )


layer("Iona of the Kestrel survey")
torso(True, "teal", "scarlet", "gold", "warm")
face("hair", "warm", True)
goggles(1.754)
expedition_pack()
windsock()
ball("Topknot", -0.077, 1.887, -0.093, 0.159, 0.118, 0.137, "hair", 9, 5)
cyl("Hair tie", -0.072, 1.875, -0.102, 0.124, 0.046, "honey", 9)
export("iona", scale=(2.4,) * 3)

for guide in (True, False):
    layer("Trail guide" if guide else "Summit lookout")
    torso(
        False,
        "linen" if guide else "peacock",
        "blue" if guide else "flame",
        "copper",
        "umberface" if guide else "skintone",
    )
    face("umberhair", "umberface" if guide else "skintone", False)
    if guide:
        cyl("Hat brim", 0, 1.724, -0.014, 0.459, 0.059, "honey", 16, 0.014)
        loft(
            "Straw hat",
            [(0, 1.736, 0, 0.374, 0.355), (0, 1.86, 0, 0.232, 0.216), (0.036, 1.994, 0, 0.126, 0.103)],
            "bone",
            11,
        )
        cyl("Hatband", 0, 1.805, 0, 0.302, 0.059, "cobalt", 12)
        beam("Staff", (0.433, 0.014, 0.078), (0.404, 2.01, 0.125), 0.069, "oak", 0.014)
        ring("Compass staff", 0.405, 2.073, 0.139, 0.161, 0.027, "gold", "wall", 16)
        gem("Blue crystal", 0.405, 2.082, 0.147, 0.063, 0.181, "blue")
    else:
        cyl("Wool hat", 0, 1.753, -0.031, 0.296, 0.224, "flame", 10, 0.042)
        ball("Pompom", 0, 1.901, -0.08, 0.095, 0.095, 0.095, "linen")
        goggles(1.739)
        box("Map case", 0, 0.915, 0.248, 0.249, 0.197, 0.151, "bronze", 0.019)
        compass(0, 0.915, 0.336, 0.454)
    export("keeper" if guide else "spotter", scale=((1.8 if guide else 1.75),) * 3)
