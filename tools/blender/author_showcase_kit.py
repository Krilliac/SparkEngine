"""Author the SparkGame "Engine Showcase" prop kit with Blender 5.2.1 LTS; Spark Open License 1.0.

Art direction (owner-approved): a clean exhibition hall. Neutral graphite/steel/porcelain surfaces,
one warm Spark-amber accent per prop; chamfered rectangles, thin structural ribs and soft 45-degree
bevels (2-4 cm, one segment) on every hard edge; faceted flat shading; colour from MTL base colour plus
roughness/metalness only. Meters, ground-contact pivot, props face +Z in the engine (Blender +Y here,
see tools/blender/spark_kit.py for the axis mapping).

Run (xvfb-run supplies the GL context the Workbench preview needs on a host without EGL):
    PYTHONHOME=/usr xvfb-run -a blender -b --factory-startup --python-exit-code 1 \
        --python tools/blender/author_showcase_kit.py -- --repo .
    python3 tools/blender/validate_kit.py Art/Blender/SparkGame/provenance.json
"""
import json
import math
import random
from pathlib import Path
import sys

import bmesh
import bpy
from mathutils import Matrix, Vector

sys.path.insert(0, str(Path(__file__).resolve().parent))
import spark_kit  # noqa: E402

# Exact art-direction base colours (hex / 255, written verbatim as MTL Kd); shades differ only by
# roughness and metalness.
GRAPHITE = (0x2B / 255, 0x2F / 255, 0x36 / 255)
STEEL = (0x9A / 255, 0xA3 / 255, 0xAD / 255)
AMBER = (0xF2 / 255, 0xA3 / 255, 0x3A / 255)
PORCELAIN = (0xE9 / 255, 0xE6 / 255, 0xDF / 255)
PALETTE = {
    "graphite": (GRAPHITE, 0.72, 0.0),        # matte powder-coated panels
    "graphite_metal": (GRAPHITE, 0.38, 0.8),  # anodised structural members
    "steel": (STEEL, 0.32, 0.9),              # brushed-steel ribs and trims
    "amber": (AMBER, 0.42, 0.0),              # the single brand accent
    "porcelain": (PORCELAIN, 0.55, 0.0),      # display faces
    "brass": ((0.83, 0.49, 0.17), 0.24, 0.87),
    "basalt": ((0.105, 0.124, 0.16), 0.83, 0.04),
}
BEVEL = 0.03        # default 45-degree chamfer on hard edges (art direction: 2-4 cm)
THIN_BEVEL = 0.02   # thin ribs and inlays


def flat(obj):
    """Faceted flat shading (the library smooths cylinder sides)."""
    for polygon in obj.data.polygons:
        polygon.use_smooth = False
    return obj


def display_pedestal(kit):
    """Turned hourglass waist with eight swept buttresses under a porcelain table."""
    flat(kit.lathe("Stepped basalt foot", [(0.50, 0), (0.54, 0.04), (0.54, 0.12),
                                          (0.46, 0.17), (0.415, 0.245)], (0, 0, 0), "graphite",
                   segments=12))
    flat(kit.lathe("Waisted porcelain", [(0.396, 0.22), (0.265, 0.435), (0.25, 0.67),
                                        (0.36, 0.86), (0.435, 0.928)], (0, 0, 0), "porcelain",
                   segments=12))
    flat(kit.lathe("Display rim", [(0.416, 0.92), (0.51, 0.98), (0.51, 1.04), (0.48, 1.076)],
                   (0, 0, 0), "graphite_metal", segments=12))
    flat(kit.cylinder("Inlaid table", 0.426, 0.032, (0, 0, 1.084), "porcelain", segments=12))
    flat(kit.torus("Amber keyline", 0.455, 0.023, (0, 0, 0.946), "amber", 16, 5))
    rib = [(0.375, 0.17), (0.495, 0.175), (0.39, 0.56), (0.486, 0.967),
           (0.374, 0.921), (0.268, 0.57)]
    for i in range(8):
        kit.extrude(f"Flying rib {i}", rib, 0.063, (0, 0, 0), "steel", rotation=(0, 0, i * math.pi / 4))


