# Shardhaven on regatta morning

The `SparkGameMMO` module stages this harbour in `MMOWorldSetup::BuildShowcaseHub`.
A brass compass connects the Cloud Finch mail cutter, the local courier, guild pennants,
the hall and the south plaza mosaic. The bell exchange and timber merchants' row
frame the original mooring, Tidewatch light and portal. Their positions stay tied
to `MMOLandmarks.h`. The separate `MMOStarter` template has its own content.

## Editing the kit

`shardhaven.blend` contains the editable Blender mesh collections. Engine metres use
+Y up and +Z north. Blender stores each point as `(-x,z,y)`. Geometry across the
quayside shares the world origin. One world unit equals one metre. The plaza and
meadow both use a local ground pivot with +0.035 m relief. Their runtime heights
are 0 and -0.025 m. `surface.py` paints the masonry, turf, sky gradient and normal
map from coordinates in metres. The .blend holds geometry and material swatches.
The game binds painted surfaces through JSON descriptors in `Assets/Materials/MMO/Shardhaven`.

`exchange.py` builds the clock, arcades, guild streets and their roof profiles.
`cutter.py` hangs the cutter from the existing mooring ring. `horizon.py` builds the
background. `regatta.py` dresses the original civic architecture and the eight static
residents. Their class colours remain visible. Their clothing shares the original
mesh transform at creation. The editable sets sit south of the plaza in Blender.
`courier.py` gives the moving local actor a compass clasp, mail tube and travel cape.

The scripted construction is authoritative for a clean regeneration. Keep manual
design changes in the corresponding construction scripts when revising the master.
The exporter triangulates Blender geometry, projects final bevel UVs and combines
each material's triangles into a single draw range. Companion MTL files contain
local diffuse colours. The scene needs neither external photographs nor fonts.

## Clean re-export

Use Blender 5.2.1 LTS with Python 3.12.10, NumPy 2.5.2 and Pillow 12.3.0 for the
external painting process. From the repository root, choose an unused path outside
the checkout and run this command. Change `--blender` to an executable path as needed.

```sh
python -B Art/Blender/SparkGameMMO/Shardhaven/export_shardhaven.py ../shardhaven-export --blender blender
```

The script verifies source hashes including the original editable master and license.
It starts Blender headless with two CPU threads and builds a fresh `Assets` folder.
All 13 OBJ/MTL pairs, four PNGs and three material descriptors must reproduce their
SHA-256 hashes. The regenerated binary authoring session has local Blender metadata.
Only the published master is source hash-bound. A successful run writes `export.json`.
Use another new output directory for a second independent comparison.

## Camera and limits

The opening orbit, field of view, actor anchors and look targets are unchanged.
`Shardhaven::Follow` raises and shortens the camera boom over broad districts as
the local player approaches the taller buildings. It leaves foreign cameras alone.
The courier starts clear of the smaller fountain rim. This is a visual scene.
The new decor supplies no navigation, physics or network behavior. Objects can
still obscure a player who stands inside scenery or close behind a narrow prop.
Check the active host with `Quick Enter Demo World` and inspect the north lane,
the near side of each stall and the portal district when revising the camera.
