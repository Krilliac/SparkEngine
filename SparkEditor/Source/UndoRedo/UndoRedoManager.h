/**
 * @file UndoRedoManager.h
 * @brief Manages the undo/redo command history stack
 * @author Spark Engine Team
 * @date 2025
 *
 * The UndoRedoManager maintains two stacks (undo and redo) of EditorCommand
 * objects, allowing the user to undo and redo operations in the editor.
 *
 * Required undoable action categories (central checklist):
 * 1) Transform gizmo apply (translate/rotate/scale commits)
 * 2) Component add/remove/edit (including property and asset reference edits)
 * 3) Hierarchy mutations (create/delete/reparent/duplicate/rename)
 * 4) Asset assignment and reassignment (mesh/material/texture/script references)
 * 5) Multi-object/batch edits that mutate scene/editor state
 */

#pragma once

#include "EditorCommand.h"
#include <cstdint>
#include <vector>
#include <memory>
#include <functional>
#include <string>

namespace SparkEditor
{

    /**
     * @brief Manages the undo/redo command stack for the editor
     *
     * Supports executing commands, undoing them, redoing them, and
     * navigating the command history. Notifies listeners when the
     * stack changes for UI updates. Confined to the UI thread. Commands must
     * leave their document unchanged if they throw. Failed group compensation
     * invalidates saved state and advances the edit sequence while retaining
     * the history position for retry. Mutating the same manager
     * from inside a command is unsupported and rejected.
     */
    class UndoRedoManager
    {
      public:
        /**
         * @brief Global undo/redo manager instance for editor command dispatch.
         */
        static UndoRedoManager& GetInstance();

        UndoRedoManager();
        ~UndoRedoManager() = default;

        // Non-copyable
        UndoRedoManager(const UndoRedoManager&) = delete;
        UndoRedoManager& operator=(const UndoRedoManager&) = delete;

        /**
         * @brief Execute a command and push it onto the undo stack
         * @param command The command to execute
         *
         * Executing a new command clears the redo stack.
         */
        void ExecuteCommand(std::unique_ptr<EditorCommand> command);

        /**
         * @brief Undo the most recent command
         * @return true if a command was undone, false if undo stack is empty
         */
        bool Undo();

        /**
         * @brief Redo the most recently undone command
         * @return true if a command was redone, false if redo stack is empty
         */
        bool Redo();

        /**
         * @brief Undo or redo to reach a specific index in the undo stack
         * @param targetIndex The target position in the undo stack (0 = initial state)
         */
        void UndoToIndex(size_t targetIndex);

        /**
         * @brief Check if undo is available
         * @return true if there are commands to undo
         */
        bool CanUndo() const;

        /**
         * @brief Check if redo is available
         * @return true if there are commands to redo
         */
        bool CanRedo() const;

        /**
         * @brief Get the description of the next command to undo
         * @return Description string, or empty if no undo available
         */
        std::string GetUndoDescription() const;

        /**
         * @brief Get the description of the next command to redo
         * @return Description string, or empty if no redo available
         */
        std::string GetRedoDescription() const;

        /**
         * @brief Get the undo stack for display in the history panel
         * @return Const reference to the undo command stack
         */
        const std::vector<std::unique_ptr<EditorCommand>>& GetUndoStack() const;

        /**
         * @brief Get the redo stack for display in the history panel
         * @return Const reference to the redo command stack
         */
        const std::vector<std::unique_ptr<EditorCommand>>& GetRedoStack() const;

        /**
         * @brief Get the current position in the undo stack
         * @return Current index (number of executed commands)
         */
        size_t GetCurrentIndex() const;

        /**
         * @brief Clear both undo and redo stacks
         */
        void Clear();

        /** Begin a reversible runtime-edit interval (for play-in-editor). */
        bool BeginTransientSession();

        /** Discard transient commands after the caller restores document state. */
        bool RollbackTransientSession();

        /** Keep transient commands/state and close the interval. */
        bool CommitTransientSession();

