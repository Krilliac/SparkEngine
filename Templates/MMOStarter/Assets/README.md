# MMOStarter asset provenance

`mmo_starter_atlas.png` is repository-original generated artwork with Azure and Ember characters, a capture beacon,
bot/network markers, faction UI, respawn visuals, banners, and materials. The original four OBJ and MTL pairs remain available. The active scene and tour use
`Models/Lumenreach/` with local Wavefront material libraries. `manifest.json` records the origin and SHA-256 of each asset.

## Lumenreach

The characters, drone, capture pedestal and transport discs are original Blender assets. The guild market
incorporates the SparkEngine MMO kit waystone, vendor stall, quest board, plaza lamp and herald pavilion.
The Survey Outpost uses an unmodified copy of the kit waystone. The Aether Gate extends the kit portal with
a starfield disc and crystal ornaments. `Materials/aurora.json` supplies one atlas for the sky, portal and rim
swatches. The portal disc and its frame share a transform.

`Materials/royal_court.json` maps generated colour and normal textures across the 52-metre ground plane.
The paving contains static contact shading for the architecture. The authored RGB tints are neutral so the
material palette remains intact when the scene is saved and reloaded.

## Normalized sprite sheet

`mmo_starter_runtime_sheet.png` contains nine normalized transparent assets on a fixed 3x3 grid. `runtime_sheet.json` is the machine-readable slicing contract. Every 418x418 cell has at least 38 pixels of safe padding; the repository validator checks PNG alpha, geometry, gutters, and locked hashes.

## Lantern Post

The small courier meshes, paired wings, seals, stamped shadows and lights use
`Models/Lumenreach/Post`. Keep each OBJ and matching MTL together.
`Textures/Lumenreach/post.png` contains the original shield, panel frames, lettering and
gauge masks. The two Python generators and export instructions are in `../ArtSource`.
The older model set, runtime sheet, shared materials and scene remain available.
