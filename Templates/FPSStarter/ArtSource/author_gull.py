"""Author the Gull 07 range marker, a camera-relative training prop for FPSStarter.
Blender 5.2.0, factory startup, no external input. X right, Y up, +Z forward.
Dimensions in the builders are millimetres. Asset coordinates are metres.
Run with --out pointing to the project's Assets directory or a separate scratch folder.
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
kit = root / "Models" / "Breakwater"
kit.mkdir(exist_ok=True, parents=True)
bpy.ops.wm.read_factory_settings(use_empty=True)
S = bpy.context.scene
S.unit_settings.system = "METRIC"
pal = {
    "tar": "091421",
    "seal": "132232",
    "storm": "263e50",
    "steel": "507188",
    "wake": "84a8b0",
    "ivory": "dfd7b8",
    "chalk": "f8f0cf",
    "rust": "a12e16",
    "flare": "f65b20",
    "buoy": "ffa52b",
    "sound": "0b585f",
    "teal": "0e9a9a",
    "glass": "57efe5",
    "lamp": "ffffff",
    "glove": "3a3240",
    "hide": "825144",
    "welt": "d28b57",
}


def rgb(k):
    a = pal[k]
    return tuple(int(a[i : i + 2], 16) / 255.0 for i in (0, 2, 4))


def collection(name):
    col = bpy.data.collections.new(name)
    S.collection.children.link(col)
    return col


source = collection("Gull 07 | editable solids")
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
    lines = ["# Breakwater 07 | original SparkEngine FPSStarter art", "mtllib " + tag + ".mtl", "o " + tag]
    lines += ["v " + fmt([a / b for a, b in zip(p, scale)]) for p in points]
    lines += ["vt " + fmt(p) for p in uv]
    lines += ["vn " + fmt(p) for p in ns]
    mtl = ["# Breakwater 07 | solid faceted diffuse palette"]
    for k, tri in sorted(groups.items()):
        lines += ["usemtl G07_" + k] + tri
        mtl += ["", "newmtl G07_" + k, "Kd " + fmt(rgb(k)), "Ks 0.15 0.15 0.15", "Ns 28", "d 1", "illum 2"]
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


# Build in the tool's own frame. The lean is baked so the moving pieces can use
# exactly the same orientation as the camera, including steep look angles.
lean = Matrix.Rotation(-0.35, 3, "Y") @ Matrix.Rotation(-0.095, 3, "X")


def bake():
    for i, p in enumerate(verts):
        verts[i] = lean @ p


def export():
    for i, p in enumerate(verts):
        verts[i] = p * 0.001
    finish()


def flank(path, x, d, k):
    start = len(verts)
    panel(path, 0, d, k)
    transform(start, (0, -pi / 2, 0), (x, 0, 0))


def casing(sections, k):
    # z, vertical centre, half-width, half-height, chamfer
    points = []
    polys = []
    for z, y, w, h, t in sections:
        points.extend(
            (x, y + v, z)
            for x, v in (
                (-w + t, -h),
                (w - t, -h),
                (w, -h + t),
                (w, h - t),
                (w - t, h),
                (-w + t, h),
                (-w, h - t),
                (-w, -h + t),
            )
        )
    polys.append(tuple(reversed(range(8))))
    for i in range(len(sections) - 1):
        for j in range(8):
            a = i * 8 + j
            b = i * 8 + (j + 1) % 8
            polys.extend(((a, b, b + 8), (a, b + 8, a + 8)))
    polys.append(tuple(range(len(points) - 8, len(points))))
    chunk(points, polys, k)


def bolt(x, y, z, r=1.65):
    tube((x - 0.65, y, z), (x + 0.65, y, z), r, "wake", 8)
    tube((x - 0.86, y, z), (x - 0.62, y, z), r * 0.49, "tar", 6)


def scope():
    # An open-frame rangefinder with a floating prism, sight gates and a scalloped wheel.
    box(0, 24, 3, 33, 8, 35, "tar", 2)
    box(0, 28, 3, 37, 5, 29, "steel", 2)
    box(0, 31, 3, 29, 4, 24, "seal", 1.5)
    for z, outer, inner, d, k in (
        (5, 19, 14, 15, "storm"),
        (-4, 20, 13, 4, "tar"),
        (-6.6, 18.4, 16.8, 1.6, "buoy"),
        (-6.4, 15.7, 13.2, 1.1, "steel"),
        (11, 20, 14, 4, "flare"),
        (14, 18, 13, 3, "seal"),
    ):
        ring(0, 46, z, outer, inner, d, k, 16)
    for side in [-1, 1]:
        box(side * 17, 41, 3, 5, 21, 16, "seal", 2)
        box(side * 18, 42, 2, 5, 14, 11, "steel", 1)
    tube((-25, 44, 2), (-17, 44, 2), 6.4, "tar", 12)
    tube((-26, 44, 2), (-22, 44, 2), 6.85, "steel", 12)
    tube((-27, 44, 2), (-26, 44, 2), 4.5, "seal", 12)
    tube((-27.4, 44, 2), (-27, 44, 2), 1.9, "glass", 8)
    for x in [-10, 10]:
        box(x, 46, -4, 5, 1.25, 3, "glass", 0.3)
    box(0, 35, -3, 1.5, 6, 3, "glass", 0.3)
    # Posts cast the sight pip against the empty opening.
    panel([(-3, 34), (3, 34), (0, 43)], 4, 2, "tar")
    disk(0, 42, 2, 1.8, 2.4, "glass", 8)


def grip():
    # The glove rises from the sleeve, curls underneath the forward grip and presses against its left side.
    tube((-42, -106, -11), (-15, -59, 35), 26, "seal", 12, 21)
    tube((-40, -100, -6), (-32, -83, 12), 27, "storm", 12, 24)
    tube((-34, -86, 9), (-32, -82, 13), 25, "buoy", 12)
    tube((-32, -82, 13), (-29, -78, 17), 23.5, "tar", 12)
    tube((-29, -78, 17), (-23, -66, 28), 23.2, "teal", 12, 21.6)
    tube((-23, -66, 28), (-21, -61, 32), 22.8, "seal", 12)
    egg((-16, -46, 47), (24, 28, 31), "glove", 12, 7, -0.25)
    egg((-25, -41, 46), (17, 20, 25), "seal", 12, 7, -0.12)
    for i in range(4):
        z = 28 + 10.2 * i
        egg((-18, -29 + i * 0.9, z), (16, 18, 7), "tar", 10, 6, -0.22)
        egg((-24, -27 + i * 0.9, z), (11.6, 14, 6.3), "glove", 9, 6, -0.25)
        egg((-31, -23 + i * 0.9, z), (6.5, 9.1, 5.7), "steel", 9, 5, 0.04)
        egg((-36, -25 + i * 0.8, z), (2.4, 5.6, 4.2), "storm", 8, 4)
    # Bent thumb with a contrasting tendon guard and a separate knuckle.
    tube((-35, -39, 24), (-41, -16, 37), 9.3, "tar", 10, 8.4)
    tube((-37, -39, 23), (-42, -20, 35), 8.1, "hide", 10, 7.8)
    egg((-42, -17, 36), (9, 10, 10), "glove", 10, 6)
    egg((-46, -17, 34), (5, 7, 8), "storm", 10, 6)
    tube((-42, -16, 37), (-33, -6, 57), 8.1, "glove", 10, 6.3)
    tube((-41, -14, 40), (-39.5, -12, 43), 8.35, "welt", 10)
    egg((-35, -7, 54), (7.5, 6.8, 11), "storm", 10, 6)
    # Padded tops and a cuff badge.
    egg((-33, -50, 34), (11, 12, 16), "storm", 9, 6)
    egg((-35, -51, 30), (9, 8, 13), "steel", 8, 5)
    tube((-50, -70, 22), (-42, -70, 22), 7, "tar", 10)
    tube((-51, -70, 22), (-50, -70, 22), 5.4, "buoy", 10)
    tube((-52, -70, 22), (-51, -70, 22), 3, "storm", 8)


def receiver():
    begin("gull_frame")
    # Three nested silhouettes. Chamfers and material breaks follow the service hatches.
    casing(
        [
            (-78, 0, 22, 18, 5),
            (-65, 0, 28, 24, 7),
            (-27, 0, 29, 24, 6),
            (24, 0, 27, 21, 6),
            (63, 0, 21, 18, 6),
            (71, 0, 16, 14, 4),
        ],
        "tar",
    )
    casing([(-73, 1, 22, 19, 6), (-51, 1, 27, 21, 7), (-16, 1, 27, 21, 7), (22, 2, 26, 20, 6)], "storm")
    casing([(19, 0, 26.4, 21, 6), (27, 0, 27, 21, 7), (63, 0, 22, 19, 5), (77, 0, 19, 15, 4)], "ivory")
    casing([(23, 0, 27.9, 22, 7), (30, 0, 27.2, 21.4, 7)], "flare")
    casing([(61, 0, 23, 20, 5), (69, 0, 22, 18, 5)], "teal")
    casing([(70, 0, 21.4, 17.4, 5), (76, 0, 20, 16, 5)], "seal")
    # Finned nose, brass coupling and flush far sight.
    disk(0, 1, 84, 12.2, 30, "tar", 14)
    disk(0, 1, 81, 14, 7, "buoy", 14)
    for j in range(3):
        disk(0, 1, 87 + 3.6 * j, 13.5, 2, "steel", 14)
    disk(0, 1, 102, 14, 9, "seal", 14)
    disk(0, 1, 107.5, 14, 2, "flare", 14)
    disk(0, 1, 111, 13.3, 5, "tar", 14)
    box(0, 18, 68, 12, 6, 13, "tar", 2)
    box(0, 24, 69, 7, 10, 9, "steel", 2)
    box(0, 28, 67, 3.5, 6, 4, "glass", 0.7)
    for i in range(4):
        box(0, 20.8 - i * 0.2, 35 + i * 6.5, 19, 4.4, 4, "storm", 1)
    # Left cheek, serial marker, latch and pressure hose.
    flank([(-54, -16), (-9, -15), (5, -7), (4, 9), (-8, 16), (-51, 16), (-60, 6)], -28.4, 4.8, "ivory")
    flank([(-56, -9), (-46, -11), (-33, 14), (-43, 14)], -31, 1, "flare")
    flank([(-44, -12), (-40, -12), (-27, 14), (-31, 14)], -31, 1, "buoy")
    flank([(-35, -13), (-17, -13), (-6, -5), (-6, 10), (-23, 10)], -31, 1.6, "seal")
    for j in range(3):
        flank([(-31 + 5 * j, -9), (-28 + 5 * j, -9), (-20 + 5 * j, 7), (-23 + 5 * j, 7)], -32, 1.2, "steel")
    for z in (-48, -2, 12):
        bolt(-31, 8, z)
    tube((-29, -13, -47), (-30, -20, -36), 2.1, "teal", 8)
    tube((-30, -20, -36), (-30, -19, -11), 2.1, "teal", 8)
    box(0, 20, -47, 53, 8, 37, "seal", 3)
    box(0, -22, -13, 42, 10, 55, "storm", 4)
    box(-3, -43, -34, 24, 43, 22, "seal", 6)
    box(0, -29, 43, 36, 24, 37, "tar", 7)
    box(0, 20, 7, 44, 7, 36, "steel", 2)
    grip()
    scope()
    bake()
    export()


def slide():
    begin("gull_slide")
    casing([(-69, 14, 19.6, 9, 3), (-59, 14, 24, 12, 4), (-30, 14, 24, 12, 4), (-19, 14, 22, 9, 3)], "teal")
    casing([(-65, 15, 22.9, 11, 3), (-58, 15, 24.7, 12, 3)], "flare")
    box(0, 25, -36, 38, 5, 22, "tar", 2)
    for i in range(3):
        box(0, 27, -29 - i * 6, 32, 4.5, 4, "steel", 1.1)
    for side in [-1, 1]:
        for i in range(4):
            box(side * 23, 16, -57 + i * 6, 5, 13, 3, "sound", 1)
    box(0, 0, -71, 45, 36, 10, "seal", 7)
    box(0, 3, -77, 39, 23, 4, "ivory", 5)
    box(0, 3, -80, 33, 15, 2, "storm", 3)
    # Small rear caution slashes.
    for n in range(4):
        x = -12 + n * 7
        panel([(x, -1), (x + 4, -1), (x + 8, 7), (x + 4, 7)], -81.5, 0.8, "buoy")
    bake()
    # The readout is aligned to screen X so its fill uses a simple X scale.
    # The rail behind it masks the skew where the breech meets the stock.
    box(14, 25, -49, 46, 18, 14, "tar", 4)
    box(14, 27, -55, 45, 16, 5, "buoy", 3.5)
    box(14, 27, -57, 42, 13, 3, "seal", 2)
    box(14, 27, -59, 36, 8, 1.4, "tar", 1.4)
    for x in (-5, 33):
        disk(x, 27, -59, 1.27, 1.6, "steel", 8)
    for i in range(9):
        x = -2 + i * 4
        box(x, 27, -61.5, 1.25 if i != 4 else 1.7, 6.7, 1.5, "tar")
    export()


def power():
    begin("gull_pack")
    # Removable side cassette, with the local 07 stencil made from inlaid solids.
    # Telescoping contacts stay inside the receiver when the cassette is in place.
    for z in (2, 17):
        tube((-24, 3, z), (9, 3, z), 4.4, "steel", 10)
        for x in (-19, -10):
            tube((x, 3, z), (x + 3, 3, z), 5.1, "buoy", 10)
    box(-27, -1, 10, 13, 34, 35, "tar", 4)
    box(-33, 0, 10, 5, 32, 34, "rust", 2)
    box(-36, 0, 10, 5, 30, 31, "flare", 2.25)
    box(-39, 1.5, 10.5, 2.5, 21, 29, "ivory", 1.15)
    box(-40.2, 1.5, 10.5, 1.3, 18, 26, "seal", 0.55)
    for z in (14, 22):
        box(-41, 2, z, 0.95, 13, 2.6, "chalk")
    for y in (-3.5, 7.5):
        box(-41, y, 18, 0.95, 2.3, 7, "chalk")
    # Looking from the left, +Z is to screen left.
    box(-41, 7.5, 5, 0.95, 2.6, 10, "chalk")
    flank([(1, 7), (4.5, 7), (9, -4.4), (5.4, -4.4)], -41, 0.95, "chalk")
    box(-36, -13, 10, 7, 4, 24, "buoy", 1.5)
    for z in (2, 9, 16):
        box(-39, -12, z, 3.7, 3, 3.2, "rust", 1)
    bake()
    export()


def charge():
    begin("gull_charge")
    box(16, 0, 0, 32, 5.6, 0.8, "lamp")
    export()


receiver()
slide()
power()
charge()
