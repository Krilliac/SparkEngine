"""Mistral Crossing. Export a reversible, segmented courier from the original Blender master."""
from pathlib import Path
import math
import sys

sys.dont_write_bytecode = True
source = Path(__file__).resolve().parent
sys.path[:0] = [str(source), str(source.parent), str(source.parent.parent)]

import bpy
from mathutils import Matrix
import canvas as c
from canvas import ball, beam, box, co, cyl, diamond, export, gem, layer, loft, panel, ring
from math import cos, sin, pi, tau

with bpy.data.libraries.load(str(source.parent / "mistral.blend"), link=False) as (available, imported):
    imported.collections = ["Iona of the Kestrel survey"]
iona = imported.collections[0]
bpy.context.scene.collection.children.link(iona)
bpy.context.view_layer.update()
for ob in iona.objects:
    ob.matrix_world = Matrix.Translation((0, 2, 0)) @ Matrix.Diagonal((-1, 1, 1, 1)) @ ob.matrix_world
bpy.context.view_layer.update()

# Reuse the modelling and tailoring from the authored player, with independent
# origins for the head, compass and flying scarf. Recut limbs for free joints.
head = {"Hair silhouette", "Face", "Nose", "Ear", "Eye", "Highlight", "Brow", "Cheek",
        "Smile", "Wind swept fringe", "Wind blown locks", "Earring", "Goggle strap",
        "Flight lens", "Specular slash", "Temple", "Bridge"}
retired = {"Ground contact", "Contact centre", "Tread", "Boot", "Spat", "Grip",
           "Topknot", "Hair tie", "Calf", "Boot band", "Breeches", "Kneecap", "Upper sleeve", "Shoulder",
           "Sleeve seam", "Glove", "Cuff", "Wristband", "Mitten", "Thumb", "Needle",
           "Pivot", "Forked end", "Lower ribbon", "Silk in the west wind"}


def cut(is_head):
    for obj in list(iona.objects):
        key = obj.name.split(".")[0]
        if key in retired or (key == "Buckle" and obj.location.z < .55):
            continue
        if (key in head) == is_head:
            iona.objects.unlink(obj)
            c.collection.objects.link(obj)
            obj.data.materials[0] = c.mats[obj.data.materials[0].name.split(".")[0]]


poses = {}


def seal(name, pivot=(0, 0, 0), display=None):
    bpy.context.view_layer.update()
    export(name, pivot)
    poses[c.collection] = (pivot, display or [pivot])


layer("Oilskin and compass case")
cut(False)
for s in (-1, 1):
    for i in range(3):
        diamond("Sun stitching", s * (.201 - i * .04), .768, -.455, .035, .061, .021, "gold")
    beam("Braided strap", (s * .181, .723, -.439), (s * .24, .784, -.456), .032, "shine")
seal("coat", (0, .80, 0))

layer("Iona and the kestrel crown")
cut(True)
# Flight helmet with a rear badge and swept elytra that read in profile.
loft("Lacquered helmet", [(0, 1.687, -.032, .315, .30), (0, 1.835, -.025, .298, .254),
                         (0, 1.951, -.012, .188, .164), (0, 1.972, 0, .086, .097)], "peacock", 16)
for y, rad, key in [(1.724, .315, "bronze"), (1.775, .31, "gold"), (1.811, .304, "water")]:
    loft("Gilt band", [(0, y - .018, -.033, rad, rad - .01),
                      (0, y + .018, -.033, rad, rad - .023)], key, 16)
for s in (-1, 1):
    for j in range(3):
        u, v = .21 + .025 * j, 1.79 - .057 * j
        panel("Folded kestrel plume", [(s * (u + x), v + y) for x, y in [
            (0, -.009), (.126, .033), (.292, .218 - .042 * j), (.23, .03),
            (.139, -.033), (.034, -.067)]], -.204 + j * .009, .057,
            ("shine", "ivory", "water")[j], .004)
    ball("Ear defender", s * .29, 1.671, -.012, .079, .124, .104, "bronze", 10, 5)
    ball("Enamel insert", s * .327, 1.678, -.018, .069, .088, .086, "water", 10, 4)
    beam("Crown rib", (s * .14, 1.823, -.268), (s * .069, 1.976, -.095), .028, "gold")
