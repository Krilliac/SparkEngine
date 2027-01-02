/**
 * @file TestWave8EditorWorkflow.cpp
 * @brief Wave 8 production-source regression suite for SparkEditor workflow reliability:
 *        - CommandHistory / UndoRedoManager / EditorDocument exact saved-snapshot dirty state,
 *          branching after undo, max-depth eviction, transaction grouping, and save-boundary coalescing
 *        - Stale EntityID selection pruning, multi-selection deduplication, and scene-lifecycle handle resets
 *        - Fail-closed atomic EditorDocument save/load and EditorRecovery containment/error handling
 *        - Idempotent CollaborativeEditSession, LiveEditBridge, and EditorPanel teardown & lock cleanup
 */

#include "TestFramework.h"
#include "TestWarnings.h"

#include "CommandHistory.h"
#include "Communication/CollaborativeEditSession.h"
#include "Communication/LiveEditBridge.h"
#include "Core/EditorDocument.h"
#include "Core/EditorRecovery.h"
#include "Engine/ECS/Components.h"
#include "Engine/Networking/NetworkBindPolicy.h"
#include "Gizmos/SceneEditTools.h"
#include "Panels/SelectionManager.h"
#include "SceneManager/ReflectedSceneSerializer.h"
#include "UndoRedo/UndoRedoManager.h"
#include "Utils/ScopeGuard.h"
#ifdef _WIN32
#include "Core/Platform.h"
#endif

#ifdef SPARK_TEST_HAS_IMGUI
#include "Core/EditorPanel.h"
#include "Panels/SceneStatisticsPanel.h"
#endif

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    class ScopedHistoryReset
    {
      public:
        ScopedHistoryReset()
        {
            auto& history = Spark::Editor::CommandHistory::GetInstance();
            history.SetMaxHistory(100);
            history.Clear();
            history.MarkSaved();
        }

        ~ScopedHistoryReset()
        {
            auto& history = Spark::Editor::CommandHistory::GetInstance();
            if (history.IsTransactionActive())
            {
                history.CancelTransaction();
            }
            if (history.IsTransientSessionActive())
            {
                history.RollbackTransientSession();
            }
            history.SetMaxHistory(100);
            history.Clear();
            history.MarkSaved();
        }

        ScopedHistoryReset(const ScopedHistoryReset&) = delete;
        ScopedHistoryReset& operator=(const ScopedHistoryReset&) = delete;
    };

    class ScopedSelectionReset
    {
      public:
        ScopedSelectionReset() { SparkEditor::SelectionManager::GetInstance().Initialize(); }
        ~ScopedSelectionReset() { SparkEditor::SelectionManager::GetInstance().Shutdown(); }

        ScopedSelectionReset(const ScopedSelectionReset&) = delete;
        ScopedSelectionReset& operator=(const ScopedSelectionReset&) = delete;
    };

    class ScopedScratchDir
    {
      public:
        explicit ScopedScratchDir(const char* label)
        {
            static std::atomic<uint64_t> counter{0};
            const auto stamp = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
            const uint64_t id = ++counter;
            std::error_code ec;
            m_root = fs::temp_directory_path(ec) /
                     ("spark_w8_editor_" + std::string(label) + "_" + std::to_string(stamp) + "_" + std::to_string(id));
            fs::remove_all(m_root, ec);
            fs::create_directories(m_root, ec);
        }

        ~ScopedScratchDir()
        {
            std::error_code ec;
            fs::remove_all(m_root, ec);
        }

        ScopedScratchDir(const ScopedScratchDir&) = delete;
        ScopedScratchDir& operator=(const ScopedScratchDir&) = delete;

        const fs::path& Path() const { return m_root; }

      private:
        fs::path m_root;
    };

    std::string ReadBytes(const fs::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }

    size_t CountTempFilesUnder(const fs::path& root)
    {
        size_t count = 0;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
        {
            const std::string name = it->path().filename().string();
            if (name.find(".tmp.") != std::string::npos)
            {
                ++count;
            }
        }
        return count;
    }

    ::EntityID SeedAuthoringDocument(SparkEditor::EditorDocument& document)
    {
        auto world = std::make_unique<::World>();
        const ::EntityID anchor = world->CreateEntity("Anchor");
        world->AddComponent<::Transform>(anchor).position = {1.0f, 2.0f, 3.0f};
        document.ReplaceWorld(std::move(world));
        document.MarkSaved();
        return anchor;
    }

    std::unique_ptr<SparkEditor::EditorCommand> MakeSetIntCommand(int& target, int nextValue, const char* label)
    {
        const int previousValue = target;
        return std::make_unique<SparkEditor::LambdaEditorCommand>([&target, nextValue]() { target = nextValue; },
                                                                  [&target, previousValue]()
                                                                  { target = previousValue; }, label);
    }
} // namespace

// ============================================================================
// 1. Dirty-state tracking, Undo -> Redo clean restoration, and branching
// ============================================================================

TEST(Wave8EditorWorkflow_DirtyTrackingMarkSavedUndoRedoRoundTrips)
{
    ScopedHistoryReset historyGuard;
    auto& history = Spark::Editor::CommandHistory::GetInstance();

    SparkEditor::EditorDocument document;
    SeedAuthoringDocument(document);
    EXPECT_FALSE(document.IsDirty());
    EXPECT_FALSE(history.IsDirty());
    const std::string initialSnapshot = document.Capture();

    ASSERT_TRUE(document.CreateEntity("Cube"));
    const std::string savedSnapshot = document.Capture();
    EXPECT_TRUE(document.IsDirty());
    EXPECT_TRUE(history.IsDirty());

    document.MarkSaved();
    EXPECT_FALSE(document.IsDirty());
    EXPECT_FALSE(history.IsDirty());
    EXPECT_FALSE(history.IsModified());

    // Undoing away from the saved snapshot must mark the document dirty.
    ASSERT_TRUE(history.Undo());
    EXPECT_EQ(document.Capture(), initialSnapshot);
    EXPECT_TRUE(document.IsDirty());
    EXPECT_TRUE(history.IsDirty());

    // Redoing back to the exact saved snapshot must restore clean (!IsDirty()).
    ASSERT_TRUE(history.Redo());
    EXPECT_EQ(document.Capture(), savedSnapshot);
    EXPECT_FALSE(document.IsDirty());
    EXPECT_FALSE(history.IsDirty());
}

TEST(Wave8EditorWorkflow_DirtyTrackingBranchAfterUndoPermanentlyInvalidatesSavedMarker)
{
    ScopedHistoryReset historyGuard;
    auto& history = Spark::Editor::CommandHistory::GetInstance();

    SparkEditor::EditorDocument document;
    SeedAuthoringDocument(document);

    // Execute(A) -> MarkSaved() at stack depth 1.
    ASSERT_TRUE(document.CreateEntity("Cube"));
    ASSERT_EQ(history.UndoCount(), size_t{1});
    document.MarkSaved();
    EXPECT_FALSE(document.IsDirty());

    // Undo() back to depth 0 (saved snapshot now lives on the redo stack).
    ASSERT_TRUE(history.Undo());
    ASSERT_EQ(history.UndoCount(), size_t{0});
    ASSERT_EQ(history.RedoCount(), size_t{1});
    EXPECT_TRUE(document.IsDirty());

    // Execute(B) branches over the redo stack; depth is 1 again (equal to the old saved index),
    // yet the saved snapshot was truncated so IsDirty() MUST stay true everywhere on this branch.
    ASSERT_TRUE(document.CreateEntity("Sphere"));
    EXPECT_EQ(history.UndoCount(), size_t{1});
    EXPECT_EQ(history.RedoCount(), size_t{0});
    EXPECT_TRUE(document.IsDirty());
    EXPECT_TRUE(history.IsDirty());

    ASSERT_TRUE(history.Undo());
    EXPECT_TRUE(document.IsDirty());

    ASSERT_TRUE(history.Redo());
    EXPECT_EQ(history.UndoCount(), size_t{1});
    EXPECT_TRUE(document.IsDirty());

    // Only a new explicit MarkSaved() clears the dirty bit on the new branch.
    document.MarkSaved();
    EXPECT_FALSE(document.IsDirty());
}

