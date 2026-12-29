/**
 * @file TimeOfDaySystem.cpp
 * @brief Time-of-day simulation — sun position, light color, ambient intensity
 */

#include "TimeOfDaySystem.h"
#include "../../Utils/LogMacros.h"

#include <cmath>
#include <cstdio>
#include <limits>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

using namespace DirectX;

namespace Spark
{

    TimeOfDaySystem& TimeOfDaySystem::GetInstance()
    {
        static TimeOfDaySystem instance;
        return instance;
    }

    void TimeOfDaySystem::Update(float deltaTime)
    {
        if (m_paused || !std::isfinite(deltaTime) || deltaTime <= 0.0f || m_timeScale == 0.0f)
        {
            return;
        }

        // Reduce before adding the current hour so even very large steps preserve the starting phase.
        constexpr double secondsPerDay = 86400.0;
        const double elapsed = static_cast<double>(deltaTime) * m_timeScale;
        double days = std::floor(elapsed / secondsPerDay);
        const double hour = m_hour + std::fmod(elapsed, secondsPerDay) / 3600.0;
        m_hour = static_cast<float>(std::fmod(hour, 24.0));
        if (hour >= 24.0 || m_hour >= 24.0f)
        {
            days += 1.0;
            if (m_hour >= 24.0f)
            {
                m_hour = 0.0f;
            }
        }
        if (days > 0.0)
        {
            const double remaining = std::numeric_limits<int>::max() - m_dayCount;
            m_dayCount += static_cast<int>(std::min(days, remaining));
            SPARK_LOG_INFO(Spark::LogCategory::Scene, "Day cycle advanced to day %d", m_dayCount);
        }

        UpdateSunState();
    }

    void TimeOfDaySystem::SetTimeOfDay(float hour)
    {
        if (!std::isfinite(hour))
        {
            return;
        }
        float oldHour = m_hour;
        m_hour = std::fmod(std::max(0.0f, hour), 24.0f);
        SPARK_LOG_INFO(Spark::LogCategory::Scene, "TimeOfDay set from %.2f to %.2f", oldHour, m_hour);
        UpdateSunState();
    }

    DayPeriod TimeOfDaySystem::GetDayPeriod() const
    {
        if (m_hour < 5.0f)
        {
            return DayPeriod::Night;
        }
        if (m_hour < 7.0f)
        {
            return DayPeriod::Dawn;
        }
        if (m_hour < 10.0f)
        {
            return DayPeriod::Morning;
        }
        if (m_hour < 14.0f)
        {
            return DayPeriod::Midday;
        }
        if (m_hour < 17.0f)
        {
            return DayPeriod::Afternoon;
        }
        if (m_hour < 19.0f)
        {
            return DayPeriod::Dusk;
        }
        if (m_hour < 21.0f)
        {
            return DayPeriod::Evening;
        }
        return DayPeriod::LateNight;
    }

    std::string TimeOfDaySystem::GetTimeString() const
    {
        int h = static_cast<int>(m_hour);
        int m = static_cast<int>((m_hour - static_cast<float>(h)) * 60.0f);
        char buf[8];
        std::snprintf(buf, sizeof(buf), "%02d:%02d", h, m);
        return std::string(buf);
    }

    // =========================================================================
    // Sun state computation
    // =========================================================================

    void TimeOfDaySystem::UpdateSunState()
    {
        // Map hour to angle: 6:00 = sunrise (0 elevation), 12:00 = noon (max elevation),
        // 18:00 = sunset (0 elevation). Uses a shifted sine wave.
        // angle = (hour/24) * 2*PI - PI/2, so that hour=6 -> angle=0, hour=12 -> PI/2
        float t = m_hour / 24.0f;
        float angle = t * 2.0f * static_cast<float>(M_PI) - static_cast<float>(M_PI) / 2.0f;

        // Sun elevation (y) and east-west position (x)
        // At noon (angle = PI/2): y = 1 (directly overhead)
        // At midnight (angle = -PI/2): y = -1 (below horizon)
        float elevation = std::sin(angle);
        float azimuth = std::cos(angle);

        // Normalize the direction vector
        float len = std::sqrt(elevation * elevation + azimuth * azimuth);
        if (len > 0.0001f)
        {
            m_sunDirection.x = azimuth / len;
            m_sunDirection.y = elevation / len;
            m_sunDirection.z = 0.0f;
        }

        // Sun intensity: ramp from 0 at horizon to 1 when fully above
        m_sunIntensity = std::clamp(elevation * 2.0f, 0.0f, 1.0f);

        // Sun color varies with time of day:
        // - Dawn/dusk (sun near horizon): warm orange/red
        // - Midday: white-ish
        // - Night: no sun contribution
        constexpr XMFLOAT3 kNoonColor{1.0f, 0.98f, 0.92f};    // Slightly warm white
        constexpr XMFLOAT3 kDawnDuskColor{1.0f, 0.55f, 0.2f}; // Warm orange
        constexpr XMFLOAT3 kNightColor{0.1f, 0.1f, 0.2f};     // Deep blue

        if (elevation > 0.3f)
        {
            // Full daylight — interpolate from dawn to noon
            float dayT = std::clamp((elevation - 0.3f) / 0.7f, 0.0f, 1.0f);
            m_sunColor = LerpColor(kDawnDuskColor, kNoonColor, dayT);
        }
        else if (elevation > 0.0f)
        {
            // Near horizon — dawn/dusk colors
            float horizonT = elevation / 0.3f;
            m_sunColor = LerpColor(kNightColor, kDawnDuskColor, horizonT);
        }
        else
        {
            // Below horizon — night
            m_sunColor = kNightColor;
        }

        // Ambient light: brighter during day, dim blue at night
        constexpr XMFLOAT3 kDayAmbient{0.15f, 0.15f, 0.14f};
        constexpr XMFLOAT3 kNightAmbient{0.03f, 0.03f, 0.06f};
        float ambientT = std::clamp(elevation + 0.2f, 0.0f, 1.0f);
        m_ambientColor = LerpColor(kNightAmbient, kDayAmbient, ambientT);
        m_ambientIntensity = 0.1f + 0.3f * ambientT;

        SPARK_LOG_EVERY_SECONDS(Spark::LogLevel::Trace, Spark::LogCategory::Scene, 10,
                                "TimeOfDay: hour=%.2f sunIntensity=%.2f ambientIntensity=%.2f", m_hour, m_sunIntensity,
                                m_ambientIntensity);
    }

    DirectX::XMFLOAT3 TimeOfDaySystem::LerpColor(const XMFLOAT3& a, const XMFLOAT3& b, float t)
    {
        return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
    }

} // namespace Spark