def info_signpost(kit):
    """2.2 m two-sided info sign: graphite post, porcelain panel in a steel frame, amber 'i' glyph."""
    kit.box("Signpost foot", (0.6, 0.4, 0.06), (0, 0, 0.03), "graphite", bevel=THIN_BEVEL)
    # A split wishbone support brings the same profile to the wayfinding furniture.
    for side in (-1, 1):
        kit.extrude(f"Arm {side}", [(side * x, z) for x, z in
                    [(0.045, 0.052), (0.134, 0.052), (0.124, 0.94), (0.404, 1.35),
                     (0.26, 1.345), (0.034, 1.005)]], 0.116, (0, 0, 0), "graphite_metal")
    flat(kit.cylinder("Roundel", 0.134, 0.156, (0, 0, 0.965), "amber", 12,
                      rotation=(math.pi / 2, 0, 0)))
    kit.box("Signpost frame lower", (1.06, 0.1, 0.04), (0, 0, 1.34), "steel", bevel=THIN_BEVEL * 0.5)
    kit.box("Signpost panel", (1.0, 0.08, 0.68), (0, 0, 1.7), "porcelain", bevel=BEVEL)
    kit.box("Signpost frame upper", (1.06, 0.1, 0.04), (0, 0, 2.06), "steel", bevel=THIN_BEVEL * 0.5)
    kit.box("Signpost header", (1.06, 0.12, 0.12), (0, 0, 2.14), "graphite", bevel=BEVEL)
    for face, y in (("front", 0.045), ("back", -0.045)):
        kit.box(f"Signpost glyph stem {face}", (0.08, 0.012, 0.26), (-0.3, y, 1.63), "amber", bevel=0.005)
        kit.box(f"Signpost glyph dot {face}", (0.08, 0.012, 0.08), (-0.3, y, 1.84), "amber", bevel=0.005)
        for row, z in enumerate((1.78, 1.64)):
            kit.box(f"Signpost text line {face}{row}", (0.46 - 0.1 * row, 0.012, 0.035), (0.1 - 0.05 * row, y, z),
                    "graphite", bevel=0.005)


def supply_crate(kit):
    """0.8 m cube crate: graphite shell, steel bands and corner posts, porcelain side panels, amber label."""
    kit.box("Crate shell", (0.76, 0.76, 0.76), (0, 0, 0.4), "graphite", bevel=BEVEL)
    kit.box("Crate band lower", (0.8, 0.8, 0.06), (0, 0, 0.03), "steel", bevel=THIN_BEVEL)
    kit.box("Crate band upper", (0.8, 0.8, 0.06), (0, 0, 0.77), "steel", bevel=THIN_BEVEL)
    for index, (x, y) in enumerate(((-0.36, -0.36), (0.36, -0.36), (0.36, 0.36), (-0.36, 0.36))):
        kit.box(f"Crate corner post {index}", (0.08, 0.08, 0.68), (x, y, 0.4), "steel", bevel=THIN_BEVEL)
    for side, x in (("left", -0.385), ("right", 0.385)):
        kit.box(f"Crate panel {side}", (0.02, 0.5, 0.5), (x, 0, 0.4), "porcelain", bevel=0.008)
    kit.box("Crate label", (0.34, 0.02, 0.16), (0, 0.385, 0.46), "amber", bevel=0.008)
    # A recessed-looking dial and a pair of folding handles on the transport lid.
    flat(kit.ring("Quarter turn latch", 0.135, 0.078, 0.036, (0, 0, 0.782), "amber", segments=10))
    for side in (-1, 1):
        kit.arch(f"Carry loop {side}", 0.068, 0.098, 0.046, (0, side * 0.245, 0.79),
                 "graphite_metal", segments=4)


