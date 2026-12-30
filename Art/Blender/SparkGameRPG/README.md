# SparkGameRPG storybook village and torch-lit dungeon

Rounded timber, individually layered thatch, hand-hewn slate, black iron and warm brass connect the village skyline to its crypt. The well has pegged braces and a handled bucket. The signpost carries a readable notice silhouette. Plank seams, band rivets, basket fittings and stave seams enrich the smaller props. New pieces add a shuttered cottage with a crooked chimney, a voussoir arch, a turned brazier and a candle-lit oath altar.

All pieces are original procedural geometry authored with Blender 5.2.1 LTS under Spark Open License 1.0. The author script uses the coordinator-provided shared `spark_kit.py` without changing it. Dedicated `random.Random` instances keep each authored variation reproducible. Existing asset names and overall scales are preserved.

| Asset | Size in metres, W x H x D | Source / budget | LOD1 | Collision |
|---|---|---|---|---|
| `village_well` | 2.040 x 2.402 x 2.060 | 2012 / 2200 | 712 | hull, 140 |
| `quest_signpost` | 1.231 x 2.076 x 0.707 | 692 / 700 | 246 | hull, 110 |
| `treasure_chest` | 0.888 x 0.600 x 0.612 | 1132 / 1500 | 406 | box, 12 |
| `wall_sconce` | 0.148 x 0.600 x 0.292 | 490 / 500 | 174 | hull, 90 |
| `barrel` | 0.744 x 0.895 x 0.744 | 772 / 800 | 261 | hull, 152 |
| `dungeon_arch` | 3.100 x 3.500 x 0.943 | 1368 / 2400 | 490 | hull, 164 |
| `hearth_brazier` | 0.700 x 1.160 x 0.700 | 768 / 1400 | 264 | hull, 124 |
| `oath_altar` | 1.900 x 1.300 x 1.200 | 624 / 2000 | 218 | hull, 76 |
| `village_cottage` | 3.480 x 3.635 x 3.560 | 2448 / 3200 | 774 | hull, 120 |
| `rpg_citadel_gatehouse` | 9.920 x 8.580 x 3.850 | 3984 / 5200 | 1419 | hull, 116 |
| `rpg_sunspire_gazebo` | 5.460 x 5.910 x 5.460 | 3084 / 4000 | 1080 | hull, 128 |
| `rpg_blacksmith_forge_hearth` | 5.071 x 3.785 x 2.655 | 2288 / 3400 | 818 | hull, 144 |
| `rpg_harvest_windmill` | 6.524 x 9.472 x 5.450 | 3660 / 4000 | 1290 | hull, 164 |

The smithy faces the village road with a horn anvil, hot billet, bellows and a rack of blades. Beyond it, an octagonal arcade carries the sunspire dome. The raised portcullis and gallery frame the road between the citadel towers. `RPGLandmarks::Layout` places these pieces in the live showcase. The gatehouse and gazebo hulls cover the spaces between their supports, so they cannot serve as walkable interiors.

`RPGLandmarks::Showcase` adds the harvest windmill west of the gatehouse. Four flared sails with dyed tips stand clear of the timber gallery. The camera looks across the hearth toward the opening between the mill and the towers. The rotor is static and the convex proxy includes the sails.

Exports are in `Assets/Models/RPG/Kit/`. Each prop has source, `_lod1` and `_collision` OBJ/MTL pairs with UVs and normals. Exports use metres, +Y up, front +Z and a ground-contact centre pivot. `rpg_kit.blend` retains every prop as an editable collection. `provenance.json` binds the author script, shared library, blend source, exports and license by SHA-256. `preview.png` shows every collection in a fixed Workbench diorama and is outside the provenance hash contract.

Every LOD1 is below 40% of its source and every collision mesh is at most 200 triangles. Palette colours remain those in the author script. Coloured flame and rune geometry needs scene lighting for illumination. The arch hull closes the opening, so traversal requires separate scene collision.

Regenerate from the repository root with all three Blender user directories inside a writable session scratch directory. The script disables desktop file thumbnails before saving its blend source.

```powershell
$env:BLENDER_USER_CONFIG = Join-Path $scratch "config"
$env:BLENDER_USER_SCRIPTS = Join-Path $scratch "scripts"
$env:BLENDER_USER_DATAFILES = Join-Path $scratch "datafiles"
$env:PYTHONDONTWRITEBYTECODE = "1"
& $blender -b --factory-startup --python-exit-code 1 --python tools/blender/author_rpg_kit.py -- --repo .
python tools/blender/validate_kit.py Art/Blender/SparkGameRPG/provenance.json
```

Validation completed with Blender 5.2.1 LTS and Python 3.12.10. Both headless authoring and the manifest validator returned zero. A separate trimesh and NumPy check loaded every source, LOD1 and collision OBJ, found finite vertices and zero faces with area below 1e-12 square metres, and checked ground bounds within 4 cm. LOD decimation can shift a floor vertex upward slightly. The authoring script orders UV sphere edges and faces before decimation. Two consecutive Blender 5.2.1 LTS exports produced matching manifests.

The cottage is 3.48 m wide and 3.635 m high with its entrance facing +Z. Dungeon arch pier centres are x = -1.18 m and x = +1.18 m, with a 1.80 m opening and a springing height of 2.10 m. The wall sconce pivot is at the bottom of its mounting plate and its bracket projects along +Z.
