"""Author the SparkGameARPG "Action RPG Dungeon" kit with Blender 5.2.1 LTS; Spark Open License 1.0.

Art direction (owner-approved): obsidian crypts lit by arcane violet and embers, where loot pops against
dark ground. Jagged spires, cracked slabs, rune-cut bands and glowing inlays. Every MTL diffuse is one of
four exact palette colours (obsidian #1E1B24, bone #D8CFB8, arcane violet #7B4FD1, ember #D9502B); shades
differ only by roughness and metalness. Faceted flat shading, 2-4 cm chamfers on hard edges (flush inlays
under 2 cm thick stay square), 3-5 materials per prop, no texture maps.

Props face Blender +Y, which the kit export (forward_axis='Z') writes as OBJ +Z. The pivot is the
ground-contact centre (Blender z = 0). ARPGDungeonSystem places the kit in the crypt entry room (see
Art/Blender/SparkGameARPG/README.md).

Run (the Workbench preview needs an OpenGL context; on a display-less Linux host wrap Blender in xvfb-run):
  PYTHONHOME=/usr xvfb-run -a blender -b --factory-startup --python-exit-code 1 \
    --python tools/blender/author_arpg_kit.py -- --repo .
  python3 tools/blender/validate_kit.py Art/Blender/SparkGameARPG/provenance.json
"""
import math
from pathlib import Path
import random
import sys

import bmesh
import bpy
from mathutils import Euler, Vector

sys.path.insert(0, str(Path(__file__).resolve().parent))
import spark_kit  # noqa: E402


def hex_rgb(value):
    """#RRGGBB as the 0-1 triple written verbatim to the MTL Kd line."""
    return tuple(round(int(value[i:i + 2], 16) / 255.0, 6) for i in (1, 3, 5))


OBSIDIAN = hex_rgb("#1E1B24")
BONE = hex_rgb("#D8CFB8")
ARCANE = hex_rgb("#7B4FD1")
EMBER = hex_rgb("#D9502B")

PALETTE = {
    "obsidian": (OBSIDIAN, 0.32, 0.05),       # polished volcanic glass: pillars, spires, urn foot
    "obsidian_slab": (OBSIDIAN, 0.9, 0.0),    # cracked, matte floor slabs
    "obsidian_iron": (OBSIDIAN, 0.42, 0.85),  # blackened iron: frames, rune-cut bands, blades
    "bone": (BONE, 0.74, 0.0),                # bleached bone: urn body, spike tips
    "bone_gilt": (BONE, 0.26, 0.92),          # pale gilt: coins, goblet, crossguard
    "arcane": (ARCANE, 0.16, 0.0),            # glowing arcane inlays, crystals, portal membrane
    "ember": (EMBER, 0.28, 0.0),              # glowing ember cracks, gems, keystone
}

BEVEL = 0.03          # default chamfer on hard edges (art direction: 2-4 cm)
SMALL_BEVEL = 0.02    # slender members and small caps
LOD_RATIO = 0.36      # LOD1 must stay at or under 40% of its source
LOD_LIMIT = 0.40
COLLISION_CAP = 200
HALF_PI = math.pi / 2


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


def along(base, rotation, distance):
    """Point distance up the local Z axis of a part rotated by rotation and rooted at base.

    Multi-part props (spike sleeve + tip, sword blade + hilt) rotate about one shared pivot this way.
    """
    return tuple(Vector(base) + Euler(rotation).to_matrix() @ Vector((0.0, 0.0, distance)))


def lathe(kit, name, profile, location, mat, segments=10, jitter=None):
    """Faceted solid of revolution about Z from (radius, z) points, capped at both ends.

    jitter, when given, is a random.Random that nudges each ring vertex (lumpy heaps).
    """
    bm = bmesh.new()
    loops = []
    for radius, z in profile:
        loop = []
        for index in range(segments):
            angle = 2 * math.pi * index / segments
            r, dz = radius, 0.0
            if jitter is not None and z > 0.0:  # the base loop stays flat on the ground
                r += jitter.uniform(-0.025, 0.025)
                dz = jitter.uniform(-0.012, 0.012)
            loop.append(bm.verts.new((r * math.cos(angle), r * math.sin(angle), z + dz)))
        loops.append(loop)
    for lower, upper in zip(loops, loops[1:]):
        for index in range(segments):
            following = (index + 1) % segments
            bm.faces.new((lower[index], lower[following], upper[following], upper[index]))
    bm.faces.new(loops[0][::-1])
    bm.faces.new(loops[-1])
    return flat(kit._add(name, bm, mat, location, (0, 0, 0)))


def slab(kit, name, outline, z_bottom, thickness, mat, bevel=BEVEL):
    """Flat slab from an (x, y) floor outline, thickness up from z_bottom, with chamfered edges.

    extrude() lays its profile in local XZ and extrudes along local Y; turning +90 degrees about X
    maps local (x, y, z) onto Blender (x, -z, y), so profile (x, -y) is the outline and the
    extrusion runs up Blender Z.
    """
    profile = [(x, -y) for x, y in outline]
    obj = kit.extrude(name, profile, thickness, (0, 0, z_bottom + thickness / 2), mat, bevel=bevel,
                      rotation=(HALF_PI, 0, 0))
    # An outline edge shorter than two chamfers (the 4 cm crack ends) bevels down to zero length;
    # dissolve those collapsed edges so the export carries no zero-area triangles.
    bm = bmesh.new()
    bm.from_mesh(obj.data)
    bmesh.ops.dissolve_degenerate(bm, dist=1e-5, edges=bm.edges)
    bm.to_mesh(obj.data)
    bm.free()
    return obj


def spire(kit, name, radius, height, location, mat, segments=4, tilt=(0.0, 0.0), yaw=0.0, tip=0.006):
    """Jagged faceted spire (narrow frustum) rooted at location, optionally leaning about its root."""
    rotation = (tilt[0], tilt[1], yaw)
    return flat(kit.cylinder(name, radius, height, along(location, rotation, height / 2), mat, segments=segments,
                             radius_top=tip, rotation=rotation))


def inlay(kit, name, size, location, mat="arcane", yaw=0.0):
    """Flush glowing inlay strip; thinner than the 2 cm chamfer, so its edges stay square."""
    return kit.box(name, size, location, mat, rotation=(0, 0, yaw))


