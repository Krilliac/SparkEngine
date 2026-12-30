# SparkGameOpenWorld landmark kit

Eleven Blender 5.2.1 LTS props mark the river crossing and the route to the high pass. The clay roofs,
sun dials and cut chevrons share a palette of weathered stone #7D7A70, moss #4E6B3A, pine #2F4A2A
and sunset clay #B8643C. The faceted surfaces use material colours without texture maps.

| Asset | Width x height x depth (m) | Source / budget | LOD1 | Collision |
|---|---|---|---|---|
| `watchtower` | 4.802 x 8.000 x 3.826 | 2516 / 2800 | 878 | hull, 94 |
| `bridge_segment` | 6.000 x 2.400 x 2.400 | 1920 / 2000 | 683 | box, 12 |
| `ruined_arch` | 4.551 x 5.000 x 2.160 | 1756 / 1800 | 632 | hull, 122 |
| `sun_needle` | 2.360 x 5.096 x 2.360 | 1176 / 1600 | 382 | hull, 60 |
| `pathfinder_tent` | 3.595 x 2.266 x 3.870 | 956 / 1400 | 342 | box, 12 |
| `campfire` | 2.380 x 1.610 x 1.855 | 996 / 1400 | 358 | hull, 144 |
| `high_pass` | 17.064 x 8.652 x 6.971 | 702 / 900 | 250 | hull, 82 |
| `ow_stone_aqueduct_span` | 15.720 x 8.835 x 2.800 | 3892 / 6500 | 1382 | box, 12 |
| `ow_windcrest_signal_beacon` | 6.400 x 11.200 x 3.900 | 2284 / 5500 | 822 | hull, 158 |
| `ow_wayfarer_covered_shrine` | 5.526 x 4.870 x 4.800 | 2048 / 5000 | 736 | box, 12 |
| `ow_skytrail_kiteport` | 11.991 x 9.394 x 6.485 | 2860 / 3600 | 1028 | hull, 110 |

## Layout and conventions

The tower has a stepped hip roof, merlons and a forked pennant. Thirteen stone voussoirs carry the
bridge deck. The broken gateway and sun needle share paired chisel marks. The camp includes a reinforced
canvas tent, bedroll, field kettle and fire. The distant ridgeline uses individually tilted rock faces.

`OWWorldSetup` streams the tower, bridge and arch in each region. `OWFrontierScene` places all eleven
models through its live SDK session. The meadow road rises onto the bridge and leads to a broken arch
between two mountain ridges. The tower sits west of the crossing and the camp faces the east approach.

Each collection in `openworld_kit.blend` exports three OBJ/MTL pairs under `Assets/Models/OpenWorld/Kit/`.
The source, `_lod1` and `_collision` meshes use metres, +Y up, a ground pivot and a +Z front.
The bridge runs along local X and the top of the planks is about 1.32 m above the pivot.
The convex arch proxy closes the opening and the box proxy spans the entire bridge, including the rails.
Both landmarks need separate walkable collision for gameplay.

`provenance.json` records hashes of the script, shared library, source, exports and licence.
`preview.png` shows the collections after saving the editable scene and is outside the hash contract.

```sh
blender -b --factory-startup --python-exit-code 1 --python tools/blender/author_openworld_kit.py -- --repo .
python tools/blender/validate_kit.py Art/Blender/SparkGameOpenWorld/provenance.json
```

The Wave 11 architectural set adds a two-tier aqueduct with clay coping and moss ledges,
an open-frame signal tower with a cantilevered fire basket, and a carved timber shrine with a
compass milestone beneath a slate gable. Each hero uses at least four materials. The Workbench
preview stages all eleven collections together. Unchanged reruns retain the preview after comparing
the authored scene and script hashes, matching the byte-stable export contract.

The new aqueduct and shrine use box collision proxies. They cover the arch openings and pavilion
interior, so walkable routes require separate compound collision or gameplay volumes. The beacon
convex hull also covers the space between its timber members.

The Skytrail kiteport stands west of the crossing. A three-degree turn to the west brings the
kestrel glider into the opening view beside the watchtower. The cradle, bracing and mooring
lines follow the tilt of the wings. The convex proxy spans the full wingspan and stairway.

A repeat Blender 5.2.1 LTS export produced identical SHA-256 hashes for the manifest and all
66 OBJ and MTL files. The kit validator checked the complete manifest.