def light_pylon(kit):
    """A tripod follow spot with a fork yoke, Fresnel lens and four barn doors."""
    flat(kit.lathe("Tripod shoe", [(0.342, 0), (0.355, 0.06), (0.281, 0.134), (0.12, 0.18)],
                   (0, 0, 0), "graphite", 10))
    for index in range(3):
        kit.extrude(f"Brace {index}", [(0.325, 0.066), (0.43, 0.01), (0.09, 1.16), (0.04, 0.89)],
                    0.077, (0, 0, 0), "steel", rotation=(0, 0, 2 * math.pi * index / 3))
    flat(kit.lathe("Telescopic mast", [(0.105, 0.14), (0.099, 1.36), (0.069, 1.43), (0.069, 2.25)],
                   (0, 0, 0), "graphite_metal", 10))
    flat(kit.cylinder("Clutch", 0.134, 0.098, (0, 0, 1.39), "amber", 10))
    kit.arch("Swivel yoke", 0.33, 0.399, 0.105, (0, 0, 2.6), "steel", 10,
             leg_height=0.105, rotation=(0, math.pi, 0))
    tilt = (-math.pi / 2 - 0.25, 0, 0)
    flat(kit.lathe("Spot housing", [(0.15, -0.37), (0.245, -0.275), (0.252, 0.045),
                                    (0.31, 0.15), (0.31, 0.237)], (0, 0, 2.6), "graphite", 12, tilt))
    flat(kit.torus("Lens bezel", 0.273, 0.036, (0, 0.226, 2.542), "amber", 14, 6, tilt))
    flat(kit.lathe("Fresnel", [(0.246, 0.22), (0.244, 0.26), (0.155, 0.303), (0.06, 0.319)],
                   (0, 0, 2.6), "porcelain", 12, tilt))
    for side in (-1, 1):
        flat(kit.cylinder(f"Pivot {side}", 0.085, 0.19, (side * 0.33, 0, 2.6), "amber", 10,
                          rotation=(0, math.pi / 2, 0)))
        kit.box(f"Side door {side}", (0.027, 0.39, 0.38), (side * 0.347, 0.396, 2.5),
                "graphite_metal", bevel=0.008, rotation=(-0.25, 0, -side * 0.32))
        kit.box(f"Shutter {side}", (0.44, 0.38, 0.025), (0, 0.395 + side * 0.077, 2.5 + side * 0.362),
                "graphite_metal", bevel=0.008, rotation=(-0.25 + side * 0.37, 0, 0))


def solar_trophy(kit):
    """The Spark bolt floats between two orbital rings above a finned chalice."""
    flat(kit.lathe("Cup", [(0.38, 0), (0.404, 0.044), (0.35, 0.135), (0.145, 0.21),
                            (0.132, 0.41), (0.323, 0.54), (0.36, 0.65)], (0, 0, 0), "graphite_metal", 16))
    kit.torus("Foot piping", 0.338, 0.03, (0, 0, 0.128), "amber", 16, 5)
    kit.torus("Orbit", 0.885, 0.07, (0, 0, 1.464), "amber", 32, 6, rotation=(math.pi / 2, 0, 0))
    flat(kit.ring("Precession", 1.003, 0.964, 0.086, (0, 0, 1.464), "steel", 32,
                  rotation=(math.pi / 2 - 0.38, 0.4, 0.36)))
    bolt = [(-0.329, 0.737), (0.41, 1.58), (0.104, 1.58), (0.32, 2.19),
            (-0.406, 1.345), (-0.096, 1.345)]
    kit.extrude("Spark", bolt, 0.242, (0, 0, 0), "amber", bevel=0.026)
    for side in (-1, 1):
        for i in range(3):
            profile = [(side * x, z) for x, z in ((0.15, 0.26), (0.32, 0.268), (0.73, 0.52),
                                                  (1.306 - 0.125 * i, 1.384 - 0.28 * i),
                                                  (0.76, 0.906 - 0.175 * i), (0.31, 0.44))]
            kit.extrude(f"Pinion {side} {i}", profile, 0.104, (0, -0.185 + 0.139 * i, 0),
                        "porcelain" if i != 1 else "steel", bevel=0.014)
    rng = random.Random(412)
    for i in range(8):
        angle = i * math.pi / 4
        flat(kit.cylinder(f"Dial mark {i}", rng.uniform(0.03, 0.048), 0.064,
                          (0.885 * math.cos(angle), 0.07, 1.464 + 0.885 * math.sin(angle)),
                          "porcelain", 8, rotation=(math.pi / 2, 0, 0)))


