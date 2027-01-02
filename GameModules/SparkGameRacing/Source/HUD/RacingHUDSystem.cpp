/**
 * @file RacingHUDSystem.cpp
 * @brief Racing HUD overlay rendering
 */

#include "RacingHUDSystem.h"
#include <Spark/ModuleLog.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <format>

#ifdef SPARK_HAS_IMGUI
#include <Spark/UiTheme.h>
#include <imgui.h>
#endif

namespace Racing
{
#ifdef SPARK_HAS_IMGUI
    namespace
    {
        float RacingUiScale()
        {
            if (const auto* block = Spark::Ui::Sdk::Runtime(); block != nullptr && block->scale > 0.0f)
            {
                return block->scale;
            }
            const ImGuiStyle& style = ImGui::GetStyle();
            return std::max(0.5f, style.FontScaleMain * style.FontScaleDpi);
        }

        float RacingPx(float logical)
        {
            return logical * RacingUiScale();
        }

        void FormatRaceClock(float seconds, char* out, size_t outSize)
        {
            if (!std::isfinite(seconds) || seconds < 0.0f)
            {
                std::snprintf(out, outSize, "--:--.---");
                return;
            }
            const int totalMs = static_cast<int>(std::lround(seconds * 1000.0f));
            const int mins = totalMs / 60000;
            const int secs = (totalMs / 1000) % 60;
            const int ms = totalMs % 1000;
            std::snprintf(out, outSize, "%02d:%02d.%03d", mins, secs, ms);
        }
    } // namespace
#endif

    bool RacingHUDSystem::Initialize(Spark::IEngineContext* context)
    {
        if (!context)
        {
            return false;
        }

        m_context = context;
        m_initialized = true;

        Spark::ModuleLog::Info(m_context, "Racing HUD system initialized");
        Spark::ModuleLog::Info(m_context, "[Racing HUD] HUD system initialized");
        return true;
    }

    void RacingHUDSystem::Update(float deltaTime)
    {
        (void)deltaTime;
        // HUD is purely reactive to data; no per-frame logic needed
    }

    void RacingHUDSystem::Shutdown()
    {
        m_minimapEntries.clear();
        m_initialized = false;
    }

    std::string HUDData::LapSummary() const
    {
        auto summary = std::format("Lap {}/{} | {:.3f} s", currentLap, totalLaps, lapTime);
        if (lastLapTime >= 0.0f && bestLapTime >= 0.0f)
        {
            summary += std::format(" | Last {:.3f} s | Best {:.3f} s | Split {:+.3f} s", lastLapTime, bestLapTime,
                                   lastLapTime - bestLapTime);
        }
        return summary;
    }

    void RacingHUDSystem::SetHUDData(const HUDData& data)
    {
        m_data = data;
    }

    void RacingHUDSystem::SetMinimapEntries(const std::vector<MinimapEntry>& entries)
    {
        m_minimapEntries = entries;
    }

    const char* RacingHUDSystem::GetPositionSuffix(uint32_t position)
    {
        if (position >= 11 && position <= 13)
        {
            return "th";
        }
        switch (position % 10)
        {
        case 1:
            return "st";
        case 2:
            return "nd";
        case 3:
            return "rd";
        default:
            return "th";
        }
    }

