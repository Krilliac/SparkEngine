/// @file TestWave12EditorAndUiPolish.cpp
/// Production rules and command histories are headless. The final group needs SparkUIKit and editor panels.
#include "TestFramework.h"
#include "SparkUI/Dpi.h"
#include "SparkUI/TextFilter.h"
#include "../SparkLauncher/src/LauncherViews.h"
#include "../SparkEditor/Source/Panels/AssetBrowserFilters.h"
#include "../SparkEditor/Source/Panels/MaterialAuthoring.h"
#include "../SparkEditor/Source/UndoRedo/UndoRedoManager.h"
#include "../SparkEditor/Source/CommandHistory.h"

#ifdef SPARK_TEST_HAS_IMGUI
#include "SparkUI/Runtime.h"
#include "../SparkLauncher/src/LauncherGalleryInput.h"
#include "../SparkEditor/Source/Panels/AssetBrowserPathUtils.h"
#include "../SparkEditor/Source/Panels/MaterialEditorMaterialParser.h"
#include <imgui.h>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#endif

#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace
{
    namespace Ui = Spark::Ui;
    namespace Assets = SparkEditor::AssetBrowserDetail;
    namespace Gallery = SparkLauncher;
    namespace Layout = SparkLauncher::LauncherLayout;
    using Health = Assets::AssetHealth;
    using History = SparkEditor::UndoRedoManager;
    using Action = SparkEditor::LambdaEditorCommand;
    using Command = Gallery::GalleryCommand;
    using SparkEditor::MaterialNameError;

    constexpr float kInfinity = std::numeric_limits<float>::infinity();
    constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

    float ByteWidth(std::string_view value)
    {
        return static_cast<float>(value.size());
    }

    void SetValue(History& history, int& value, int next)
    {
        history.ExecuteCommand(std::make_unique<Action>([&value, next] { value = next; }, [&value, previous = value]
                                                        { value = previous; }, "Edit value"));
    }

    // With rejection enabled the first edit cannot undo and the last cannot execute.
    // Either replay direction gets one step through the pair and then fails to compensate.
    std::unique_ptr<Action> FirstReplayEdit(int& value, const bool& reject)
    {
        return std::make_unique<Action>([&] { ++value; },
                                        [&]
                                        {
                                            if (reject)
                                            {
                                                throw std::runtime_error("Undo refused");
                                            }
                                            --value;
                                        },
                                        "First");
    }

    std::unique_ptr<Action> LastReplayEdit(int& value, const bool& reject)
    {
        return std::make_unique<Action>(
            [&]
            {
                if (reject)
                {
                    throw std::runtime_error("Execute refused");
                }
                value += 10;
            },
            [&] { value -= 10; }, "Last");
    }

    // Failure is injected before mutation, as required by the history's command contract.
    class DragEdit final : public SparkEditor::EditorCommand
    {
      public:
        DragEdit(int& value, int target, bool fail = false)
            : m_value(value), m_before(value), m_after(target), m_fail(fail)
        {
        }

        void Execute() override
        {
            if (m_fail)
            {
                throw std::runtime_error("Edit rejected");
            }
            m_value = m_after;
        }

        void Undo() override { m_value = m_before; }
        std::string GetDescription() const override { return "Drag"; }

        bool MergeWith(const SparkEditor::EditorCommand* other) override
        {
            const auto* drag = dynamic_cast<const DragEdit*>(other);
            if (!drag || &drag->m_value != &m_value)
            {
                return false;
            }
            m_after = drag->m_after;
            return true;
        }

      private:
        int& m_value;
        int m_before;
        int m_after;
        bool m_fail;
    };
} // namespace

TEST(Wave12EditorUX_FailedUndoRetainsCommandAndSavePoint)
{
    History history;
    bool reject = true;
    int value = 0;
    history.ExecuteCommand(std::make_unique<Action>([&] { value = 4; },
                                                    [&]
                                                    {
                                                        if (reject)
                                                        {
                                                            throw std::runtime_error("Undo refused");
                                                        }
                                                        value = 0;
                                                    },
                                                    "Move"));
    history.MarkSaved();
    const auto sequence = history.GetEditSequence();
    const auto* command = history.GetUndoStack().back().get();
    EXPECT_THROW(history.Undo(), std::runtime_error);
    ASSERT_TRUE(history.CanUndo());
    EXPECT_TRUE(history.GetUndoStack().back().get() == command);
    EXPECT_FALSE(history.CanRedo());
    EXPECT_FALSE(history.IsDirty());
    EXPECT_EQ(history.GetEditSequence(), sequence);
    EXPECT_FALSE(History::IsDispatchingCommand());
    reject = false;
    EXPECT_TRUE(history.Undo());
    EXPECT_EQ(value, 0);
    EXPECT_TRUE(history.IsDirty());
}

TEST(Wave12EditorUX_FailedRedoCanRetryWithoutNotifying)
{
    History history;
    int notifications = 0;
    bool reject = false;
    history.ExecuteCommand(std::make_unique<Action>(
        [&]
        {
            if (reject)
            {
                throw std::runtime_error("Redo refused");
            }
        },
        [] {}, "Paint"));
    history.MarkSaved();
    ASSERT_TRUE(history.Undo());
    history.SetOnStackChanged([&] { ++notifications; });
    reject = true;
    EXPECT_THROW(history.Redo(), std::runtime_error);
    EXPECT_FALSE(history.CanUndo());
    EXPECT_EQ(history.GetRedoDescription(), std::string("Paint"));
    EXPECT_EQ(notifications, 0);
    EXPECT_TRUE(history.IsDirty());
    EXPECT_FALSE(History::IsDispatchingCommand());
    reject = false;
    EXPECT_TRUE(history.Redo());
    EXPECT_EQ(notifications, 1);
    EXPECT_FALSE(history.IsDirty());
}

TEST(Wave12EditorUX_FailedBranchPreservesSavedRedoTail)
{
    History history;
    int value = 0;
    SetValue(history, value, 2);
    history.MarkSaved();
    ASSERT_TRUE(history.Undo());
    EXPECT_THROW(history.ExecuteCommand(std::make_unique<DragEdit>(value, 9, true)), std::runtime_error);
    ASSERT_TRUE(history.Redo());
    EXPECT_EQ(value, 2);
    EXPECT_FALSE(history.IsDirty());
}

TEST(Wave12EditorUX_FailedDragNeverChangesReplayTarget)
{
    History history;
    int value = 0;
    history.ExecuteCommand(std::make_unique<DragEdit>(value, 3));
    history.ExecuteCommand(std::make_unique<DragEdit>(value, 5));
    EXPECT_THROW(history.ExecuteCommand(std::make_unique<DragEdit>(value, 7, true)), std::runtime_error);
    EXPECT_EQ(history.GetCurrentIndex(), std::size_t{1});
    ASSERT_TRUE(history.Undo());
    EXPECT_EQ(value, 0);
    ASSERT_TRUE(history.Redo());
    EXPECT_EQ(value, 5);
}

TEST(Wave12EditorUX_SaveSplitsDragIntoSeparateUndoSteps)
{
    History history;
    int value = 0;
    history.ExecuteCommand(std::make_unique<DragEdit>(value, 1));
    history.MarkSaved();
    history.ExecuteCommand(std::make_unique<DragEdit>(value, 2));
    ASSERT_TRUE(history.Undo());
    EXPECT_EQ(value, 1);
    EXPECT_FALSE(history.IsDirty());
    EXPECT_TRUE(history.CanUndo());
}

TEST(Wave12EditorUX_MergeExceptionRecordsTheCompletedEditSeparately)
{
    struct Unmergeable final : SparkEditor::EditorCommand
    {
        explicit Unmergeable(int& target) : value(target) {}
        void Execute() override { ++value; }
        void Undo() override { --value; }
        std::string GetDescription() const override { return "Increment"; }
        bool MergeWith(const SparkEditor::EditorCommand*) override { throw std::runtime_error("Cannot merge"); }
        int& value;
    };

    History history;
    int value = 0;
    history.ExecuteCommand(std::make_unique<Unmergeable>(value));
    SetValue(history, value, 4);
    EXPECT_EQ(value, 4);
    EXPECT_EQ(history.GetCurrentIndex(), std::size_t{2});
    ASSERT_TRUE(history.Undo());
    EXPECT_EQ(value, 1);
    ASSERT_TRUE(history.Undo());
    EXPECT_EQ(value, 0);
}

