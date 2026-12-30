# SparkGamePlatformer · Sky islands

Rounded grass platforms and coiled launch pads lead past star coins, faceted gems,
beacons and gold-tipped spike tiles to a double arch with a star keystone.

`PlatformerLevelFlow` places the collider-backed meshes first, followed by a five-island
background ascent. The latter is scenery. The raised gems there do not add collectible targets.
Real checkpoints receive beacons. The arch and flag sit on the last platform.
`SyncLevelKit` updates moving and disappearing platform meshes in collider order.
Hazard and collectible systems still own spike tiles and the spinning coins.
The 60-degree camera looks down 15 degrees from behind the spawn. The rendered platform footprint
can stretch to fit its axis-aligned gameplay collider.
The gear bridge connects the bell tower to the first sky island. A spring launcher sits below the third island's gem.

A windmill with four level turf baskets stands behind the first island. It is background scenery.
The HUD counts live meshes in the level session, including platforms and scenery.

## Mesh inventory

| Asset | Width × height × depth (m) | Triangles / budget | LOD1 | Collision / cap |
|---|---|---|---|---|
| `floating_platform` | 3.14 × 1 × 3.14 | 744 / 900 | 266 | box, 12 / 200 |
| `coin` | 0.5 × 0.5 × 0.08 | 224 / 300 | 80 | hull, 112 / 200 |
| `spring_pad` | 1 × 0.58 × 1 | 768 / 800 | 276 | hull, 164 / 200 |
| `spike_hazard` | 1 × 0.64 × 1 | 472 / 500 | 160 | box, 12 / 200 |
| `goal_flag` | 1.787 × 3.5 × 0.9 | 416 / 600 | 148 | box, 12 / 200 |
| `gem` | 0.58 × 0.72 × 0.509 | 128 / 300 | 44 | hull, 66 / 200 |
| `checkpoint_beacon` | 1.1 × 2.098 × 1.1 | 264 / 600 | 94 | hull, 102 / 200 |
| `goal_arch` | 4.45 × 3.721 × 0.85 | 676 / 850 | 242 | box, 12 / 200 |
| `platformer_clockwork_gear_bridge` | 8.85 × 2.63 × 2.85 | 10256 / 11000 | 3692 | box, 12 / 200 |
| `platformer_crystal_bell_tower` | 3.1 × 7.76 × 3.1 | 2064 / 7000 | 740 | hull, 94 / 200 |
| `platformer_spring_launcher_pad` | 2.42 × 1.532 × 2.42 | 2032 / 5000 | 730 | hull, 174 / 200 |
| `platformer_windmill_lift` | 5.052 × 5.156 × 2.538 | 2768 / 4700 | 996 | hull, 180 / 200 |

## Authoring and validation

Blender 5.2.1 LTS saves each prop as an editable collection in `platformer_kit.blend`.
The `Assets/Models/Platformer/Kit/` exports use metres, a ground pivot, Y up and +Z forward.
Each asset has a source OBJ, an `_lod1.obj` and a `_collision.obj`, each with its own MTL.
The proxies are for broad collision shapes and can fill openings such as arches.
`preview.png` is a Blender Workbench composition, separate from the engine camera.

The seven authors use `ActionKit` in `tools/blender/author_showcase_kit.py` for repeatable sphere
topology, triangulated LOD collapse and preview framing. The manifests record the author,
`spark_kit.py`, the additional author support file where applicable, the editable scene and exports.

Run from the repository root with `BLENDER_USER_CONFIG`, `BLENDER_USER_SCRIPTS` and
`BLENDER_USER_DATAFILES` set to writable scratch subdirectories.

```sh
blender -b --factory-startup --python-exit-code 1 --python tools/blender/author_platformer_kit.py -- --repo .
python tools/blender/validate_kit.py Art/Blender/SparkGamePlatformer/provenance.json
```
