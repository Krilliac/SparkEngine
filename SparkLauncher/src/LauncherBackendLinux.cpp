/**
 * @file LauncherBackendLinux.cpp
 * @brief SDL2 + OpenGL3 backend for SparkLauncher (Linux/macOS): DPI-scaled, centred,
 *        minimum-size window styled by the Spark UI kit.
 * @author Spark Engine Team
 * @date 2025
 */

#ifndef _WIN32

#include "LauncherBackend.h"
#include "LauncherPaths.h"
#include "LauncherTemplateCaptures.h"
#include "LauncherViews.h"

#include "SparkUI/Dpi.h"
#include "SparkUI/Runtime.h"
#include "SparkUI/Tokens.h"

#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl2.h>

#include <SDL.h>
#include <SDL_opengl.h>

#include <algorithm>
#include <array>
#include <stdexcept>
#include <cmath>
#include <cstdio>

namespace SparkLauncher
{
    namespace
    {
        SDL_Window* g_window = nullptr;
        SDL_GLContext g_glContext = nullptr;
        bool g_sdlInitialized = false;
        bool g_sdlBackendReady = false;
        bool g_openGlBackendReady = false;
        bool g_quit = false;

        Captures::Cache<GLuint> g_captures;

        // All GL operations, including ImGui's own object destruction, must run
        // against the launcher context. main() reports a terminal context loss.
        void RequireLauncherContext()
        {
            if (g_glContext && SDL_GL_GetCurrentContext() == g_glContext)
            {
                return;
            }
            if (!g_window || !g_glContext || SDL_GL_MakeCurrent(g_window, g_glContext) != 0 ||
                SDL_GL_GetCurrentContext() != g_glContext)
            {
                throw std::runtime_error("Could not restore the SparkLauncher OpenGL context");
            }
        }

        GLuint UploadCapture(std::string_view rgba)
        {
            if (rgba.size() != Captures::kByteCount)
            {
                return 0;
            }
            // A bound PBO would interpret the CPU pointer as a byte offset.
            GLint unpackBuffer = 0;
            glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpackBuffer);
            if (unpackBuffer != 0)
            {
                return 0;
            }

            GLuint texture = 0;
            glGenTextures(1, &texture);
            if (!texture)
            {
                return 0;
            }
            GLint binding = 0;
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &binding);
            glBindTexture(GL_TEXTURE_2D, texture);
            GLint active = 0;
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &active);
            if (static_cast<GLuint>(active) != texture)
            {
                glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(binding));
                glDeleteTextures(1, &texture);
                return 0;
            }

            constexpr std::array<GLenum, 4> fields{GL_UNPACK_ALIGNMENT, GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_ROWS,
                                                   GL_UNPACK_SKIP_PIXELS};
            std::array<GLint, fields.size()> saved{};
            for (std::size_t i = 0; i < fields.size(); ++i)
            {
                glGetIntegerv(fields[i], &saved[i]);
                glPixelStorei(fields[i], fields[i] == GL_UNPACK_ALIGNMENT ? 1 : 0);
            }
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            // Row zero samples at v=0, the top edge of the ImGui quad on both backends.
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, Captures::kWidth, Captures::kHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                         rgba.data());
            GLint width = 0, height = 0;
            glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
            glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
            for (std::size_t i = 0; i < fields.size(); ++i)
            {
                glPixelStorei(fields[i], saved[i]);
            }
            glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(binding));
            if (width != Captures::kWidth || height != Captures::kHeight)
            {
                glDeleteTextures(1, &texture);
                return 0;
            }
            return texture;
        }

        int ScaleToDevice(int logical, float scale)
        {
            return static_cast<int>(std::lround(static_cast<float>(logical) * scale));
        }

        /// Resize the window to spec x its DPI scale (capped to the display's usable area), centre it
        /// and set the matching minimum size.
        void ApplyScaledGeometry(const BackendWindowSpec& spec, float scale)
        {
            int width = ScaleToDevice(spec.width, scale);
            int height = ScaleToDevice(spec.height, scale);
            SDL_Rect usable{};
            const int display = SDL_GetWindowDisplayIndex(g_window);
            if (display >= 0 && SDL_GetDisplayUsableBounds(display, &usable) == 0 && usable.w > 0 && usable.h > 0)
            {
                width = std::min(width, usable.w);
                height = std::min(height, usable.h);
            }
            SDL_SetWindowMinimumSize(g_window, ScaleToDevice(spec.minWidth, scale),
                                     ScaleToDevice(spec.minHeight, scale));
            SDL_SetWindowSize(g_window, width, height);
            SDL_SetWindowPosition(g_window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
        }
    } // namespace

    bool Backend_Init(const BackendWindowSpec& spec)
    {
        Spark::Ui::EnableProcessDpiAwareness();
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0)
        {
            std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
            return false;
        }
        g_sdlInitialized = true;

        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