TEST(Wave12EditorUX_RetryCancelSkipsAlreadyRevertedCommands)
{
    History history;
    bool reject = true;
    int balance = 0;
    ASSERT_TRUE(history.BeginTransaction());
    history.ExecuteCommand(std::make_unique<Action>([&] { ++balance; },
                                                    [&]
                                                    {
                                                        if (reject)
                                                        {
                                                            throw std::runtime_error("Retry");
                                                        }
                                                        --balance;
                                                    },
                                                    "First"));
    history.ExecuteCommand(std::make_unique<Action>([&] { balance += 10; }, [&] { balance -= 10; }, "Last"));
    EXPECT_THROW(history.CancelTransaction(), std::runtime_error);
    EXPECT_EQ(balance, 1);
    EXPECT_TRUE(history.IsTransactionActive());
    EXPECT_TRUE(history.IsDirty());
    EXPECT_FALSE(History::IsDispatchingCommand());
    reject = false;
    EXPECT_TRUE(history.CancelTransaction());
    EXPECT_EQ(balance, 0);
    EXPECT_FALSE(history.IsDirty());
    EXPECT_FALSE(history.CanUndo());
}

TEST(Wave12EditorUX_FailedTransactionDragKeepsLastGoodValue)
{
    History history;
    int value = 1;
    ASSERT_TRUE(history.BeginTransaction("Resize"));
    history.ExecuteCommand(std::make_unique<DragEdit>(value, 8));
    EXPECT_THROW(history.ExecuteCommand(std::make_unique<DragEdit>(value, 10, true)), std::runtime_error);
    ASSERT_TRUE(history.CommitTransaction());
    ASSERT_TRUE(history.Undo());
    EXPECT_EQ(value, 1);
    ASSERT_TRUE(history.Redo());
    EXPECT_EQ(value, 8);
}

TEST(Wave12EditorUX_CommittedUndoRestoresCompletedStepsBeforeRetry)
{
    History history;
    int value = 0;
    bool reject = true;
    ASSERT_TRUE(history.BeginTransaction("Group"));
    history.ExecuteCommand(std::make_unique<Action>([&] { ++value; },
                                                    [&]
                                                    {
                                                        if (reject)
                                                        {
                                                            throw std::runtime_error("First edit is still locked");
                                                        }
                                                        --value;
                                                    },
                                                    "First"));
    history.ExecuteCommand(std::make_unique<Action>([&] { value += 10; }, [&] { value -= 10; }, "Last"));
    ASSERT_TRUE(history.CommitTransaction());
    history.MarkSaved();
    EXPECT_THROW(history.Undo(), std::runtime_error);
    EXPECT_EQ(value, 11);
    EXPECT_FALSE(history.IsDirty());
    reject = false;
    ASSERT_TRUE(history.Undo());
    EXPECT_EQ(value, 0);
    ASSERT_TRUE(history.Redo());
    EXPECT_EQ(value, 11);
}

TEST(Wave12EditorUX_FailedUndoCompensationInvalidatesSavedDocument)
{
    History history;
    int value = 0;
    bool reject = false;
    ASSERT_TRUE(history.BeginTransaction("Group"));
    history.ExecuteCommand(FirstReplayEdit(value, reject));
    history.ExecuteCommand(LastReplayEdit(value, reject));
    ASSERT_TRUE(history.CommitTransaction());
    history.MarkSaved();
    const auto sequence = history.GetEditSequence();
    const auto* command = history.GetUndoStack().back().get();
    int notifications = 0;
    history.SetOnStackChanged(
        [&]
        {
            ++notifications;
            EXPECT_TRUE(history.IsDirty());
            EXPECT_FALSE(History::IsDispatchingCommand());
            EXPECT_TRUE(history.CanUndo());
        });
    reject = true;
    EXPECT_THROW(history.Undo(), SparkEditor::Detail::IncompleteGroupReplay);
    EXPECT_EQ(value, 1);
    EXPECT_EQ(history.GetEditSequence(), sequence + 1);
    EXPECT_EQ(notifications, 1);
    EXPECT_TRUE(history.IsDirty());
    EXPECT_TRUE(history.GetUndoStack().back().get() == command);
    EXPECT_FALSE(history.CanRedo());
    history.SetOnStackChanged({});
    reject = false;
    ASSERT_TRUE(history.Undo());
    EXPECT_EQ(value, 0);
    ASSERT_TRUE(history.Redo());
    EXPECT_EQ(value, 11);
    EXPECT_TRUE(history.IsDirty());
    history.MarkSaved();
    EXPECT_FALSE(history.IsDirty());
}

TEST(Wave12EditorUX_FailedRedoCompensationInvalidatesSavedDocument)
{
    History history;
    int value = 0;
    bool reject = false;
    ASSERT_TRUE(history.BeginTransaction("Group"));
    history.ExecuteCommand(FirstReplayEdit(value, reject));
    history.ExecuteCommand(LastReplayEdit(value, reject));
    ASSERT_TRUE(history.CommitTransaction());
    ASSERT_TRUE(history.Undo());
    history.MarkSaved();
    const auto sequence = history.GetEditSequence();
    int notifications = 0;
    history.SetOnStackChanged([&] { ++notifications; });
    reject = true;
    EXPECT_THROW(history.Redo(), SparkEditor::Detail::IncompleteGroupReplay);
    EXPECT_EQ(value, 1);
    EXPECT_TRUE(history.IsDirty());
    EXPECT_EQ(history.GetEditSequence(), sequence + 1);
    EXPECT_EQ(notifications, 1);
    EXPECT_FALSE(history.CanUndo());
    EXPECT_TRUE(history.CanRedo());
    reject = false;
    ASSERT_TRUE(history.Redo());
    EXPECT_EQ(value, 11);
    ASSERT_TRUE(history.Undo());
    EXPECT_EQ(value, 0);
    EXPECT_TRUE(history.IsDirty());
}

TEST(Wave12EditorUX_NestedFailedCompensationRemainsVisibleToHistory)
{
    History history;
    int value = 0;
    bool reject = false;
    auto inner = std::make_unique<SparkEditor::CompositeCommand>("Inner");
    inner->AddCommand(FirstReplayEdit(value, reject));
    inner->AddCommand(LastReplayEdit(value, reject));
    auto outer = std::make_unique<SparkEditor::CompositeCommand>("Outer");
    outer->AddCommand(std::move(inner));
    outer->AddCommand(std::make_unique<Action>([&] { value += 100; }, [&] { value -= 100; }, "Sibling"));
    history.ExecuteCommand(std::move(outer));
    history.MarkSaved();
    const auto sequence = history.GetEditSequence();
    reject = true;
    EXPECT_THROW(history.Undo(), SparkEditor::Detail::IncompleteGroupReplay);
    EXPECT_EQ(value, 101);
    EXPECT_TRUE(history.IsDirty());
    EXPECT_EQ(history.GetEditSequence(), sequence + 1);
    reject = false;
    ASSERT_TRUE(history.Undo());
    EXPECT_EQ(value, 0);
}

