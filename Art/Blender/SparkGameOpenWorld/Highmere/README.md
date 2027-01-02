# Highmere

The surveyor follows the north road across Kingfisher Brook. A red streamer marks the camp path, with gold larches, teal road signs and a pale notch behind the old aqueduct. The original OpenWorld kit still supplies the bridge, buildings, tents, landmarks and beacon.

## Edit and export

Open `highmere.blend` in Blender 5.2.1 LTS and isolate each collection to inspect its parts. Collections use local origins and may overlap. The editable Python design is the source of reproducible exports. Change the recipes there when preparing a new version. Coordinates use metres, Y up, +Z north. The three deer parts share shoulder, neck and skull pivots with `OWFrontierScene.h`.

From the repository root, choose a new directory outside the checkout. The reference environment uses Python 3.12.10, NumPy 2.5.2 and Pillow 12.3.0.

```sh
python Art/Blender/SparkGameOpenWorld/Highmere/export_highmere.py ../highmere-export --blender blender
```

The command checks source hashes, authors a fresh master in the external directory, emits OBJ, MTL, surface maps and material descriptions, then compares every runtime digest with `provenance.json`. Blender project metadata may vary between saves. For intentional edits, run the standalone Blender `author.py` with a new output directory after `--`, and call `surface.materials` with the destination Assets directory. Refresh provenance and the integrity rule together before validating.

## Placement

The 128 metre camp survey spans X from −64 to +64 and Z from −48 to +80. A painted rim meets the original meadow. The visible boot pivot follows the bridge profile while travel, region elevation, saves and HUD retain their simulation coordinates. The three articulated stags dress the original grazing positions. Wildlife simulation stays independent. The distant sky and snow line move with the game view and hide while a host camera is main.

The art and scripts use the repository's Spark Open License 1.0.
