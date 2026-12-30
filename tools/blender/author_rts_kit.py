"""Author the SparkGameRTS "Real-Time Strategy" kit with Blender 5.2.1 LTS; Spark Open License 1.0.

Art direction (owner-approved): readable from a high camera, neutral stone and iron with bold faction
colours. Stepped bases, big roof planes, faction-colour banners and trims. Every MTL diffuse is one of
the exact palette colours (Azure #2F6FD6 faction 1, Crimson #C8352F faction 2, Stone #8B8680); iron,
dressed stone and crystal are Stone shades that differ only by roughness and metalness. Faceted flat
shading, 3 cm chamfers on hard edges (flush trims under 2 cm and the 4 cm marker ring stay square),
3-5 materials per prop, no texture maps.

The faction-coloured props (command_center, barracks, rally_flag) are authored once per faction the
skirmish fields: the listed stem in Azure for the Human player (faction 1) and a *_crimson variant for
the Swarm opponent (faction 2, the red the RTS Battlefield panel already draws it in). The Verdant
faction 3 (Sentinel) never appears in the demo skirmish, so no variant is exported for it.
unit_marker is the player's selection ring and exists in Azure only.

Props face Blender +Y, which the kit export (forward_axis='Z') writes as OBJ +Z. The pivot is the
ground-contact centre (Blender z = 0). RTSDemoPresentation places the kit on the skirmish map at
2.5 m per grid cell, so a 4 x 4 cell building footprint is the command center's 10 x 10 m.

Run (the Workbench preview needs an OpenGL context; on a display-less Linux host wrap Blender in xvfb-run):
  PYTHONHOME=/usr xvfb-run -a blender -b --factory-startup --python-exit-code 1 \
    --python tools/blender/author_rts_kit.py -- --repo .
  python3 tools/blender/validate_kit.py Art/Blender/SparkGameRTS/provenance.json
"""
import math
from pathlib import Path
import random
import sys

import bmesh
import bpy
from mathutils import Vector

sys.path.insert(0, str(Path(__file__).resolve().parent))
import spark_kit  # noqa: E402
from author_showcase_kit import ActionKit, studio_preview  # noqa: E402


def hex_rgb(value):
    """#RRGGBB as the 0-1 triple written verbatim to the MTL Kd line."""
    return tuple(round(int(value[i:i + 2], 16) / 255.0, 6) for i in (1, 3, 5))


AZURE = hex_rgb("#2F6FD6")
CRIMSON = hex_rgb("#C8352F")
STONE = hex_rgb("#8B8680")

PALETTE = {
    "stone": (STONE, 0.9, 0.0),            # rough-hewn stepped bases, rocks
    "stone_dressed": (STONE, 0.62, 0.0),   # smoothed ashlar walls
    "iron": (STONE, 0.38, 0.85),           # doors, poles, bands, finials
    "crystal": (STONE, 0.12, 0.95),        # polished ore crystals (resources stay faction-neutral)
    "azure_cloth": (AZURE, 0.72, 0.0),     # faction 1 banners and flags
    "azure_trim": (AZURE, 0.34, 0.55),     # faction 1 lacquered roofs and trims
    "crimson_cloth": (CRIMSON, 0.72, 0.0),
    "crimson_trim": (CRIMSON, 0.34, 0.55),
}

FACTIONS = (("", "azure"), ("_crimson", "crimson"))  # (file suffix, palette prefix)
BEVEL = 0.03          # chamfer on hard edges (art direction: 2-4 cm)
LOD_RATIO = 0.36      # LOD1 must stay at or under 40% of its source
LOD_LIMIT = 0.40
COLLISION_CAP = 200
HALF_PI = math.pi / 2


def flat(obj):
    """Faceted flat shading (the library smooths cylinder and ring sides)."""
    for polygon in obj.data.polygons:
        polygon.use_smooth = False
    return obj


def chamfer(obj, width=BEVEL, min_angle=math.radians(50)):
    """Flat-shade and chamfer only the hard edges (face angle >= min_angle) of a built part."""
    bm = bmesh.new()
    bm.from_mesh(obj.data)
    hard = [edge for edge in bm.edges if edge.is_manifold and edge.calc_face_angle(0.0) >= min_angle]
    bmesh.ops.bevel(bm, geom=hard, offset=width, segments=1, profile=0.5, affect="EDGES", clamp_overlap=True)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.to_mesh(obj.data)
    bm.free()
    return flat(obj)


def hip_roof(kit, name, width, depth, height, ridge, z, mat, location=(0.0, 0.0)):
    """Hipped roof: a width x depth eave rectangle at z rising to a ridge of length ridge along X."""
    bm = bmesh.new()
    w, d = width / 2, depth / 2
    base = [bm.verts.new(co) for co in ((-w, -d, 0), (w, -d, 0), (w, d, 0), (-w, d, 0))]
    left, right = bm.verts.new((-ridge / 2, 0, height)), bm.verts.new((ridge / 2, 0, height))
    bm.faces.new(base[::-1])
    bm.faces.new((base[0], base[1], right, left))
    bm.faces.new((base[1], base[2], right))
    bm.faces.new((base[2], base[3], left, right))
    bm.faces.new((base[3], base[0], left))
    return chamfer(kit._add(name, bm, mat, (location[0], location[1], z), (0, 0, 0)), min_angle=math.radians(30))


