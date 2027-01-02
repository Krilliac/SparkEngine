# Codebase Statistics

Comprehensive metrics and analysis of the SparkEngine codebase, generated from
the exact tracked source tree.
This source inventory is not readiness evidence. The `stable-v1` Windows 11
x64 profile remains blocked and uncertified in `docs/site/readiness.json`.

## Code Volume

### Total Lines of Code

| Section | Lines |
|---------|------:|
| **SparkEngine/Source** | 394418 |
| **SparkEditor/Source** | 136047 |
| **GameModules** | 223166 |
| **External services** | 14637 |
| **Asset pipeline** | 7186 |
| **Tests** | 370833 |
| **SparkConsole/src** | 2751 |
| **SparkShaderCompiler/src** | 1841 |
| **Total C++ (excl. ThirdParty)** | **~1181931** |

### File Counts

| Category | Count |
|----------|------:|
| Header files (.h/.hh/.hpp/.hxx/.inl) | 1534 |
| Implementation files (.c/.cc/.cpp/.cxx/.mm) | 2192 |
| HLSL shader files | 44 |
| GLSL shader files | 14 |
| AngelScript files (.as) | 1 |
| Test-bearing implementation files (.cpp/.mm) | 860 |
| Wiki pages (.md) | 206 |

### Largest Top-Level Source Section

Graphics contains 136021 lines, or 34% of `SparkEngine/Source`. This is a source-inventory measurement, not runtime coverage or support evidence.

## SparkEngine/Source Breakdown

### By Subsystem (Top-Level)

| Subsystem | Lines | % of Source |
|-----------|------:|:----------:|
| Graphics | 136021 | 34.4% |
| Engine (all subsystems) | 111047 | 28.1% |
| Utils | 48568 | 12.3% |
| Core | 41242 | 10.4% |
| Physics | 13294 | 3.3% |
| Audio | 7580 | 1.9% |
| Input | 4254 | 1.0% |
| SceneManager | 4078 | 1.0% |
| Enums | 1025 | 0.2% |
| Game | 3295 | 0.8% |
| Camera | 754 | 0.1% |

### Engine Subsystems (SparkEngine/Source/Engine/)

| Subsystem | Lines |
|-----------|------:|
| Networking | 18755 |
| AI | 14846 |
| ECS | 10073 |
| Scripting | 9041 |
| Gameplay | 8720 |
| Animation | 8671 |
| SaveSystem | 4767 |
| Modding | 3051 |
| Streaming | 2913 |
| UI | 2719 |
| Cinematic | 2256 |
| World | 1839 |
| Persistence | 1818 |
| Editor | 1737 |
| Dialogue | 1580 |
| Replay | 1354 |
| 2D | 1015 |
| Localization | 920 |
| Coroutine | 848 |
| Tween | 657 |
| Destruction | 656 |
| Loading | 594 |
| Mobile | 452 |
| Physics | 377 |
| VR | 329 |
| Events | 8 |

## ECS Architecture Metrics

| Metric | Count |
|--------|------:|
| Concrete component-group headers (`Engine/ECS/Components/*Components.h`) | 17 |
| Struct declarations in those headers | 81 |
| ECS systems | 28 |
| Execution order | Physics → Animation → AI → Audio → Lifecycle → Render |

Component provenance: this declaration inventory scans only the concrete
`*Components.h` files and matches whitespace-tolerant `struct` declarations.
It does not measure registration, runtime use, support, or readiness.

## Editor Metrics

| Metric | Count |
|--------|------:|
| `*Panel.h` class inventory | 64 |
| Total editor lines | 136047 |

## Testing Metrics

| Metric | Count |
|--------|------:|
| Test files | 860 |
| TEST() definitions | 11560 |
| Configured sanitizer workflow lanes | ASan + UBSan + LSan + TSan + MSan |

## Build System Metrics

| Metric | Count |
|--------|------:|
| CMake option() declarations | 35 |
| ENABLE_* feature toggles | 24 |
| Game modules | 11 |
| SDK public headers | 78 |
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
| `OpenGLDevice.cpp` | 3404 |
| `ModuleManager.cpp` | 2983 |
| `CrashHandler.cpp` | 2919 |
| `D3D11Device.cpp` | 2815 |
| `NetworkConnection.cpp` | 2632 |
| `VulkanDevice.cpp` | 2447 |
| `D3D12Device.cpp` | 2362 |
| `EngineSdkDiagnostics.cpp` | 2251 |
| `AngelScriptEngine.cpp` | 2201 |
| `SaveSystem.cpp` | 2186 |

### SparkEngine .h Files (by line count)

| File | Lines |
|------|------:|
| `RenderGraph.h` | 1504 |
| `Telemetry.h` | 1424 |
| `GraphicsEngine.h` | 1385 |
| `OnlineServices.h` | 1364 |
| `EngineSettings.h` | 1149 |
| `DataTableSystem.h` | 1141 |
| `NetworkManager.h` | 1123 |
| `AngelScriptEngine.h` | 959 |
| `SaveSystem.h` | 936 |
| `D3D12Types.h` | 898 |

### SparkEditor .cpp Files (by line count)

| File | Lines |
|------|------:|
| `EditorUI.cpp` | 4666 |
| `SceneViewPanel.cpp` | 3058 |
| `ProjectManager.cpp` | 2641 |
| `ProjectSettingsPanel.cpp` | 2400 |
| `HierarchyPanel.cpp` | 2072 |
| `CollaborativeEditSession.cpp` | 2057 |
| `BuildPipeline.cpp` | 1921 |
| `InspectorPanel.cpp` | 1848 |
| `GameViewPanel.cpp` | 1829 |
| `PerformanceProfiler.cpp` | 1818 |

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
