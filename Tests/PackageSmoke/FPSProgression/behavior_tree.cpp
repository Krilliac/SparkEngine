/**
 * @file behavior_tree.cpp
 * @brief Exercise behavior-tree state and ownership using only installed SDK headers.
 */
#include <Spark/BehaviorTree.h>

#include <iostream>
#include <memory>
#include <utility>

int main()
{
    using namespace Spark::AI;
    int failures = 0;
    const auto check = [&failures](bool passed, const char* message)
    {
        if (!passed)
        {
            std::cerr << message << '\n';
            ++failures;
        }
    };

    Blackboard data;
    data.Set("visible", true);
    data.Set("target", DirectX::XMFLOAT3{2, 3, 4});
    check(data.Get<bool>("visible", false), "A typed Blackboard value was lost");
    check(data.Get<int>("visible", 7) == 7, "A wrong-type read did not use its default");
    check(data.Get<float>("absent", 1.5f) == 1.5f, "An absent read did not use its default");
    check(data.Get<DirectX::XMFLOAT3>("target").z == 4, "A native position was not preserved");
    data.Remove("visible");
    check(!data.Has("visible"), "Blackboard Remove retained its key");
    data.Clear();
    check(!data.Has("target"), "Blackboard Clear retained a position");

    BehaviorTree tree("Guard");
    check(tree.Tick(0.25f) == NodeStatus::Failure, "An empty tree did not fail");
    auto root = std::make_unique<SequenceNode>("Engage");
    root->AddChild(std::make_unique<ConditionNode>("Visible", [](const Blackboard& blackboard)
                                                   { return blackboard.Get<bool>("visible", false); }));
    root->AddChild(std::make_unique<WaitNode>(0.5f));
    root->AddChild(std::make_unique<ActionNode>("Count",
                                                [](float, Blackboard& blackboard)
                                                {
                                                    blackboard.Set("completed", blackboard.Get<int>("completed") + 1);
                                                    return NodeStatus::Success;
                                                }));
    tree.SetRoot(std::move(root));
    tree.GetBlackboard().Set("visible", true);
    check(tree.Tick(0.25f) == NodeStatus::Running, "The wait finished too soon");

    // A clone starts with a new timer and a separate Blackboard. Its callback
    // only accesses the Blackboard passed by its owning tree.
    BehaviorTree clone("Clone");
    clone.SetRoot(tree.GetRoot()->Clone());
    clone.GetBlackboard().Set("visible", true);
    check(tree.GetRoot() != clone.GetRoot(), "Clone reused the original root");
    check(tree.Tick(0.25f) == NodeStatus::Success, "The running sequence did not resume");
    check(tree.GetBlackboard().Get<int>("completed") == 1, "The completed action did not run once");
    check(clone.Tick(0.25f) == NodeStatus::Running, "Clone inherited the original timer state");
    check(clone.GetBlackboard().Get<int>("completed") == 0, "Clone inherited the original working state");
    check(clone.Tick(0.25f) == NodeStatus::Success, "The clone did not finish its own wait");

    tree.Reset();
    check(tree.GetBlackboard().Get<int>("completed") == 1, "Reset unexpectedly cleared the Blackboard");
    check(tree.Tick(0.25f) == NodeStatus::Running, "Reset did not reset the wait");
    BehaviorTree moved(std::move(tree));
    check(moved.Tick(0.25f) == NodeStatus::Success, "Moving a tree lost its running state");
    check(moved.GetBlackboard().Get<int>("completed") == 2, "Moving a tree lost its working state");

    BehaviorTree fallback("Fallback");
    auto selector = std::make_unique<SelectorNode>();
    selector->AddChild(std::make_unique<ConditionNode>("Never", [](const Blackboard&) { return false; }));
    selector->AddChild(std::make_unique<ActionNode>("Fallback",
                                                    [](float, Blackboard& blackboard)
                                                    {
                                                        blackboard.Set("fallback", true);
                                                        return NodeStatus::Success;
                                                    }));
    fallback.SetRoot(std::move(selector));
    check(fallback.Tick(0.1f) == NodeStatus::Success && fallback.GetBlackboard().Get<bool>("fallback"),
          "Selector did not reach its successful fallback");

    BehaviorTree repeated("Repeated");
    auto increment = std::make_unique<ActionNode>("Increment",
                                                  [](float, Blackboard& blackboard)
                                                  {
                                                      blackboard.Set("count", blackboard.Get<int>("count") + 1);
                                                      return NodeStatus::Success;
                                                  });
    repeated.SetRoot(std::make_unique<RepeaterNode>(std::move(increment), 2));
    check(repeated.Tick(0.1f) == NodeStatus::Running, "Repeater finished before its second execution");
    check(repeated.Tick(0.1f) == NodeStatus::Success && repeated.GetBlackboard().Get<int>("count") == 2,
          "Repeater did not execute its child twice");

    InverterNode inverter(std::make_unique<ConditionNode>("False", [](const Blackboard&) { return false; }));
    check(inverter.Tick(0.1f, data) == NodeStatus::Success, "Inverter did not invert failure");
    ParallelNode parallel(ParallelNode::Policy::RequireAll);
    parallel.AddChild(std::make_unique<WaitNode>(0.5f));
    parallel.AddChild(std::make_unique<ConditionNode>("False", [](const Blackboard&) { return false; }));
    check(parallel.Tick(0.1f, data) == NodeStatus::Failure, "RequireAll ignored a child failure");

    const AIAgentConfig config;
    check(config.detectionRange == 30.0f && config.attackRange == 15.0f && config.moveSpeed == 5.0f,
          "AI agent configuration defaults changed");
    return failures == 0 ? 0 : 1;
}
