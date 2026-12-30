"""Astra sentinel, Ember drone, crystal objective and faction discs."""

import bpy
import math
from math import sin, cos, pi, tau
from shapes import ball, beam, box, co, cyl, diamond, export, gem, layer, loft, make, mats, panel, ring

layer("Astra • Azure sentinel")
# Separate boots, breastplate, visor, split cloak, kite shield and crystal blade.
for sign in (-1, 1):
    x = sign * 0.265
    z = 0.117 * sign
    # Subtle stylized ground contact attached to each moving boot.
    loft(
        "Contact",
        [(x + 0.039, 0.002, z + 0.025, 0.231, 0.366), (x + 0.038, 0.012, z + 0.025, 0.205, 0.335)],
        "void",
        12,
    )
    box("Sole", x, 0.069, z - 0.075, 0.34, 0.128, 0.535, "ink", 0.032)
    loft(
        "Foot armour",
        [
            (x, 0.109, z - 0.086, 0.206, 0.287),
            (x, 0.23, z - 0.079, 0.189, 0.262),
            (x, 0.303, z, 0.117, 0.135),
        ],
        "steel",
        8,
        bev=0.009,
    )
    box("Toe cap", x, 0.16, z - 0.283, 0.326, 0.131, 0.182, "silver", 0.031)
    loft(
        "Greave",
        [(x, 0.24, z, 0.131, 0.155), (x, 0.51, z, 0.161, 0.164), (x, 0.667, z, 0.134, 0.151)],
        "lapis",
        8,
    )
    cyl("Sabatons", x, 0.332, z, 0.167, 0.065, "gold", 8, 0.004)
    panel("Shin guard", [(x - 0.13, 0.594), (x, 0.313), (x + 0.13, 0.594)], z - 0.153, 0.084, "plate", 0.011)
    ball("Knee cuff", x, 0.686, z, 0.173, 0.166, 0.177, "navy", 8, 5)
    diamond("Knee", x, 0.685, z - 0.153, 0.281, 0.315, 0.126, "brass", 0.01)
    diamond("Knee plate", x, 0.694, z - 0.213, 0.23, 0.247, 0.058, "silver", 0.006)
    loft("Thigh", [(x, 0.715, z, 0.146, 0.174), (x * 0.698, 1.173, 0.024, 0.215, 0.213)], "ink", 8)
    panel(
        "Coat side",
        [
            (sign * 0.202, 1.426),
            (sign * 0.385, 1.377),
            (sign * 0.496, 0.967),
            (sign * 0.283, 0.836),
            (sign * 0.167, 1.037),
        ],
        -0.144,
        0.293,
        "plate",
        0.014,
    )
    panel(
        "Coat hem",
        [(sign * 0.478, 1.005), (sign * 0.29, 0.876), (sign * 0.299, 0.815), (sign * 0.501, 0.95)],
        -0.302,
        0.03,
        "gold",
    )
    panel(
        "Folded cape",
        [
            (0, 2.046),
            (sign * 0.398, 2.039),
            (sign * 0.77, 0.531),
            (sign * 0.393, 0.791),
            (sign * 0.125, 0.539),
        ],
        0.362,
        0.079,
        "lapis",
        0.015,
    )
    beam("Cloak braid", (sign * 0.388, 1.965, 0.316), (sign * 0.691, 0.662, 0.316), 0.037, "azure")
loft(
    "Torso",
    [
        (0, 1.033, 0, 0.342, 0.21),
        (0, 1.498, 0, 0.303, 0.254),
        (0, 1.888, 0, 0.47, 0.282),
        (0, 2.053, 0, 0.323, 0.218),
    ],
    "navy",
    10,
)
panel(
    "Tabard",
    [(0, 0.667), (-0.188, 0.921), (-0.146, 1.465), (0.146, 1.465), (0.188, 0.921)],
    -0.289,
    0.068,
    "lapis",
    0.012,
)
diamond("Tabard crest", 0, 1.003, -0.33, 0.226, 0.36, 0.029, "gold")
diamond("Tabard star", 0, 1.003, -0.35, 0.121, 0.176, 0.024, "azure")
for i in range(3):
    y = 1.432 + i * 0.127
    panel(
        "Chest lames",
        [
            (-0.296, y + 0.14),
            (-0.31, y + 0.047),
            (0, y - 0.061),
            (0.31, y + 0.047),
            (0.296, y + 0.14),
            (0, y + 0.029),
        ],
        -0.253,
        0.111,
        "silver" if i == 2 else "steel",
        0.008,
    )
