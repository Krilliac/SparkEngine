"""Relay flight set for TopDownStarter. Blender 5.2.0 LTS, original closed solids.
+X right, +Z forward, +Y up. Geometry in centimetres, runtime meshes in metres.
Shared extrusion and OBJ routines follow the Gull 07 starter exporter.
"""

import argparse
import collections
import sys
from math import cos, pi, sin, tau
from pathlib import Path

import bpy
import bmesh
from mathutils import Matrix, Vector

parser = argparse.ArgumentParser()
parser.add_argument("--out", type=Path, required=True)
args = parser.parse_args(sys.argv[sys.argv.index("--") + 1 :])
root = args.out.resolve()
kit = root / "Models" / "Switchyard" / "Relay"
kit.mkdir(exist_ok=True, parents=True)
bpy.ops.wm.read_factory_settings(use_empty=True)
S = bpy.context.scene
S.unit_settings.system = "METRIC"
pal = {
    "ink": "0a1023",
    "coal": "141b35",
    "seal": "202a45",
    "deep": "16374c",
    "iris": "07606a",
    "teal": "0a9c92",
    "mint": "22edbd",
    "sky": "50e7f6",
    "lamp": "e0ffff",
    "bone": "f4e4c9",
    "steel": "647694",
    "navy": "33364e",
    "ruby": "c30f42",
    "rose": "ff2154",
    "melon": "ff6434",
    "gold": "ffb80b",
    "lemon": "fff177",
    "lilac": "b398fd",
    "violet": "7864d0",
    "plum": "561644",
    "null": "ffffff",
}


def rgb(k):
    a = pal[k]
    return tuple(int(a[i : i + 2], 16) / 255.0 for i in (0, 2, 4))


def collection(name):
    col = bpy.data.collections.new(name)
    S.collection.children.link(col)
    return col


source = collection("Relay | editable solids")
assets = {}


def begin(name, size=(1, 1, 1)):
    global tag, scale, verts, faces, paint
    tag = name
    scale = Vector(size)
    verts = []
    faces = []
    paint = []


def chunk(points, polys, k):
    start = len(verts)
    verts.extend(Vector(p) for p in points)
    for j, p in enumerate(polys):
        faces.append(tuple(i + start for i in p))
        paint.append(k[j] if isinstance(k, list) else k)


def frame(axis):
    v = Vector(axis).normalized()
    u = v.cross(Vector((0, 0, 1)) if abs(v.z) < 0.92 else Vector((1, 0, 0))).normalized()
    return u, v.cross(u), v


def tube(a, b, r, k, n=10, top=None, phase=0):
    a = Vector(a)
    b = Vector(b)
    u, v, d = frame(b - a)
    top = r if top is None else top
    points = [
        p + (u * cos(j * tau / n + phase) + v * sin(j * tau / n + phase)) * s
        for p, s in ((a, r), (b, top))
        for j in range(n)
    ]
    polys = [tuple(reversed(range(n))), tuple(range(n, n * 2))]
    polys.extend((j, (j + 1) % n, (j + 1) % n + n, j + n) for j in range(n))
    chunk(points, polys, k)


def disk(x, y, z, r, d, k, n=16):
    tube((x, y, z - d / 2), (x, y, z + d / 2), r, k, n)


def egg(c, r, k, n=12, m=7, tilt=0):
    # A low-poly ellipsoid with deliberate, controllable facets.
    points = []
    polys = []
    basis = Matrix.Rotation(tilt, 3, "Z")
    for i in range(1, m):
        phi = pi * i / m
        for j in range(n):
            a = tau * j / n
            points.append(
                Vector(c)
                + basis @ Vector((r[0] * sin(phi) * cos(a), r[1] * cos(phi), r[2] * sin(phi) * sin(a)))
            )
    for i in range(m - 2):
        for j in range(n):
            a = i * n + j
            b = i * n + (j + 1) % n
            polys.append((a, b, b + n, a + n))
    for i, side in ((0, 1), (m - 2, -1)):
        tip = len(points)
        points.append(Vector(c) + basis @ Vector((0, r[1] * side, 0)))
        for j in range(n):
            polys.append((tip, i * n + j, i * n + (j + 1) % n))
    chunk(points, polys, k)