// ============================================================================
// 2. Transaction coalescing, MarkSaved() merge barrier, and no-op rejection
// ============================================================================

TEST(Wave8EditorWorkflow_PropertyCoalescingPreservesInitialOldValueAcrossDrag)
{
    ScopedHistoryReset historyGuard;
    auto& history = Spark::Editor::CommandHistory::GetInstance();

    float sliderValue = 1.0f;
    constexpr int kSliderMergeId = 101;
    using FloatEdit = Spark::Editor::PropertyCommand<float>;

    history.Execute(std::make_unique<FloatEdit>(&sliderValue, 2.5f, "Adjust Intensity", kSliderMergeId));
    history.Execute(std::make_unique<FloatEdit>(&sliderValue, 4.0f, "Adjust Intensity", kSliderMergeId));
    history.Execute(std::make_unique<FloatEdit>(&sliderValue, 7.5f, "Adjust Intensity", kSliderMergeId));

    EXPECT_EQ(history.UndoCount(), size_t{1});
    EXPECT_NEAR(sliderValue, 7.5f, 1e-5f);
    EXPECT_TRUE(history.IsDirty());

    ASSERT_TRUE(history.Undo());
    EXPECT_NEAR(sliderValue, 1.0f, 1e-5f);
    EXPECT_FALSE(history.IsDirty());

    ASSERT_TRUE(history.Redo());
    EXPECT_NEAR(sliderValue, 7.5f, 1e-5f);
    EXPECT_TRUE(history.IsDirty());
}

TEST(Wave8EditorWorkflow_PropertyCoalescingRefusesMergeAcrossMarkSavedBoundary)
{
    ScopedHistoryReset historyGuard;
    auto& history = Spark::Editor::CommandHistory::GetInstance();

    int exposure = 10;
    constexpr int kExposureMergeId = 202;
    using IntEdit = Spark::Editor::PropertyCommand<int>;

    // Pre-save coalesced drag: 10 -> 20 -> 30 (1 undo step).
    history.Execute(std::make_unique<IntEdit>(&exposure, 20, "Drag Exposure", kExposureMergeId));
    history.Execute(std::make_unique<IntEdit>(&exposure, 30, "Drag Exposure", kExposureMergeId));
    ASSERT_EQ(history.UndoCount(), size_t{1});
    EXPECT_EQ(exposure, 30);

    history.MarkSaved();
    EXPECT_FALSE(history.IsDirty());

    // Post-save coalesced drag on the SAME target & typeId: 30 -> 40 -> 50.
    // Must NOT merge into the pre-save step across MarkSaved(), but 40 -> 50 DO merge together.
    history.Execute(std::make_unique<IntEdit>(&exposure, 40, "Drag Exposure", kExposureMergeId));
    history.Execute(std::make_unique<IntEdit>(&exposure, 50, "Drag Exposure", kExposureMergeId));
    EXPECT_EQ(history.UndoCount(), size_t{2});
    EXPECT_EQ(exposure, 50);
    EXPECT_TRUE(history.IsDirty());

    // First Undo lands cleanly on the saved value (30) with !IsDirty().
    ASSERT_TRUE(history.Undo());
    EXPECT_EQ(exposure, 30);
    EXPECT_FALSE(history.IsDirty());

    // Second Undo steps past the saved boundary to 10 (now dirty relative to save).
    ASSERT_TRUE(history.Undo());
    EXPECT_EQ(exposure, 10);
    EXPECT_TRUE(history.IsDirty());
}

TEST(Wave8EditorWorkflow_TransformDragCoalescingPreservesStartAndRefusesSaveBoundary)
{
    ScopedHistoryReset historyGuard;
    auto& history = Spark::Editor::CommandHistory::GetInstance();

    SparkEditor::EditorDocument document;
    const ::EntityID anchor = SeedAuthoringDocument(document);
    ::World& world = *document.GetWorld();

    constexpr uint64_t kGizmoDragSession = 9001;
    ASSERT_TRUE(SparkEditor::SceneEditTools::CommitEntityPosition(world, anchor, {1.0f, 2.0f, 3.0f}, {3.0f, 2.0f, 3.0f},
                                                                  kGizmoDragSession));
    ASSERT_TRUE(SparkEditor::SceneEditTools::CommitEntityPosition(world, anchor, {3.0f, 2.0f, 3.0f}, {6.0f, 2.0f, 3.0f},
                                                                  kGizmoDragSession));
    EXPECT_EQ(history.UndoCount(), size_t{1});
    EXPECT_NEAR(world.GetComponent<::Transform>(anchor)->position.x, 6.0f, 1e-5f);

    document.MarkSaved();
    EXPECT_FALSE(document.IsDirty());

    // Continuing with the same session ID after MarkSaved() must open a second undo entry.
    ASSERT_TRUE(SparkEditor::SceneEditTools::CommitEntityPosition(world, anchor, {6.0f, 2.0f, 3.0f}, {9.0f, 2.0f, 3.0f},
                                                                  kGizmoDragSession));
    ASSERT_TRUE(SparkEditor::SceneEditTools::CommitEntityPosition(world, anchor, {9.0f, 2.0f, 3.0f},
                                                                  {12.0f, 2.0f, 3.0f}, kGizmoDragSession));
    EXPECT_EQ(history.UndoCount(), size_t{2});
    EXPECT_TRUE(document.IsDirty());
    EXPECT_NEAR(world.GetComponent<::Transform>(anchor)->position.x, 12.0f, 1e-5f);

    ASSERT_TRUE(history.Undo());
    EXPECT_NEAR(world.GetComponent<::Transform>(anchor)->position.x, 6.0f, 1e-5f);
    EXPECT_FALSE(document.IsDirty());

    ASSERT_TRUE(history.Undo());
    EXPECT_NEAR(world.GetComponent<::Transform>(anchor)->position.x, 1.0f, 1e-5f);
    EXPECT_TRUE(document.IsDirty());
}

