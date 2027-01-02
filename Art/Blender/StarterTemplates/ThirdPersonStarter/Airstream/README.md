# Airstream

Open `airstream.blend` in Blender 5.2.1 LTS to inspect the articulated surveyor, airborne
sloop, paired lantern islands, alpine flowers and meridian mechanism. Everything in this
kit was authored for SparkEngine under the repository license. The master inherits the face,
coat and backpack of Iona from the neighbouring `mistral.blend`.

From the checkout root, point Blender at an existing executable on PATH and run

```text
python Art/Blender/StarterTemplates/ThirdPersonStarter/Airstream/export_flight.py ../mistral-flight
```

Use a new destination each time. The command checks its recorded sources, exports the
authored meshes and compares every runtime OBJ and MTL hash against `provenance.json`.
The editable Blender snapshot records a rest pose. Its container metadata can vary between saves.
Make permanent changes to the construction script before re-exporting.

The model pivots use metres. Blender displays Z up with the viewer looking along Y.
The runtime uses Y up, local +Z forward. Left and right limb pieces share their meshes.
`Source/MistralWind.h` places the paired joints and aims the compass in the player's frame.
The stock scene's light named `Mistral Wind Rose` opts into the ensemble. The fallback model
and editor scene remain editable separately in the original master.
