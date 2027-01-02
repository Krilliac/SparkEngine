"""Layers of train track and city blocks below a working 20 metre arena."""

from math import tau, sin, cos
from random import Random
import canvas
from canvas import layer, make, co, box, beam, ring, cyl, export
from author_io import dump

rng = Random(9205)
layer("Interchange and city")
for sign in (-1, 1):
    for lane in (12.776, 15.979):
        x = sign * lane
        box("Rail bed", x, -2.677, 0, 2.791, 0.487, 142, "dark")
        for j in (-1, 1):
            box("Track", x + j * 0.812, -2.39, 0, 0.178, 0.151, 142, "iron")
            box("Cable", x + j * 1.366, -2.434, 0, 0.073, 0.096, 142, "fuchsia" if lane < 14 else "azure")
            for i in range(-9, 10):
                box(
                    "Running light",
                    x + j * 1.034,
                    -2.408,
                    i * 4.154,
                    0.061,
                    0.094,
                    2.171,
                    "violet" if i % 3 else "pink",
                )
    for j in range(-5, 6):
        z = 7.263 * j
        box("Column", sign * 14.359, -12.51, z, 1.203, 19.54, 1.352, "indigo")
        box("Trestle", sign * 14.359, -3.024, z, 7.62, 0.673, 1.533, "coal")
        for x in (12.776, 15.979):
            beam("Diagonal", (sign * x, -3.421, z), (sign * 14.359, -5.115, z), 0.367, "lead")
    for i in (-1, 1):
        x = sign * 9.467
        z = i * 9.612
        box("Corner pylon", x, -12.816, z, 1.15, 25.333, 1.153, "coal")
        box("Hazard", x, -2.78, z, 1.16, 0.32, 1.16, "ultra")
        box("Top brace", x, -1.476, z, 1.32, 0.323, 1.32, "iron")
    box("Deck side", sign * 9.791, -1.195, 0, 0.749, 1.265, 20, "lead")
    box("Deck end", 0, -1.172, sign * 9.802, 19.22, 1.176, 0.769, "iron")
    for j in range(-6, 7):
        x = j * 1.478
        box("Lights", x, -1.194, sign * 10.189, 1.146, 0.151, 0.051, "violet")
    for k in (-1, 1):
        for track in range(2):
            z = sign * (14.7 + track * 4.23)
            box(
                "Lower cable", 0, -4.901, z + k * 0.993, 172, 0.171, 0.141, "pink2" if track == 1 else "azure"
            )
            for i in range(-6, 7):
                box(
                    "Signal",
                    i * 4.386,
                    -4.783,
                    z + k * 0.993,
                    3.218,
                    0.077,
                    0.083,
                    "light" if track == 0 else "pink3",
                )
        box("Lower lane", 0, -5.53, sign * (15.22 + k * 2.129), 172, 0.817, 3.996, "dark")
for u in (-1, 1):
    for v in (-1, 1):
        for j in range(2):
            x = u * (6.403 + j * 2.771)
            z = v * 11.826
            box("Conduit", x, -1.755, z, 1.337, 1.869, 2.724, "iron", 0.092)
            for k in range(5):
                box("Radiator", x, -0.794, z + (k - 2) * 0.406, 0.81, 0.118, 0.199, "coal")

# Keep individual swatches away from their neighbours through several mip levels.
W, H = 2304, 3072
keys = list(canvas.palette)
dump(canvas.out / "palette.json", canvas.palette)
assigned = []
for ob in canvas.collection.objects:
    m = ob.data.materials[0]
    index = keys.index(m.name)
    assigned.append((ob, m))
    uv = ob.data.uv_layers.new(name="Swatches")
    for poly in ob.data.polygons:
        for j, k in enumerate(poly.loop_indices):
            a = tau * j / len(poly.loop_indices)
            uv.data[k].uv = (
                (index % 32 + 0.5 + 0.148 * sin(a)) / 32,
                (int(index / 32) + 0.5 + 0.145 * cos(a)) * 64 / H,
            )
    ob.data.materials[0] = canvas.mats["white"]