def gallery_frame(kit):
    """Modular arched portal. The fluted piers and split cornice leave a clear central vista."""
    kit.arch("Main span", 1.88, 2.16, 0.38, (0, 0, 2.41), "graphite", 20, leg_height=2.41)
    for side in (-1, 1):
        kit.arch(f"Fillet {side}", 1.936, 2.015, 0.052, (0, side * 0.194, 2.41), "amber", 20,
                 leg_height=2.258)
        kit.box(f"Pier base {side}", (0.7, 0.93, 0.278), (side * 2.045, 0, 0.139), "graphite_metal",
                bevel=0.058)
        kit.box(f"Console {side}", (0.548, 0.613, 0.201), (side * 2.01, 0, 2.36), "steel", bevel=BEVEL)
        for i in range(3):
            kit.box(f"Flute {side} {i}", (0.064, 0.08, 2.1), (side * (2.11 + 0.087 * i), 0.164, 1.27),
                    "porcelain", bevel=0.015)
    for i in range(-4, 5):
        a = i * math.pi / 10
        kit.box(f"Voussoir {i}", (0.178, 0.467, 0.344), (2.071 * math.sin(a), 0, 2.41 + 2.071 * math.cos(a)),
                "porcelain" if i else "amber", bevel=0.022, rotation=(0, a, 0))


def orrery_monument(kit):
    """A brass armillary on a stepped basalt bearing, indexed in twelve hours."""
    flat(kit.lathe("Basalt stylobate", [(1.84, 0), (1.9, 0.06), (1.9, 0.21), (1.81, 0.28),
                                        (1.57, 0.28), (1.57, 0.46), (1.5, 0.53), (1.18, 0.53),
                                        (0.84, 0.96), (0.84, 1.13)], (0, 0, 0), "basalt", 16))
    for i, (radius, z) in enumerate(((1.91, 0.16), (1.58, 0.4), (0.91, 1.1))):
        flat(kit.ring(f"Gilt course {i}", radius, radius - 0.09, 0.065, (0, 0, z), "brass", 16))
    for i in range(8):
        kit.extrude(f"Escapement fin {i}", [(0.76, 0.54), (1.31, 0.54), (1.24, 0.71),
                                            (0.83, 1.03), (0.74, 1.03)], 0.115, (0, 0, 0), "steel",
                    bevel=0.018, rotation=(0, 0, i * math.pi / 4))
    flat(kit.lathe("Polar bearing", [(0.71, 1.12), (0.79, 1.2), (0.79, 1.3), (0.33, 1.57),
                                     (0.21, 1.57), (0.17, 1.84)], (0, 0, 0), "brass", 16))
    centre = Vector((0, 0, 3.6))
    vertical = (math.pi / 2, 0, 0)
    flat(kit.ring("Graduated meridian", 2.03, 1.86, 0.16, centre, "brass", 48, vertical))
    for i in range(12):
        a = i * math.pi / 6
        location = (1.96 * math.sin(a), 0, centre.z + 1.96 * math.cos(a))
        kit.box(f"Hour index {i}", (0.09, 0.23, 0.36 if i % 3 == 0 else 0.21),
                location, "porcelain", bevel=0.018, rotation=(0, a, 0))
    kit.cylinder("Spindle", 0.062, 4.36, centre, "steel", 10)
    kit.sphere("Solar heart", 0.535, centre, "amber", 16, 10)
    kit.torus("Solar corona", 0.63, 0.034, centre, "brass", 24, 6, vertical)
    # Build each planet in its own inclined orbital plane so it sits exactly on its track.
    for i, (r, tilt, node, phase, size, mat) in enumerate((
            (0.95, -0.46, 0.18, 0.48, 0.15, "steel"),
            (1.4, 0.92, -0.37, 2.35, 0.24, "porcelain"),
            (2.22, 0.4, 0.32, -0.32, 0.31, "amber"))):
        plane = Matrix.Rotation(node, 3, 'Z') @ Matrix.Rotation(tilt, 3, 'X')
        kit.torus(f"Ecliptic {i}", r, 0.045, centre, "steel" if i == 1 else "brass", 40, 6, plane.to_euler())
        planet = centre + plane @ Vector((r * math.cos(phase), r * math.sin(phase), 0))
        kit.sphere(f"Planet {i}", size, planet, mat, 12, 8)
        if i == 2:
            flat(kit.ring("Planetary belt", 0.49, 0.355, 0.043, planet, "porcelain", 20, (-0.42, 0.2, 0)))


