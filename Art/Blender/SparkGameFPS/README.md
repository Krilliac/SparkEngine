# SparkGameFPS · Training arena

The training kit pairs high-contrast hazard bands with raised end shields, a reinforced supply case
and a dish console with a feed, antennae and vented cabinet. An emitter ring marks the spawn pad.
The dummy has different head, chest and shoulder outlines.

`Game::CreateCombatArena` puts cover between the near supply lane and staggered targets, with
a raised communications landmark beyond the centre. The legacy D3D11 model path uses procedural
JSON materials for the dominant surfaces. The preview shows the authored MTL colours.
The fallback uses a 65-degree field of view. Authored cameras keep their settings, and packaged
startup continues to skip the procedural arena.
The bunker and armory gantry face the north spawn from opposite sides of the firing lane.

The rotary target stand sits west of the centre lane. Its three double-sided gongs are scenery.
The arena console reports how many training models the renderer accepted on each build.

## Mesh inventory

| Asset | Width × height × depth (m) | Triangles / budget | LOD1 | Collision / cap |
|---|---|---|---|---|
| `cover_barrier` | 2 × 1.184 × 0.5 | 672 / 800 | 240 | hull, 124 / 200 |
| `ammo_crate` | 0.6 × 0.385 × 0.4 | 552 / 700 | 198 | box, 12 / 200 |
| `spawn_pad` | 2 × 0.191 × 2 | 848 / 1100 | 288 | hull, 180 / 200 |
| `target_dummy` | 0.725 × 1.8 × 0.68 | 836 / 1600 | 300 | hull, 120 / 200 |
| `weapon_rack` | 1.6 × 1.2 × 0.49 | 1104 / 1400 | 396 | box, 12 / 200 |
| `radar_terminal` | 1.4 × 2.108 × 0.9 | 1048 / 1400 | 356 | hull, 114 / 200 |
| `fps_tactical_command_bunker` | 7.2 × 5.59 × 5.7 | 5364 / 6500 | 1822 | hull, 138 / 200 |
| `fps_armory_supply_gantry` | 7.2 × 5.13 × 3.63 | 2480 / 5200 | 842 | hull, 86 / 200 |
| `fps_range_target_carousel` | 3.8 × 3.2 × 3.8 | 4288 / 4400 | 1542 | hull, 180 / 200 |

## Authoring and validation

Blender 5.2.1 LTS saves each prop as an editable collection in `fps_kit.blend`.
The `Assets/Models/FPS/Kit/` exports use metres, a ground pivot, Y up and +Z forward.
Each asset has a source OBJ, an `_lod1.obj` and a `_collision.obj`, each with its own MTL.
The proxies are for broad collision shapes and can fill openings such as arches.
`preview.png` is a Blender Workbench composition, separate from the engine camera.

The seven authors use `ActionKit` in `tools/blender/author_showcase_kit.py` for repeatable sphere
topology, triangulated LOD collapse and preview framing. The manifests record the author,
`spark_kit.py`, the additional author support file where applicable, the editable scene and exports.

Run from the repository root with `BLENDER_USER_CONFIG`, `BLENDER_USER_SCRIPTS` and
`BLENDER_USER_DATAFILES` set to writable scratch subdirectories.

```sh
blender -b --factory-startup --python-exit-code 1 --python tools/blender/author_fps_kit.py -- --repo .
python tools/blender/validate_kit.py Art/Blender/SparkGameFPS/provenance.json
```
