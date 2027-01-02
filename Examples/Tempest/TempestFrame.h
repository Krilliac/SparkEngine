#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <windows.h>

namespace Tempest
{
    using Clock = std::chrono::steady_clock;
    struct Scene;
    struct Settings;
    class Editor;

    // HLSL b0 is eleven packed float4s, passed inline instead of a descriptor.
    struct Constants
    {
        float shot[4];
        std::array<float, 16> motion;
        float controls[4], eye[4], view[4], position[4], right[4], forward[4];
    };
    static_assert(sizeof(Constants) == 44 * sizeof(float));

    // Render thread only. The solver owns its state, and writes directly into
    // the current slot's mapped upload without retaining a pointer to it.
    std::size_t SurfaceFloatCount() noexcept;
    void InitializeWater(Scene& scene);
    void PrepareWater(const Scene& scene, float time);
    void WriteSurface(const Scene& scene, float time, float* output, bool spray) noexcept;
    Constants SampleFrame(const Scene& scene, const Settings& options, float time);

    // The swap chain must be released before the window. Show attaches the
    // editor after the chain exists, so audio starts only for a live preview.
    class PreviewWindow
    {
      public:
        PreviewWindow(Scene& scene, const Settings& options);
        ~PreviewWindow();
        PreviewWindow(const PreviewWindow&) = delete;
        PreviewWindow& operator=(const PreviewWindow&) = delete;

        HWND Handle() const { return m_window; }
        void Show(const std::filesystem::path& directory, bool mute);
        std::optional<float> NextFrame();

      private:
        Scene& m_scene;
        HWND m_window{};
        std::unique_ptr<Editor> m_editor;
        Clock::time_point m_last{};
    };

    void Render(const Settings& options, Scene& scene, Clock::time_point start);
} // namespace Tempest
