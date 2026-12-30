# Switchyard 09

A short duel takes place on a rooftop transfer deck between three elevated metro lines.
Kite is the mint maintenance pilot with a heading chevron. Razor is the red twin-rotor
hunter. The lightning mark on the gold cartridge repeats in the pickup's shape.
The gold ring on the floor shows the 1.5 metre interaction radius.

## Editable source

Open `switchyard.blend` with Blender 5.2.1 LTS from this checkout. The opening camera is
set in metres with Z up. Material Preview resolves `nightshift.png` and `nightshift_n.png`
relative to the checked-in file. Enable a single hidden Tour collection to inspect that cut.
The source geometry is editable. For repeatable changes, carry edits into the Python files
before exporting again.

| File | Responsibility |
| --- | --- |
| `placement.py` | Layout, camera and three F2 sets in Spark coordinates |
| `fighters.py` | Kite, Razor, their heading rings and the flux cartridge |
| `depot.py` | Guard rails, baffles, transfer equipment and train carriages |
| `city.py` | Pylons, tracks, skyline, sky and UV islands |
| `surface.py` | Court, city windows, skyline gradient and normal map |
| `canvas.py` | Bevels, local pivots, Wavefront export and material colours |
| `layout.py` | Linked objects, relative texture references and opening lens |

Every baffle mesh is one unit wide and deep in local space. Its transformed dimensions
drive the collision boxes. Keep the four names in `Skirmish.sparkscene` aligned with
`SwitchyardCourt.h`. Carry changes to `placement.py` into the reflected scene and the
F2 poses in `GameModule.h` as appropriate. The artwork exporter does not edit gameplay.

## Re-export

Use Blender 5.2.1 LTS, Python 3.12.10, NumPy 2.5.2 and Pillow 12.3.0. From the checkout
root, choose an unused output folder outside the checkout.

    python Art/Blender/StarterTemplates/TopDownStarter/export_switchyard.py ../switchyard-one
    python Art/Blender/StarterTemplates/TopDownStarter/export_switchyard.py ../switchyard-two

Pass `--blender` followed by the executable path if needed. The command verifies the
source and licence records, then generates 14 Wavefront pairs, an albedo and normal
atlas and the material descriptor. `export.json` lists all 31 runtime digests and any
differences. The generated Blender snapshot contains session metadata. Open the
checked-in snapshot to resolve its project-relative texture paths.

The models and maps are original work under the repository's Spark Open License 1.0.
The canvas helpers adapt existing SparkEngine starter code. No external artwork,
fonts or downloads are required. See `provenance.json` for the exact source and asset digests.