def lighting_arch_pavilion(kit):
    """Open calibration bay with a graduated soffit, rim lights and paired material swatches."""
    kit.box("Dais", (8.6, 3.25, 0.22), (0, 0, 0.11), "basalt", bevel=0.09)
    kit.box("Threshold", (6.84, 0.09, 0.06), (0, 1.6, 0.16), "amber", bevel=0.012)
    for side in (-1, 1):
        kit.arch(f"Vault rib {side}", 2.97, 3.26, 0.34, (0, side * 0.75, 2.81),
                 "graphite_metal", 28, leg_height=2.62)
        kit.arch(f"Light cove {side}", 2.92, 3.04, 0.08, (0, side * 0.92, 2.81),
                 "amber", 28, leg_height=2.4)
        x = side * 3.68
        kit.extrude(f"Rim tower {side}", [(side * u, h) for u, h in
                    ((-0.45, 0.2), (0.49, 0.2), (0.49, 0.68), (0.2, 4.18), (-0.2, 4.76), (-0.45, 1.4))],
                    1.13, (x, 0, 0), "steel", bevel=0.045)
        for j in range(5):
            kit.box(f"Strip diffuser {side} {j}", (0.26, 0.14, 0.61), (x, 0.59, 0.79 + j * 0.71),
                    "porcelain", bevel=0.026)
        for j, mat in enumerate(("graphite_metal", "brass") if side < 0 else ("porcelain", "steel")):
            foot = (side * (2.3 - 1.08 * j), 0.58 - 0.58 * j, 0.22)
            h = 1.08 - j * 0.35
            flat(kit.lathe(f"Sample stand {mat}", [(0.46, 0), (0.45, 0.12), (0.28, h - 0.1),
                                                   (0.43, h), (0.43, h + 0.08)], foot, "graphite", 12))
            kit.sphere(f"BRDF sample {mat}", 0.405, (foot[0], foot[1], foot[2] + h + 0.48), mat, 16, 10)
    for i in range(-7, 8):
        a = i * math.pi / 16
        kit.box(f"Vault baffle {i}", (0.28, 2.15, 0.25 + 0.055 * (7 - abs(i))),
                (3.24 * math.sin(a), 0, 2.81 + 3.24 * math.cos(a)), "porcelain" if i else "amber",
                bevel=0.025, rotation=(0, a, 0))


