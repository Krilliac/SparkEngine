"""Author the SparkGameMMOFPS (TERRAFRONT) frontline-logistics kit; Spark Open License 1.0.

Art direction (owner-approved, "TERRAFRONT"): near-future frontline logistics -- olive composites,
orange safety accents, night-ops blue; angular armour plates, recessed panel lines, stencilled IDs,
modular 0.5 m grid. Every MTL diffuse is one of four exact palette colours; shades differ only by
roughness/metalness. Hard edges carry 2-4 cm bevels (thin trim is clamped by spark_kit to 45% of
its smallest side); round parts (mast, dish, beacon) stay faceted cylinders.

Props face Blender +Y, which the kit export (forward_axis='Z') writes as OBJ +Z, the direction the
art direction names. The pivot is the ground-contact centre (Blender z = 0).

Run (the Workbench preview needs an OpenGL context; on a display-less Linux host wrap Blender in xvfb-run):
  PYTHONHOME=/usr xvfb-run -a blender -b --factory-startup --python-exit-code 1 \
    --python tools/blender/author_mmofps_kit.py -- --repo .
  python3 tools/blender/validate_kit.py Art/Blender/SparkGameMMOFPS/provenance.json
"""
import math
from pathlib import Path
import sys

import bpy
from mathutils import Matrix, Vector

sys.path.insert(0, str(Path(__file__).resolve().parent))
import spark_kit  # noqa: E402
from author_showcase_kit import ActionKit, studio_preview  # noqa: E402


def hex_rgb(value):
    """#RRGGBB as the 0-1 triple written verbatim to the MTL Kd line."""
    return tuple(round(int(value[i:i + 2], 16) / 255.0, 6) for i in (1, 3, 5))


OLIVE = hex_rgb("#4B5320")
COMPOSITE = hex_rgb("#5E6468")
ORANGE = hex_rgb("#D9822B")
NIGHT = hex_rgb("#1D2733")

PALETTE = {
    "olive": (OLIVE, 0.72, 0.0),          # olive-drab composite armour
    "composite": (COMPOSITE, 0.66, 0.05),  # grey composite frame / deck
    "steel": (COMPOSITE, 0.36, 0.82),      # bare metal hardware (same grey, metallic)
    "orange": (ORANGE, 0.52, 0.0),         # safety accents and stencils
    "night": (NIGHT, 0.44, 0.3),           # night-ops blue panels, panel-line inlays
}

LOD_LIMIT = 0.40
COLLISION_CAP = 200
HALF_PI = math.pi / 2
BEVEL = 0.03


def octagon(width):
    """Flat-sided octagon profile (faces on +/-X and +/-Y) of the given across-flats width."""
    radius = width / 2 / math.cos(math.pi / 8)
    return [(radius * math.cos(math.pi / 8 + i * math.pi / 4), radius * math.sin(math.pi / 8 + i * math.pi / 4))
            for i in range(8)]


def prism(kit, name, width, z_min, z_max, mat, bevel=BEVEL):
    """Vertical octagonal armour prism from z_min to z_max (extruded profile turned upright)."""
    kit.extrude(name, octagon(width), z_max - z_min, (0, 0, (z_min + z_max) / 2), mat, bevel=bevel,
                rotation=(HALF_PI, 0, 0))


def stencil_id(kit, name, x, y, z, mat, scale=1.0):
    """Stencilled unit ID on a +Y face: a bar-code of short blocks (reads as painted numerals at range)."""
    widths = (0.04, 0.02, 0.04, 0.04, 0.02)
    offset = -0.13 * scale
    for index, width in enumerate(widths):
        kit.box(f"{name} {index + 1}", (width * scale, 0.012, 0.12 * scale), (x + offset + width * scale / 2, y, z), mat)
        offset += (width + 0.025) * scale


