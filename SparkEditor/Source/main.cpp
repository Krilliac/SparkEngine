/**
 * @file main.cpp
 * @brief SparkEditor entry point with integrated debug and collab server support
 * @author Spark Engine Team
 * @date 2025
 */

#include "Core/EditorApplication.h"
#include "Core/EditorUI.h"
#include "Communication/CollaborativeEditSession.h"
#include "Core/FaultIsolation.h"
#include "Utils/SparkConsole.h"
#include "Utils/LogMacros.h"
#include "Utils/MultiISA.h"
#include <Spark/Version.h>
#include <cstdio>
#include <format>
#include <iostream>
#include <fstream>
#include <filesystem>
#include <memory>
#include <utility>
#include <vector>
#include <cstring>
#include <cstdlib>
#include <thread>
#include <chrono>
#include <csignal>
#include <atomic>
#include <cstdint>
#include <system_error>
#include <string_view>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

static std::atomic<bool> g_collabServerRunning{true};

static void CollabServerSignalHandler(int /*sig*/)
{
    g_collabServerRunning.store(false, std::memory_order_release);
}

static bool IsDebuggerAttached()
{
#ifdef _WIN32
    return IsDebuggerPresent() != 0;
#else
    // On Linux, check /proc/self/status for TracerPid
    std::ifstream status("/proc/self/status");
    if (status.is_open())
    {
        std::string line;
        while (std::getline(status, line))
        {
            if (line.find("TracerPid:") == 0)
            {
                try
                {
                    int pid = std::stoi(line.substr(10));
                    return pid != 0;
                }
                catch (const std::exception&)
                {
                    return false;
                }
            }
        }
    }
    return false;
#endif
}

/// @brief Write CLI introspection output (e.g. --version) to the process's standard output.
///
/// On Windows the editor is a GUI-subsystem executable, so the CRT stdout stream is not bound to a
/// redirected parent pipe. The inherited Win32 standard handle still is, so write to it directly
/// (the same contract as SparkEngine's WriteCommandOutput) and fall back to the CRT for consoles.
static void WriteCommandOutput(const std::string& text)
{
#ifdef _WIN32
    const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    if (output != nullptr && output != INVALID_HANDLE_VALUE)
    {
        DWORD written = 0;
        if (WriteFile(output, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) &&
            written == text.size())
        {
            return;
        }
    }
#endif
    std::fwrite(text.data(), 1, text.size(), stdout);
    std::fflush(stdout);
}

static bool WriteSmokeResult(const std::string& path, const char* status, bool projectLoaded, int runResult,
                             std::string& error, uint64_t renderedFrames = 0, uint64_t presentFailures = 0,
                             const std::string& graphicsBackend = "unknown")
{
    if (path.empty())
    {
        return true;
    }
    const std::filesystem::path destination = std::filesystem::u8path(path.begin(), path.end());
    if (destination.empty() || destination.filename().empty())
    {
        error = "smoke result path is empty or has no filename";
        return false;
    }

    static std::atomic<uint64_t> counter{0};
    const uint64_t nonce = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()) ^
                           counter.fetch_add(1, std::memory_order_relaxed);
    const std::filesystem::path temporary =
        destination.parent_path() / (destination.filename().string() + ".tmp." + std::to_string(nonce));
    std::ofstream result{temporary, std::ios::binary | std::ios::trunc};
    if (!result.is_open())
    {
        error = "cannot open temporary result '" + temporary.string() + "'";
        return false;
    }
    result << "{\n  \"schema\": 1,\n  \"status\": \"" << status
           << "\",\n  \"projectLoaded\": " << (projectLoaded ? "true" : "false") << ",\n  \"runResult\": " << runResult
           << ",\n  \"renderedFrames\": " << renderedFrames << ",\n  \"presentFailures\": " << presentFailures
           << ",\n  \"graphicsBackend\": \"" << graphicsBackend << "\"\n}\n";
    result.close();
    if (!result.good())
    {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        error = "cannot write temporary result '" + temporary.string() + "'";
        return false;
    }

