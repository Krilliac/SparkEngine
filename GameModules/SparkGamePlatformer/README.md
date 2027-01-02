# SparkGamePlatformer

SparkGamePlatformer is a prototype of platformer systems: levels, a player controller with unlockable
abilities, checkpoints, collectibles, hazards, and a camera system.

**Release classification:** experimental prototype, outside the stable-v1 release profile
(`tools/module-evidence/manifest.json`). Finishing it as a complete level slice is tracked under MOD-340.

## What runs

`Source/Core/Main.cpp` creates the level, checkpoint, player-controller, collectible, hazard, camera, and
engine-bridge systems on load. Its `OnUpdate`/`OnFixedUpdate` forward to `Source/Core/PlatformerLevelFlow`, which
owns the per-frame level orchestration: platform simulation, player physics, and wind in `StepFixed`; collection,
ability unlocks, checkpoint activation, hazard damage and knockback, and the goal test in `StepFrame`. The
`platformer_*` console commands inspect and drive the level and player
(`platformer_status`, `platformer_level`, `platformer_next`, `platformer_respawn`, `platformer_restart`, and
others). `plat_save` and `plat_load` save and restore progress through the engine bridge, and
`plat_replay_start`, `plat_replay_stop`, and `plat_ghost` record a run and toggle ghost playback.

`platformer_autoplay on|off` hands the player to `Source/Player/PlatformerRouteRunner`, an automated player for
the level 0 ("Green Hills") route. Each fixed step, before `PlatformerLevelFlow::StepFixed`, it reads only the
player's position and velocity and the level's platform boxes and writes only the controller's
`SetMovementInput`/`SetJumpInput`; the controller stops polling the keyboard while it drives. Its route constants
are authored for level 0, so it does nothing on any other level. `platformer_status` reports the level timer
(`Level time:`).

## Kestrel Quay

Run with Shift and A/D. Hold Space for height or release early for a shorter jump. A press just before
touchdown launches on landing. The small oval below the courier tracks solid ground and disappears over gaps.
The spring at x = 48 launches automatically. Collect arrow medals to unlock double jump, dash (E) and ground
pound (Ctrl). R returns to the last checkpoint. Expand **Controls & telemetry** for the movement instruments,
level controls and subsystem diagnostics.

`PlatformerLevelFlow` places the courier, hip-pivoted boots, landing cue, distant coast and deck trim in
the same live-world session as the Blender kit. `floating_platform` and `spring_pad` retain their collision
footprints. Trim follows moving, falling and disappearing platforms. The goal checks feet against the gate's
height and radius. A separate host camera takes priority over the module's side view.

`PlatformerHazardSystem` places spike tiles, the lava pool, crusher, saw, updraft, launcher, shots and timed
beam from the simulation. `PlatformerCollectibleSystem` associates each token with its existing progress ID.
The original kit is in `Assets/Models/Platformer/Kit`. The new low-poly props in `Assets/Models/Platformer/Quay`
are built with Blender from `Art/Blender/SparkGamePlatformer/Quay/author_platformer_quay.py` and recorded in
`Art/Blender/SparkGamePlatformer/Quay/provenance.json`. Run Blender 5.2.1 LTS from the repository root with
`--background --factory-startup -t 2 --python Art/Blender/SparkGamePlatformer/Quay/author_platformer_quay.py -- --out <scratch>`
to generate editable source, OBJ/MTL files and offline camera studies. The editable scene is also in
`Art/Blender/SparkGamePlatformer/Quay/Quay.blend`. Add `--export-only` for geometry only.
The studies approximate the basic material path. Verify the live HUD and framing in SparkEngine.

`PlatformerEngineSystems` registers five generated WAV music cues in `Assets/Audio/Platformer/Music`.
`asset-references.json` lists the module's asset references.

## Progress persistence

`PlatformerEngineSystems::SaveProgress` writes the ECS world through `SaveSystem` together with one custom-state
entry, `SparkGamePlatformer.progress.v1`, encoded by `Source/Core/PlatformerProgress`. The entry holds every
level's progress (completed, unlocked, stars, best time as exact float bits, best deaths, secret found), the ids of
collected items plus the coin/gem/star/key counters, the activated checkpoints and the respawn checkpoint, and the
player's lives and unlocked abilities. The autosave (every 60 s) uses the same path.
The module detaches its generated props while writing a slot and rebuilds them from simulation afterward.
The host's entities stay in the snapshot.