def supply_drop_pod(kit):
    """1.4 m wide, 2.4 m tall octagonal orbital drop pod: skirt, olive armour, orange band, night hatch."""
    prism(kit, "Landing skirt", 1.4, 0.0, 0.28, "composite")
    prism(kit, "Hull armour", 1.24, 0.28, 1.86, "olive")
    prism(kit, "Safety band", 1.28, 1.36, 1.5, "orange", bevel=0.02)
    prism(kit, "Panel line lower", 1.26, 0.72, 0.76, "night", bevel=0.01)
    prism(kit, "Nose plate", 1.0, 1.86, 2.1, "night")
    prism(kit, "Nose cap", 0.64, 2.1, 2.26, "composite")
    kit.box("Beacon housing", (0.2, 0.2, 0.1), (0, 0, 2.31), "steel", bevel=0.02)
    kit.cylinder("Beacon", 0.07, 0.04, (0, 0, 2.38), "orange", segments=8)
    for index in range(4):
        angle = math.pi / 4 + index * HALF_PI
        fin = [(0.0, 0.0), (0.26, 0.0), (0.06, 0.9), (0.0, 0.9)]
        kit.extrude(f"Landing fin {index + 1}", [(x + 0.54, z) for x, z in fin], 0.06, (0, 0, 0), "steel",
                    bevel=0.02, rotation=(0, 0, angle))
    # Front (+Y) cargo hatch with orange grab bar and stencilled ID.
    kit.box("Cargo hatch", (0.56, 0.04, 0.9), (0, 0.62, 1.0), "night", bevel=0.02)
    kit.box("Hatch grab bar", (0.3, 0.04, 0.05), (0, 0.65, 0.76), "orange", bevel=0.015)
    stencil_id(kit, "Hatch ID", 0.0, 0.648, 1.28, "orange")
    for side, x in (("L", -0.3), ("R", 0.3)):
        kit.box(f"Hatch hinge {side}", (0.05, 0.05, 0.18), (x, 0.63, 1.0), "steel", bevel=0.015)
    kit.lathe("Retro thruster crown", [(0.24, 0), (0.32, 0.06), (0.24, 0.14), (0.18, 0.18)],
              (0, 0, 2.26), "orange", segments=12)
    for x in (-0.48, 0.48):
        kit.box("Cargo armour rib", (0.1, 0.12, 1.25), (x, 0.5, 1.0), "composite", bevel=0.03)
    kit.export_asset("supply_drop_pod", triangle_budget=2200, lod_ratio=0.34, collision="hull",
                     collision_cap=COLLISION_CAP)


def deployable_barricade(kit):
    """2.4 x 1.2 m folding barricade: three olive armour plates on a grey frame, orange crest, night ID plate."""
    plate = [(-0.16, 0.08), (0.2, 0.08), (0.2, 0.2), (0.06, 1.14), (-0.06, 1.14), (-0.16, 0.9)]
    for index, x in enumerate((-0.8, 0.0, 0.8)):
        kit.extrude(f"Armour plate {index + 1}", plate, 0.76, (x, 0, 0), "olive", bevel=BEVEL,
                    rotation=(0, 0, HALF_PI))
    # Frame behind the plates: base rail, two uprights at the panel seams, top crest bar.
    kit.box("Base rail", (2.4, 0.5, 0.08), (0, -0.02, 0.04), "composite", bevel=0.025)
    for side, x in (("L", -0.4), ("R", 0.4)):
        kit.box(f"Seam post {side}", (0.05, 0.14, 1.06), (x, -0.06, 0.61), "night", bevel=0.02)
    kit.box("Crest bar", (2.4, 0.14, 0.06), (0, -0.0, 1.17), "orange", bevel=0.02)
    for side, x in (("L", -1.0), ("R", 1.0)):
        kit.box(f"Rear strut {side}", (0.06, 0.62, 0.06), (x, -0.36, 0.37), "steel", bevel=0.02,
                rotation=(0.9, 0, 0))
        kit.box(f"Foot pad {side}", (0.22, 0.16, 0.04), (x, -0.56, 0.02), "steel", bevel=0.015)
    # Front stencil plate on the centre panel (face leans back, so the plate follows its slope).
    kit.box("ID plate", (0.36, 0.03, 0.16), (0, 0.155, 0.42), "night", bevel=0.01, rotation=(0.15, 0, 0))
    stencil_id(kit, "Plate ID", 0.0, 0.18, 0.42, "orange", scale=0.8)
    for side, x in (("L", -1.12), ("R", 1.12)):
        kit.box(f"Reflector {side}", (0.1, 0.03, 0.06), (x, 0.19, 0.16), "orange", bevel=0.01)
    for x in (-0.8, 0.8):
        kit.box("Forward armour shoulder", (0.48, 0.25, 0.2), (x, 0.02, 1.08), "night", bevel=0.03)
    kit.export_asset("deployable_barricade", triangle_budget=1200, lod_ratio=0.34, collision="hull",
                     collision_cap=COLLISION_CAP)


