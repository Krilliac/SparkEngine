"""Low magnetic covers, perimeter safety rails and off-court infrastructure."""

from math import pi, tau, cos, sin
from canvas import layer, make, co, export, loft, box, beam, ring, panel, cyl, ball, gem
from fighters import dial, plate

for team, color, light in [
    ("South", "jade", "mint"),
    ("North", "scarlet", "fire"),
    ("West", "violet", "lavender"),
]:
    layer(team + " guard rail")
    box("Service ledge", 0, -0.527, 0, 20.8, 1.13, 0.88, "coal", 0.108)
    box("Cable tray", 0, 0.103, 0, 20.641, 0.284, 0.704, "iron", 0.067)
    for i in range(10):
        x = -9 + i * 2
        box("Shield", x, 0.419, 0, 1.931, 0.459, 0.541, "dark", 0.093)
        box("Track", x, 0.621, 0, 1.686, 0.113, 0.337, color, 0.023)
        box("Signal", x, 0.696, 0, 1.59, 0.043, 0.122, light, 0.01)
        for s in (-1, 1):
            box("Inlay", x, 0.331, s * 0.266, 1.637, 0.067, 0.053, light)
    for i in range(11):
        x = -10 + i * 2
        box("Breaker", x, 0.365, 0, 0.263, 0.739, 0.708, "coal", 0.038)
        box("Shunt", x, 0.728, 0, 0.264, 0.086, 0.555, "steel", 0.029)
    export(team.lower(), scale=(20, 2, 0.5))

layer("Magnetic baffle")
# Base 4.20 x 0.84 m before removing scene scale. Half-width bounds use the same dimensions.
box("Footing", 0, 0.106, 0, 4.2, 0.212, 0.84, "dark", 0.055)
box("Stand", 0, 0.281, 0, 4.042, 0.218, 0.69, "iron", 0.052)
for s in (-1, 1):
    box("Strip", 0, 0.161, s * 0.397, 3.75, 0.039, 0.042, "ultra")
    x = s * 1.721
    box("Terminal", x, 0.611, 0, 0.71, 0.941, 0.746, "coal", 0.098)
    box("Shield cap", x, 0.96, 0, 0.66, 0.226, 0.73, "steel", 0.038)
    box("Armour", x, 1.086, 0, 0.433, 0.048, 0.595, "alloy", 0.009)
    for i in (-1, 0, 1):
        box("Thermal gap", x + i * 0.108, 1.119, 0.067, 0.054, 0.023, 0.304, "ink", 0.005)
    for j in (-1, 1):
        box("Reflector", x, 0.691, j * 0.367, 0.471, 0.121, 0.039, "gold", 0.019)
        box("Caution", x, 0.483, j * 0.371, 0.301, 0.091, 0.021, "flame")
        box("Foot bolts", s * 1.953, 0.212, j * 0.346, 0.091, 0.029, 0.084, "alloy")
box("Electroplate", 0, 0.679, 0, 2.786, 0.686, 0.472, "violet", 0.045)
box("Shield rail", 0, 1.025, 0, 2.797, 0.143, 0.547, "ink", 0.032)
for s in (-1, 1):
    box("Grid", 0, 0.673, s * 0.241, 2.713, 0.361, 0.038, "indigo", 0.013)
    box("Charge", 0, 0.683, s * 0.257, 2.722, 0.042, 0.029, "lavender")
    for i in range(8):
        box("Terminal plate", -1.23 + i * 0.346, 0.758, s * 0.261, 0.145, 0.087, 0.015, "violet")
for i in range(9):
    x = (i - 4) * 0.302
    plate(
        "Warning",
        [(x - 0.133, -0.214), (x + 0.021, -0.214), (x + 0.158, 0.214), (x - 0.008, 0.214)],
        1.103,
        0.021,
        "violet" if i % 3 else "alloy",
    )
export("baffle", scale=(4.2, 1.2, 0.84))

