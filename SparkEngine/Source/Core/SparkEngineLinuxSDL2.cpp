/**
 * @file SparkEngineLinuxSDL2.cpp
 * @brief SDL2 windowed-mode bring-up: window/backend selection and RunSDL2Windowed (Linux + macOS).
 *
 * Split from SparkEngineLinux.cpp to keep files under the ~500-line guideline.
 * Contains graphics-backend selection (Vulkan/OpenGL/Metal), SDL window and GL
 * context creation with the Vulkan→OpenGL fallback, and subsystem initialization
 * for the windowed path. The event pump and main loop live in
 * SparkEngineLinuxSDL2Events.cpp; shared helpers in SparkEngineLinuxInit.cpp.
 */
#include "SparkEngine.h"
#include "Platform.h"
#include "SparkEngineLinuxInternal.h"
#include "SparkEngineMacOS.h"
#include "StartupSplash.h"
#include "RuntimePackage.h"
#include "EngineRuntime.h"
#include "ModuleManager.h"
#include "EngineContext.h"
#include "EngineSettings.h"
#include "GraphicsPresets.h"
#include "Engine/Events/EventSystem.h"
#include "Graphics/GraphicsEngine.h"
#include "Graphics/RHI/RHIBridge.h"
#include "Graphics/RHI/RHIFactory.h"
#include "Graphics/RHI/RHIDevice.h"
#include "Input/InputManager.h"
#include "Utils/Timer.h"
#include "Utils/SparkConsole.h"
#include "Utils/Logger.h"
#include "Utils/LogMacros.h" // SPARK_LOG_*
#include "Utils/FreezeDetector.h"
#include "Utils/HitchDetector.h"
#include "Utils/BenchmarkFramework.h"
#include "Utils/AssetStallDetector.h"
#include "Core/AssetValidator.h"
#include "Utils/NetworkHealthMonitor.h"
#include "Utils/GPUResourceLeakDetector.h"
#include "Utils/InvalidStateDetector.h"
#include "Utils/Assert.h"
#ifdef SPARK_SDL2_AVAILABLE
#include <SDL.h>
#include <SDL_vulkan.h>
#endif
#include <cstring>
#include <cstdlib>
#include <memory>
#include <filesystem>
#include <string>
#include <vector>

#ifndef SPARK_PLATFORM_WINDOWS
#ifdef SPARK_SDL2_AVAILABLE

/**
 * @brief Request the OpenGL context GLDevice needs before an SDL_WINDOW_OPENGL window is created.
 *
 * GLDevice refuses contexts below 4.5 core (HasRequiredGLVersion), so asking SDL for exactly that
 * makes an unsuitable driver fail at SDL_GL_CreateContext with a clear SDL error instead of later
 * inside the RHI. Mesa llvmpipe provides 4.5 core, so software rendering under Xvfb is unaffected.
 */
static void SetOpenGLWindowAttributes()
{
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 5);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
}

/**
 * @brief Construct and initialize GraphicsEngine against the given window /
 *        native render handle. Logs the outcome via SimpleConsole.
 *
 * Extracted so the caller (RunSDL2Windowed) can detect a backend fallback
 * (e.g. Vulkan requested → OpenGL selected by RHIBridge) and recreate the
 * window + graphics pair with the correct SDL window flag.
 */
static HRESULT InitializeGraphicsForWindow(SDL_Window* window, void* nativeRenderHandle)
{
    GetEngineRuntime().graphics = std::make_unique<GraphicsEngine>();

    // On macOS+Metal the RHI needs an NSView/CAMetalLayer, not the SDL_Window.
    // nativeRenderHandle overrides the window when set; otherwise the window
    // itself is passed through (Vulkan/OpenGL/Linux paths).
    void* rhiHandle = nativeRenderHandle ? nativeRenderHandle : static_cast<void*>(window);
    HRESULT hr = GetEngineRuntime().graphics->Initialize(static_cast<Spark::NativeWindowHandle>(rhiHandle));
    auto& console = Spark::SimpleConsole::GetInstance();
    if (SUCCEEDED(hr))
        console.LogInfo("Graphics engine initialized (RHI backend).");
    else
        console.LogError("Graphics engine initialization failed for the render window.");
    return hr;
}