def gable_roof(kit, name, length, span, height, z, mat, eave=0.22):
    """Solid gable roof with its ridge along X: span across Y, eave-thick edges, bevelled."""
    s = span / 2
    profile = [(-s, 0.0), (s, 0.0), (s, eave), (0.0, height), (-s, eave)]
    # extrude() profiles lie in local XZ and extrude along local Y; a quarter turn about Z runs the ridge along X.
    return flat(kit.extrude(name, profile, length, (0, 0, z), mat, bevel=BEVEL, rotation=(0, 0, HALF_PI)))


def stepped_base(kit, prefix, steps, mat="stone"):
    """Stacked, bevelled plinths [(width, depth, height), ...] from the ground up; returns the top z."""
    z = 0.0
    for index, (width, depth, height) in enumerate(steps):
        kit.box(f"{prefix} step {index + 1}", (width, depth, height), (0, 0, z + height / 2), mat, bevel=BEVEL)
        z += height
    return z


def banner(kit, name, width, height, top, x, y, faction, yaw=0.0):
    """Hanging cloth banner with a notched foot and an iron hanging rod, front face toward +Y."""
    w = width / 2
    profile = [(-w, 0.0), (w, 0.0), (w, -height), (0.0, -height + width * 0.45), (-w, -height)]
    kit.extrude(f"{name} cloth", profile, 0.05, (x, y, top), f"{faction}_cloth", bevel=0.02, rotation=(0, 0, yaw))
    flat(kit.cylinder(f"{name} rod", 0.035, width + 0.24, (x, y, top + 0.03), "iron", segments=6,
                      rotation=(0, HALF_PI, yaw)))


def crystal(kit, name, radius, height, root, rotation):
    """Six-sided crystal: a prism with a pyramidal point, rooted at root and height long along local Z."""
    bm = bmesh.new()
    shaft = height * 0.72
    rings = [[bm.verts.new((radius * math.cos(math.pi * i / 3), radius * math.sin(math.pi * i / 3), z))
              for i in range(6)] for z in (0.0, shaft)]
    point = bm.verts.new((0.0, 0.0, height))
    bm.faces.new(rings[0][::-1])
    for i in range(6):
        j = (i + 1) % 6
        bm.faces.new((rings[0][i], rings[0][j], rings[1][j], rings[1][i]))
        bm.faces.new((rings[1][i], rings[1][j], point))
    return flat(kit._add(name, bm, "crystal", root, rotation))


