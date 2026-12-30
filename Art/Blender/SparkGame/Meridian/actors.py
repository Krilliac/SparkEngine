"""Brass clockwork keepers of the lunar, solar and stellar dials."""

from math import tau, sin, cos
from workshop import box, beam, ball, diamond, loft, cyl, branch, layer, export, gem, panel, ring


def guardian(role, main, edge, light):
    layer(role)
    for s in (-1, 1):
        x = s * 0.215
        z = s * 0.073
        box("Sole", x, 0.061, z - 0.044, 0.292, 0.122, 0.415, "ink", 0.039)
        box("Enamel boot", x, 0.152, z - 0.063, 0.29, 0.166, 0.412, main, 0.054)
        box("Toe guard", x, 0.159, z - 0.235, 0.251, 0.113, 0.093, "brass", 0.017)
        cyl("Ankle", x, 0.26, z, 0.102, 0.163, "bronze", 8)
        loft("Greave", [(x, 0.275, z, 0.139, 0.13), (x, 0.491, z, 0.169, 0.15)], main, 8)
        cyl("Knee band", x, 0.488, z, 0.173, 0.075, "gold", 8)
        ball("Hinge", x, 0.575, z, 0.134, 0.141, 0.137, "iron", 8, 4)
        diamond("Hinge cover", x, 0.579, z - 0.141, 0.164, 0.19, 0.057, edge)
        branch("Strut", [(x, 0.653, z, 0.109), (x * 0.849, 0.871, 0, 0.152)], "bronze", 8)
    loft(
        "Tasset",
        [(0, 0.713, 0, 0.417, 0.278), (0, 0.869, 0, 0.383, 0.259), (0, 0.969, 0, 0.261, 0.248)],
        main,
        10,
    )
    cyl("Hip drive", 0, 0.977, 0, 0.265, 0.229, "bronze", 8)
    loft(
        "Breastplate",
        [(0, 0.993, 0, 0.307, 0.251), (0, 1.268, 0, 0.418, 0.278), (0, 1.362, 0, 0.38, 0.254)],
        main,
        10,
    )
    ring("Reactor frame", 0, 1.202, -0.268, 0.158, 0.039, "brass", "upright", 14)
    ball("Reactor lens", 0, 1.202, -0.274, 0.131, 0.131, 0.098, light, 8, 4)
    for s in (-1, 1):
        x = 0.436 * s
        ball("Socket", x, 1.296, 0.009, 0.152, 0.151, 0.165, "iron", 8, 4)
        loft(
            "Pauldron",
            [
                (x, 1.228, 0.019, 0.209, 0.218),
                (x, 1.333, 0.019, 0.246, 0.239),
                (x, 1.479, 0.022, 0.163, 0.151),
            ],
            edge,
            8,
        )
        cyl("Edging", x, 1.365, 0.02, 0.249, 0.056, "brass", 8)
        wrist = (s * 0.648, 1.19 if s == -1 else 0.827, -0.261 if s == -1 else -0.171)
        branch("Elbow", [(x, 1.289, 0, 0.109), (s * 0.563, 0.991, 0.01, 0.115), (*wrist, 0.103)], "iron", 7)
        branch("Gauntlet", [(s * 0.562, 1.016, 0.011, 0.142), (*wrist, 0.139)], main, 8)
        ball("Hand", *wrist, 0.14, 0.157, 0.135, "bronze", 8, 4)
        if s == -1:
            gem("Spark", wrist[0], 1.478, wrist[2], 0.119, 0.311, "sun")
    cyl("Neck", 0, 1.459, 0, 0.186, 0.265, "gold", 9)
    loft(
        "Helmet",
        [
            (0, 1.502, 0, 0.244, 0.235),
            (0, 1.588, 0, 0.318, 0.286),
            (0, 1.891, 0, 0.312, 0.263),
            (0, 1.984, 0, 0.194, 0.177),
        ],
        main,
        12,
    )
    box("Faceplate", 0, 1.736, -0.238, 0.51, 0.257, 0.152, "ink", 0.059)
    for s in (-1, 1):
        box("Glow slit", s * 0.096, 1.744, -0.311, 0.066, 0.138, 0.024, light, 0.01)
        cyl("Receiver", s * 0.294, 1.778, 0.004, 0.081, 0.206, "brass", 8)
        gem("Cheek", s * 0.247, 1.583, -0.147, 0.055, 0.129, "gold", 5)
    loft(
        "Crown",
        [(0, 1.866, 0, 0.343, 0.29), (0, 1.949, 0, 0.275, 0.226), (0, 2.008, 0, 0.124, 0.117)],
        edge,
        10,
    )
    cyl("Crown base", 0, 1.985, 0, 0.171, 0.078, "brass", 8)
    if role == "lunar":
        panel(
            "Waxing moon",
            [
                (-0.233, 2.239),
                (-0.185, 2.066),
                (-0.094, 1.996),
                (0.047, 1.991),
                (0.181, 2.056),
                (0.263, 2.246),
                (0.122, 2.111),
                (-0.02, 2.097),
                (-0.131, 2.132),
            ],
            -0.03,
            0.084,
            "gold",
        )
        diamond("Star", 0.017, 2.217, -0.043, 0.123, 0.174, 0.064, "ice")
    if role == "solar":
        ball("Daylight", 0, 2.134, 0, 0.16, 0.162, 0.097, "sun", 9, 5)
        for i in range(7):
            a = (i - 3) * 0.55
            branch(
                "Ray",
                [
                    (0.142 * sin(a), 2.134 + 0.142 * cos(a), 0, 0.043),
                    (0.273 * sin(a), 2.134 + 0.273 * cos(a), 0, 0.006),
                ],
                "gold",
                5,
            )
    if role == "stellar":
        diamond("North star", 0, 2.18, 0, 0.257, 0.468, 0.123, "gold")
        diamond("Star corona", 0, 2.18, -0.017, 0.452, 0.153, 0.094, "ivory")
        diamond("Centre", 0, 2.18, -0.071, 0.111, 0.131, 0.046, "lilac")
    for s in (-1, 1):
        branch("Harness", [(s * 0.117, 1.323, 0.199, 0.045), (s * 0.177, 0.921, 0.208, 0.061)], "brass", 5)
    box("Escapement", 0, 1.172, 0.288, 0.372, 0.413, 0.17, "iron", 0.043)
    ring("Spring", 0, 1.177, 0.389, 0.126, 0.026, "gold", "upright", 12)
    beam("Winder", (0, 1.19, 0.325), (0, 1.19, 0.55), 0.077, "brass")
    for s in (-1, 1):
        ring("Key", s * 0.091, 1.19, 0.529, 0.095, 0.023, "gold", "upright", 10)
    # Seat the boots flush on the brass bezel without shifting the engine transform.
    export(role, (0, -0.079, 0))