TEST(Wave8EditorWorkflow_EmptyAndNoOpTransactionsAreRejectedCleanly)
{
    ScopedHistoryReset historyGuard;
    auto& history = Spark::Editor::CommandHistory::GetInstance();

    int value = 7;
    using IntEdit = Spark::Editor::PropertyCommand<int>;

    // Seed one real command and undo it so Redo is non-empty, then mark saved.
    history.Execute(std::make_unique<IntEdit>(&value, 15, "Real Edit", 1));
    ASSERT_TRUE(history.Undo());
    ASSERT_EQ(history.RedoCount(), size_t{1});
    history.MarkSaved();
    EXPECT_FALSE(history.IsDirty());
    const uint64_t savedSeq = history.GetEditSequence();

    // Null command, unchanged PropertyCommand, empty CompoundCommand, and empty transaction
    // must all be rejected without dirtying saved state or wiping the redo stack.
    history.Execute(nullptr);
    history.Execute(std::make_unique<IntEdit>(&value, 7, "Unchanged", 1));
    history.Execute(std::make_unique<Spark::Editor::CompoundCommand>("Empty Compound"));

    ASSERT_TRUE(history.BeginTransaction("Empty Transaction"));
    history.Execute(std::make_unique<IntEdit>(&value, 7, "NoOp Inside Tx", 1));
    EXPECT_FALSE(history.CommitTransaction());

    EXPECT_EQ(history.UndoCount(), size_t{0});
    EXPECT_EQ(history.RedoCount(), size_t{1});
    EXPECT_EQ(history.GetEditSequence(), savedSeq);
    EXPECT_FALSE(history.IsDirty());

    // A non-empty transaction groups multiple mutations into one atomic undo step.
    int second = 100;
    ASSERT_TRUE(history.BeginTransaction("Batch Property Update"));
    history.Execute(std::make_unique<IntEdit>(&value, 42, "Set First"));
    history.Execute(std::make_unique<IntEdit>(&second, 200, "Set Second"));
    ASSERT_TRUE(history.CommitTransaction());
    EXPECT_EQ(history.UndoCount(), size_t{1});
    EXPECT_EQ(history.RedoCount(), size_t{0});
    EXPECT_TRUE(history.IsDirty());
    EXPECT_EQ(value, 42);
    EXPECT_EQ(second, 200);

    // Cancelled transactions roll back live mutations without adding an undo step or dirtying save state.
    history.MarkSaved();
    ASSERT_TRUE(history.BeginTransaction("Aborted Edit"));
    history.Execute(std::make_unique<IntEdit>(&value, 99, "Temp First"));
    history.Execute(std::make_unique<IntEdit>(&second, 999, "Temp Second"));
    EXPECT_EQ(value, 99);
    ASSERT_TRUE(history.CancelTransaction());
    EXPECT_EQ(value, 42);
    EXPECT_EQ(second, 200);
    EXPECT_EQ(history.UndoCount(), size_t{1});
    EXPECT_FALSE(history.IsDirty());
}

// ============================================================================
// 3. Bounded undo-history capacity eviction vs saved-snapshot reachability
// ============================================================================

TEST(Wave8EditorWorkflow_MaxHistoryEvictionInvalidatesEvictedSavedState)
{
    SparkEditor::UndoRedoManager manager;
    manager.SetMaxStackDepth(2);
    int counter = 0;

    manager.MarkSaved();
    EXPECT_FALSE(manager.IsDirty());

    manager.ExecuteCommand(MakeSetIntCommand(counter, 1, "Step 1"));
    manager.ExecuteCommand(MakeSetIntCommand(counter, 2, "Step 2"));
    EXPECT_EQ(manager.GetUndoStack().size(), size_t{2});
    EXPECT_TRUE(manager.IsDirty());

    // Step 3 evicts Step 1, making the initial saved state (counter == 0) unreachable.
    manager.ExecuteCommand(MakeSetIntCommand(counter, 3, "Step 3"));
    EXPECT_EQ(manager.GetUndoStack().size(), size_t{2});
    EXPECT_TRUE(manager.IsDirty());

    ASSERT_TRUE(manager.Undo());
    EXPECT_EQ(counter, 2);
    EXPECT_TRUE(manager.IsDirty());

    ASSERT_TRUE(manager.Undo());
    EXPECT_EQ(counter, 1);
    EXPECT_FALSE(manager.CanUndo());
    // Stack depth is now 0 (the old m_savedUndoIndex!), yet counter == 1 != 0: IsDirty() MUST remain true.
    EXPECT_TRUE(manager.IsDirty());
}

TEST(Wave8EditorWorkflow_MaxHistoryEvictionShiftsReachableSavedIndexUntilEvicted)
{
    SparkEditor::UndoRedoManager manager;
    manager.SetMaxStackDepth(2);
    int counter = 0;

    // Save after Step 1 (counter == 10, saved index == 1).
    manager.ExecuteCommand(MakeSetIntCommand(counter, 10, "Step 1"));
    manager.MarkSaved();
    EXPECT_FALSE(manager.IsDirty());

    manager.ExecuteCommand(MakeSetIntCommand(counter, 20, "Step 2"));
    // Step 3 evicts Step 1, shifting the saved marker (state after Step 1) to index 0.
    // Undoing Step 3 and Step 2 still reaches counter == 10!
    manager.ExecuteCommand(MakeSetIntCommand(counter, 30, "Step 3"));
    EXPECT_EQ(manager.GetUndoStack().size(), size_t{2});
    EXPECT_TRUE(manager.IsDirty());

    ASSERT_TRUE(manager.Undo());
    EXPECT_TRUE(manager.IsDirty());
    ASSERT_TRUE(manager.Undo());
    EXPECT_EQ(counter, 10);
    EXPECT_FALSE(manager.IsDirty());

    // Redo back to 30, then execute Step 4: now Step 2 is evicted, so counter == 10 falls off the front!
    ASSERT_TRUE(manager.Redo());
    ASSERT_TRUE(manager.Redo());
    manager.ExecuteCommand(MakeSetIntCommand(counter, 40, "Step 4"));
    EXPECT_TRUE(manager.IsDirty());

    ASSERT_TRUE(manager.Undo());
    ASSERT_TRUE(manager.Undo());
    EXPECT_EQ(counter, 20);
    EXPECT_FALSE(manager.CanUndo());
    EXPECT_TRUE(manager.IsDirty());
}

TEST(Wave8EditorWorkflow_ClearHistoryPreservesDirtyStateWhenUnsavedAndResetsWhenClean)
{
    SparkEditor::UndoRedoManager manager;
    int value = 0;

    manager.ExecuteCommand(MakeSetIntCommand(value, 5, "Edit 1"));
    manager.MarkSaved();
    EXPECT_FALSE(manager.IsDirty());

    // Clear while clean: index 0 is clean, and the next edit marks dirty (never hits stale index 1).
    manager.Clear();
    EXPECT_FALSE(manager.IsDirty());
    manager.ExecuteCommand(MakeSetIntCommand(value, 9, "Edit After Clean Clear"));
    EXPECT_TRUE(manager.IsDirty());

    // Clear while dirty: unsaved document edits were not reverted, so IsDirty() stays true.
    manager.Clear();
    EXPECT_TRUE(manager.IsDirty());
}

// ============================================================================
// 4. Stale EntityID selection pruning, deduplication, and scene lifecycle resets
// ============================================================================

TEST(Wave8EditorWorkflow_DocumentSelectionPrunesDestroyedEntitiesAndFallsBackToSurvivingPrimary)
{
    ScopedHistoryReset historyGuard;
    SparkEditor::EditorDocument document;
    auto world = std::make_unique<::World>();
    const ::EntityID e1 = world->CreateEntity("Alpha");
    const ::EntityID e2 = world->CreateEntity("Bravo");
    const ::EntityID e3 = world->CreateEntity("Charlie");
    document.ReplaceWorld(std::move(world));

    document.SetSelectedEntities({e1, e2, e3});
    document.SetHoveredEntity(e2);
    document.SetFocusedEntity(e3);
    document.SetActiveEntity(e2);

    EXPECT_TRUE(document.GetSelectedEntity() == e3);
    EXPECT_EQ(document.GetSelectionCount(), size_t{3});
    EXPECT_TRUE(document.GetHoveredEntity() == e2);
    EXPECT_TRUE(document.GetFocusedEntity() == e3);
    EXPECT_TRUE(document.GetActiveEntity() == e2);

    // Destroy Bravo and Charlie externally in the active World.
    document.GetWorld()->DestroyEntity(e2);
    document.GetWorld()->DestroyEntity(e3);

    // Queries immediately refuse to return dead handles, even before PruneStaleEntities() runs.
    EXPECT_TRUE(document.GetSelectedEntity() == e1);
    EXPECT_TRUE(document.GetSelectedEntities() == std::vector<::EntityID>{e1});
    EXPECT_FALSE(document.IsEntitySelected(e2));
    EXPECT_FALSE(document.IsEntitySelected(e3));
    EXPECT_TRUE(document.IsEntitySelected(e1));
    EXPECT_TRUE(document.GetHoveredEntity() == entt::null);
    EXPECT_TRUE(document.GetFocusedEntity() == entt::null);
    EXPECT_TRUE(document.GetActiveEntity() == entt::null);

    const size_t pruned = document.PruneStaleEntities();
    EXPECT_GE(pruned, size_t{4});
    EXPECT_TRUE(document.GetSelectedEntity() == e1);
    EXPECT_EQ(document.GetSelectionCount(), size_t{1});
}

