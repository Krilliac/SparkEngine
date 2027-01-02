/**
 * @file SparkEngineLinuxInit.cpp
 * @brief Shared POSIX startup, per-frame tick, and shutdown helpers (Linux + macOS).
 *
 * Split from SparkEngineLinux.cpp to keep files under the ~500-line guideline.
 * Contains module discovery, core-subsystem initialization, gameplay subsystem
 * registration, the common TickFrame, and the common shutdown sequence used by
 * the headless, SDL2 windowed, and no-SDL2 fallback paths. The main() entry
 * point stays in SparkEngineLinux.cpp.
 */
#include "SparkEngine.h"
#include "Platform.h"
#include "SparkEngineLinuxInternal.h"
#include "SparkEngineMacOS.h"
#include "RuntimePackage.h"
#include "EngineRuntime.h"
#include "ModuleManager.h"
#include "EngineContext.h"
#include "PlayScene.h"
#include "StandaloneLaunch.h"
#include "StandaloneSaves.h"
#include "EngineSettings.h"
#include "FaultIsolation.h" // SPARK_GUARDED_UPDATE / SubsystemFaultIsolator (mirrors SparkEngineWindows.cpp)
#include "EngineConsoleCommands.h"
#include "Engine/Events/EventSystem.h"
#include "Engine/SaveSystem/SaveSystem.h"
#include "Engine/Coroutine/CoroutineScheduler.h"
#include "Engine/Cinematic/Sequencer.h"
#include "Graphics/GraphicsEngine.h"
#include "Graphics/GraphicsConsoleCommands.h"
#include "Graphics/WorldBasicRenderer.h"
#include "Input/InputManager.h"
#include "Audio/AudioEngine.h"
#include "Audio/AudioBackendFactory.h"
#include "Utils/SparkConsole.h"
#include "Utils/ConsoleProcessManager.h"
#include "EngineSetup.h"
#include "Engine/ECS/Components.h"                 // ::World — engine-owned ECS world service
#include "SceneManager/ReflectedSceneSerializer.h" // -scene: Spark::LoadWorld
#include "AssetIntegration.h"
#include "GameplaySystemLifecycle.h"
#include "Core/Lifecycle/GameplayLifecycleShared.h"
#include "Graphics/WeatherSystem.h"
#include "Engine/World/TimeOfDaySystem.h"
#include "Engine/UI/UISystem.h"
#include "Engine/Dialogue/DialogueSystem.h"
#include "Engine/Modding/ModSystem.h"
#include "ModuleHotReload.h"
#include "Graphics/Neural/NeuralInference.h"
#include "Utils/Logger.h"
#include "Utils/LogMacros.h" // SPARK_LOG_*
#include "Utils/Assert.h"
#include "Utils/FreezeDetector.h" // SPARK_HEARTBEAT / SPARK_FREEZE_RECOVERY_*
#include "FixedTimestepAccumulator.h"
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#ifndef SPARK_PLATFORM_WINDOWS

static std::string g_linuxSceneProjectRoot;

static std::string PathToUtf8Linux(const std::filesystem::path& path)
{
    const std::u8string utf8 = path.generic_u8string();
    return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
}

static std::string ResolveModuleProjectRootLinux()
{
    std::error_code ec;
    const std::filesystem::path cwd = std::filesystem::current_path(ec);
    const std::filesystem::path safeCwd = ec ? std::filesystem::path{} : cwd;

    std::filesystem::path exeDir;
    ec.clear();
    const std::filesystem::path procExe = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec && !procExe.empty())
    {
        exeDir = procExe.parent_path();
    }
    else if (auto runtimeExeDir = Spark::RuntimePackage::GetExecutableDirectory(); !runtimeExeDir.empty())
    {
        exeDir = std::move(runtimeExeDir);
    }

    return Spark::ResolveModuleProjectRoot(safeCwd, exeDir);
}

