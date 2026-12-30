"""Author the SparkGameMMO "Fantasy MMO Hub" town-square kit with Blender 5.2.1 LTS; Spark Open License 1.0.

Art direction (owner-approved): a warm market town matching the existing MMO props. Carved oak, brass
fittings and teal guild banners; timber frames with pegged joints, brass corner caps and gently curved
roofs. Every MTL diffuse is one of four exact palette colours (oak #6B3A1E, brass #9E6A2A, guild teal
#1F5C55, cream plaster #D1B98A); shades differ only by roughness and metalness. Faceted flat shading,
2-4 cm chamfers on hard edges, no texture maps.

Props face Blender +Y, which the kit export (forward_axis='Z') writes as OBJ +Z, the direction the art
direction names. The pivot is the ground-contact centre (Blender z = 0). MMOEngineSystems places the
kit in the TownSquare area (see Art/Blender/SparkGameMMO/README.md).

Run (the Workbench preview needs an OpenGL context; on a display-less Linux host wrap Blender in xvfb-run):
  PYTHONHOME=/usr xvfb-run -a blender -b --factory-startup --python-exit-code 1 \
    --python tools/blender/author_mmo_kit.py -- --repo .
  python3 tools/blender/validate_kit.py Art/Blender/SparkGameMMO/provenance.json
"""
import json
import math
from pathlib import Path
import random
import sys

import bmesh
import bpy
from mathutils import Vector

sys.path.insert(0, str(Path(__file__).resolve().parent))
import spark_kit  # noqa: E402


def hex_rgb(value):
    """#RRGGBB as the 0-1 triple written verbatim to the MTL Kd line."""
    return tuple(round(int(value[i:i + 2], 16) / 255.0, 6) for i in (1, 3, 5))


OAK = hex_rgb("#6B3A1E")
BRASS = hex_rgb("#9E6A2A")
TEAL = hex_rgb("#1F5C55")
PLASTER = hex_rgb("#D1B98A")

PALETTE = {
    "oak": (OAK, 0.8, 0.0),               # carved, oiled timber frames
    "oak_polished": (OAK, 0.42, 0.0),     # hand-worn pegs, countertops and trims
    "brass": (BRASS, 0.34, 0.9),          # corner caps, collars, fittings
    "teal": (TEAL, 0.88, 0.0),            # guild cloth: banners, awnings, notice felt
    "teal_glass": (TEAL, 0.12, 0.25),     # glossy portal membrane and rune gems
    "plaster": (PLASTER, 0.9, 0.0),       # cream plaster, parchment notices
}

BEVEL = 0.03          # default chamfer on hard edges (art direction: 2-4 cm)
SMALL_BEVEL = 0.02    # slender members and caps
LOD_RATIO = 0.36      # LOD1 must stay at or under 40% of its source
LOD_LIMIT = 0.40
COLLISION_CAP = 200
HALF_PI = math.pi / 2
FACE_FRONT = (HALF_PI, 0, 0)  # turn a local-Z primitive (disc, ring, peg) to face Blender +Y


def ordered_sphere(kit, *args, **kwargs):
    """Sort the pole fans produced in arbitrary order by Blender's UV sphere weld."""
    obj = kit.sphere(*args, **kwargs)
    # Decimate breaks equal-cost ties by edge order. Rebuild with explicit
    # indices so both that order and the emitted normal stream are stable.
    mesh = obj.data
    vertices = [tuple(v.co) for v in mesh.vertices]
    edges = sorted(tuple(sorted(e.vertices)) for e in mesh.edges)
    faces = sorted(tuple(f.vertices) for f in mesh.polygons)
    mesh.clear_geometry()
    mesh.from_pydata(vertices, edges, faces)
    for polygon in mesh.polygons:
        polygon.use_smooth = len(polygon.vertices) == 4
    mesh.update()
    return obj


def flat(obj):
    """Faceted flat shading (the library smooths cylinder and ring sides)."""
    for polygon in obj.data.polygons:
        polygon.use_smooth = False
    return obj


def chamfer(obj, width=SMALL_BEVEL, min_angle=math.radians(50)):
    """Flat-shade and chamfer only the hard edges (face angle >= min_angle) of a built part.

    Cylinders and rings keep their facet edges sharp and get the 2-4 cm bevel on cap and lip edges,
    which is what the art direction asks for without multiplying every facet.
    """
    bm = bmesh.new()
    bm.from_mesh(obj.data)
    hard = [edge for edge in bm.edges if edge.is_manifold and edge.calc_face_angle(0.0) >= min_angle]
    bmesh.ops.bevel(bm, geom=hard, offset=width, segments=1, profile=0.5, affect="EDGES", clamp_overlap=True)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.to_mesh(obj.data)
    bm.free()
    return flat(obj)


def curved_roof(kit, name, width, depth, rise, thickness, base_z, mat, segments=6, y=0.0):
    """Gently curved roof shell: an arc across depth (Blender Y), extruded along the width (X)."""
    outer, inner = [], []
    for index in range(segments + 1):
        t = -1.0 + 2.0 * index / segments
        u = t * depth / 2
        z = base_z + rise * (1.0 - t * t)
        outer.append((u, z + thickness))
        inner.append((u, z))
    profile = outer + inner[::-1]
    # extrude() lays the profile in local XZ and extrudes along local Y; a +90 degree turn about Z maps
    # local X onto Blender Y (the arc runs front to back) and the extrusion onto the width.
    return chamfer(kit.extrude(name, profile, width, (0, y, 0), mat, rotation=(0, 0, HALF_PI)))


def peg(kit, name, x, y, z, radius=0.024, length=0.04):
    """Protruding round oak peg head of a pegged timber joint, facing +Y."""
    return flat(kit.cylinder(name, radius, length, (x, y + length / 2, z), "oak_polished", segments=8,
                             rotation=FACE_FRONT))