def panel(path, z, thick, k):
    n = len(path)
    points = [(x, y, z + dz) for dz in (-thick * 0.5, thick * 0.5) for x, y in path]
    polys = [tuple(range(n)), tuple(reversed(range(n, n * 2)))]
    polys.extend((j, (j + 1) % n, (j + 1) % n + n, j + n) for j in range(n))
    chunk(points, polys, k)


def box(x, y, z, w, h, d, k, cut=0):
    a = x - w * 0.5
    b = x + w * 0.5
    c = y - h * 0.5
    e = y + h * 0.5
    t = min(cut, w * 0.42, h * 0.42)
    if t > 0:
        path = [
            (a + t, c),
            (b - t, c),
            (b, c + t),
            (b, e - t),
            (b - t, e),
            (a + t, e),
            (a, e - t),
            (a, c + t),
        ]
    else:
        path = [(a, c), (b, c), (b, e), (a, e)]
    panel(path, z, d, k)


def ring(x, y, z, r, s, d, k, n=18):
    points = [
        (x + q * cos(tau * i / n), y + q * sin(tau * i / n), z + dz)
        for dz in (-d / 2, d / 2)
        for q in (r, s)
        for i in range(n)
    ]
    polys = []
    for j in range(n):
        a = j
        b = (j + 1) % n
        for u, v in ((0, 1), (1, 3), (3, 2), (2, 0)):
            polys.append((a + u * n, b + u * n, b + v * n, a + v * n))
    chunk(points, polys, k)


def finish():
    # Recalculate each disconnected solid before triangulation so every visible surface has consistent winding.
    mesh = bpy.data.meshes.new(tag)
    mesh.from_pydata(verts, [], faces)
    keys = sorted(set(paint))
    for key in keys:
        mat = bpy.data.materials.get(key) or bpy.data.materials.new(key)
        mat.diffuse_color = (*rgb(key), 1)
        mesh.materials.append(mat)
    for i, f in enumerate(mesh.polygons):
        f.material_index = keys.index(paint[i])
    bm = bmesh.new()
    bm.from_mesh(mesh)
    bmesh.ops.recalc_face_normals(bm, faces=list(bm.faces))
    bmesh.ops.triangulate(bm, faces=list(bm.faces))
    bm.to_mesh(mesh)
    bm.free()
    mesh.update()
    ob = bpy.data.objects.new(tag, mesh)
    source.objects.link(ob)
    ns = {}
    uv = {}
    groups = collections.defaultdict(list)

    def index(table, pt):
        key = tuple(round(x, 7) for x in pt)
        return table.setdefault(key, len(table) + 1)

    def fmt(vals):
        return " ".join(f"{x:.7f}".rstrip("0").rstrip(".") for x in vals)

    points = [v.co for v in mesh.vertices]
    lo = [min(p[i] for p in points) for i in range(3)]
    hi = [max(p[i] for p in points) for i in range(3)]
    for f in mesh.polygons:
        assert len(f.vertices) == 3
        a, b, c = [points[i] for i in f.vertices]
        normal = (b - a).cross(c - a)
        if normal.length < 1.0e-13:
            raise ValueError((tag, tuple(a), tuple(b), tuple(c)))
        normal.normalize()
        ni = index(ns, Vector([v * s for v, s in zip(normal, scale)]).normalized())
        axis = max(range(3), key=lambda i: abs(normal[i]))
        corners = []
        for i in f.vertices:
            uv_idx = index(uv, [(points[i][k] - lo[k]) / (hi[k] - lo[k]) for k in range(3) if k != axis])
            corners.append(f"{i + 1}/{uv_idx}/{ni}")
        groups[keys[f.material_index]].append("f " + " ".join(corners))
    lines = ["# Switchyard 09 | original SparkEngine FPSStarter art", "mtllib " + tag + ".mtl", "o " + tag]
    lines += ["v " + fmt([a / b for a, b in zip(p, scale)]) for p in points]
    lines += ["vt " + fmt(p) for p in uv]
    lines += ["vn " + fmt(p) for p in ns]
    mtl = ["# Switchyard 09 | solid faceted diffuse palette"]
    for k, tri in sorted(groups.items()):
        lines += ["usemtl Y09_" + k] + tri
        mtl += ["", "newmtl Y09_" + k, "Kd " + fmt(rgb(k)), "Ks 0.15 0.15 0.15", "Ns 28", "d 1", "illum 2"]
    for ext, content in [("obj", lines), ("mtl", mtl)]:
        (kit / (tag + "." + ext)).write_bytes(("\n".join(content) + "\n").encode("ascii"))
    assets[tag] = dict(
        scale=list(scale),
        count=len(points),
        triangles=len(mesh.polygons),
        materials=keys,
        lo=lo,
        hi=hi,
        uv=len(uv),
        normals=len(ns),
    )
    # Keep an editable copy in Blender's Z-up modelling frame.
    ob.data.transform(Matrix(((1, 0, 0, 0), (0, 0, 1, 0), (0, 1, 0, 0), (0, 0, 0, 1))))
    ob.data.flip_normals()
    ob.data.update()
    print("Export", tag, len(points), len(mesh.polygons), len(keys), flush=True)