TEST(Wave8EditorWorkflow_MultiSelectionDeduplicatesAndRejectsNullOrDeadHandles)
{
    ScopedHistoryReset historyGuard;
    ScopedSelectionReset selectionGuard;

    SparkEditor::EditorDocument document;
    auto world = std::make_unique<::World>();
    const ::EntityID first = world->CreateEntity("First");
    const ::EntityID second = world->CreateEntity("Second");
    const ::EntityID dead = world->CreateEntity("SoonDead");
    const ::EntityID third = world->CreateEntity("Third");
    world->DestroyEntity(dead);
    document.ReplaceWorld(std::move(world));

    document.SetSelectedEntities({first, entt::null, second, first, dead, third, second});
    const std::vector<::EntityID> expectedDocOrder = {first, second, third};
    EXPECT_TRUE(document.GetSelectedEntities() == expectedDocOrder);
    EXPECT_TRUE(document.GetSelectedEntity() == third);
    EXPECT_FALSE(document.AddToSelection(first));
    EXPECT_FALSE(document.AddToSelection(dead));
    EXPECT_FALSE(document.AddToSelection(entt::null));
    EXPECT_TRUE(document.GetSelectedEntities() == expectedDocOrder);
    EXPECT_TRUE(document.GetSelectedEntity() == third);

    // Also verify SelectionManager::SelectMultiple and EndMarquee deduplicate while preserving primary order.
    auto& selMgr = SparkEditor::SelectionManager::GetInstance();
    selMgr.SelectMultiple({10, 0, 20, 10, 30, 20});
    const std::vector<SparkEditor::EntityId> expectedMgrOrder = {10, 20, 30};
    EXPECT_TRUE(selMgr.GetSelection() == expectedMgrOrder);
    EXPECT_EQ(selMgr.GetSelectionCount(), size_t{3});
    EXPECT_EQ(selMgr.GetPrimarySelection(), SparkEditor::EntityId{30});

    selMgr.BeginMarquee(0.0f, 0.0f);
    selMgr.UpdateMarquee(100.0f, 100.0f);
    selMgr.EndMarquee({{0, {10.0f, 10.0f}}, {44, {20.0f, 20.0f}}, {55, {30.0f, 30.0f}}, {44, {25.0f, 25.0f}}}, false);
    const std::vector<SparkEditor::EntityId> expectedMarquee = {44, 55};
    EXPECT_TRUE(selMgr.GetSelection() == expectedMarquee);
    EXPECT_EQ(selMgr.GetSelectionCount(), size_t{2});
    EXPECT_EQ(selMgr.GetPrimarySelection(), SparkEditor::EntityId{55});
}

TEST(Wave8EditorWorkflow_SelectionManagerPruneInvalidEntitiesCleansGroupsLocksAndTransientHandles)
{
    ScopedSelectionReset selectionGuard;
    auto& selMgr = SparkEditor::SelectionManager::GetInstance();

    int callbackCount = 0;
    std::vector<SparkEditor::EntityId> latestRemoved;
    const uint32_t token = selMgr.OnSelectionChanged(
        [&](const SparkEditor::SelectionChangedEvent& event)
        {
            ++callbackCount;
            latestRemoved = event.removed;
        });

    selMgr.SelectMultiple({101, 102, 103});
    selMgr.SaveSelectionGroup("Props");
    selMgr.LockEntity(104);
    selMgr.SetHoveredEntity(102);
    selMgr.SetFocusedEntity(103);
    selMgr.SetActiveEntity(101);
    callbackCount = 0;

    // Entities 102, 103, and 104 were destroyed externally; only 101 remains valid.
    const size_t pruned = selMgr.PruneInvalidEntities([](SparkEditor::EntityId id) { return id == 101; });
    EXPECT_GE(pruned, size_t{4});
    EXPECT_EQ(callbackCount, 1);
    EXPECT_TRUE((latestRemoved == std::vector<SparkEditor::EntityId>{102, 103}));
    EXPECT_TRUE((selMgr.GetSelection() == std::vector<SparkEditor::EntityId>{101}));
    EXPECT_FALSE(selMgr.IsLocked(104));
    EXPECT_EQ(selMgr.GetHoveredEntity(), SparkEditor::INVALID_ENTITY);
    EXPECT_EQ(selMgr.GetFocusedEntity(), SparkEditor::INVALID_ENTITY);
    EXPECT_EQ(selMgr.GetActiveEntity(), SparkEditor::EntityId{101});

    selMgr.ClearSelection();
    selMgr.RestoreSelectionGroup("Props");
    EXPECT_TRUE((selMgr.GetSelection() == std::vector<SparkEditor::EntityId>{101}));

    selMgr.RemoveCallback(token);
}

TEST(Wave8EditorWorkflow_DocumentReloadNewSceneAndCloseResetAllSelectionAndTransientHandles)
{
    ScopedHistoryReset historyGuard;
    ScopedSelectionReset selectionGuard;
    ScopedScratchDir scratch("lifecycle");

    SparkEditor::EditorDocument document;
    auto world = std::make_unique<::World>();
    const ::EntityID hero = world->CreateEntity("Hero");
    world->AddComponent<::Transform>(hero).position = {4.0f, 5.0f, 6.0f};
    const ::EntityID prop = world->CreateEntity("Prop");
    world->AddComponent<::Transform>(prop);
    document.ReplaceWorld(std::move(world));

    const fs::path sceneFile = scratch.Path() / "Scenes" / "Arena.sparkscene";
    std::string error;
    ASSERT_TRUE(document.SaveToFile(sceneFile, &error));
    EXPECT_FALSE(document.IsDirty());

    // Populate every selection and transient handle before reloading from disk.
    document.SetSelectedEntities({hero, prop});
    document.SetHoveredEntity(hero);
    document.SetActiveEntity(prop);
    document.SetFocusedEntity(hero);

    ASSERT_TRUE(document.LoadFromFile(sceneFile, &error));
    EXPECT_FALSE(document.IsDirty());
    // Reload creates a fresh World whose EnTT slot 0 has version 0; old handles must NOT alias it!
    EXPECT_TRUE(document.GetSelectedEntity() == entt::null);
    EXPECT_TRUE(document.GetSelectedEntities().empty());
    EXPECT_TRUE(document.GetHoveredEntity() == entt::null);
    EXPECT_TRUE(document.GetActiveEntity() == entt::null);
    EXPECT_TRUE(document.GetFocusedEntity() == entt::null);

    // Select an entity in the loaded scene, then call NewScene() and CloseDocument().
    ASSERT_TRUE(document.CreateEntity("Cube"));
    const ::EntityID created = document.GetSelectedEntity();
    ASSERT_TRUE(created != entt::null);
    document.SetHoveredEntity(created);
    document.SetActiveEntity(created);
    document.SetFocusedEntity(created);
    EXPECT_TRUE(document.IsDirty());

    document.NewScene();
    EXPECT_FALSE(document.IsDirty());
    EXPECT_TRUE(document.GetWorld() != nullptr);
    EXPECT_EQ(document.GetWorld()->GetEntityCount(), size_t{0});
    EXPECT_TRUE(document.GetSelectedEntity() == entt::null);
    EXPECT_TRUE(document.GetHoveredEntity() == entt::null);
    EXPECT_TRUE(document.GetActiveEntity() == entt::null);
    EXPECT_TRUE(document.GetFocusedEntity() == entt::null);

    document.CloseDocument();
    EXPECT_TRUE(document.GetWorld() == nullptr);
    EXPECT_FALSE(document.IsDirty());

    // SelectionManager::ResetForSceneChange clears selection/locks/groups/transient handles while keeping listeners.
    auto& selMgr = SparkEditor::SelectionManager::GetInstance();
    int notifications = 0;
    const uint32_t cb = selMgr.OnSelectionChanged([&](const auto&) { ++notifications; });
    selMgr.Select(77);
    selMgr.LockEntity(88);
    selMgr.SaveSelectionGroup("Temp");
    selMgr.SetHoveredEntity(77);
    selMgr.BeginMarquee(0.0f, 0.0f);
    notifications = 0;

    selMgr.ResetForSceneChange();
    EXPECT_EQ(notifications, 1);
    EXPECT_FALSE(selMgr.HasSelection());
    EXPECT_FALSE(selMgr.IsLocked(88));
    EXPECT_TRUE(selMgr.GetGroupNames().empty());
    EXPECT_EQ(selMgr.GetHoveredEntity(), SparkEditor::INVALID_ENTITY);
    EXPECT_FALSE(selMgr.IsMarqueeActive());
    selMgr.RemoveCallback(cb);
}

