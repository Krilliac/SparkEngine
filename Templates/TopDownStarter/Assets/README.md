# TopDownStarter asset provenance

`top_down_atlas.png` is repository-original generated artwork with player/enemy units, tactical rings and arrows,
camera glyphs, grid materials, boundary corners, and a victory beacon. The reflected scene uses the Switchyard court, skyline, trains,
pilot, hunter and energy cell. Their models live in `Models/Switchyard`, with the deck atlas in `Textures/Switchyard`.
The four earlier Wavefront models are retained for projects that load the previous stock scene.
All artwork is local. See `manifest.json` for origins and SHA-256 digests.

## Normalized sprite sheet

`top_down_runtime_sheet.png` contains nine normalized transparent assets on a fixed 3x3 grid. `runtime_sheet.json` is the machine-readable slicing contract. Every 418x418 cell has at least 38 pixels of safe padding; the repository validator checks PNG alpha, geometry, gutters, and locked hashes.

## Relay flight set

The optional actor meshes, barrier guards, carriage transformers and hit effects live in
`Models/Switchyard/Relay`. Keep each OBJ beside its matching MTL. The new camera cards and
context prompts use `Textures/Switchyard/relay.png`. Their source generators and export
instructions are in `Art/Blender/StarterTemplates/TopDownStarter/Relay` in the source repository.
