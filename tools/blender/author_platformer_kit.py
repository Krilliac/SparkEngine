"""Author the SparkGamePlatformer "Level 0" kit with Blender 5.2.1 LTS; Spark Open License 1.0.

Art direction (owner-approved): a bright toybox. Saturated primaries, soft rounded forms and
hazards nobody can miss; pill and rounded-box shapes, chunky outlines from bevels, exaggerated
proportions. Every MTL diffuse is one of the four palette colours (Sky #6CC3F0, Grass #5BBF4A,
Coin gold #F5C542, Brick #C4633A); shades differ only by roughness and metalness. Faceted flat
shading, 2-4 cm chamfers on hard edges (larger radii where a form is meant to read as rounded),
3-5 materials per prop, no texture maps.

Props face Blender +Y, which the kit export (forward_axis='Z') writes as OBJ +Z; the pivot is the
ground-contact centre (Blender z = 0). The platformer's levels run along world X with the follow
camera on the -Z side, so front-facing props (goal flag, coin) are placed turned 180 degrees about
Y. Sizes match the level data in metres: floating_platform is a 3 x 3 m pad (PlatformerLevelSystem's
3 m stepping stones; PlatformerLevelFlow stretches it over wider platforms), spike_hazard is a 1 x 1 m
tile PlatformerHazardSystem lays across spike pits, spring_pad is scaled up to be each Bouncy platform,
goal_flag stands on the goal platform, and coin is for the Coin collectibles (see
Art/Blender/SparkGamePlatformer/README.md).

Run (the Workbench preview needs an OpenGL context; on a display-less Linux host wrap Blender in xvfb-run):
  PYTHONHOME=/usr xvfb-run -a blender -b --factory-startup --python-exit-code 1 \
    --python tools/blender/author_platformer_kit.py -- --repo .
  python3 tools/blender/validate_kit.py Art/Blender/SparkGamePlatformer/provenance.json
"""
import math
from pathlib import Path
import sys

import bmesh
import bpy

sys.path.insert(0, str(Path(__file__).resolve().parent))
import spark_kit  # noqa: E402
from author_showcase_kit import ActionKit, studio_preview  # noqa: E402


def hex_rgb(value):
    """#RRGGBB as the 0-1 triple written verbatim to the MTL Kd line."""
    return tuple(round(int(value[i:i + 2], 16) / 255.0, 6) for i in (1, 3, 5))


SKY = hex_rgb("#6CC3F0")
GRASS = hex_rgb("#5BBF4A")
GOLD = hex_rgb("#F5C542")
BRICK = hex_rgb("#C4633A")

PALETTE = {
    "grass": (GRASS, 0.82, 0.0),         # turf caps, the goal pennant
    "brick": (BRICK, 0.86, 0.0),         # platform bodies, bases
    "brick_glazed": (BRICK, 0.38, 0.0),  # glazed toy-plastic trims and pads
    "gold": (GOLD, 0.28, 1.0),           # polished coin rims, studs, finials, spike tips
    "gold_satin": (GOLD, 0.55, 0.35),    # coin faces
    "gold_mirror": (GOLD, 0.12, 1.0),    # the coin's raised star, the brightest thing in the kit
    "sky_metal": (SKY, 0.3, 0.85),       # painted steel: spikes, coil, pole
    "sky": (SKY, 0.5, 0.0),              # toy-plastic accents
}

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


def lathe(kit, name, profile, segments, location, mat, rotation=(0, 0, 0)):
    """Revolve an open (radius, z) profile about local Z; profile points at radius 0 close into fans."""
    bm = bmesh.new()
    rings = []
    for radius, z in profile:
        if radius == 0.0:
            rings.append([bm.verts.new((0.0, 0.0, z))] * segments)
        else:
            rings.append([bm.verts.new((radius * math.cos(2 * math.pi * i / segments),
                                        radius * math.sin(2 * math.pi * i / segments), z))
                          for i in range(segments)])
    for lower, upper in zip(rings, rings[1:]):
        for i in range(segments):
            j = (i + 1) % segments
            corners = [lower[i], lower[j], upper[j], upper[i]]
            unique = list(dict.fromkeys(corners))
            if len(unique) >= 3:
                bm.faces.new(unique)
    return flat(kit._add(name, bm, mat, location, rotation))