diamond("Keel", 0, 1.766, -.34, .229, .242, .058, "gold", .009)
diamond("Glass", 0, 1.766, -.375, .134, .161, .038, "water")
diamond("Glint", -.017, 1.787, -.398, .054, .079, .019, "foam")
seal("helm", (0, 1.35, 0))
bpy.data.collections.remove(iona)

layer("Split bearing")
for sign, key in ((-1, "water"), (1, "scarlet")):
    panel("Enamel", [(-.054, 0), (0, sign * .15), (.054, 0)], 0, .02, key)
    panel("Facet", [(-.046, 0), (0, sign * .134), (0, 0)], -.012, .005,
          "shine" if sign > 0 else "foam")
ball("Axle", 0, 0, -.019, .029, .029, .021, "gold", 8, 4)
seal("needle", display=[(0, 1.053, -.627)])

layer("Swallowtail")
ball("Silk knot", 0, 0, 0, .096, .084, .093, "red", 9, 5)
# Folded, two-sided pennant, mitred gold edging, two separate streaming tails.
for strand, width, offset, tint in [(1, .105, 0, "scarlet"), (.77, .064, -.068, "cherry")]:
    rail = [(0, 0, 0), (-.211, .093, -.141), (-.473, .165, -.219),
            (-.714, .13, -.309), (-.977, .243, -.375), (-1.105, .278, -.462)]
    points = [(x * strand, y * strand + i * offset, z * strand, width * scale)
              for i, ((x, y, z), scale) in enumerate(zip(rail, [.48, .73, 1, .84, .72, .06]))]
    for i, (a, b) in enumerate(zip(points, points[1:])):
        x, y, z, w = a
        X, Y, Z, W = b
        face = [co(x, y - w, z), co(X, Y - W, Z), co(X, Y + W, Z), co(x, y + w, z)]
        c.make("Silk", face + [(p, q + .019, r) for p, q, r in face],
               [(0, 1, 2, 3), (7, 6, 5, 4), (1, 0, 4, 5), (2, 1, 5, 6),
                (3, 2, 6, 7), (0, 3, 7, 4)], tint if i != 3 else "flame")
        beam("Embroidered edge", (x, y + w, z), (X, Y + W, Z), .019, "shine")
        if i in (2, 3):
            beam("Chevron", (x, y - w, z), (x, y + w, z), .032, "gold")
seal("silk", display=[(-.195, 1.33, -.231)])


def pair(x, y):
    return [(-x, y, 0), (x, y, 0)]


layer("Sleeve and epaulette")
ball("Padding", 0, -.009, 0, .127, .119, .135, "peacock")
loft("Cuff", [(0, -.26, 0, .103, .104), (0, -.112, 0, .132, .123),
             (0, 0, 0, .106, .107)], "teal", 10)
for y, r, tint in [(-.065, .132, "honey"), (-.176, .124, "navy"), (-.214, .116, "gold")]:
    cyl("Trim", 0, y, 0, r, .031, tint, 10)
ball("Joint", 0, -.238, 0, .096, .098, .094, "navy", 9, 5)
seal("sleeve", display=pair(.389, 1.188))

layer("Gauntlet")
cyl("Leather", 0, -.101, 0, .089, .197, "umber", 10)
for h, r, d, tint in [(-.065, .106, .063, "buff"), (-.109, .111, .028, "gold"),
                       (-.155, .097, .064, "leather"), (-.19, .093, .018, "honey")]:
    cyl("Bracer", 0, h, 0, r, d, tint, 10)
ball("Glove", 0, -.245, 0, .105, .116, .098, "leather", 9, 6)
ball("Thumb", 0, -.211, .067, .054, .064, .064, "buff", 8, 5)
diamond("Inlay", 0, -.147, -.103, .073, .098, .027, "water")
seal("glove", display=pair(.389, .948))

layer("Breeches")
loft("Trousers", [(0, -.394, 0, .088, .09), (0, -.22, 0, .127, .136),
                   (0, 0, 0, .118, .128)], "navy", 10)
