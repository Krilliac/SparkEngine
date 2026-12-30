"""A twilight guild market with a horizon beyond the combat square."""

import bpy
import math
import json
import random
import shapes
from math import sin, cos, tau
from shapes import ball, beam, box, co, cyl, diamond, donor, export, gem, layer, loft, make, out, panel

layer("Frontier relay • star gate")
donor(
    "mmo_grand_aether_portal",
    0,
    0,
    0,
    0.857,
    180,
    {"MMO_brass": "gold", "MMO_plaster": "warmstone", "MMO_teal_glass": "aqua"},
)
for s in (-1, 1):
    # Slim gold needles around the crown and anchored magical lights.
    x = s * 4.197
    for i in range(3):
        box(
            "Outer panel",
            x,
            1.24 + 0.73 * i,
            -0.695,
            0.503,
            0.485,
            0.098,
            "lapis" if s < 0 else "berry",
            0.019,
        )
        diamond("Pier glint", x, 1.24 + 0.73 * i, -0.756, 0.189, 0.333, 0.051, "lantern")
    gem("Gate pendant", s * 3.521, 6.118, 0.038, 0.222, 1.091, "aqua")
    for i in range(2):
        a = s * (0.733 + 0.292 * i)
        x = 3.257 * sin(a)
        y = 4.606 + 3.257 * cos(a)
        diamond("Portal star", x, y, -0.596, 0.212, 0.301, 0.09, "foil")
# One relay owns the whole gate. The portal uses its own island and the frame
# uses palette swatches because binding albedo replaces its MTL colours.
swatches = {
    "aqua": [258, 951, [22, 194, 202]],
    "berry": [610, 951, [153, 30, 64]],
    "foil": [962, 951, [255, 216, 150]],
    "gold": [1314, 951, [239, 173, 73]],
    "lantern": [258, 1201, [255, 208, 119]],
    "lapis": [610, 1201, [24, 42, 123]],
    "pine": [962, 1201, [58, 34, 54]],
    "warmstone": [1314, 1201, [140, 112, 118]],
}
for ob in list(shapes.collection.objects):
    layer_uv = ob.data.uv_layers.new(name="Frame")
    U, V, _ = swatches[ob.data.materials[0].name]
    for loop in ob.data.loops:
        layer_uv.data[loop.index].uv = (U / 4096, 1 - V / 1408)
# The portal is a shallow recessed plane with its own UV island beneath the sky panorama.
verts = [co(0, 4.242, 0.02)]
uv = [(0.5, 0.5)]
sides = 80
for i in range(sides):
    a = tau * i / sides
    verts.append(co(3.035 * cos(a), 4.242 + 3.035 * sin(a), 0.02))
    uv.append((0.5 + 0.49 * cos(a), 0.5 + 0.49 * sin(a)))
faces = [(0, (j + 1) % sides + 1, j + 1) for j in range(sides)]
portal = make("Starwell", verts, faces, "sky")
uvl = portal.data.uv_layers.new(name="Starwell")
for l in portal.data.loops:
    u, v = uv[l.vertex_index]
    uvl.data[l.index].uv = ((1728 + 640 * u) / 4096, 640 * v / 1408)
export("aether_gate", origin=(0, 0, 0), scale=(3, 7, 3), uv=True)
layer("West relay • market & guild")


def lamp(x, y, z, s=1):
    donor(
        "plaza_lamp",
        x,
        y,
        z,
        s,
        180,
        {"MMO_plaster": "lantern", "MMO_oak": "pine", "MMO_brass": "gold", "MMO_teal_glass": "spark"},
    )


def light(x, y, z, r=0.265):
    loft(
        "Lantern globe",
        [(x, y - r, z, 0.54 * r, 0.54 * r), (x, y, z, r, r), (x, y + r, z, 0.64 * r, 0.64 * r)],
        "lantern",
        7,
    )
    cyl("Lantern cap", x, y + r, z, 0.88 * r, 0.056, "brass", 7)
    gem("Pendant", x, y - 1.16 * r, z, r * 0.5, r * 0.75, "gold")


