# FPSStarter

A first-person training-range game module with source paths for movement, mouse capture, hitscan combat, a damageable target, HUD state, reloads, and a repeatable round loop.

> **stable-v1 support boundary:** [`stable-v1`](../../docs/site/readiness.json) is blocked and uncertified; its exact host is Windows 11 x64. FPSStarter is source and deterministic test-fixture evidence, not stable-v1 certification. Its CMake project builds a shared game module, not a bundled host executable.

This installed-SDK example keeps its combat rules deterministic and observable through public accessors. When a compatible host supplies an ECS world, the module tries `Startup.sparkscene` and then `Scenes/Arena.sparkscene`, appends the arena's named entities, and removes only its owned entities on unload. Its source includes input, camera, HUD, and render adapters, but the focused evidence is deterministic/headless module testing rather than a certified launched game. The Breakwater 07 harbor range has one red scoring case, five directional lane markers, cover, equipment racks and a walkable loading bay. The perimeter clears the 24-unit player-center movement limit.

## Configure and build

```powershell
cmake -S . -B build -DSparkEngine_DIR="<sdk>/lib/cmake/SparkEngine"
cmake --build build --config RelWithDebInfo
```

This CMake target produces `FPSStarter.dll` on Windows. `spark.modules.json` declares that module for a separately supplied compatible SparkEngine host; the template itself does not build or bundle a host executable. `spark package` can stage an engine host, generate `LaunchGame.cmd`, and copy `Scenes/Arena.sparkscene` to `Startup.sparkscene`. The CLI fixture verifies that assembly using fabricated module/host files and a mocked subprocess, so it is not live package-execution evidence.

## Module input mappings

These mappings apply when a compatible host supplies the input and graphics adapters:

- `W`, `A`, `S`, `D`: move with normalized, frame-rate-independent planar acceleration and ground friction
- `Space`: jump with coyote-time and landing jump-buffer support
- Mouse: first-person yaw and pitch
- Left mouse: recapture the mouse when released; subsequent presses fire with dynamic spread recovery and hit-confirm ticks, and shots damage the case only when the crosshair ray reaches it before a blocking shape
- `R`: reload
- `Enter`: reset the target, player, weapon, and round
- `Escape`: release the mouse

The module uses `TemplateRuntimeScene` and `Spark::ModuleLog` rather than duplicating reflected scene append logic or private logging macros. The native HUD uses a camera-relative target card at the upper left and a magazine card below the rifle at the lower right. Each shot spends one of eight slots. A hit removes one of four target segments. The cards show reload, empty and reset prompts without a font dependency. An ImGui host supplies theme accents, reserve ammunition, hit feedback and a controls legend. The starter uses a kinematic controller. It reads movement speed from `CharacterControllerComponent` and uses the authored 0.30 m radius plus 0.08 m skin in its local sweep.

## Deterministic behavior checkpoints

`Tests/TestTemplatesCompile.cpp` covers the combat loop, reload timing, control math, scene-contract fallback, mouse-capture transitions, and headless entity ownership. The following are intended host-level checks, not recorded live-play or packaged-host results:

1. The initial view faces the red center case. Check that the amber chevrons do not score and that the scene has no missing-material placeholders.
2. Four crosshair hits destroy the 100-health target and drain the target-health bar in 25-point steps.
3. Eight emitted shots empty the magazine; `R` transfers ammunition from the 24-round reserve after the reload delay.
4. `Escape`, then left mouse, recaptures input without firing that same press. `Enter` restores the target, ammunition, and spawn pose.

### Movement and sightlines

`Source/BreakwaterRange.h` binds the named static props at load time. A swept disk slides along their oriented footprints, and the active scoring case blocks movement until destroyed. Walking onto the gantry landing raises the player by 16 cm. The round loop resets the case and the floor height. Separate box approximations for hitscan preserve gaps under the lane signs and the open gantry passage. These simplified hulls omit fine details such as bevels, antennae and shelf hardware.

The **Breakwater 07** mesh marks the arena that uses the static collision layout.
The sample assumes upright static props, a horizontal base plane and the supplied jump parameters. Rebind the static layout if moving props after loading. When editing the meshes, update their local hulls and regenerate the deck's static contact shading. The center case alone uses a live transform with a grounded, axis-aligned damage volume.

## License and assets

See the SparkEngine root license. `Assets/README.md` and `Assets/manifest.json` record the repository-original model and sprite provenance; the template asset set declares no third-party content.

## Showcase tour

Press **F2** to visit Armory, Maintenance Bay, and Telemetry Station in order.
The fourth press resumes the regular camera and simulation. Each stop creates two props and removes the prior pair. Returning to gameplay removes the last pair.
Use `GetShowcase()` for the authored poses and atmosphere, and `GetShowcaseView()` and `GetShowcaseSeconds()`
to inspect the active shot and its elapsed time.

Staging the optional badge and entry cue keeps the Dry Dock floor and its lane markings. Run
`python tools/pbr/stage_showcase.py FPSStarter <new-project-directory>` from the engine checkout.
Build the new copy against SDK 17. The source template can run the tour without the shared media.

## Gull 07 training carbine

At the Breakwater range the sight, glove, slide and side cassette follow the gameplay camera.
The rear strip shows one lit window per round. It flashes amber on a hit and during reload.
The slide locks open after the last round. Press **R** to reseat the cassette.
The slide flashes as it cycles. The wrist turns before the cassette comes free, then
the cassette clicks home before the sights settle. The existing combat timers drive each
movement without changing where the shot lands.
The carbine and instruments hide on the F2 tour and return when you resume.

The sprite rifle remains available for older scenes, missing or empty OBJ and MTL files at load,
and viewports narrower than 5:4. Headless hosts skip the mesh kit. The carbine uses the arena's
0.10 m near plane and the player clearance in the starter collision layout. If you change those,
review the grip offset in `Source/BreakwaterCarbine.h` and HUD depth in `Source/BreakwaterHud.h`.

### Range spotter and sound

A twin-fan spotter banks over the gantry on a 9.6-second patrol in the graphical Breakwater arena.
The spotter uses session-owned primitives and has no collision or scoring volume. Its eye turns
amber when the case flashes on a hit and stays amber after the final hit. The F2 tour pauses
the flight. Enter restarts it.

With an audio service, the module loads optional project files from `Assets/Audio/Showcase/`.
Each accepted shot plays `shot.wav` once, including misses. Each reload start plays `reload.wav`
once. Either file may be absent. The module releases its own loaded cues on unload.

## Runtime asset sheet

`Assets/fps_starter_runtime_sheet.png` supplies the crosshair, fallback rifle and reload sprites. `Assets/runtime_sheet.json` records the 3x3 grid of padded 418x418 cells. The separate `Assets/Textures/Breakwater/range_hud.png` holds the gauge lettering, symbols and segment masks. The layout uses the arena's 68-degree vertical field of view. If you change that lens, update the projection in `Source/BreakwaterHud.h` too. The larger atlas remains concept and reference art.
