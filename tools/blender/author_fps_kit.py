"""Author the SparkGameFPS industrial training-arena kit; Spark Open License 1.0.

Art direction (owner-approved): poured concrete, painted hazard markings and cover that reads at a
glance; heavy slabs, chunky 2-4 cm chamfers, stencil-stripe bands, cover heights of 1.0 m (crouch).
Every MTL diffuse is one of four exact palette colours; shades differ only by roughness/metalness.

Props face Blender +Y, which the kit export (forward_axis='Z') writes as OBJ +Z, the direction the
art direction names. The pivot is the ground-contact centre (Blender z = 0).

Run (the Workbench preview needs an OpenGL context; on a display-less Linux host wrap Blender in xvfb-run):
  PYTHONHOME=/usr xvfb-run -a blender -b --factory-startup --python-exit-code 1 \
    --python tools/blender/author_fps_kit.py -- --repo .
  python3 tools/blender/validate_kit.py Art/Blender/SparkGameFPS/provenance.json
"""
import math
from pathlib import Path
import sys

import bpy

sys.path.insert(0, str(Path(__file__).resolve().parent))
import spark_kit  # noqa: E402
from author_showcase_kit import ActionKit, studio_preview  # noqa: E402


def hex_rgb(value):
    """#RRGGBB as the 0-1 triple written verbatim to the MTL Kd line."""
    return tuple(round(int(value[i:i + 2], 16) / 255.0, 6) for i in (1, 3, 5))


CONCRETE = hex_rgb("#8C8A84")
HAZARD = hex_rgb("#E3B23C")
GUNMETAL = hex_rgb("#3A3F45")
SIGNAL = hex_rgb("#C8453A")

PALETTE = {
    "concrete": (CONCRETE, 0.92, 0.0),
    "hazard": (HAZARD, 0.62, 0.0),
    "gunmetal": (GUNMETAL, 0.38, 0.85),
    "gunmetal_paint": (GUNMETAL, 0.7, 0.15),
    "signal": (SIGNAL, 0.5, 0.0),
}

LOD_LIMIT = 0.40
COLLISION_CAP = 200
HALF_PI = math.pi / 2


def stripes(kit, name, x_min, x_max, z_min, height, depth, mat, width=0.1, pitch=0.24, y=0.0):
    """Diagonal stencil stripes (parallelograms in the XZ plane) through depth along Y, kept inside [x_min, x_max]."""
    x = x_min
    index = 0
    while x + width + height <= x_max + 1e-6:
        profile = [(x, z_min), (x + width, z_min), (x + width + height, z_min + height), (x + height, z_min + height)]
        kit.extrude(f"{name} {index + 1}", profile, depth, (0, y, 0), mat)
        x += pitch
        index += 1


def cover_barrier(kit):
    """2.0 x 1.0 x 0.5 m poured-concrete jersey slab at crouch-cover height with a hazard band."""
    profile = [(-0.24, 0.0), (0.24, 0.0), (0.24, 0.1), (0.17, 0.3), (0.13, 1.0),
               (-0.13, 1.0), (-0.17, 0.3), (-0.24, 0.1)]
    kit.extrude("Barrier slab", profile, 1.98, (0, 0, 0), "concrete", bevel=0.03, rotation=(0, 0, HALF_PI))
    kit.box("Hazard band", (2.0, 0.304, 0.16), (0, 0, 0.78), "hazard", bevel=0.02)
    stripes(kit, "Band stripe", -0.9, 0.9, 0.7, 0.16, 0.312, "gunmetal_paint", width=0.1, pitch=0.26)
    for side, x in (("L", -0.55), ("R", 0.55)):
        kit.box(f"Fork pocket {side}", (0.32, 0.5, 0.08), (x, 0, 0.05), "gunmetal", bevel=0.02)
    for x in (-0.86, 0.86):
        kit.box("Armoured end cap", (0.18, 0.36, 0.66), (x, 0, 0.64), "gunmetal", bevel=0.035)
        kit.box("Signal inset", (0.06, 0.38, 0.23), (x, 0, 0.76), "signal", bevel=0.012)
    for side in (-1, 1):
        kit.extrude("Shield wing", [(side * x, z) for x, z in
                    [(0.559, 0.771), (0.921, 0.768), (0.966, 1.184), (0.741, 1.184), (0.556, 1.026)]],
                    0.328, (0, 0, 0), "gunmetal", bevel=0.023)
        kit.box("Reflector", (0.172, 0.047, 0.072), (side * 0.821, 0.175, 1.087), "hazard", bevel=0.012)
    kit.export_asset("cover_barrier", triangle_budget=800, lod_ratio=0.36, collision="hull",
                     collision_cap=COLLISION_CAP)


