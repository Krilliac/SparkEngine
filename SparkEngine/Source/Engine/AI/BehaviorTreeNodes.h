/**
 * @file BehaviorTreeNodes.h
 * @brief Compatibility include for the canonical public behavior tree definitions.
 */
#pragma once

#include <Spark/BehaviorTreeNodes.h>

#include <cmath>
#include <limits>

namespace Spark::AI
{
    inline constexpr size_t kMaxBehaviorTreeDepth = 64;

    /// Validate SDK composites, decorators and waits before recursive Clone or Tick.
    bool ValidateBehaviorTree(const BTNode* root);

    /// Missing and mistyped keys must remain distinguishable from a valid goal at the origin.
    inline bool ReadBehaviorPosition(const Blackboard& board, const std::string& key, XMFLOAT3& result)
    {
        constexpr float invalid = std::numeric_limits<float>::quiet_NaN();
        result = board.Get<XMFLOAT3>(key, XMFLOAT3{invalid, invalid, invalid});
        return std::isfinite(result.x) && std::isfinite(result.y) && std::isfinite(result.z);
    }
} // namespace Spark::AI