def gable(x, z, w, d, top, rise, plaster, tiles, lightcolor="window", key=1):
    front = z - d / 2
    box("Timber house", x, top / 2, z, w, top, d, plaster, 0.075)
    box("Stone footing", x, 0.449, z, w + 0.19, 0.9, d + 0.18, "rock", 0.09)
    box("Eaves", x, top, z, w + 0.22, 0.208, d + 0.33, "pine", 0.03)
    panel("Fascia", [(x - w / 2, top), (x + w / 2, top), (x, top + rise)], z, d, "sand")
    peak = (x, top + rise + 0.11)
    for s in (-1, 1):
        for i in range(5):
            a, b = i / 5, (i + 1) / 5
            x0 = x + s * w * 0.57 * a
            x1 = x + s * w * 0.57 * b
            y0 = top + rise - a * rise * 1.06
            y1 = top + rise - b * rise * 1.06
            panel(
                "Course",
                [(x0, y0 + 0.21), (x1, y1 + 0.21), (x1 + s * 0.058, y1 - 0.105), (x0, y0 - 0.08)],
                z,
                d + 0.62,
                tiles if i != 4 else "darkroof",
            )
            beam("Timber lip", (x0, y0 + 0.07, front - 0.361), (x1, y1 + 0.07, front - 0.361), 0.135, "oak")
        beam(
            "Argent gable",
            (x + s * w * 0.51, top, front - 0.437),
            (x, top + rise + 0.21, front - 0.437),
            0.109,
            "brass",
        )
        box("Post", x + s * w * 0.43, top * 0.5, front - 0.075, 0.168, top, 0.179, "oak")
        beam(
            "Brace",
            (x + s * w * 0.42, top - 1.23, front - 0.14),
            (x + s * w * 0.235, top, front - 0.14),
            0.154,
            "oak",
        )
    box("Ridge rail", x, top + rise + 0.133, z, 0.269, 0.25, d + 0.91, "brass", 0.03)
    gem("Crest jewel", x, top + rise + 0.283, front - 0.34, 0.169, 0.89, "gold")
    # Gable side framing, visible particularly from the flank cameras.
    for sign in (-1, 1):
        X = x + sign * (w * 0.5 + 0.047)
        box("Side fascia", X, top * 0.51, z, 0.179, 0.242, d + 0.078, "oak")
        for j in (-1, 0, 1):
            box("Side beam", X, top * 0.5, z + j * d * 0.449, 0.108, top, 0.153, "oak")
        for j in (-1, 1):
            beam(
                "Corner brace",
                (X, top * 0.55, z + j * 0.075),
                (X, top * 0.909, z + j * d * 0.389),
                0.11,
                "pine",
            )
    box("Bressummer", x, top * 0.51, front - 0.171, w + 0.16, 0.249, 0.32, "pine", 0.038)
    for j in range(3):
        X = x + (j - 1) * w * 0.252
        for row in range(2):
            Y = (0.292 + 0.432 * row) * top
            WW = w * 0.157
            H = top * 0.194
            if row == 0 and j == 1:
                box("Oak door", X, 1.337, front - 0.113, WW * 1.327, 2.674, 0.177, "oak", 0.063)
                for k in (-1, 0, 1):
                    box(
                        "Board",
                        X + k * WW * 0.386,
                        1.337,
                        front - 0.238,
                        WW * 0.35,
                        2.517,
                        0.142,
                        "pine",
                        0.022,
                    )
                box("Lamp", X, 2.818, front - 0.182, WW * 0.89, 0.262, 0.118, "lantern", 0.017)
            else:
                box("Dusky recess", X, Y, front - 0.107, WW + 0.244, H + 0.216, 0.21, "oak", 0.064)
                box(
                    "Amber light",
                    X,
                    Y,
                    front - 0.223,
                    WW,
                    H,
                    0.074,
                    lightcolor if (j + row + key) % 5 else "roofedge",
                    0.019,
                )
                box("Window sill", X, Y - H * 0.541, front - 0.277, WW + 0.356, 0.133, 0.301, "rock")
                box("Mullion", X, Y, front - 0.27, 0.085, H, 0.086, "pine")
                box("Rail", X, Y + 0.084, front - 0.27, WW, 0.09, 0.086, "pine")
    diamond("Attic window", x, top + rise * 0.374, front - 0.127, w * 0.242, rise * 0.474, 0.169, "pine")
    diamond("Attic pane", x, top + rise * 0.374, front - 0.227, w * 0.186, rise * 0.376, 0.089, lightcolor)
    beam(
        "Brass needle",
        (x, top + rise * 0.103, front - 0.297),
        (x, top + rise * 0.578, front - 0.297),
        0.077,
        "oak",
    )
    cx = x + w * 0.237 * (1 if key % 2 else -1)
    box("Chimney", cx, top + rise * 0.656, z + 1, 0.764, rise * 0.923, 0.848, "rock", 0.039)
    box("Chimney ledge", cx, top + rise * 1.1, z + 1, 0.947, 0.312, 1.032, "warmstone", 0.056)