/**
 * @brief Initialize SDL2 windowed-mode subsystems: input, engine context,
 *        modules, audio, and console commands.
 *
 * GraphicsEngine must already be constructed and initialized by the caller.
 * The caller owns that step because a Vulkan→OpenGL fallback may require
 * recreating the window before graphics init succeeds against the right
 * surface type.
 *
 * @param window The SDL2 window (already created by the caller).
 * @param argc Argument count from main().
 * @param argv Argument values from main().
 */
static bool InitializeSDL2Subsystems(SDL_Window* window, int argc, char* argv[])
{
    auto& settings = EngineSettings::GetInstance();

    // Respect custom values and legacy INIs whose saved label no longer
    // matches their individual controls. Apply only a complete named preset.
    const int tier = Spark::GraphicsPresets::DetectPreset(settings);
    if (tier >= 0 && tier < 4 && tier == settings.Rendering().qualityPreset && GetEngineRuntime().graphics)
    {
        GetEngineRuntime().graphics->SetQualityPreset(static_cast<QualityPreset>(tier));
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "Applied saved graphics preset %d", tier);
    }

    // Core engine objects (graphics is already initialized by the caller)
    GetEngineRuntime().timer = std::make_unique<Timer>();
    GetEngineRuntime().eventBus = std::make_unique<Spark::EventBus>();
    GetEngineRuntime().input = std::make_unique<InputManager>();
    GetEngineRuntime().input->Initialize(static_cast<HWND>(window));

    // Engine context, physics, core subsystems, gameplay subsystems
    InitLinuxCoreSubsystems(/*registerGameplay=*/true);

    // Prime only the host command registry before module OnLoad callbacks.
    // Full InitConsole publishes EngineStartEvent and must remain after modules.
    Spark::SimpleConsole::GetInstance().Initialize();

    // Modules, audio, console commands
    InitLinuxModulesAndCommands(argc, argv, /*initAudio=*/true);

    // Update window title with primary module name (only if we have a window —
    // the windowless NullRHIDevice fallback path sets window = nullptr).
    if (window && GetEngineRuntime().moduleManager)
    {
        auto* primary = GetEngineRuntime().moduleManager->GetPrimaryModule();
        if (primary)
        {
            auto info = primary->GetModuleInfo();
            std::string title = std::string("Spark Engine - ") + info.name;
            SDL_SetWindowTitle(window, title.c_str());
        }
    }

    settings.RegisterConsoleCommands();
    Spark::FreezeDetector::GetInstance().RegisterConsoleCommands();
    Spark::FreezeDetector::GetInstance().Start();
    Spark::HitchDetector::GetInstance().RegisterConsoleCommands();
    Spark::BenchmarkFramework::GetInstance().RegisterConsoleCommands();
    Spark::AssetStallDetector::GetInstance().RegisterConsoleCommands();
    Spark::AssetValidator::GetInstance().RegisterConsoleCommands();
    Spark::NetworkHealthMonitor::GetInstance().RegisterConsoleCommands();
    Spark::GPUResourceLeakDetector::GetInstance().RegisterConsoleCommands();
    Spark::InvalidStateDetector::GetInstance().RegisterConsoleCommands();
    Assert::RegisterConsoleCommands();

    // Complete debug/gameplay/daemon initialization and publish EngineStartEvent
    // only after modules and their host callbacks are live.
    return InitConsole();
}

/**
 * @brief Run the engine in SDL2 windowed mode (Linux).
 *
 * Creates an SDL2 window, initializes all engine subsystems, runs the
 * main loop, and cleans up SDL resources on exit.
 */
