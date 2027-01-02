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
    outcome.stageTracked = static_cast<uint32_t>(m_stageEntities.size());

    World* world = GetOwnedWorld();
    outcome.worldAttached = world != nullptr;
    if (world)
    {
        const auto owner = reinterpret_cast<uintptr_t>(this);
        float health = 0, maxHealth = 0;
        bool dead = false;
        if (ReadCoroutineTargetHealth(health, maxHealth, dead) && std::isfinite(health))
        {
            outcome.coroutineTargetHealth = static_cast<int>(std::lround(health));
        }

        // A prop counts as resolved when its mesh file exists where the asset pipeline opens a relative mesh
        // path: under the working directory, which is the installed bin directory in a packaged run.
        const auto meshExists = [world](uint32_t entityId)
        {
            const auto meshPath = Spark::NativeDiagnostics::WorldGetMeshPath(*world, entityId);
            std::error_code error;
            const std::u8string path(meshPath.begin(), meshPath.end());
            return !path.empty() && std::filesystem::is_regular_file(path, error);
        };
        for (const uint32_t entityId : m_exhibitEntities)
        {
            if (Spark::NativeDiagnostics::WorldIsOwnedByNonce(*world, entityId, owner) && meshExists(entityId))
            {
                ++outcome.exhibitResolved;
            }
        }

        for (const uint32_t entityId : m_stageEntities)
        {
            if (!Spark::NativeDiagnostics::WorldIsOwnedByNonce(*world, entityId, owner))
            {
                continue;
            }
            ++outcome.stageAlive;
            if (meshExists(entityId))
            {
                ++outcome.stageResolved;
            }
        }
        outcome.stageCameraOwned = m_stageCamera != UINT32_MAX &&
                                   Spark::NativeDiagnostics::WorldIsOwnedByNonce(*world, m_stageCamera, owner) &&
                                   Spark::NativeDiagnostics::WorldHasCamera(*world, m_stageCamera);
    }

    if (const auto* scenes = m_context ? m_context->GetTemplateSceneService() : nullptr)
    {
        outcome.weatherName = std::string(scenes->GetCurrentWeatherName());
        const float hour = scenes->GetTimeOfDay();
        if (std::isfinite(hour) && hour >= 0)
        {
            outcome.hourHundredths = static_cast<int>(std::lround(hour * 100.0f));
        }
    }

    return outcome;
}

std::string GameplayShowcase::FormatStageOutcome(const ShowcaseOutcome& outcome)
{
    return std::format("SPARK_SHOWCASE_STAGE world={} tracked={} live={} meshes={} camera={}",
                       outcome.worldAttached ? 1 : 0, outcome.stageTracked, outcome.stageAlive, outcome.stageResolved,
                       outcome.stageCameraOwned ? 1 : 0);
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
