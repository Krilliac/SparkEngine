# Switchyard Relay source

The mint Kite tug and red Razor interceptor, twin turbines, roof equipment, baffle caps,
navigation cues and outlined lettering are original SparkEngine artwork.
The kit adds to the existing Switchyard deck. It has no external models, textures or fonts.

## Export

From the repository root, point both commands at the same empty output directory.
The reference tools are Blender 5.2.0 LTS and CPython 3.12.10.

```powershell
$source = 'Art/Blender/StarterTemplates/TopDownStarter/Relay'
blender --background --factory-startup -t 2 --python-exit-code 1 --python "$source/author_relay.py" -- --out ./relay-out
python "$source/relay_atlas.py" --out ./relay-out
```

Compare the OBJ and MTL pairs in `Models/Switchyard/Relay` and the RGBA atlas
`Textures/Switchyard/relay.png` with the paths and digests in the starter's asset manifest.
Keep `inventory.json` in the export directory. It records bounds and topology for inspection.

Mesh coordinates use metres and +Y up with +Z forward. The pivot of each turbine is its hub.
The beam and dash mesh start at the origin and extend along +Z by one metre, so the actor
can stretch them to a recorded gameplay segment. Preserve local pivots when revising the art.
The 1024 square atlas is drawn at twice the instrument layout resolution.
Artwork and generators are distributed under the repository license.
