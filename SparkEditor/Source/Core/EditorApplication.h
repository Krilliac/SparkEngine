/**
 * @file EditorApplication.h
 * @brief Main SparkEditor application class with cross-platform graphics and ImGui integration
 * @author Spark Engine Team
 * @date 2025
 */

#pragma once

#include <chrono>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "EditorPluginManager.h"
#include "EditorPreferences.h"

#ifdef _WIN32
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>
#else
struct SDL_Window;
typedef void* SDL_GLContext;
#endif

// Forward declarations
namespace SparkEditor
{
    class EditorUI;
}

namespace SparkEditor
{

    /**
 * @brief Configuration for the editor
 */
    struct EditorConfig
    {
        std::string projectPath = ".";                    ///< Root directory of the project being edited.
        std::string layoutDirectory = "Layouts";          ///< Directory for saved ImGui layout files (.ini).
        std::string logDirectory = "Logs";                ///< Directory for editor log output files.
        bool enableLogging = true;                        ///< Whether to write log files to disk.
        bool startMaximized = true;                       ///< Whether to maximize the window on startup.
        float autoSaveInterval = 30.0f;                   ///< Seconds between auto-save of the current scene.
        int windowWidth = 1600;                           ///< Initial window width (pixels).
        int windowHeight = 900;                           ///< Initial window height (pixels).
        bool testMode = false;                            ///< Skip project browser, auto-create test project.
        int testFrameLimit = 0;                           ///< If >0, exit after this many frames (test mode).
        std::string startupTheme;                         ///< Session-only --theme override; empty = saved palette.
        std::vector<std::string> editorPluginDirectories; ///< Explicit project-owned plugin directories.
    };

    /**
 * @brief Main SparkEditor application class with full GUI support
 */
    class EditorApplication
    {
      public:
        /**
     * @brief Performance metrics structure
     */
        struct PerformanceMetrics
        {
            float fps = 0.0f;       ///< Frames per second (smoothed over recent frames).
            float frameTime = 0.0f; ///< Last frame duration in milliseconds.
        };

      public:
        EditorApplication();
        ~EditorApplication();

        bool Initialize(const EditorConfig& config);

        /// @brief Absolute path of the persisted window layout
        /// (<editor data directory>/window_layout.json). Shared by the
        /// platform Initialize/Shutdown paths.
        static std::string WindowLayoutFilePath();
        int Run();
        void Shutdown();

        bool IsRunning() const { return m_isRunning; }
        void RequestExit();

        PerformanceMetrics GetPerformanceMetrics() const;
        /** @brief Number of completed frame presentation calls (D3D11 success or OpenGL swap completion). */
        uint64_t GetRenderedFrameCount() const { return m_renderedFrameCount; }
        /** @brief Number of frame presentation failures reported by the active graphics backend. */
        uint64_t GetPresentFailureCount() const { return m_presentFailureCount; }
        std::string GetGraphicsBackend() const
        {
#ifdef _WIN32
            return "d3d11";
#else
            return "opengl";
#endif
        }
        EditorPluginManager& GetPluginManager() { return m_pluginManager; }
        void OnWindowResize(int width, int height);
        bool OnShutdownRequested();
        void SetWindowTitle(const std::string& title);

        /// @brief Access the editor's UI/document layer (owns the live ECS
        /// World). Valid only after a successful Initialize() call — used by
        /// --save-scene (D2 round-trip acceptance) to save the seeded World
        /// via the real EditorUI::SaveCurrentScene path without requiring a
        /// full interactive main-loop pass.
        EditorUI* GetUI() const { return m_ui.get(); }

#ifdef _WIN32
        static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
#endif

        /// Static application pointer shared across translation units (set by
        /// the constructor, cleared by the destructor). Previously defined
        /// as a file-local static in EditorApplication.cpp, which made it
        /// unreachable from EditorApplicationWindows.cpp::WindowProc.
        static EditorApplication* s_instance;

      private:
        bool CreateMainWindow(const EditorConfig& config);
        bool InitializeGraphics();
        bool InitializeImGui();
        bool ProcessMessages();
        void Update(float deltaTime);
        void Render();
        void UpdatePerformanceMetrics();
        bool SaveProjectForShutdown();
        /// Load editor-preferences.ini once (skipped in test mode; a file the reader rejects is moved
        /// aside, never overwritten) and resolve the startup palette, appearance override and density.
        /// Precedence: --theme (session only) > preferences > Ember Studio. Main thread, before the ImGui
        /// context exists.
        void ApplyStartupPreferences(EditorConfig& config);
        /// Tell the user, through a toast, that the preferences file was moved aside or could not be read.
        void NotifyPreferencesLoadProblem();
        /// Queue a UI-scale change for the new monitor DPI; applied at the next frame start.
        void OnDpiChanged(float dpiScale);

      private:
        // Configuration and state
        EditorConfig m_config;
        std::string m_imguiIniPath;
        bool m_initializationStarted = false;
        bool m_isInitialized = false;
        bool m_isRunning = false;
        bool m_imguiInitialized = false;
        bool m_windowManagerInitialized = false;
        bool m_pluginLifecycleStarted = false;

        // Window management
        int m_windowWidth = 1600;
        int m_windowHeight = 900;
        float m_dpiScale = 1.0f; ///< DPI scale of the main window's monitor (1.0 = 96 DPI).

        // Per-user UI preferences read once at startup (defaults in test mode). They size the ImGui install and are
        // then moved into EditorUI, which owns the live copy; this member is left at defaults after that.
        EditorPreferences m_preferences;
        EditorPreferencesLoadResult m_preferencesLoad; ///< What the startup read found (Missing in test mode)

#ifdef _WIN32
        HWND m_hwnd = nullptr;
        bool m_windowClassRegistered = false;
        /// EditorTheme revision last pushed to the native (DWM) caption; 0 = never.
        std::uint64_t m_appliedCaptionRevision = 0;
        /// Set by WindowProc when Windows reports a light/dark or high-contrast change; consumed before the
        /// next NewFrame so "Match Windows" follows the system without restyling mid-frame.
        bool m_systemAppearanceChanged = false;

        // DirectX 11 resources
        Microsoft::WRL::ComPtr<ID3D11Device> m_device;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
        Microsoft::WRL::ComPtr<IDXGISwapChain> m_swapChain;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_rtv;
#else
        SDL_Window* m_window = nullptr;
        SDL_GLContext m_glContext = nullptr;
#endif

        // UI system
        std::unique_ptr<EditorUI> m_ui;
        // The crash callback owns this value separately from the application.
        // Only lock-free notification is permitted on the faulting thread.
        std::shared_ptr<std::atomic<bool>> m_crashRecoveryRequested;

        // Plugin system
        EditorPluginManager m_pluginManager;

        // Performance tracking
        PerformanceMetrics m_performanceMetrics;
        uint64_t m_renderedFrameCount = 0;
        uint64_t m_presentFailureCount = 0;
        std::chrono::high_resolution_clock::time_point m_startTime;
        std::chrono::high_resolution_clock::time_point m_lastFrameTime;
    };

} // namespace SparkEditor
