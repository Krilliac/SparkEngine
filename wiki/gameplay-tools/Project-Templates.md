# Project Templates

> **Stable-v1 boundary:** Stable-v1 is blocked and uncertified. Its intended product shape is Windows 11 x64 with MSVC v143, D3D11 (or Windows NullRHI), C++ game modules, and one first-party single-player `SparkGameFPS` vertical slice. The template catalog is source-development material outside that certified release surface; it is not a versioned stable installer, SDK, or game release. Other platforms, backends, template packages, and multiplayer work remain experimental or unsupported.

Project templates are source-development starting packages for SparkEngine. Each is a standalone CMake project that consumes an **installed** SparkEngine SDK and produces one game-module shared library. They provide authored examples and `IModule` lifecycle wiring; they do not certify a complete, packaged, or production game.

[Browse the template packages](../../Templates/README.md)

## Overview

| Package | Genre | CMake module target | Source example |
|---------|-------|---------------------|----------------|
| `EmptyProject` | General | `EmptyProject` | Minimal scene-editing and runtime-preview starter |
| `FPSStarter` | FPS | `FPSStarter` | Movement, mouselook, weapons, damage, HUD, and a training range |
| `ThirdPersonStarter` | Adventure | `ThirdPersonStarter` | Third-person movement, orbit camera, pickup, and objective example |
| `TopDownStarter` | Action | `TopDownStarter` | Top-down movement, camera, enemy pursuit, and combat-feedback example |
| `Blank3D` | General | `Blank3D` | Primitives, lighting, fly camera, and composition study |
| `MMOStarter` | MMO | `MMOStarter` | Local client/server-shaped gameplay example, not an MMO service |
| `PlatformerKit` | Platformer | `PlatformerKit` | Movement, collectibles, hazards, checkpoints, and finish example |
| `RPGStarter` | RPG | `RPGStarter` | Dialogue, quest, inventory, combat, and bounded save/load example |
| `MultiplayerArena` | Multiplayer Arena | `MultiplayerArena` | Local split-keyboard team match with two players, scoring and respawns |
| `Cinematic` | Cinematic | `Cinematic` | Aircraft takeoff, camera cuts, synchronized sound and landing |

[Compare the launcher and editor names](../Samples.md). Choose **Skyrail Express** in the
launcher or **Cinematic** in the editor for the same aircraft sequence. The
[standalone technical demos](../Examples.md) have a separate build and player.

In the editor, **Help > First playable scene** walks through moving a prop,
launching the game with **F5** and stopping it with **Shift+F5**. Try **Select Coin 1** in Platformer Kit. In Empty, open the separate
`Scenes/RuntimePreview.sparkscene` for a populated example. The default authoring
scene stays blank until you add content.

## Key Types

### template.json

Each template contains a `template.json` file describing its metadata:

```json
{
    "name": "FPSStarter",
    "identity": "first-person",
    "description": "A playable first-person training range with authored arena props, hitscan combat, a live HUD, reloads, and round reset.",
    "genre": "FPS",
    "gameModule": "FPSStarter",
    "defaultScene": "Scenes/Arena.sparkscene",
    "features": ["movement", "mouselook", "weapons", "damage", "hud", "restart", "mouse-capture", "authored-training-range"]
}
```

| Field | Type | Description |
|-------|------|-------------|
| `name` | string | Template identifier (matches directory name) |
| `description` | string | Human-readable description |
| `genre` | string | Game genre classification |
| `gameModule` | string | This package's CMake module target; it is not an alias for an in-tree `GameModules/` target |
| `features` | string[] | Feature tags included in this template |

### `<Package>.sparkproject`

Each package has a project file used by project/editor tooling. Module selection remains an explicit runtime choice through `-game` or `-manifest`.

```json
{
    "projectFileVersion": 1,
    "name": "FPSStarter",
    "version": "0.2.0",
    "engineVersion": "0.9.0",
    "template": "first-person",
    "defaultScene": "Scenes/Arena.sparkscene",
    "modules": ["FPSStarter"],
    "scenes": ["Scenes/Arena.sparkscene"]
}
```

The older `spark.project.json` name is a compatibility path, not the package layout used by the current templates.

The editor reads and writes `projectFileVersion` 1 (`ProjectManager::kProjectFileVersion`).
A document without the field is the legacy dialect and loads as version 1. A newer
version fails closed: the project does not open, and the error names the file, the
version and the supported window. Every project save stages the document, flushes it
and renames it into place, keeping the previous document as `<Project>.sparkproject.bak`.
If the document is later damaged (for example, truncated), opening the project loads
that backup and reports why the primary was rejected. The next save does not copy the
damaged document over the backup, so a save that fails at that point still leaves the
good copy on disk. See `Tests/Fixtures/Compatibility/EditorState/README.md`.

