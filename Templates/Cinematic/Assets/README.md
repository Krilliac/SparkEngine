# Skyrail Express artwork

Kestrel delivers a spark to a lighthouse above the cloud line. Its twin engines follow the rails past three arches, then through the two leaves of the Skygate. The cyan beacon opens into a crown behind the departing aircraft. Copper bands, dark enamel and pale ceramic repeat across the courier, city spires, postal airships and stations.

## Editing the shot

All transforms in `Scenes/Default.sparkscene` use metres and degrees. The nose points along positive Z, with Y up. The scene contains a primary 55-degree camera and a directional light. The opening is also a usable editor still. The SDK director reads the following names and world-space bind transforms on load.

| Entity | Animation pivot |
| --- | --- |
| Kestrel | Center of the engine line at (0, 7, 0) |
| Port Rotor, Starboard Rotor | Opposed spins around the local Z axes at x = ±1.67, z = 1.06 |
| Port Exhaust, Starboard Exhaust | Thrust lengths measured back from x = ±1.67, z = −1.10 |
| Port Lamp, Starboard Lamp | Pulses on the wing tips at x = ±2.76, y = 7.13 |
| Skygate West, Skygate East | Inner meeting edges at z = 62, moving from x = ±6 toward zero |
| Beacon Fire | Radial ignition above the tower at (0, 7, 88), initially hidden |

The three arches cross the line at z = 12, 28 and 44. The arch collars and doors have two painted faces so the director can cut to a reverse view. Beacon Fire reaches down to the crown of Beacon Tower at y = 5. If you move the beacon, move both entities together. The Skygate frame and the leaves also share a common station on the track.

## Runtime assets

Wavefront geometry in `Models/Skyrail` uses grouped diffuse colors from sibling MTL files. Keep the mesh material override empty to retain those colors. Sunrise alone references `Materials/skyrail.json`, a wraparound dawn panorama on an inward-facing mesh. `runtime_sheet.json` describes nine optional enamel emblems in `cinematic_runtime_sheet.png`, each within a 418-pixel square with a 38-pixel safe margin. The film can be watched without a control overlay.

## Re-export

From the Cinematic project root, choose a fresh output directory. The authoring tools are Blender 5.2.1 LTS, Python 3.12.10, Pillow 12.3.0, NumPy 2.5.2 and zlib 1.3.1. Ship the assets and scene with the game. These tools are only needed for editing.

```sh
python -B ArtSource/daybreak.py --out export
blender --background --factory-startup --disable-autoexec --threads 2 --python-exit-code 1 --python ArtSource/skyrail.py -- --out export
python -B ArtSource/daybreak.py --out export --credits
```

The first step paints the sky and badges. Blender writes the models, materials and scene, then imports each exported model to inspect its geometry, bounds, UVs and material groups. Add `--blend export/skyrail.blend` after `--out export` in the Blender command for an editable layout. The credits step records the original scripts, generated assets and scene in `ArtSource/provenance.json` and the packaged files in `Assets/manifest.json`. Compare the generated files with the originals before updating any package hashes.

## Optional framing study

When comparing a cut in Blender, append `--study poses.json --previews frames --frames 0 220` to the Blender command. The table is an array of objects with a zero-based `frame`, `ship` and `cam` poses as [x, y, z, pitch, yaw, roll], `left` and `right` door positions on X, a `lit` boolean, and `trail` as the exhaust length multiplier. Sample these values from the director for the shots being checked. This CPU study approximates the runtime lighting. It does not reproduce post-processing, dynamic glow values or HUD controls.

The artwork is original to SparkEngine and distributed under the Spark Open License 1.0.
