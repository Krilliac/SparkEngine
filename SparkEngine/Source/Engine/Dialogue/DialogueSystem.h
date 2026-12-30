/**
 * @file DialogueSystem.h
 * @brief Dialogue tree and conversation system for NPCs
 * @author Spark Engine Team
 * @date 2025
 *
 * @details
 * Provides a branching dialogue system for story-driven FPS games. Supports
 * dialogue trees with conditions, player choices, NPC responses, and event
 * triggers. Integrates with the Localization system for translated text.
 *
 * ## Architecture
 * ```
 * DialogueSystem
 *   ├── m_dialogueTrees   (loaded from JSON, keyed by ID)
 *   ├── m_activeConversation (current dialogue state)
 *   └── Update(deltaTime)
 *         ├── DisplayCurrentNode()  → shows text/choices via UISystem
 *         ├── ProcessChoice()       → evaluates conditions, advances
 *         └── FireEvents()          → triggers gameplay events
 * ```
 *
 * ## Usage
 * @code
 *   DialogueSystem dialogue;
 *   dialogue.LoadTree("guard_talk", "Data/Dialogue/guard.json");
 *
 *   dialogue.StartConversation("guard_talk");
 *   // Each frame while conversation is active:
 *   dialogue.Update(deltaTime);
 *   auto node = dialogue.GetCurrentNode();
 *   // Display node.text and node.choices to UI
 *   dialogue.SelectChoice(0); // Player picks first option
 * @endcode
 */

#pragma once

#include <Spark/IDialogueService.h>

#include <string>
#include <vector>
#include <unordered_map>
#include <functional>
#include <memory>
#include <cstdint>
#include <utility>

#include "Utils/LogMacros.h"
#include "Core/ModuleBindingSlot.h"

namespace Spark
{

    // =============================================================================
    // DialogueTree
    // =============================================================================

    /**
 * @brief A complete dialogue tree — a graph of DialogueNodes.
 */
    class DialogueTree
    {
      public:
        /** @brief Set the tree identifier. */
        void SetId(const std::string& id) { m_id = id; }
        const std::string& GetId() const { return m_id; }

        /** @brief Set the starting node ID. */
        void SetStartNodeId(const std::string& nodeId) { m_startNodeId = nodeId; }
        const std::string& GetStartNodeId() const { return m_startNodeId; }

        /**
     * @brief Add a node to the tree.
     * @param node The dialogue node.
     */
        void AddNode(const DialogueNode& node);

        /**
     * @brief Get a node by ID.
     * @param nodeId Node identifier.
     * @return Pointer to node, or nullptr if not found.
     */
        const DialogueNode* GetNode(const std::string& nodeId) const;

        /**
     * @brief Get a mutable node by ID.
     * @param nodeId Node identifier.
     * @return Pointer to node, or nullptr if not found.
     */
        DialogueNode* GetMutableNode(const std::string& nodeId);

        /** @brief Get all node IDs. */
        std::vector<std::string> GetNodeIds() const;

        /** @brief Get node count. */
        size_t GetNodeCount() const { return m_nodes.size(); }

        /**
     * @brief Load tree from a JSON file.
     * @param filePath Path to JSON dialogue file.
     * @return true if loading succeeded.
     */
        bool LoadFromFile(const std::string& filePath);

      private:
        std::string m_id;
        std::string m_startNodeId;
        std::unordered_map<std::string, DialogueNode> m_nodes;
    };

    // =============================================================================
    // ConversationState
    // =============================================================================

    /**
 * @brief Runtime state of an active conversation.
 */
    struct ConversationState
    {
        std::string treeId;                                     ///< Active dialogue tree
        std::string currentNodeId;                              ///< Current node being displayed
        float nodeTimer = 0.0f;                                 ///< Time spent on current node
        bool waitingForInput = false;                           ///< Waiting for player choice
        bool isActive = false;                                  ///< Whether conversation is active
        std::unordered_map<std::string, std::string> variables; ///< Conversation-local variables
    };

    // =============================================================================
    // DialogueSystem
    // =============================================================================

    /**
 * @class DialogueSystem
 * @brief Manages dialogue trees and active conversations.
 */
    class DialogueSystem : public IDialogueService
    {
      public:
        DialogueSystem();
        void RegisterDialogue(const std::string& treeId, const std::string& start,
                              const std::vector<DialogueNode>& nodes) override;
        ~DialogueSystem() override = default;

        /**
     * @brief Load a dialogue tree from a JSON file.
     * @param treeId    Unique identifier for this tree.
     * @param filePath  Path to JSON file.
     * @return true if loading succeeded.
     */
        bool LoadTree(const std::string& treeId, const std::string& filePath);

        /**
     * @brief Register a dialogue tree directly.
     * @param treeId Unique identifier.
     * @param tree   The dialogue tree.
     */
        void RegisterTree(const std::string& treeId, std::unique_ptr<DialogueTree> tree);