#ifdef __APPLE__
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif

        // Created hidden at the logical size; the DPI of the display it lands on decides the real size.
        g_window =
            SDL_CreateWindow(spec.title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, spec.width, spec.height,
                             SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_HIDDEN);
        if (!g_window)
        {
            std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
            Backend_Shutdown();
            return false;
        }

        g_glContext = SDL_GL_CreateContext(g_window);
        if (!g_glContext)
        {
            std::fprintf(stderr, "SDL_GL_CreateContext failed: %s\n", SDL_GetError());
            Backend_Shutdown();
            return false;
        }
        if (SDL_GL_MakeCurrent(g_window, g_glContext) != 0)
        {
            std::fprintf(stderr, "SDL_GL_MakeCurrent failed: %s\n", SDL_GetError());
            Backend_Shutdown();
            return false;
        }
        SDL_GL_SetSwapInterval(1);

        const float dpiScale = SanitizeLauncherScale(Spark::Ui::WindowDpiScale(g_window));
        ApplyScaledGeometry(spec, dpiScale);

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr; // don't persist window layout for a modal launcher
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        InstallLauncherStyle(dpiScale, Spark::Ui::Appearance::Dark);

        g_sdlBackendReady = ImGui_ImplSDL2_InitForOpenGL(g_window, g_glContext);
        g_openGlBackendReady = g_sdlBackendReady && ImGui_ImplOpenGL3_Init("#version 330 core");
        if (!g_openGlBackendReady)
        {
            std::fprintf(stderr, "ImGui platform/renderer backend initialization failed\n");
            Backend_Shutdown();
            return false;
        }
        SDL_ShowWindow(g_window);
        return true;
    }

    bool Backend_BeginFrame()
    {
        SDL_Event e{};
        while (SDL_PollEvent(&e))
        {
            ImGui_ImplSDL2_ProcessEvent(&e);
            if (e.type == SDL_QUIT)
            {
                g_quit = true;
            }
            else if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_CLOSE &&
                     e.window.windowID == SDL_GetWindowID(g_window))
            {
                g_quit = true;
            }
#if SDL_VERSION_ATLEAST(2, 0, 18)
            else if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_DISPLAY_CHANGED &&
                     e.window.windowID == SDL_GetWindowID(g_window))
            {
                Spark::Ui::RequestScale(SanitizeLauncherScale(Spark::Ui::WindowDpiScale(g_window)),
                                        SanitizeLauncherScale(Spark::Ui::UserScale()));
            }
#endif
        }
        if (g_quit)
        {
            return false;
        }

        // A display change received above is applied here, between frames.
        Spark::Ui::BeginFrameScale();
        RequireLauncherContext();
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGuiIO& io = ImGui::GetIO();
        if ((SDL_GetWindowFlags(g_window) & SDL_WINDOW_MINIMIZED) != 0 ||
            !IsLauncherExtentUsable(io.DisplaySize.x, io.DisplaySize.y))
        {
            io.DisplaySize = ImVec2(0.0f, 0.0f);
        }
        if (!IsLauncherExtentUsable(io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y))
        {
            io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
        }
        ImGui::NewFrame();
        return true;
    }

    void Backend_EndFrame()
    {
        ImGui::Render();
        int w = 0, h = 0;
        SDL_GL_GetDrawableSize(g_window, &w, &h);
        const ImGuiIO& io = ImGui::GetIO();
        if (w <= 0 || h <= 0 || !IsLauncherExtentUsable(io.DisplaySize.x, io.DisplaySize.y))
        {
            SDL_Delay(50);
            return;
        }
        RequireLauncherContext();
        glViewport(0, 0, w, h);
        const Spark::Ui::Rgba sunken = Spark::Ui::Get(Spark::Ui::ActiveTokens(), Spark::Ui::Role::SurfaceSunken);
        glClearColor(sunken.r, sunken.g, sunken.b, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(g_window);
    }

    std::uintptr_t Backend_TemplateCapture(std::string_view directory)
    {
        if (!g_openGlBackendReady || !g_glContext || SDL_GL_GetCurrentContext() != g_glContext)
        {
            return 0;
        }
        return g_captures.Get(directory, GetLauncherExecutablePath, UploadCapture);
    }

    void Backend_Shutdown()
    {
        if (g_openGlBackendReady)
        {
            RequireLauncherContext();
        }
        g_captures.Reset([](GLuint texture) { glDeleteTextures(1, &texture); });
        if (g_openGlBackendReady)
        {
            ImGui_ImplOpenGL3_Shutdown();
            g_openGlBackendReady = false;
        }
        if (g_sdlBackendReady)
        {
            ImGui_ImplSDL2_Shutdown();
            g_sdlBackendReady = false;
        }
        if (ImGui::GetCurrentContext())
        {
            ImGui::DestroyContext();
        }
        if (g_glContext)
        {
            SDL_GL_DeleteContext(g_glContext);
            g_glContext = nullptr;
        }
        if (g_window)
        {
            SDL_DestroyWindow(g_window);
            g_window = nullptr;
        }
        if (g_sdlInitialized)
        {
            SDL_Quit();
            g_sdlInitialized = false;
        }
    }

    void Backend_ShowFatalError(const char* title, const char* message)
    {
        // SDL documents this as usable without SDL_Init; with no display it fails and is ignored.
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title, message, nullptr);
    }
} // namespace SparkLauncher

#endif // !_WIN32
