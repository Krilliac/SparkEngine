# Oakhollow and the roads beyond

Original SparkGameRPG environment and character kit under the repository’s Spark Open License 1.0. The central road, tall gatehouse, cottages, windmill and Sunspire gazebo remain the existing RPG kit. Open `oakhollow.blend` to inspect the editable parts of the new models. Each collection exports independently and the five destinations share the same stage, so isolate the desired collections when inspecting them.

## Where it appears

The module projects the current RPG session through `RPGWorldSetup::SyncShowcaseScene`. Travel changes the visible scenery and the number of travelling residents. The scene retains the original landmark camera, hero and encounter anchors. The area layout is a staged overview of the adventure. Navigation and streaming continue to use their original world coordinates.

| Area | Landmarks |
| --- | --- |
| Oakhollow | The oak sanctuary, brass lanterns and distant abbey surround the existing village props. |
| Thornwood | Gold antlers encircle a forest heart among pines. |
| Shadow Crypt | A sealed stone chamber replaces the outdoor sky. |
| Thornwall | Broken banners and braziers mark the portcullis. |
| Mirefen | A raised fishing lodge stands among willows and lotus pads. |

Weapon and shield meshes follow the equipped slots. The enemy family follows the encounter ID, with separate wolf and boar heads. The garnet inset below the enemy shows the fraction of HP remaining. Older saved encounters recover their maximum HP from the same definitions used for travel. The preview overload has no health data and hides the gauge.

## Reproduce the runtime files

Use the Blender, Python, NumPy and Pillow versions recorded in `provenance.json`. With the checkout as the working directory, choose an unused directory outside the checkout.

```sh
python -B Art/Blender/SparkGameRPG/Oakhollow/export_oakhollow.py ../oakhollow-export --blender blender
```

The exporter verifies input hashes, runs the Blender authoring script with two CPU threads and paints the four materials in world coordinates. It compares every OBJ, MTL, PNG and JSON file against the manifest and rejects missing, extra or modified files. A freshly saved working BLEND contains session metadata and is excluded from the runtime comparison.

## Authoring

- `workshop.py` collects parts by material and exports the evaluated triangles, normals and projected UVs. `StarterTemplates/author_io.py` provides the shared final bevel step. The units are metres, with Y up and Z forward in game coordinates.
- `town.py`, `frontier.py` and `skies.py` define the architecture and terrain. `companions.py` contains the wearable pieces, residents and encounter families. `projection.py` aligns each mesh vertex to its texel coordinates. `surface.py` paints the paths, paving, height-derived normals and sky.
- The scripts are the reproducible source. Carry any manual sculpting back into the source definitions before regenerating the master and recording new input and output hashes. Preserve the left pivot of the garnet and the matching body and head pivots.
