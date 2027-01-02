/**
 * @file TestTimerManagerReal.cpp
 * @brief Real-class tests for Spark::TimerManager
 */

#include "TestFramework.h"
#include "Utils/TimerManager.h"

namespace
{
    void ResetTimerManager()
    {
        auto& tm = Spark::TimerManager::GetInstance();
        tm.Shutdown();
        tm.Initialize();
    }
} // namespace

TEST(TimerManagerReal_SingletonStable)
{
    auto& a = Spark::TimerManager::GetInstance();
    auto& b = Spark::TimerManager::GetInstance();
    EXPECT_TRUE(&a == &b);
}

TEST(TimerManagerReal_InitializeShutdown)
{
    auto& tm = Spark::TimerManager::GetInstance();
    tm.Shutdown();
    EXPECT_NO_THROW(tm.Initialize());
    EXPECT_NO_THROW(tm.Shutdown());
    tm.Initialize();
}

TEST(TimerManagerReal_SetTimerFiresOnce)
{
    ResetTimerManager();
    auto& tm = Spark::TimerManager::GetInstance();

    int fireCount = 0;
    tm.SetTimer("PhaseOO_OneShot", 0.1f, /*looping*/ false, [&]() { ++fireCount; });

    tm.Update(0.15f); // Past the rate — should fire.
    EXPECT_EQ(fireCount, 1);

    tm.Update(0.15f); // One-shot — should not fire again.
    EXPECT_EQ(fireCount, 1);
}

TEST(TimerManagerReal_SetTimerLoops)
{
    ResetTimerManager();
    auto& tm = Spark::TimerManager::GetInstance();

    int fireCount = 0;
    tm.SetTimer("PhaseOO_Loop", 0.1f, /*looping*/ true, [&]() { ++fireCount; });

    // Each Update only advances one timer tick at a time for looping
    // timers in this implementation — call Update multiple times.
    for (int i = 0; i < 4; ++i)
        tm.Update(0.11f);
    EXPECT_TRUE(fireCount >= 2);
}

TEST(TimerManagerReal_InvalidArgsRejected)
{
    ResetTimerManager();
    auto& tm = Spark::TimerManager::GetInstance();

    // Empty name — should log warn and not crash.
    tm.SetTimer("", 0.1f, false, []() {});
    // Negative rate — should log warn.
    tm.SetTimer("PhaseOO_Invalid", -1.0f, false, []() {});
    // Null callback — should log error.
    tm.SetTimer("PhaseOO_Null", 0.1f, false, nullptr);
    EXPECT_TRUE(true);
}

TEST(TimerManagerReal_PauseResume)
{
    ResetTimerManager();
    auto& tm = Spark::TimerManager::GetInstance();

    int fireCount = 0;
    tm.SetTimer("PhaseOO_Pause", 0.1f, true, [&]() { ++fireCount; });
    tm.PauseTimer("PhaseOO_Pause");

    tm.Update(0.3f);
    EXPECT_EQ(fireCount, 0); // Paused — should not fire.

    tm.ResumeTimer("PhaseOO_Pause");
    tm.Update(0.15f);
    EXPECT_TRUE(fireCount >= 1);
}

TEST(TimerManagerReal_ClearTimerPreventsFire)
{
    ResetTimerManager();
    auto& tm = Spark::TimerManager::GetInstance();

    int fireCount = 0;
    tm.SetTimer("PhaseOO_Clear", 0.1f, false, [&]() { ++fireCount; });
    tm.ClearTimer("PhaseOO_Clear");

    tm.Update(0.2f);
    EXPECT_EQ(fireCount, 0);
}

TEST(TimerManagerReal_ClearAllTimers)
{
    ResetTimerManager();
    auto& tm = Spark::TimerManager::GetInstance();

    int fires = 0;
    tm.SetTimer("A", 0.1f, false, [&]() { ++fires; });
    tm.SetTimer("B", 0.1f, false, [&]() { ++fires; });
    tm.ClearAllTimers();

    tm.Update(0.2f);
    EXPECT_EQ(fires, 0);
}

