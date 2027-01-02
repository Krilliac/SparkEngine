"""Construct the Ciderwake village in Spark metres and export individual scene pivots."""

import bpy
import math
import random
from mathutils import Vector
from math import sin, cos, tau
from author_io import ROOT, freeze_bevels, start_geometry

out = start_geometry()
random.seed(11491)
bpy.ops.wm.read_factory_settings(use_empty=True)
palette = {
    "ink": "211e32",
    "shade": "27192a",
    "shadow": "352637",
    "violet": "533159",
    "sandal": "694048",
    "beam": "573140",
    "plank": "914539",
    "oak": "ba6945",
    "maple": "e99753",
    "honey": "c58b47",
    "wheat": "f8c670",
    "pearl": "ffedd3",
    "pale": "e8ceb3",
    "china": "f5d399",
    "paper": "f4ddbf",
    "plaster": "d3b39b",
    "clay": "bd764c",
    "porch": "bc9a84",
    "slate": "45556b",
    "pewter": "6c8094",
    "fog": "98aeb7",
    "ice": "c2d3cb",
    "brick": "be4935",
    "tile": "8e303c",
    "rose": "e16c44",
    "ruby": "861d35",
    "poppy": "f4423c",
    "berry": "b4214f",
    "roof": "164960",
    "teal": "197681",
    "pine": "244846",
    "moss": "476249",
    "fern": "7f9f55",
    "lime": "b7bb55",
    "sun": "ffd765",
    "grass": "67784f",
    "field": "93aa58",
    "russet": "a03828",
    "redleaf": "d45427",
    "apricot": "f78936",
    "flame": "ffa430",
    "amber": "f4bc3d",
    "gold": "edaf42",
    "shine": "fff5ae",
    "brass": "a75e2a",
    "mint": "5be9b9",
    "aqua": "28ced9",
    "turquoise": "007b9e",
    "deepblue": "1c2877",
    "sky": "476fa2",
    "azure": "3573b6",
    "navy": "273756",
    "ribbon": "d72339",
    "skin": "df9668",
    "light": "ffca90",
    "blush": "c45d45",
    "bark": "5d3730",
    "mustard": "d28639",
    "mauve": "83498b",
    "plum": "522a6c",
    "iris": "ac63c5",
    "cream": "fff2da",
    "tarn": "4a746b",
    "peak": "697a88",
    "distant": "74829a",
    "frost": "c3c2b6",
    "cloud": "cab3ad",
    "infill": "3e6871",
    "darkleaf": "265252",
    "lit": "fff8c1",
}


def material(k):
    m = bpy.data.materials.new(k)
    rgb = tuple(int(palette[k][i : i + 2], 16) / 255 for i in (0, 2, 4))
    m.diffuse_color = (*rgb, 1)
    if not m.use_nodes:
        m.use_nodes = True
    bsdf = m.node_tree.nodes.get("Principled BSDF")
    bsdf.inputs["Base Color"].default_value = (*rgb, 1)
    bsdf.inputs["Roughness"].default_value = 0.6
    return m


mats = {k: material(k) for k in palette}


def layer(name):
    global collection
    collection = bpy.data.collections.new(name)
    bpy.context.scene.collection.children.link(collection)


def co(x, y, z):
    return (-x, z, y)


def make(name, verts, faces, mat, bev=0):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(verts, [], faces)
    mesh.update()
    ob = bpy.data.objects.new(name, mesh)
    collection.objects.link(ob)
    mesh.materials.append(mats[mat])
    if bev:
        mod = ob.modifiers.new("Edge highlights", "BEVEL")
        mod.width = bev
        mod.segments = 1
        mod.limit_method = "ANGLE"
        mod.harden_normals = True
    return ob


def box(name, x, y, z, w, h, d, mat, bev=0.0, rot=0):
    v = [
        (a * w * 0.5, b * d * 0.5, c * h * 0.5)
        for c in (-1, 1)
        for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1))
    ]
    faces = [(3, 2, 1, 0), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)]
    o = make(name, v, faces, mat, bev)
    o.location = co(x, y, z)
    if rot:
        o.rotation_euler[2] = math.radians(rot)
    return o


def beam(name, a, b, size, mat, bev=0):
    av, bv = Vector(co(*a)), Vector(co(*b))
    ob = box(name, 0, 0, 0, size, (bv - av).length, size, mat, bev)
    ob.location = (av + bv) * 0.5
    ob.rotation_mode = "QUATERNION"
    ob.rotation_quaternion = (bv - av).to_track_quat("Z", "Y")
    return ob


