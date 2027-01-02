# PlatformerKit asset provenance

## Windpost Reach

The meshes and palettes under `Models/Windpost/` are original SparkEngine art under the Spark Open
License 1.0. The authoring script makes all geometry and colors locally. It needs no external files.
The earlier models directly under `Models/` remain available to projects that already use them.

From this template directory, export to a fresh scratch folder in Blender 5.2.1 LTS with

```text
blender -b --factory-startup -t 2 --python-exit-code 1 --python ArtSource/author_windpost.py -- --out <scratch>
```

The script exports and reimports OBJ and MTL pairs before rendering CPU previews. Review `inventory.json`
and the previews before copying the new pairs here. Update their SHA-256 entries in `manifest.json`
and `Templates/assets.lock.json` in the repository together. The editable Blender file, inventory and
preview images stay in scratch. The game uses only the OBJ and MTL files.

The builder uses metres and +Y up. The exported gameplay meshes compensate for the authored scene
scales, which still define collision. The boardwalk top is 0.05 m above the origin. The medal is
suspended 0.21 m below its trigger pivot so the lower pickup clears the ledge. The two boot origins
are hip joints, with soles 0.455 m below each joint at rest. Keep both optional boot entities for the
articulated runner or remove both when replacing it with a one-piece model.

## Normalized sprite sheet

`platformer_atlas.png` is repository-original generated reference artwork for the runner, coins, hazards,
checkpoint, finish markers, clouds and UI.

`platformer_runtime_sheet.png` contains nine normalized transparent assets on a fixed 3x3 grid. `runtime_sheet.json` is the machine-readable slicing contract. Every 418x418 cell has at least 38 pixels of safe padding; the repository validator checks PNG alpha, geometry, gutters, and locked hashes.
