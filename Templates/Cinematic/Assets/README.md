# Skyrail Express artwork

Kestrel takes off from the south dispatch yard, delivers a spark to a lighthouse above the cloud line and lands at the Summit Post House. Its twin engines follow the rails past three arches, then through the two leaves of the Skygate. The cyan beacon opens into a crown behind the departing aircraft. Copper bands, dark enamel and pale ceramic repeat across the courier, city spires, postal airships and stations.

## Editing the shot

All transforms in `Scenes/Default.sparkscene` use metres and degrees. The nose points along positive Z, with Y up. The scene contains a primary 55-degree camera and a directional light. The opening is also a usable editor still. The SDK director reads the following names and world-space bind transforms on load. Distances for the engine and wheel mounts below are relative to Kestrel, measured along its local axes.

| Entity | Animation pivot |
| --- | --- |
| Kestrel | Center of the engine line at (0, 2, -34.8) |
| Port Rotor, Starboard Rotor | Opposed spins around the local Z axes at x = ±1.67, z = 1.06 |
| Port Exhaust, Starboard Exhaust | Thrust lengths measured back from x = ±1.67, z = −1.10 |
| Port Lamp, Starboard Lamp | Pulses on the wing tips at x = ±2.76, y = 0.13, z = 0.05 |
| Port Wheel, Starboard Wheel | X axles at (±1.18, -0.75, 0.36), each with radius 0.25 |
| Tail Wheel | X axle at (0, -0.82, -1.98) with radius 0.18 |
| Runway Shadow | Moves along each airfield surface, 6 mm above the deck |
| Skygate West, Skygate East | Inner meeting edges at z = 62, moving from x = ±6 toward zero |
| Beacon Fire | Radial ignition above the tower at (0, 7, 88), initially hidden |

The fixed landing legs are part of Kestrel. Each wheel turns on its own X axis as the courier rolls from z = -34.8 to -21.6 on the blue departure deck. The landing gear touches down on the burgundy summit deck at (-18, 9, 138). Keep the painted lane marks below the contact patch if you change either runway. The initial editor pose hides the trailing jets and beacon flame.

The three arches cross the line at z = 12, 28 and 44. The arch collars and doors have two painted faces so the director can cut to a reverse view. Beacon Fire reaches down to the crown of Beacon Tower at y = 5. If you move the beacon, move both entities together. The Skygate frame and the leaves also share a common station on the track.

## Runtime assets

Wavefront geometry in `Models/Skyrail` uses grouped diffuse colors from sibling MTL files. Keep the mesh material override empty to retain those colors. Sunrise alone references `Materials/skyrail.json`, a wraparound dawn panorama on an inward-facing mesh. `runtime_sheet.json` describes nine optional enamel emblems in `cinematic_runtime_sheet.png`, each within a 418-pixel square with a 38-pixel safe margin. The film can be watched without a control overlay.

## Re-export

From the Cinematic project root, choose a fresh output directory. The authoring tools are Blender 5.2.1 LTS, Python 3.12.10, Pillow 12.3.0, NumPy 2.5.2, SciPy 1.18.1 and zlib 1.3.1. Ship the assets and scene with the game. These tools are only needed for editing.

```sh
python -B ArtSource/daybreak.py --out export
blender --background --factory-startup --disable-autoexec --threads 2 --python-exit-code 1 --python ArtSource/skyrail.py -- --out export
python -B ArtSource/flight_foley.py export/Assets/Audio/skyrail_flight.wav
python -B ArtSource/daybreak.py --out export --credits
```

The first step paints the sky and badges. Blender writes the models, materials and scene, then imports each exported model to inspect its geometry, bounds, UVs and material groups. Add `--blend export/skyrail.blend` after `--out export` in the Blender command for an editable layout. The foley script creates the 48 kHz stereo track with 2,000 sample pairs per editorial frame. The credits step records the original scripts, generated assets and scene in `ArtSource/provenance.json` and the packaged files in `Assets/manifest.json`. Compare the generated files with the originals before updating any package hashes.

## Optional framing study

When comparing a cut in Blender, append `--study poses.json --previews frames --frames 0 364 504` to the Blender command. The table is an array of objects with a zero-based `frame`, `ship` and `cam` poses as [x, y, z, pitch, yaw, roll], `left` and `right` door positions on X, a `lit` boolean, `trail` as the exhaust length multiplier and `shadow` as a world height. A zero value hides the corresponding effect. Sample these values from the director for the shots being checked. This CPU study approximates the runtime lighting. It does not reproduce post-processing, dynamic glow values or HUD controls.

The artwork is original to SparkEngine and distributed under the Spark Open License 1.0.