layer("Saddle tower")
# Polygonal ventilation towers repeat outside all four corners.
for y, w, h, k in [
    (-1.501, 1.8, 3.002, "ink"),
    (0.134, 1.794, 0.268, "lead"),
    (0.406, 1.529, 0.451, "iron"),
    (0.799, 1.254, 0.68, "navy"),
    (1.161, 1.478, 0.131, "lead"),
    (1.349, 1.246, 0.207, "coal"),
]:
    box("Socket", 0, y, 0, w, h, w, k, 0.064)
for s in (-1, 1):
    box("Beam", s * 0.702, 0.89, 0, 0.135, 0.673, 0.946, "steel", 0.029)
    box("Light", 0, 0.811, s * 0.632, 0.813, 0.082, 0.042, "lavender")
cyl("Exhaust", 0, 1.461, 0, 0.514, 0.105, "ink", 12)
ring("Strobe", 0, 1.522, 0, 0.51, 0.044, "lavender", "flat", 12)
for i in range(-2, 3):
    box("Intake", 0, 1.531, i * 0.169, 0.918 - 0.121 * abs(i), 0.058, 0.041, "iron")
cyl("Beacon", 0, 1.709, 0, 0.179, 0.383, "red", 7)
cyl("Aerial", 0, 2.303, 0, 0.047, 1.029, "steel", 7)
ball("Strobe", 0, 2.884, 0, 0.11, 0.11, 0.11, "fire", 8, 4)
export("tower")

layer("Power exchange")
for x in (-1.49, 1.49):
    box("Pier", x, -0.23, 0, 0.319, 3.934, 0.655, "coal", 0.057)
    box("Bumper", x, 1.619, 0, 0.414, 0.405, 0.854, "iron", 0.041)
box("Sign", 0, 1.521, 0, 3.871, 1.144, 0.456, "indigo", 0.068)
box("Screen", 0, 1.521, -0.228, 3.532, 0.884, 0.058, "ink", 0.029)
for s in (-1, 1):
    box("Track", 0, 1.527 + s * 0.522, 0, 3.516, 0.064, 0.525, "pink", 0.018)
    for i in range(3):
        x = s * (0.917 + i * 0.29)
        for j in (-1, 1):
            beam(
                "Direction",
                (x, 1.53 + j * 0.269, -0.282),
                (x - s * 0.166, 1.53, -0.282),
                0.102,
                "lavender" if i == 1 else "pink",
                0.009,
            )
for x, num in [(-0.316, 0), (0.316, 9)]:
    for j in [-1, 1] if num == 0 else [-1, 0, 1]:
        box("Digit", x, 1.531 + j * 0.321, -0.289, 0.384, 0.097, 0.05, "white")
    for u in (-1, 1):
        for v in (-1, 1):
            if num == 9 and u == v == -1:
                continue
            box("Digit", x + u * 0.199, 1.531 + v * 0.163, -0.289, 0.104, 0.288, 0.054, "white")
export("marquee")

layer("Metro express")
box("Motor", 0, -2.039, 0, 2.163, 0.589, 9.05, "ink", 0.12)
box("Express", 0, -1.176, 0, 2.354, 1.669, 9.441, "shell", 0.235)
box("Roof", 0, -0.319, 0, 2.038, 0.196, 8.959, "lead", 0.087)
for i in range(-3, 4):
    z = i * 1.195
    box("Heat shield", 0, -0.188, z, 1.787, 0.097, 1.072, "steel" if i % 2 == 0 else "iron", 0.052)
    if abs(i) % 2:
        for j in range(4):
            box("Slot", 0, -0.126, z - 0.299 + j * 0.185, 1.131, 0.044, 0.076, "coal")
for s in (-1, 1):
    box("Stripe", s * 1.131, -1.669, 0, 0.111, 0.196, 9.242, "fuchsia")
    box("Neon", s * 1.015, -0.296, 0, 0.097, 0.084, 8.541, "pink")
    box("Visor", 0, -0.821, s * 4.633, 1.988, 0.689, 0.216, "indigo", 0.079)
    for j in range(6):
        x = s * 1.154
        z = -3.381 + j * 1.347
        box("Car window", x, -0.948, z, 0.066, 0.567, 1.151, "navy", 0.025)
        box("Reflected light", x + s * 0.035, -0.896, z, 0.018, 0.086, 0.994, "light")
    for j in (-1, 1):
        box(
            "Headlamp",
            j * 0.708,
            -1.424,
            s * 4.741,
            0.472,
            0.139,
            0.088,
            "amber" if s > 0 else "white",
            0.023,
        )
