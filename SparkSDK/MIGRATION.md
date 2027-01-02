# SparkEngine SDK migration notes

The SDK ABI is an exact-match contract. `SPARK_SDK_VERSION` is defined in
`include/Spark/Version.h`; a module built against another ABI version must be
rebuilt against the installed SDK before loading. There is no N-1 module load
or automatic ABI migration.

## Current version: SDK ABI v17

Rebuild the host, modules and sidecars together. All 99 `IEngineContext` slots
retain their v16 order. Use `<Spark/...>` headers for utilities, JSON and area
networking. Native bridges now expose filtered physics, basic rendering, mouse
input, server lifecycles, and host services. Release handles and unregister
commands with the same owner before unload. Drain database callbacks before
unloading their module. Custom components must be trivially copyable, use a
stable key and size, and fit within `std::max_align_t` alignment. Their pointers
expire on removal, entity destruction or world teardown.

## Previous version: SDK ABI v16

Rebuild the host, modules and sidecars together. All 99 `IEngineContext` slots
and the first 43 `ITemplateSceneService` slots retain their v15 order. Scene
service implementations must provide ten additional methods for time, weather,
audio cues, area streaming and origin rebasing. The seven new built-in state
rules use values 3 through 9. Native modules can use `NativePhysics` and
`NativeDiagnostics` for engine-owned bodies, vehicles and gameplay services.
Stop callbacks and release owned handles before unloading a module.

## Previous version: SDK ABI v15

Rebuild the host, every module and the matching sidecars together. All 99
`IEngineContext` virtual slots retain their v13–v14 order. `ITemplateSceneService`
appends 11 live-world gameplay-host slots (`OpenLiveWorldSession`,
`CreateMeshProp`, `SetMeshPropAsset`, `SetEntityColorTint`, `CreateMainCamera`,
`DestroyOwnedEntity`, `AddBuiltinStateRule`, `SetTimeOfDay`,
`ConfigureSaveSystem`, `StopReplayPlayback`, and `LoadLocalizationLanguage`)
plus `BuiltinStateRuleKind`. `SparkGameRTS` and `SparkGamePlatformer` join
`SparkGameFPS` and all nine starter templates on pure `SparkPublicSDK`
(`COMPONENTS GameModules`) with zero private `SparkEngine/Source` or
`ThirdParty` include paths. The module descriptor remains at version 1 and 64
bytes, the runtime ABI remains at 1, and save and network formats are unchanged.

## Previous version: SDK ABI v14

Rebuild the host, every module and the matching sidecars together. All 99
`IEngineContext` virtual slots retain their v13 order. `ITemplateSceneService`
appends 14 gameplay, visual-state, project-root and input slots, and
`Spark/TemplateHud.h` publishes header-only ImGui overlay helpers over
`Spark/UiTheme.h`. All nine starter templates (`EmptyProject`, `Blank3D`,
`FPSStarter`, `MMOStarter`, `MultiplayerArena`, `PlatformerKit`, `RPGStarter`,
`ThirdPersonStarter`, and `TopDownStarter`) now build purely against the
public `GameModules` CMake component with zero private `SparkEngine` or
`ThirdParty` include paths. The module descriptor remains at version 1 and 64
bytes, the runtime ABI remains at 1, and save and network formats are unchanged.

## Previous version: SDK ABI v13

Rebuild the host, every module and the matching sidecars together. The first
98 context slots retain their order. Slot 99 adds `GetTemplateSceneService()`.
The module descriptor remains at version 1 and 64 bytes. The runtime ABI
remains at 1. Save and network formats are unchanged.

EmptyProject now uses `Spark/ITemplateSceneService.h` through the public
`GameModules` CMake component. Remove private include paths when migrating
a similar template. Check the borrowed service for null, open a session,
load a camera scene and close the session on failure or unload. Keep hot
reload disabled while retaining scene handles.

## Previous version: SDK ABI v12

Rebuild the host and all modules together, including their ABI sidecars.
The first 92 context slots retain their order. The six new optional getters
bring the total to 98. The descriptor stays at version 1 and 64 bytes, and
the runtime ABI stays at 1. Save data and network message formats are unchanged.

Use the services documented in [the API reference](API-REFERENCE.md) for
save/load, music, dialogue, destruction, replay and sequences. Keep the
service lookup on the game thread and check for an unavailable service.
Register dialogue and sequences with value data so that the engine owns the
result even after the calling module unloads.

The public native headers now include the camera, scenes, game-thread
diagnostics, input, graphics, physics and network access. Behavior trees
and client prediction are available to header-only consumers. On Windows,
rebuild all game modules with `spark_add_game_module` and deploy the matching
`SparkRuntime.dll` next to the player. The helper selects the shared runtime
and sets `SPARK_SHARED_RUNTIME` so new modules use the same context, console
and detector as the player. Rebuild even older SDK 12 binaries linked to a
static engine. The SDK number alone does not identify the linkage model.
See [the README](README.md) for the archive-free install.

## Previous version: SDK ABI v11

Version 11 publishes the production `GameObject`, `Model`, primitive actor,
`Mesh`, `Vertex`, and `MeshSubmesh` declarations through `Spark/` headers. Their
native layouts and existing actor virtual slots are preserved. The checked SDK
surface now includes the actor contract; rebuild every module and regenerate its
sidecar for SDK11. SDK10 modules remain incompatible with an SDK11 host under the
existing exact-match policy.

Use `Spark/GameObject.h` and the named public actor headers instead of the
private `Game/` headers. `Spark/Mesh.h` includes the real native vertex and
submesh value types. The validating `Vertex` constructor is implemented by the
engine library, with its existing debug assertion behavior. Link the matching
installed library through the SDK's exported CMake targets.

`IEngineContext` had 92 virtual slots in v11. This release made the actor header
closure public. The full FPS module still required private headers at v11.
Earlier SDK10 qualification results continue to describe their original binaries.

## Previous version: SDK ABI v10

Version 10 appends `IEngineContext::GetWeatherService()` and adds the public
`Spark/IWeatherService.h` interface with explicit `WeatherPreset` values.
Rebuild every module against SDK10 and regenerate its sidecar; SDK9 modules
are rejected before loading. Do not edit a sidecar to disguise an old binary.

Use the borrowed service on the game thread for weather commands. Check for
a null getter and a false command result. The service is host-owned; accepted
commands start a transition rather than reporting its completion. The old
private `GetWeather()` getters remain in their original slots for migration;
new module code should use the public command interface.

The descriptor stays version1/64 bytes and runtime ABI1. This SDK bump does
not change the separate plugin ABI or enable N-1 module loading. Prior SDK9
qualification evidence remains attached to its original binaries.

## Previous version: SDK ABI v9

Version 9 appended `IEngineContext::GetStateValidation()` and the public
`IStateValidation` interface. Modules that used the engine's private
`Utils/InvalidStateDetector.h` must include the SDK interface and register
their rules through `IEngineContext::GetStateValidation()` instead.

The version history in `include/Spark/Version.h` records the earlier ABI
changes. In particular, v8 added `IConsole::Print()` and v7 added
`IEngineContext::GetConsole()`. Modules migrating from those versions should
rebuild against the current headers and replace private console macros with
the public console interface.

## Migration procedure

1. Install the matching `sdk` component and point `SparkEngine_DIR` at its
   installed CMake package.
2. Rebuild the module with the installed public headers and the same supported
   toolchain/runtime settings as the host.
3. Ensure the generated `.sparkabi` sidecar is shipped beside the module.
4. If loading is rejected, inspect the named sidecar field and rebuild; do not
   copy private engine headers or libraries into the consumer project.