loft("Waist sash", [(0, 1.242, 0, 0.397, 0.287), (0, 1.388, 0, 0.367, 0.294)], "oak", 10)
diamond("Buckle", 0, 1.321, -0.337, 0.273, 0.212, 0.067, "gold", 0.013)
diamond("Buckle inset", 0, 1.323, -0.378, 0.118, 0.117, 0.035, "aqua")
for s in (-1, 1):
    panel(
        "Azure cuirass",
        [(s * 0.413, 2.036), (s * 0.275, 2.11), (0, 1.96), (0, 1.655), (s * 0.342, 1.78)],
        -0.185,
        0.258,
        "plate",
        0.02,
    )
    panel(
        "Wing badge",
        [(0, 1.81), (s * 0.357, 2.022), (s * 0.28, 1.863), (0, 1.688)],
        -0.335,
        0.061,
        "gold",
        0.011,
    )
    sleeve = s * 0.525
    beam("Sleeve", (sleeve, 1.977, 0.023), (s * 0.663, 1.642, -0.04), 0.236, "ink", 0.024)
    for k in range(3):
        x = s * (0.48 + 0.045 * k)
        y = 2.123 - 0.129 * k
        loft(
            "Fluted pauldron",
            [
                (x, y - 0.056, 0, 0.281, 0.329),
                (x, y + 0.036, 0, 0.252, 0.283),
                (x, y + 0.116, 0, 0.145, 0.192),
            ],
            "plate" if k != 1 else "navy",
            8,
            bev=0.009,
        )
        loft(
            "Rolled brass trim",
            [(x, y - 0.089, 0, 0.282, 0.335), (x, y - 0.042, 0, 0.286, 0.338)],
            "gold",
            8,
            bev=0.005,
        )
    panel(
        "Shoulder blaze",
        [(s * 0.715, 2.062), (s * 0.56, 2.093), (s * 0.496, 2.186), (s * 0.643, 2.121)],
        -0.216,
        0.048,
        "foil",
    )
    beam("Wrist", (s * 0.662, 1.656, -0.026), (s * 0.698, 1.337, -0.355), 0.246, "steel", 0.024)
    beam("Gauntlet", (s * 0.695, 1.545, -0.169), (s * 0.687, 1.34, -0.375), 0.259, "plate", 0.022)
    ball("Fist", s * 0.694, 1.28, -0.397, 0.15, 0.17, 0.147, "navy", 10, 5)
    for k in range(3):
        box("Knuckle", s * 0.694, 1.223 + k * 0.052, -0.512, 0.185, 0.046, 0.092, "steel", 0.01)