def spire(x, z, r, h, roof, kind="rock"):
    cyl("Belfry", x, h * 0.5, z, r, h, kind, 10)
    for frac in [0.224, 0.626, 0.97]:
        cyl("Belt", x, h * frac, z, r * 1.081, 0.289, "warmstone", 10)
    for j in range(10):
        a = tau * j / 10
        X = x + r * 0.966 * sin(a)
        Z = z + r * 0.966 * cos(a)
        box(
            "Tower light",
            X,
            h * 0.811,
            Z,
            r * 0.281,
            1.559,
            0.084,
            "lantern" if j % 4 else "window",
            0.02,
            rot=math.degrees(a),
        )
    cyl("Balcony", x, h, z, r * 1.254, 0.448, "pine", 12)
    cyl("Cornice", x, h + 0.216, z, r * 1.306, 0.173, "brass", 12)
    r1 = 1.446 * r
    loft(
        "Belfry hood",
        [
            (x, h + 0.276, z, r1, r1),
            (x, h + 0.708, z, 1.095 * r, 1.095 * r),
            (x, h + 2.102 * r, z, 0.255 * r, 0.255 * r),
            (x, h + 2.725 * r, z, 0.084, 0.084),
        ],
        roof,
        12,
    )
    for f in (0.17, 0.48):
        R = (1.095 - 0.84 * f) * r + 0.055
        cyl("Roof band", x, h + 0.708 + (2.102 * r - 0.708) * f, z, R, 0.104, "darkroof", 12)
    peak = h + 2.725 * r
    gem("Belfry finial", x, peak, z, 0.262, 1.256, "gold")
    beam("Needle", (x, peak, z), (x, peak + 1.66, z), 0.078, "brass")
    panel(
        "Weather vane",
        [(x, peak + 1.55), (x + 1.702, peak + 1.286), (x + 0.382, peak + 0.812), (x, peak + 0.824)],
        z,
        0.057,
        "berry" if x > 0 else "azure",
    )


def rope(p, q, sag, num, offset):
    def point(t):
        x, y, z = (a + (b - a) * t for a, b in zip(p, q))
        return x, y - sag * 4 * t * (1 - t), z

    for i in range(num):
        a = point(i / num)
        b = point((i + 1) / num)
        beam("String", a, b, 0.036, "pine")
        x, y, z = point((i + 0.5) / num)
        garland = i + offset
        if garland % 4 == 0:
            beam("Chain", (x, y, z), (x, y - 0.29, z), 0.029, "brass")
            light(x, y - 0.495, z, 0.253)
        else:
            qx = (b[0] - a[0]) * 0.372
            panel(
                "Festival flag",
                [(x - qx, a[1] - 0.028), (x + qx, b[1] - 0.028), (x, y - 0.703)],
                z,
                0.049,
                ("gold", "tide", "berry", "azure", "foil")[garland % 5],
            )


def tree(x, z, h, colors):
    cyl("Tree seat", x, 0.23, z, h * 0.313, 0.46, "rock", 9, 0.046)
    cyl("Capping stone", x, 0.433, z, h * 0.333, 0.166, "warmstone", 9, 0.043)
    cyl("Grass", x, 0.532, z, h * 0.29, 0.11, "leaf", 9)
    loft(
        "Bough",
        [
            (x, 0.38, z, h * 0.073, h * 0.08),
            (x - 0.202, h * 0.386, z, h * 0.052, h * 0.053),
            (x + 0.157, h * 0.74, z, h * 0.024, h * 0.029),
        ],
        "oak",
        7,
    )
    for i in range(7):
        a = i * tau / 7
        r = h * random.uniform(0.113, 0.256)
        X = x + sin(a) * r
        Z = z + cos(a) * r
        Y = h * random.uniform(0.534, 0.873)
        beam("Branch", (x - 0.182, h * 0.373, z), (X, Y, Z), h * 0.054, "oak", 0.022)
        ball("Foliage", X, Y, Z, h * 0.217, h * 0.196, h * 0.193, colors[i % len(colors)], 7, 4)
        ball(
            "Top leaves",
            X + sin(a) * 0.45,
            Y + 0.097 * h,
            Z + cos(a) * 0.45,
            h * 0.132,
            h * 0.142,
            h * 0.137,
            colors[(i + 1) % len(colors)],
            7,
            4,
        )
    ball("Crown", x, h * 0.972, z, h * 0.281, h * 0.227, h * 0.247, colors[-1], 8, 4)
    for i in range(11):
        a = i * tau / 11
        ball(
            "Shrub",
            x + h * 0.256 * sin(a),
            0.688,
            z + h * 0.256 * cos(a),
            0.334,
            0.424,
            0.324,
            "fern" if i % 3 else "bud",
            6,
            3,
        )
        if i % 2:
            gem(
                "Flower",
                x + h * 0.265 * sin(a),
                1.094,
                z + h * 0.265 * cos(a),
                0.122,
                0.296,
                "gold" if i % 4 == 1 else "pink",
                5,
            )


