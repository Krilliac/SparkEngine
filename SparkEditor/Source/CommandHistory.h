/**
 * @file CommandHistory.h
 * @brief Undo/Redo command pattern for the Spark Editor
 * @author Spark Engine Team
 * @date 2025
 *
 * Implements the Command Pattern with an undo/redo stack, used throughout
 * the editor for reversible operations. Every user action that modifies
 * scene state (moving objects, changing properties, adding/removing entities)
 * should be wrapped in an ICommand and executed through the CommandHistory.
 *
 * ## Architecture
 * - `ICommand` — interface that every undoable action implements.
 * - `CommandHistory` — manages the undo/redo stacks and executes commands.
 * - Concrete commands — `TransformCommand`, `PropertyCommand`, `AddEntityCommand`, etc.
 *
 * ## Usage
 * @code
 *   auto& history = CommandHistory::GetInstance();
 *
 *   // Execute a reversible action
 *   history.Execute(std::make_unique<TransformCommand>(entity, oldPos, newPos));
 *
 *   // Undo/Redo
 *   history.Undo();
 *   history.Redo();
 *
 *   // Check state
 *   if (history.CanUndo()) { ... }
 *   history.GetUndoDescription(); // "Move Entity 'Player'"
 * @endcode
 *
 * ## Keyboard Shortcuts
 * Ctrl+Z = Undo, Ctrl+Y / Ctrl+Shift+Z = Redo
 *
 * @see SparkEditor, InspectorPanel, SceneHierarchy
 */

#pragma once
#include <concepts>
#include <cstdio>
#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <map>
#include <utility>
#include "UndoRedo/UndoRedoManager.h"

namespace Spark::Editor
{

    // ============================================================================
    // ICommand — base interface for all undoable commands
    // ============================================================================

    /**
 * @brief Interface for a reversible editor command.
 *
 * Each command captures the state needed to both execute (Do) and reverse (Undo)
 * an operation. Commands are immutable after creation — they capture a snapshot
 * of the relevant state at creation time.
 */
    class ICommand
    {
      public:
        virtual ~ICommand() = default;

        /** @brief Execute (or re-execute) the command. */
        virtual void Execute() = 0;

        /** @brief Reverse the command, restoring prior state. */
        virtual void Undo() = 0;

        /**
     * @brief Human-readable description for the Edit menu and status bar.
     * @return String like "Move Entity 'Player'" or "Change Color to #FF0000".
     */
        virtual std::string GetDescription() const = 0;

        /**
     * @brief Try to merge this command with a subsequent one.
     *
     * Used for continuous operations like dragging — instead of recording
     * one command per mouse-move frame, merge them into a single undo step.
     *
     * @param other  The next command to potentially merge with.
     * @return True if the merge succeeded (other can be discarded).
     */
        virtual bool MergeWith(const ICommand& /*other*/) { return false; }

        /**
     * @brief Unique ID for this command type (used by MergeWith).
     * @return 0 if merging is not supported.
     */
        virtual int GetTypeId() const { return 0; }

        /**
     * @brief True when this command represents an empty or no-op mutation
     *        that should be rejected without recording an undo step.
     */
        virtual bool IsNoOp() const { return false; }
    };

    // ============================================================================
    // CommandHistory — undo/redo stack manager
    // ============================================================================

    /**
 * @brief Manages the undo/redo stacks and executes commands.
 */
    class CommandHistory
    {
      public:
        static CommandHistory& GetInstance()
        {
            static CommandHistory instance;
            return instance;
        }

        /**
     * @brief Execute a command and push it onto the undo stack.
     *
     * Clears the redo stack (branching from an undo point discards the old future).
     * Attempts to merge with the previous command if both have the same type ID.
     */
        void Execute(std::unique_ptr<ICommand> command)
        {
            if (!command || command->IsNoOp())
            {
                return;
            }
            const uint64_t seqBefore = m_manager.GetEditSequence();
            auto wrapped = std::make_unique<CommandHistoryAdapterCommand>(std::move(command));
            ApplyChange(
                [&]
                {
                    m_manager.ExecuteCommand(std::move(wrapped));
                    return m_manager.GetEditSequence() != seqBefore || m_manager.IsTransactionActive();
                });
        }

        /**
     * @brief Undo the most recent command.
     * @return True if an undo was performed.
     */
        bool Undo()
        {
            return ApplyChange([this] { return m_manager.Undo(); });
        }

        /**
     * @brief Redo the most recently undone command.
     * @return True if a redo was performed.
     */
        bool Redo()
        {
            return ApplyChange([this] { return m_manager.Redo(); });
        }

        bool CanUndo() const { return m_manager.CanUndo(); }
        bool CanRedo() const { return m_manager.CanRedo(); }

        /** @brief Get the description of the command that would be undone. */
        std::string GetUndoDescription() const { return m_manager.GetUndoDescription(); }

        /** @brief Get the description of the command that would be redone. */
        std::string GetRedoDescription() const { return m_manager.GetRedoDescription(); }

