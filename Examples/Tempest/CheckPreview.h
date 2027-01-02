#pragma once

#include "TempestControls.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace Tempest
{
    namespace PreviewCheck
    {
        using Timer = std::chrono::steady_clock;
        constexpr float Late = 43.033f;

        inline double Milliseconds(Timer::time_point start)
        {
            return std::chrono::duration<double, std::milli>(Timer::now() - start).count();
        }

        // Drive the same key, clock and swap path as a live preview, without a window or audio device.
        inline void CheckEditor()
        {
            Scene scene({}, true, false);
            scene.hasVolume = false;
            Editor editor(scene, {}, true);
            const auto oldPose = scene.dynamics->Sample(Late);
            float synced = -1;
            const auto tick = [&] { return editor.Tick(nullptr, 1. / 60, [&](float time) { synced = time; }); };
            float previous = tick();
            if (!editor.Input(nullptr, WM_KEYDOWN, '3', 0) || !editor.Input(nullptr, WM_KEYUP, '3', 0))
                throw std::runtime_error("Preview rejected the wind edit");
            const auto deadline = Timer::now() + std::chrono::minutes(1);
            int moving = 0;
            while (scene.controls == Controls{})
            {
                if (Timer::now() >= deadline)
                    throw std::runtime_error("Editor never activated the wind edit");
                const float time = tick();
                if (scene.controls == Controls{})
                {
                    if (time <= previous || scene.dynamics->Sample(Late) != oldPose)
                        throw std::runtime_error("Playback paused or replaced the active pose while editing");
                    ++moving;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                else if (time != previous || synced != time)
                    throw std::runtime_error("Editor failed to synchronize the replacement at the live playhead");
                previous = time;
            }
            constexpr Controls expected{1, .95f, 1};
            if (!moving || scene.controls != expected || scene.dynamics->Sample(Late) == oldPose ||
                scene.dynamics->Sample(Late) != Dynamics(expected.sea, expected.wind, expected.buoyancy).Sample(Late) ||
                tick() <= previous)
                throw std::runtime_error("Wind edit did not swap in the expected moving trajectory");
            std::cout << "Editor advanced " << moving << " ticks on the original pose before swapping\n";
        }

        inline PreviewBake::Result CheckWorker()
        {
            PreviewBake bake;
            constexpr Controls active{}, first{.90f, 1, 1}, middle{.95f, 1, 1}, latest{.95f, 1.05f, 1.05f};
            const auto deadline = Timer::now() + std::chrono::minutes(3);
            double maxSubmit = 0, maxPoll = 0;
            const auto submit = [&](Controls desired, bool fullStorm = true)
            {
                const auto start = Timer::now();
                if (start >= deadline)
                    throw std::runtime_error("Preview worker stopped making progress");
                // The cheap surface-only control omits both pressure and the water replay.
                bake.Request(desired, active, true, fullStorm, fullStorm);
                maxSubmit = std::max(maxSubmit, Milliseconds(start));
            };
            const auto poll = [&]
            {
                const auto start = Timer::now();
                auto result = bake.Poll();
                maxPoll = std::max(maxPoll, Milliseconds(start));
                return result;
            };

            // Reverting must invalidate even a completed result the UI has not collected yet.
            do
            {
                submit(first, false);
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            } while (bake.Percent() != 100);
            submit(active, false);
            if (poll() || bake.Percent() != 0)
                throw std::runtime_error("Revert kept a ready preview");

            // Wait past debounce so both a revert and a replacement interrupt a running solve.
            for (const Controls edit : {first, middle})
            {
                do
                {
                    submit(edit);
                    if (poll())
                        throw std::runtime_error("Preview published a canceled or obsolete solve");
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                } while (bake.Percent() < 2);
                if (bake.Percent() >= 100)
                    throw std::runtime_error("Preview check missed the running bake");
                if (edit == first)
                {
                    submit(active);
                    if (poll() || bake.Percent() != 0)
                        throw std::runtime_error("Revert did not cancel a running preview");
                }
            }
            submit(first);
            int repeats = 0;
            for (;;)
            {
                submit(latest);
                if (auto result = poll())
                {
                    if (!repeats || result->controls != latest || !result->dynamics || !result->water || poll())
                        throw std::runtime_error("Preview did not deliver exactly one complete latest edit");
                    std::cout << "Preview canceled ready and running edits, coalesced " << repeats
                              << " repeated requests. Longest submit / poll (ms) " << maxSubmit << " / " << maxPoll
                              << std::endl;
                    return std::move(*result);
                }
                ++repeats;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }

        inline void CheckReplay(const PreviewBake::Result& result)
        {
            const Controls c = result.controls;
            WaterPlayback cold;
            double maxSlice = 0;
            const auto slice = [&](float time)
            {
                const auto start = Timer::now();
                const bool ready =
                    result.water->Prepare(*result.dynamics, c.sea, c.wind, c.buoyancy, true, time, true, 2);
                maxSlice = std::max(maxSlice, Milliseconds(start));
                return ready;
            };
            const auto compare = [&](float time)
            {
                const auto start = Timer::now();
                int calls = 1;
                while (!slice(time))
                    if (++calls > 75)
                        throw std::runtime_error("Preview missed its five-second water checkpoint");
                const double seededMs = Milliseconds(start);
                const auto reference = Timer::now();
                if (!cold.Prepare(*result.dynamics, c.sea, c.wind, c.buoyancy, true, time, true))
                    throw std::runtime_error("Unbudgeted reference replay did not complete");
                const double coldMs = Milliseconds(reference);
                std::vector<float> actual(WaterPlayback::Count, std::numeric_limits<float>::quiet_NaN());
                auto expected = actual;
                result.water->Write(time, actual.data(), true);
                cold.Write(time, expected.data(), true);
                if (actual != expected ||
                    !std::all_of(actual.begin(), actual.end(), [](float v) { return std::isfinite(v); }))
                    throw std::runtime_error("Preview water, spray or velocity differs from clean playback");
                std::cout << "Seek " << time << " s, " << calls << " slices, seeded / reference (ms) " << seededMs
                          << " / " << coldMs << std::endl;
                return calls;
            };
            // From the 40 s key we need the right endpoint as well as the tick under the playhead.
            constexpr int expectedSlices = (int(Late * Fluid::Hz) - 40 * Fluid::Hz) / 2 + 1;
            if (compare(Late) != expectedSlices)
                throw std::runtime_error("Late preview seek ignored the two-step budget");

            // Stop two ticks into a longer seek. The cursor now matches the right endpoint
            // of this earlier interval, but neither cached snapshot belongs to that pair.
            const float skipped = (int(Late * Fluid::Hz) + 2.5f) / Fluid::Hz;
            if (slice(44.f))
                throw std::runtime_error("Partial preview seek reported ready");
            compare(skipped);
            compare(30.25f);
            std::cout << "Preview replay matched through rewind. Longest two-step slice (ms) " << maxSlice << '\n';
        }

        // Seek the original, uncoupled storm before timing edits. The replacement must arrive
        // with a complete snapshot pair even when the playhead never advances during the bake.
        inline void CheckVolumeEditor(const PreviewBake::Result& reference)
        {
            Scene scene({}, true, false);
            scene.water = std::make_unique<WaterPlayback>();
            Editor editor(scene, {}, true);
            const auto press = [&](WPARAM key)
            {
                if (!editor.Input(nullptr, WM_KEYDOWN, key, 0) || !editor.Input(nullptr, WM_KEYUP, key, 0))
                    throw std::runtime_error("Volume editor rejected input");
            };
            for (int i = 0; i < 43; ++i)
                press(VK_OEM_6);
            press(VK_OEM_PERIOD);
            press(VK_OEM_PERIOD);
            const float paused = editor.Tick(nullptr, 1. / 60, [&](float time)
            {
                if (!scene.water->Prepare(*scene.dynamics, 1, 1, 1, true, time))
                    throw std::runtime_error("Initial volume seek did not finish");
            });
            if (paused != (43 * 60 + 2) / 60.f)
                throw std::runtime_error("Editor missed the requested late frame");
            const auto oldPose = scene.dynamics->Sample(paused);
            const Controls c = reference.controls;
            scene.pressureEnabled = true;
            press('1');
            press('4');
            press('6');

            const auto deadline = Timer::now() + std::chrono::minutes(3);
            double maxTick = 0;
            int waiting = 0;
            bool synced = false;
            while (scene.controls == Controls{})
            {
                const auto start = Timer::now();
                if (start >= deadline)
                    throw std::runtime_error("Editor never activated the pressure bake");
                const float frame = editor.Tick(nullptr, 1. / 60, [&](float time)
                {
                    // A normal unbudgeted Prepare here could conceal a premature swap.
                    if (time != paused || scene.controls != c || !scene.water || !scene.dynamics ||
                        !scene.water->Prepare(*scene.dynamics, c.sea, c.wind, c.buoyancy, true, time, true, 0))
                        throw std::runtime_error("Editor exposed unfinished water at the swap");
                    synced = true;
                });
                maxTick = std::max(maxTick, Milliseconds(start));
                if (frame != paused)
                    throw std::runtime_error("Pressure edit moved the paused playhead");
                if (scene.controls == Controls{})
                {
                    if (!scene.dynamics || scene.dynamics->Sample(paused) != oldPose || !scene.water ||
                        !scene.water->Prepare(*scene.dynamics, 1, 1, 1, true, paused, false, 0))
                        throw std::runtime_error("Pressure edit disturbed the old pose or water");
                    ++waiting;
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
            }
            if (!waiting || !synced || scene.controls != c ||
                scene.dynamics->Sample(paused) != reference.dynamics->Sample(paused) ||
                scene.dynamics->Applied(paused) != reference.dynamics->Applied(paused) ||
                !reference.water->Prepare(*reference.dynamics, c.sea, c.wind, c.buoyancy, true, paused, true))
                throw std::runtime_error("Paused pressure swap differs from the independent bake");
            std::vector<float> actual(WaterPlayback::Count, std::numeric_limits<float>::quiet_NaN());
            auto expected = actual;
            scene.water->Write(paused, actual.data(), true);
            reference.water->Write(paused, expected.data(), true);
            if (actual != expected)
                throw std::runtime_error("Editor committed a different water, spray or velocity snapshot");
            std::cout << "Paused pressure and volume swap at " << paused << " s matched after " << waiting
                      << " ticks. Longest editor tick (ms) " << maxTick << std::endl;
        }
    } // namespace PreviewCheck

    inline void CheckPreview()
    {
        PreviewCheck::CheckEditor();
        const auto result = PreviewCheck::CheckWorker();
        PreviewCheck::CheckReplay(result);
        PreviewCheck::CheckVolumeEditor(result);
    }
} // namespace Tempest