static std::filesystem::path GetExecutableDirectoryLinux()
{
    if (auto executableDirectory = Spark::RuntimePackage::GetExecutableDirectory(); !executableDirectory.empty())
        return executableDirectory;
    return std::filesystem::current_path();
}

static bool HasArgument(int argc, char* argv[], std::string_view option)
{
    for (int i = 1; i < argc; ++i)
        if (argv[i] && option == argv[i])
            return true;
    return false;
}

static std::optional<std::string> ArgumentValue(int argc, char* argv[], std::string_view option)
{
    for (int i = 1; i + 1 < argc; ++i)
        if (argv[i] && option == argv[i] && argv[i + 1] && argv[i + 1][0] != '\0')
            return std::string(argv[i + 1]);
    return std::nullopt;
}

static bool LoadGameModulesLinux(ModuleManager& manager, int argc, char* argv[])
{
    auto& console = Spark::SimpleConsole::GetInstance();
    if (HasArgument(argc, argv, "-playScene"))
    {
        const auto path = ArgumentValue(argc, argv, "-playScene");
        auto* context = EngineContext::Get();
        if (!path || !context ||
            !Spark::ConfigurePlayScene(*context, *path, Spark::Standalone::launch.packaged,
                                       Spark::Standalone::launch.scripts))
        {
            console.LogError("-playScene requires a readable .sparkscene inside the active project");
            return false;
        }
    }
    const auto exeDir = GetExecutableDirectoryLinux();

    // 1. Check command line for specific module
    if (HasArgument(argc, argv, "-game"))
    {
        const auto module = ArgumentValue(argc, argv, "-game");
        if (!module)
        {
            console.LogError("-game requires a non-empty path");
            return false;
        }
        std::error_code error;
        if (!std::filesystem::is_regular_file(std::filesystem::u8path(*module), error) || error)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Core, "Explicit game module not found: %s", module->c_str());
            return false;
        }
        return manager.LoadModule(*module);
    }

    // 2. An explicit project manifest wins over the executable-directory fallback.
    if (HasArgument(argc, argv, "-manifest"))
    {
        const auto manifest = ArgumentValue(argc, argv, "-manifest");
        if (!manifest)
        {
            console.LogError("-manifest requires a non-empty path");
            return false;
        }
        std::error_code error;
        if (!std::filesystem::is_regular_file(std::filesystem::u8path(*manifest), error) || error)
        {
            console.LogError("Explicit module manifest not found: " + *manifest);
            return false;
        }
        return manager.LoadModulesFromManifest(*manifest);
    }

    // -scene without -game/-manifest is an explicit engine-only scene run (the
    // Windows host suppresses its project selector for the same reason). A
    // module found by the manifest or directory fallback below would take over
    // the loop and leave the requested scene unused.
    if (HasArgument(argc, argv, "-scene"))
    {
        console.LogInfo("[-scene] Engine-only scene run: implicit module discovery skipped");
        return false;
    }

    // 3. Check for the executable-directory module manifest.
    const auto manifestPath = exeDir / "spark.modules.json";
    std::error_code error;
    if (std::filesystem::is_regular_file(manifestPath, error) && !error)
    {
        const std::u8string utf8 = manifestPath.generic_u8string();
        return manager.LoadModulesFromManifest(std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size()));
    }

    // 4. Fall back to directory scan.
    const std::u8string utf8 = exeDir.generic_u8string();
    return manager.LoadModulesFromDirectory(std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size()));
}


// ===================================================================================
//                    Linux extracted helpers
// ===================================================================================

/**
 * @brief Common per-frame tick logic shared by SDL2 windowed and no-SDL2 fallback modes.
 *
 * Updates input, modules, gameplay/debug systems, and console processing.
 */
