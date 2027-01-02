#pragma once

// Included by TempestControls.h after Tempest::Controls is defined.
#include "WaterPlayback.h"
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>
#include <utility>

namespace Tempest
{
    // The render thread requests and consumes whole replacements. A single
    // lazy CPU worker owns the in-flight simulation and never touches Scene.
    class PreviewBake
    {
      public:
        struct Result
        {
            Controls controls;
            std::unique_ptr<Dynamics> dynamics;
            std::unique_ptr<WaterPlayback> water;
        };

        void Request(Controls desired, Controls active, bool feedback, bool pressure, bool hasVolume = true)
        {
            std::optional<Job> next;
            if (desired != active)
                next = Job{desired, feedback, pressure, hasVolume};

            std::lock_guard lock(m_mutex);
            if (next == m_requested)
                return;
            m_requested = next;
            ++m_revision;
            m_percent = 0;
            m_failure = nullptr;
            if (!m_worker.joinable())
            {
                try
                {
                    m_worker = std::jthread([this](std::stop_token stop) { Run(stop); });
                }
                catch (...)
                {
                    m_failure = std::current_exception();
                }
            }
            m_changed.notify_one();
        }

        // Request first, including on revert. Keep the target after delivery so
        // preparing its first visible frame across several ticks cannot requeue it.
        std::optional<Result> Poll()
        {
            std::unique_lock lock(m_mutex, std::try_to_lock);
            if (!lock)
                return {};
            if (m_failure)
            {
                m_requested.reset();
                std::rethrow_exception(std::exchange(m_failure, nullptr));
            }
            if (m_percent != 100 || m_retired)
                return {};
            return std::exchange(m_ready, std::nullopt);
        }

        // One retirement per delivered result. Poll leaves the next result
        // queued until the worker has taken this slot, even on rapid edits.
        void Retire(Result&& old)
        {
            Result retired = std::move(old);
            std::lock_guard lock(m_mutex);
            if (!m_worker.joinable() || m_retired)
                return; // Out-of-sequence calls still release outside the lock.
            m_retired.emplace(std::move(retired));
            m_changed.notify_one();
        }

        [[nodiscard]] int Percent() const
        {
            std::lock_guard lock(m_mutex);
            return m_percent;
        }

      private:
        struct Job
        {
            Controls controls;
            bool feedback, pressure, hasVolume;
            bool operator==(const Job&) const = default;
        };
        struct Cancelled {};

        std::optional<Job> Next(std::stop_token stop, std::uint64_t& seen)
        {
            // Destroy any superseded checkpoint buffers on the worker, after
            // unlocking. Request has already hidden them from Poll.
            std::optional<Result> stale;
            std::unique_lock lock(m_mutex);
            const auto changed = [&] { return seen != m_revision; };
            if (!m_changed.wait(lock, stop, [&] { return changed() || m_retired.has_value(); }))
                return {};
            if (m_retired)
            {
                stale = std::exchange(m_retired, std::nullopt);
                return {}; // Do not consume a concurrent request or restart the last one.
            }
            seen = m_revision;
            stale = std::exchange(m_ready, std::nullopt);
            if (!m_requested || m_changed.wait_for(lock, stop, std::chrono::milliseconds(90), changed) ||
                stop.stop_requested())
                return {};
            m_percent = 1;
            return m_requested;
        }

        Result Bake(const Job& job, std::uint64_t revision, std::stop_token stop)
        {
            const auto& c = job.controls;
            Result result{c, {}, std::make_unique<WaterPlayback>()};
            WaterCheckpoint checkpoint;
            if (job.hasVolume || (job.feedback && job.pressure))
            {
                checkpoint = [&](const Volume& water, const Spray& spray, int frame)
                {
                    {
                        std::lock_guard lock(m_mutex);
                        if (stop.stop_requested() || revision != m_revision)
                            throw Cancelled{};
                        m_percent = std::clamp(100 * frame / (50 * Fluid::Hz), 1, 99);
                    }
                    if (job.hasVolume)
                        result.water->Seed(water, spray, frame, c.sea, c.wind, c.buoyancy, job.feedback);
                };
            }
            result.dynamics = PressureDynamics(c.sea, c.wind, c.buoyancy, job.feedback, job.pressure, job.pressure,
                                               checkpoint);
            return result;
        }

        void Run(std::stop_token stop)
        {
            std::uint64_t seen = 0;
            while (!stop.stop_requested())
            {
                const auto job = Next(stop, seen);
                if (!job)
                    continue;
                try
                {
                    auto result = Bake(*job, seen, stop);
                    std::lock_guard lock(m_mutex);
                    if (seen == m_revision && !stop.stop_requested())
                    {
                        m_ready = std::move(result);
                        m_percent = 100;
                    }
                }
                catch (const Cancelled&)
                {
                    // Next will take the newest settings or wait after a revert.
                }
                catch (...)
                {
                    std::lock_guard lock(m_mutex);
                    if (seen == m_revision && !stop.stop_requested())
                    {
                        m_failure = std::current_exception();
                        m_percent = 0;
                    }
                }
            }
        }

        mutable std::mutex m_mutex;
        std::condition_variable_any m_changed;
        std::uint64_t m_revision = 0;
        std::optional<Job> m_requested;
        std::optional<Result> m_ready;
        std::optional<Result> m_retired;
        std::exception_ptr m_failure;
        int m_percent = 0;
        // Destroy first. Its stop token interrupts both waits and the solver callback.
        std::jthread m_worker;
    };
} // namespace Tempest