    void RacingHUDSystem::RenderSpeedometer()
    {
#ifdef SPARK_HAS_IMGUI
        if (!m_showSpeedometer)
        {
            return;
        }

        using Spark::Ui::Sdk::UiRole;
        const ImU32 okU32 = Spark::Ui::Sdk::Color(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess);
        const ImU32 warnU32 = Spark::Ui::Sdk::Color(UiRole::Warning, Spark::Ui::Sdk::kFallbackWarning);
        const ImU32 errU32 = Spark::Ui::Sdk::Color(UiRole::Error, Spark::Ui::Sdk::kFallbackError);
        const ImU32 textU32 = Spark::Ui::Sdk::Color(UiRole::Text, ImGui::GetColorU32(ImGuiCol_Text));

        const float speedFraction = std::clamp(m_data.speed / std::max(1.0f, m_data.maxSpeed), 0.0f, 1.0f);
        const float rpmFraction = std::clamp(m_data.rpm, 0.0f, 1.0f);
        const bool redline = rpmFraction > 0.85f;

        // Analog arc tachometer + central digital KM/H & Gear dial
        const float dialSize = RacingPx(132.0f);
        const ImVec2 dialOrigin = ImGui::GetCursorScreenPos();
        const ImVec2 dialReserve(dialSize, RacingPx(92.0f));
        ImGui::Dummy(dialReserve);

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 center(dialOrigin.x + dialSize * 0.5f, dialOrigin.y + RacingPx(62.0f));
        const float radius = RacingPx(48.0f);
        constexpr float kStartAngle = 2.6179939f; // 150 deg
        constexpr float kSweepAngle = 4.1887902f; // 240 deg

        dl->PathArcTo(center, radius, kStartAngle, kStartAngle + kSweepAngle, 28);
        dl->PathStroke(Spark::Ui::Sdk::Color(UiRole::SurfaceOverlay, ImGui::GetColorU32(ImGuiCol_FrameBg)), 0,
                       RacingPx(7.0f));

        if (rpmFraction > 0.01f)
        {
            const ImU32 arcCol = redline ? errU32 : (rpmFraction > 0.65f ? warnU32 : okU32);
            dl->PathArcTo(center, radius, kStartAngle, kStartAngle + kSweepAngle * rpmFraction, 28);
            dl->PathStroke(arcCol, 0, RacingPx(7.0f));
        }

        char speedStr[24];
        std::snprintf(speedStr, sizeof(speedStr), "%d", static_cast<int>(std::lround(m_data.speed)));
        ImFont* boldFont = Spark::Ui::Sdk::HudFontBold();
        const float speedFontSz = RacingPx(24.0f);
        const ImVec2 speedSz = boldFont->CalcTextSizeA(speedFontSz, 1e9f, 0.0f, speedStr);
        dl->AddText(boldFont, speedFontSz, ImVec2(center.x - speedSz.x * 0.5f, center.y - RacingPx(20.0f)), textU32,
                    speedStr);

        char gearStr[32];
        std::snprintf(gearStr, sizeof(gearStr), "KM/H  |  G%u%s", m_data.gear, redline ? " !" : "");
        const ImVec2 gearSz = ImGui::CalcTextSize(gearStr);
        dl->AddText(ImVec2(center.x - gearSz.x * 0.5f, center.y + RacingPx(6.0f)), redline ? errU32 : warnU32, gearStr);

        const ImVec4 speedColor = ImGui::ColorConvertU32ToFloat4(speedFraction > 0.82f ? errU32 : okU32);
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, speedColor);
        const ImVec2 barSize(RacingPx(210.0f), RacingPx(16.0f));
        char speedOverlay[32];
        std::snprintf(speedOverlay, sizeof(speedOverlay), "%d / %d km/h", static_cast<int>(m_data.speed),
                      static_cast<int>(m_data.maxSpeed));
        ImGui::ProgressBar(speedFraction, barSize, speedOverlay);
        ImGui::PopStyleColor();
#endif
    }

    void RacingHUDSystem::RenderTachometer()
    {
#ifdef SPARK_HAS_IMGUI
        if (!m_showSpeedometer)
        {
            return;
        }
        using Spark::Ui::Sdk::UiRole;
        const float rpmFraction = std::clamp(m_data.rpm, 0.0f, 1.0f);
        const ImU32 rpmU32 = rpmFraction > 0.85f
                                 ? Spark::Ui::Sdk::Color(UiRole::Error, Spark::Ui::Sdk::kFallbackError)
                                 : Spark::Ui::Sdk::Color(UiRole::Warning, Spark::Ui::Sdk::kFallbackWarning);
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImGui::ColorConvertU32ToFloat4(rpmU32));
        const ImVec2 tachSize(RacingPx(210.0f), RacingPx(13.0f));
        char rpmText[32];
        std::snprintf(rpmText, sizeof(rpmText), "RPM %d%s", static_cast<int>(rpmFraction * 8000.0f),
                      rpmFraction > 0.85f ? " [SHIFT]" : "");
        ImGui::ProgressBar(rpmFraction, tachSize, rpmText);
        ImGui::PopStyleColor();
