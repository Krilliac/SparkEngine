# SparkGame

SparkGame is the base showcase module. For release purposes, it is not a game. Its optional calibration
puzzle demonstrates how a module reaches engine subsystems through `Spark::IEngineContext`.

**Release classification:** experimental showcase, outside the stable-v1 release profile
(`tools/module-evidence/manifest.json`). Completing and repositioning it is tracked under MOD-300.

## What runs

`SparkGameDefaultModule` (`Source/Core/Main.cpp`) registers the base game-state validation rules and owns a
`GameplayShowcase` (`Source/Core/GameplayShowcase.cpp`), which on load:

- subscribes to damage, kill, and weather events on the engine `EventBus`;
- configures the time-of-day cycle and cycles weather types on a timer;
- registers a `TagComponent` save serializer (only when the engine has not already registered one) and spawns
  three ECS entities with transform, health, and tag components.
- schedules the `SparkGame.ShowcaseLifecycle` coroutine on the host's scheduler
  (`IEngineContext::GetCoroutineScheduler()`): it spawns a `CoroutineTarget` entity, waits 3 s, deals 25 damage
  and publishes an `EntityDamagedEvent`, waits 2 s, then heals the target back to 100 HP. `showcase_status` reports
  the step reached on its `Coroutine sequence:` line. If a step loses its target the sequence is cancelled and the
  line keeps the first failure (`failed: ...`). A host without a scheduler gets a logged warning and the line reads
  `unavailable (host exposes no CoroutineScheduler)`.
- loads the English and French showcase string tables (`Assets/Localization/SparkGame/showcase_en.json`,
  `showcase_fr.json`) into the host's `LocalizationSystem` (`IEngineContext::GetLocalization()`), after checking
  that both files parse and define every key `Source/Core/ShowcaseLocalization.h` lists; one bad table loads
  neither. Every `showcase_status` label is looked up in the host's current language (`showcase_language en|fr`
  switches it). A host without a `LocalizationSystem`, or tables that fail the check, leaves the labels in English
  and logs a warning.
- places the Engine Showcase exhibit: four `MeshRenderer` props (`display_pedestal`, `info_signpost`,
  `supply_crate`, `light_pylon` from `Assets/Models/Showcase/Kit/`) in the Sun Court. Stage meshes and
  the showcase camera use a separate save tag. A headless host skips the court and camera.

## Meridian

Select **Begin calibration** to play the three charts. Moon advances Moon and Sun, Sun advances Sun and
Star, and Star advances Star and Moon. Each dial wraps from 5 to 0. Line up all three with the brass
chevrons at 0 to light the trophy. **Hint** suggests one move on a shortest route. The small front dial
shows the current chart. **Orbit camera** follows the selected keeper. Clear it to return to the gallery.

The inspector retains the weather, time, save, coroutine, health and spawn controls. A defeated keeper
pauses calibration until healed. Quickload restores the four physical hands, including a solved chart.
Saves from before Meridian retain their existing scenery and lack the calibration controls.

## Assets

The [Meridian source kit](../../Art/Blender/SparkGame/Meridian/README.md) contains the new actors, dials,
pavilion, sky and map. The gallery uses these alongside the original engine exhibit.

The exhibit props are an original Blender 4.0.2 kit: `tools/blender/author_showcase_kit.py` (built on
`tools/blender/spark_kit.py`) writes the editable source `Art/Blender/SparkGame/showcase_kit.blend`, the OBJ/MTL
exports (each prop also has `_lod1` and `_collision` variants) and `Art/Blender/SparkGame/provenance.json`.
Colours come from the MTL base colours (graphite, brushed steel, porcelain, one Spark-amber accent); there are no
textures. `Art/Blender/SparkGame/preview.png` is a Workbench render of the kit.

```sh
PYTHONHOME=/usr xvfb-run -a blender -b --factory-startup --python-exit-code 1 \
  --python tools/blender/author_showcase_kit.py -- --repo .
python3 tools/blender/validate_kit.py Art/Blender/SparkGame/provenance.json
```

`xvfb-run` is only needed for the preview render on a host without an EGL/GPU context. Every mesh, material and string-table
path the source names is recorded in `asset-references.json`; the string tables are repository-authored.

Console commands: `showcase_status`, `showcase_outcome`, `showcase_weather`, `showcase_save`, `showcase_load`,
`showcase_spawn`, `showcase_exhibit`, and `showcase_language`.

Headless sessions start with gameplay actors only. Use `showcase_exhibit` to place the four original kit
props in the world without the Meridian court or camera. Repeating the command keeps the same props.
The `showcase_outcome` query leaves the world unchanged.

