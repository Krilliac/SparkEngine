/**
 * @file UndoRedoManager.cpp
 * @brief Implementation of the undo/redo command history manager
 * @author Spark Engine Team
 * @date 2025
 */

#include "UndoRedoManager.h"
#include "Utils/LogMacros.h"
#include "Utils/Validate.h"
#include <algorithm>
#include <cstdio>

namespace SparkEditor
{
    namespace
    {
        thread_local int g_dispatchDepth = 0;

        struct DispatchScope final
        {
            explicit DispatchScope(bool& dispatching) : active(dispatching)
            {
                active = true;
                ++g_dispatchDepth;
            }
            ~DispatchScope()
            {
                --g_dispatchDepth;
                active = false;
            }
            bool& active;
        };

        // Allocate before calling user code. Moving a unique_ptr into the reserved slot cannot throw.
        void PreparePush(std::vector<std::unique_ptr<EditorCommand>>& stack)
        {
            if (stack.size() == stack.capacity())
            {
                stack.reserve(stack.size() * 2 + 1);
            }
        }
    } // namespace

    UndoRedoManager& UndoRedoManager::GetInstance()
    {
        static UndoRedoManager instance;
        return instance;
    }

    UndoRedoManager::UndoRedoManager() = default;

    void UndoRedoManager::ExecuteCommand(std::unique_ptr<EditorCommand> command)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        if (!command || m_dispatching)
        {
            return;
        }

        auto& stack = m_transactionActive ? m_activeTransactionCommands : m_undoStack;
        const bool atTransientBarrier = m_transientSessionActive && m_undoStack.size() == m_transientUndoCheckpoint;
        const bool atSavedBarrier = m_savedStateReachable && m_undoStack.size() == m_savedUndoIndex;
        const bool savedInRedo = m_savedStateReachable && m_savedUndoIndex > m_undoStack.size();
        const bool allowMerge = m_transactionActive || (!atTransientBarrier && !atSavedBarrier);
        try
        {
            DispatchScope scope(m_dispatching);
            if (command->IsNoOp())
            {
                return;
            }
            SPARK_LOG_DEBUG(Spark::LogCategory::Editor, "Executing command: '%s'", command->GetDescription().c_str());
            PreparePush(stack);
            command->Execute();

            // Merge only a successful edit. A failed drag must not change what a later redo will replay.
            bool merged = false;
            if (allowMerge && !stack.empty())
            {
                try
                {
                    merged = stack.back()->MergeWith(command.get());
                }
                catch (...)
                {
                    // Coalescing is optional. The edit has already succeeded and must remain undoable.
                    merged = false;
                }
            }
            if (!merged)
            {
                stack.push_back(std::move(command));
            }
        }
        catch (const Detail::IncompleteGroupReplay&)
        {
            InvalidateAfterFailedReplay();
            throw;
        }
        if (m_transactionActive)
        {
            return;
        }

