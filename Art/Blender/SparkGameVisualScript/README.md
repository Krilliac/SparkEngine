# SparkGameVisualScript · Blueprint lab

The logic pylon carries two input traces and a green output lens. A faceted pulse crystal
floats above each induction socket. The door repeats the split traces and the pressure plate
has a raised sensor rim. Green marks an active signal, grey an idle surface and cyan an input.

`DemoWorld::PlaceKitProps` lays out two signal branches from the spawn switch toward the rear door.
The gallery of logic gates, relays and circuit traces uses the same cleanup path as the other
script-less props. The null-context fixture keeps its original five controls. An engine in headless
mode skips stage creation. The eleven script bindings and their gameplay stay separate from the
scenery. The author script still canonicalizes vertex and normal indices after export.
A gold trace leads to the state core. The execution arch spans the exit door between the output pylons.

The right branch feeds an eight-way rotary router. Its pointer joins two green sockets.
The HUD counts live stage meshes and excludes the camera and scripted entities.

## Mesh inventory

| Asset | Width × height × depth (m) | Triangles / budget | LOD1 | Collision / cap |
|---|---|---|---|---|
| `lever` | 0.62 × 1.2 × 0.548 | 568 / 600 | 204 | hull, 94 / 200 |
| `sliding_door` | 2 × 3 × 0.487 | 876 / 900 | 314 | box, 12 / 200 |
| `pressure_plate` | 1.2 × 0.17 × 1.2 | 392 / 400 | 140 | box, 12 / 200 |
| `signal_lamp` | 0.5 × 2.4 × 0.5 | 664 / 700 | 238 | hull, 80 / 200 |
| `logic_gate` | 1.524 × 2.946 × 1.424 | 860 / 1550 | 306 | hull, 122 / 200 |
| `energy_node` | 1.064 × 1.512 × 1.064 | 580 / 850 | 208 | hull, 114 / 200 |
| `vs_logic_gate_archway` | 6.15 × 5.08 × 1.8 | 1672 / 6500 | 588 | box, 12 / 200 |
| `vs_state_machine_core_pedestal` | 3 × 4.29 × 2.6 | 1880 / 6500 | 664 | hull, 150 / 200 |
| `vs_rotary_signal_router` | 3.5 × 3.5 × 2.2 | 3652 / 4800 | 1314 | hull, 148 / 200 |

## Authoring and validation

Blender 5.2.1 LTS saves each prop as an editable collection in `visualscript_kit.blend`.
The `Assets/Models/VisualScript/Kit/` exports use metres, a ground pivot, Y up and +Z forward.
Each asset has a source OBJ, an `_lod1.obj` and a `_collision.obj`, each with its own MTL.
The proxies are for broad collision shapes and can fill openings such as arches.
`preview.png` is a Blender Workbench composition, separate from the engine camera.

The seven authors use `ActionKit` in `tools/blender/author_showcase_kit.py` for repeatable sphere
topology, triangulated LOD collapse and preview framing. The manifests record the author,
`spark_kit.py`, the additional author support file where applicable, the editable scene and exports.

Run from the repository root with `BLENDER_USER_CONFIG`, `BLENDER_USER_SCRIPTS` and
`BLENDER_USER_DATAFILES` set to writable scratch subdirectories.

```sh
blender -b --factory-startup --python-exit-code 1 --python tools/blender/author_visualscript_kit.py -- --repo .
python tools/blender/validate_kit.py Art/Blender/SparkGameVisualScript/provenance.json
```
