"""A guild courier, recognisable from behind by a white compass badge, folded cape and brass mail tube."""

from workshop import layer, export, loft, box, beam, ring, diamond, ball, panel, cyl, gem
from math import sin, cos


def courier():
    layer("North post courier")
    # Facing north (+Z), in the same local metres as character.obj.
    for s in (-1, 1):
        x = s * 0.15
        z = 0.06 * s
        loft(
            "Boot",
            [
                (x, 0, z + 0.029, 0.132, 0.186),
                (x, 0.082, z + 0.048, 0.134, 0.185),
                (x, 0.191, z, 0.101, 0.118),
                (x, 0.39, z, 0.108, 0.098),
            ],
            "wood",
            8,
        )
        loft(
            "Cuff",
            [(x, 0.3, z, 0.102, 0.101), (x, 0.39, z, 0.128, 0.127), (x, 0.417, z, 0.125, 0.126)],
            "brass",
            8,
        )
        loft(
            "Trousers",
            [
                (x, 0.37, z, 0.095, 0.104),
                (x, 0.52, z + 0.031, 0.117, 0.107),
                (s * 0.121, 0.92, 0, 0.144, 0.132),
            ],
            "navy",
            8,
        )
        ball("Knee", x, 0.50, z + 0.109, 0.102, 0.128, 0.05, "gold", 8, 4)
    loft(
        "Coat",
        [
            (0, 0.71, 0, 0.295, 0.209),
            (0, 0.93, 0, 0.236, 0.175),
            (0, 1.23, 0, 0.291, 0.20),
            (0, 1.34, 0, 0.223, 0.139),
        ],
        "azure",
        10,
    )
    loft("Hem", [(0, 0.696, 0, 0.308, 0.209), (0, 0.75, 0, 0.296, 0.213)], "flax", 10)
    loft("Girdle", [(0, 0.91, 0, 0.262, 0.183), (0, 0.998, 0, 0.254, 0.179)], "wood", 10)
    diamond("Buckle", 0, 0.956, 0.19, 0.155, 0.145, 0.03, "gold")
    for s in (-1, 1):
        hand = (s * 0.356, 0.823, 0.09 + s * 0.027)
        elbow = (s * 0.355, 1.054, 0.018 + s * 0.035)
        beam("Sleeve", (s * 0.241, 1.258, 0), elbow, 0.147, "lake")
        beam("Leather", elbow, hand, 0.155, "wood")
        ball("Gauntlet", *hand, 0.098, 0.108, 0.095, "brass", 8, 5)
        ball("Shoulder guard", s * 0.291, 1.24, 0, 0.159, 0.139, 0.205, "brass", 9, 5)
        ball("Mantle", s * 0.281, 1.304, 0, 0.148, 0.116, 0.199, "flax", 9, 5)
        diamond("Guild mark", s * 0.284, 1.29, -0.185, 0.13, 0.097, 0.029, "teal")
        box("Letter pouch", s * 0.241, 0.904, 0.133, 0.14, 0.163, 0.109, "copper", 0.021)
        box("Snap", s * 0.241, 0.936, 0.192, 0.041, 0.034, 0.033, "gold")
    panel(
        "Travel cape",
        [(-0.247, 1.32), (0.202, 1.32), (0.32, 0.49), (0.128, 0.534), (-0.123, 0.39), (-0.299, 0.511)],
        -0.232,
        0.09,
        "navy",
    )
    panel(
        "Lining",
        [(-0.204, 1.32), (0.166, 1.32), (0.278, 0.552), (0.12, 0.601), (-0.119, 0.455), (-0.262, 0.575)],
        -0.282,
        0.025,
        "azure",
    )
    diamond("Back badge", 0, 0.99, -0.306, 0.334, 0.424, 0.026, "light")
    diamond("Blue enamel", 0, 0.99, -0.33, 0.235, 0.327, 0.027, "teal")
    diamond("Compass", 0, 0.99, -0.35, 0.091, 0.289, 0.027, "ivory")
    diamond("Wings", 0, 0.99, -0.35, 0.235, 0.077, 0.029, "ivory")
    cyl("Mail tube", -0.29, 1.012, -0.29, 0.057, 0.614, "wood", 10)
    for y in (0.717, 0.828, 1.196, 1.317):
        cyl("Seal", -0.29, y, -0.29, 0.072, 0.049, "gold", 10)
    ball("Scarf", 0, 1.388, 0, 0.277, 0.109, 0.21, "silk", 10, 6)
    panel(
        "Ribbon",
        [(0.08, 1.42), (0.251, 1.491), (0.52, 1.368), (0.474, 1.327), (0.522, 1.253), (0.218, 1.324)],
        -0.214,
        0.066,
        "silk",
    )
    loft(
        "Closed helmet",
        [
            (0, 1.406, 0, 0.147, 0.157),
            (0, 1.536, 0, 0.226, 0.226),
            (0, 1.718, 0, 0.23, 0.224),
            (0, 1.815, 0, 0.152, 0.126),
        ],
        "ink",
        12,
    )
    ball("Sallet", 0, 1.713, -0.021, 0.244, 0.183, 0.24, "teal", 12, 7)
    ring("Reinforced rim", 0, 1.692, 0, 0.249, 0.038, "gold", n=14)
    diamond("Visor", 0, 1.57, 0.221, 0.32, 0.061, 0.042, "glass")
    for s in (-1, 1):
        box("Cheek guard", s * 0.189, 1.536, 0.082, 0.089, 0.251, 0.214, "brass", 0.026)
        beam("Wing tip", (s * 0.184, 1.682, -0.025), (s * 0.339, 1.841, -0.112), 0.051, "flax")
    ball("Plume", 0, 1.88, -0.07, 0.08, 0.078, 0.14, "silk", 8, 4)
    beam("Scarlet plume", (0, 1.88, -0.11), (-0.056, 1.81, -0.34), 0.103, "wine")
    export("courier")
