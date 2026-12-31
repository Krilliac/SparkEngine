# ThirdPersonStarter

A third-person wayfinding module example with camera-relative movement, sprinting, orbit and reset controls, a crystal objective, and a portal goal.

> **stable-v1 support boundary:** [`stable-v1`](../../docs/site/readiness.json) is blocked and uncertified; its exact host is Windows 11 x64. ThirdPersonStarter is an outside-profile example, not stable-v1 release evidence. Its CMake project builds a shared game module, not a bundled host executable, and no current fixture proves a live packaged run.

This installed-SDK example keeps movement, jump, orbit-camera, pickup, goal, and reset rules in a public deterministic state API. When a compatible host supplies the required context, its source adapter loads named entities from `Startup.sparkscene` or `Scenes/Adventure.sparkscene`, updates their transforms and HUD state, and calls the template runtime's render entry point. Focused tests exercise the state rules and a headless ECS scene; they do not establish rendered output or a packaged host launch.

## Configure and build

```powershell
cmake -S . -B build -DSparkEngine_DIR="<sdk>/lib/cmake/SparkEngine"
cmake --build build --config RelWithDebInfo
```

This CMake target produces `ThirdPersonStarter.dll` on Windows. `spark.modules.json` declares that module for a separately supplied compatible SparkEngine host; the template does not produce a game executable or launcher. The generic CLI packaging fixture copies the declared default scene to `Startup.sparkscene` and preserves `Assets`, `Scenes`, and `Config`, but it uses fabricated module/host files and mocks process execution.

## Module input mappings

These mappings describe the source adapter and require a compatible host's input/runtime context:

- `W`, `A`, `S`, `D`: normalized movement relative to the current orbit camera
- Hold `Shift`: sprint
- `Space`: jump
- Hold right mouse and move: orbit the follow camera
- `Z` / `X`: zoom in / out
- `C`: reset only the follow camera to its scene-authored orbit
- `E`: collect the nearby pickup or activate the goal
- `R`: reset the adventure to its scene-authored spawn state

The source adapter changes the camera-relative objective HUD from crystal to portal to completion cells as the deterministic adventure state progresses. That wiring is not pixel-level playtest evidence.

## Intended behavior and extension seams

The authored scene places surveyor Iona, a raised amber crystal and the iris portal on Mistral Crossing. The source
updates crystal and portal transforms and, when the compatible input path is active, `E` advances the objective from
pickup to goal. After the goal transition, the source keeps the portal entity visible. These are code/scene expectations;
the current evidence does not include a recorded live-host visual acceptance run.

The named player, pickup, goal, and camera transforms in `Scenes/Adventure.sparkscene` are the authoring contract: moving
them changes spawn, interaction locations, and the initial orbit without editing C++. `Config/experience.json` records
those fixed names and intended acceptance metadata. Package assembly copies that file, but the metadata is not proof that
the checks ran or passed.

## Reading the route

Follow the gold line toward the floating amber crystal. The smaller blue lanterns mark the side paths.
Walk up to the amber and press **E**, then continue to the iris and press **E** again. The compass rose
under the crystal and the diamond at the centre of the iris mark the two stops.

The walking area extends 20 metres either side of the origin. The crystal blocks movement until collected.
The portal, surveyors, route markers and two stone archives have solid footprints. The follow camera lifts
and retracts near obstructions. The requested orbit remains available when the view clears.
Jumping does not disable the horizontal collision bounds. When replacing models, update the local half-extents
in `Source/MistralTerrace.h` to match the new geometry.

The source checkout contains `Art/Blender/StarterTemplates/ThirdPersonStarter/README.md` with the Blender
master and re-export instructions. The installed project carries its own models and maps.

## License and assets

See the SparkEngine root license and the package asset provenance files.

## Showcase tour

Press **F2** to visit Waystation, Trail Shelter, and Ridge Shrine in order.
The fourth press resumes the regular camera and simulation. Each shot replaces its pair of temporary props. Returning to gameplay removes the last pair.
Use `GetShowcase()` for the authored poses and atmosphere, and `GetShowcaseView()` and `GetShowcaseSeconds()`
to inspect the active shot and its elapsed time.

For the optional shared badge and entry cue, run
`python tools/pbr/stage_showcase.py ThirdPersonStarter <new-project-directory>` from the engine checkout.
Build the new copy against SDK 17. The source template can run the tour without the shared media.

## Runtime asset sheet

`Assets/third_person_runtime_sheet.png` is the normalized 3x3 sprite sheet referenced by the module's objective-HUD setup. `Assets/runtime_sheet.json` gives nine fixed, named 418x418 source rectangles with transparent gutters. The larger atlas remains concept and reference art; sheet consumers should use the descriptor rather than guessing coordinates.

## Following the wind

Look for the warm arrows along the meridian. Iona's red compass needle points toward the active
objective relative to her heading. Approach the floating amber, press E and follow the cyan
lights to the iris. Press E again in reach to salute. Hold Shift to lengthen the stride or
jump to see the boots tuck. The survey sloop rides the wind above two distant beacon islands.

Eight compass points orbit the amber. Collect it and watch the points arc toward the iris in
sequence. They spread out once when Iona salutes. The wind lifts her pennant as the Kestrel
banks over the crossing. On landing her knees flex while her boots stay planted. The F2
tour pauses these movements and R rewinds them with the adventure.

With audio enabled, a successful jump plays `Assets/Audio/Showcase/leap.wav`. Collecting the
amber and completing the crossing play `Assets/Audio/Showcase/beacon.wav` at different pitches.
Both files are optional and resolved from the project directory. Missing cues leave the
visual responses and controls available.

The graphical session builds the articulated courier and scenery from `Assets/Models/Mistral/Flight`
when the scene includes the `Mistral Wind Rose` light. The original Player still drives collisions,
the orbit and movement. Its single mesh is the fallback in the editor, in a headless session,
or when a model pair is missing. Rename the marker back to `Trail Light` to use a custom Player
without the courier set. The islets, flower drifts and sloop are decorative and add no obstacles.