def transform(start, rot=(0, 0, 0), p=(0, 0, 0), s=(1, 1, 1)):
    m = (
        Matrix.Rotation(rot[2], 3, "Z")
        @ Matrix.Rotation(rot[1], 3, "Y")
        @ Matrix.Rotation(rot[0], 3, "X")
        @ Matrix.Diagonal(Vector(s))
    )
    for j in range(start, len(verts)):
        verts[j] = Vector(p) + m @ verts[j]


def done():
    for i, p in enumerate(verts):
        verts[i] = p * 0.01
    finish()


def plate(path, y, t, k):
    # Horizontal extrusions in the XZ plane, facing the overhead camera.
    start = len(verts)
    panel(path, 0, t, k)
    transform(start, (pi / 2, 0, 0), (0, y, 0))


def dial(x, y, z, r, h, k, n=16, top=None):
    tube((x, y - h / 2, z), (x, y + h / 2, z), r, k, n, top)


def arc(x, y, z, r, inner, a, b, k, h=1.2, n=16):
    angles = [a + (b - a) * i / n for i in range(n + 1)]
    plate(
        [(x + d * sin(t), z + d * cos(t)) for d, aa in [(r, angles), (inner, reversed(angles))] for t in aa],
        y,
        h,
        k,
    )


def annulus(x, y, z, r, s, h, k, n=20):
    start = len(verts)
    ring(0, 0, 0, r, s, h, k, n)
    transform(start, (pi / 2, 0, 0), (x, y, z))


def sweep(points, side):
    return [(side * x, z) for x, z in points]


def strut(a, b, r, k):
    tube(a, b, r, k, 8)


def cap(path, y, t, k, s):
    plate(sweep(path, s), y, t, k)


def mark(x, y, z, size, k):
    plate(
        [
            (x + a * size, z + b * size)
            for a, b in [(-1, -0.5), (0, 0.35), (1, -0.5), (1, 0.12), (0, 1), (-1, 0.12)]
        ],
        y,
        1.6,
        k,
    )


def window(y, k):
    # Recessed lightning window facing up.
    plate([(-7, -6), (-1, 13), (10, 13), (3, 3), (11, 3), (-5, -14), (0, -6)], y, 1.6, k)