footprints = []


def trace(label, fn):
    def decorated(*args, **kw):
        start = len(shapes.collection.objects)
        value = fn(*args, **kw)
        bpy.context.view_layer.update()
        points = []
        for ob in list(shapes.collection.objects)[start:]:
            points.extend([ob.matrix_world @ v.co for v in ob.data.vertices])
        world = [(-v.x, v.z, v.y) for v in points]

        def bounds(pointset):
            if not pointset:
                return None
            return [[round(fn(v[a] for v in pointset), 4) for a in range(3)] for fn in (min, max)]

        footprints.append(
            dict(
                label=label if label != "kit" else args[0],
                ground=bounds([v for v in world if v[1] < 2.85]),
                whole=bounds(world),
            )
        )
        return value

    return decorated


for key in ("tree", "gable", "spire", "rope"):
    globals()[key] = trace(key, globals()[key])
donor = trace("kit", donor)
# The main path is kept empty. The stock relay markers are still at (+/-8,0,16).
for sign in (-1, 1):
    key = "berry" if sign > 0 else "plate"
    accent = "lava" if sign > 0 else "aqua"
    donor(
        "guild_waystone",
        sign * 8,
        0,
        16,
        1.59,
        180,
        {"MMO_teal_glass": accent, "MMO_teal": key, "MMO_plaster": "rock", "MMO_brass": "gold"},
    )
    donor(
        "vendor_stall",
        sign * 11.174,
        0,
        7.766,
        1.238,
        180 + sign * 27,
        {"MMO_teal": key, "MMO_plaster": "sand"},
    )
    donor("quest_board", sign * 10.507, 0, 1.754, 1.163, 180 + sign * 44, {"MMO_teal": key})
    yaw = 180 + sign * 44
    u = math.radians(yaw)
    C = cos(u)
    S = sin(u)

    def tag(X, Y, Z, w, h, d, material):
        box(
            "Guild notice",
            sign * 10.507 + 1.163 * (X * C + Z * S),
            1.163 * Y,
            1.754 + 1.163 * (-X * S + Z * C),
            w,
            h,
            d,
            material,
            0.0015,
            rot=yaw,
        )

    for i, (X, Y) in enumerate(
        ((0.42, 1.369), (-0.019, 1.38), (-0.43, 1.305), (0.299, 0.899), (-0.304, 0.909))
    ):
        for k in range(3):
            tag(X, Y + 0.079 - 0.055 * k, 0.044, 0.185 + 0.045 * ((i + k) % 3), 0.018, 0.01, "oak")
        tag(X + 0.069, Y - 0.071, 0.049, 0.065, 0.066, 0.014, "berry" if i % 2 else "lapis")
    for j in range(2):
        lamp(sign * (9.25 + j * 1.281), 0, 4.216 + j * 6.563, 1.233 + 0.107 * j)
    for z, x in [(-3.5, 8.785), (-9.21, 10.91), (-17, 11.34)]:
        lamp(sign * x, 0, z, 1.09)
    tree(
        sign * 14.2,
        10.63,
        7.7 if sign > 0 else 8.9,
        ("shadowtree", "violet", "lilac") if sign > 0 else ("rust", "maple", "fire"),
    )
    tree(sign * 14.15, 1.761, 6.6, ("leaf", "fern", "bud"))
    tree(sign * 6.78, 18.65, 5.7, ("rust", "cherry", "pink") if sign > 0 else ("leaf", "fern", "bud"))
    tree(sign * 16.911, -7.73, 5.8, ("leaf", "fern", "bud"))
    # Gate lanterns and guild pennants.
    beam("Market post", (sign * 10.187, 0, 9.43), (sign * 10.187, 6.601, 9.43), 0.128, "oak")
    gem("Finial", sign * 10.187, 6.644, 9.43, 0.177, 0.736, "gold")
    rope((sign * 10.187, 6.391, 9.43), (sign * 4.381, 7.306, 13), 1.252, 9, sign * 3 + 9)
    rope((sign * 10.187, 6.391, 9.43), (sign * 16.208, 8.183, 1.53), 1.438, 8, sign * 2 + 7)
    spire(sign * 8.9, 27.3, 2.35, 11.7 + sign * 1.154, "roof" if sign < 0 else "purple")
    gable(
        sign * 14.011,
        20.733,
        7.27,
        6.33,
        7.761 + sign * 1.196,
        4.462,
        "warmstone",
        "copper" if sign > 0 else "roof",
        key=2,
    )
    gable(
        sign * 20.43,
        14.21,
        6.522,
        6.163,
        9.16 + sign * 1.843,
        4.212,
        "sand",
        "darkroof" if sign > 0 else "copper",
        key=3,
    )
    gable(sign * 24.121, 5.953, 7.523, 6.837, 8.178, 4.763, "rock", "roof", key=1)
    spire(sign * 26.403, 23.546, 2.25, 12.321 - sign * 1.845, "darkroof", "warmstone")
    for j in range(3):
        x = sign * (28.343 + j * 6.486)
        gable(x, 35.73, 6.167, 6.21, 8 + random.uniform(0, 4), 5.11, "rock", "darkroof", key=j)
    # Broad outer forecourt beyond the chase camera.
    box("Parapet", sign * 24.6, 1, 0, 1, 2, 49, "rock", 0.061)
    box("Parapet cap", sign * 24.6, 2, 0, 1.188, 0.25, 49, "warmstone", 0.084)
    for j in range(8):
        box("Buttress", sign * 24, 1.22, -21 + j * 6, 1.122, 2.44, 1.401, "warmstone", 0.08)
