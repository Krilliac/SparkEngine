# SparkGameARPG obsidian crypt and ritual court

Obsidian, bone, arcane violet and embers define the crypt. The portal has carved pier glyphs, bone vault ribs and a haloed keystone. Trap fastenings, urn incision bands and a discarded crown enrich the existing props. New pieces add a clustered gothic pier, a soulstone shrine, a tiered boss dais, a vaulted reliquary, a clawed censer, an armored knight and a horned sentinel.

All pieces are original procedural geometry authored with Blender 5.2.1 LTS under Spark Open License 1.0. The author script uses the coordinator-provided shared `spark_kit.py` without changing it. Dedicated `random.Random` instances keep each authored variation reproducible. Existing asset names and overall scales are preserved.

| Asset | Size in metres, W x H x D | Source / budget | LOD1 | Collision |
|---|---|---|---|---|
| `spike_trap` | 2.000 x 0.526 x 2.000 | 1276 / 1400 | 438 | hull, 104 |
| `destructible_urn` | 0.640 x 0.900 x 0.616 | 816 / 900 | 284 | hull, 180 |
| `loot_pile` | 1.195 x 0.858 x 1.190 | 1134 / 1600 | 373 | hull, 134 |
| `portal_gate` | 4.010 x 4.000 x 2.010 | 1812 / 2600 | 646 | hull, 182 |
| `crypt_pillar` | 1.050 x 2.985 x 1.050 | 552 / 2100 | 198 | hull, 76 |
| `rune_shrine` | 1.650 x 2.370 x 1.000 | 656 / 2200 | 236 | hull, 108 |
| `boss_dais` | 4.300 x 1.550 x 4.300 | 748 / 2200 | 254 | hull, 102 |
| `reliquary_chest` | 1.120 x 0.780 x 0.757 | 640 / 1600 | 230 | box, 12 |
| `crypt_brazier` | 0.702 x 1.380 x 0.700 | 524 / 1400 | 188 | hull, 104 |
| `hero_proxy` | 1.441 x 1.893 x 0.640 | 816 / 2400 | 290 | hull, 128 |
| `enemy_proxy` | 1.515 x 2.414 x 0.755 | 788 / 2400 | 282 | hull, 98 |
| `arpg_ossuary_archway` | 6.640 x 7.210 x 2.385 | 3056 / 4200 | 1100 | hull, 116 |
| `arpg_runic_ritual_dais` | 5.400 x 3.510 x 5.400 | 3288 / 4200 | 1170 | hull, 184 |
| `arpg_chained_reliquary_throne` | 4.800 x 5.600 x 3.800 | 2156 / 3400 | 772 | hull, 66 |
| `arpg_eclipse_belfry` | 5.600 x 9.150 x 4.800 | 3084 / 4000 | 1086 | hull, 92 |

The ritual circle suspends a double-ended amethyst inside two inclined rings. Paired skull niches frame the pointed ossuary vault. Beyond the sanctuary, a chained throne rises above a chalice on the upper stair. `ARPGLandmarks::Layout` groups these three pieces separately from the eleven encounter props.

`ARPGLandmarks::Showcase` adds the eclipse belfry beside the throne. The three-quarter view separates the open bell chamber and violet crown from the ossuary arch. The convex proxy fills the bell chamber. Both the ossuary and loot pile LODs get a fresh UV unwrap after decimation to keep the narrow ribs and coin rims inside the unit tile.

Exports are in `Assets/Models/ARPG/Kit/`. Each prop has source, `_lod1` and `_collision` OBJ/MTL pairs with UVs and normals. Exports use metres, +Y up, front +Z and a ground-contact centre pivot. `arpg_kit.blend` retains every prop as an editable collection. `provenance.json` binds the author script, shared library, blend source, exports and license by SHA-256. `preview.png` shows every collection in a fixed Workbench diorama and is outside the provenance hash contract.

Every LOD1 is below 40% of its source and every collision mesh is at most 200 triangles. Palette colours remain those in the author script. Coloured flame and rune geometry needs scene lighting for illumination. Convex collision closes arch and portal openings, so traversal requires dedicated collision in the scene. Character proxies are rigid showcase meshes.

Regenerate from the repository root with all three Blender user directories inside a writable session scratch directory. The script disables desktop file thumbnails before saving its blend source.

```powershell
$env:BLENDER_USER_CONFIG = Join-Path $scratch "config"
$env:BLENDER_USER_SCRIPTS = Join-Path $scratch "scripts"
$env:BLENDER_USER_DATAFILES = Join-Path $scratch "datafiles"
$env:PYTHONDONTWRITEBYTECODE = "1"
& $blender -b --factory-startup --python-exit-code 1 --python tools/blender/author_arpg_kit.py -- --repo .
python tools/blender/validate_kit.py Art/Blender/SparkGameARPG/provenance.json
```

Validation completed with Blender 5.2.1 LTS and Python 3.12.10. Both headless authoring and the manifest validator returned zero. A separate trimesh and NumPy check loaded every source, LOD1 and collision OBJ, found finite vertices and zero faces with area below 1e-12 square metres, and checked ground bounds within 4 cm. LOD decimation can shift a floor vertex upward slightly. The authoring script orders UV sphere edges and faces before decimation. Two consecutive Blender 5.2.1 LTS exports produced matching manifests.

The crypt pillar has a 1.05 m square footprint and a 2.985 m crown. The boss dais has a 4.30 m diameter and a top tier at y = 0.44 m. Its raised altar and skull occupy the rear central region. The knight is 1.893 m high and the sentinel is 2.414 m high. Both face +Z. Loose coin rims have 4 mm of additional clearance so the coin heap reaches the floor at exactly y = 0.
