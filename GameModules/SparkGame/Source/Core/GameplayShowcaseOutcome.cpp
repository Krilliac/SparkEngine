/**
 * @file GameplayShowcaseOutcome.cpp
 * @brief GameplayShowcase::GetOutcome / FormatOutcome — the showcase_outcome record
 *
 * Kept apart from GameplayShowcase.cpp, which already holds the subsystem demos; this is the same class.
 */

#include "GameplayShowcase.h"

#include <Spark/NativeDiagnostics.h>
#include <Spark/ITemplateSceneService.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>

ShowcaseOutcome GameplayShowcase::GetOutcome() const
{
    ShowcaseOutcome outcome;
    outcome.coroutineStage = m_coroutineStage;
    outcome.totalDamageEvents = m_totalDamageEvents;
    outcome.totalKillEvents = m_totalKillEvents;
    outcome.totalWeatherChanges = m_totalWeatherChanges;
    outcome.exhibitPlaced = static_cast<uint32_t>(m_exhibitEntities.size());
    outcome.spawnedCount = static_cast<uint32_t>(m_spawnedEntities.size());

    World* world = m_context ? m_context->GetWorld() : nullptr;
    if (world)
    {
        float health = 0, maxHealth = 0;
        bool dead = false;
        if (m_coroutineTarget &&
            Spark::NativeDiagnostics::WorldGetHealth(*world, *m_coroutineTarget, health, maxHealth, dead) &&
            std::isfinite(health))
            outcome.coroutineTargetHealth = static_cast<int>(std::lround(health));

        // A prop counts as resolved when its mesh file exists where the asset pipeline opens a relative mesh
        // path: under the working directory, which is the installed bin directory in a packaged run.
        for (uint32_t entityId : m_exhibitEntities)
        {
            const auto meshPath = Spark::NativeDiagnostics::WorldGetMeshPath(*world, entityId);
            std::error_code error;
            if (!meshPath.empty() && std::filesystem::is_regular_file(std::filesystem::u8path(meshPath), error))
                ++outcome.exhibitResolved;
        }
    }

    if (const auto* scenes = m_context ? m_context->GetTemplateSceneService() : nullptr)
    {
        outcome.weatherName = std::string(scenes->GetCurrentWeatherName());
        const float hour = scenes->GetTimeOfDay();
        if (std::isfinite(hour) && hour >= 0)
            outcome.hourHundredths = static_cast<int>(std::lround(hour * 100.0f));
    }

    return outcome;
}

std::string GameplayShowcase::FormatOutcome(const ShowcaseOutcome& outcome)
{
    std::string stage = outcome.coroutineStage;
    std::replace(stage.begin(), stage.end(), ' ', '_');
    const std::string targetHealth =
        outcome.coroutineTargetHealth < 0 ? std::string("n/a") : std::to_string(outcome.coroutineTargetHealth);
    const std::string hour = outcome.hourHundredths < 0
                                 ? std::string("n/a")
                                 : std::format("{}.{:02}", outcome.hourHundredths / 100, outcome.hourHundredths % 100);
    return std::format("SPARK_SHOWCASE_OUTCOME stage={} target_hp={} damage_events={} kill_events={} "
                       "weather_changes={} weather={} hour={} exhibit={}/{} spawned={}",
                       stage, targetHealth, outcome.totalDamageEvents, outcome.totalKillEvents,
                       outcome.totalWeatherChanges, outcome.weatherName, hour, outcome.exhibitPlaced,
                       outcome.exhibitResolved, outcome.spawnedCount);
}