        // Only a successful branch invalidates a saved snapshot in the old redo tail.
        if (savedInRedo)
        {
            m_savedStateReachable = false;
        }
        ++m_editSequence;
        m_redoStack.clear();
        if (!m_transientSessionActive)
        {
            TrimUndoStack();
        }
        NotifyStackChanged();
    }

    bool UndoRedoManager::Undo()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        SPARK_WARN_IF(Spark::LogCategory::Editor, m_undoStack.empty(), "Undo called on empty undo stack");
        if (!CanUndo())
        {
            return false;
        }

        try
        {
            DispatchScope scope(m_dispatching);
            PreparePush(m_redoStack);
            SPARK_LOG_DEBUG(Spark::LogCategory::Editor, "Undoing command: '%s' (stack depth: %zu)",
                            m_undoStack.back()->GetDescription().c_str(), m_undoStack.size());
            m_undoStack.back()->Undo();
            m_redoStack.push_back(std::move(m_undoStack.back()));
            m_undoStack.pop_back();
        }
        catch (const Detail::IncompleteGroupReplay&)
        {
            InvalidateAfterFailedReplay();
            throw;
        }
        ++m_editSequence;

        NotifyStackChanged();
        return true;
    }

    bool UndoRedoManager::Redo()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        SPARK_WARN_IF(Spark::LogCategory::Editor, m_redoStack.empty(), "Redo called on empty redo stack");
        if (!CanRedo())
        {
            return false;
        }

        try
        {
            DispatchScope scope(m_dispatching);
            PreparePush(m_undoStack);
            m_redoStack.back()->Execute();
            m_undoStack.push_back(std::move(m_redoStack.back()));
            m_redoStack.pop_back();
        }
        catch (const Detail::IncompleteGroupReplay&)
        {
            InvalidateAfterFailedReplay();
            throw;
        }
        if (!m_transientSessionActive)
        {
            TrimUndoStack();
        }
        ++m_editSequence;

        NotifyStackChanged();
        return true;
    }

    void UndoRedoManager::UndoToIndex(size_t targetIndex)
    {
        if (targetIndex > m_undoStack.size() + m_redoStack.size())
        {
            return;
        }

        // Front eviction can keep the depth constant during Redo. Count the requested
        // steps in the original timeline so navigation never overshoots the chosen row.
        const auto current = m_undoStack.size();
        for (auto index = current; index > targetIndex; --index)
        {
            if (!Undo())
            {
                break;
            }
        }
        for (auto index = current; index < targetIndex; ++index)
        {
            if (!CanRedo() || !Redo())
            {
                break;
            }
        }
    }

    bool UndoRedoManager::CanUndo() const
    {
        return !m_dispatching && !m_transactionActive && !m_undoStack.empty() &&
               (!m_transientSessionActive || m_undoStack.size() > m_transientUndoCheckpoint);
    }

    bool UndoRedoManager::CanRedo() const
    {
        return !m_dispatching && !m_transactionActive && !m_redoStack.empty();
    }

    std::string UndoRedoManager::GetUndoDescription() const
    {
        if (!CanUndo())
        {
            return "";
        }
        return m_undoStack.back()->GetDescription();
    }

    std::string UndoRedoManager::GetRedoDescription() const
    {
        if (!CanRedo())
        {
            return "";
        }
        return m_redoStack.back()->GetDescription();
    }

    const std::vector<std::unique_ptr<EditorCommand>>& UndoRedoManager::GetUndoStack() const
    {
        return m_undoStack;
    }

    const std::vector<std::unique_ptr<EditorCommand>>& UndoRedoManager::GetRedoStack() const
    {
        return m_redoStack;
    }

    size_t UndoRedoManager::GetCurrentIndex() const
    {
        return m_undoStack.size();
    }

    void UndoRedoManager::Clear()
    {
        if (m_dispatching)
        {
            return;
        }
        const bool wasDirty = HasUnsavedChanges();
        m_undoStack.clear();
        m_redoStack.clear();
        m_transientSavedRedoStack.clear();
        m_transientUndoCheckpoint = 0;
        m_transientSessionActive = false;
        m_transactionActive = false;
        m_activeTransactionCommands.clear();
        m_transactionDescription.clear();
        // Clearing the history does not revert in-memory document edits: if the
        // document had unsaved changes before Clear(), keep it dirty until MarkSaved().
        // If it was clean at the moment of Clear(), the empty stack (index 0) is clean.
        m_savedStateReachable = !wasDirty;
        m_savedUndoIndex = 0;
        NotifyStackChanged();
    }

    bool UndoRedoManager::BeginTransientSession()
    {
        if (m_dispatching || m_transientSessionActive || m_transactionActive)
        {
            return false;
        }

        m_transientSessionActive = true;
        m_transientUndoCheckpoint = m_undoStack.size();
        m_transientEditSequence = m_editSequence;
        m_transientSavedStateReachable = m_savedStateReachable;
        m_transientSavedUndoIndex = m_savedUndoIndex;
        m_transientSavedRedoStack = std::move(m_redoStack);
        // The original redo tail is hidden. Its save point cannot be reached by a transient edit
        // at the same depth. Rollback restores the saved metadata along with the original commands.
        if (m_savedUndoIndex > m_transientUndoCheckpoint)
        {
            m_savedStateReachable = false;
        }
        NotifyStackChanged();
        return true;
    }

    bool UndoRedoManager::RollbackTransientSession()
    {
        if (m_dispatching || !m_transientSessionActive)
        {
            return false;
        }
        if (m_transactionActive)
        {
            CancelTransaction();
        }

        if (m_undoStack.size() > m_transientUndoCheckpoint)
        {
            m_undoStack.erase(m_undoStack.begin() + static_cast<std::ptrdiff_t>(m_transientUndoCheckpoint),
                              m_undoStack.end());
        }
        m_redoStack = std::move(m_transientSavedRedoStack);
        m_editSequence = m_transientEditSequence;
        m_savedStateReachable = m_transientSavedStateReachable;
        m_savedUndoIndex = m_transientSavedUndoIndex;
        m_transientSessionActive = false;
        TrimUndoStack();
        NotifyStackChanged();
        return true;
    }

    bool UndoRedoManager::CommitTransientSession()
    {
        if (m_dispatching || !m_transientSessionActive)
        {
            return false;
        }
        if (m_transactionActive)
        {
            CancelTransaction();
        }

        m_transientSavedRedoStack.clear();
        m_transientSessionActive = false;
        TrimUndoStack();
        NotifyStackChanged();
        return true;
    }

    bool UndoRedoManager::BeginTransaction(const std::string& description)
    {
        if (m_dispatching || m_transactionActive)
        {
            return false;
        }
        m_transactionDescription = description.empty() ? "Transaction" : description;
        m_transactionActive = true;
        m_activeTransactionCommands.clear();
        return true;
    }

    bool UndoRedoManager::CommitTransaction()
    {
        if (m_dispatching || !m_transactionActive)
        {
            return false;
        }
        // Allocate before moving any edits out of the transaction. A merged drag may
        // have returned to its starting point, so omit those edits from the group.
        std::unique_ptr<CompositeCommand> composite;
        {
            DispatchScope scope(m_dispatching);
            std::erase_if(m_activeTransactionCommands,
                          [](const auto& command)
                          {
                              try
                              {
                                  return command->IsNoOp();
                              }
                              catch (...)
                              {
                                  return false; // Keep the edit when its no-op check cannot decide.
                              }
                          });
            if (m_activeTransactionCommands.empty())
            {
                m_transactionDescription.clear();
                m_transactionActive = false;
                return false;
            }
            PreparePush(m_undoStack);
            composite = std::make_unique<CompositeCommand>(std::move(m_transactionDescription),
                                                           std::move(m_activeTransactionCommands));
            m_transactionActive = false;
        }

        if (m_savedStateReachable && m_savedUndoIndex > m_undoStack.size())
        {
            m_savedStateReachable = false;
        }

        m_undoStack.push_back(std::move(composite));
        ++m_editSequence;
        m_redoStack.clear();

        if (!m_transientSessionActive)
        {
            TrimUndoStack();
        }
        NotifyStackChanged();
        return true;
    }

    bool UndoRedoManager::CancelTransaction()
    {
        if (m_dispatching || !m_transactionActive)
        {
            return false;
        }
        try
        {
            DispatchScope scope(m_dispatching);
            while (!m_activeTransactionCommands.empty())
            {
                // A retry after an exception must not undo already-reverted commands twice.
                m_activeTransactionCommands.back()->Undo();
                m_activeTransactionCommands.pop_back();
            }
        }
        catch (const Detail::IncompleteGroupReplay&)
        {
            InvalidateAfterFailedReplay();
            throw;
        }
        m_transactionActive = false;
        m_transactionDescription.clear();
        return true;
    }

    void UndoRedoManager::MarkSaved()
    {
        if (m_dispatching)
        {
            return;
        }
        if (m_transactionActive && !m_activeTransactionCommands.empty())
        {
            m_savedStateReachable = false;
            return;
        }
        m_savedStateReachable = true;
        m_savedUndoIndex = m_undoStack.size();
    }

    bool UndoRedoManager::HasUnsavedChanges() const
    {
        return (m_transactionActive && !m_activeTransactionCommands.empty()) || !m_savedStateReachable ||
               m_undoStack.size() != m_savedUndoIndex;
    }

    void UndoRedoManager::SetMaxStackDepth(size_t depth)
    {
        if (m_dispatching)
        {
            return;
        }
        m_maxStackDepth = depth;
        if (!m_transientSessionActive)
        {
            TrimUndoStack();
        }
    }

    void UndoRedoManager::SetOnStackChanged(std::function<void()> callback)
    {
        m_onStackChanged = callback ? std::make_shared<std::function<void()>>(std::move(callback)) : nullptr;
    }

    void UndoRedoManager::InvalidateAfterFailedReplay() noexcept
    {
        m_savedStateReachable = false;
        ++m_editSequence;
        try
        {
            NotifyStackChanged();
        }
        catch (...)
        {
            // Keep the replay failure visible to the caller even if an observer also fails.
            std::fputs("Undo stack observer failed during incomplete replay.\n", stderr);
        }
    }

    void UndoRedoManager::NotifyStackChanged()
    {
        if (const auto callback = m_onStackChanged)
        {
            (*callback)();
        }
    }

    void UndoRedoManager::TrimUndoStack()
    {
        while (m_undoStack.size() > m_maxStackDepth)
        {
            m_undoStack.erase(m_undoStack.begin());
            if (m_savedStateReachable)
            {
                if (m_savedUndoIndex == 0)
                {
                    m_savedStateReachable = false;
                }
                else
                {
                    --m_savedUndoIndex;
                }
            }
        }
    }

    bool UndoRedoManager::IsDispatchingCommand()
    {
        return g_dispatchDepth > 0;
    }

    void UndoRedoManager::WarnIfMutationBypassesDispatch(const char* operation)
    {
        if (!IsDispatchingCommand())
        {
            SPARK_LOG_WARN(Spark::LogCategory::Editor,
                           "Editor mutation bypassed UndoRedoManager dispatch at '%s'. Wrap this in an EditorCommand.",
                           operation ? operation : "unknown");
        }
    }

} // namespace SparkEditor
