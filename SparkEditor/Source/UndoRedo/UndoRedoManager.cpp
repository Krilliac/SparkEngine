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

namespace SparkEditor
{
    namespace
    {
        thread_local int g_dispatchDepth = 0;

        struct DispatchScope final
        {
            DispatchScope() { ++g_dispatchDepth; }
            ~DispatchScope() { --g_dispatchDepth; }
        };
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
        if (!command || command->IsNoOp())
        {
            return;
        }

        if (m_transactionActive)
        {
            if (!m_activeTransactionCommands.empty() && m_activeTransactionCommands.back()->MergeWith(command.get()))
            {
                DispatchScope dispatchScope;
                command->Execute();
                return;
            }
            {
                DispatchScope dispatchScope;
                command->Execute();
            }
            m_activeTransactionCommands.push_back(std::move(command));
            return;
        }

        // Never coalesce across a transient checkpoint or a MarkSaved() boundary:
        // an edit after Save must record a distinct undo step so Undo returns
        // cleanly to the saved state.
        const bool atTransientBarrier = m_transientSessionActive && m_undoStack.size() == m_transientUndoCheckpoint;
        const bool atSavedBarrier = m_savedStateReachable && m_undoStack.size() == m_savedUndoIndex;

        // Executing any new command truncates the redo tail. If the saved snapshot
        // lived in that redo tail (m_savedUndoIndex > m_undoStack.size()), it is
        // now permanently unreachable until the next MarkSaved().
        if (m_savedStateReachable && m_savedUndoIndex > m_undoStack.size())
        {
            m_savedStateReachable = false;
        }

        // Try to merge with the last command (e.g., continuous transform drags)
        if (!atTransientBarrier && !atSavedBarrier && !m_undoStack.empty() &&
            m_undoStack.back()->MergeWith(command.get()))
        {
            DispatchScope dispatchScope;
            command->Execute();
            m_redoStack.clear();
            ++m_editSequence;
            NotifyStackChanged();
            return;
        }

        SPARK_LOG_DEBUG(Spark::LogCategory::Editor, "Executing command: '%s'", command->GetDescription().c_str());
        // Execute the command
        DispatchScope dispatchScope;
        command->Execute();

        // Push onto undo stack
        m_undoStack.push_back(std::move(command));
        ++m_editSequence;

        // Clear redo stack since we branched history
        m_redoStack.clear();

        // Trim if over capacity
        // Trimming from the front would invalidate the play-mode checkpoint.
        if (!m_transientSessionActive)
            TrimUndoStack();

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

        auto command = std::move(m_undoStack.back());
        m_undoStack.pop_back();
        SPARK_LOG_DEBUG(Spark::LogCategory::Editor, "Undoing command: '%s' (stack depth: %zu)",
                        command->GetDescription().c_str(), m_undoStack.size());
        DispatchScope dispatchScope;
        command->Undo();

        m_redoStack.push_back(std::move(command));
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

        auto command = std::move(m_redoStack.back());
        m_redoStack.pop_back();

        DispatchScope dispatchScope;
        command->Execute();

        m_undoStack.push_back(std::move(command));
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

        while (m_undoStack.size() > targetIndex)
        {
            if (!Undo())
                break;
        }

        while (m_undoStack.size() < targetIndex && CanRedo())
        {
            if (!Redo())
                break;
        }
    }

    bool UndoRedoManager::CanUndo() const
    {
        return !m_transactionActive && !m_undoStack.empty() &&
               (!m_transientSessionActive || m_undoStack.size() > m_transientUndoCheckpoint);
    }

    bool UndoRedoManager::CanRedo() const
    {
        return !m_transactionActive && !m_redoStack.empty();
    }

    std::string UndoRedoManager::GetUndoDescription() const
    {
        if (m_undoStack.empty())
        {
            return "";
        }
        return m_undoStack.back()->GetDescription();
    }

    std::string UndoRedoManager::GetRedoDescription() const
    {
        if (m_redoStack.empty())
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
        if (m_transientSessionActive || m_transactionActive)
        {
            return false;
        }

        m_transientSessionActive = true;
        m_transientUndoCheckpoint = m_undoStack.size();
        m_transientEditSequence = m_editSequence;
        m_transientSavedStateReachable = m_savedStateReachable;
        m_transientSavedUndoIndex = m_savedUndoIndex;
        m_transientSavedRedoStack = std::move(m_redoStack);
        NotifyStackChanged();
        return true;
    }

    bool UndoRedoManager::RollbackTransientSession()
    {
        if (!m_transientSessionActive)
        {
            return false;
        }
        if (m_transactionActive)
        {
            CancelTransaction();
        }

        if (m_undoStack.size() > m_transientUndoCheckpoint)
            m_undoStack.erase(m_undoStack.begin() + static_cast<std::ptrdiff_t>(m_transientUndoCheckpoint),
                              m_undoStack.end());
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
        if (!m_transientSessionActive)
        {
            return false;
        }
        if (m_transactionActive)
        {
            CancelTransaction();
        }

        if (m_savedStateReachable && m_savedUndoIndex > m_undoStack.size())
        {
            m_savedStateReachable = false;
        }
        m_transientSavedRedoStack.clear();
        m_transientSessionActive = false;
        TrimUndoStack();
        NotifyStackChanged();
        return true;
    }

    bool UndoRedoManager::BeginTransaction(const std::string& description)
    {
        if (m_transactionActive)
        {
            return false;
        }
        m_transactionActive = true;
        m_transactionDescription = description.empty() ? "Transaction" : description;
        m_activeTransactionCommands.clear();
        return true;
    }

    bool UndoRedoManager::CommitTransaction()
    {
        if (!m_transactionActive)
        {
            return false;
        }
        m_transactionActive = false;
        std::string description = std::move(m_transactionDescription);
        m_transactionDescription.clear();

        if (m_activeTransactionCommands.empty())
        {
            return false;
        }

        auto composite = std::make_unique<CompositeCommand>(description);
        for (auto& sub : m_activeTransactionCommands)
        {
            composite->AddCommand(std::move(sub));
        }
        m_activeTransactionCommands.clear();

        if (composite->IsNoOp())
        {
            return false;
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
        if (!m_transactionActive)
        {
            return false;
        }
        m_transactionActive = false;
        m_transactionDescription.clear();

        DispatchScope dispatchScope;
        for (auto it = m_activeTransactionCommands.rbegin(); it != m_activeTransactionCommands.rend(); ++it)
        {
            if (*it)
            {
                (*it)->Undo();
            }
        }
        m_activeTransactionCommands.clear();
        return true;
    }

    void UndoRedoManager::MarkSaved()
    {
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
        m_maxStackDepth = depth;
        if (!m_transientSessionActive)
        {
            TrimUndoStack();
        }
    }

    void UndoRedoManager::SetOnStackChanged(std::function<void()> callback)
    {
        m_onStackChanged = std::move(callback);
    }

    void UndoRedoManager::NotifyStackChanged()
    {
        if (m_onStackChanged)
        {
            m_onStackChanged();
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