void TickFrame(float dt)
{
    SPARK_HEARTBEAT();

    // If the freeze detector requested recovery, skip this frame
    if (SPARK_FREEZE_RECOVERY_REQUESTED())
    {
        SPARK_FREEZE_RECOVERY_ACK();
        return;
    }

    // Advance the global fixed-timestep accumulator for deterministic fixed-rate updates.
    Spark::FixedTimestepAccumulator::GetInstance().Advance(dt);

    SPARK_GUARDED_UPDATE("Input", "Core", {
        if (GetEngineRuntime().input)
            GetEngineRuntime().input->Update();
    });

    static Spark::WorldMeshCache s_linuxSceneCache;
    static const std::string moduleProjectRoot = ResolveModuleProjectRootLinux();

    auto renderWorldWithCamera = [&](World& targetWorld)
    {
        auto* gfx = GetEngineRuntime().graphics.get();
        if (!gfx)
        {
            return;
        }
        using DirectX::XMConvertToRadians;
        using DirectX::XMLoadFloat3;
        using DirectX::XMMATRIX;
        using DirectX::XMMatrixLookAtLH;
        using DirectX::XMMatrixPerspectiveFovLH;
        using DirectX::XMMatrixRotationRollPitchYaw;
        using DirectX::XMVECTOR;
        using DirectX::XMVector3TransformNormal;
        using DirectX::XMVectorAdd;
        using DirectX::XMVectorSet;
        XMVECTOR eye = XMVectorSet(2.0f, 1.7f, -3.5f, 1.0f);
        XMVECTOR at = XMVectorSet(0.0f, 1.0f, 0.0f, 1.0f);
        XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
        float fov = 60.0f;
        float nearPlane = 0.1f;
        float farPlane = 6000.0f;
        EntityID fallbackCamera = entt::null;
        EntityID selectedCamera = entt::null;
        for (auto cameraEntity : targetWorld.GetEntitiesWith<Transform, Camera>())
        {
            const Camera* camera = targetWorld.GetComponent<Camera>(cameraEntity);
            if (!camera)
            {
                continue;
            }
            if (fallbackCamera == entt::null)
            {
                fallbackCamera = cameraEntity;
            }
            if (camera->isMainCamera)
            {
                selectedCamera = cameraEntity;
                break;
            }
        }
        if (selectedCamera == entt::null)
        {
            selectedCamera = fallbackCamera;
        }
        if (selectedCamera != entt::null)
        {
            const Transform* transform = targetWorld.GetComponent<Transform>(selectedCamera);
            const Camera* camera = targetWorld.GetComponent<Camera>(selectedCamera);
            if (transform && camera && camera->fov > 0.0f && camera->fov < 180.0f && camera->nearPlane > 0.0f &&
                camera->farPlane > camera->nearPlane)
            {
                const XMMATRIX rotation = XMMatrixRotationRollPitchYaw(XMConvertToRadians(transform->rotation.x),
                                                                       XMConvertToRadians(transform->rotation.y),
                                                                       XMConvertToRadians(transform->rotation.z));
                eye = XMLoadFloat3(&transform->position);
                const XMVECTOR forward = XMVector3TransformNormal(XMVectorSet(0, 0, 1, 0), rotation);
                up = XMVector3TransformNormal(XMVectorSet(0, 1, 0, 0), rotation);
                at = XMVectorAdd(eye, forward);
                fov = camera->fov;
                nearPlane = camera->nearPlane;
                farPlane = camera->farPlane;
            }
        }
        const XMMATRIX view = XMMatrixLookAtLH(eye, at, up);
        const int fbW = g_windowWidthOverride > 0 ? g_windowWidthOverride : 1280;
        const int fbH = g_windowHeightOverride > 0 ? g_windowHeightOverride : 720;
        const float aspect = static_cast<float>(fbW) / static_cast<float>(fbH);
        const XMMATRIX proj = XMMatrixPerspectiveFovLH(XMConvertToRadians(fov), aspect, nearPlane, farPlane);
        Spark::RenderWorldBasic(targetWorld, *gfx, s_linuxSceneCache, view, proj,
                                !g_linuxSceneProjectRoot.empty() ? g_linuxSceneProjectRoot : moduleProjectRoot);
    };

    if (GetEngineRuntime().moduleManager && GetEngineRuntime().moduleManager->HasInitializedModules())
    {
        const uint64_t frameSeqBefore =
            GetEngineRuntime().graphics ? GetEngineRuntime().graphics->GetPresentedFrameSequence() : 0;
        SPARK_GUARDED_UPDATE("Modules", "Core", {
            GetEngineRuntime().moduleManager->UpdateAll(dt);
            auto& fixedAcc = Spark::FixedTimestepAccumulator::GetInstance();
            const float fixedDt = fixedAcc.GetFixedTimestep();
            for (uint32_t i = fixedAcc.GetFixedStepCount(); i > 0; --i)
            {
                GetEngineRuntime().moduleManager->FixedUpdateAll(fixedDt);
            }
            GetEngineRuntime().moduleManager->RenderAll();
        });
        if (auto* gfx = GetEngineRuntime().graphics.get(); gfx && gfx->GetPresentedFrameSequence() == frameSeqBefore)
        {
            gfx->BeginFrame();
            if (auto* ctx = EngineContext::Get())
            {
                if (World* moduleWorld = ctx->GetWorld(); moduleWorld && moduleWorld->GetEntityCount() > 0)
                {
                    renderWorldWithCamera(*moduleWorld);
                }
            }
            gfx->EndFrame();
        }
    }
    else if (GetEngineRuntime().graphics)
    {
        auto* gfx = GetEngineRuntime().graphics.get();
        gfx->BeginFrame();
        if (auto* ctx = EngineContext::Get())
        {
            if (World* sceneWorld = ctx->GetWorld(); sceneWorld && sceneWorld->GetEntityCount() > 0)
            {
                renderWorldWithCamera(*sceneWorld);
            }
        }
        gfx->EndFrame();
    }

    if (GetEngineRuntime().moduleHotReload)
        GetEngineRuntime().moduleHotReload->PollChanges();

    // Pump the audio engine: advances source state machine (stops finished
    // sources), applies 3D spatialization, and processes distance attenuation.
    // Pre-existing bug: AudioEngine::Update was never called from the main
    // loop on any platform.
    SPARK_GUARDED_UPDATE("Audio", "Core", {
        if (GetEngineRuntime().audioEngine)
            GetEngineRuntime().audioEngine->Update(dt);
    });

    UpdateGameplaySystems(dt);
    UpdateDebugSystems(dt);
    SPARK_GUARDED_UPDATE("Console", "Core", {
        Spark::ConsoleProcessManager::GetInstance().ProcessCommands();
        Spark::SimpleConsole::GetInstance().Update();
    });
}