def comms_relay(kit):
    """3.5 m field comms relay: olive equipment case, tripod, steel mast, night dish, orange tips and beacon."""
    kit.box("Equipment case", (0.8, 0.56, 0.5), (0, 0, 0.29), "olive", bevel=BEVEL)
    kit.box("Case skid", (0.9, 0.62, 0.04), (0, 0, 0.02), "composite", bevel=0.015)
    kit.box("Front panel", (0.56, 0.03, 0.3), (0, 0.285, 0.3), "night", bevel=0.01)
    kit.box("Status strip", (0.4, 0.035, 0.04), (0, 0.29, 0.48), "orange", bevel=0.008)
    stencil_id(kit, "Case ID", -0.02, 0.302, 0.28, "orange", scale=0.9)
    kit.box("Mast collar", (0.2, 0.2, 0.14), (0, 0, 0.6), "steel", bevel=0.02)
    kit.cylinder("Mast lower", 0.055, 1.5, (0, 0, 1.42), "steel", segments=8)
    kit.cylinder("Mast upper", 0.04, 1.3, (0, 0, 2.8), "steel", segments=8)
    for index in range(3):
        angle = HALF_PI + index * 2 * math.pi / 3
        foot = (0.95 * math.cos(angle), 0.95 * math.sin(angle))
        mid = (foot[0] / 2, foot[1] / 2)
        length = math.hypot(0.95, 1.1)
        tilt = math.atan2(0.95, 1.1)
        kit.box(f"Tripod leg {index + 1}", (0.05, 0.05, length), (mid[0], mid[1], 0.565), "composite",
                bevel=0.015, rotation=(tilt, 0, angle - HALF_PI))
        kit.box(f"Leg foot {index + 1}", (0.14, 0.14, 0.03), (foot[0], foot[1], 0.015), "steel", bevel=0.01)
    kit.box("Antenna crossbar", (1.1, 0.05, 0.05), (0, 0, 2.95), "composite", bevel=0.015)
    for side, x in (("L", -0.52), ("R", 0.52)):
        kit.cylinder(f"Whip {side}", 0.012, 0.5, (x, 0, 3.22), "steel", segments=6)
        kit.box(f"Whip tip {side}", (0.05, 0.05, 0.05), (x, 0, 3.48), "orange", bevel=0.01)
    kit.cylinder("Dish", 0.2, 0.08, (0, 0.14, 2.3), "night", segments=12, radius_top=0.34,
                 rotation=(-HALF_PI + 0.25, 0, 0))
    kit.cylinder("Dish feed", 0.02, 0.2, (0, 0.28, 2.33), "steel", segments=6, rotation=(-HALF_PI + 0.25, 0, 0))
    kit.box("Beacon", (0.08, 0.08, 0.1), (0, 0, 3.45), "orange", bevel=0.015)
    kit.lathe("Parabolic antenna", [(0.08, 0), (0.2, 0.04), (0.48, 0.18), (0.52, 0.24),
                                    (0.47, 0.22), (0.18, 0.1), (0.08, 0.07)],
              (0, 0.12, 2.72), "composite", segments=16, rotation=(-0.8, 0, 0))
    kit.torus("Antenna collar", 0.13, 0.025, (0, 0, 1.35), "orange", major_segments=12, minor_segments=4)
    kit.export_asset("comms_relay", triangle_budget=1800, lod_ratio=0.34, collision="hull",
                     collision_cap=COLLISION_CAP)


def vehicle_pad(kit):
    """6 x 6 m vehicle spawn pad: composite slab, olive deck with night grid inlays, orange corner chevrons."""
    kit.box("Pad slab", (6.0, 6.0, 0.12), (0, 0, 0.06), "composite", bevel=0.04)
    kit.box("Deck plate", (5.4, 5.4, 0.04), (0, 0, 0.14), "olive", bevel=0.02)
    # Recessed panel lines on the 1.5 m grid (a multiple of the 0.5 m module).
    for index, offset in enumerate((-1.5, 0.0, 1.5)):
        kit.box(f"Grid line X {index + 1}", (0.05, 5.4, 0.012), (offset, 0, 0.158), "night")
        kit.box(f"Grid line Y {index + 1}", (5.4, 0.05, 0.012), (0, offset, 0.158), "night")
    # Each L starts at an outer deck corner with its arms running inward along the edges.
    for index, (sx, sy) in enumerate(((1, 1), (-1, 1), (-1, -1), (1, -1))):
        chevron = [(0.0, 0.0), (0.9, 0.0), (0.9, 0.16), (0.16, 0.16), (0.16, 0.9), (0.0, 0.9)]
        kit.extrude(f"Corner chevron {index + 1}", chevron, 0.03, (2.6 * sx, 2.6 * sy, 0.155), "orange",
                    rotation=(HALF_PI, 0, (index - 1) * HALF_PI))
    # Drive-on arrow pointing +Y (the pad front) and a stencilled bay ID.
    arrow = [(0.0, 1.1), (0.55, 0.45), (0.2, 0.45), (0.2, -0.6), (-0.2, -0.6), (-0.2, 0.45), (-0.55, 0.45)]
    kit.extrude("Drive arrow", [(x, -y) for x, y in arrow], 0.02, (0, 0.6, 0.165), "orange",
                rotation=(HALF_PI, 0, 0))
    kit.box("Bay ID plate", (0.8, 0.3, 0.02), (0, -1.9, 0.165), "night")
    for x in (-2.8, 2.8):
        for y in (-2.8, 2.8):
            kit.cylinder("Apron guidance light", 0.09, 0.08, (x, y, 0.16), "orange", segments=8)
    kit.export_asset("vehicle_pad", triangle_budget=900, lod_ratio=0.34, collision="box",
                     collision_cap=COLLISION_CAP)


