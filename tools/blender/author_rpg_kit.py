"""Author the SparkGameRPG "Village & Dungeon" kit with Blender 5.2.1 LTS; Spark Open License 1.0.

Art direction (owner-approved): a storybook village by day and a torch-lit dungeon by night. Rounded
timber, thatch overhangs, iron bands and hand-hewn stone. Every MTL diffuse is one of four exact palette
colours (village timber #7A4A28, thatch #C9A55A, slate #4A5058, torch flame #E8752A); shades differ only by
roughness and metalness (iron and brass are metallic slate and flame). Faceted flat shading, 2-4 cm
chamfers on hard edges, no texture maps.

Props face Blender +Y, which the kit export (forward_axis='Z') writes as OBJ +Z. The pivot is the
ground-contact centre (Blender z = 0); the wall sconce's pivot is the bottom of its wall plate, with the
wall at Blender y = 0 (OBJ z = 0) and the sconce reaching out along +Z. RPGWorldSetup streams the kit with
the areas where each prop belongs (see Art/Blender/SparkGameRPG/README.md).

Run (the Workbench preview needs an OpenGL context; on a display-less Linux host wrap Blender in xvfb-run):
  PYTHONHOME=/usr xvfb-run -a blender -b --factory-startup --python-exit-code 1 \
    --python tools/blender/author_rpg_kit.py -- --repo .
  python3 tools/blender/validate_kit.py Art/Blender/SparkGameRPG/provenance.json
"""
import math
from pathlib import Path
import random
import sys

import bmesh
import bpy

sys.path.insert(0, str(Path(__file__).resolve().parent))
import spark_kit  # noqa: E402


def hex_rgb(value):
    """#RRGGBB as the 0-1 triple written verbatim to the MTL Kd line."""
    return tuple(round(int(value[i:i + 2], 16) / 255.0, 6) for i in (1, 3, 5))


TIMBER = hex_rgb("#7A4A28")
THATCH = hex_rgb("#C9A55A")
SLATE = hex_rgb("#4A5058")
FLAME = hex_rgb("#E8752A")

PALETTE = {
    "timber": (TIMBER, 0.78, 0.0),        # rounded village timber
    "endgrain": (TIMBER, 0.92, 0.0),      # sawn end grain and rough planks
    "thatch": (THATCH, 0.96, 0.0),        # thatch, rope, parchment
    "stone": (SLATE, 0.9, 0.0),           # hand-hewn slate stone
    "water": (SLATE, 0.08, 0.2),          # still well water
    "iron": (SLATE, 0.42, 0.8),           # blackened iron bands and brackets
    "brass": (FLAME, 0.35, 0.85),         # chest lock and fittings
    "flame": (FLAME, 1.0, 0.0),           # torch flame and wax seal
}

BEVEL = 0.03          # default chamfer on hard edges (art direction: 2-4 cm)
SMALL_BEVEL = 0.02    # slender members, boards and bands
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


def gable_roof(kit, prefix, span, length, ridge_z, pitch, thickness, cap_radius, eave_radius=0.0, mat="thatch",
               bevel=0.04):
    """Two rounded-edge slabs meeting over a ridge along X, closed by a round ridge roll of cap_radius.

    eave_radius > 0 adds a round thatch roll along each eave, the thick storybook overhang.

    Each slab covers span/2 of the plan depth (Y); the roll tops out at ridge_z + thickness / 2 + cap_radius.
    """
    half = span / 2
    slope = half / math.cos(pitch)
    for side, sign in (("front", 1), ("back", -1)):
        # Slab centre sits halfway down the slope, pushed out along its normal by half the thickness.
        normal_y, normal_z = sign * math.sin(pitch), math.cos(pitch)
        centre = (0.0, sign * half / 2 + normal_y * thickness / 2,
                  ridge_z - half / 2 * math.tan(pitch) + normal_z * thickness / 2)
        kit.box(f"{prefix} {side}", (length, slope, thickness), centre, mat, bevel=bevel, bevel_segments=2,
                rotation=(-sign * pitch, 0, 0))
    flat(kit.cylinder(f"{prefix} ridge roll", cap_radius, length + 0.04, (0, 0, ridge_z + thickness / 2), mat,
                      segments=6, rotation=(0, math.pi / 2, 0)))
    if eave_radius > 0:
        for side, sign in (("front", 1), ("back", -1)):
            flat(kit.cylinder(f"{prefix} eave roll {side}", eave_radius, length + 0.02,
                              (0, sign * half, ridge_z - half * math.tan(pitch) + thickness / 2), mat, segments=6,
                              rotation=(0, math.pi / 2, 0)))


