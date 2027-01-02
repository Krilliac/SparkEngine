# PlatformerKit

Run the Windpost Reach mail route as Pip, a red panda courier. Follow the gold arrows over the viaduct,
collect three sun medals and reach the matching crest on the gate. The lantern on the second ledge
marks the checkpoint. The wooded islands and balloons sit behind the playable lane.

The opening view pulls back as the balloons drift above the route. Sprint to widen the view.
Listen for the higher spring sound on a double jump and the paired heel taps on landing.
The optional one-shot sounds live in `Assets/Audio/Showcase`. Live audio requires Windows.

The installed-SDK module exposes deterministic movement physics, jump/double-jump, three collectibles, hazard/lives,
checkpoint, finish, and restart behavior through public accessors. Its shared runtime bridge loads the authored scene and
adds a sheet-backed status HUD while keeping the same headless rules for tests.

## Cloudrail

Watch the three sockets on the winged ticket. Each medal lights a matching seal above the
exit. A teal landing ring follows the ledge beneath Pip. Over the thorns it changes into
a red warning. Jump twice to spread the courier wings. The checkpoint lantern gains a halo
when active. The mail train, mill sails and depot all sit behind the running lane.

The `Cloudrail Signal` light opts the stock level into this graphical set. Keep both named
boot pivots and the original unrotated Player dimensions of 0.8 by 1.6 by 0.8 metres. Older
scenes, headless sessions and incomplete kits use the original single body. Rename the signal
back to `Cool Course Light` to use a custom character. The winged ticket uses the stock
44-degree vertical field of view and 0.10 metre near plane.

## Configure and build

```powershell
cmake -S . -B build -DSparkEngine_DIR="<sdk>/lib/cmake/SparkEngine"
cmake --build build --config RelWithDebInfo
```

Load `PlatformerKit.dll` through `spark.modules.json`; the scene is `Scenes/Level01.sparkscene`.

## Controls

- `A` / `D` -- move left or right
- Hold `Shift` -- sprint (useful for the long jump after the hazard)
- `Space` -- jump, then press again for the double jump. After walking off a ledge, the first jump
  stays available for 120 ms. An extra press within 100 ms of landing carries into the next takeoff.
- `R` -- restart the level, including coins, lives, checkpoint, and timer

Coins, the checkpoint, hazards, and the exit activate on contact. The exit completes the level only after all three
coins are collected. The camera follows the player while authored platform heights and trigger volumes remain the source
of truth for gameplay placement.

## Expected run and extension seams

The first frame should show the runner at the left edge of a readable obstacle course, with the coin objective in the
camera-relative HUD. Coins spin in place, the checkpoint becomes the current HUD objective when reached, and the finish
gate brightens only after the three coins are collected. Falling below the course or touching the spike strip consumes a
life and respawns at the latest checkpoint.

Edit `Scenes/Level01.sparkscene` to move the two named platforms and trigger models; the module derives collision surfaces
and trigger extents from those transforms. Keep the stable entity names documented in `Config/experience.json` when
replacing art. The public state and interaction methods remain deterministic for automated rules tests.

`Config/experience.json` is copied into packaged builds and records the objective, controls, stable scene contract, and
live acceptance checks for editor automation or downstream projects.

## License and assets

See the SparkEngine root license and package provenance files.

## Showcase tour

Press **F2** to visit Starting Overlook, Summit Rest, and Finish Celebration in order.
The fourth press resumes the regular camera and simulation. Each cut replaces the previous pair of props. Resuming removes the last pair.
Use `GetShowcase()` for the authored poses and atmosphere, and `GetShowcaseView()` and `GetShowcaseSeconds()`
to inspect the active shot and its elapsed time.

For the optional shared material, badge and entry cue, run
`python tools/pbr/stage_showcase.py PlatformerKit <new-project-directory>` from the engine checkout.
Build the new copy against SDK 17. The source template can run the tour without the shared media.

## Runtime asset sheet

`Assets/platformer_runtime_sheet.png` is consumed by the runtime status HUD. `Assets/runtime_sheet.json` gives nine
stable, named 418x418 source rectangles with transparent gutters. The larger atlas remains concept and reference art;
additional sheet consumers should use the descriptor rather than guessing coordinates.