def kite():
    begin("kite_shell")
    # Fully enclosed jump suit. The little amber plates identify the feet and rear intake.
    for s in (-1, 1):
        strut((s * 13, 42, 0), (s * 14, 21, -14), 8, "seal")
        box(s * 14, 20, -20, 20, 17, 32, "deep", 6)
        box(s * 14, 27, -23, 19, 11, 24, "teal", 4)
        box(s * 14, 31, -26, 15, 6, 13, "mint", 2)
        box(s * 14, 23, -37, 13, 7, 5, "gold", 1)
        # Double shoulder fairing with a folded stabiliser and a tool pod.
        strut((s * 15, 59, 2), (s * 38, 57, 4), 9, "coal")
        strut((s * 34, 54, 7), (s * 36, 56, 27), 8, "ink")
        tube((s * 36, 56, 15), (s * 36, 56, 35), 10, "steel", 8, 8.5)
        tube((s * 36, 56, 34), (s * 36, 56, 44), 7, "coal", 8)
        tube((s * 36, 56, 39), (s * 36, 56, 42), 8, "gold", 8)
        box(s * 36, 65, 23, 11, 4, 13, "mint", 1)
        plate(sweep([(22, 12), (29, 27), (45, 18), (51, 4), (48, -28), (26, -37)], s), 67, 15, "ink")
        cap([(24, 12), (30, 25), (42, 17), (48, 4), (46, -24), (28, -33)], 77, 9, "iris", s)
        cap([(24, 12), (30, 25), (42, 17), (48, 4), (44, -9), (29, -15)], 84, 7, "mint", s)
        cap([(26, 12), (30, 22), (39, 15), (43, 4), (39, -6), (29, -10)], 88, 4, "bone", s)
        cap([(30, -16), (44, -12), (44, -20), (29, -27)], 84, 6, "sky", s)
        cap([(44, -7), (48, -4), (54, -23), (51, -30), (46, -23)], 71, 6, "gold", s)
        for z in [-26, -20]:
            box(s * 35, 77, z, 7, 4, 2, "coal", 1)
        dial(s * 34, 91, 7, 3.7, 3, "deep", 8)
        # Aft thrusters fan away from the round helmet. The swept tips have no solid collider.
        cap([(39, -6), (51, -7), (67, -41), (66, -55), (48, -42)], 68, 10, "ink", s)
        cap([(41, -10), (49, -11), (64, -41), (64, -48), (51, -38)], 75, 6, "teal", s)
        cap([(44, -12), (49, -13), (61, -38), (57, -35)], 80, 3, "mint", s)
        cap([(49, -25), (55, -29), (63, -47), (55, -41)], 82, 3, "gold", s)
    egg((0, 52, -1), (28, 26, 30), "coal", 16, 8)
    box(0, 59, -28, 45, 31, 21, "ink", 5)
    box(0, 70, -29, 41, 21, 20, "teal", 5)
    box(0, 79, -31, 36, 10, 17, "deep", 3)
    for x in (-10, 0, 10):
        box(x, 85, -31, 7, 4, 10, "gold", 1)
    dial(0, 71, 3, 25, 22, "ink", 12, 30)
    dial(0, 82, 5, 29, 16, "teal", 12, 27)
    dial(0, 93, 5, 28, 11, "mint", 12, 23)
    dial(0, 98, 5, 22, 10, "bone", 12, 18)
    # Dark visor, directional reflection, side hinges.
    arc(0, 91, 6, 30, 27, -1.36, 1.36, "ink", 15)
    arc(0, 99, 6, 29, 23, -1.12, 1.12, "deep", 4)
    arc(0, 101, 6, 28, 25, -0.9, 0.21, "sky", 2)
    for s in (-1, 1):
        box(s * 27, 88, 2, 11, 19, 18, "ink", 3)
        box(s * 28, 90, 2, 9, 19, 13, "gold", 3)
        dial(s * 28, 101, 2, 4, 3, "lemon", 8)
    mark(0, 104, 0, 16, "iris")
    mark(0, 106, 0, 11, "teal")
    done()