// ============================================================================
// 5. Fail-closed atomic document save/load & EditorRecovery error handling
// ============================================================================

TEST(Wave8EditorWorkflow_AtomicSaveToDirectoryFailsClosedWithoutTempLitterOrClearingDirty)
{
    ScopedHistoryReset historyGuard;
    ScopedScratchDir scratch("save_dir");

    SparkEditor::EditorDocument document;
    SeedAuthoringDocument(document);
    ASSERT_TRUE(document.CreateEntity("Cube"));
    ASSERT_TRUE(document.IsDirty());

    const fs::path targetAsDirectory = scratch.Path() / "NotAFile.sparkscene";
    std::error_code ec;
    fs::create_directories(targetAsDirectory, ec);
    ASSERT_TRUE(fs::is_directory(targetAsDirectory));

    std::string error;
    EXPECT_FALSE(document.SaveToFile(targetAsDirectory, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(document.IsDirty());
    EXPECT_TRUE(fs::is_directory(targetAsDirectory));
    EXPECT_EQ(CountTempFilesUnder(scratch.Path()), size_t{0});

    // Empty path and embedded-NUL path also fail closed without clearing IsDirty().
    EXPECT_FALSE(document.SaveToFile(fs::path{}, &error));
    EXPECT_TRUE(document.IsDirty());
    const std::string nulPath = (scratch.Path() / "bad").string() + std::string("\0scene.sparkscene", 17);
    EXPECT_FALSE(document.SaveToFile(fs::path(nulPath), &error));
    EXPECT_TRUE(document.IsDirty());
    EXPECT_EQ(CountTempFilesUnder(scratch.Path()), size_t{0});
}

TEST(Wave8EditorWorkflow_FailedSavePreservesExistingSceneByteForByteAndKeepsDirty)
{
    ScopedHistoryReset historyGuard;
    ScopedScratchDir scratch("atomic_preserve");

    const fs::path projectRoot = scratch.Path() / "Project";
    const fs::path scenePath = projectRoot / "Scenes" / "Main.sparkscene";

    SparkEditor::EditorDocument document;
    const ::EntityID anchor = SeedAuthoringDocument(document);
    std::string error;
    ASSERT_TRUE(document.SaveToFile(scenePath, &error, projectRoot));
    EXPECT_FALSE(document.IsDirty());

    const std::string baselineDiskBytes = ReadBytes(scenePath);
    ASSERT_FALSE(baselineDiskBytes.empty());

    // Record a real edit so IsDirty() == true, then poison a reflected float with NaN so
    // TrySerializeWorld fails closed when attempting to overwrite the existing valid scene file.
    ASSERT_TRUE(document.CreateEntity("Point Light"));
    ASSERT_TRUE(document.IsDirty());
    document.GetWorld()->GetComponent<::Transform>(anchor)->position.x = std::numeric_limits<float>::quiet_NaN();

    EXPECT_FALSE(document.SaveToFile(scenePath, &error, projectRoot));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(document.IsDirty());
    EXPECT_EQ(ReadBytes(scenePath), baselineDiskBytes);
    EXPECT_EQ(CountTempFilesUnder(scratch.Path()), size_t{0});

    // Restore finite float, then test two more fail-closed targets:
    //  1) parent path is an existing regular file (scenePath / "Child.sparkscene")
    //  2) path traversal escaping projectRoot ("../Outside.sparkscene")
    document.GetWorld()->GetComponent<::Transform>(anchor)->position.x = 12.0f;
    EXPECT_FALSE(document.SaveToFile(scenePath / "Child.sparkscene", &error, projectRoot));
    EXPECT_TRUE(document.IsDirty());
    EXPECT_EQ(ReadBytes(scenePath), baselineDiskBytes);

    EXPECT_FALSE(document.SaveToFile(fs::path("../Outside.sparkscene"), &error, projectRoot));
    EXPECT_TRUE(document.IsDirty());
    EXPECT_FALSE(fs::exists(scratch.Path() / "Outside.sparkscene"));
    EXPECT_EQ(ReadBytes(scenePath), baselineDiskBytes);
    EXPECT_EQ(CountTempFilesUnder(scratch.Path()), size_t{0});
}

TEST(Wave8EditorWorkflow_FailedLoadPreservesLiveWorldSelectionAndDirtyState)
{
    ScopedHistoryReset historyGuard;
    ScopedScratchDir scratch("failed_load");

    const fs::path projectRoot = scratch.Path() / "Project";
    std::error_code ec;
    fs::create_directories(projectRoot / "Scenes", ec);

    const fs::path corruptScene = projectRoot / "Scenes" / "Corrupt.sparkscene";
    {
        std::ofstream bad(corruptScene, std::ios::binary | std::ios::trunc);
        bad << "{ broken json";
    }
    const fs::path outsideScene = scratch.Path() / "Outside.sparkscene";
    {
        ::World tempWorld;
        tempWorld.CreateEntity("OutsideEntity");
        ASSERT_TRUE(Spark::SaveWorld(tempWorld, outsideScene.string()));
    }

    SparkEditor::EditorDocument document;
    SeedAuthoringDocument(document);
    ASSERT_TRUE(document.CreateEntity("Camera"));
    const ::EntityID selectedBefore = document.GetSelectedEntity();
    const ::World* worldPtrBefore = document.GetWorld();
    const std::string snapshotBefore = document.Capture();
    ASSERT_TRUE(document.IsDirty());

    std::string error;
    EXPECT_FALSE(document.LoadFromFile(fs::path{}, &error, projectRoot));
    EXPECT_FALSE(document.LoadFromFile(projectRoot / "Scenes", &error, projectRoot));
    EXPECT_FALSE(document.LoadFromFile(projectRoot / "Scenes" / "Missing.sparkscene", &error, projectRoot));
    EXPECT_FALSE(document.LoadFromFile(corruptScene, &error, projectRoot));
    EXPECT_FALSE(document.LoadFromFile(fs::path("../Outside.sparkscene"), &error, projectRoot));

    EXPECT_TRUE(document.GetWorld() == worldPtrBefore);
    EXPECT_EQ(document.Capture(), snapshotBefore);
    EXPECT_TRUE(document.GetSelectedEntity() == selectedBefore);
    EXPECT_TRUE(document.IsDirty());
}

TEST(Wave8EditorWorkflow_RecoveryStoreRejectsInvalidTargetsAndPreservesExistingRecords)
{
    ScopedScratchDir scratch("recovery");

    const fs::path recoveryDir = scratch.Path() / "RecoveryStore";
    SparkEditor::EditorRecoveryStore store(recoveryDir);

    SparkEditor::EditorRecoverySnapshot first;
    first.projectIdentity = "project-wave8";
    first.projectRelativeScene = "Scenes/Level01.sparkscene";
    first.sceneDisplayName = "Level01";
    first.serializedWorld = R"({"version":1,"entities":[]})";
    first.dirtySequence = 1;

    SparkEditor::EditorRecoverySnapshot second = first;
    second.dirtySequence = 2;
    second.recentOperations = {"Create Cube"};

    std::string error;
    ASSERT_TRUE(store.Save(first, error));
    ASSERT_TRUE(store.Save(second, error));

    // Embedded NULs in display name, project identity, or recent operations fail closed without temp litter.
    SparkEditor::EditorRecoverySnapshot badDisplay = second;
    badDisplay.sceneDisplayName = std::string("Level\0Bad", 9);
    EXPECT_FALSE(store.Save(badDisplay, error));

    SparkEditor::EditorRecoverySnapshot badOp = second;
    badOp.recentOperations = {std::string("Move\0Entity", 11)};
    EXPECT_FALSE(store.Save(badOp, error));

    // Prior valid primary snapshot remains intact.
    const SparkEditor::EditorRecoveryLoadResult loaded = store.LoadForProject(first.projectIdentity);
    ASSERT_EQ(static_cast<int>(loaded.state), static_cast<int>(SparkEditor::EditorRecoveryLoadState::Primary));
    ASSERT_TRUE(loaded.snapshot.has_value());
    EXPECT_EQ(loaded.snapshot->dirtySequence, uint64_t{2});
    EXPECT_EQ(CountTempFilesUnder(recoveryDir), size_t{0});

    // A regular file passed as the recovery directory fails closed instead of corrupting the file.
    const fs::path blockerFile = scratch.Path() / "NotADirectory.txt";
    {
        std::ofstream out(blockerFile, std::ios::binary | std::ios::trunc);
        out << "keep-intact";
    }
    SparkEditor::EditorRecoveryStore fileBackedStore(blockerFile);
    EXPECT_FALSE(fileBackedStore.Save(first, error));
    EXPECT_EQ(ReadBytes(blockerFile), std::string("keep-intact"));

    // ResolvePathInsideProject also rejects regular-file roots and embedded-NUL candidates.
    fs::path resolved;
    EXPECT_FALSE(
        SparkEditor::ResolvePathInsideProject(blockerFile, fs::path("Scenes/Main.sparkscene"), resolved, error));
    EXPECT_FALSE(SparkEditor::ResolvePathInsideProject(
        recoveryDir, fs::path(std::string("Scenes/Main\0.sparkscene", 23)), resolved, error));
}

// ============================================================================
// 6. CollaborativeEditSession, WireCodec, LiveEditBridge, and EditorPanel teardown
// ============================================================================

TEST(Wave8EditorWorkflow_CollabWireCodecRejectsMalformedTruncatedTrailingAndOversizedFrames)
{
    using namespace SparkEditor;

    InternalMessage sentinel;
    sentinel.type = InternalMessageType::LockGranted;
    sentinel.sourcePeer = 777;
    sentinel.nodeId = "SentinelNode";
    sentinel.payload = "SentinelPayload";
    sentinel.timestamp = 0xCAFEBABEu;

    auto expectUnmodified = [&]()
    {
        EXPECT_TRUE(sentinel.type == InternalMessageType::LockGranted);
        EXPECT_EQ(sentinel.sourcePeer, PeerID{777});
        EXPECT_EQ(sentinel.nodeId, std::string("SentinelNode"));
        EXPECT_EQ(sentinel.payload, std::string("SentinelPayload"));
        EXPECT_EQ(sentinel.timestamp, uint64_t{0xCAFEBABEu});
    };

    // Oversized frame (> kCollabMaxFrameBytes) is rejected immediately without modifying outMsg.
    std::vector<uint8_t> oversized(static_cast<size_t>(kCollabMaxFrameBytes) + 1u, uint8_t{0});
    EXPECT_FALSE(DeserializeMessage(oversized.data(), oversized.size(), sentinel));
    expectUnmodified();

    // Build a valid frame, then inject structural corruptions.
    InternalMessage valid;
    valid.type = InternalMessageType::EditBroadcast;
    valid.sourcePeer = 3;
    valid.nodeId = "Entity_12";
    valid.editMessage.type = EditMessageType::NodeModified;
    valid.editMessage.sourceEditor = 3;
    valid.editMessage.nodeId = "Entity_12";
    valid.editMessage.componentType = "Transform";
    valid.editMessage.propertyName = "position";
    valid.editMessage.newValue = "1,2,3";
    const std::vector<uint8_t> validBytes = SerializeMessage(valid);
    ASSERT_FALSE(validBytes.empty());

    // Truncated mid-frame.
    EXPECT_FALSE(DeserializeMessage(validBytes.data(), validBytes.size() - 1, sentinel));
    expectUnmodified();

    // Trailing garbage byte appended after complete message.
    std::vector<uint8_t> withTrailing = validBytes;
    withTrailing.push_back(0x00);
    EXPECT_FALSE(DeserializeMessage(withTrailing.data(), withTrailing.size(), sentinel));
    expectUnmodified();

    // Out-of-range InternalMessageType byte.
    std::vector<uint8_t> badMsgType = validBytes;
    badMsgType[0] = 0xFE;
    EXPECT_FALSE(DeserializeMessage(badMsgType.data(), badMsgType.size(), sentinel));
    expectUnmodified();

    // Identifier length exceeding kCollabMaxIdentifierBytes (bytes 5..8 encode nodeId length).
    std::vector<uint8_t> hugeId = validBytes;
    const uint32_t badLen = static_cast<uint32_t>(kCollabMaxIdentifierBytes + 1);
    hugeId[5] = static_cast<uint8_t>((badLen >> 24) & 0xFF);
    hugeId[6] = static_cast<uint8_t>((badLen >> 16) & 0xFF);
    hugeId[7] = static_cast<uint8_t>((badLen >> 8) & 0xFF);
    hugeId[8] = static_cast<uint8_t>(badLen & 0xFF);
    EXPECT_FALSE(DeserializeMessage(hugeId.data(), hugeId.size(), sentinel));
    expectUnmodified();
}

TEST(Wave8EditorWorkflow_CollabSessionRepeatedDisconnectAndShutdownAreIdempotentAndClearCallbacks)
{
    using namespace SparkEditor;
    const auto loopback = Spark::Net::NetworkEndpointPolicy::Loopback();

    CollaborativeEditSession session;
    int lockEvents = 0;
    int editEvents = 0;
    session.SetLockChangedCallback([&](const std::string&, PeerID) { ++lockEvents; });
    session.SetEditReceivedCallback([&](const EditMessage&) { ++editEvents; });
    session.SetPeerConnectedCallback([](const EditorPeer&) {});
    session.SetPeerDisconnectedCallback([](PeerID) {});

    // Repeated Disconnect() before any connection is a safe no-op.
    session.Disconnect();
    session.Disconnect();
    EXPECT_FALSE(session.IsConnected());

    ASSERT_TRUE(session.Host(0, "HostAlpha", loopback));
    EXPECT_TRUE(session.IsConnected());
    ASSERT_TRUE(session.RequestLock("Entity_A"));
    EXPECT_EQ(lockEvents, 1);
    EXPECT_EQ(session.GetAllLocks().size(), size_t{1});

    // Disconnect clears peers, locks, port, and join code, and is idempotent across repeats.
    session.Disconnect();
    session.Disconnect();
    session.Disconnect();
    EXPECT_FALSE(session.IsConnected());
    EXPECT_TRUE(session.GetConnectedPeers().empty());
    EXPECT_TRUE(session.GetAllLocks().empty());
    EXPECT_EQ(session.GetLockOwner("Entity_A"), INVALID_PEER);
    EXPECT_FALSE(session.IsLockedByLocal("Entity_A"));
    EXPECT_EQ(session.GetPort(), uint16_t{0});
    EXPECT_TRUE(session.GetJoinCode().empty());
    EXPECT_EQ(lockEvents, 2); // Grant + Disconnect release notification

    // Session can cleanly host again after Disconnect(), and Shutdown() clears callbacks permanently.
    ASSERT_TRUE(session.Host(0, "HostBeta", loopback));
    ASSERT_TRUE(session.RequestLock("Entity_B"));
    EXPECT_EQ(lockEvents, 3);

    session.Shutdown();
    session.Shutdown();
    EXPECT_FALSE(session.IsConnected());
    EXPECT_TRUE(session.GetAllLocks().empty());
    EXPECT_TRUE(session.GetConnectedPeers().empty());

    // Re-hosting after Shutdown() fires zero stale callbacks because Shutdown() cleared them.
    const int lockEventsAfterShutdown = lockEvents;
    const int editEventsAfterShutdown = editEvents;
    ASSERT_TRUE(session.Host(0, "HostGamma", loopback));
    ASSERT_TRUE(session.RequestLock("Entity_C"));
    EditMessage edit;
    edit.type = EditMessageType::NodeModified;
    edit.sourceEditor = session.GetLocalPeerID();
    edit.nodeId = "Entity_C";
    edit.newValue = "42";
    session.BroadcastEdit(edit);
    EXPECT_EQ(lockEvents, lockEventsAfterShutdown);
    EXPECT_EQ(editEvents, editEventsAfterShutdown);
    session.Shutdown();
}

TEST(Wave8EditorWorkflow_CollabSessionPeerLeaveAndDisconnectCleanUpAllEntityLocks)
{
    using namespace SparkEditor;
    const auto loopback = Spark::Net::NetworkEndpointPolicy::Loopback();

    CollaborativeEditSession host;
    ASSERT_TRUE(host.Host(0, "HostEditor", loopback));
    const uint16_t port = host.GetPort();
    ASSERT_NE(port, uint16_t{0});
    ASSERT_TRUE(host.RequestLock("Entity_HostOwned"));

    CollaborativeEditSession client;
    ASSERT_TRUE(client.Connect("127.0.0.1", port, "ClientEditor", host.GetJoinCode(), loopback));

    // Pump until client sees the host's initial lock snapshot and its own lock request is granted.
    (void)client.RequestLock("Entity_ClientOwned");
    const auto grantDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while ((client.GetLockOwner("Entity_HostOwned") != host.GetLocalPeerID() ||
            !client.IsLockedByLocal("Entity_ClientOwned") ||
            host.GetLockOwner("Entity_ClientOwned") != client.GetLocalPeerID()) &&
           std::chrono::steady_clock::now() < grantDeadline)
    {
        host.Update(0.01f);
        client.Update(0.01f);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    EXPECT_EQ(client.GetLockOwner("Entity_HostOwned"), host.GetLocalPeerID());
    EXPECT_TRUE(client.IsLockedByLocal("Entity_ClientOwned"));
    EXPECT_EQ(host.GetLockOwner("Entity_ClientOwned"), client.GetLocalPeerID());

    // 1) Client disconnects: client must purge BOTH its local lock AND the remote host's lock,
    //    and host must release Entity_ClientOwned upon processing PeerDisconnect.
    client.Disconnect();
    EXPECT_TRUE(client.GetAllLocks().empty());
    EXPECT_EQ(client.GetLockOwner("Entity_HostOwned"), INVALID_PEER);
    EXPECT_EQ(client.GetLockOwner("Entity_ClientOwned"), INVALID_PEER);

    const auto hostReleaseDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (host.GetLockOwner("Entity_ClientOwned") != INVALID_PEER &&
           std::chrono::steady_clock::now() < hostReleaseDeadline)
    {
        host.Update(0.01f);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    EXPECT_EQ(host.GetLockOwner("Entity_ClientOwned"), INVALID_PEER);
    EXPECT_EQ(host.GetLockOwner("Entity_HostOwned"), host.GetLocalPeerID());

    // 2) Connect a second client, converge on Entity_HostOwned, then shut down HOST first:
    //    client2.Update() / Disconnect() must reap threads and purge dangling host locks cleanly.
    CollaborativeEditSession client2;
    ASSERT_TRUE(client2.Connect("127.0.0.1", port, "ClientTwo", host.GetJoinCode(), loopback));
    const auto syncDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (client2.GetLockOwner("Entity_HostOwned") != host.GetLocalPeerID() &&
           std::chrono::steady_clock::now() < syncDeadline)
    {
        host.Update(0.01f);
        client2.Update(0.01f);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    EXPECT_EQ(client2.GetLockOwner("Entity_HostOwned"), host.GetLocalPeerID());

    host.Shutdown();

    const auto clientDropDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (client2.IsConnected() && std::chrono::steady_clock::now() < clientDropDeadline)
    {
        client2.Update(0.01f);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    client2.Update(0.01f);
    EXPECT_FALSE(client2.IsConnected());
    EXPECT_TRUE(client2.GetAllLocks().empty());
    EXPECT_TRUE(client2.GetConnectedPeers().empty());
    client2.Shutdown();
}

TEST(Wave8EditorWorkflow_LiveEditBridgeIdempotentTeardownAndMalformedEditRejection)
{
    using namespace SparkEditor;
    size_t socketCalls = 0;
    LiveEditBridge bridge(
        [&socketCalls]()
        {
            ++socketCalls;
            return INVALID_COLLAB_SOCKET;
        });

    const auto loopback = Spark::Net::NetworkEndpointPolicy::Loopback();
    const std::string oversizedEditorName(kCollabMaxUserNameBytes + 1, 'E');
    EXPECT_FALSE(bridge.Connect("127.0.0.1", 27015, oversizedEditorName, loopback));
    EXPECT_EQ(socketCalls, size_t{0});
    EXPECT_FALSE(bridge.IsConnected());

    // Repeated Disconnect / Shutdown calls are idempotent and leave state clean.
    bridge.Disconnect();
    bridge.Disconnect();
    bridge.Shutdown();
    bridge.Shutdown();
    EXPECT_FALSE(bridge.IsConnected());
    EXPECT_EQ(bridge.GetServerPort(), uint16_t{0});
    EXPECT_TRUE(bridge.GetServerAddress().empty());
    EXPECT_EQ(bridge.GetEditsPushed(), uint32_t{0});
}

TEST(Wave8EditorWorkflow_EditorPanelShutdownIdempotentlyClearsCallbacksAndFocus)
{
#ifdef SPARK_TEST_HAS_IMGUI
    SparkEditor::SceneStatisticsPanel panel;
    ASSERT_TRUE(panel.Initialize());

    int stateCallbacks = 0;
    panel.RegisterStateChangeCallback([&](SparkEditor::EditorPanel*) { ++stateCallbacks; });
    panel.SetFocused(true);
    EXPECT_TRUE(panel.HasStateChangeCallback());
    EXPECT_TRUE(panel.IsFocused());

    panel.Shutdown();
    panel.Shutdown();
    EXPECT_FALSE(panel.HasStateChangeCallback());
    EXPECT_FALSE(panel.IsInitialized());
    EXPECT_FALSE(panel.IsFocused());
    EXPECT_EQ(stateCallbacks, 0);
#else
    SparkEditor::EditorRecoverySnapshot snapshot;
    snapshot.projectIdentity = "headless-check";
    snapshot.sceneDisplayName = "Main";
    snapshot.serializedWorld = R"({"version":1,"entities":[]})";

    SparkEditor::EditorRecoveryController controller;
    controller.Offer(snapshot, true);
    EXPECT_TRUE(controller.UsesBackup());
    controller.DismissAfterRestore();
    controller.DismissAfterRestore();
    controller.DismissAfterDiscard();
    EXPECT_TRUE(controller.Snapshot() == nullptr);
    EXPECT_FALSE(controller.UsesBackup());
#endif
}

TEST(Wave8EditorWorkflow_OpenUndoTransactionBlocksSaveUndoTransientAndTracksDirty)
{
    ScopedHistoryReset historyGuard;
    ScopedScratchDir scratch("open_txn");

    SparkEditor::UndoRedoManager mgr;
    mgr.Clear();
    mgr.MarkSaved();

    int baselineValue = 10;
    mgr.ExecuteCommand(MakeSetIntCommand(baselineValue, 20, "Initial Edit"));
    mgr.MarkSaved();
    EXPECT_FALSE(mgr.HasUnsavedChanges());
    EXPECT_TRUE(mgr.CanUndo());

    // Opening an empty transaction blocks Undo/Redo/BeginTransientSession without marking dirty yet.
    ASSERT_TRUE(mgr.BeginTransaction("Gizmo Drag"));
    EXPECT_FALSE(mgr.HasUnsavedChanges());
    EXPECT_FALSE(mgr.CanUndo());
    EXPECT_FALSE(mgr.CanRedo());
    EXPECT_FALSE(mgr.Undo());
    EXPECT_FALSE(mgr.Redo());
    EXPECT_FALSE(mgr.BeginTransientSession());

    // Executing a sub-command inside the open transaction marks dirty immediately.
    mgr.ExecuteCommand(MakeSetIntCommand(baselineValue, 99, "Drag Step"));
    EXPECT_EQ(baselineValue, 99);
    EXPECT_TRUE(mgr.HasUnsavedChanges());
    EXPECT_FALSE(mgr.CanUndo());

    // CancelTransaction rolls back the open mutations and restores clean saved state.
    ASSERT_TRUE(mgr.CancelTransaction());
    EXPECT_EQ(baselineValue, 20);
    EXPECT_FALSE(mgr.HasUnsavedChanges());
    EXPECT_TRUE(mgr.CanUndo());

    // EditorDocument::SaveToFile refuses to stamp a half-applied CommandHistory transaction as saved.
    SparkEditor::EditorDocument document;
    SeedAuthoringDocument(document);
    auto& history = Spark::Editor::CommandHistory::GetInstance();
    history.BeginTransaction("Multi-Entity Authoring");
    ASSERT_TRUE(document.CreateEntity("Cube"));
    EXPECT_TRUE(document.IsDirty());

    const fs::path scenePath = scratch.Path() / "HalfTransaction.sparkscene";
    std::string error;
    EXPECT_FALSE(document.SaveToFile(scenePath, &error));
    EXPECT_STR_CONTAINS(error, "undo transaction is active");
    EXPECT_FALSE(fs::exists(scenePath));
    EXPECT_TRUE(document.IsDirty());

    history.CancelTransaction();
    EXPECT_FALSE(history.IsTransactionActive());
}

#ifdef _WIN32
TEST(Wave8EditorWorkflow_ReparsePointContainmentBlocksSaveLoadAndRecovery)
{
    ScopedHistoryReset historyGuard;
    ScopedScratchDir scratch("junction_guard");

    const fs::path projectRoot = scratch.Path() / "Project";
    const fs::path outsideDir = scratch.Path() / "OutsideSecret";
    std::error_code ec;
    fs::create_directories(projectRoot, ec);
    fs::create_directories(outsideDir, ec);

    // Plant a legitimate scene file in outsideDir so we can also test LoadFromFile refusal.
    SparkEditor::EditorDocument seedDoc;
    SeedAuthoringDocument(seedDoc);
    std::string error;
    const fs::path outsideScene = outsideDir / "Outside.sparkscene";
    ASSERT_TRUE(seedDoc.SaveToFile(outsideScene, &error));

    const fs::path junctionDir = projectRoot / "EscapingJunction";
    const std::wstring cmdLine =
        L"cmd.exe /d /c mklink /J \"" + junctionDir.wstring() + L"\" \"" + outsideDir.wstring() + L"\" >nul 2>&1";
    const int mklinkRc = _wsystem(cmdLine.c_str());
    const auto removeJunction = Spark::MakeScopeExit(
        [&junctionDir]()
        {
            // RemoveDirectoryW removes only the NTFS junction reparse point without touching outsideDir.
            RemoveDirectoryW(junctionDir.c_str());
        });
    ASSERT_EQ(mklinkRc, 0);

    SparkEditor::EditorDocument document;
    SeedAuthoringDocument(document);
    ASSERT_TRUE(document.CreateEntity("Cube"));

    const fs::path escapedSaveTarget = junctionDir / "Injected.sparkscene";
    EXPECT_FALSE(document.SaveToFile(escapedSaveTarget, &error, projectRoot));
    EXPECT_FALSE(fs::exists(outsideDir / "Injected.sparkscene"));
    EXPECT_TRUE(document.IsDirty());

    EXPECT_FALSE(document.LoadFromFile(junctionDir / "Outside.sparkscene", &error, projectRoot));

    SparkEditor::EditorRecoveryStore junctionStore(junctionDir);
    SparkEditor::EditorRecoverySnapshot snapshot;
    snapshot.projectIdentity = "junction-probe";
    snapshot.sceneDisplayName = "Main";
    snapshot.serializedWorld = seedDoc.Capture();
    EXPECT_FALSE(junctionStore.Save(snapshot, error));
}
#endif

TEST(Wave8EditorWorkflow_CollabDisconnectClearsCallbacksInsideMultiLockNotificationWithoutThrow)
{
    using namespace SparkEditor;
    CollaborativeEditSession host;
    const auto loopback = Spark::Net::NetworkEndpointPolicy::Loopback();
    ASSERT_TRUE(host.Host(0, "HostUser", loopback));

    ASSERT_TRUE(host.RequestLock("Node_One"));
    ASSERT_TRUE(host.RequestLock("Node_Two"));
    ASSERT_TRUE(host.RequestLock("Node_Three"));
    ASSERT_EQ(host.GetAllLocks().size(), size_t{3});

    int notifications = 0;
    host.SetLockChangedCallback(
        [&](const std::string&, PeerID)
        {
            ++notifications;
            // Mutating callbacks and calling re-entrant Disconnect() mid-loop must neither throw
            // std::bad_function_call on locks #2/#3 nor re-enter Disconnect().
            host.ClearCallbacks();
            host.Disconnect();
        });

    EXPECT_NO_THROW(host.Disconnect());
    EXPECT_EQ(notifications, 3);
    EXPECT_FALSE(host.IsConnected());
    EXPECT_TRUE(host.GetAllLocks().empty());
    host.Shutdown();
}