ball("Knee", 0, -.385, 0, .099, .096, .094, "slate", 9, 5)
ball("Knee guard", 0, -.364, .066, .108, .099, .062, "buff", 10, 4)
cyl("Gaiter", 0, -.289, 0, .113, .04, "bone", 10)
seal("thigh", display=pair(.151, .8))

layer("Gaiters")
loft("Calf", [(0, -.378, 0, .088, .093), (0, -.104, 0, .112, .12),
              (0, -.015, 0, .08, .086)], "umber", 10)
for y, r, h, key in [(-.053, .114, .046, "linen"), (-.099, .12, .056, "bone"),
                      (-.135, .123, .037, "gold"), (-.275, .108, .039, "copper")]:
    cyl("Gaiter", 0, y, 0, r, h, key, 10, .005)
diamond("Heel spur", 0, -.21, -.113, .089, .118, .039, "honey")
seal("shin", display=pair(.151, .415))

layer("Boots")
box("Tread", 0, -.114, .058, .221, .072, .362, "ink", .019)
box("Boot", 0, -.015, .037, .221, .164, .326, "leather", .032)
box("Cap", 0, -.027, .193, .217, .111, .089, "copper", .022)
for i in range(3):
    box("Grip", 0, -.112, -.067 + .104 * i, .232, .039, .05, "coal")
box("Heel clasp", 0, -.001, -.127, .141, .047, .027, "gold")
seal("boot", display=pair(.151, .03))

layer("Ground contact")
for r, k, h in [(.389, "slate", .003), (.314, "dusk", .005), (.211, "shadow", .007)]:
    cyl("Cast shadow", 0, h, 0, r, .003, k, 18)
seal("contact")

layer("Meridian inlay")
# A pair of wing tips along the tiled border. The compass rose stays unobstructed.
for side in (-1, 1):
    for j, tint in enumerate(["peacock", "gold", "ice"]):
        x, z = side * 1.69, -.12 * j
        for k in (-1, 1):
            box("Feather", x + .071*k, .008 + .001 * j, z, .172, .011, .078, tint, .004, k*34)
seal("inlay", display=[(0, 0, -.61)])

layer("Running escapement")
for s in (-1, 1):
    ring("Enamel track", 0, 0, s * .243, 1.39, .026, "gold", "wall", 48)
    for j in range(8):
        a = tau * j / 8
        panel("Swift", [(sin(a + da)*r, cos(a + da)*r) for da, r in
                        [(-.17, 1.38), (0, 1.63), (.30, 1.41), (0, 1.47)]],
              .266*s, .036, "gold" if j % 2 else "sun")
        diamond("Counter", 1.206*sin(a), 1.206*cos(a), .271*s, .115, .178, .029, "shine")
seal("escapement", display=[(0, 2.28, 11)])

layer("Alpine fireweed")
# Low, sparse drifts flank the paved walk without clipping the boots when crossing the grass.
from random import Random
rng = Random(351907)
for side in (-1, 1):
    for cluster in range(12):
        z0 = -6.6 + 1.13 * cluster + rng.uniform(-.23, .23)
        x0 = side * rng.uniform(2.76, 3.89)
        if math.hypot(x0, z0 - 1) < 2.77 or z0 > 3.9:
            continue
        for k in range(5):
            x = x0 + rng.uniform(-.406, .406)
            z = z0 + rng.uniform(-.514, .514)
            # Match the walk, concentric terrace and diagonal crossing in surface.py.
            distance = math.hypot(x, z - 2.2)
            if min(abs(x) - 1.95, abs(z - 5.432 - x*.264) - .792,
                   abs(distance - 6.65) - .89, distance - 2.256) < .275:
                continue
            h = rng.uniform(.119, .278)
            a = rng.random() * tau
            for off, tint in [(0, "pine"), (2.07, "fern"), (4.14, "lime")]:
                dx, dz = h*.61*sin(a+off), h*.61*cos(a+off)
                loft("Lanceolate leaf", [(x, -.026, z, .011, .023),
                                        (x + dx*.703, h*.48, z + dz*.703, .053, .034),
                                        (x + dx, h*.7, z + dz, .009, .007)], tint, 4)
            if k == 0:
                continue
            cyl("Stalk", x, h*.48, z, .014, h, "moss", 5)
            if k == 1:
                loft("Bluebell", [(x, h*.74, z, .028, .032), (x, h, z, .061, .064),
                                  (x, h+.044, z, .034, .037)], "violet", 6)
            else:
                for j in range(5):
                    angle = a + tau*j/5
                    ball("Petal", x+.052*sin(angle), h, z+.052*cos(angle),
                         .048, .033, .049, ("flame", "ivory", "rose")[k-2], 5, 3)
                cyl("Pollen", x, h+.019, z, .039, .043, "shine", 6)