def ammo_crate(kit):
    """0.6 x 0.4 x 0.35 m steel ammo crate with stencil band, signal latch and end handles."""
    for side, y in (("F", 0.13), ("B", -0.13)):
        kit.box(f"Skid {side}", (0.56, 0.06, 0.03), (0, y, 0.015), "gunmetal", bevel=0.01)
    kit.box("Crate body", (0.56, 0.38, 0.27), (0, 0, 0.155), "gunmetal_paint", bevel=0.025)
    kit.box("Crate lid", (0.6, 0.4, 0.07), (0, 0, 0.315), "gunmetal", bevel=0.025, bevel_segments=2)
    kit.box("Stencil band", (0.44, 0.39, 0.08), (0, 0, 0.16), "hazard", bevel=0.005)
    stripes(kit, "Stencil stripe", -0.21, 0.21, 0.12, 0.08, 0.396, "gunmetal_paint", width=0.035, pitch=0.1)
    kit.box("Signal latch", (0.09, 0.02, 0.06), (0, 0.19, 0.29), "signal", bevel=0.008)
    for side, x in (("L", -0.29), ("R", 0.29)):
        kit.box(f"Handle {side}", (0.02, 0.16, 0.035), (x, 0, 0.21), "gunmetal", bevel=0.008)
    for x in (-0.19, 0.19):
        kit.box("Reinforced lid rib", (0.045, 0.4, 0.038), (x, 0, 0.366), "hazard", bevel=0.008)
    kit.export_asset("ammo_crate", triangle_budget=700, lod_ratio=0.36, collision="box",
                     collision_cap=COLLISION_CAP)


def spawn_pad(kit):
    """2.0 m concrete spawn disc with a striped hazard ring, gunmetal emitter and +Z facing arrow."""
    kit.lathe("Pad base", [(1.0, 0), (1.0, 0.1), (0.97, 0.13)], (0, 0, 0), "concrete", 32)
    kit.ring("Stripe track", 0.9, 0.76, 0.02, (0, 0, 0.135), "gunmetal_paint", segments=32)
    segments = 16
    for index in range(segments):
        angle = 2 * math.pi * (index + 0.5) / segments
        kit.box(f"Hazard block {index + 1}", (0.17, 0.13, 0.024), (0.83 * math.cos(angle), 0.83 * math.sin(angle), 0.137),
                "hazard", rotation=(0, 0, angle + HALF_PI))
    kit.cylinder("Emitter", 0.42, 0.04, (0, 0, 0.14), "gunmetal", segments=24)
    kit.torus("Signal emitter coil", 0.27, 0.025, (0, 0, 0.166), "signal", major_segments=12, minor_segments=4)
    arrow = [(0.0, 0.62), (0.16, 0.48), (0.07, 0.48), (0.07, 0.36), (-0.07, 0.36), (-0.07, 0.48), (-0.16, 0.48)]
    kit.extrude("Facing arrow", [(x, -y) for x, y in arrow], 0.02, (0, 0, 0.14), "signal",
                rotation=(HALF_PI, 0, 0))
    kit.export_asset("spawn_pad", triangle_budget=1100, lod_ratio=0.34, collision="hull",
                     collision_cap=COLLISION_CAP)


