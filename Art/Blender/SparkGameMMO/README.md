# SparkGameMMO TownSquare kit

Nine props for the MMO hub, authored by `tools/blender/author_mmo_kit.py` on the shared
`tools/blender/spark_kit.py` library (see `Art/Blender/README.md`, "Per-module kits"). Art direction:
a warm fantasy market town matching the existing MMO props. Carved oak, brass fittings and teal guild
cloth; timber frames with pegged joints, brass corner caps and gently curved roofs. Every MTL diffuse is
one of four palette colours (oak `#6B3A1E`, brass `#9E6A2A`, guild teal `#1F5C55`, cream plaster
`#D1B98A`); shades differ only by roughness and metalness. No texture maps.

| Asset | Size (m, W x H x D) | Triangles (budget) | LOD1 | Collision |
|-------|---------------------|--------------------|------|-----------|
| `quest_board` | 2.0 x 2.2 x 0.66 | 1392 (1400) | 488 | hull, 100 |
| `vendor_stall` | 3.0 x 2.6 x 2.018 | 2572 (2600) | 901 | box, 12 |
| `portal_ring` | 3.2 x 3.63 x 1.8 (3.2 m ring) | 2400 (2400) | 862 | hull, 144 |
| `guild_waystone` | 1.5 x 2.422 x 1.5 | 1056 (2400) | 380 | hull, 108 |
| `plaza_lamp` | 0.56 x 3.17 x 0.56 | 376 (1400) | 134 | hull, 70 |
| `mmo_grand_aether_portal` | 12.100 x 10.050 x 4.260 | 3680 (6500) | 1292 | hull, 112 |
| `mmo_guild_herald_pavilion` | 8.200 x 6.360 x 6.500 | 2808 (6500) | 1008 | box, 12 |
| `mmo_skyship_mooring_pylon` | 7.360 x 11.500 x 7.700 | 2160 (6500) | 740 | hull, 116 |
| `mmo_tidewatch_lighthouse` | 5.913 x 11.800 x 5.913 | 2820 (3600) | 972 | hull, 156 |

The board carries a star seal and rolled guild charts. The stall adds carved canopy braces, hanging
sign links, turned pantry jars and a seeded harvest arrangement. The portal has radial divisions,
bead molding and concentric orbit arcs. The celestial waystone and tall plaza lamp give the hub a
distinct landmark and repeatable vertical accents. LOD1 remains below 40 percent of each source,
and every collision proxy stays within the 200-triangle cap.

Exports live in `Assets/Models/MMO/Kit/` (`<asset>`, `<asset>_lod1`,
`<asset>_collision`, OBJ + MTL): metres, pivot at the ground-contact centre, +Y up, each prop's front
facing +Z. `mmo_kit.blend` keeps every prop as an editable collection, and `provenance.json` hash-binds
the script, library, source, exports and license. `preview.png` is a Workbench render of the kit; it is
not hash-bound.

`MMOEngineSystems::PlaceTownSquareKit` (`GameModules/SparkGameMMO/Source/Core/MMOEngineSystems.cpp`)
places three landmarks around the fountain of `Assets/Scenes/MMO/town_square.scene`: the quest board and vendor
stall north of it between the two market stalls, facing the default spawn, and the ShadowCrypt portal
south of it, facing the square. The live hub in `MMOWorldSetup::BuildShowcaseHub` places the guild waystones along the main avenue and the lamps beside the entrance and market stalls.

```sh
PYTHONHOME=/usr xvfb-run -a blender -b --factory-startup --python-exit-code 1 \
  --python tools/blender/author_mmo_kit.py -- --repo .
python3 tools/blender/validate_kit.py Art/Blender/SparkGameMMO/provenance.json
```

Reruns are byte-identical for the exports, `.blend` and `provenance.json`. Workbench output varies by a
few pixels between runs, so the script re-renders `preview.png` only when the scene digest or the
authoring script changed (or the PNG is missing); an unchanged rerun leaves it untouched too.
Blender 5.2.1 LTS generated all twenty-seven OBJ files. The independent kit validator passes
for triangle counts, UV and normal references, materials, bounds and provenance hashes.
This source validation does not establish live D3D11 appearance.
An independent trimesh/NumPy pass also found finite vertices and positive face areas in every source,
LOD1 and collision mesh. Source and collision minimum Y are exactly zero. Decimation moves the board
and portal LOD1 minimum Y to 0.008333 m, and the stall and waystone LOD1 minimum Y to 0.0125 m.

On Windows, point `BLENDER_USER_CONFIG`, `BLENDER_USER_SCRIPTS` and `BLENDER_USER_DATAFILES` to
subdirectories of an authorized writable scratch directory before invoking headless Blender. Route
`TMPDIR`, `TEMP` and `TMP` there as well.

Known limits:
- The portal's convex-hull collision closes the ring opening. Walking through it needs a trigger volume
  or a custom compound proxy.
- The vendor stall's box collision also covers the space under the awning.
- The props carry no `materialPath`: the Windows world renderer (`WorldBasicRenderer.cpp`) draws each OBJ
  material group with its MTL `Kd` colour. Roughness and metalness are only in the MTL `Ns`/`illum`
  values, which that renderer does not read.
- Nobody has reviewed the props in game yet.

The Wave 11 monumental set adds a ringed aether gateway with twelve rune keystones and paired
conduit spires, a vaulted guild pavilion with four banner standards and a command lectern, and a
buttressed mooring pylon with a brass boom, mooring ring and boarded gangway. The open gateway center
keeps the approach silhouette clear. All nine editable collections appear in the preview.

The Tidewatch lighthouse frames the gap between the guild hall and the aether gateway. Its
octagonal tower supports a brass gallery and a teal lantern. The first camera pose retains
the plaza sightline, then a slower orbit pulls back to reveal more of the skyline. The lantern
uses opaque glass-coloured geometry. The hull encloses both the tower and the gallery.

The gateway and mooring pylon use capped convex collision hulls. Their openings and cantilevered
spaces are filled by these proxies. The pavilion box also covers its interior. Traversal and ship
boarding need purpose-built gameplay collision and interaction volumes.