/**
 * @brief Register gameplay subsystems (Weather, UI, Dialogue, Modding) with EngineContext.
 *
 * Uses function-local statics so these objects live for the process lifetime
 * without polluting the global namespace.
 */
static void RegisterGameplaySubsystems()
{
    auto* ctx = EngineContext::Get();
    if (!ctx)
    {
        SPARK_LOG_ERROR(Spark::LogCategory::Core, "EngineContext is null — gameplay subsystems skipped");
        return;
    }

    static Spark::WeatherSystem s_weatherSystem;
    ctx->SetWeather(&s_weatherSystem);

    // TimeOfDay — singleton, registered with context for game-module access
    ctx->SetTimeOfDay(&Spark::TimeOfDaySystem::GetInstance());

    // Wire WeatherSystem to EventBus for WeatherChangedEvent publishing
    if (GetEngineRuntime().eventBus)
    {
        s_weatherSystem.SetEventBus(GetEngineRuntime().eventBus.get());
    }

    static Spark::UI::UISystem s_uiSystem;
    ctx->SetUI(&s_uiSystem);

    static Spark::DialogueSystem s_dialogueSystem;
    ctx->SetDialogue(&s_dialogueSystem);

    static Spark::ModSystem s_modSystem;
    ctx->SetModSystem(&s_modSystem);
}

