/**
 * @file WorldOriginSystem.cpp
 * @brief Floating-point origin rebasing implementation
 */

#include "WorldOriginSystem.h"
#include "../../Core/FaultIsolation.h"
#include "../ECS/Components/CoreComponents.h"
#include "../../Utils/LogMacros.h"
#include "../../Utils/Validate.h"

#include <cmath>
#include <limits>
#include <entt/entt.hpp>

namespace Spark::World
{
    namespace
    {
        bool FitsFloat(const Double3& value)
        {
            constexpr double limit = std::numeric_limits<float>::max();
            return std::abs(value.x) <= limit && std::abs(value.y) <= limit && std::abs(value.z) <= limit;
        }

        bool IsRootTransform(const entt::registry& registry, const Transform& transform)
        {
            return transform.parent == entt::null || !registry.valid(transform.parent) ||
                   !registry.all_of<Transform>(transform.parent);
        }
    } // namespace

    // ============================================================================
    // Callbacks
    // ============================================================================

    void WorldOriginSystem::RegisterRebaseCallback(OriginRebasedCallback callback)
    {
        if (callback)
        {
            m_callbacks.push_back(std::move(callback));
        }
    }

    // ============================================================================
    // Update
    // ============================================================================

    bool WorldOriginSystem::Update(entt::registry& registry, const DirectX::XMFLOAT3& referencePos)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Scene);
        if (!m_enabled)
        {
            return false;
        }

        // Validate reference position
        if (!std::isfinite(referencePos.x) || !std::isfinite(referencePos.y) || !std::isfinite(referencePos.z))
        {
            SPARK_LOG_ERROR("WorldOrigin",
                            "Update called with non-finite reference position (%.1f, %.1f, %.1f). "
                            "Skipping — this may indicate a physics or transform bug.",
                            referencePos.x, referencePos.y, referencePos.z);
            return false;
        }

        // Calculate distance from current local origin
        const double distance = std::hypot(static_cast<double>(referencePos.x), static_cast<double>(referencePos.y),
                                           static_cast<double>(referencePos.z));
        if (distance > std::numeric_limits<float>::max())
        {
            return false;
        }
        const float dist = static_cast<float>(distance);
        if (dist > m_stats.maxDistanceFromOrigin)
        {
            m_stats.maxDistanceFromOrigin = dist;
        }

        // Check if rebasing is needed
        if (dist < m_threshold)
        {
            return false;
        }

        // Rebase: shift everything so the reference position is near the origin
        if (!TryRebase(registry, referencePos))
        {
            return false;
        }
        m_stats.lastRebaseDistance = dist;
        return true;
    }

    void WorldOriginSystem::ForceRebase(entt::registry& registry, const DirectX::XMFLOAT3& offset)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Scene);
        // Validate offset
        TryRebase(registry, offset);
    }

    // Take a copy because callers can pass a reference to a Transform in this registry.
    bool WorldOriginSystem::TryRebase(entt::registry& registry, DirectX::XMFLOAT3 offset)
    {
        if (offset.x == 0.0f && offset.y == 0.0f && offset.z == 0.0f)
        {
            return false;
        }
        const Double3 next{m_accumulatedOffsetDouble.x + offset.x, m_accumulatedOffsetDouble.y + offset.y,
                           m_accumulatedOffsetDouble.z + offset.z};
        if (!FitsFloat(next))
        {
            return false;
        }

        // Preflight all roots before shifting any entity or notifying external systems.
        auto view = registry.view<Transform>();
        for (auto entity : view)
        {
            const auto& transform = view.get<Transform>(entity);
            const auto& pos = transform.position;
            if (IsRootTransform(registry, transform) &&
                !FitsFloat({static_cast<double>(pos.x) - offset.x, static_cast<double>(pos.y) - offset.y,
                            static_cast<double>(pos.z) - offset.z}))
            {
                return false;
            }
        }

        ShiftAllTransforms(registry, offset);
        m_accumulatedOffsetDouble = next;
        m_accumulatedOffset = ToFloatOrZero(next);
        m_stats.totalRebases++;
        m_stats.currentOffset = m_accumulatedOffset;

        // Notify external systems (physics, audio, particles, navmesh)
        NotifyCallbacks(offset);

        SPARK_LOG_INFO("WorldOrigin", "Rebased origin by (%.1f, %.1f, %.1f). Total offset: (%.1f, %.1f, %.1f)",
                       offset.x, offset.y, offset.z, m_accumulatedOffsetDouble.x, m_accumulatedOffsetDouble.y,
                       m_accumulatedOffsetDouble.z);
        return true;
    }

    // ============================================================================
    // Coordinate Conversion
    // ============================================================================

    DirectX::XMFLOAT3 WorldOriginSystem::LocalToAbsolute(const DirectX::XMFLOAT3& localPos) const
    {
        return ToFloatOrZero(LocalToAbsoluteDouble(localPos));
    }

    DirectX::XMFLOAT3 WorldOriginSystem::ToFloatOrZero(const Double3& position)
    {
        if (!FitsFloat(position))
        {
            return {};
        }
        return {static_cast<float>(position.x), static_cast<float>(position.y), static_cast<float>(position.z)};
    }

    DirectX::XMFLOAT3 WorldOriginSystem::AbsoluteToLocal(const DirectX::XMFLOAT3& absolutePos) const
    {
        return AbsoluteDoubleToLocal({absolutePos.x, absolutePos.y, absolutePos.z});
    }

    // ============================================================================
    // Reset
    // ============================================================================

    void WorldOriginSystem::Reset()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Scene);
        SPARK_LOG_INFO(Spark::LogCategory::Scene, "WorldOriginSystem resetting accumulated offset");
        m_accumulatedOffsetDouble = {0.0, 0.0, 0.0};
        m_accumulatedOffset = {0.0f, 0.0f, 0.0f};
        m_stats = {};
        m_callbacks.clear();
    }

    // ============================================================================
    // Internal
    // ============================================================================

    void WorldOriginSystem::ShiftAllTransforms(entt::registry& registry, const DirectX::XMFLOAT3& offset)
    {
        auto view = registry.view<Transform>();
        for (auto entity : view)
        {
            auto& transform = view.get<Transform>(entity);

            // Shift root entities (no parent, or stale/destroyed parent handle treated as root);
            // valid children inherit the shift via hierarchy.
            if (IsRootTransform(registry, transform))
            {
                transform.position.x -= offset.x;
                transform.position.y -= offset.y;
                transform.position.z -= offset.z;
            }

            // Mark cached world matrices dirty on every shifted/hierarchy MeshRenderer
            if (auto* renderer = registry.try_get<MeshRenderer>(entity))
            {
                renderer->worldMatrixDirty = true;
            }
        }
    }

    void WorldOriginSystem::NotifyCallbacks(const DirectX::XMFLOAT3& offset)
    {
        const auto callbacksSnapshot = m_callbacks;
        for (const auto& callback : callbacksSnapshot)
        {
            SPARK_GUARDED_UPDATE("WorldOrigin:Callback", "Core", { callback(offset); });
        }
    }

} // namespace Spark::World