def outpost_bunker(kit):
    """Low armoured bunker with a broad visor, buttresses and elevated command roof."""
    kit.box("Bunker raft", (6.0, 4.0, 0.25), (0, 0, 0.125), "composite", bevel=0.04)
    kit.extrude("Bunker hull", [(-2.7, 0.25), (2.7, 0.25), (2.35, 2.0),
                                (1.8, 2.35), (-1.8, 2.35), (-2.35, 2.0)],
                3.3, (0, 0, 0), "olive", bevel=0.035)
    kit.box("Observation visor", (3.8, 0.08, 0.4), (0, 1.68, 1.6), "night", bevel=0.025)
    kit.box("Visor safety crest", (4.2, 0.18, 0.12), (0, 1.75, 1.92), "orange", bevel=0.02)
    for x in (-2.3, 2.3):
        kit.box("Roof shoulder", (0.55, 3.65, 0.35), (x, 0, 2.2), "composite", bevel=0.04)
    kit.box("Command roof", (2.8, 2.3, 0.25), (0, -0.15, 2.45), "night", bevel=0.04)
    for side in (-1, 1):
        for y in (-1.39, 0, 1.39):
            kit.extrude("Raked buttress", [(x * side, z) for x, z in
                        ((2.22, 0.225), (2.97, 0.225), (2.75, 1.41), (2.47, 2.21), (2.029, 2.21))],
                        0.479, (0, y, 0), "steel", bevel=0.031)
        kit.box("Entry bulkhead", (0.48, 0.294, 1.784), (side * 2.147, 1.674, 1.116),
                "composite", bevel=BEVEL)
        kit.box("Landing stripe", (0.113, 0.042, 1.196), (side * 2.147, 1.834, 1.034), "orange")
        kit.box("Blast door", (0.863, 0.163, 1.048), (side * 0.45, 1.672, 0.779), "night", bevel=0.028)
        for i in range(3):
            kit.box("Cooling grille", (0.74, 0.072, 0.085), (side * 1.343, 1.676, 0.645 + i * 0.163), "steel")
    kit.ring("Roof access", 0.69, 0.553, 0.118, (0, -0.08, 2.575), "steel", 12)
    for x in (-0.82, 0.82):
        kit.cylinder("Command aerial", 0.034, 1.48 + x * 0.6, (x, -0.89, 3.301 + x * 0.3), "orange", 6)
    kit.export_asset("outpost_bunker", triangle_budget=1800, lod_ratio=0.34, collision="hull",
                     collision_cap=COLLISION_CAP)


def defense_turret(kit):
    """Twin-barrel emplacement with a machined turntable and swept armour cheeks."""
    kit.lathe("Turret foundation", [(0.95, 0), (1.0, 0.15), (0.8, 0.32), (0.64, 0.4)],
              (0, 0, 0), "composite", segments=16)
    kit.cylinder("Turntable", 0.56, 0.32, (0, 0, 0.54), "night", segments=16)
    kit.box("Turret armour", (1.3, 1.0, 0.6), (0, 0, 0.94), "olive", bevel=0.04)
    for x in (-0.35, 0.35):
        kit.cylinder("Cannon", 0.09, 1.2, (x, 0.95, 1.03), "steel", segments=10,
                     rotation=(HALF_PI, 0, 0))
        kit.box("Recoil jacket", (0.26, 0.5, 0.28), (x, 0.42, 1.03), "orange", bevel=0.025)
    kit.sphere("Target sensor", 0.16, (0, 0.35, 1.3), "orange", segments=10, ring_count=5)
    for side in (-1, 1):
        kit.extrude("Modular cheek", [(-0.621, 0), (0.427, 0), (0.708, 0.31), (0.441, 0.762), (-0.483, 0.64)],
                    0.284, (side * 0.674, 0, 0.645), "composite", bevel=0.027, rotation=(0, 0, HALF_PI))
        kit.ring("Bore", 0.154, 0.098, 0.337, (side * 0.35, 1.498, 1.03), "night", 10, (HALF_PI, 0, 0))
        kit.cylinder("Stub antenna", 0.037, 0.673, (side * 0.5, -0.34, 1.49), "steel", segments=6)
    kit.ring("Bearing seam", 0.639, 0.511, 0.083, (0, 0, 0.514), "orange", 16)
    kit.export_asset("defense_turret", triangle_budget=1600, lod_ratio=0.34, collision="hull",
                     collision_cap=COLLISION_CAP)


