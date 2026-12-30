# Ciderwake

RPGStarter opens on the harvest square. The windmill marks the north road, the two apple trees frame the plaza and the brass inlay repeats the star on the relic. The surrounding cottages, stalls, inn, trees and characters are editable in `ciderwake.blend`. Use the opening camera and material colour mode to inspect the arrangement. The three extra tour collections are hidden by default. Terrain maps and shader bindings are generated separately for the engine.

## Re-export

From the repository root, with Blender 5.2.1 LTS on PATH, choose two new output directories outside the checkout.

    python Art/Blender/StarterTemplates/RPGStarter/export_village.py ../ciderwake-one
    python Art/Blender/StarterTemplates/RPGStarter/export_village.py ../ciderwake-two

Add `--blender <executable>` to select an installation. The reference exports used Python 3.12.10, NumPy 2.5.2 and Pillow 12.3.0. The exporter checks the source records and donor files, then compares every generated runtime file with `provenance.json`. See each output's `export.json` for SHA-256 comparisons. The generated movement bounds are checked separately against the shipped header. Review any differences before updating digests. The repository license applies to the original work and the nine repository kit meshes.

## Editing

- `characters.py` defines the cast in metres, facing local positive Z. `canvas.py` removes each scene scale and pivot at export, including the relic's raised origin. The reflected scene keeps these transforms.
- `highstreet.py` assembles the inn and market, binds kit meshes by material and traces the footprints. `countryside.py` builds the hills, orchard borders, wildflowers and atlas UVs. Static scenery is grouped under `Ciderwake Orchard`, `Ciderwake Bakery` and `Ciderwake Inn`. The generator writes these owner names with the local bounds. Retain them on the corresponding entities when editing the reflected scene. Earlier scenes use the generic house names and keep their original movement area.
- `surface.py` bakes the paving and meadow into the upper four fifths of a 2400 by 3000 atlas. The sky uses the last fifth. Keep movable actors out of the static contact shading.
- `landmarks.py` converts the Blender trace to `VillageLandmarks.h`. Each owner has local bounds, including eaves and foliage. The bunting affects the camera above the walkable lane. Regenerate the header and runtime meshes together when changing the silhouettes.
- `layout.py` puts the models into the opening composition after export. Change the scripts for a repeatable export. The supplied Blender file is a separate editable snapshot and its saved file browser uses a relative directory.

The reflected scene, movement code, test registration, asset lock and package manifest stay under source control independently of the generator.
