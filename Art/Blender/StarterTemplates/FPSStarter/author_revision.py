"""Build a compact harbour-side training facility around the stock FPS kit in Blender 5.2.
Design coordinates use Spark metres with the ground at Y=0. Export maps Blender Y to Spark Z and reverses X.
"""

import bpy
import math
import random
import sys
from mathutils import Vector
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from author_io import ROOT, freeze_bevels, start_geometry

out = start_geometry()
random.seed(407)
bpy.ops.wm.read_factory_settings(use_empty=True)
palette = {
    "paper": "f2eee2",
    "target": "d7c7a0",
    "bull": "ce2531",
    "scarlet": "8d1c26",
    "rim": "97372a",
    "steel": "344758",
    "shadow": "172737",
    "rail": "304659",
    "glass": "123546",
    "glass_top": "286079",
    "plaster": "8799a3",
    "ice": "92cbd0",
    "trim": "506879",
    "yellow": "f3aa37",
    "oxide": "b45235",
    "red": "b73525",
    "cream": "c9bfa8",
    "hot": "ff7637",
    "black": "111e29",
    "rock1": "354e5e",
    "rock2": "3d5664",
    "rock3": "476370",
    "rock4": "5c7883",
    "pine": "214658",
    "pine_top": "325971",
    "upper": "6e8590",
    "haze": "718896",
    "ridge": "84969f",
    "snow": "a9b5b2",
    "fir": "1a3547",
    "ivory": "cbd6d3",
    "bone": "acb8b6",
    "wood": "756453",
    "sea": "477987",
    "white": "fcf1cd",
    "pale": "bcae95",
    "sky": "c2d4cf",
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


def export(key, uv=False):
    bpy.ops.object.select_all(action="DESELECT")
    obs = list(collection.objects)
    for ob in obs:
        ob.select_set(True)
    bpy.context.view_layer.objects.active = obs[0]
    if not uv:
        freeze_bevels(obs)
        for ob in obs:
            mesh = ob.data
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
    print(key, len(obs), "components")


def mark(num, x, y, z, scale, mat):
    for j, digit in enumerate(num):
        strokes = {
            "0": "abcefg",
            "7": "acf",
            "1": "cf",
            "2": "acdeg",
            "3": "acdfg",
            "4": "bcdf",
            "5": "abdfg",
            "6": "abdefg",
            "8": "abcdefg",
            "9": "abcdfg",
        }
        for stroke, (a, b, w, h) in zip(
            "abcdefg",
            [
                (0, 1, 0.92, 0.2),
                (-0.46, 0.5, 0.2, 0.95),
                (0.46, 0.5, 0.2, 0.95),
                (0, 0, 0.92, 0.2),
                (-0.46, -0.5, 0.2, 0.95),
                (0.46, -0.5, 0.2, 0.95),
                (0, -1, 0.92, 0.2),
            ],
        ):
            if stroke in strokes[digit]:
                box(
                    "Basin digits",
                    x + (a + 1.4 * (j - (len(num) - 1) / 2)) * scale,
                    y + b * scale,
                    z,
                    w * scale,
                    h * scale,
                    0.04,
                    mat,
                )


layer("Seawall and dispatch tower")
# Retaining walls, horizontal apron and repeating supports.
for side in (-1, 1):
    x = side * 25.25
    box("Breakwater", x, 1.29, 0, 0.44, 2.58, 51.84, "steel", 0.09)
    box("Rub rail", x - side * 0.19, 0.42, 0, 0.38, 0.79, 51.84, "shadow", 0.07)
    box("Sunlit coping", x, 2.56, 0, 0.68, 0.22, 51.84, "bone", 0.035)
    box("Inset signal lane", x - side * 0.23, 1.87, 0, 0.06, 0.095, 51.84, "yellow")
    for i in range(-5, 8):
        z = -5 + i * 4
        box("Pier", x - side * 0.24, 1.51, z, 0.55, 3.02, 0.54, "trim", 0.06)
        box("Pier collar", x - side * 0.24, 0.6, z, 0.73, 1.2, 0.72, "shadow", 0.06)
        box("Pier cap", x - side * 0.24, 2.94, z, 0.58, 0.25, 0.6, "yellow", 0.025)
        if i in (-5, -3, -1, 1, 3, 5):
            for j in range(4):
                box(
                    "Damping plate",
                    x - side * 0.24,
                    1.05 + j * 0.17,
                    z + 1.98,
                    0.15,
                    0.105,
                    2.8,
                    "black",
                    0.025,
                )
        if i in (-3, 0, 4, 7):
            beam("Lamp mast", (x, 2.5, z), (x, 8.6, z), 0.14, "steel")
            beam("Cantilever", (x, 8.6, z), (x - side * 3.16, 9.2, z), 0.14, "steel")
            beam("Stay", (x, 7.31, z), (x - side * 2.31, 8.96, z), 0.075, "trim")
            box("Luminaire", x - side * 3.12, 9.11, z, 1.22, 0.42, 0.811, "shadow", 0.025)
            box("Light strip", x - side * 3.12, 9.033, z - 0.41, 1.09, 0.166, 0.036, "white")
# Complete the range behind the arrival camera. Leave the floor uninterrupted back to the access ramp.
rear_start = len(collection.objects)
box("Rear impact wall", 0, 1.49, -14, 27, 2.98, 0.55, "rail", 0.08)
box("Rear coping", 0, 2.96, -14, 27, 0.17, 0.75, "cream", 0.04)
box("Lower baffle", 0, 0.51, -13.73, 27, 0.99, 0.29, "shadow", 0.05)
box("Stripe", 0, 2.47, -13.71, 27, 0.083, 0.1, "yellow")
for i in range(7):
    box("Rear pier", -12 + i * 4, 1.59, -13.76, 0.46, 3.18, 0.6, "trim", 0.03)
    box("Rear cap", -12 + i * 4, 3.09, -13.76, 0.54, 0.21, 0.66, "yellow", 0.03)
for i in (-1, 1):
    box("South store", i * 8.2, 2.72, -17, 8.9, 5.44, 5, "steel", 0.065)
    box("Store canopy", i * 8.2, 5.42, -17, 9.6, 0.46, 6.3, "shadow", 0.08)
    box("Store lighting", i * 8.2, 5.46, -13.84, 9.31, 0.088, 0.044, "ice", 0.008)
    for j in range(5):
        box("Store glazing", i * 8.2 - 3.2 + j * 1.6, 4.21, -14.48, 1.41, 1.32, 0.102, "glass", 0.025)
        box("Store louvre", i * 8.2 - 3.2 + j * 1.6, 4.65, -14.42, 1.38, 0.166, 0.05, "ice")
# Rear freight lift and side loading bays.
box("South hatch", 0, 2.1, -13.32, 6.65, 4.2, 0.58, "shadow", 0.05)
for s in (-1, 1):
    box("Door", s * 1.46, 1.73, -13, 2.84, 3.45, 0.18, "trim", 0.03)
    for j in range(5):
        box("Door rib", s * 1.46, 0.31 + j * 0.62, -12.89, 2.74, 0.15, 0.08, "steel", 0.02)
    box("Warning", s * 1.46, 1.59, -12.84, 2.74, 0.16, 0.05, "yellow")
    box("Inspection window", s * 1.46, 2.49, -12.79, 1.69, 0.43, 0.11, "glass", 0.04)
    box("Transom", s * 1.46, 2.62, -12.726, 1.46, 0.075, 0.035, "ice")
    box("Corner armour", s * 3.12, 1.88, -12.97, 0.51, 3.76, 0.51, "plaster", 0.055)
    for j in range(4):
        box("Hazard", s * 3.12, 0.19 + j * 0.45, -12.7, 0.44, 0.215, 0.05, "oxide")
    box("Gate light", s * 2, 3.77, -12.98, 1.21, 0.15, 0.17, "white")
    box("Top status", s * 3.09, 4.23, -13.16, 0.21, 0.21, 0.18, "hot", 0.02)
    for j in range(3):
        box("Utility", s * (7 + j * 1.5), 5.96, -16.95, 0.9, 0.91, 1.3, "trim", 0.05)
        box("Utility roof", s * (7 + j * 1.5), 6.48, -16.95, 1.18, 0.15, 1.59, "shadow")
beam("Control aerial", (-7, 5.62, -16.65), (-7, 8.95, -16.65), 0.11, "steel")
box("Rear beacon", -7, 9, -16.65, 0.18, 0.2, 0.18, "red")
for ob in list(collection.objects)[rear_start:]:
    ob.location *= 1.97
    ob.scale *= 1.97
    ob.location[1] -= 0.46
# Keep the building shells outside the character centre's movement clamp.
north_start = len(collection.objects)
box("Back retaining wall", 0, 2.15, 20, 28, 4.3, 0.75, "rail", 0.07)
box("Above lock", 0, 4.27, 20, 28, 0.19, 1, "bone", 0.05)
box("Gate recess", 0, 2, 19.53, 9.5, 4, 0.26, "shadow", 0.09)
for j in range(10):
    box(
        "Shutter course",
        0,
        0.2 + j * 0.38,
        19.38,
        8.3,
        0.32,
        0.085,
        "steel" if j not in (1, 8) else "trim",
        0.02,
    )
for side in (-1, 1):
    box("Shutter rail", 4.19 * side, 2.04, 19.25, 0.21, 4.08, 0.25, "black")
    for i in range(3):
        box("Ground marker", side * (6.7 + i * 2.3), 2.3, 19.33, 0.32, 4.6, 0.74, "plaster", 0.02)
    for i in range(4):
        box("Shutter hazard", 4.19 * side, 0.33 + i * 0.52, 19.11, 0.22, 0.27, 0.03, "yellow")
# Left observation post framed by the signalling mast.
box("Control tower core", -10.5, 4.1, 22.8, 5.8, 8.2, 5, "plaster", 0.11)
box("Control left recess", -12.31, 4.79, 20.14, 1.5, 6.35, 0.36, "steel")
box("Control logo stripe", -9.39, 5.4, 20.17, 3.9, 5.45, 0.37, "oxide")
mark("07", -9.35, 6.09, 19.952, 0.97, "white")
box("Observation catwalk", -10.5, 8.15, 22.8, 8, 0.41, 6.8, "shadow", 0.09)
box("Catwalk flashing", -10.5, 8.21, 22.8, 8.04, 0.09, 6.84, "yellow")
box("Observation glass", -10.5, 9.14, 22.8, 7, 1.76, 5.8, "glass", 0.09)
for i in range(7):
    box(
        "Glass panel",
        -13.47 + i * 0.99,
        9.14,
        19.89,
        0.862,
        1.32,
        0.10,
        "glass_top" if i in (0, 1, 5) else "glass",
    )
    box("Reflected sky", -13.47 + i * 0.99, 9.66, 19.82, 0.861, 0.23, 0.05, "upper")
    box("Mullion", -13.97 + i * 0.99, 9.13, 19.81, 0.105, 1.68, 0.19, "black")
box("Observation canopy", -10.5, 10.12, 22.8, 8.5, 0.42, 7, "cream", 0.06)
box("Canopy shadow", -10.5, 9.93, 22.8, 8.37, 0.12, 6.91, "black")
box("Roof rack", -11.8, 10.78, 23.5, 2.7, 1, 2, "steel", 0.12)
for i in range(4):
    box("Air intake", -11.8, 10.5 + i * 0.18, 22.47, 2.38, 0.07, 0.11, "black")
for i in range(3):
    x = -13.3 + 2.19 * i
    h = [2.45, 4.12, 1.38][i]
    beam("Antenna mast", (x, 10.32, 23.8), (x, 10.32 + h, 23.8), 0.11, "steel")
    box("Beacon", x, 10.37 + h, 23.8, 0.18, 0.22, 0.18, "red")
for j in range(3):
    box("Aerial", -11.11, 12.35 + j * 0.61, 23.8, 1.69 - j * 0.32, 0.085, 0.11, "steel")
# Right service hall. Baffles and edge lighting read in silhouette against the sky.
box("Hangar", 12.4, 3.55, 25.3, 13.8, 7.1, 9, "bone", 0.08)
box("Overhang", 12.4, 6.95, 25, 14.5, 0.44, 10.6, "rail", 0.07)
box("Fascia", 12.4, 7.23, 25, 14.62, 0.16, 10.7, "yellow", 0.03)
for j in range(6):
    box("Window", 6.8 + j * 2.2, 5.54, 20.76, 1.98, 1.5, 0.18, "glass")
    box("Window light", 6.8 + j * 2.2, 6.065, 20.64, 1.9, 0.31, 0.09, "ice")
    box("Top brace", 6 + j * 2.2, 6.64, 20.32, 0.18, 0.34, 1.3, "steel")
for j in range(3):
    box("Roof vent", 12.8 + 1.6 * j, 7.88, 23.3, 1, 1.17, 2, "trim", 0.04)
    box("Vent hood", 12.8 + 1.6 * j, 8.5, 23.3, 1.18, 0.2, 2.18, "steel")
for ob in list(collection.objects)[north_start:]:
    ob.location *= 1.31
    ob.scale *= 1.31
    ob.location[2] -= 0.09
for side in (-1, 1):
    box("Outer quay", side * 21.66, 1.25, 25.65, 7.91, 2.5, 0.68, "steel")
    # Industrial annex facade beyond the movement perimeter.
    for i in range(3):
        z = -13 + 12 * i
        x = side * 27.62
        box("Side service shed", x, 2.52, z, 4.072, 5.04, 10.91, "steel", 0.044)
        box("Shed roof", x, 5.04, z, 4.454, 0.39, 11.42, "shadow", 0.034)
        box("Shed flashing", x, 5.236, z, 4.54, 0.088, 11.508, "yellow", 0.011)
        for j in range(4):
            box(
                "Shed glazing",
                x - side * 2.068,
                4.114,
                z + j * 2.548 - 3.824,
                0.11,
                0.848,
                2.213,
                "glass",
                0.01,
            )
            box("Shed transom", x - side * 2.142, 4.402, z + j * 2.548 - 3.824, 0.043, 0.159, 2.197, "upper")
# Cable stay and tall orange shipyard crane on the far right.
for x, h in ((20, 20),):
    for sign in (-1, 1):
        box("Crane leg", x + sign * 0.96, h * 0.5, 44, 0.42, h, 1.14, "oxide")
    for j in range(7):
        a = (-1) ** j * 0.96
        beam("Crane crossmember", (x + a, j * 2.8, 44), (x - a, j * 2.8 + 2.8, 44), 0.2, "oxide")
    for y in (h, h + 1.2):
        box("Jib web", x - 6, y, 44, 26, 0.2, 1.1, "oxide")
    for i in range(18):
        beam(
            "Jib lattice",
            (x - 19 + i * 1.444, h + 0.11 + int(i % 2), 44),
            (x - 19 + (i + 1) * 1.444, h + 0.11 + int((i + 1) % 2), 44),
            0.14,
            "oxide",
        )
    beam("King post", (x, h, 44), (x, h + 5.3, 44), 0.24, "oxide")
    for delta in (-17, -12, 5):
        beam("Tension cable", (x, h + 5.3, 44), (x + delta, h + 1.2, 44), 0.075, "rail")
    box("Crane carriage", x + 4.8, h - 0.8, 44, 3.9, 1.5, 1.65, "steel", 0.065)
    box("Crane cab", x - 1.6, h - 0.8, 44, 1.5, 1.64, 1.65, "trim")
    box("Cab glass", x - 1.6, h - 0.56, 43.1, 1.25, 0.85, 0.19, "glass")
    for j in (-1, 1):
        beam("Hoist line", (x - 14 + j * 0.23, h, 44), (x - 14 + j * 0.23, h - 2, 44), 0.062, "rail")
    box("Hoist", x - 14, h - 2.25, 44, 0.76, 0.56, 0.56, "yellow", 0.03)
    beam("Hook", (x - 14, h - 2.25, 44), (x - 14, h - 3, 44), 0.12, "steel")
    for side in (-1, 1):
        beam("Chains", (x - 14, h - 3, 44), (x - 14 + side * 1.8, h - 4.2, 44), 0.068, "rail")
    box("Shipping case", x - 14, h - 5.1, 44, 4, 1.91, 1.8, "oxide", 0.045)
    for i in range(8):
        box("Case rib", x - 15.81 + 0.51 * i, h - 5.1, 43.07, 0.11, 1.74, 0.09, "red")
export("breakwater")
layer("Distant headlands")
# Layered silhouettes. Keep a single inward winding. Vary snow line, not brightness, on steep faces.
for distance, base, amp, pair, n in (
    (142, 25, 12, ("haze", "ridge"), 112),
    (100, 12.5, 8, ("rock4", "upper"), 135),
    (66, 7, 4, ("rock2", "rock3"), 117),
):
    points = []
    for i in range(n + 1):
        theta = (i % n) * math.tau / n
        y = base + amp * (
            0.58 * math.sin(6 * theta)
            + 0.38 * math.sin(13 * theta + 1.4)
            + 0.29 * math.cos(19 * theta)
            + random.uniform(-0.29, 0.29)
        )
        v = distance + random.uniform(-1.7, 1.7)
        points.append((v * math.sin(theta), y, v * math.cos(theta)))
    points[-1] = points[0]
    for i, (a, b) in enumerate(zip(points, points[1:])):
        c = (a[0] * 0.81, -3, a[2] * 0.81)
        d = (b[0] * 0.81, -3, b[2] * 0.81)
        make("Coastal ridge", [co(*p) for p in (a, b, c, d)], [(0, 1, 2), (1, 3, 2)], pair[(i // 3) % 2])
        if distance == 66:
            for step in range(4):
                k = (step + random.uniform(0, 0.84)) * 0.25
                x, y, z = (u + (v - u) * k for u, v in zip(a, b))
                h = random.uniform(2, 5)
                for tier in (0, 1, 2):
                    top = y + h * (0.35 + tier * 0.325)
                    r = h * (0.29 - 0.05 * tier)
                    ring = [
                        co(
                            x + r * math.sin(j * math.tau / 5),
                            top - h * 0.57,
                            z + r * math.cos(j * math.tau / 5),
                        )
                        for j in range(5)
                    ]
                    make(
                        "Shore pine",
                        [co(x, top, z)] + ring,
                        [(0, j + 1, (j + 1) % 5 + 1) for j in range(5)],
                        "pine" if tier else "fir",
                    )
export("headlands")
layer("Sky")
# Share vertices between spans for seamless radial shading, split UVs on the back seam.
verts = []
faces = []
uvs = []
n = 112
for i in range(n):
    u = i / n
    a = (u - 0.5) * math.tau
    for h in (-20, 210):
        verts.append(co(190 * math.sin(a), h, 190 * math.cos(a)))
    k = 2 * i
    end = 2 * ((i + 1) % n)
    faces.append((k, k + 1, end + 1, end))
    uvs.extend([(u, 0), (u, 1), ((i + 1) / n, 1), ((i + 1) / n, 0)])
verts.append(co(0, 262, 0))
for i in range(n):
    faces.append((2 * n, 2 * ((i + 1) % n) + 1, 2 * i + 1))
    uvs.extend([((i + 0.5) / n, 0.997), ((i + 1) / n, 0.997), (i / n, 0.997)])
sky = make("Sky", verts, faces, "sky")
skyuv = sky.data.uv_layers.new(name="Panorama")
for poly in sky.data.polygons:
    poly.use_smooth = True
for loop in sky.data.loops:
    skyuv.data[loop.index].uv = uvs[loop.index]
export("harbour_sky", True)
# Two reusable, editable props matched to Starter extents in local scene units.
layer("Freestanding cover")


def puck(name, x, y, z, rx, ry, length, mat, up=False, n=32, bev=0.003):
    verts = []
    for j in (-1, 1):
        for i in range(n):
            a = i * math.tau / n
            if up:
                verts.append(co(x + rx * math.sin(a), y + j * length * 0.5, z + ry * math.cos(a)))
            else:
                verts.append(co(x + rx * math.cos(a), y + ry * math.sin(a), z + j * length * 0.5))
    faces = [tuple(reversed(range(n))), tuple(range(n, n * 2))]
    for j in range(n):
        faces.append((j, (j + 1) % n, (j + 1) % n + n, j + n))
    return make(name, verts, faces, mat, bev)


box("Keel", 0, 0.077, 0, 0.91, 0.091, 0.305, "black", 0.019)
for q in (-1, 1):
    box("Rubber stop", q * 0.352, 0.041, 0, 0.242, 0.082, 0.408, "shadow", 0.024)
    box("Galvanized shoe", q * 0.352, 0.087, 0, 0.211, 0.056, 0.393, "trim", 0.015)
    box("Stretcher", q * 0.337, 0.355, 0.008, 0.104, 0.578, 0.366, "shadow", 0.018)
box("Composite shield", 0, 0.373, 0.016, 0.888, 0.522, 0.292, "rail", 0.047)
box("Cool upper lip", 0, 0.633, 0.011, 0.826, 0.093, 0.295, "steel", 0.028)
box("Inset", 0, 0.372, -0.137, 0.639, 0.392, 0.033, "shadow", 0.013)
box("Slate front panel", 0, 0.382, -0.155, 0.606, 0.34, 0.029, "trim", 0.011)
box("Striker", 0, 0.463, -0.177, 0.597, 0.064, 0.024, "oxide", 0.008)
box("Reflector", 0, 0.472, -0.191, 0.595, 0.032, 0.009, "yellow", 0.0035)
box("Intake depression", 0, 0.319, -0.175, 0.284, 0.118, 0.014, "shadow", 0.006)
for i in range(3):
    box("Louvre", 0, 0.278 + i * 0.04, -0.185, 0.265, 0.015, 0.013, "trim", 0.003)
for q in (-1, 1):
    box("Vertical rib", 0.32 * q, 0.379, -0.155, 0.068, 0.491, 0.068, "rail", 0.014)
    box("Status housing", 0.337 * q, 0.582, -0.18, 0.111, 0.083, 0.042, "black", 0.011)
    box("Cool status lamp", 0.337 * q, 0.582, -0.204, 0.077, 0.038, 0.015, "ice", 0.006)
    box("Skid clip", 0.342 * q, 0.162, -0.167, 0.143, 0.122, 0.078, "steel", 0.016)
    for y in (0.158, 0.49):
        puck("Pilot bolt", q * 0.331, y, -0.204, 0.014, 0.018, 0.02, "plaster", n=8, bev=0.002)
    for i in range(3):
        box("Shoe stripe", q * 0.351 + (i - 1) * 0.047, 0.093, -0.198, 0.024, 0.024, 0.008, "yellow")
    for i in range(2):
        beam(
            "Welded chevron",
            (q * (0.19 + i * 0.045), 0.277, -0.176),
            (q * (0.214 + i * 0.045), 0.354, -0.176),
            0.014,
            "bone",
        )
export("cover_barrier")
layer("Self-standing range marker")
puck("Foundation", 0, 0.029, 0, 0.338, 0.338, 0.058, "black", True, 32, 0.008)
puck("Base flange", 0, 0.067, 0, 0.312, 0.312, 0.035, "trim", True, 32, 0.008)
puck("Motor housing", 0, 0.106, 0, 0.211, 0.211, 0.058, "rail", True, 24, 0.011)
puck("Collar", 0, 0.145, 0, 0.102, 0.102, 0.031, "yellow", True, 16, 0.004)
for index in range(8):
    a = index * math.tau / 8
    puck(
        "Hold down bolt",
        0.256 * math.sin(a),
        0.091,
        0.256 * math.cos(a),
        0.017,
        0.017,
        0.016,
        "cream",
        True,
        6,
        0.001,
    )
box("Steel core", 0, 0.30, 0, 0.118, 0.322, 0.12, "trim", 0.018)
box("Ram", 0, 0.359, -0.063, 0.044, 0.21, 0.019, "bone", 0.003)
box("Locking boot", 0, 0.216, 0, 0.156, 0.136, 0.146, "shadow", 0.015)
for j in range(3):
    box("Boot markings", 0, 0.175 + 0.034 * j, -0.078, 0.095, 0.012, 0.014, "oxide")
box("Flare", 0, 0.415, 0.015, 0.256, 0.068, 0.136, "shadow", 0.015)
box("Back plate", 0, 0.673, 0.017, 0.587, 0.486, 0.105, "rail", 0.033)
# Non-scoring boards use colored lane arrows with no rings or red center.
box("Field", 0, 0.673, -0.037, 0.556, 0.46, 0.039, "shadow", 0.019)
for q in (-1, 1):
    for k in (-1, 1):
        puck(
            "Steel rivet", q * 0.231, 0.673 + k * 0.189, -0.057, 0.012, 0.009, 0.009, "steel", n=8, bev=0.001
        )
    box("Status shroud", q * 0.065, 0.937, 0.002, 0.042, 0.073, 0.124, "shadow", 0.006)
box("Status housing", 0, 0.959, 0, 0.176, 0.085, 0.111, "rail", 0.014)
box("Running light", 0, 0.963, -0.051, 0.124, 0.039, 0.033, "ice", 0.006)
for side in (-1, 1):
    for j in (-1, 1):
        y = 0.673 + 0.065 * j
        beam(
            "Lane guide",
            (side * 0.169, y - 0.049, -0.066),
            (0, y + 0.059, -0.066),
            0.038,
            "yellow" if j > 0 else "bone",
            0.003,
        )
    box("Edge reflector", side * 0.192, 0.515, -0.064, 0.037, 0.022, 0.014, "ice")
export("lane_marker")
# Closed scoring case. The four vertical faces exactly bound the module AABB.
# Artwork (including the sole bullseye) belongs to the surface, with no protruding mesh.
layer("Full-size scoring case")
verts = []
faces = []
uvs = []
for side in range(4):
    a = math.pi / 2 * side
    v = []
    for x, y, z in [(-0.5, 0, -0.5), (-0.5, 1, -0.5), (0.5, 1, -0.5), (0.5, 0, -0.5)]:
        v.append(co(x * math.cos(a) + z * math.sin(a), y, -x * math.sin(a) + z * math.cos(a)))
    i = len(verts)
    verts += v
    faces.append((i, i + 1, i + 2, i + 3))
    uvs.extend([(0.002, 0.001), (0.002, 0.999), (0.664, 0.999), (0.664, 0.001)])
for y in (0, 1):
    i = len(verts)
    for x, z in [(-0.5, -0.5), (0.5, -0.5), (0.5, 0.5), (-0.5, 0.5)]:
        verts.append(co(x, y, z))
    faces.append((i, i + 1, i + 2, i + 3) if y == 0 else (i + 3, i + 2, i + 1, i))
    uvs.extend([(0.669, 0.011), (0.998, 0.011), (0.998, 0.392), (0.669, 0.392)])
case = make("Scoring block", verts, faces, "steel")
surface = case.data.uv_layers.new(name="Scoring faces")
for loop in case.data.loops:
    surface.data[loop.index].uv = uvs[loop.vertex_index]
export("scoring_case", True)


# Project-local donor geometry. Keep the studio's kit shape and mount each template prop securely.
def import_donor(path, mapping, offset=(0, 0, 0), reverse=False):
    positions = []
    batches = {}
    for line in path.read_text(encoding="utf8").splitlines():
        if line.startswith("v "):
            x, y, z = map(float, line.split()[1:4])
            sign = -1 if reverse else 1
            positions.append(co(x * sign + offset[0], y + offset[1], z * sign + offset[2]))
        elif line.startswith("usemtl "):
            key = line.split()[1]
        elif line.startswith("f "):
            batches.setdefault(key, []).append(tuple(int(k.split("/")[0]) - 1 for k in line.split()[1:]))
    for material, faces in batches.items():
        keys = sorted(set(i for face in faces for i in face))
        table = {i: j for j, i in enumerate(keys)}
        make(
            path.stem + " " + material,
            [positions[i] for i in keys],
            [tuple(table[i] for i in f) for f in faces],
            mapping[material],
        )


layer("Secured displays")
donor = ROOT / "Assets/Models/FPS/Kit"
stock = {
    "FPS_concrete": "trim",
    "FPS_gunmetal": "shadow",
    "FPS_hazard": "yellow",
    "FPS_signal": "oxide",
    "FPS_gunmetal_paint": "rail",
}
import_donor(donor / "weapon_rack.obj", stock)
box("Retaining panel", 0, 0.549, 0.114, 1.411, 0.736, 0.058, "plaster", 0.015)
box("Lip", 0, 0.216, 0.165, 1.42, 0.096, 0.132, "steel", 0.018)
for q in (-1, 1):
    box("Edge cap", q * 0.684, 0.564, 0.155, 0.044, 0.732, 0.053, "shadow", 0.011)
    box("Braced rest", q * 0.235, 0.538, 0.224, 0.059, 0.17, 0.173, "oxide", 0.008)
    box("Clasp", q * 0.235, 0.581, 0.325, 0.059, 0.123, 0.033, "yellow", 0.006)
import_donor(
    ROOT / "Templates/FPSStarter/Assets/Models/training_rifle.obj",
    {
        "M_gunmetal": "rail",
        "M_navy": "shadow",
        "M_black": "black",
        "M_cyan": "glass_top",
        "M_orange": "hot",
        "M_steel": "steel",
    },
    (-0.124, 0.273, 0.242),
    True,
)
box("Instrument mount", -0.1, 0.707, 0.285, 0.172, 0.066, 0.104, "shadow", 0.013)
export("weapon_rack")
layer("Telemetry")
import_donor(
    donor / "radar_terminal.obj",
    {"FPS_concrete": "plaster", "FPS_gunmetal": "rail", "FPS_hazard": "pale", "FPS_signal": "oxide"},
)
export("radar_terminal")
