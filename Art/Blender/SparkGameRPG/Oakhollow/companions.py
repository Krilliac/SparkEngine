"""The party, travelling residents and silhouettes for seven encounter families."""

from workshop import layer, export, loft, branch, beam, box, cyl, gem, ring, diamond, panel, lantern, ball
from math import tau, cos, sin


def torso(hero):
    name = "rowan" if hero else "traveller"
    layer(name)
    cloth = "azure" if hero else "edge"
    scarf = "silk" if hero else "teal"
    for s in (-1, 1):
        x = 0.16 * s
        box("Riding boot", x, 0.111, 0.027 * s - 0.037, 0.224, 0.217, 0.39, "walnut", 0.035)
        cyl("Gaiter", x, 0.28, 0.027 * s, 0.113, 0.35, "bark", 8)
        cyl("Boot binding", x, 0.39, 0.027 * s, 0.138, 0.079, "brass", 8)
        beam("Breeches", (x, 0.42, 0.027 * s), (0.116 * s, 0.794, 0.027 * s), 0.197, "lead", 0.037)
        beam("Tunic sleeve", (0.256 * s, 1.245, 0), (0.446 * s, 0.99, 0.014), 0.214, cloth, 0.044)
        beam("Bracer", (0.453 * s, 1, 0.01), (0.428 * s, 0.897, -0.208), 0.213, "bark", 0.031)
        ball("Glove", 0.43 * s, 0.873, -0.231, 0.101, 0.108, 0.11, "wood", 7, 4)
        ball(
            "Pauldrons",
            0.318 * s,
            1.237,
            -0.016,
            0.238 if hero else 0.167,
            0.167,
            0.226,
            "gold" if hero else "brass",
            8,
            3,
        )
    loft(
        "Tunic",
        [
            (0, 0.574, 0, 0.363, 0.279),
            (0, 0.81, 0, 0.256, 0.211),
            (0, 1.17, 0, 0.322, 0.221),
            (0, 1.338, 0, 0.247, 0.204),
        ],
        cloth,
    )
    cyl("Leather belt", 0, 0.83, 0, 0.293, 0.14, "walnut", 10)
    box("Brass buckle", 0, 0.83, -0.286, 0.147, 0.123, 0.058, "lemon", 0.011)
    beam("Bandolier", (-0.19, 0.86, -0.215), (0.25, 1.254, -0.181), 0.097, "grain", 0.008)
    loft(
        "Mantle",
        [(0, 0.51, 0.271, 0.456, 0.147), (0, 0.94, 0.193, 0.373, 0.122), (0, 1.31, 0.163, 0.281, 0.111)],
        "navy" if hero else "sage",
        9,
    )
    cyl("Collar", 0, 1.334, 0, 0.301, 0.143, scarf, 9)
    gem("Badge", 0, 1.29, -0.287, 0.071, 0.182, "flax")
    if not hero:
        box("Satchel", -0.307, 0.79, -0.191, 0.288, 0.264, 0.23, "grain", 0.043)
        box("Clasp", -0.307, 0.795, -0.319, 0.071, 0.082, 0.035, "lemon")
    export(name)
    layer(name + " head")
    ball("Face", 0, 1.598, -0.042, 0.249, 0.261, 0.246, "peach", 12, 6)
    ball("Hair", 0, 1.664, 0.038, 0.266, 0.272, 0.236, "walnut", 11, 5)
    for s in (-1, 1):
        x = 0.114 * s
        ball("Eyes", x, 1.616, -0.27, 0.032, 0.052, 0.025, "ink", 7, 4)
        if hero:
            box("Cheek guard", s * 0.216, 1.583, -0.132, 0.094, 0.267, 0.224, "gold", 0.026)
    if hero:
        ball("Gilded helm", 0, 1.786, 0.003, 0.317, 0.244, 0.301, "brass", 12, 6)
        cyl("Circlet", 0, 1.749, 0, 0.328, 0.077, "gold", 12)
        diamond("Gem", 0, 1.783, -0.331, 0.135, 0.169, 0.05, "iceblue")
        branch(
            "Horsehair plume",
            [
                (0, 1.926, 0, 0.072),
                (0, 2.12, -0.061, 0.122),
                (0, 2.19, 0.159, 0.141),
                (0, 2.011, 0.406, 0.124),
                (0, 1.744, 0.509, 0.024),
            ],
            "silk",
            8,
        )
    else:
        cyl("Traveller brim", 0, 1.79, 0, 0.371, 0.069, "wood", 12)
        loft(
            "Walking cap",
            [
                (0, 1.826, 0, 0.285, 0.285),
                (0.043, 1.974, 0.02, 0.211, 0.225),
                (0.117, 2.017, 0.013, 0.087, 0.087),
            ],
            "sage",
            10,
        )
        gem("Plume", 0.218, 2, 0.067, 0.091, 0.386, "apricot")
    export(name + "_head")