/**
 * @brief Initialize engine core subsystems common to all Linux startup paths.
 *
 * Creates EngineContext, physics, core subsystem registration, save system,
 * coroutine scheduler, and gameplay subsystem registration.
 *
 * @param registerGameplay If true, registers Weather/UI/Dialogue/Modding and the windowed AssetRegistry.
 */
void InitLinuxCoreSubsystems(bool registerGameplay)
{
    EngineContext::SetOwned(
        std::make_unique<EngineContext>(GetEngineRuntime().graphics.get(), GetEngineRuntime().input.get(),
                                        GetEngineRuntime().timer.get(), GetEngineRuntime().eventBus.get()));

    auto* ctx = EngineContext::Get();
    if (!ctx)
    {
        SPARK_LOG_ERROR(Spark::LogCategory::Core, "EngineContext is null after SetOwned — Linux init stopped");
        return;
    }

    InitPhysics();
    GetEngineRuntime().CheckInitializationPointForTesting("host-physics");

    if (!g_noJobSystem)
    {
        Spark::EngineSetup::InitializeJobSystem(g_maxWorkerThreads);
    }
    else
    {
        SPARK_LOG_INFO(Spark::LogCategory::Core, "-no-jobsystem: JobSystem worker threads skipped");
    }

    if (!Spark::Standalone::InitializeSaves())
        Spark::SimpleConsole::GetInstance().LogWarning("SaveSystem initialization failed - save/load unavailable");
    ctx->SetSaveSystem(&Spark::SaveSystem::GetInstance());
    ctx->SetCoroutineScheduler(&Spark::CoroutineScheduler::GetInstance());

    if (!registerGameplay)
    {
        // Dedicated/headless modules still require CPU asset handle lookup and
        // cached file access. Do not create GraphicsEngine/AssetPipeline here.
        GetEngineRuntime().InitializeHeadlessAssetServices(*ctx);
    }

    // ECS world service — parity with InitEngineContext/InitHeadlessEngineContext
    // on Windows: modules reach the ECS only through IEngineContext::GetWorld().
    // Without it, headless/dedicated servers hand modules a null World and every
    // pawn-position read collapses to (0,0,0) (breaks TERRAFRONT region capture).
    // Owned by g_engineEcsWorld (SparkEngine.cpp); ShutdownEngine destroys it
    // after module ShutdownAll but before the module DLLs are unmapped.
    extern std::unique_ptr<::World> g_engineEcsWorld;
    g_engineEcsWorld = std::make_unique<::World>();
    ctx->SetWorld(g_engineEcsWorld.get());

    // AssetPipeline (owned by GraphicsEngine, exposed via EngineContext for SDK access)
    if (GetEngineRuntime().graphics && GetEngineRuntime().graphics->GetAssetPipeline())
    {
        ctx->SetAssetPipeline(GetEngineRuntime().graphics->GetAssetPipeline());
    }

    // Game modules compile and attach scripts in OnLoad, which runs before the
    // gameplay lifecycle stage, so the script engine is a core service.
    Spark::Core::Lifecycle::InitializeScriptingServiceImpl();

    // Initialize neural inference engine (GPU compute-based, no external ML deps)
    auto& neuralInference = Spark::Graphics::Neural::NeuralInferenceEngine::GetInstance();
    if (!neuralInference.Initialize())
    {
        SPARK_LOG_WARN(Spark::LogCategory::Core, "NeuralInferenceEngine::Initialize failed — continuing without ML");
    }
    ctx->RegisterSystem<Spark::Graphics::Neural::NeuralInferenceEngine>(&neuralInference);

    if (registerGameplay)
    {
        static Spark::AssetRegistry s_assetRegistry;
        ctx->SetAssetRegistry(&s_assetRegistry);
        RegisterGameplaySubsystems();
    }
}

