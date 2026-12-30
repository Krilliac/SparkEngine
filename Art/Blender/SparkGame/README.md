# SparkGame · Engine Showcase gallery

The amber Spark bolt hangs inside a pair of orbital rings. Swept wings and the turned porcelain
pedestal frame the emblem. Fluted gallery arches, fork-mounted follow spots and ribbed flight cases
complete the exhibition kit.

`GameplayShowcase::SpawnExhibit` keeps the four original inspector exhibits in the
`showcase.exhibit` group. It tracks the solar trophy, dais, portals, floor, cases, extra lamps
and any camera it creates separately under `showcase.stage`. Quickload rebinds both groups.
The 60-degree camera frames the trophy and both wings. The optional orbit only
moves a camera that belongs to the stage.
The brass orrery occupies the west wing. Four surface samples sit beneath the east pavilion's ribbed light cove.

The pendulum hangs inside the rear arch. Its brass bob sits above a graduated compass dial.
`showcase_status` reports the attached world, tracked and live stage entities, resolved mesh files
and camera ownership. The four inspector exhibits still have a separate count.

## Mesh inventory

| Asset | Width × height × depth (m) | Triangles / budget | LOD1 | Collision / cap |
|---|---|---|---|---|
| `display_pedestal` | 1.08 × 1.1 × 1.08 | 688 / 900 | 246 | box, 12 / 200 |
| `info_signpost` | 1.06 × 2.2 × 0.4 | 656 / 700 | 236 | hull, 56 / 64 |
| `supply_crate` | 0.8 × 0.888 × 0.8 | 592 / 600 | 212 | box, 12 / 200 |
| `light_pylon` | 0.862 × 2.905 × 1.057 | 948 / 1200 | 340 | hull, 56 / 64 |
| `solar_trophy` | 2.596 × 2.421 × 1.223 | 1720 / 2200 | 618 | hull, 86 / 96 |
| `gallery_frame` | 4.79 × 4.653 × 0.93 | 1376 / 1700 | 494 | box, 12 / 12 |
| `showcase_orrery_monument` | 4.934 × 5.78 × 4.207 | 4964 / 5200 | 1984 | hull, 114 / 128 |
| `showcase_lighting_arch_pavilion` | 8.6 × 6.367 × 3.27 | 3916 / 4800 | 1644 | box, 12 / 12 |
| `showcase_foucault_pendulum` | 4 × 5.6 × 4 | 3100 / 3600 | 1162 | hull, 144 / 160 |

## Authoring and validation

Blender 5.2.1 LTS saves each prop as an editable collection in `showcase_kit.blend`.
The `Assets/Models/Showcase/Kit/` exports use metres, a ground pivot, Y up and +Z forward.
Each asset has a source OBJ, an `_lod1.obj` and a `_collision.obj`, each with its own MTL.
The proxies are for broad collision shapes and can fill openings such as arches.
`preview.png` is a Blender Workbench composition, separate from the engine camera.

The seven authors use `ActionKit` in `tools/blender/author_showcase_kit.py` for repeatable sphere
topology, triangulated LOD collapse and preview framing. The manifests record the author,
`spark_kit.py`, the additional author support file where applicable, the editable scene and exports.

Run from the repository root with `BLENDER_USER_CONFIG`, `BLENDER_USER_SCRIPTS` and
`BLENDER_USER_DATAFILES` set to writable scratch subdirectories.

```sh
blender -b --factory-startup --python-exit-code 1 --python tools/blender/author_showcase_kit.py -- --repo .
python tools/blender/validate_kit.py Art/Blender/SparkGame/provenance.json
```
