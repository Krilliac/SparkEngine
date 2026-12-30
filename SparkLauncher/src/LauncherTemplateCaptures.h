/// @file LauncherTemplateCaptures.h
/// Optional reference images shipped with SparkLauncher. No project or manifest supplies a filename.
#pragma once

#include "LauncherGallery.h"
#include "LauncherProcess.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace SparkLauncher::Captures
{
    inline constexpr int kWidth = 352;
    inline constexpr int kHeight = 192;
    inline constexpr int kPitch = kWidth * 4;
    inline constexpr std::size_t kByteCount = kPitch * kHeight;

    /// UI thread. At most one exact RGBA8 read/upload per shipped template per device.
    /// Empty reads and failed uploads also stay cached, never retried in a frame loop.
    /// Owners must retire resources before destroying the corresponding graphics context.
    template <typename Texture> class Cache
    {
      public:
        Cache() = default;
        Cache(const Cache&) = delete;
        Cache& operator=(const Cache&) = delete;

        template <typename Locate, typename Upload>
        [[nodiscard]] const Texture& Get(std::string_view directory, Locate locateExecutable, Upload upload)
        {
            const auto index = BuiltinTemplateIndex(directory);
            if (index == kBuiltinTemplates.size())
            {
                return m_empty;
            }

            auto& slot = m_entries[index];
            if (slot)
            {
                return *slot;
            }
            slot.emplace();

            const auto executable = locateExecutable();
            if (!executable.is_absolute() || !executable.has_filename())
            {
                return *slot;
            }

            const auto path = executable.parent_path() / "Assets" / "Engine" / "TemplatePreviews" /
                              (std::string(kBuiltinTemplates[index].directory) + ".rgba");
            const auto bytes = ReadBoundedRegularFile(path, kByteCount);
            if (bytes && bytes->size() == kByteCount)
            {
                *slot = upload(std::string_view(*bytes));
            }
            return *slot;
        }

        template <typename Retire> void Reset(Retire retire)
        {
            for (auto& slot : m_entries)
            {
                if (slot && *slot)
                {
                    retire(*slot);
                }
                slot.reset();
            }
        }

      private:
        const Texture m_empty{};
        std::array<std::optional<Texture>, kBuiltinTemplates.size()> m_entries{};
    };

    struct Rectangle
    {
        float x = 0;
        float y = 0;
        float width = 0;
        float height = 0;
    };

    /// Contain the full frame in the slot, including a game's corner HUD.
    [[nodiscard]] inline Rectangle Fit(float width, float height)
    {
        if (!std::isfinite(width) || !std::isfinite(height) || width < 1.f || height < 1.f)
        {
            return {};
        }
        const float scale = std::min(width / kWidth, height / kHeight);
        const float w = kWidth * scale;
        const float h = kHeight * scale;
        return {(width - w) * .5f, (height - h) * .5f, w, h};
    }

    struct Presentation
    {
        bool showCapture;
        bool canSwitch;
    };

    /// A packaged reference must never obscure an invalid template or pretend
    /// the current editable scene was rendered. An empty layout is still a map.
    [[nodiscard]] constexpr Presentation Choose(bool uploaded, bool hasLayout, bool blocked, bool preferMap)
    {
        const bool ready = uploaded && !blocked;
        return {ready && (!hasLayout || !preferMap), ready && hasLayout};
    }
} // namespace SparkLauncher::Captures