TEST(Wave12EditorUX_FailedInitialGroupCompensationDirtiesEmptyHistory)
{
    History history;
    int value = 0;
    auto group = std::make_unique<SparkEditor::CompositeCommand>("Group");
    group->AddCommand(
        std::make_unique<Action>([&] { ++value; }, [] { throw std::runtime_error("Compensation refused"); }, "First"));
    group->AddCommand(std::make_unique<Action>([] { throw std::runtime_error("Execute refused"); }, [] {}, "Last"));
    int notifications = 0;
    history.SetOnStackChanged(
        [&]
        {
            ++notifications;
            throw std::runtime_error("Observer refused");
        });
    EXPECT_THROW(history.ExecuteCommand(std::move(group)), SparkEditor::Detail::IncompleteGroupReplay);
    EXPECT_EQ(value, 1);
    EXPECT_TRUE(history.IsDirty());
    EXPECT_EQ(history.GetEditSequence(), std::uint64_t{1});
    EXPECT_EQ(notifications, 1);
    EXPECT_FALSE(history.CanUndo());
    EXPECT_FALSE(history.CanRedo());
    EXPECT_FALSE(History::IsDispatchingCommand());
}

TEST(Wave12EditorUX_CompoundRecoveryFailureNotifiesCommandHistoryListeners)
{
    auto& history = Spark::Editor::CommandHistory::GetInstance();
    history.Clear();
    history.MarkSaved();
    // UI-thread cleanup owns only the listener token and resets the shared test history.
    struct ResetHistory final
    {
        Spark::Editor::CommandHistory& history;
        std::uint64_t token = 0;
        ~ResetHistory()
        {
            history.RemoveChangeListener(token);
            history.Clear();
            history.MarkSaved();
        }
    } reset{history};
    int value = 0;
    int notifications = 0;
    reset.token = history.OnChange(
        [&]
        {
            ++notifications;
            EXPECT_TRUE(history.IsDirty());
            EXPECT_FALSE(History::IsDispatchingCommand());
            throw std::runtime_error("Observer refused");
        });
    const auto sequence = history.GetEditSequence();
    auto group = std::make_unique<Spark::Editor::CompoundCommand>("Group");
    group->Add(std::make_unique<Spark::Editor::LambdaCommand>(
        [&] { ++value; }, [] { throw std::runtime_error("Compensation refused"); }, "First"));
    group->Add(std::make_unique<Spark::Editor::LambdaCommand>([] { throw std::runtime_error("Execute refused"); },
                                                              [] {}, "Last"));
    EXPECT_THROW(history.Execute(std::move(group)), SparkEditor::Detail::IncompleteGroupReplay);
    EXPECT_EQ(value, 1);
    EXPECT_TRUE(history.IsDirty());
    EXPECT_EQ(history.GetEditSequence(), sequence + 1);
    EXPECT_EQ(notifications, 1);
}

TEST(Wave12EditorUX_TransactionCancelRecoveryFailureAdvancesRevision)
{
    History history;
    int value = 0;
    bool reject = false;
    auto group = std::make_unique<SparkEditor::CompositeCommand>("Group");
    group->AddCommand(FirstReplayEdit(value, reject));
    group->AddCommand(LastReplayEdit(value, reject));
    ASSERT_TRUE(history.BeginTransaction());
    history.ExecuteCommand(std::move(group));
    const auto sequence = history.GetEditSequence();
    int notifications = 0;
    history.SetOnStackChanged([&] { ++notifications; });
    reject = true;
    EXPECT_THROW(history.CancelTransaction(), SparkEditor::Detail::IncompleteGroupReplay);
    EXPECT_EQ(value, 1);
    EXPECT_TRUE(history.IsTransactionActive());
    EXPECT_TRUE(history.IsDirty());
    EXPECT_EQ(history.GetEditSequence(), sequence + 1);
    EXPECT_EQ(notifications, 1);
    EXPECT_FALSE(History::IsDispatchingCommand());
    reject = false;
    EXPECT_TRUE(history.CancelTransaction());
    EXPECT_EQ(value, 0);
    EXPECT_TRUE(history.IsDirty());
}

TEST(Wave12EditorUX_CommittedRedoRollsBackPartialReplay)
{
    History history;
    int value = 0;
    bool reject = false;
    ASSERT_TRUE(history.BeginTransaction("Group"));
    history.ExecuteCommand(std::make_unique<Action>([&] { ++value; }, [&] { --value; }, "First"));
    history.ExecuteCommand(std::make_unique<Action>(
        [&]
        {
            if (reject)
            {
                throw std::runtime_error("Last edit is still locked");
            }
            value += 10;
        },
        [&] { value -= 10; }, "Last"));
    ASSERT_TRUE(history.CommitTransaction());
    ASSERT_TRUE(history.Undo());
    reject = true;
    EXPECT_THROW(history.Redo(), std::runtime_error);
    EXPECT_EQ(value, 0);
    EXPECT_TRUE(history.CanRedo());
    reject = false;
    ASSERT_TRUE(history.Redo());
    EXPECT_EQ(value, 11);
}

TEST(Wave12EditorUX_CompoundCommandRetriesFromRestoredState)
{
    Spark::Editor::CompoundCommand group("Pair");
    int value = 0;
    bool reject = true;
    group.Add(std::make_unique<Spark::Editor::LambdaCommand>([&] { ++value; }, [&] { --value; }, "First"));
    group.Add(std::make_unique<Spark::Editor::LambdaCommand>(
        [&]
        {
            if (reject)
            {
                throw std::runtime_error("Second rejected");
            }
            value *= 5;
        },
        [&] { value /= 5; }, "Second"));
    EXPECT_THROW(group.Execute(), std::runtime_error);
    EXPECT_EQ(value, 0);
    reject = false;
    group.Execute();
    EXPECT_EQ(value, 5);
    group.Undo();
    EXPECT_EQ(value, 0);
}

TEST(Wave12EditorUX_ReentrantUndoCannotClearOrReplaceCommand)
{
    History history;
    int value = 0;
    history.ExecuteCommand(std::make_unique<Action>([&] { value = 3; },
                                                    [&]
                                                    {
                                                        EXPECT_TRUE(History::IsDispatchingCommand());
                                                        EXPECT_FALSE(history.CanUndo());
                                                        EXPECT_FALSE(history.BeginTransaction());
                                                        history.Clear();
                                                        history.SetMaxStackDepth(0);
                                                        SetValue(history, value, 100);
                                                        EXPECT_EQ(value, 3);
                                                        value = 0;
                                                    },
                                                    "Outer"));
    ASSERT_TRUE(history.Undo());
    EXPECT_EQ(history.GetMaxStackDepth(), std::size_t{100});
    EXPECT_EQ(history.GetRedoDescription(), std::string("Outer"));
    EXPECT_FALSE(history.CanUndo());
}

TEST(Wave12EditorUX_DispatchGuardIsPerDocument)
{
    History first;
    History second;
    int value = 0;
    first.ExecuteCommand(std::make_unique<Action>(
        [&]
        {
            SetValue(second, value, 6);
            EXPECT_TRUE(History::IsDispatchingCommand());
        },
        [] {}, "Other document"));
    EXPECT_TRUE(first.CanUndo());
    EXPECT_TRUE(second.CanUndo());
    EXPECT_EQ(value, 6);
    EXPECT_FALSE(History::IsDispatchingCommand());
}

TEST(Wave12EditorUX_StackListenerMayUnsubscribeAndInspectReadyState)
{
    History history;
    int value = 0;
    int notifications = 0;
    history.SetOnStackChanged(
        [&]
        {
            history.SetOnStackChanged({});
            EXPECT_TRUE(history.CanUndo());
            EXPECT_FALSE(History::IsDispatchingCommand());
            ++notifications;
        });
    SetValue(history, value, 1);
    SetValue(history, value, 2);
    EXPECT_EQ(notifications, 1);
}

TEST(Wave12EditorUX_TransactionHidesUnavailableMenuDescriptions)
{
    History history;
    int value = 0;
    SetValue(history, value, 1);
    SetValue(history, value, 2);
    ASSERT_TRUE(history.Undo());
    ASSERT_TRUE(history.BeginTransaction());
    EXPECT_TRUE(history.GetUndoDescription().empty());
    EXPECT_TRUE(history.GetRedoDescription().empty());
    ASSERT_TRUE(history.CancelTransaction());
    EXPECT_FALSE(history.GetUndoDescription().empty());
    EXPECT_FALSE(history.GetRedoDescription().empty());
}

