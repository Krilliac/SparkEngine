"""Blender mesh tools for the Meridian observatory. Arguments use engine metres (+Y up, +Z north)."""

import bpy, math
from math import cos, sin, tau
from mathutils import Vector
from pathlib import Path
import sys

# Meridian geometry and the existing starter kits share one projection convention.
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "StarterTemplates"))
from author_io import start_geometry, freeze_bevels

out = start_geometry()
bpy.ops.wm.read_factory_settings(use_empty=True)

palette = {
    "ink": "100F26",
    "midnight": "1B2340",
    "navy": "1F355A",
    "indigo": "333265",
    "violet": "5D53A0",
    "berry": "8F3362",
    "glass": "225278",
    "cobalt": "2187C3",
    "pearl": "BEDDF2",
    "clay": "BF4731",
    "scarlet": "EB4622",
    "rose": "EC3551",
    "iron": "354866",
    "steel": "54738E",
    "zinc": "88BDD0",
    "chalk": "EEE5C8",
    "alabaster": "AFB2AA",
    "teal": "125061",
    "lagoon": "198A90",
    "turquoise": "23C4C9",
    "mint": "89FFE3",
    "ice": "B6F7FF",
    "cyan": "50E7EC",
    "copper": "AB5536",
    "brass": "C8793C",
    "bronze": "854D35",
    "sand": "DBA55A",
    "gold": "FFB740",
    "sun": "FFE37D",
    "ivory": "FFF2CB",
    "white": "FFFFFF",
    "silk": "FFC18C",
    "azure": "5096CC",
    "plum": "614582",
    "lilac": "AE84CC",
    "dusk": "735482",
    "mist": "675C91",
    "fog": "3B426D",
    "shade": "202645",
}


def material(key):
    m = bpy.data.materials.new("Solar_" + key)
    rgb = bytes.fromhex(palette[key])
    m.diffuse_color = tuple(v / 255 for v in rgb) + (1,)
    return m


mats = {k: material(k) for k in palette}


def layer(name):
    global collection
    collection = bpy.data.collections.new(name)
    bpy.context.scene.collection.children.link(collection)


def co(x, y, z):
    return -x, z, y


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
    return ob


def export(name, origin=(0, 0, 0)):
    """Batch each material once. Export pivot-local meshes, leaving editable parts in place."""
    import collections

    bpy.context.view_layer.update()
    obs = list(collection.objects)
    freeze_bevels(obs)
    bpy.context.view_layer.update()
    v, vt, vn = {}, {}, {}
    faces = collections.defaultdict(list)

    def ref(table, value):
        s = " ".join(
            format(float(x), ".6f").rstrip("0").rstrip(".") if abs(x) >= 0.0000005 else "0" for x in value
        )
        return table.setdefault(s, len(table) + 1)

    for ob in obs:
        mesh = ob.data
        if not mesh.uv_layers:
            uv = mesh.uv_layers.new(name="Surface")
            for poly in mesh.polygons:
                axis = max(range(3), key=lambda i: abs(poly.normal[i]))
                axes = [i for i in range(3) if i != axis]
                for li in poly.loop_indices:
                    p = mesh.vertices[mesh.loops[li].vertex_index].co
                    uv.data[li].uv = (p[axes[0]], p[axes[1]])
        mesh.calc_loop_triangles()
        tex = mesh.uv_layers.active
        normals = ob.matrix_world.to_3x3().inverted().transposed()
        for t in mesh.loop_triangles:
            if t.area < 1e-10:
                raise ValueError((name, ob.name, t.area))
            n = normals @ t.normal
            ni = ref(vn, co(*n.normalized()))
            triplet = []
            for li in t.loops:
                p = ob.matrix_world @ mesh.vertices[mesh.loops[li].vertex_index].co
                if name == "celestial":
                    ni = ref(vn, co(*Vector((-p.x, -p.y, 0)).normalized()))
                vi = ref(v, [a - b for a, b in zip(co(*p), origin)])
                ui = ref(vt, tex.data[li].uv)
                triplet.append(f"{vi}/{ui}/{ni}")
            faces[mesh.materials[t.material_index].name].append("f " + " ".join(triplet))
    lines = [f"mtllib {name}.mtl", f"o {name}"]
    for label, table in (("v", v), ("vt", vt), ("vn", vn)):
        lines.extend(f"{label} {k}" for k in table)
    material_lines = []
    for key, triangles in sorted(faces.items()):
        lines.append("usemtl " + key)
        lines.extend(triangles)
        rgb = bpy.data.materials[key].diffuse_color[:3]
        material_lines.extend(["newmtl " + key, "Kd " + " ".join(f"{c:.6f}" for c in rgb), "illum 2", ""])
    (out / (name + ".obj")).write_text("\n".join(lines) + "\n", encoding="utf8", newline="\n")
    (out / (name + ".mtl")).write_text("\n".join(material_lines), encoding="utf8", newline="\n")
    print(name, len(obs), "objects", sum(map(len, faces.values())), "triangles", len(faces), "ranges")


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


def branch(name, pts, mat, n=7):
    """Sweep tapered tubes in a coherent frame at each bend."""
    points = [Vector(co(*p[:3])) for p in pts]
    verts = []
    faces = []
    ref = Vector((1, 0, 0))
    for i, p in enumerate(points):
        along = (points[min(i + 1, len(points) - 1)] - points[max(i - 1, 0)]).normalized()
        if abs(ref.dot(along)) > 0.96:
            ref = Vector((0, 1, 0))
        v = along.cross(ref).normalized()
        ref = v.cross(along).normalized()
        for j in range(n):
            a = tau * j / n
            verts.append(p + (ref * cos(a) + v * sin(a)) * pts[i][3])
            if i:
                a = (i - 1) * n + j
                b = (i - 1) * n + (j + 1) % n
                faces.append((a, b, b + n, a + n))
    faces.extend([tuple(reversed(range(n))), tuple(range(len(verts) - n, len(verts)))])
    return make(name, verts, faces, mat)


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
