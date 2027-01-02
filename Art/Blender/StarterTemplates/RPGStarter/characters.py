"""Ciderwake's harvest party. Each actor looks down local positive Z."""

from math import pi, sin, cos, tau
from canvas import ball, beam, box, cyl, diamond, export, gem, layer, loft, panel, ring


def base(w, h):
    cyl("Boot contact", 0, 0.002, 0, w, 0.004, "sandal", 16)
    cyl("Inner shadow", 0, 0.005, 0, w * 0.81, 0.004, "shadow", 16)
    for side in (-1, 1):
        x, z = 0.146 * side, 0.057 * side
        box("Sole", x, 0.04, z + 0.044, 0.205, 0.08, 0.313, "ink", 0.014)
        box("Boot", x, 0.127, z + 0.046, 0.202, 0.123, 0.296, "bark", 0.021)
        beam("Leg", (x, 0.175, z), (x * 0.7, h, 0.015), 0.178, "navy", 0.024)
        cyl("Boot cuff", x, 0.218, z, 0.143, 0.095, "plank", 8, 0.01)
        box("Toe cap", x, 0.139, z + 0.18, 0.195, 0.079, 0.081, "brass", 0.009)


def face(y, hair, beard=False):
    ball("Hair", 0, y + 0.031, -0.042, 0.265, 0.263, 0.239, hair)
    ball("Face", 0, y, 0.03, 0.238, 0.246, 0.224, "skin")
    for s in (-1, 1):
        ball("Ear", s * 0.225, y - 0.02, 0, 0.05, 0.086, 0.049, "light", 7, 4)
        ball("Cheeks", s * 0.152, y - 0.056, 0.198, 0.046, 0.024, 0.014, "blush", 7, 4)
        box("Eye", s * 0.088, y + 0.014, 0.233, 0.037, 0.072, 0.022, "ink", 0.006)
        box("Catchlight", s * 0.087 + 0.005, y + 0.03, 0.247, 0.011, 0.019, 0.008, "cream")
        beam("Eyebrow", (s * 0.055, y + 0.079, 0.238), (s * 0.138, y + 0.096, 0.211), 0.026, hair)
        if beard:
            loft(
                "Moustache",
                [
                    (s * 0.115, y - 0.134, 0.267, 0.018, 0.024),
                    (s * 0.06, y - 0.079, 0.265, 0.081, 0.035),
                    (s * 0.031, y - 0.05, 0.251, 0.03, 0.023),
                ],
                "cream",
                7,
            )
        else:
            beam("Smile", (0, y - 0.092, 0.24), (s * 0.045, y - 0.081, 0.227), 0.013, "bark")
            for i in range(2):
                x = s * (0.148 + i * 0.035)
                loft(
                    "Fringe",
                    [
                        (x, y + 0.078 - 0.055 * i, 0.19, 0.019, 0.024),
                        (x, y + 0.176, 0.176, 0.081, 0.084),
                        (x * 0.7, y + 0.249, 0.115, 0.081, 0.051),
                    ],
                    hair,
                    7,
                )
    ball("Nose", 0, y - 0.031, 0.252, 0.036, 0.039, 0.046, "light", 8, 5)
    if beard:
        loft(
            "Beard",
            [
                (0, y - 0.438, 0.227, 0.049, 0.027),
                (0, y - 0.256, 0.201, 0.152, 0.125),
                (0, y - 0.121, 0.129, 0.218, 0.139),
                (0, y - 0.044, 0.12, 0.204, 0.108),
            ],
            "pearl",
            9,
        )
        for s in (-1, 0, 1):
            gem("Beard braid", s * 0.096, y - 0.241, 0.297, 0.052, 0.244 - abs(s) * 0.06, "cream", 5)


def herald(z, y, r):
    for j in range(6):
        a = tau * j / 6
        x = r * 0.595 * sin(a)
        diamond("Harvest petal", x, y + r * 0.582 * cos(a), z, r * 0.43, r * 0.528, 0.028, "gold")
    diamond("Harvest heart", 0, y, z + 0.015, r * 0.704, r * 0.85, 0.046, "shine")


