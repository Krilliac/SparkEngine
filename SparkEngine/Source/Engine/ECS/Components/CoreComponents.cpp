// CoreComponents.cpp
#include "CoreComponents.h"
#include "../../../Core/Platform.h"
#include "../../../Utils/LogMacros.h"
#include "../../../Utils/Validate.h"
#include <array>
#include <cmath>

using namespace DirectX;

namespace
{
    bool IsFiniteVec3(const XMFLOAT3& v) noexcept
    {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }
} // namespace

// ============================================================================
// Transform
// ============================================================================

XMMATRIX Transform::GetLocalMatrix() const
{
    const XMFLOAT3 safeScale = IsFiniteVec3(scale) ? scale : XMFLOAT3{1.0f, 1.0f, 1.0f};
    const XMFLOAT3 safeRotation = IsFiniteVec3(rotation) ? rotation : XMFLOAT3{0.0f, 0.0f, 0.0f};
    const XMFLOAT3 safePosition = IsFiniteVec3(position) ? position : XMFLOAT3{0.0f, 0.0f, 0.0f};

    XMMATRIX scaleMtx = XMMatrixScaling(safeScale.x, safeScale.y, safeScale.z);
    XMMATRIX rotMtx = XMMatrixRotationRollPitchYaw(
        XMConvertToRadians(safeRotation.x), XMConvertToRadians(safeRotation.y), XMConvertToRadians(safeRotation.z));
    XMMATRIX transMtx = XMMatrixTranslation(safePosition.x, safePosition.y, safePosition.z);
    return scaleMtx * rotMtx * transMtx;
}

XMMATRIX Transform::GetWorldMatrix(const entt::registry& registry) const
{
    SPARK_TRACE_ENTER(Spark::LogCategory::ECS);
    XMMATRIX localMtx = GetLocalMatrix();

    if (parent == entt::null)
    {
        return localMtx;
    }

    // Walk up the parent chain to accumulate world transforms.
    // Guard against destroyed/invalid parent handles and cyclic graphs using a fixed
    // stack-allocated visited table (0 heap allocations) so cycles break immediately
    // before compounding transforms.
    constexpr int kMaxHierarchyDepth = 64;
    std::array<EntityID, kMaxHierarchyDepth> seen{};
    int depth = 0;

    XMMATRIX worldMtx = localMtx;
    EntityID current = parent;

    while (current != entt::null && depth < kMaxHierarchyDepth)
    {
        if (!registry.valid(current))
        {
            SPARK_LOG_WARN(Spark::LogCategory::ECS, "Transform parent entity %u is invalid/destroyed at depth %d",
                           static_cast<uint32_t>(current), depth);
            break;
        }

        bool cycleDetected = false;
        for (int i = 0; i < depth; ++i)
        {
            if (seen[static_cast<size_t>(i)] == current)
            {
                cycleDetected = true;
                break;
            }
        }
        if (cycleDetected)
        {
            SPARK_LOG_WARN(Spark::LogCategory::ECS,
                           "Transform hierarchy cycle detected at entity %u (depth %d) - breaking cycle",
                           static_cast<uint32_t>(current), depth);
            break;
        }

        const auto* parentTransform = registry.try_get<Transform>(current);
        if (!parentTransform)
        {
            SPARK_LOG_WARN(Spark::LogCategory::ECS, "Transform parent entity missing Transform component at depth %d",
                           depth);
            break;
        }

        if (parentTransform == this)
        {
            SPARK_LOG_WARN(Spark::LogCategory::ECS,
                           "Transform hierarchy cycle returned to starting Transform at depth %d - breaking cycle",
                           depth);
            break;
        }

        seen[static_cast<size_t>(depth)] = current;
        XMMATRIX parentLocal = parentTransform->GetLocalMatrix();
        worldMtx = worldMtx * parentLocal;
        current = parentTransform->parent;
        ++depth;
    }

    if (depth >= kMaxHierarchyDepth)
    {
        SPARK_LOG_ERROR(Spark::LogCategory::ECS,
                        "Transform hierarchy exceeded max depth (%d) - possible cycle detected", kMaxHierarchyDepth);
    }

    return worldMtx;
}

XMMATRIX Transform::GetWorldMatrix() const
{
    // Legacy overload: returns local matrix only (no hierarchy).
    return GetLocalMatrix();
}