seal("fireweed")

layer("Beacon islets")
# Nearest high scenery is beyond even the 14 m orbit from the terrace edge.
for s in (-1, 1):
    x, z = s * 30.2, 39.5
    h = 2.1 if s < 0 else 1.13
    loft("Sea stack", [(x+1, -9, z, 1.51, 2.07), (x-1, h-3, z, 5.44, 3.09),
                        (x, h-.32, z, 6.36, 4.03)], "slate", 10)
    loft("Hanging meadow", [(x, h-.32, z, 6.36, 4.03), (x, h, z, 6.18, 3.84)], "fern", 10)
    for k in range(9):
        dx = -5.5 + k * 1.31
        y = h + rng.uniform(.14, 1.27)
        dz = math.sqrt(1 - (dx/6.4)**2) * -2.91
        loft("Basalt", [(x+dx, -6, z+dz, .71, .58), (x+dx, y-.48, z+dz, .98, .85),
                        (x+dx, y-.36, z+dz, .85, .73)], rng.choice(["peak", "dusk", "peacock"]), 6)
        if k in (3, 4):
            for i, key in enumerate(("blue", "water", "ice")):
                half = .72 - .163*i
                box("Snowmelt", x + dx, y*.5 - 3.16, z+dz-.93-.02*i, half, y+5.59, .06, key)
        if abs(dx) < 1.7:
            continue
        for t in range(2):
            px = x + dx + (t-.5)*.68
            pz = z + dz + t*.87
            py = max(h, y-.36)
            size = rng.uniform(1.27, 2.78)
            cyl("Trunk", px, py, pz, .085, 1.77, "bronze", 6)
            for q, key in enumerate(["pine", "moss", "fern"]):
                r = size*(.283 - q*.035)
                loft("Mountain fir", [(px, py+q*.223*size, pz, r, r),
                                      (px, py+(.6+.223*q)*size, pz, .011, .011)], key, 7)
    tall = 4.52 if s < 0 else 5.9
    loft("Waystation", [(x, h, z, 1.58, 1.58), (x, h+tall, z, 1.07, 1.07)], "ivory", 10)
    for i in range(10):
        a = tau*i/10
        dx, dz = cos(a), sin(a)
        beam("Flute", (x+dx*1.58, h, z+dz*1.58), (x+dx*1.07, h+tall, z+dz*1.07), .128, "copper")
        cyl("Window", x+dx*1.13, h+tall-.82, z+dz*1.13, .124, .97, "peacock", 6)
        cyl("Post", x+dx*.967, h+tall+.814, z+dz*.967, .073, 1.45, "navy", 6)
    for y, r, height, key in [(-.021, 1.52, .359, "peacock"), (.181, 1.54, .115, "gold"),
                              (.881, .909, 1.28, "shine"), (1.55, 1.314, .22, "copper")]:
        cyl("Lantern", x, h+tall+y, z, r, height, key, 10)
    for q in range(2):
        y = h+tall+1.63+q*.799
        loft("Slate cap", [(x, y, z, 1.54-q*.577, 1.54-q*.577),
                           (x, y+1.311, z, .081, .081)], "teal" if q else "peacock", 10)
    gem("Finial", x, h+tall+3.79, z, .196, .788, "gold")
seal("islets")

