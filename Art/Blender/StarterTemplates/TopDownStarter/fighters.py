"""Switchyard 09. Mint pilot, pursuit hornet and flux battery at their runtime pivots."""

from math import tau, cos, sin, pi
from canvas import layer, make, co, export, loft, box, beam, ring, panel, cyl, ball, gem


def plate(label, polygon, y, h, mat, bevel=0):
    # Extrude across the deck plane, preserving clockwise winding after x reflection.
    n = len(polygon)
    if sum(a * d - b * c for (a, b), (c, d) in zip(polygon, polygon[1:] + polygon[:1])) > 0:
        polygon = polygon[::-1]
    verts = [co(x, y + t * h * 0.5, z) for t in (-1, 1) for x, z in polygon]
    faces = [tuple(reversed(range(n))), tuple(range(n, n * 2))]
    for i in range(n):
        j = (i + 1) % n
        faces.append((i, j, n + j, n + i))
    return make(label, verts, faces, mat, bevel)


def dial(label, x, y, z, inner, outer, start, end, key, steps):
    def point(radius, angle):
        return (x + radius * sin(angle), z + radius * cos(angle))

    a = [start + (end - start) * i / steps for i in range(steps + 1)]
    pts = [point(outer, q) for q in a] + [point(inner, q) for q in reversed(a)]
    plate(label, pts, y, 0.008, key)


def selector(color, r):
    for a in (0, pi):
        dial("Contact stripe", 0, 0.021, 0, r - 0.085, r, a + 0.239, a + pi - 0.239, color, 19)
    cyl("Contact", 0, 0.008, 0, r * 0.81, 0.009, "void", 16)
    for i in (-1, 1):
        box("Bearing", i * (r - 0.058), 0.021, 0, 0.084, 0.009, 0.18, "white")
    plate("Heading", [(-0.168, r - 0.041), (0, r + 0.163), (0.168, r - 0.041)], 0.017, 0.012, color)


layer("Kite pilot")
selector("mint", 0.703)
for s in (-1, 1):
    x = s * 0.188
    z = 0.109 if s == 1 else -0.094
    box("Tread", x, 0.066, z, 0.251, 0.132, 0.382, "ink", 0.037)
    box("Toe", x, 0.14, z + 0.064, 0.282, 0.178, 0.333, "sea", 0.031)
    box("Kick plate", x, 0.182, z + 0.171, 0.277, 0.102, 0.128, "mint", 0.028)
    box("Boot", x, 0.297, z - 0.064, 0.248, 0.317, 0.274, "steel", 0.047)
    box("Shin", x, 0.336, z + 0.036, 0.245, 0.287, 0.178, "jade", 0.033)
    box("Heel", x, 0.276, z - 0.185, 0.198, 0.092, 0.078, "spark", 0.014)
    beam("Link", (x, 0.41, z), (s * 0.16, 0.568, 0), 0.167, "coal", 0.012)
loft(
    "Suit",
    [(0, 0.459, 0, 0.287, 0.228), (0, 0.767, 0, 0.364, 0.254), (0, 0.933, 0, 0.305, 0.234)],
    "navy",
    8,
    0.5,
    0.024,
)
box("Harness", 0, 0.748, 0.146, 0.559, 0.333, 0.203, "shell", 0.063)
box("Edge", 0, 0.593, 0.219, 0.293, 0.071, 0.092, "mint", 0.011)
box("Pilot core", 0, 0.816, 0.246, 0.191, 0.158, 0.055, "copper", 0.021)
box("Pilot core", 0, 0.816, 0.277, 0.132, 0.083, 0.029, "amber", 0.011)
box("Compressor", 0, 0.736, -0.242, 0.522, 0.55, 0.278, "deep", 0.042)
box("Ceramic shell", 0, 0.807, -0.337, 0.432, 0.358, 0.145, "shell", 0.034)
for y in [0.733, 0.796, 0.859]:
    box("Vent", 0, y, -0.416, 0.268, 0.027, 0.023, "navy")
