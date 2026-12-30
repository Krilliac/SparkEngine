# SparkGameRTS · Skirmish

The Azure and Crimson keeps have roof beacons, armillary rings and tower pennons.
The barracks has a ribbed gable and portcullis. A refinery, gun tower, tracked ore hauler
and shield-bearing sentinel give the base and armies separate silhouettes.

`RTSDemoPresentation::SyncKitProps` maps the skirmish grid at 2.5 metres per cell.
The camera follows the selected squad and falls back to the midpoint of the starting base. Live structures, units, selection rings and resource nodes
retain their simulation IDs. Decks and support buildings around each headquarters are visual.
Units use procedural bodies. Non-turret support buildings share the refinery.
The SDK session removes scenery when the corresponding object disappears or the module unloads.
A factory, uplink citadel and shield projector mark the industrial perimeter around the starting squad.

The crystal extractor suspends an ore skip from a twin-drum hoist. It is scenery at grid cell
(30, 28). The tactical map counts mesh renderers still owned by the current scene session.

## Mesh inventory

| Asset | Width × height × depth (m) | Triangles / budget | LOD1 | Collision / cap |
|---|---|---|---|---|
| `command_center` | 10 × 10.6 × 10 | 2432 / 3000 | 858 | hull, 96 / 200 |
| `barracks` | 8 × 5.809 × 6 | 1312 / 2400 | 472 | hull, 80 / 200 |
| `rally_flag` | 1.394 × 3 × 0.7 | 240 / 400 | 86 | box, 12 / 200 |
| `command_center_crimson` | 10 × 10.6 × 10 | 2432 / 3000 | 858 | hull, 96 / 200 |
| `barracks_crimson` | 8 × 5.809 × 6 | 1312 / 2400 | 472 | hull, 80 / 200 |
| `rally_flag_crimson` | 1.394 × 3 × 0.7 | 240 / 400 | 86 | box, 12 / 200 |
| `resource_node` | 2.888 × 3 × 2.682 | 622 / 1600 | 222 | hull, 92 / 200 |
| `unit_marker` | 1 × 0.05 × 1 | 288 / 300 | 86 | box, 12 / 200 |
| `refinery` | 4 × 3 × 3.225 | 684 / 1800 | 246 | hull, 94 / 200 |
| `defense_turret` | 1.7 × 2.73 × 2.615 | 532 / 1300 | 190 | hull, 100 / 200 |
| `harvester` | 2.16 × 2.016 × 2.66 | 630 / 1500 | 226 | hull, 128 / 200 |
| `unit_sentinel` | 1.227 × 1.892 × 0.95 | 668 / 1400 | 240 | hull, 102 / 200 |
| `rts_orbital_uplink_citadel` | 8.4 × 9.53 × 8.4 | 1952 / 5700 | 690 | hull, 140 / 200 |
| `rts_heavy_war_factory` | 9.6 × 6.87 × 9 | 2316 / 6500 | 832 | hull, 124 / 200 |
| `rts_shield_dome_projector` | 7.5 × 4.66 × 7.5 | 1782 / 4300 | 640 | hull, 116 / 200 |
| `rts_crystal_extractor` | 5 × 5 × 4 | 2442 / 3500 | 878 | hull, 84 / 200 |

## Authoring and validation

Blender 5.2.1 LTS saves each prop as an editable collection in `rts_kit.blend`.
The `Assets/Models/RTS/Kit/` exports use metres, a ground pivot, Y up and +Z forward.
Each asset has a source OBJ, an `_lod1.obj` and a `_collision.obj`, each with its own MTL.
The proxies are for broad collision shapes and can fill openings such as arches.
`preview.png` is a Blender Workbench composition, separate from the engine camera.

The seven authors use `ActionKit` in `tools/blender/author_showcase_kit.py` for repeatable sphere
topology, triangulated LOD collapse and preview framing. The manifests record the author,
`spark_kit.py`, the additional author support file where applicable, the editable scene and exports.

Run from the repository root with `BLENDER_USER_CONFIG`, `BLENDER_USER_SCRIPTS` and
`BLENDER_USER_DATAFILES` set to writable scratch subdirectories.

```sh
blender -b --factory-startup --python-exit-code 1 --python tools/blender/author_rts_kit.py -- --repo .
python tools/blender/validate_kit.py Art/Blender/SparkGameRTS/provenance.json
```
