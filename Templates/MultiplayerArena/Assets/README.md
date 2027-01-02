# MultiplayerArena asset provenance

Ion Court is original SparkEngine artwork. Its two duelists, center crest, court plates, painted markings, scoreboard, seating, city skyline, energy nodes and barriers use the OBJ and MTL pairs under `Models/IonCourt`. Each material library lives beside its model. The geometry carries the graphics, including the visor stripes, team markings and shield emblems. The default material uses grouped diffuse colors. The display depends on renderer support for those groups.

## Rebuild the kit

Run this command from the template root with Blender 5.2.1 LTS and a disposable output folder.

```console
blender --background --factory-startup -t 2 --python-exit-code 1 --python ArtSource/author_arena.py -- --out ion-review --shots lobby match duel portrait hero wide detail tour tour2 tour3
```

The builder exports `Models/IonCourt` under the output folder, reads the OBJ files back, and records bounds, materials and SHA-256 hashes in `inventory.json`. It also saves the editable Blender scene and CPU previews. The previews approximate basic lighting. They omit the host HUD and do not represent a live match. Use `--export-only` after the output path to skip rendering. If you replace any deployed pair, update the package manifest and template asset lock together.

The builder uses metres with +Y up and +Z forward. Each duelist faces +Z in its model and rests on a ring at the origin. The scene turns the models toward center and applies the 2.25 scale. The four cover panels and corner pylons occupy a unit XZ footprint before scaling. Keep the North Wall transform at its authored origin on the north sideline. Its mesh contains the seating, skyline, scoreboard and painted markings so an optional material override on Ground can leave the lines visible.

The earlier `cyan_duelist`, `magenta_duelist`, `shield_pickup` and `arena_divider` models are still available separately. The original `multiplayer_arena_atlas.png` contains team art, pickup, network and UI graphics. Stable team IDs are 1 for cyan and 2 for magenta. No third-party assets are bundled.

## Normalized sprite sheet

`multiplayer_arena_runtime_sheet.png` contains nine normalized transparent assets on a fixed 3x3 grid. `runtime_sheet.json` is the machine-readable slicing contract. Every 418x418 cell has at least 38 pixels of safe padding; the repository validator checks PNG alpha, geometry, gutters, and locked hashes.
