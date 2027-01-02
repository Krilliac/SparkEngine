/**
 * @file LoadingScreen.cpp
 * @brief Implementation of the loading screen and progress tracking system
 */

#include "LoadingScreen.h"
#include "../../Utils/Validate.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <sstream>

namespace Spark
{

    LoadingScreen::LoadingScreen() = default;

    void LoadingScreen::AddLoadingTip(const std::string& tip)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_loadingTips.push_back(tip);
    }

    void LoadingScreen::SetMinimumDisplayTime(float seconds)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_minDisplayTime = (std::isfinite(seconds) && seconds >= 0.0f) ? seconds : 0.0f;
    }

    float LoadingScreen::GetMinimumDisplayTime() const
    {
        std::lock_guard lock(m_mutex);
        return m_minDisplayTime;
    }

    float LoadingScreen::GetElapsedDisplayTime() const
    {
        std::lock_guard lock(m_mutex);
        return m_elapsedDisplayTime;
    }

    void LoadingScreen::AdvanceDisplayTime(float deltaSeconds)
    {
        if (!std::isfinite(deltaSeconds) || deltaSeconds <= 0.0f)
        {
            return;
        }
        std::lock_guard lock(m_mutex);
        m_elapsedDisplayTime += deltaSeconds;
    }

    bool LoadingScreen::IsReadyToDismiss() const
    {
        std::lock_guard lock(m_mutex);
        return m_state == LoadingState::Failed || m_state == LoadingState::Cancelled ||
               (m_state == LoadingState::Completed && m_elapsedDisplayTime >= m_minDisplayTime);
    }

    void LoadingScreen::BeginLoading(const std::string& name)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Core);
        SPARK_LOG_INFO(Spark::LogCategory::Core, "Beginning loading session: '%s'", name.c_str());
        std::lock_guard<std::mutex> lock(m_mutex);
        m_sessionName = name;
        m_tasks.clear();
        m_progress.store(0.0f);
        m_state = LoadingState::Idle;
        m_currentTaskIndex = 0;
        m_elapsedDisplayTime = 0.0f;
        m_cancelled = false;
        m_completionNotified = false;
        ++m_sessionGeneration;
    }

    void LoadingScreen::AddTask(const std::string& name, float weight, std::function<bool()> execute)
    {
        SPARK_VALIDATE_NOT_EMPTY(Spark::LogCategory::Core, name);
        const bool validWeight = std::isfinite(weight) && weight > 0.0f;
        SPARK_WARN_IF(Spark::LogCategory::Core, !validWeight,
                      "Loading task added with non-positive or non-finite weight");
        const float safeWeight = validWeight ? weight : 0.0f;
        std::lock_guard<std::mutex> lock(m_mutex);
        LoadingTask task;
        task.name = name;
        task.weight = safeWeight;
        task.execute = std::move(execute);
        m_tasks.push_back(std::move(task));
    }

    void LoadingScreen::Execute()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Core);

        // Publish the state transition and read the task list under the lock so
        // it stays consistent with the concurrent readers (GetCurrentTaskName /
        // Console_GetStatus) and with a Cancel() on another thread. The task
        // callbacks themselves run OUTSIDE the lock — they may be slow or
        // re-enter the loading screen.
        float totalWeight = 0.0f;
        size_t taskCount = 0;
        uint64_t activeGeneration = 0;
        bool alreadyCancelled = false;
        bool notifyCancel = false;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            activeGeneration = m_sessionGeneration;
            SPARK_WARN_IF(Spark::LogCategory::Core, m_tasks.empty(), "Execute called with no loading tasks");
            if (m_cancelled)
            {
                m_state = LoadingState::Cancelled;
                alreadyCancelled = true;
                if (!m_completionNotified)
                {
                    m_completionNotified = true;
                    notifyCancel = true;
                }
            }
            else
            {
                m_state = LoadingState::Loading;
                taskCount = m_tasks.size();
                for (const auto& task : m_tasks)
                {
                    if (std::isfinite(task.weight) && task.weight > 0.0f)
                    {
                        totalWeight += task.weight;
                    }
                }
            }
        }
        if (alreadyCancelled)
        {
            if (notifyCancel)
            {
                m_completeCallbacks.Broadcast(false);
            }
            return;
        }
        if (!std::isfinite(totalWeight) || totalWeight <= 0.0f)
        {
            totalWeight = 1.0f;
        }

        float completedWeight = 0.0f;

        for (size_t i = 0; i < taskCount; ++i)
        {
            std::function<bool()> exec;
            std::string taskName;
            float taskWeight = 0.0f;
            bool cancelledNow = false;
            bool shouldNotifyCancel = false;
            bool sessionReplaced = false;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (m_sessionGeneration != activeGeneration || i >= m_tasks.size())
                {
                    sessionReplaced = true;
                }
                // Poll cancellation under the lock so a concurrent Cancel() is
                // observed; a plain-bool read could be cached/hoisted otherwise.
                else if (m_cancelled)
                {
                    m_state = LoadingState::Cancelled;
                    cancelledNow = true;
                    if (!m_completionNotified)
                    {
                        m_completionNotified = true;
                        shouldNotifyCancel = true;
                    }
                }
                else
                {
                    m_currentTaskIndex = i;
                    exec = m_tasks[i].execute;
                    taskName = m_tasks[i].name;
                    taskWeight = m_tasks[i].weight;
                }
            }
            if (sessionReplaced)
            {
                return;
            }
            if (cancelledNow)
            {
                if (shouldNotifyCancel)
                {
                    m_completeCallbacks.Broadcast(false);
                }
                return;
            }

            // Execute the task without holding the lock.
            bool success = exec ? exec() : true;

            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (m_sessionGeneration != activeGeneration)
                {
                    return;
                }
                if (i < m_tasks.size())
                {
                    m_tasks[i].success = success;
                    m_tasks[i].completed = true;
                }
            }

            if (!success)
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Core, "LoadingScreen task '%s' failed", taskName.c_str());
                bool shouldNotifyFail = false;
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_state = LoadingState::Failed;
                    if (!m_completionNotified)
                    {
                        m_completionNotified = true;
                        shouldNotifyFail = true;
                    }
                }
                if (shouldNotifyFail)
                {
                    m_completeCallbacks.Broadcast(false);
                }
                return;
            }

            // Check whether the task itself (or another thread during exec) cancelled loading.
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (m_cancelled)
                {
                    m_state = LoadingState::Cancelled;
                    cancelledNow = true;
                    if (!m_completionNotified)
                    {
                        m_completionNotified = true;
                        shouldNotifyCancel = true;
                    }
                }
            }
            if (cancelledNow)
            {
                if (shouldNotifyCancel)
                {
                    m_completeCallbacks.Broadcast(false);
                }
                return;
            }

            SPARK_LOG_DEBUG(Spark::LogCategory::Core, "LoadingScreen task '%s' completed", taskName.c_str());

            completedWeight += taskWeight;
            float progress = completedWeight / totalWeight;
            progress = std::isfinite(progress) ? std::clamp(progress, 0.0f, 1.0f) : 0.0f;
            m_progress.store(progress);

            // Fire progress callbacks
            m_progressCallbacks.Broadcast(progress, taskName);
        }

        bool shouldNotifyComplete = false;
        bool cancelledAtEnd = false;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_sessionGeneration != activeGeneration)
            {
                return;
            }
            if (m_cancelled)
            {
                m_state = LoadingState::Cancelled;
                cancelledAtEnd = true;
            }
            else
            {
                m_state = LoadingState::Completed;
            }
            if (!m_completionNotified)
            {
                m_completionNotified = true;
                shouldNotifyComplete = true;
            }
        }
        if (cancelledAtEnd)
        {
            if (shouldNotifyComplete)
            {
                m_completeCallbacks.Broadcast(false);
            }
            return;
        }
        m_progress.store(1.0f);

        if (shouldNotifyComplete)
        {
            m_completeCallbacks.Broadcast(true);
        }
    }

    void LoadingScreen::Cancel()
    {
        bool shouldNotify = false;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            SPARK_LOG_INFO(Spark::LogCategory::Core, "LoadingScreen::Cancel requested for session '%s'",
                           m_sessionName.c_str());
            if (m_state == LoadingState::Completed || m_state == LoadingState::Failed || m_cancelled)
            {
                return;
            }
            m_cancelled = true;
            if (m_state == LoadingState::Idle)
            {
                m_state = LoadingState::Cancelled;
                if (!m_completionNotified)
                {
                    m_completionNotified = true;
                    shouldNotify = true;
                }
            }
        }
        if (shouldNotify)
        {
            m_completeCallbacks.Broadcast(false);
        }
    }

    std::string LoadingScreen::GetCurrentTaskName() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_currentTaskIndex < m_tasks.size())
        {
            return m_tasks[m_currentTaskIndex].name;
        }
        return "";
    }

    std::string LoadingScreen::GetCurrentTip() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_loadingTips.empty())
        {
            return "";
        }
        thread_local std::mt19937 rng{std::random_device{}()};
        std::uniform_int_distribution<size_t> dist(0, m_loadingTips.size() - 1);
        return m_loadingTips[dist(rng)];
    }

    Spark::Delegate<float, const std::string&>::HandlerID LoadingScreen::OnProgress(
        std::function<void(float, const std::string&)> callback)
    {
        return (m_progressCallbacks += std::move(callback));
    }

    Spark::Delegate<bool>::HandlerID LoadingScreen::OnComplete(std::function<void(bool)> callback)
    {
        return (m_completeCallbacks += std::move(callback));
    }

    std::string LoadingScreen::Console_GetStatus() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::ostringstream oss;
        oss << "=== Loading Screen ===\n";
        oss << "Session: " << m_sessionName << "\n";
        const char* stateNames[] = {"Idle", "Loading", "Completed", "Failed", "Cancelled"};
        auto stateIdx = static_cast<size_t>(m_state);
        oss << "State: " << (stateIdx < std::size(stateNames) ? stateNames[stateIdx] : "Unknown") << "\n";
        const float rawProgress = m_progress.load();
        const float safeProgress = std::isfinite(rawProgress) ? std::clamp(rawProgress, 0.0f, 1.0f) : 0.0f;
        oss << "Progress: " << static_cast<int>(safeProgress * 100.0f) << "%\n";
        oss << "Tasks: " << m_tasks.size() << "\n";
        for (size_t i = 0; i < m_tasks.size(); ++i)
        {
            oss << "  " << (i < m_currentTaskIndex ? "[DONE]" : (i == m_currentTaskIndex ? "[....]" : "[    ]")) << " "
                << m_tasks[i].name << " (weight=" << m_tasks[i].weight << ")\n";
        }
        oss << "Tips loaded: " << m_loadingTips.size() << "\n";
        return oss.str();
    }

} // namespace Spark