TEST(Wave12EditorUX_StackNotificationsKeepMutableListenerState)
{
    History history;
    int last = 0;
    int value = 0;
    history.SetOnStackChanged([count = 0, &last]() mutable { last = ++count; });
    SetValue(history, value, 1);
    ASSERT_TRUE(history.Undo());
    ASSERT_TRUE(history.Redo());
    EXPECT_EQ(last, 3);
}

TEST(Wave12EditorUX_TransientBarrierHidesOlderUndoLabel)
{
    History history;
    int value = 0;
    SetValue(history, value, 9);
    ASSERT_TRUE(history.BeginTransientSession());
    EXPECT_TRUE(history.GetUndoDescription().empty());
    ASSERT_TRUE(history.RollbackTransientSession());
    EXPECT_EQ(history.GetUndoDescription(), std::string("Edit value"));
}

TEST(Wave12EditorUX_SavedTransientRedoSurvivesCommit)
{
    History history;
    int value = 0;
    ASSERT_TRUE(history.BeginTransientSession());
    SetValue(history, value, 7);
    history.MarkSaved();
    ASSERT_TRUE(history.Undo());
    ASSERT_TRUE(history.CommitTransientSession());
    EXPECT_TRUE(history.IsDirty());
    ASSERT_TRUE(history.Redo());
    EXPECT_FALSE(history.IsDirty());
}

TEST(Wave12EditorUX_TransientBranchCannotClaimHiddenSavePoint)
{
    History history;
    int value = 0;
    SetValue(history, value, 3);
    history.MarkSaved();
    ASSERT_TRUE(history.Undo());
    ASSERT_TRUE(history.BeginTransientSession());
    SetValue(history, value, 5);
    ASSERT_TRUE(history.CommitTransientSession());
    EXPECT_TRUE(history.IsDirty());
    EXPECT_FALSE(history.CanRedo());
}

TEST(Wave12EditorUX_HistoryJumpHonorsDepthAfterRedo)
{
    History history;
    int value = 0;
    for (int i = 1; i <= 5; ++i)
    {
        SetValue(history, value, i);
    }
    history.UndoToIndex(0);
    history.SetMaxStackDepth(2);
    history.UndoToIndex(3);
    EXPECT_EQ(value, 3);
    EXPECT_EQ(history.GetCurrentIndex(), std::size_t{2});
    EXPECT_EQ(history.GetRedoStack().size(), std::size_t{2});
    history.UndoToIndex(0);
    EXPECT_EQ(value, 1);
}

TEST(Wave12EditorUX_ZeroDepthRedoStillReachesSavedState)
{
    History history;
    int value = 0;
    SetValue(history, value, 1);
    history.MarkSaved();
    ASSERT_TRUE(history.Undo());
    history.SetMaxStackDepth(0);
    ASSERT_TRUE(history.Redo());
    EXPECT_EQ(value, 1);
    EXPECT_FALSE(history.CanUndo());
    EXPECT_FALSE(history.IsDirty());
}

TEST(Wave12EditorUX_FolderExtensionDoesNotImpersonateTexture)
{
    const Assets::AssetFilter filter({"ext:.png"});
    EXPECT_TRUE(filter.Matches("atlas.png", Health::Valid));
    EXPECT_FALSE(filter.MatchesFolder("atlas.png"));
    EXPECT_FALSE(Assets::AssetFilter({"", Assets::AssetKindBit(Assets::AssetKind::Texture)}).MatchesFolder("a.png"));
}

TEST(Wave12EditorUX_FolderOnlyQueryCombinesWithPhrase)
{
    const Assets::AssetFilter filter({R"(type:FOLDER "new maps")"});
    EXPECT_TRUE(filter.MatchesFolder("New Maps 2"));
    EXPECT_FALSE(filter.MatchesFolder("Old Maps"));
    EXPECT_FALSE(filter.Matches("New Maps.scene", Health::Valid));
}

TEST(Wave12EditorUX_NegatedFolderReturnsOnlyFiles)
{
    const Assets::AssetFilter filter({"-type:folder"});
    EXPECT_FALSE(filter.MatchesFolder("Docs"));
    EXPECT_TRUE(filter.Matches("README", Health::Valid));
}

TEST(Wave12EditorUX_FolderHasNoFileStatus)
{
    const Assets::AssetFilter filter({"status:valid"});
    EXPECT_FALSE(filter.MatchesFolder("Art"));
    EXPECT_TRUE(filter.Matches("Art", Health::Valid));
    EXPECT_TRUE(Assets::AssetFilter({"-status:stale"}).MatchesFolder("Art"));
}

TEST(Wave12EditorUX_QuotedColonIsFilenameText)
{
    const Assets::AssetFilter filter({R"("type:mesh" -draft)"});
    EXPECT_TRUE(filter.Error() == nullptr);
    EXPECT_TRUE(filter.Matches("prefix-type:mesh.txt", Health::Valid));
    EXPECT_FALSE(filter.Matches("model.obj", Health::Valid));
}

TEST(Wave12EditorUX_NameFieldCanSearchLeadingMinus)
{
    const Assets::AssetFilter filter({R"(NAME:"-final copy" ext:glb)"});
    EXPECT_TRUE(filter.Matches("mesh-final copy.GLB", Health::MissingSidecar));
    EXPECT_FALSE(filter.Matches("mesh final copy.glb", Health::Valid));
}

TEST(Wave12EditorUX_MisspelledNegativeFieldsNeverMatchEverything)
{
    for (const auto* text : {"-type:meshh", "-status:old", "-ext:.", "-ext:..png", "-ext:foo/bar", "-types:mesh"})
    {
        const Assets::AssetFilter filter({text});
        EXPECT_TRUE(filter.Error() != nullptr);
        EXPECT_FALSE(filter.Matches("tree.obj", Health::Valid));
        EXPECT_FALSE(filter.MatchesFolder("tree"));
    }
}

TEST(Wave12EditorUX_FieldValidationRunsEvenAfterUnmatchedTerm)
{
    const Assets::AssetFilter filter({"absent type:mesh -status:stalee"});
    ASSERT_TRUE(filter.Error() != nullptr);
    EXPECT_TRUE(std::string_view(filter.Error()).contains("Stale"));
    EXPECT_FALSE(filter.Matches("absent.fbx", Health::Valid));
}

TEST(Wave12EditorUX_MalformedQuotedTermsAreDiagnosed)
{
    for (const auto* text : {R"(-foo"bar)", R"("foo"x)", R"(name:"")", R"(-"unterminated)", "- name:ok", "ext: png"})
    {
        const Assets::AssetFilter filter({text});
        EXPECT_TRUE(filter.Error() != nullptr);
        EXPECT_FALSE(filter.Matches("ok.png", Health::Valid));
    }
}

TEST(Wave12EditorUX_EmbeddedNulIsNotAnInvisibleExclusion)
{
    const std::string_view text("-x\0y", 4);
    const Assets::AssetFilter filter({text});
    EXPECT_TRUE(filter.Error() != nullptr);
    EXPECT_FALSE(filter.Matches("atlas.png", Health::Valid));
}

TEST(Wave12EditorUX_HiddenFileWithNoStemHasNoExtension)
{
    const Assets::AssetFilter filter({"type:texture"});
    EXPECT_FALSE(filter.Matches("Cache/.png", Health::Valid));
    EXPECT_FALSE(filter.Matches("Cache.png\\README", Health::Valid));
    EXPECT_TRUE(filter.Matches("Cache/.hidden.png", Health::Valid));
}

TEST(Wave12EditorUX_SearchBufferFitsMaximumTermCount)
{
    std::string text = "a";
    while (text.size() + 2 < Assets::kAssetSearchCapacity)
    {
        text += " a";
    }
    const Assets::AssetFilter filter({text});
    EXPECT_TRUE(filter.Error() == nullptr);
    EXPECT_TRUE(filter.Matches("a", Health::Valid));
    const std::string tooMany = text + " a";
    EXPECT_TRUE(Assets::AssetFilter({tooMany}).Error() != nullptr);
}