layer("Wind sloop")
# Gold and vermilion panels read against the ice. The narrowing stern and
# trailing pennons point upstream. Rudder, lateen wings and a suspended cabin.
for i, (u, v) in enumerate(zip([-4.4, -3.28, -2, 0, 1.6, 2.72, 3.8],
                              [-3.28, -2, 0, 1.6, 2.72, 3.8])):
    def breadth(x):
        return 1.28 * math.sqrt(max(.003, 1-((x+.3)/4.11)**2))
    r, R = breadth(u), breadth(v)
    n = 16
    for j in range(n):
        p, q = tau*j/n, tau*(j+1)/n
        def point(x, b, a):
            return co(x, b*cos(a), b*sin(a))
        # Each gore is wound outwards. The adjacent cells share the same rail.
        face = [point(u, r, p), point(u, r, q), point(v, R, q), point(v, R, p)]
        key = "scarlet" if i in (1, 4) else ("ivory" if j % 4 < 2 else "bone")
        c.make("Silk cell", face, [(0, 1, 2, 3)], key)
        if j % 4 == 0:
            beam("Seam", (u, r*cos(p), r*sin(p)), (v, R*cos(p), R*sin(p)), .087, "gold")
        beam("Hoop", (u, r*cos(p), r*sin(p)), (u, r*cos(q), r*sin(q)), .064, "copper")
for x in [-4.4, 3.8]:
    ball("Bow cap", x, 0, 0, .247, .242, .232, "gold", 8, 5)
panel("Gondola", [(-2.45, -1.63), (-1.16, -2.245), (.972, -2.245), (2.27, -1.63)],
      0, .858, "peacock", .064)
box("Gunwale", 0, -1.633, 0, 4.862, .132, 1.02, "gold", .035)
for sign in (-1, 1):
    for j in range(4):
        ball("Porthole", j*.592-.88, -1.929, sign*.442, .106, .106, .064, "light", 8, 4)
    for x in [-1.72, 0, 1.72]:
        beam("Stay", (x, -1.65, sign*.406), (x*1.46, 0, sign*(1.25-.2*abs(x))), .053, "navy")
    for j in range(3):
        x, y = -.45+j*.311, .064-j*.208
        panel("Wings", [(x-1, y), (x+1.82, y+.512), (x+.788, y-.086), (x-.11, y-.252)],
              sign*1.223, .097, ("gold", "peacock", "teal")[j])
    diamond("Signal", -.73, -.222, sign*1.351, .693, .85, .157, "peacock")
    diamond("Badge", -.73, -.222, sign*1.448, .407, .561, .084, "water")
for s in (-1, 1):
    panel("Tail vane", [(1.64, .545*s), (3.93, 1.687*s), (4.391, 1.572*s),
                        (3.536, .032*s)], 0, .152, "peacock")
    beam("Edge", (1.64, .545*s, 0), (3.93, 1.687*s, 0), .116, "gold")
    panel("Pennon", [(3.94, .052*s), (5.15, .244*s), (6.81, .169*s),
                      (5.186, .052*s), (4.17, -.019*s)], 0, .049, "red")
seal("sloop", display=[(10.8, 8.57, 37.5)])

# Keep the generated master editable. Linked limbs use the same pivot mesh.
for group, (pivot, positions) in poses.items():
    for obj in list(group.objects):
        base = Matrix.Translation(-c.Vector(co(*pivot))) @ obj.matrix_world
        for index, position in enumerate(positions):
            item = obj if not index else obj.copy()
            if index:
                group.objects.link(item)
            shift = Matrix.Translation(co(*position))
            # Preview the articulated limbs in a supported stance, feet on the floor.
            if group.name in {"Breeches", "Gaiters", "Boots"}:
                x = position[0]
                z = math.copysign(.064, x)
                axis = math.atan2(z, .65)
                bend = math.acos(math.hypot(.65, z)/.77)
                hip = Matrix.Translation(co(x, .80, 0)) @ Matrix.Rotation(-axis-bend, 4, "X")
                if group.name == "Breeches":
                    shift = hip
                elif group.name == "Gaiters":
                    shift = hip @ Matrix.Translation(co(0, -.385, 0)) @ Matrix.Rotation(2*bend, 4, "X")
                else:
                    shift = Matrix.Translation(co(x, .15, z))
            item.matrix_world = Matrix.Diagonal((-1, 1, 1, 1)) @ shift @ base
bpy.context.view_layer.update()
bpy.ops.outliner.orphans_purge(do_recursive=True)
bpy.context.scene.unit_settings.system = "METRIC"
bpy.ops.wm.save_as_mainfile(filepath=str(c.out / "airstream.blend"), compress=True, relative_remap=False)