### spark.modules.json

Module loading configuration:

```json
{
    "modules": [
        {
            "path": "FPSStarter.dll"
        }
    ]
}
```

## Quick Start

### Creating a New Project

Start in the checkout root after building and installing the engine. The following
example uses the Windows x64 Developer PowerShell and Ninja Multi-Config.
Set `$sdk` to the installation prefix for your engine.

```powershell
$sdk = 'C:/Spark SDK'
$build = Join-Path $PWD 'build/fps-starter'
cmake -S Templates/FPSStarter -B "$build" -G "Ninja Multi-Config" "-DSparkEngine_DIR=$sdk/lib/cmake/SparkEngine"
cmake --build "$build" --config Release --parallel 1
```

Keep the generated `.sparkabi` beside the module. Run the matching host from the
project directory so it can find the starter's scenes and assets.

```powershell
Push-Location Templates/FPSStarter
try {
    & "$sdk/bin/SparkEngine.exe" -game "$build/Release/FPSStarter.dll" -require-game
} finally {
    Pop-Location
}
```

A single-config Linux build normally places `libFPSStarter.so` directly in the
build directory. Use the matching Linux host and the absolute module path.

`-game` requires a non-empty path to an existing regular module file. If you materialize a package under a new name, use SparkEditor or rename the literal package token consistently across its directory, CMake target, source, metadata, and scene files; current templates do not use `{{PROJECT_NAME}}` placeholders.


### Template Structure

Every template follows this layout:

```
TemplateName/
├── CMakeLists.txt          # Standalone CMake project using find_package(SparkEngine)
├── template.json           # Template metadata (name, genre, features)
├── Package.sparkproject    # Project/editor metadata
├── spark.modules.json      # Optional module-path manifest
└── Source/
    ├── GameModule.h        # IModule implementation (game logic entry point)
    └── GameModule.cpp      # DLL exports via SPARK_IMPLEMENT_MODULE()
```

### The IModule Lifecycle

All templates implement `Spark::IModule`. The engine drives modules through these lifecycle methods:

```cpp
class MyGameModule : public Spark::IModule
{
public:
    Spark::ModuleInfo GetModuleInfo() const override
    {
        Spark::ModuleInfo info{};
        info.name       = "MyGame";
        info.version    = "0.1.0";
        info.sdkVersion = SPARK_SDK_VERSION;
        info.loadOrder  = 1000;
        return info;
    }

    bool OnLoad(Spark::IEngineContext* context) override
    {
        m_context = context;
        // Initialize game systems
        return true;
    }

    void OnUnload() override
    {
        // Clean up game systems
        m_context = nullptr;
    }

    void OnUpdate(float deltaTime) override
    {
        // Per-frame game logic
    }

    void OnRender() override
    {
        // Per-frame rendering
    }

private:
    Spark::IEngineContext* m_context = nullptr;
};
```

## Template Details

### EmptyProject

Start in `Scenes/Default.sparkscene` for an empty editing surface. Open
`Scenes/RuntimePreview.sparkscene` to inspect the separate preview scene.

### Cinematic

In [Skyrail Express](../../Templates/Cinematic/README.md), select **Kestrel** in the
Hierarchy and frame the aircraft with **F** in Scene View. The editor shows the
opening pose. During playback, **Space** pauses the flight and **Left** or
**Right** steps a frame. Keep the names of animated objects intact when editing.

### FPSStarter

The [training range](../../Templates/FPSStarter/Source/GameModule.h) starts with eight rounds
in the magazine and 24 in reserve. A hit deals 25 damage to the 100-health target.
Try reloading with **R** and resetting the round with **Enter**.

### RPGStarter

In the running game, **F5** saves the village quest and **F9** loads it.
The [module](../../Templates/RPGStarter/Source/GameModule.h) keeps an in-memory snapshot
and tries to persist it through the save service or a local file. Check the on-screen
save status before relying on a save across sessions.

### PlatformerKit

Open `Scenes/Level01.sparkscene`. Use **Help > First playable scene** to move a coin,
then try collecting it in the running game. The level also has hazards, a double jump,
a checkpoint and a gated finish.

### MultiplayerArena

Two players share a keyboard on one computer. The match includes lobby readiness,
teams, scoring, respawns and sudden-death overtime. The starter runs locally.

## Configuration

### CMakeLists.txt

Templates use the installed package's `find_package(SparkEngine CONFIG REQUIRED COMPONENTS GameModules)` and `spark_add_game_module()` helper:

```cmake
cmake_minimum_required(VERSION 3.25)
project(MyGame LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(SparkEngine CONFIG REQUIRED COMPONENTS GameModules)

file(GLOB_RECURSE GAME_SOURCES CONFIGURE_DEPENDS "Source/*.cpp" "Source/*.h")

spark_add_game_module(MyGame ${GAME_SOURCES})
target_include_directories(MyGame PRIVATE "Source")
```