#ifdef _WIN32
    if (!::MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        error = "cannot atomically replace result '" + destination.string() +
                "': " + std::error_code(static_cast<int>(::GetLastError()), std::system_category()).message();
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        return false;
    }
#else
    std::error_code renameError;
    std::filesystem::rename(temporary, destination, renameError);
    if (renameError)
    {
        error = "cannot atomically replace result '" + destination.string() + "': " + renameError.message();
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        return false;
    }
#endif
    return true;
}

#ifndef _WIN32
#include <fstream>
#endif

/// @brief Run as a headless collaborative editing server (no GUI).
/// Usage: SparkEditor --collab-server [--port PORT] [--name NAME]
static int RunCollabServer(uint16_t port, const std::string& serverName)
{
    auto& console = Spark::SimpleConsole::GetInstance();
    console.Initialize();

    std::signal(SIGINT, CollabServerSignalHandler);
    std::signal(SIGTERM, CollabServerSignalHandler);

    console.LogInfo("Starting headless collab server on port " + std::to_string(port) + " as '" + serverName + "'...");
    std::cout << "=== SPARKEDITOR COLLAB SERVER ===" << std::endl;
    std::cout << "Port: " << port << "  Name: " << serverName << std::endl;
    std::cout << "Press Ctrl+C to stop." << std::endl;

    SparkEditor::CollaborativeEditSession session;

    session.SetPeerConnectedCallback(
        [&console](const SparkEditor::EditorPeer& peer)
        { console.LogInfo("Peer connected: " + peer.userName + " (ID=" + std::to_string(peer.id) + ")"); });

    session.SetPeerDisconnectedCallback([&console](SparkEditor::PeerID id)
                                        { console.LogInfo("Peer disconnected: ID=" + std::to_string(id)); });

    session.SetEditReceivedCallback([&console](const SparkEditor::EditMessage& edit)
                                    { console.LogInfo("Edit: " + edit.nodeId + "." + edit.propertyName); });

    if (!session.Host(port, serverName))
    {
        console.LogError("Failed to start collab server on port " + std::to_string(port));
        std::cerr << "ERROR: Failed to bind on port " << port << std::endl;
        console.Shutdown();
        return 1;
    }

    console.LogSuccess("Collab server running. Waiting for editors to connect...");
    std::cout << "Server started successfully." << std::endl;
    // The join code is a secret: it goes to the operator's terminal only, never to the
    // console log sink. Editors must enter it to join.
    // Flush explicitly: the headless loop below never returns to flush a piped stdout.
    std::cout << "Join code: " << session.GetJoinCode() << '\n' << std::flush;

    // Headless main loop — just tick the session at 10 Hz
    while (g_collabServerRunning.load(std::memory_order_acquire))
    {
        SPARK_GUARDED_UPDATE("Editor:CollabSession", "Editor", { session.Update(0.1f); });
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        // Periodic status output
        auto stats = session.GetStats();
        if (static_cast<int>(stats.sessionDuration) % 30 == 0 && stats.sessionDuration > 0.0f)
        {
            std::cout << "[" << static_cast<int>(stats.sessionDuration) << "s] Peers: " << stats.peerCount
                      << " Locks: " << stats.activeLocks << " Edits: " << stats.editsBroadcast << "/"
                      << stats.editsReceived << std::endl;
        }
    }

    std::cout << std::endl << "Shutting down collab server..." << std::endl;
    session.Disconnect();
    console.LogInfo("Collab server stopped.");
    console.Shutdown();
    return 0;
}