int RunSDL2Windowed(int argc, char* argv[])
{
    Spark::SimpleConsole::GetInstance().LogInfo("=== Spark Engine (Linux Build) ===");

#ifdef SPARK_EGL_SUPPORT
    // EGL builds of GLDevice only detect a host-owned *EGL* context; with
    // SDL2's default GLX backend they would bootstrap their own EGL pbuffer,
    // which conflicts with SDL2's current GLX context (eglMakeCurrent
    // EGL_BAD_ACCESS 0x3002). Force SDL2 onto EGL so the window context is
    // reused directly. Builds without EGL use GLDevice's GLX reuse path and
    // must NOT force EGL: on hosts without libEGL SDL_CreateWindow then fails
    // and an explicit OpenGL request would lose its window.
    SDL_SetHint(SDL_HINT_VIDEO_X11_FORCE_EGL, "1");
#endif

    const bool sdlInitOk = (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_TIMER | SDL_INIT_GAMECONTROLLER) == 0);
    if (!sdlInitOk)
    {
        // SDL_Init can fail on sandboxed hosts with no display server, no
        // joystick subsystem, or when dbus/udev aren't reachable. Fall
        // through to the windowless / NullRHIDevice path instead of
        // aborting — the engine is still useful for running game logic,
        // physics, scripting, and networking headlessly.
        SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                       "SDL_Init failed: %s — falling back to windowless / NullRHIDevice mode", SDL_GetError());
    }

    if (sdlInitOk)
    {
        Spark::StartupSplashContext splashContext;
        splashContext.arguments.reserve(static_cast<size_t>(argc));
        for (int i = 0; i < argc; ++i)
            splashContext.arguments.emplace_back(argv[i] ? argv[i] : "");
        splashContext.headless = g_headlessMode;
        splashContext.automatedTest = g_testFrameLimit > 0;
        splashContext.executableDirectory = Spark::RuntimePackage::GetExecutableDirectory();
        if (splashContext.executableDirectory.empty())
        {
            std::error_code error;
            splashContext.executableDirectory = std::filesystem::current_path(error);
        }
        Spark::PlayStartupSplash(splashContext);
    }

    auto& settings = EngineSettings::GetInstance();
    settings.Load();

    int winW = g_windowWidthOverride > 0 ? g_windowWidthOverride : settings.Graphics().windowWidth;
    int winH = g_windowHeightOverride > 0 ? g_windowHeightOverride : settings.Graphics().windowHeight;

    // Decide which graphics backend to use *before* creating the window.
    // SDL2 requires the backend-specific flag at window creation time:
    // SDL_WINDOW_VULKAN for Vulkan, SDL_WINDOW_OPENGL for OpenGL. There
    // is no way to retrofit a Vulkan surface onto an OpenGL window (or
    // vice versa) after the fact, so this decision is one-shot.
    //
    // GetRecommendedBackend() honors SPARK_DISABLE_VULKAN / _OPENGL /
    // _D3D11 env-var escape hatches, so users who hit a broken Vulkan
    // ICD can set SPARK_DISABLE_VULKAN=1 and this branch will pick
    // OpenGL instead — matching what the RHIBridge will also choose.
    bool preferVulkan = false;
    bool preferMetal = sdlInitOk && Spark::MacOS::ShouldPreferMetal();
    if (sdlInitOk)
    {
        const char* sdlDriver = SDL_GetCurrentVideoDriver();
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "SDL2 video driver: %s", sdlDriver ? sdlDriver : "<null>");

        const auto recommended = Spark::RHI::RHIBridge::GetRecommendedBackend();
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "RunSDL2Windowed: recommended backend = %s",
                       Spark::RHI::GetBackendName(recommended));

        // Drivers that don't support Vulkan at all (SDL_Vulkan_LoadLibrary
        // will always fail against them). Detect upfront so we don't even
        // attempt the Vulkan path — makes the log cleaner on headless CI
        // and sandboxed hosts where x11 isn't reachable.
        const bool driverHasVulkan =
            sdlDriver && (std::strcmp(sdlDriver, "x11") == 0 || std::strcmp(sdlDriver, "wayland") == 0 ||
                          std::strcmp(sdlDriver, "cocoa") == 0 || std::strcmp(sdlDriver, "windows") == 0 ||
                          std::strcmp(sdlDriver, "KMSDRM") == 0);

        if (!preferMetal && recommended == Spark::RHI::GraphicsBackend::Vulkan && driverHasVulkan)
        {
            // Try to load libvulkan through SDL. If it isn't installed
            // on this host, fall straight back to OpenGL and tell the
            // engine the same via the existing env-var opt-out, so
            // RHIBridge doesn't try to spin up VulkanDevice only to
            // discover libvulkan isn't there.
            if (SDL_Vulkan_LoadLibrary(nullptr) == 0)
            {
                preferVulkan = true;
                SPARK_LOG_INFO(Spark::LogCategory::Graphics, "SDL2 Vulkan loader initialized — creating Vulkan window");
            }
            else
            {
                SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                               "SDL_Vulkan_LoadLibrary failed: %s — falling back to OpenGL", SDL_GetError());
                setenv("SPARK_DISABLE_VULKAN", "1", /*overwrite=*/1);
            }
        }
        else if (recommended == Spark::RHI::GraphicsBackend::Vulkan && !driverHasVulkan)
        {
            SPARK_LOG_INFO(Spark::LogCategory::Graphics,
                           "SDL2 driver '%s' has no Vulkan support — falling back to OpenGL",
                           sdlDriver ? sdlDriver : "<null>");
            setenv("SPARK_DISABLE_VULKAN", "1", /*overwrite=*/1);
        }
    }

    if (sdlInitOk && !preferVulkan && !preferMetal)
    {
        // OpenGL path — set attributes before window creation (required
        // for Mesa llvmpipe and other software rasterizers).
        SetOpenGLWindowAttributes();
    }

    // If SDL itself failed to initialize, or RHIBridge recommends no GPU
    // backend at all (e.g. under gVisor), this host cannot render, so the run
    // deliberately stays windowless on NullRHIDevice. Every other run attempts
    // a window: a failed SDL_CreateWindow reports its reason through
    // SDL_GetError() (for example the offscreen driver's "Could not load EGL
    // library") and fails startup below instead of degrading.
    const bool noGpuBackend =
        !sdlInitOk || ((!preferVulkan && !preferMetal) &&
                       (Spark::RHI::RHIBridge::GetRecommendedBackend() == Spark::RHI::GraphicsBackend::None));
    if (noGpuBackend)
    {
        SPARK_LOG_INFO(Spark::LogCategory::Graphics,
                       "No GPU backend available — skipping SDL window creation, running on NullRHIDevice");
    }

    Uint32 windowFlags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;
    if (settings.Graphics().fullscreen)
        windowFlags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    if (preferMetal)
        windowFlags |= Spark::MacOS::GetMetalWindowFlag();
    else if (preferVulkan)
        windowFlags |= SDL_WINDOW_VULKAN;
    else
        windowFlags |= SDL_WINDOW_OPENGL;

    // Set when this windowed run attempted to create its window, Metal view
    // or GL context and failed. Such a run must not quietly continue on
    // NullRHIDevice and exit 0: that is how a missing libEGL once turned every
    // Linux windowed OpenGL launch into an unnoticed headless run. Hosts with
    // no GPU backend at all take the noGpuBackend path above instead, and a
    // deliberately windowless run passes -headless.
    bool windowSurfaceLost = false;

    // Set when the window and context exist but GraphicsEngine could not bring
    // up a render device for them (RHIBridge refuses the silent headless
    // fallback for a windowed surface). Refused below for the same reason.
    bool graphicsInitFailed = false;

    SDL_Window* window = nullptr;
    if (!noGpuBackend)
    {
        window =
            SDL_CreateWindow("Spark Engine", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, winW, winH, windowFlags);
        if (!window)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "SDL_CreateWindow failed: %s", SDL_GetError());
            windowSurfaceLost = true;
            if (preferVulkan)
            {
                SDL_Vulkan_UnloadLibrary();
                preferVulkan = false;
            }
        }
    }

    // On macOS, extract a Metal-capable view so MetalDevice can attach a
    // CAMetalLayer. The helper returns an NSView (opaque void*) whose layer
    // is already a CAMetalLayer; we pass it through as the NativeWindowHandle
    // so MetalSwapChain::ConfigureMetalLayer() reuses it. On non-macOS the
    // call is a no-op that returns nullptr.
    void* sdlMetalView = nullptr;
    if (preferMetal && window)
    {
        sdlMetalView = Spark::MacOS::CreateMetalView(window);
        if (!sdlMetalView)
        {
            // Metal framework unavailable / sandbox restriction. The window
            // cannot render, so startup is refused below.
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "Spark::MacOS::CreateMetalView returned null");
            SDL_DestroyWindow(window);
            window = nullptr;
            preferMetal = false;
            windowSurfaceLost = true;
        }
    }

    // OpenGL needs an SDL-owned GL context up front so the engine's
    // OpenGLDevice can detect it and skip its own EGL/GLX bootstrap.
    // Vulkan has no matching pre-init step — VulkanDevice pulls the
    // surface out of SDL_Vulkan_CreateSurface() inside CreateSwapChain().
    // Metal has no pre-init step either — the Metal view was created above.
    SDL_GLContext glContext = nullptr;
    if (!preferVulkan && !preferMetal && window)
    {
        glContext = SDL_GL_CreateContext(window);
        if (!glContext)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "SDL_GL_CreateContext failed: %s", SDL_GetError());
            windowSurfaceLost = true;
        }
        else
        {
            SDL_GL_MakeCurrent(window, glContext);
            SDL_GL_SetSwapInterval(1);
            Spark::SimpleConsole::GetInstance().LogInfo("SDL2 OpenGL context created successfully");
        }
    }
    else
    {
        // Vulkan was preferred but RHIBridge may fall back to OpenGL if
        // VulkanDevice fails. Pre-set GL attributes so a context can be
        // created on a recreated window if needed (see fallback below).
        SetOpenGLWindowAttributes();
    }

    void* nativeRenderHandle = (preferMetal && sdlMetalView) ? sdlMetalView : nullptr;

    // Initialize graphics here (not inside InitializeSDL2Subsystems) so we
    // can detect the Vulkan→OpenGL fallback case below. SDL2 bakes the
    // backend choice into the window flags at creation time, so if
    // RHIBridge falls back from Vulkan to OpenGL we need to recreate the
    // window with SDL_WINDOW_OPENGL and re-run graphics init.
    // A failed Vulkan init is not final: the fallback below rebuilds the window
    // for OpenGL and initializes again, and only that second result decides.
    if (!windowSurfaceLost)
        graphicsInitFailed = FAILED(InitializeGraphicsForWindow(window, nativeRenderHandle)) && !preferVulkan;

    if (preferVulkan && !windowSurfaceLost)
    {
        auto* rhiDev = GetEngineRuntime().graphics->GetRHIDevice();
        auto* rhiBridge = GetEngineRuntime().graphics->GetRHIBridge();
        const bool vulkanActive = rhiDev && rhiDev->GetBackendType() == Spark::RHI::GraphicsBackend::Vulkan;
        const bool headless = rhiBridge && rhiBridge->IsHeadless();

        if (!vulkanActive && !headless)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                           "Vulkan requested but RHI selected %s — recreating window with SDL_WINDOW_OPENGL",
                           rhiDev ? Spark::RHI::GetBackendName(rhiDev->GetBackendType()) : "<null>");

            // Tear down graphics + Vulkan window before rebuilding.
            GetEngineRuntime().graphics->Shutdown();
            GetEngineRuntime().graphics.reset();
            SDL_DestroyWindow(window);
            SDL_Vulkan_UnloadLibrary();
            preferVulkan = false;

            windowFlags &= ~static_cast<Uint32>(SDL_WINDOW_VULKAN);
            windowFlags |= SDL_WINDOW_OPENGL;

            SetOpenGLWindowAttributes();

            window = SDL_CreateWindow("Spark Engine", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, winW, winH,
                                      windowFlags);
            if (!window)
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "SDL_CreateWindow (GL fallback) failed: %s",
                                SDL_GetError());
                windowSurfaceLost = true;
            }
            else
            {
                glContext = SDL_GL_CreateContext(window);
                if (!glContext)
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "SDL_GL_CreateContext (GL fallback) failed: %s",
                                    SDL_GetError());
                    windowSurfaceLost = true;
                }
                else
                {
                    SDL_GL_MakeCurrent(window, glContext);
                    SDL_GL_SetSwapInterval(1);
                    Spark::SimpleConsole::GetInstance().LogInfo("SDL2 OpenGL context created after Vulkan fallback");
                }
            }

            // Metal view is only valid for a preferMetal path — Vulkan fallback
            // never creates one, so nativeRenderHandle stays null here.
            if (!windowSurfaceLost)
                graphicsInitFailed = FAILED(InitializeGraphicsForWindow(window, /*nativeRenderHandle=*/nullptr));
        }
    }

    auto releaseSdlResources = [&]()
    {
        if (glContext)
            SDL_GL_DeleteContext(glContext);
        Spark::MacOS::DestroyMetalView(sdlMetalView);
        if (window)
            SDL_DestroyWindow(window);
        if (sdlInitOk)
        {
            if (preferVulkan)
                SDL_Vulkan_UnloadLibrary();
            SDL_Quit();
        }
    };

    // A windowed run whose window, Metal view or GL context could not be
    // created fails startup (reason logged above) instead of degrading to
    // NullRHIDevice. This mirrors RHIBridge::Initialize refusing the silent
    // headless fallback for a windowed surface.
    if (windowSurfaceLost)
    {
        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                        "Windowed startup could not create its render window or context — refusing to continue on "
                        "NullRHIDevice (pass -headless for a windowless run)");
        if (GetEngineRuntime().graphics)
        {
            GetEngineRuntime().graphics->Shutdown();
            GetEngineRuntime().graphics.reset();
        }
        releaseSdlResources();
        return EXIT_FAILURE;
    }

    // SPARK_RHI_BACKEND naming a GPU backend is an explicit operator request
    // (CI lanes, backend certification). Coming up on anything else — NullRHI
    // after a lost window, or another backend via the RHIBridge fallback loop —
    // would let the run exit 0 while never exercising the requested backend.
    const auto requestedBackend = Spark::RHI::GetRequestedBackendOverride();
    if (requestedBackend != Spark::RHI::GraphicsBackend::Auto && requestedBackend != Spark::RHI::GraphicsBackend::None)
    {
        const auto* rhiDevice = GetEngineRuntime().graphics ? GetEngineRuntime().graphics->GetRHIDevice() : nullptr;
        const auto activeBackend = rhiDevice ? rhiDevice->GetBackendType() : Spark::RHI::GraphicsBackend::None;
        if (activeBackend != requestedBackend)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "SPARK_RHI_BACKEND explicitly requested %s but graphics came up on %s — refusing to start",
                            Spark::RHI::GetBackendName(requestedBackend),
                            rhiDevice ? Spark::RHI::GetBackendName(activeBackend) : "no device");
            if (GetEngineRuntime().graphics)
            {
                GetEngineRuntime().graphics->Shutdown();
                GetEngineRuntime().graphics.reset();
            }
            releaseSdlResources();
            return EXIT_FAILURE;
        }
    }

    // The window and context exist but no render device came up for them, with
    // no backend named (a named one was refused above with its own message).
    if (graphicsInitFailed)
    {
        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                        "Windowed startup could not initialize a render device for its window — refusing to "
                        "continue on NullRHIDevice (pass -headless for a windowless run)");
        if (GetEngineRuntime().graphics)
        {
            GetEngineRuntime().graphics->Shutdown();
            GetEngineRuntime().graphics.reset();
        }
        releaseSdlResources();
        return EXIT_FAILURE;
    }

    const bool lifecycleInitialized = InitializeSDL2Subsystems(window, argc, argv);
    if (!lifecycleInitialized)
    {
        // The lifecycle root already rolled its stages back. Modules are loaded,
        // so leave through the main loop's shutdown preflight (same idiom as a
        // missing -require-game module) rather than tearing them down unchecked.
        SPARK_LOG_ERROR(Spark::LogCategory::Core, "Engine lifecycle failed to initialize; shutting down");
        g_shutdownRequested.store(true, std::memory_order_relaxed);
    }

    // -require-game: a launch that names a game must not "succeed" in
    // engine-only mode. Leave through the ordinary shutdown preflight so the
    // failed module is still torn down and its lifecycle record is published.
    const bool requireGame = HasLinuxCommandLineFlag(argc, argv, "-require-game");
    const bool requiredGameMissing =
        requireGame &&
        (!GetEngineRuntime().moduleManager || GetEngineRuntime().moduleManager->GetInitializedModuleCount() == 0);
    if (requiredGameMissing)
    {
        Spark::SimpleConsole::GetInstance().LogError(
            "Required game module was not initialized; terminating with a failure status.");
        g_shutdownRequested.store(true, std::memory_order_relaxed);
    }

    // -scene: a scene that cannot load must fail the launch, not run an empty
    // engine. Leave through the same shutdown preflight as -require-game.
    const bool sceneLoadFailed = lifecycleInitialized && !requiredGameMissing && !LoadLinuxLaunchScene(argc, argv);
    if (sceneLoadFailed)
        g_shutdownRequested.store(true, std::memory_order_relaxed);
    RunSDL2MainLoop(/*pollSdlEvents=*/sdlInitOk);

    const bool teardownClean = ShutdownLinuxAfterPreflight();
    releaseSdlResources();

    // One machine-readable record, only after ordinary teardown has destroyed
    // the ModuleManager (same contract as the Windows windowed host).
    if (requireGame)
        EmitLinuxModuleLifecycleRecord();

    if (!lifecycleInitialized)
        return EXIT_FAILURE;
    if (requiredGameMissing)
        return 2;
    if (sceneLoadFailed)
        return kLinuxSceneLoadFailedExitCode;
    return teardownClean ? 0 : EXIT_FAILURE;
}

#endif // SPARK_SDL2_AVAILABLE
#endif // !SPARK_PLATFORM_WINDOWS
