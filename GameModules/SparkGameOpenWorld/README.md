# SparkGameOpenWorld

SparkGameOpenWorld is a prototype of open-world survival and exploration systems: player survival state, regions
and points of interest, fast travel, resource gathering and crafting, wildlife, settlements, and dynamic events.

**Release classification:** experimental prototype, outside the stable-v1 release profile
(`tools/module-evidence/manifest.json`). Finishing it as a streamed survival/exploration slice is tracked under
MOD-360.

## What runs

`Source/Core/Main.cpp` creates the world setup, player, exploration, wildlife, settlement, gathering,
dynamic-event, and engine-bridge systems on load. Discovering a point of interest unlocks it as a fast-travel
destination. `OWWorldSetup` registers each region with the engine's seamless area streaming manager.
`ow_save` and `ow_load` write and restore the gameplay state through the module's persistence codec
(`Source/Persistence`). The snapshot is stored in the engine save slot's custom state, so the ECS world and the
gameplay state commit in one atomic `SaveSystem` write; a legacy `OpenWorld/<slot>.ow_save` sidecar is read only
for a slot with no embedded state and is removed by the next save. The `ow_*` console commands (`ow_status`, `ow_explore`, `ow_harvest`, `ow_craft`,
`ow_tame`, `ow_fast_travel`, and others) drive the systems.

## Live frontier

With a live world, the SDK scene service places the explorer at ground level in Emerald Meadows. The camera
follows movement and cuts directly to distant fast-travel destinations. WASD moves, Q/E turns, Shift sprints
and F interacts. The tower, camp, river crossing, ruins, pines, boulders and grazing silhouettes are local
scenery. Saving or loading retires this session and rebuilds it from the current player state so the slot
does not accumulate duplicate scenery. A missing world leaves gameplay available without rendering.

Build the module against the installed SDK with the CMake `GameModules` component, or use the in-tree target.
The v16 weather service offers clear, rain, snow, fog and storm. All five behavior templates are built
by the host. On SDKs without per-template removal the host clears them at AI shutdown.

## Assets

Every asset path the source names is a complete literal, and `asset-references.json` records each one with its
sha256, kind and the `tools/asset-integrity/provenance.json` rule that licenses it.
`python3 tools/check-module-asset-refs.py --module SparkGameOpenWorld` fails if a referenced file is missing,
differs in case, is composed at run time, or disagrees with that record or `Assets/assets.integrity.json`.

- Each region's streaming manifest (`OWWorldSetup::RegisterAreasWithStreaming`) names its ground tile
  `Assets/Models/OpenWorld/Ground/<region>_ground.obj`, the three OpenWorld landmark props in
  `Assets/Models/ModuleKits/OpenWorld/`, a terrain albedo from `Assets/Textures/Terrain/`, the flat normal map
  and `Assets/Audio/ambient_wind.wav`. Regions have no scene file; the manifest is the streamed bundle.
- The manifest also names the Blender landmark kit in `Assets/Models/OpenWorld/Kit/` (`watchtower`,
  `bridge_segment`, `ruined_arch`; LOD1 and collision variants beside each). `tools/blender/author_openworld_kit.py`
  authors it; the editable source, provenance record and preview are in `Art/Blender/SparkGameOpenWorld/`.
- The nine music tracks are `Assets/Audio/OpenWorld/Music/ow_*.wav`.
- The ground tiles and music loops are repository-original procedural output of
  `tools/generate_default_assets.py` (CC0). They are development content, not authored art or music.

## Known limitations

- The explorer and scenery are visual only. Movement follows region elevation without mesh collision.
  Grazing silhouettes are decorative and independent of the wildlife simulation. Settlement visits are session-only.
- `MusicManager` does not decode audio files, so registering the tracks does not prove audible playback.
- The procedural ground tiles and music loops need owner acceptance, or replacement with authored content, before
  a release-quality claim.
- The module has no networking.

## Tests

`Tests/TestOpenWorldModule.cpp` compiles the module's real system sources into SparkTests. `OW_*` tests cover the
data types; `Gated_OW*` tests (compiled when ImGui is available) cover the player, exploration, gathering,
wildlife, and persistence systems, including rejection of malformed save payloads.
`Tests/TestMOD360OpenWorldPersistenceReal.cpp` runs save, restart and load through the real `SaveSystem`
(`OpenWorldPersistence_*`) and requires every music track and area-manifest path the real systems register to
exist (`OpenWorldAssets_AllRegisteredAssetsExist`). `Tests/Tools/test_check_module_asset_refs.py`
(`OpenWorldAssets_ReferenceCheckFailsClosed`) covers the reference checker.
`Tests/TestMOD360OpenWorldTraversalReal.cpp` (`OpenWorldTraversal_*`, CTest
`ModuleManifest_SparkGameOpenWorld_OpenWorldTraversal`) drives the real systems through `OWPlayerController`
input from Emerald Meadows into Ironwood Forest: visiting Meadowbrook, harvesting, completing the Timberhold
harvest festival and visiting Timberhold. The traversal test executes inside SparkTests, so it is not a packaged run.