def foucault_pendulum(kit):
    """Three open lancets suspend a brass bob above a compass rose and graduated dial."""
    flat(kit.lathe("Pendulum plinth", [(1.94, 0), (2.0, 0.06), (2.0, 0.19), (1.9, 0.27),
                                       (1.81, 0.27), (1.8, 0.35)], (0, 0, 0), "basalt", 32))
    flat(kit.ring("Dial bezel", 1.84, 1.73, 0.09, (0, 0, 0.34), "brass", 32))
    flat(kit.cylinder("Enamel dial", 1.49, 0.032, (0, 0, 0.35), "porcelain", 32))
    for i in range(36):
        a = i * math.tau / 36
        r = 1.315 if i % 3 == 0 else 1.39
        kit.box(f"Minute track {i}", (0.05, 0.28 if i % 3 == 0 else 0.13, 0.018),
                (-r * math.sin(a), r * math.cos(a), 0.37), "graphite_metal", rotation=(0, 0, a))
    for i in range(8):
        kit.extrude(f"Compass point {i}", [(-0.14, 0.2), (0, 1.15 if i % 2 == 0 else 0.78), (0.14, 0.2)],
                    0.018, (0, 0, 0.371), "brass" if i % 2 == 0 else "steel",
                    rotation=(-math.pi / 2, 0, math.pi * i / 4))
    for i in range(3):
        turn = (0, 0, math.pi / 6 + i * math.tau / 3)
        kit.extrude(f"Swept pier {i}", [(1.49, 0.33), (1.94, 0.25), (1.72, 3.2), (1.18, 4.53),
                                        (0.19, 5.31), (0.16, 5.01), (0.93, 4.26), (1.43, 3.04)],
                    0.27, (0, 0, 0), "graphite_metal", bevel=0.04, rotation=turn)
        kit.extrude(f"Porcelain quill {i}", [(1.77, 0.38), (1.96, 0.3), (1.74, 3.29), (1.14, 4.61),
                                            (1.54, 3.09)], 0.34, (0, 0, 0), "porcelain",
                    bevel=0.022, rotation=turn)
        kit.extrude(f"Pier shoe {i}", [(1.45, 0.32), (1.96, 0.25), (1.92, 0.62), (1.46, 0.83)],
                    0.42, (0, 0, 0), "brass", bevel=0.03, rotation=turn)
    flat(kit.lathe("Gimbal crown", [(0.1, 4.82), (0.38, 5.06), (0.38, 5.33), (0.24, 5.43),
                                    (0.16, 5.6)], (0, 0, 0), "brass", 16))
    kit.ring("Crown lamp", 0.39, 0.32, 0.09, (0, 0, 5.2), "amber", 16)
    # All moving pieces share the same local axis, caught partway through a swing.
    pivot = Vector((0, 0, 4.91))
    swing = Matrix.Rotation(0.146, 3, 'Y')
    axis = swing.to_euler()
    kit.cylinder("Suspension wire", 0.031, 3.7, pivot + swing @ Vector((0, 0, -1.85)), "steel", 10,
                 rotation=axis)
    bob = pivot + swing @ Vector((0, 0, -3.91))
    kit.sphere("Polished pendulum bob", 0.444, bob, "brass", 24, 14)
    kit.ring("Equatorial inlay", 0.455, 0.41, 0.081, bob, "amber", 32, axis)
    flat(kit.lathe("Tracing point", [(0.012, -0.6), (0.125, -0.436), (0.125, -0.39)],
                   bob, "graphite_metal", 12, axis))


PROPS = (
    # name, builder, triangle budget (art direction), LOD1 decimate ratio, collision kind, collision cap
    ("display_pedestal", display_pedestal, 900, 0.36, "box", 200),
    ("info_signpost", info_signpost, 700, 0.36, "hull", 64),
    ("supply_crate", supply_crate, 600, 0.36, "box", 200),
    ("light_pylon", light_pylon, 1200, 0.36, "hull", 64),
    ("solar_trophy", solar_trophy, 2200, 0.36, "hull", 96),
    ("gallery_frame", gallery_frame, 1700, 0.36, "box", 12),
    ("showcase_orrery_monument", orrery_monument, 5200, 0.4, "hull", 128),
    ("showcase_lighting_arch_pavilion", lighting_arch_pavilion, 4800, 0.42, "box", 12),
    ("showcase_foucault_pendulum", foucault_pendulum, 3600, 0.38, "hull", 160),
)


