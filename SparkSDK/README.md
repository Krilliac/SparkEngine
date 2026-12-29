# SparkEngine SDK

The SparkEngine SDK is the public contract for standalone C++ game modules. It
contains the `Spark::IModule` interface, the host context, the fixed-layout
module compatibility descriptor, and the CMake helper used to build a module
against an installed engine package.

## Consume an installed SDK

For Windows game modules, install the smaller `game-sdk` component from
the matching engine build. It includes public headers, module CMake helpers,
`SparkRuntime.dll` and its import library. An engine checkout and the static
tool archive are unnecessary for the consumer.

```powershell
cmake --install <engine-build> --prefix <spark-sdk> --config Release --component game-sdk
```

Use `find_package(SparkEngine CONFIG REQUIRED COMPONENTS GameModules)`
and `spark_add_game_module` in the Windows consumer. Deploy the game DLL and
its generated `.sparkabi` file beside a matching host and `SparkRuntime.dll`.
Install the runtime and samples separately to obtain the player and assets.

### Build the public scene templates

SDK ABI v17 publishes utility, JSON and area networking headers and extends
the native input, graphics, physics, networking and diagnostics bridges. The
99 context slots retain their order. Rebuild modules and sidecars with the host.

SDK ABI v16 added scene controls for time, weather, audio and streaming, ten
built-in state rules, and native physics and gameplay bridges. `SparkGame`,
`SparkGameVisualScript`, `SparkGameOpenWorld`, `SparkGameRPG`, `SparkGameARPG`,
and `SparkGameRacing` join `SparkGameRTS`, `SparkGamePlatformer`, `SparkGameFPS`
and all nine starter templates as consumers of the public `GameModules`
component. With a matching engine
build and a fresh scratch directory, verify the minimal installation and
standalone module builds from the repository root.

```powershell
SparkAutomation --verify-installed-game-sdk --engine-build-dir <engine-build> --repo-root . `
    --scratch-dir <scratch> --config Release --json-report <scratch>/report.json --junit-report <scratch>/report.xml
```

Use `--module EmptyProject` for just the template. These checks verify the
binaries and their sidecars. Running a scene requires a matching host.

### Full development package

Install the `sdk` component together with its declared `runtime` dependency
from a configured engine build, then point a standalone project at its CMake
package directory. CPack resolves component dependencies; direct CMake installs
must select each component explicitly:

```powershell
cmake --install <engine-build> --prefix <spark-sdk> --config Release --component runtime
cmake --install <engine-build> --prefix <spark-sdk> --config Release --component sdk
cmake -S <my-game> -B <my-game>/build `
    -DSparkEngine_DIR="<spark-sdk>/lib/cmake/SparkEngine"
cmake --build <my-game>/build --config Release
```

The project should use the installed package and the module helper:

```cmake
find_package(SparkEngine CONFIG REQUIRED)
spark_add_game_module(MyGame Source/GameModule.cpp Source/GameModule.h)
target_include_directories(MyGame PRIVATE Source)
```

Do not add the engine checkout's `SparkEngine/Source` or `SparkSDK/Include`
directories to a standalone project. If a module needs either path, it is no
longer proving the installed SDK contract.

## Public headers and ABI

The single-include entry point is:

```cpp
#include <Spark/SparkSDK.h>
```

The SDK ABI version is `SPARK_SDK_VERSION`. It is an exact-match contract: a
module built against a different version is incompatible and must be rebuilt
against the installed headers. Every module also emits a sibling `.sparkabi`
descriptor. The host validates that fixed-layout descriptor before calling a
module factory, so an incompatible module is rejected before module code runs.

Use `SPARK_IMPLEMENT_MODULE` in exactly one source file to provide the exported
`CreateModule`, `DestroyModule`, and compatibility entry points.

`Spark/GameTypes.h` owns the shared gameplay enum declarations. FPS consumes
these public types directly; `Enums/GameSystemEnums.h` in the engine is only a
compatibility include. Do not copy the declarations into a module. Their names,
underlying types and numeric values are unchanged, so this extraction did not
change the SDK ABI.

`Spark/StateMachine.h` (the `Spark::StateMachine<StateID>` template) and
`Spark/AngleUtils.h` (constexpr radian helpers) follow the same rule: the SDK
owns the header-only definitions and the engine's `Utils/StateMachine.h` and
`Utils/AngleUtils.h` only include them. Neither has virtual functions or crosses
the module boundary, so they are outside the pinned ABI surface.

`Spark/UiTheme.h` is a header-only reader for the host's UI theme (colours,
UI scale, Reduce motion and High Contrast state, and the Spark fonts), which
the engine publishes through the injected ImGui context's `ImGuiIO::UserData`.
It is not included by `SparkSDK.h` and compiles only when the module defines
`SPARK_HAS_IMGUI`. When the host published no block or a block of another
layout, colours fall back to the caller's value and fonts to the current ImGui
font. The header exports
no symbols, so it is outside the pinned ABI surface and adding it did not bump
`SPARK_SDK_VERSION`. See `API-REFERENCE.md` for the accessors.

