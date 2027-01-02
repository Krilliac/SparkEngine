/**
 * @file PlayPacing.h
 * @brief Collects timing samples for the active starter play session.
 */
#pragma once

#include "Utils/SaveFileDurability.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <sstream>

namespace Spark::Templates
{
    // Wall-clock intervals between game updates. Includes present/wait time.
    // Independent of simulation time scale, capture and GPU clock domains.
    struct PlayPacingSample
    {
        unsigned long long sequence = 0;
        unsigned count = 0;
        double average = 0, median = 0, p95 = 0, p99 = 0, longest = 0;

        bool Read(std::istream& stream)
        {
            PlayPacingSample next;
            stream >> std::ws;
            if (stream.peek() == '-' || !(stream >> next.sequence >> std::ws) || stream.peek() == '-' ||
                !(stream >> next.count >> next.average >> next.median >> next.p95 >> next.p99 >> next.longest) ||
                !next.sequence || !next.count || next.count > 600 || !std::isfinite(next.longest) ||
                !(next.average > 0 && next.average <= next.longest) ||
                !(next.median > 0 && next.median <= next.p95 && next.p95 <= next.p99 && next.p99 <= next.longest))
            {
                return false;
            }
            stream >> std::ws;
            if (!stream.eof())
            {
                return false;
            }
            *this = next;
            return true;
        }

        const char* Recommendation(unsigned target) const
        {
            if (count < 30 || target == 0)
            {
                return "Gathering a longer sample.";
            }
            const double budget = 1000.0 / target;
            if (median > budget * 1.05)
            {
                return "Most updates exceed budget. Try a smaller window and compare the median. Check the frame cap.";
            }
            if (p95 > budget * 1.10)
            {
                return "Frame times vary. Compare the same route with fewer visible objects or lower shadow quality.";
            }
            if (longest > budget * 2)
            {
                return "Isolated hitch. Repeat the route after loading to check for one-time asset work.";
            }
            return "Within budget. Try higher detail and compare the 95th percentile.";
        }
    };

    class PlayPacing
    {
      public:
        using Clock = std::chrono::steady_clock;
        void Tick(const std::filesystem::path& scene, Clock::time_point now = Clock::now())
        {
            namespace fs = std::filesystem;
            if (now >= m_probe)
            {
                m_probe = now + std::chrono::milliseconds(500);
                const auto control = scene.parent_path() / "Pacing.enabled";
                std::error_code ec;
                const bool active =
                    fs::is_regular_file(control, ec) && !SaveFileDurability::PathContainsLinkOrReparseEscape(control);
                if (!active || !m_active)
                {
                    m_previous = now;
                    m_count = m_cursor = 0;
                    m_active = active;
                    m_publish = now + std::chrono::seconds(1);
                    return;
                }
            }
            if (!m_active || now <= m_previous)
            {
                return;
            }
            m_ms[m_cursor] = std::chrono::duration<double, std::milli>(now - m_previous).count();
            m_previous = now;
            m_cursor = (m_cursor + 1) % m_ms.size();
            m_count = std::min(m_count + 1, m_ms.size());
            if (now < m_publish)
            {
                return;
            }
            m_publish = now + std::chrono::seconds(1);
            auto sorted = m_ms;
            std::sort(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(m_count));
            double sum = 0.0;
            for (std::size_t i = 0; i < m_count; ++i)
            {
                sum += sorted[i];
            }
            const auto percentile = [&](std::size_t p) { return sorted[(p * m_count - 1) / 100]; };
            std::ostringstream out;
            out << ++m_sequence << ' ' << m_count << ' ' << sum / static_cast<double>(m_count) << ' ' << percentile(50)
                << ' ' << percentile(95) << ' ' << percentile(99) << ' ' << sorted[m_count - 1];
            std::error_code ec;
            const auto status = scene.parent_path() / "Pacing.status";
            if (!SaveFileDurability::PathContainsLinkOrReparseEscape(status))
            {
                (void)SaveFileDurability::PublishFileAtomically(status, out.str(), ec);
            }
        }

      private:
        std::array<double, 600> m_ms{};
        std::size_t m_count = 0, m_cursor = 0;
        unsigned long long m_sequence = 0;
        bool m_active = false;
        Clock::time_point m_probe{}, m_publish{}, m_previous{};
    };
} // namespace Spark::Templates