def spike_trap(kit):
    """2 x 2 m spike trap: iron rune-cut frame, cracked obsidian slabs over an ember bed, bone-tipped spikes."""
    rng = random.Random(5201)
    kit.box("Ember bed", (1.76, 1.76, 0.06), (0, 0, 0.04), "ember")
    for side, (x, y, size) in {"front": (0, 0.92, (2.0, 0.16, 0.14)), "back": (0, -0.92, (2.0, 0.16, 0.14)),
                               "right": (0.92, 0, (0.16, 1.68, 0.14)),
                               "left": (-0.92, 0, (0.16, 1.68, 0.14))}.items():
        kit.box(f"Frame {side}", size, (x, y, 0.07), "obsidian_iron", bevel=BEVEL)
        along_x = size[0] > size[1]
        for index, offset in enumerate((-0.42, 0.42)):
            position = (offset, y, 0.1445) if along_x else (x, offset, 0.1445)
            inlay(kit, f"Frame rune {side} {index + 1}", (0.3, 0.05, 0.01), position,
                  yaw=0.0 if along_x else HALF_PI)

    # Four floor slabs split by a cross-shaped gap; the front-right and back-left quadrants are cracked
    # into two pieces along a jagged line, so the ember bed glows through.
    for qx, qy in ((1, 1), (-1, 1), (-1, -1), (1, -1)):
        x0, x1 = sorted((qx * 0.03, qx * 0.82))
        y0, y1 = sorted((qy * 0.03, qy * 0.82))
        z = 0.05 + rng.uniform(0.0, 0.008)
        label = f"{'front' if qy > 0 else 'back'} {'right' if qx > 0 else 'left'}"
        if qx == qy:
            # The crack runs from the slab's top edge to its right edge; piece b sits one gap across it.
            crack = [(x0 + 0.04, y1), (x0 + 0.34, y0 + 0.48), (x0 + 0.44, y0 + 0.36), (x1, y0 + 0.04)]
            gap = 0.035
            piece_a = [(x0, y0), (x1, y0), crack[3], crack[2], crack[1], crack[0], (x0, y1)]
            piece_b = [(crack[0][0] + gap, y1), (crack[1][0] + gap, crack[1][1] + gap),
                       (crack[2][0] + gap, crack[2][1] + gap), (x1, crack[3][1] + gap), (x1, y1)]
            slab(kit, f"Slab {label} a", piece_a, z, 0.08, "obsidian_slab")
            slab(kit, f"Slab {label} b", piece_b, z - 0.006, 0.08, "obsidian_slab")
        else:
            slab(kit, f"Slab {label}", [(x0, y0), (x1, y0), (x1, y1), (x0, y1)], z, 0.08, "obsidian_slab")

    # Spikes rise through the gaps: an iron sleeve and a bone tip, each with a small seeded lean.
    spots = [(0, 0)] + [(0, s) for s in (-0.62, -0.22, 0.22, 0.62)] + [(s, 0) for s in (-0.62, -0.22, 0.22, 0.62)]
    spots += [(0.5, 0.52), (-0.5, -0.52), (0.55, -0.45), (-0.45, 0.55)]
    for index, (x, y) in enumerate(spots):
        tilt = (rng.uniform(-0.12, 0.12), rng.uniform(-0.12, 0.12))
        height = rng.uniform(0.24, 0.34) + (0.08 if index == 0 else 0.0)
        root = (x, y, 0.02)
        flat(kit.cylinder(f"Spike sleeve {index + 1:02d}", 0.055, 0.16, along(root, (*tilt, 0), 0.08), "obsidian_iron",
                          segments=6, radius_top=0.045, rotation=(*tilt, 0)))
        spire(kit, f"Spike tip {index + 1:02d}", 0.045, height, along(root, (*tilt, 0), 0.15), "bone", segments=6,
              tilt=tilt)

    for index, (sx, sy) in enumerate(((1, 1), (-1, 1), (-1, -1), (1, -1))):
        spire(kit, f"Corner spire {index + 1}", 0.075, 0.22, (sx * 0.92, sy * 0.92, 0.14), "obsidian_iron",
              yaw=math.pi / 4, tilt=(-sy * 0.12, sx * 0.12))
    for x in (-0.76, 0.76):
        for y in (-0.76, 0.76):
            flat(kit.cylinder(f"Frame fastening {x}.{y}", 0.045, 0.025, (x, y, 0.145),
                              "bone_gilt", segments=6))
    kit.export_asset("spike_trap", triangle_budget=1400, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def destructible_urn(kit):
    """0.9 m bone funerary urn: obsidian foot, rune-cut band with arcane glyphs, iron handles, ember mouth."""
    body = [(0.15, 0.06), (0.25, 0.17), (0.3, 0.33), (0.3, 0.46), (0.24, 0.61), (0.14, 0.71), (0.12, 0.79),
            (0.17, 0.85), (0.17, 0.9), (0.12, 0.9), (0.12, 0.84)]
    chamfer(lathe(kit, "Urn body", body, (0, 0, 0), "bone", segments=10), width=SMALL_BEVEL)
    chamfer(kit.cylinder("Urn foot", 0.17, 0.06, (0, 0, 0.03), "obsidian", segments=10), width=SMALL_BEVEL)
    flat(kit.cylinder("Ember embers", 0.115, 0.02, (0, 0, 0.845), "ember", segments=10))
    flat(kit.ring("Rune band", 0.318, 0.27, 0.09, (0, 0, 0.4), "obsidian", segments=10))
    # Glyphs sit on facet centres of the 10-sided band (every other facet), so they rest on the apothem.
    radius = 0.318 * math.cos(math.pi / 10) + 0.004
    for index in range(5):
        angle = HALF_PI + 2 * math.pi * index / 5  # the first glyph faces the front (+Y)
        inlay(kit, f"Glyph {index + 1}", (0.07, 0.01, 0.05),
              (radius * math.cos(angle), radius * math.sin(angle), 0.4), yaw=angle + HALF_PI)
    for side, sx in (("left", -1), ("right", 1)):
        flat(kit.ring(f"Handle {side}", 0.085, 0.055, 0.03, (sx * 0.235, 0, 0.64), "obsidian_iron", segments=8,
                      rotation=(HALF_PI, 0, 0)))
    flat(kit.torus("Urn lip bead", 0.15, 0.014, (0, 0, 0.88), "bone_gilt",
                   major_segments=10, minor_segments=4))
    for index in range(5):
        angle = HALF_PI + index * math.tau / 5
        kit.box(f"Rune incision {index}", (0.012, 0.014, 0.08),
                (radius * math.cos(angle), radius * math.sin(angle), 0.4), "ember",
                rotation=(0, 0, angle + HALF_PI))
    kit.export_asset("destructible_urn", triangle_budget=900, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


MOUND = [(0.5, 0.0), (0.44, 0.08), (0.33, 0.17), (0.2, 0.25), (0.07, 0.3)]


def mound_height(x, y):
    """Height of the (unjittered) coin heap at floor point (x, y), so loose loot rests on its surface."""
    radius = math.hypot(x, y)
    if radius >= MOUND[0][0]:
        return 0.0
    for (r0, z0), (r1, z1) in zip(MOUND, MOUND[1:]):
        if r1 <= radius <= r0:
            return z0 + (z1 - z0) * (r0 - radius) / (r0 - r1)
    return MOUND[-1][1]


def loot_pile(kit):
    """1.2 m heap of gilt coins with ember gems, arcane crystals, a goblet and a sword driven into it."""
    rng = random.Random(5203)
    lathe(kit, "Coin heap", MOUND, (0, 0, 0), "bone_gilt", segments=9, jitter=rng)
    # Loose coins spill out to the 1.2 m footprint; 4 mm clearance keeps tilted rims above the floor.
    for index in range(12):
        angle = 2 * math.pi * index / 12 + rng.uniform(-0.2, 0.2)
        radius = 0.555 if index % 3 == 0 else rng.uniform(0.47, 0.53)
        x, y = radius * math.cos(angle), radius * math.sin(angle)
        flat(kit.cylinder(f"Coin {index + 1:02d}", 0.045, 0.012, (x, y, mound_height(x, y) + 0.024), "bone_gilt",
                          segments=7, rotation=(rng.uniform(-0.3, 0.3), rng.uniform(-0.3, 0.3), 0)))
    for index, (x, y, count) in enumerate(((0.36, 0.28, 4), (-0.3, 0.36, 3), (0.1, -0.42, 5))):
        height = 0.016 * count
        chamfer(kit.cylinder(f"Coin stack {index + 1}", 0.05, height, (x, y, mound_height(x, y) - 0.01 + height / 2),
                             "bone_gilt", segments=7), width=0.004)
    # Ember gems and arcane crystals catch the eye against the dark crypt floor.
    for index, (x, y) in enumerate(((0.2, 0.18), (-0.18, 0.22), (0.3, -0.1), (-0.34, -0.18), (0.02, 0.36))):
        flat(kit.cylinder(f"Ember gem {index + 1}", 0.05, 0.07, (x, y, mound_height(x, y) + 0.01), "ember", segments=5,
                          radius_top=0.02,
                          rotation=(rng.uniform(-0.5, 0.5), rng.uniform(-0.5, 0.5), rng.uniform(0, 1))))
    for index, (x, y, height) in enumerate(((-0.22, -0.02, 0.36), (-0.3, 0.06, 0.26), (-0.14, -0.12, 0.22),
                                            (0.24, -0.26, 0.2))):
        spire(kit, f"Arcane crystal {index + 1}", 0.05, height, (x, y, mound_height(x, y) - 0.03), "arcane",
              segments=5, tilt=(rng.uniform(-0.35, 0.35), rng.uniform(-0.35, 0.35)))

    # Gilt goblet toppled on the floor at the heap's front.
    goblet_tilt = (0.0, 1.25, 0.4)
    flat(kit.cylinder("Goblet cup", 0.07, 0.12, (0.3, 0.42, 0.087), "bone_gilt", segments=8, radius_top=0.05,
                      rotation=goblet_tilt))
    flat(kit.cylinder("Goblet stem", 0.018, 0.1, (0.19, 0.46, 0.05), "bone_gilt", segments=6, rotation=goblet_tilt))

    # Blackened sword driven into the heap: jagged blade, gilt crossguard, obsidian grip, ember pommel.
    # Every part is placed along the blade axis, which leans about the buried tip.
    lean = (0.14, -0.1, 0.35)
    tip = (0.04, 0.02, 0.02)
    blade = [(-0.04, 0.6), (0.04, 0.6), (0.035, 0.26), (0.045, 0.2), (0.03, 0.14), (0.0, 0.0), (-0.03, 0.14),
             (-0.045, 0.2), (-0.035, 0.26)]
    kit.extrude("Sword blade", blade, 0.022, tip, "obsidian_iron", bevel=0.006, rotation=lean)
    kit.box("Sword crossguard", (0.24, 0.05, 0.045), along(tip, lean, 0.62), "bone_gilt", bevel=SMALL_BEVEL,
            rotation=lean)
    flat(kit.cylinder("Sword grip", 0.02, 0.16, along(tip, lean, 0.72), "obsidian", segments=6, rotation=lean))
    flat(kit.cylinder("Sword pommel", 0.035, 0.05, along(tip, lean, 0.82), "ember", segments=6, rotation=lean))
    flat(kit.torus("Lost crown", 0.14, 0.025, (-0.05, 0.23, 0.29), "bone_gilt",
                   major_segments=10, minor_segments=4))
    for index in range(5):
        angle = index * math.tau / 5
        spire(kit, f"Crown tooth {index}", 0.027, 0.12,
              (-0.05 + 0.14 * math.cos(angle), 0.23 + 0.14 * math.sin(angle), 0.29),
              "bone_gilt", segments=4)
    kit.export_asset("loot_pile", triangle_budget=1600, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def portal_gate(kit):
    """4.0 m portal gate: jagged obsidian pillars with rune-cut bands, an arcane-inlaid arch and membrane."""
    rng = random.Random(5204)
    springing, inner_radius, outer_radius = 2.0, 1.15, 1.7

    kit.box("Dais", (3.8, 1.6, 0.16), (0, 0, 0.08), "obsidian_slab", bevel=BEVEL)
    kit.box("Front step", (2.4, 0.42, 0.08), (0, 1.0, 0.04), "obsidian_slab", bevel=BEVEL)
    for index, (x, y, length, yaw) in enumerate(((-0.55, 0.45, 0.7, 0.35), (0.35, 0.55, 0.55, -0.5),
                                                 (0.95, -0.4, 0.45, 0.9))):
        inlay(kit, f"Dais crack {index + 1}", (length, 0.05, 0.01), (x, y, 0.1645), mat="ember", yaw=yaw)

    for side, sx in (("left", -1), ("right", 1)):
        z = 0.16
        for index, (width, depth, height) in enumerate(((0.8, 0.9, 0.7), (0.74, 0.84, 0.65), (0.68, 0.8, 0.49))):
            kit.box(f"Pillar {side} {index + 1}", (width, depth, height - 0.01),
                    (sx * 1.575 + rng.uniform(-0.015, 0.015), 0, z + height / 2), "obsidian", bevel=BEVEL,
                    rotation=(0, 0, rng.uniform(-0.05, 0.05)))
            z += height
        for level, band_z in (("low", 0.86), ("capital", 1.95)):
            kit.box(f"Rune band {side} {level}", (0.86, 0.96, 0.14), (sx * 1.575, 0, band_z), "obsidian_iron",
                    bevel=BEVEL)
            inlay(kit, f"Band rune {side} {level}", (0.46, 0.01, 0.05), (sx * 1.575, 0.4845, band_z))
        # Jagged spires crown each pillar's outer shoulder.
        spire(kit, f"Spire {side} tall", 0.16, 1.2, (sx * 1.78, 0.1, 2.0), "obsidian", yaw=0.3,
              tilt=(0.05, sx * 0.14))
        spire(kit, f"Spire {side} short", 0.12, 0.75, (sx * 1.7, -0.22, 2.0), "obsidian", yaw=-0.2,
              tilt=(-0.1, sx * 0.22))
        spire(kit, f"Floor shard {side}", 0.1, 0.5, (sx * 1.62, 0.62, 0.16), "obsidian", yaw=0.5,
              tilt=(0.12, sx * 0.18))

    chamfer(kit.arch("Arch", inner_radius, outer_radius, 0.7, (0, 0, springing), "obsidian", segments=10),
            width=BEVEL)
    kit.arch("Arch rune inlay", 1.34, 1.44, 0.72, (0, 0, springing), "arcane", segments=10)
    keystone = [(-0.2, 1.1), (0.2, 1.1), (0.27, 1.7), (0.0, 1.8), (-0.27, 1.7)]
    kit.extrude("Keystone", keystone, 0.8, (0, 0, springing), "ember", bevel=SMALL_BEVEL)
    spire(kit, "Crown spire", 0.13, 0.28, (0, 0, 3.72), "obsidian", yaw=math.pi / 4)  # tip at exactly 4.0 m

    # The glowing membrane fills the opening, from the dais to the arch intrados.
    membrane = [(-inner_radius, 0.16 - springing), (inner_radius, 0.16 - springing)]
    membrane += [(inner_radius * math.cos(math.pi * i / 10), inner_radius * math.sin(math.pi * i / 10))
                 for i in range(11)]
    kit.extrude("Portal membrane", membrane, 0.04, (0, 0, springing), "arcane")
    # Repeated ribs, buttress caps and carved glyphs give the portal architectural depth.
    for side in (-1, 1):
        kit.box(f"Buttress shoe {side}", (0.78, 1.1, 0.22), (side * 1.575, 0, 0.27),
                "obsidian_iron", bevel=BEVEL)
        kit.box(f"Bone capital {side}", (0.8, 0.91, 0.12), (side * 1.575, 0, 1.8),
                "bone", bevel=SMALL_BEVEL)
        for index in range(3):
            kit.extrude(f"Pier diamond {side}.{index}", [(0, -0.11), (0.07, 0), (0, 0.11), (-0.07, 0)],
                        0.022, (side * 1.575, 0.49, 1.11 + 0.2 * index), "arcane")
    for index in range(9):
        angle = math.pi * (index + 0.5) / 9
        kit.box(f"Vault rib {index}", (0.055, 0.8, 0.38),
                (1.51 * math.cos(angle), 0, 2 + 1.51 * math.sin(angle)), "bone",
                bevel=0.012, rotation=(0, HALF_PI - angle, 0))
    flat(kit.torus("Keystone halo", 0.2, 0.022, (0, 0.43, 3.55), "bone_gilt",
                   major_segments=12, minor_segments=4, rotation=(HALF_PI, 0, 0)))
    kit.export_asset("portal_gate", triangle_budget=2600, lod_ratio=LOD_RATIO, collision="hull",
                     collision_cap=COLLISION_CAP)


def crypt_pillar(kit):
    """Buttressed gothic pier with carved ribs, rune collar and four crockets."""
    rng = random.Random(5210)
    kit.box("Pier plinth", (1.05, 1.05, 0.16), (0, 0, 0.08), "obsidian_slab", bevel=BEVEL)
    flat(kit.lathe("Octagonal pier", [(0.47, 0.16), (0.47, 0.3), (0.32, 0.39),
                   (0.3, 2.18), (0.42, 2.29), (0.48, 2.35), (0.48, 2.5)],
                   (0, 0, 0), "obsidian", segments=8))
    for index in range(4):
        angle = index * HALF_PI
        x, y = 0.34 * math.cos(angle), 0.34 * math.sin(angle)
        flat(kit.cylinder(f"Clustered shaft {index}", 0.085, 1.92, (x, y, 1.28), "bone", segments=8))
        kit.box(f"Buttress {index}", (0.19, 0.27, 0.7), (x * 1.12, y * 1.12, 0.58),
                "obsidian", bevel=BEVEL, rotation=(0, 0, angle))
        spire(kit, f"Capital crocket {index}", 0.12, 0.4 + rng.uniform(0, 0.1),
              (x, y, 2.49), "obsidian", segments=4, tilt=(y * 0.2, x * 0.2))
    flat(kit.ring("Pier rune collar", 0.37, 0.3, 0.11, (0, 0, 1.68), "arcane", segments=8))
    kit.export_asset("crypt_pillar", triangle_budget=2100, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def rune_shrine(kit):
    """Recessed shrine framed by a gothic canopy and a floating faceted soulstone."""
    kit.box("Shrine step", (1.65, 1.0, 0.15), (0, 0, 0.075), "obsidian_slab", bevel=BEVEL)
    kit.box("Shrine altar", (1.24, 0.7, 0.68), (0, 0, 0.49), "obsidian", bevel=BEVEL)
    kit.box("Shrine lip", (1.48, 0.88, 0.14), (0, 0, 0.9), "bone", bevel=BEVEL)
    for side in (-1, 1):
        flat(kit.lathe(f"Canopy column {side}", [(0.16, 0.15), (0.16, 0.27), (0.09, 0.35),
                       (0.09, 1.63), (0.17, 1.75)], (side * 0.64, -0.22, 0), "bone", segments=8))
        spire(kit, f"Shrine pinnacle {side}", 0.14, 0.52, (side * 0.64, -0.22, 1.7), "obsidian")
    kit.arch("Shrine canopy", 0.55, 0.75, 0.25, (0, -0.22, 1.62), "obsidian", segments=10)
    kit.arch("Shrine canopy inlay", 0.57, 0.61, 0.27, (0, -0.22, 1.62), "arcane", segments=10)
    flat(ordered_sphere(kit, "Soulstone", 0.27, (0, 0, 1.4), "arcane", segments=8, ring_count=4,
                    scale=(0.65, 0.65, 1.4)))
    flat(kit.torus("Soulstone halo", 0.36, 0.025, (0, -0.02, 1.42), "bone_gilt",
                   major_segments=12, minor_segments=4, rotation=(HALF_PI, 0, 0)))
    for index in range(3):
        kit.extrude(f"Shrine glyph {index}", [(0, -0.08), (0.06, 0), (0, 0.08), (-0.06, 0)],
                    0.012, ((index - 1) * 0.27, 0.36, 0.55), "arcane")
    kit.export_asset("rune_shrine", triangle_budget=2200, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def boss_dais(kit):
    """Tiered ritual dais with sigil rings, a raised altar and sentinel crystals."""
    rng = random.Random(5212)
    for index, (radius, z, height) in enumerate(((2.15, 0.09, 0.18), (1.91, 0.25, 0.14), (1.65, 0.38, 0.12))):
        flat(kit.cylinder(f"Dais tier {index}", radius, height, (0, 0, z), "obsidian_slab", segments=16))
    flat(kit.torus("Ritual circle", 1.32, 0.027, (0, 0, 0.45), "arcane",
                   major_segments=24, minor_segments=4))
    kit.box("Altar pedestal", (1.1, 0.67, 0.65), (0, -0.37, 0.765), "obsidian", bevel=BEVEL)
    kit.box("Altar table", (1.45, 0.96, 0.17), (0, -0.37, 1.175), "bone", bevel=BEVEL)
    for index in range(8):
        angle = math.tau * index / 8
        kit.box(f"Ritual spoke {index}", (0.22, 0.035, 0.012),
                (1.32 * math.cos(angle), 1.32 * math.sin(angle), 0.48), "ember", rotation=(0, 0, angle))
        spire(kit, f"Dais crystal {index}", 0.12, rng.uniform(0.43, 0.7),
              (1.75 * math.cos(angle), 1.75 * math.sin(angle), 0.31), "arcane", segments=5)
    flat(ordered_sphere(kit, "Offering skull", 0.15, (0, -0.37, 1.4), "bone", segments=8, ring_count=5,
                    scale=(0.9, 0.8, 1)))
    kit.export_asset("boss_dais", triangle_budget=2200, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def reliquary_chest(kit):
    """Iron reliquary with vaulted lid, bone ribs and a suspended arcane lock."""
    kit.box("Reliquary body", (1.12, 0.68, 0.4), (0, 0, 0.23), "obsidian", bevel=BEVEL)
    profile = [(0.34 * math.cos(math.pi * i / 10), 0.25 * math.sin(math.pi * i / 10)) for i in range(11)]
    kit.extrude("Reliquary lid", profile, 1.12, (0, 0, 0.43), "obsidian_iron", bevel=0.014,
                rotation=(0, 0, HALF_PI))
    for side in (-1, 1):
        kit.arch(f"Reliquary rib {side}", 0.31, 0.35, 0.065, (side * 0.4, 0, 0.43), "bone",
                 segments=10, leg_height=0.38, rotation=(0, 0, HALF_PI))
        for y in (-0.26, 0.26):
            kit.box(f"Reliquary foot {side}.{y}", (0.17, 0.15, 0.08), (side * 0.45, y, 0.04),
                    "bone_gilt", bevel=0.015)
    flat(kit.torus("Arcane lock ring", 0.1, 0.018, (0, 0.36, 0.38), "bone_gilt",
                   major_segments=10, minor_segments=4, rotation=(HALF_PI, 0, 0)))
    kit.extrude("Lock jewel", [(0, -0.11), (0.07, 0), (0, 0.11), (-0.07, 0)],
                0.035, (0, 0.39, 0.38), "arcane")
    kit.export_asset("reliquary_chest", triangle_budget=1600, lod_ratio=LOD_RATIO,
                     collision="box", collision_cap=COLLISION_CAP)


def crypt_brazier(kit):
    """Clawed censer with a turned pedestal and violet fire licking past bone prongs."""
    flat(kit.lathe("Censer pedestal", [(0.32, 0), (0.32, 0.1), (0.2, 0.18), (0.11, 0.28),
                   (0.11, 0.69), (0.26, 0.78), (0.35, 0.92), (0.31, 0.96)],
                   (0, 0, 0), "obsidian_iron", segments=12))
    flat(kit.torus("Censer bone rim", 0.32, 0.025, (0, 0, 0.95), "bone",
                   major_segments=12, minor_segments=4))
    rng = random.Random(5214)
    for index in range(6):
        angle = math.tau * index / 6
        x, y = 0.29 * math.cos(angle), 0.29 * math.sin(angle)
        spire(kit, f"Censer claw {index}", 0.05, 0.28, (x, y, 0.91), "bone", segments=5,
              tilt=(-0.2 * math.sin(angle), 0.2 * math.cos(angle)))
        spire(kit, f"Violet fire {index}", 0.095, rng.uniform(0.32, 0.52),
              (x * 0.6, y * 0.6, 0.88), "arcane", segments=5)
    flat(ordered_sphere(kit, "Ember heart", 0.19, (0, 0, 1.02), "ember", segments=8, ring_count=4,
                    scale=(1, 1, 1.4)))
    kit.export_asset("crypt_brazier", triangle_budget=1400, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def armored_proxy(kit, name, enemy=False):
    """Build editable rigid silhouette parts on Blender's main thread, owned by the kit."""
    scale = 1.18 if enemy else 1.0
    armor = "obsidian" if enemy else "bone"
    trim = "ember" if enemy else "arcane"
    for side in (-1, 1):
        kit.box(f"Boot {side}", (0.2 * scale, 0.35 * scale, 0.16 * scale),
                (side * 0.17 * scale, 0.07, 0.08 * scale), "obsidian_iron", bevel=0.025)
        flat(kit.cylinder(f"Greave {side}", 0.1 * scale, 0.48 * scale,
                          (side * 0.17 * scale, 0, 0.4 * scale), armor, segments=8, radius_top=0.13 * scale))
        flat(ordered_sphere(kit, f"Knee {side}", 0.125 * scale, (side * 0.17 * scale, 0.06, 0.64 * scale),
                        armor, segments=8, ring_count=4, scale=(1, 0.8, 1)))
        flat(kit.cylinder(f"Thigh {side}", 0.13 * scale, 0.37 * scale,
                          (side * 0.17 * scale, 0, 0.84 * scale), "obsidian_iron", segments=8))
        flat(ordered_sphere(kit, f"Pauldron {side}", 0.21 * scale, (side * 0.39 * scale, 0, 1.42 * scale),
                        armor, segments=8, ring_count=4, scale=(1.2, 1, 0.8)))
        flat(kit.cylinder(f"Arm {side}", 0.09 * scale, 0.47 * scale,
                          (side * 0.46 * scale, 0, 1.11 * scale), "obsidian_iron", segments=8,
                          rotation=(0, side * 0.16, 0)))
        kit.box(f"Gauntlet {side}", (0.14 * scale, 0.17 * scale, 0.2 * scale),
                (side * 0.5 * scale, 0.02, 0.87 * scale), armor, bevel=0.02)
    flat(kit.lathe("Breastplate", [(0.21 * scale, 0.96 * scale), (0.29 * scale, 1.12 * scale),
                   (0.32 * scale, 1.39 * scale), (0.2 * scale, 1.5 * scale)], (0, 0, 0), armor,
                   segments=8))
    kit.box("Waist girdle", (0.49 * scale, 0.39 * scale, 0.09 * scale), (0, 0, 1.01 * scale),
            "bone_gilt", bevel=0.02)
    flat(ordered_sphere(kit, "Helm", 0.18 * scale, (0, 0, 1.69 * scale), armor, segments=10, ring_count=5,
                    scale=(0.87, 0.86, 1.13)))
    kit.box("Visor glow", (0.23 * scale, 0.025, 0.035 * scale), (0, 0.151 * scale, 1.7 * scale), trim)
    if enemy:
        for side in (-1, 1):
            spire(kit, f"Helm horn {side}", 0.075, 0.4, (side * 0.13, 0, 2.06), "bone",
                  segments=5, tilt=(0, side * 0.5))
            spire(kit, f"Shoulder thorn {side}", 0.08, 0.3, (side * 0.48, 0, 1.76), "ember",
                  segments=4, tilt=(0, side * 0.7))
    else:
        kit.extrude("Knight shield", [(-0.24, 0.12), (-0.21, -0.26), (0, -0.42), (0.21, -0.26),
                    (0.24, 0.12)], 0.07, (-0.56, 0.2, 1.09), "obsidian_iron", bevel=0.015)
        kit.box("Shield sigil", (0.05, 0.02, 0.34), (-0.56, 0.245, 0.98), "arcane")
        kit.extrude("Knight sword", [(-0.04, 0), (0.04, 0), (0.04, 0.6), (0, 0.74), (-0.04, 0.6)],
                    0.018, (0.56, 0.02, 0.82), "bone_gilt")
    kit.export_asset(name, triangle_budget=2400, lod_ratio=LOD_RATIO,
                     collision="hull", collision_cap=COLLISION_CAP)


def hero_proxy(kit):
    armored_proxy(kit, "hero_proxy")


def enemy_proxy(kit):
    armored_proxy(kit, "enemy_proxy", enemy=True)


def ossuary_archway(kit):
    """Paired circular arcs form the lancet, with recessed skull shrines on each jamb."""
    def rib(side, inner, outer, y, depth, material):
        # Each half of the pointed vault springs from a centre on the opposite side.
        def arc(radius):
            sweep = math.acos(1.14 / radius)
            return [(side * (radius * math.cos(sweep * i / 12) - 1.14),
                     radius * math.sin(sweep * i / 12)) for i in range(13)]

        kit.extrude("Lancet rib", arc(outer) + arc(inner)[::-1], depth, (0, y, 2.78), material)

    for side in (-1, 1):
        x = side * 2.43
        rib(side, 2.88, 3.52, 0, 1.14, "obsidian_slab")
        for y in (-0.57, 0.57):
            rib(side, 2.84, 2.99, y, 0.18, "bone")
            rib(side, 3.26, 3.36, y, 0.16, "arcane")
            rib(side, 3.43, 3.61, y, 0.24, "obsidian")
        kit.box("Kneeler", (1.78, 1.84, 0.33), (x, 0, 0.165), "obsidian_slab", BEVEL)
        kit.box("Mortuary pier", (1.32, 1.22, 3.18), (x, 0, 1.91), "obsidian", BEVEL)
        for z in (0.52, 2.76, 3.53):
            kit.box("Abacus", (1.54, 1.47, 0.18), (x, 0, z), "obsidian_slab", BEVEL)
        for offset in (-0.56, 0.56):
            flat(kit.cylinder("Clustered shaft", 0.149, 2.17, (x + offset, 0.64, 1.65), "bone", 6))
            spire(kit, "Lesser pinnacle", 0.26, 1.08, (x + offset, 0.45, 3.59), "obsidian")
        spire(kit, "High pinnacle", 0.68, 2.4, (x, -0.1, 3.58), "obsidian", segments=6)
        spire(kit, "Pinnacle vein", 0.16, 1.63, (x, 0.45, 3.58), "arcane", tilt=(0.21, 0))
        kit.arch("Bone niche", 0.35, 0.44, 0.21, (x, 0.63, 2.13), "obsidian_slab", 8, leg_height=0.89)
        flat(ordered_sphere(kit, "Skull", 0.30, (x, 0.72, 2.03), "bone", segments=10,
                            ring_count=6, scale=(1, 0.73, 1.15)))
        for dx in (-0.115, 0.115):
            flat(kit.cylinder("Eye socket", 0.081, 0.067, (x + dx, 0.918, 2.04), "obsidian", 6,
                              rotation=(HALF_PI, 0, 0)))
        for dx in (-0.118, 0, 0.118):
            kit.box("Tooth", (0.094, 0.13, 0.18), (x + dx, 0.84, 1.78), "bone", 0.014)
        kit.box("Sconce corbel", (0.24, 0.65, 0.17), (x, 0.87, 1.12), "obsidian_slab", SMALL_BEVEL)
        flat(kit.cylinder("Soul cup", 0.15, 0.19, (x, 1.12, 1.25), "bone", 8, radius_top=0.345))
        for dx in (-0.15, 0, 0.15):
            spire(kit, "Soul wisp", 0.115, 0.56 - abs(dx), (x + dx, 1.12, 1.33),
                  "arcane", segments=5, tilt=(-0.14, dx * 1.6))
    kit.extrude("Vault seal", [(0, -0.78), (0.43, 0), (0, 0.79), (-0.43, 0)], 1.48,
                (0, 0, 5.81), "bone", SMALL_BEVEL)
    kit.extrude("Seal inset", [(0, -0.51), (0.26, 0), (0, 0.52), (-0.26, 0)], 0.09,
                (0, 0.75, 5.81), "ember")
    spire(kit, "Crown thorn", 0.22, 0.96, (0, 0, 6.25), "obsidian", segments=5)
    kit.export_asset("arpg_ossuary_archway", triangle_budget=4200, lod_ratio=LOD_RATIO, collision_cap=COLLISION_CAP)


def runic_ritual_dais(kit):
    """Four basalt needles direct energy into a floating, double-terminated crystal."""
    for radius, z, h in ((2.7, 0, 0.18), (2.44, 0.18, 0.21), (1.84, 0.39, 0.16), (0.94, 0.55, 0.14)):
        chamfer(kit.cylinder("Basalt drum", radius, h, (0, 0, z + h / 2), "obsidian_slab", 24))
    for r, z, mat in ((2.55, 0.18, "ember"), (1.76, 0.55, "arcane"), (1.05, 0.55, "arcane"),
                      (0.83, 0.69, "bone_gilt")):
        flat(kit.ring("Inscription register", r, r - 0.057, 0.022, (0, 0, z), mat, 24))
    for i in range(16):
        angle = i * math.pi / 8
        c, s = math.cos(angle), math.sin(angle)
        # Each sigil has a stem and a fork. Cardinal sigils carry an extra crossbar.
        inlay(kit, "Rune stem", (0.37, 0.047, 0.016), (1.36 * c, 1.36 * s, 0.556), yaw=angle)
        for side in (-1, 1):
            inlay(kit, "Rune fork", (0.2, 0.05, 0.016),
                  (1.47 * c - side * 0.072 * s, 1.47 * s + side * 0.072 * c, 0.558),
                  mat="bone_gilt", yaw=angle + side * 0.83)
        if i % 4 == 0:
            inlay(kit, "Cardinal bar", (0.05, 0.28, 0.017), (1.25 * c, 1.25 * s, 0.56), "ember", angle)
    for i in range(4):
        angle = (i + 0.5) * HALF_PI
        x, y = 2.1 * math.cos(angle), 2.1 * math.sin(angle)
        kit.box("Obelisk shoe", (0.7, 0.7, 0.32), (x, y, 0.55), "obsidian", BEVEL)
        flat(kit.cylinder("Obelisk", 0.43, 1.97, (x, y, 1.685), "obsidian", 4,
                          radius_top=0.236, rotation=(0, 0, math.pi / 4)))
        for z, w in ((0.8, 0.64), (2.51, 0.41)):
            kit.box("Binding", (w, w, 0.095), (x, y, z), "bone_gilt", SMALL_BEVEL)
        for side in (-1, 1):
            kit.box("Obelisk groove", (0.071, 0.036, 1.48), (x, y + side * 0.24, 1.65),
                    "arcane", rotation=(side * 0.069, 0, 0))
        spire(kit, "Crystal tip", 0.26, 0.69, (x, y, 2.66), "ember", yaw=math.pi / 4)
    lathe(kit, "Focus socket", [(0.64, 0), (0.46, 0.18), (0.56, 0.23), (0.31, 0.49)],
          (0, 0, 0.69), "obsidian", 8)
    lathe(kit, "Suspended amethyst", [(0.014, 0), (0.55, 0.86), (0.46, 1.43), (0.018, 2.02)],
          (0, 0, 1.49), "arcane", 6)
    for side in (-1, 1):
        flat(kit.ring("Orbit", 0.88, 0.826, 0.051, (0, 0, 2.41), "bone_gilt", 20,
                      rotation=(0.35, side * 0.57, 0)))
    kit.export_asset("arpg_runic_ritual_dais", triangle_budget=4200, lod_ratio=LOD_RATIO, collision_cap=COLLISION_CAP)


def chained_reliquary_throne(kit):
    """Pale ribs fan behind the throne. Hanging links alternate between intersecting planes."""
    for width, depth, z in ((4.8, 3.8, 0), (4.36, 3.38, 0.2), (3.95, 2.95, 0.4)):
        kit.box("Basalt stair", (width, depth, 0.2), (0, 0, z + 0.1), "obsidian_slab", BEVEL)
    kit.box("Throne base", (1.87, 1.44, 0.71), (0, -0.48, 0.955), "obsidian", BEVEL)
    kit.box("Votive cushion", (1.62, 1.19, 0.17), (0, -0.37, 1.37), "ember", BEVEL)
    kit.extrude("High back", [(-1.02, 0), (1.02, 0), (1.02, 2.38), (0, 3.82), (-1.02, 2.38)],
                0.41, (0, -1.04, 1.18), "obsidian", BEVEL)
    for i in range(-3, 4):
        x = i * 0.29
        h = 4.05 - abs(i) * 0.48
        spire(kit, "Fan rib", 0.16, h, (x, -0.78, 1.55), "bone", tilt=(0, i * 0.082))
    kit.extrude("Reliquary gem", [(0, -0.62), (0.32, 0), (0, 0.62), (-0.32, 0)], 0.26,
                (0, -0.64, 3.1), "arcane", SMALL_BEVEL)
    for side in (-1, 1):
        x = 0.91 * side
        kit.box("Armrest", (0.33, 1.46, 0.54), (x, -0.39, 1.54), "obsidian", BEVEL)
        kit.box("Ivory rest", (0.32, 1.43, 0.13), (x, -0.39, 1.87), "bone", SMALL_BEVEL)
        spire(kit, "Wing", 0.33, 2.84, (x, -0.98, 1.74), "obsidian", tilt=(0, side * 0.23))
        kit.box("Chain post", (0.43, 0.43, 1.62), (1.73 * side, 0.19, 1.41), "obsidian", BEVEL)
        spire(kit, "Anchor spike", 0.29, 0.63, (side * 1.73, 0.19, 2.2), "ember", yaw=math.pi / 4)
        for end in (0.91, 1.73):
            flat(kit.ring("Iron eye", 0.176, 0.094, 0.086, (side * end, 0.39, 1.69),
                          "obsidian_iron", 10, rotation=(HALF_PI, 0, 0)))
        for i in range(1, 8):
            t = i / 8
            centre = (side * (0.91 + t * 0.82), 0.43, 1.69 - 1.46 * t * (1 - t))
            pitch = math.atan2(side * 1.46 * (1 - 2 * t), 0.82)
            flat(kit.torus("Fetter", 0.101, 0.025, centre, "bone", major_segments=8, minor_segments=4,
                           rotation=(HALF_PI if i % 2 == 0 else 0, pitch, 0)))
    lathe(kit, "Chalice pedestal", [(0.42, 0), (0.42, 0.12), (0.24, 0.23), (0.19, 0.61),
                                   (0.36, 0.72), (0.36, 0.82)], (0, 1, 0.6), "obsidian", 8)
    lathe(kit, "Blood chalice", [(0.2, 0), (0.09, 0.08), (0.062, 0.24), (0.27, 0.39), (0.31, 0.55)],
          (0, 1, 1.42), "bone", 10)
    flat(kit.cylinder("Blood offering", 0.252, 0.027, (0, 1, 1.98), "ember", 10))
    kit.export_asset("arpg_chained_reliquary_throne", triangle_budget=3400, lod_ratio=LOD_RATIO,
                     collision_cap=COLLISION_CAP)


def eclipse_belfry(kit):
    """Open bell chamber and eclipse crown. The convex proxy fills the chamber."""
    for width, depth, z in ((5.6, 4.8, 0), (5.12, 4.32, 0.22), (4.64, 3.84, 0.44)):
        kit.box("Belfry foundation", (width, depth, 0.22), (0, 0, z + 0.11), "obsidian_slab", BEVEL)
    kit.box("Belfry tower drum", (2.9, 2.55, 3.68), (0, -0.25, 2.5), "obsidian_slab", BEVEL)
    for z in (1.05, 3.8, 4.25):
        kit.box("Belfry string course", (3.16, 2.8, 0.14), (0, -0.25, z), "bone", SMALL_BEVEL)
    # Pale stepped ribs flare into the foundation and frame the dark central drum.
    rib = [(-0.43, 0), (0.43, 0), (0.31, 1.2), (0.18, 1.65), (0.18, 4.0),
           (-0.18, 4.0), (-0.18, 1.65), (-0.31, 1.2)]
    for x in (-1.68, 1.68):
        for y in (-1.19, 0.69):
            kit.extrude("Belfry ivory buttress", rib, 0.52, (x, y, 0.66), "bone", SMALL_BEVEL)
            kit.box("Buttress iron shoe", (0.92, 0.62, 0.19), (x, y, 0.76), "obsidian_iron", SMALL_BEVEL)
            spire(kit, "Buttress thorn", 0.25, 0.65, (x, y, 4.57), "obsidian_iron", yaw=math.pi / 4)
    kit.extrude("Belfry sealed entry", [(-0.62, 0), (0.62, 0), (0.62, 1.48), (0, 2.12), (-0.62, 1.48)],
                0.24, (0, 1.075, 0.66), "obsidian_iron", SMALL_BEVEL)
    for side in (-1, 1):
        kit.box("Entry violet stile", (0.065, 0.05, 1.4), (side * 0.49, 1.2, 1.45), "arcane")
        kit.box("Entry rune slash", (0.28, 0.05, 0.07), (side * 0.28, 1.2, 1.62), "ember",
                rotation=(0, side * 0.65, 0))
        kit.extrude("Pointed ivory hood", [(side*x, z) for x, z in
                                          ((0, 2.11), (0.65, 1.48), (0.65, 0), (0.84, 0),
                                           (0.84, 1.57), (0, 2.42))],
                    0.22, (0, 1.12, 0.66), "bone", bevel=SMALL_BEVEL)
    flat(kit.ring("Oculus", 0.34, 0.23, 0.19, (0, 1.1, 3.36), "arcane", 12, rotation=(HALF_PI, 0, 0)))
    kit.box("Oculus ember", (0.2, 0.12, 0.2), (0, 1.07, 3.36), "ember", rotation=(0, math.pi / 4, 0))
    kit.box("Bell chamber sill", (3.64, 3.38, 0.4), (0, -0.25, 4.47), "obsidian_iron", BEVEL)
    for x in (-1.32, 1.32):
        for y in (-1.42, 0.92):
            kit.box("Bell chamber pier", (0.31, 0.31, 2.12), (x, y, 5.7), "bone", SMALL_BEVEL)
            kit.box("Pier violet binding", (0.35, 0.35, 0.1), (x, y, 5.21), "arcane")
    for y in (-1.42, 0.92):
        kit.arch("Bell chamber archivolt", 1.16, 1.34, 0.3, (0, y, 5.44), "bone", 10, leg_height=0.76)
    kit.box("Bell suspension beam", (2.75, 0.22, 0.2), (0, -0.25, 6.54), "obsidian_iron", SMALL_BEVEL)
    flat(kit.ring("Bell hanging eye", 0.19, 0.115, 0.11, (0, -0.25, 6.35), "obsidian_iron", 10,
                  rotation=(HALF_PI, 0, 0)))
    # Revolve a closed wall profile to leave the bell mouth open.
    profile = [(0.74, 0), (0.79, 0.1), (0.62, 0.25), (0.42, 0.73), (0.29, 0.94),
               (0.14, 1.03), (0.12, 0.91), (0.23, 0.83), (0.35, 0.63), (0.54, 0.18), (0.66, 0.1)]
    bm = bmesh.new()
    rings = [[bm.verts.new((radius * math.cos(i * math.tau / 16),
                           radius * math.sin(i * math.tau / 16), z)) for i in range(16)]
             for radius, z in profile]
    for lower, upper in zip(rings, rings[1:] + rings[:1]):
        for i in range(16):
            following = (i + 1) % 16
            bm.faces.new((lower[i], lower[following], upper[following], upper[i]))
    flat(kit._add("Hollow funerary bell", bm, "bone", (0, -0.25, 5.2), (0, 0, 0)))
    flat(kit.ring("Bell arcane lip", 0.796, 0.66, 0.08, (0, -0.25, 5.27), "arcane", 16))
    flat(kit.cylinder("Bell cap", 0.19, 0.16, (0, -0.25, 6.16), "obsidian_iron", 8))
    flat(kit.cylinder("Bell clapper stem", 0.055, 1.08, (0, -0.25, 5.61), "obsidian_iron", 8))
    flat(ordered_sphere(kit, "Bell ember clapper", 0.16, (0, -0.25, 5.12), "ember", segments=8,
                        ring_count=4))
    kit.box("Belfry crown cornice", (3.7, 3.45, 0.22), (0, -0.25, 6.86), "bone", BEVEL)
    for x in (-1.67, 1.67):
        for y in (-1.77, 1.27):
            spire(kit, "Corner pinnacle", 0.29, 1.22, (x, y, 6.95), "obsidian_iron", yaw=math.pi / 4)
            kit.box("Pinnacle collar", (0.43, 0.43, 0.14), (x, y, 7.07), "arcane", SMALL_BEVEL)
    flat(kit.cylinder("Belfry pyramidal hood", 2.43, 1.0, (0, -0.25, 7.42), "obsidian_iron", 4,
                      radius_top=0.13, rotation=(0, 0, math.pi / 4)))
    flat(kit.ring("Eclipse violet aureole", 0.9, 0.72, 0.15, (0, -0.25, 8.25), "arcane", 24,
                  rotation=(HALF_PI, 0, 0)))
    flat(kit.cylinder("Eclipsing dark moon", 0.61, 0.18, (0, -0.25, 8.25), "obsidian_iron", 24,
                      rotation=(HALF_PI, 0, 0)))
    for i in range(8):
        angle = i * math.pi / 4
        kit.box("Eclipse radial seal", (0.14, 0.21, 0.22),
                (0.79 * math.sin(angle), -0.25, 8.25 + 0.79 * math.cos(angle)), "bone",
                rotation=(0, angle, 0))
    kit.export_asset("arpg_eclipse_belfry", triangle_budget=4000, lod_ratio=LOD_RATIO,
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
        "arpg_eclipse_belfry": (-10.6, -7.7, 0, -10),
        "arpg_ossuary_archway": (0, -7, 0, 0), "arpg_chained_reliquary_throne": (6.1, -4, 0, 21),
        "arpg_runic_ritual_dais": (-7.7, 0.86, 0, -18),
        "portal_gate": (-5.42, -4.38, 0, -24), "crypt_pillar": (3.03, -2.3, 0, 16),
        "rune_shrine": (6.42, 0.7, 0, 28), "boss_dais": (-0.76, -2.15, 0, -16),
        "spike_trap": (0, 1.1, 0, 0), "crypt_brazier": (2.08, 0.02, 0, 18),
        "enemy_proxy": (-1.24, -1.12, 0.44, -23), "hero_proxy": (1.95, 2.8, 0, 42),
        "destructible_urn": (3.56, 1.58, 0, 0), "reliquary_chest": (-3.3, 3.0, 0, -18),
        "loot_pile": (-2.34, 2.61, 0, -6),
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
    ground_mat.diffuse_color = (0.17, 0.19, 0.26, 1.0)
    ground_mesh.materials.append(ground_mat)
    bpy.context.scene.collection.objects.link(ground)

    camera_data = bpy.data.cameras.new("Preview camera")
    camera_data.lens = 36
    camera = bpy.data.objects.new("Preview camera", camera_data)
    bpy.context.scene.collection.objects.link(camera)
    camera.location = (0, 22.5, 11)
    camera.rotation_euler = (Vector((-1.5, -3.5, 3.0)) - camera.location).to_track_quat("-Z", "Y").to_euler()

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
    scene.view_settings.exposure = 1.55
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


class CryptKit(spark_kit.Kit):
    def _decimate(self, obj, ratio):
        super()._decimate(obj, ratio)
        # Collapse can extrapolate the lancet ribs and coin rims beyond the UV tile.
        # Repack only the affected LODs from their final faces.
        if obj.name in ("arpg_ossuary_archway_lod1", "loot_pile_lod1"):
            self._unwrap(obj)


def main():
    args = spark_kit.parse_args()
    kit = CryptKit(args.repo, "SparkGameARPG", __file__, PALETTE, short="ARPG")
    kit.blend_path = kit.art_dir / "arpg_kit.blend"
    for build in (spike_trap, destructible_urn, loot_pile, portal_gate, crypt_pillar,
                  rune_shrine, boss_dais, reliquary_chest, crypt_brazier, hero_proxy, enemy_proxy,
                  ossuary_archway, runic_ritual_dais, chained_reliquary_throne, eclipse_belfry):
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
