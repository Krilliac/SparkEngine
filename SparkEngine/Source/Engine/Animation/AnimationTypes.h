/**
 * @file AnimationTypes.h
 * @brief Core animation data types: keyframes, clips, blending, IK, and instances (bones and skeletons: Skeleton.h)
 * @author Spark Engine Team
 * @date 2025
 *
 * @details
 * Extracted from AnimationSystem.h to separate type definitions from system classes.
 * Contains all enums, structs, and lightweight data types used by the animation pipeline.
 *
 * @see AnimationSystem.h for AnimationStateMachine, AnimationManager, and AnimationEvaluator.
 */

#pragma once
#include "../../Core/Platform.h"

#ifdef SPARK_PLATFORM_WINDOWS
#include "Core/Platform.h"
#endif // SPARK_PLATFORM_WINDOWS
#include <string>
#include <vector>
#include <unordered_map>
#include <functional>
#include <cstdint>

#include "Skeleton.h"
#include "AnimationClip.h"
#include "AnimationBlender.h"
#include "IKSolver.h"

namespace Spark::Animation
{

    // Bone/Skeleton (Skeleton.h), VectorKey/QuatKey/BoneAnimation/AnimationClip (AnimationClip.h,
    // loaded by AnimationManager::LoadAnimations() and AnimationManager::LoadSkeleton()),
    // BlendMode/AnimationLayer/BlendResult (AnimationBlender.h), and IKType/IKChain (IKSolver.h)
    // live in their dedicated headers above so callers can include any subset without redefinition.

    // =============================================================================
    // Animation State Machine Types
    // =============================================================================

    /**
 * @brief Defines a transition from one animation state to another.
 *
 * Transitions can be conditional (triggered by a lambda), time-based, or both.
 * Cross-fading blends smoothly between source and destination over `duration` seconds.
 */
    struct AnimationTransition
    {
        /** @brief Source state name. Use "*" to match any currently active state. */
        std::string fromState;

        /** @brief Destination state name. */
        std::string toState;

        /**
     * @brief Duration of the crossfade blend in seconds.
     *
     * 0.1-0.2 s for action animations; 0.3-0.5 s for smooth locomotion transitions.
     */
        float duration = 0.2f; ///< Crossfade duration in seconds

        /**
     * @brief Predicate function that returns true when this transition should fire.
     *
     * Tested each frame while in `fromState`. First satisfied transition wins.
     *
     * @code
     *   transition.condition = [&]() { return isMoving; };
     * @endcode
     */
        std::function<bool()> condition; ///< Condition function (returns true to trigger)

        /**
     * @brief When true, waits until the clip reaches `exitTime` before triggering.
     *
     * Useful for one-shot animations that must finish before the machine transitions.
     */
        bool hasExitTime = false; ///< Wait for animation to finish before transitioning

        /**
     * @brief Normalized exit time threshold in [0, 1]. Only used when `hasExitTime == true`.
     *
     * 0.0 = any time; 1.0 = must reach the very end of the clip.
     */
        float exitTime = 1.0f; ///< Normalized exit time (0-1)
    };

    /**
 * @brief Defines an animation state in the state machine.
 *
 * Each state represents a single clip playing at a given speed. States are
 * identified by name; transitions reference states by name.
 */
    struct AnimationState
    {
        /** @brief Unique name within the state machine (e.g. "Idle", "Run", "Shoot"). */
        std::string name;

        /** @brief Name of the AnimationClip to play in this state. Must exist in AnimationManager. */
        std::string clipName;

        /** @brief Playback speed multiplier. 1.5 for sprint, 0.75 for slow walk, etc. */
        float speed = 1.0f;

        /** @brief Whether the clip loops while in this state. Default: true. */
        bool loop = true;
    };

} // namespace Spark::Animation