def kite(x, y, color):
    beam("Shield grip", (x, 0.772, 0.135), (x, y, 0.369), 0.106, "oak")
    for scale, z, mat in [(1, 0.357, "brass"), (0.936, 0.382, "wheat"), (0.826, 0.405, color)]:
        pts = [
            (x + dx * scale, y + dy * scale)
            for dx, dy in [
                (-0.289, 0.181),
                (0, 0.335),
                (0.289, 0.181),
                (0.247, -0.136),
                (0, -0.404),
                (-0.247, -0.136),
            ]
        ]
        panel("Kite shield", pts, z, 0.044, mat, 0.009)
    diamond("Boss", x, y, 0.442, 0.29, 0.385, 0.025, "gold")
    diamond("Enamel", x, y, 0.469, 0.171, 0.242, 0.034, "mint")
    for s in (-1, 1):
        for j in [0, 1]:
            ball(
                "Stud",
                x + s * (0.175 + j * 0.019),
                y - 0.098 + j * 0.24,
                0.44,
                0.024,
                0.025,
                0.025,
                "cream",
                6,
                4,
            )


layer("Pip the orchard knight")
base(0.345, 0.723)
loft(
    "Cloak",
    [(0, 0.372, -0.22, 0.392, 0.141), (0, 0.92, -0.201, 0.337, 0.103), (0, 1.216, -0.105, 0.278, 0.153)],
    "teal",
    10,
)
loft("Gold hem", [(0, 0.394, -0.216, 0.4, 0.149), (0, 0.431, -0.21, 0.393, 0.145)], "gold", 10)
loft("Coat", [(0, 0.5, 0, 0.325, 0.257), (0, 0.803, 0, 0.224, 0.164), (0, 1.176, 0, 0.308, 0.203)], "pine", 9)
for s in (-1, 1):
    beam("Sleeve", (s * 0.259, 1.079, 0.02), (s * 0.392, 0.786, 0.066), 0.174, "roof", 0.018)
    ball("Shoulder", s * 0.319, 1.099, 0, 0.157, 0.152, 0.192, "brass", 8, 4)
    ball("Pauldron", s * 0.323, 1.13, 0.013, 0.16, 0.121, 0.196, "gold", 8, 4)
    cyl("Gauntlet", s * 0.396, 0.839, 0.078, 0.119, 0.14, "brass", 8, 0.009)
    box("Glove", s * 0.406, 0.732, 0.147, 0.154, 0.161, 0.185, "bark", 0.032)
beam("Bandolier", (-0.231, 1.198, 0.16), (0.181, 0.764, 0.179), 0.094, "oak", 0.011)
for y, mat, h in [(0.755, "sandal", 0.12), (1.189, "ruby", 0.144), (1.27, "ribbon", 0.117)]:
    cyl("Belt and scarf", 0, y, 0, 0.304, h, mat, 10, 0.019)
box("Buckle", 0, 0.762, 0.305, 0.147, 0.091, 0.034, "gold", 0.013)
panel(
    "Scarf tail",
    [(-0.219, 1.211), (-0.426, 1.254), (-0.534, 1.132), (-0.4, 1.166), (-0.305, 1.059)],
    -0.203,
    0.044,
    "poppy",
)
herald(-0.347, 0.804, 0.205)
face(1.494, "bark")
loft(
    "Hood",
    [
        (0, 1.6, -0.065, 0.313, 0.294),
        (0, 1.789, -0.101, 0.239, 0.207),
        (-0.151, 1.94, -0.178, 0.078, 0.042),
        (-0.252, 1.892, -0.18, 0.009, 0.006),
    ],
    "teal",
    10,
)
cyl("Brim", 0, 1.641, -0.029, 0.333, 0.056, "pine", 12, 0.014)
beam("Feather", (0.148, 1.647, 0.237), (0.373, 1.939, 0.137), 0.031, "gold")
panel("Jay plume", [(0.211, 1.711), (0.18, 1.84), (0.362, 2.022), (0.342, 1.842)], 0.193, 0.047, "flame")
diamond("Cap pin", 0.124, 1.66, 0.283, 0.105, 0.134, 0.055, "shine")
kite(-0.407, 0.822, "ruby")
beam("Hilt", (0.325, 0.801, 0.209), (0.512, 0.619, 0.226), 0.07, "beam")
beam("Guard", (0.388, 0.557, 0.241), (0.587, 0.748, 0.236), 0.069, "gold", 0.013)
panel(
    "Blade",
    [(0.442, 0.599), (0.531, 0.706), (0.911, 0.23), (0.933, 0.112), (0.817, 0.171)],
    0.217,
    0.049,
    "ice",
    0.01,
)
beam("Fuller", (0.525, 0.588, 0.252), (0.874, 0.179, 0.252), 0.025, "teal")
export("pip", scale=(1.55,) * 3)

