/**
 * @file IDialogueService.h
 * @brief Public dialogue nodes and host-owned conversation lifecycle.
 *
 * Game-thread contract. The host owns the service, which a module borrows for
 * one call. No arguments or callbacks are retained by reference. Content and
 * file operations can allocate and are intended for setup or explicit actions.
 */
#pragma once

#include <string>
#include <vector>

namespace Spark
{
    // =============================================================================
    // DialogueNode
    // =============================================================================

    /**
 * @brief Types of dialogue nodes.
 */
    enum class DialogueNodeType
    {
        Text,   ///< NPC speaks text
        Choice, ///< Player makes a choice
        Branch, ///< Conditional branch (checks game state)
        Event,  ///< Fires a game event
        End     ///< End of conversation
    };

    /**
 * @brief A single player-selectable choice in a dialogue.
 */
    struct DialogueChoice
    {
        std::string text;            ///< Display text for the choice
        std::string localizationKey; ///< Localization key (if using L10N)
        std::string nextNodeId;      ///< Node to jump to if selected
        std::string condition;       ///< Condition expression (empty = always available)
        bool visited = false;        ///< Whether this choice was previously selected
    };

    /**
 * @brief A single node in a dialogue tree.
 */
    struct DialogueNode
    {
        std::string id; ///< Unique node identifier
        DialogueNodeType type = DialogueNodeType::Text;

        // Text content
        std::string speakerName;      ///< Who is speaking (NPC name)
        std::string text;             ///< Dialogue text to display
        std::string localizationKey;  ///< Localization key for text
        std::string voiceClip;        ///< Path to voice audio clip
        float displayDuration = 3.0f; ///< Auto-advance time (0 = wait for input)

        // Choices (for Choice nodes)
        std::vector<DialogueChoice> choices;

        // Branch condition (for Branch nodes)
        std::string condition;   ///< Condition expression to evaluate
        std::string trueNodeId;  ///< Node if condition is true
        std::string falseNodeId; ///< Node if condition is false

        // Event (for Event nodes)
        std::string eventName; ///< Event to fire
        std::string eventData; ///< Data payload for the event

        // Flow
        std::string nextNodeId; ///< Next node (for linear flow)

        // Presentation
        std::string animation;   ///< NPC animation to play during this node
        std::string cameraAngle; ///< Camera preset name
    };

    /// Registration builds and owns the tree on the host.
    class IDialogueService
    {
      public:
        virtual ~IDialogueService() = default;
        virtual bool StartConversation(const std::string& treeId) = 0;
        virtual void RegisterDialogue(const std::string& treeId, const std::string& start,
                                      const std::vector<DialogueNode>& nodes) = 0;
    };
} // namespace Spark
