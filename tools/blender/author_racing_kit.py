"""Author the SparkGameRacing "Circuit Racing" kit with Blender 5.2.1 LTS; Spark Open License 1.0.

Art direction (owner-approved): a sunlit circuit of asphalt, kerb stripes and a single sponsor accent
for speed read. Long low extrusions, rounded safety profiles and a repeated stripe rhythm. Every MTL
diffuse is one of four exact palette colours (asphalt #2E2F31, kerb red #D63A2F, kerb white #F2F2EE,
sponsor cyan #1FB5C9); shades differ only by roughness and metalness. Faceted flat shading, 2-4 cm
chamfers on hard edges, 3-5 materials per prop, no texture maps.

Props face Blender +Y, which the kit export (forward_axis='Z') writes as OBJ +Z. The pivot is the
ground-contact centre (Blender z = 0). RacingTrackSystem dresses the active track with the kit (see
Art/Blender/SparkGameRacing/README.md).

Run (the Workbench preview needs an OpenGL context; on a display-less Linux host wrap Blender in xvfb-run):
  PYTHONHOME=/usr xvfb-run -a blender -b --factory-startup --python-exit-code 1 \
    --python tools/blender/author_racing_kit.py -- --repo .
  python3 tools/blender/validate_kit.py Art/Blender/SparkGameRacing/provenance.json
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


ASPHALT = hex_rgb("#2E2F31")
KERB_RED = hex_rgb("#D63A2F")
KERB_WHITE = hex_rgb("#F2F2EE")
SPONSOR_CYAN = hex_rgb("#1FB5C9")

PALETTE = {
    "asphalt": (ASPHALT, 0.92, 0.0),           # concrete plinths, ballast feet, light housings
    "asphalt_rubber": (ASPHALT, 0.8, 0.0),     # tyres, cone base
    "kerb_red": (KERB_RED, 0.55, 0.0),         # painted kerb stripes, start-light lenses
    "kerb_white": (KERB_WHITE, 0.5, 0.0),      # painted kerb stripes, reflective cone bands
    "kerb_white_steel": (KERB_WHITE, 0.35, 0.6),  # white-painted steel truss
    "sponsor_cyan": (SPONSOR_CYAN, 0.3, 0.0),  # the single sponsor accent
}

BEVEL = 0.03          # default chamfer on hard edges (art direction: 2-4 cm)
SMALL_BEVEL = 0.02    # slender members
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
    # clamp_overlap can collapse a narrow face (the 8 cm barrier crown) onto coincident vertices;
    # weld them and drop the zero-area triangles they would otherwise export.
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-5)
    bmesh.ops.dissolve_degenerate(bm, dist=1e-5, edges=bm.edges)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.to_mesh(obj.data)
    bm.free()
    return flat(obj)


def arc_band(kit, name, inner_radius, outer_radius, depth, start, end, steps, mat, location):
    """Partial annulus in the XZ plane from angle start to end (radians), depth along Y, chamfered."""
    bm = bmesh.new()
    columns = []
    for index in range(steps + 1):
        angle = start + (end - start) * index / steps
        cos_a, sin_a = math.cos(angle), math.sin(angle)
        columns.append([bm.verts.new((radius * cos_a, y, radius * sin_a))
                        for radius in (outer_radius, inner_radius) for y in (-depth / 2, depth / 2)])
    # column = [outer front, outer back, inner front, inner back]
    for a, b in zip(columns, columns[1:]):
        for i, j in ((0, 2), (3, 1), (1, 0), (2, 3)):
            bm.faces.new((a[i], b[i], b[j], a[j]))
    for column in (columns[0], columns[-1]):
        bm.faces.new((column[0], column[2], column[3], column[1]))
    return chamfer(kit._add(name, bm, mat, location, (0, 0, 0)))


def cone_radius(z):
    """Traffic-cone body radius at height z (0.15 m above the base plate, 0.035 m at the 0.7 m tip)."""
    return 0.15 - (z - 0.05) * (0.115 / 0.65)


def barrier_segment(kit):
    """4.0 m concrete safety barrier: rounded Jersey profile in alternating kerb-painted 1 m blocks."""
    kit.box("Plinth", (4.0, 0.6, 0.08), (0, 0, 0.04), "asphalt", bevel=SMALL_BEVEL)
    # Rounded safety profile (x across the barrier = Blender Y, z up), laid in local XZ and extruded
    # along local Y; turning +90 degrees about Z runs the extrusion along Blender X.
    profile = [(-0.29, 0.08), (0.29, 0.08), (0.29, 0.18), (0.14, 0.34), (0.1, 0.78), (0.08, 0.86),
               (0.04, 0.9), (-0.04, 0.9), (-0.08, 0.86), (-0.1, 0.78), (-0.14, 0.34), (-0.29, 0.18)]
    for index, x in enumerate((-1.5, -0.5, 0.5, 1.5)):
        stripe = "kerb_red" if index % 2 == 0 else "kerb_white"
        block = kit.extrude(f"Barrier block {index + 1}", profile, 0.996, (x, 0, 0), stripe,
                            rotation=(0, 0, HALF_PI))
        chamfer(block, min_angle=math.radians(25))
    # Sponsor band across the middle two blocks, leaning back with the upper front face.
    lean = math.atan2(0.04, 0.44)
    kit.box("Sponsor band", (1.8, 0.03, 0.22), (0, 0.137, 0.56), "sponsor_cyan", bevel=0.012,
            rotation=(lean, 0, 0))
    for side in (-1, 1):
        kit.box(f"Anchor plate {side}", (0.25, 0.35, 0.06), (side * 1.65, 0, 0.11), "asphalt")
    kit.export_asset("barrier_segment", triangle_budget=700, lod_ratio=LOD_RATIO, collision="box",
                     collision_cap=COLLISION_CAP)


def traffic_cone(kit):
    """0.7 m traffic cone: square rubber base, red body with two reflective white bands."""
    kit.box("Base plate", (0.42, 0.42, 0.05), (0, 0, 0.025), "asphalt_rubber", bevel=SMALL_BEVEL)
    bands = [(0.05, 0.32, "kerb_red"), (0.32, 0.44, "kerb_white"), (0.44, 0.52, "kerb_red"),
             (0.52, 0.6, "kerb_white"), (0.6, 0.7, "kerb_red")]
    for index, (bottom, top, mat) in enumerate(bands):
        band = kit.cylinder(f"Cone band {index + 1}", cone_radius(bottom), top - bottom + 0.001,
                            (0, 0, (bottom + top) / 2), mat, segments=10, radius_top=cone_radius(top))
        if top >= 0.7:
            chamfer(band, width=0.01)  # the tip rim is only 3.5 cm wide
        else:
            flat(band)
    flat(kit.cylinder("Tip reflector", 0.025, 0.02, (0, 0, 0.705), "kerb_white", segments=6))
    kit.export_asset("traffic_cone", triangle_budget=300, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def checkpoint_arch(kit):
    """12 x 6 m checkpoint arch: red/white striped semicircle on ballast feet with a sponsor banner."""
    bands = 10
    for index in range(bands):
        start, end = math.pi * index / bands, math.pi * (index + 1) / bands
        arc_band(kit, f"Arch stripe {index + 1}", 5.2, 6.0, 0.9, start + 0.0003, end - 0.0003, 3,
                 "kerb_red" if index % 2 == 0 else "kerb_white", (0, 0, 0))
    for side in (-1, 1):
        kit.box(f"Ballast foot {'left' if side > 0 else 'right'}", (0.8, 1.4, 0.45), (side * 5.6, 0, 0.225),
                "asphalt", bevel=BEVEL)
        kit.box(f"Banner hanger {'left' if side > 0 else 'right'}", (0.06, 0.06, 0.5), (side * 2.0, 0, 4.62),
                "asphalt", bevel=SMALL_BEVEL)
    kit.box("Sponsor banner", (5.0, 0.12, 1.0), (0, 0, 3.9), "sponsor_cyan", bevel=BEVEL)
    kit.arch("Inner white racing halo", 4.95, 5.08, 0.16, (0, 0.48, 0), "kerb_white_steel", segments=20)
    for side in (-1, 1):
        kit.box(f"Timing sensor {side}", (0.26, 0.2, 0.42), (side * 5.2, 0.55, 1.35), "asphalt", bevel=0.02)
        kit.sphere(f"Timing lens {side}", 0.1, (side * 5.2, 0.67, 1.35), "sponsor_cyan",
                   segments=8, ring_count=4, scale=(1, 0.4, 1))
    kit.export_asset("checkpoint_arch", triangle_budget=1800, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def start_gantry(kit):
    """14 x 7 m start/finish gantry: striped towers, white truss beam, sponsor board, five start lights."""
    for side in (-1, 1):
        label = "left" if side > 0 else "right"
        x = side * 6.5
        kit.box(f"Footing {label}", (1.0, 1.2, 0.4), (x, 0, 0.2), "asphalt", bevel=BEVEL)
        for index in range(8):  # 0.65 m kerb stripes from the footing to the beam
            bottom = 0.4 + 0.65 * index
            kit.box(f"Tower {label} stripe {index + 1}", (0.8, 0.8, 0.646), (x, 0, bottom + 0.325),
                    "kerb_red" if index % 2 == 0 else "kerb_white", bevel=BEVEL)
    # Truss beam: two chords, verticals every 2 m and alternating diagonals between them.
    kit.box("Bottom chord", (14.0, 0.7, 0.2), (0, 0, 5.7), "kerb_white_steel", bevel=BEVEL)
    kit.box("Top chord", (14.0, 0.7, 0.2), (0, 0, 6.9), "kerb_white_steel", bevel=BEVEL)
    for index in range(7):
        x = -6.0 + 2.0 * index
        kit.box(f"Truss vertical {index + 1}", (0.12, 0.12, 1.0), (x, 0, 6.3), "kerb_white_steel",
                bevel=SMALL_BEVEL)
        if index < 6:
            tilt = math.atan2(2.0, 1.0) * (1 if index % 2 == 0 else -1)
            kit.box(f"Truss diagonal {index + 1}", (0.1, 0.1, math.hypot(2.0, 1.0)), (x + 1.0, 0, 6.3),
                    "kerb_white_steel", bevel=SMALL_BEVEL, rotation=(0, tilt, 0))
    kit.box("Sponsor board", (7.0, 0.08, 0.9), (0, 0.4, 6.3), "sponsor_cyan", bevel=SMALL_BEVEL)
    # Start lights hang under the beam centre, lenses facing the grid (+Y).
    for index in range(5):
        x = -2.0 + 1.0 * index
        kit.box(f"Light housing {index + 1}", (0.5, 0.35, 0.9), (x, 0, 5.15), "asphalt", bevel=BEVEL)
        for row, z in enumerate((5.36, 4.94)):
            flat(kit.cylinder(f"Light lens {index + 1}{'ab'[row]}", 0.14, 0.06, (x, 0.2, z), "kerb_red",
                              segments=10, rotation=(-HALF_PI, 0, 0)))
        kit.torus(f"Signal visor {index}", 0.19, 0.035, (x, 0.2, 5.36), "kerb_white_steel",
                  major_segments=10, minor_segments=4, rotation=(-HALF_PI, 0, 0))
    kit.export_asset("start_gantry", triangle_budget=2600, lod_ratio=LOD_RATIO, collision="box",
                     collision_cap=COLLISION_CAP)


def tyre_stack(kit):
    """1.2 m stack of four tyres (rubber / white / rubber / red) with a sponsor strap on the front."""
    for index, mat in enumerate(("asphalt_rubber", "kerb_white", "asphalt_rubber", "kerb_red")):
        tyre = kit.ring(f"Tyre {index + 1}", 0.32, 0.16, 0.298, (0, 0, 0.149 + 0.3 * index), mat, segments=14)
        chamfer(tyre)
    kit.box("Sponsor strap", (0.2, 0.03, 1.1), (0, 0.33, 0.6), "sponsor_cyan", bevel=0.012)
    for index in range(3):
        flat(kit.cylinder(f"Tyre hub spacer {index}", 0.12, 0.05, (0, 0, 0.3 + index * 0.3),
                          "kerb_white_steel", segments=8))
    kit.export_asset("tyre_stack", triangle_budget=1200, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def race_car(kit):
    """4.2 m single-seat racer with a wedge nose, aerodynamic sidepods and four exposed wheels."""
    profile = [(-2.05, 0.22), (-1.82, 0.48), (-0.6, 0.62), (0.25, 0.55), (1.9, 0.3), (2.1, 0.17)]
    kit.extrude("Carbon keel", profile, 0.72, (0, 0, 0.12), "asphalt", bevel=0.03,
                rotation=(0, 0, HALF_PI))
    for side in (-1, 1):
        kit.box(f"Aerodynamic sidepod {side}", (0.55, 2.15, 0.36), (side * 0.57, -0.32, 0.47),
                "kerb_white", bevel=0.12, bevel_segments=2)
        kit.box(f"Cooling duct {side}", (0.28, 0.55, 0.1), (side * 0.58, -0.5, 0.69), "asphalt", bevel=0.03)
        for axle in (-1.2, 1.25):
            kit.lathe(f"Sculpted tyre {side} {axle}", [(0.29, -0.18), (0.36, -0.13),
                      (0.36, 0.13), (0.29, 0.18)], (side * 0.87, axle, 0.36),
                      "asphalt_rubber", segments=16, rotation=(0, HALF_PI, 0))
            flat(kit.cylinder(f"Alloy wheel {side} {axle}", 0.19, 0.38, (side * 0.87, axle, 0.36),
                              "kerb_white_steel", segments=10, rotation=(0, HALF_PI, 0)))
            kit.arch(f"Wheel arch {side} {axle}", 0.39, 0.43, 0.14, (side * 0.88, axle, 0.36),
                     "sponsor_cyan", segments=10, rotation=(0, 0, HALF_PI))
        kit.box(f"Rear wing upright {side}", (0.07, 0.25, 0.52), (side * 0.54, -1.6, 0.77), "asphalt")
    kit.box("Front splitter", (1.75, 0.36, 0.1), (0, 1.8, 0.23), "kerb_white", bevel=0.03)
    kit.box("Rear spoiler", (1.95, 0.38, 0.1), (0, -1.65, 1.04), "sponsor_cyan", bevel=0.03)
    kit.sphere("Cockpit canopy", 0.5, (0, -0.12, 0.69), "asphalt", segments=12, ring_count=6,
               scale=(0.65, 1.15, 0.65))
    kit.box("Nose racing stripe", (0.16, 1.4, 0.06), (0, 0.98, 0.59), "sponsor_cyan", bevel=0.02)
    for side in (-1, 1):
        kit.box("Wing endplate", (0.081, 0.573, 0.314), (side * 0.96, -1.689, 1.047),
                "sponsor_cyan", bevel=0.022)
        kit.box("Front canard", (0.09, 0.44, 0.212), (side * 0.849, 1.809, 0.251),
                "sponsor_cyan", bevel=0.022)
        for axle in (-1.2, 1.25):
            kit.ring("Wheel lip", 0.239, 0.198, 0.055, (side * 1.052, axle, 0.36), "sponsor_cyan",
                     segments=12, rotation=(0, HALF_PI, 0))
            kit.box("Control arm", (0.626, 0.091, 0.093), (side * 0.531, axle, 0.382), "asphalt")
    kit.export_asset("race_car", triangle_budget=2600, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def grandstand(kit):
    """Open grandstand with ascending coloured benches, roof ribs and visible rear bracing."""
    for row in range(4):
        y, z = -1.5 + row, 0.35 + row * 0.65
        kit.box(f"Tier deck {row}", (11, 1, 0.18), (0, y, z), "asphalt")
        kit.box(f"Bench row {row}", (10.5, 0.45, 0.16), (0, y + 0.18, z + 0.32),
                "kerb_red" if row % 2 else "sponsor_cyan", bevel=0.03)
    for side in (-1, 1):
        kit.box(f"Roof column {side}", (0.18, 0.18, 4.5), (side * 5.25, 1.8, 2.25), "kerb_white_steel")
        kit.box(f"Diagonal support {side}", (0.14, 4.7, 0.14), (side * 5.25, 0, 1.55),
                "kerb_white_steel", rotation=(0.58, 0, 0))
    kit.box("Canopy roof", (12, 5, 0.18), (0, 0, 4.6), "kerb_white_steel", bevel=0.04)
    kit.box("Sponsor fascia", (11.5, 0.15, 0.6), (0, -2.5, 4.35), "sponsor_cyan", bevel=0.03)
    # Sloping steel risers support each seat tier all the way to the ground.
    for x in (-4.79, 0, 4.79):
        kit.extrude("Raker", [(-1.976, 0), (1.944, 0), (1.944, 2.27), (1.086, 2.27),
                    (1.086, 1.61), (0.021, 1.61), (0.021, 0.974), (-0.97, 0.974),
                    (-0.97, 0.313), (-1.976, 0.313)], 0.174, (x, 0, 0), "kerb_white_steel",
                    rotation=(0, 0, HALF_PI))
        kit.box("Canopy column", (0.161, 0.167, 4.473), (x, 1.72, 2.2365), "asphalt")
        kit.box("Cantilever", (0.145, 5.01, 0.16), (x, 0, 4.341), "asphalt", rotation=(0.059, 0, 0))
    for row in range(4):
        for x in (-3.53, 0, 3.53):
            kit.box("Seat rail", (3.17, 0.151, 0.352), (x, -1.31 + row, 0.505 + row * 0.65), "asphalt")
            kit.box("Seat back", (3.196, 0.105, 0.374), (x, -1.077 + row, 0.872 + row * 0.65),
                    "kerb_red" if row % 2 else "sponsor_cyan", bevel=0.013, rotation=(-0.149, 0, 0))
    kit.export_asset("grandstand", triangle_budget=1400, lod_ratio=LOD_RATIO, collision="box",
                     collision_cap=COLLISION_CAP)


def racing_start_finish_timing_gantry(kit):
    """Open lattice timing bridge with checkered fins and five double start-light pods."""
    for side in (-1, 1):
        x = side * 7.1
        # The flat ballast underside keeps ground contact through collapse decimation.
        kit.box(f"Timing ballast {side}", (1.25, 2.4, 0.34), (x, 0, 0.17), "asphalt")
        for y in (-0.6, 0.6):
            for dx in (-0.32, 0.32):
                kit.box("Tower chord", (0.14, 0.14, 6.4), (x + dx, y, 3.48), "kerb_white_steel",
                        bevel=0.025)
            for row in range(5):
                kit.box("Tower crossbar", (0.78, 0.11, 0.1), (x, y, 0.7 + row * 1.2), "kerb_red")
                kit.box("Tower diagonal", (0.09, 0.09, 1.36), (x, y, 1.18 + row * 1.2),
                        "kerb_white_steel", rotation=(0, (-1 if row % 2 else 1) * 0.56, 0))
        kit.box("Checkered fin", (0.72, 0.16, 2.8), (x, 0.76, 5.6), "asphalt", bevel=0.025)
        for row in range(7):
            for col in range(2):
                kit.box("Flag tile", (0.34, 0.04, 0.38),
                        (x - 0.18 + col * 0.36, 0.86, 4.42 + row * 0.4),
                        "kerb_white" if (row + col) % 2 else "asphalt")
    for y in (-0.56, 0.56):
        for z in (6.25, 7.25):
            kit.box("Timing bridge chord", (15.6, 0.16, 0.16), (0, y, z), "kerb_white_steel",
                    bevel=0.025)
        for col in range(12):
            kit.box("Bridge diagonal", (0.1, 0.1, 1.65), (-7.15 + col * 1.3, y, 6.75),
                    "kerb_white_steel", rotation=(0, 0.92 if col % 2 else -0.92, 0))
    kit.box("Timing display bezel", (7.1, 0.22, 0.92), (0, 0.65, 6.72), "asphalt", bevel=0.04)
    # Segmented LED strokes make the timing board readable without textures or text fonts.
    for digit in range(6):
        x = -2.7 + digit * 1.08
        for dx, z, width, height in ((0, 6.98, 0.48, 0.055), (0, 6.72, 0.48, 0.055),
                                      (0, 6.46, 0.48, 0.055), (-0.26, 6.85, 0.055, 0.2),
                                      (0.26, 6.59, 0.055, 0.2)):
            kit.box("LED timing segment", (width, 0.035, height), (x + dx, 0.78, z), "sponsor_cyan")
    for col in range(5):
        x = (col - 2) * 0.95
        kit.box("Start pod hanger", (0.1, 0.14, 0.38), (x, 0, 5.98), "kerb_white_steel")
        kit.box("Start pod", (0.62, 0.48, 1.02), (x, 0, 5.32), "asphalt", bevel=0.06)
        for z in (5.08, 5.55):
            kit.ring("Start lens bezel", 0.205, 0.16, 0.07, (x, 0.27, z), "kerb_white_steel",
                     segments=12, rotation=(HALF_PI, 0, 0))
            kit.cylinder("Start lens", 0.155, 0.06, (x, 0.3, z), "kerb_red", segments=12,
                         rotation=(HALF_PI, 0, 0))
    kit.export_asset("racing_start_finish_timing_gantry", triangle_budget=9000, lod_ratio=LOD_RATIO,
                     collision="box", collision_cap=COLLISION_CAP)


def racing_pit_lane_service_bay(kit):
    """Cantilevered pit workshop with articulated tool booms and a four-wheel storage rack."""
    kit.box("Service apron", (8.4, 6, 0.18), (0, 0, 0.09), "asphalt")
    for side in (-1, 1):
        kit.box("Pit lane stripe", (0.18, 5.7, 0.025), (side * 3.6, 0, 0.195), "kerb_white")
        kit.box("Canopy pillar", (0.3, 0.34, 4.0), (side * 3.45, -2.35, 2.18),
                "kerb_white_steel", bevel=0.035)
        kit.box("Swept canopy support", (0.19, 5.35, 0.2), (side * 3.45, -0.15, 4.1),
                "kerb_white_steel", bevel=0.03, rotation=(-0.12, 0, 0))
        kit.box("Pit canopy stay", (0.16, 0.16, 2.5), (side * 3.45, -1.5, 3.1),
                "kerb_red", rotation=(-0.7, 0, 0))
    kit.box("Canopy roof", (8.15, 5.7, 0.16), (0, -0.1, 4.45), "kerb_white_steel",
            bevel=0.05, rotation=(-0.045, 0, 0))
    kit.box("Cyan pit fascia", (8.2, 0.16, 0.42), (0, 2.72, 4.26), "sponsor_cyan", bevel=0.03)
    for x in (-2.6, 0, 2.6):
        kit.box("Undercanopy strip", (1.5, 0.2, 0.06), (x, 1.3, 4.25), "kerb_white")
    kit.box("Tool chest", (1.55, 0.8, 1.18), (-2.65, -2.05, 0.77), "kerb_red", bevel=0.05)
    for row in range(4):
        kit.box("Chest drawer", (1.4, 0.035, 0.2), (-2.65, -1.63, 0.4 + row * 0.25), "asphalt")
        kit.box("Drawer handle", (0.55, 0.07, 0.04), (-2.65, -1.59, 0.45 + row * 0.25),
                "kerb_white_steel")
    for side in (-1, 1):
        x = side * 2.1
        kit.cylinder("Tool boom pivot", 0.19, 0.24, (x, -1.4, 3.75), "kerb_red", segments=12)
        kit.box("Tool boom arm", (0.15, 2.4, 0.18), (x, -0.3, 3.78), "sponsor_cyan", bevel=0.03,
                rotation=(0, 0, -side * 0.22))
        kit.cylinder("Suspended hose", 0.045, 2.2, (x + side * 0.23, 0.75, 2.62), "asphalt_rubber",
                     segments=8)
        kit.box("Pneumatic wrench", (0.36, 0.14, 0.27), (x + side * 0.23, 0.75, 1.5),
                "kerb_white_steel", bevel=0.025)
    for x in (0.8, 3.2):
        kit.box("Rack upright", (0.13, 0.8, 1.45), (x, -2.1, 0.905), "kerb_white_steel")
    for z in (0.4, 1.3):
        kit.box("Rack rail", (2.5, 0.14, 0.12), (2, -1.75, z), "kerb_white_steel")
    for x in (1.15, 1.7, 2.25, 2.8):
        kit.ring("Spare tire", 0.39, 0.22, 0.28, (x, -2.1, 0.82), "asphalt_rubber", segments=16,
                 rotation=(0, HALF_PI, 0))
    kit.export_asset("racing_pit_lane_service_bay", triangle_budget=6500, lod_ratio=LOD_RATIO,
                     collision="box", collision_cap=COLLISION_CAP)


def racing_aero_prototype_car(kit):
    """Low endurance prototype, nose +Y, with transverse X axles and four upright racing slicks."""
    profile = [(-2.48, 0.18), (-2.28, 0.46), (-1.5, 0.65), (0.7, 0.62), (2.35, 0.32), (2.55, 0.16)]
    kit.extrude("Prototype carbon keel", profile, 1.44, (0, 0, 0), "asphalt", bevel=0.025,
                rotation=(0, 0, HALF_PI))
    kit.box("Front splitter", (2.12, 0.65, 0.075), (0, 2.22, 0.16), "asphalt", bevel=0.02)
    kit.box("Sculpted nose", (1.6, 1.4, 0.24), (0, 1.55, 0.4), "kerb_white", bevel=0.11,
            bevel_segments=2, rotation=(-0.08, 0, 0))
    kit.sphere("Teardrop canopy", 0.68, (0, -0.08, 0.79), "asphalt", segments=16, ring_count=8,
               scale=(0.7, 1.4, 0.65))
    kit.box("Canopy roof stripe", (0.12, 0.82, 0.055), (0, -0.08, 1.23), "sponsor_cyan", bevel=0.018)
    kit.box("Nose racing stripe", (0.22, 1.5, 0.035), (0, 1.48, 0.553), "sponsor_cyan",
            rotation=(-0.08, 0, 0))
    for side in (-1, 1):
        kit.box("Sidepod shoulder", (0.43, 2.7, 0.38), (side * 0.75, -0.2, 0.55),
                "kerb_white", bevel=0.14, bevel_segments=3)
        kit.box("Side cooling intake", (0.045, 0.68, 0.19), (side * 0.979, -0.6, 0.57),
                "asphalt", bevel=0.025)
        for axle in (-1.58, 1.58):
            # A local-Z lathe rotates 90 degrees about Y, placing its axis along X.
            # The tire's circular cross-section therefore remains vertical after Y-up export.
            kit.lathe("Prototype slick", [(0.32, -0.16), (0.4, -0.12), (0.4, 0.12), (0.32, 0.16)],
                      (side * 0.96, axle, 0.4), "asphalt_rubber", segments=24,
                      rotation=(0, HALF_PI, 0))
            kit.cylinder("Forged wheel", 0.235, 0.335, (side * 0.96, axle, 0.4),
                         "kerb_white_steel", segments=12, rotation=(0, HALF_PI, 0))
            kit.ring("Cyan wheel rim", 0.265, 0.22, 0.04, (side * 1.135, axle, 0.4),
                     "sponsor_cyan", segments=16, rotation=(0, HALF_PI, 0))
            kit.cylinder("Central wheel nut", 0.065, 0.36, (side * 0.96, axle, 0.4),
                         "kerb_red", segments=6, rotation=(0, HALF_PI, 0))
            kit.arch("Aerodynamic fender", 0.43, 0.51, 0.4, (side * 0.96, axle, 0.4),
                     "kerb_white", segments=14, rotation=(0, 0, HALF_PI))
        kit.box("Headlight housing", (0.35, 0.16, 0.11), (side * 0.66, 2.15, 0.48),
                "asphalt", bevel=0.025)
        kit.box("Headlight lens", (0.26, 0.03, 0.06), (side * 0.66, 2.245, 0.48), "sponsor_cyan")
        kit.box("Wing pylon", (0.075, 0.3, 0.74), (side * 0.55, -2.0, 0.89), "asphalt",
                rotation=(-0.18, 0, 0))
        kit.box("Rear wing endplate", (0.055, 0.7, 0.36), (side * 1.04, -2.05, 1.22),
                "kerb_red", bevel=0.02)
        kit.box("Tail light", (0.36, 0.04, 0.05), (side * 0.65, -2.46, 0.43), "kerb_red")
    kit.box("Rear aerofoil", (2.1, 0.66, 0.09), (0, -2.05, 1.25), "sponsor_cyan", bevel=0.035,
            rotation=(-0.1, 0, 0))
    for x in (-0.55, -0.27, 0, 0.27, 0.55):
        kit.box("Diffuser strake", (0.035, 0.7, 0.2), (x, -2.08, 0.22), "asphalt",
                rotation=(0.1, 0, 0))
    kit.export_asset("racing_aero_prototype_car", triangle_budget=8500, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def split_time_tower(kit):
    """Double-sided scoring pylon with three seven-segment sector times and a chequered crown."""
    kit.box("Timing island", (3.5, 2.5, 0.28), (0, 0, 0.14), "asphalt", bevel=0.08)
    kit.box("Plinth stripe", (2.92, 1.88, 0.21), (0, 0, 0.36), "kerb_red", bevel=0.036)
    kit.extrude("Tapered spine", [(-1.33, 0.43), (1.33, 0.43), (0.76, 1.91), (0.76, 6.8),
                                  (-0.76, 6.8), (-0.76, 1.91)], 1.35, (0, 0, 0), "kerb_white_steel", bevel=0.065)
    for side in (-1, 1):
        kit.box("Timing blade", (0.17, 1.25, 5.79), (side * 1.39, 0, 3.82), "kerb_red",
                bevel=0.04, rotation=(0, side * 0.068, 0))
        kit.box("Blade reflector", (0.083, 1.26, 5.08), (side * 1.32, 0, 3.82), "kerb_white",
                bevel=0.018, rotation=(0, side * 0.068, 0))
    # Seven strokes clockwise from the top, followed by the centre bar.
    strokes = ((0, 0.4), (0.225, 0.2), (0.225, -0.2), (0, -0.4), (-0.225, -0.2), (-0.225, 0.2), (0, 0))
    digits = ("abcdef", "bc", "abdeg", "abcdg", "bcfg", "acdfg", "acdefg", "abc", "abcdefg", "abcdfg")
    for row, value in enumerate(("241", "306", "228")):
        z = 5.62 - row * 1.47
        kit.box("Sector screen", (2.91, 1.51, 1.32), (0, 0, z), "asphalt", bevel=0.064)
        kit.box("Screen hood", (3.15, 1.89, 0.098), (0, 0, z + 0.66), "kerb_white_steel", bevel=0.028)
        colour = "sponsor_cyan" if row == 0 else "kerb_white"
        for face in (-1, 1):
            # The readout must read left to right from either side of the track.
            for x, digit in zip((-0.81, -0.065, 0.81), value):
                for letter in digits[int(digit)]:
                    dx, dz = strokes[ord(letter) - ord("a")]
                    size = (0.095, 0.048, 0.31) if dx else (0.389, 0.048, 0.09)
                    kit.box("Timing segment", size, (-face * (x + dx), face * 0.77, z + dz), colour)
            kit.box("Decimal point", (0.11, 0.05, 0.11), (-face * 0.377, face * 0.77, z - 0.39), colour)
    kit.box("Crown casing", (3.25, 1.55, 0.78), (0, 0, 6.8), "asphalt", bevel=0.076)
    for i in range(10):
        kit.box("Finish check", (0.31, 1.578, 0.32), ((i - 4.5) * 0.31, 0, 6.64 + (i % 2) * 0.32),
                "kerb_white")
    kit.box("Marshal light", (3.12, 1.22, 0.17), (0, 0, 7.24), "sponsor_cyan", bevel=0.04)
    kit.box("Aerodynamic cap", (3.44, 1.88, 0.19), (0, 0, 7.405), "kerb_red", bevel=0.053)
    kit.export_asset("racing_split_time_tower", triangle_budget=3000, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def check_lod_limits(kit):
    for record in kit.records:
        lod = record["variants"]["lod1"]["triangle_count"]
        if lod > LOD_LIMIT * record["triangle_count"]:
            raise RuntimeError(f"{record['name']}: LOD1 {lod} exceeds {LOD_LIMIT:.0%} of {record['triangle_count']}")


def main():
    args = spark_kit.parse_args()
    kit = ActionKit(args.repo, "SparkGameRacing", __file__, PALETTE, short="Racing")
    kit.blend_path = kit.art_dir / "racing_kit.blend"
    for build in (barrier_segment, traffic_cone, checkpoint_arch, start_gantry, tyre_stack, race_car, grandstand,
                  racing_start_finish_timing_gantry, racing_pit_lane_service_bay, racing_aero_prototype_car,
                  split_time_tower):
        build(kit)
    check_lod_limits(kit)
    kit.save_blend()
    kit.write_provenance()
    layout = {"start_gantry": (0, -1.8, 0, 0), "checkpoint_arch": (-18.2, -6, 0, -18),
              "barrier_segment": (-7.4, 4.5, 0, -15), "tyre_stack": (-4.7, 4.64, 0, -14),
              "traffic_cone": (-3.7, 5.45, 0, 0), "race_car": (1.75, 6.05, 0, -46),
              "grandstand": (18, -7, 0, -118),
              "racing_start_finish_timing_gantry": (0, -12, 0, 0),
              "racing_pit_lane_service_bay": (13, 4, 0, -18),
              "racing_aero_prototype_car": (-5, 9, 0, -35),
              "racing_split_time_tower": (-9.74, 0.6, 0, 13)}
    studio_preview(kit, layout, 21, 8, (0.16, 0.19, 0.22))


main()