def command_center(kit, suffix, faction):
    """10 x 10 m keep: two-step stone base, ashlar hall, four towers, a faction hip roof and banners."""
    top = stepped_base(kit, "Base", ((10.0, 10.0, 0.45), (9.0, 9.0, 0.4)))
    hall_height = 3.4
    kit.box("Hall", (7.0, 7.0, hall_height), (0, 0, top + hall_height / 2), "stone_dressed", bevel=BEVEL)
    eave = top + hall_height
    kit.box("Eave trim", (7.4, 7.4, 0.26), (0, 0, eave + 0.13), f"{faction}_trim", bevel=BEVEL)
    hip_roof(kit, "Great roof", 7.8, 7.8, 2.6, 2.2, eave + 0.26, f"{faction}_trim")
    flat(kit.cylinder("Roof finial", 0.12, 1.3, (0, 0, eave + 0.26 + 2.6 + 0.6), "iron", segments=6,
                      radius_top=0.03))

    for index, (sx, sy) in enumerate(((1, 1), (-1, 1), (-1, -1), (1, -1))):
        x, y = sx * 3.65, sy * 3.65
        tower_height = 5.0
        chamfer(kit.cylinder(f"Tower {index + 1}", 0.95, tower_height, (x, y, top + tower_height / 2), "stone",
                             segments=8))
        chamfer(kit.cylinder(f"Tower band {index + 1}", 1.05, 0.3, (x, y, top + tower_height - 0.15),
                             f"{faction}_trim", segments=8))
        flat(kit.cylinder(f"Tower roof {index + 1}", 1.15, 1.9, (x, y, top + tower_height + 0.95), f"{faction}_trim",
                          segments=8, radius_top=0.04))

    # Front (+Y): gate arch with iron doors, three steps up to the base and two faction banners.
    front = 3.5
    chamfer(kit.arch("Gate arch", 0.95, 1.35, 0.5, (0, front + 0.05, top + 1.4), "stone", segments=8,
                     leg_height=1.4))
    kit.box("Gate doors", (1.9, 0.12, 1.4), (0, front + 0.02, top + 0.7), "iron", bevel=BEVEL)
    kit.extrude("Gate doors crown", [(-0.95, 0.0), (0.95, 0.0), (0.0, 0.9)], 0.12, (0, front + 0.02, top + 1.4),
                "iron", bevel=0.02)
    kit.box("Front stair", (2.6, 0.5, 0.2), (0, 4.75, 0.55), "stone", bevel=BEVEL)
    for side, sx in (("left", -1), ("right", 1)):
        banner(kit, f"Banner {side}", 1.0, 2.2, eave - 0.3, sx * 2.15, front + 0.05, faction)
    flat(kit.lathe("Command cupola", [(0.65, 0), (0.75, 0.15), (0.5, 0.5), (0.2, 0.7)],
                   (0, 0, 6.8), f"{faction}_trim", segments=12))
    for x in (-2.7, 2.7):
        kit.box("Gatehouse bastion", (0.7, 0.8, 1.8), (x, 3.6, 1.75), "iron", bevel=BEVEL)
    # Observatory beacon with a clear centre silhouette above the four smaller roofs.
    flat(kit.lathe("Signal spire", [(0.53, 7.16), (0.4, 7.97), (0.74, 8.31), (0.58, 8.6)],
                   (0, 0, 0), "stone_dressed", 8))
    kit.torus("Armillary meridian", 0.93, 0.105, (0, 0, 9.33), "iron", 16, 5, (HALF_PI, 0, 0))
    kit.torus("Armillary equator", 1.07, 0.089, (0, 0, 9.33), f"{faction}_trim", 16, 5, (0.23, 0.35, 0))
    flat(kit.lathe("Beacon", [(0.04, -0.89), (0.47, 0), (0.03, 1.27)],
                   (0, 0, 9.33), f"{faction}_trim", 6))
    for x in (-3.65, 3.65):
        for y in (-3.65, 3.65):
            flat(kit.ring("Tower corbel", 1.128, 0.912, 0.266, (x, y, 5.38), "iron", 8))
            kit.box("Archer slit", (0.195, 0.14, 1.06), (x, y + 0.905, 4.22), "iron", bevel=0.03)
            kit.box("Pennon", (0.14, 1.12, 0.386), (x, y + 0.441, 7.97), f"{faction}_cloth")
            kit.cylinder("Pennon staff", 0.048, 0.88, (x, y, 7.83), "iron", segments=6)
    kit.export_asset(f"command_center{suffix}", triangle_budget=3000, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def barracks(kit, suffix, faction):
    """8 x 6 m drill hall: stepped base, long ashlar hall under a faction gable roof, gate and banners."""
    top = stepped_base(kit, "Base", ((8.0, 6.0, 0.35), (7.4, 5.4, 0.3)))
    hall_height = 2.7
    kit.box("Hall", (6.8, 4.4, hall_height), (0, 0, top + hall_height / 2), "stone_dressed", bevel=BEVEL)
    for index, sx in enumerate((-1, 1)):
        kit.box(f"Buttress {index + 1}", (0.7, 5.0, hall_height - 0.3), (sx * 3.2, 0, top + (hall_height - 0.3) / 2),
                "stone", bevel=BEVEL)
    eave = top + hall_height
    kit.box("Eave trim", (7.0, 4.6, 0.22), (0, 0, eave + 0.11), f"{faction}_trim", bevel=BEVEL)
    gable_roof(kit, "Gable roof", 7.6, 5.6, 2.0, eave + 0.22, f"{faction}_trim")
    flat(kit.cylinder("Ridge beam", 0.1, 7.7, (0, 0, eave + 0.22 + 2.0), "iron", segments=6,
                      rotation=(0, HALF_PI, 0)))
    for index, sx in enumerate((-1, 1)):
        chamfer(kit.box(f"Chimney {index + 1}", (0.55, 0.55, 1.6), (sx * 2.4, -1.0, eave + 1.6), "stone"))

    # Front (+Y): wide iron gate under a stone arch, a step, and banners on the buttresses.
    front = 2.2
    chamfer(kit.arch("Gate arch", 0.85, 1.2, 0.4, (0, front + 0.05, top + 1.15), "stone", segments=8,
                     leg_height=1.15))
    kit.box("Gate doors", (1.7, 0.1, 1.15), (0, front + 0.02, top + 0.575), "iron", bevel=BEVEL)
    kit.extrude("Gate doors crown", [(-0.85, 0.0), (0.85, 0.0), (0.0, 0.8)], 0.1, (0, front + 0.02, top + 1.15),
                "iron", bevel=0.02)
    kit.box("Front stair", (2.4, 0.4, 0.3), (0, 2.8, 0.15), "stone", bevel=BEVEL)
    for side, sx in (("left", -1), ("right", 1)):
        banner(kit, f"Banner {side}", 0.6, 1.8, eave - 0.2, sx * 3.2, 2.55, faction)
    for x in (-1.7, 1.7):
        for side in (-1, 1):
            kit.box("Drill hall roof rib", (0.165, 3.405, 0.155), (x, side * 1.36, eave + 1.27),
                    "iron", bevel=BEVEL, rotation=(-side * math.atan2(2, 2.8), 0, 0))
        kit.box("Chimney lintel", (0.73, 0.73, 0.213), (x * 2.4 / 1.7, -1, eave + 2.352),
                "iron", bevel=BEVEL)
    for i in range(-2, 3):
        kit.box("Portcullis", (0.064, 0.08, 1.44), (i * 0.32, 2.314, 1.367), f"{faction}_trim")
    kit.arch("Gate moulding", 1.29, 1.44, 0.22, (0, 2.33, 1.8), "iron", 10, leg_height=1.15)
    kit.export_asset(f"barracks{suffix}", triangle_budget=2400, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def resource_node(kit):
    """3 m ore cluster: a rock bed of faceted boulders pierced by tall polished crystals (tallest 3.0 m)."""
    rng = random.Random(7303)
    for index, (x, y, radius, height) in enumerate(((0.0, 0.0, 1.25, 0.55), (0.9, -0.55, 0.6, 0.45),
                                                    (-0.95, 0.45, 0.55, 0.4), (-0.35, -0.95, 0.45, 0.35))):
        chamfer(kit.cylinder(f"Boulder {index + 1}", radius, height, (x, y, height / 2), "stone", segments=7,
                             radius_top=radius * 0.7, rotation=(0, 0, rng.uniform(0, math.pi))))
    for index, (x, y, height, radius) in enumerate(((0.0, 0.05, 3.0, 0.34), (0.55, 0.35, 2.1, 0.26),
                                                    (-0.5, 0.25, 1.9, 0.25), (0.25, -0.5, 1.6, 0.22),
                                                    (-0.3, -0.35, 1.35, 0.2), (0.85, -0.2, 1.1, 0.18),
                                                    (-0.9, -0.1, 0.95, 0.17))):
        tilt = (0.0, 0.0) if index == 0 else (rng.uniform(-0.3, 0.3), rng.uniform(-0.3, 0.3))
        # Roots sit 12 cm up inside the rock bed so tilted crystals never dip below the ground.
        crystal(kit, f"Crystal {index + 1}", radius, height - 0.12, (x, y, 0.12), (*tilt, rng.uniform(0, math.pi)))
    for index, (x, y) in enumerate(((1.1, 0.6), (-1.15, -0.55), (0.3, 1.2))):
        chamfer(kit.box(f"Shard {index + 1}", (0.3, 0.22, 0.26), (x, y, 0.13), "stone_dressed",
                        rotation=(0, 0, rng.uniform(0, math.pi))))
    flat(kit.torus("Ore seam", 0.95, 0.08, (0, 0, 0.26), "iron", major_segments=16, minor_segments=4))
    kit.export_asset("resource_node", triangle_budget=1600, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def rally_flag(kit, suffix, faction):
    """3.0 m rally flag: stepped stone foot, iron pole with a faction band, swallowtail flag, spear finial."""
    top = stepped_base(kit, "Foot", ((0.7, 0.7, 0.16), (0.46, 0.46, 0.14)))
    pole = 2.44  # foot 0.30 + pole + 0.26 finial = 3.0 m
    flat(kit.cylinder("Pole", 0.045, pole, (0, 0, top + pole / 2), "iron", segments=6))
    flat(kit.cylinder("Pole band", 0.07, 0.12, (0, 0, top + 0.5), f"{faction}_trim", segments=6))
    flat(kit.cylinder("Finial", 0.07, 0.26, (0, 0, top + pole + 0.13), "iron", segments=4, radius_top=0.005))
    # Swallowtail flag flies toward +X from the pole top; its faces point along +Y (the prop's front).
    flag = [(0.04, 0.0), (1.05, 0.0), (0.78, -0.33), (1.05, -0.66), (0.04, -0.66)]
    kit.extrude("Flag", flag, 0.03, (0, 0, top + pole - 0.08), f"{faction}_cloth", bevel=0.01)
    kit.box("Flag crest", (0.2, 0.06, 0.22), (0.27, 0.02, 2.3), "iron", bevel=0.015)
    kit.export_asset(f"rally_flag{suffix}", triangle_budget=400, lod_ratio=LOD_RATIO, collision="box",
                     collision_cap=COLLISION_CAP)


def unit_marker(kit):
    """1.0 m selection ring: a faction band, four inward chevrons and iron studs, 4 cm tall."""
    flat(kit.ring("Ring", 0.5, 0.43, 0.04, (0, 0, 0.02), "azure_trim", segments=20))
    for index in range(4):
        angle = HALF_PI + index * HALF_PI  # the first chevron marks the front (+Y)
        radius = 0.36
        # A +90 degree turn about X lays the extruded profile flat (outline (x, -z)); the yaw points it inward.
        kit.extrude(f"Chevron {index + 1}", [(-0.07, 0.0), (0.07, 0.0), (0.0, -0.09)], 0.03,
                    (radius * math.cos(angle), radius * math.sin(angle), 0.015), "azure_cloth",
                    rotation=(HALF_PI, 0, angle + HALF_PI))
        stud = angle + math.pi / 4
        kit.box(f"Stud {index + 1}", (0.05, 0.05, 0.05), (0.465 * math.cos(stud), 0.465 * math.sin(stud), 0.025),
                "iron", rotation=(0, 0, stud))
        kit.box(f"Selection pip {index + 1}", (0.06, 0.06, 0.02),
                (0.54 * math.cos(stud), 0.54 * math.sin(stud), 0.01), "azure_cloth")
    kit.export_asset("unit_marker", triangle_budget=300, lod_ratio=LOD_RATIO, collision="box",
                     collision_cap=COLLISION_CAP)


def refinery(kit):
    """Industrial ore processor with twin reactor stacks and a distinct circular refinery vessel."""
    kit.box("Refinery foundation", (4.0, 3.2, 0.22), (0, 0, 0.11), "stone", bevel=BEVEL)
    kit.lathe("Ore vessel", [(0.9, 0), (1.0, 0.2), (1.0, 1.3), (0.6, 1.8), (0.32, 2.0)],
              (0.45, 0, 0.22), "iron", segments=16)
    kit.torus("Reactor belt", 1.01, 0.07, (0.45, 0, 1.2), "azure_trim", major_segments=16, minor_segments=4)
    for y in (-0.9, 0.9):
        kit.lathe("Power stack", [(0.3, 0), (0.35, 0.25), (0.23, 2.5), (0.32, 2.65)],
                  (-1.25, y, 0.22), "stone_dressed", segments=10)
        kit.ring("Power stack crown", 0.36, 0.26, 0.12, (-1.25, y, 2.94), "azure_trim", segments=10)
    kit.box("Refinery intake", (1.2, 0.65, 0.7), (0.45, 1.3, 0.57), "azure_trim", bevel=BEVEL)
    kit.export_asset("refinery", triangle_budget=1800, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def defense_turret(kit):
    """Compact defensive watch spire with a clearly visible long cannon silhouette."""
    kit.lathe("Defence plinth", [(0.8, 0), (0.85, 0.2), (0.65, 0.35), (0.5, 0.6)],
              (0, 0, 0), "stone", segments=12)
    kit.box("Armoured tower", (0.85, 0.85, 1.2), (0, 0, 1.15), "stone_dressed", bevel=BEVEL)
    kit.cylinder("Gun turntable", 0.62, 0.25, (0, 0, 1.87), "azure_trim", segments=12)
    kit.box("Gun housing", (0.75, 0.8, 0.5), (0, 0.1, 2.2), "iron", bevel=BEVEL)
    kit.cylinder("Long cannon", 0.1, 1.3, (0, 1.0, 2.25), "iron", segments=8,
                 rotation=(HALF_PI, 0, 0))
    kit.sphere("Range finder", 0.18, (0, 0.1, 2.55), "azure_trim", segments=8, ring_count=4)
    flat(kit.ring("Crenellation", 0.775, 0.562, 0.175, (0, 0, 1.816), "iron", 10))
    for side in (-1, 1):
        kit.extrude("Mantlet", [(-0.44, 0), (0.483, 0), (0.247, 0.536), (-0.37, 0.62)],
                    0.163, (side * 0.404, 0, 1.933), "stone",
                    bevel=BEVEL, rotation=(0, 0, HALF_PI))
    kit.ring("Muzzle brake", 0.174, 0.102, 0.29, (0, 1.62, 2.25), "iron", 8, rotation=(HALF_PI, 0, 0))
    kit.export_asset("defense_turret", triangle_budget=1300, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def harvester(kit):
    """Tracked ore hauler, with broad wheels, cargo hopper and a forward excavation blade."""
    kit.box("Hauler chassis", (1.5, 2.3, 0.55), (0, 0, 0.65), "iron", bevel=BEVEL)
    for x in (-0.82, 0.82):
        kit.box("Track housing", (0.4, 2.4, 0.4), (x, 0, 0.35), "stone", bevel=BEVEL)
        for y in (-0.8, 0, 0.8):
            kit.cylinder("Road wheel", 0.35, 0.44, (x, y, 0.35), "azure_trim", segments=8,
                         rotation=(0, HALF_PI, 0))
    kit.box("Cargo hopper", (1.35, 1.25, 0.65), (0, -0.4, 1.2), "azure_trim", bevel=BEVEL)
    kit.box("Cab", (0.85, 0.7, 0.7), (0, 0.65, 1.18), "stone_dressed", bevel=BEVEL)
    kit.box("Digging blade", (1.7, 0.25, 0.4), (0, 1.3, 0.38), "iron", bevel=BEVEL)
    for x in (-0.82, 0.82):
        kit.box("Track skirt", (0.52, 2.47, 0.14), (x, 0, 0.694), "stone_dressed", bevel=BEVEL)
    for x in (-0.4, 0, 0.4):
        crystal(kit, "Hopper ore", 0.216, 0.47 + x * 0.36, (x, -0.45, 1.45), (0, x, 0))
    kit.box("Windscreen", (0.704, 0.095, 0.268), (0, 1.004, 1.277), "iron", bevel=0.024)
    kit.export_asset("harvester", triangle_budget=1500, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def unit_sentinel(kit):
    """Armoured infantry body with a split stance, shield shoulders and a forward rifle."""
    for x in (-0.2, 0.2):
        kit.box("Boot", (0.3, 0.5, 0.18), (x, 0.06, 0.09), "iron", bevel=0.02)
        kit.box("Leg", (0.23, 0.25, 0.6), (x, 0, 0.45), "stone_dressed", bevel=0.02)
        kit.sphere("Shoulder", 0.2, (x * 1.7, 0, 1.35), "azure_trim", segments=8, ring_count=4)
    kit.box("Chest", (0.6, 0.36, 0.6), (0, 0, 1.05), "azure_trim", bevel=0.03)
    kit.sphere("Helmet", 0.22, (0, 0, 1.65), "iron", segments=10, ring_count=5, scale=(1, 0.9, 1.1))
    kit.box("Visor", (0.28, 0.06, 0.09), (0, 0.19, 1.67), "crystal", bevel=0.015)
    kit.box("Rifle", (0.12, 0.7, 0.13), (0.35, 0.4, 1.15), "iron", bevel=0.015)
    for side in (-1, 1):
        kit.box("Gauntlet", (0.187, 0.231, 0.43), (side * 0.37, 0.091, 1.12), "iron",
                bevel=BEVEL, rotation=(0.42, 0, 0))
    kit.extrude("Kite shield", [(-0.29, 0.35), (0.29, 0.35), (0.26, -0.12), (0, -0.39), (-0.26, -0.12)],
                0.113, (-0.399, 0.28, 1.04), "stone", bevel=BEVEL)
    kit.box("Shield stripe", (0.11, 0.02, 0.559), (-0.399, 0.341, 1.07), "azure_trim")
    kit.cylinder("Helmet collar", 0.164, 0.19, (0, 0, 1.41), "iron", 8)
    kit.export_asset("unit_sentinel", triangle_budget=1400, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def landmark_beam(kit, name, start, end, width, mat="iron"):
    """Create one editable structural member on Blender's main thread, with no retained temporary mesh."""
    a, b = Vector(start), Vector(end)
    kit.box(name, (width, width, (b - a).length), (a + b) / 2, mat, bevel=BEVEL,
            rotation=(b - a).to_track_quat('Z', 'Y').to_euler())


def orbital_uplink_citadel(kit):
    """Four flying buttresses frame a stepped command spire and its orbital dish crown."""
    flat(kit.cylinder("Citadel octagonal foundation", 4.2, 0.3, (0, 0, 0.15), "stone", 8))
    flat(kit.cylinder("Citadel upper terrace", 3.65, 0.35, (0, 0, 0.475), "stone_dressed", 8))
    flat(kit.ring("Citadel faction course", 3.67, 3.45, 0.12, (0, 0, 0.7), "azure_trim", 8))
    flat(kit.lathe("Command spire", [(1.85, 0.65), (1.85, 2.1), (1.35, 2.65), (1.2, 5.4),
                                     (0.8, 5.9), (0.65, 7.2), (0.42, 7.6)],
                   (0, 0, 0), "stone_dressed", 8))
    for index in range(4):
        angle = math.pi / 4 + index * HALF_PI
        kit.extrude("Flying stabilizer", [(1.15, 0.65), (3.7, 0.65), (3.5, 1.05), (2.2, 1.6),
                                         (1.18, 5.6), (0.98, 5.5)],
                    0.45, (0, 0, 0), "iron", bevel=0.04, rotation=(0, 0, angle))
        x, y = 2.5 * math.cos(angle), 2.5 * math.sin(angle)
        kit.box("Stabilizer faction plate", (0.6, 0.6, 0.14), (x, y, 1.3), "azure_trim", bevel=BEVEL)
    for z, radius in ((2.2, 1.7), (4.8, 1.3), (6.9, 0.75)):
        flat(kit.ring("Command spire collar", radius, radius - 0.12, 0.18, (0, 0, z), "azure_trim", 8))
    for index in range(8):
        angle = index * math.pi / 4
        kit.box("Telemetry core window", (0.25, 0.06, 1.6),
                (1.27 * math.sin(angle), 1.27 * math.cos(angle), 3.8), "azure_trim", bevel=0.02,
                rotation=(0, 0, -angle))
    flat(kit.cylinder("Crown bearing", 0.7, 0.25, (0, 0, 7.7), "iron", 16))
    kit.lathe("Orbital uplink dish", [(0.1, 0), (0.4, 0.08), (0.85, 0.3), (1.3, 0.68),
                                     (1.35, 0.64), (0.85, 0.22), (0.4, 0.0), (0.1, -0.08)],
              (0, 0, 8.0), "iron", 24, rotation=(-0.35, 0, 0))
    kit.cylinder("Dish focal mast", 0.045, 1.25, (0, 0.17, 8.7), "azure_trim", 8,
                 rotation=(-0.35, 0, 0))
    kit.sphere("Orbital focal crystal", 0.22, (0, 0.4, 9.31), "crystal", 8, 4)
    for side in (-1, 1):
        kit.cylinder("Secondary array mast", 0.065, 2.4, (side * 2.1, 0, 2.0), "iron", 8)
        kit.box("Secondary phased array", (0.9, 0.18, 0.85), (side * 2.1, 0.1, 3.25), "azure_trim",
                bevel=BEVEL, rotation=(-0.25, 0, side * 0.25))
        for row in range(3):
            kit.box("Array receiving strip", (0.7, 0.05, 0.055),
                    (side * 2.1, 0.24, 2.98 + row * 0.22), "crystal")
    kit.export_asset("rts_orbital_uplink_citadel", triangle_budget=5700, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def heavy_war_factory(kit):
    """Open vehicle bay with armoured side workshops, crane gantry, roof vents and paired smokestacks."""
    kit.box("Factory foundation", (9.6, 7.8, 0.3), (0, 0, 0.15), "stone", bevel=0.05)
    for side in (-1, 1):
        x = side * 3.0
        kit.box("Armoured side workshop", (2.6, 6.5, 2.6), (x, -0.1, 1.6), "stone_dressed", bevel=0.08)
        kit.extrude("Sloped workshop roof", [(-1.45, 0), (1.45, 0), (1.1, 0.7), (-1.1, 0.7)],
                    6.8, (x, -0.1, 2.9), "azure_trim", bevel=0.04)
        kit.box("Bay jamb", (0.6, 0.65, 3.3), (side * 2.0, 3.1, 1.95), "iron", bevel=0.04)
        kit.box("Bay faction pilaster", (0.22, 0.08, 2.7), (side * 2.0, 3.46, 2.0), "azure_trim", bevel=0.02)
        for row in range(5):
            kit.box("Workshop vent louvre", (0.08, 3.9, 0.14),
                    (side * 4.32, -0.4, 1.0 + row * 0.31), "iron", bevel=0.025)
        for y in (-2.5, -0.7, 1.1):
            kit.box("Roof ventilation plenum", (1.25, 1.0, 0.4), (x, y, 3.65), "iron", bevel=0.04)
            for offset in (-0.3, 0, 0.3):
                kit.box("Roof louvre", (0.13, 0.85, 0.08), (x + offset, y, 3.9), "stone_dressed")
        flat(kit.lathe("Factory smokestack", [(0.5, 0), (0.42, 0.5), (0.34, 3.0), (0.47, 3.15)],
                       (side * 3.0, -2.4, 3.55), "iron", 12))
        flat(kit.ring("Open stack crown", 0.5, 0.33, 0.24, (side * 3.0, -2.4, 6.75), "azure_trim", 12))
    kit.box("Bay lintel", (4.8, 0.9, 0.75), (0, 3.1, 3.8), "stone_dressed", bevel=0.06)
    kit.box("Bay identification banner", (3.3, 0.08, 0.35), (0, 3.59, 3.82), "azure_trim", bevel=0.025)
    for x in (-1.3, -0.65, 0, 0.65, 1.3):
        kit.box("Bay signal inset", (0.3, 0.05, 0.12), (x, 3.65, 3.82), "crystal", bevel=0.02)
    kit.box("Bay rear wall", (3.8, 0.25, 2.8), (0, -3.2, 1.7), "iron", bevel=0.03)
    for x in (-1.4, 1.4):
        kit.box("Overhead production rail", (0.14, 6.2, 0.2), (x, 0, 3.18), "iron", bevel=0.02)
    kit.box("Production crane bridge", (3.2, 0.5, 0.35), (0, -0.7, 3.12), "azure_trim", bevel=0.03)
    kit.cylinder("Production crane hoist", 0.055, 0.8, (0, -0.7, 2.55), "iron", 8)
    kit.box("Hoist grabber", (0.65, 0.45, 0.18), (0, -0.7, 2.1), "azure_trim", bevel=0.03)
    kit.extrude("Vehicle rollout ramp", [(2.8, 0), (5.1, 0), (5.1, 0.12), (2.8, 0.65)],
                3.8, (0, 0, 0), "iron", bevel=0.02, rotation=(0, 0, HALF_PI))
    for x in (-1.55, 1.55):
        kit.box("Rollout lane strip", (0.12, 2.0, 0.04), (x, 4.0, 0.37), "azure_trim",
                rotation=(-0.225, 0, 0))
    kit.export_asset("rts_heavy_war_factory", triangle_budget=6500, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def shield_dome_projector(kit):
    """Three swept emitter pylons surround a polished focal core and a suspended calibration ring."""
    flat(kit.cylinder("Shield foundation", 3.75, 0.24, (0, 0, 0.12), "stone", 12))
    flat(kit.cylinder("Shield central dais", 1.55, 0.45, (0, 0, 0.46), "stone_dressed", 12))
    flat(kit.ring("Projector power track", 3.2, 3.04, 0.08, (0, 0, 0.28), "azure_trim", 36))
    for index in range(3):
        angle = HALF_PI + index * 2 * math.pi / 3
        kit.extrude("Swept shield pylon", [(2.35, 0.24), (3.15, 0.24), (3.28, 1.2), (2.9, 3.7),
                                          (1.7, 4.65), (1.48, 4.4), (2.3, 3.2), (2.6, 1.3)],
                    0.5, (0, 0, 0), "iron", bevel=0.05, rotation=(0, 0, angle))
        kit.extrude("Pylon azure facing", [(2.7, 0.7), (2.93, 0.8), (2.65, 3.4),
                                           (1.7, 4.45), (1.66, 4.23), (2.46, 3.1)],
                    0.54, (0, 0, 0), "azure_trim", bevel=0.02, rotation=(0, 0, angle))
        x, y = 1.64 * math.cos(angle), 1.64 * math.sin(angle)
        flat(kit.sphere("Focal emitter tip", 0.23, (x, y, 4.43), "crystal", 8, 4))
        landmark_beam(kit, "Power bus spoke", (0, 0, 0.47),
                      (2.8 * math.cos(angle), 2.8 * math.sin(angle), 0.47), 0.18, "azure_trim")
    flat(kit.lathe("Core pedestal", [(0.85, 0.65), (0.95, 0.85), (0.45, 1.35), (0.4, 2.2),
                                    (0.75, 2.5)], (0, 0, 0), "iron", 12))
    flat(kit.ring("Core socket", 0.78, 0.5, 0.16, (0, 0, 2.55), "azure_trim", 16))
    crystal(kit, "Focal crystal", 0.52, 1.7, (0, 0, 2.55), (0, 0, 0))
    flat(kit.torus("Suspended calibration ring", 1.2, 0.065, (0, 0, 3.8), "azure_trim", 32, 6))
    kit.export_asset("rts_shield_dome_projector", triangle_budget=4300, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def crystal_extractor(kit):
    """An Azure mine headframe hoists an ore skip from a stepped octagonal shaft."""
    stepped_base(kit, "Pit terrace", [(5.0, 4.0, 0.21), (4.61, 3.62, 0.21)])
    flat(kit.ring("Shaft coping", 1.51, 1.16, 0.4, (0, 0, 0.62), "stone_dressed", 8))
    flat(kit.ring("Pit safety rim", 1.49, 1.23, 0.08, (0, 0, 0.85), "azure_trim", 8))
    axle = (0, HALF_PI, 0)
    for side in (-1, 1):
        x = side * 1.72
        for end in (-1, 1):
            y = end * 1.31
            kit.box("Stone anchor", (0.88, 0.86, 0.53), (x, y, 0.66), "stone_dressed", bevel=0.05)
            landmark_beam(kit, "Raking tower leg", (x, y, 0.72), (x, 0, 4.38), 0.28)
            landmark_beam(kit, "Enamel facing", (x, y * 1.14, 0.98), (x, end * 0.29, 3.98),
                          0.12, "azure_trim")
        landmark_beam(kit, "Cross tie", (x, -0.81, 2.24), (x, 0.81, 2.24), 0.21)
        kit.box("Pillow block", (0.69, 0.77, 0.64), (x, 0, 4.25), "stone_dressed", bevel=0.055)
        kit.box("Bearing cap", (0.8, 0.92, 0.16), (x, 0, 4.6), "azure_trim", bevel=BEVEL)
        flat(kit.ring("Flywheel", 0.74, 0.55, 0.19, (side * 2.19, 0, 4.26), "azure_trim", 16, axle))
        for i in range(4):
            kit.box("Flywheel spoke", (0.131, 1.31, 0.105), (side * 2.19, 0, 4.26), "iron",
                    bevel=0.021, rotation=(math.pi * i / 4, 0, 0))
        flat(kit.cylinder("Cable spool", 0.35, 0.54, (side * 0.79, 0, 4.26), "iron", 12, rotation=axle))
        for j in (-1, 1):
            flat(kit.cylinder("Spool flange", 0.46, 0.085, (side * 0.79 + j * 0.27, 0, 4.26),
                              "azure_trim", 12, rotation=axle))
        for y in (-0.31, 0.31):
            landmark_beam(kit, "Lift chain", (side * 0.79, y, 4.26), (side * 0.79, y, 1.96), 0.071)
    flat(kit.cylinder("Drive shaft", 0.175, 4.78, (0, 0, 4.26), "iron", 12, rotation=axle))
    flat(kit.lathe("Ore skip", [(0.57, 1.17), (0.67, 1.27), (0.91, 2.01), (0.91, 2.11)],
                   (0, 0, 0), "iron", 8))
    for r, z in ((0.73, 1.33), (0.964, 2.06)):
        flat(kit.ring("Skip band", r, r - 0.13, 0.12, (0, 0, z), "azure_trim", 8))
    crystal(kit, "Keystone ore", 0.38, 1.69, (0, -0.18, 1.91), (0, -0.12, 0.3))
    for i in range(6):
        a = i * math.tau / 6
        crystal(kit, "Rough ore", 0.24, 0.85 + (i % 3) * 0.19, (0.49 * math.cos(a), 0.49 * math.sin(a), 1.91),
                (0, 0.31, a))
    kit.export_asset("rts_crystal_extractor", triangle_budget=3500, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def check_lod_limits(kit):
    for record in kit.records:
        lod = record["variants"]["lod1"]["triangle_count"]
        if lod > LOD_LIMIT * record["triangle_count"]:
            raise RuntimeError(f"{record['name']}: LOD1 {lod} exceeds {LOD_LIMIT:.0%} of {record['triangle_count']}")


def main():
    args = spark_kit.parse_args()
    kit = ActionKit(args.repo, "SparkGameRTS", __file__, PALETTE, short="RTS")
    kit.blend_path = kit.art_dir / "rts_kit.blend"
    for suffix, faction in FACTIONS:
        command_center(kit, suffix, faction)
        barracks(kit, suffix, faction)
        rally_flag(kit, suffix, faction)
    resource_node(kit)
    unit_marker(kit)
    for build in (refinery, defense_turret, harvester, unit_sentinel,
                  orbital_uplink_citadel, heavy_war_factory, shield_dome_projector, crystal_extractor):
        build(kit)
    check_lod_limits(kit)
    kit.save_blend()
    kit.write_provenance()
    layout = {"command_center": (12.7, -4.5, 0, 16), "barracks": (11, 5.6, 0, 20),
              "resource_node": (0, 0, 0, 0), "rally_flag": (5.6, 4.8, 0, 0),
              "unit_marker": (1.6, 6, 0, 0), "command_center_crimson": (-12.7, -4.5, 0, -16),
              "barracks_crimson": (-11, 5.6, 0, -20), "rally_flag_crimson": (-5.6, 4.8, 0, 0),
              "refinery": (3.15, -6, 0, 0), "defense_turret": (3.6, 0.08, 0, 26),
              "harvester": (-3.2, 1.8, 0, -25), "unit_sentinel": (1.6, 6, 0.05, 15),
              "rts_orbital_uplink_citadel": (0, 18, 0, 0),
              "rts_heavy_war_factory": (11.5, 18, 0, 0),
              "rts_shield_dome_projector": (-11.5, 18, 0, 0),
              "rts_crystal_extractor": (-2.61, -6.2, 0, -23)}
    studio_preview(kit, layout, 39, 4, (0.235, 0.285, 0.23))


main()
