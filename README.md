# Spark Engine

A C++23 source-available 3D game engine with multiple graphics backends behind a shared RHI surface, ECS (EnTT), Jolt Physics, AngelScript scripting, and an ImGui-based editor. Originally built around first-person shooters, it now includes genre templates for RPGs, MMOs, RTS, racing, open-world, and platformers.

Website: [sparkengine.dev](https://sparkengine.dev/)

## Watch Spark Engine in motion

| [Genesis · Homecoming](docs/showcase/Genesis.mp4) | [Cinderfall · Flashpoint](docs/showcase/Cinderfall.mp4) |
| :--- | :--- |
| [![Fly from orbit through a mountain pass to a lakeside forest](docs/showcase/Genesis.gif)](docs/showcase/Genesis.mp4) | [![A collapsing core sends a shockwave through a volcanic basin](docs/showcase/Cinderfall.gif)](docs/showcase/Cinderfall.mp4) |
| **60 seconds** · Follow a continuous descent through clouds, a port city and a forest. [Explore the streaming demo](Examples/Genesis/) | **24 seconds** · Watch pillars shatter and falling debris kick up lava and steam. [Explore the destruction demo](Examples/Cinderfall/) |

Select a preview for the full MP4 with stereo sound. Cinderfall includes a bright flash and a loud impact. Both films were captured in Spark Engine. The previews are silent excerpts.

[Build the showcase projects](Examples/README.md) · [Compare the demos](docs/TechnicalShowcase.md) · [Explore the editable starters](#live-template-showcase)


MinGW/Wine is experimental; its advisory CI lane runs only on manual
`workflow_dispatch`. It targets CPU rendering for GPU-less servers and AI agents
in both the engine and editor. Current runtime proof is pending; the last
documented hosted Wine tests failed. See the [MinGW/Wine guide](wiki/development/MinGW-Wine-Cross-Compilation.md).

[![Explore the engine in 3D](https://img.shields.io/badge/Explore-the_engine_in_3D-8a2be2?style=for-the-badge&logo=threedotjs&logoColor=white)](https://krilliac.github.io/SparkEngine/)

The **Code City** is an interactive 3D map of the source tree: every source file is a building sized by its line count, grouped into subsystem districts, with include-dependency arcs, recent churn and readiness work-item overlays. It is regenerated from `Working` by the `Code City Pages` workflow and is a visualization, not readiness evidence. To build it locally: `python3 tools/architecture-viz/generate_code_city.py`, then open `build/code-city/index.html`.

[![Trusted exact-source CI](https://github.com/Krilliac/SparkEngine/actions/workflows/trusted-ci-aggregate.yml/badge.svg?branch=Working)](https://github.com/Krilliac/SparkEngine/actions/workflows/trusted-ci-aggregate.yml?query=branch%3AWorking)
[![Test definitions](https://img.shields.io/endpoint?url=https%3A%2F%2Fraw.githubusercontent.com%2FKrilliac%2FSparkEngine%2Fgenerated-repository-metrics%2F.github%2Fbadges%2Ftests.json&style=flat-square)](Tests)
[![C++ lines of code](https://img.shields.io/endpoint?url=https%3A%2F%2Fraw.githubusercontent.com%2FKrilliac%2FSparkEngine%2Fgenerated-repository-metrics%2F.github%2Fbadges%2Floc.json&style=flat-square)](https://github.com/Krilliac/SparkEngine)
[![Source files](https://img.shields.io/endpoint?url=https%3A%2F%2Fraw.githubusercontent.com%2FKrilliac%2FSparkEngine%2Fgenerated-repository-metrics%2F.github%2Fbadges%2Ffiles.json&style=flat-square)](https://github.com/Krilliac/SparkEngine)
[![Lifetime downloads](https://img.shields.io/endpoint?url=https%3A%2F%2Fraw.githubusercontent.com%2FKrilliac%2FSparkEngine%2Fgenerated-release-counters%2F.github%2Fbadges%2Fdownloads.json&style=flat-square)](https://github.com/Krilliac/SparkEngine/releases)
[![Installer downloads](https://img.shields.io/endpoint?url=https%3A%2F%2Fraw.githubusercontent.com%2FKrilliac%2FSparkEngine%2Fgenerated-release-counters%2F.github%2Fbadges%2Finstaller-downloads.json&style=flat-square)](https://github.com/Krilliac/SparkEngine/releases)
[![License: Spark Open](https://img.shields.io/badge/License-Spark_Open-blue?style=flat-square)](LICENSE)
[![Discord](https://img.shields.io/badge/Discord-community-5865F2?style=flat-square&logo=discord)](https://discord.gg/cuJv5uWA5V)

---

## Getting Started

The release workflow is being migrated to immutable, uniquely tagged nightly
prereleases for development evaluation. Until the repository immutability policy
and `nightly-release` environment are configured, no new immutable nightly can
publish; the historical rolling `nightly` release remains available and is not
overwritten. Once enabled, choose the newest `nightly-<run>-<attempt>-<sha>`
prerelease from the releases page. Nightlies do not certify `stable-v1`.
Development artifacts may carry checksums and provenance attestations, but no
versioned Shipping-configuration artifact has same-commit qualification across
the required install, upgrade, rollback, and release gates.
"Release" in an asset name denotes the build configuration only. Debug builds
include additional runtime diagnostics. The bootstrap installer clones and builds
the selected engine revision locally.

The planned stable Windows MSI uses a project-pinned self-signed certificate,
not a publicly trusted code-signing certificate. Windows may show an untrusted
or Unknown Publisher warning; verify the published checksum and certificate
thumbprint before installing. No stable release is certified yet.

[![Browse release builds](https://img.shields.io/badge/Browse-Release_Builds-2ea44f?style=for-the-badge&logo=github)](https://github.com/Krilliac/SparkEngine/releases)

[Available artifacts and checksums](https://github.com/Krilliac/SparkEngine/releases) ·
[installer documentation](SparkInstaller/README.md)

**Build from source:**

```bash
git clone --recurse-submodules https://github.com/Krilliac/SparkEngine.git
cd SparkEngine

# Windows (CMake presets are the primary path)
cmake --preset windows-release
cmake --build --preset windows-release
# generate.bat / build.ps1 remain supported; ENABLE_EDITOR and ENABLE_ANGELSCRIPT default ON,
# and build.ps1's -editor/-angelscript switches only force them ON

# Linux / macOS
./generate.sh release -g Ninja
./build.sh release
```

Each preset builds into `build/<preset>`; Visual Studio and Ninja Multi-Config builds keep
binaries isolated under `bin/<Config>` there (for example,
`build/windows-release/bin/Release/SparkEditor.exe`).

Requirements: MSVC 19.36+ / GCC 13+ / Clang 17+, CMake 3.25+.  
See [TROUBLESHOOTING.md](TROUBLESHOOTING.md) for build issues.

**Create a game module:**

```bash
# Install the engine you built above (pick the line for your build path)
cmake --install build/windows-release --config Release --prefix ~/SparkEngine-install  # Windows preset
cmake --install build --prefix ~/SparkEngine-install                                   # ./generate.sh + ./build.sh
cp -r Templates/EmptyProject MyGame && cd MyGame
cmake -B build -DCMAKE_PREFIX_PATH=~/SparkEngine-install
cmake --build build --config Release
# This template builds a module library; it does not create ./SparkEngine.
# Launch it through an existing staged/packaged SparkEngine host instead:
<path-to-existing-SparkEngine-host> -game <path-to-built-module>
```

See [Templates/README.md](Templates/README.md) and [SparkTemplates](https://github.com/Krilliac/SparkTemplates).

---

## Editor

![SparkEditor — Veyra Highlands region-map workflow](docs/screenshots/editor-region-map-veyra-highlands.jpg)

The SparkEditor source inventory contains 64 `*Panel.h` classes spanning scene
construction, asset and shader workflows, profiling, multiplayer operations,
collaboration, dedicated servers, world streaming, and live region design.
That file count is not a claim that every class is registered, visible by default,
or certified by `stable-v1`.

<details>
<summary>More screenshots</summary>

| Screenshot | Description |
|---|---|
| ![Editor overview](docs/screenshots/editor-overview.png) | Docked scene, hierarchy, inspector, console, and asset-browser workspace |
| ![Welcome](docs/screenshots/editor-welcome.png) | Welcome screen and project setup |
| ![Windows](docs/screenshots/editor-window-menu.png) | Panel layout — Scene, Inspector, Asset Browser, Shader Graph, Sequencer |
| ![GameObject](docs/screenshots/editor-gameobject-menu.png) | Component editing and drag-drop |
| ![FPS](docs/screenshots/editor-fpstools-menu.png) | FPS-specific tools — weapon editor, damage model, HUD builder |

</details>

---

## Live Template Showcase

These 1904×1041 runtime captures cover the nine projects shown below.
Their alternate wide and detail views are under
[`docs/images/model-pipeline`](docs/images/model-pipeline/).

| First Person | Third Person | Top Down |
|---|---|---|
| ![FPS Starter live arena](docs/images/model-pipeline/fps_starter_hero_engine.png) | ![Third Person Starter live portal course](docs/images/model-pipeline/third_person_starter_hero_engine.png) | ![Top Down Starter live combat arena](docs/images/model-pipeline/top_down_starter_hero_engine.png) |

| RPG | MMO | Multiplayer Arena |
|---|---|---|
| ![RPG Starter live village](docs/images/model-pipeline/rpg_starter_hero_engine.png) | ![MMO Starter live frontier](docs/images/model-pipeline/mmo_starter_hero_engine.png) | ![Multiplayer Arena live map](docs/images/model-pipeline/multiplayer_arena_hero_engine.png) |

| Platformer | Blank 3D | Empty Project Runtime Preview |
|---|---|---|
| ![Platformer Kit live course](docs/images/model-pipeline/platformer_kit_hero_engine.png) | ![Blank 3D live material stage](docs/images/model-pipeline/blank_3d_hero_engine.png) | ![Empty Project live origin preview](docs/images/model-pipeline/empty_project_hero_engine.png) |

<details>
<summary>Full breadth and detail captures for every template</summary>

| Template | Wide view | Detail view |
|---|---|---|
| FPS Starter | ![FPS Starter wide arena](docs/images/model-pipeline/fps_starter_wide_engine.png) | ![FPS Starter target detail](docs/images/model-pipeline/fps_starter_detail_engine.png) |
| Third Person Starter | ![Third Person Starter wide portal course](docs/images/model-pipeline/third_person_starter_wide_engine.png) | ![Third Person Starter portal detail](docs/images/model-pipeline/third_person_starter_detail_engine.png) |
| Top Down Starter | ![Top Down Starter wide combat arena](docs/images/model-pipeline/top_down_starter_wide_engine.png) | ![Top Down Starter combat detail](docs/images/model-pipeline/top_down_starter_detail_engine.png) |
| RPG Starter | ![RPG Starter wide village](docs/images/model-pipeline/rpg_starter_wide_engine.png) | ![RPG Starter village detail](docs/images/model-pipeline/rpg_starter_detail_engine.png) |
| MMO Starter | ![MMO Starter wide frontier](docs/images/model-pipeline/mmo_starter_wide_engine.png) | ![MMO Starter frontier detail](docs/images/model-pipeline/mmo_starter_detail_engine.png) |
| Multiplayer Arena | ![Multiplayer Arena wide map](docs/images/model-pipeline/multiplayer_arena_wide_engine.png) | ![Multiplayer Arena tactical detail](docs/images/model-pipeline/multiplayer_arena_detail_engine.png) |
| Platformer Kit | ![Platformer Kit wide course](docs/images/model-pipeline/platformer_kit_wide_engine.png) | ![Platformer Kit obstacle detail](docs/images/model-pipeline/platformer_kit_detail_engine.png) |
| Blank 3D | ![Blank 3D wide material stage](docs/images/model-pipeline/blank_3d_wide_engine.png) | ![Blank 3D material detail](docs/images/model-pipeline/blank_3d_detail_engine.png) |
| Empty Project | ![Empty Project wide runtime preview](docs/images/model-pipeline/empty_project_wide_engine.png) | ![Empty Project origin detail](docs/images/model-pipeline/empty_project_detail_engine.png) |

</details>

---

## Features

### Rendering

Six backends via a shared RHI abstraction:

Support words below are the `stable-v1` release-profile classifications from
[`docs/site/readiness.json`](docs/site/readiness.json); see
[Platform support](#system-requirements).

| Backend | Declared support |
|---|---|
| DirectX 11 | In `stable-v1` — primary implementation path; profile blocked and uncertified |
| DirectX 12 | Outside `stable-v1` — experimental; mesh shaders, DXR ray tracing, VRS |
| Vulkan 1.4 | Outside `stable-v1` — experimental; Linux and Windows |
| OpenGL | Outside `stable-v1` — experimental; the Linux RHI bootstrap requests 4.5, SDL host/editor contexts request 3.3, and the macOS fallback is capped at 4.1. Mesa llvmpipe is a development-only software route when explicitly selected and configured, not an automatic fallback |
| Metal | Outside `stable-v1` — experimental; macOS, in progress |
| NullRHI | In `stable-v1` — no-render path on Windows 11 x64; profile blocked and uncertified |

Render features include PBR materials, global illumination (DDGI, Adaptive Probe Volumes; hybrid ray tracing is not reachable on the Windows D3D11 path), forward/deferred/clustered render paths, shadow-caster depth rendering into per-light and CSM depth targets on the Deferred and RenderGraph pipelines only (for ECS-submitted meshes; the default Forward pipeline has no shadow term and shadow filtering is not yet implemented in the pixel shaders), GPU-driven rendering (compute frustum culling, indirect draw), virtual texturing, mesh shaders, DXR 1.1, an experimental SparkSR upscaler (no vendor FSR/DLSS/XeSS SDK is linked and the upscaling pass is not yet executed in the frame path), and a 35-node Shader Graph. Post-processing covers bloom, HDR tone mapping (Reinhard/ACES/Uncharted 2), TAA, FXAA, MSAA, depth of field, motion blur, volumetric fog, lens flares, and light shafts.

### Physics

Jolt Physics with rigid bodies (static/kinematic/dynamic), 15 collision shapes, 12 constraint types, raycasting, sphere/box overlap, shape casting, vehicles (wheeled/tracked), ragdolls, cloth, soft bodies, and destruction. Supports deterministic mode for replays and multiplayer.

### Audio

The active backend selection is XAudio2 on Windows or OpenAL on non-Windows hosts, with NullAudio as the final silent fallback. Distance attenuation, Doppler, pitch/volume control, master/SFX/music channels, and an object pool for source management are implemented on the real backends.

### Scripting

- **AngelScript** — hot-reload via file watcher, bindings for selected engine APIs, per-file module isolation, client/server context separation
- **Visual scripting** — 69 node palette entries across 10 categories, compiles to AngelScript and uses the existing script runtime
- **Shader Graph** — 34 node types, HLSL generation, live preview

### AI and Navigation

Behavior trees with blackboard, Recast/Detour NavMesh with dynamic obstacles, EQS for tactical point queries, steering behaviors (seek/flee/pursue/flock), perception (vision cones, hearing, threat memory), cover detection, formation movement, group coordination, and an AI budget limiter supporting 100+ simultaneous agents.

### Networking

UDP client/server with entity replication, dirty property tracking, client-side prediction, server reconciliation, and lag compensation (hitbox rewinding, 1-second history). Message channels: Unreliable, Reliable, ReliableOrdered. Delta snapshot compression, network statistics (ping, jitter, packet loss, bandwidth). MMO-scale architecture: AreaServer + WorldServer, entity migration across server instances, per-area session management, load balancing.

### ECS and Gameplay

EnTT-backed ECS; see the [generated component inventory](wiki/subsystems/Entity-Component-System.md). Includes: FPS weapons, damage model, HUD; vehicle physics; inventory, quests, achievements, dialogue trees; ability/cooldown/trigger system; destructible objects; replay recording (Transform/velocity/health frames while recording; playback only advances frames, no ghost-entity consumer yet); day/night cycle; weather; 2D/sprite rendering; tween system; async coroutine scheduler; save/load with ECS-aware serialization; async database-backed persistence.

**Large worlds:** Source includes area-streaming and floating-point origin-rebasing implementations. "No load screens" and "100K+ entities per area" are design/load-test targets, not `stable-v1` evidence; the 100K entity-flood test validates entity-count correctness rather than per-area throughput or release performance.

### Editor (64 panel header classes)

Scene hierarchy, Inspector, Asset browser, Game viewport, Gizmos (translate/rotate/scale), Node graphs (imnodes), Material editor, Visual script editor, Terrain editor, Weapon editor, Profiler, AI debugger, Physics debug overlay, Cinematic sequencer, Dialogue editor, Ability/condition editors, Destruction editor, 2D/tilemap editors, Audio mixer, Replay panel, Save system panel, Dedicated server panel, Version control integration, Build/deployment pipeline, Level streaming, Command palette (Ctrl+P), Prefab system, Event monitor, Coroutine debugger, Collaboration panel (multi-user with node locking and presence), and more. Collaboration, visual scripting, and their service paths are experimental and outside `stable-v1`; the asset drag/assign path and the author-to-package round trip remain open (`EDT-210`).

### Game Module Templates

Ten in-tree template projects load as `.dll`/`.so` modules at runtime. All ten templates are outside `stable-v1`. Separately, `GameModules/SparkGameFPS` is the blocked in-profile slice. Its installed public entrypoint consumer and source-boundary contract now pass, but the complete production DLL still uses private engine headers and links `SparkEngineLib`; clean-machine and exact-SHA hosted SDK-only proof remain open:

| Template | Highlights |
|---|---|
| Empty Project | Clean authoring world plus an explicit runtime-origin preview |
| Blank 3D | Camera controls, material studies, reusable primitive stage |
| [Cinematic](Templates/Cinematic/) | Skyrail Express, a 24-second flight from engine start to landing with synchronized sound and editable camera tracks |
| FPS Starter | Weapons, damage, ammo, crosshair, target range |
| Third Person Starter | Character movement, pickups, portal objectives |
| Top Down Starter | Click-to-move combat, enemies, arena objectives |
| RPG Starter | Village exploration, dialogue, quests, inventory, abilities |
| MMO Starter | Player sessions, frontier objectives, area-ready gameplay |
| Platformer Kit | Gravity, sprinting, jumping, hazards, checkpoints |
| Multiplayer Arena | Teams, scoring, sudden death, symmetric tactical cover |

---

## Quality Assurance

**Tests:** 11,560 test definitions across 860 files covering core utilities, ECS, physics, AI, animation, networking, gameplay, graphics, editor, and the other engine subsystems.

```bash
ctest --test-dir build -C Release --output-on-failure --no-tests=error
# `SparkEngineTests` is the registered native-test aggregate. `TestPhysics`
# is a source-test family, not a CTest registration name.
ctest --test-dir build -C Release -R "^SparkEngineTests$" --output-on-failure --no-tests=error
```

**Sanitizer CI jobs:**

| Suite | Detects |
|---|---|
| ASan + UBSan + LSan | Buffer overflows, use-after-free, UB, memory leaks |
| TSan | Data races, deadlocks |
| MSan | Reads of uninitialized memory |

Run locally:
```bash
cmake -B build-asan -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTS=ON \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer"
cmake --build build-asan && ./build-asan/bin/SparkTests
```

When a workflow uploads sanitizer or coverage results, they are available from
that run on the [GitHub Actions page](https://github.com/Krilliac/SparkEngine/actions/workflows/build.yml).
The primary Windows, Linux, and macOS lanes also retain granular JUnit XML,
machine-readable JSON totals, runtime, and slow-test tables. CI rejects a
missing, empty, malformed, failed, or suspiciously under-registered test run;
the badge above remains explicitly source-definition based rather than claiming
that every platform executed the same feature-gated cases.

---

## Build Configuration

Key CMake options:

| Option | Default | Description |
|---|:---:|---|
| `ENABLE_EDITOR` | ON | ImGui editor |
| `ENABLE_NETWORKING` | ON | UDP multiplayer |
| `ENABLE_VULKAN` | ON | Vulkan backend |
| `ENABLE_OPENGL` | ON | OpenGL backend |
| `ENABLE_METAL` | ON on macOS; OFF elsewhere | Metal backend |
| `ENABLE_DXR` | ON | Ray tracing |
| `ENABLE_VR` | OFF | VR/AR |
| `ENABLE_MOBILE` | OFF | Mobile features |
| `BUILD_TESTS` | ON | Test suite |
| `BUILD_GAME_MODULES` | ON | 11 in-tree game modules |
| `ENABLE_SERVER_PROCESSES` | ON | Dedicated server, MMO gateway, daemon orchestration, and collaboration processes |
| `ENABLE_ASSET_PIPELINE_TOOLS` | ON | Deterministic asset cooker and isolated worker |
| `ENABLE_AUTOMATION_HOST` | ON | Black-box runtime automation and CI result host |

Development headless run (no editor window; this does not compile the RHI out):
```bash
cmake -B build -DENABLE_EDITOR=OFF
cmake --build build --config Release
./build/bin/SparkEngine -headless -game <module-path>
```

There is no compile-time graphics switch; graphics removal remains
unproven; the headless entry points use runtime wiring and `HEAD-220` is open.

---

## System Requirements

These are **build and development minima** — what it takes to configure, compile,
and run from source. They are deliberately broader than the supported release
surface and are not a support claim: the only declared release profile is
`stable-v1` (Windows 11 x64), described under [Platform support](#system-requirements)
below. Everything else in this table is experimental or uncertified.

| | Minimum | Recommended |
|---|---|---|
| OS (build floor, not `stable-v1`) | Windows 10 / Ubuntu 24.04 / macOS 13.3+ | Windows 11 / Ubuntu 24.04 |
| Compiler | MSVC 19.36, GCC 13, Clang 17 | MSVC 19.36+, GCC 13+, Clang 17+ |
| C++ | C++23 | C++23 |
| GPU | Any DirectX 11 capable | RTX 2080+ for ray tracing |
| RAM | 4 GB | 16 GB |
| Storage | 5 GB | 10 GB with all game modules |
| Build tools | CMake 3.25+ | CMake 3.25+, Ninja |

The Windows engine and `SparkServer` headless entry points now own and tick a NullRHI bridge, while deliberately passing no windowed `GraphicsEngine` or `InputManager` through `EngineContext`. The generic server module runs; the FPS client module does not load through `SparkServer`. Packaged clean-host, soak, and recovery qualification remains open (`HEAD-220`). NullRHI rasterizes no pixels, and use on other hosts remains uncertified.

**Platform support.** SparkEngine declares exactly one release profile, `stable-v1`:
Windows 11 x64, the MSVC v143 toolset line, Direct3D 11, NullRHI for headless
execution, C++ gameplay modules, and one installed first-party single-player
vertical slice — `GameModules/SparkGameFPS` — plus the required Windows editor,
console, cooker, launcher, installer, and other build products enumerated by the
contract. The profile, its boundaries, its
required gates, and its evidence are owned by
[`docs/site/readiness.json`](docs/site/readiness.json) and rendered into the
[engine-readiness handoff](docs/readiness/ENGINE_READINESS_HANDOFF.md). Every
support word below is that contract's classification, not a separate claim.

`stable-v1` is currently **blocked** and nothing in it is certified. In particular:
the first-party slice is in scope but its release state is blocked, and it still
builds against the engine library and source tree rather than the public SDK alone
(`SDK-240`, `MOD-310`); and the v143 line names a *supported toolchain family*, not
a pinned one — no exact MSVC compiler build or Windows SDK version is pinned, and
the hosted image floats, so the toolchain is neither reproducible nor certified
(`BLD-100`, `PLT-200`).

Breadth is frozen around that shape. Linux, macOS, D3D12, Vulkan, OpenGL, Metal,
multiplayer, production services, and the prototype game modules all keep their
own open work, but that work does not gate `stable-v1` — and `stable-v1` certifies
none of them. They stay labelled experimental or unsupported until a profile
declares them.

Windows 11 x64 is the profile's only host. The profile remains blocked and
uncertified.

The build minima in the table above describe development floors, not release
certification. Windows 10 x64, Linux, and macOS remain development paths and are
uncertified.

| Platform | Compiler | Backend | Declared support |
|---|---|---|---|
| Windows 11 x64 | MSVC v143 (VS 2022) | DirectX 11 | In `stable-v1` — primary implementation path; blocked and uncertified |
| Windows 11 x64, headless | MSVC v143 (VS 2022) | NullRHI (no-render) target | In `stable-v1` — source bridge is wired; packaged qualification remains blocked (`HEAD-220`) |
| Windows 10 x64 | MSVC v143 (VS 2022) | DirectX 11 | Outside `stable-v1` — documented build floor, uncertified |
| Windows, any version | MSVC v145 (VS 2026) | DirectX 11/12 | Outside `stable-v1` — advisory CI lane only |
| Linux | GCC 13+ / Clang 17+ | Vulkan/OpenGL | Outside `stable-v1` — experimental, CI tested |
| macOS | Apple Clang | Metal | Outside `stable-v1` — experimental |
| Headless on any other host | GCC / Clang / MSVC | NullRHI (no-render) | Outside `stable-v1` — uncertified |

---

## Documentation

| Resource | Description |
|---|---|
| [TROUBLESHOOTING.md](TROUBLESHOOTING.md) | Startup issues, debug commands, common fixes |
| [Feature Roadmap](docs/plans/FEATURE_ROADMAP.md) | Planned features |
| [Project Status](docs/status/PROJECT_STATUS.md) | System status, recent changes |
| [API Reference](wiki/reference/API-Reference.md) | Auto-generated symbol indexes, class hierarchy |
| [Packaging Guide](docs/guides/packaging.md) | Install layout, components, versioning |
| [External Services & Orchestration](docs/guides/External-Services-and-Orchestration.md) | Dedicated hosting, gateway, daemon supervision, and collaboration |
| [Offline Cooking & Automation](docs/guides/Offline-Cooking-and-Automation.md) | Deterministic asset builds, workers, pak inspection, and runtime smoke tests |
| [Versioned Plugin ABI](docs/guides/plugin-abi.md) | Versioned C plugin boundary, sidecar integrity, tasks, and hot reload |
| [Game Module Guide](Templates/README.md) | Building standalone games with the SDK |
| [Networking Config](wiki/subsystems/Networking.md) | UDP, replication, MMO server setup |
| [Wiki](wiki/) | 206 Markdown pages in the current source inventory (excluding `_Sidebar.md`); inventory is not support/readiness evidence |

---

## Architecture

**Execution order:** Physics → Animation → AI → Audio → Lifecycle → Render

```
SparkEngine/
├── SparkEngine/Source/
│   ├── Core/              Platform.h, EngineContext.h
│   ├── Graphics/          RHI (6 backends), RenderGraph, GI
│   └── Engine/
│       ├── ECS/           75+ component types
│       ├── AI/            BehaviorTree, NavMesh, EQS
│       ├── Animation/     Skeletal, IK, Sequencer
│       ├── Networking/    UDP, Area/World Servers
│       ├── Scripting/     AngelScript, Visual Scripting
│       ├── Gameplay/      Weapons, Quests, Inventory
│       └── 20+ other systems
├── SparkEditor/Source/    64 *Panel.h classes, collaboration
├── SparkConsole/src/      Standalone debug console
├── GameModules/           11 in-tree module directories
├── Tests/                 11,560 test definitions, 860 files
├── wiki/                  206 Markdown pages excluding _Sidebar.md (inventory only)
└── docs/                  API reference, guides
```

---

## Contributing

1. Fork the repository and create a feature branch
2. Follow the [contributor guidelines](CONTRIBUTING.md) — C++23, warning-free at the configured levels (`/W3`, `-Wall -Wextra`), RAII, const-correct
3. Add tests for new functionality
4. Run `clang-format` (enforced in CI) and ensure all tests pass
5. Open a pull request — one feature per PR

Questions and bug reports: [GitHub Issues](https://github.com/Krilliac/SparkEngine/issues)  
Discussion: [Discord](https://discord.gg/cuJv5uWA5V)  
Documentation: [Wiki](wiki/)

Thanks to the [Jolt Physics](https://github.com/jrouwe/JoltPhysics), [Dear ImGui](https://github.com/ocornut/imgui), [EnTT](https://github.com/skypjack/entt), Khronos (Vulkan/OpenGL), and AngelScript teams.

---

## License

[Spark Open License 1.0](LICENSE) — no royalties, no fees, use for any purpose (commercial or otherwise), modify and redistribute freely.

> This project makes use of AI-assisted development. All AI-generated code is reviewed and tested before merging.
