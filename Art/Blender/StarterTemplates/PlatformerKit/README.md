# Windpost Reach and Cloudrail

All geometry and palettes are original SparkEngine artwork. The template includes its
editable Blender construction script in `ArtSource/author_windpost.py`. It builds Pip,
the two directional sets of joint meshes, Windpost scenery and the gameplay-linked seals.
The ground, platform surfaces, boots and collectible dimensions retain the original
world scale. Distances are in metres.

Run this command from `Templates/PlatformerKit` in Blender 5.2.1 LTS with a fresh external
destination in place of `<scratch>`.

```text
blender --background --factory-startup --disable-autoexec --threads 2 --python-exit-code 1 --python ArtSource/author_windpost.py -- --out <scratch>
```

Blender generates the editable Windpost.blend, placement previews and inventory in scratch.
Use `--export-only` after the destination to skip preview and snapshot generation.
Every OBJ and MTL in `<scratch>/Models/Windpost` corresponds to a recorded path under
`Templates/PlatformerKit/Assets/Models/Windpost`. The builder reimports its exported meshes.
Its placement studies omit the HUD and show selected key poses. The controller drives
direction changes, the landing guide, medal sockets and timer effects in the game.