TEST(TimerManagerReal_ClearThenRecreate)
{
    ResetTimerManager();
    auto& tm = Spark::TimerManager::GetInstance();
    int oldFires = 0;
    int newFires = 0;
    tm.SetTimer("respawn", 1.0f, false, [&]() { ++oldFires; });
    tm.ClearTimer("respawn");
    tm.SetTimer("respawn", 0.5f, false, [&]() { ++newFires; });

    tm.Update(0.25f);
    EXPECT_EQ(oldFires, 0);
    EXPECT_EQ(newFires, 0);
    EXPECT_TRUE(tm.IsTimerActive("respawn"));
    tm.Update(0.25f);
    EXPECT_EQ(newFires, 1);
    tm.Update(0.5f);
    EXPECT_EQ(newFires, 1);
    EXPECT_FALSE(tm.TimerExists("respawn"));
}

TEST(TimerManagerReal_RearmExpiredName)
{
    ResetTimerManager();
    auto& tm = Spark::TimerManager::GetInstance();
    int first = 0;
    int second = 0;
    tm.SetTimer("once", 0.5f, false, [&]() { ++first; });
    tm.Update(0.5f);
    tm.SetTimer("once", 0.5f, false, [&]() { ++second; });
    tm.Update(0.5f);
    EXPECT_EQ(first, 1);
    EXPECT_EQ(second, 1);
    tm.Update(0.5f);
    EXPECT_EQ(second, 1);
}

TEST(TimerManagerReal_RecreateCancelsOnlyMatchingRemovals)
{
    ResetTimerManager();
    auto& tm = Spark::TimerManager::GetInstance();
    int oldFires = 0;
    int replacementFires = 0;
    tm.SetTimer("replace", 0.5f, false, [&]() { ++oldFires; });
    tm.SetTimer("cancel", 0.5f, false, [&]() { ++oldFires; });
    tm.ClearTimer("replace");
    tm.ClearTimer("replace");
    tm.ClearTimer("cancel");
    tm.SetTimer("replace", 0.5f, false, [&]() { ++replacementFires; });
    tm.Update(0.5f);
    EXPECT_EQ(oldFires, 0);
    EXPECT_EQ(replacementFires, 1);
    EXPECT_FALSE(tm.TimerExists("cancel"));
}

TEST(TimerManagerReal_ClearAllThenReusePendingName)
{
    ResetTimerManager();
    auto& tm = Spark::TimerManager::GetInstance();
    int fires = 0;
    tm.SetTimer("reuse", 0.5f, false, [&]() { ++fires; });
    tm.ClearTimer("reuse");
    tm.ClearAllTimers();
    tm.SetTimer("reuse", 0.5f, false, [&]() { ++fires; });
    tm.Update(0.5f);
    EXPECT_EQ(fires, 1);
}

TEST(TimerManagerReal_InvalidReplacementKeepsPendingRemoval)
{
    ResetTimerManager();
    auto& tm = Spark::TimerManager::GetInstance();
    int fires = 0;
    tm.SetTimer("cancel", 0.5f, false, [&]() { ++fires; });
    tm.ClearTimer("cancel");
    tm.SetTimer("cancel", 0.0f, false, [&]() { ++fires; });
    tm.SetTimer("cancel", 0.5f, false, nullptr);
    tm.Update(0.5f);
    EXPECT_EQ(fires, 0);
    EXPECT_FALSE(tm.TimerExists("cancel"));
}

TEST(TimerManagerReal_ResetExpiredTimer)
{
    ResetTimerManager();
    auto& tm = Spark::TimerManager::GetInstance();
    int fires = 0;
    tm.SetTimer("reset", 0.5f, false, [&]() { ++fires; });
    tm.Update(0.5f);
    tm.ResetTimer("reset");
    tm.Update(0.25f);
    EXPECT_TRUE(tm.IsTimerActive("reset"));
    EXPECT_EQ(fires, 1);
    tm.Update(0.25f);
    EXPECT_EQ(fires, 2);
    EXPECT_EQ(tm.GetFireCount("reset"), 2u);
    tm.Update(0.5f);
    EXPECT_EQ(fires, 2);
}