Use `IEngineContext::GetConsole()` for module command registration and
in-game console output (`IConsole::Print`, SDK v8), and `Spark/ModuleLog.h` for
logging. Track only successful registrations and remove them in `OnUnload()`
before releasing module state or its context. Code without the context at hand
can use `Spark::ModuleLog::Bind(context)` from `OnLoad` (unbind at the end of
`OnUnload`) and the context-free `ModuleLog` helpers. ARPG, RPG, Racing,
OpenWorld, RTS, Platformer and FPS use these public services for commands and
logging.
The bound context is borrowed: stop module worker callbacks before unbinding it;
an atomic pointer does not extend the host context's lifetime. The SDK-only
package consumers check binding across translation units and separate shared
libraries. FPS's always-on preconditions also use this logger, with a stderr
diagnostic and unconditional termination even when the logger is unavailable.

### Build SparkGameFPS against an installed SDK

From a checkout containing the FPS sample, set `SPARK_PREFIX` to the matching
installed SDK prefix and use the same compiler and configuration as the host.

```sh
cmake -S GameModules/SparkGameFPS -B build/installed-fps -DCMAKE_PREFIX_PATH="$SPARK_PREFIX"
cmake --build build/installed-fps --config Release --target SparkGameFPS
```

The standalone build compiles the production sources with the module headers
and a copy of the installed `include/Spark` tree. The separate link step uses
the package's exported targets and writes the module's `.sparkabi` sidecar.
Windows modules link the `Spark::SparkRuntime` import target and share the
player's engine services. The optional editor and ImGui integration remain
available in-tree. The full development package still provides the static
engine library for tools and tests.

### Changing the SDK ABI (maintainers)

The binary surface a module compiles against — every SDK interface's virtuals
in vtable order, the `ModuleInfo` and compatibility-descriptor layouts, the
module-ABI macros and factory typedefs — is pinned in
`SparkSDK/ABI/sdk-abi-surface.json` and checked by
`python3 SparkSDK/Tools/sdk_abi_surface.py check` (ctest `SparkSDKABISurface`).
It fails when that surface changes without a `SPARK_SDK_VERSION` bump, when a
bump was not re-pinned, when `EngineContextVirtualCount` is stale, or when
`Spark/Version.h` lacks a `// vN:` note for the current version. To make an ABI
change: bump `SPARK_SDK_VERSION`, add the `// vN:` note, re-pin the
`static_assert` layout blocks in `Spark/IModule.h` and `Spark/ModuleABI.h`, then
run `python3 SparkSDK/Tools/sdk_abi_surface.py update`. The `.sparkabi` sidecar
values are derived from `Spark/Version.h` and `Spark/ModuleABI.h` by
`cmake/SparkGameModule.cmake`, so no CMake edit is needed.

## Package contents

The SDK component includes:

- public headers under `include/Spark/`;
- exported CMake targets and `spark_add_game_module` under
  `lib/cmake/SparkEngine/`;
- `LICENSE.txt` and `THIRD_PARTY_NOTICES.txt` under
  `share/SparkEngine/sdk/`;
- this README, `API-REFERENCE.md`, and `MIGRATION.md`; and
- a buildable `EmptyProject` example under
  `share/SparkEngine/sdk/examples/EmptyProject/`.

The `runtime` dependency provides the host and shared runtime libraries. In
SDL2 builds, the SDK exports its CMake target while the runtime supplies its
shared library, so installing `sdk` alone cannot provide a usable package.
Install `tools` as well when generating a project with the installed spark-cli.

On Windows and Linux, the `SDKConsumer_InstalledEmptyProjectTemplate` CTest
installs the `runtime`, `sdk`, and `tools` components and builds that example
from the installed copy, in the engine's configuration. The test fails if any header,
library or flag path the build resolves points into the engine source or build
tree. It also fails if the module's `.sparkabi` sidecar would be rejected by
the host's pre-load check. This test is registered only when
`BUILD_GAME_MODULES` is on.

The installed package also contains the engine libraries required by the
exported targets. The SDK package is a consumer surface, not a declaration
that every engine subsystem or game module is stable on every platform.

## Compatibility diagnostics

When a module is rejected, inspect the host's module-load diagnostic and the
module's `.sparkabi` sidecar. The stable-v1 module ABI is exact-match only;
there is no N-1 load or migration path. The diagnostic names the failing
sidecar field, the value the host expects, and the value the module declares,
for example:

```text
Module 'libMyGame.so' rejected before OS load: SDK ABI version mismatch: field 'sdk_version' host expects 5, module declares 4; stable-v1 module ABI is exact-match only (N-1 modules are not loaded); rebuild the module against this host's Spark SDK and toolchain
```

The checked fields are `struct_size`, `magic`, `format`, `sdk_version`,
`runtime_abi_version`, `compiler_family`, `compiler_abi_version`,
`cxx_language_level`, `runtime_library`, `iterator_debug_level`, and
`pointer_size`. Recompile the module with the same supported toolchain
and SDK package; do not work around the check by copying private engine headers
or libraries into the consumer project.