def razor():
    begin("razor_shell")
    # The central mask floats above two swept nacelles. Open rotor collars accept moving blades.
    egg((0, 80, 0), (27, 23, 38), "ink", 12, 8)
    for s in (-1, 1):
        strut((s * 18, 86, 1), (s * 43, 90, 1), 9, "steel")
        cap([(3, 12), (24, 11), (31, -12), (22, -40), (15, -49), (7, -24)], 94, 12, "plum", s)
        cap([(10, 9), (21, 9), (27, -12), (20, -37), (14, -43), (14, -27)], 103, 8, "ruby", s)
        cap([(12, -13), (26, -12), (20, -37), (14, -43)], 108, 4, "rose", s)
        cap([(18, -20), (23, -19), (18, -35), (16, -36)], 111, 2, "gold", s)
        annulus(s * 44, 95, 4, 25, 17.5, 11, "ink")
        annulus(s * 44, 102, 4, 24, 19.7, 7, "ruby")
        arc(s * 44, 107, 4, 24, 19.5, -2, 2, "rose", 5)
        arc(s * 44, 110, 4, 24, 19.5, -0.5, 0.5, "gold", 2)
        cap([(51, -11), (62, -5), (64, -19), (49, -43), (46, -33)], 97, 7, "ruby", s)
        cap([(52, -14), (61, -9), (61, -18), (49, -38)], 103, 5, "rose", s)
        cap([(53, -14), (57, -12), (57, -17), (52, -26)], 107, 2, "melon", s)
        strut((s * 44, 91, -15), (s * 44, 91, 23), 3, "seal")
        # Mandibles, facing the target.
        cap([(13, 24), (24, 34), (20, 51), (8, 56), (13, 41), (4, 24)], 85, 10, "melon", s)
        cap([(9, 24), (22, 35), (17, 46), (9, 51), (13, 39), (5, 24)], 91, 6, "rose", s)
    plate([(0, -39), (-16, -15), (-20, 22), (0, 43), (20, 22), (16, -15)], 105, 9, "ruby")
    plate([(0, -32), (-13, -14), (-16, 20), (0, 38), (16, 20), (13, -14)], 111, 7, "rose")
    plate([(0, -20), (-12, -8), (-17, 15), (0, 32), (17, 15), (12, -8)], 116, 7, "ink")
    dial(0, 121, 6, 12, 7, "melon", 8, 10)
    dial(0, 125, 6, 8, 6, "gold", 8, 7)
    dial(0, 129, 6, 5, 3, "lemon", 8)
    done()
    begin("turbine")
    for i in range(3):
        start = len(verts)
        plate([(-3, 1), (-2, 15), (11, 13), (6, 5), (3, 1)], 0, 2, "steel")
        plate([(-2, 12), (-2, 15), (11, 13), (8, 9)], 2, 1.5, "bone")
        transform(start, (0, i * tau / 3, 0))
    dial(0, 2, 0, 6, 5, "plum", 12)
    dial(0, 5, 0, 4, 3, "rose", 12)
    done()


