/// @file WorkspaceLayout.h
/// Pure dock geometry and relative asset path display rules. No renderer or filesystem access.
#pragma once

#include "SparkUI/Viewport.h"

#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace Spark::Ui
{
    /// Fit N panes into whole device pixels, excluding splitters. Pin undersized panes first,
    /// then redistribute the remaining space proportionally. Cumulative rounding leaves no
    /// seams and feeding the output back as weights reproduces exactly the same split.
    template <std::size_t N>
    [[nodiscard]] std::optional<std::array<float, N>> FitPanes(OverlayRect area, bool vertical,
                                                               const std::array<float, N>& weights,
                                                               const std::array<float, N>& minimum)
    {
        static_assert(N > 0);
        if (!area.Valid())
        {
            return std::nullopt;
        }
        double remaining = std::floor(vertical ? area.height : area.width);
        std::array<float, N> pixels{};
        double required = 0;
        for (std::size_t i = 0; i < N; ++i)
        {
            if (!std::isfinite(weights[i]) || !(weights[i] > 0) || !std::isfinite(minimum[i]) || !(minimum[i] > 0))
            {
                return std::nullopt;
            }
            required += std::ceil(minimum[i]);
        }
        if (required > remaining)
        {
            return std::nullopt;
        }

        for (;;)
        {
            double sum = 0;
            for (std::size_t i = 0; i < N; ++i)
            {
                if (pixels[i] == 0)
                {
                    sum += weights[i];
                }
            }
            bool pinned = false;
            for (std::size_t i = 0; i < N; ++i)
            {
                const float floorPx = std::ceil(minimum[i]);
                if (pixels[i] == 0 && remaining * weights[i] < sum * floorPx)
                {
                    pixels[i] = floorPx;
                    remaining -= floorPx;
                    pinned = true;
                    break;
                }
            }
            if (!pinned)
            {
                double cumulative = 0;
                double previous = 0;
                for (std::size_t i = 0; i < N; ++i)
                {
                    if (pixels[i] == 0)
                    {
                        cumulative += weights[i];
                        const double boundary = std::round(remaining * cumulative / sum);
                        pixels[i] = static_cast<float>(boundary - previous);
                        previous = boundary;
                    }
                }
                return pixels;
            }
        }
    }

    /// Check both separator conventions independent of host OS. Reject drive/stream prefixes,
    /// empty components and Win32 trailing-dot/space aliases before hiding any path segment.
    [[nodiscard]] inline bool ValidBreadcrumbPath(std::string_view path) noexcept
    {
        if (path.empty() ||
            std::any_of(path.begin(), path.end(), [](unsigned char c) { return c == ':' || c < 32 || c == 127; }))
        {
            return false;
        }
        for (;;)
        {
            const auto end = path.find_first_of("/\\");
            const auto part = path.substr(0, end);
            if (part.empty() || part.back() == '.' || part.back() == ' ')
            {
                return false;
            }
            if (end == std::string_view::npos)
            {
                return true;
            }
            path.remove_prefix(end + 1);
        }
    }

    /// Keep the entire root and leaf. Restore as many nearest ancestors as will fit.
    /// Return empty if even the shortest unambiguous breadcrumb cannot be displayed.
    [[nodiscard]] inline std::string FitBreadcrumb(std::string_view relativePath, float maxWidth,
                                                   const std::function<float(std::string_view)>& measure)
    {
        if (!measure || !(maxWidth > 0) || !std::isfinite(maxWidth) || !ValidBreadcrumbPath(relativePath))
        {
            return {};
        }
        std::string path(relativePath);
        std::replace(path.begin(), path.end(), '\\', '/');
        const auto fits = [&](std::string_view text)
        {
            const float width = measure(text);
            return width > 0 && width <= maxWidth;
        };
        if (fits(path))
        {
            return path;
        }
        const auto rootEnd = path.find('/');
        auto slash = path.rfind('/');
        if (rootEnd == slash)
        {
            return {};
        }
        const std::string prefix = path.substr(0, rootEnd) + "/...";
        std::string result;
        while (slash > rootEnd)
        {
            auto candidate = prefix + path.substr(slash);
            if (!fits(candidate))
            {
                break;
            }
            result = std::move(candidate);
            slash = path.rfind('/', slash - 1);
        }
        return result;
    }
} // namespace Spark::Ui
