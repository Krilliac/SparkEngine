// CPU simulation, frame packing and Win32 preview. The D3D12 renderer consumes
// only the packed constants and surface data, never the simulation headers.
#include "TempestFrame.h"
#include "TempestControls.h"
#include "CheckPreview.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
#include <memory>
#include <stdexcept>
#include <system_error>

namespace Tempest
{
    void Controls::Save(const std::filesystem::path& file) const
    {
        auto staging = file;
        staging += std::format(L".{}.{}.tmp", GetCurrentProcessId(), GetTickCount64());
        std::ofstream output;
        output.imbue(std::locale::classic());
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output.open(staging, std::ios::noreplace);
        // Only clean up after exclusive creation succeeded.
        try
        {
            output << std::setprecision(9) << sea << ' ' << wind << ' ' << buoyancy << '\n';
            output.close();
            if (!MoveFileExW(staging.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                throw std::runtime_error("Cannot replace preset");
        }
        catch (...)
        {
            output.exceptions(std::ios::goodbit);
            if (output.is_open())
                output.close();
            std::error_code ignored;
            std::filesystem::remove(staging, ignored);
            throw;
        }
    }

    void RunPreviewChecks()
    {
        CheckPreview();
    }

    std::size_t SurfaceFloatCount() noexcept
    {
        static_assert(Fluid::Width == 80 && Fluid::Height == 128, "Update HLSL cell indexing with the solver");
        static_assert(Dynamics::DeckCount == 4305 && Fluid::Hz == 30, "Update Ship.hlsli rail and history offsets");
        return Fluid::Count + Dynamics::DeckCount + WaterPlayback::Count;
    }

    void InitializeWater(Scene& scene)
    {
        scene.water = std::make_unique<WaterPlayback>();
    }

    void PrepareWater(const Scene& scene, float time)
    {
        const auto& c = scene.controls;
        if (scene.hasVolume)
            scene.water->Prepare(*scene.dynamics, c.sea, c.wind, c.buoyancy, scene.feedback, time);
    }

    void WriteSurface(const Scene& scene, float time, float* output, bool spray) noexcept
    {
        scene.dynamics->Surface(time, output);
        scene.dynamics->Deck(time, output + Fluid::Count);
        auto* field = output + Fluid::Count + Dynamics::DeckCount;
        if (scene.water)
            scene.water->Write(time, field, spray);
        else
            std::fill_n(field, WaterPlayback::Count, 0.f);
    }

    Constants SampleFrame(const Scene& scene, const Settings& options, float time)
    {
        const auto& c = scene.controls;
        const auto& cam = scene.camera;
        const auto& dynamics = *scene.dynamics;
        const auto listener =
            cam.active ? FreeListener(cam.x, cam.y, cam.z, cam.yaw, cam.pitch) : FilmListener(time, dynamics);
        const auto motion = dynamics.Sample(time);
        return {{time, float(options.width), float(options.height), float(options.quality)},
                motion,
                {c.sea, c.wind, c.buoyancy, float(cam.active)},
                {cam.x, cam.y, cam.z, cam.yaw},
                {cam.pitch, dynamics.CargoPitch(time), motion[8] < 0 ? 0.f : dynamics.ImpactSurface(),
                 options.surfaceOnly ? 0.f : 1.f},
                {listener.position[0], listener.position[1], listener.position[2], 0},
                {listener.right[0], listener.right[1], listener.right[2], float(scene.section)},
                {listener.forward[0], listener.forward[1], listener.forward[2], 0}};
    }

    LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM key, LPARAM data)
    {
        if (message == WM_CLOSE || (message == WM_KEYDOWN && key == VK_ESCAPE))
        {
            PostQuitMessage(0);
            return 0;
        }
        auto* editor = reinterpret_cast<Editor*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (editor && editor->Input(window, message, key, data))
            return 0;
        return DefWindowProcW(window, message, key, data);
    }

    PreviewWindow::PreviewWindow(Scene& scene, const Settings& opts) : m_scene(scene)
    {
        SetProcessDPIAware();
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"Tempest";
        wc.lpfnWndProc = WindowProc;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        if (!RegisterClassW(&wc))
            throw std::runtime_error("Window registration failed");
        constexpr DWORD style = WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
        RECT rect{0, 0, static_cast<LONG>(opts.width), static_cast<LONG>(opts.height)};
        AdjustWindowRect(&rect, style, FALSE);
        m_window =
            CreateWindowExW(0, wc.lpszClassName, L"Tempest | SparkEngine D3D12", style, CW_USEDEFAULT, CW_USEDEFAULT,
                            rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, wc.hInstance, nullptr);
        if (!m_window)
            throw std::runtime_error("Window creation failed");
    }

    PreviewWindow::~PreviewWindow()
    {
        SetWindowLongPtrW(m_window, GWLP_USERDATA, 0);
        DestroyWindow(m_window);
    }

    void PreviewWindow::Show(const std::filesystem::path& directory, bool mute)
    {
        m_editor = std::make_unique<Editor>(m_scene, directory, mute);
        SetLastError(ERROR_SUCCESS);
        if (!SetWindowLongPtrW(m_window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(m_editor.get())) &&
            GetLastError() != ERROR_SUCCESS)
            throw std::runtime_error("Could not attach editor");
        ShowWindow(m_window, SW_SHOW);
        m_last = Clock::now();
    }

    std::optional<float> PreviewWindow::NextFrame()
    {
        MSG message{};
        while (message.message != WM_QUIT)
        {
            if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&message);
                DispatchMessageW(&message);
                continue;
            }
            if (IsIconic(m_window))
            {
                WaitMessage();
                continue;
            }
            const auto now = Clock::now();
            // Seek and physics edits can require replaying from a checkpoint.
            // Finish that work before restarting audio and advancing the shot clock.
            const double elapsed = std::chrono::duration<double>(now - m_last).count();
            m_last = now;
            return m_editor->Tick(m_window, elapsed,
                                  [&](float target)
                                  {
                                      PrepareWater(m_scene, target);
                                      m_last = Clock::now();
                                  });
        }
        return std::nullopt;
    }
} // namespace Tempest

int wmain(int argc, wchar_t** argv)
{
    try
    {
        using namespace Tempest;
        const auto start = Clock::now();
        const auto options = Parse(argc, argv);
        if (options.checkPreview)
        {
            RunPreviewChecks();
            return 0;
        }
        if (RunChecks(options))
            return 0;
        Scene scene(options.controls, !options.oneWay, !options.noPressure);
        scene.section = options.section;
        scene.hasVolume = !options.surfaceOnly;
        if (WriteOutput(options, *scene.dynamics))
            return 0;
        Render(options, scene, start);
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Tempest: " << error.what() << '\n';
        return 1;
    }
}