def quest_board(kit):
    """2.0 x 2.2 m guild quest board: pegged oak frame, teal notice felt, parchment notices, curved roof."""
    for side, x in (("L", -0.8), ("R", 0.8)):
        kit.box(f"Sole plate {side}", (0.34, 0.56, 0.08), (x, 0, 0.04), "oak", bevel=SMALL_BEVEL)
        kit.box(f"Post {side}", (0.14, 0.14, 1.94), (x, 0, 1.05), "oak", bevel=BEVEL)
        kit.box(f"Post foot cap {side}", (0.18, 0.18, 0.1), (x, 0, 0.13), "brass", bevel=SMALL_BEVEL)
        for rail, z in (("top", 1.78), ("bottom", 0.62)):
            peg(kit, f"Peg {rail} {side}", x, 0.07, z)
    kit.box("Rail top", (1.46, 0.1, 0.12), (0, 0, 1.78), "oak", bevel=BEVEL)
    kit.box("Rail bottom", (1.46, 0.1, 0.12), (0, 0, 0.62), "oak", bevel=BEVEL)
    kit.box("Notice felt", (1.46, 0.05, 1.04), (0, 0, 1.2), "teal", bevel=SMALL_BEVEL)
    for index, (x, z) in enumerate(((-0.69, 1.68), (0.69, 1.68), (0.69, 0.72), (-0.69, 0.72))):
        kit.box(f"Felt corner cap {index + 1}", (0.1, 0.03, 0.1), (x, 0.03, z), "brass", bevel=0.01)
    notices = (  # x, z, width, height, tilt about Y (radians)
        (-0.42, 1.36, 0.36, 0.44, 0.05), (0.02, 1.42, 0.32, 0.38, -0.04), (0.44, 1.3, 0.34, 0.5, 0.03),
        (-0.3, 0.9, 0.42, 0.3, -0.03), (0.26, 0.92, 0.3, 0.34, 0.06),
    )
    for index, (x, z, width, height, tilt) in enumerate(notices):
        kit.box(f"Notice {index + 1}", (width, 0.012, height), (x, 0.031, z), "plaster", rotation=(0, tilt, 0))
        flat(kit.cylinder(f"Notice pin {index + 1}", 0.018, 0.02, (x, 0.047, z + height / 2 - 0.05), "brass",
                          segments=6, rotation=FACE_FRONT))
    kit.box("Lintel", (1.9, 0.16, 0.14), (0, 0, 2.0), "oak", bevel=BEVEL)
    for side, x in (("L", -0.8), ("R", 0.8)):
        peg(kit, f"Peg lintel {side}", x, 0.08, 2.0)
    curved_roof(kit, "Roof shell", 2.0, 0.66, 0.08, 0.06, 2.06, "oak")
    kit.box("Roof ridge cap", (2.0, 0.08, 0.04), (0, 0, 2.18), "brass", bevel=0.01)
    kit.box("Roof valance", (1.86, 0.03, 0.12), (0, 0.3, 2.02), "teal", bevel=0.01)
    # The guild's star seal and rolled charts read at the square's opening camera distance.
    kit.torus("Guild seal border", 0.12, 0.018, (0, 0.084, 1.81), "brass",
              major_segments=14, minor_segments=4, rotation=FACE_FRONT)
    kit.extrude("Guild seal star", [(-0.07, 0), (-0.025, 0.025), (0, 0.085), (0.025, 0.025),
                                  (0.07, 0), (0.025, -0.025), (0, -0.085), (-0.025, -0.025)],
                0.025, (0, 0.09, 1.81), "plaster")
    for side in (-1, 1):
        kit.cylinder("Rolled guild chart", 0.035, 0.34, (side * 0.60, 0.12, 0.76), "plaster", segments=8)
        kit.box("Brass chart tie", (0.08, 0.07, 0.025), (side * 0.60, 0.12, 0.78), "brass")
        kit.extrude("Carved roof bracket", [(-0.10, 0), (0.10, 0), (0.10, 0.18)],
                    0.12, (side * 0.80, 0, 1.84), "oak_polished")
    kit.export_asset("quest_board", triangle_budget=1400, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def vendor_stall(kit):
    """3.0 x 2.6 m market stall: oak deck and pegged frame, plaster counter, curved teal-striped awning."""
    kit.box("Deck", (2.9, 1.9, 0.12), (0, 0, 0.06), "oak", bevel=BEVEL)
    kit.box("Counter body", (2.6, 0.56, 0.84), (0, 0.52, 0.54), "plaster", bevel=BEVEL)
    kit.box("Counter top", (2.8, 0.72, 0.08), (0, 0.52, 1.0), "oak_polished", bevel=BEVEL)
    for index, x in enumerate((-1.36, 1.36)):
        for row, y in enumerate((0.84, 0.2)):
            kit.box(f"Counter corner cap {index}{row}", (0.12, 0.12, 0.1), (x, y, 1.0), "brass", bevel=0.0)
    kit.box("Counter kick rail", (2.64, 0.06, 0.12), (0, 0.8, 0.2), "oak", bevel=0.0)
    for side, x in (("L", -0.44), ("R", 0.44)):
        kit.box(f"Counter panel stile {side}", (0.08, 0.04, 0.62), (x, 0.8, 0.58), "oak", bevel=0.0)

    for side, x in (("L", -1.36), ("R", 1.36)):
        for row, y in (("front", 0.86), ("back", -0.82)):
            kit.box(f"Post {side} {row}", (0.14, 0.14, 2.2), (x, y, 1.22), "oak", bevel=BEVEL)
            kit.box(f"Post foot cap {side} {row}", (0.18, 0.18, 0.1), (x, y, 0.17), "brass", bevel=0.0)
        kit.box(f"Side beam {side}", (0.14, 1.82, 0.16), (x, 0.02, 2.24), "oak", bevel=BEVEL)
    for row, y in (("front", 0.86), ("back", -0.82)):
        kit.box(f"Beam {row}", (2.94, 0.14, 0.16), (0, y, 2.24), "oak", bevel=BEVEL)
    for side, x in (("L", -1.36), ("R", 1.36)):
        peg(kit, f"Peg beam {side}", x, 0.93, 2.24)
        peg(kit, f"Peg counter {side}", x, 0.93, 0.96)

    curved_roof(kit, "Awning", 3.0, 2.0, 0.22, 0.05, 2.33, "teal", segments=8, y=0.02)
    kit.box("Awning ridge rod", (3.0, 0.06, 0.06), (0, 0.02, 2.57), "brass", bevel=0.0)
    for index in range(7):  # alternating guild-teal and cream valance tabs along the front edge
        x = -1.29 + index * 0.43
        mat = "teal" if index % 2 == 0 else "plaster"
        kit.box(f"Valance tab {index + 1}", (0.4, 0.03, 0.2), (x, 1.0, 2.26), mat, bevel=0.0)

    kit.box("Back shelf", (2.6, 0.34, 0.06), (0, -0.66, 1.3), "oak_polished", bevel=0.0)
    kit.box("Crate left", (0.44, 0.4, 0.4), (-1.0, 0.44, 1.24), "oak", bevel=BEVEL)
    kit.box("Crate left band", (0.46, 0.42, 0.05), (-1.0, 0.44, 1.24), "brass", bevel=0.0)
    flat(kit.cylinder("Cloth bolt", 0.1, 0.6, (0.1, 0.4, 1.14), "teal", segments=8, rotation=(0, HALF_PI, 0)))
    flat(kit.cylinder("Cloth bolt 2", 0.1, 0.6, (0.1, 0.62, 1.14), "plaster", segments=8,
                      rotation=(0, HALF_PI, 0)))
    for index, x in enumerate((0.72, 1.0)):
        chamfer(kit.cylinder(f"Brass urn {index + 1}", 0.13, 0.3, (x, 0.5, 1.19), "brass", segments=10,
                             radius_top=0.08), width=0.015)
    for index, x in enumerate((-0.9, -0.3, 0.3, 0.9)):
        chamfer(kit.cylinder(f"Shelf jar {index + 1}", 0.08, 0.2, (x, -0.66, 1.43), "brass", segments=8))
    kit.box("Guild sign", (0.9, 0.05, 0.26), (0, 0.95, 1.98), "oak_polished", bevel=0.0)
    chamfer(kit.cylinder("Guild sign emblem", 0.1, 0.03, (0, 0.985, 1.98), "teal", segments=12,
                         rotation=FACE_FRONT), width=0.01)
    chamfer(kit.cylinder("Lantern", 0.09, 0.22, (1.2, 0.95, 1.94), "brass", segments=8, radius_top=0.06),
            width=0.015)
    rng = random.Random(1002)
    for side in (-1, 1):
        for row, y in enumerate((-0.58, 0.60)):
            kit.extrude(f"Carved canopy brace {side} {row}", [(0, 0), (0.28, 0.25), (0.28, 0.34), (0, 0.12)],
                        0.09, (side * 1.06, y, 1.78), "oak_polished", rotation=(0, 0, 0 if side < 0 else math.pi))
    for index, x in enumerate((-0.88, -0.30, 0.30, 0.88)):
        kit.lathe(f"Turned pantry jar {index}", [(0.065, 0), (0.09, 0.045), (0.10, 0.12),
                                               (0.055, 0.19), (0.045, 0.22)],
                  (x, -0.64, 1.34), "plaster" if index % 2 else "teal", segments=10)
        kit.cylinder(f"Jar stopper {index}", 0.05, 0.03, (x, -0.64, 1.575), "oak", segments=8)
    for index in range(5):
        ordered_sphere(kit, f"Market harvest {index}", 0.065, (-0.80 + index * 0.10, 0.72, 1.10 + rng.uniform(0, 0.025)),
                   "plaster", segments=8, ring_count=4)
    for side in (-1, 1):
        kit.torus("Sign hanging link", 0.045, 0.012, (side * 0.32, 0.96, 2.16), "brass",
                  major_segments=8, minor_segments=4, rotation=FACE_FRONT)
    kit.export_asset("vendor_stall", triangle_budget=2600, lod_ratio=LOD_RATIO, collision="box",
                     collision_cap=COLLISION_CAP)


def portal_ring(kit):
    """3.2 m diameter guild portal: brass ring with oak lining, glossy teal membrane, plaster dais."""
    ring_z = 1.84  # ring centre; the 1.6 m outer radius beds 4 cm into the upper step
    kit.box("Dais lower step", (3.2, 1.8, 0.16), (0, 0, 0.08), "plaster", bevel=BEVEL)
    kit.box("Dais upper step", (2.6, 1.3, 0.12), (0, 0, 0.22), "oak", bevel=BEVEL)
    for index, (x, y) in enumerate(((-1.51, 0.81), (1.51, 0.81), (1.51, -0.81), (-1.51, -0.81))):
        kit.box(f"Dais corner cap {index + 1}", (0.18, 0.18, 0.18), (x, y, 0.09), "brass", bevel=SMALL_BEVEL)

    chamfer(kit.ring("Portal ring", 1.6, 1.32, 0.3, (0, 0, ring_z), "brass", segments=32, rotation=FACE_FRONT),
            width=BEVEL)
    chamfer(kit.ring("Portal lining", 1.33, 1.2, 0.22, (0, 0, ring_z), "oak", segments=24, rotation=FACE_FRONT))
    flat(kit.cylinder("Portal membrane", 1.21, 0.04, (0, 0, ring_z), "teal_glass", segments=24,
                      rotation=FACE_FRONT))
    for index in range(8):  # rune gems set into the front face of the ring
        angle = 2 * math.pi * (index + 0.5) / 8
        kit.box(f"Rune gem {index + 1}", (0.12, 0.05, 0.16),
                (1.46 * math.cos(angle), 0.16, ring_z + 1.46 * math.sin(angle)), "teal_glass", bevel=SMALL_BEVEL,
                rotation=(0, -angle + HALF_PI, 0))
    kit.box("Keystone", (0.36, 0.4, 0.3), (0, 0, ring_z + 1.58), "oak", bevel=BEVEL)
    kit.box("Keystone cap", (0.4, 0.44, 0.06), (0, 0, ring_z + 1.76), "brass", bevel=SMALL_BEVEL)

    for side, sign in (("L", -1), ("R", 1)):
        cradle = [(0.72, 0.28), (1.52, 0.28), (1.34, 0.9), (0.96, 0.9)]
        kit.extrude(f"Cradle {side}", [(sign * x, z) for x, z in cradle], 0.42, (0, 0, 0), "oak", bevel=BEVEL)
        kit.box(f"Cradle cap {side}", (0.44, 0.46, 0.06), (sign * 1.15, 0, 0.93), "brass", bevel=SMALL_BEVEL)
        peg(kit, f"Peg cradle {side}", sign * 1.15, 0.21, 0.6, radius=0.03)
    kit.torus("Portal inner bead molding", 1.24, 0.025, (0, 0.15, ring_z), "brass",
              major_segments=16, minor_segments=4, rotation=FACE_FRONT)
    for index in range(12):
        angle = math.tau * index / 12
        radius = 1.45
        kit.box(f"Engraved radial division {index}", (0.025, 0.035, 0.14),
                (radius * math.cos(angle), 0.174, ring_z + radius * math.sin(angle)), "plaster",
                rotation=(0, -angle + HALF_PI, 0))
    # Successive inset broken arcs suggest a suspended astrolabe without obscuring the opening.
    for index in range(3):
        kit.arch(f"Portal orbit arc {index}", 0.65 + index * 0.16, 0.68 + index * 0.16, 0.025,
                 (0, 0.04, ring_z), "teal", segments=8, rotation=(0, index * math.pi / 3, 0))
    kit.export_asset("portal_ring", triangle_budget=2400, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def guild_waystone(kit):
    """A brass celestial wayfinder on a carved four-sided Shardhaven milestone."""
    kit.box("Waystone lowest step", (1.5, 1.5, 0.12), (0, 0, 0.06), "plaster", bevel=BEVEL)
    kit.box("Waystone upper step", (1.18, 1.18, 0.14), (0, 0, 0.19), "oak", bevel=BEVEL)
    kit.lathe("Turned compass pedestal", [(0.43, 0.26), (0.43, 0.34), (0.31, 0.43), (0.24, 1.34),
                                          (0.37, 1.43), (0.37, 1.52)], (0, 0, 0), "plaster", segments=8)
    for side in (-1, 1):
        kit.extrude("Inlaid guild chevron", [(-0.13, 0.10), (0, 0), (0.13, 0.10), (0.13, 0.17),
                                           (0, 0.07), (-0.13, 0.17)],
                    0.03, (0, side * 0.30, 0.74), "teal")
    ordered_sphere(kit, "Wayfinder celestial core", 0.26, (0, 0, 1.96), "teal_glass", segments=16, ring_count=8)
    for index, rotation in enumerate(((HALF_PI, 0, 0), (HALF_PI, 0, math.pi / 3), (0, math.pi / 4, 0))):
        kit.torus(f"Wayfinder orbital arm {index}", 0.43, 0.032, (0, 0, 1.96), "brass",
                  major_segments=24, minor_segments=4, rotation=rotation)
    kit.cylinder("Wayfinder support pin", 0.065, 0.30, (0, 0, 1.66), "brass", segments=10)
    kit.export_asset("guild_waystone", triangle_budget=2400, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def plaza_lamp(kit):
    """A turned oak lamp with four brass ribs and a cream lantern chamber."""
    kit.lathe("Lamp turned pedestal", [(0.25, 0), (0.25, 0.12), (0.17, 0.20), (0.10, 0.35),
                                       (0.075, 2.20), (0.14, 2.29), (0.14, 2.36)],
              (0, 0, 0), "oak", segments=12)
    kit.lathe("Lantern crown", [(0.26, 2.83), (0.28, 2.87), (0.07, 3.05)], (0, 0, 0), "brass", segments=8)
    kit.box("Lantern luminous panes", (0.33, 0.33, 0.43), (0, 0, 2.61), "plaster", bevel=SMALL_BEVEL)
    for x in (-0.19, 0.19):
        for y in (-0.19, 0.19):
            kit.box("Lantern corner rib", (0.035, 0.035, 0.50), (x, y, 2.60), "brass")
    kit.cylinder("Lantern floor", 0.27, 0.07, (0, 0, 2.34), "brass", segments=8)
    ordered_sphere(kit, "Lamp finial", 0.07, (0, 0, 3.10), "teal_glass", segments=8, ring_count=4)
    kit.export_asset("plaza_lamp", triangle_budget=1400, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def mmo_grand_aether_portal(kit):
    """Monumental ringed gateway with rune voussoirs and paired conduit spires."""
    for i, (width, depth) in enumerate(((12.1, 4.2), (11.4, 3.8), (10.7, 3.4))):
        kit.box(f"Portal processional step {i}", (width, depth, 0.25), (0, 0, 0.125 + i * 0.25),
                "plaster", bevel=BEVEL)
        kit.box(f"Step brass nosing {i}", (width, 0.1, 0.07), (0, depth / 2 + 0.01, 0.21 + i * 0.25),
                "brass", bevel=0.015)
    kit.box("Ring saddle", (3.55, 1.38, 0.32), (0, 0, 0.9), "brass", bevel=BEVEL)
    flat(kit.ring("Aether gateway ring", 4.15, 3.35, 0.85, (0, 0, 4.95), "plaster", segments=32,
                  rotation=FACE_FRONT))
    for y in (-0.46, 0.46):
        flat(kit.torus("Gateway inner fillet", 3.42, 0.11, (0, y, 4.95), "brass", major_segments=32,
                       minor_segments=4, rotation=FACE_FRONT))
        flat(kit.torus("Gateway outer fillet", 4.1, 0.1, (0, y, 4.95), "brass", major_segments=32,
                       minor_segments=4, rotation=FACE_FRONT))
    for i in range(12):
        a = math.tau * i / 12
        x, z = 3.76 * math.cos(a), 4.95 + 3.76 * math.sin(a)
        kit.box(f"Rune keystone {i}", (0.48, 1.08, 0.7), (x, 0, z), "brass", bevel=BEVEL,
                rotation=(0, math.pi / 2 - a, 0))
        kit.box(f"Aether rune {i}", (0.12, 0.08, 0.4), (x, 0.56, z), "teal_glass", bevel=SMALL_BEVEL,
                rotation=(0, math.pi / 2 - a, 0))
        if i % 3 == 0:
            kit.box("Cardinal crossbar", (0.34, 0.09, 0.08), (x, 0.56, z), "teal_glass",
                    bevel=0.012, rotation=(0, math.pi / 2 - a, 0))
    # The open center keeps the landmark readable as a gateway from the approach.
    for x in (-5.05, 5.05):
        flat(kit.cylinder("Conduit plinth", 0.73, 0.35, (x, 0, 0.925), "brass", segments=8))
        flat(kit.cylinder("Conduit shaft", 0.45, 6.8, (x, 0, 4.5), "plaster", segments=8,
                          radius_top=0.26))
        for z in (1.3, 3.4, 5.8, 7.75):
            flat(kit.ring("Conduit collar", 0.54, 0.27, 0.18, (x, 0, z), "brass", segments=8))
        flat(kit.cylinder("Aether crystal", 0.47, 1.4, (x, 0, 8.55), "teal_glass", segments=6,
                          radius_top=0.025))
        for y in (-0.5, 0.5):
            kit.extrude("Conduit buttress", [(-0.58, 0), (0.58, 0), (0.26, 2.2), (-0.26, 2.2)],
                        0.3, (x, y, 1.0), "oak", bevel=SMALL_BEVEL)
    flat(kit.cylinder("Crown aether gem", 0.43, 1.2, (0, 0, 9.45), "teal_glass", segments=6,
                      radius_top=0.025))
    kit.export_asset("mmo_grand_aether_portal", triangle_budget=6500, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def mmo_guild_herald_pavilion(kit):
    """Vaulted guild canopy, four heraldic standards and a command lectern."""
    kit.box("Herald plaza base", (8.2, 6.5, 0.22), (0, 0, 0.11), "plaster", bevel=BEVEL)
    kit.box("Herald raised stage", (7.5, 5.8, 0.24), (0, 0, 0.34), "oak", bevel=BEVEL)
    for x in (-3.1, 3.1):
        for y in (-2.25, 2.25):
            kit.box("Pavilion column base", (0.78, 0.78, 0.24), (x, y, 0.58), "brass", bevel=BEVEL)
            kit.box("Pavilion column", (0.39, 0.39, 3.8), (x, y, 2.6), "oak", bevel=BEVEL)
            kit.box("Pavilion capital", (0.7, 0.7, 0.25), (x, y, 4.52), "brass", bevel=BEVEL)
            for side in (-1, 1):
                kit.box("Vault knee brace", (0.18, 0.19, 1.0), (x - side * 0.3, y, 4.1), "oak_polished",
                        bevel=SMALL_BEVEL, rotation=(0, side * 0.7, 0))
    # Shallow supporting arches meet the beam below the barrel vault at both eaves.
    arc = [(3.1 * math.cos(i * math.pi / 16), 1.44 * math.sin(i * math.pi / 16)) for i in range(17)]
    for y in (-2.25, 2.25):
        kit.extrude("Herald vaulted lintel", arc + [(x * 0.927, z * 0.85) for x, z in reversed(arc)],
                    0.32, (0, y, 3.05), "oak_polished")
        kit.box("Canopy brass beam", (7.3, 0.23, 0.22), (0, y, 4.6), "brass", bevel=SMALL_BEVEL)
        for x in (-2.3, -1.55, 1.55, 2.3):
            h = 1.55 - 1.44 * math.sqrt(1 - (x / 3.1) ** 2)
            kit.box("Vault strut", (0.15, 0.14, h), (x, y, 4.58 - h / 2), "oak", bevel=SMALL_BEVEL)
    kit.extrude("Herald shield", [(-0.5, 0.4), (0.5, 0.4), (0.44, -0.26), (0, -0.69), (-0.44, -0.26)],
                0.14, (0, 2.46, 4.35), "teal", bevel=SMALL_BEVEL)
    flat(kit.ring("Herald seal", 0.304, 0.236, 0.08, (0, 2.55, 4.31), "brass", 12, rotation=FACE_FRONT))
    kit.box("Herald diamond", (0.21, 0.08, 0.21), (0, 2.55, 4.31), "plaster", rotation=(0, math.pi / 4, 0))
    curved_roof(kit, "Guild vaulted canopy", 7.7, 5.5, 1.55, 0.16, 4.65, "teal", segments=10)
    for x in (-3.85, 3.85):
        # Profile lies along Y, matching the canopy's arc.
        kit.extrude("Gilded canopy end", [(-2.75, 0), (-1.8, 0.92), (0, 1.55), (1.8, 0.92),
                                         (2.75, 0), (2.6, 0), (1.7, 0.76), (0, 1.38),
                                         (-1.7, 0.76), (-2.6, 0)],
                    0.12, (x, 0, 4.65), "brass", rotation=(0, 0, HALF_PI))
    for x in (-3.45, 3.45):
        for y in (-2.7, 2.7):
            flat(kit.cylinder("Banner standard", 0.055, 4.45, (x, y, 2.65), "brass", segments=8))
            kit.box("Banner rod", (1.09, 0.15, 0.1), (x, y + 0.05, 4.26), "brass", bevel=SMALL_BEVEL)
            flat(kit.cylinder("Standard finial", 0.17, 0.42, (x, y, 5.0), "brass", segments=4,
                              radius_top=0.015))
            kit.extrude("Guild swallowtail banner", [(-0.45, 0), (0, 0.25), (0.45, 0),
                                                    (0.45, 1.55), (-0.45, 1.55)],
                        0.045, (x, y + 0.09, 2.7), "teal")
            kit.box("Banner crest", (0.24, 0.055, 0.24), (x, y + 0.15, 3.78), "brass", bevel=SMALL_BEVEL,
                    rotation=(0, math.pi / 4, 0))
    kit.box("Command lectern foot", (1.7, 1.35, 0.18), (0, 0.9, 0.55), "brass", bevel=BEVEL)
    kit.box("Command lectern pedestal", (1.1, 0.8, 1.15), (0, 0.9, 1.2), "oak", bevel=BEVEL)
    kit.box("Lectern sloping top", (1.8, 1.3, 0.16), (0, 0.9, 1.84), "oak_polished", bevel=BEVEL,
            rotation=(math.radians(15), 0, 0))
    kit.box("Guild command chart", (1.25, 0.9, 0.04), (0, 0.92, 1.96), "plaster",
            rotation=(math.radians(15), 0, 0))
    kit.export_asset("mmo_guild_herald_pavilion", triangle_budget=6500, lod_ratio=LOD_RATIO,
                     collision="box", collision_cap=COLLISION_CAP)


def mmo_skyship_mooring_pylon(kit):
    """Buttressed harbor spire with a mooring boom, ring and boarding gangway."""
    for i, width in enumerate((4.8, 4.2, 3.6)):
        kit.box("Mooring foundation step", (width, width, 0.22), (0, 0, 0.11 + i * 0.22),
                "plaster", bevel=BEVEL)
    flat(kit.cylinder("Mooring octagonal shaft", 1.25, 7.9, (0, 0, 4.61), "plaster", segments=8,
                      radius_top=0.6))
    for a in (0, HALF_PI, math.pi, 3 * HALF_PI):
        kit.extrude("Radial mooring buttress", [(0.6, 0), (2.15, 0), (1.5, 0.8), (0.7, 5.2)],
                    0.4, (0, 0, 0.66), "oak", bevel=BEVEL, rotation=(0, 0, a))
    for z, radius in ((1.25, 1.37), (3.4, 1.2), (6.2, 1.02)):
        flat(kit.ring("Spire brass binding", radius, radius - 0.32, 0.2, (0, 0, z), "brass", segments=12))
    flat(kit.cylinder("Flared deck capital", 0.7, 0.83, (0, 0, 8.31), "brass", 8, radius_top=1.46))
    flat(kit.cylinder("Mooring lookout deck", 1.65, 0.3, (0, 0, 8.8), "oak_polished", segments=8))
    for i in range(8):
        a = math.tau * i / 8
        flat(kit.cylinder("Lookout baluster", 0.055, 0.75, (1.52 * math.cos(a), 1.52 * math.sin(a), 9.3),
                          "brass", segments=6))
    flat(kit.ring("Lookout rail", 1.64, 1.5, 0.11, (0, 0, 9.7), "brass", segments=16))
    flat(kit.cylinder("Mooring crown", 0.8, 2.5, (0, 0, 10.25), "teal", segments=8, radius_top=0.08))
    kit.box("Mooring brass boom", (4.4, 0.28, 0.3), (1.95, 0, 9.15), "brass", bevel=BEVEL)
    kit.box("Boom truss", (3.4, 0.22, 0.24), (1.6, 0, 8.25), "oak", bevel=SMALL_BEVEL,
            rotation=(0, -0.52, 0))
    flat(kit.torus("Skyship mooring ring", 0.68, 0.13, (4.15, 0, 8.5), "brass", major_segments=20,
                   minor_segments=6, rotation=FACE_FRONT))
    # A flat deck projects from the first landing, with side rails and pegged treads.
    kit.box("Boarding gangway deck", (1.7, 4.5, 0.22), (0, 3.05, 1.12), "oak", bevel=SMALL_BEVEL)
    for i in range(10):
        kit.box("Gangway tread", (1.72, 0.31, 0.08), (0, 1.13 + i * 0.42, 1.26), "oak_polished",
                bevel=0.012)
    for x in (-0.85, 0.85):
        kit.box("Gangway handrail", (0.12, 4.5, 0.14), (x, 3.05, 2.18), "brass", bevel=SMALL_BEVEL)
        for y in (1.05, 3.05, 5.05):
            kit.box("Gangway rail post", (0.13, 0.13, 1.0), (x, y, 1.65), "oak", bevel=SMALL_BEVEL)
    kit.export_asset("mmo_skyship_mooring_pylon", triangle_budget=6500, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def mmo_tidewatch_lighthouse(kit):
    """Octagonal harbour beacon. Its convex proxy encloses the tower and gallery together."""
    for radius, z, depth, mat in ((3.2, 0.14, 0.28, "plaster"), (2.94, 0.39, 0.22, "oak"),
                                   (2.7, 0.59, 0.18, "brass")):
        chamfer(kit.cylinder("Tidewatch stepped quay", radius, depth, (0, 0, z), mat, 8,
                             rotation=(0, 0, math.pi / 8)))
    flat(kit.cylinder("Tidewatch plaster shaft", 2.02, 6.82, (0, 0, 4.09), "plaster", 8,
                      radius_top=1.48, rotation=(0, 0, math.pi / 8)))
    for z, radius in ((0.89, 2.045), (3.1, 1.87), (5.4, 1.69), (7.4, 1.54)):
        flat(kit.ring("Tidewatch brass belt", radius, radius - 0.13, 0.15, (0, 0, z), "brass", 8,
                      rotation=(0, 0, math.pi / 8)))
    # Radial knees continue the tower's silhouette out to the quay.
    for i in range(8):
        if i == 2:  # Leave the +Y entry clear of its otherwise radial foundation knee.
            continue
        angle = i * math.pi / 4
        kit.extrude("Quay radial timber knee", [(1.62, 0), (2.63, 0), (2.63, 0.24), (1.62, 2.12)],
                    0.26, (0, 0, 0.68), "oak", SMALL_BEVEL, rotation=(0, 0, angle))
    kit.extrude("Tidewatch entry surround", [(-0.64, 0), (0.64, 0), (0.64, 1.58),
                                           (0.4, 1.92), (-0.4, 1.92), (-0.64, 1.58)],
                0.26, (0, 1.91, 0.68), "brass", SMALL_BEVEL)
    kit.extrude("Tidewatch oak door", [(-0.48, 0), (0.48, 0), (0.48, 1.46),
                                     (0.3, 1.71), (-0.3, 1.71), (-0.48, 1.46)],
                0.07, (0, 2.065, 0.7), "oak", SMALL_BEVEL)
    for x in (-0.24, 0, 0.24):
        kit.box("Door plank seam", (0.024, 0.025, 1.4), (x, 2.11, 1.42), "brass")
    flat(kit.ring("Door knocker", 0.09, 0.054, 0.035, (0.29, 2.135, 1.48), "brass", 10,
                  rotation=FACE_FRONT))
    # Dark oak reveals and narrow teal panes follow the tapered facade's slope.
    slope = math.atan((2.02 - 1.48) * math.cos(math.pi / 8) / 6.82)
    for z in (3.75, 5.75):
        radius = (2.02 - (z - 0.68) * 0.54 / 6.82) * math.cos(math.pi / 8)
        for i in range(4):
            angle = i * HALF_PI
            for name, width, depth, height, offset, mat in (
                    ("Window oak reveal", 0.54, 0.08, 1.02, 0.025, "oak"),
                    ("Window teal pane", 0.34, 0.055, 0.8, 0.08, "teal_glass")):
                kit.box(name, (width, depth, height),
                        (-(radius + offset) * math.sin(angle), (radius + offset) * math.cos(angle), z),
                        mat, bevel=SMALL_BEVEL, rotation=(slope, 0, angle))
    chamfer(kit.cylinder("Tidewatch gallery corbel", 1.53, 0.46, (0, 0, 7.51), "oak", 8,
                         radius_top=2.58, rotation=(0, 0, math.pi / 8)))
    chamfer(kit.cylinder("Tidewatch gallery deck", 2.65, 0.18, (0, 0, 7.83), "brass", 16))
    for z in (8.12, 8.79):
        flat(kit.ring("Gallery brass railing", 2.49, 2.39, 0.085, (0, 0, z), "brass", 16))
    for i in range(16):
        angle = i * math.pi / 8
        kit.box("Gallery oak baluster", (0.08, 0.08, 0.95),
                (2.44 * math.cos(angle), 2.44 * math.sin(angle), 8.36), "oak",
                rotation=(0, 0, angle))
    flat(kit.cylinder("Lantern lower drum", 1.34, 0.22, (0, 0, 8.03), "oak", 8,
                      rotation=(0, 0, math.pi / 8)))
    # An opaque faceted lens reads in OBJ/Workbench, surrounded by separate brass mullions.
    flat(kit.cylinder("Tidewatch teal lantern", 1.15, 1.72, (0, 0, 9.0), "teal_glass", 8,
                      rotation=(0, 0, math.pi / 8)))
    for i in range(8):
        angle = math.pi / 8 + i * math.pi / 4
        kit.box("Lantern brass mullion", (0.11, 0.11, 1.86),
                (1.15 * math.cos(angle), 1.15 * math.sin(angle), 9.01), "brass",
                rotation=(0, 0, angle))
    for z in (8.15, 9.87):
        flat(kit.ring("Lantern brass rim", 1.36, 1.07, 0.12, (0, 0, z), "brass", 8,
                      rotation=(0, 0, math.pi / 8)))
    flat(kit.cylinder("Tidewatch teal hood", 1.83, 0.94, (0, 0, 10.4), "teal", 8,
                      radius_top=0.43, rotation=(0, 0, math.pi / 8)))
    flat(kit.ring("Beacon roof drip edge", 1.86, 1.68, 0.1, (0, 0, 9.97), "brass", 8,
                  rotation=(0, 0, math.pi / 8)))
    flat(kit.cylinder("Beacon finial socket", 0.43, 0.22, (0, 0, 10.98), "brass", 8))
    flat(kit.cylinder("Beacon finial", 0.26, 0.71, (0, 0, 11.445), "brass", 8, radius_top=0.018))
    # Cream cardinal lozenges break up the teal crown without adding another palette colour.
    for i in range(4):
        angle = i * HALF_PI
        kit.box("Lantern compass lozenge", (0.25, 0.08, 0.25),
                (-1.115 * math.sin(angle), 1.115 * math.cos(angle), 9.02), "plaster",
                rotation=(0, math.pi / 4, angle))
    kit.export_asset("mmo_tidewatch_lighthouse", triangle_budget=3600, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def check_lod_limits(kit):
    for record in kit.records:
        lod = record["variants"]["lod1"]["triangle_count"]
        if lod > LOD_LIMIT * record["triangle_count"]:
            raise RuntimeError(f"{record['name']}: LOD1 {lod} exceeds {LOD_LIMIT:.0%} of {record['triangle_count']}")


def srgb_to_linear(channel):
    return channel / 12.92 if channel <= 0.04045 else ((channel + 0.055) / 1.055) ** 2.4


def render_preview(kit, path):
    """Arrange a small diorama after saving the independent editable collections."""
    from mathutils import Matrix

    # Workbench looks toward -Y. Positive X appears on the left of frame.
    layout = {
        "quest_board": (4.36, -0.65, 0, 22), "vendor_stall": (1.44, -1.1, 0, 8),
        "portal_ring": (-2.7, -1.35, 0, -18), "guild_waystone": (2.85, 1.7, 0, 10),
        "plaza_lamp": (-4.56, 1.52, 0, -21),
        "mmo_grand_aether_portal": (0, -11, 0, 0),
        "mmo_guild_herald_pavilion": (10, -6, 0, -10),
        "mmo_skyship_mooring_pylon": (-11, -8, 0, 12),
        "mmo_tidewatch_lighthouse": (17.8, -8, 0, 20),
    }
    for name, (x, y, z, yaw) in layout.items():
        pose = Matrix.Translation((x, y, z)) @ Matrix.Rotation(math.radians(yaw), 4, "Z")
        for obj in bpy.data.collections[name].objects:
            obj.matrix_world = pose @ obj.matrix_world
    # Show the MTL colours as authored sRGB in the viewport shading.
    for mat in bpy.data.materials:
        mat.diffuse_color = (*(srgb_to_linear(c) for c in mat.diffuse_color[:3]), 1.0)

    ground_mesh = bpy.data.meshes.new("Preview ground")
    ground_mesh.from_pydata([(-40, -30, 0), (40, -30, 0), (40, 30, 0), (-40, 30, 0)], [], [(0, 1, 2, 3)])
    ground = bpy.data.objects.new("Preview ground", ground_mesh)
    ground_mat = bpy.data.materials.new("Preview_ground")
    ground_mat.diffuse_color = (0.34, 0.37, 0.42, 1.0)
    ground_mesh.materials.append(ground_mat)
    bpy.context.scene.collection.objects.link(ground)

    camera_data = bpy.data.cameras.new("Preview camera")
    camera_data.lens = 36
    camera = bpy.data.objects.new("Preview camera", camera_data)
    bpy.context.scene.collection.objects.link(camera)
    camera.location = (3, 32, 14.5)
    camera.rotation_euler = ((Vector((3, -5, 3.5)) - camera.location).to_track_quat("-Z", "Y").to_euler())

    scene = bpy.context.scene
    scene.camera = camera
    scene.render.engine = "BLENDER_WORKBENCH"
    scene.render.resolution_x, scene.render.resolution_y = 1600, 900
    scene.render.resolution_percentage = 100
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_mode = "RGB"
    scene.render.image_settings.compression = 100
    scene.render.use_stamp = False
    scene.render.dither_intensity = 0.0  # dither noise would triple the PNG size
    scene.display.render_aa = "8"
    scene.display_settings.display_device = "sRGB"
    scene.view_settings.view_transform = "Standard"
    scene.view_settings.exposure = 1.28
    shading = scene.display.shading
    shading.light = "STUDIO"
    shading.studiolight_rotate_z = 0.0
    shading.color_type = "MATERIAL"
    shading.show_shadows = True
    shading.shadow_intensity = 0.35
    shading.show_cavity = False  # screen-space cavity adds per-pixel noise and doubles the PNG size
    shading.background_type = "VIEWPORT"
    shading.background_color = (0.26, 0.32, 0.38)
    scene.display.light_direction = (0.45, 0.35, 0.82)
    scene.render.filepath = str(path)
    bpy.ops.render.render(write_still=True)
    if not path.is_file():
        raise RuntimeError(f"Workbench preview was not written to {path}")


def main():
    args = spark_kit.parse_args()
    kit = spark_kit.Kit(args.repo, "SparkGameMMO", __file__, PALETTE, short="MMO")
    kit.blend_path = kit.art_dir / "mmo_kit.blend"
    provenance_path = kit.art_dir / "provenance.json"
    previous = json.loads(provenance_path.read_text(encoding="utf-8")) if provenance_path.is_file() else {}
    for build in (quest_board, vendor_stall, portal_ring, guild_waystone, plaza_lamp,
                  mmo_grand_aether_portal, mmo_guild_herald_pavilion, mmo_skyship_mooring_pylon,
                  mmo_tidewatch_lighthouse):
        build(kit)
    check_lod_limits(kit)
    bpy.context.preferences.filepaths.file_preview_type = "NONE"
    kit.save_blend()
    manifest = kit.write_provenance()
    # Windows resolve() can select Tools/ from this checkout's mixed-case tools tree.
    # Preserve the actual Git paths for case-sensitive validation on Linux.
    if sys.platform == "win32":
        manifest.write_bytes(manifest.read_bytes().replace(b'"Tools/blender/', b'"tools/blender/'))
    current = json.loads(manifest.read_text(encoding="utf-8"))
    # Workbench output under a software GL context differs by a few pixels from run to run, so an unchanged
    # kit (same scene digest and same authoring script) keeps its preview and a rerun stays byte-identical.
    preview = kit.art_dir / "preview.png"
    unchanged = all(previous.get(key, {}).get(field) == current[key][field]
                    for key, field in (("blend", "scene_sha256"), ("author_script", "sha256")))
    if not (unchanged and preview.is_file()):
        render_preview(kit, preview)


main()
