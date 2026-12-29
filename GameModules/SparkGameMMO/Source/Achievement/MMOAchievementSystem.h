/**
 * @file MMOAchievementSystem.h
 * @brief Achievement tracking with stat-based criteria and tiered rewards
 * @author Spark Engine Team
 * @date 2026
 */

#pragma once

#include "Spark/IEngineContext.h"
#include "Enums/MMOEnums.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace MMO
{

    /// @brief A single criterion within an achievement
    struct AchievementCriterion
    {
        std::string description;
        std::string trackingKey; ///< e.g., "kills_total", "quests_completed"
        int requiredCount = 1;
    };

    /// @brief Reward for completing an achievement
    struct AchievementReward
    {
        int xp = 0;
        int currency = 0;
        std::string title;
        int points = 10;
    };

    /// @brief An achievement definition
    struct AchievementDef
    {
        uint32_t id = 0;
        std::string name;
        std::string description;
        AchievementCategory category = AchievementCategory::Combat;
        bool isHidden = false;
        std::vector<AchievementCriterion> criteria;
        AchievementReward reward;
        uint32_t nextInChain = 0;
    };

    /// @brief Runtime criterion progress
    struct CriterionProgress
    {
        int current = 0;
        bool completed = false;
    };

    /// @brief Runtime achievement progress
    struct AchievementProgress
    {
        uint32_t achievementId = 0;
        std::vector<CriterionProgress> criteriaProgress;
        bool completed = false;
    };

    /// @brief Per-player achievement state
    struct AchievementState
    {
        std::vector<AchievementProgress> progress;
        std::unordered_set<uint32_t> completedIds;
        std::unordered_map<std::string, int> stats;
        int totalPoints = 0;
        std::vector<std::string> earnedTitles;
        std::string activeTitle;
    };

    /**
     * @brief Achievement registry and tracking system
     */
    class MMOAchievementSystem
    {
      public:
        MMOAchievementSystem() = default;
        ~MMOAchievementSystem() = default;

        bool Initialize(Spark::IEngineContext* context);
        void Shutdown();
        void RenderDebugUI();

        void RegisterAchievement(const AchievementDef& def)
        {
            m_achievements[def.id] = def;
            for (const auto& criterion : def.criteria)
                m_statToAch[criterion.trackingKey].push_back(def.id);
        }
        const AchievementDef* GetAchievement(uint32_t id) const;

        /// Increment a stat and check related achievements
        void IncrementStat(AchievementState& state, const std::string& statKey, int increment = 1);
        void SetStat(AchievementState& state, const std::string& statKey, int value);
        void ForceComplete(AchievementState& state, uint32_t achId);
        void InitializePlayerState(AchievementState& state) const;
        /// Rehydrate progress entries, points, and titles for a persisted AchievementState
        /// whose completedIds/stats were loaded without runtime progress vectors.
        void SyncPlayerState(AchievementState& state) const
        {
            state.progress.clear();
            state.earnedTitles.clear();
            state.progress.reserve(m_achievements.size());
            int64_t points = 0;
            for (const auto& [id, def] : m_achievements)
            {
                // Populate the display without granting a reward merely for loading.
                EvaluateAchievementProgress(state, def);
                if (!state.completedIds.contains(id))
                    continue;
                points += def.reward.points;
                if (!def.reward.title.empty())
                    state.earnedTitles.push_back(def.reward.title);
            }
            state.totalPoints = static_cast<int>(
                std::clamp<int64_t>(points, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
            auto& titles = state.earnedTitles;
            std::sort(titles.begin(), titles.end());
            titles.erase(std::unique(titles.begin(), titles.end()), titles.end());
            if (!std::binary_search(titles.begin(), titles.end(), state.activeTitle))
                state.activeTitle = titles.empty() ? std::string{} : titles.front();
        }

        /// Ensure an AchievementProgress entry exists for `def` (creating or resizing its
        /// criteriaProgress vector if missing) and evaluate its criteria against `state.stats`.
        /// Returns true if the achievement newly satisfied all criteria and is not yet completed.
        static inline bool EvaluateAchievementProgress(AchievementState& state, const AchievementDef& def)
        {
            auto target = std::find_if(state.progress.begin(), state.progress.end(),
                                       [&](const auto& progress) { return progress.achievementId == def.id; });
            if (target == state.progress.end())
            {
                state.progress.emplace_back();
                target = state.progress.end() - 1;
                target->achievementId = def.id;
            }
            target->completed = state.completedIds.contains(def.id);
            target->criteriaProgress.resize(def.criteria.size());
            bool allDone = !target->completed && !def.criteria.empty();
            for (size_t i = 0; i < def.criteria.size(); ++i)
            {
                auto& cp = target->criteriaProgress[i];
                const auto stat = state.stats.find(def.criteria[i].trackingKey);
                cp.current = stat == state.stats.end() ? 0 : stat->second;
                cp.completed = target->completed || cp.current >= def.criteria[i].requiredCount;
                allDone = allDone && cp.completed;
            }
            return allDone;
        }

        float GetCompletionPercent(const AchievementState& state) const;
        size_t GetAchievementCount() const { return m_achievements.size(); }
        std::string GetStatusString(const AchievementState& state) const;

      private:
        void RegisterDefaultAchievements();
        void CheckAchievement(AchievementState& state, uint32_t achId);
        void CompleteAchievement(AchievementState& state, uint32_t achId);

        Spark::IEngineContext* m_context{nullptr};
        std::unordered_map<uint32_t, AchievementDef> m_achievements;
        std::unordered_map<std::string, std::vector<uint32_t>> m_statToAch;
    };

} // namespace MMO