def target_dummy(kit):
    """1.8 m pop-up training dummy: concrete weight, gunmetal post, hazard torso and signal target rings."""
    kit.lathe("Weight", [(0.34, 0), (0.34, 0.08), (0.31, 0.11)], (0, 0, 0), "concrete", 20)
    kit.cylinder("Post", 0.045, 0.82, (0, 0, 0.51), "gunmetal", segments=10)
    kit.box("Hip clamp", (0.16, 0.1, 0.08), (0, 0, 0.88), "gunmetal", bevel=0.02)
    torso = [(-0.2, 0.9), (0.2, 0.9), (0.26, 1.3), (0.24, 1.42), (0.12, 1.47),
             (-0.12, 1.47), (-0.24, 1.42), (-0.26, 1.3)]
    kit.extrude("Torso plate", torso, 0.08, (0, 0, 0), "hazard", bevel=0.02)
    stripes(kit, "Waist stripe", -0.18, 0.18, 0.93, 0.07, 0.084, "gunmetal_paint", width=0.035, pitch=0.09)
    for side, x, tilt in (("L", -0.3, -0.12), ("R", 0.3, 0.12)):
        kit.box(f"Arm {side}", (0.08, 0.07, 0.42), (x, 0, 1.17), "gunmetal_paint", bevel=0.02, rotation=(0, tilt, 0))
    kit.cylinder("Neck", 0.04, 0.12, (0, 0, 1.51), "gunmetal", segments=10)
    kit.box("Head plate", (0.22, 0.08, 0.24), (0, 0, 1.68), "hazard", bevel=0.03)
    kit.box("Visor", (0.16, 0.086, 0.04), (0, 0, 1.7), "gunmetal", bevel=0.01)
    for x in (-0.22, 0.22):
        kit.sphere("Shoulder armour", 0.09, (x, 0, 1.4), "signal", segments=8, ring_count=4,
                   scale=(1, 0.7, 0.7))
    kit.ring("Chest ring", 0.12, 0.085, 0.012, (0, 0.044, 1.2), "signal", segments=20, rotation=(HALF_PI, 0, 0))
    kit.cylinder("Chest bullseye", 0.04, 0.012, (0, 0.044, 1.2), "signal", segments=12, rotation=(HALF_PI, 0, 0))
    kit.export_asset("target_dummy", triangle_budget=1600, lod_ratio=0.36, collision="hull",
                     collision_cap=COLLISION_CAP)


def weapon_rack(kit):
    """1.6 x 1.2 m weapon rack on a concrete plinth: gunmetal frame, hazard comb bar and signal tags."""
    kit.box("Plinth", (1.6, 0.48, 0.14), (0, 0, 0.07), "concrete", bevel=0.03)
    stripes(kit, "Plinth stripe", -0.76, 0.76, 0.03, 0.08, 0.49, "hazard", width=0.06, pitch=0.18)
    for side, x in (("L", -0.76), ("R", 0.76)):
        kit.box(f"Upright {side}", (0.08, 0.1, 1.02), (x, 0, 0.65), "gunmetal", bevel=0.02)
        kit.box(f"Signal tag {side}", (0.05, 0.02, 0.05), (x, 0.06, 1.05), "signal", bevel=0.006)
    kit.box("Top rail", (1.6, 0.12, 0.06), (0, 0, 1.17), "gunmetal", bevel=0.02)
    kit.box("Back panel", (1.44, 0.03, 0.86), (0, -0.08, 0.63), "gunmetal_paint", bevel=0.01)
    kit.box("Butt tray", (1.44, 0.26, 0.05), (0, 0.02, 0.165), "gunmetal", bevel=0.02)
    kit.box("Comb bar", (1.44, 0.08, 0.05), (0, 0.02, 0.88), "hazard", bevel=0.02)
    for index in range(9):
        x = -0.64 + index * 0.16
        kit.box(f"Comb tooth {index + 1}", (0.03, 0.1, 0.08), (x, 0.03, 0.93), "gunmetal", bevel=0.008)
    for x in (-0.5, 0.0, 0.5):
        kit.box("Equipment silhouette", (0.08, 0.09, 0.52), (x, 0.02, 0.48), "signal", bevel=0.015)
        kit.cylinder("Equipment barrel", 0.025, 0.27, (x, 0.02, 0.84), "gunmetal", segments=8)
    kit.export_asset("weapon_rack", triangle_budget=1400, lod_ratio=0.36, collision="box",
                     collision_cap=COLLISION_CAP)