class ActionKit(spark_kit.Kit):
    """Common export policy for the seven stage kits, leaving the base library unchanged."""

    def _decimate(self, obj, ratio):
        # Joining collapsed triangles back into n-gons can open thin shells at export.
        # Keep the collapse triangulation, and use face normals on the reduced topology.
        modifier = obj.modifiers.new("Triangulated LOD", "DECIMATE")
        modifier.ratio = ratio
        modifier.use_collapse_triangulate = True
        bpy.context.view_layer.objects.active = obj
        bpy.ops.object.modifier_apply(modifier=modifier.name)
        # Collapse can reorder otherwise identical pole vertices. Sort the temporary
        # mesh by position before export, leaving distinct coincident vertices intact.
        bm = bmesh.new()
        bm.from_mesh(obj.data)
        # A collapsed bevel can lift a foot by several centimetres. Keep the
        # namespaced landmarks on the same plane when switching detail levels,
        # without reauthoring the unprefixed legacy kit or its collision hulls.
        prefixes = ("showcase_", "fps_", "tf_", "rts_", "racing_", "platformer_", "vs_")
        if obj.name.endswith("_lod1") and obj.name.startswith(prefixes):
            floor = min(v.co.z for v in bm.verts)
            bmesh.ops.translate(bm, vec=Vector((0, 0, -floor)), verts=bm.verts)
        # Tiny closed fittings can collapse to a triangle and its exact reverse.
        # Remove only those isolated zero-volume shells, never one side of a surface.
        flakes = [v for v in bm.verts if len(v.link_faces) == 2 and len(v.link_edges) == 2
                  and set(v.link_faces[0].verts) == set(v.link_faces[1].verts)]
        if flakes:
            bmesh.ops.delete(bm, geom=flakes, context="VERTS")
        ordered = sorted(bm.verts, key=lambda vertex: tuple(vertex.co))
        rank = {vertex: i for i, vertex in enumerate(ordered)}
        bm.verts.sort(key=rank.get)
        bm.to_mesh(obj.data)
        bm.free()
        flat(obj)

    def sphere(self, *args, **kwargs):
        # BMesh can enumerate polar triangles in a different order on each invocation.
        obj = super().sphere(*args, **kwargs)
        mesh = obj.data
        positions = [tuple(v.co) for v in mesh.vertices]
        faces = sorted(tuple(f.vertices) for f in mesh.polygons)
        # Collapse breaks ties on the edge index and direction. Rebuild both
        # in a fixed order, including the polar fan, before the object is joined.
        edges = sorted({tuple(sorted((a, b))) for face in faces
                        for a, b in zip(face, face[1:] + face[:1])})
        mesh.clear_geometry()
        mesh.from_pydata(positions, edges, faces)
        for face in mesh.polygons:
            face.use_smooth = len(face.vertices) == 4
        return obj

    def write_provenance(self):
        path = super().write_provenance()
        support = Path(__file__).resolve()
        document = json.loads(path.read_text(encoding="utf-8"))
        if self.script != support:
            document["author_support"] = {"path": support.relative_to(self.repo).as_posix(),
                                          "sha256": spark_kit.sha256(support)}
        # Windows resolves the two Git trees Tools/ and tools/ to the same directory.
        # Keep the tracked spelling so validation also works on case-sensitive hosts.
        for key in ("author_script", "library", "author_support"):
            if key in document:
                document[key]["path"] = "tools/blender/" + Path(document[key]["path"]).name
        path.write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8", newline="\n")
        return path