/**
 * @brief Load game modules, initialize hot-reload watcher, and register console commands.
 *
 * Shared by all Linux startup paths. Handles module loading via LoadGameModulesLinux,
 * hot-reload setup, audio engine init (if windowed), and console command registration.
 *
 * @param argc Argument count from main().
 * @param argv Argument values from main().
 * @param initAudio If true, creates and initializes AudioEngine.
 */
void InitLinuxModulesAndCommands(int argc, char* argv[], bool initAudio)
{
    auto& console = Spark::SimpleConsole::GetInstance();

    // Initialize AudioEngine before modules so modules can use EngineContext::Get()->GetAudio()
    if (initAudio)
    {
        GetEngineRuntime().audioEngine = std::make_unique<AudioEngine>();
        if (SUCCEEDED(GetEngineRuntime().audioEngine->Initialize(32)))
        {
            console.LogInfo("AudioEngine initialized (32 sources)");
            if (auto* ctx = EngineContext::Get())
                ctx->SetAudio(GetEngineRuntime().audioEngine.get());
        }
        else
        {
            console.LogWarning("AudioEngine initialization failed");
            GetEngineRuntime().audioEngine.reset();
        }

        // Create cross-platform audio backend (OpenAL on Linux, wraps AudioEngine on Windows)
        GetEngineRuntime().audioBackend = Spark::Audio::CreateAudioBackend(Spark::Audio::AudioBackendType::Auto,
                                                                           GetEngineRuntime().audioEngine.get());
        if (GetEngineRuntime().audioBackend && !GetEngineRuntime().audioBackend->IsAvailable() &&
            !GetEngineRuntime().audioBackend->Initialize(32))
        {
            console.LogWarning("Cross-platform audio backend initialization failed; sequencer audio will be silent");
        }
        Spark::Cinematic::SequencerManager::GetInstance().SetAudioBackend(GetEngineRuntime().audioBackend.get());
    }
    else
    {
        Spark::Cinematic::SequencerManager::GetInstance().SetAudioBackend(nullptr);
    }

    GetEngineRuntime().moduleManager = std::make_unique<ModuleManager>();

    if (LoadGameModulesLinux(*GetEngineRuntime().moduleManager, argc, argv))
    {
        const bool moduleInitializationSucceeded =
            GetEngineRuntime().moduleManager->InitializeAll(EngineContext::Get());
        const size_t initializedModules = GetEngineRuntime().moduleManager->GetInitializedModuleCount();
        if (moduleInitializationSucceeded)
            console.LogSuccess("Loaded " + std::to_string(initializedModules) + " module(s)");
        else
            console.LogError("Module initialization failed; " + std::to_string(initializedModules) +
                             " module(s) initialized");
        if (initializedModules > 0)
        {
            SPARK_LOG_INFO(Spark::LogCategory::Core, "SPARK_MODULE_READY count=%zu", initializedModules);
            std::fprintf(stdout, "SPARK_MODULE_READY count=%zu\n", initializedModules);
            std::fflush(stdout);
        }
    }
    else
    {
        console.LogWarning("No game modules found. Running engine-only mode.");
    }

    // Module hot-reload watcher
    GetEngineRuntime().moduleHotReload = std::make_unique<Spark::ModuleHotReloadManager>();
    GetEngineRuntime().moduleHotReload->Initialize(GetEngineRuntime().moduleManager.get(), EngineContext::Get());
    GetEngineRuntime().moduleHotReload->WatchAllLoadedModules();
    GetEngineRuntime().moduleHotReload->Start();

    // Console commands
    if (GetEngineRuntime().graphics)
        Spark::Graphics::RegisterGraphicsConsoleCommands(*GetEngineRuntime().graphics);
    Spark::RegisterEngineConsoleCommands(GetEngineRuntime().moduleManager.get(), GetEngineRuntime().audioEngine.get(),
                                         GetEngineRuntime().moduleHotReload.get());
    Spark::SubsystemFaultIsolator::GetInstance().RegisterConsoleCommands();
    Assert::RegisterConsoleCommands();

    LogMissingModuleWarnings();
}