donor(
    "mmo_guild_herald_pavilion", -14, 0, 16.787, 1.155, 157, {"MMO_teal": "roof", "MMO_plaster": "warmstone"}
)
# Distant clock spire and roofs behind the celestial gate.
for sign in (-1, 1):
    gable(sign * 4.38, 35.6, 8.3, 6.441, 7.316, 4.868, "rock", "darkroof", key=1)
    gable(sign * 12.521, 38.89, 7.442, 5.69, 9.051, 3.252, "warmstone", "roof", key=4)
box("Northern wall", 0, 1.317, 25.6, 50, 2.658, 0.84, "rock", 0.062)
box("Rear wall", 0, 0.883, -23.42, 50, 1.774, 0.745, "rock", 0.062)
for j in range(12):
    a = j * tau / 12
    X = 82 * sin(a)
    Z = 82 * cos(a)
    h = random.uniform(11, 18)
    loft(
        "Mist islands",
        [(X, -11, Z, 26, 17), (X, h * 0.55, Z, 20, 13), (X, h, Z, 7, 7)],
        "distant" if j % 2 else "dusk",
        8,
    )
    for offset in (0, 6):
        if j == 0:
            continue
        loft(
            "Distant fort",
            [
                (X + offset, h - 4, Z, 2.34, 2.34),
                (X + offset, h + 1, Z, 1.987, 1.987),
                (X + offset, h + random.uniform(5, 9), Z, 0.1, 0.1),
            ],
            "dusk",
            8,
        )
(out / "footprints.json").write_text(json.dumps(footprints, indent=2), encoding="utf8", newline="\n")
export("guild_market", origin=(-8, 0, 16), scale=(2.2, 6, 2.2))
layer("Aurora • custom sky dome")
verts = []
faces = []
uvs = []
n = 128
# Keep the town's east anchor transform. Radius of the panorama is 185 m.
for i in range(n):
    u = i / n
    a = (u - 0.5) * tau
    for h in (-30, 235):
        verts.append(co(185 * sin(a), h, 185 * cos(a)))
    k = 2 * i
    end = 2 * ((i + 1) % n)
    faces.append((k, k + 1, end + 1, end))
    uvs.extend([(u, 0), (u, 1), ((i + 1) / n, 1), ((i + 1) / n, 0)])
verts.append(co(0, 301, 0))
for i in range(n):
    faces.append((2 * n, 2 * ((i + 1) % n) + 1, 2 * i + 1))
    uvs.extend([((i + 0.5) / n, 0.997), ((i + 1) / n, 0.997), (i / n, 0.997)])
sky = make("Sky", verts, faces, "sky")
skyuv = sky.data.uv_layers.new(name="Panorama")
for poly in sky.data.polygons:
    poly.use_smooth = True
for loop in sky.data.loops:
    skyuv.data[loop.index].uv = (uvs[loop.index][0], 1 - (1 - uvs[loop.index][1]) * 768 / 1408)
export("northern_sky", origin=(8, 0, 16), scale=(2.2, 6, 2.2), uv=True)
