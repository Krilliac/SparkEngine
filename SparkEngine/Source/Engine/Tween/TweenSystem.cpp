/**
 * @file TweenSystem.cpp
 * @brief Advanced tween system implementation
 */

#include "TweenSystem.h"
#include "../../Utils/LogMacros.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Spark
{

    // ============================================================================
    // Ease functions
    // ============================================================================

    float ApplyEase(EaseType ease, float t)
    {
        t = std::isfinite(t) ? std::clamp(t, 0.0f, 1.0f) : 0.0f;
        switch (ease)
        {
        case EaseType::Linear:
            return t;
        case EaseType::EaseInQuad:
            return t * t;
        case EaseType::EaseOutQuad:
            return t * (2.0f - t);
        case EaseType::EaseInOutQuad:
            return (t < 0.5f) ? (2.0f * t * t) : (-1.0f + (4.0f - 2.0f * t) * t);
        case EaseType::EaseInCubic:
            return t * t * t;
        case EaseType::EaseOutCubic:
        {
            float f = t - 1.0f;
            return f * f * f + 1.0f;
        }
        case EaseType::EaseInOutCubic:
            return (t < 0.5f) ? (4.0f * t * t * t) : ((t - 1.0f) * (2.0f * t - 2.0f) * (2.0f * t - 2.0f) + 1.0f);
        case EaseType::EaseInElastic:
        {
            if (t <= 0.0f)
            {
                return 0.0f;
            }
            if (t >= 1.0f)
            {
                return 1.0f;
            }
            return -std::pow(2.0f, 10.0f * (t - 1.0f)) * std::sin((t - 1.1f) * 5.0f * 3.14159265f);
        }
        case EaseType::EaseOutElastic:
        {
            if (t <= 0.0f)
            {
                return 0.0f;
            }
            if (t >= 1.0f)
            {
                return 1.0f;
            }
            return std::pow(2.0f, -10.0f * t) * std::sin((t - 0.1f) * 5.0f * 3.14159265f) + 1.0f;
        }
        case EaseType::EaseOutBounce:
        {
            if (t < 1.0f / 2.75f)
            {
                return 7.5625f * t * t;
            }
            else if (t < 2.0f / 2.75f)
            {
                float f = t - 1.5f / 2.75f;
                return 7.5625f * f * f + 0.75f;
            }
            else if (t < 2.5f / 2.75f)
            {
                float f = t - 2.25f / 2.75f;
                return 7.5625f * f * f + 0.9375f;
            }
            else
            {
                float f = t - 2.625f / 2.75f;
                return 7.5625f * f * f + 0.984375f;
            }
        }
        default:
            return t;
        }
    }

    // ============================================================================
    // TweenInstance
    // ============================================================================

    TweenInstance::TweenInstance(float duration, UpdateCallback onUpdate, EaseType ease)
        : m_duration(std::isfinite(duration) && duration > 0.0f ? duration : 0.0f), m_ease(ease),
          m_onUpdate(onUpdate ? std::make_shared<UpdateCallback>(std::move(onUpdate)) : nullptr)
    {
    }

    TweenInstance& TweenInstance::OnComplete(CompleteCallback callback)
    {
        m_onComplete = callback ? std::make_shared<CompleteCallback>(std::move(callback)) : nullptr;
        return *this;
    }

    TweenInstance& TweenInstance::SetLoop(LoopMode mode, int32_t count)
    {
        m_loopMode = mode;
        m_loopCount = count;
        return *this;
    }

    TweenInstance& TweenInstance::SetDelay(float delay)
    {
        m_delay = std::isfinite(delay) ? std::max(delay, 0.0f) : 0.0f;
        return *this;
    }

    TweenInstance& TweenInstance::SetPlayRate(float rate)
    {
        m_playRate = std::isfinite(rate) ? rate : 1.0f;
        return *this;
    }

    void TweenInstance::Pause()
    {
        // Pending must be pausable too: CreateSequence pauses freshly created
        // tweens before their first Update() ever runs.
        if (m_state == TweenState::Running || m_state == TweenState::Pending)
        {
            m_state = TweenState::Paused;
        }
    }

    void TweenInstance::Resume()
    {
        if (m_state != TweenState::Paused)
        {
            return;
        }

        // A tween paused before it started still has delay to serve (the
        // Pending branch in Update() is the only place that consumes it, and
        // leaves it <= 0 afterwards), so send it back to Pending.
        m_state = (m_delay > 0.0f) ? TweenState::Pending : TweenState::Running;
    }

    void TweenInstance::Cancel()
    {
        m_state = TweenState::Completed;
    }

    void TweenInstance::Restart()
    {
        m_elapsed = 0.0f;
        m_currentLoop = 0;
        m_state = TweenState::Pending;
    }

    bool TweenInstance::Update(float dt)
    {
        if (m_state == TweenState::Completed || m_state == TweenState::Paused)
        {
            return m_state == TweenState::Completed;
        }

        if (m_state == TweenState::Pending)
        {
            // Consume the delay in wall-clock units: the overshoot assigned to
            // dt below is scaled by m_playRate exactly once, at m_elapsed +=.
            m_delay -= dt;
            if (m_delay > 0.0f)
            {
                return false;
            }
            m_state = TweenState::Running;
            dt = -m_delay;
        }

        m_elapsed = static_cast<float>(std::clamp(static_cast<double>(m_elapsed) + static_cast<double>(dt) * m_playRate,
                                                  0.0, static_cast<double>(m_duration)));

        float rawT = (m_duration > 0.0f) ? (m_elapsed / m_duration) : 1.0f;
        rawT = std::clamp(rawT, 0.0f, 1.0f);

        float easedT = ApplyEase(m_ease, rawT);

        const auto onUpdate = m_onUpdate;
        if (onUpdate)
        {
            (*onUpdate)(easedT);
        }
        if (m_state == TweenState::Completed || m_state == TweenState::Paused)
        {
            return m_state == TweenState::Completed;
        }

        bool reachedEnd = m_duration <= 0.0f || ((m_playRate >= 0.0f) ? (rawT >= 1.0f) : (rawT <= 0.0f));
        if (reachedEnd)
        {
            if (m_duration <= 0.0f || m_loopMode == LoopMode::None)
            {
                m_state = TweenState::Completed;
                const auto onComplete = m_onComplete;
                if (onComplete)
                {
                    (*onComplete)();
                }
                return m_state == TweenState::Completed;
            }

            // PingPong direction is carried by m_playRate, so an unlimited
            // tween can saturate its counter without changing direction.
            if (m_currentLoop < (std::numeric_limits<int32_t>::max)())
            {
                ++m_currentLoop;
            }
            if (m_loopCount > 0 && m_currentLoop >= m_loopCount)
            {
                m_state = TweenState::Completed;
                const auto onComplete = m_onComplete;
                if (onComplete)
                {
                    (*onComplete)();
                }
                return m_state == TweenState::Completed;
            }

            if (m_loopMode == LoopMode::PingPong)
            {
                m_playRate = -m_playRate;
                m_elapsed = (m_playRate < 0.0f) ? m_duration : 0.0f;
            }
            else
            {
                m_elapsed = 0.0f;
            }
        }

        return false;
    }

    // ============================================================================
    // TweenSystem
    // ============================================================================

    TweenSystem& TweenSystem::GetInstance()
    {
        static TweenSystem instance;
        return instance;
    }

    bool TweenSystem::Initialize()
    {
        CancelAll();
        if (!m_iterating)
        {
            m_nextHandle = 1;
        }
        SPARK_LOG_INFO(Spark::LogCategory::Core, "TweenSystem initialized");
        return true;
    }

    TweenHandle TweenSystem::Create(float duration, TweenInstance::UpdateCallback onUpdate, EaseType ease)
    {
        TweenHandle handle = m_nextHandle++;
        m_tweens[handle] = TweenInstance(duration, std::move(onUpdate), ease);
        SPARK_LOG_DEBUG(Spark::LogCategory::Core, "Tween created: handle=%u duration=%.2fs", handle, duration);
        return handle;
    }

    TweenInstance* TweenSystem::Get(TweenHandle handle)
    {
        auto it = m_tweens.find(handle);
        return (it != m_tweens.end()) ? &it->second : nullptr;
    }

    void TweenSystem::Cancel(TweenHandle handle)
    {
        auto it = m_tweens.find(handle);
        if (it != m_tweens.end())
        {
            SPARK_LOG_DEBUG(Spark::LogCategory::Core, "Tween cancelled: handle=%u", handle);
            it->second.Cancel();
        }
    }

    void TweenSystem::CancelAll()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Core, "Cancelling all tweens (count=%u)",
                       static_cast<uint32_t>(m_tweens.size()));
        for (auto& [h, tween] : m_tweens)
        {
            tween.Cancel();
        }

        // If a completion callback triggered CancelAll from inside Update(),
        // defer the erase: clearing here would destroy the TweenInstance whose
        // m_onComplete is still on the stack. Update() erases every completed
        // tween after its walk, so the marked-Cancelled tweens are removed then.
        if (!m_iterating)
        {
            m_tweens.clear();
        }
    }

    void TweenSystem::Pause(TweenHandle handle)
    {
        auto it = m_tweens.find(handle);
        if (it != m_tweens.end())
        {
            it->second.Pause();
        }
    }

    void TweenSystem::Resume(TweenHandle handle)
    {
        auto it = m_tweens.find(handle);
        if (it != m_tweens.end())
        {
            it->second.Resume();
        }
    }

    void TweenSystem::Update(float deltaTime)
    {
        if (m_iterating || !std::isfinite(deltaTime) || deltaTime < 0.0f)
        {
            return;
        }
        // Snapshot the handles before iterating. A tween's completion callback
        // may reentrantly Create() (which can rehash m_tweens), Cancel(), or
        // CancelAll() (which clears it). Holding a live map iterator across such
        // a call is undefined behavior, so we look each handle up fresh, defer
        // erasure until after the walk, and skip handles a callback removed.
        // Node references in an unordered_map stay valid across a rehash, so
        // calling Update() on a found element remains safe even if a callback
        // inserts. m_iterating tells CancelAll() to defer its clear() so it
        // never destroys the instance whose callback is currently running.
        std::vector<TweenHandle> handles;
        handles.reserve(m_tweens.size());
        for (const auto& [handle, tween] : m_tweens)
        {
            handles.push_back(handle);
        }

        m_iterating = true;
        for (TweenHandle handle : handles)
        {
            auto it = m_tweens.find(handle);
            if (it == m_tweens.end())
            {
                continue; // removed by a reentrant Cancel/CancelAll
            }

            TweenInstance* const tween = &it->second;
            bool done = false;
            try
            {
                done = tween->Update(deltaTime);
            }
            catch (...)
            {
                tween->Cancel();
                done = true;
            }
            if (done)
            {
                SPARK_LOG_DEBUG(Spark::LogCategory::Core, "Tween completed: handle=%u", handle);
            }
        }
        m_iterating = false;

        // A later callback can restart a finished tween, or cancel one whose
        // update already ran. Use the final state of each instance.
        std::erase_if(m_tweens, [](const auto& entry) { return entry.second.GetState() == TweenState::Completed; });
    }

    TweenHandle TweenSystem::TweenFloat(float& target, float from, float to, float duration, EaseType ease)
    {
        float* ptr = &target;
        return Create(duration, [ptr, from, to](float t) { *ptr = std::lerp(from, to, t); }, ease);
    }

    TweenHandle TweenSystem::TweenDelay(float delay, TweenInstance::CompleteCallback onComplete)
    {
        auto handle = Create(0.01f, nullptr, EaseType::Linear);
        if (auto* tween = Get(handle))
        {
            tween->SetDelay(delay);
            tween->OnComplete(std::move(onComplete));
        }
        return handle;
    }

    TweenHandle TweenSystem::CreateSequence(std::vector<TweenHandle> tweenHandles)
    {
        if (tweenHandles.empty())
        {
            return INVALID_TWEEN;
        }

        for (size_t i = 1; i < tweenHandles.size(); ++i)
        {
            if (auto* t = Get(tweenHandles[i]))
            {
                t->Pause();
            }
        }

        for (size_t i = 0; i < tweenHandles.size() - 1; ++i)
        {
            TweenHandle nextHandle = tweenHandles[i + 1];
            if (auto* t = Get(tweenHandles[i]))
            {
                t->OnComplete([this, nextHandle]() { Resume(nextHandle); });
            }
        }

        return tweenHandles[0];
    }

    TweenHandle TweenSystem::CreateParallel(std::vector<TweenHandle> tweenHandles)
    {
        return tweenHandles.empty() ? INVALID_TWEEN : tweenHandles[0];
    }

    uint32_t TweenSystem::GetActiveTweenCount() const
    {
        return static_cast<uint32_t>(m_tweens.size());
    }

    std::string TweenSystem::Console_GetStatus() const
    {
        std::string status = "TweenSystem:\n";
        status += "  Active tweens: " + std::to_string(m_tweens.size()) + "\n";
        return status;
    }

    void TweenSystem::Shutdown()
    {
        CancelAll();
        if (!m_iterating)
        {
            m_nextHandle = 1;
        }
    }

} // namespace Spark