bool LoadLinuxLaunchScene(int argc, char* argv[])
{
    if (HasArgument(argc, argv, "-playScene"))
    {
        // The module already consumed the editor image during OnLoad. Require
        // successful game startup here, including on the no-SDL fallback host.
        return GetEngineRuntime().moduleManager && GetEngineRuntime().moduleManager->HasInitializedModules();
    }
    if (!HasArgument(argc, argv, "-scene"))
        return true;

    auto& console = Spark::SimpleConsole::GetInstance();
    const auto scenePath = ArgumentValue(argc, argv, "-scene");
    if (!scenePath)
    {
        console.LogError("[-scene] requires a non-empty scene path");
        return false;
    }

    // LoadGameModulesLinux skips implicit discovery for -scene and main()
    // rejects -scene with -game/-manifest, so a module here means the launch
    // contract was bypassed: the module would own the loop, not the scene.
    if (GetEngineRuntime().moduleManager && GetEngineRuntime().moduleManager->HasInitializedModules())
    {
        console.LogError("[-scene] A game module is active; the requested scene cannot run");
        return false;
    }

    // Load straight into the engine-owned ECS world that EngineContext already
    // publishes, so console commands and systems operate on the scene that runs
    // and ShutdownEngine tears it down with every other engine-lifetime object.
    // LoadWorld replaces the world only when a candidate fully deserializes.
    extern std::unique_ptr<::World> g_engineEcsWorld;
    std::string loadError;
    if (!g_engineEcsWorld || !Spark::LoadWorld(*g_engineEcsWorld, *scenePath, &loadError))
    {
        console.LogError("[-scene] Failed to load '" + *scenePath + "'" + (loadError.empty() ? "" : ": " + loadError));
        return false;
    }

    g_linuxSceneProjectRoot.clear();
    {
        std::error_code ec;
        std::filesystem::path dir = std::filesystem::u8path(*scenePath).lexically_normal().parent_path();
        while (!dir.empty())
        {
            if (dir.filename() == "Scenes")
            {
                const std::filesystem::path candidateRoot = dir.parent_path();
                if (!candidateRoot.empty() && std::filesystem::is_directory(candidateRoot / "Assets", ec) && !ec)
                {
                    g_linuxSceneProjectRoot = PathToUtf8Linux(candidateRoot);
                }
                break;
            }
            const std::filesystem::path parent = dir.parent_path();
            if (parent == dir)
            {
                break;
            }
            dir = parent;
        }
    }

    const size_t entityCount = g_engineEcsWorld->GetEntityCount();
    size_t renderableCount = 0;
    for ([[maybe_unused]] auto entity : g_engineEcsWorld->GetEntitiesWith<Transform, MeshRenderer>())
        ++renderableCount;
    console.LogSuccess("[-scene] Loaded '" + *scenePath + "' (" + std::to_string(entityCount) + " entities)");

    // Machine-readable record parsed by cmake/RunSparkLinuxScenePreview.cmake.
    std::fprintf(stdout, "SPARK_SCENE_LOADED entities=%zu renderables=%zu\n", entityCount, renderableCount);
    std::fflush(stdout);
    return true;
}

/**
 * @brief Common shutdown sequence for all Linux startup paths.
 */
bool ShutdownLinuxAfterPreflight()
{
    // Every Linux loop reaches this function only after a successful
    // CanShutdownEngine checkpoint. Commit without a second fallible gate.
    GetEngineRuntime().moduleHotReload.reset();
    Spark::SimpleConsole::GetInstance().LogInfo("Shutting down...");
    return ShutdownEngineAfterPreflight();
}

#endif // !SPARK_PLATFORM_WINDOWS