        /**
         * @brief Unregister a dialogue tree by ID.
         *
         * Defined inline so Windows SparkRuntime.dll game-module consumers never hit LNK2019.
         * If an active conversation is currently using `treeId`, ends it cleanly before erasing.
         *
         * @param treeId Unique identifier of the tree to remove.
         * @return true if a tree with that ID was found and removed.
         */
        bool UnregisterTree(const std::string& treeId)
        {
            // Erase before callbacks. A replacement registered by an end listener must survive.
            const bool active = m_state.isActive && m_state.treeId == treeId;
            if (m_trees.erase(treeId) == 0)
            {
                return false;
            }
            if (active)
            {
                std::string endedTreeId = m_state.treeId;
                ++m_conversationGeneration;
                m_state.isActive = false;
                m_state.currentNodeId.clear();
                m_state.treeId.clear();
                m_state.waitingForInput = false;
                m_state.nodeTimer = 0.0f;
                const auto callbacksSnapshot = m_endCallbacks;
                for (const auto& callback : callbacksSnapshot)
                {
                    if (callback)
                    {
                        callback(endedTreeId);
                    }
                }
            }
            return true;
        }

        /**
     * @brief Start a conversation with a dialogue tree.
     * @param treeId Tree to start.
     * @return true if the tree was found and conversation started.
     */
        bool StartConversation(const std::string& treeId) override;

        /**
     * @brief End the current conversation.
     */
        void EndConversation();

        /**
     * @brief Update the dialogue system (advance timers, auto-advance).
     * @param deltaTime Frame time in seconds.
     */
        void Update(float deltaTime);

        /**
     * @brief Select a choice in the current dialogue node.
     * @param choiceIndex Index of the choice (0-based).
     * @return true if the choice was valid and selected.
     */
        bool SelectChoice(size_t choiceIndex);

        /**
     * @brief Advance to the next node (for text nodes without choices).
     */
        void AdvanceNode();

        // --- Query ---

        /** @brief Check if a conversation is active. */
        bool IsConversationActive() const { return m_state.isActive; }

        /** @brief Get the current dialogue node. */
        const DialogueNode* GetCurrentNode() const;

        /** @brief Get the current conversation state. */
        const ConversationState& GetState() const { return m_state; }

        /** @brief Get available choices for the current node (filtered by conditions). */
        std::vector<DialogueChoice> GetAvailableChoices() const;

        // --- Condition evaluation ---

        /**
     * @brief Register a condition evaluator function.
     * @param name     Condition name (e.g. "hasItem", "questComplete").
     * @param evaluator Function that returns true/false given a parameter string.
     */
        void RegisterCondition(const std::string& name, std::function<bool(const std::string&)> evaluator,
                               const void* owner = nullptr);

        /**
     * @brief Set a conversation variable.
     * @param name  Variable name.
     * @param value Variable value.
     */
        void SetVariable(const std::string& name, const std::string& value);

        /**
     * @brief Get a conversation variable.
     * @param name Variable name.
     * @return Value, or empty string if not set.
     */
        std::string GetVariable(const std::string& name) const;

        // --- Callbacks ---

        /**
     * @brief Register callback for dialogue events.
     * @param callback Called with (eventName, eventData).
     */
        void OnDialogueEvent(std::function<void(const std::string&, const std::string&)> callback);

        /**
     * @brief Register callback when conversation ends.
     * @param callback Called with the tree ID.
     */
        void OnConversationEnded(std::function<void(const std::string&)> callback);

        /**
     * @brief Register a data-driven event action handler.
     *
     * Event nodes can now route eventName values through named action handlers.
     * This lets modules extend dialogue behavior without forking DialogueSystem.
     * Example eventName format: "rpg.startQuest".
     */
        void RegisterEventAction(const std::string& actionName, std::function<void(const std::string& payload)> handler,
                                 const void* owner = nullptr);

        /// Release module-defined functions while their code is still resident.
        void RemoveOwnedActions(const void* owner);

        // --- Console integration ---

        /** @brief Get dialogue system status (console integration). */
        std::string Console_GetStatus() const;

        /** @brief List loaded dialogue trees (console integration). */
        std::string Console_ListTrees() const;

      private:
        void ProcessNode(const DialogueNode& node);
        bool EvaluateCondition(const std::string& condition) const;

        std::unordered_map<std::string, std::unique_ptr<DialogueTree>> m_trees;
        ConversationState m_state;
        std::unordered_map<std::string, ModuleBindingSlot<std::function<bool(const std::string&)>>>
            m_conditionEvaluators;
        std::unordered_map<std::string, ModuleBindingSlot<std::function<void(const std::string&)>>>
            m_eventActionHandlers;
        std::vector<std::function<void(const std::string&, const std::string&)>> m_eventCallbacks;
        std::vector<std::function<void(const std::string&)>> m_endCallbacks;

        uint64_t m_conversationGeneration = 0; ///< Detect callback replacement of the active conversation.
        mutable bool m_checkingChoices = false;
        std::vector<std::pair<uint64_t, std::string>> m_instantPath; ///< Current synchronous node visits.

        static constexpr size_t kMaxProcessDepth = 100; ///< Maximum recursion depth before aborting
    };

} // namespace Spark