// Unified main entry point with debug support when needed
int main(int argc, char* argv[])
{
    // BLD-100 / OD-04: refuse an x86-64 CPU below the SSE4.2 + POPCNT floor
    // before the console, logger or crash handling start, so the user gets a
    // clear message instead of an illegal-instruction crash. The Windows editor
    // is a GUI-subsystem image: without a usable stderr handle it shows a box.
    if (const std::string cpuFloorFailure = Spark::DescribeStableCpuFloorFailure(Spark::DetectCpuFeatures());
        !cpuFloorFailure.empty())
    {
        std::fprintf(stderr, "SparkEditor: %s\n", cpuFloorFailure.c_str());
        std::fflush(stderr);
#ifdef _WIN32
        const HANDLE errorOutput = GetStdHandle(STD_ERROR_HANDLE);
        if (errorOutput == nullptr || errorOutput == INVALID_HANDLE_VALUE)
        {
            MessageBoxA(nullptr, cpuFloorFailure.c_str(), "SparkEditor", MB_OK | MB_ICONERROR);
        }
#endif
        return EXIT_FAILURE;
    }

    // Check for debug console request or if debugger is present
    bool showDebugConsole = false;
    bool collabServerMode = false;
    uint16_t collabPort = 27030;
    std::string collabServerName = "CollabServer";

    bool testMode = false;
    int testFrameLimit = 0; // 0 = run indefinitely

    std::string projectPathArg;
    std::string startupTheme;
    std::string startupPanel;
    std::string renderTake;
    bool renderGif = false;
    std::string saveScenePath;   // --save-scene <path>: save seeded World then exit (D2 acceptance)
    std::string openScenePath;   // --open-scene <path>: boot directly into a scene, skipping the project browser
    std::string smokeResultPath; // --smoke-result <path>: structured CI executable-smoke result
    std::vector<std::string> editorPluginDirectories;
    bool showVersion = false;

    // Check command line arguments
    for (int i = 1; i < argc; i++)
    {
        // Never consume the next command as an argument. A swallowed render flag
        // could otherwise let --save-scene overwrite a file instead of rejecting the run.
        const std::string_view option(argv[i]);
        const bool needsValue = option == "--project" || option == "--open-scene" || option == "--save-scene" ||
                                option == "--render-gif" || option == "--render-mp4" || option == "--open-panel" ||
                                option == "--smoke-result" || option == "--test-frames" || option == "--theme" ||
                                option == "--collab-port" || option == "--collab-name" ||
                                option == "--editor-plugin-dir";
        if (needsValue && (i + 1 >= argc || !argv[i + 1][0] || std::string_view(argv[i + 1]).starts_with("--")))
        {
            WriteCommandOutput(std::format("Missing value for {}.\n", option));
            return 2;
        }
        if (strcmp(argv[i], "--version") == 0 || strcmp(argv[i], "-v") == 0)
        {
            showVersion = true;
        }
        else if (strcmp(argv[i], "--debug-console") == 0 || strcmp(argv[i], "-d") == 0)
        {
            showDebugConsole = true;
        }
        else if (strcmp(argv[i], "--collab-server") == 0)
        {
            collabServerMode = true;
        }
        else if (strcmp(argv[i], "--collab-port") == 0 && i + 1 < argc)
        {
            collabPort = static_cast<uint16_t>(std::atoi(argv[++i]));
        }
        else if (strcmp(argv[i], "--collab-name") == 0 && i + 1 < argc)
        {
            collabServerName = argv[++i];
        }
        else if (strcmp(argv[i], "--test-mode") == 0)
        {
            testMode = true;
            showDebugConsole = true;
        }
        else if (strcmp(argv[i], "--test-frames") == 0 && i + 1 < argc)
        {
            testFrameLimit = std::atoi(argv[++i]);
        }
        else if (strcmp(argv[i], "--project") == 0 && i + 1 < argc)
        {
            projectPathArg = argv[++i];
        }
        else if (strcmp(argv[i], "--editor-plugin-dir") == 0)
        {
            if (i + 1 >= argc || argv[i + 1][0] == '\0')
            {
                std::cerr << "ERROR: --editor-plugin-dir requires a project-owned directory" << std::endl;
                return 2;
            }
            editorPluginDirectories.emplace_back(argv[++i]);
        }
        else if (strcmp(argv[i], "--theme") == 0 && i + 1 < argc)
        {
            startupTheme = argv[++i];
        }
        else if (strcmp(argv[i], "--render-mp4") == 0 || strcmp(argv[i], "--render-gif") == 0)
        {
            if (!renderTake.empty() || i + 1 >= argc || !argv[i + 1][0])
            {
                return EXIT_FAILURE;
            }
            renderGif = strcmp(argv[i], "--render-gif") == 0;
            renderTake = argv[++i];
        }
        else if (strcmp(argv[i], "--open-panel") == 0 && i + 1 < argc)
        {
            startupPanel = argv[++i];
        }
        else if (strcmp(argv[i], "--save-scene") == 0 && i + 1 < argc)
        {
            saveScenePath = argv[++i];
        }
        else if (strcmp(argv[i], "--open-scene") == 0 && i + 1 < argc)
        {
            openScenePath = argv[++i];
        }
        else if (strcmp(argv[i], "--smoke-result") == 0 && i + 1 < argc)
        {
            smokeResultPath = argv[++i];
        }
    }

    // Reject incompatible modes before opening a project or writing a scene.
    if (!renderTake.empty() && (showVersion || collabServerMode || projectPathArg.empty() || !saveScenePath.empty() ||
                                !startupPanel.empty() || !smokeResultPath.empty()))
    {
        WriteCommandOutput("Use --project with one render mode, optionally with --open-scene. "
                           "Run other editor commands separately.\n");
        return EXIT_FAILURE;
    }

    // Version introspection must work in staged packages and on machines without a display or GPU,
    // so it exits before the console, crash handling, collab server, or any ImGui/window setup.
    if (showVersion)
    {
        WriteCommandOutput(std::format("SparkEditor {}.{}.{}\n", SPARK_ENGINE_VERSION_MAJOR, SPARK_ENGINE_VERSION_MINOR,
                                       SPARK_ENGINE_VERSION_PATCH));
        return 0;
    }

    auto& console = Spark::SimpleConsole::GetInstance();

    // --open-scene forces test-mode's "skip the project browser, auto-create
    // a test project" switch (EditorApplication.h / EditorUI.cpp) so the
    // editor boots straight into the Scene View instead of the modal — the
    // scene is then loaded over that seeded World right after Initialize().
    if (!openScenePath.empty())
    {
        testMode = true;
    }

    // Keep stdout inherited so batch render failures reach the invoking process.
    if (!renderTake.empty())
    {
        showDebugConsole = false;
    }

    // Headless collab server mode — no GUI, just networking
    if (collabServerMode)
    {
        return RunCollabServer(collabPort, collabServerName);
    }

    // Also show debug console if debugger is attached
    if (IsDebuggerAttached())
    {
        showDebugConsole = true;
    }

    // Bounded/test launches are unattended. They may still request a debug
    // console for diagnostics, but must never wait for keyboard input after
    // completing or failing.
    const bool waitForConsoleOnExit =
        showDebugConsole && !IsDebuggerAttached() && !testMode && testFrameLimit <= 0 && saveScenePath.empty();

    // Create console window for debugging if needed
    if (showDebugConsole)
    {
#ifdef _WIN32
        AllocConsole();
        FILE* consoleStream = nullptr;
        const bool stdoutAttached = freopen_s(&consoleStream, "CONOUT$", "w", stdout) == 0;
        const bool stderrAttached = freopen_s(&consoleStream, "CONOUT$", "w", stderr) == 0;
        const bool stdinAttached = freopen_s(&consoleStream, "CONIN$", "r", stdin) == 0;
        if (!stdoutAttached || !stderrAttached || !stdinAttached)
        {
            OutputDebugStringA("SparkEditor: could not attach all standard streams to the debug console\n");
        }
#endif

        // Make cout, wcout, cin, wcin, wcerr, cerr, wclog and clog point to console
        std::ios::sync_with_stdio(true);

        std::cout << "=== SPARKEDITOR DEBUG MODE ===" << std::endl;
        std::cout << "Debug console enabled (debugger detected or --debug-console flag)" << std::endl;
    }

    // Initialize Spark Console system (this will connect to external console)
    if (console.Initialize())
    {
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "SparkEditor console system initialized");
        console.LogSuccess("SparkEditor console system initialized successfully");
        console.LogInfo("External console integration active - all editor operations will be logged");
    }
    else
    {
        if (showDebugConsole)
        {
            std::cout << "Warning: Failed to initialize Spark console system" << std::endl;
        }
    }

    try
    {
        console.LogInfo("Starting SparkEditor application...");
        if (showDebugConsole)
        {
            std::cout << "Creating EditorApplication..." << std::endl;
        }

        // Create editor application
        auto app = std::make_unique<SparkEditor::EditorApplication>();
        console.LogInfo("EditorApplication instance created");

        if (showDebugConsole)
        {
            std::cout << "Creating EditorConfig..." << std::endl;
        }

        // Initialize with basic configuration
        SparkEditor::EditorConfig config;
        config.projectPath = projectPathArg.empty() ? "." : projectPathArg;
        config.enableLogging = true;
        // Interactive launches open maximized; debug-console and bounded/test launches keep the
        // fixed windowed size so diagnostics and smoke runs stay reproducible.
        config.startMaximized = !testMode && !showDebugConsole && testFrameLimit <= 0;
        config.windowWidth = 1600;
        config.windowHeight = 900;
        config.testMode = testMode;
        config.testFrameLimit = testFrameLimit;
        config.startupTheme = startupTheme;
        config.editorPluginDirectories = std::move(editorPluginDirectories);

        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Editor config: %dx%d testMode=%s testFrames=%d", config.windowWidth,
                       config.windowHeight, testMode ? "true" : "false", testFrameLimit);
        console.LogInfo("Editor configuration prepared");

        if (showDebugConsole)
        {
            std::cout << "Calling app->Initialize()..." << std::endl;
        }

        console.LogInfo("Initializing SparkEditor application...");
        if (!app->Initialize(config))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Failed to initialize SparkEditor application");
            console.LogError("Failed to initialize SparkEditor application");
            if (showDebugConsole)
            {
                std::cerr << "Failed to initialize SparkEditor" << std::endl;
            }
            std::string smokeResultError;
            if (!WriteSmokeResult(smokeResultPath, "initialize-failed", false, -1, smokeResultError) &&
                !smokeResultPath.empty())
            {
                std::cerr << "Failed to publish SparkEditor smoke result: " << smokeResultError << std::endl;
            }
            if (waitForConsoleOnExit)
            {
                std::cout << "Press Enter to exit..." << std::endl;
                std::cin.get();
            }
            return -1;
        }

        console.LogSuccess("SparkEditor application initialized successfully");

        const bool smokeProjectLoaded =
            app->GetUI() && app->GetUI()->GetProjectManager() && app->GetUI()->GetProjectManager()->HasOpenProject();
        if (!smokeResultPath.empty() && !smokeProjectLoaded)
        {
            console.LogError("SparkEditor smoke requested a project, but no project is open");
            const uint64_t renderedFrames = app->GetRenderedFrameCount();
            const uint64_t presentFailures = app->GetPresentFailureCount();
            const std::string graphicsBackend = app->GetGraphicsBackend();
            app->Shutdown();
            std::string smokeResultError;
            if (!WriteSmokeResult(smokeResultPath, "project-load-failed", false, -1, smokeResultError, renderedFrames,
                                  presentFailures, graphicsBackend))
            {
                console.LogError("Failed to publish SparkEditor smoke result: " + smokeResultError);
            }
            console.Shutdown();
            return -1;
        }

        if (!startupPanel.empty())
        {
            if (SparkEditor::EditorUI* ui = app->GetUI())
            {
                ui->SetPanelVisible(startupPanel, true);
                console.LogInfo("Opened startup panel: " + startupPanel);
            }
        }

        // --save-scene acceptance path (D2): the seeded World already exists
        // at this point (EditorUI::SetGraphicsDevice ran during Initialize(),
        // before the project browser / main loop), so save it via the real
        // EditorUI::SaveCurrentScene -> Spark::SaveWorld path and exit clean
        // without ever entering the interactive main loop.
        if (!saveScenePath.empty())
        {
            console.LogInfo("--save-scene requested: " + saveScenePath);
            if (showDebugConsole)
            {
                std::cout << "Saving scene to " << saveScenePath << " and exiting (--save-scene)..." << std::endl;
            }

            bool saveOk = false;
            SparkEditor::EditorUI* ui = app->GetUI();
            if (ui)
            {
                saveOk = ui->SaveCurrentScene(saveScenePath);
            }

            if (saveOk)
            {
                console.LogSuccess("--save-scene: scene saved to " + saveScenePath);
                if (showDebugConsole)
                {
                    std::cout << "Scene saved successfully to " << saveScenePath << std::endl;
                }
            }
            else
            {
                console.LogError("--save-scene: failed to save scene to " + saveScenePath);
                if (showDebugConsole)
                {
                    std::cerr << "Failed to save scene to " << saveScenePath << std::endl;
                }
            }

            SPARK_LOG_INFO(Spark::LogCategory::Editor, "Shutting down SparkEditor application (--save-scene)");
            app->Shutdown();
            console.Shutdown();
            return saveOk ? 0 : -1;
        }

        // --open-scene: boot directly into a given scene in the Scene View
        // instead of the project-browser modal (testMode above already
        // skipped the browser and seeded a test World). Load the requested
        // scene over that World via the same EditorUI::OpenScene() path the
        // "Open Scene" menu command uses, then fall through into the normal
        // interactive main loop (unlike --save-scene, this does not exit).
        if (!openScenePath.empty())
        {
            console.LogInfo("--open-scene requested: " + openScenePath);
            if (showDebugConsole)
            {
                std::cout << "Opening scene " << openScenePath << " (--open-scene)..." << std::endl;
            }

            SparkEditor::EditorUI* ui = app->GetUI();
            bool openOk = ui && ui->OpenScene(openScenePath);

            if (openOk)
            {
                console.LogSuccess("--open-scene: scene opened from " + openScenePath);
                if (showDebugConsole)
                {
                    std::cout << "Scene opened successfully from " << openScenePath << std::endl;
                }
            }
            else
            {
                console.LogError("--open-scene: failed to open scene from " + openScenePath);
                if (showDebugConsole)
                {
                    std::cerr << "Failed to open scene from " << openScenePath << std::endl;
                }
                app->Shutdown();
                std::string smokeResultError;
                if (!WriteSmokeResult(smokeResultPath, "scene-open-failed", smokeProjectLoaded, -1, smokeResultError) &&
                    !smokeResultPath.empty())
                {
                    console.LogError("Failed to publish SparkEditor smoke result: " + smokeResultError);
                }
                console.Shutdown();
                return -1;
            }
        }

        if (!renderTake.empty() &&
            (!smokeProjectLoaded || !app->GetUI() || !app->GetUI()->QueueTakeRender(renderTake, renderGif)))
        {
            WriteCommandOutput(
                "Take export requires a loaded project scene and one take name without the .sparkseq extension.\n");
            app->Shutdown();
            return EXIT_FAILURE;
        }

        if (showDebugConsole)
        {
            std::cout << "Application initialized successfully!" << std::endl;
            std::cout << "Starting main loop..." << std::endl;
        }

        console.LogInfo("Starting SparkEditor main loop...");
        // Run the editor
        int result = app->Run();
        if (!renderTake.empty() && (!app->GetUI() || !app->GetUI()->TakeRenderSucceeded()))
        {
            const auto error = app->GetUI() ? app->GetUI()->TakeRenderError() : std::string{};
            WriteCommandOutput("Take export failed: " +
                               (error.empty() ? std::string("Editor exited before capture finished.") : error) + "\n");
            result = EXIT_FAILURE;
        }

        console.LogInfo("SparkEditor main loop ended with result: " + std::to_string(result));

        if (showDebugConsole)
        {
            std::cout << "Main loop ended with result: " << result << std::endl;
            std::cout << "Shutting down..." << std::endl;
        }

        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Shutting down SparkEditor application");
        console.LogInfo("Shutting down SparkEditor application...");
        // Cleanup
        const uint64_t renderedFrames = app->GetRenderedFrameCount();
        const uint64_t presentFailures = app->GetPresentFailureCount();
        const std::string graphicsBackend = app->GetGraphicsBackend();
        app->Shutdown();
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "SparkEditor shutdown complete");
        console.LogSuccess("SparkEditor application shutdown complete");
        std::string smokeResultError;
        // A clean event-loop exit alone cannot prove presentation on an occluded desktop.
        const uint64_t requiredFrames = testFrameLimit > 0 ? static_cast<uint64_t>(testFrameLimit) : 1;
        if (!smokeResultPath.empty() && result == 0 && (renderedFrames < requiredFrames || presentFailures != 0))
        {
            console.LogError("SparkEditor smoke failed to present the requested frames");
            result = 4;
        }
        if (!WriteSmokeResult(smokeResultPath, result == 0 ? "passed" : "run-failed", smokeProjectLoaded, result,
                              smokeResultError, renderedFrames, presentFailures, graphicsBackend) &&
            !smokeResultPath.empty())
        {
            console.LogError("Failed to publish SparkEditor smoke result: " + smokeResultError);
            result = 3;
        }

        if (showDebugConsole)
        {
            std::cout << "Shutdown complete." << std::endl;
            // Interactive debug launches may keep the console open; bounded
            // automation and debugger-attached sessions must return directly.
            if (waitForConsoleOnExit)
            {
                std::cout << "Press Enter to exit..." << std::endl;
                std::cin.get();
            }
        }

        // Shutdown console system
        console.LogInfo("Shutting down SparkEditor console system...");
        console.Shutdown();

        return result;
    }
    catch (const std::exception& e)
    {
        SPARK_LOG_FATAL(Spark::LogCategory::Editor, "SparkEditor exception: %s", e.what());
        console.LogCritical("SparkEditor exception: " + std::string(e.what()));
        if (showDebugConsole)
        {
            std::cerr << "SparkEditor error: " << e.what() << std::endl;
        }
        if (waitForConsoleOnExit)
        {
            std::cout << "Press Enter to exit..." << std::endl;
            std::cin.get();
        }
        console.Shutdown();
        return -1;
    }
    catch (...)
    {
        SPARK_LOG_FATAL(Spark::LogCategory::Editor, "SparkEditor: Unknown critical exception");
        console.LogCritical("SparkEditor: Unknown critical exception occurred");
        if (showDebugConsole)
        {
            std::cerr << "SparkEditor: Unknown error occurred" << std::endl;
        }
        if (waitForConsoleOnExit)
        {
            std::cout << "Press Enter to exit..." << std::endl;
            std::cin.get();
        }
        console.Shutdown();
        return -1;
    }
}

