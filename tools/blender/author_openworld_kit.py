"""Author the SparkGameOpenWorld "Open World Landmarks" kit with Blender 5.2.1 LTS; Spark Open License 1.0.

Art direction (owner-approved): a weathered frontier of moss-stained stone and pine timber you can navigate
by from a distance. Irregular stacked stone, broken silhouettes, tall vertical landmarks. Every MTL diffuse
is one of four exact palette colours (weathered stone #7D7A70, moss #4E6B3A, pine #2F4A2A, sunset clay
#B8643C); shades differ only by roughness and metalness. Faceted flat shading, 2-4 cm chamfers on hard
edges, no texture maps.

Props face Blender +Y, which the kit export (forward_axis='Z') writes as OBJ +Z. The pivot is the
ground-contact centre (Blender z = 0). OWWorldSetup streams the kit with every region's manifest (see
Art/Blender/SparkGameOpenWorld/README.md).

Run (the Workbench preview needs an OpenGL context; on a display-less Linux host wrap Blender in xvfb-run):
  PYTHONHOME=/usr xvfb-run -a blender -b --factory-startup --python-exit-code 1 \
    --python tools/blender/author_openworld_kit.py -- --repo .
  python3 tools/blender/validate_kit.py Art/Blender/SparkGameOpenWorld/provenance.json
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


STONE = hex_rgb("#7D7A70")
MOSS = hex_rgb("#4E6B3A")
PINE = hex_rgb("#2F4A2A")
CLAY = hex_rgb("#B8643C")

PALETTE = {
    "stone": (STONE, 0.94, 0.0),          # rough, weathered field stone
    "stone_dressed": (STONE, 0.72, 0.0),  # worn quoins, lintels, imposts and coping
    "moss": (MOSS, 0.98, 0.0),            # moss mats on ledges and footings
    "pine": (PINE, 0.82, 0.0),            # tarred pine timber
    "clay": (CLAY, 0.86, 0.0),            # sunset-clay roof, caps and wayfinding keystone
}

BEVEL = 0.03          # default chamfer on hard edges (art direction: 2-4 cm)
SMALL_BEVEL = 0.02    # slender members, caps and moss mats
LOD_RATIO = 0.36      # LOD1 must stay at or under 40% of its source
LOD_LIMIT = 0.40
COLLISION_CAP = 200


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
    """Flat-shade and chamfer only the hard edges (face angle >= min_angle) of a built part."""
    bm = bmesh.new()
    bm.from_mesh(obj.data)
    hard = [edge for edge in bm.edges if edge.is_manifold and edge.calc_face_angle(0.0) >= min_angle]
    bmesh.ops.bevel(bm, geom=hard, offset=width, segments=1, profile=0.5, affect="EDGES", clamp_overlap=True)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.to_mesh(obj.data)
    bm.free()
    return flat(obj)


def stone(kit, rng, name, size, location, mat="stone", yaw=0.05, shift=0.03):
    """One chamfered stone block with a small seeded yaw and offset, so stacked courses read as irregular."""
    x, y, z = location
    return kit.box(name, size, (x + rng.uniform(-shift, shift), y + rng.uniform(-shift, shift), z), mat,
                   bevel=BEVEL, rotation=(0, 0, rng.uniform(-yaw, yaw)))


def moss(kit, rng, name, size, location, yaw=0.3):
    """A low moss mat draped on a ledge or footing."""
    return kit.box(name, size, location, "moss", bevel=SMALL_BEVEL, rotation=(0, 0, rng.uniform(-yaw, yaw)))


def watchtower(kit):
    """8.0 m frontier watchtower: tapering stacked-stone keep, pine lookout stage, sunset-clay pyramid roof."""
    rng = random.Random(4101)
    course_height = 0.7
    widths = [3.0 - 0.1 * index for index in range(6)]  # 5 cm ledge per course, top of stone at 4.2 m
    for index, width in enumerate(widths):
        z = course_height * index + course_height / 2
        stone(kit, rng, f"Course {index + 1}", (width, width, course_height - 0.02), (0, 0, z), yaw=0.05)
        # Quoins jut past alternating corners, so the silhouette never reads as a clean box.
        for corner, (sx, sy) in enumerate(((1, 1), (-1, -1)) if index % 2 == 0 else ((-1, 1), (1, -1))):
            quoin = (rng.uniform(0.6, 0.8), rng.uniform(0.45, 0.6), course_height * 0.9)
            offset = width / 2 - 0.22
            stone(kit, rng, f"Quoin {index + 1}{'ab'[corner]}", quoin, (sx * offset, sy * offset, z),
                  mat="stone_dressed", yaw=0.08, shift=0.02)
        if index in (0, 2, 4):
            side = rng.choice((-1, 1))
            moss(kit, rng, f"Ledge moss {index + 1}", (width * 0.55, 0.16, 0.05),
                 (rng.uniform(-0.3, 0.3), side * (width / 2 - 0.04), course_height * (index + 1) + 0.02), yaw=0.04)
    for index, (x, y, yaw) in enumerate(((1.75, 0.9, 0.4), (-1.7, -0.6, -0.3), (0.9, -1.72, 0.1))):
        moss(kit, rng, f"Footing moss {index + 1}", (0.7, 0.45, 0.12), (x, y, 0.06), yaw=yaw)

    # Door, lintel and arrow slit on the front (+Y) face.
    front = widths[0] / 2
    kit.box("Door", (0.9, 0.08, 1.6), (0, front + 0.02, 0.8), "pine", bevel=SMALL_BEVEL)
    kit.box("Door lintel", (1.3, 0.22, 0.24), (0, front + 0.06, 1.74), "clay", bevel=BEVEL)
    kit.box("Arrow slit shutter", (0.28, 0.06, 0.6), (0.4, widths[3] / 2 + 0.02, 2.75), "pine", bevel=SMALL_BEVEL)

    # Pine lookout stage on knee braces.
    kit.box("Stage floor", (3.3, 3.3, 0.2), (0, 0, 4.3), "pine", bevel=BEVEL)
    brace_tilt = math.atan2(0.35, 0.7)
    for side, (x, y, rotation) in {"front": (0, 1.42, (-brace_tilt, 0, 0)), "back": (0, -1.42, (brace_tilt, 0, 0)),
                                   "right": (1.42, 0, (0, brace_tilt, 0)),
                                   "left": (-1.42, 0, (0, -brace_tilt, 0))}.items():
        kit.box(f"Knee brace {side}", (0.12, 0.12, 0.8), (x, y, 3.85), "pine", bevel=SMALL_BEVEL, rotation=rotation)
    for index, (sx, sy) in enumerate(((1, 1), (-1, 1), (-1, -1), (1, -1))):
        kit.box(f"Stage post {index + 1}", (0.18, 0.18, 2.0), (sx * 1.5, sy * 1.5, 5.4), "pine", bevel=BEVEL)
    for side, (x, y, along_x) in {"front": (0, 1.52, True), "back": (0, -1.52, True),
                                  "right": (1.52, 0, False), "left": (-1.52, 0, False)}.items():
        board = (2.82, 0.06, 0.6) if along_x else (0.06, 2.82, 0.6)
        rail = (2.86, 0.1, 0.1) if along_x else (0.1, 2.86, 0.1)
        kit.box(f"Parapet {side}", board, (x, y, 4.7), "pine", bevel=SMALL_BEVEL)
        kit.box(f"Top rail {side}", rail, (x, y, 5.05), "pine", bevel=SMALL_BEVEL)

    # Deep-set fanlight, planked door and a collar of projecting stone merlons.
    kit.arch("Fanlight", 0.41, 0.58, 0.25, (0, 1.57, 1.17), "stone_dressed", segments=9, leg_height=1.17)
    for x in (-0.3, -0.1, 0.1, 0.3):
        kit.box("Door boards", (0.18, 0.055, 1.42), (x, 1.575, 0.72), "pine")
    for z in (0.34, 1.04):
        kit.box("Hinge", (0.74, 0.06, 0.075), (0, 1.62, z), "clay")
    for side in range(4):
        a = side * math.pi / 2
        c, s = math.cos(a), math.sin(a)
        for x in (-1.06, -0.36, 0.36, 1.06):
            kit.box("Merlon", (0.38, 0.22, 0.42), (c*x - s*1.54, s*x + c*1.54, 5.09),
                    "stone_dressed", rotation=(0, 0, a))
        kit.box("Eave fascia", (3.48, 0.14, 0.21), (-s*1.65, c*1.65, 6.33), "pine", rotation=(0, 0, a))
        kit.box("Arrow loop", (0.16, 0.19, 0.75), (-s*1.37, c*1.37, 3.21), "pine", rotation=(0, 0, a))
    # Overlapping tiled hips leave a shadow line at each change in pitch.
    roof = [(2.64, 6.36), (2.64, 6.46), (1.74, 6.81), (1.92, 6.83), (1.02, 7.19),
            (1.17, 7.21), (0.21, 7.69)]
    flat(kit.lathe("Tiled hips", roof, (0, 0, 0), "clay", segments=4, rotation=(0, 0, math.pi / 4)))
    flat(kit.lathe("Finial", [(0.14, 7.6), (0.14, 7.76), (0.05, 7.82), (0.02, 8)], (0, 0, 0),
                   "pine", segments=8))
    kit.extrude("Swallowtail", [(0, 0), (1.24, -0.15), (0.9, 0.16), (1.4, 0.43), (0, 0.65)],
                0.045, (1.51, 1.5, 5.45), "clay", rotation=(0, 0, -0.52))
    kit.export_asset("watchtower", triangle_budget=2800, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def bridge_segment(kit):
    """6.0 x 2.4 m bridge segment with an open segmental stone arch and pine decking."""
    rng = random.Random(4102)
    for side, sx in (("L", -1), ("R", 1)):
        kit.box(f"Abutment base {side}", (1.0, 2.4, 0.5), (sx * 2.5, 0, 0.25), "stone", bevel=BEVEL)
        stone(kit, rng, f"Abutment course {side}", (0.88, 2.2, 0.46), (sx * 2.52, 0, 0.73), yaw=0.02)
        stone(kit, rng, f"Abutment coping {side}", (0.5, 1.9, 0.14), (sx * 2.45, 0, 1.03),
              mat="stone_dressed", yaw=0.03, shift=0.01)
        moss(kit, rng, f"Abutment moss {side}", (0.8, 0.6, 0.1), (sx * 2.45, -0.6 * sx, 0.05), yaw=0.2)
    moss(kit, rng, "Coping moss", (0.36, 0.7, 0.05), (-2.62, 0.55, 0.52), yaw=0.05)

    # The lower edge of each voussoir follows a shallow ellipse. Leave daylight
    # between the blocks and project the key past both faces of the span.
    for i in range(13):
        a, b = (i + 0.025) * math.pi / 13, (i + 0.975) * math.pi / 13
        profile = [(2.03 * math.cos(t), 0.08 + 0.78 * math.sin(t)) for t in (a, b)]
        profile += [(2.25 * math.cos(t), 1.18) for t in (b, a)]
        kit.extrude(f"Span {i}", profile, 2.38 if i == 6 else rng.uniform(2.08, 2.22),
                    (0, 0, 0), "clay" if i == 6 else "stone_dressed" if i % 2 else "stone")

    for side, y in (("L", -0.8), ("R", 0.8)):
        kit.box(f"Stringer {side}", (5.9, 0.2, 0.26), (0, y, 1.11), "pine", bevel=BEVEL)
    for index in range(12):  # 12 x 0.5 m planks span exactly 6.0 m
        x = -2.75 + 0.5 * index
        kit.box(f"Plank {index + 1:02d}", (0.46, 2.2, 0.08), (x, rng.uniform(-0.03, 0.03), 1.28 + rng.uniform(-0.01, 0.01)),
                "pine", bevel=0.012, rotation=(0, 0, rng.uniform(-0.02, 0.02)))

    for side, y in (("L", -1.1), ("R", 1.1)):
        for index, x in enumerate((-2.6, 0.0, 2.6)):
            kit.box(f"Rail post {side}{index + 1}", (0.14, 0.14, 1.0), (x, y, 1.82), "pine", bevel=BEVEL)
            flat(kit.lathe("Coped post", [(0.13, 0), (0.13, 0.05), (0.055, 0.08)], (x, y, 2.32), "clay",
                           segments=4, rotation=(0, 0, math.pi / 4)))
        for index in range(8):
            kit.box("Lattice", (0.08, 0.07, 0.74), (-2.275 + index * 0.65, y, 1.75),
                    "pine", rotation=(0, (-1)**index * 0.92, 0))
        kit.box(f"Top rail {side}", (5.34, 0.1, 0.1), (0, y, 2.22), "pine", bevel=SMALL_BEVEL)
        kit.box(f"Mid rail {side}", (5.34, 0.08, 0.08), (0, y, 1.8), "pine", bevel=SMALL_BEVEL)
    kit.export_asset("bridge_segment", triangle_budget=2000, lod_ratio=LOD_RATIO, collision="box",
                     collision_cap=COLLISION_CAP)


def ruined_arch(kit):
    """5.0 m ruined arch: stacked-stone piers, wedge voussoirs with a clay keystone, a broken wall stub, shoring."""
    rng = random.Random(4103)
    springing = 2.5
    inner_radius, outer_radius = 1.05, 1.9
    for side, sx in (("L", -1), ("R", 1)):
        kit.box(f"Plinth {side}", (1.1, 1.2, 0.35), (sx * 1.5, 0, 0.175), "stone_dressed", bevel=BEVEL)
        course = (springing - 0.16 - 0.35) / 3
        for index in range(3):
            stone(kit, rng, f"Pier {side} course {index + 1}", (0.86, 0.96, course - 0.02),
                  (sx * 1.5, 0, 0.35 + course * index + course / 2), yaw=0.06)
        kit.box(f"Impost {side}", (1.0, 1.08, 0.16), (sx * 1.5, 0, springing - 0.08), "stone_dressed", bevel=BEVEL)
        moss(kit, rng, f"Plinth moss {side}", (0.9, 0.3, 0.06), (sx * 1.5, 0.48, 0.37), yaw=0.05)

    # Nine wedge voussoirs about the springing centre; the keystone is sunset clay and stands proud.
    gap = 0.012
    for index in range(9):
        a0 = math.pi * index / 9 + gap
        a1 = math.pi * (index + 1) / 9 - gap
        keystone = index == 4
        outer = outer_radius + (0.1 if keystone else rng.uniform(-0.05, 0.03))
        profile = [(inner_radius * math.cos(a0), inner_radius * math.sin(a0)),
                   (outer * math.cos(a0), outer * math.sin(a0)),
                   (outer * math.cos(a1), outer * math.sin(a1)),
                   (inner_radius * math.cos(a1), inner_radius * math.sin(a1))]
        kit.extrude("Keystone" if keystone else f"Voussoir {index + 1}", profile, 1.0 if keystone else 0.9,
                    (0, 0, springing), "clay" if keystone else "stone", bevel=BEVEL,
                    rotation=(0, 0 if keystone else rng.uniform(-0.015, 0.015), 0))

    # Broken spandrel wall: a stepped stub on the left rising to 5.0 m, a single low stone on the right.
    stone(kit, rng, "Wall stub 1", (0.7, 0.88, 0.5), (-1.6, 0, 3.8), yaw=0.05, shift=0.02)
    stone(kit, rng, "Wall stub 2", (0.62, 0.84, 0.5), (-1.62, 0, 4.3), yaw=0.07, shift=0.02)
    stone(kit, rng, "Wall stub 3", (0.46, 0.78, 0.45), (-1.7, 0, 4.775), yaw=0.1, shift=0.02)
    stone(kit, rng, "Wall fill", (0.5, 0.86, 0.4), (-1.12, 0, 4.2), yaw=0.08, shift=0.02)
    stone(kit, rng, "Right spandrel", (0.56, 0.86, 0.46), (1.6, 0, 3.7), yaw=0.08, shift=0.02)
    moss(kit, rng, "Stub moss", (0.4, 0.6, 0.05), (-1.68, 0.05, 5.0 - 0.025 - 0.01), yaw=0.05)
    moss(kit, rng, "Crown moss", (0.5, 0.7, 0.05), (0.28, -0.05, springing + outer_radius - 0.03), yaw=0.25)

    # Pine shoring under the right haunch.
    kit.box("Shoring post", (0.16, 0.16, 3.0), (0.86, 0, 1.5), "pine", bevel=BEVEL)
    kit.box("Shoring head", (0.36, 0.5, 0.1), (0.86, 0, 3.05), "pine", bevel=SMALL_BEVEL)
    kit.box("Shoring kicker", (0.12, 0.12, 1.0), (1.12, 0, 0.72), "pine", bevel=SMALL_BEVEL,
            rotation=(0, math.radians(-24), 0))

    # Fallen blocks in front of the arch.
    for index, (x, y, size, yaw) in enumerate((((-0.55, 1.05, (0.6, 0.45, 0.4), 0.5)),
                                              ((0.3, 1.3, (0.45, 0.4, 0.32), -0.4)),
                                              ((2.2, 0.9, (0.5, 0.42, 0.36), 0.9)))):
        kit.box(f"Fallen block {index + 1}", size, (x, y, size[2] / 2), "stone", bevel=BEVEL, rotation=(0, 0, yaw))
    moss(kit, rng, "Fallen moss", (0.4, 0.3, 0.05), (-0.55, 1.05, 0.42), yaw=0.5)
    for side in (-1, 1):
        for i in (0, 1, 2):
            kit.extrude("Chisel cut", [(-0.19, 0), (0, 0.22), (0.19, 0), (0.19, -0.13),
                                       (0, 0.08), (-0.19, -0.13)], 0.08,
                        (side * 1.5, 0.49, 0.74 + 0.64 * i), "clay")
    flat(kit.ring("Sun seal", 0.25, 0.16, 0.08, (0, 0.525, 3.99), "pine", segments=12,
                  rotation=(math.pi / 2, 0, 0)))
    kit.export_asset("ruined_arch", triangle_budget=1800, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def sun_needle(kit):
    """An old solstice instrument. The negative space in the fork frames a suspended sun."""
    rng = random.Random(4104)
    for i, (radius, z, h) in enumerate(((1.18, 0, 0.22), (1, 0.22, 0.23), (0.81, 0.45, 0.32))):
        flat(kit.lathe("Octagonal stair", [(radius, 0), (radius, h-0.055), (radius-0.06, h)],
                       (0, 0, z), "stone" if i % 2 else "stone_dressed", segments=8))
    for side in (-1, 1):
        kit.extrude("Split spire", [(0.04*side, 0.7), (0.7*side, 0.7), (0.56*side, 3.1),
                                    (0.98*side, 4.14), (0.78*side, 5.14), (0.67*side, 4.04),
                                    (0.04*side, 3.22)], 0.72, (0, 0, 0), "stone", bevel=0.045)
        for face in (-1, 1):
            for step in range(5):
                kit.box("Solar script", (0.35, 0.05, 0.082), (side*0.204, face*0.37, 1.16+step*0.37),
                        "clay" if step % 2 else "pine", rotation=(0, side*0.73, 0))
    flat(kit.torus("Armillary", 0.65, 0.08, (0, 0, 4.08), "clay", 16, 6, (math.pi / 2, 0, 0)))
    flat(kit.ring("Inner dial", 0.46, 0.41, 0.14, (0, 0, 4.08), "pine", segments=16,
                  rotation=(math.pi / 2, 0, 0)))
    flat(ordered_sphere(kit, "Amber sun", 0.3, (0, 0, 4.08), "clay", segments=10, ring_count=6))
    for i in range(4):
        a = i * math.pi / 2
        kit.box("Gnomon", (0.46, 0.07, 0.07), (0.42*math.cos(a), 0, 4.08 + 0.42*math.sin(a)),
                "stone_dressed", rotation=(0, -a, 0))
        moss(kit, rng, "Lichen", (0.58, 0.32, 0.08), (0.73*math.cos(a), 0.73*math.sin(a), 0.45))
    kit.export_asset("sun_needle", triangle_budget=1600, lod_ratio=LOD_RATIO, collision_cap=COLLISION_CAP)


def pathfinder_tent(kit):
    """Split canvas flaps, two-colour fly, pegged ridge and a bedroll under the lee."""
    rng = random.Random(4105)
    for side in (-1, 1):
        profile = [(side*x, z) for x, z in ((0, 2.24), (0.7, 1.32), (1.68, 0.1),
                                            (1.57, 0.07), (0.66, 1.2), (0, 2.06))]
        kit.extrude("Waxed canvas", profile, 3.4, (0, 0, 0), "clay")
        for y in (-1.42, -0.05, 1.42):
            kit.extrude("Fly reinforcement", profile, 0.14, (0, y, 0.026), "pine")
        kit.extrude("Tie-back flap", [(side*x, z) for x, z in ((0, 2.13), (1.58, 0.06), (0.87, 0.04),
                                                               (0.69, 0.62), (0.31, 1.6))],
                    0.07, (0, 1.6, 0), "moss", bevel=0.014)
        for y in (-1.54, 1.54):
            kit.cylinder("Peg", 0.056, 0.34, (side*1.66, y, 0.17), "pine", segments=7)
            kit.cylinder("Stay", 0.036, 2.66, (side*0.83, y, 1.19), "stone_dressed", segments=6,
                         rotation=(0, -side*0.68, 0))
        kit.cylinder("Ridge support", 0.055, 2.17, (0, side*1.35, 1.085), "pine", segments=8)
    kit.extrude("Rear canvas", [(-1.6, 0.05), (1.6, 0.05), (0, 2.16)], 0.06, (0, -1.52, 0), "moss")
    kit.cylinder("Ridge pole", 0.084, 3.87, (0, 0, 2.18), "pine", segments=8, rotation=(math.pi / 2, 0, 0))
    kit.box("Woven groundsheet", (3.16, 3.22, 0.08), (0, 0, 0.04), "pine", bevel=SMALL_BEVEL)
    kit.cylinder("Bedroll", 0.22, 1.34, (0.53, 0.62, 0.3), "stone_dressed", segments=10,
                 rotation=(math.pi / 2, 0, 0))
    for y in (0.22, 1.02):
        kit.ring("Bedroll strap", 0.24, 0.2, 0.08, (0.53, y, 0.3), "pine", segments=10,
                 rotation=(math.pi / 2, 0, 0))
    for i in range(4):
        stone(kit, rng, "Ballast", (0.36, 0.44, 0.24), (-1.66, i*0.62 - 1, 0.12), yaw=0.35)
    kit.export_asset("pathfinder_tent", triangle_budget=1400, lod_ratio=LOD_RATIO, collision="box",
                     collision_cap=COLLISION_CAP)


def campfire(kit):
    """Wind-blown shards of flame inside a stone hearth with a hanging field kettle."""
    rng = random.Random(4106)
    for i in range(11):
        a = 2 * math.pi * i / 11
        h = rng.uniform(0.22, 0.32)
        kit.box("Fire stone", (0.28, 0.39, h), (0.77*math.cos(a), 0.77*math.sin(a), h/2),
                "stone" if i % 3 else "stone_dressed", bevel=0.055, rotation=(0, 0, a + rng.uniform(-0.1, 0.1)))
    for i in range(4):
        a = i * math.pi / 2
        kit.cylinder("Coal log", 0.11, 1.04, (0.21*math.cos(a), 0.21*math.sin(a), 0.12 + 0.18*(i % 2)),
                     "pine", segments=7, rotation=(math.pi / 2, 0, a))
    for i in range(7):
        a = 2 * math.pi * i / 7
        h = rng.uniform(0.37, 0.68)
        kit.extrude("Flame", [(-0.15, 0), (-0.19, 0.24), (-0.08, 0.17), (0, h), (0.17, h*0.36), (0.12, 0)],
                    0.14, (0.22*math.cos(a), 0.22*math.sin(a), 0.24), "clay", rotation=(0, -0.22, a))
    for side in (-1, 1):
        kit.cylinder("Spit post", 0.054, 1.61, (side*1.02, 0, 0.805), "pine", segments=7)
    kit.cylinder("Crossbar", 0.046, 2.38, (0, 0, 1.48), "pine", segments=8, rotation=(0, math.pi / 2, 0))
    flat(kit.lathe("Field kettle", [(0.18, 0.89), (0.32, 1.02), (0.29, 1.2), (0.24, 1.24), (0.31, 1.28)],
                   (0, 0, 0), "pine", segments=12))
    kit.arch("Bail", 0.26, 0.3, 0.035, (0, 0, 1.24), "stone_dressed", segments=10)
    kit.export_asset("campfire", triangle_budget=1400, lod_ratio=LOD_RATIO, collision_cap=COLLISION_CAP)


def high_pass(kit):
    """Asymmetric folded skyline assembled from contiguous buttresses and fractured talus."""
    rng = random.Random(4107)
    for i, h in enumerate((2.8, 4.5, 4.0, 6.6, 8.4, 7.8, 5.3, 4.8, 3.4)):
        x, y = (i-4)*1.57, rng.uniform(-0.8, 0.8)
        angle = rng.uniform(-0.55, 0.55)
        # Shear each peak along its own local fault, keeping the base on the ground.
        drift = rng.uniform(-0.26, 0.26)
        for z, radius, height, mat in ((0, 2.42, h, "stone"), (0, 1.93, h*rng.uniform(0.28, 0.55), "moss"),
                                       (h*0.72, 1.03, h*0.31, "stone_dressed")):
            peak = flat(kit.lathe("Escarpment", [(radius, 0), (radius*0.76, height*0.48),
                                                  (radius*0.09, height)], (x, y + (1.6 if mat == "moss" else 0), z),
                                  mat, segments=5, rotation=(0, 0, angle)))
            for vertex in peak.data.vertices:
                vertex.co.x += drift * (vertex.co.z + z)
                if 0 < vertex.co.z < 0.9 * height:
                    vertex.co.z *= rng.uniform(0.68, 1.42)
                    vertex.co.y *= rng.uniform(0.68, 1.3)
            peak.data.update()
    kit.export_asset("high_pass", triangle_budget=900, lod_ratio=LOD_RATIO, collision_cap=COLLISION_CAP)


def ow_stone_aqueduct_span(kit):
    """Two arcaded tiers, a recessed watercourse and mossy pier feet on a 15.4 m span."""
    for i, x in enumerate((-7.2, -2.4, 2.4, 7.2)):
        kit.box(f"Aqueduct footing {i}", (1.25, 2.8, 0.32), (x, 0, 0.16), "stone", bevel=BEVEL)
        kit.box(f"Moss shoe {i}", (1.32, 2.5, 0.08), (x, 0, 0.36), "moss", bevel=SMALL_BEVEL)
        kit.box(f"Lower pier {i}", (0.95, 1.8, 2.7), (x, 0, 1.77), "stone", bevel=BEVEL)
        for y in (-1.05, 1.05):
            kit.extrude(f"Pier buttress {i}", [(-0.45, 0), (0.45, 0), (0.26, 2.1), (-0.26, 2.1)],
                        0.4, (x, y, 0.32), "stone_dressed", bevel=SMALL_BEVEL)
    for i, x in enumerate((-4.8, 0, 4.8)):
        flat(kit.arch(f"Lower arcade {i}", 1.9, 2.4, 1.8, (x, 0, 2.6), "stone", segments=16))
        for j in range(9):
            angle = math.pi * (j + 0.5) / 9
            kit.box(f"Lower voussoir {i}-{j}", (0.52, 0.2, 0.25),
                    (x + 2.2 * math.cos(angle), 1.0, 2.6 + 2.2 * math.sin(angle)),
                    "clay" if j == 4 else "stone_dressed", bevel=SMALL_BEVEL,
                    rotation=(0, math.pi / 2 - angle, 0))
    kit.box("Aqueduct string course", (15.4, 2.15, 0.28), (0, 0, 5.03), "stone_dressed", bevel=BEVEL)
    for i, x in enumerate((-6.15, -3.075, 0, 3.075, 6.15)):
        flat(kit.arch(f"Upper arcade {i}", 1.15, 1.52, 1.65, (x, 0, 6.2), "stone_dressed",
                      segments=12, leg_height=1.03))
        kit.box(f"Upper keystone {i}", (0.3, 1.85, 0.46), (x, 0, 7.6), "clay", bevel=SMALL_BEVEL)
    kit.box("Channel bed", (15.4, 2.45, 0.35), (0, 0, 7.93), "stone_dressed", bevel=BEVEL)
    kit.box("Watercourse inlay", (15.1, 1.3, 0.04), (0, 0, 8.13), "pine")
    for y in (-1.07, 1.07):
        kit.box("Channel parapet", (15.4, 0.3, 0.55), (0, y, 8.38), "stone", bevel=BEVEL)
        kit.box("Coping", (15.55, 0.4, 0.13), (0, y, 8.72), "clay", bevel=SMALL_BEVEL)
        for i, x in enumerate((-6.1, -2.6, 2.9, 6.1)):
            kit.box(f"Parapet moss {i}", (1.0, 0.28, 0.05), (x, y, 8.81), "moss", bevel=SMALL_BEVEL)
    kit.export_asset("ow_stone_aqueduct_span", triangle_budget=6500, lod_ratio=LOD_RATIO,
                     collision="box", collision_cap=COLLISION_CAP)


def ow_windcrest_signal_beacon(kit):
    """Cliff watchtower with an open lookout, cantilevered fire basket and wind vane."""
    kit.box("Beacon foundation", (3.5, 3.5, 0.32), (0, 0, 0.16), "stone", bevel=BEVEL)
    for i in range(5):
        width = 3.0 - 0.16 * i
        kit.box(f"Beacon masonry {i}", (width, width, 0.68), (0, 0, 0.66 + i * 0.68),
                "stone_dressed" if i % 2 else "stone", bevel=BEVEL)
    kit.box("Corbelled sill", (3.5, 3.5, 0.26), (0, 0, 3.8), "stone_dressed", bevel=BEVEL)
    for x in (-1.45, 1.45):
        for y in (-1.45, 1.45):
            kit.box("Tower upright", (0.27, 0.27, 3.56), (x, y, 5.72), "pine", bevel=SMALL_BEVEL)
            kit.box("Foot collar", (0.36, 0.36, 0.24), (x, y, 4.2), "clay", bevel=SMALL_BEVEL)
    for y in (-1.44, 1.44):
        for angle in (-0.71, 0.71):
            kit.box("Tower cross brace", (0.18, 0.18, 4.36), (0, y, 5.73), "pine",
                    bevel=SMALL_BEVEL, rotation=(0, angle, 0))
        flat(kit.cylinder("Brace pin", 0.14, 0.3, (0, y, 5.73), "clay", 8, rotation=(math.pi / 2, 0, 0)))
    for z in (4.0, 7.45):
        kit.box("Lookout floor", (3.9, 3.9, 0.22), (0, 0, z), "pine", bevel=SMALL_BEVEL)
        for y in (-1.86, 1.86):
            kit.box("Stage rim", (4.1, 0.16, 0.3), (0, y, z), "clay", bevel=SMALL_BEVEL)
    for x in (-1.65, 1.65):
        for y in (-1.65, 1.65):
            kit.box("Lookout post", (0.18, 0.18, 1.7), (x, y, 8.33), "pine", bevel=SMALL_BEVEL)
    for y in (-1.65, 1.65):
        kit.box("Lookout rail", (3.5, 0.14, 0.17), (0, y, 8.2), "pine", bevel=SMALL_BEVEL)
    kit.box("Boom ledger", (0.24, 3.46, 0.22), (1.65, 0, 8.54), "pine", bevel=SMALL_BEVEL)
    flat(kit.cylinder("Beacon pyramid roof", 2.7, 1.3, (0, 0, 9.45), "clay", segments=4,
                      radius_top=0.06, rotation=(0, 0, math.pi / 4)))
    kit.box("Signal basket boom", (3.2, 0.23, 0.24), (2.2, 0, 8.55), "pine", bevel=SMALL_BEVEL)
    kit.box("Boom knee", (2.2, 0.2, 0.2), (2.25, 0, 7.95), "pine", bevel=SMALL_BEVEL,
            rotation=(0, -0.6, 0))
    flat(kit.ring("Fire basket lower hoop", 0.5, 0.4, 0.12, (3.6, 0, 8.6), "stone_dressed", segments=12))
    flat(kit.ring("Fire basket lip", 0.75, 0.64, 0.14, (3.6, 0, 9.3), "stone_dressed", segments=12))
    for i in range(8):
        a = math.tau * i / 8
        kit.box("Basket stave", (0.08, 0.08, 0.77), (3.6 + 0.577 * math.cos(a), 0.577 * math.sin(a), 8.95),
                "pine", bevel=0.012, rotation=(0, 0.31, a))
    flat(kit.cylinder("Signal ember", 0.46, 0.3, (3.6, 0, 8.82), "clay", segments=9, radius_top=0.3))
    for i in range(3):
        flat(kit.cylinder("Signal flame", 0.2, 0.8 + i * 0.16, (3.35 + i * 0.23, 0, 9.3), "clay",
                          segments=5, radius_top=0.015))
    flat(kit.cylinder("Vane staff", 0.06, 1.3, (0, 0, 10.55), "pine", segments=8))
    kit.extrude("Wind vane pennant", [(-0.8, -0.12), (0.65, -0.12), (1.05, 0.16),
                                     (0.65, 0.38), (-0.8, 0.38), (-0.5, 0.1)],
                0.09, (0, 0, 10.75), "clay", bevel=SMALL_BEVEL)
    kit.export_asset("ow_windcrest_signal_beacon", triangle_budget=5500, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def ow_wayfarer_covered_shrine(kit):
    """Carved pine wayside pavilion with a slate gable and compass milestone."""
    for width, depth, height, z, mat in ((5.5, 4.7, 0.22, 0.11, "stone"),
                                       (5.0, 4.2, 0.22, 0.33, "stone_dressed")):
        kit.box("Shrine plinth", (width, depth, height), (0, 0, z), mat, bevel=BEVEL)
    for x in (-2.05, 2.05):
        for y in (-1.55, 1.55):
            kit.box("Carved pavilion post", (0.3, 0.3, 2.9), (x, y, 1.89), "pine", bevel=BEVEL)
            for z in (0.62, 2.9):
                kit.box("Post collar", (0.43, 0.43, 0.17), (x, y, z), "clay", bevel=SMALL_BEVEL)
            for side in (-1, 1):
                kit.box("Carved knee brace", (0.15, 0.16, 0.86), (x - side * 0.25, y, 2.9), "pine",
                        bevel=SMALL_BEVEL, rotation=(0, side * 0.65, 0))
    for y in (-1.68, 1.68):
        kit.box("Lintel", (4.9, 0.3, 0.28), (0, y, 3.35), "pine", bevel=BEVEL)
        kit.extrude("Carved gable", [(-2.4, 0), (0, 1.25), (2.4, 0), (1.9, 0), (0, 0.95), (-1.9, 0)],
                    0.18, (0, y, 3.45), "clay", bevel=SMALL_BEVEL)
    slope = math.atan2(1.35, 2.7)
    for side in (-1, 1):
        kit.box("Slate roof plane", (3.05, 4.7, 0.18), (side * 1.35, 0, 4.03), "stone_dressed",
                bevel=SMALL_BEVEL, rotation=(0, side * slope, 0))
        for y in (-2.27, 2.27):
            kit.box("Roof bargeboard", (3.08, 0.16, 0.2), (side * 1.35, y, 4.0), "pine",
                    bevel=SMALL_BEVEL, rotation=(0, side * slope, 0))
    kit.box("Clay ridge cap", (0.22, 4.8, 0.22), (0, 0, 4.76), "clay", bevel=SMALL_BEVEL)
    flat(kit.cylinder("Compass pedestal foot", 0.85, 0.18, (0, 0, 0.53), "stone", segments=8))
    flat(kit.cylinder("Compass milestone", 0.57, 1.0, (0, 0, 1.12), "stone_dressed", segments=8,
                      radius_top=0.45))
    flat(kit.cylinder("Compass dial", 0.62, 0.1, (0, 0, 1.63), "stone", segments=16))
    flat(kit.ring("Compass rim", 0.7, 0.56, 0.12, (0, 0, 1.65), "clay", segments=16))
    for i in range(4):
        angle = i * math.pi / 2
        kit.extrude("Compass point", [(-0.12, 0), (0.12, 0), (0, 0.55)], 0.05,
                    (0, 0, 1.7), "pine", rotation=(math.pi / 2, 0, angle))
    kit.box("Lantern hook arm", (0.75, 0.1, 0.1), (1.72, 1.75, 3.05), "pine", bevel=SMALL_BEVEL)
    flat(kit.torus("Lantern hook", 0.16, 0.04, (1.38, 1.75, 2.89), "pine", major_segments=12,
                   minor_segments=4, rotation=(math.pi / 2, 0, 0)))
    kit.box("Lantern body", (0.32, 0.32, 0.43), (1.38, 1.75, 2.5), "clay", bevel=BEVEL)
    for z in (2.24, 2.76):
        kit.box("Lantern cap", (0.43, 0.43, 0.1), (1.38, 1.75, z), "pine", bevel=SMALL_BEVEL)
    kit.export_asset("ow_wayfarer_covered_shrine", triangle_budget=5000, lod_ratio=LOD_RATIO,
                     collision="box", collision_cap=COLLISION_CAP)


def ow_skytrail_kiteport(kit):
    """High-pass launch stage with a swept, kestrel-shaped glider on its cradle."""
    rng = random.Random(4111)
    for course in range(4):
        width = 5.1 - 0.28 * course
        stone(kit, rng, "Mountain footing", (width, 3.94 - 0.24 * course, 0.6),
              (0, 0, 0.3 + 0.6 * course), "stone_dressed" if course == 3 else "stone", yaw=0.025)
    for step in range(8):
        height = (step + 1) * 0.32
        kit.box("Stair tread", (2.14, 0.43, height), (0, 4.25 - step * 0.35, height / 2),
                "stone_dressed", bevel=BEVEL)
    for side in (-1, 1):
        for i in range(3):
            moss(kit, rng, "Ledge moss", (0.68, 0.31, 0.085),
                 (side * (1.86 - 0.12 * i), 1.84 - 0.11 * i, 0.6 * (i + 1)), yaw=0.18)
        for y in (-1.56, 1.56):
            kit.box("Stage knee", (0.28, 0.3, 1.92), (side * 2.69, y, 1.79), "pine",
                    bevel=SMALL_BEVEL, rotation=(0, side * 0.97, 0))
            kit.box("Mooring post", (0.27, 0.27, 1.18), (side * 3.51, y, 2.9), "pine", bevel=SMALL_BEVEL)
            kit.box("Painted post cap", (0.36, 0.36, 0.17), (side * 3.51, y, 3.48), "clay", bevel=SMALL_BEVEL)
        kit.box("Landing rail", (0.14, 3.24, 0.14), (side * 3.51, 0, 3.31), "pine", bevel=SMALL_BEVEL)
    for i in range(10):
        kit.box("Launch planking", (7.66, 0.39, 0.2), (0, (i - 4.5) * 0.4, 2.49),
                "pine", bevel=SMALL_BEVEL)

    def spar(name, start, end, radius, mat="pine"):
        a, b = Vector(start), Vector(end)
        flat(kit.cylinder(name, radius, (b - a).length, (a + b) / 2, mat, segments=8,
                          rotation=(b - a).to_track_quat("Z", "Y").to_euler()))

    # The sail plane tilts back. Use its local XZ coordinates for the
    # spars and stays too, so both sides meet the same points on the wing.
    pitch = 0.55
    keel = 6.25

    def wing(x, z):
        return (x, -z * math.sin(pitch), keel + z * math.cos(pitch))

    for side in (-1, 1):
        root = (1.74 * side, -0.45, 2.55)
        saddle = wing(side * 1.74, 0.72)
        spar("Cradle mast", root, saddle, 0.19)
        spar("Backstay", (side * 2.94, -1.74, 2.56), saddle, 0.105)
        spar("Flying stay", (side * 3.51, 1.56, 3.41), wing(side * 4.61, 2.67), 0.038)
        spar("Inner fork", (side * 1.74, -0.43, 3.58), wing(0, -0.58), 0.135)
        for z in (2.78, 5.12):
            y = root[1] + (saddle[1] - root[1]) * (z - root[2]) / (saddle[2] - root[2])
            flat(kit.cylinder("Painted lashing", 0.24, 0.19, (side * 1.74, y, z), "clay", segments=8))
        # Scalloped trailing edges and paired pale chevrons read even in silhouette.
        outline = [(0, -0.61), (1.27, -0.87), (1.08, -0.47), (2.68, -0.48),
                   (2.42, 0.07), (4.06, 0.22), (3.69, 0.72), (5.28, 1.4),
                   (4.83, 1.61), (5.97, 3.59), (3.45, 2.78), (0, 1.03)]
        kit.extrude("Kestrel wing", [(side*x, z) for x, z in outline], 0.12, wing(0, 0), "clay",
                    rotation=(pitch, 0, 0))
        for a, b in (((0, 1.03), (3.45, 2.78)), ((3.45, 2.78), (5.97, 3.59)),
                     ((1.08, -0.47), (1.74, 1.91)), ((2.42, 0.07), (3.45, 2.78)),
                     ((3.69, 0.72), (4.61, 3.15))):
            spar("Sail rib", wing(side*a[0], a[1]), wing(side*b[0], b[1]), 0.086)
        for x, z, size in ((0.57, 0.22, 0.63), (1.96, 0.84, 0.76), (3.22, 1.42, 0.73)):
            chevron = [(x + size*dx, z + size*dz) for dx, dz in
                       ((-0.43, -0.32), (0.05, 0.49), (0.46, 0.38), (0.1, 0.97))]
            kit.extrude("Flight marking", [(side*u, v) for u, v in chevron], 0.15,
                        wing(0, 0), "stone_dressed", rotation=(pitch, 0, 0))
    spar("Cradle beam", wing(-1.86, 0.72), wing(1.86, 0.72), 0.14)
    kit.extrude("Keel and tail", [(-0.32, 0.87), (0, 1.51), (0.32, 0.87), (0.14, -1.08),
                                 (0.66, -2.29), (0, -1.9), (-0.66, -2.29), (-0.14, -1.08)],
                0.37, wing(0, 0), "pine", bevel=SMALL_BEVEL, rotation=(pitch, 0, 0))
    flat(kit.ring("Sun crest", 0.56, 0.37, 0.24, (0, 0.11, 6.65), "stone_dressed",
                  segments=12, rotation=(math.pi / 2 + pitch, 0, 0)))
    flat(kit.cylinder("Kestrel beak", 0.34, 0.9, (0, 0.39, 6.65), "clay", segments=6,
                      radius_top=0.035, rotation=(-math.pi / 2, 0, 0)))
    kit.export_asset("ow_skytrail_kiteport", triangle_budget=3600, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def check_lod_limits(kit):
    for record in kit.records:
        lod = record["variants"]["lod1"]["triangle_count"]
        if lod > LOD_LIMIT * record["triangle_count"]:
            raise RuntimeError(f"{record['name']}: LOD1 {lod} exceeds {LOD_LIMIT:.0%} of {record['triangle_count']}")


def srgb_to_linear(channel):
    return channel / 12.92 if channel <= 0.04045 else ((channel + 0.055) / 1.055) ** 2.4


def render_preview(path):
    """Workbench preview of the kit side by side (after the .blend is saved; never written back to it)."""
    # The camera looks down -Y at the props' fronts, so +X is screen left: list them left to right.
    offsets = {"watchtower": (6.3, 0), "ruined_arch": (0.5, -0.7), "bridge_segment": (-6.3, 2.5),
               "sun_needle": (-3.0, -1), "pathfinder_tent": (3.2, 3.1), "campfire": (0.2, 4.3),
               "high_pass": (-7, -24), "ow_stone_aqueduct_span": (0.4, -13),
               "ow_windcrest_signal_beacon": (12, -8), "ow_wayfarer_covered_shrine": (-13.8, 1.8),
               "ow_skytrail_kiteport": (-14.3, -11.2)}
    for name, (x, y) in offsets.items():
        for obj in bpy.data.collections[name].objects:
            obj.location.x += x
            obj.location.y += y
    # Show the MTL colours as authored sRGB in the viewport shading.
    for mat in bpy.data.materials:
        mat.diffuse_color = (*(srgb_to_linear(c) for c in mat.diffuse_color[:3]), 1.0)

    ground_mesh = bpy.data.meshes.new("Preview ground")
    ground_mesh.from_pydata([(-60, -40, 0), (60, -40, 0), (60, 40, 0), (-60, 40, 0)], [], [(0, 1, 2, 3)])
    ground = bpy.data.objects.new("Preview ground", ground_mesh)
    ground_mat = bpy.data.materials.new("Preview_ground")
    ground_mat.diffuse_color = (0.31, 0.38, 0.25, 1.0)
    ground_mesh.materials.append(ground_mat)
    bpy.context.scene.collection.objects.link(ground)

    camera_data = bpy.data.cameras.new("Preview camera")
    camera_data.lens = 35
    camera = bpy.data.objects.new("Preview camera", camera_data)
    bpy.context.scene.collection.objects.link(camera)
    camera.location = (1, 33.0, 17.5)
    camera.rotation_euler = ((Vector((-1.7, -8, 3.4)) - camera.location).to_track_quat("-Z", "Y").to_euler())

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
    scene.view_settings.exposure = 1.34
    shading = scene.display.shading
    shading.light = "STUDIO"
    shading.studiolight_rotate_z = 0.0
    shading.color_type = "MATERIAL"
    shading.show_shadows = True
    shading.shadow_intensity = 0.35
    shading.show_cavity = False  # screen-space cavity adds per-pixel noise and doubles the PNG size
    shading.background_type = "VIEWPORT"
    shading.background_color = (0.23, 0.32, 0.38)
    scene.display.light_direction = (0.45, 0.35, 0.82)
    scene.render.filepath = str(path)
    bpy.ops.render.render(write_still=True)
    if not path.is_file():
        raise RuntimeError(f"Workbench preview was not written to {path}")


def main():
    args = spark_kit.parse_args()
    kit = spark_kit.Kit(args.repo, "SparkGameOpenWorld", __file__, PALETTE, short="OpenWorld")
    kit.blend_path = kit.art_dir / "openworld_kit.blend"
    provenance_path = kit.art_dir / "provenance.json"
    previous = json.loads(provenance_path.read_text(encoding="utf-8")) if provenance_path.is_file() else {}
    for build in (watchtower, bridge_segment, ruined_arch, sun_needle, pathfinder_tent, campfire, high_pass,
                  ow_stone_aqueduct_span, ow_windcrest_signal_beacon, ow_wayfarer_covered_shrine,
                  ow_skytrail_kiteport):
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
    preview = kit.art_dir / "preview.png"
    unchanged = all(previous.get(key, {}).get(field) == current[key][field]
                    for key, field in (("blend", "scene_sha256"), ("author_script", "sha256")))
    if not (unchanged and preview.is_file()):
        render_preview(preview)


main()
