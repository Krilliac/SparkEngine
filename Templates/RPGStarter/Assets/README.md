# RPGStarter asset provenance

The original Ciderwake models, materials and terrain maps are local to this template. The source
checkout contains their Blender scene in `Art/Blender/StarterTemplates/RPGStarter`. The cast
retains its editor meshes, including the spear-bearing Gate Sentinel.

## Applebell Fair

`ArtSource/author_applebell.py` partitions five existing characters and props at named Blender
objects, shifts them to their animation pivots and retains their triangles, UV seams and material
colours. The script also builds wind chimes, a windfall apple, the quest pin, compass and floor
seal, plus the enamel panels, pixel portrait and lettering. All this work is original SparkEngine
art under the Spark Open License 1.0. The input and output digests in `ArtSource/provenance.json`
use paths relative to the RPGStarter project. `Assets/manifest.json` records the shipped hashes.

Use Python 3.11 or later with Pillow 12.3.0. Run from the RPGStarter project root with a fresh destination
outside the project. The command writes the new models, materials and HUD sheet to that directory.

~~~text
python ArtSource/author_applebell.py <external-directory>
~~~

Compare `Models/Ciderwake/Fair` and `Textures/Ciderwake/applebell.png` in that directory
against the same paths under `Assets`. The script reads only the existing OBJ and MTL sources.

## Normalized sprite sheet

`rpg_runtime_sheet.png` contains nine normalized transparent assets on a fixed 3x3 grid. `runtime_sheet.json` is the machine-readable slicing contract. Every 418x418 cell has at least 38 pixels of safe padding; the repository validator checks PNG alpha, geometry, gutters, and locked hashes.