TEST(Wave12EditorUX_TypeChipAndNegativeStatusIntersect)
{
    const auto mask = Assets::AssetKindBit(Assets::AssetKind::Mesh);
    const Assets::AssetFilter filter({R"( -status:"missing sidecar"  name:pine )", mask});
    EXPECT_TRUE(filter.Matches("Pine.fbx", Health::Valid));
    EXPECT_FALSE(filter.Matches("Pine.fbx", Health::MissingSidecar));
    EXPECT_FALSE(filter.Matches("Pine.png", Health::Valid));
    EXPECT_FALSE(filter.MatchesFolder("Pine"));
}

TEST(Wave12EditorUX_WhitespaceFilterShowsFilesAndFolders)
{
    const Assets::AssetFilter filter({" \t\r\n "});
    EXPECT_TRUE(filter.Error() == nullptr);
    EXPECT_TRUE(filter.MatchesFolder("Art"));
    EXPECT_TRUE(filter.Matches("a.scene", Health::ZeroByte));
}

TEST(Wave12EditorUX_MaterialNamesPreserveUnicodeAndInternalSpaces)
{
    EXPECT_TRUE(MaterialNameError("Copper trim.02") == nullptr);
    EXPECT_TRUE(MaterialNameError("\xe5\xa1\x97\xe6\x96\x99 2") == nullptr);
}

TEST(Wave12EditorUX_MaterialStemRejectsPathsOnEitherPlatform)
{
    for (const auto* name : {"../Paint", "A/B", "A\\B", "C:Paint", ".", "..", "Paint:stream"})
    {
        EXPECT_TRUE(MaterialNameError(name) != nullptr);
    }
}

TEST(Wave12EditorUX_MaterialStemRejectsDeviceAliases)
{
    for (const auto* name : {"con", "NUL.mat", "com2", "LPT1.base", "CoNout$", "aux .data"})
    {
        EXPECT_TRUE(MaterialNameError(name) != nullptr);
    }
    EXPECT_TRUE(MaterialNameError("Console") == nullptr);
    EXPECT_TRUE(MaterialNameError("COM10") == nullptr);
}

TEST(Wave12EditorUX_MaterialStemCannotHideLabelOrTrimOnSave)
{
    for (const auto* name : {"", " ", " Paint", "Paint ", "Paint.", "A##B", "A\nB", "A\tB"})
    {
        EXPECT_TRUE(MaterialNameError(name) != nullptr);
    }
    EXPECT_TRUE(MaterialNameError("Paint #2") == nullptr);
}

TEST(Wave12EditorUX_MaterialStemRejectsTruncatedUtf8AndEmbeddedNul)
{
    EXPECT_TRUE(MaterialNameError("Wood\xe2\x82") != nullptr);
    EXPECT_TRUE(MaterialNameError(std::string_view("A\0B", 3)) != nullptr);
}

TEST(Wave12EditorUX_MaterialStemReservesRoomForExtension)
{
    EXPECT_TRUE(MaterialNameError(std::string(248, 'x')) == nullptr);
    EXPECT_TRUE(MaterialNameError(std::string(249, 'x')) != nullptr);
}

TEST(Wave12EditorUX_MaterialSearchIntersectsNameShaderAndPath)
{
    SparkEditor::MaterialDefinition material;
    material.name = "Burnished Copper";
    material.shaderPath = "Shaders/StandardPBR.hlsl";
    material.filePath = "Assets/Props/Lamp.spkmat";
    EXPECT_TRUE(SparkEditor::MatchesMaterialSearch(material, "lamp  COPPER\tpbr"));
    EXPECT_FALSE(SparkEditor::MatchesMaterialSearch(material, "lamp copper unlit"));
    EXPECT_TRUE(SparkEditor::MatchesMaterialSearch(material, " \t\n"));
}

TEST(Wave12EditorUX_MaterialSearchPreservesNonAsciiBytes)
{
    SparkEditor::MaterialDefinition material;
    material.name = "Caf\xc3\xa9 Blue";
    EXPECT_TRUE(SparkEditor::MatchesMaterialSearch(material, "BLUE \xc3\xa9"));
    EXPECT_FALSE(SparkEditor::MatchesMaterialSearch(material, "Blue \xc3\xa8"));
}

TEST(Wave13UI_GalleryYieldsArrowsAndEnterToFocusedControls)
{
    Gallery::GalleryKeyboardContext input;
    input.focused = true;
    EXPECT_TRUE(Gallery::CanNavigateGallery(input));
    input.controlFocused = true;
    EXPECT_FALSE(Gallery::CanNavigateGallery(input));
    input.searching = true;
    input.textInput = true;
    EXPECT_FALSE(Gallery::CanNavigateGallery(input));
    input.controlFocused = false;
    EXPECT_TRUE(Gallery::CanNavigateGallery(input));
    input.popupOpen = true;
    EXPECT_FALSE(Gallery::CanNavigateGallery(input));
}

TEST(Wave12EditorUX_GalleryReservesModifiedKeys)
{
    Gallery::GalleryKeyboardContext input;
    input.focused = true;
    input.modifierHeld = true;
    EXPECT_FALSE(Gallery::CanNavigateGallery(input));
    input.searching = true;
    EXPECT_FALSE(Gallery::CanNavigateGallery(input));
    input.modifierHeld = false;
    EXPECT_TRUE(Gallery::CanNavigateGallery(input));
}

TEST(Wave12EditorUX_GalleryPopupOwnsEnterEvenDuringSearch)
{
    Gallery::GalleryKeyboardContext input;
    input.focused = true;
    input.searching = true;
    input.popupOpen = true;
    EXPECT_FALSE(Gallery::CanNavigateGallery(input));
    input.popupOpen = false;
    input.focused = false;
    EXPECT_FALSE(Gallery::CanNavigateGallery(input));
}

TEST(Wave12EditorUX_GallerySearchKeepsUnmodifiedNavigation)
{
    Gallery::GalleryKeyboardContext input;
    input.focused = true;
    input.itemActive = true;
    EXPECT_FALSE(Gallery::CanNavigateGallery(input));
    input.itemActive = false;
    input.textInput = true;
    EXPECT_FALSE(Gallery::CanNavigateGallery(input));
    input.itemActive = true;
    input.searching = true;
    EXPECT_TRUE(Gallery::CanNavigateGallery(input));
}

TEST(Wave12EditorUX_HomeAndEndSelectWithoutLaunching)
{
    Gallery::GalleryNavigation nav;
    EXPECT_FALSE(nav.Apply(Command::End, 8));
    EXPECT_EQ(nav.selected, 7);
    EXPECT_FALSE(nav.Apply(Command::Home, 8));
    EXPECT_EQ(nav.selected, 0);
    EXPECT_TRUE(nav.Apply(Command::Activate, 8));
}

TEST(Wave12EditorUX_GalleryJumpsOnEmptyResultsNeverActivate)
{
    Gallery::GalleryNavigation nav;
    nav.selected = 2;
    for (const auto command : {Command::Home, Command::End})
    {
        EXPECT_FALSE(nav.Apply(command, 0));
        EXPECT_EQ(nav.selected, -1);
        EXPECT_FALSE(nav.Apply(Command::Activate, 0));
    }
}

TEST(Wave12EditorUX_GalleryEndSaturatesAtRepresentableIndex)
{
    Gallery::GalleryNavigation nav;
    const auto count = (std::numeric_limits<std::size_t>::max)();
    EXPECT_FALSE(nav.Apply(Command::End, count));
    EXPECT_EQ(nav.selected, (std::numeric_limits<int>::max)());
    EXPECT_FALSE(nav.Apply(Command::Down, count));
    EXPECT_EQ(nav.selected, (std::numeric_limits<int>::max)());
}