### Prerequisites

Use the [build guide](../Build-Guide.md) and install the engine before configuring a
standalone template. The [technical demos](../../Examples/README.md) instead link directly
to the engine build tree.

### Module Load Order

The manifest loader consumes each `modules[*].path` in array order and resolves a relative path against the manifest directory. It does not consume manifest `name` or `loadOrder`; module metadata supplies its own kind and lifecycle ordering. A process accepts one `ModuleKind::Game` module. `ModuleKind::Addon` modules (library/extension-style modules) may coexist when their own metadata allows it.

## Creating Custom Templates

1. Copy `EmptyProject` as a starting point
2. Add your game-specific source files to `Source/`
3. Update `template.json` with your template's metadata:

```json
{
    "name": "MyTemplate",
    "description": "Description of what this template provides",
    "genre": "YourGenre",
    "gameModule": "MyTemplate",
    "features": ["feature-a", "feature-b"]
}
```

4. Keep the package's literal name consistent across its CMake target, source, metadata, and scene files when materializing a new package
5. Place the template directory under `Templates/`

## Integration

### With the Engine Runtime

Game modules are shared libraries loaded at startup. The engine calls `CreateModule()` (exported via `SPARK_IMPLEMENT_MODULE`) to instantiate the module, then drives it through the `IModule` lifecycle.

### With Game Modules

Template packages and in-tree `GameModules/` directories are independent targets. A template's `gameModule` field names its own package target; it does not select or inherit a same-genre in-tree module. Use an explicit `-game` path or a manifest when choosing a module to load.

### With the SparkSDK

Templates include `<Spark/SparkSDK.h>` which provides access to the `IModule` interface, `IEngineContext`, `ModuleInfo`, and `SPARK_SDK_VERSION`. The SDK headers are installed as part of the engine installation.

The ten starter packages use public `<Spark/...>` headers and request
`IEngineContext::GetTemplateSceneService()` for scene access. Rebuild the module and
its `.sparkabi` sidecar against the SDK matching the host. See the
[installed SDK instructions](../../Templates/README.md#sdk-requirement).

`template.json` describes the package. The editor checks its registry against these
files in `ProjectMaterialization_EditorRegistryMatchesEveryPackageTemplateJson`.
Calling `OnLoad(nullptr)` checks detached construction only. To check a real scene,
the [installed-template smoke check](../../cmake/VerifyInstalledTemplates.cmake)
runs a host and reads evidence of scene loading and entity ownership.

`Tools/normalize_template_runtime_sheets.py` (needs Pillow) regenerates the 3x3 runtime sheets and
`Tools/validate_template_runtime_sheets.py` is the CI validator (`SparkTemplateRuntimeSheets`).
`spark.modules.json` may keep the `.dll` form: `LoadModulesFromManifest` retries a `.dll` path as
`lib<Name>.so` / `lib<Name>.dylib` on POSIX (an extension-less stem is not accepted). All ten
`Assets/manifest.json` provenance/SHA-256 records are enforced by `tools/site-data/validate.py --assets`.

### With AngelScript

Game modules provide the C++ framework. AngelScript work is experimental and outside stable-v1, so template TODO comments are extension points rather than a scripting or hot-reload support guarantee.

## API Reference

### IModule Lifecycle Methods

| Method | Description |
|--------|-------------|
| `GetModuleInfo() -> ModuleInfo` | Return module name, version, SDK version, and load order |
| `OnLoad(IEngineContext*) -> bool` | Initialize game systems (called once at startup) |
| `OnUnload()` | Clean up game systems (called once at shutdown) |
| `OnUpdate(float deltaTime)` | Per-frame game logic update |
| `OnRender()` | Per-frame rendering |

### ModuleInfo

| Field | Type | Description |
|-------|------|-------------|
| `name` | `const char*` | Module-owned display name |
| `version` | `const char*` | Module-owned version string |
| `sdkVersion` | uint32_t | SDK version for compatibility checking |
| `loadOrder` | int | Initialization priority (lower = earlier) |

## Thread Safety

Game modules run on the **main thread**. `OnUpdate()` and `OnRender()` are called sequentially each frame. If your game logic needs background work (e.g., pathfinding, asset streaming), use the engine's coroutine scheduler or standard `std::async` with appropriate synchronization.

The `IEngineContext` pointer received in `OnLoad()` is valid for the module's entire lifetime and should not be accessed after `OnUnload()` returns.

## See Also

- [[Game-Modules]] -- Engine game module architecture
- [[SparkSDK]] -- Public SDK interface headers
- [[Networking]] -- NetworkManager for multiplayer templates
- [[Scripting]] -- Experimental AngelScript scripting surface
- [[Build-System]] -- CMake build system and presets