def village_well(kit):
    """Village well: 1.6 m hand-hewn stone ring, timber windlass and a thatched gable roof topping out at 2.4 m."""
    rng = random.Random(5101)
    courses, blocks, course_height, radius = 2, 9, 0.33, 0.68
    for course in range(courses):
        for index in range(blocks):
            angle = 2 * math.pi * (index + 0.5 * course) / blocks + rng.uniform(-0.03, 0.03)
            width = 2 * math.pi * radius / blocks - 0.03
            z = course_height * course + (course_height - 0.02) / 2
            kit.box(f"Wall stone {course + 1}.{index + 1}", (width, 0.2 + rng.uniform(-0.01, 0.02),
                                                               course_height - 0.02),
                    (radius * math.cos(angle), radius * math.sin(angle), z),
                    "stone", bevel=BEVEL, rotation=(0, 0, angle - math.pi / 2 + rng.uniform(-0.04, 0.04)))
    chamfer(kit.ring("Coping", 0.8, 0.56, 0.1, (0, 0, 0.71), "stone", segments=10))
    flat(kit.cylinder("Water", 0.58, 0.04, (0, 0, 0.42), "water", segments=10))

    # Timber uprights on the coping carry a ridge beam and the windlass.
    for side, sx in (("L", -1), ("R", 1)):
        chamfer(kit.cylinder(f"Post {side}", 0.07, 1.62, (sx * 0.68, 0, 1.47), "timber", segments=8))
        kit.extrude(f"Gable {side}", [(-0.5, 0.0), (0.5, 0.0), (0.0, 0.42)], 0.06, (sx * 0.68, 0, 1.86), "timber",
                    bevel=SMALL_BEVEL, rotation=(0, 0, math.pi / 2))
    kit.box("Ridge beam", (1.9, 0.12, 0.12), (0, 0, 2.2), "timber", bevel=BEVEL)
    flat(kit.cylinder("Windlass axle", 0.045, 1.46, (0.04, 0, 1.4), "timber", segments=8,
                      rotation=(0, math.pi / 2, 0)))
    flat(kit.cylinder("Rope drum", 0.09, 0.42, (0, 0, 1.4), "thatch", segments=8, rotation=(0, math.pi / 2, 0)))
    kit.box("Crank arm", (0.04, 0.05, 0.26), (0.79, 0, 1.3), "iron", bevel=SMALL_BEVEL)
    flat(kit.cylinder("Crank handle", 0.025, 0.16, (0.85, 0, 1.19), "timber", segments=6,
                      rotation=(0, math.pi / 2, 0)))
    flat(kit.cylinder("Rope", 0.014, 0.38, (0, -0.06, 1.13), "thatch", segments=6))

    # Bucket hanging just above the coping, bound with an iron band.
    chamfer(kit.cylinder("Bucket", 0.12, 0.2, (0, -0.06, 0.84), "timber", segments=10, radius_top=0.145))
    flat(kit.ring("Bucket band", 0.148, 0.12, 0.03, (0, -0.06, 0.9), "iron", segments=10))

    # Thatch gable roof with rounded overhangs, ridge along X.
    gable_roof(kit, "Thatch", span=1.9, length=2.0, ridge_z=2.29, pitch=math.radians(38), thickness=0.12,
               cap_radius=0.06, eave_radius=0.08)
    # Layered roof courses and pegged braces read clearly from the plaza camera.
    pitch = math.radians(38)
    for side in (-1, 1):
        for course in range(3):
            y = side * (0.22 + 0.29 * course)
            kit.box(f"Thatch course {side}.{course}", (1.96, 0.055, 0.035),
                    (0, y, 2.29 - abs(y) * math.tan(pitch) + 0.17), "thatch",
                    rotation=(-side * pitch, 0, 0))
        kit.box(f"Windlass brace {side}", (0.065, 0.065, 0.4),
                (side * 0.55, 0, 1.9), "timber", bevel=0.012, rotation=(0, side * 0.6, 0))
    flat(kit.torus("Bucket handle", 0.105, 0.012, (0, -0.06, 1.0), "iron",
                   major_segments=8, minor_segments=4, rotation=(math.pi / 2, 0, 0)))
    kit.export_asset("village_well", triangle_budget=2200, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def quest_signpost(kit):
    """2.1 m quest signpost: stone footing, iron-banded timber post, three arrow boards, notice and thatch cap."""
    kit.box("Footing", (0.4, 0.4, 0.18), (0, 0, 0.09), "stone", bevel=BEVEL)
    chamfer(kit.cylinder("Post", 0.07, 1.86, (0, 0, 1.11), "timber", segments=8))
    flat(kit.ring("Post band", 0.078, 0.066, 0.05, (0, 0, 0.24), "iron", segments=8))

    arrow = [(-0.34, -0.08), (0.24, -0.08), (0.36, 0.0), (0.24, 0.08), (-0.34, 0.08)]
    for index, (height, yaw, flip) in enumerate(((1.82, 0.25, 1), (1.6, -0.35, -1), (1.38, 0.9, 1))):
        board = [(flip * x, z) for x, z in arrow]
        if flip < 0:
            board.reverse()
        kit.extrude(f"Arrow board {index + 1}", board, 0.05,
                    (flip * 0.3 * math.cos(yaw), flip * 0.3 * math.sin(yaw), height), "timber",
                    bevel=SMALL_BEVEL, rotation=(0, 0, yaw))

    # Quest notice facing the road (+Y): timber board, parchment and a flame-orange wax seal.
    kit.box("Notice board", (0.38, 0.04, 0.3), (0, 0.09, 1.02), "timber", bevel=SMALL_BEVEL)
    kit.box("Parchment", (0.28, 0.012, 0.22), (0, 0.114, 1.02), "thatch")
    flat(kit.cylinder("Wax seal", 0.03, 0.02, (0.07, 0.124, 0.95), "flame", segments=8,
                      rotation=(math.pi / 2, 0, 0)))

    gable_roof(kit, "Cap", span=0.32, length=0.26, ridge_z=2.02, pitch=math.radians(35), thickness=0.06,
               cap_radius=0.03, bevel=SMALL_BEVEL)
    for row in range(3):
        kit.box(f"Notice ink line {row}", (0.18 - row * 0.035, 0.004, 0.008),
                (-0.015, 0.122, 1.075 - row * 0.04), "iron")
    kit.export_asset("quest_signpost", triangle_budget=700, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def treasure_chest(kit):
    """0.9 x 0.6 x 0.6 m treasure chest: plank body, rounded lid, iron bands and handles, brass lock."""
    kit.box("Body", (0.84, 0.56, 0.3), (0, 0, 0.15), "timber", bevel=BEVEL)
    lid = [(0.28 * math.cos(math.pi * i / 8), 0.28 * math.sin(math.pi * i / 8)) for i in range(9)]
    chamfer(kit.extrude("Lid", lid, 0.84, (0, 0, 0.3), "endgrain", rotation=(0, 0, math.pi / 2)))
    kit.box("Lid seam", (0.86, 0.58, 0.03), (0, 0, 0.3), "iron", bevel=0.01)

    for side, x in (("L", -0.27), ("R", 0.27)):
        chamfer(kit.arch(f"Band {side}", 0.28, 0.3, 0.05, (x, 0, 0.3), "iron", segments=8, leg_height=0.29,
                         rotation=(0, 0, math.pi / 2)), width=0.008)
        flat(kit.ring(f"Handle {side}", 0.06, 0.045, 0.018, (math.copysign(0.435, x), 0, 0.2), "iron", segments=8,
                      rotation=(0, math.pi / 2, 0)))
    for index, (sx, sy) in enumerate(((1, 1), (-1, 1), (-1, -1), (1, -1))):
        kit.box(f"Foot {index + 1}", (0.1, 0.1, 0.03), (sx * 0.37, sy * 0.23, 0.015), "iron", bevel=0.01)

    kit.box("Lock plate", (0.13, 0.024, 0.15), (0, 0.29, 0.29), "brass", bevel=SMALL_BEVEL)
    flat(kit.cylinder("Keyhole boss", 0.022, 0.012, (0, 0.305, 0.27), "iron", segments=8,
                      rotation=(math.pi / 2, 0, 0)))
    for side in (-1, 1):
        for row in range(3):
            kit.box(f"Plank seam {side}.{row}", (0.7, 0.012, 0.009),
                    (0, side * 0.283, 0.075 + row * 0.075), "endgrain")
        for x in (-0.27, 0.27):
            flat(ordered_sphere(kit, f"Band rivet {side}.{x}", 0.018, (x, side * 0.293, 0.17), "brass",
                            segments=6, ring_count=4, scale=(1, 0.45, 1)))
    kit.export_asset("treasure_chest", triangle_budget=1500, lod_ratio=LOD_RATIO, collision="box",
                     collision_cap=COLLISION_CAP)


def wall_sconce(kit):
    """0.6 m wall torch sconce: iron wall plate and bracket, cup, pitch-wrapped timber torch, flame."""
    kit.box("Wall plate", (0.12, 0.02, 0.28), (0, 0.01, 0.18), "iron", bevel=SMALL_BEVEL)
    chamfer(kit.cylinder("Plate finial", 0.03, 0.06, (0, 0.025, 0.03), "iron", segments=6, radius_top=0.012),
            width=0.006)
    kit.box("Bracket arm", (0.04, 0.2, 0.04), (0, 0.11, 0.2), "iron", bevel=0.012,
            rotation=(math.radians(18), 0, 0))
    chamfer(kit.cylinder("Cup", 0.04, 0.09, (0, 0.2, 0.27), "iron", segments=8, radius_top=0.068), width=0.01)
    flat(kit.ring("Cup collar", 0.074, 0.06, 0.02, (0, 0.2, 0.31), "iron", segments=8))
    chamfer(kit.cylinder("Torch", 0.026, 0.34, (0, 0.21, 0.34), "timber", segments=6,
                         rotation=(math.radians(-8), 0, 0)), width=0.008)
    flat(kit.cylinder("Pitch wrap", 0.04, 0.07, (0, 0.225, 0.49), "thatch", segments=6, radius_top=0.046,
                      rotation=(math.radians(-8), 0, 0)))
    flat(kit.cylinder("Flame", 0.052, 0.12, (0, 0.23, 0.54), "flame", segments=6, radius_top=0.0))
    flat(kit.cylinder("Flame tongue", 0.03, 0.08, (0.02, 0.24, 0.52), "flame", segments=5, radius_top=0.0,
                      rotation=(0.2, -0.35, 0.4)))
    flat(kit.torus("Basket rim", 0.058, 0.009, (0, 0.225, 0.48), "iron",
                   major_segments=8, minor_segments=4))
    for z in (0.09, 0.27):
        flat(kit.cylinder(f"Wall rivet {z}", 0.015, 0.016, (0, 0.03, z), "brass", segments=6,
                          rotation=(math.pi / 2, 0, 0)))
    kit.export_asset("wall_sconce", triangle_budget=500, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def barrel(kit):
    """0.9 m bellied barrel: faceted staves in three rings, iron hoops, end-grain head with a bung."""
    flat(kit.cylinder("Staves low", 0.3, 0.3, (0, 0, 0.15), "timber", segments=12, radius_top=0.36))
    flat(kit.cylinder("Staves belly", 0.36, 0.3, (0, 0, 0.45), "timber", segments=12))
    flat(kit.cylinder("Staves high", 0.36, 0.26, (0, 0, 0.73), "timber", segments=12, radius_top=0.3))
    for index, (z, inner) in enumerate(((0.07, 0.3), (0.27, 0.35), (0.63, 0.35), (0.83, 0.3))):
        flat(kit.ring(f"Hoop {index + 1}", inner + 0.022, inner, 0.035, (0, 0, z), "iron", segments=12))
    # The head stands 2.5 cm proud of the stave tops (0.86 m) and the bung 1 cm proud of the head, so
    # neither is buried in the staves nor coplanar with another top face.
    chamfer(kit.cylinder("Head", 0.285, 0.03, (0, 0, 0.87), "endgrain", segments=12), width=0.01)
    flat(kit.cylinder("Bung", 0.03, 0.02, (0.14, 0.08, 0.885), "endgrain", segments=6))
    for index in range(12):
        angle = 2 * math.pi * index / 12
        kit.box(f"Stave seam {index}", (0.008, 0.009, 0.26),
                (0.36 * math.cos(angle), 0.36 * math.sin(angle), 0.45), "endgrain",
                rotation=(0, 0, angle))
    kit.export_asset("barrel", triangle_budget=800, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def dungeon_arch(kit):
    """Hand-cut crypt doorway with staggered voussoirs, recessed trim and crest."""
    rng = random.Random(5106)
    for side in (-1, 1):
        kit.box(f"Arch footing {side}", (0.74, 0.9, 0.18), (side * 1.18, 0, 0.09), "stone", bevel=BEVEL)
        for row in range(5):
            kit.box(f"Pier stone {side}.{row}", (0.51, 0.68, 0.365),
                    (side * 1.18, rng.uniform(-0.012, 0.012), 0.18 + 0.38 * (row + 0.5)),
                    "stone", bevel=BEVEL, rotation=(0, 0, rng.uniform(-0.015, 0.015)))
        kit.box(f"Pier impost {side}", (0.69, 0.8, 0.14), (side * 1.18, 0, 2.08), "stone", bevel=BEVEL)
    kit.arch("Vault rear lining", 0.92, 1.4, 0.64, (0, 0, 2.1), "stone", segments=12)
    kit.arch("Vault front moulding", 0.9, 0.99, 0.08, (0, 0.38, 2.1), "iron", segments=12)
    for index in range(11):
        angle = math.pi * (index + 0.5) / 11
        kit.box(f"Arch voussoir {index}", (0.31, 0.76, 0.32),
                (1.16 * math.cos(angle), 0.0, 2.1 + 1.16 * math.sin(angle)),
                "stone", bevel=0.022, rotation=(0, math.pi / 2 - angle, 0))
    crest = [(-0.18, 0.0), (0, -0.13), (0.18, 0.0), (0.18, 0.32), (-0.18, 0.32)]
    kit.extrude("Village crest", crest, 0.07, (0, 0.44, 2.91), "brass", bevel=0.015)
    kit.box("Crest rune", (0.045, 0.015, 0.23), (0, 0.485, 3.04), "iron")
    kit.export_asset("dungeon_arch", triangle_budget=2400, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def hearth_brazier(kit):
    """Broad stone plinth, turned iron bowl, basket fingers and layered flames."""
    kit.box("Brazier plinth", (0.7, 0.7, 0.12), (0, 0, 0.06), "stone", bevel=BEVEL)
    flat(kit.lathe("Turned brazier stem", [(0.22, 0.12), (0.22, 0.19), (0.12, 0.23),
                   (0.1, 0.58), (0.21, 0.64), (0.32, 0.73), (0.34, 0.83), (0.28, 0.84)],
                   (0, 0, 0), "iron", segments=12))
    flat(kit.torus("Bowl rim", 0.31, 0.025, (0, 0, 0.83), "brass",
                   major_segments=12, minor_segments=4))
    for index in range(6):
        angle = index * math.pi / 3
        x, y = 0.29 * math.cos(angle), 0.29 * math.sin(angle)
        kit.box(f"Basket finger {index}", (0.04, 0.04, 0.22), (x, y, 0.9), "iron", bevel=0.01)
        flat(kit.cylinder(f"Flame {index}", 0.09, 0.3 + 0.08 * (index % 2),
                          (x * 0.5, y * 0.5, 0.97), "flame", segments=5, radius_top=0.006))
    flat(ordered_sphere(kit, "Coal bed", 0.25, (0, 0, 0.85), "flame", segments=10, ring_count=5,
                    scale=(1, 1, 0.35)))
    kit.export_asset("hearth_brazier", triangle_budget=1400, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def oath_altar(kit):
    """Storybook oath altar with book, candles and a carved sun medallion."""
    kit.box("Altar stair", (1.9, 1.2, 0.14), (0, 0, 0.07), "stone", bevel=BEVEL)
    kit.box("Altar base", (1.5, 0.92, 0.13), (0, 0, 0.205), "stone", bevel=BEVEL)
    for side in (-1, 1):
        flat(kit.lathe(f"Altar column {side}", [(0.2, 0.27), (0.2, 0.35), (0.14, 0.4),
                       (0.14, 0.72), (0.22, 0.8)], (side * 0.54, 0, 0), "stone", segments=8))
    kit.box("Altar apron", (1.33, 0.6, 0.35), (0, 0, 0.6), "stone", bevel=BEVEL)
    kit.box("Altar mensa", (1.7, 0.97, 0.18), (0, 0, 0.87), "stone", bevel=BEVEL)
    flat(kit.torus("Sun medallion", 0.15, 0.025, (0, 0.32, 0.59), "brass",
                   major_segments=12, minor_segments=4, rotation=(math.pi / 2, 0, 0)))
    for angle in (0, math.pi / 3, -math.pi / 3):
        kit.box(f"Sun ray {angle}", (0.035, 0.025, 0.21), (0, 0.34, 0.59), "brass", rotation=(0, angle, 0))
    kit.box("Book cover", (0.52, 0.4, 0.05), (0, 0.03, 1.0), "timber", bevel=0.012)
    for side in (-1, 1):
        kit.box(f"Book pages {side}", (0.23, 0.36, 0.045), (side * 0.125, 0.03, 1.04),
                "thatch", rotation=(0, side * 0.12, 0))
        flat(kit.cylinder(f"Candle {side}", 0.045, 0.24, (side * 0.62, 0, 1.08), "thatch", segments=8))
        flat(kit.cylinder(f"Candle flame {side}", 0.035, 0.1, (side * 0.62, 0, 1.25),
                          "flame", segments=6, radius_top=0.004))
    kit.export_asset("oath_altar", triangle_budget=2000, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def village_cottage(kit):
    """Thatched timber house with a crooked stone chimney, porch and leaded shutters."""
    rng = random.Random(5109)
    kit.box("Cottage footing", (3.18, 2.9, 0.18), (0, 0, 0.09), "stone", bevel=BEVEL)
    kit.box("Limewashed infill", (2.94, 2.62, 1.9), (0, 0, 1.13), "thatch", bevel=BEVEL)
    for side in (-1, 1):
        for end in (-1, 1):
            kit.box(f"Corner post {side}.{end}", (0.16, 0.16, 2.05),
                    (side * 1.43, end * 1.28, 1.205), "timber", bevel=0.02)
        kit.box(f"Long wall sill {side}", (3.02, 0.12, 0.15), (0, side * 1.3, 0.33),
                "timber", bevel=0.016)
        kit.box(f"Long wall plate {side}", (3.12, 0.14, 0.15), (0, side * 1.3, 2.06),
                "timber", bevel=0.016)
        kit.extrude(f"Gable infill {side}", [(-1.3, 0), (1.3, 0), (0, 1.17)], 0.1,
                    (side * 1.46, 0, 2.11), "thatch", rotation=(0, 0, (math.pi / 2)))
        kit.box(f"Front diagonal brace {side}", (0.1, 0.12, 0.72),
                (side * 1.18, 1.36, 1.83), "timber", bevel=0.012, rotation=(0, side * 0.55, 0))
    gable_roof(kit, "Cottage thatch", span=3.3, length=3.44, ridge_z=3.32,
               pitch=math.radians(41), thickness=0.14, cap_radius=0.08, eave_radius=0.1)
    for side in (-1, 1):
        for row in range(5):
            y = side * (0.2 + 0.3 * row)
            for bundle in range(6):
                x = -1.415 + bundle * 0.565
                kit.box(f"Cottage thatch bundle {side}.{row}.{bundle}", (0.55, 0.26, 0.045),
                        (x, y, 3.32 - abs(y) * math.tan(math.radians(41)) + 0.2), "thatch",
                        rotation=(-side * math.radians(41), 0, 0))
    kit.extrude("Oak arched door", [(-0.34, 0), (0.34, 0), (0.34, 1.08), (0.24, 1.3),
                (0, 1.4), (-0.24, 1.3), (-0.34, 1.08)], 0.08, (0, 1.35, 0.18), "timber")
    kit.arch("Door stone surround", 0.37, 0.48, 0.15, (0, 1.34, 1.25), "stone", segments=8,
             leg_height=1.07)
    kit.box("Door threshold", (1.1, 0.5, 0.12), (0, 1.56, 0.06), "stone", bevel=BEVEL)
    for x in (-0.2, 0, 0.2):
        kit.box(f"Door plank {x}", (0.012, 0.015, 1.02), (x, 1.398, 0.75), "endgrain")
    flat(kit.torus("Door ring", 0.065, 0.012, (0.22, 1.415, 0.86), "brass",
                   major_segments=8, minor_segments=4, rotation=((math.pi / 2), 0, 0)))
    for side in (-1, 1):
        x = side * 0.98
        kit.box(f"Window recess {side}", (0.53, 0.05, 0.57), (x, 1.34, 1.25), "iron")
        for cross in (-1, 1):
            kit.box(f"Shutter {side}.{cross}", (0.19, 0.07, 0.63), (x + cross * 0.38, 1.39, 1.25),
                    "timber", bevel=0.014, rotation=(0, 0, cross * 0.15))
        kit.box(f"Window sill {side}", (0.68, 0.24, 0.08), (x, 1.42, 0.94), "timber", bevel=0.014)
        kit.box(f"Window mullion {side}", (0.035, 0.04, 0.57), (x, 1.38, 1.25), "brass")
        kit.box(f"Window transom {side}", (0.5, 0.04, 0.035), (x, 1.38, 1.25), "brass")
    for course in range(6):
        kit.box(f"Crooked chimney stone {course}", (0.43, 0.46, 0.25),
                (-0.93 + rng.uniform(-0.02, 0.02), -0.34, 2.14 + course * 0.245),
                "stone", bevel=BEVEL, rotation=(0, 0, rng.uniform(-0.045, 0.045)))
    kit.box("Chimney cap", (0.56, 0.58, 0.12), (-0.93, -0.34, 3.56), "stone", bevel=BEVEL)
    kit.box("Chimney soot", (0.35, 0.37, 0.015), (-0.93, -0.34, 3.6275), "iron")
    kit.export_asset("village_cottage", triangle_budget=3200, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def citadel_gatehouse(kit):
    """A raised portcullis under a timber fighting gallery, flanked by crenellated keeps."""
    for sign in (-1, 1):
        x = 3.3 * sign
        kit.box("Keep footing", (3.26, 3.18, 0.48), (x, 0, 0.24), "stone", BEVEL)
        kit.box("Ashlar core", (2.72, 2.68, 6.18), (x, 0, 3.54), "stone", BEVEL)
        for z, width in ((0.66, 3.04), (3.22, 2.92), (6.38, 3.02), (6.68, 3.32)):
            kit.box("String course", (width, width, 0.24), (x, 0, z), "stone", BEVEL)
        for side in (-1, 1):
            # Battered buttresses widen at the base and drain away from the wall.
            kit.extrude("Battered pier", [(-0.36, 0), (0.36, 0), (0.26, 3.0), (0.18, 5.9), (-0.25, 5.9)],
                        0.54, (x + side * 1.08, 1.38, 0), "stone", BEVEL, rotation=(0, 0, math.pi / 2))
            for j in range(3):
                kit.box("Merlon", (0.78, 0.56, 0.83), (x + (j - 1) * 1.24, 1.34 * side, 7.18), "stone", BEVEL)
            kit.box("Side merlon", (0.56, 0.84, 0.83), (x + side * 1.34, 0, 7.18), "stone", BEVEL)
        kit.arch("Arrow loop surround", 0.18, 0.34, 0.18, (x, 1.36, 5.57), "stone", 8, leg_height=1.2)
        kit.box("Lit embrasure", (0.35, 0.08, 1.25), (x, 1.36, 5.0), "thatch")
        kit.box("Mullion", (0.08, 0.12, 1.26), (x, 1.40, 5.0), "timber")
        kit.box("Sconce arm", (0.16, 0.75, 0.16), (x, 1.64, 2.12), "iron", SMALL_BEVEL)
        flat(kit.cylinder("Lantern", 0.245, 0.56, (x, 1.87, 2.48), "flame", 6))
        for z, r in ((2.20, 0.27), (2.78, 0.32)):
            flat(kit.cylinder("Lantern cap", r, 0.16, (x, 1.87, z), "brass", 6, radius_top=0.14))
        for dx in (-0.18, 0.18):
            kit.box("Lantern stile", (0.052, 0.06, 0.56), (x + dx, 2.0, 2.48), "iron")
        flat(kit.cylinder("Parapet staff", 0.055, 1.88, (x, 0, 7.64), "timber", 8))
        kit.extrude("Forked pennon", [(0, 0), (1.26, -0.15), (0.93, 0.22), (1.44, 0.47), (0, 0.67)],
                    0.05, (x, 0, 7.83), "flame")
        kit.box("Pennon device", (0.26, 0.07, 0.26), (x + 0.36, 0, 8.12), "thatch", rotation=(0, math.pi / 4, 0))

    kit.arch("Gate vault", 1.79, 2.25, 1.82, (0, 0, 2.42), "stone", 18, leg_height=2.42)
    for i in range(13):
        start, end = math.pi * (i + 0.025) / 13, math.pi * (i + 0.975) / 13
        crown = i == 6
        outer = 2.52 if crown else 2.31
        wedge = [(r * math.cos(a), r * math.sin(a)) for a, r in
                 ((start, 1.77), (start, outer), (end, outer), (end, 1.77))]
        kit.extrude("Keystone" if crown else "Voussoir", wedge, 0.29 if crown else 0.18,
                    (0, 0.96, 2.42), "brass" if crown else "stone", SMALL_BEVEL)
    for i in range(-5, 6):
        x = 0.31 * i
        kit.box("Portcullis bar", (0.085, 0.12, 1.92), (x, 0.45, 3.78), "iron")
        flat(kit.cylinder("Portcullis tooth", 0.012, 0.31, (x, 0.45, 2.68), "iron", 4, radius_top=0.12))
    for z in (3.04, 3.65):
        kit.box("Gate strap", (3.48 if z < 3.5 else 2.94, 0.14, 0.11), (0, 0.5, z), "timber")
    for side in (-1, 1):
        kit.extrude("Walk corbel", [(-0.19, 0), (0.19, 0), (0.19, 0.74), (-0.82, 0.74)],
                    0.28, (side * 1.82, 0.74, 3.97), "timber", SMALL_BEVEL, rotation=(0, 0, -math.pi / 2))
    for i in range(-3, 4):
        kit.box("Walk plank", (0.56, 2.85, 0.19), (i * 0.58, 0, 4.79), "endgrain", SMALL_BEVEL)
    for side in (-1, 1):
        kit.box("Gallery rail", (4.2, 0.18, 0.17), (0, 1.29 * side, 5.8), "timber", SMALL_BEVEL)
        for x in (-1.7, -0.56, 0.56, 1.7):
            kit.box("Baluster", (0.14, 0.15, 1.09), (x, 1.29 * side, 5.33), "timber", SMALL_BEVEL)
    kit.extrude("Sun shield", [(-0.51, 0.5), (0.51, 0.5), (0.44, -0.18), (0, -0.62), (-0.44, -0.18)],
                0.12, (0, 1.44, 5.35), "thatch", SMALL_BEVEL)
    flat(kit.cylinder("Shield boss", 0.27, 0.14, (0, 1.54, 5.39), "brass", 8, rotation=(math.pi / 2, 0, 0)))
    kit.export_asset("rpg_citadel_gatehouse", triangle_budget=5200, lod_ratio=LOD_RATIO, collision_cap=COLLISION_CAP)


def sunspire_gazebo(kit):
    """Open octagonal sun temple. A stepped copper cupola echoes the rings on the altar."""
    for r, h, z, mat in ((2.73, 0.18, 0.09, "stone"), (2.48, 0.19, 0.275, "stone"),
                         (2.24, 0.16, 0.45, "thatch"), (2.34, 0.22, 3.39, "timber"),
                         (2.61, 0.16, 3.55, "brass")):
        chamfer(kit.cylinder("Octagon course", r, h, (0, 0, z), mat, 8))
    for i in range(8):
        a = (i + 0.5) * math.pi / 4
        x, y = 1.91 * math.cos(a), 1.91 * math.sin(a)
        flat(kit.cylinder("Tapered shaft", 0.205, 2.46, (x, y, 1.9), "stone", 8, radius_top=0.145))
        for z, r, h, mat in ((0.65, 0.32, 0.26, "stone"), (0.84, 0.245, 0.13, "brass"),
                              (3.01, 0.22, 0.16, "brass"), (3.20, 0.305, 0.23, "stone")):
            flat(kit.cylinder("Capital or base", r, h, (x, y, z), mat, 8))
        kit.arch("Scalloped arcade", 0.61, 0.77, 0.19,
                 (1.76 * math.cos(i * math.pi / 4), 1.76 * math.sin(i * math.pi / 4), 2.61),
                 "timber", 8, rotation=(0, 0, (i + 2) * math.pi / 4))
    # Successive frusta model just the dome above the cornice, leaving the inside clear.
    for low, high, z, top in ((2.54, 2.27, 3.63, 4.03), (2.27, 1.72, 4.03, 4.43),
                              (1.72, 1.04, 4.43, 4.71), (1.04, 0.32, 4.71, 4.86)):
        flat(kit.cylinder("Burnished copper", low, top - z, (0, 0, (z + top) / 2), "brass", 16, radius_top=high))
        flat(kit.ring("Standing seam", high + 0.047, high - 0.05, 0.07, (0, 0, top), "thatch", 16))
    flat(kit.cylinder("Roof pinnacle", 0.28, 0.82, (0, 0, 5.26), "brass", 8, radius_top=0.04))
    flat(kit.ring("Solar halo", 0.39, 0.31, 0.085, (0, 0, 5.52), "thatch", 16, rotation=(math.pi / 2, 0, 0)))
    for r, depth, z, mat in ((0.8, 0.15, 0.6, "stone"), (0.49, 0.67, 0.98, "timber"),
                             (0.69, 0.16, 1.38, "stone"), (0.47, 0.1, 1.51, "brass")):
        flat(kit.cylinder("Offering table", r, depth, (0, 0, z), mat, 8))
    flat(ordered_sphere(kit, "Sun pearl", 0.25, (0, 0, 1.75), "flame", segments=10, ring_count=6))
    kit.export_asset("rpg_sunspire_gazebo", triangle_budget=4000, lod_ratio=LOD_RATIO, collision_cap=COLLISION_CAP)


def blacksmith_forge_hearth(kit):
    """A working hearth with a treadle bellows, horn anvil and three unfinished swords."""
    kit.box("Firebrick base", (2.15, 1.42, 0.76), (0, -0.35, 0.38), "stone", BEVEL)
    kit.box("Fire shelf", (2.36, 1.67, 0.19), (0, -0.32, 0.84), "stone", BEVEL)
    kit.box("Back wall", (2.1, 0.26, 1.1), (0, -0.94, 1.44), "stone", BEVEL)
    for sign in (-1, 1):
        for z in (1.11, 1.46, 1.81):
            kit.box("Jamb block", (0.35, 1.31, 0.345), (0.88 * sign, -0.35, z), "stone", SMALL_BEVEL)
    kit.extrude("Smoke hood", [(-1.18, 0), (1.18, 0), (0.48, 0.83), (-0.48, 0.83)],
                1.48, (0, -0.35, 1.97), "stone", BEVEL)
    kit.box("Chimney", (0.95, 1.12, 0.95), (0, -0.43, 3.21), "stone", BEVEL)
    for z, width, depth in ((1.99, 2.48, 1.59), (2.83, 1.1, 1.22), (3.7, 1.21, 1.31)):
        kit.box("Smoke belt", (width, depth, 0.17), (0, -0.39, z), "timber", SMALL_BEVEL)
    for i in range(5):
        x = 0.28 * (i - 2)
        kit.box("Grate", (0.18, 1.14, 0.09), (x, -0.17, 0.98), "iron", SMALL_BEVEL)
        for j in range(3):
            h = 0.16 + 0.07 * ((3 * i + j) % 4)
            flat(kit.cylinder("Coals", 0.18, h, (x, -0.47 + 0.31 * j, 1.02 + h / 2),
                              "flame" if (i + j) % 3 else "thatch", 5, radius_top=0.10))
        flat(kit.cylinder("Flame tongue", 0.15, 0.69 - abs(x) * 0.57, (x, -0.28, 1.41),
                          "flame", 5, radius_top=0.012, rotation=(0, 0.23 * (-1) ** i, 0)))
    for x in (-2.18, -1.31):
        kit.box("Bellows trestle", (0.14, 0.69, 1.04), (x, -0.26, 0.52), "timber", SMALL_BEVEL)
    for j in range(5):
        kit.extrude("Bellows fold", [(-0.63, -0.088), (0.62, -0.04), (0.62, 0.04), (-0.63, 0.088)],
                    0.87 if j % 2 else 0.76, (-1.64, -0.26, 1.06 + j * 0.136),
                    "endgrain" if j % 2 else "thatch", SMALL_BEVEL, rotation=(0, 0.054 * j, 0))
    kit.box("Pump handle", (1.69, 0.145, 0.13), (-1.82, -0.26, 1.78), "timber", SMALL_BEVEL, rotation=(0, 0.24, 0))
    for x in (1.34, 2.28):
        kit.box("Rack upright", (0.14, 0.28, 1.84), (x, -0.32, 0.92), "timber", SMALL_BEVEL)
        kit.box("Rack foot", (0.23, 0.88, 0.13), (x, -0.32, 0.065), "endgrain", SMALL_BEVEL)
    for z in (0.47, 1.35):
        kit.box("Sword rail", (1.22, 0.13, 0.15), (1.81, -0.18, z), "timber", SMALL_BEVEL)
    for x in (1.52, 1.81, 2.1):
        kit.extrude("Blade", [(-0.072, 0), (0, -0.22), (0.072, 0), (0.087, 1.05), (-0.087, 1.05)],
                    0.05, (x, -0.077, 0.40), "iron")
        kit.box("Guard", (0.28, 0.14, 0.09), (x, -0.077, 1.47), "brass", SMALL_BEVEL)
        flat(kit.cylinder("Grip", 0.046, 0.32, (x, -0.077, 1.64), "endgrain", 6))
    flat(kit.cylinder("Stump", 0.44, 0.65, (0.65, 1.03, 0.325), "timber", 10, radius_top=0.37))
    flat(kit.ring("Hoop", 0.415, 0.35, 0.083, (0.65, 1.03, 0.52), "iron", 10))
    kit.extrude("Horn anvil", [(-0.34, 0), (0.34, 0), (0.17, 0.16), (0.19, 0.29), (0.46, 0.36),
                               (0.46, 0.51), (-0.76, 0.51), (-0.48, 0.36), (-0.18, 0.3), (-0.16, 0.15)],
                0.37, (0.65, 1.03, 0.65), "iron", SMALL_BEVEL)
    kit.box("Hot billet", (0.64, 0.12, 0.075), (0.66, 1.03, 1.19), "flame", 0.015, rotation=(0, 0, -0.24))
    kit.export_asset("rpg_blacksmith_forge_hearth", triangle_budget=3400, lod_ratio=LOD_RATIO,
                     collision_cap=COLLISION_CAP)


def harvest_windmill(kit):
    """Tapered slate mill with a timber gallery and four reefed, flame-tipped sails."""
    flat(kit.lathe("Battered mill tower", [(2.06, 0), (2.06, 0.24), (1.86, 0.38), (1.68, 2.48),
                                          (1.5, 2.78), (1.24, 5.94), (1.34, 6.08)],
                   (0, 0, 0), "stone", segments=12, rotation=(0, 0, math.pi / 12)))
    kit.box("Loading step", (1.78, 0.78, 0.2), (0, 2.0, 0.1), "stone", BEVEL)
    kit.extrude("Mill door", [(-0.58, 0), (0.58, 0), (0.58, 1.33), (0.41, 1.74),
                              (0, 1.91), (-0.41, 1.74), (-0.58, 1.33)],
                0.25, (0, 1.77, 0.2), "timber", SMALL_BEVEL)
    kit.arch("Dressed door arch", 0.56, 0.75, 0.38, (0, 1.77, 1.53), "thatch", segments=8, leg_height=1.33)
    for z in (0.54, 1.42):
        kit.box("Hinge strap", (1.06, 0.06, 0.11), (0, 1.91, z), "iron", 0.014)
    flat(kit.torus("Door pull", 0.1, 0.022, (-0.32, 1.96, 1.0), "brass", 10, 4, (math.pi / 2, 0, 0)))

    flat(kit.ring("Gallery deck", 2.43, 1.32, 0.22, (0, 0, 2.54), "timber", segments=12))
    flat(kit.ring("Handrail", 2.4, 2.25, 0.13, (0, 0, 3.5), "thatch", segments=12))
    for i in range(12):
        angle = math.tau * i / 12
        x, y = math.cos(angle), math.sin(angle)
        kit.box("Bracket", (0.17, 0.16, 1.06), (1.96*x, 1.96*y, 2.06), "timber", SMALL_BEVEL,
                rotation=(0, 0.8, angle))
        kit.box("Baluster", (0.14, 0.14, 0.96), (2.31*x, 2.31*y, 3.06), "timber", SMALL_BEVEL,
                rotation=(0, 0, angle))
        kit.box("Upper stave", (0.16, 0.16, 3.55), (1.41*x, 1.41*y, 4.38), "timber", SMALL_BEVEL,
                rotation=(0, -0.083, angle))
        if i % 2 == 0:
            bay = angle + math.pi / 12
            kit.box("Amber casement", (0.42, 0.1, 0.77), (1.33*math.cos(bay), 1.33*math.sin(bay), 4.7),
                    "flame", SMALL_BEVEL, rotation=(0, 0, bay - math.pi / 2))
    flat(kit.lathe("Mill cap", [(1.35, 5.86), (1.51, 5.98), (1.49, 6.65), (1.69, 6.73)],
                   (0, 0, 0), "timber", segments=12))
    flat(kit.lathe("Layered thatch", [(1.95, 6.66), (1.9, 6.82), (1.38, 7.2), (1.48, 7.2),
                                      (1.44, 7.33), (0.89, 7.72), (0.98, 7.72), (0.93, 7.85), (0.14, 8.36)],
                   (0, 0, 0), "thatch", segments=12))
    flat(kit.lathe("Roof spike", [(0.27, 8.23), (0.29, 8.37), (0.13, 8.51), (0.04, 8.89)],
                   (0, 0, 0), "brass", segments=8))

    # Keep the entire rotor in front of the handrail. The linen flares toward the tip,
    # with exposed cross-battens at the root so the negative spaces survive at a distance.
    hub = 6.21
    axle = (math.pi / 2, 0, 0)
    flat(kit.cylinder("Windshaft", 0.25, 1.66, (0, 2.02, hub), "iron", segments=10, rotation=axle))
    for blade in range(4):
        angle = math.radians(36 + 90 * blade)
        axis = (0, angle, 0)
        x, z = math.sin(angle), math.cos(angle)
        kit.box("Sail spar", (0.17, 0.17, 3.97), (1.99*x, 2.66, hub + 1.99*z), "timber", SMALL_BEVEL,
                rotation=axis)
        kit.extrude("Linen sail", [(0, 1.35), (0.66, 1.35), (1.0, 3.92), (0, 3.92)],
                    0.07, (0, 2.64, hub), "thatch", rotation=axis)
        kit.extrude("Dyed sail hem", [(0, 3.42), (0.94, 3.42), (0.99, 3.8), (0, 3.8)],
                    0.085, (0, 2.64, hub), "flame", rotation=axis)
        for j in range(7):
            radius = 0.91 + j * 0.5
            width = 0.64 + 0.074 * j
            offset = width / 2 - 0.12
            kit.box("Sail batten", (width, 0.09, 0.07),
                    (radius*x + offset*z, 2.71, hub + radius*z - offset*x), "endgrain", rotation=axis)
    flat(kit.cylinder("Hub collar", 0.49, 0.28, (0, 2.74, hub), "iron", segments=12, rotation=axle))
    flat(kit.cylinder("Hub sun", 0.34, 0.18, (0, 2.93, hub), "brass", segments=8, rotation=axle))
    kit.export_asset("rpg_harvest_windmill", triangle_budget=4000, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def check_lod_limits(kit):
    for record in kit.records:
        lod = record["variants"]["lod1"]["triangle_count"]
        if lod > LOD_LIMIT * record["triangle_count"]:
            raise RuntimeError(f"{record['name']}: LOD1 {lod} exceeds {LOD_LIMIT:.0%} of {record['triangle_count']}")


def srgb_to_linear(channel):
    return channel / 12.92 if channel <= 0.04045 else ((channel + 0.055) / 1.055) ** 2.4


def render_preview(path):
    """Arrange a small diorama after saving the independent editable collections."""
    from mathutils import Matrix

    # Workbench looks toward -Y. Positive X appears on the left of frame.
    layout = {
        "rpg_harvest_windmill": (9.45, -8.1, 0, 14),
        "rpg_citadel_gatehouse": (0, -8, 0, 0), "rpg_sunspire_gazebo": (-7.1, -3.2, 0, -13),
        "rpg_blacksmith_forge_hearth": (5.84, 1.32, 0, 26),
        "village_cottage": (5.02, -3.15, 0, 17), "dungeon_arch": (1.12, -2.4, 0, -6),
        "wall_sconce": (2.34, -2.08, 1.2, -6), "village_well": (-4.75, 1.0, 0, -19),
        "quest_signpost": (3.25, 1.55, 0, 12), "barrel": (2.22, 1.3, 0, 5),
        "treasure_chest": (1.22, 1.88, 0, 19), "hearth_brazier": (-0.1, 1.95, 0, 0),
        "oath_altar": (-1.67, 1.18, 0, -12),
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
    ground_mat.diffuse_color = (0.32, 0.4, 0.24, 1.0)
    ground_mesh.materials.append(ground_mat)
    bpy.context.scene.collection.objects.link(ground)

    camera_data = bpy.data.cameras.new("Preview camera")
    camera_data.lens = 35
    camera = bpy.data.objects.new("Preview camera", camera_data)
    bpy.context.scene.collection.objects.link(camera)
    camera.location = (1.8, 21.9, 8.9)
    camera.rotation_euler = (math.radians(76.5), 0.0, math.pi)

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
    scene.view_settings.exposure = 1.38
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
    kit = spark_kit.Kit(args.repo, "SparkGameRPG", __file__, PALETTE, short="RPG")
    kit.blend_path = kit.art_dir / "rpg_kit.blend"
    for build in (village_well, quest_signpost, treasure_chest, wall_sconce, barrel,
                  dungeon_arch, hearth_brazier, oath_altar, village_cottage,
                  citadel_gatehouse, sunspire_gazebo, blacksmith_forge_hearth, harvest_windmill):
        build(kit)
    check_lod_limits(kit)
    # Batch assets carry their explicit preview.png and need no desktop file thumbnail.
    bpy.context.preferences.filepaths.file_preview_type = "NONE"
    kit.save_blend()
    manifest = kit.write_provenance()
    # Windows resolve() can select Tools/ from this checkout's mixed-case tools tree.
    # Preserve the actual Git paths for case-sensitive validation on Linux.
    if sys.platform == "win32":
        manifest.write_bytes(manifest.read_bytes().replace(b'"Tools/blender/', b'"tools/blender/'))
    render_preview(kit.art_dir / "preview.png")


main()