def company():
    torso(True)
    torso(False)
    layer("Arming sword")
    beam("Arming sword", (-0.431, 0.89, -0.25), (-0.791, 1.76, -0.316), 0.084, "chalkblue", 0.011)
    beam("Quillon", (-0.687, 0.96, -0.274), (-0.306, 1.132, -0.274), 0.068, "gold", 0.009)
    export("sword")
    layer("Kite shield")
    diamond("Kite shield", 0.462, 0.876, -0.362, 0.685, 1.02, 0.131, "gold", 0.018)
    diamond("Enamel panel", 0.462, 0.891, -0.434, 0.536, 0.835, 0.068, "navy")
    diamond("Oath", 0.462, 0.911, -0.477, 0.294, 0.502, 0.036, "frost")
    export("shield")
    layer("Arcane staff")
    beam("Staff", (-0.34, 0.021, -0.28), (-0.56, 1.72, -0.22), 0.101, "grain", 0.011)
    ring("Halo", -0.563, 1.958, -0.227, 0.263, 0.042, "gold", "vertical", 16)
    gem("Crystal", -0.563, 1.956, -0.227, 0.104, 0.476, "magic")
    export("staff")
    layer("Hunting bow")
    branch(
        "Yew",
        [
            (-0.341, 0.172, -0.238, 0.016),
            (-0.565, 0.482, -0.239, 0.046),
            (-0.441, 0.849, -0.242, 0.06),
            (-0.609, 1.294, -0.222, 0.051),
            (-0.367, 1.618, -0.241, 0.017),
        ],
        "grain",
    )
    beam("String", (-0.341, 0.172, -0.238), (-0.367, 1.618, -0.241), 0.012, "flax")
    export("bow")


