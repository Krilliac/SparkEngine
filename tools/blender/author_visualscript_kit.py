"""Author the SparkGameVisualScript "Blueprint lab" kit with Blender 5.2.1 LTS; Spark Open License 1.0.

Art direction (owner-approved): a blueprint lab where every interactive piece shows its state in
colour and shape. Clear mechanical affordances: handles, rails, plates and lamps with an on/off
state. Every MTL diffuse is one of the four palette colours (Blueprint navy #1B2A4A, Node cyan
#34C6D3, Signal green #58C26B, Off grey #6B7280); shades differ only by roughness and metalness.
Faceted flat shading, 2-4 cm chamfers on hard edges, 3-5 materials per prop, no texture maps.

State language: Signal green is always "on/armed", Off grey is always "off/idle", Node cyan marks
the part a player touches or a script drives (lever grip, door handle, plate rim, lamp junction).

Props face Blender +Y, which the kit export (forward_axis='Z') writes as OBJ +Z; the pivot is the
ground-contact centre (Blender z = 0). Sizes are metres and match the demo world in
GameModules/SparkGameVisualScript/Source/Core/VisualScriptDemoWorld.cpp, which places the lever and
pressure plate at the player spawn and the sliding door flanked by two signal lamps behind the
coin row:
  lever           1.2 m tall floor lever, handle thrown forward (the "on" position)
  sliding_door    2 x 3 m framed door on a top rail, closed, green "unlocked" lamp on the header
  pressure_plate  1.2 m square floor plate, grey pad (idle) with green armed LEDs and a cyan rim
  signal_lamp     2.4 m post with a green (on) and a grey (off) lens

Run (the Workbench preview needs an OpenGL context; on a display-less Linux host wrap Blender in xvfb-run):
  PYTHONHOME=/usr xvfb-run -a blender -b --factory-startup --python-exit-code 1 \
    --python tools/blender/author_visualscript_kit.py -- --repo .
  python3 tools/blender/validate_kit.py Art/Blender/SparkGameVisualScript/provenance.json
"""
import math
from pathlib import Path
import sys


def hex_rgb(value):
    """#RRGGBB as the 0-1 triple written verbatim to the MTL Kd line."""
    return tuple(round(int(value[i:i + 2], 16) / 255.0, 6) for i in (1, 3, 5))


NAVY = hex_rgb("#1B2A4A")
CYAN = hex_rgb("#34C6D3")
GREEN = hex_rgb("#58C26B")
GREY = hex_rgb("#6B7280")

PALETTE = {
    "navy": (NAVY, 0.72, 0.0),         # painted housings, plinths, door panel
    "navy_steel": (NAVY, 0.38, 0.75),  # blued steel frames
    "cyan": (CYAN, 0.35, 0.0),         # node accents: grips, handles, rims, junctions
    "green": (GREEN, 0.3, 0.0),        # "on" lenses and LEDs
    "grey": (GREY, 0.62, 0.0),         # "off" lenses and idle pads
    "grey_steel": (GREY, 0.3, 0.9),    # bare steel: arms, rails, rollers, posts
}

BEVEL = 0.03          # chamfer on hard edges (art direction: 2-4 cm)
SMALL_BEVEL = 0.02    # chamfer for parts thinner than about 8 cm
LOD_RATIO = 0.36      # LOD1 must stay at or under 40% of its source
LOD_LIMIT = 0.40
COLLISION_CAP = 200
HALF_PI = math.pi / 2


def flat(obj):
    """Faceted flat shading (the library smooths cylinder and ring sides)."""
    for polygon in obj.data.polygons:
        polygon.use_smooth = False
    return obj


def chamfer(obj, width=SMALL_BEVEL, min_angle=math.radians(50)):
    """Flat-shade and chamfer only the hard edges (face angle >= min_angle) of a built part."""
    import bmesh

    bm = bmesh.new()
    bm.from_mesh(obj.data)
    hard = [edge for edge in bm.edges if edge.is_manifold and edge.calc_face_angle(0.0) >= min_angle]
    bmesh.ops.bevel(bm, geom=hard, offset=width, segments=1, profile=0.5, affect="EDGES", clamp_overlap=True)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.to_mesh(obj.data)
    bm.free()
    return flat(obj)