#endif
    }

    void RacingHUDSystem::RenderMinimap()
    {
#ifdef SPARK_HAS_IMGUI
        if (!m_showMinimap || m_minimapEntries.empty())
        {
            return;
        }

        using Spark::Ui::Sdk::UiRole;
        const float boxExtent = RacingPx(156.0f);
        const ImVec2 childSize(boxExtent, boxExtent);
        ImGui::BeginChild("Minimap", childSize, true);
        ImGui::TextDisabled("TRACK RADAR (%zu)", m_minimapEntries.size());

        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const float pad = RacingPx(10.0f);
        const float mapSize = boxExtent - RacingPx(36.0f);

        // Find bounds for mapping world coords to minimap
        float minX = m_minimapEntries[0].x;
        float maxX = minX;
        float minZ = m_minimapEntries[0].z;
        float maxZ = minZ;
        for (const auto& entry : m_minimapEntries)
        {
            minX = std::min(minX, entry.x);
            maxX = std::max(maxX, entry.x);
            minZ = std::min(minZ, entry.z);
            maxZ = std::max(maxZ, entry.z);
        }
        const float rangeX = std::max(maxX - minX, 1.0f);
        const float rangeZ = std::max(maxZ - minZ, 1.0f);

        const ImU32 playerCol = Spark::Ui::Sdk::Color(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess);
        const ImU32 leaderCol = Spark::Ui::Sdk::Color(UiRole::Warning, Spark::Ui::Sdk::kFallbackWarning);
        const ImU32 rivalCol = Spark::Ui::Sdk::Color(UiRole::Error, Spark::Ui::Sdk::kFallbackError);

        for (const auto& entry : m_minimapEntries)
        {
            const float normX = (entry.x - minX) / rangeX;
            const float normZ = (entry.z - minZ) / rangeZ;
            const float dotX = origin.x + pad + normX * mapSize;
            const float dotY = origin.y + pad * 0.4f + normZ * mapSize;

            const ImU32 color = entry.isPlayer ? playerCol : (entry.position == 1 ? leaderCol : rivalCol);
            const float dotRadius = entry.isPlayer ? RacingPx(5.5f) : RacingPx(3.5f);
            drawList->AddCircleFilled(ImVec2(dotX, dotY), dotRadius, color);
            if (entry.isPlayer)
            {
                drawList->AddCircle(ImVec2(dotX, dotY), dotRadius + RacingPx(2.5f),
                                    Spark::Ui::Sdk::Color(UiRole::Text, ImGui::GetColorU32(ImGuiCol_Text)));
            }
        }

        ImGui::EndChild();
#endif
    }

    void RacingHUDSystem::RenderPositionIndicator()
    {
#ifdef SPARK_HAS_IMGUI
        if (!m_showStandings)
        {
            return;
        }
        using Spark::Ui::Sdk::UiRole;
        const ImVec4 podiumCol = ImGui::ColorConvertU32ToFloat4(
            m_data.position == 1 ? Spark::Ui::Sdk::Color(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess)
                                 : Spark::Ui::Sdk::Color(UiRole::Warning, Spark::Ui::Sdk::kFallbackWarning));
        ImGui::TextColored(podiumCol, "POS  P%u (%u%s / %u)", m_data.position, m_data.position,
                           GetPositionSuffix(m_data.position), m_data.totalRacers);
#endif
    }

    void RacingHUDSystem::RenderLapCounter()
    {
#ifdef SPARK_HAS_IMGUI
        if (!m_showStandings)
        {
            return;
        }
        using Spark::Ui::Sdk::UiRole;
        char curBuf[24];
        char totalBuf[24];
        FormatRaceClock(m_data.lapTime, curBuf, sizeof(curBuf));
        FormatRaceClock(m_data.totalTime, totalBuf, sizeof(totalBuf));

        ImGui::Text("LAP  %u / %u", m_data.currentLap, m_data.totalLaps);
        ImGui::Text("Current: %s", curBuf);
        if (m_data.bestLapTime >= 0.0f)
        {
            char bestBuf[24];
            FormatRaceClock(m_data.bestLapTime, bestBuf, sizeof(bestBuf));
            const ImVec4 bestCol = ImGui::ColorConvertU32ToFloat4(
                Spark::Ui::Sdk::Color(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess));
            ImGui::TextColored(bestCol, "Best:    %s", bestBuf);
        }
        if (m_data.lastLapTime >= 0.0f && m_data.bestLapTime >= 0.0f)
        {
            const float delta = m_data.lastLapTime - m_data.bestLapTime;
            const auto color = delta <= 0.0f ? Spark::Ui::Sdk::Color(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess)
                                             : Spark::Ui::Sdk::Color(UiRole::Warning, Spark::Ui::Sdk::kFallbackWarning);
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(color), "Last %.3f s   vs best %+.3f s",
                               m_data.lastLapTime, delta);
        }
        ImGui::Text("Race:    %s", totalBuf);
