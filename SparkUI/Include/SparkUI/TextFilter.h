/// @file TextFilter.h
/// Stateless UTF-8 text utilities shared by interactive and headless surfaces.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Spark::Ui
{
    /// ASCII case folding leaves UTF-8 multibyte sequences intact. An empty query shows every row.
    inline bool ContainsIgnoreCase(std::string_view text, std::string_view query) noexcept
    {
        const auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : static_cast<int>(c); };
        return query.empty() || std::search(text.begin(), text.end(), query.begin(), query.end(),
                                            [fold](char a, char b) { return fold(a) == fold(b); }) != text.end();
    }

    /// @brief Which part of a too-long text FitTextToWidth replaces with the ellipsis.
    enum class EllipsisPosition : std::uint8_t
    {
        Leading, ///< Keep the end (".../proj/Scenes"): the tail of a path names the leaf.
        Middle   ///< Keep both ends ("C:/Users/.../Scenes"): drive and leaf stay visible.
    };

    /// @brief Shorten @p text with @p ellipsis so that @p measure of the result is at most @p maxWidth.
    /// @param measure Width of a UTF-8 string in the caller's units; must grow with the string.
    /// @return @p text unchanged when it fits; otherwise the longest shortening that fits, cut only at
    ///         UTF-8 code point boundaries (Middle keeps half the kept code points from each end);
    ///         empty when not even the ellipsis fits or the width/measurement is invalid.
    /// @details ImGui-free and pure, so it is testable with any measure. Allocates the result string;
    ///          O(log n) measure calls.
    inline std::string FitTextToWidth(std::string_view text, float maxWidth,
                                      const std::function<float(std::string_view)>& measure,
                                      EllipsisPosition where = EllipsisPosition::Middle,
                                      std::string_view ellipsis = "\xe2\x80\xa6")
    {
        if (!measure || !std::isfinite(maxWidth) || maxWidth < 0.0f)
        {
            return {};
        }
        const float fullWidth = measure(text);
        if (!std::isfinite(fullWidth) || fullWidth < 0.0f)
        {
            return {};
        }
        if (fullWidth <= maxWidth)
        {
            return std::string(text);
        }
        const auto fitsText = [&](std::string_view candidate)
        {
            const float width = measure(candidate);
            return std::isfinite(width) && width >= 0.0f && width <= maxWidth;
        };
        std::vector<std::size_t> bounds;
        bounds.reserve(text.size() + 1);
        for (std::size_t i = 0; i < text.size(); ++i)
        {
            if ((static_cast<unsigned char>(text[i]) & 0xC0u) != 0x80u)
            {
                bounds.push_back(i);
            }
        }
        bounds.push_back(text.size());
        const std::size_t codePoints = bounds.size() - 1;
        const auto shorten = [&](std::size_t kept)
        {
            const std::size_t head = where == EllipsisPosition::Middle ? kept / 2 : 0;
            const std::size_t tail = kept - head;
            const std::size_t tailStart = bounds[codePoints - tail];
            std::string out;
            // A stray leading continuation byte is not part of any retained code point.
            const auto headBytes = bounds[head] - bounds.front();
            out.reserve(headBytes + ellipsis.size() + (text.size() - tailStart));
            out.append(text.substr(bounds.front(), headBytes));
            out.append(ellipsis);
            out.append(text.substr(tailStart));
            return out;
        };
        const auto fits = [&](std::size_t kept) { return fitsText(shorten(kept)); };
        if (!fits(0))
        {
            return {};
        }
        // Largest number of kept code points that fits. Only measured candidates are returned, so
        // the result fits even where a proportional font makes width not strictly monotonic.
        std::size_t low = 0;
        std::size_t high = codePoints > 0 ? codePoints - 1 : 0;
        while (low < high)
        {
            const std::size_t mid = low + (high - low + 1) / 2;
            if (fits(mid))
            {
                low = mid;
            }
            else
            {
                high = mid - 1;
            }
        }
        return shorten(low);
    }
} // namespace Spark::Ui
