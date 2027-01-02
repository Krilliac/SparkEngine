# Vesper 13

Original Blender 5.2.1 LTS body and canopy for SparkGameRacing. The source scene uses metres, with +Y forward and +Z up. Each closed part stays editable. The exporter removes the live ECS transforms and converts to Y up and +Z forward.

From the repository root, use a separate output directory for regeneration. The script saves an editable scene, exports both OBJ and MTL pairs, then re-imports the files and checks geometry, material ranges, pivots and wheel contact. It writes only to the output directory when called as shown.

    blender -b --factory-startup -t 2 --python-exit-code 1 --python tools/blender/author_vesper.py -- --output ../vesper-export --license-file LICENSE --export-only

Omit --export-only for CPU studio renders and a simplified Basic lighting preview. Those previews are offline approximations. Use in-engine captures for presentation and material parity checks. The scene file can change between saves, so record the digest of the exact blend that accompanies the export.

## Runtime assembly

| Part | XYZ scale | XYZ pivot at zero heading |
| --- | --- | --- |
| Body | 1.85, 0.52, 4.20 | 0, 0.42, 0 |
| Canopy and lamps | 1.38, 0.40, 1.95 | 0, 0.84, -0.25 |

The rearward cabin offset turns with heading. Both meshes use the adjacent MTL and inherit team tint. Leave materialPath empty to preserve the separate material ranges. The tires are fixed to the body and touch at X +/-0.85 m and Z +/-1.35 m. Jolt owns the existing collision shape. UVs use overlapping local box projection and the canopy is opaque.

When revising the asset, install the matching source scene and provenance record here and both pairs under Assets/Models/Racing/Vesper. Check the racing-vesper rule and both module references before regenerating the shared v2 asset ledger. The static track kit has its own authoring scene and manifest.