diamond("Chest compass", 0, 1.853, -0.384, 0.231, 0.325, 0.062, "foil", 0.009)
diamond("Chest heart", 0, 1.85, -0.422, 0.132, 0.208, 0.053, "mint", 0.009)
cyl("Gorget", 0, 2.094, 0.017, 0.31, 0.148, "navy", 12, 0.008)
cyl("Collar", 0, 2.155, 0.017, 0.305, 0.049, "gold", 12, 0.005)
# Swept visor with a gold chevron.
loft(
    "Helmet",
    [
        (0, 2.152, 0, 0.211, 0.24),
        (0, 2.446, -0.016, 0.341, 0.32),
        (0, 2.678, 0.012, 0.302, 0.292),
        (0, 2.798, 0.026, 0.128, 0.194),
    ],
    "lapis",
    10,
    bev=0.013,
)
panel(
    "Face mask",
    [(-0.286, 2.54), (0.286, 2.54), (0.207, 2.246), (0, 2.147), (-0.207, 2.246)],
    -0.278,
    0.106,
    "void",
    0.014,
)
for s in (-1, 1):
    panel(
        "Cheek piece",
        [(s * 0.34, 2.626), (s * 0.19, 2.357), (s * 0.164, 2.147), (s * 0.326, 2.293)],
        -0.232,
        0.127,
        "plate",
        0.012,
    )
    panel(
        "Eyeslit",
        [(s * 0.237, 2.49), (s * 0.197, 2.411), (s * 0.023, 2.369), (s * 0.023, 2.432)],
        -0.337,
        0.024,
        "mint",
    )
    panel(
        "Brow", [(s * 0.342, 2.585), (0, 2.429), (0, 2.52), (s * 0.254, 2.645)], -0.317, 0.093, "gold", 0.006
    )
    panel(
        "Crest",
        [(s * 0.264, 2.577), (s * 0.319, 2.825), (s * 0.115, 2.647), (s * 0.119, 2.57)],
        -0.075,
        0.222,
        "azure",
        0.009,
    )
    panel(
        "Chin plate",
        [(s * 0.183, 2.367), (s * 0.175, 2.182), (0, 2.126), (0, 2.247)],
        -0.319,
        0.064,
        "steel",
        0.007,
    )
panel("Crown", [(0, 2.883), (-0.142, 2.667), (0, 2.438), (0.142, 2.667)], -0.301, 0.17, "plate", 0.01)
diamond("Visor gem", 0, 2.607, -0.394, 0.127, 0.193, 0.037, "ice", 0.005)
diamond("Nose guard", 0, 2.338, -0.378, 0.09, 0.274, 0.047, "gold", 0.005)
# Shield flares into pointed kite silhouette.
for i, (size, mat) in enumerate([(1, "navy"), (0.961, "gold"), (0.874, "plate"), (0.77, "lapis")]):
    panel(
        "Shield rim",
        [
            (0.777 + size * x, 1.205 + size * y)
            for x, y in [
                (0, 0.812),
                (-0.487, 0.444),
                (-0.402, -0.213),
                (0, -0.768),
                (0.428, -0.192),
                (0.51, 0.426),
            ]
        ],
        -0.608 - i * 0.036,
        0.066,
        mat,
        0.012,
    )
panel(
    "Shield star",
    [
        (0.777 + u, 1.261 + v)
        for u, v in [
            (0, 0.493),
            (0.123, 0.107),
            (0.328, 0),
            (0.123, -0.083),
            (0, -0.473),
            (-0.115, -0.084),
            (-0.328, 0),
            (-0.111, 0.107),
        ]
    ],
    -0.759,
    0.055,
    "foil",
    0.008,
)
diamond("Shield crystal", 0.777, 1.26, -0.806, 0.208, 0.401, 0.058, "aqua", 0.007)
diamond("Shield highlight", 0.777, 1.287, -0.84, 0.068, 0.178, 0.02, "mist")
# A simple, broad crystal sword.
beam("Blade grip", (-0.555, 1.494, -0.407), (-0.865, 1.035, -0.407), 0.11, "oak", 0.018)
gem("Pommel", -0.555, 1.494, -0.407, 0.081, 0.19, "gold")
beam("Crossguard", (-1.11, 1.25, -0.421), (-0.715, 0.943, -0.421), 0.072, "gold", 0.007)
panel(
    "Crystal blade",
    [(-0.787, 1.011), (-0.958, 1.151), (-1.53, 0.327), (-1.561, 0.102), (-1.36, 0.224)],
    -0.421,
    0.083,
    "aqua",
    0.007,
)
panel(
    "Crystal edge", [(-0.827, 1.002), (-0.905, 1.061), (-1.53, 0.142), (-1.38, 0.244)], -0.471, 0.025, "mint"
)
diamond("Hilt gem", -0.899, 1.086, -0.479, 0.185, 0.241, 0.06, "gold", 0.011)
export("astra", scale=(2, 2.8, 2))


