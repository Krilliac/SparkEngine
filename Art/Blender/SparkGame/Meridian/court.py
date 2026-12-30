"""Meridian's inlaid floor, mechanical selectors and observatory architecture."""

from math import tau, sin, cos
from workshop import layer, export, co, make, loft, cyl, ball, box, beam, branch, ring, panel, gem, diamond


def floor():
    layer("Midnight brass and ceramics")
    pts = [co(x, -0.009, z) for z in (-14, 22) for x in (-18, 24)]
    ob = make("Map of the seven skies", pts, [(0, 2, 3, 1)], "navy")
    uv = ob.data.uv_layers.new(name="Star chart")
    for li, loop in enumerate(ob.data.loops):
        idx = loop.vertex_index
        uv.data[li].uv = (idx % 2, idx // 2)
    export("map")

    layer("Calibration bezel")
    # The teeth and the fixed index share the six-notch rhythm.
    for i in range(6):
        a = i * tau / 6
        x, z = sin(a), cos(a)
        box(
            "Feather key",
            x * 1.249,
            0.044,
            z * 1.249,
            0.115,
            0.072,
            0.223,
            "sun" if i == 3 else "zinc",
            0.009,
            i * 60,
        )
    for a, b, r, c in (
        (0.008, 0.034, 1.234, "bronze"),
        (0.049, 0.065, 1.163, "navy"),
        (0.059, 0.079, 1.082, "ink"),
    ):
        loft("Machined seat", [(0, a - 0.023, 0, r, r), (0, b, 0, r * 0.999, r * 0.999)], c, 32)
    for r, y, t, m in (
        (1.217, 0.079, 0.05, "brass"),
        (1.142, 0.087, 0.028, "zinc"),
        (0.849, 0.092, 0.036, "brass"),
    ):
        ring("Bezel", 0, y, 0, r, t, m, n=32)
    for s in (-1, 1):
        beam("Alignment brackets", (s * 0.266, 0.095, -1.395), (0, 0.095, -1.237), 0.101, "gold")

    export("bezel")

    layer("Driven hand")
    # Points south at the fixed double-chevron when yaw is zero.
    for s in (-1, 1):
        beam("Compass", (0.281 * s, 0.159, -0.736), (0, 0.159, -1.163), 0.101, "cyan", 0.015)
    vs = [
        co(x, y, z)
        for y in (0.116, 0.207)
        for x, z in [(0, -1.155), (0.171, -0.715), (0, -0.862), (-0.171, -0.715)]
    ]
    make(
        "Arrow",
        vs,
        [(0, 1, 2), (0, 2, 3), (4, 6, 5), (4, 7, 6), (0, 4, 5, 1), (1, 5, 6, 2), (2, 6, 7, 3), (3, 7, 4, 0)],
        "ivory",
    )
    ring("Rotor", 0, 0.129, 0, 0.741, 0.035, "turquoise", n=28)
    export("pointer")


def palace():
    layer("Sun Court")
    for i in range(7):
        x = -16.5 + i * 6.5
        z = 15.9
        h = 8.78 if i in (0, 3, 6) else 7.51
        loft(
            "Limestone base",
            [(x, -0.038, z, 1.143, 1.136), (x, 0.351, z, 1.025, 1.022), (x, 0.597, z, 0.772, 0.78)],
            "alabaster",
            8,
        )
        loft(
            "Sextant pillar",
            [(x, 0.543, z, 0.771, 0.77), (x, h * 0.717, z, 0.554, 0.561), (x, h - 0.133, z, 0.653, 0.654)],
            "navy",
            8,
        )
        for j, y in enumerate((0.641, 1.179, h * 0.659, h - 0.271, h)):
            cyl("Collar", x, y, z, 0.81 if j < 2 else 0.701, 0.152, "brass" if j % 2 == 0 else "steel", 8)
        for s in (-1, 1):
            beam(
                "Fluted edge",
                (x + 0.381 * s, 0.68, z - 0.588),
                (x + 0.276 * s, h - 0.284, z - 0.464),
                0.088,
                "sand",
            )
        diamond("Rose window", x, h * 0.47, z - 0.703, 0.714, 1.819, 0.109, "brass")
        diamond("Aquamarine", x, h * 0.47, z - 0.775, 0.548, 1.419, 0.052, "cyan")
        cyl("Cornice", x, h + 0.18, z, 0.871, 0.275, "alabaster", 8)
        loft(
            "Cupola",
            [
                (x, h + 0.31, z, 0.78, 0.78),
                (x, h + 0.521, z, 0.86, 0.86),
                (x, h + 0.997, z, 0.564, 0.561),
                (x, h + 1.378, z, 0.092, 0.091),
            ],
            "teal",
            10,
        )
        gem("Finial", x, h + 1.447, z, 0.18, 0.61, "gold", 6)
        if i == 6:
            continue
        # Each bay has an open elliptic fanlight above the three lancets.
        for size, mat, depth in ((0.339, "navy", 0), (0.117, "gold", -0.148)):
            branch(
                "Glazed vault",
                [
                    (x + 3.25 - 3.25 * cos(j * tau / 24), 5.308 + 2.919 * sin(j * tau / 24), z + depth, size)
                    for j in range(13)
                ],
                mat,
                7,
            )
        for k in range(3):
            xx = x + 1.083 + k * 2.166
            branch(
                "Fanlight",
                [
                    (xx - 1.088 * cos(j * tau / 20), 4.006 + 1.952 * sin(j * tau / 20), z, 0.085)
                    for j in range(11)
                ],
                "sand",
                5,
            )
            if k < 2:
                box("Mullion", xx + 1.07, 2.497, z, 0.149, 3.523, 0.116, "gold")
            diamond("Bell", xx, 4.956, z, 0.411, 0.903, 0.063, "sun" if k == 1 else "turquoise")
        box("Low parapet", x + 3.25, 0.494, z, 5.707, 1.015, 0.553, "steel")
        for h0, m in ((0.283, "bronze"), (1.048, "sand")):
            box("Rail", x + 3.25, h0, z, 5.774, 0.092, 0.667, m)
        diamond("Keystone", x + 3.25, 7.089, z - 0.149, 1.36, 1.74, 0.29, "bronze")
        diamond("Keystone sapphire", x + 3.25, 7.089, z - 0.328, 0.862, 1.223, 0.121, "ice")
    for s in (-1, 1):
        x = 3 + s * 20.21
        for i in range(3):
            z = 4.51 + i * 4.138
            hh = 4.618 + i * 1.23
            loft(
                "Lantern pier",
                [
                    (x, -0.02, z, 0.843, 0.834),
                    (x, 0.46, z, 0.874, 0.882),
                    (x, 0.741, z, 0.723, 0.728),
                    (x, hh, z, 0.422, 0.421),
                ],
                "navy",
                8,
            )
            cyl("Copper cradle", x, hh, z, 0.664, 0.192, "brass", 8)
            gem("Lighthouse", x, hh + 0.617, z, 0.514, 1.461, "cyan", 9)
            for j in (-1, 1):
                beam("Lens guard", (x, hh, z + j * 0.483), (x, hh + 1.115, z + j * 0.312), 0.077, "gold")
    export("arcade")

    layer("Reading lamps")
    for s in (-1, 1):
        for i in range(4):
            x = 3 + s * (6.631 + 2.867 * i)
            z = -6.41
            loft(
                "Lamp plinth",
                [
                    (x, -0.017, z, 0.491, 0.487),
                    (x, 0.132, z, 0.504, 0.522),
                    (x, 0.228, z, 0.385, 0.392),
                    (x, 0.815, z, 0.312, 0.31),
                ],
                "navy",
                8,
            )
            cyl("Copper lip", x, 0.851, z, 0.428, 0.095, "brass", 8)
            gem("Point light", x, 1.16, z, 0.279, 0.644, "ice" if i % 2 else "sun", 7)
            ring("Optical brace", x, 1.162, z, 0.431, 0.041, "brass", "upright", 14)
            if i > 0:
                box("Bronze rail", x - s * 1.433, 0.336, z, 2.867, 0.517, 0.34, "iron")
                box("Strip", x - s * 1.433, 0.629, z, 2.867, 0.052, 0.41, "brass")
    # Three orange floor lanterns guide the approach. They stay below the optical axis.
    for i in range(7):
        for s in (-1, 1):
            x = 3 + s * 3.056
            z = -2.975 - i * 0.927
            box("Riveted stud", x, 0.013, z, 0.271, 0.044, 0.391, "bronze", 0.012)
            box("Star path", x, 0.046, z, 0.136, 0.031, 0.305, "sun" if i % 2 else "cyan")
    export("lamps")