TEST(Wave12EditorUX_RefreshAfterEndRefusesRetargetedLaunch)
{
    Gallery::GalleryNavigation nav;
    EXPECT_FALSE(nav.Apply(Command::End, 9));
    EXPECT_FALSE(nav.Apply(Command::Activate, 3));
    EXPECT_EQ(nav.selected, 2);
    EXPECT_FALSE(nav.Apply(Command::Home, 3));
    EXPECT_EQ(nav.selected, 0);
}

TEST(Wave12EditorUX_LauncherOmitsEllipsisWhenTooNarrow)
{
    EXPECT_TRUE(Layout::MiddleEllipsis("abcdef", 2.9f, ByteWidth).empty());
    EXPECT_TRUE(Layout::EllipsizePath("A:/x/long", 2.9f, ByteWidth).empty());
    EXPECT_EQ(Layout::MiddleEllipsis("abcdef", 3.0f, ByteWidth), std::string("..."));
    EXPECT_EQ(Layout::EllipsizePath("ab", 2.0f, ByteWidth), std::string("ab"));
}

TEST(Wave12EditorUX_InvalidLayoutWidthNeverCallsMeasure)
{
    int probes = 0;
    const auto measure = [&](std::string_view text)
    {
        ++probes;
        return ByteWidth(text);
    };
    for (float width : {kNaN, kInfinity, -1.0f})
    {
        EXPECT_TRUE(Layout::MiddleEllipsis("Title", width, measure).empty());
        EXPECT_TRUE(Layout::EllipsizePath("P:/Folder/Leaf", width, measure).empty());
        EXPECT_TRUE(Ui::FitTextToWidth("Text", width, measure).empty());
    }
    EXPECT_EQ(probes, 0);
}

TEST(Wave12EditorUX_InvalidFullWidthCannotMasqueradeAsShortText)
{
    for (float width : {-1.0f, kNaN, kInfinity})
    {
        const auto measure = [width](std::string_view text) { return text == "Broken" ? width : ByteWidth(text); };
        EXPECT_TRUE(Ui::FitTextToWidth("Broken", 4.f, measure).empty());
        EXPECT_TRUE(Layout::MiddleEllipsis("Broken", 4.f, measure).empty());
        EXPECT_TRUE(Layout::EllipsizePath("Broken", 4.f, measure).empty());
    }
}

TEST(Wave12EditorUX_TextFitRejectsUnavailableMeasurement)
{
    const std::function<float(std::string_view)> unavailable;
    EXPECT_TRUE(Ui::FitTextToWidth("Fallback", 100.f, unavailable).empty());
    const auto measure = [](std::string_view text) { return text == "..." ? kNaN : ByteWidth(text); };
    EXPECT_TRUE(Ui::FitTextToWidth("Long text", 5.f, measure, Ui::EllipsisPosition::Leading, "...").empty());
    EXPECT_TRUE(Layout::MiddleEllipsis("Long text", 5.f, measure).empty());
}

TEST(Wave12EditorUX_TextFitSkipsInvalidCandidateWidth)
{
    const auto measure = [](std::string_view text) { return text.size() == 6 ? -1.f : ByteWidth(text); };
    EXPECT_EQ(Ui::FitTextToWidth("abcdefg", 5.f, measure, Ui::EllipsisPosition::Leading, "..."), std::string("...fg"));
}

TEST(Wave12EditorUX_LeadingEllipsisPreservesUtf8Leaf)
{
    const std::string text = "folder/\xe5\xa1\x97\xe6\x96\x99";
    EXPECT_EQ(Ui::FitTextToWidth(text, 9.f, ByteWidth, Ui::EllipsisPosition::Leading, "..."),
              std::string("...\xe5\xa1\x97\xe6\x96\x99"));
    EXPECT_EQ(Ui::FitTextToWidth(text, 8.f, ByteWidth, Ui::EllipsisPosition::Leading, "..."),
              std::string("...\xe6\x96\x99"));
}

TEST(Wave12EditorUX_UnmeasurableLeadingBytesDoNotWidenEllipsis)
{
    constexpr std::string_view text = "\x80\x81"
                                      "abcd";
    EXPECT_EQ(Layout::MiddleEllipsis(text, 3.f, ByteWidth), std::string("..."));
    EXPECT_EQ(Ui::FitTextToWidth(text, 3.f, ByteWidth, Ui::EllipsisPosition::Middle, "..."), std::string("..."));
}

TEST(Wave12EditorUX_DisplayDpiUnderflowFallsBackToUnitScale)
{
    EXPECT_EQ(Ui::SdlDpiScale(1.f, std::numeric_limits<float>::denorm_min()), 1.f);
    EXPECT_EQ(Ui::SdlDpiScale(1.f, 144.f), 1.5f);
}

TEST(Wave12EditorUX_DrawableScaleSuppressesSecondDpiFactor)
{
    EXPECT_EQ(Ui::SdlDpiScale(1.01f, 192.f), 2.f);
    EXPECT_EQ(Ui::SdlDpiScale(1.02f, 192.f), 1.f);
    EXPECT_EQ(Ui::SdlDpiScale(kNaN, 120.f), 1.25f);
}

#ifdef SPARK_TEST_HAS_IMGUI
namespace
{
    struct TestUiContext
    {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGuiContext* context = ImGui::CreateContext();

        TestUiContext()
        {
            ImGui::SetCurrentContext(context);
            auto& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.DisplaySize = ImVec2(800.f, 600.f);
            unsigned char* pixels = nullptr;
            int width = 0;
            int height = 0;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
            Ui::Install(context, Ui::GenerateTokens(Ui::BuiltinSeed(Ui::PaletteId::Ember), Ui::Appearance::Dark), 1.f,
                        1.f, false);
        }
        TestUiContext(const TestUiContext&) = delete;
        TestUiContext& operator=(const TestUiContext&) = delete;
        ~TestUiContext()
        {
            ImGui::DestroyContext(context);
            ImGui::SetCurrentContext(previous);
        }
    };

    // No changes to the working directory or global project. Only remove a directory we created.
    struct MaterialWorkspace
    {
        std::filesystem::path root;
        SparkEditor::MaterialEditorPanel panel;

        MaterialWorkspace()
        {
            const auto id = std::chrono::steady_clock::now().time_since_epoch().count();
            root = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                   ("spark-wave12-materials-" + std::to_string(id));
            if (!std::filesystem::create_directory(root))
            {
                throw std::runtime_error("Cannot create material test folder");
            }
            panel.SetTextureRoot(Assets::PathToUtf8(root));
        }
        MaterialWorkspace(const MaterialWorkspace&) = delete;
        MaterialWorkspace& operator=(const MaterialWorkspace&) = delete;
        ~MaterialWorkspace()
        {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        }

        std::filesystem::path File(const char* leaf) const { return root / "Materials" / leaf; }
    };
} // namespace

