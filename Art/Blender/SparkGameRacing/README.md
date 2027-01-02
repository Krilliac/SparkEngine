# SparkGameRacing · Circuit racing

The open-wheel racer combines a wedge keel, curved wheel fairings, splitters, lipped wheels
and a rear wing. The grandstand uses stepped steel supports and alternating bench colours.
The start gantry carries five pairs of signals above the grid.

`RacingTrackSystem::PlaceTrackKit` aligns the gantry, stands, tyre walls and pit apron with the
finish segment. Three display cars sit off the driving line. `RacingCameraSystem` frames the chase from 13 metres behind
and 5.5 metres above the target. Track changes clear the old set. Checkpoint triggers and vehicle
physics remain separate from the exported collision proxies.
A second timing bridge spans the straight. The prototype sits on the raised service apron with its axles along local X.

A double-sided timing tower displays three fixed sector times beside the finish straight.
The track debug panel counts road and scenery meshes still owned by the active track.

## Mesh inventory

| Asset | Width × height × depth (m) | Triangles / budget | LOD1 | Collision / cap |
|---|---|---|---|---|
| `barrier_segment` | 4 × 0.9 × 0.6 | 608 / 700 | 218 | box, 12 / 200 |
| `traffic_cone` | 0.42 × 0.715 × 0.42 | 284 / 300 | 102 | hull, 68 / 200 |
| `checkpoint_arch` | 12 × 5.998 × 1.41 | 1328 / 1800 | 478 | hull, 180 / 200 |
| `start_gantry` | 14 × 7 × 1.2 | 2476 / 2600 | 890 | box, 12 / 200 |
| `tyre_stack` | 0.64 × 1.198 × 0.657 | 1024 / 1200 | 368 | hull, 116 / 200 |
| `race_car` | 2.159 × 1.204 × 4.105 | 2232 / 2600 | 802 | hull, 180 / 200 |
| `grandstand` | 12 × 4.69 × 5.08 | 1212 / 1400 | 436 | box, 12 / 200 |
| `racing_start_finish_timing_gantry` | 15.673 × 7.33 × 2.4 | 3828 / 9000 | 1318 | box, 12 / 200 |
| `racing_pit_lane_service_bay` | 8.4 × 4.656 × 6 | 1380 / 6500 | 496 | box, 12 / 200 |
| `racing_aero_prototype_car` | 2.32 × 1.4 × 5.025 | 3300 / 8500 | 1188 | hull, 176 / 200 |
| `racing_split_time_tower` | 3.5 × 7.5 × 2.5 | 2000 / 3000 | 720 | hull, 60 / 200 |

## Authoring and validation

Blender 5.2.1 LTS saves each prop as an editable collection in `racing_kit.blend`.
The `Assets/Models/Racing/Kit/` exports use metres, a ground pivot, Y up and +Z forward.
Each asset has a source OBJ, an `_lod1.obj` and a `_collision.obj`, each with its own MTL.
The proxies are for broad collision shapes and can fill openings such as arches.
`preview.png` is a Blender Workbench composition, separate from the engine camera.

The seven authors use `ActionKit` in `tools/blender/author_showcase_kit.py` for repeatable sphere
topology, triangulated LOD collapse and preview framing. The manifests record the author,
`spark_kit.py`, the additional author support file where applicable, the editable scene and exports.

Run from the repository root with `BLENDER_USER_CONFIG`, `BLENDER_USER_SCRIPTS` and
`BLENDER_USER_DATAFILES` set to writable scratch subdirectories.

```sh
blender -b --factory-startup --python-exit-code 1 --python tools/blender/author_racing_kit.py -- --repo .
python tools/blender/validate_kit.py Art/Blender/SparkGameRacing/provenance.json
```
