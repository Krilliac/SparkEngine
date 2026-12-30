/**
 * @file AnimationStateMachine.cpp
 * @brief AnimationStateMachine implementation — state transitions, crossfade blending, state management
 *
 * Extracted from AnimationSystem.cpp to keep each file focused on a single responsibility.
 */
#include "../../Core/Platform.h"
#include "AnimationSystem.h"
#include "../../Utils/Validate.h"
#include <algorithm>
#include <cmath>
#include <sstream>

using namespace DirectX;
namespace Spark::Animation
{

    // ============================================================================
    // AnimationStateMachine
    // ============================================================================

    void AnimationStateMachine::AddState(const AnimationState& state)
    {
        AnimationState sanitized = state;
        if (!std::isfinite(sanitized.speed))
        {
            sanitized.speed = 0.0f;
        }
        m_states[sanitized.name] = sanitized;
        SPARK_LOG_DEBUG(LogCategory::Animation, "State machine: added state '%s' (clip='%s', speed=%.2f)",
                        sanitized.name.c_str(), sanitized.clipName.c_str(), sanitized.speed);
        if (m_defaultState.empty())
        {
            m_defaultState = sanitized.name;
        }
        if (m_currentState.empty())
        {
            m_currentState = sanitized.name;
        }
    }

    void AnimationStateMachine::AddTransition(const AnimationTransition& transition)
    {
        m_transitions.push_back(transition);
    }

    void AnimationStateMachine::SetDefaultState(const std::string& stateName)
    {
        if (!m_states.contains(stateName))
        {
            return;
        }
        m_defaultState = stateName;
        if (m_currentState.empty())
        {
            m_currentState = stateName;
        }
    }

    void AnimationStateMachine::Update(float deltaTime)
    {
        if (!std::isfinite(m_currentTime))
        {
            m_currentTime = 0.0f;
        }
        if (!std::isfinite(m_targetTime))
        {
            m_targetTime = 0.0f;
        }
        if (!std::isfinite(m_transitionElapsed) || m_transitionElapsed < 0.0f)
        {
            m_transitionElapsed = 0.0f;
        }
        m_blendFactor = std::isfinite(m_blendFactor) ? std::clamp(m_blendFactor, 0.0f, 1.0f) : 0.0f;

        if (m_currentState.empty())
        {
            if (!m_defaultState.empty())
            {
                m_currentState = m_defaultState;
            }
            else
            {
                return;
            }
        }

        SPARK_WARN_IF(LogCategory::Animation, !std::isfinite(deltaTime) || deltaTime < 0.0f,
                      "AnimationStateMachine::Update called with non-finite or negative deltaTime");
        if (!std::isfinite(deltaTime) || deltaTime < 0.0f)
        {
            return;
        }

        // Advance current state playback time
        auto currentIt = m_states.find(m_currentState);
        if (currentIt != m_states.end())
        {
            const float currentSpeed = std::isfinite(currentIt->second.speed) ? currentIt->second.speed : 0.0f;
            const float nextTime = m_currentTime + deltaTime * currentSpeed;
            if (std::isfinite(nextTime))
            {
                m_currentTime = nextTime;
            }
        }

        if (m_isTransitioning)
        {
            // Advance the target state's playback time during the crossfade
            auto targetIt = m_states.find(m_targetState);
            if (targetIt != m_states.end())
            {
                const float targetSpeed = std::isfinite(targetIt->second.speed) ? targetIt->second.speed : 0.0f;
                const float nextTargetTime = m_targetTime + deltaTime * targetSpeed;
                if (std::isfinite(nextTargetTime))
                {
                    m_targetTime = nextTargetTime;
                }
            }

            m_transitionElapsed += deltaTime;
            if (!std::isfinite(m_transitionDuration) || m_transitionDuration <= 0.0f)
            {
                m_blendFactor = 1.0f;
            }
            else
            {
                const float rawBlend = m_transitionElapsed / m_transitionDuration;
                m_blendFactor = std::isfinite(rawBlend) ? std::clamp(rawBlend, 0.0f, 1.0f) : 1.0f;
            }

            if (m_blendFactor >= 1.0f)
            {
                // Transition complete: target becomes current
                SPARK_LOG_INFO(LogCategory::Animation, "State machine transition complete: now in '%s'",
                               m_targetState.c_str());
                m_currentState = m_targetState;
                m_currentTime = m_targetTime;
                m_targetState.clear();
                m_targetTime = 0.0f;
                m_isTransitioning = false;
                m_blendFactor = 0.0f;
                m_transitionElapsed = 0.0f;
                m_transitionDuration = 0.0f;
            }
            return;
        }

        // Hard per-tick cap: fire at most one edge, including instant transitions.
        // Do not recursively follow instant chains: cyclic graphs must yield to the next tick.
        // Evaluate transitions from the current state
        // Compute normalized time for exit-time checks
        float normalizedTime = 0.0f;
        if (currentIt != m_states.end())
        {
            auto clipPtr = AnimationManager::GetInstance().GetClip(currentIt->second.clipName);
            if (clipPtr && std::isfinite(clipPtr->duration) && clipPtr->duration > 0.0f)
            {
                const float rawNorm = m_currentTime / clipPtr->duration;
                normalizedTime = std::isfinite(rawNorm) ? rawNorm : 0.0f;
            }
        }

        for (const auto& t : m_transitions)
        {
            const bool fromMatch = (t.fromState == m_currentState) || (t.fromState == "*");
            if (!fromMatch)
            {
                continue;
            }
            if (t.toState == m_currentState || !m_states.contains(t.toState))
            {
                continue;
            }

            // Check exit time requirement
            if (t.hasExitTime)
            {
                const float safeExitTime = std::isfinite(t.exitTime) ? std::clamp(t.exitTime, 0.0f, 1.0f) : 1.0f;
                if (normalizedTime < safeExitTime)
                {
                    continue;
                }
            }

            // Check condition
            if (t.condition && !t.condition())
            {
                continue;
            }

            // Fire the transition. Zero, negative, or non-finite blendDuration completes immediately
            // (blendFactor = 1.0f -> target state active) without dividing elapsed / 0.0f.
            SPARK_LOG_INFO(LogCategory::Animation, "State machine transition: '%s' -> '%s' (duration=%.2fs)",
                           m_currentState.c_str(), t.toState.c_str(), t.duration);
            if (!std::isfinite(t.duration) || t.duration <= 0.0f)
            {
                m_currentState = t.toState;
                m_currentTime = 0.0f;
                m_targetState.clear();
                m_targetTime = 0.0f;
                m_isTransitioning = false;
                m_blendFactor = 1.0f;
                m_transitionElapsed = 0.0f;
                m_transitionDuration = 0.0f;
            }
            else
            {
                m_targetState = t.toState;
                m_transitionDuration = t.duration;
                m_transitionElapsed = 0.0f;
                m_targetTime = 0.0f;
                m_isTransitioning = true;
                m_blendFactor = 0.0f;
            }
            break;
        }
    }