def lights():
    begin("bearing")
    # Two dark steps create separation from both the floor and the fighter, even with no shadows.
    dial(0, 1.3, 0, 45, 1.8, "ink", 28)
    for i in (-1, 1):
        arc(0, 2, 0, 77, 62, i * 0.23, i * 2.81, "ink", 2, 22)
        arc(0, 4, 0, 74, 66, i * 0.28, i * 2.76, "teal", 1, 22)
        arc(0, 5, 0, 74, 66, i * 0.39, i * 0.97, "sky", 1, 7)
        cap([(1, 86), (1, 114), (25, 85), (22, 79)], 3, 3, "ink", i)
        cap([(1, 87), (1, 108), (20, 86), (18, 84)], 6, 2, "mint", i)
        arc(0, 5, 0, 83, 79, i * 1.31, i * 1.8, "bone", 1, 5)
    mark(0, 4, -66, 11, "sky")
    done()

    begin("pursuit")
    dial(0, 1.2, 0, 41, 1.5, "ink", 20)
    for i in range(4):
        a = i * pi / 2
        arc(0, 3, 0, 76, 57, a - 0.48, a + 0.48, "ink", 1.7, 7)
        arc(0, 4, 0, 73, 61, a - 0.44, a + 0.44, "ruby", 1, 7)
        arc(0, 5, 0, 70, 65, a - 0.4, a + 0.4, "rose", 1, 7)
    done()

    begin("fix")
    for i in range(4):
        start = len(verts)
        plate([(-24, 99), (-20, 105), (20, 105), (24, 99), (0, 74)], 1, 2, "ink")
        plate([(-17, 100), (17, 100), (0, 81)], 3, 1.5, "gold")
        plate([(-7, 98), (7, 98), (0, 90)], 5, 1.4, "lemon")
        transform(start, (0, i * pi / 2, 0))
    done()

    begin("spool")
    # Energy fins rotate around the grounded pickup. They never replace its blocking hull.
    for i in range(3):
        start = len(verts)
        arc(0, 2, 0, 76, 66, -0.72, 0.72, "gold", 2, 10)
        arc(0, 4, 0, 76, 66, -0.51, -0.09, "lemon", 1.6, 4)
        plate([(-18, 78), (-8, 84), (9, 84), (17, 78), (1, 99)], 4, 3, "gold")
        plate([(-9, 84), (9, 84), (1, 95)], 7, 2, "lemon")
        transform(start, (0, i * tau / 3, 0))
    done()

    begin("halo")
    # Gold notches signal an overcharged suit and follow the pilot, not the camera.
    for s in (-1, 1):
        arc(0, 0, 0, 48, 42, s * 0.82, s * 2.05, "gold", 3, 12)
        arc(0, 2, 0, 48, 42, s * 0.86, s * 1.32, "lemon", 2, 4)
    done()

    begin("stream")
    # The shot starts at the muzzle axis and terminates at the sampled hunter centre.
    tube((0, 0, 0), (0, 0, 100), 4.3, "lamp", 6, 1.8)
    for s in (-1, 1):
        tube((s * 6, 0, 12), (s * 3, 0, 84), 2.6, "sky", 6, 1.6)
    for z in (31, 59):
        mark(0, 4, z, 10, "mint")
    done()

    begin("dash")
    for s in (-1, 1):
        cap([(13, 98), (20, 98), (26, 0), (22, 4)], 0, 1.4, "sky", s)
        cap([(24, 95), (29, 95), (34, 19)], 1, 1.4, "mint", s)
    for n in (18, 43, 68):
        mark(0, 2, n, 14, "lamp")
    done()

    begin("pulse")
    for i in range(8):
        start = len(verts)
        arc(0, 1, 0, 98, 91, -0.32, 0.32, "null", 2, 6)
        plate([(-6, 84), (0, 116), (6, 84)], 4, 3, "null")
        transform(start, (0, i * pi / 4, 0))
    done()

    # Amber end guards on the four real blockers. Do not grow their plan dimensions.
    begin("combs", (4.2, 1.2, 0.84))
    for s in (-1, 1):
        x = s * 171
        for z in (-26, 26):
            box(x, 114, z, 59, 9, 13, "ink", 3)
            box(x, 120, z, 46, 4, 9, "gold", 1.5)
        box(s * 198, 111, 0, 11, 12, 48, "seal", 3)
        box(s * 198, 119, 0, 8, 5, 34, "gold", 2)
    done()

    # Paired transformers on the carriage roofs, clear of the authored 09 and route arrows.
    begin("rectifier")
    for s in (-1, 1):
        box(s * 95, -13, 0, 12, 18, 764, "ink", 3)
        for i in range(7):
            box(s * 95, -2, (i - 3) * 108, 7, 6, 94, "lilac", 1.5)
        z = s * 119
        box(0, -9, z, 139, 15, 84, "ink", 4)
        box(0, -2, z, 126, 12, 71, "seal", 5)
        box(0, 3, z, 98, 10, 52, "ink", 2)
        for j in range(5):
            box((j - 2) * 18, 10, z, 11, 6, 43, "violet", 2)
        for j in (-1, 1):
            box(j * 62, 6, z, 10, 8, 50, "gold", 2)
            box(j * 62, 9, z, 6, 6, 27, "lemon", 1)
            zfan = s * 238
            x = j * 36
            dial(x, -6, zfan, 33, 15, "ink", 12)
            annulus(x, 3, zfan, 32, 26, 6, "steel", 12)
            for q in range(6):
                start = len(verts)
                plate([(0, 2), (-10, 17), (4, 23), (5, 9)], 3, 5, "navy")
                transform(start, (0, q * tau / 6, 0), (x, 0, zfan))
            dial(x, 8, zfan, 9, 4, "violet", 8)
    done()


kite()
razor()
lights()