# Local player and noninteractive guild guards have visibly different silhouettes.
def companion(source, collectionName, discard, swaps):
    import shapes

    obs = list(bpy.data.collections[source].objects)
    layer(collectionName)
    for ob in obs:
        if any(ob.name.startswith(p) for p in discard):
            continue
        twin = ob.copy()
        twin.data = ob.data.copy()
        old = twin.data.materials[0].name
        if old in swaps:
            twin.data.materials[0] = mats[swaps[old]]
        shapes.collection.objects.link(twin)


companion(
    "Astra • Azure sentinel",
    "Guild wardens",
    ("Shield", "Crystal blade", "Crystal edge", "Crossguard", "Hilt gem", "Blade grip", "Pommel"),
    {
        "gold": "brass",
        "plate": "tide",
        "lapis": "navy",
        "azure": "mist",
        "foil": "silver",
        "silver": "steel",
        "mint": "ice",
    },
)
# Crystal-tipped staves for the guild watch, with small wrist bucklers.
beam("Crook", (-0.648, 0.035, -0.436), (-0.719, 2.591, -0.436), 0.087, "oak", 0.01)
for y in [0.164, 1.137, 1.476, 2.254, 2.542]:
    cyl("Staff cap", -0.648 - 0.071 * y / 2.56, y, -0.436, 0.081, 0.086, "gold", 8, 0.009)
for s in (-1, 1):
    beam("Spoke", (-0.719, 2.349, -0.431), (-0.719 + s * 0.197, 2.569, -0.431), 0.062, "brass")
    beam("Tip", (-0.719 + s * 0.197, 2.569, -0.431), (-0.719 + s * 0.113, 2.841, -0.431), 0.054, "gold")
gem("Aether", -0.719, 2.756, -0.434, 0.108, 0.439, "mist", 6)
ball("Wrist shield", 0.698, 1.369, -0.491, 0.315, 0.322, 0.118, "navy", 12, 5)
ring("Wrist edge", 0.698, 1.369, -0.49, 0.305, 0.036, "brass", "up", 18)
diamond("Wrist emblem", 0.698, 1.369, -0.611, 0.222, 0.381, 0.07, "aqua", 0.009)
export("guild_warden", scale=(2, 2.8, 2))
layer("Ember training drone")
for name, r, t, m, y in [
    ("Ground ripple", 0.591, 0.022, "orange", 0.075),
    ("Pulse", 0.432, 0.046, "lava", 0.087),
    ("Core ripple", 0.205, 0.027, "spark", 0.108),
]:
    ring(name, 0, y, 0, r, t, m)
loft(
    "Hover flare",
    [(0, 0.19, 0, 0.022, 0.022), (0, 0.657, 0, 0.181, 0.181), (0, 0.783, 0, 0.089, 0.089)],
    "orange",
    7,
)
loft("Hover core", [(0, 0.151, -0.036, 0.012, 0.012), (0, 0.625, -0.065, 0.115, 0.115)], "lantern", 7)
cyl("Lower collar", 0, 0.741, 0, 0.331, 0.19, "ink", 10, 0.013)
cyl("Nozzle lip", 0, 0.673, 0, 0.247, 0.077, "crimson", 10, 0.007)
ball("Carapace", 0, 1.368, 0.076, 0.75, 0.757, 0.71, "coal", 14, 8)
for i, (radius, t, mat, z) in enumerate(
    [
        (0.567, 0.11, "slate", -0.316),
        (0.513, 0.046, "crimson", -0.419),
        (0.401, 0.081, "ink", -0.524),
        (0.32, 0.061, "berry", -0.579),
        (0.272, 0.044, "orange", -0.632),
    ]
):
    ring("Optic", 0, 1.362, z, radius, t, mat, "up", 28)
