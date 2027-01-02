/**
 * @file ProfilerSampleMath.h
 * @brief Converts frame durations and frame rates for the profiler display.
 */
#pragma once

#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>
#include <vector>

namespace SparkEditor
{
    /// Pure value conversion helpers with no ownership, allocation or thread affinity.
    inline float FrameMilliseconds(float seconds)
    {
        if (!std::isfinite(seconds) || seconds <= 0.0f || seconds > (std::numeric_limits<float>::max)() / 1000.0f)
        {
            return 0.0f;
        }
        return seconds * 1000.0f;
    }

    inline float FramesPerSecond(float milliseconds)
    {
        if (!std::isfinite(milliseconds) || milliseconds < 1000.0f / (std::numeric_limits<float>::max)())
        {
            return 0.0f;
        }
        return 1000.0f / milliseconds;
    }

    inline size_t CounterHistoryCapacity(int requested)
    {
        return requested > 0 ? static_cast<size_t>(requested) : size_t{1};
    }

    /// Keep the newest entries, including when an author shrinks an existing history.
    template <typename T> void AppendProfilerSample(std::vector<T>& history, int requested, T sample)
    {
        const size_t capacity = CounterHistoryCapacity(requested);
        if (history.size() >= capacity)
        {
            const auto remove = static_cast<std::ptrdiff_t>(history.size() - capacity + 1);
            history.erase(history.begin(), history.begin() + remove);
        }
        history.push_back(std::move(sample));
    }
} // namespace SparkEditor
