# Mistral Crossing

At sunset, surveyor Iona carries the amber wayfinder to the brass iris above the clouds.
The backpack compass, tiled meridian and iris share a north-pointing diamond. The static brass
lamps are route markers. Only the larger floating amber crystal is a pickup.

## Editable source

Open `mistral.blend` from this checkout with Blender 5.2.1 LTS. The file opens on the first
camera with material colours. Switch to Material Preview to see the terrace mosaic and sky.
The atlas and its normal map resolve relative to `Templates/ThirdPersonStarter/Assets/Textures/Mistral`.
The three hidden Tour collections contain the optional F2 sets. Enable one collection at a time.
The master uses metres and Z up. The Wavefront exporter converts to Spark's Y-up coordinates,
and `layout.py` reflects the display copy so the west archive remains on the viewer's left.

The Python sources drive regeneration. The saved master is an editable snapshot. Carry any
hand edits into the corresponding script before regenerating.

| File | Responsibility |
| --- | --- |
| `aviators.py` | Surveyor, guide and scout, their instruments and clothing |
| `observatory.py` | Amber, lamps, iris, archives and F2 displays |
| `skyline.py` | Mountain silhouettes, alpine wildflowers, cloud banks and UV islands |
| `surface.py` | Meridian mosaic, masonry, meadow, normal map, sky and colour swatches |
| `canvas.py` | Model construction, material colours, canonical UVs and OBJ pivots |
| `layout.py` | Editable scene, linked props, camera and relative atlas references |

## Regenerate

From the checkout root with Blender on PATH and Python 3.12.10, NumPy 2.5.2 and Pillow 12.3.0, run

```text
python Art/Blender/StarterTemplates/ThirdPersonStarter/export_mistral.py ../mistral-export
```

Pass `--blender` followed by an executable path if needed. Choose a fresh directory outside the checkout
for each run. The verifier checks recorded sources and the licence, then compares the full set of 27
runtime files by path and SHA-256. Review `export.json` for differences. The temporary `geometry`
folder also contains a regenerated snapshot. Use the checked-in master for editing, where its relative
texture references resolve. Binary Blender session metadata is separate from the runtime digests.

All models and maps are original SparkEngine work under the root Spark Open License 1.0.
The construction helpers adapt earlier SparkEngine starter tooling. The palette and models
require no downloaded assets. `provenance.json` records the inputs, source files and runtime outputs.
The template manifest retains the older sample assets and runtime HUD sheet.