        /** @brief Clear all history (e.g., when opening a new scene). */
        void Clear()
        {
            m_manager.Clear();
            NotifyChange();
        }

        bool BeginTransientSession()
        {
            const bool changed = m_manager.BeginTransientSession();
            if (changed)
            {
                NotifyChange();
            }
            return changed;
        }

        bool RollbackTransientSession()
        {
            const bool changed = m_manager.RollbackTransientSession();
            if (changed)
            {
                NotifyChange();
            }
            return changed;
        }

        bool CommitTransientSession()
        {
            const bool changed = m_manager.CommitTransientSession();
            if (changed)
            {
                NotifyChange();
            }
            return changed;
        }

        bool IsTransientSessionActive() const { return m_manager.IsTransientSessionActive(); }

        /** @brief Begin grouping commands into a single atomic undo transaction. */
        bool BeginTransaction(const std::string& description = "Transaction")
        {
            return m_manager.BeginTransaction(description);
        }

        /** @brief Commit an active transaction; empty/no-op transactions record nothing and return false. */
        bool CommitTransaction()
        {
            const bool committed = m_manager.CommitTransaction();
            if (committed)
            {
                NotifyChange();
            }
            return committed;
        }

        /** @brief Roll back an active transaction without recording an undo entry or dirtying saved state. */
        bool CancelTransaction()
        {
            return ApplyChange([this] { return m_manager.CancelTransaction(); });
        }

        bool IsTransactionActive() const { return m_manager.IsTransactionActive(); }

        /** @brief Set the maximum number of undo steps to retain. */
        void SetMaxHistory(size_t max) { m_manager.SetMaxStackDepth(max); }

        /** @brief Number of undo steps available. */
        size_t UndoCount() const { return m_manager.GetUndoStack().size(); }

        /** @brief Number of redo steps available. */
        size_t RedoCount() const { return m_manager.GetRedoStack().size(); }

        /** @brief UI-thread registration. The caller removes its token before its captured state is destroyed. */
        uint64_t OnChange(std::function<void()> callback)
        {
            const uint64_t token = ++m_nextChangeCallback;
            m_changeCallbacks.emplace(token, std::move(callback));
            return token;
        }

        /** @brief UI-thread removal. Removal during notification also cancels a pending invocation. */
        void RemoveChangeListener(uint64_t token) { m_changeCallbacks.erase(token); }

        /**
     * @brief Mark the current state as the "saved" point.
     *
     * `IsModified()` returns false until further commands are executed.
     */
        void MarkSaved() { m_manager.MarkSaved(); }

        /** @brief True if the scene has been modified since the last save. */
        bool IsModified() const { return m_manager.HasUnsavedChanges(); }

        /** @brief Alias for IsModified() matching EditorDocument::IsDirty(). */
        bool IsDirty() const { return m_manager.HasUnsavedChanges(); }

        /** @brief Monotonic revision used by UI-owned recovery scheduling. */
        [[nodiscard]] uint64_t GetEditSequence() const { return m_manager.GetEditSequence(); }

        /**
         * @brief Runtime guard for mutation paths that bypass command dispatch.
         */
        static void WarnIfBypassingDispatch(const char* operation)
        {
            SparkEditor::UndoRedoManager::WarnIfMutationBypassesDispatch(operation);
        }

      private:
        class CommandHistoryAdapterCommand final : public SparkEditor::EditorCommand
        {
          public:
            explicit CommandHistoryAdapterCommand(std::unique_ptr<ICommand> command) : m_command(std::move(command)) {}

            void Execute() override
            {
                if (m_command)
                {
                    m_command->Execute();
                }
            }

            void Undo() override
            {
                if (m_command)
                {
                    m_command->Undo();
                }
            }

            std::string GetDescription() const override
            {
                return m_command ? m_command->GetDescription() : "CommandHistoryAdapter";
            }

            bool MergeWith(const SparkEditor::EditorCommand* other) override
            {
                const auto* rhs = dynamic_cast<const CommandHistoryAdapterCommand*>(other);
                if (!rhs || !m_command || !rhs->m_command)
                {
                    return false;
                }
                if (m_command->GetTypeId() == 0 || m_command->GetTypeId() != rhs->m_command->GetTypeId())
                {
                    return false;
                }
                return m_command->MergeWith(*rhs->m_command);
            }

            bool IsNoOp() const override { return !m_command || m_command->IsNoOp(); }

          private:
            std::unique_ptr<ICommand> m_command;
        };

        CommandHistory() : m_manager(SparkEditor::UndoRedoManager::GetInstance()) {}

        // A failed compensation changes the document too. Keep that failure visible to the caller
        // even if a listener throws. The operation is borrowed for this synchronous UI-thread call.
        template <typename Operation> bool ApplyChange(Operation&& operation)
        {
            bool changed;
            try
            {
                changed = operation();
            }
            catch (const SparkEditor::Detail::IncompleteGroupReplay&)
            {
                try
                {
                    NotifyChange();
                }
                catch (...)
                {
                    // NotifyChange is secondary to the replay exception rethrown below.
                    std::fputs("Command history observer failed during incomplete replay.\n", stderr);
                }
                throw;
            }
            if (changed)
            {
                NotifyChange();
            }
            return changed;
        }

