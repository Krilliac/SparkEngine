# RPGStarter

A complete village RPG quest with bounded exploration, dialogue, relic inventory, reactive combat, objective HUD,
reward, and save/load. The village is Ciderwake, an orchard market celebrating the harvest.

This installed-SDK example exposes a complete tiny quest flow: talk to the elder, recover a relic, defeat the warden,
claim a reward, and save or reload the run. Movement is normalized and village-bounded; the hero and warden face
their actions while a following camera keeps the authored village composition visible. Dialogue, inventory, combat,
quest, reward, and save state remain public and deterministic.

## Applebell Fair

Follow the gold compass at Pip's feet. A blue gem marks the next person or object. When you
can act, a ring lights up and the journal shows the relevant key. The compass gives a direct
bearing. Take the lanes around buildings. The merchant tosses a windfall from hand to hand.
A gust swings each pair of turquoise bells in turn. Watch Pip glance at Thorn's waving
hand and the warden lift the hammer in a slow practice drill.

Five lights circle the relic and spiral into Pip's mantle as the star arcs toward it.
Each hit scatters shards from the warden's armour. Claiming the reward sends a final
spiral of gold up around Pip. These effects pause on the tour and clear on a reload.

The optional sounds live in the project's `Assets/Audio/Showcase/` directory.
A successful attack plays `spell.wav`. Picking up the relic and claiming the reward
play `harvest.wav` at different pitches. The quest also works without these files.

Watch the warden's hammer and the shrinking red ring during combat. The portrait bars show
health and stamina. The journal tracks the three hits needed to defeat the warden. Return
to Elder Thorn for the reward. A lit F9 indicator means there is a save on disk. An amber
F9 means only the current session can restore the snapshot.

The `Applebell Hearth` light opts the stock Ciderwake scene into the animated cast.
Keep the original actor scales, upright pivots and 55-degree vertical lens. Rename the light
to `Village Hearth Light` for a custom cast. Older scenes and headless sessions use the
original meshes. Missing files or a lost attachment restore those meshes with the current
quest state. F2 pauses the animated display and restores it on return. The save format,
interaction distances and camera collision rules are unchanged.

## Configure and build

```powershell
cmake -S . -B build -DSparkEngine_DIR="<sdk>/lib/cmake/SparkEngine"
cmake --build build --config RelWithDebInfo
```

Load `RPGStarter.dll` through `spark.modules.json`; the scene is `Scenes/Village.sparkscene`.

## Controls

- `W` / `A` / `S` / `D` -- move through the village
- `E` -- talk to the nearby elder, pick up the nearby relic, or close dialogue
- `Space` or left mouse button -- attack the warden while in range
- `Escape` -- close dialogue
- `F5` / `F9` -- save or load the single demo slot
- `R` -- respawn with quest progress after defeat, or start a new run while alive

The elder, relic, combat, and reward interactions are proximity-gated. The warden retaliates while the hero remains in
combat range; reaching zero health hides the hero until `R` respawns Pip. The single demo slot is written to
`Saves/rpg_slot0.spark_save` under the project root, so it survives `R`/`NewGame()`, module unload, and application
exit; `F9` restores it in a later session. Without a project root (the deterministic `OnLoad(nullptr)` seam) the slot
stays in-process only and `SaveToSlot()` returns false. `SaveToSlot()` reports the real write result: when the slot file
cannot be written (read-only install directory, full disk) it also returns false, the run continues in memory, the save
HUD keeps showing the empty cell, and the failure is logged rather than reported as a save.

## Quest walkthrough

1. Walk northeast to the elder and press `E` to accept the relic quest; press `E` again to close dialogue.
2. Travel west across the star mosaic to the floating turquoise relic and press `E` to add it to the inventory.
3. Cross to the northeast training yard and use `Space` or left mouse while near the warden. Do not linger in range:
   the warden retaliates once per second.
4. Return to the elder and press `E` to complete the quest and claim 50 gold plus 100 experience.
5. Use `F5`, move or restart, and then use `F9` to verify the bounded demo save slot.

In the original layout the center HUD card changes from elder to relic, warden, return-scroll, and completion art. The left card tints with
health, and the right card changes when a save slot exists, so every major state transition has visible feedback.

## Village layout

The elder wears purple and the training warden carries a hammer. The second guard beside the market wears teal
and carries a spear. Only the hammer bearer takes part in the quest. Follow the central road toward the windmill
to explore the village. The camera moves above nearby obstacles and eases back to the opening angle in the clear.

The `Ciderwake Orchard`, `Ciderwake Bakery` and `Ciderwake Inn` entities own static scenery groups.
Their names bind the local bounds in `VillageLandmarks.h`. Earlier scenes with standalone houses
retain their original movement area. If a previous save places the hero inside a new prop, loading
restores the quest and inventory and places the hero at the plaza entrance.

The source checkout includes `Art/Blender/StarterTemplates/RPGStarter/README.md` with Blender and material
instructions. The installed template contains the runtime models and maps locally.

## License and assets

See the SparkEngine root license and package provenance files.

## Showcase tour

Press **F2** to visit Market Quarter, Relic Garden, and Watch Court in order.
The fourth press resumes the regular camera and simulation. The active pair of display props is removed on each cut and when the tour ends.
Use `GetShowcase()` for the authored poses and atmosphere, and `GetShowcaseView()` and `GetShowcaseSeconds()`
to inspect the active shot and its elapsed time.

For the optional shared badge and entry cue, run
`python tools/pbr/stage_showcase.py RPGStarter <new-project-directory>` from the engine checkout.
Build the new copy against SDK 17. The source template can run the tour without the shared media.

## Runtime asset sheet

`Assets/rpg_runtime_sheet.png` supplies the journal icon and original HUD sprites. `Assets/runtime_sheet.json` gives
nine stable, named 418x418 source rectangles with transparent gutters. See `Assets/README.md` for the Applebell source and re-export instructions. The larger atlas remains concept and reference
art; additional sheet consumers should use the descriptor rather than guessing coordinates.