for merchant in (False, True):
    layer("Trader" if merchant else "Elder Thorn")
    robe, hem = ("brick", "honey") if merchant else ("plum", "iris")
    base(0.357, 0.52)
    loft(
        "Mantle",
        [(0, 0.108, 0, 0.425, 0.326), (0, 0.76, 0, 0.277, 0.218), (0, 1.077, 0, 0.311, 0.222)],
        robe,
        10,
    )
    for h, w in [(0.163, 0.399), (0.208, 0.392), (0.754, 0.296), (1.004, 0.325)]:
        cyl("Stitched hem", 0, h, 0, w, 0.032, "gold", 10)
    panel("Stole", [(-0.096, 1.019), (-0.148, 0.191), (0.147, 0.191), (0.099, 1.02)], 0.285, 0.05, hem)
    for h in [0.31, 0.435, 0.56]:
        diamond("Honey stitch", 0, h, 0.317, 0.089, 0.116, 0.013, "wheat")
    for s in (-1, 1):
        beam("Long sleeve", (s * 0.196, 0.941, 0), (s * 0.417, 0.712, 0.121), 0.225, hem, 0.029)
        ball("Cuff", s * 0.434, 0.739, 0.114, 0.133, 0.131, 0.119, "gold", 8, 4)
        ball("Hand", s * 0.443, 0.782, 0.217, 0.101, 0.104, 0.099, "light", 8, 5)
    face(1.246, "cream", not merchant)
    if merchant:
        cyl("Boater", 0, 1.373, 0, 0.386, 0.059, "wheat", 14)
        cyl("Boater crown", 0, 1.459, 0, 0.258, 0.164, "honey", 12, 0.012)
        cyl("Ribbon", 0, 1.409, 0, 0.269, 0.044, "brick", 12)
        cyl("Apron belt", 0, 0.704, 0, 0.331, 0.083, "beam", 10)
    else:
        loft(
            "Witch hat",
            [
                (0, 1.4, 0, 0.322, 0.321),
                (0, 1.673, -0.034, 0.219, 0.207),
                (-0.091, 1.876, -0.037, 0.081, 0.085),
                (-0.217, 1.966, -0.031, 0.016, 0.019),
            ],
            "plum",
            10,
        )
        cyl("Hat brim", 0, 1.422, 0, 0.448, 0.069, "mauve", 12, 0.015)
        cyl("Hat cord", 0, 1.491, 0.004, 0.304, 0.056, "brass", 12)
        diamond("Hat clasp", 0, 1.511, 0.306, 0.118, 0.176, 0.048, "gold")
        beam("Staff", (0.502, 0.018, 0.259), (0.55, 1.431, 0.298), 0.065, "oak", 0.011)
        for y in [0.059, 0.698, 0.896, 1.36, 1.429]:
            cyl("Cap", 0.503 + 0.029 * y, y, 0.263 + 0.021 * y, 0.061, 0.062, "gold", 8)
        ring("Ornery", 0.548, 1.585, 0.298, 0.172, 0.026, "wheat", "wall", 18)
        gem("Pulse", 0.548, 1.588, 0.298, 0.099, 0.244, "mint")
    export("factor" if merchant else "elder", scale=((1.25 if merchant else 1.45),) * 3)