        bool IsTransientSessionActive() const { return m_transientSessionActive; }

        /** Begin grouping executed commands into one atomic transaction. */
        bool BeginTransaction(const std::string& description = "Transaction");

        /** Commit an active transaction; empty/no-op transactions record nothing and return false. */
        bool CommitTransaction();

        /** Undo in reverse order. On failure the remaining commands stay active for a retry. */
        bool CancelTransaction();

        bool IsTransactionActive() const { return m_transactionActive; }

        /**
         * @brief Mark the current state as the saved state
         */
        void MarkSaved();

        /**
         * @brief Check if the current state differs from the last saved state
         * @return true if there are unsaved changes
         */
        bool HasUnsavedChanges() const;

        /**
         * @brief Alias for HasUnsavedChanges() matching EditorDocument/CommandHistory terminology.
         */
        bool IsDirty() const { return HasUnsavedChanges(); }

        /// @brief Monotonic revision of every execute, merge, undo, and redo.
        /// Cleared histories deliberately retain this value so document-level
        /// recovery scheduling can distinguish a later mutation from a save.
        [[nodiscard]] uint64_t GetEditSequence() const { return m_editSequence; }

        /**
         * @brief Set callback for when the stack changes
         * @param callback Function called whenever undo/redo state changes
         */
        void SetOnStackChanged(std::function<void()> callback);

        /**
         * @brief Get the maximum number of commands in the undo stack
         * @return Max stack depth
         */
        size_t GetMaxStackDepth() const { return m_maxStackDepth; }

        /**
         * @brief Set the maximum number of commands in the undo stack
         * @param depth Max stack depth
         */
        void SetMaxStackDepth(size_t depth);

        /**
         * @brief Returns true while a command is being executed via UndoRedoManager.
         */
        static bool IsDispatchingCommand();

        /**
         * @brief Logs a warning when editor state mutation bypasses command dispatch.
         * @param operation Context string for the mutation path.
         */
        static void WarnIfMutationBypassesDispatch(const char* operation);

      private:
        bool m_dispatching = false;
        std::vector<std::unique_ptr<EditorCommand>> m_undoStack;
        std::vector<std::unique_ptr<EditorCommand>> m_redoStack;

        size_t m_maxStackDepth = 100;

        // Monotonic revision counter: m_editSequence increments on every
        // mutating op (execute/merge/undo/redo) for recovery scheduling.
        // Exact saved-snapshot tracking uses (m_savedStateReachable, m_savedUndoIndex):
        //  - Undo -> Redo returns cleanly to !HasUnsavedChanges() when m_undoStack.size() == m_savedUndoIndex.
        //  - Branching after Undo (when m_savedUndoIndex > m_undoStack.size()) permanently invalidates
        //    m_savedStateReachable until the next MarkSaved(), even at equal stack depth.
        //  - Eviction from the front of m_undoStack shifts m_savedUndoIndex down and invalidates
        //    m_savedStateReachable once the saved state falls off the front.
        uint64_t m_editSequence = 0;
        bool m_savedStateReachable = true;
        size_t m_savedUndoIndex = 0;

        bool m_transientSessionActive = false;
        size_t m_transientUndoCheckpoint = 0;
        uint64_t m_transientEditSequence = 0;
        bool m_transientSavedStateReachable = true;
        size_t m_transientSavedUndoIndex = 0;
        std::vector<std::unique_ptr<EditorCommand>> m_transientSavedRedoStack;

        bool m_transactionActive = false;
        std::string m_transactionDescription;
        std::vector<std::unique_ptr<EditorCommand>> m_activeTransactionCommands;

        // A listener can remove itself during dispatch. Retain the same callable, including mutable captures.
        std::shared_ptr<std::function<void()>> m_onStackChanged;

        void NotifyStackChanged();
        /// UI-thread failure notification after dispatch unwinds. Owns no state beyond this manager.
        void InvalidateAfterFailedReplay() noexcept;
        void TrimUndoStack();
    };

} // namespace SparkEditor
