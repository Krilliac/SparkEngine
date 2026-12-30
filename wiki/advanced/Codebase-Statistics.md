# Codebase Statistics

Comprehensive metrics and analysis of the SparkEngine codebase, generated from
the exact tracked source tree.
This source inventory is not readiness evidence. The `stable-v1` Windows 11
x64 profile remains blocked and uncertified in `docs/site/readiness.json`.

## Code Volume

### Total Lines of Code

| Section | Lines |
|---------|------:|
| **SparkEngine/Source** | 390033 |
| **SparkEditor/Source** | 123827 |
| **GameModules** | 193012 |
| **External services** | 13844 |
| **Asset pipeline** | 6965 |
| **Tests** | 366106 |
| **SparkConsole/src** | 2668 |
| **SparkShaderCompiler/src** | 1731 |
| **Total C++ (excl. ThirdParty)** | **~1128368** |

### File Counts

| Category | Count |
|----------|------:|
| Header files (.h/.hh/.hpp/.hxx/.inl) | 1426 |
| Implementation files (.c/.cc/.cpp/.cxx/.mm) | 2165 |
| HLSL shader files | 44 |
| GLSL shader files | 14 |
| AngelScript files (.as) | 1 |
| Test-bearing implementation files (.cpp/.mm) | 859 |
| Wiki pages (.md) | 206 |

### Largest Top-Level Source Section

Graphics contains 135693 lines, or 34% of `SparkEngine/Source`. This is a source-inventory measurement, not runtime coverage or support evidence.

## SparkEngine/Source Breakdown

### By Subsystem (Top-Level)

| Subsystem | Lines | % of Source |
|-----------|------:|:----------:|
| Graphics | 135693 | 34.7% |
| Engine (all subsystems) | 110378 | 28.2% |
| Utils | 48389 | 12.4% |
| Core | 39513 | 10.1% |
| Physics | 13235 | 3.3% |
| Audio | 7506 | 1.9% |
| Input | 4227 | 1.0% |
| SceneManager | 4079 | 1.0% |
| Enums | 1025 | 0.2% |
| Game | 2212 | 0.5% |
| Camera | 754 | 0.1% |

### Engine Subsystems (SparkEngine/Source/Engine/)

| Subsystem | Lines |
|-----------|------:|
| Networking | 18620 |
| AI | 14839 |
| ECS | 10073 |
| Scripting | 9023 |
| Gameplay | 8719 |
| Animation | 8599 |
| SaveSystem | 4766 |
| Modding | 3050 |
| Streaming | 2913 |
| UI | 2719 |
| Cinematic | 2013 |
| World | 1839 |
| Persistence | 1814 |
| Editor | 1737 |
| Dialogue | 1580 |
| Replay | 1354 |
| 2D | 1015 |
| Localization | 920 |
| Coroutine | 848 |
| Tween | 657 |
| Destruction | 648 |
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
| Total editor lines | 123827 |

## Testing Metrics

| Metric | Count |
|--------|------:|
| Test files | 859 |
| TEST() definitions | 11481 |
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
| `OpenGLDevice.cpp` | 3389 |
| `ModuleManager.cpp` | 2978 |
| `CrashHandler.cpp` | 2919 |
| `D3D11Device.cpp` | 2815 |
| `NetworkConnection.cpp` | 2627 |
| `VulkanDevice.cpp` | 2447 |
| `D3D12Device.cpp` | 2349 |
| `AngelScriptEngine.cpp` | 2199 |
| `SaveSystem.cpp` | 2186 |
| `EngineSdkDiagnostics.cpp` | 1939 |

### SparkEngine .h Files (by line count)

| File | Lines |
|------|------:|
| `RenderGraph.h` | 1504 |
| `Telemetry.h` | 1424 |
| `GraphicsEngine.h` | 1385 |
| `OnlineServices.h` | 1338 |
| `EngineSettings.h` | 1149 |
| `DataTableSystem.h` | 1144 |
| `NetworkManager.h` | 1123 |
| `AngelScriptEngine.h` | 948 |
| `SaveSystem.h` | 936 |
| `D3D12Types.h` | 898 |

### SparkEditor .cpp Files (by line count)

| File | Lines |
|------|------:|
| `EditorUI.cpp` | 3602 |
| `SceneViewPanel.cpp` | 3058 |
| `ProjectManager.cpp` | 2614 |
| `CollaborativeEditSession.cpp` | 1933 |
| `HierarchyPanel.cpp` | 1924 |
| `BuildPipeline.cpp` | 1917 |
| `GameViewPanel.cpp` | 1786 |
| `PerformanceProfiler.cpp` | 1735 |
| `ProjectSettingsPanel.cpp` | 1726 |
| `VisualScriptPanel.cpp` | 1703 |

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
