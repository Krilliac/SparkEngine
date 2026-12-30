# SparkGameMMOFPS · TERRAFRONT outpost

The forward command bunker has a sloped shell, projecting window, entry doors and roof hatch.
A six-wheel field rover carries the same olive armour and orange markers as the supply pod.
Twin-barrel emplacements protect an energy gate and a run of perimeter panels.

`TFOutpostShowcase` stages the logistics yard, a rover on the vehicle pad and a second beside the
depot. Its overview pans across the Sanctuary plateau. Additional meshes use the existing owner
nonce and lifetime probe. `TFSanctuaryDecor` still places the logistics kit east of the plaza.
These props add no vehicle simulation, collision bodies or spawn points.
The twin autocannons cover the approach. An illuminated landing apron and a high radar dish mark the logistics yard.

A ducted field turbine marks the eastern edge of the yard. On world or camera changes,
the outpost log compares live owned entities with tracked IDs, including any outpost camera.

## Mesh inventory

| Asset | Width × height × depth (m) | Triangles / budget | LOD1 | Collision / cap |
|---|---|---|---|---|
| `supply_drop_pod` | 1.4 × 2.44 × 1.4 | 1216 / 2200 | 408 | hull, 180 / 200 |
| `deployable_barricade` | 2.4 × 1.2 × 0.87 | 836 / 1200 | 280 | hull, 92 / 200 |
| `comms_relay` | 1.785 × 3.505 × 1.565 | 1196 / 1800 | 402 | hull, 108 / 200 |
| `vehicle_pad` | 6 × 0.2 × 6 | 388 / 900 | 118 | box, 12 / 200 |
| `outpost_bunker` | 6 × 4.533 × 4 | 1076 / 1800 | 364 | hull, 76 / 200 |
| `defense_turret` | 2 × 1.827 × 2.667 | 908 / 1600 | 308 | hull, 114 / 200 |
| `energy_barrier` | 3.55 × 1.92 × 0.75 | 344 / 1000 | 116 | box, 12 / 200 |
| `field_rover` | 2.411 × 2.001 × 4.341 | 1272 / 2200 | 432 | hull, 164 / 200 |
| `tf_phased_radar_array` | 4.8 × 5.818 × 4.8 | 3024 / 6500 | 1024 | hull, 180 / 200 |
| `tf_dropship_landing_beacon_pad` | 8.56 × 1.32 × 9.2 | 1776 / 4200 | 590 | hull, 126 / 200 |
| `tf_twin_aa_turret_emplacement` | 4.8 × 3.843 × 5.845 | 1644 / 4700 | 558 | hull, 142 / 200 |
| `tf_field_power_turbine` | 4.6 × 6 × 3 | 3524 / 4600 | 1264 | hull, 198 / 200 |

## Authoring and validation

Blender 5.2.1 LTS saves each prop as an editable collection in `mmofps_kit.blend`.
The `Assets/Models/MMOFPS/Kit/` exports use metres, a ground pivot, Y up and +Z forward.
Each asset has a source OBJ, an `_lod1.obj` and a `_collision.obj`, each with its own MTL.
The proxies are for broad collision shapes and can fill openings such as arches.
`preview.png` is a Blender Workbench composition, separate from the engine camera.

The seven authors use `ActionKit` in `tools/blender/author_showcase_kit.py` for repeatable sphere
topology, triangulated LOD collapse and preview framing. The manifests record the author,
`spark_kit.py`, the additional author support file where applicable, the editable scene and exports.

Run from the repository root with `BLENDER_USER_CONFIG`, `BLENDER_USER_SCRIPTS` and
`BLENDER_USER_DATAFILES` set to writable scratch subdirectories.

```sh
blender -b --factory-startup --python-exit-code 1 --python tools/blender/author_mmofps_kit.py -- --repo .
python tools/blender/validate_kit.py Art/Blender/SparkGameMMOFPS/provenance.json
```