def actors():
    guardian("lunar", "teal", "turquoise", "ice")
    guardian("solar", "clay", "scarlet", "sun")
    guardian("stellar", "indigo", "lilac", "cyan")
    layer("Workshop helper")
    for s in (-1, 1):
        cyl("Leg", s * 0.164, 0.299, 0, 0.074, 0.581, "brass", 7)
        box("Boot", s * 0.168, 0.104, -0.053, 0.214, 0.208, 0.336, "iron", 0.041)
    loft(
        "Subassembly",
        [(0, 0.377, 0, 0.239, 0.211), (0, 0.471, 0, 0.324, 0.28), (0, 0.824, 0, 0.315, 0.267)],
        "steel",
        9,
    )
    ring("Girdle", 0, 0.836, 0, 0.292, 0.043, "gold", n=15)
    ball("Housing", 0, 1.116, 0, 0.42, 0.377, 0.376, "brass", 10, 6)
    box("Visor", 0, 1.106, -0.281, 0.529, 0.221, 0.226, "ink", 0.05)
    box("Signal bar", 0, 1.107, -0.399, 0.423, 0.065, 0.017, "mint")
    cyl("Antenna", 0, 1.516, 0, 0.031, 0.249, "bronze", 6)
    gem("Emitter", 0, 1.729, 0, 0.078, 0.188, "sun", 6)
    for s in (-1, 1):
        branch(
            "Arms",
            [
                (s * 0.221, 0.691, 0, 0.119),
                (s * 0.479, 0.659, -0.09, 0.096),
                (s * 0.467, 0.476, -0.191, 0.092),
            ],
            "copper",
            7,
        )
    export("helper")