for s in (-1, 1):
    x = s * 0.39
    ball("Gasket", x, 0.817, 0.004, 0.175, 0.173, 0.183, "ink", 9, 4)
    box("Pauldron", x, 0.936, -0.048, 0.307, 0.217, 0.404, "jade", 0.058)
    box("Cap", x, 0.989, -0.064, 0.291, 0.168, 0.346, "mint", 0.052)
    box("Stripe", x, 1.069, -0.104, 0.25, 0.021, 0.053, "white", 0.007)
    beam("Bicep", (x, 0.86, 0), (s * 0.488, 0.597, 0.11), 0.22, "coal", 0.043)
    box("Power gauntlet", s * 0.462, 0.669, 0.209, 0.269, 0.296, 0.308, "shell", 0.051)
    box("Knuckles", s * 0.462, 0.705, 0.336, 0.259, 0.255, 0.163, "mint", 0.043)
    box("Palm", s * 0.445, 0.647, 0.429, 0.215, 0.191, 0.085, "deep", 0.023)
    for j in (-1, 1):
        box("Fingers", s * 0.445 + j * 0.049, 0.652, 0.466, 0.076, 0.132, 0.05, "navy", 0.013)
    cyl("Cell", s * 0.207, 0.753, -0.318, 0.073, 0.44, "iron", 8)
    cyl("Cartridge", s * 0.207, 0.811, -0.318, 0.083, 0.252, "mint", 8)
loft(
    "Helmet",
    [
        (0, 0.981, -0.024, 0.22, 0.209),
        (0, 1.069, -0.012, 0.329, 0.308),
        (0, 1.321, -0.021, 0.355, 0.337),
        (0, 1.454, -0.053, 0.246, 0.25),
        (0, 1.486, -0.067, 0.128, 0.151),
    ],
    "white",
    12,
    0.5,
    0.016,
)
box("Visor", 0, 1.232, 0.217, 0.587, 0.249, 0.222, "navy", 0.083)
box("Visor glass", 0, 1.245, 0.274, 0.548, 0.214, 0.158, "ink", 0.058)
for s in (-1, 1):
    beam("Optics", (s * 0.067, 1.224, 0.356), (s * 0.18, 1.257, 0.356), 0.042, "mint", 0.006)
    box("Ear", s * 0.346, 1.223, -0.053, 0.112, 0.214, 0.206, "sea", 0.034)
    box("Speaker", s * 0.391, 1.247, -0.053, 0.055, 0.149, 0.146, "mint", 0.016)
    beam("V fin", (s * 0.294, 1.293, -0.119), (s * 0.481, 1.545, -0.27), 0.084, "jade", 0.02)
    beam("Tip", (s * 0.428, 1.475, -0.233), (s * 0.489, 1.568, -0.283), 0.09, "mint", 0.017)
    beam("Roof chevron", (s * 0.131, 1.475, -0.121), (0, 1.477, 0.071), 0.076, "sea", 0.008)
box("Scarf", 0, 1.024, -0.246, 0.471, 0.102, 0.2, "flame", 0.042)
for i in (-1, 1):
    plate(
        "Streamers",
        [
            (i * 0.035, -0.28),
            (i * 0.214, -0.224),
            (i * 0.345, -0.651),
            (i * 0.23, -0.556),
            (i * 0.17, -0.658),
        ],
        1.003,
        0.047,
        "amber" if i < 0 else "flame",
        0.008,
    )
export("kite", scale=(2.5,) * 3)


def rotor(x, y, z, s):
    ring("Duct", x, y, z, 0.365, 0.065, "ink", "flat", 24)
    ring("Rotor rim", x, y + 0.035, z, 0.369, 0.041, "red", "flat", 24)
    ring("Safety strip", x, y + 0.069, z, 0.354, 0.014, "salmon", "flat", 24)
    for i in range(5):
        a = i * tau / 5 + 0.16
        points = [
            (x + r * sin(a + q * s), z + r * cos(a + q * s))
            for r, q in ((0.052, 0), (0.264, 0.293), (0.296, 0.621), (0.194, 0.712), (0.042, 0.551))
        ]
        plate("Blade", points, y, 0.031, "fire" if i % 2 else "iron", 0.007)
    cyl("Bearing", x, y, z, 0.122, 0.184, "maroon", 9)
    cyl("Rotor light", x, y + 0.086, z, 0.084, 0.067, "coral", 9)
    for i in range(2):
        a = i * pi + 0.41
        dial("Band", x, y + 0.087, z, 0.352, 0.406, a, a + 0.54, "sun", 6)