ball("Cornea", 0, 1.362, -0.628, 0.272, 0.272, 0.138, "crimson", 18, 8)
ball("Pupil", 0, 1.362, -0.708, 0.194, 0.194, 0.077, "lava", 18, 8)
diamond("Flame eye", 0, 1.355, -0.792, 0.178, 0.292, 0.044, "spark")
for j in range(8):
    x = 0.534 * cos(j * pi / 4)
    y = 1.362 + 0.534 * sin(j * pi / 4)
    diamond("Eye bolt", x, y, -0.467, 0.081, 0.097, 0.077, "foil", 0.005)
for s in (-1, 1):
    panel(
        "Swept fin",
        [(s * 0.519, 1.758), (s * 1.103, 2.319), (s * 0.964, 1.578), (s * 0.651, 1.198)],
        0,
        0.261,
        "ink",
        0.025,
    )
    panel(
        "Ember enamel",
        [(s * 0.591, 1.715), (s * 1.051, 2.227), (s * 0.904, 1.612), (s * 0.667, 1.346)],
        -0.134,
        0.113,
        "berry",
        0.015,
    )
    panel("Wing trim", [(s * 0.668, 1.642), (s * 0.991, 2.125), (s * 0.831, 1.63)], -0.201, 0.029, "orange")
    ball("Shoulder", s * 0.699, 1.334, 0.02, 0.167, 0.216, 0.261, "steel", 8, 5)
    panel(
        "Side armour",
        [(s * 0.535, 1.273), (s * 0.856, 1.552), (s * 0.818, 1.133), (s * 1.189, 1.069), (s * 0.717, 0.945)],
        -0.005,
        0.337,
        "coal",
        0.021,
    )
    panel(
        "Booster slot",
        [(s * 0.758, 1.05), (s * 0.571, 1.186), (s * 0.818, 1.155), (s * 1.038, 1.103)],
        -0.197,
        0.071,
        "orange",
    )
    panel(
        "Brow blade",
        [(s * 0.045, 1.889), (s * 0.658, 1.801), (s * 0.591, 2.052), (s * 0.281, 2.162)],
        -0.231,
        0.18,
        "berry",
        0.019,
    )
gem("Crown ember", 0, 2.104, 0.026, 0.148, 0.67, "crimson", 7)
beam("Spark", (-0.001, 2.377, -0.032), (0, 2.123, -0.152), 0.037, "gold")
export("training_bot", scale=(2, 2.8, 2))
companion(
    "Ember training drone",
    "Outriders",
    ("Swept fin", "Ember enamel", "Wing trim", "Crown ember", "Spark", "Side armour", "Booster slot"),
    {"crimson": "copper", "berry": "bronze", "lava": "gold", "orange": "fire", "steel": "brass"},
)
for s in (-1, 1):
    panel(
        "Winglet",
        [(s * 0.618, 1.531), (s * 1.173, 1.707), (s * 0.916, 1.121), (s * 0.658, 1.188)],
        0.03,
        0.22,
        "darkroof",
        0.029,
    )
    panel(
        "Gilded edge",
        [(s * 0.717, 1.469), (s * 1.18, 1.681), (s * 1.012, 1.371)],
        -0.107,
        0.073,
        "brass",
        0.01,
    )
ring("Crown", 0, 2.132, 0.063, 0.411, 0.037, "gold", n=16)
gem("Ruby", 0, 2.139, 0.063, 0.107, 0.342, "crimson")
export("outrider", scale=(2, 2.8, 2))