def energy_barrier(kit):
    """Hard-light perimeter segment with tall emitter pylons and alternating safety ribs."""
    for x in (-1.45, 1.45):
        kit.box("Emitter foot", (0.65, 0.75, 0.16), (x, 0, 0.08), "composite", bevel=0.03)
        kit.box("Emitter pylon", (0.3, 0.35, 1.8), (x, 0, 1.02), "night", bevel=0.03)
        kit.box("Emitter strip", (0.12, 0.38, 1.25), (x, 0, 1.1), "orange", bevel=0.015)
    kit.box("Energy membrane", (2.6, 0.04, 1.2), (0, 0, 1.05), "composite", bevel=0.015)
    for z in (0.5, 1.05, 1.6):
        kit.box("Energy rail", (2.65, 0.08, 0.035), (0, 0, z), "orange")
    kit.export_asset("energy_barrier", triangle_budget=1000, lod_ratio=0.34, collision="box",
                     collision_cap=COLLISION_CAP)


def field_rover(kit):
    """Six-wheel resupply rover. The cargo bed takes one standard drop pod."""
    kit.extrude("Armoured belly", [(-2.16, 0.744), (-1.89, 0.386), (1.797, 0.386), (2.224, 0.862),
                (1.91, 1.05), (-2.14, 1.05)], 1.738, (0, 0, 0), "olive", bevel=0.059, rotation=(0, 0, HALF_PI))
    kit.extrude("Sloped cab", [(0.141, 0.942), (1.981, 0.942), (1.262, 1.882), (0.24, 1.882)],
                1.723, (0, 0, 0), "composite", bevel=0.062, rotation=(0, 0, HALF_PI))
    kit.box("Windshield", (1.408, 0.095, 0.743), (0, 1.593, 1.486), "night", bevel=0.024,
            rotation=(0.65, 0, 0))
    kit.box("Safety rack", (1.839, 1.142, 0.129), (0, 0.714, 1.936), "olive", bevel=0.032)
    for side in (-1, 1):
        kit.box("Running board", (0.364, 3.886, 0.127), (side * 0.956, 0, 1.03), "steel", bevel=BEVEL)
        kit.box("Lamp", (0.39, 0.149, 0.139), (side * 0.586, 2.073, 0.934), "orange", bevel=BEVEL)
        kit.box("Truck bed rail", (0.163, 1.977, 0.423), (side * 0.815, -0.97, 1.208), "olive", bevel=BEVEL)
        kit.box("Side glass", (0.068, 0.834, 0.427), (side * 0.858, 0.799, 1.551), "night", bevel=0.019)
        for axle in (-1.491, -0.405, 1.326):
            kit.lathe("Rover tyre", [(0.373, -0.204), (0.491, -0.157), (0.491, 0.157), (0.373, 0.204)],
                      (side * 0.957, axle, 0.491), "night", 12, (0, HALF_PI, 0))
            kit.cylinder("Wheel hub", 0.268, 0.091, (side * 1.16, axle, 0.491), "steel", 8,
                         rotation=(0, HALF_PI, 0))
    kit.export_asset("field_rover", triangle_budget=2200, lod_ratio=0.34, collision="hull",
                     collision_cap=COLLISION_CAP)


def structural_member(kit, name, start, end, radius, mat="steel", segments=8):
    """Add a closed cylindrical member between authored points on Blender's main thread."""
    a, b = Vector(start), Vector(end)
    kit.cylinder(name, radius, (b - a).length, (a + b) / 2, mat, segments,
                 rotation=(b - a).to_track_quat('Z', 'Y').to_euler())