def studio_preview(kit, layout, elevation, yaw, ground_color):
    """Arrange editable collections after saving, fitting the camera to their projected corners."""
    if set(layout) != {record["name"] for record in kit.records}:
        raise ValueError("Preview layout must include every exported collection")
    scene = bpy.context.scene
    camera = bpy.data.objects.new("Preview camera", bpy.data.cameras.new("Preview camera"))
    scene.collection.objects.link(camera)
    camera.rotation_euler = (math.radians(90 - elevation), 0, math.radians(180 - yaw))
    rotation = camera.rotation_euler.to_matrix()
    camera.data.type = "ORTHO"
    projected = []
    for name, (x, y, z, turn) in layout.items():
        pose = Matrix.Translation((x, y, z)) @ Matrix.Rotation(math.radians(turn), 4, 'Z')
        for part in bpy.data.collections[name].objects:
            part.matrix_world = pose @ part.matrix_world
            projected.extend(rotation.transposed() @ (part.matrix_world @ Vector(v)) for v in part.bound_box)
    lower = Vector(min(pt[i] for pt in projected) for i in range(3))
    upper = Vector(max(pt[i] for pt in projected) for i in range(3))
    span = upper - lower
    camera.data.ortho_scale = 1.12 * max(span.x, span.y * 16 / 9)
    camera.location = rotation @ ((lower + upper) * 0.5 + Vector((0, 0, 75)))
    camera.data.clip_end = 400
    scene.camera = camera
    for mat in bpy.data.materials:
        mat.diffuse_color = (*(c ** 2.2 for c in mat.diffuse_color[:3]), 1.0)
    ground = kit.box("Preview floor", (400.0, 400.0, 0.02), (0, 0, -0.011), "collision")
    ground.data.materials[0].diffuse_color = (*ground_color, 1.0)
    scene.render.engine = "BLENDER_WORKBENCH"
    scene.render.resolution_x, scene.render.resolution_y = 1600, 900
    scene.render.resolution_percentage = 100
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_mode = "RGB"
    scene.render.image_settings.compression = 100
    scene.render.use_stamp = False
    for prop in scene.render.bl_rna.properties:
        if prop.identifier.startswith("use_stamp_") and not prop.is_readonly:
            setattr(scene.render, prop.identifier, False)
    scene.render.dither_intensity = 0.0
    scene.display.render_aa = "8"
    scene.view_settings.view_transform = "Standard"
    scene.view_settings.exposure = 1.55
    shading = scene.display.shading
    shading.light = "STUDIO"
    shading.color_type = "MATERIAL"
    shading.show_shadows = True
    shading.shadow_intensity = 0.45
    shading.show_cavity = True
    shading.cavity_type = "SCREEN"
    scene.display.light_direction = (0.42, 0.45, 0.82)
    path = kit.art_dir / "preview.png"
    scene.render.filepath = str(path)
    bpy.ops.render.render(write_still=True)
    if not path.is_file():
        raise RuntimeError(f"Workbench preview was not written to {path}")


def main():
    args = spark_kit.parse_args()
    kit = ActionKit(args.repo, "SparkGame", __file__, PALETTE, short="Showcase")
    kit.blend_path = kit.art_dir / "showcase_kit.blend"
    for name, builder, budget, lod_ratio, collision, cap in PROPS:
        builder(kit)
        kit.export_asset(name, triangle_budget=budget, lod_ratio=lod_ratio, collision=collision, collision_cap=cap)
    kit.save_blend()
    kit.write_provenance()
    layout = {"display_pedestal": (0.5, 2.2, 0, 0), "solar_trophy": (0.5, 2.2, 1.1, 0),
              "gallery_frame": (0.5, 0, 0, 0), "light_pylon": (3.24, 3.1, 0, 29),
              "info_signpost": (-2.26, 3.2, 0, -23), "supply_crate": (-1.47, 4.04, 0, -18),
              "showcase_orrery_monument": (6.31, 0.48, 0, 26),
              "showcase_lighting_arch_pavilion": (-6.7, -0.8, 0, -12),
              "showcase_foucault_pendulum": (11.38, 0.5, 0, 10)}
    studio_preview(kit, layout, 15, 6, (0.15, 0.19, 0.25))


if __name__ == "__main__":
    main()