def mapped(label, points, faces, coords):
    mesh = make(label, [co(*p) for p in points], faces, "white").data
    uv = mesh.uv_layers.new(name="Atlas")
    for i, loop in enumerate(mesh.loops):
        uv.data[i].uv = coords[loop.vertex_index]


mapped(
    "Circuit court",
    [(-10.46, 0, -10.46), (-10.46, 0, 10.46), (10.46, 0, 10.46), (10.46, 0, -10.46)],
    [(0, 1, 2, 3)],
    [(0, 0.25), (0, 1), (1, 1), (1, 0.25)],
)


# Facades use individual windows in a narrow section of the court atlas. Distinct roof
# tiles and varied heights make the skyline legible even at the steepest camera angle.
def uv(x, y):
    return (x / W, 1 - y / H)


def quarter(index):
    x = 192 * (index % 12)
    y = 2304 + 192 * (index // 12)
    return [uv(x + 3, y + 189), uv(x + 3, y + 3), uv(x + 189, y + 3), uv(x + 189, y + 189)]


def district(name, rows):
    pts = []
    faces = []
    tex = []

    def quad(a, b, c, d, index):
        faces.append(tuple(range(len(pts), len(pts) + 4)))
        pts.extend((a, b, c, d))
        tex.extend(quarter(index))

    for x, z, w, d, h, roof, side in rows:
        a, b = x - w * 0.5, x + w * 0.5
        f, g = z - d * 0.5, z + d * 0.5
        quad((a, h, f), (a, h, g), (b, h, g), (b, h, f), roof)
        base = -28.0
        while base < h:
            nextY = min(h, base + 5.116)
            for u, v, i, j in [(a, f, b, f), (b, f, b, g), (b, g, a, g), (a, g, a, f)]:
                quad((u, base, v), (u, nextY, v), (i, nextY, j), (i, base, j), side)
            base = nextY
    mapped(name, pts, faces, tex)


rows = []
for i in range(-12, 13):
    for j in range(-9, 14):
        x, z = i * 5.116, j * 5.116
        if abs(x) < 17.9 and abs(z) < 21:
            continue
        if 11.166 < abs(x) < 17.95 or 12.34 < abs(z) < 19.166:
            continue
        w, d = rng.uniform(2.51, 4.896), rng.uniform(2.542, 4.91)
        h = rng.uniform(-12.74, -0.982)
        if max(abs(x), abs(z)) > 31:
            h += rng.uniform(2.6, 11.76)
            if rng.random() < 0.21:
                h += 5.87
        roof = rng.randrange(12)
        side = rng.randrange(12, 24)
        rows.append((x, z, w, d, h, roof, side))
        if abs(x) < 34 and abs(z) < 40 and rng.random() < 0.48:
            rows.append(
                (x + w * 0.133, z + d * 0.144, w * 0.479, d * 0.511, h + 1.611, rng.randrange(12), side)
            )
district("After-hours city", rows)
mapped(
    "Fog floor",
    [(-199, -24, -199), (-199, -24, 199), (199, -24, 199), (199, -24, -199)],
    [(0, 1, 2, 3)],
    quarter(1),
)
points = []
faces = []
coords = []
for i in range(97):
    u = i / 96
    a = (u - 0.5) * tau
    for y, v in [(-13, 2877), (46, 2691)]:
        points.append((94 * sin(a), y, 94 * cos(a)))
        coords.append(uv(2 + 2300 * u, v))
    if i < 96:
        faces.append((i * 2, i * 2 + 1, i * 2 + 3, i * 2 + 2))
mapped("Violet horizon", points, faces, coords)
export("court", scale=(22, 0.1, 22), uv=True)
for ob, m in assigned:
    ob.data.materials[0] = m