def lens(kit, name, radius, y, z, mat, x=0.0):
    """Round lamp lens facing +Y (the prop's front), chamfered so it reads as a domed signal."""
    return chamfer(kit.cylinder(name, radius, 0.05, (x, y, z), mat, segments=10, rotation=(HALF_PI, 0, 0)))


def lever(kit):
    """1.2 m floor lever: navy base and housing, steel arm thrown forward, cyan grip, on/off lamps."""
    import bmesh

    flat(kit.box("Base plate", (0.62, 0.46, 0.08), (0, 0, 0.04), "navy", bevel=BEVEL))
    flat(kit.box("Housing", (0.34, 0.26, 0.26), (0, -0.02, 0.21), "navy", bevel=BEVEL))
    # Two steel cheeks carry the pivot pin; the arm swings between them along Y.
    for side, x in (("left", -0.13), ("right", 0.13)):
        flat(kit.box(f"Cheek {side}", (0.05, 0.22, 0.2), (x, 0.0, 0.42), "grey_steel", bevel=SMALL_BEVEL))
    pivot_z = 0.46
    chamfer(kit.cylinder("Pivot pin", 0.045, 0.34, (0, 0, pivot_z), "grey_steel", segments=8,
                         rotation=(0, HALF_PI, 0)))
    # Arm leans 22 degrees toward the front: the thrown ("on") position.
    lean = math.radians(22)
    direction = (0.0, math.sin(lean), math.cos(lean))
    arm_length = 0.5
    arm_centre = arm_length / 2
    flat(kit.box("Arm", (0.06, 0.06, arm_length),
                 (0, direction[1] * arm_centre, pivot_z + direction[2] * arm_centre), "grey_steel",
                 bevel=SMALL_BEVEL, rotation=(-lean, 0, 0)))
    grip_length = 0.24
    grip_centre = arm_length + grip_length / 2
    chamfer(kit.cylinder("Grip", 0.05, grip_length,
                         (0, direction[1] * grip_centre, pivot_z + direction[2] * grip_centre), "cyan",
                         segments=8, rotation=(-lean, 0, 0)))
    # Knob: a faceted ball whose top is 1.2 m.
    knob_distance = arm_length + grip_length + 0.02
    knob_z = pivot_z + direction[2] * knob_distance
    bm = bmesh.new()
    bmesh.ops.create_uvsphere(bm, u_segments=8, v_segments=5, radius=1.2 - knob_z)
    # create_uvsphere emits its faces in a run-dependent order (the vertices are stable), which
    # leaks into the .blend digest and the OBJ normal order; sort them by vertex indices.
    bm.verts.index_update()
    face_keys = {face: tuple(vertex.index for vertex in face.verts) for face in bm.faces}
    face_rank = {key: rank for rank, key in enumerate(sorted(face_keys.values()))}
    bm.faces.sort(key=lambda face: face_rank[face_keys[face]])  # BMesh sort keys must be numbers
    flat(kit._add("Knob", bm, "cyan", (0, direction[1] * knob_distance, knob_z), (0, 0, 0)))
    # State lamps on the housing front: green "on" lit, grey "off" dark.
    lens(kit, "Lamp on", 0.045, 0.12, 0.24, "green", x=0.08)
    lens(kit, "Lamp off", 0.045, 0.12, 0.24, "grey", x=-0.08)
    # Wing tip makes the throw direction legible at the stage camera distance.
    kit.extrude("Grip pointer", [(-0.145, 0), (0, 0.085), (0.145, 0), (0, 0.035)],
                0.088, (0, 0.266, 1.018), "cyan")
    kit.export_asset("lever", triangle_budget=600, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def sliding_door(kit):
    """2 x 3 m sliding door: blued steel frame, navy panel on a top rail, cyan handle band, green lamp."""
    for side, x in (("left", -0.9), ("right", 0.9)):
        flat(kit.box(f"Jamb {side}", (0.2, 0.3, 2.75), (x, 0, 1.375), "navy_steel", bevel=BEVEL))
    flat(kit.box("Header", (2.0, 0.345, 0.25), (0, 0, 2.875), "navy_steel", bevel=BEVEL))
    flat(kit.box("Top rail", (1.96, 0.08, 0.08), (0, 0.19, 2.66), "grey_steel", bevel=SMALL_BEVEL))
    flat(kit.box("Floor guide", (1.6, 0.1, 0.04), (0, 0.2, 0.02), "grey_steel", bevel=SMALL_BEVEL))
    # Panel hangs in front of the frame from two rollers on the rail.
    flat(kit.box("Panel", (1.64, 0.08, 2.52), (0, 0.2, 1.33), "navy", bevel=BEVEL))
    for side, x in (("left", -0.55), ("right", 0.55)):
        chamfer(kit.cylinder(f"Roller {side}", 0.07, 0.06, (x, 0.2, 2.66), "grey_steel", segments=8,
                             rotation=(HALF_PI, 0, 0)))
        flat(kit.box(f"Hanger {side}", (0.08, 0.04, 0.14), (x, 0.2, 2.56), "grey_steel", bevel=SMALL_BEVEL))
    # Cyan node band across the panel and a vertical pull handle at the leading edge.
    flat(kit.box("Node band", (1.5, 0.03, 0.12), (0, 0.25, 1.9), "cyan", bevel=SMALL_BEVEL))
    flat(kit.box("Pull handle", (0.07, 0.07, 0.7), (0.6, 0.28, 1.1), "cyan", bevel=SMALL_BEVEL))
    for index, z in enumerate((0.78, 1.42)):
        flat(kit.box(f"Handle standoff {index + 1}", (0.05, 0.06, 0.05), (0.6, 0.245, z), "grey_steel",
                     bevel=0.015))
    lens(kit, "Unlocked lamp", 0.07, 0.17, 2.875, "green")
    for side in (-1, 1):
        # Paired traces join the output on the panel, like sockets on a script graph.
        path = [(0.54, 0.36), (0.64, 0.36), (0.64, 0.53), (0.125, 1.11),
                (0.125, 1.7), (0.051, 1.7), (0.051, 1.074), (0.54, 0.487)]
        kit.extrude(f"Bus trace {side}", [(side * x, z) for x, z in path], 0.025,
                    (0, 0.243, 0), "grey_steel")
    flat(kit.ring("Output jack", 0.237, 0.163, 0.058, (0, 0.278, 1.897), "green", 12,
                  rotation=(HALF_PI, 0, 0)))
    kit.export_asset("sliding_door", triangle_budget=900, lod_ratio=LOD_RATIO, collision="box",
                     collision_cap=COLLISION_CAP)


def pressure_plate(kit):
    """1.2 m square plate: blued steel frame, cyan rim, raised grey pad with a cyan chevron, green LEDs."""
    flat(kit.box("Frame", (1.2, 1.2, 0.08), (0, 0, 0.04), "navy_steel", bevel=BEVEL))
    flat(kit.box("Node rim", (1.04, 1.04, 0.04), (0, 0, 0.09), "cyan", bevel=SMALL_BEVEL))
    flat(kit.box("Pad", (0.94, 0.94, 0.06), (0, 0, 0.12), "grey", bevel=BEVEL))
    # Chevron points to the prop's front (+Y) so the plate's orientation reads from above.
    chevron = [(-0.22, -0.06), (0.0, 0.14), (0.22, -0.06), (0.22, -0.16), (0.0, 0.04), (-0.22, -0.16)]
    kit.extrude("Chevron", chevron[::-1], 0.02, (0, 0, 0.16), "cyan", rotation=(-HALF_PI, 0, 0))
    for index, (x, y) in enumerate(((-0.53, -0.53), (0.53, -0.53), (0.53, 0.53), (-0.53, 0.53))):
        # Chamfer only the cap rims (the 60-degree hexagon side edges stay sharp) to hold the 400-tri budget.
        chamfer(kit.cylinder(f"Armed LED {index + 1}", 0.028, 0.03, (x, y, 0.09), "green", segments=6),
                width=0.008, min_angle=math.radians(75))
    flat(kit.ring("Pressure sensor", 0.422, 0.36, 0.028, (0, 0, 0.145), "navy_steel", 8,
                  rotation=(0, 0, math.pi / 8)))
    kit.export_asset("pressure_plate", triangle_budget=400, lod_ratio=LOD_RATIO, collision="box",
                     collision_cap=COLLISION_CAP)


def signal_lamp(kit):
    """2.4 m signal post: navy plinth, steel post, cyan node junction, navy head with green/grey lenses."""
    flat(kit.box("Plinth", (0.5, 0.5, 0.12), (0, 0, 0.06), "navy", bevel=BEVEL))
    chamfer(kit.cylinder("Plinth collar", 0.12, 0.1, (0, 0, 0.17), "grey_steel", segments=8))
    flat(kit.cylinder("Post", 0.06, 1.62, (0, 0, 1.03), "grey_steel", segments=8))
    # Node junction box halfway up: where the script "wire" enters the lamp.
    flat(kit.box("Node junction", (0.2, 0.2, 0.22), (0, 0, 1.05), "cyan", bevel=BEVEL))
    # Lamp head: green "on" lens above the grey "off" lens, each under a steel visor.
    flat(kit.box("Head", (0.3, 0.24, 0.54), (0, 0, 2.11), "navy", bevel=BEVEL))
    flat(kit.box("Head cap", (0.36, 0.3, 0.04), (0, 0, 2.38), "navy", bevel=SMALL_BEVEL))
    for label, z, mat in (("on", 2.22, "green"), ("off", 1.98, "grey")):
        lens(kit, f"Lens {label}", 0.09, 0.14, z, mat)
        flat(kit.box(f"Visor {label}", (0.24, 0.1, 0.03), (0, 0.17, z + 0.11), "grey_steel", bevel=0.012))
    # Two forks around the optical head break up the post silhouette.
    for side in (-1, 1):
        kit.extrude(f"Light guide {side}", [(side * x, z) for x, z in
                    [(0.023, 1.41), (0.089, 1.41), (0.249, 1.827), (0.249, 2.27),
                     (0.184, 2.194), (0.184, 1.864)]], 0.128, (0, 0, 0), "cyan")
    flat(kit.torus("Node port", 0.102, 0.021, (0, 0.114, 1.05), "green", 12, 5,
                   rotation=(HALF_PI, 0, 0)))
    kit.export_asset("signal_lamp", triangle_budget=700, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def logic_gate(kit):
    """A two-input logic pylon, with raised traces and a floating output lens."""
    flat(kit.lathe("Terminal base", [(0.67, 0), (0.712, 0.073), (0.712, 0.181),
                                    (0.501, 0.296), (0.441, 0.44)], (0, 0, 0), "navy_steel", 8))
    flat(kit.ring("Powered rim", 0.68, 0.57, 0.088, (0, 0, 0.213), "cyan", 8))
    for side in (-1, 1):
        spar = [(0.062, 0.349), (0.351, 0.322), (0.762, 1.1), (0.762, 2.375),
                (0.521, 2.695), (0.481, 1.173)]
        kit.extrude(f"Logic fork {side}", [(side * x, z) for x, z in spar], 0.368, (0, 0, 0),
                    "navy", bevel=BEVEL)
        kit.extrude(f"Input bus {side}", [(side * x, z) for x, z in
                    [(0.183, 0.423), (0.29, 0.422), (0.659, 1.107), (0.659, 2.25),
                     (0.582, 2.35), (0.582, 1.146)]], 0.046, (0, 0.183, 0), "cyan")
        lens(kit, f"Input {side}", 0.127, 0.22, 1.173, "green", x=0.61 * side)
    flat(kit.torus("Gate bezel", 0.541, 0.081, (0, 0, 2.324), "grey_steel", 20, 6, (HALF_PI, 0, 0)))
    flat(kit.sphere("AND output", 0.361, (0, 0, 2.324), "green", 12, 7, scale=(1, 0.72, 1)))
    kit.extrude("Advance", [(0.105, -0.199), (-0.156, 0), (0.105, 0.199)],
                0.071, (0, 0.256, 2.324), "navy")
    kit.export_asset("logic_gate", triangle_budget=1550, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def energy_node(kit):
    """An octagonal induction socket and a suspended double-ended crystal."""
    flat(kit.lathe("Relay socket", [(0.49, 0), (0.532, 0.041), (0.532, 0.152),
                                    (0.36, 0.26), (0.36, 0.337)], (0, 0, 0), "navy_steel", 8))
    flat(kit.cylinder("Contact", 0.276, 0.063, (0, 0, 0.341), "green", segments=8))
    flat(kit.lathe("Pulse crystal", [(0.022, 0.503), (0.311, 0.912),
                                     (0.311, 1.036), (0.025, 1.512)], (0, 0, 0), "cyan", 6))
    flat(kit.torus("Field coil", 0.472, 0.043, (0, 0, 0.95), "green", 16, 5, (0.18, 0.33, 0)))
    for i in range(4):
        angle = i * HALF_PI
        kit.extrude(f"Inductor {i}", [(0.275, 0.079), (0.438, 0.079), (0.512, 0.348),
                    (0.362, 0.628), (0.302, 0.62), (0.358, 0.35)], 0.122, (0, 0, 0),
                    "grey_steel", bevel=0.016, rotation=(0, 0, angle))
    kit.export_asset("energy_node", triangle_budget=850, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def vs_logic_gate_archway(kit):
    """Twin node pillars joined by an illuminated execution bus and directional flow glyphs."""
    for side in (-1, 1):
        x = side * 2.45
        kit.box("Node pillar footing", (1.25, 1.8, 0.22), (x, 0, 0.11), "navy")
        kit.box("Pillar chassis", (0.95, 1.0, 3.9), (x, 0, 2.15), "navy_steel", bevel=0.08)
        kit.box("Pillar inset", (0.67, 0.06, 3.2), (x, 0.53, 2.13), "navy", bevel=0.03)
        for z in (0.8, 1.75, 2.7):
            kit.ring("Node port socket", 0.27, 0.17, 0.12, (x, 0.6, z), "grey_steel",
                     segments=12, rotation=(HALF_PI, 0, 0))
            kit.cylinder("Port state lens", 0.15, 0.05, (x, 0.68, z), "green" if side > 0 else "grey",
                         segments=12, rotation=(HALF_PI, 0, 0))
            kit.box("Node socket trace", (0.045, 0.04, 0.45), (x + side * 0.3, 0.58, z + 0.32), "cyan")
        kit.box("Pillar status stripe", (0.12, 1.04, 3.5), (x - side * 0.38, 0, 2.2), "cyan",
                bevel=0.025)
        kit.box("Pillar crown", (1.15, 1.25, 0.3), (x, 0, 4.2), "grey_steel", bevel=0.05)
    kit.box("Execution bus housing", (6.0, 1.15, 0.75), (0, 0, 4.6), "navy", bevel=0.09)
    for z in (4.34, 4.86):
        kit.box("Execution bus rail", (5.8, 1.22, 0.075), (0, 0, z), "grey_steel", bevel=0.02)
    kit.box("Execution bus luminous strip", (5.5, 0.055, 0.09), (0, 0.61, 4.6), "cyan")
    for x in (-1.6, -0.8, 0, 0.8, 1.6):
        kit.extrude("Execution flow arrow", [(-0.24, -0.18), (0.08, -0.18), (0.3, 0),
                    (0.08, 0.18), (-0.24, 0.18), (-0.02, 0)], 0.075, (x, 0.65, 4.6), "green")
    kit.ring("Top junction socket", 0.33, 0.23, 0.14, (0, 0, 4.98), "cyan", segments=12)
    kit.cylinder("Top junction cap", 0.2, 0.12, (0, 0, 5.02), "grey_steel", segments=12)
    kit.export_asset("vs_logic_gate_archway", triangle_budget=6500, lod_ratio=LOD_RATIO,
                     collision="box", collision_cap=COLLISION_CAP)


def vs_state_machine_core_pedestal(kit):
    """Hexagonal telemetry reactor with socket rings, a floating core and six state indicator vanes."""
    kit.lathe("Hexagonal machine foundation", [(1.5, 0), (1.5, 0.18), (1.27, 0.36),
                                               (1.17, 0.5)], (0, 0, 0), "navy", segments=6)
    kit.cylinder("Foundation cyan course", 1.3, 0.11, (0, 0, 0.33), "cyan", segments=6)
    kit.lathe("Telemetry pedestal", [(0.87, 0.5), (0.68, 0.85), (0.65, 1.35), (0.97, 1.65)],
              (0, 0, 0), "navy_steel", segments=12)
    kit.cylinder("Lower socket deck", 1.12, 0.17, (0, 0, 1.68), "grey_steel", segments=12)
    kit.ring("Lower socket ring", 1.14, 0.98, 0.09, (0, 0, 1.81), "cyan", segments=24)
    kit.lathe("Floating telemetry crystal", [(0.025, 2.04), (0.52, 2.4), (0.52, 2.95), (0.025, 3.44)],
              (0, 0, 0), "green", segments=6)
    kit.ring("Core equator", 0.56, 0.48, 0.13, (0, 0, 2.65), "cyan", segments=6)
    kit.ring("Upper socket ring", 1.0, 0.84, 0.14, (0, 0, 3.48), "grey_steel", segments=24)
    kit.torus("Upper data bus", 0.91, 0.045, (0, 0, 3.6), "cyan", major_segments=24, minor_segments=4)
    for i in range(6):
        a = math.tau * i / 6
        x, y = math.cos(a), math.sin(a)
        kit.box("State cage rib", (0.12, 0.14, 1.9), (0.96 * x, 0.96 * y, 2.65), "navy_steel",
                bevel=0.025, rotation=(0, 0, a))
        kit.box("State vane", (0.29, 0.12, 0.7), (1.1 * x, 1.1 * y, 2.65),
                "green" if i % 2 else "grey", bevel=0.03, rotation=(0, 0, a))
        kit.cylinder("Lower input socket", 0.12, 0.11, (0.94 * x, 0.94 * y, 1.87),
                     "green" if i % 2 else "grey", segments=8)
        kit.cylinder("Upper output socket", 0.1, 0.1, (0.9 * x, 0.9 * y, 3.68), "cyan", segments=8)
        kit.box("Footing circuit trace", (0.4, 0.045, 0.025), (1.09 * x, 1.09 * y, 0.495),
                "cyan", rotation=(0, 0, a))
    kit.cylinder("Telemetry antenna", 0.065, 0.44, (0, 0, 3.91), "grey_steel", segments=8)
    kit.sphere("Telemetry beacon", 0.14, (0, 0, 4.15), "green", segments=8, ring_count=4)
    kit.export_asset("vs_state_machine_core_pedestal", triangle_budget=6500, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def vs_rotary_signal_router(kit):
    """Eight detents on a rotary patch panel. A raised selector connects the lit pair."""
    kit.box("Connector plinth", (3.5, 2.2, 0.25), (0, 0, 0.125), "navy", bevel=0.096)
    kit.box("Bus rail", (3.16, 1.89, 0.092), (0, 0, 0.274), "cyan", bevel=0.03)
    kit.box("Switch base", (3.03, 1.74, 0.39), (0, 0, 0.485), "navy_steel", bevel=0.065)
    axis = (HALF_PI, 0, 0)
    height = 1.97
    for side in (-1, 1):
        x = side * 1.48
        kit.extrude("Pivot stanchion", [(-0.71, 0.59), (0.71, 0.59), (0.34, 2.04),
                                         (0, 2.3), (-0.34, 2.04)], 0.26, (x, 0, 0), "grey_steel",
                    bevel=0.044, rotation=(0, 0, HALF_PI))
        kit.cylinder("Dial trunnion", 0.186, 0.48, (x, 0, height), "cyan", 12, rotation=(0, HALF_PI, 0))
    kit.cylinder("Router drum", 1.49, 0.67, (0, 0, height), "navy", 32, rotation=axis)
    flat(kit.ring("Selector bezel", 1.53, 1.39, 0.21, (0, 0.31, height), "grey_steel", 32, axis))
    flat(kit.ring("Circuit edge", 1.39, 1.329, 0.08, (0, 0.36, height), "cyan", 32, axis))
    for i in range(8):
        a = math.tau * i / 8
        x, z = 1.095 * math.sin(a), height + 1.095 * math.cos(a)
        active = i in (1, 5)
        flat(kit.cylinder("Output socket", 0.228, 0.158, (x, 0.384, z), "navy_steel", 12, rotation=axis))
        flat(kit.ring("Jack collar", 0.216, 0.148, 0.066, (x, 0.47, z), "grey_steel", 12, axis))
        lens(kit, "Output status", 0.147, 0.49, z, "green" if active else "grey", x)
        kit.box("Signal trace", (0.09, 0.06, 0.59), (0.55 * math.sin(a), 0.351, height + 0.55 * math.cos(a)),
                "green" if active else "cyan", rotation=(0, a, 0))
    # A hollow paddle tip leaves each active lamp visible through the selector.
    for side in (-1, 1):
        a = math.pi / 4 + (math.pi if side < 0 else 0)
        kit.extrude("Selector blade", [(-0.24, 0), (0.24, 0), (0.095, 0.89), (-0.095, 0.89)],
                    0.15, (0, 0.57, height), "green", bevel=0.027, rotation=(0, a, 0))
        kit.ring("Contact window", 0.283, 0.19, 0.116,
                 (1.095 * math.sin(a), 0.588, height + 1.095 * math.cos(a)), "green", 16, axis)
    kit.cylinder("Selector spindle", 0.36, 0.43, (0, 0.57, height), "grey_steel", 16, rotation=axis)
    kit.cylinder("Knob inset", 0.29, 0.1, (0, 0.8, height), "navy", 16, rotation=axis)
    kit.box("Grip", (0.146, 0.24, 0.61), (0, 0.875, height), "cyan", bevel=0.051, rotation=(0, math.pi / 4, 0))
    for i in range(8):
        kit.box("Patch bay", (0.223, 0.084, 0.139), ((i - 3.5) * 0.32, 0.88, 0.47),
                "green" if i in (1, 5) else "grey", bevel=0.019)
    kit.export_asset("vs_rotary_signal_router", triangle_budget=4800, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def check_lod_limits(kit):
    for record in kit.records:
        lod = record["variants"]["lod1"]["triangle_count"]
        if lod > LOD_LIMIT * record["triangle_count"]:
            raise RuntimeError(f"{record['name']}: LOD1 {lod} exceeds {LOD_LIMIT:.0%} of {record['triangle_count']}")


def canonicalize_vertex_order(lines):
    """Sort OBJ positions and normals after Decimate reorders the lever knob's vertices."""
    def sort_key(entry):
        _, text = entry
        return tuple(float(v) for v in text.split()[1:]), text

    emitted = {"v": [], "vn": []}
    for line in lines:
        tag = line.split(" ", 1)[0]
        if tag in emitted:
            emitted[tag].append(line)
    remap = {}
    for tag, tag_lines in emitted.items():
        # The router blades touch. Equal coordinates can belong to separate closed
        # parts, so map each original position index independently. Only normals
        # can share an index without welding the parts together.
        canonical = []
        indices = [0] * len(tag_lines)
        for old, text in sorted(enumerate(tag_lines), key=sort_key):
            if tag == "v" or not canonical or text != canonical[-1]:
                canonical.append(text)
            indices[old] = len(canonical)
        remap[tag] = (indices, canonical)

    output, faces, written = [], [], set()
    for line in lines + [""]:
        tag = line.split(" ", 1)[0]
        if tag in remap:
            if tag not in written:
                output.extend(remap[tag][1])
                written.add(tag)
            continue
        if tag == "f":
            corners = []
            for corner in line.split()[1:]:
                position, uv, normal = corner.split("/")
                corners.append(f"{remap['v'][0][int(position) - 1]}/{uv}/{remap['vn'][0][int(normal) - 1]}")
            faces.append("f " + " ".join(corners))
            continue
        output.extend(sorted(faces))
        faces.clear()
        if line:
            output.append(line)
    return output


def main():
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import spark_kit
    from author_showcase_kit import ActionKit, studio_preview

    args = spark_kit.parse_args()
    kit = ActionKit(args.repo, "SparkGameVisualScript", __file__, PALETTE, short="VisualScript")
    kit.blend_path = kit.art_dir / "visualscript_kit.blend"
    lever(kit)
    sliding_door(kit)
    pressure_plate(kit)
    signal_lamp(kit)
    logic_gate(kit)
    energy_node(kit)
    vs_logic_gate_archway(kit)
    vs_state_machine_core_pedestal(kit)
    vs_rotary_signal_router(kit)
    check_lod_limits(kit)
    for record in kit.records:
        for export in (record, *record["variants"].values()):
            path = kit.repo / export["obj_path"]
            lines = canonicalize_vertex_order(path.read_text(encoding="utf-8").splitlines())
            path.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
            export["obj_sha256"] = spark_kit.sha256(path)
    kit.save_blend()
    kit.write_provenance()
    layout = {"signal_lamp": (-2.17, -0.43, 0, -18), "sliding_door": (-0.38, -0.95, 0, -5),
              "lever": (1.43, 1.12, 0, 13), "pressure_plate": (0.06, 1.1, 0, -8),
              "logic_gate": (2.05, -0.92, 0, 14), "energy_node": (-1.51, 1.25, 0, -22),
              "vs_logic_gate_archway": (0, -4, 0, -8),
              "vs_state_machine_core_pedestal": (4.5, 1.3, 0, 15),
              "vs_rotary_signal_router": (-4.92, 0.62, 0, -12)}
    studio_preview(kit, layout, 20, 8, (0.18, 0.235, 0.32))


if __name__ == "__main__":
    main()