def dais(r, hot, core):
    cyl("Foot", 0, -0.036, 0, r, 0.22, "rock", 32, 0.028)
    cyl("Shoulder", 0, 0.106, 0, r * 0.92, 0.125, "warmstone", 32, 0.017)
    cyl("Surface", 0, 0.166, 0, r * 0.84, 0.077, "ink", 32, 0.011)
    for f, c, t in [(0.95, "brass", 0.045), (0.819, hot, 0.051), (0.68, "gold", 0.035), (0.35, core, 0.044)]:
        ring("Conduit", 0, 0.211 if f < 0.9 else 0.061, 0, r * f, t, c)
    for j in range(16):
        a = tau * j / 16
        x, z = sin(a) * r * 0.921, cos(a) * r * 0.921
        box(
            "Radial blocks",
            x,
            0.119,
            z,
            r * 0.28,
            0.212,
            r * 0.174,
            "sand" if j % 4 else "brass",
            0.022,
            rot=math.degrees(a),
        )
        if j % 4 == 0:
            gem("Ordinal crystal", x, 0.336, z, 0.157, 0.431, core)


layer("Convergence • grounded capture point")
dais(2.28, "aqua", "mint")
cyl("Reliquary", 0, 0.377, 0, 0.696, 0.38, "slate", 8, 0.044)
cyl("Moulding", 0, 0.542, 0, 0.763, 0.13, "gold", 8, 0.012)
loft(
    "Stone chalice",
    [(0, 0.599, 0, 0.604, 0.604), (0, 1.129, 0, 0.397, 0.397), (0, 1.36, 0, 0.622, 0.622)],
    "steel",
    8,
)
for s in (-1, 1):
    panel(
        "Guardian leaf",
        [(s * 0.279, 0.599), (s * 0.611, 0.535), (s * 1.071, 1.365), (s * 0.852, 1.172), (s * 0.627, 0.84)],
        0.03,
        0.189,
        "gold",
        0.018,
    )
    panel(
        "Celestial wing",
        [(s * 0.41, 1.23), (s * 0.788, 1.337), (s * 1.15, 2.252), (s * 1.104, 1.497), (s * 0.72, 1.108)],
        0,
        0.223,
        "brass",
        0.015,
    )
    beam("Wing light", (s * 0.814, 1.327, -0.127), (s * 1.148, 2.221, -0.127), 0.041, "foil")
    gem("Satellite", s * 1.411, 1.79, 0, 0.168, 0.644, "azure")
cyl("Crown ring", 0, 1.399, 0, 0.677, 0.135, "gold", 12, 0.011)
ring("Crystal halo", 0, 1.712, 0, 1.053, 0.029, "mist")
# One sealed octahedral crystal with eight cut faces per hemisphere.
tip = (0, 3.471, 0)
base = (0, 1.567, 0)
rim = [(0.561 * sin(i * pi / 4), 2.671, 0.561 * cos(i * pi / 4)) for i in range(8)]
for j in range(8):
    a, b = rim[j], rim[(j + 1) % 8]
    make(
        "Heart upper",
        [co(*p) for p in (tip, a, b)],
        [(0, 1, 2)],
        ("azure", "aqua", "mist", "aqua", "mint", "aqua", "azure", "mist")[j],
    )
    make(
        "Heart lower",
        [co(*p) for p in (base, b, a)],
        [(0, 1, 2)],
        ("plate", "aqua", "azure", "aqua", "mist", "azure", "plate", "aqua")[j],
    )
    if j in (3, 4, 5):
        beam("Crystal ridge", tip, a, 0.024, "mint")
        beam("Crystal ridge", base, a, 0.017, "mist")
for j in range(9):
    a = tau * (j + 0.31) / 9
    if abs(sin(a)) > 0.63:
        gem("Mote", sin(a) * 0.88, 2.403 + cos(2 * a) * 0.519, cos(a) * 0.778, 0.029, 0.138, "mist", 5)
export("capture_beacon", scale=(5.5, 0.8, 5.5))
for key, col, core in [("azure_disc", "plate", "aqua"), ("ember_disc", "berry", "orange")]:
    layer(key)
    dais(1.538, col, core)
    for j in range(4):
        a = tau * j / 4 + pi / 4
        box(
            "Inscribed arrow",
            0.773 * sin(a),
            0.237,
            0.773 * cos(a),
            0.105,
            0.04,
            0.381,
            col,
            0.009,
            math.degrees(a),
        )
    export(key, scale=(3.8, 0.65, 3.8))