#endif
    }

    void RacingHUDSystem::RenderBoostMeter()
    {
#ifdef SPARK_HAS_IMGUI
        using Spark::Ui::Sdk::UiRole;
        const float nitroFraction = std::clamp(m_data.nitroLevel, 0.0f, 1.0f);
        const bool boosting = m_data.boostActive > 0.0f;
        const ImU32 nitroU32 = boosting ? Spark::Ui::Sdk::Color(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess)
                                        : Spark::Ui::Sdk::Color(UiRole::Info, ImGui::GetColorU32(ImGuiCol_TextLink));
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImGui::ColorConvertU32ToFloat4(nitroU32));
        const ImVec2 nitroSize(RacingPx(210.0f), RacingPx(15.0f));
        char nitroLabel[40];
        if (boosting)
        {
            std::snprintf(nitroLabel, sizeof(nitroLabel), "NITRO BOOSTING (%.1fs)", m_data.boostActive);
        }
        else
        {
            std::snprintf(nitroLabel, sizeof(nitroLabel), "NITRO %d%% [N]", static_cast<int>(nitroFraction * 100.0f));
        }
        ImGui::ProgressBar(nitroFraction, nitroSize, nitroLabel);
        ImGui::PopStyleColor();
#endif
    }

    void RacingHUDSystem::RenderCountdown()
    {
#ifdef SPARK_HAS_IMGUI
        using Spark::Ui::Sdk::UiRole;
        const ImVec4 errCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Error, Spark::Ui::Sdk::kFallbackError));
        const ImVec4 okCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess));

        if (m_data.raceState == RaceState::Finished)
        {
            ImGui::TextColored(okCol, "=== CHECKERED FLAG — FINISHED P%u ===", m_data.position);
            ImGui::Separator();
            return;
        }
        if (m_data.raceState != RaceState::Countdown)
        {
            return;
        }

        const int count = static_cast<int>(std::ceil(m_data.countdown));
        if (count > 0)
        {
            const char* gantry = count >= 3 ? "[O] [ ] [ ]" : (count == 2 ? "[O] [O] [ ]" : "[O] [O] [O]");
            ImGui::TextColored(errCol, "START GANTRY  %s   T-%d", gantry, count);
        }
        else
        {
            ImGui::TextColored(okCol, "GREEN FLAG — GO! GO! GO!");
        }
        ImGui::Separator();
#endif
    }

    void RacingHUDSystem::RenderDebugUI()
    {
        RenderWithDiagnostics({});
    }

    void RacingHUDSystem::RenderWithDiagnostics(const std::function<void()>& drawDiagnostics)
    {
#ifdef SPARK_HAS_IMGUI
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        if (vp)
        {
            ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + RacingPx(16.0f), vp->WorkPos.y + RacingPx(16.0f)),
                                    ImGuiCond_FirstUseEver);
            const ImVec2 available(std::max(1.0f, vp->WorkSize.x - RacingPx(32.0f)),
                                   std::max(1.0f, vp->WorkSize.y - RacingPx(32.0f)));
            ImGui::SetNextWindowSizeConstraints(ImVec2(), available);
            const ImVec2 initSz(std::min(RacingPx(300.0f), available.x), std::min(RacingPx(540.0f), available.y));
            ImGui::SetNextWindowSize(initSz, ImGuiCond_FirstUseEver);
        }

        if (!ImGui::Begin("Racing Cockpit Telemetry HUD", nullptr, ImGuiWindowFlags_HorizontalScrollbar))
        {
            ImGui::End();
            return;
        }

        RenderCountdown();
        RenderPositionIndicator();
        RenderLapCounter();
        if (m_showStandings && m_showSpeedometer)
        {
            ImGui::Separator();
        }
        RenderSpeedometer();
        RenderTachometer();
        RenderBoostMeter();
        if (m_showMinimap)
        {
            ImGui::Separator();
            RenderMinimap();
        }

        if (ImGui::CollapsingHeader("HUD Layer Toggles"))
        {
            ImGui::Checkbox("Show Speedometer", &m_showSpeedometer);
            ImGui::Checkbox("Show Minimap", &m_showMinimap);
            ImGui::Checkbox("Show Standings", &m_showStandings);
        }

        if (drawDiagnostics && ImGui::CollapsingHeader("Subsystem Diagnostics"))
        {
            ImGui::PushID("RacingDiagnostics");
            drawDiagnostics();
            ImGui::PopID();
        }
        ImGui::End();
#else
        (void)drawDiagnostics;
#endif
    }

} // namespace Racing