def radar_terminal(kit):
    """Compact tactical console with a revolved antenna dish and readable side outriggers."""
    kit.box("Console foundation", (1.4, 0.9, 0.15), (0, 0, 0.075), "concrete", bevel=0.03)
    kit.box("Console cabinet", (0.9, 0.65, 1.0), (0, 0, 0.65), "gunmetal", bevel=0.03)
    kit.box("Angled screen", (0.7, 0.08, 0.4), (0, 0.35, 1.08), "signal", bevel=0.02,
            rotation=(-0.3, 0, 0))
    kit.lathe("Radar dish", [(0.08, 0), (0.21, 0.04), (0.48, 0.19), (0.5, 0.24),
                             (0.45, 0.2), (0.18, 0.09), (0.08, 0.06)],
              (0, -0.1, 1.5), "hazard", segments=16, rotation=(-0.7, 0, 0))
    kit.cylinder("Radar mast", 0.05, 0.6, (0, -0.1, 1.32), "gunmetal", segments=8)
    for x in (-0.58, 0.58):
        kit.box("Console outrigger", (0.12, 0.7, 0.8), (x, 0, 0.48), "hazard", bevel=0.025)
    kit.torus("Dish rim", 0.482, 0.03, (0, 0.052, 1.678), "gunmetal", 20, 5, (-0.7, 0, 0))
    kit.cylinder("Feed", 0.025, 0.466, (0, 0.061, 1.691), "gunmetal", 8, rotation=(-0.7, 0, 0))
    kit.sphere("Receiver", 0.071, (0, 0.211, 1.871), "signal", 8, 4)
    for side in (-1, 1):
        kit.cylinder("Data aerial", 0.021, 1.37, (side * 0.491, -0.206, 1.347), "gunmetal", 6)
        kit.box("Status lamp", (0.082, 0.08, 0.173), (side * 0.491, -0.206, 2.022), "signal", bevel=0.017)
    for row in range(4):
        kit.box("Vent", (0.612, 0.069, 0.057), (0, 0.334, 0.344 + 0.119 * row), "concrete", bevel=0.016)
    kit.export_asset("radar_terminal", triangle_budget=1400, lod_ratio=0.34, collision="hull",
                     collision_cap=COLLISION_CAP)


def check_lod_limits(kit):
    for record in kit.records:
        lod = record["variants"]["lod1"]["triangle_count"]
        if lod > LOD_LIMIT * record["triangle_count"]:
            raise RuntimeError(f"{record['name']}: LOD1 {lod} exceeds {LOD_LIMIT:.0%} of {record['triangle_count']}")


def main():
    args = spark_kit.parse_args()
    kit = ActionKit(args.repo, "SparkGameFPS", __file__, PALETTE, short="FPS")
    kit.blend_path = kit.art_dir / "fps_kit.blend"
    for build in (cover_barrier, ammo_crate, spawn_pad, target_dummy, weapon_rack, radar_terminal):
        build(kit)
    check_lod_limits(kit)
    kit.save_blend()
    kit.write_provenance()
    layout = {"cover_barrier": (1.64, 1.15, 0, 9), "ammo_crate": (0.75, 1.75, 0, -19),
              "spawn_pad": (-0.94, 1.0, 0, 0), "target_dummy": (0.32, -0.35, 0, 0),
              "weapon_rack": (1.98, -0.62, 0, 19), "radar_terminal": (-2.1, -0.88, 0, -18)}
    studio_preview(kit, layout, 24, 10, (0.24, 0.28, 0.32))


main()