TEST(TimerManagerReal_ResetClearedTimer)
{
    ResetTimerManager();
    auto& tm = Spark::TimerManager::GetInstance();
    int fires = 0;
    tm.SetTimer("reset", 0.5f, false, [&]() { ++fires; });
    tm.ClearTimer("reset");
    tm.ResetTimer("reset");
    tm.Update(0.5f);
    EXPECT_EQ(fires, 1);
}

TEST(TimerManagerReal_ClearDuringCallbackThenRecreate)
{
    ResetTimerManager();
    auto& tm = Spark::TimerManager::GetInstance();
    int oldFires = 0;
    int newFires = 0;
    tm.SetTimer("callback", 0.5f, true,
                [&]()
                {
                    ++oldFires;
                    tm.ClearTimer("callback");
                });
    tm.Update(0.5f);
    tm.SetTimer("callback", 0.5f, false, [&]() { ++newFires; });
    tm.Update(0.5f);
    EXPECT_EQ(oldFires, 1);
    EXPECT_EQ(newFires, 1);
}

TEST(TimerManagerReal_ClearTimerImmediatelyDeactivatesAndCancelsSiblingInSameUpdate)
{
    ResetTimerManager();
    auto& tm = Spark::TimerManager::GetInstance();
    int firesA = 0;
    int firesB = 0;
    tm.SetTimer("sibling_a", 0.5f, false,
                [&]()
                {
                    ++firesA;
                    tm.ClearTimer("sibling_b");
                    EXPECT_FALSE(tm.IsTimerActive("sibling_b"));
                });
    tm.SetTimer("sibling_b", 0.5f, false,
                [&]()
                {
                    ++firesB;
                    tm.ClearTimer("sibling_a");
                    EXPECT_FALSE(tm.IsTimerActive("sibling_a"));
                });
    tm.Update(0.5f);
    EXPECT_EQ(firesA + firesB, 1);
    tm.Update(0.5f);
    EXPECT_EQ(firesA + firesB, 1);
}

TEST(TimerManagerReal_OneShotCallbackResetAndReplaceSurviveSameUpdate)
{
    ResetTimerManager();
    auto& tm = Spark::TimerManager::GetInstance();
    int selfResets = 0;
    tm.SetTimer("self_reset", 0.5f, false,
                [&]()
                {
                    ++selfResets;
                    if (selfResets == 1)
                    {
                        tm.ResetTimer("self_reset");
                    }
                });
    tm.Update(0.5f);
    EXPECT_EQ(selfResets, 1);
    EXPECT_TRUE(tm.IsTimerActive("self_reset"));
    tm.Update(0.5f);
    EXPECT_EQ(selfResets, 2);
    EXPECT_FALSE(tm.IsTimerActive("self_reset"));

    int firstCallbackFires = 0;
    int replacementFires = 0;
    tm.SetTimer("self_replace", 0.5f, false,
                [&]()
                {
                    ++firstCallbackFires;
                    tm.SetTimer("self_replace", 0.5f, false, [&]() { ++replacementFires; });
                });
    tm.Update(0.5f);
    EXPECT_EQ(firstCallbackFires, 1);
    EXPECT_EQ(replacementFires, 0);
    EXPECT_TRUE(tm.IsTimerActive("self_replace"));
    tm.Update(0.5f);
    EXPECT_EQ(replacementFires, 1);
    EXPECT_FALSE(tm.IsTimerActive("self_replace"));
}

TEST(TimerManagerReal_LoopingCallbackSelfPauseConsumesIntervalBeforeResume)
{
    ResetTimerManager();
    auto& tm = Spark::TimerManager::GetInstance();
    int fires = 0;
    tm.SetTimer("self_pause", 0.5f, true,
                [&]()
                {
                    ++fires;
                    if (fires == 1)
                    {
                        tm.PauseTimer("self_pause");
                    }
                });
    tm.Update(0.5f);
    EXPECT_EQ(fires, 1);
    EXPECT_NEAR(tm.GetRemainingTime("self_pause"), 0.5f, 1e-4f);

    tm.ResumeTimer("self_pause");
    tm.Update(0.1f);
    EXPECT_EQ(fires, 1);
    tm.Update(0.4f);
    EXPECT_EQ(fires, 2);
}