#ifdef _WIN32
// WinMain entry point for Windows applications
// This is required by the linker when building as a Windows application
int WINAPI WinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ LPSTR, _In_ int)
{
    // Use Windows' command-line grammar so quoted paths, escaped quotes, empty
    // arguments, and the real executable path are preserved. WinMain's ANSI
    // lpCmdLine omits argv[0] and cannot faithfully represent Unicode input.
    int argc = 0;
    wchar_t** wideArgv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!wideArgv)
    {
        return -1;
    }

    std::vector<std::string> args;
    args.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; ++i)
    {
        const int byteCount =
            WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wideArgv[i], -1, nullptr, 0, nullptr, nullptr);
        if (byteCount <= 0)
        {
            LocalFree(wideArgv);
            return -1;
        }

        std::string arg(static_cast<size_t>(byteCount), '\0');
        if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wideArgv[i], -1, arg.data(), byteCount, nullptr,
                                nullptr) != byteCount)
        {
            LocalFree(wideArgv);
            return -1;
        }
        arg.pop_back(); // Remove the converted null terminator.
        args.push_back(std::move(arg));
    }
    LocalFree(wideArgv);

    std::vector<char*> argPtrs;
    argPtrs.reserve(args.size() + 1);
    for (std::string& arg : args)
        argPtrs.push_back(arg.data());
    argPtrs.push_back(nullptr);

    return main(argc, argPtrs.data());
}
#endif // _WIN32