**Older graphical saves.** A slot written before Kestrel Quay can restore static scenery and a main camera
without its original ownership information. The camera can stay fixed while the player moves. The module
respects host cameras, even one named `Platformer_MainCamera`. Saving that restored world again can carry the
fixed camera into another slot.

Keep the old slot for its progress. Back up an old autosave before launching, since autosave runs every 60 seconds.
For a fresh follow camera, start a new session without loading the old world, then use `plat_save quay_fresh`
with an unused slot name. Continue with `plat_load quay_fresh` in later sessions. A fresh slot starts new progress.

`LoadProgress` decodes the entry and validates it against the live systems inside the `SaveSystem` validator
callback, before the world restore commits. The decoder rejects another format version, input over 32 KiB,
truncation, trailing data, and out-of-range values; validation rejects a different level count, unknown
collectible or checkpoint ids, and unlocks or ratings the saved stars cannot explain. A rejected slot leaves the
world and every gameplay system unchanged. Collectible and checkpoint ids come from a fixed build order, so a save
maps to the same items only within builds that place the same items; changing placement requires a new key.

## Packaged run

`PlatformerCompletionPackage_Level0ThreeMinutes` (registered with `-DSPARK_ENABLE_MODULE_PACKAGE_RUNS=ON`, run with `ctest -L module-package-run`; it installs the runtime and samples components and drives the installed `SparkEngine` and module headless on NullRHI through `Tests/PackageSmoke/RunInstalledModuleObjective.cmake` and `Tests/PackageSmoke/ModuleObjectives/SparkGamePlatformer.cmake`).
It reloads level 0, turns on `platformer_autoplay`, and at 180 s of real loop time requires `Green Hills (11
platforms) [DONE]`, three activated checkpoints, and a level timer of at most 180 s, with every command accepted
and a clean NullRHI lifecycle. It is a local opt-in run; there is no hosted CI lane for it.

## Known limitations

- The level 0 packaged run is opt-in. Later levels still use the demo hazard and pickup coordinates.
  Some optional items are outside the side-scrolling route, including the extra life at z = 5.
  Save IDs and the existing demo coordinates are unchanged.
- Localization resources are missing. `PlatformerEngineSystems::SetupLocalization()` loads
  `Data/Localization/platformer_en.json`, `_fr`, `_de`, and `_ja`, and then logs that four languages loaded, but
  none of those files exists anywhere in the repository.
- The module has no networking.

## Tests

`Wave16Platformer_*` exercises the production controller, bounded finish trigger, live-world visual ownership,
marker visibility, pickup restoration and changing hazard bounds with the ImGui-enabled SparkTests target.

`Tests/TestGameModulePlatformerARPG.cpp` (`Platformer_*`) compiles the module's real player-controller,
checkpoint, and engine-bridge sources into SparkTests and covers checkpoints, player damage and respawn,
deterministic movement, jump buffering, and dash.

`Tests/TestMOD340PlatformerCompletionReal.cpp` (`PlatformerCompletion_*`) additionally compiles the level,
collectible, hazard, and `PlatformerLevelFlow` sources. It covers platform collision, the kill plane, automatic
checkpoint restart, and bouncy-pad launches, and it drives `PlatformerLevelFlow` with the production
`PlatformerRouteRunner`, which completes level 0 inside a 180-second simulated budget, including one run that dies to hazards at
the second checkpoint and restarts there. This is in-process evidence at 60 Hz, not a packaged run.

`Tests/TestMOD340PlatformerProgressReal.cpp` (also `PlatformerCompletion_*`) saves earned progress through the
real `SaveSystem` into a temporary directory, loads it into freshly built systems, and compares every field; it
also shows malformed, incompatible, and inconsistent entries are rejected without changing anything.

Both families are registered from `module.json` as exact-count CTests
(`ModuleManifest_SparkGamePlatformer_Platformer` and `ModuleManifest_SparkGamePlatformer_PlatformerCompletion`).