for guard in (False, True):
    layer("Gate Watch" if guard else "The Cask Warden")
    accent = "teal" if guard else "brick"
    base(0.402, 0.75)
    loft(
        "Brigandine",
        [(0, 0.48, 0, 0.359, 0.259), (0, 0.792, 0, 0.278, 0.215), (0, 1.207, 0, 0.424, 0.294)],
        "navy",
        8,
    )
    for i in range(3):
        y = 0.868 + i * 0.131
        panel(
            "Layered steel",
            [(-0.286, y + 0.101), (0.286, y + 0.101), (0.235, y - 0.05), (0, y - 0.111), (-0.235, y - 0.05)],
            0.242 + i * 0.016,
            0.066,
            "slate" if i < 2 else "pewter",
            0.012,
        )
    for s in (-1, 1):
        beam("Arm", (s * 0.323, 1.197, 0), (s * 0.48, 0.801, 0.096), 0.228, "slate", 0.025)
        for i in range(2):
            cyl(
                "Shoulder",
                s * 0.404,
                1.144 + i * 0.095,
                0.012,
                0.235 - i * 0.039,
                0.132,
                ("gold", accent)[i],
                8,
                0.014,
            )
        box("Glove", s * 0.479, 0.788, 0.181, 0.217, 0.244, 0.248, "beam", 0.029)
    cyl("Gorget", 0, 1.248, 0, 0.371, 0.089, "gold", 10)
    loft(
        "Visored helm",
        [
            (0, 1.27, 0, 0.235, 0.218),
            (0, 1.517, 0, 0.309, 0.315),
            (0, 1.767, 0, 0.261, 0.244),
            (0, 1.839, 0, 0.114, 0.119),
        ],
        "pewter",
        10,
    )
    for s in (-1, 1):
        panel(
            "Visor",
            [(0, 1.621), (s * 0.249, 1.691), (s * 0.232, 1.404), (s * 0.113, 1.314), (0, 1.337)],
            0.279,
            0.093,
            "navy",
            0.013,
        )
        beam(
            "Eyes",
            (s * 0.049, 1.523, 0.338),
            (s * 0.178, 1.562, 0.338),
            0.04,
            "flame" if not guard else "mint",
        )
        beam("Brow", (0, 1.627, 0.338), (s * 0.257, 1.697, 0.338), 0.044, "gold")
        if not guard:
            loft(
                "Ox horn",
                [
                    (s * 0.209, 1.581, 0, 0.105, 0.097),
                    (s * 0.382, 1.73, 0, 0.091, 0.094),
                    (s * 0.403, 1.933, 0, 0.016, 0.019),
                ],
                "pearl",
                7,
            )
    diamond("Nose guard", 0, 1.498, 0.356, 0.087, 0.425, 0.039, "gold")
    gem("Crest", 0, 1.889, -0.056, 0.133, 0.391, accent, 8)
    kite(-0.448, 0.891, accent)
    beam("Pole", (0.521, 0.026, 0.296), (0.521, 1.707, 0.296), 0.082, "oak")
    if guard:
        diamond("Spear", 0.521, 1.764, 0.296, 0.244, 0.741, 0.095, "ice")
    else:
        box("Mallet", 0.52, 1.39, 0.302, 0.6, 0.342, 0.315, "slate", 0.051)
        for s in (-1, 1):
            box("Mallet edge", 0.521 + s * 0.212, 1.394, 0.297, 0.118, 0.402, 0.353, "gold", 0.021)
        diamond("Seal", 0.52, 1.395, 0.482, 0.199, 0.249, 0.047, "flame")
    export("sentry" if guard else "warden", scale=((1.3 if guard else 1.55),) * 3)

layer("Cider star")
for y, r, h, col in [
    (0.058, 0.447, 0.116, "slate"),
    (0.124, 0.391, 0.052, "brass"),
    (0.177, 0.314, 0.073, "navy"),
    (0.232, 0.304, 0.034, "gold"),
]:
    cyl("Dais", 0, y, 0, r, h, col, 12, 0.012)
cyl("Socket", 0, 0.285, 0.053, 0.103, 0.1, "brass", 8)
ring("Halo", 0, 0.759, 0.058, 0.43, 0.041, "gold", "wall", 24)
for i in range(8):
    a = i * pi / 4
    diamond("Setting", 0.439 * sin(a), 0.752 + 0.438 * cos(a), 0.033, 0.117, 0.166, 0.09, "shine")
gem("Lost star", 0, 0.764, 0, 0.233, 0.805, "turquoise", 7)
gem("Fire within", 0, 0.765, -0.139, 0.158, 0.56, "aqua", 7)
diamond("Sun mark", 0, 0.768, -0.284, 0.144, 0.229, 0.027, "lit")
export("cider_star", origin=(0, 0.12, 0), scale=(0.9,) * 3)
