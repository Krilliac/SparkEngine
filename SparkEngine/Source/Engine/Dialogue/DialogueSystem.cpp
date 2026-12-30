/**
 * @file DialogueSystem.cpp
 * @brief Implementation of the dialogue tree and conversation system
 */

#include "DialogueSystem.h"
#include "../../Core/FaultIsolation.h"
#include "../../Utils/Validate.h"

#include <sstream>
#include <algorithm>
#include <cmath>
#include <limits>

namespace Spark
{

    // =============================================================================
    // =============================================================================
    // DialogueSystem
    // =============================================================================

    DialogueSystem::DialogueSystem() = default;

    bool DialogueSystem::LoadTree(const std::string& treeId, const std::string& filePath)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Game);
        SPARK_VALIDATE_RET(Spark::LogCategory::Game, !treeId.empty(), false);
        SPARK_VALIDATE_RET(Spark::LogCategory::Game, !filePath.empty(), false);
        auto tree = std::make_unique<DialogueTree>();
        if (!tree->LoadFromFile(filePath))
        {
            return false;
        }
        tree->SetId(treeId);
        m_trees[treeId] = std::move(tree);
        SPARK_LOG_INFO(Spark::LogCategory::Core, "DialogueSystem: loaded tree '%s' from '%s' (%zu nodes)",
                       treeId.c_str(), filePath.c_str(), m_trees[treeId]->GetNodeCount());
        return true;
    }

    void DialogueSystem::RegisterDialogue(const std::string& treeId, const std::string& start,
                                          const std::vector<DialogueNode>& nodes)
    {
        auto tree = std::make_unique<DialogueTree>();
        tree->SetId(treeId);
        tree->SetStartNodeId(start);
        for (const auto& node : nodes)
        {
            tree->AddNode(node);
        }
        RegisterTree(treeId, std::move(tree));
    }

    void DialogueSystem::RegisterTree(const std::string& treeId, std::unique_ptr<DialogueTree> tree)
    {
        SPARK_VALIDATE_NOT_NULL(Spark::LogCategory::Game, tree);
        tree->SetId(treeId);
        m_trees[treeId] = std::move(tree);
    }

    bool DialogueSystem::StartConversation(const std::string& treeId)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Game);
        SPARK_LOG_INFO(Spark::LogCategory::Game, "Starting conversation with tree '%s'", treeId.c_str());
        auto it = m_trees.find(treeId);
        if (it == m_trees.end())
        {
            SPARK_LOG_WARN(Spark::LogCategory::Game,
                           "DialogueSystem::StartConversation: tree '%s' not registered (%zu loaded)", treeId.c_str(),
                           m_trees.size());
            return false;
        }

        if (m_instantPath.size() >= kMaxProcessDepth || !it->second->GetNode(it->second->GetStartNodeId()))
        {
            return false;
        }
        ++m_conversationGeneration;
        m_state.treeId = treeId;
        m_state.currentNodeId = it->second->GetStartNodeId();
        m_state.nodeTimer = 0.0f;
        m_state.waitingForInput = false;
        m_state.isActive = true;
        m_state.variables.clear();

        // Process the first node
        if (const auto* node = GetCurrentNode())
        {
            ProcessNode(*node);
        }

        return true;
    }

    void DialogueSystem::EndConversation()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Game);
        SPARK_LOG_INFO(Spark::LogCategory::Game, "Ending conversation with tree '%s'", m_state.treeId.c_str());
        if (!m_state.isActive)
        {
            return;
        }
        std::string treeId = m_state.treeId;
        ++m_conversationGeneration;
        m_state.isActive = false;
        m_state.currentNodeId.clear();
        m_state.treeId.clear();
        m_state.waitingForInput = false;
        m_state.nodeTimer = 0.0f;

        const auto callbacksSnapshot = m_endCallbacks;
        for (const auto& callback : callbacksSnapshot)
        {
            SPARK_GUARDED_UPDATE("Dialogue:EndCallback", "Dialogue", { callback(treeId); });
        }
    }

    void DialogueSystem::Update(float deltaTime)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Game);
        if (!m_state.isActive || !std::isfinite(deltaTime) || deltaTime < 0.0f)
        {
            return;
        }

        m_state.nodeTimer = static_cast<float>(std::min(static_cast<double>(m_state.nodeTimer) + deltaTime,
                                                        static_cast<double>(std::numeric_limits<float>::max())));

        const auto* node = GetCurrentNode();
        if (!node)
        {
            EndConversation();
            return;
        }

        // Auto-advance for text nodes with duration
        if (node->type == DialogueNodeType::Text && !m_state.waitingForInput)
        {
            if (node->displayDuration > 0.0f && m_state.nodeTimer >= node->displayDuration)
            {
                AdvanceNode();
            }
        }
    }

    bool DialogueSystem::SelectChoice(size_t choiceIndex)
    {
        const auto* node = GetCurrentNode();
        if (!node || node->type != DialogueNodeType::Choice)
        {
            return false;
        }

        const auto generation = m_conversationGeneration;
        const auto nodeId = m_state.currentNodeId;
        auto available = GetAvailableChoices();
        if (generation != m_conversationGeneration || nodeId != m_state.currentNodeId || !m_state.isActive ||
            choiceIndex >= available.size())
        {
            return false;
        }

        const auto& choice = available[choiceIndex];
        SPARK_LOG_INFO(Spark::LogCategory::Core, "DialogueSystem: choice %zu selected -> node '%s'", choiceIndex,
                       choice.nextNodeId.c_str());

        // NOTE: We deliberately do NOT write 'visited' back onto the shared DialogueTree
        // node here. Trees are registered once and reused for every conversation, so
        // mutating them leaks per-conversation state across separate playthroughs and
        // players. Per-conversation "visited" tracking, if needed, belongs in
        // ConversationState (cleared by StartConversation), not in the shared definition.

        m_state.currentNodeId = choice.nextNodeId;
        m_state.nodeTimer = 0.0f;
        m_state.waitingForInput = false;

        if (const auto* nextNode = GetCurrentNode())
        {
            ProcessNode(*nextNode);
        }
        else
        {
            EndConversation();
        }

        return true;
    }

    void DialogueSystem::AdvanceNode()
    {
        const auto* node = GetCurrentNode();
        if (!node)
        {
            EndConversation();
            return;
        }

        if (node->type == DialogueNodeType::End || node->nextNodeId.empty())
        {
            EndConversation();
            return;
        }

        SPARK_LOG_DEBUG(Spark::LogCategory::Core, "DialogueSystem: advancing from node '%s' to '%s'",
                        m_state.currentNodeId.c_str(), node->nextNodeId.c_str());
        m_state.currentNodeId = node->nextNodeId;
        m_state.nodeTimer = 0.0f;
        m_state.waitingForInput = false;

        if (const auto* nextNode = GetCurrentNode())
        {
            ProcessNode(*nextNode);
        }
        else
        {
            EndConversation();
        }
    }

    const DialogueNode* DialogueSystem::GetCurrentNode() const
    {
        auto treeIt = m_trees.find(m_state.treeId);
        if (treeIt == m_trees.end())
        {
            return nullptr;
        }
        return treeIt->second->GetNode(m_state.currentNodeId);
    }

    std::vector<DialogueChoice> DialogueSystem::GetAvailableChoices() const
    {
        const auto* node = GetCurrentNode();
        if (!node || node->type != DialogueNodeType::Choice)
        {
            return {};
        }

        // A condition may itself call SelectChoice, or remove the tree while
        // the choices are being filtered.
        if (m_checkingChoices)
        {
            return {};
        }
        m_checkingChoices = true;
        struct ChoiceGuard
        {
            bool& checking;
            ~ChoiceGuard() { checking = false; }
        } guard{m_checkingChoices};
        const auto generation = m_conversationGeneration;
        const auto choices = node->choices;
        std::vector<DialogueChoice> available;
        for (const auto& choice : choices)
        {
            if (choice.condition.empty() || EvaluateCondition(choice.condition))
            {
                available.push_back(choice);
            }
            if (generation != m_conversationGeneration)
            {
                return {};
            }
        }
        return available;
    }

    void DialogueSystem::RegisterCondition(const std::string& name, std::function<bool(const std::string&)> evaluator,
                                           const void* owner)
    {
        m_conditionEvaluators[name].Set(owner, std::move(evaluator));
    }

    void DialogueSystem::SetVariable(const std::string& name, const std::string& value)
    {
        m_state.variables[name] = value;
    }

    std::string DialogueSystem::GetVariable(const std::string& name) const
    {
        auto it = m_state.variables.find(name);
        return it != m_state.variables.end() ? it->second : "";
    }

    void DialogueSystem::OnDialogueEvent(std::function<void(const std::string&, const std::string&)> callback)
    {
        m_eventCallbacks.push_back(std::move(callback));
    }

    void DialogueSystem::OnConversationEnded(std::function<void(const std::string&)> callback)
    {
        m_endCallbacks.push_back(std::move(callback));
    }

    void DialogueSystem::RegisterEventAction(const std::string& actionName,
                                             std::function<void(const std::string& payload)> handler, const void* owner)
    {
        if (actionName.empty())
        {
            return;
        }
        m_eventActionHandlers[actionName].Set(owner, std::move(handler));
    }

    void DialogueSystem::RemoveOwnedActions(const void* owner)
    {
        if (!owner)
        {
            return;
        }
        auto detach = [owner](auto& bindings)
        {
            for (auto& [name, slot] : bindings)
            {
                slot.Remove(owner);
            }
            std::erase_if(bindings, [](const auto& pair) { return !pair.second.Current(); });
        };
        detach(m_conditionEvaluators);
        detach(m_eventActionHandlers);
    }

    void DialogueSystem::ProcessNode(const DialogueNode& inputNode)
    {
        // Own the current definition while module callbacks can unregister its tree.
        const DialogueNode node = inputNode;
        const auto generation = m_conversationGeneration;
        const auto nodeId = m_state.currentNodeId;
        const auto stillCurrent = [&]()
        { return generation == m_conversationGeneration && m_state.isActive && nodeId == m_state.currentNodeId; };
        // Stop an instant cycle before replaying its event side effects. The path
        // unwinds when a text/choice node yields, so later player visits are legal.
        const auto visit = std::make_pair(generation, nodeId);
        if (m_instantPath.size() >= kMaxProcessDepth ||
            std::find(m_instantPath.begin(), m_instantPath.end(), visit) != m_instantPath.end())
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core, "Dialogue: instant cycle or depth limit at '%s'", node.id.c_str());
            EndConversation();
            return;
        }
        m_instantPath.push_back(visit);
        struct VisitGuard
        {
            decltype(m_instantPath)& path;
            ~VisitGuard() { path.pop_back(); }
        } guard{m_instantPath};

        switch (node.type)
        {
        case DialogueNodeType::Text:
            m_state.waitingForInput = !std::isfinite(node.displayDuration) || node.displayDuration <= 0.0f;
            break;

        case DialogueNodeType::Choice:
            m_state.waitingForInput = true;
            break;

        case DialogueNodeType::Branch:
        {
            bool result = EvaluateCondition(node.condition);
            if (!stillCurrent())
            {
                return;
            }
            m_state.currentNodeId = result ? node.trueNodeId : node.falseNodeId;
            m_state.nodeTimer = 0.0f;
            if (const auto* nextNode = GetCurrentNode())
            {
                ProcessNode(*nextNode);
            }
            else
            {
                EndConversation();
            }
            break;
        }

        case DialogueNodeType::Event:
        {
            if (auto actionIt = m_eventActionHandlers.find(node.eventName); actionIt != m_eventActionHandlers.end())
            {
                if (const auto* action = actionIt->second.Current())
                {
                    const auto actionSnapshot = *action;
                    SPARK_GUARDED_UPDATE("Dialogue:EventAction", "Dialogue", { actionSnapshot(node.eventData); });
                }
            }
            if (!stillCurrent())
            {
                return;
            }
            const auto eventCallbacksSnapshot = m_eventCallbacks;
            for (const auto& callback : eventCallbacksSnapshot)
            {
                SPARK_GUARDED_UPDATE("Dialogue:EventCallback", "Dialogue",
                                     { callback(node.eventName, node.eventData); });
                if (!stillCurrent())
                {
                    return;
                }
            }
            // Auto-advance past event nodes
            if (!node.nextNodeId.empty())
            {
                m_state.currentNodeId = node.nextNodeId;
                m_state.nodeTimer = 0.0f;
                if (const auto* nextNode = GetCurrentNode())
                {
                    ProcessNode(*nextNode);
                }
                else
                {
                    EndConversation();
                }
            }
            else
            {
                EndConversation();
            }
            break;
        }

        case DialogueNodeType::End:
            EndConversation();
            break;
        }
    }

    bool DialogueSystem::EvaluateCondition(const std::string& condition) const
    {
        if (condition.empty())
        {
            return true;
        }

        // Parse condition: "functionName:param"
        size_t colonPos = condition.find(':');
        std::string funcName = (colonPos != std::string::npos) ? condition.substr(0, colonPos) : condition;
        std::string param = (colonPos != std::string::npos) ? condition.substr(colonPos + 1) : "";

        // Check conversation variables first
        auto varIt = m_state.variables.find(funcName);
        if (varIt != m_state.variables.end())
        {
            return varIt->second == param || (param.empty() && varIt->second == "true");
        }

        // Check registered evaluators
        auto evalIt = m_conditionEvaluators.find(funcName);
        if (evalIt != m_conditionEvaluators.end())
        {
            if (const auto* evaluate = evalIt->second.Current())
            {
                const auto evaluator = *evaluate;
                return evaluator(param);
            }
        }

        return false;
    }

    std::string DialogueSystem::Console_GetStatus() const
    {
        std::ostringstream oss;
        oss << "=== Dialogue System ===\n";
        oss << "Trees loaded: " << m_trees.size() << "\n";
        oss << "Conversation active: " << (m_state.isActive ? "YES" : "NO") << "\n";
        if (m_state.isActive)
        {
            oss << "  Tree: " << m_state.treeId << "\n";
            oss << "  Node: " << m_state.currentNodeId << "\n";
            oss << "  Waiting for input: " << (m_state.waitingForInput ? "YES" : "NO") << "\n";
            if (const auto* node = GetCurrentNode())
            {
                oss << "  Speaker: " << node->speakerName << "\n";
                oss << "  Text: " << node->text << "\n";
            }
        }
        oss << "Condition evaluators: " << m_conditionEvaluators.size() << "\n";
        return oss.str();
    }

    std::string DialogueSystem::Console_ListTrees() const
    {
        std::ostringstream oss;
        oss << "=== Dialogue Trees ===\n";
        for (const auto& [id, tree] : m_trees)
        {
            oss << "  " << id << ": " << tree->GetNodeCount() << " nodes" << " (start: " << tree->GetStartNodeId()
                << ")\n";
        }
        return oss.str();
    }

} // namespace Spark
