# TopDownStarter

Pilot the mint service robot on Switchyard 09, a rooftop transfer deck above a neon rail interchange. One red twin-rotor hunter pursues you across four striped baffles.

The camera sweeps into position and reacts to dashes and impacts. The opening move scales
back on narrow screens. A dash and a battery pickup use different pitches of the same pulse.
Hits on the pilot sound lower than hits on the hunter.
The optional one-shot sounds live in `Assets/Audio/Showcase`. Live audio requires Windows.

This installed-SDK example keeps bounded movement, pickup, enemy pursuit/combat, win, health, and restart rules in a
deterministic public API while a complete runtime bridge loads and renders the reflected scene. The hunter drone attacks
on a readable cadence rather than applying continuous contact damage, and player/enemy emissive flashes make hits
visible. Named scene transforms define the player, enemy, pickup, and camera spawn state, so scene edits remain
authoritative.

## Configure and build

```powershell
cmake -S . -B build -DSparkEngine_DIR="<sdk>/lib/cmake/SparkEngine"
cmake --build build --config RelWithDebInfo
```

Load `TopDownStarter.dll` through `spark.modules.json`; the scene is `Scenes/Skirmish.sparkscene`.

## Controls

Hold a movement key to face a direction and press **Shift** to dash up to two metres. Dashes recharge in 1.5 seconds.

- `W`, `A`, `S`, `D`: normalized player movement; the camera follows the player
- Arrow keys: pan the camera around its follow target
- `Q` / `E`: zoom in / out
- `Space`: attack the enemy while in range
- `F`: collect the energy pickup while nearby
- `R`: restart after victory or defeat, restoring the scene-authored spawn state

## Playable loop

1. Move forward along the cyan chevrons and press **F** at the gold ring. It restores 25 health and raises attack damage from 20
   to 30, reducing the hits needed to destroy the drone.
2. Use the striped baffles for cover. The hunter navigates around them and the uncollected cell. It deals 12 damage at most once every 0.8 seconds while in contact range.
3. Press `Space` within attack range until the drone is defeated, then use `R` to replay the encounter.

## Flight instruments

The lower cards track Kite's hull and dash charge on the left, Razor's hull and next strike
on the right. The middle prompt follows pickup range, clear lines of fire, and the result
of the round. A mint bearing shows your facing. Follow the gold beacon to the cell,
watch for the red lock around the hunter and use cover while your dash recharges.

Press **F2** to inspect the original models. During the tour the trains park and the
instruments and live effects hide. Returning to play resumes the encounter.

The Relay presentation requires the `Switchyard 09` scene, a graphical session and the
complete Relay files. The starter retains the scene actors and three original camera cards
for headless sessions, earlier scenes or missing Relay files. Actor spawns and the baffles
remain scene-authored. If changing the camera lens, check the HUD against the new near
plane and field of view. Its projection assumes the shipped 58-degree vertical field of view.

## Playing on the roof

The red hunter brightens when a shot is available within 2.5 metres. The baffles and the uncollected
cell block shots. Taking the cell opens the centre lane. A dash stopped immediately by a barrier
keeps its charge. The follow camera scales its offset and limits pan as you zoom to keep the pilot in view.

The `Switchyard 09` marquee opts the scene into these rules. Keep the four `Switchyard` baffles at
quarter-turn rotations and use their X and Z scales to set their footprint. The original stock scene
has no such marquee. Its movement, camera and four-model F2 tour remain available in earlier projects.

The source checkout contains the editable master and export instructions in
`Art/Blender/StarterTemplates/TopDownStarter/README.md`.

## License and assets

See the SparkEngine root license and the package asset provenance files.

## Showcase tour

Press **F2** to visit Supply Cache, Sensor Station, and Uplink Dais in order.
The fourth press resumes the regular camera and simulation. Each shot replaces its pair of temporary props. Returning to gameplay removes the last pair.
Use `GetShowcase()` for the authored poses and atmosphere, and `GetShowcaseView()` and `GetShowcaseSeconds()`
to inspect the active shot and its elapsed time.

For the optional shared badge and entry cue, run
`python tools/pbr/stage_showcase.py TopDownStarter <new-project-directory>` from the engine checkout.
Build the new copy against SDK 17. The source template can run the tour without the shared media.

## Runtime asset sheet

`Assets/top_down_runtime_sheet.png` is the normalized 3x3 sprite sheet used by the live status HUD. `Assets/runtime_sheet.json` gives nine stable, named 418x418 source rectangles with transparent gutters. The larger atlas remains concept and reference art; sheet consumers should use the descriptor rather than guessing coordinates.