def phased_radar_array(kit):
    """Octagonal foundation, exposed azimuth yoke and a ribbed parabolic radar reflector."""
    prism(kit, "Radar foundation", 4.8, 0.0, 0.32, "composite", bevel=0.05)
    prism(kit, "Radar safety skirt", 3.8, 0.32, 0.5, "orange")
    kit.cylinder("Azimuth bearing", 1.4, 0.35, (0, 0, 0.68), "night", 24)
    kit.ring("Azimuth bearing track", 1.44, 1.26, 0.1, (0, 0, 0.9), "steel", 24)
    kit.box("Drive cabinet", (1.4, 1.2, 1.25), (0, 0, 1.55), "olive", bevel=0.06)
    for x in (-1.1, 1.1):
        kit.extrude("Elevation fork", [(-0.28, 1.0), (0.35, 1.0), (0.23, 3.8), (-0.18, 3.8)],
                    0.4, (x, 0, 0), "steel", bevel=0.04)
        kit.cylinder("Dish elevation trunnion", 0.34, 0.55, (x, 0, 3.55), "orange", 16,
                     rotation=(0, HALF_PI, 0))
    tilt, origin = -0.65, Vector((0, 0, 4.0))
    rotation = Matrix.Rotation(tilt, 4, 'X')
    profile = [(0.1, 0), (0.5, 0.04), (1.1, 0.2), (1.7, 0.48), (2.0, 0.7),
               (2.06, 0.66), (1.74, 0.4), (1.1, 0.12), (0.5, -0.04), (0.1, -0.08)]
    kit.lathe("Parabolic reflector", profile, origin, "composite", 32, rotation=(tilt, 0, 0))
    rim = origin + rotation @ Vector((0, 0, 0.68))
    kit.torus("Reflector rolled rim", 2.04, 0.045, rim, "orange", 32, 5, (tilt, 0, 0))
    for index in range(8):
        angle = 2 * math.pi * index / 8
        points = [origin + rotation @ Vector((r * math.cos(angle), r * math.sin(angle), z - 0.06))
                  for r, z in ((0.12, -0.08), (0.55, -0.03), (1.1, 0.12), (1.74, 0.4), (2.04, 0.66))]
        for a, b in zip(points, points[1:]):
            structural_member(kit, "Parabolic dish rib", a, b, 0.035, "steel")
    feed = origin + rotation @ Vector((0, 0, 1.3))
    for angle in (0, 2 * math.pi / 3, 4 * math.pi / 3):
        edge = origin + rotation @ Vector((1.9 * math.cos(angle), 1.9 * math.sin(angle), 0.65))
        structural_member(kit, "Feedhorn support", edge, feed, 0.035)
    kit.cylinder("Receiver feedhorn", 0.16, 0.3, feed, "night", 12, radius_top=0.1, rotation=(tilt, 0, 0))
    for x in (-1.8, 1.8):
        kit.box("Radar stabilizer", (0.3, 2.5, 0.3), (x, 0, 0.65), "olive", bevel=0.04)
        kit.box("Hazard beacon pedestal", (0.28, 0.28, 0.55), (x, -1, 1.0), "night", bevel=0.03)
        kit.cylinder("Hazard beacon", 0.1, 0.18, (x, -1, 1.36), "orange", 12)
    stencil_id(kit, "Radar unit code", 0, 0.61, 1.6, "orange", scale=2)
    kit.export_asset("tf_phased_radar_array", triangle_budget=6500, lod_ratio=0.34,
                     collision="hull", collision_cap=COLLISION_CAP)


def dropship_landing_beacon_pad(kit):
    """Armoured hexagonal landing apron with approach lamps and an exposed fuel manifold."""
    kit.cylinder("Hex apron foundation", 4.6, 0.26, (0, 0, 0.13), "composite", 6)
    kit.cylinder("Armoured hex deck", 4.35, 0.14, (0, 0, 0.33), "olive", 6)
    kit.ring("Landing target ring", 2.65, 2.5, 0.025, (0, 0, 0.415), "orange", 48)
    for x in (-0.65, 0.65):
        kit.box("Landing H upright", (0.2, 2.4, 0.03), (x, 0, 0.42), "orange")
    kit.box("Landing H crossbar", (1.3, 0.22, 0.03), (0, 0, 0.42), "orange")
    for index in range(6):
        angle = index * math.pi / 3
        x, y = 4.05 * math.cos(angle), 4.05 * math.sin(angle)
        kit.box("Deck radial seam", (1.25, 0.04, 0.035), (3.42 * math.cos(angle), 3.42 * math.sin(angle), 0.42),
                "night", rotation=(0, 0, angle))
        kit.cylinder("Beacon socket", 0.2, 0.16, (x, y, 0.48), "night", 8)
        kit.cylinder("Approach beacon", 0.11, 0.18, (x, y, 0.65), "orange", 12)
        for offset in (-0.17, 0.17):
            kit.box("Corner hazard tab", (0.12, 0.4, 0.025), (x + offset, y, 0.425), "orange",
                    rotation=(0, 0, angle))
    kit.box("Fuel manifold enclosure", (2.3, 0.7, 0.8), (0, -3.25, 0.8), "night", bevel=0.06)
    kit.box("Fuel manifold cover", (2.4, 0.85, 0.12), (0, -3.25, 1.26), "olive", bevel=0.04)
    for x in (-0.8, 0, 0.8):
        kit.cylinder("Fuel riser", 0.09, 0.7, (x, -2.91, 0.76), "steel", 10)
        kit.torus("Fuel isolation wheel", 0.15, 0.035, (x, -2.85, 1.03), "orange", 12, 5,
                  rotation=(HALF_PI, 0, 0))
    for side in (-1, 1):
        kit.box("Approach ramp", (1.25, 1.1, 0.16), (side * 1.5, 3.2, 0.08), "composite", bevel=0.04)
        kit.box("Ramp centre stripe", (0.14, 1.0, 0.025), (side * 1.5, 3.2, 0.17), "orange")
    kit.export_asset("tf_dropship_landing_beacon_pad", triangle_budget=4200, lod_ratio=0.34,
                     collision="hull", collision_cap=COLLISION_CAP)