TEST(Wave13UI_GallerySearchRoutesRealKeyboardEventsOnce)
{
    TestUiContext context;
    auto& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigMacOSXBehaviors = false;
    Gallery::GalleryNavigation navigation;
    std::array<char, 64> filter{};
    int activations = 0;

    const auto frame = [&]
    {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize(ImVec2(540.f, 300.f));
        ImGui::Begin("##GalleryKeyboard", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings);
        const auto search = Gallery::GallerySearch("##TemplateSearch", filter, navigation, "Search templates");
        // The template grid restores a visible selection after filtering, even on the clear frame.
        if (navigation.selected < 0)
        {
            navigation.selected = 0;
        }
        if (Gallery::GalleryKeyboard(navigation, 4, search))
        {
            ++activations;
        }
        ImGui::Button("Next control");
        ImGui::End();
        ImGui::EndFrame();
        return search;
    };
    const auto press = [&](ImGuiKey key)
    {
        io.AddKeyEvent(key, true);
        const auto down = frame();
        io.AddKeyEvent(key, false);
        frame();
        return down;
    };
    const auto focusSearch = [&]
    {
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        frame();
        press(ImGuiKey_F);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame();
        return frame().active;
    };

    frame();
    ASSERT_TRUE(focusSearch());
    io.AddInputCharactersUTF8("dock");
    frame();
    ASSERT_EQ(std::string(filter.data()), std::string("dock"));
    EXPECT_TRUE(press(ImGuiKey_DownArrow).history == ImGuiKey_DownArrow);
    EXPECT_EQ(navigation.selected, 1);
    ASSERT_TRUE(frame().active);
    press(ImGuiKey_DownArrow);
    EXPECT_EQ(navigation.selected, 2);
    EXPECT_TRUE(press(ImGuiKey_UpArrow).history == ImGuiKey_UpArrow);
    EXPECT_EQ(navigation.selected, 1);
    press(ImGuiKey_Home);
    EXPECT_EQ(navigation.selected, 1);
    press(ImGuiKey_End);
    EXPECT_EQ(navigation.selected, 1);
    ASSERT_TRUE(frame().active);

    // Tab reaches the real clear icon. Its Enter must not also open a project or request project-name focus.
    press(ImGuiKey_Tab);
    ASSERT_FALSE(frame().active);
    const auto cleared = press(ImGuiKey_Enter);
    EXPECT_TRUE(cleared.cleared);
    EXPECT_FALSE(cleared.submitted);
    EXPECT_EQ(filter.front(), '\0');
    EXPECT_EQ(activations, 0);

    ASSERT_TRUE(focusSearch());
    io.AddInputCharactersUTF8("range");
    frame();
    press(ImGuiKey_DownArrow);
    ASSERT_TRUE(frame().active);
    const auto submit = press(ImGuiKey_Enter);
    EXPECT_TRUE(submit.submitted);
    EXPECT_FALSE(submit.cleared);
    EXPECT_EQ(activations, 1);
    EXPECT_EQ(navigation.selected, 1);
    EXPECT_EQ(std::string(filter.data()), std::string("range"));
}

TEST(Wave12EditorUX_ActiveFrameDefersScaleAndTokensTogether)
{
    TestUiContext context;
    const auto light = Ui::GenerateTokens(Ui::BuiltinSeed(Ui::PaletteId::Ember), Ui::Appearance::Light);
    ImGui::NewFrame();
    Ui::RequestScale(1.5f, 1.f);
    EXPECT_FALSE(Ui::SetTokens(light));
    EXPECT_FALSE(Ui::BeginFrameScale());
    EXPECT_EQ(Ui::Scale(), 1.f);
    EXPECT_TRUE(Ui::ActiveTokens().appearance == Ui::Appearance::Dark);
    ImGui::EndFrame();
    EXPECT_TRUE(Ui::BeginFrameScale());
    EXPECT_EQ(Ui::Scale(), 1.5f);
    EXPECT_TRUE(Ui::ActiveTokens().appearance == Ui::Appearance::Light);
    EXPECT_FALSE(Ui::BeginFrameScale());
}

TEST(Wave12EditorUX_LastPendingScaleKeepsOtherFactor)
{
    TestUiContext context;
    ImGui::NewFrame();
    Ui::RequestDpiScale(1.25f);
    EXPECT_FALSE(Ui::BeginFrameScale());
    Ui::RequestUserScale(1.5f);
    Ui::RequestDpiScale(2.f);
    EXPECT_FALSE(Ui::BeginFrameScale());
    ImGui::EndFrame();
    ASSERT_TRUE(Ui::BeginFrameScale());
    EXPECT_EQ(Ui::DpiScale(), 2.f);
    EXPECT_EQ(Ui::UserScale(), 1.5f);
    EXPECT_EQ(Ui::Px(64.f), 192.f);
}

TEST(Wave12EditorUX_ExtremeDpiKeepsFontFactorsBounded)
{
    TestUiContext context;
    for (const float factor : {std::numeric_limits<float>::denorm_min(), (std::numeric_limits<float>::max)()})
    {
        Ui::RequestScale(factor, 1.f);
        ASSERT_TRUE(Ui::BeginFrameScale());
        const auto& style = ImGui::GetStyle();
        EXPECT_TRUE(std::isfinite(style.FontScaleMain) && style.FontScaleMain > 0.f);
        EXPECT_TRUE(style.FontScaleDpi >= 0.75f && style.FontScaleDpi <= 3.f);
        EXPECT_NEAR(style.FontScaleMain * style.FontScaleDpi, Ui::Scale(), 0.0001f);
    }
}

TEST(Wave12EditorUX_DpiClampingPreservesCompensatingUserScale)
{
    TestUiContext context;
    Ui::RequestScale(8.f, 0.25f);
    ASSERT_TRUE(Ui::BeginFrameScale());
    EXPECT_EQ(Ui::DpiScale(), 8.f);
    EXPECT_EQ(Ui::Scale(), 2.f);
    const auto& style = ImGui::GetStyle();
    EXPECT_NEAR(style.FontScaleMain * style.FontScaleDpi, 2.f, 0.0001f);
    EXPECT_EQ(Ui::Px(64.f), 128.f);
}

TEST(Wave12EditorUX_InvalidDraftLeavesPreviousSelectionSaveable)
{
    MaterialWorkspace workspace;
    auto& panel = workspace.panel;
    ASSERT_TRUE(panel.CreateMaterial("Original", "Shaders/Test.hlsl"));
    EXPECT_FALSE(panel.CreateMaterial("../Bad", "Shaders/Test.hlsl"));
    ASSERT_TRUE(panel.SaveMaterial());
    EXPECT_TRUE(std::filesystem::is_regular_file(workspace.File("Original.spkmat")));
    EXPECT_FALSE(std::filesystem::exists(workspace.root / "Bad.spkmat"));
    EXPECT_FALSE(panel.IsModified());
}

TEST(Wave12EditorUX_NewMaterialKeepsAnotherAuthorsFile)
{
    MaterialWorkspace workspace;
    auto& panel = workspace.panel;
    ASSERT_TRUE(panel.CreateMaterial("Glass", "Shaders/Test.hlsl"));
    ASSERT_TRUE(std::filesystem::create_directory(workspace.root / "Materials"));
    const auto path = workspace.File("Glass.spkmat");
    std::ofstream(path) << "existing";
    EXPECT_FALSE(panel.SaveMaterial());
    EXPECT_TRUE(panel.HasUnsavedChanges());
    EXPECT_TRUE(panel.IsModified());
    std::ifstream file(path);
    std::string content;
    std::getline(file, content);
    EXPECT_EQ(content, std::string("existing"));
}

