# Meridian, the Sun Court

The opening in SparkGame combines the existing Engine Showcase exhibit with three original clockwork
keepers, a workshop helper, linked dials, ceramic floor, lamps, arcade, distant floating watchtowers
and a painted dusk sky. All additions are original to this repository under the Spark Open License 1.0.

## Source

Open `meridian.blend` in Blender 5.2.1 LTS. Isolate a collection to inspect each model at its local
pivot. There are eleven collections. Parts in separate collections can overlap at the origin. The game
assembles and instances these exports in `GameplayShowcase.cpp`. The Blender file retains the editable
parts, materials and UVs. Runtime albedo comes from `surface.py` and the exported material JSON files.

- `actors.py` gives the three keepers different silhouettes. Their foot plane sits 0.079 m above the
  pivot to rest on the dial, so the original gameplay transforms stay on the floor.
- `court.py` builds the bezel, moving hand, lamps and arcade. The pointer at zero faces south toward
  the brass index. A smaller fourth dial indicates the active chart.
- `skyline.py` generates the far skyline and an inward-facing sky with a continuous longitude seam.
- `workshop.py` builds geometry and writes material-batched OBJ and MTL in engine metres with Y up.
- `surface.py` draws the chart against world coordinates and generates the panorama. Their material
  definitions belong to `Assets/Materials/Showcase/Meridian` and their maps to `Assets/Textures/Showcase/Meridian`.

## Reproduce the runtime files

Run from the repository root with Blender 5.2.1 LTS, Python 3.12.10, NumPy 2.5.2 and Pillow 12.3.0.
Choose a fresh output directory outside the checkout each time.

```sh
python Art/Blender/SparkGame/Meridian/export_meridian.py ../meridian-export --blender blender
```

The exporter verifies its input hashes, authors the scene on two CPU threads and compares the full runtime
payload with `provenance.json`. The new directory contains `Assets`, `geometry/meridian.blend` and
`export.json`. Blender may write session metadata to a fresh master, so the runtime files define export
reproducibility. The checked-in master has its own source hash.

Edit the authoring scripts for reproducible changes. Review a fresh export in isolation, update its source
and runtime hashes together with the module references and asset policy, then regenerate the integrity
manifest. The shared `StarterTemplates/author_io.py` remains part of the recorded inputs.
