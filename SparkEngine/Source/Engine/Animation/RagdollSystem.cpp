/**
 * @file RagdollSystem.cpp
 * @brief Implementation of the ragdoll physics system
 */

#include "RagdollSystem.h"
#include "../../Utils/LogMacros.h"
#include "../../Utils/Validate.h"

#include <algorithm>
#include <sstream>
#include <cmath>

namespace Spark::Animation
{
    namespace
    {
        bool IsFinite(const DirectX::XMFLOAT3& value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }
        bool IsBoneName(const std::string& name)
        {
            return !name.empty() &&
                   std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; });
        }
    } // namespace


    // =============================================================================
    // RagdollDefinition
    // =============================================================================

    void RagdollDefinition::AddBone(const std::string& name, const RagdollBone& bone)
    {
        if (!IsBoneName(name) || !std::isfinite(bone.mass) || bone.mass <= 0.0f || !std::isfinite(bone.radius) ||
            bone.radius <= 0.0f || !std::isfinite(bone.length) || bone.length < 0.0f || !IsFinite(bone.offset) ||
            std::any_of(m_bones.begin(), m_bones.end(), [&name](const auto& b) { return b.boneName == name; }))
        {
            return;
        }
        RagdollBone b = bone;
        b.boneName = name;
        m_bones.push_back(std::move(b));
    }

    void RagdollDefinition::AddJoint(const std::string& parentBone, const std::string& childBone,
                                     const RagdollJointLimit& limits)
    {
        if (!IsBoneName(parentBone) || !IsBoneName(childBone) || parentBone == childBone ||
            !std::isfinite(limits.twistMin) || !std::isfinite(limits.twistMax) || !std::isfinite(limits.swingSpan) ||
            limits.twistMin > limits.twistMax || limits.swingSpan < 0.0f)
        {
            return;
        }
        const auto hasBone = [this](const std::string& name)
        { return std::any_of(m_bones.begin(), m_bones.end(), [&name](const auto& b) { return b.boneName == name; }); };
        if (hasBone(parentBone) && hasBone(childBone))
        {
            m_joints.push_back({parentBone, childBone, limits});
        }
    }

    // =============================================================================
    // RagdollSystem
    // =============================================================================

    RagdollSystem::RagdollSystem() = default;

    void RagdollSystem::Initialize()
    {
        SPARK_TRACE_ENTER(LogCategory::Animation);

        // Register a default humanoid ragdoll definition
        RagdollDefinition humanoid;
        humanoid.AddBone("Hips", {.shape = RagdollShapeType::Box, .radius = 0.15f, .length = 0.2f, .mass = 10.0f});
        humanoid.AddBone("Spine", {.shape = RagdollShapeType::Capsule, .radius = 0.12f, .length = 0.3f, .mass = 8.0f});
        humanoid.AddBone("Chest", {.shape = RagdollShapeType::Capsule, .radius = 0.14f, .length = 0.25f, .mass = 8.0f});
        humanoid.AddBone("Head", {.shape = RagdollShapeType::Sphere, .radius = 0.1f, .mass = 4.0f});
        humanoid.AddBone("UpperArm_L",
                         {.shape = RagdollShapeType::Capsule, .radius = 0.05f, .length = 0.25f, .mass = 3.0f});
        humanoid.AddBone("LowerArm_L",
                         {.shape = RagdollShapeType::Capsule, .radius = 0.04f, .length = 0.22f, .mass = 2.0f});
        humanoid.AddBone("UpperArm_R",
                         {.shape = RagdollShapeType::Capsule, .radius = 0.05f, .length = 0.25f, .mass = 3.0f});
        humanoid.AddBone("LowerArm_R",
                         {.shape = RagdollShapeType::Capsule, .radius = 0.04f, .length = 0.22f, .mass = 2.0f});
        humanoid.AddBone("UpperLeg_L",
                         {.shape = RagdollShapeType::Capsule, .radius = 0.07f, .length = 0.4f, .mass = 5.0f});
        humanoid.AddBone("LowerLeg_L",
                         {.shape = RagdollShapeType::Capsule, .radius = 0.05f, .length = 0.35f, .mass = 3.0f});
        humanoid.AddBone("UpperLeg_R",
                         {.shape = RagdollShapeType::Capsule, .radius = 0.07f, .length = 0.4f, .mass = 5.0f});
        humanoid.AddBone("LowerLeg_R",
                         {.shape = RagdollShapeType::Capsule, .radius = 0.05f, .length = 0.35f, .mass = 3.0f});

        humanoid.AddJoint("Hips", "Spine", {-0.3f, 0.3f, 0.2f});
        humanoid.AddJoint("Spine", "Chest", {-0.2f, 0.2f, 0.15f});
        humanoid.AddJoint("Chest", "Head", {-0.5f, 0.5f, 0.3f});
        humanoid.AddJoint("Chest", "UpperArm_L", {-1.5f, 1.5f, 1.2f});
        humanoid.AddJoint("UpperArm_L", "LowerArm_L", {0.0f, 2.5f, 0.1f});
        humanoid.AddJoint("Chest", "UpperArm_R", {-1.5f, 1.5f, 1.2f});
        humanoid.AddJoint("UpperArm_R", "LowerArm_R", {0.0f, 2.5f, 0.1f});
        humanoid.AddJoint("Hips", "UpperLeg_L", {-1.0f, 0.5f, 0.4f});
        humanoid.AddJoint("UpperLeg_L", "LowerLeg_L", {-2.2f, 0.0f, 0.1f});
        humanoid.AddJoint("Hips", "UpperLeg_R", {-1.0f, 0.5f, 0.4f});
        humanoid.AddJoint("UpperLeg_R", "LowerLeg_R", {-2.2f, 0.0f, 0.1f});

        RegisterDefinition("humanoid", humanoid);
        SPARK_LOG_INFO(Spark::LogCategory::Animation, "RagdollSystem initialized with default humanoid definition");
    }

    void RagdollSystem::Update(float deltaTime)
    {
        SPARK_WARN_IF(LogCategory::Animation, deltaTime < 0.0f, "RagdollSystem::Update called with negative deltaTime");

        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return;
        }
        for (auto& [entityId, instance] : m_instances)
        {
            if (instance.state == RagdollState::Inactive || !HasBoundPhysics(instance))
            {
                continue;
            }

            UpdateBlending(instance, deltaTime);
        }
    }

    void RagdollSystem::RegisterDefinition(const std::string& name, const RagdollDefinition& def)
    {
        SPARK_LOG_DEBUG(Spark::LogCategory::Animation, "Registering ragdoll definition '%s' (%zu bones, %zu joints)",
                        name.c_str(), def.GetBones().size(), def.GetJoints().size());
        if (!name.empty() && !def.GetBones().empty())
        {
            m_definitions[name] = def;
        }
    }

    void RagdollSystem::ActivateRagdoll(uint32_t entityId, const std::string& defName, float blendTime)
    {
        SPARK_TRACE_ENTER(LogCategory::Animation);

        auto defIt = m_definitions.find(defName);
        if (defIt == m_definitions.end())
        {
            SPARK_LOG_WARN(Spark::LogCategory::Animation, "ActivateRagdoll: definition '%s' not found for entity %u",
                           defName.c_str(), entityId);
            return;
        }

        SPARK_LOG_INFO(Spark::LogCategory::Animation, "Activating ragdoll '%s' on entity %u (blendTime=%.2f)",
                       defName.c_str(), entityId, blendTime);

        if (!std::isfinite(blendTime) || blendTime < 0.0f || defIt->second.GetBones().empty())
        {
            return;
        }
        RagdollInstance instance;
        instance.entityId = entityId;
        instance.definitionName = defName;
        instance.state = (blendTime > 0.0f) ? RagdollState::BlendingIn : RagdollState::Active;
        instance.blendDuration = blendTime;
        instance.blendTimer = 0.0f;
        instance.blendWeight = (blendTime > 0.0f) ? 0.0f : 1.0f;

        // Activation remains pending until the physics backend binds every required bone.

        m_instances[entityId] = std::move(instance);
    }

    void RagdollSystem::DeactivateRagdoll(uint32_t entityId, float blendTime)
    {
        SPARK_TRACE_ENTER(LogCategory::Animation);

        auto it = m_instances.find(entityId);
        if (it == m_instances.end())
        {
            SPARK_LOG_DEBUG(Spark::LogCategory::Animation, "DeactivateRagdoll: no ragdoll instance for entity %u",
                            entityId);
            return;
        }

        SPARK_LOG_INFO(Spark::LogCategory::Animation, "Deactivating ragdoll on entity %u (blendTime=%.2f)", entityId,
                       blendTime);

        if (!std::isfinite(blendTime) || blendTime < 0.0f)
        {
            return;
        }
        if (blendTime > 0.0f)
        {
            it->second.state = RagdollState::BlendingOut;
            it->second.blendDuration = blendTime;
            it->second.blendTimer = 0.0f;
        }
        else
        {
            it->second.state = RagdollState::Inactive;
            it->second.blendWeight = 0.0f;
        }
    }

    void RagdollSystem::ActivatePartialRagdoll(uint32_t entityId, const std::string& defName,
                                               const std::vector<std::string>& boneNames, float blendTime)
    {
        auto defIt = m_definitions.find(defName);
        if (defIt == m_definitions.end())
        {
            return;
        }

        if (!std::isfinite(blendTime) || blendTime < 0.0f || boneNames.empty())
        {
            return;
        }
        for (const auto& name : boneNames)
        {
            if (!IsBoneName(name) || std::none_of(defIt->second.GetBones().begin(), defIt->second.GetBones().end(),
                                                  [&name](const auto& bone) { return bone.boneName == name; }))
            {
                return;
            }
        }
        RagdollInstance instance;
        instance.entityId = entityId;
        instance.definitionName = defName;
        instance.state = RagdollState::Partial;
        instance.blendDuration = blendTime;
        instance.blendTimer = 0.0f;
        instance.blendWeight = 0.0f;
        instance.partialBones = boneNames;

        m_instances[entityId] = std::move(instance);
    }

    void RagdollSystem::ApplyImpulse(uint32_t entityId, const std::string& boneName, const DirectX::XMFLOAT3& impulse)
    {
        auto it = m_instances.find(entityId);
        if (it == m_instances.end() || it->second.state == RagdollState::Inactive)
        {
            return;
        }

        if (!IsBoneName(boneName) || !IsFinite(impulse))
        {
            return;
        }
        auto bodyIt = it->second.bones.find(boneName);
        const auto defIt = m_definitions.find(it->second.definitionName);
        if (bodyIt == it->second.bones.end() || !bodyIt->second.body || !bodyIt->second.applyImpulse ||
            defIt == m_definitions.end())
        {
            return;
        }
        if (it->second.state == RagdollState::Partial &&
            std::find(it->second.partialBones.begin(), it->second.partialBones.end(), boneName) ==
                it->second.partialBones.end())
        {
            return;
        }
        const auto& definitions = defIt->second.GetBones();
        const auto bone = std::find_if(definitions.begin(), definitions.end(),
                                       [&boneName](const auto& candidate) { return candidate.boneName == boneName; });
        if (bone == definitions.end() || !std::isfinite(bone->mass) || bone->mass <= 0.0f)
        {
            return;
        }
        auto& physics = bodyIt->second;
        const DirectX::XMFLOAT3 velocity{physics.linearVelocity.x + impulse.x / bone->mass,
                                         physics.linearVelocity.y + impulse.y / bone->mass,
                                         physics.linearVelocity.z + impulse.z / bone->mass};
        if (!IsFinite(velocity) || !physics.applyImpulse(physics.body, impulse))
        {
            return;
        }
        physics.appliedImpulse = impulse;
        physics.linearVelocity = velocity;
    }

    bool RagdollSystem::BindBonePhysics(
        uint32_t entityId, const std::string& boneName, Spark::PhysicsHandle body,
        std::function<bool(Spark::PhysicsHandle, const DirectX::XMFLOAT3&)> applyImpulse)
    {
        auto it = m_instances.find(entityId);
        if (it == m_instances.end() || !IsBoneName(boneName))
        {
            return false;
        }
        const auto def = m_definitions.find(it->second.definitionName);
        if (def == m_definitions.end() ||
            std::none_of(def->second.GetBones().begin(), def->second.GetBones().end(),
                         [&boneName](const auto& bone) { return bone.boneName == boneName; }))
        {
            return false;
        }
        if (!body || !applyImpulse)
        {
            it->second.bones.erase(boneName);
            return false;
        }
        it->second.bones[boneName] = {body, std::move(applyImpulse), {0, 0, 0}, {0, 0, 0}};
        return true;
    }

    bool RagdollSystem::GetBoneMotion(uint32_t entityId, const std::string& boneName, DirectX::XMFLOAT3& appliedImpulse,
                                      DirectX::XMFLOAT3& linearVelocity) const
    {
        const auto it = m_instances.find(entityId);
        if (it == m_instances.end())
        {
            return false;
        }
        const auto bone = it->second.bones.find(boneName);
        if (bone == it->second.bones.end())
        {
            return false;
        }
        appliedImpulse = bone->second.appliedImpulse;
        linearVelocity = bone->second.linearVelocity;
        return true;
    }

    bool RagdollSystem::HasBoundPhysics(const RagdollInstance& instance) const
    {
        const auto def = m_definitions.find(instance.definitionName);
        if (def == m_definitions.end())
        {
            return false;
        }
        const auto bound = [&instance](const std::string& name)
        {
            const auto it = instance.bones.find(name);
            return it != instance.bones.end() && it->second.body && static_cast<bool>(it->second.applyImpulse);
        };
        if (instance.state == RagdollState::Partial)
        {
            return !instance.partialBones.empty() &&
                   std::all_of(instance.partialBones.begin(), instance.partialBones.end(), bound);
        }
        return !def->second.GetBones().empty() &&
               std::all_of(def->second.GetBones().begin(), def->second.GetBones().end(),
                           [&bound](const auto& bone) { return bound(bone.boneName); });
    }

    bool RagdollSystem::IsRagdollActive(uint32_t entityId) const
    {
        auto it = m_instances.find(entityId);
        return it != m_instances.end() && it->second.state != RagdollState::Inactive && HasBoundPhysics(it->second);
    }

    RagdollState RagdollSystem::GetRagdollState(uint32_t entityId) const
    {
        auto it = m_instances.find(entityId);
        return it != m_instances.end() && HasBoundPhysics(it->second) ? it->second.state : RagdollState::Inactive;
    }

    float RagdollSystem::GetBlendWeight(uint32_t entityId) const
    {
        auto it = m_instances.find(entityId);
        return it != m_instances.end() && HasBoundPhysics(it->second) ? it->second.blendWeight : 0.0f;
    }

    void RagdollSystem::UpdateBlending(RagdollInstance& instance, float deltaTime)
    {
        if (instance.state == RagdollState::BlendingIn)
        {
            instance.blendTimer += deltaTime;
            float t = (instance.blendDuration > 0.0f) ? (instance.blendTimer / instance.blendDuration) : 1.0f;
            instance.blendWeight = std::clamp(t, 0.0f, 1.0f);

            if (instance.blendTimer >= instance.blendDuration)
            {
                instance.state = RagdollState::Active;
                instance.blendWeight = 1.0f;
            }
        }
        else if (instance.state == RagdollState::BlendingOut)
        {
            instance.blendTimer += deltaTime;
            float t = (instance.blendDuration > 0.0f) ? (instance.blendTimer / instance.blendDuration) : 1.0f;
            instance.blendWeight = std::clamp(1.0f - t, 0.0f, 1.0f);

            if (instance.blendTimer >= instance.blendDuration)
            {
                instance.state = RagdollState::Inactive;
                instance.blendWeight = 0.0f;
            }
        }
        else if (instance.state == RagdollState::Partial)
        {
            instance.blendTimer += deltaTime;
            float t = (instance.blendDuration > 0.0f) ? (instance.blendTimer / instance.blendDuration) : 1.0f;
            instance.blendWeight = std::clamp(t, 0.0f, 1.0f);

            // Auto-deactivate partial ragdoll after a timeout
            if (instance.blendTimer >= instance.blendDuration + 1.0f)
            {
                instance.state = RagdollState::BlendingOut;
                instance.blendDuration = 0.3f;
                instance.blendTimer = 0.0f;
            }
        }
    }

    std::string RagdollSystem::Console_GetStatus() const
    {
        std::ostringstream oss;
        oss << "=== Ragdoll System ===\n";
        oss << "Definitions: " << m_definitions.size() << "\n";
        for (const auto& [name, def] : m_definitions)
        {
            oss << "  " << name << ": " << def.GetBones().size() << " bones, " << def.GetJoints().size() << " joints\n";
        }
        oss << "Active instances: "
            << std::count_if(m_instances.begin(), m_instances.end(),
                             [this](const auto& entry) { return IsRagdollActive(entry.first); })
            << "\n";
        for (const auto& [entityId, instance] : m_instances)
        {
            const char* stateNames[] = {"Inactive", "BlendingIn", "Active", "BlendingOut", "Partial"};
            oss << "  Entity " << entityId << ": " << stateNames[static_cast<int>(GetRagdollState(entityId))]
                << " (blend=" << GetBlendWeight(entityId) << ")\n";
        }
        return oss.str();
    }

} // namespace Spark::Animation