        void NotifyChange()
        {
            // A callback may unregister itself or another listener. Snapshot
            // tokens so such changes cannot invalidate this iteration.
            std::vector<uint64_t> tokens;
            tokens.reserve(m_changeCallbacks.size());
            for (const auto& [token, callback] : m_changeCallbacks)
            {
                tokens.push_back(token);
            }
            for (const uint64_t token : tokens)
            {
                const auto listener = m_changeCallbacks.find(token);
                if (listener != m_changeCallbacks.end() && listener->second)
                {
                    const auto callback = listener->second;
                    callback();
                }
            }
        }

        SparkEditor::UndoRedoManager& m_manager;
        std::map<uint64_t, std::function<void()>> m_changeCallbacks;
        uint64_t m_nextChangeCallback = 0;
    };

    // ============================================================================
    // Common Concrete Commands
    // ============================================================================

    /**
 * @brief Command that modifies a single typed property value.
 *
 * @tparam T  The property type (float, int, bool, string, XMFLOAT3, etc.)
 */
    template <typename T> class PropertyCommand : public ICommand
    {
      public:
        /**
     * @param target       Pointer to the property being modified.
     * @param newValue     The new value to set.
     * @param description  Human-readable description of the change.
     * @param typeId       Optional type ID for merge support (non-zero enables merging).
     */
        PropertyCommand(T* target, const T& newValue, std::string description, int typeId = 0)
            : m_target(target), m_oldValue(target ? *target : newValue), m_newValue(newValue),
              m_description(std::move(description)), m_typeId(typeId)
        {
        }

        PropertyCommand(T* target, const T& oldValue, const T& newValue, std::string description, int typeId = 0)
            : m_target(target), m_oldValue(oldValue), m_newValue(newValue), m_description(std::move(description)),
              m_typeId(typeId)
        {
        }

        void Execute() override
        {
            if (m_target)
            {
                *m_target = m_newValue;
            }
        }
        void Undo() override
        {
            if (m_target)
            {
                *m_target = m_oldValue;
            }
        }
        std::string GetDescription() const override { return m_description; }
        int GetTypeId() const override { return m_typeId; }
        const T& GetOldValue() const { return m_oldValue; }
        const T& GetNewValue() const { return m_newValue; }

        bool IsNoOp() const override
        {
            if (!m_target)
            {
                return true;
            }
            if constexpr (requires(const T& lhs, const T& rhs) {
                              { lhs == rhs } -> std::convertible_to<bool>;
                          })
            {
                return m_oldValue == m_newValue;
            }
            return false;
        }

        bool MergeWith(const ICommand& other) override
        {
            if (m_typeId == 0)
            {
                return false;
            }
            auto* otherProp = dynamic_cast<const PropertyCommand<T>*>(&other);
            if (!otherProp || otherProp->m_target != m_target)
            {
                return false;
            }
            m_newValue = otherProp->m_newValue;
            return true;
        }

      private:
        T* m_target;
        T m_oldValue;
        T m_newValue;
        std::string m_description;
        int m_typeId;
    };

    /**
 * @brief Command that groups multiple sub-commands into a single undo step.
 *
 * Use for compound operations like "Duplicate Entity" which involves
 * creating an entity + copying all components.
 */
    class CompoundCommand : public ICommand
    {
      public:
        explicit CompoundCommand(std::string description) : m_description(std::move(description)) {}

        void Add(std::unique_ptr<ICommand> cmd)
        {
            if (cmd && !cmd->IsNoOp())
            {
                m_commands.push_back(std::move(cmd));
            }
        }

        size_t Size() const { return m_commands.size(); }
        bool IsEmpty() const { return m_commands.empty(); }
        bool IsNoOp() const override { return m_commands.empty(); }

        void Execute() override { SparkEditor::Detail::ReplayGroup(m_commands, m_applied, m_commands.size()); }
        void Undo() override { SparkEditor::Detail::ReplayGroup(m_commands, m_applied, 0); }

        std::string GetDescription() const override { return m_description; }

      private:
        std::string m_description;
        std::vector<std::unique_ptr<ICommand>> m_commands;
        std::size_t m_applied = 0;
    };

    /**
 * @brief Command backed by generic lambdas for quick one-off operations.
 */
    class LambdaCommand : public ICommand
    {
      public:
        LambdaCommand(std::function<void()> doAction, std::function<void()> undoAction, std::string description)
            : m_do(std::move(doAction)), m_undo(std::move(undoAction)), m_description(std::move(description))
        {
        }

        void Execute() override
        {
            if (m_do)
            {
                m_do();
            }
        }
        void Undo() override
        {
            if (m_undo)
            {
                m_undo();
            }
        }
        std::string GetDescription() const override { return m_description; }
        bool IsNoOp() const override { return !m_do && !m_undo; }

      private:
        std::function<void()> m_do;
        std::function<void()> m_undo;
        std::string m_description;
    };

} // namespace Spark::Editor