def export(key, origin=(0, 0, 0), scale=(1, 1, 1), uv=False):
    bpy.ops.object.select_all(action="DESELECT")
    obs = list(collection.objects)
    for ob in obs:
        ob.select_set(True)
    bpy.context.view_layer.objects.active = obs[0]
    if not uv:
        freeze_bevels(obs)
        for ob in obs:
            mesh = ob.data
            if len(mesh.uv_layers):
                continue
            layer_uv = mesh.uv_layers.new(name="Surface")
            for poly in mesh.polygons:
                axis = max(range(3), key=lambda i: abs(poly.normal[i]))
                axes = [i for i in range(3) if i != axis]
                for li in poly.loop_indices:
                    v = mesh.vertices[mesh.loops[li].vertex_index].co
                    layer_uv.data[li].uv = (v[axes[0]], v[axes[1]])
    bpy.ops.wm.obj_export(
        filepath=str(out / (key + ".obj")),
        export_selected_objects=True,
        export_materials=True,
        export_normals=True,
        export_uv=True,
        export_triangulated_mesh=True,
        apply_modifiers=True,
        forward_axis="Z",
        up_axis="Y",
        path_mode="RELATIVE",
    )
    # Preserve world-space editable proportions. The scene supplies the actor scale and offset.
    file = out / (key + ".obj")
    rows = []
    for line in file.read_text(encoding="utf8").splitlines():
        if line.startswith("v "):
            values = map(float, line.split()[1:])
            line = "v " + " ".join(f"{(v - o) / s:.8f}" for v, o, s in zip(values, origin, scale))
        elif line.startswith("vn "):
            values = map(float, line.split()[1:])
            # The world matrix applies S to positions and S^-T to normals at runtime.
            # Encoding vertices with S^-1 must therefore encode normals with S^T.
            n = Vector(tuple(v * s for v, s in zip(values, scale))).normalized()
            line = "vn " + " ".join(f"{v:.7f}" for v in n)
        rows.append(line)
    file.write_text("\n".join(rows) + "\n", newline="\n", encoding="utf8")
    print(key, len(obs), "components")


def panel(name, pts, z, depth, mat, bev=0):
    pts = list(pts)
    n = len(pts)
    if sum(p[0] * q[1] - p[1] * q[0] for p, q in zip(pts, pts[1:] + pts[:1])) < 0:
        pts.reverse()
    vs = [co(x, y, z + t * depth * 0.5) for t in (-1, 1) for x, y in pts]
    fs = [tuple(reversed(range(n))), tuple(range(n, n * 2))]
    for j in range(n):
        fs.append((j, (j + 1) % n, (j + 1) % n + n, j + n))
    return make(name, vs, fs, mat, bev)


def diamond(name, x, y, z, w, h, d, mat, bev=0):
    return panel(name, [(x, y + h / 2), (x + w / 2, y), (x, y - h / 2), (x - w / 2, y)], z, d, mat, bev)


def loft(name, levels, mat, n=12, off=0.5, bev=0):
    verts = []
    faces = []
    for x, y, z, w, d in levels:
        for j in range(n):
            a = (j + off) * tau / n
            verts.append(co(x + w * sin(a), y, z + d * cos(a)))
    for i in range(len(levels) - 1):
        b = i * n
        for j in range(n):
            a = b + j
            q = b + (j + 1) % n
            faces.append((a, q, q + n, a + n))
    faces.extend([tuple(reversed(range(n))), tuple(range(len(verts) - n, len(verts)))])
    return make(name, verts, faces, mat, bev)


def cyl(name, x, y, z, rad, h, mat, n=16, bev=0):
    return loft(name, [(x, y - h / 2, z, rad, rad), (x, y + h / 2, z, rad, rad)], mat, n, bev=bev)


def gem(name, x, y, z, r, h, mat, n=6):
    return loft(
        name,
        [(x, y - h * 0.5, z, 0.009, 0.009), (x, y + 0.08 * h, z, r, r), (x, y + h * 0.5, z, 0.009, 0.009)],
        mat,
        n,
    )


def ball(name, x, y, z, w, h, d, mat, n=12, m=7):
    return loft(
        name,
        [(x, y + h * sin(a), z, w * cos(a), d * cos(a)) for a in [-1.45 + i * 2.9 / m for i in range(m + 1)]],
        mat,
        n,
    )


def ring(name, x, y, z, r, t, mat, mode="flat", n=36, ratio=1):
    v = []
    f = []
    s = 6
    for i in range(n):
        a = tau * i / n
        for j in range(s):
            b = tau * j / s
            rad = r + cos(b) * t
            if mode == "flat":
                v.append(co(x + sin(a) * rad, y + t * sin(b), z + cos(a) * rad * ratio))
            else:
                v.append(co(x + cos(a) * rad, y + sin(a) * rad * ratio, z + t * sin(b)))
    for i in range(n):
        for j in range(s):
            a = i * s + j
            b = ((i + 1) % n) * s + j
            f.append((a, b, b - j + (j + 1) % s, a - j + (j + 1) % s))
    return make(name, v, f, mat)


def donor(key, x, y, z, s, yaw=180, override=None):
    mapper = {
        "RPG_stone": "slate",
        "RPG_iron": "navy",
        "RPG_timber": "beam",
        "RPG_brass": "gold",
        "RPG_endgrain": "plank",
        "RPG_thatch": "wheat",
        "RPG_water": "aqua",
        "RPG_flame": "flame",
    }
    if override:
        mapper.update(override)
    vertices = []
    batches = {}
    a = math.radians(yaw)
    c = cos(a)
    q = sin(a)
    for line in (ROOT / "Assets/Models/RPG/Kit" / (key + ".obj")).read_text(encoding="utf8").splitlines():
        if line.startswith("v "):
            X, Y, Z = map(float, line.split()[1:4])
            vertices.append(co(x + s * (X * c + Z * q), y + s * Y, z + s * (-X * q + Z * c)))
        elif line.startswith("usemtl "):
            k = line.split()[1]
        elif line.startswith("f "):
            batches.setdefault(k, []).append(tuple(int(u.split("/")[0]) - 1 for u in line.split()[1:]))
    for k, faces in batches.items():
        ids = sorted(set(v for f in faces for v in f))
        m = {v: i for i, v in enumerate(ids)}
        make(key + " " + k, [vertices[v] for v in ids], [tuple(m[v] for v in f) for f in faces], mapper[k])