def star_profile(outer, inner, points=5):
    """(x, z) outline of a star with its first point straight up."""
    outline = []
    for i in range(points * 2):
        radius = outer if i % 2 == 0 else inner
        angle = HALF_PI + math.pi * i / points
        outline.append((radius * math.cos(angle), radius * math.sin(angle)))
    return outline[::-1]  # clockwise in XZ so extrude() caps face outward


def floating_platform(kit):
    """3 x 3 x 1 m sky island: a rounded turf cap over a brick block, grass drips, gold studs and a keel."""
    # Turf cap: a soft rounded box 0.38 m thick whose top is the walkable surface (z = 1.0).
    flat(kit.box("Turf cap", (3.0, 3.0, 0.38), (0, 0, 0.81), "grass", bevel=0.11, bevel_segments=3))
    # Grass drips spill over the middle of each edge, exaggerated and chunky.
    for index, (x, y, sx, sy) in enumerate(((0.0, 1.47, 0.9, 0.2), (1.47, 0.35, 0.2, 0.8),
                                            (-0.3, -1.47, 0.8, 0.2), (-1.47, -0.4, 0.2, 0.7))):
        flat(kit.box(f"Grass drip {index + 1}", (sx, sy, 0.34), (x, y, 0.56), "grass", bevel=0.07))
    # Brick block with a glazed course, tucked 15 cm inside the cap.
    flat(kit.box("Brick block", (2.7, 2.7, 0.5), (0, 0, 0.42), "brick", bevel=BEVEL))
    flat(kit.box("Glazed course", (2.78, 2.78, 0.09), (0, 0, 0.36), "brick_glazed", bevel=0.02))
    # Keel: an inverted, chamfered frustum so the island reads as floating from below.
    chamfer(kit.cylinder("Keel", 0.55, 0.2, (0, 0, 0.1), "brick_glazed", segments=8, radius_top=1.15,
                         rotation=(0, 0, math.pi / 8)))
    # One gold stud per side of the brick block (fronts toward +Y first).
    for index, angle in enumerate((HALF_PI, 0.0, -HALF_PI, math.pi)):
        x, y = 1.37 * math.cos(angle), 1.37 * math.sin(angle)
        flat(kit.box(f"Gold stud {index + 1}", (0.22, 0.22, 0.22), (x, y, 0.45), "gold", bevel=0.04,
                     rotation=(0, 0, angle)))
    for side in (-1, 1):
        kit.sphere(f"Faceted hanging crystal {side}", 0.28, (side * 0.85, 0.45, 0.35), "sky",
                   segments=6, ring_count=4, scale=(0.65, 0.65, 0.95))
    kit.export_asset("floating_platform", triangle_budget=900, lod_ratio=LOD_RATIO, collision="box",
                     collision_cap=COLLISION_CAP)


