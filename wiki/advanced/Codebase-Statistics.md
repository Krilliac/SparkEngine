# Codebase Statistics

Comprehensive metrics and analysis of the SparkEngine codebase, generated from
the exact tracked source tree.
This source inventory is not readiness evidence. The `stable-v1` Windows 11
x64 profile remains blocked and uncertified in `docs/site/readiness.json`.

## Code Volume

### Total Lines of Code

| Section | Lines |
|---------|------:|
| **SparkEngine/Source** | 384296 |
| **SparkEditor/Source** | 118318 |
| **GameModules** | 179083 |
| **External services** | 13829 |
| **Asset pipeline** | 6964 |
| **Tests** | 322337 |
| **SparkConsole/src** | 2544 |
| **SparkShaderCompiler/src** | 1731 |
| **Total C++ (excl. ThirdParty)** | **~1057535** |

### File Counts

| Category | Count |
|----------|------:|
| Header files (.h/.hh/.hpp/.hxx/.inl) | 1357 |
| Implementation files (.c/.cc/.cpp/.cxx/.mm) | 2102 |
| HLSL shader files | 44 |
| GLSL shader files | 14 |
| AngelScript files (.as) | 1 |
| Test-bearing implementation files (.cpp/.mm) | 798 |
| Wiki pages (.md) | 206 |

### Largest Top-Level Source Section

Graphics contains 133891 lines, or 34% of `SparkEngine/Source`. This is a source-inventory measurement, not runtime coverage or support evidence.

## SparkEngine/Source Breakdown

### By Subsystem (Top-Level)

| Subsystem | Lines | % of Source |
|-----------|------:|:----------:|
| Graphics | 133891 | 34.8% |
| Engine (all subsystems) | 108534 | 28.2% |
| Utils | 48389 | 12.5% |
| Core | 39529 | 10.2% |
| Physics | 12644 | 3.2% |
| Audio | 7236 | 1.8% |
| Input | 3986 | 1.0% |
| SceneManager | 4045 | 1.0% |
| Enums | 1025 | 0.2% |
| Game | 2212 | 0.5% |
| Camera | 606 | 0.1% |

### Engine Subsystems (SparkEngine/Source/Engine/)

| Subsystem | Lines |
|-----------|------:|
| Networking | 18200 |
| AI | 14496 |
| ECS | 10073 |
| Scripting | 8831 |
| Gameplay | 8719 |
| Animation | 8380 |
| SaveSystem | 4679 |
| Modding | 3038 |
| Streaming | 2785 |
| UI | 2719 |
| Cinematic | 1949 |
| World | 1839 |
| Persistence | 1814 |
| Editor | 1737 |
| Dialogue | 1511 |
| Replay | 1328 |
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
| ECS systems | 28 |
| Execution order | Physics → Animation → AI → Audio → Lifecycle → Render |

Component provenance: this declaration inventory scans only the concrete
`*Components.h` files and matches whitespace-tolerant `struct` declarations.
It does not measure registration, runtime use, support, or readiness.

## Editor Metrics

| Metric | Count |
|--------|------:|
| `*Panel.h` class inventory | 64 |
| Total editor lines | 118318 |

## Testing Metrics

| Metric | Count |
|--------|------:|
| Test files | 798 |
| TEST() definitions | 9729 |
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
| `OpenGLDevice.cpp` | 3302 |
| `ModuleManager.cpp` | 2972 |
| `CrashHandler.cpp` | 2919 |
| `D3D11Device.cpp` | 2775 |
| `NetworkConnection.cpp` | 2627 |
| `VulkanDevice.cpp` | 2444 |
| `D3D12Device.cpp` | 2336 |
| `AngelScriptEngine.cpp` | 2199 |
| `SaveSystem.cpp` | 2172 |
| `EngineSdkDiagnostics.cpp` | 1968 |

### SparkEngine .h Files (by line count)

| File | Lines |
|------|------:|
| `RenderGraph.h` | 1504 |
| `Telemetry.h` | 1424 |
| `GraphicsEngine.h` | 1375 |
| `OnlineServices.h` | 1338 |
| `EngineSettings.h` | 1149 |
| `NetworkManager.h` | 1123 |
| `AngelScriptEngine.h` | 948 |
| `DataTableSystem.h` | 948 |
| `SaveSystem.h` | 936 |
| `D3D12Types.h` | 898 |

### SparkEditor .cpp Files (by line count)

| File | Lines |
|------|------:|
| `SceneViewPanel.cpp` | 3631 |
| `EditorUI.cpp` | 3556 |
| `ProjectManager.cpp` | 2498 |
| `HierarchyPanel.cpp` | 1936 |
| `CollaborativeEditSession.cpp` | 1933 |
| `BuildPipeline.cpp` | 1917 |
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