for sign in (-1, 1):
    z = sign * 3.632
    for j in range(3):
        q = z + 0.294 * (j - 1)
        beam("Arrow", (-0.528, -0.119, q - 0.101), (0, -0.119, q + 0.083), 0.084, "pink", 0.014)
        beam("Arrow", (0, -0.119, q + 0.083), (0.528, -0.119, q - 0.101), 0.084, "pink", 0.014)
for ix, n in [(-0.313, 0), (0.313, 9)]:
    for j in [-1, 1] if n == 0 else [-1, 0, 1]:
        box("Car number", ix, -0.118, j * 0.369, 0.412, 0.061, 0.087, "shell")
    for u in (-1, 1):
        for v in (-1, 1):
            if n == 9 and u == v == -1:
                continue
            box("Car number", ix + u * 0.211, -0.118, v * 0.189, 0.101, 0.062, 0.341, "shell")
export("express")

layer("Tour charger")
for y, w, d, h, k in [
    (0.104, 1.792, 1.206, 0.208, "coal"),
    (0.283, 1.513, 1.014, 0.184, "iron"),
    (0.507, 1.457, 0.984, 0.263, "navy"),
    (0.648, 1.412, 0.953, 0.073, "jade"),
]:
    box("Unit", 0, y, 0, w, h, d, k, 0.037)
for x in (-0.627, 0.627):
    box("Guide rail", x, 0.713, 0.012, 0.177, 0.122, 0.792, "steel", 0.021)
    box("Rail light", x, 0.782, 0.012, 0.056, 0.021, 0.614, "mint")
for x in (-0.45, -0.14, 0.17, 0.48):
    box("Meter", x, 0.463, -0.504, 0.211, 0.071, 0.043, "amber")
export("charger")

layer("Tour terminal")
box("Footing", 0, 0.11, 0, 1.598, 0.22, 0.858, "lead", 0.064)
for x in (-0.541, 0.541):
    box("Arm", x, 0.687, 0, 0.161, 1.185, 0.215, "iron", 0.026)
    box("Lock", x, 0.36, 0, 0.264, 0.263, 0.353, "fuchsia", 0.029)
box("Hood", 0, 1.416, 0, 2.26, 1.387, 0.33, "coal", 0.093)
box("Radar", 0, 1.416, -0.164, 2.023, 1.143, 0.072, "navy", 0.031)
for r in (0.166, 0.301, 0.458):
    ring("Sweep", -0.307, 1.415, -0.209, r, 0.016, "jade", "wall", 18)
beam("Trace", (-0.307, 1.416, -0.21), (-0.523, 1.766, -0.21), 0.041, "spark")
for i in range(6):
    box(
        "Trace",
        0.592,
        1.045 + 0.143 * i,
        -0.212,
        0.28 + 0.13 * (i % 3),
        0.043,
        0.04,
        "mint" if i < 4 else "gold",
    )
export("terminal")

layer("Tour uplink")
for y, h, r, k in [
    (0.139, 0.278, 1.052, "lead"),
    (0.326, 0.116, 0.989, "coal"),
    (0.447, 0.122, 0.816, "iron"),
    (0.547, 0.078, 0.721, "navy"),
]:
    cyl("Pad", 0, y, 0, r, h, k, 8, 0.019)
for r in (0.351, 0.608):
    ring("Charge", 0, 0.587, 0, r, 0.019, "fuchsia", "flat", 16)
for s in (-1, 1):
    box("Arch", s * 0.928, 1.096, 0.326, 0.242, 1.996, 0.305, "indigo", 0.031)
    box("Neon", s * 0.928, 1.113, 0.165, 0.126, 1.784, 0.053, "pink")
ring("Uplink", 0, 1.512, 0.342, 0.931, 0.091, "lavender", "wall", 24)
export("uplink")