def twin_aa_turret_emplacement(kit):
    """Twin elevated autocannons on an armoured cupola with paired ammunition drums."""
    prism(kit, "AA emplacement foundation", 4.8, 0, 0.3, "composite", bevel=0.05)
    kit.cylinder("Turret traverse bearing", 1.65, 0.3, (0, 0, 0.45), "night", 24)
    kit.ring("Traverse hazard band", 1.68, 1.53, 0.09, (0, 0, 0.66), "orange", 24)
    kit.extrude("Angled turret cupola", [(-1.5, 0.65), (1.5, 0.65), (1.18, 1.8), (0.65, 2.15),
                                         (-0.95, 2.15), (-1.4, 1.65)],
                2.35, (0, 0, 0), "olive", bevel=0.06)
    for side in (-1, 1):
        x = side * 0.65
        kit.box("Gun elevation cradle", (0.52, 1.3, 0.5), (x, 0.4, 1.95), "composite", bevel=0.05)
        a, b = (x, 0.45, 2.1), (x, 3.1, 3.55)
        structural_member(kit, "Elevated autocannon barrel", a, b, 0.095, "steel", 12)
        axis = (Vector(b) - Vector(a)).normalized()
        structural_member(kit, "Barrel cooling sleeve", Vector(a) + axis * 0.25,
                          Vector(a) + axis * 1.3, 0.17, "night", 12)
        muzzle = Vector(b) + axis * 0.15
        kit.ring("Open muzzle brake", 0.17, 0.10, 0.3, muzzle, "composite", 12,
                 rotation=axis.to_track_quat('Z', 'Y').to_euler())
        kit.cylinder("Ammunition drum", 0.55, 0.65, (side * 1.45, -0.2, 1.65), "night", 16,
                     rotation=(0, HALF_PI, 0))
        kit.ring("Ammo drum retaining band", 0.57, 0.5, 0.12, (side * 1.6, -0.2, 1.65), "orange", 16,
                 rotation=(0, HALF_PI, 0))
        kit.box("Cupola side armour", (0.18, 1.5, 0.6), (side * 1.45, -0.3, 1.0), "composite", bevel=0.04)
    kit.cylinder("Target acquisition mast", 0.06, 0.8, (0, -0.65, 2.5), "steel", 8)
    kit.sphere("Target acquisition radome", 0.28, (0, -0.65, 3.0), "composite", 12, 6)
    kit.box("Optical range finder", (0.65, 0.28, 0.2), (0, 1.22, 1.8), "night", bevel=0.03)
    for x in (-0.2, 0.2):
        kit.cylinder("Optical lens", 0.07, 0.04, (x, 1.38, 1.8), "orange", 12, rotation=(HALF_PI, 0, 0))
    kit.export_asset("tf_twin_aa_turret_emplacement", triangle_budget=4700, lod_ratio=0.34,
                     collision="hull", collision_cap=COLLISION_CAP)