`showcase_outcome` prints the showcase's result as one line: `SPARK_SHOWCASE_OUTCOME stage=<coroutine stage>
target_hp=<n> damage_events=<n> kill_events=<n> weather_changes=<n> weather=<name> hour=<h> exhibit=<placed>/<resolved>
spawned=<n>`. `exhibit` counts the placed props and those whose mesh file exists relative to the working directory,
where the asset pipeline opens it. Spaces in the stage become `_`, and `target_hp`/`hour` read `n/a` when there is no
coroutine target or no TimeOfDaySystem. Nothing in it is random; only `hour` follows the host's frame time.
`OnUnload()` removes the module's validation rules and tears the showcase down before the library is unmapped.
Teardown stops the lifecycle coroutine first; `StopCoroutine()` outside a scheduler tick destroys it immediately, so
no step callable that lives in this image is left in the scheduler.

## Known limitations

- The calibration controls and `showcase_status` labels support English and French. Status values (coroutine stage, weather names, clock) and
  other console output stay in English. Loading replaces any `en`/`fr` table the host already had, which is the
  documented contract for the one game module a process loads.
- The module has no networking. The exhibit props are placed but not yet reviewed in a rendered run, and the
  `_lod1`/`_collision` variants are exported but not used by the module.
- Still outstanding under MOD-300: rendered showcase output (`OnRender`) and exact-state quickload evidence. The
  packaged smoke below runs on Linux only; there is no Windows lane for it.

## Tests

`SparkGameShowcase_*` (`Tests/TestSparkGameShowcase.cpp`) loads the built SparkGame image through
`ModuleManager` with a host context that supplies a real `World`, `EventBus`, and the engine `CoroutineScheduler`,
then steps the scheduler with a fixed 1/64 s delta. The tests cover the full spawn, damage, and heal sequence;
stopping and destroying the coroutine at shutdown before unload; cancelling the sequence when its target is lost;
and the missing-scheduler warning. `SparkGameShowcase_StatusIsLocalized` gives the host a `LocalizationSystem` and
checks that `showcase_language fr` relabels `showcase_status`. They are registered on Linux only (the test loads the
`.so`); there is no Windows lane for them yet.

`SparkGameShowcase_OutcomeIsDeterministic` loads the image three times, each with a fresh `World`, `EventBus`,
`WeatherSystem` and the engine `TimeOfDaySystem`, and steps the module, scheduler, weather and time of day together
for 40 s of simulated time: twice at 1/64 s and once at 1/60 s. All three `showcase_outcome` lines must equal
`stage=complete target_hp=100 damage_events=1 kill_events=0 weather_changes=1 weather=Rain hour=8.67 exhibit=4/4
spawned=4`, with the source root as working directory.

`SparkGameShowcase_Localization*` (`Tests/TestMOD300ShowcaseLocalizationReal.cpp`, every platform) links
`ShowcaseLocalization.cpp` directly: both shipped tables load and resolve every key, and a table with a missing key
or a missing file is rejected without changing the loaded languages.

`SparkGameShowcase_PackagedSmoke` (Linux headless) installs the build's runtime and samples components into a
fresh prefix and runs the installed `SparkEngine` with the installed `libSparkGame.so` from the installed `bin`
directory, in an empty environment with its own HOME/XDG roots, through
`Tests/PackageSmoke/RunInstalledModuleObjective.cmake` and `Tests/PackageSmoke/ModuleObjectives/SparkGame.cmake`:
`showcase_status`, `showcase_spawn PackagedProbe`, `showcase_language fr`, `showcase_status`. It requires a clean
NullRHI lifecycle, `Language set to fr`, a French status (`Langue: fr`) whose spawned count is exactly one higher,
and no output naming the source or build tree. The installed tree carries `Assets/Localization`, which the build's
post-build copy and the runtime install both include; the showcase loads it relative to the working directory.
Phases `runA` and `runB` each request `showcase_exhibit` at 1 s and print `showcase_outcome` at 7 s.
Each fresh process must report a complete
coroutine sequence (`target_hp=100 damage_events=1`) and `exhibit=4/4` from the installed meshes, and runB's line must
equal runA's apart from `hour`, which follows wall-clock-paced frames. The headless package host registers no
`WeatherSystem` or `TimeOfDaySystem`, so those runs report `weather=n/a hour=n/a`. The packaged run does not check what
is drawn.

`ModuleABI_AllValidationRuleOwnersReleaseCallbacksBeforeUnload` (`Tests/TestModuleABI.cpp`) checks that
`OnUnload()` releases the validation rules this module registers.