layer("Razor pursuit drone")
selector("red", 0.677)
loft(
    "Hornet",
    [
        (0, 0.682, 0, 0.188, 0.224),
        (0, 0.81, 0.013, 0.312, 0.382),
        (0, 1.137, 0, 0.279, 0.316),
        (0, 1.245, -0.031, 0.186, 0.241),
    ],
    "maroon",
    9,
    0.5,
    0.017,
)
box("Mask", 0, 0.956, 0.249, 0.501, 0.252, 0.305, "ink", 0.068)
box("Face plate", 0, 0.943, 0.396, 0.387, 0.102, 0.069, "fire", 0.021)
box("Laser", 0, 0.953, 0.438, 0.221, 0.056, 0.036, "sun", 0.012)
for s in (-1, 1):
    beam("Wing spar", (s * 0.132, 0.915, 0), (s * 0.606, 0.993, -0.065), 0.171, "scarlet", 0.022)
    beam("Rear fork", (s * 0.073, 0.929, -0.141), (s * 0.329, 1.146, -0.54), 0.079, "red", 0.014)
    beam("Mandible", (s * 0.194, 0.773, 0.218), (s * 0.293, 0.686, 0.496), 0.074, "scarlet", 0.012)
    beam("Stinger", (s * 0.293, 0.686, 0.496), (s * 0.263, 0.724, 0.611), 0.053, "salmon")
    rotor(s * 0.619, 0.982, -0.027, s)
    plate(
        "Delta armor",
        [(s * 0.21, -0.43), (s * 0.391, -0.233), (s * 0.348, 0.224), (s * 0.083, 0.447), (s * 0.034, -0.096)],
        1.166,
        0.131,
        "red",
        0.019,
    )
    beam("Wing stripe", (s * 0.238, 1.243, -0.234), (s * 0.153, 1.25, 0.111), 0.048, "salmon", 0.005)
plate(
    "Spine",
    [(-0.109, -0.279), (0, -0.533), (0.109, -0.279), (0.052, 0.289), (0, 0.354), (-0.052, 0.289)],
    1.247,
    0.085,
    "ink",
    0.019,
)
for i in range(3):
    box("Heat sink", 0, 1.293, -0.206 + i * 0.107, 0.13 - 0.018 * i, 0.026, 0.052, "gold")
export("razor", scale=(2.4,) * 3)

layer("Gold flux cartridge")
# The rotating outer cage and top markings remain legible from the overhead lens.
cyl("Capacitor", 0, 1.018, 0, 0.359, 0.566, "amber", 10)
for j in (-1, 1):
    cyl("Collar", 0, 1.018 + j * 0.305, 0, 0.424, 0.137, "copper", 10, 0.014)
    cyl("Terminal", 0, 1.018 + j * 0.384, 0, 0.37, 0.072, "gold", 10)
    ring("Filament", 0, 1.018 + j * 0.214, 0, 0.354, 0.024, "sun", "flat", 18)
for i in range(5):
    a = i * tau / 5
    x, z = 0.39 * sin(a), 0.39 * cos(a)
    beam("Stay", (x, 0.734, z), (x, 1.32, z), 0.081, "flame", 0.016)
cyl("Black label", 0, 1.454, 0, 0.311, 0.047, "dark", 10)
plate(
    "Bolt",
    [
        (-0.181, -0.007),
        (0.048, 0.248),
        (0.143, 0.248),
        (0.048, 0.058),
        (0.178, 0.058),
        (-0.058, -0.249),
        (-0.128, -0.249),
        (-0.062, -0.007),
    ],
    1.49,
    0.035,
    "amber",
    0.004,
)
for j in range(3):
    a = tau * j / 3
    dial("Floating guard", 0, 0.615, 0, 0.452, 0.509, a + 0.292, a + 1.81, "amber", 11)
    gem("Sparks", 0.477 * sin(a), 1.221, 0.477 * cos(a), 0.057, 0.185, "sun", 5)
export("flux", origin=(0, 0.1, 0), scale=(2.3,) * 3)
