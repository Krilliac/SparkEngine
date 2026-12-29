# Codebase Statistics

Comprehensive metrics and analysis of the SparkEngine codebase, generated from
the exact tracked source tree.
This source inventory is not readiness evidence. The `stable-v1` Windows 11
x64 profile remains blocked and uncertified in `docs/site/readiness.json`.

## Code Volume

### Total Lines of Code

| Section | Lines |
|---------|------:|
| **SparkEngine/Source** | 376384 |
| **SparkEditor/Source** | 116450 |
| **GameModules** | 178607 |
| **External services** | 13782 |
| **Asset pipeline** | 6626 |
| **Tests** | 311152 |
| **SparkConsole/src** | 2544 |
| **SparkShaderCompiler/src** | 1731 |
| **Total C++ (excl. ThirdParty)** | **~1035085** |

### File Counts

| Category | Count |
|----------|------:|
| Header files (.h/.hh/.hpp/.hxx/.inl) | 1353 |
| Implementation files (.c/.cc/.cpp/.cxx/.mm) | 2090 |
| HLSL shader files | 44 |
| GLSL shader files | 14 |
| AngelScript files (.as) | 1 |
| Test-bearing implementation files (.cpp/.mm) | 786 |
| Wiki pages (.md) | 206 |

### Largest Top-Level Source Section

Graphics contains 132645 lines, or 35% of `SparkEngine/Source`. This is a source-inventory measurement, not runtime coverage or support evidence.

## SparkEngine/Source Breakdown

### By Subsystem (Top-Level)

| Subsystem | Lines | % of Source |
|-----------|------:|:----------:|
| Graphics | 132645 | 35.2% |
| Engine (all subsystems) | 104943 | 27.8% |
| Utils | 47042 | 12.4% |
| Core | 38830 | 10.3% |
| Physics | 11550 | 3.0% |
| Audio | 7130 | 1.8% |
| Input | 3986 | 1.0% |
| SceneManager | 4065 | 1.0% |
| Enums | 1025 | 0.2% |
| Game | 2212 | 0.5% |
| Camera | 606 | 0.1% |

### Engine Subsystems (SparkEngine/Source/Engine/)

| Subsystem | Lines |
|-----------|------:|
| Networking | 18141 |
| AI | 13565 |
| ECS | 9423 |
| Scripting | 8831 |
| Gameplay | 8719 |
| Animation | 7573 |
| SaveSystem | 4343 |
| Modding | 3038 |
| UI | 2719 |
| Streaming | 2522 |
| Cinematic | 1949 |
| Editor | 1737 |
| World | 1726 |
| Persistence | 1594 |
| Dialogue | 1511 |
| Replay | 1116 |
| 2D | 1015 |
| Localization | 920 |
| Coroutine | 838 |
| Destruction | 648 |
| Loading | 594 |
| Tween | 579 |
| Mobile | 452 |
| Physics | 377 |
| VR | 329 |
| Events | 8 |

## ECS Architecture Metrics

| Metric | Count |
|--------|------:|
| Concrete component-group headers (`Engine/ECS/Components/*Components.h`) | 17 |
| Struct declarations in those headers | 81 |
| ECS systems | 27 |
| Execution order | Physics → Animation → AI → Audio → Lifecycle → Render |

Component provenance: this declaration inventory scans only the concrete
`*Components.h` files and matches whitespace-tolerant `struct` declarations.
It does not measure registration, runtime use, support, or readiness.

## Editor Metrics

| Metric | Count |
|--------|------:|
| `*Panel.h` class inventory | 64 |
| Total editor lines | 116450 |

## Testing Metrics

| Metric | Count |
|--------|------:|
| Test files | 786 |
| TEST() definitions | 9435 |
| Configured sanitizer workflow lanes | ASan + UBSan + LSan + TSan + MSan |

## Build System Metrics

| Metric | Count |
|--------|------:|
| CMake option() declarations | 35 |
| ENABLE_* feature toggles | 24 |
| Game modules | 11 |
| SDK public headers | 77 |
| Documented build compiler paths | MSVC v143/v145, GCC 13+, Clang 17+, Apple Clang, MinGW-w64 |
| Platforms | Windows, Linux, macOS (experimental) |

