/**
 * @file BehaviorTree.h
 * @brief Compatibility include for the public behavior tree and runtime AI factories.
 */
#pragma once

#include <Spark/BehaviorTree.h>

#include <vector>

// =============================================================================
// Pre-built FPS AI Behaviors
// =============================================================================

/**
 * @namespace Spark::AI::FPSBehaviors
 * @brief Factory functions that construct ready-to-use FPS combat behavior trees.
 *
 * These factories cover the most common NPC archetypes in a first-person shooter.
 * Use them as starting points and customize by modifying the returned tree's
 * nodes or by building custom trees from scratch using the node classes above.
 *
 * All returned trees are pre-wired with standard Blackboard keys:
 * - `"enemyVisible"` (bool)  – set by the PerceptionSystem.
 * - `"targetPos"`   (XMFLOAT3) – last known position of the target.
 * - `"distToTarget"` (float)  – distance to the current target.
 */
namespace Spark::AI::FPSBehaviors
{

    /**
     * @brief Create a patrol behavior tree that walks between waypoints.
     *
     * The agent moves through `patrolPoints` in sequence, waiting briefly at each point
     * before continuing. If the patrol list is empty the agent idles in place.
     *
     * @param patrolPoints  Ordered list of world-space waypoints to patrol between.
     * @return              Unique pointer to the constructed BehaviorTree.
     */
    std::unique_ptr<BehaviorTree> CreatePatrolBehavior(const std::vector<XMFLOAT3>& patrolPoints);

    /**
     * @brief Create a full combat behavior tree with seek, cover, fire, and retreat logic.
     *
     * The returned tree handles: target acquisition, advancing to attack range, seeking
     * cover when low health, firing, and retreating when overwhelmed. Behavior is tuned
     * by the supplied `config`.
     *
     * @param config  Per-agent configuration controlling ranges, speed, and accuracy.
     * @return        Unique pointer to the constructed BehaviorTree.
     */
    std::unique_ptr<BehaviorTree> CreateCombatBehavior(const AIAgentConfig& config);

    /**
     * @brief Create a guard/sentry behavior tree that alerts on intrusion.
     *
     * The agent stands at `guardPosition` and periodically scans within `guardRadius`.
     * On detecting the player it transitions to an alert/combat state.
     *
     * @param guardPosition  World-space position the guard returns to after patrol.
     * @param guardRadius    Radius (metres) within which the guard watches for threats.
     * @return               Unique pointer to the constructed BehaviorTree.
     */
    std::unique_ptr<BehaviorTree> CreateGuardBehavior(const XMFLOAT3& guardPosition, float guardRadius);

    /**
     * @brief Create a flee behavior tree for injured or non-combatant agents.
     *
     * The agent runs directly away from the last known threat position until it has
     * moved at least `fleeDistance` metres away, then idles.
     *
     * @param fleeDistance  Minimum distance (metres) to run before stopping. Default: 30 m.
     * @return              Unique pointer to the constructed BehaviorTree.
     */
    std::unique_ptr<BehaviorTree> CreateFleeBehavior(float fleeDistance = 30.0f);

} // namespace Spark::AI::FPSBehaviors