def field_power_turbine(kit):
    """A deployable ducted turbine on a folding cradle with a field battery and cable reels."""
    kit.box("Skid platform", (4.6, 3.0, 0.28), (0, 0, 0.14), "composite", bevel=0.07)
    kit.box("Battery housing", (3.1, 1.91, 1.03), (0, 0, 0.78), "olive", bevel=0.12)
    kit.box("Inverter panel", (2.69, 0.12, 0.73), (0, 0.95, 0.8), "night", bevel=0.04)
    stencil_id(kit, "Inverter serial", -0.82, 1.015, 0.87, "orange", 2.4)
    for i in range(7):
        kit.box("Radiator slat", (0.084, 0.17, 0.51), (-0.24 + 0.215 * i, 1.02, 0.81),
                "steel", bevel=0.018, rotation=(0, 0.24, 0))
    axis = (HALF_PI, 0, 0)
    for side in (-1, 1):
        x = side * 1.89
        for y in (-1.04, 1.04):
            kit.box("Outrigger boot", (0.62, 0.61, 0.33), (x, y, 0.43), "night", bevel=0.052)
            structural_member(kit, "Cradle strut", (x, y, 0.49), (x, 0, 3.5), 0.14)
            structural_member(kit, "Hydraulic sleeve", (x, y, 0.5), (x, y * 0.65, 1.55), 0.204, "olive")
        kit.cylinder("Cable drum", 0.36, 0.9, (x, 0, 0.78), "night", 12, rotation=axis)
        for y in (-0.46, 0.46):
            kit.cylinder("Reel flange", 0.41, 0.08, (x, y, 0.78), "orange", 12, rotation=axis)
        kit.cylinder("Tilt pivot", 0.29, 0.67, (side * 1.952, 0, 3.6), "orange", 12,
                     rotation=(0, HALF_PI, 0))
    centre = (0, 0, 3.92)
    kit.ring("Armoured nacelle", 2.04, 1.8, 0.86, centre, "olive", 36, axis)
    kit.ring("Intake lip", 2.08, 1.87, 0.12, (0, 0.44, 3.92), "night", 36, axis)
    kit.ring("Clearance stripe", 1.91, 1.79, 0.056, (0, 0.497, 3.92), "orange", 36, axis)
    for i in range(9):
        a = math.tau * i / 9
        kit.extrude(f"Swept impeller blade {i}", [(-0.11, 0.37), (0.2, 0.37), (0.46, 0.98),
                                                 (0.43, 1.61), (0.015, 1.71), (-0.17, 1.55), (0.02, 1.01)],
                    0.16, centre, "steel", bevel=0.028, rotation=(0, a, 0))
        if i % 3 == 0:
            structural_member(kit, "Stator spar", (0, -0.36, 3.92),
                              (1.89 * math.sin(a), -0.36, 3.92 + 1.89 * math.cos(a)), 0.105, "night")
        kit.box("Nacelle latch", (0.205, 0.89, 0.12), (2.02 * math.sin(a), 0, 3.92 + 2.02 * math.cos(a)),
                "composite", bevel=0.02, rotation=(0, a, 0))
    kit.cylinder("Generator hub", 0.49, 0.94, centre, "night", 18, rotation=axis)
    kit.lathe("Safety spinner", [(0.44, 0.43), (0.44, 0.53), (0.26, 0.79), (0.13, 0.85)],
              centre, "orange", 18, rotation=(-HALF_PI, 0, 0))
    kit.export_asset("tf_field_power_turbine", triangle_budget=4600, lod_ratio=0.36,
                     collision="hull", collision_cap=COLLISION_CAP)


def check_lod_limits(kit):
    for record in kit.records:
        lod = record["variants"]["lod1"]["triangle_count"]
        if lod > LOD_LIMIT * record["triangle_count"]:
            raise RuntimeError(f"{record['name']}: LOD1 {lod} exceeds {LOD_LIMIT:.0%} of {record['triangle_count']}")


def main():
    args = spark_kit.parse_args()
    kit = ActionKit(args.repo, "SparkGameMMOFPS", __file__, PALETTE, short="MMOFPS")
    kit.blend_path = kit.art_dir / "mmofps_kit.blend"
    for build in (supply_drop_pod, deployable_barricade, comms_relay, vehicle_pad,
                  outpost_bunker, defense_turret, energy_barrier, field_rover,
                  phased_radar_array, dropship_landing_beacon_pad, twin_aa_turret_emplacement, field_power_turbine):
        build(kit)
    check_lod_limits(kit)
    kit.save_blend()
    kit.write_provenance()
    layout = {"supply_drop_pod": (4.82, -0.5, 0, 15), "deployable_barricade": (4.21, 2.6, 0, 20),
              "comms_relay": (1.82, -2.04, 0, -12), "vehicle_pad": (0.35, 2.6, 0, 0),
              "outpost_bunker": (-2.58, -2.48, 0, -10), "defense_turret": (-3.43, 1.43, 0, -31),
              "energy_barrier": (-4.61, 4.12, 0, -22), "field_rover": (0.51, 2.51, 0.18, -29),
              "tf_phased_radar_array": (-6.5, -8, 0, -10),
              "tf_dropship_landing_beacon_pad": (5.2, -7.2, 0, 0),
              "tf_twin_aa_turret_emplacement": (-8.7, 2.4, 0, 33),
              "tf_field_power_turbine": (12.25, 1, 0, 11)}
    studio_preview(kit, layout, 25, 12, (0.32, 0.3, 0.26))


main()