    std::string AnimationStateMachine::GetCurrentClipName() const
    {
        auto it = m_states.find(m_currentState);
        if (it != m_states.end())
        {
            return it->second.clipName;
        }
        return {};
    }

    std::string AnimationStateMachine::GetTargetClipName() const
    {
        if (!m_isTransitioning)
        {
            return {};
        }
        auto it = m_states.find(m_targetState);
        if (it != m_states.end())
        {
            return it->second.clipName;
        }
        return {};
    }

    void AnimationStateMachine::ForceState(const std::string& stateName)
    {
        if (m_states.contains(stateName))
        {
            SPARK_LOG_INFO(LogCategory::Animation, "State machine: forced state '%s' (was '%s')", stateName.c_str(),
                           m_currentState.c_str());
            m_currentState = stateName;
            m_targetState.clear();
            m_isTransitioning = false;
            m_currentTime = 0.0f;
            m_targetTime = 0.0f;
            m_blendFactor = 0.0f;
            m_transitionElapsed = 0.0f;
            m_transitionDuration = 0.0f;
        }
        else
        {
            SPARK_LOG_WARN(LogCategory::Animation, "State machine: ForceState('%s') failed - state not found",
                           stateName.c_str());
        }
    }

    std::string AnimationStateMachine::Console_GetStateInfo() const
    {
        std::ostringstream ss;
        ss << "Current State: " << m_currentState << "\n";
        ss << "Time: " << m_currentTime << "s\n";
        if (m_isTransitioning)
        {
            ss << "Transitioning to: " << m_targetState << "\n";
            ss << "Blend: " << (m_blendFactor * 100.0f) << "%\n";
        }
        ss << "States (" << m_states.size() << "): ";
        for (const auto& [name, _] : m_states)
            ss << name << " ";
        ss << "\n";
        return ss.str();
    }

} // namespace Spark::Animation