## Third-Party Dependencies

### Audited Dependency Inventory

`ThirdParty/dependencies.lock` is the authoritative manifest. This selected
inventory is implementation evidence, not support certification.

| Library | Path | Purpose |
|---------|------|---------|
| Dear ImGui | `ThirdParty/UI/imgui` | Immediate-mode GUI |
| EnTT | `ThirdParty/ECS/entt` | Entity Component System |
| Jolt Physics | `ThirdParty/Physics/JoltPhysics` | Physics engine |
| AngelScript | `ThirdParty/Scripting/angelscript-mirror` | Scripting VM |
| miniz | `ThirdParty/Utils/miniz` | Compression |
| Recast Navigation | `ThirdParty/AI/recastnavigation` | NavMesh pathfinding |
| SDL2 | `ThirdParty/SDL2` | Experimental non-Windows window/input path |
| tinyobjloader | `ThirdParty/Utils/tinyobjloader` | OBJ import |
| stb_image | `ThirdParty/Utils/stb` | Image import |
| cgltf | `ThirdParty/Utils/cgltf` | glTF import |
| miniaudio | `ThirdParty/Audio/miniaudio` | Linked XAudio2-stub implementation surface; not the active audio-factory fallback |
| nlohmann/json | `ThirdParty/Utils/json` | JSON parsing when available |
| tinyexr | `ThirdParty/Utils/tinyexr` | EXR import |
| zstd | `ThirdParty/Utils/zstd` | Compression path |
| VulkanMemoryAllocator | `ThirdParty/VulkanMemoryAllocator` | Experimental Vulkan allocation path |
| glad | `ThirdParty/glad` | Experimental OpenGL loader |

## Largest Files

### SparkEngine .cpp Files (by line count)

| File | Lines |
|------|------:|
| `OpenGLDevice.cpp` | 3263 |
| `CrashHandler.cpp` | 2919 |
| `NetworkConnection.cpp` | 2617 |
| `D3D11Device.cpp` | 2589 |
| `ModuleManager.cpp` | 2432 |
| `VulkanDevice.cpp` | 2417 |
| `D3D12Device.cpp` | 2269 |
| `AngelScriptEngine.cpp` | 2199 |
| `EngineSdkDiagnostics.cpp` | 1963 |
| `GameplayLifecycleShared.cpp` | 1903 |

### SparkEngine .h Files (by line count)

| File | Lines |
|------|------:|
| `RenderGraph.h` | 1427 |
| `Telemetry.h` | 1424 |
| `GraphicsEngine.h` | 1375 |
| `OnlineServices.h` | 1338 |
| `EngineSettings.h` | 1149 |
| `NetworkManager.h` | 1126 |
| `AngelScriptEngine.h` | 948 |
| `DataTableSystem.h` | 948 |
| `SaveSystem.h` | 936 |
| `D3D12Types.h` | 889 |

### SparkEditor .cpp Files (by line count)

| File | Lines |
|------|------:|
| `SceneViewPanel.cpp` | 3606 |
| `EditorUI.cpp` | 3542 |
| `ProjectManager.cpp` | 2490 |
| `BuildPipeline.cpp` | 1917 |
| `HierarchyPanel.cpp` | 1881 |
| `CollaborativeEditSession.cpp` | 1846 |
| `GameViewPanel.cpp` | 1786 |
| `ProjectSettingsPanel.cpp` | 1726 |
| `VisualScriptPanel.cpp` | 1703 |
| `PerformanceProfiler.cpp` | 1691 |

## Shader Inventory

| Type | Count | Location |
|------|------:|----------|
| HLSL shaders | 44 | `Shaders/HLSL/` (includes Compute, MeshShaders, RayTracing) |
| GLSL shaders | 14 | `Shaders/GLSL/` |
| Compiled bytecode (.cso) | varies | `Shaders/Compiled/` |

---

## See Also

- [Architecture Overview](../getting-started/Architecture-Overview.md) — Engine design and structure
- [Codebase Health](Codebase-Health.md) — System maturity status and known gaps
- [Testing](Testing.md) — Test suite details and CI integration
- [Build System and CMake Modules](Build-System-and-CMake-Modules.md) — Build configuration