def monsters():
    layer("Hollow guard")
    for s in (-1, 1):
        x = 0.235 * s
        box("Sabatons", x, 0.163, 0, 0.336, 0.317, 0.497, "ink", 0.042)
        beam("Armour", (x, 0.219, 0), (0.13 * s, 0.943, 0), 0.312, "lead", 0.06)
        beam("Mail", (0.368 * s, 1.334, 0), (0.562 * s, 0.78, -0.247), 0.26, "midnight", 0.04)
        ball("Gauntlet", 0.562 * s, 0.758, -0.24, 0.161, 0.197, 0.172, "brass", 8, 4)
        gem("Spike", 0.512 * s, 1.492, 0, 0.24, 0.74, "lead")
    loft(
        "Warlord",
        [
            (0, 0.539, 0, 0.46, 0.293),
            (0, 0.825, 0, 0.323, 0.231),
            (0, 1.322, 0, 0.511, 0.285),
            (0, 1.46, 0, 0.287, 0.221),
        ],
        "cairn",
        8,
    )
    diamond("Rune", 0, 1.147, -0.282, 0.426, 0.64, 0.12, "apricot")
    beam("Halberd", (0.56, 0.123, -0.257), (0.56, 2.38, -0.257), 0.073, "walnut")
    gem("Pike", 0.56, 2.327, -0.257, 0.186, 0.699, "stone")
    export("guard")
    layer("Hollow helm")
    ball("Helm", 0, 1.713, 0, 0.37, 0.361, 0.354, "lead")
    cyl("Brow", 0, 1.764, 0, 0.397, 0.066, "brass", 10)
    box("Visor", 0, 1.678, -0.319, 0.37, 0.092, 0.086, "lemon", 0.019)
    for s in (-1, 1):
        branch(
            "Horn",
            [(0.246 * s, 1.826, 0, 0.131), (0.44 * s, 1.973, 0, 0.105), (0.417 * s, 2.285, 0, 0.019)],
            "stone",
            7,
        )
    export("guard_head")

    layer("Wild game")
    ball("Torso", 0, 0.727, 0.188, 0.448, 0.399, 0.761, "ridge", 10, 5)
    ball("Ruff", 0, 0.892, -0.24, 0.486, 0.49, 0.439, "lead", 9, 4)
    for s in (-1, 1):
        for w in (-1, 1):
            x = 0.247 * s
            z = 0.46 * w + 0.168
            branch(
                "Paw",
                [
                    (x, 0.75, z, 0.169),
                    (x * 1.26, 0.411, z + 0.079, 0.142),
                    (x * 1.27, 0.146, z, 0.096),
                    (x * 1.27, 0.09, z - 0.141, 0.106),
                ],
                "ink",
            )
            ball("Pads", x * 1.27, 0.083, z - 0.097, 0.152, 0.085, 0.184, "lead", 7, 4)
    branch("Tail", [(0, 0.69, 0.641, 0.168), (0, 1.16, 1.021, 0.171), (0.16, 1.269, 1.25, 0.075)], "cairn")
    export("beast")
    for horn in (False, True):
        layer("Boar" if horn else "Shadow wolf")
        ball("Head", 0, 1.232, -0.533, 0.357, 0.343, 0.371, "ridge")
        ball("Muzzle", 0, 1.126, -0.812, 0.264, 0.181, 0.294, "stone", 9, 4)
        ball("Nose", 0, 1.147, -1.061, 0.147, 0.118, 0.112, "ink", 8, 4)
        for s in (-1, 1):
            gem("Ear", 0.264 * s, 1.539, -0.489, 0.161, 0.416 if horn else 0.579, "lead")
            ball("Eyes", 0.19 * s, 1.293, -0.822, 0.077, 0.049, 0.038, "lemon", 8, 4)
            if horn:
                branch(
                    "Tusk",
                    [
                        (0.128 * s, 1.028, -0.924, 0.077),
                        (0.305 * s, 1.116, -0.928, 0.061),
                        (0.363 * s, 1.315, -0.91, 0.017),
                    ],
                    "ivory",
                )
        export("boar_head" if horn else "wolf_head")

    layer("Crypt crawler")
    ball("Spider", 0, 0.71, 0.16, 0.531, 0.461, 0.626, "ink", 10, 5)
    for s in (-1, 1):
        for i in range(4):
            z = 0.51 - i * 0.354
            x = s * (0.67 + 0.19 * sin(i * tau / 6))
            branch(
                "Leg",
                [(0.19 * s, 0.69, z * 0.72, 0.126), (x, 1.02, z, 0.073), (x * 1.23, 0.042, z * 1.38, 0.039)],
                "plum",
                6,
            )
    gem("Marking", 0, 1.143, 0.143, 0.196, 0.176, "silk")
    export("crawler")
    layer("Many eyes")
    ball("Jaw", 0, 0.625, -0.47, 0.391, 0.31, 0.319, "lead", 8, 5)
    for s in (-1, 1):
        gem("Fangs", s * 0.16, 0.414, -0.742, 0.092, 0.29, "edge")
        for i in range(3):
            ball(
                "Venom",
                s * (0.063 + i * 0.098),
                0.681 + i * 0.062,
                -0.783 + 0.065 * i,
                0.059,
                0.058,
                0.062,
                "lemon",
                7,
                4,
            )
    export("crawler_head")

    layer("Oak golem")
    for s in (-1, 1):
        branch(
            "Walking roots",
            [(s * 0.325, 0.03, 0.089, 0.27), (s * 0.293, 0.689, 0.179, 0.237), (0, 1.06, 0, 0.303)],
            "grain",
        )
        branch(
            "Branches",
            [(s * 0.264, 1.111, 0, 0.291), (s * 0.614, 1.768, 0.11, 0.243), (s * 0.767, 2.35, 0.124, 0.04)],
            "bark",
        )
        branch(
            "Tines",
            [
                (s * 0.59, 1.625, 0.143, 0.161),
                (s * 0.866, 1.99, 0.122, 0.125),
                (s * 0.874, 2.19, 0.14, 0.044),
            ],
            "brass",
        )
    loft(
        "Chest",
        [(0, 0.42, 0, 0.382, 0.34), (0, 1.34, 0, 0.626, 0.376), (0, 1.65, 0, 0.307, 0.276)],
        "bark",
        9,
    )
    gem("Coal", 0, 1.181, -0.347, 0.21, 0.65, "lemon")
    export("golem")
    layer("Mask")
    ball("Crown", 0, 1.894, 0, 0.47, 0.391, 0.417, "grain", 8, 4)
    for s in (-1, 1):
        diamond("Eye", s * 0.197, 1.927, -0.36, 0.204, 0.147, 0.095, "lemon")
        gem("Crown", s * 0.216, 2.22, 0, 0.15, 0.584, "brass")
    export("golem_head")

    layer("Marsh serpent")
    for i in range(3):
        ring(
            "Coil",
            0,
            0.108 + i * 0.183,
            0,
            0.72 - i * 0.096,
            0.119,
            "plum" if i % 2 else "lead",
            n=16,
            ratio=0.81,
        )
    branch(
        "Neck",
        [(0, 0.349, 0, 0.197), (-0.16, 0.882, 0.02, 0.251), (0.078, 1.34, -0.153, 0.217)],
        "lavender",
        9,
    )
    export("serpent")
    layer("Hood")
    ball("Cobra", 0.097, 1.436, -0.254, 0.527, 0.493, 0.189, "plum", 10, 5)
    ball("Viper", 0.085, 1.484, -0.446, 0.281, 0.219, 0.323, "stone", 9, 4)
    for s in (-1, 1):
        gem("Eye", 0.085 + s * 0.157, 1.526, -0.703, 0.061, 0.118, "lemon")
        gem("Fang", 0.085 + s * 0.13, 1.259, -0.649, 0.041, 0.225, "chalk")
    export("serpent_head")

    layer("Wraith")
    loft(
        "Tattered cloak",
        [
            (0.32, 0.194, 0.291, 0.033, 0.052),
            (-0.019, 0.58, 0.17, 0.268, 0.186),
            (0.028, 1.147, 0.11, 0.519, 0.297),
            (0, 1.54, 0, 0.493, 0.262),
        ],
        "plum",
        9,
    )
    for s in (-1, 1):
        gem("Ghost flame", s * 0.479, 1.14, -0.284, 0.153, 0.658, "magic")
    export("wraith")
    layer("Phantom")
    ball("Hood", 0, 1.727, 0, 0.393, 0.49, 0.343, "navy")
    ball("Face", 0, 1.711, -0.237, 0.288, 0.267, 0.204, "ink", 9, 5)
    for s in (-1, 1):
        gem("Eyes", s * 0.14, 1.79, -0.41, 0.061, 0.128, "magic")
    export("wraith_head")


def health():
    layer("Enemy condition")
    ring("Engagement circle", 0, 0.039, 0, 0.971, 0.032, "rose", n=40)
    for s in (-1, 1):
        gem("Endstones", s * 0.932, 0.113, -1.216, 0.133, 0.222, "gold")
    box("Gilt lip", 0, 0.055, -1.216, 1.863, 0.071, 0.392, "gold", 0.018)
    box("Blackened iron", 0, 0.089, -1.216, 1.716, 0.043, 0.328, "ink", 0.011)
    export("condition")
    layer("Remaining health")
    box("Garnet", 0.81, 0.123, -1.216, 1.62, 0.039, 0.234, "rose")
    export("garnet")