TEST(Wave12EditorUX_CompetingFirstSavesKeepOneCompleteDraftAndAllowRetry)
{
    MaterialWorkspace workspace;
    SparkEditor::MaterialEditorPanel other;
    other.SetTextureRoot(Assets::PathToUtf8(workspace.root));
    // Both editors choose the same absent path before either publishes. This also runs
    // on a linkless volume when the test's temporary directory is on exFAT or FAT32.
    ASSERT_TRUE(workspace.panel.CreateMaterial("Copper", "Shaders/First.hlsl"));
    ASSERT_TRUE(other.CreateMaterial("Copper", "Shaders/Second.hlsl"));
    const auto path = workspace.File("Copper.spkmat");
    const auto checkPublished = [&](const char* shader)
    {
        std::ifstream input(path, std::ios::binary);
        ASSERT_TRUE(input.is_open());
        const std::string bytes{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        SparkEditor::MaterialDefinition decoded;
        ASSERT_TRUE(SparkEditor::ParseMaterialText(bytes, decoded));
        EXPECT_EQ(decoded.name, std::string("Copper"));
        EXPECT_EQ(decoded.shaderPath, std::string(shader));
        for (const auto& entry : std::filesystem::directory_iterator(path.parent_path()))
        {
            EXPECT_TRUE(entry.path() == path);
        }
    };
    ASSERT_TRUE(workspace.panel.SaveMaterial());
    EXPECT_FALSE(other.SaveMaterial());
    EXPECT_TRUE(other.HasUnsavedChanges());
    checkPublished("Shaders/First.hlsl");
    ASSERT_TRUE(std::filesystem::remove(path));
    ASSERT_TRUE(other.SaveMaterial());
    EXPECT_FALSE(other.HasUnsavedChanges());
    checkPublished("Shaders/Second.hlsl");
}

TEST(Wave12EditorUX_NewDraftSkipsExistingDiskName)
{
    MaterialWorkspace workspace;
    ASSERT_TRUE(std::filesystem::create_directory(workspace.root / "Materials"));
    std::ofstream(workspace.File("Steel.spkmat")) << "existing";
    ASSERT_TRUE(workspace.panel.CreateMaterial("Steel", "Shaders/Test.hlsl"));
    ASSERT_TRUE(workspace.panel.SaveMaterial());
    EXPECT_TRUE(std::filesystem::is_regular_file(workspace.File("Steel (2).spkmat")));
    EXPECT_EQ(std::filesystem::file_size(workspace.File("Steel.spkmat")), std::uintmax_t{8});
}

TEST(Wave12EditorUX_SaveOneDraftRetainsOtherDirtyRows)
{
    MaterialWorkspace workspace;
    auto& panel = workspace.panel;
    ASSERT_TRUE(panel.CreateMaterial("Bronze", "Shaders/A.hlsl"));
    ASSERT_TRUE(panel.CreateMaterial("BRONZE", "Shaders/B.hlsl"));
    ASSERT_TRUE(panel.SaveMaterial());
    EXPECT_TRUE(std::filesystem::is_regular_file(workspace.File("BRONZE (2).spkmat")));
    EXPECT_TRUE(panel.IsModified());
    EXPECT_TRUE(panel.HasUnsavedChanges());
    const auto first = Assets::PathToUtf8(workspace.File("Bronze.spkmat"));
    panel.OpenMaterial(first);
    ASSERT_TRUE(panel.SaveMaterial());
    EXPECT_TRUE(std::filesystem::is_regular_file(workspace.File("Bronze.spkmat")));
    EXPECT_FALSE(panel.HasUnsavedChanges());
    EXPECT_FALSE(panel.IsModified());
}

TEST(Wave12EditorUX_SaveShortcutTargetsOnlyTheSelectedDirtyRow)
{
    MaterialWorkspace workspace;
    auto& panel = workspace.panel;
    EXPECT_FALSE(panel.CanSaveSelection());
    ASSERT_TRUE(panel.CreateMaterial("Lead", "Shaders/A.hlsl"));
    ASSERT_TRUE(panel.CreateMaterial("Zinc", "Shaders/B.hlsl"));
    EXPECT_TRUE(panel.CanSaveSelection());
    ASSERT_TRUE(panel.HandleEvent("SaveMaterial", nullptr));
    EXPECT_FALSE(panel.CanSaveSelection());
    EXPECT_TRUE(panel.IsModified());
    panel.OpenMaterial(Assets::PathToUtf8(workspace.File("Lead.spkmat")));
    EXPECT_TRUE(panel.CanSaveSelection());
    ASSERT_TRUE(panel.SaveMaterial());
    EXPECT_FALSE(panel.IsModified());
    EXPECT_FALSE(panel.CanSaveSelection());
}

TEST(Wave12EditorUX_RemoveEarlierRowKeepsCurrentDraftSelected)
{
    MaterialWorkspace workspace;
    auto& panel = workspace.panel;
    ASSERT_TRUE(panel.CreateMaterial("First", "Shaders/A.hlsl"));
    ASSERT_TRUE(panel.SaveMaterial());
    ASSERT_TRUE(panel.CreateMaterial("Second", "Shaders/B.hlsl"));
    ASSERT_TRUE(panel.CreateMaterial("Third", "Shaders/C.hlsl"));
    auto removed = Assets::PathToUtf8(workspace.File("First.spkmat"));
    ASSERT_TRUE(panel.HandleEvent("AssetDeleted", &removed));
    ASSERT_TRUE(panel.SaveMaterial());
    EXPECT_TRUE(std::filesystem::exists(workspace.File("Third.spkmat")));
    EXPECT_FALSE(std::filesystem::exists(workspace.File("Second.spkmat")));
    EXPECT_TRUE(panel.IsModified());
}

TEST(Wave12EditorUX_ProjectChangeRefusesStaleDraft)
{
    MaterialWorkspace first;
    MaterialWorkspace second;
    ASSERT_TRUE(first.panel.CreateMaterial("Stale", "Shaders/Test.hlsl"));
    first.panel.SetTextureRoot(Assets::PathToUtf8(second.root));
    EXPECT_FALSE(first.panel.SaveMaterial());
    EXPECT_FALSE(std::filesystem::exists(first.File("Stale.spkmat")));
    EXPECT_FALSE(std::filesystem::exists(second.File("Stale.spkmat")));
    EXPECT_TRUE(first.panel.HasUnsavedChanges());
}

TEST(Wave12EditorUX_ExternalRemovalRetainsDirtyMaterial)
{
    MaterialWorkspace workspace;
    auto& panel = workspace.panel;
    ASSERT_TRUE(panel.CreateMaterial("Marble", "Shaders/Test.hlsl"));
    auto path = Assets::PathToUtf8(workspace.File("Marble.spkmat"));
    ASSERT_TRUE(panel.HandleEvent("AssetDeleted", &path));
    EXPECT_TRUE(panel.IsModified());
    EXPECT_TRUE(panel.HasUnsavedChanges());
    ASSERT_TRUE(panel.SaveMaterial());
    EXPECT_TRUE(std::filesystem::exists(workspace.File("Marble.spkmat")));
}

TEST(Wave12EditorUX_ClosedProjectKeepsDraftUntilReopened)
{
    MaterialWorkspace workspace;
    auto& panel = workspace.panel;
    ASSERT_TRUE(panel.CreateMaterial("Held", "Shaders/Test.hlsl"));
    panel.SetTextureRoot({});
    EXPECT_FALSE(panel.SaveMaterial());
    EXPECT_FALSE(std::filesystem::exists(workspace.File("Held.spkmat")));
    EXPECT_TRUE(panel.IsModified());
    panel.SetTextureRoot(Assets::PathToUtf8(workspace.root));
    ASSERT_TRUE(panel.SaveMaterial());
    EXPECT_TRUE(std::filesystem::is_regular_file(workspace.File("Held.spkmat")));
}

TEST(Wave12EditorUX_FailedFirstPublishCleansStagingAndRetries)
{
    MaterialWorkspace workspace;
    const auto path = workspace.File("Oak.spkmat");
    ASSERT_TRUE(workspace.panel.CreateMaterial("Oak", "Shaders/Test.hlsl"));
    ASSERT_TRUE(std::filesystem::create_directories(path));
    EXPECT_FALSE(workspace.panel.SaveMaterial());
    EXPECT_TRUE(workspace.panel.IsModified());
    ASSERT_TRUE(std::filesystem::remove(path));
    EXPECT_TRUE(std::filesystem::is_empty(path.parent_path()));
    ASSERT_TRUE(workspace.panel.SaveMaterial());
    EXPECT_TRUE(std::filesystem::is_regular_file(path));
    EXPECT_FALSE(workspace.panel.IsModified());
}

TEST(Wave12EditorUX_RepeatedSaveUsesSameFileAfterFirstPublish)
{
    MaterialWorkspace workspace;
    ASSERT_TRUE(workspace.panel.CreateMaterial("Ash", "Shaders/Test.hlsl"));
    ASSERT_TRUE(workspace.panel.SaveMaterial());
    const auto bytes = std::filesystem::file_size(workspace.File("Ash.spkmat"));
    ASSERT_TRUE(workspace.panel.SaveMaterial());
    EXPECT_EQ(std::filesystem::file_size(workspace.File("Ash.spkmat")), bytes);
    EXPECT_FALSE(std::filesystem::exists(workspace.File("Ash (2).spkmat")));
    EXPECT_FALSE(workspace.panel.IsModified());
}
#endif