def coin(kit):
    """0.5 m coin standing on its rim: chamfered gold rim, satin faces and a mirror-gold star raised on both sides."""
    radius, face = 0.25, 0.028
    # Closed disc and raised toroidal rim preserve the silhouette even at small screen sizes.
    flat(kit.cylinder("Coin satin disc", 0.225, 2 * face, (0, 0, radius), "gold_satin", segments=16,
                      rotation=(-HALF_PI, 0, 0)))
    kit.torus("Coin sculpted rim", 0.222, 0.028, (0, 0, radius), "gold", major_segments=16,
              minor_segments=4, rotation=(-HALF_PI, 0, 0))
    # Raised star through the coin: it stands 1.2 cm proud of both faces.
    kit.extrude("Coin star", star_profile(0.13, 0.055), 2 * face + 0.024, (0, 0, radius), "gold_mirror")
    kit.export_asset("coin", triangle_budget=300, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def spring_pad(kit):
    """1.0 m spring pad: rounded brick base, a chunky sky-steel coil and a glazed launch cap with a gold rim."""
    chamfer(kit.cylinder("Base", 0.5, 0.14, (0, 0, 0.07), "brick", segments=12), width=0.04)
    for index in range(4):
        flat(kit.box(f"Base bolt {index + 1}", (0.1, 0.1, 0.06),
                     (0.4 * math.cos(math.pi / 4 + index * HALF_PI), 0.4 * math.sin(math.pi / 4 + index * HALF_PI),
                      0.16), "gold", bevel=0.02, rotation=(0, 0, math.pi / 4 + index * HALF_PI)))
    # Coil: three fat hoops, alternately tilted so they read as a spring rather than stacked washers.
    for index, z in enumerate((0.21, 0.31, 0.41)):
        tilt = 0.09 if index % 2 == 0 else -0.09
        flat(kit.torus(f"Coil {index + 1}", 0.25, 0.04, (0, 0, z), "sky_metal", major_segments=10,
                       minor_segments=4, rotation=(tilt, 0, 0)))
    flat(kit.cylinder("Coil core", 0.12, 0.3, (0, 0, 0.3), "sky_metal", segments=6))
    # Launch cap: a squat pill-like puck whose top is 0.56 m.
    chamfer(kit.cylinder("Launch cap", 0.44, 0.1, (0, 0, 0.5), "brick_glazed", segments=14), width=0.035)
    flat(kit.ring("Cap rim", 0.46, 0.4, 0.04, (0, 0, 0.47), "gold", segments=14))
    flat(kit.cylinder("Cap button", 0.16, 0.03, (0, 0, 0.565), "sky", segments=6))
    kit.export_asset("spring_pad", triangle_budget=800, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def spike_hazard(kit):
    """1 x 1 m spike tile: a brick plate with a glazed rim and nine sky-steel spikes with gold tips."""
    flat(kit.box("Plate", (1.0, 1.0, 0.1), (0, 0, 0.05), "brick", bevel=BEVEL))
    flat(kit.box("Glazed rim", (0.9, 0.9, 0.04), (0, 0, 0.12), "brick_glazed", bevel=0.02))
    for row in range(3):
        for column in range(3):
            x, y = (column - 1) * 0.3, (row - 1) * 0.3
            height = 0.5 if (row, column) == (1, 1) else 0.42
            flat(kit.cylinder(f"Spike {row * 3 + column + 1}", 0.12, height * 0.8, (x, y, 0.14 + height * 0.4),
                              "sky_metal", segments=6, radius_top=0.04))
            flat(kit.cylinder(f"Spike tip {row * 3 + column + 1}", 0.042, height * 0.2,
                              (x, y, 0.14 + height * 0.9), "gold", segments=6, radius_top=0.004))
    for side in (-1, 1):
        kit.box(f"Hazard side marker {side}", (0.12, 0.75, 0.03), (side * 0.43, 0, 0.145), "gold")
    kit.export_asset("spike_hazard", triangle_budget=500, lod_ratio=LOD_RATIO, collision="box",
                     collision_cap=COLLISION_CAP)


def goal_flag(kit):
    """3.5 m goal flag: stepped brick plinth, sky-steel pole, gold ball finial and a grass pennant with a gold star."""
    flat(kit.box("Plinth", (0.9, 0.9, 0.2), (0, 0, 0.1), "brick", bevel=0.04))
    flat(kit.box("Plinth step", (0.6, 0.6, 0.14), (0, 0, 0.27), "brick_glazed", bevel=BEVEL))
    pole_bottom, pole_top = 0.34, 3.26
    flat(kit.cylinder("Pole", 0.06, pole_top - pole_bottom, (0, 0, (pole_bottom + pole_top) / 2), "sky_metal",
                      segments=8))
    flat(kit.cylinder("Pole collar", 0.1, 0.12, (0, 0, pole_bottom + 0.06), "gold", segments=8))
    # Ball finial: a faceted sphere whose top is exactly 3.5 m.
    # Lathed rather than bmesh.ops.create_uvsphere, whose pole faces export in a run-dependent order.
    sphere = [(0.12 * math.cos(math.pi * (step / 6 - 0.5)), 0.12 * math.sin(math.pi * (step / 6 - 0.5)))
              for step in range(7)]
    sphere[0], sphere[-1] = (0.0, -0.12), (0.0, 0.12)
    lathe(kit, "Finial", sphere, 10, (0, 0, 3.38), "gold")
    # Pennant flies toward +X; its faces point along +Y (the prop's front). The tail is notched.
    pennant = [(0.06, 0.0), (1.35, -0.1), (1.05, -0.45), (1.35, -0.8), (0.06, -0.9)]
    kit.extrude("Pennant", pennant, 0.05, (0, 0, 3.2), "grass", bevel=0.02)
    kit.extrude("Pennant star", star_profile(0.2, 0.085), 0.07, (0.58, 0, 2.75), "gold")
    kit.torus("Beacon crown", 0.18, 0.035, (0, 0, 3.22), "gold", major_segments=10, minor_segments=4)
    kit.export_asset("goal_flag", triangle_budget=600, lod_ratio=LOD_RATIO, collision="box",
                     collision_cap=COLLISION_CAP)


def gem(kit):
    """Faceted blue crystal with a gold girdle and five-point crown."""
    kit.lathe("Crystal", [(0.02, 0), (0.28, 0.24), (0.22, 0.46), (0.02, 0.72)],
              (0, 0, 0), "sky", segments=6)
    kit.ring("Gold girdle", 0.29, 0.24, 0.045, (0, 0, 0.24), "gold", segments=6)
    kit.extrude("Star glint", star_profile(0.1, 0.045), 0.035, (0, -0.24, 0.36), "gold_mirror")
    kit.export_asset("gem", triangle_budget=300, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def checkpoint_beacon(kit):
    """Toy checkpoint lighthouse with a stepped plinth and a floating crystal halo."""
    kit.lathe("Beacon plinth", [(0.55, 0), (0.55, 0.14), (0.38, 0.23), (0.32, 0.32)],
              (0, 0, 0), "brick_glazed", segments=12)
    kit.cylinder("Beacon column", 0.13, 1.1, (0, 0, 0.85), "sky_metal", segments=8)
    kit.sphere("Beacon lantern", 0.32, (0, 0, 1.65), "gold", segments=8, ring_count=4,
               scale=(0.8, 0.8, 1.4))
    kit.torus("Checkpoint halo", 0.44, 0.055, (0, 0, 1.65), "grass", major_segments=12, minor_segments=4)
    kit.export_asset("checkpoint_beacon", triangle_budget=600, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def goal_arch(kit):
    """Freestanding toy rainbow gate framing the final jump with a star keystone."""
    kit.arch("Grass arch", 1.65, 1.95, 0.45, (0, 0, 1.3), "grass", segments=16, leg_height=1.3)
    kit.arch("Gold inner arch", 1.48, 1.58, 0.52, (0, 0, 1.3), "gold", segments=16, leg_height=1.3)
    for side in (-1, 1):
        kit.box(f"Arch footing {side}", (0.85, 0.85, 0.22), (side * 1.8, 0, 0.11), "brick", bevel=0.06)
    kit.extrude("Goal star", star_profile(0.46, 0.2), 0.6, (0, 0, 3.28), "gold_mirror", bevel=0.02)
    for side in (-1, 1):
        for z in (0.5, 1.14):
            kit.box("Marquee stripe", (0.594, 0.584, 0.146), (side * 1.729, 0, z), "sky", bevel=0.038)
    kit.export_asset("goal_arch", triangle_budget=850, lod_ratio=LOD_RATIO, collision="box",
                     collision_cap=COLLISION_CAP)


def platformer_clockwork_gear_bridge(kit):
    """Toy brass causeway carried by meshing gear cheeks and suspended counterweights."""
    for side in (-1, 1):
        kit.box("Bridge landing", (1.3, 2.8, 0.4), (side * 3.75, 0, 0.2), "brick", bevel=0.09)
        kit.box("Landing turf", (1.35, 2.85, 0.16), (side * 3.75, 0, 0.48), "grass", bevel=0.06)
        kit.box("Clockwork pier", (0.45, 0.45, 1.4), (side * 3.75, 0, 1.1), "sky_metal", bevel=0.06)
    kit.box("Bridge spine", (7.6, 1.65, 0.26), (0, 0, 1.45), "brick_glazed", bevel=0.06)
    for i in range(15):
        kit.box("Causeway brass tread", (0.46, 1.8, 0.09), (-3.5 + i * 0.5, 0, 1.63),
                "gold_satin", bevel=0.025)
    for y in (-1.0, 1.0):
        for i, x in enumerate((-2.6, -0.87, 0.87, 2.6)):
            radius, teeth = 0.9, 14
            profile = []
            for tooth in range(teeth * 4):
                angle = math.tau * tooth / (teeth * 4) + (0.11 if i % 2 else 0)
                r = radius if tooth % 4 in (1, 2) else radius * 0.84
                profile.append((r * math.cos(angle), r * math.sin(angle)))
            kit.extrude("Meshing gear", profile, 0.16, (x, y, 1.17), "gold", bevel=0.012)
            kit.cylinder("Gear inset", 0.57, 0.18, (x, y, 1.17), "brick_glazed", segments=14,
                         rotation=(HALF_PI, 0, 0))
            kit.ring("Gear hub ring", 0.24, 0.13, 0.23, (x, y, 1.17), "sky_metal", segments=12,
                     rotation=(HALF_PI, 0, 0))
            kit.cylinder("Gear axle", 0.1, 0.3, (x, y, 1.17), "gold_mirror", segments=8,
                         rotation=(HALF_PI, 0, 0))
            for spoke in range(5):
                a = math.tau * spoke / 5
                kit.box("Gear spoke", (0.1, 0.21, 0.47),
                        (x + 0.34 * math.sin(a), y, 1.17 + 0.34 * math.cos(a)), "gold_satin",
                        bevel=0.02, rotation=(0, a, 0))
        kit.box("Upper handrail", (8.1, 0.11, 0.11), (0, y, 2.35), "sky_metal", bevel=0.03)
        for x in (-3.75, 0, 3.75):
            kit.box("Rail post", (0.12, 0.12, 0.95), (x, y, 1.93), "sky_metal", bevel=0.025)
            kit.sphere("Rail finial", 0.13, (x, y, 2.5), "gold", segments=8, ring_count=4)
    for side in (-1, 1):
        kit.box("Counterweight hanger", (0.065, 0.065, 1.2), (side * 3.0, 0, 0.95), "sky_metal")
        kit.box("Hanging counterweight", (0.55, 0.85, 0.46), (side * 3.0, 0, 0.44),
                "brick", bevel=0.08)
        kit.box("Weight gilding", (0.58, 0.88, 0.08), (side * 3.0, 0, 0.44), "gold")
    kit.export_asset("platformer_clockwork_gear_bridge", triangle_budget=11000, lod_ratio=LOD_RATIO,
                     collision="box", collision_cap=COLLISION_CAP)


def platformer_crystal_bell_tower(kit):
    """Whimsical open belfry with four arches, a floating crystal chime and a swept pointed roof."""
    for radius, depth, z, mat in ((1.6, 0.3, 0.15, "brick"), (1.4, 0.2, 0.4, "brick_glazed"),
                                   (1.22, 0.18, 0.59, "gold_satin")):
        kit.cylinder("Stepped tower footing", radius, depth, (0, 0, z), mat, segments=8,
                     rotation=(0, 0, math.pi / 8))
    for side in (-1, 1):
        for depth in (-1, 1):
            kit.box("Belfry pillar", (0.35, 0.35, 4.75), (side * 0.88, depth * 0.88, 3.05),
                    "sky_metal", bevel=0.08, bevel_segments=2)
            for z in (1.0, 2.7, 4.8):
                kit.box("Pillar gold collar", (0.43, 0.43, 0.16), (side * 0.88, depth * 0.88, z),
                        "gold", bevel=0.04)
    for side in (-1, 1):
        kit.arch("Front belfry arch", 0.71, 0.91, 0.2, (0, side * 0.88, 4.35), "brick_glazed",
                 segments=12)
        kit.arch("Side belfry arch", 0.71, 0.91, 0.2, (side * 0.88, 0, 4.35), "brick_glazed",
                 segments=12, rotation=(0, 0, HALF_PI))
    kit.cylinder("Roof cornice", 1.42, 0.24, (0, 0, 5.38), "gold_satin", segments=8,
                 rotation=(0, 0, math.pi / 8))
    kit.lathe("Swept bell roof", [(1.55, 5.5), (1.3, 5.65), (0.98, 6.0), (0.48, 6.8),
                                    (0.18, 7.25), (0.04, 7.5)], (0, 0, 0), "grass", segments=8)
    kit.torus("Roof trim", 1.35, 0.075, (0, 0, 5.59), "gold", major_segments=16, minor_segments=4)
    kit.sphere("Roof finial", 0.16, (0, 0, 7.6), "gold_mirror", segments=8, ring_count=4)
    kit.ring("Suspension halo", 0.58, 0.49, 0.09, (0, 0, 4.75), "gold", segments=16)
    kit.cylinder("Crystal suspension", 0.035, 0.4, (0, 0, 4.55), "gold", segments=6)
    kit.lathe("Floating crystal chime", [(0.035, 2.25), (0.5, 3.15), (0.45, 3.75), (0.035, 4.35)],
              (0, 0, 0), "sky", segments=6)
    kit.ring("Crystal girdle", 0.52, 0.43, 0.1, (0, 0, 3.15), "gold_mirror", segments=6)
    for index in range(3):
        a = math.tau * index / 3
        kit.cylinder("Chime striker", 0.055, 1.2, (0.7 * math.cos(a), 0.7 * math.sin(a), 3.5),
                     "gold_satin", segments=8)
    kit.export_asset("platformer_crystal_bell_tower", triangle_budget=7000, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def platformer_spring_launcher_pad(kit):
    """Mechanical jump plinth with a continuous helical spring and a bright chevron launch cap."""
    kit.cylinder("Launcher foundation", 1.2, 0.2, (0, 0, 0.1), "brick", segments=12)
    kit.ring("Foundation gold trim", 1.21, 1.08, 0.09, (0, 0, 0.19), "gold", segments=16)
    for i in range(6):
        a = math.tau * i / 6
        kit.cylinder("Launcher footing bolt", 0.08, 0.08,
                     (0.98 * math.cos(a), 0.98 * math.sin(a), 0.25), "sky_metal", segments=6)
    # Tube rings follow one continuous helix, joined into a closed manifold spring mesh.
    bm = bmesh.new()
    rings = []
    steps, tube_sides = 120, 6
    for i in range(steps + 1):
        t = i / steps
        a = t * math.tau * 4
        rings.append([bm.verts.new(((0.67 + 0.07 * math.cos(math.tau * j / tube_sides)) * math.cos(a),
                                    (0.67 + 0.07 * math.cos(math.tau * j / tube_sides)) * math.sin(a),
                                    0.32 + 0.94 * t + 0.07 * math.sin(math.tau * j / tube_sides)))
                      for j in range(tube_sides)])
    for lower, upper in zip(rings, rings[1:]):
        for j in range(tube_sides):
            n = (j + 1) % tube_sides
            bm.faces.new((lower[j], lower[n], upper[n], upper[j]))
    bm.faces.new(rings[0][::-1])
    bm.faces.new(rings[-1])
    flat(kit._add("Continuous launcher spring", bm, "sky_metal", (0, 0, 0), (0, 0, 0)))
    kit.cylinder("Central piston", 0.19, 1.05, (0, 0, 0.8), "gold_satin", segments=12)
    kit.cylinder("Launch cap", 1.05, 0.2, (0, 0, 1.4), "brick_glazed", segments=16)
    kit.ring("Launch cap rim", 1.08, 0.94, 0.12, (0, 0, 1.43), "gold", segments=16)
    for y in (-0.42, 0, 0.42):
        # A shallow arrow outline is laid flat on the pad's upper face.
        kit.extrude("Launch chevron", [(-0.5, -0.15), (0, 0.14), (0.5, -0.15),
                    (0.5, 0.02), (0, 0.31), (-0.5, 0.02)], 0.035, (0, y, 1.515), "sky",
                    rotation=(HALF_PI, 0, 0))
    kit.export_asset("platformer_spring_launcher_pad", triangle_budget=5000, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def platformer_windmill_lift(kit):
    """Toy Ferris lift with swept sails and four independently level turf steps."""
    kit.box("Windmill foundation", (3.06, 2.5, 0.39), (0, 0, 0.195), "brick",
            bevel=0.12, bevel_segments=2)
    kit.box("Turf lip", (3.18, 2.44, 0.19), (0, 0, 0.42), "grass", bevel=0.084, bevel_segments=2)
    kit.extrude("Clockwork tower", [(-1.17, 0.48), (1.17, 0.48), (0.55, 3.25), (0, 3.91), (-0.55, 3.25)],
                1.12, (0, -0.54, 0), "brick", bevel=0.11)
    for side in (-1, 1):
        kit.box("Tower binding", (0.156, 1.21, 2.84), (side * 0.84, -0.54, 1.87), "gold",
                bevel=0.052, rotation=(0, -side * 0.21, 0))
    axis = (HALF_PI, 0, 0)
    hub = (0, 0.27, 3.07)
    flat(kit.cylinder("Main bearing", 0.42, 1.72, (0, -0.32, hub[2]), "sky_metal", 16, rotation=axis))
    flat(kit.ring("Flywheel hoop", 1.95, 1.82, 0.19, (0, 0.13, hub[2]), "gold", 32, axis))
    for i in range(4):
        a = math.pi / 7 + HALF_PI * i
        rotation = (0, a, 0)
        kit.extrude(f"Sail {i}", [(-0.14, 0.21), (0.18, 0.26), (0.74, 1.39), (0.45, 2.04),
                                  (-0.20, 2.09), (-0.36, 1.86)], 0.25, hub, "sky",
                    bevel=0.055, rotation=rotation)
        kit.extrude(f"Sail flash {i}", [(-0.11, 1.1), (0.48, 1.49), (0.41, 1.66), (-0.19, 1.38)],
                    0.043, (0, 0.4, hub[2]), "gold", bevel=0.016, rotation=rotation)
        x, z = 2.01 * math.sin(a), hub[2] + 2.01 * math.cos(a)
        flat(kit.cylinder(f"Step axle {i}", 0.15, 0.66, (x, 0.57, z), "gold", 12, rotation=axis))
        kit.box(f"Lift basket {i}", (1.38, 0.81, 0.39), (x, 0.84, z), "brick",
                bevel=0.115, bevel_segments=2)
        kit.box(f"Lift grass {i}", (1.43, 0.85, 0.17), (x, 0.84, z + 0.19), "grass",
                bevel=0.068, bevel_segments=2)
        for offset in (-0.44, 0, 0.44):
            flat(kit.cylinder("Basket rivet", 0.081, 0.067, (x + offset, 1.254, z - 0.024),
                              "gold", 8, rotation=axis))
    flat(kit.cylinder("Sun boss", 0.56, 0.26, (0, 0.49, hub[2]), "gold", 20, rotation=axis))
    flat(kit.cylinder("Enamel inset", 0.474, 0.05, (0, 0.625, hub[2]), "sky_metal", 20, rotation=axis))
    kit.extrude("Medallion star", star_profile(0.416, 0.21), 0.11, (0, 0.688, hub[2]), "gold", bevel=0.023)
    kit.export_asset("platformer_windmill_lift", triangle_budget=4700, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def check_lod_limits(kit):
    for record in kit.records:
        lod = record["variants"]["lod1"]["triangle_count"]
        if lod > LOD_LIMIT * record["triangle_count"]:
            raise RuntimeError(f"{record['name']}: LOD1 {lod} exceeds {LOD_LIMIT:.0%} of {record['triangle_count']}")


def main():
    args = spark_kit.parse_args()
    kit = ActionKit(args.repo, "SparkGamePlatformer", __file__, PALETTE, short="Platformer")
    kit.blend_path = kit.art_dir / "platformer_kit.blend"
    floating_platform(kit)
    coin(kit)
    spring_pad(kit)
    spike_hazard(kit)
    goal_flag(kit)
    gem(kit)
    checkpoint_beacon(kit)
    goal_arch(kit)
    platformer_clockwork_gear_bridge(kit)
    platformer_crystal_bell_tower(kit)
    platformer_spring_launcher_pad(kit)
    platformer_windmill_lift(kit)
    check_lod_limits(kit)
    kit.save_blend()
    kit.write_provenance()
    layout = {"goal_flag": (-4.51, -1.12, 0, -8), "floating_platform": (1.28, 0.28, 0, 8),
              "spring_pad": (1.9, 0.35, 1, 0), "spike_hazard": (-1.13, 1.55, 0, 8),
              "coin": (1.5, 0.31, 2.03, 12), "gem": (0.63, 0.31, 2.39, 165),
              "checkpoint_beacon": (3.78, 0.38, 0, 0), "goal_arch": (-1.77, -1.85, 0, -7),
              "platformer_clockwork_gear_bridge": (-1, -10.9, 0, 0),
              "platformer_crystal_bell_tower": (7, -4, 0, -12),
              "platformer_spring_launcher_pad": (-6, 2, 0, -8),
              "platformer_windmill_lift": (-9.1, -4.2, 0, -4)}
    studio_preview(kit, layout, 22, 9, (0.35, 0.61, 0.8))


main()
