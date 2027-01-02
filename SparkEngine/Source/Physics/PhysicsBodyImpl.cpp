#include "../Core/Platform.h"
/**
 * @file PhysicsBodyImpl.cpp
 * @brief PhysicsBody and PhysicsConstraint method implementations
 * @author Spark Engine Team
 * @date 2025
 *
 * Extracted from PhysicsSystem.cpp. Contains all PhysicsBody methods
 * (transform, velocity, forces, mass/material, state, collision groups,
 * interpolation, console helpers) and all PhysicsConstraint methods.
 */

#include "PhysicsBody.h"
#include "PhysicsSystem.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Constraints/Constraint.h>

JPH_SUPPRESS_WARNINGS
#include "JoltWarningRestore.h"

#include <algorithm>
#include <cmath>
#include <sstream>

using namespace DirectX;

// Access physics system via EngineContext service locator instead of raw global
#include "../Core/EngineContext.h"
#include "../Utils/Assert.h"
#include "../Utils/LogMacros.h"

namespace
{
    bool IsFiniteBodyVec3(const XMFLOAT3& v) noexcept
    {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }

    bool IsFiniteBodyMatrix(const XMMATRIX& m) noexcept
    {
        XMFLOAT4X4 stored{};
        XMStoreFloat4x4(&stored, m);
        for (const auto& row : stored.m)
        {
            for (float value : row)
            {
                if (!std::isfinite(value))
                {
                    return false;
                }
            }
        }
        return true;
    }
} // namespace

static PhysicsSystem* GetContextPhysicsSystem()
{
    auto* ctx = EngineContext::Get();
    return ctx ? ctx->GetPhysics() : nullptr;
}

static JPH::BodyInterface* ResolveAddedBodyInterface(const PhysicsBody& body, uint32_t rawBodyId)
{
    const JPH::BodyID bodyId(rawBodyId);
    if (bodyId.IsInvalid())
        return nullptr;
    JPH::PhysicsSystem* jolt = body.ResolveJoltSystem();
    if (!jolt)
        return nullptr;
    auto& bi = jolt->GetBodyInterface();
    return bi.IsAdded(bodyId) ? &bi : nullptr;
}

static bool IsZeroRelativeOffset(const XMFLOAT3& offset)
{
    constexpr float kZeroOffsetLengthSquared = 1.0e-12f;
    return offset.x * offset.x + offset.y * offset.y + offset.z * offset.z <= kZeroOffsetLengthSquared;
}

static XMFLOAT3 QuatToEulerRadians(const JPH::Quat& qInput) noexcept
{
    const JPH::Quat q = qInput.Normalized();
    const float x = q.GetX();
    const float y = q.GetY();
    const float z = q.GetZ();
    const float w = q.GetW();
    const float sinPitchY = 2.0f * (w * y - z * x);
    // Guard the yaw = +-pi/2 gimbal-lock pole so 1-ULP float32 noise in (1 - 2*y^2)
    // never flips atan2(0, -1e-7) to pi on X and Z.
    if (std::abs(sinPitchY) >= 1.0f - 1.0e-5f)
    {
        const float ry = std::copysign(JPH::JPH_PI * 0.5f, sinPitchY);
        const float rx = std::atan2(2.0f * (w * x - y * z), 1.0f - 2.0f * (x * x + z * z));
        return {rx, ry, 0.0f};
    }
    const JPH::Vec3 euler = q.GetEulerAngles();
    return {euler.GetX(), euler.GetY(), euler.GetZ()};
}

// ============================================================================
// PHYSICS BODY IMPLEMENTATION
// ============================================================================

PhysicsBody::PhysicsBody(const PhysicsBodyDesc& desc, uint32_t joltBodyID) : m_desc(desc), m_joltBodyID(joltBodyID)
{
    // Initialize interpolation state from the initial pose (desc.rotation is Euler radians,
    // matching JPH::Quat::sEulerAngles in PhysicsSystem::CreateBody).
    m_previousPosition = desc.position;
    m_currentPosition = desc.position;
    const JPH::Quat joltQuat = JPH::Quat::sEulerAngles(JPH::Vec3(desc.rotation.x, desc.rotation.y, desc.rotation.z));
    m_previousRotation = XMFLOAT4(joltQuat.GetX(), joltQuat.GetY(), joltQuat.GetZ(), joltQuat.GetW());
    m_currentRotation = m_previousRotation;
}

PhysicsBody::~PhysicsBody()
{
    // Body removal from Jolt is handled by PhysicsSystem::RemoveBody()
    // Do not destroy the Jolt body here — PhysicsSystem owns the lifecycle.
}

XMFLOAT3 PhysicsBody::GetPosition() const
{
    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
        return m_desc.position;

    JPH::RVec3 pos = bi->GetPosition(JPH::BodyID(m_joltBodyID));
    return {static_cast<float>(pos.GetX()), static_cast<float>(pos.GetY()), static_cast<float>(pos.GetZ())};
}

void PhysicsBody::SetPosition(const XMFLOAT3& position)
{
    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
    {
        return;
    }

    m_desc.position = position;
    m_currentPosition = position;
    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
    {
        return;
    }

    bi->SetPosition(JPH::BodyID(m_joltBodyID), JPH::RVec3(position.x, position.y, position.z),
                    JPH::EActivation::Activate);
}

XMFLOAT3 PhysicsBody::GetRotation() const
{
    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
    {
        return m_desc.rotation;
    }

    JPH::Quat rot = bi->GetRotation(JPH::BodyID(m_joltBodyID));

    // Convert quaternion to gimbal-safe Euler angles in radians (X, Y, Z)
    return QuatToEulerRadians(rot);
}

void PhysicsBody::SetRotation(const XMFLOAT3& rotation)
{
    if (!std::isfinite(rotation.x) || !std::isfinite(rotation.y) || !std::isfinite(rotation.z))
    {
        return;
    }

    m_desc.rotation = rotation;
    const JPH::Quat quat = JPH::Quat::sEulerAngles(JPH::Vec3(rotation.x, rotation.y, rotation.z));
    m_currentRotation = XMFLOAT4(quat.GetX(), quat.GetY(), quat.GetZ(), quat.GetW());

    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
    {
        return;
    }

    bi->SetRotation(JPH::BodyID(m_joltBodyID), quat, JPH::EActivation::Activate);
}

XMMATRIX PhysicsBody::GetTransform() const
{
    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
    {
        const JPH::Quat quat =
            JPH::Quat::sEulerAngles(JPH::Vec3(m_desc.rotation.x, m_desc.rotation.y, m_desc.rotation.z));
        const XMVECTOR rotVec = XMVectorSet(quat.GetX(), quat.GetY(), quat.GetZ(), quat.GetW());
        const XMMATRIX rotation = XMMatrixRotationQuaternion(rotVec);
        const XMMATRIX translation = XMMatrixTranslation(m_desc.position.x, m_desc.position.y, m_desc.position.z);
        return rotation * translation;
    }

    JPH::RMat44 transform = bi->GetWorldTransform(JPH::BodyID(m_joltBodyID));

    // Convert Jolt's column-major 4x4 matrix (columns = world-space basis axes) to DirectX row-major XMMATRIX
    JPH::Vec4 col0 = transform.GetColumn4(0);
    JPH::Vec4 col1 = transform.GetColumn4(1);
    JPH::Vec4 col2 = transform.GetColumn4(2);
    JPH::Vec3 translation = transform.GetTranslation();

    return {col0.GetX(),
            col0.GetY(),
            col0.GetZ(),
            0.0f,
            col1.GetX(),
            col1.GetY(),
            col1.GetZ(),
            0.0f,
            col2.GetX(),
            col2.GetY(),
            col2.GetZ(),
            0.0f,
            static_cast<float>(translation.GetX()),
            static_cast<float>(translation.GetY()),
            static_cast<float>(translation.GetZ()),
            1.0f};
}

void PhysicsBody::SetTransform(const XMMATRIX& transform)
{
    if (!IsFiniteBodyMatrix(transform))
    {
        return;
    }

    XMVECTOR scale{};
    XMVECTOR rotation{};
    XMVECTOR translation{};
    if (!XMMatrixDecompose(&scale, &rotation, &translation, transform))
    {
        return;
    }

    XMFLOAT3 pos{};
    XMStoreFloat3(&pos, translation);
    if (!IsFiniteBodyVec3(pos))
    {
        return;
    }

    XMFLOAT4 rawQuat{};
    XMStoreFloat4(&rawQuat, rotation);
    if (!std::isfinite(rawQuat.x) || !std::isfinite(rawQuat.y) || !std::isfinite(rawQuat.z) ||
        !std::isfinite(rawQuat.w))
    {
        return;
    }

    const double qLenSq = static_cast<double>(rawQuat.x) * rawQuat.x + static_cast<double>(rawQuat.y) * rawQuat.y +
                          static_cast<double>(rawQuat.z) * rawQuat.z + static_cast<double>(rawQuat.w) * rawQuat.w;
    if (!std::isfinite(qLenSq) || qLenSq <= 1.0e-12)
    {
        return;
    }

    const float invLen = static_cast<float>(1.0 / std::sqrt(qLenSq));
    const JPH::Quat joltQuat =
        JPH::Quat(rawQuat.x * invLen, rawQuat.y * invLen, rawQuat.z * invLen, rawQuat.w * invLen).Normalized();

    m_desc.position = pos;
    m_desc.rotation = QuatToEulerRadians(joltQuat);
    m_currentPosition = pos;
    m_currentRotation = XMFLOAT4(joltQuat.GetX(), joltQuat.GetY(), joltQuat.GetZ(), joltQuat.GetW());

    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
    {
        return;
    }

    bi->SetPositionAndRotation(JPH::BodyID(m_joltBodyID), JPH::RVec3(pos.x, pos.y, pos.z), joltQuat,
                               JPH::EActivation::Activate);
}

// ============================================================================
// PHYSICS BODY INTERPOLATION
// ============================================================================

XMFLOAT3 PhysicsBody::GetInterpolatedPosition(float alpha) const
{
    const float safeAlpha = std::isfinite(alpha) ? std::clamp(alpha, 0.0f, 1.0f) : 1.0f;
    XMVECTOR prev = XMLoadFloat3(&m_previousPosition);
    XMVECTOR curr = XMLoadFloat3(&m_currentPosition);
    XMFLOAT3 result{};
    XMStoreFloat3(&result, XMVectorLerp(prev, curr, safeAlpha));
    return result;
}

XMMATRIX PhysicsBody::GetInterpolatedTransform(float alpha) const
{
    const float safeAlpha = std::isfinite(alpha) ? std::clamp(alpha, 0.0f, 1.0f) : 1.0f;
    XMVECTOR prevPos = XMLoadFloat3(&m_previousPosition);
    XMVECTOR currPos = XMLoadFloat3(&m_currentPosition);
    XMVECTOR interpPos = XMVectorLerp(prevPos, currPos, safeAlpha);

    XMVECTOR prevRot = XMLoadFloat4(&m_previousRotation);
    XMVECTOR currRot = XMLoadFloat4(&m_currentRotation);
    XMVECTOR interpRot = XMQuaternionSlerp(prevRot, currRot, safeAlpha);

    XMMATRIX rotMatrix = XMMatrixRotationQuaternion(interpRot);
    XMFLOAT3 pos{};
    XMStoreFloat3(&pos, interpPos);
    XMMATRIX transMatrix = XMMatrixTranslation(pos.x, pos.y, pos.z);

    return rotMatrix * transMatrix;
}

void PhysicsBody::StoreCurrentState()
{
    m_previousPosition = m_currentPosition;
    m_previousRotation = m_currentRotation;
}

JPH::PhysicsSystem* PhysicsBody::ContextJoltSystem()
{
    auto* sys = GetContextPhysicsSystem();
    return sys ? sys->GetJoltSystem() : nullptr;
}

JPH::PhysicsSystem* PhysicsBody::ResolveJoltSystem() const noexcept
{
    if (m_owningSystem)
    {
        return m_owningSystem->GetJoltSystem();
    }
    return ContextJoltSystem();
}

void PhysicsBody::UpdateCurrentState(const JPH::Body* lockedBody)
{
    // Same guard as HasValidJoltBody(): the body exists and is added to the broadphase.
    if (!lockedBody || !lockedBody->IsInBroadPhase())
    {
        return;
    }

    const JPH::RVec3 pos = lockedBody->GetPosition();
    const JPH::Quat rot = lockedBody->GetRotation();
    m_currentPosition =
        XMFLOAT3(static_cast<float>(pos.GetX()), static_cast<float>(pos.GetY()), static_cast<float>(pos.GetZ()));
    m_desc.position = m_currentPosition;

    const XMFLOAT4 nextQuat(rot.GetX(), rot.GetY(), rot.GetZ(), rot.GetW());
    if (nextQuat.x != m_currentRotation.x || nextQuat.y != m_currentRotation.y || nextQuat.z != m_currentRotation.z ||
        nextQuat.w != m_currentRotation.w)
    {
        m_currentRotation = nextQuat;
        m_desc.rotation = QuatToEulerRadians(rot);
    }
}

XMFLOAT3 PhysicsBody::GetLinearVelocity() const
{
    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
        return m_desc.linearVelocity;

    JPH::Vec3 vel = bi->GetLinearVelocity(JPH::BodyID(m_joltBodyID));
    return {vel.GetX(), vel.GetY(), vel.GetZ()};
}

void PhysicsBody::SetLinearVelocity(const XMFLOAT3& velocity)
{
    if (!IsFiniteBodyVec3(velocity))
    {
        return;
    }
    m_desc.linearVelocity = velocity;
    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
    {
        return;
    }

    bi->SetLinearVelocity(JPH::BodyID(m_joltBodyID), JPH::Vec3(velocity.x, velocity.y, velocity.z));
}

XMFLOAT3 PhysicsBody::GetAngularVelocity() const
{
    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
    {
        return m_desc.angularVelocity;
    }

    JPH::Vec3 vel = bi->GetAngularVelocity(JPH::BodyID(m_joltBodyID));
    return {vel.GetX(), vel.GetY(), vel.GetZ()};
}

void PhysicsBody::SetAngularVelocity(const XMFLOAT3& velocity)
{
    if (!IsFiniteBodyVec3(velocity))
    {
        return;
    }
    m_desc.angularVelocity = velocity;
    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
    {
        return;
    }

    bi->SetAngularVelocity(JPH::BodyID(m_joltBodyID), JPH::Vec3(velocity.x, velocity.y, velocity.z));
}

void PhysicsBody::ApplyForce(const XMFLOAT3& force, const XMFLOAT3& relativePos)
{
    if (!IsFiniteBodyVec3(force) || !IsFiniteBodyVec3(relativePos))
    {
        return;
    }
    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
    {
        return;
    }

    if (IsZeroRelativeOffset(relativePos))
    {
        bi->AddForce(JPH::BodyID(m_joltBodyID), JPH::Vec3(force.x, force.y, force.z));
    }
    else
    {
        // Get body position and add relative offset for world-space application point
        JPH::RVec3 bodyPos = bi->GetPosition(JPH::BodyID(m_joltBodyID));
        JPH::RVec3 worldPoint = bodyPos + JPH::Vec3(relativePos.x, relativePos.y, relativePos.z);
        bi->AddForce(JPH::BodyID(m_joltBodyID), JPH::Vec3(force.x, force.y, force.z), worldPoint);
    }
}

void PhysicsBody::ApplyImpulse(const XMFLOAT3& impulse, const XMFLOAT3& relativePos)
{
    if (!IsFiniteBodyVec3(impulse) || !IsFiniteBodyVec3(relativePos))
    {
        return;
    }
    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
    {
        return;
    }

    if (IsZeroRelativeOffset(relativePos))
    {
        bi->AddImpulse(JPH::BodyID(m_joltBodyID), JPH::Vec3(impulse.x, impulse.y, impulse.z));
    }
    else
    {
        JPH::RVec3 bodyPos = bi->GetPosition(JPH::BodyID(m_joltBodyID));
        JPH::RVec3 worldPoint = bodyPos + JPH::Vec3(relativePos.x, relativePos.y, relativePos.z);
        bi->AddImpulse(JPH::BodyID(m_joltBodyID), JPH::Vec3(impulse.x, impulse.y, impulse.z), worldPoint);
    }
}

void PhysicsBody::ApplyTorque(const XMFLOAT3& torque)
{
    if (!IsFiniteBodyVec3(torque))
    {
        return;
    }
    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
    {
        return;
    }

    bi->AddTorque(JPH::BodyID(m_joltBodyID), JPH::Vec3(torque.x, torque.y, torque.z));
}

void PhysicsBody::ApplyTorqueImpulse(const XMFLOAT3& torque)
{
    if (!IsFiniteBodyVec3(torque))
    {
        return;
    }
    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
    {
        return;
    }

    bi->AddAngularImpulse(JPH::BodyID(m_joltBodyID), JPH::Vec3(torque.x, torque.y, torque.z));
}

float PhysicsBody::GetMass() const
{
    if (!ResolveAddedBodyInterface(*this, m_joltBodyID))
    {
        return m_desc.mass;
    }

    auto* sys = ResolveJoltSystem();
    if (!sys)
    {
        return {};
    }
    JPH::BodyID bodyID(m_joltBodyID);
    JPH::BodyLockRead lock(sys->GetBodyLockInterface(), bodyID);
    if (!lock.Succeeded() || !lock.GetBody().IsDynamic())
    {
        return 0.0f;
    }
    float invMass = lock.GetBody().GetMotionProperties()->GetInverseMass();
    if (invMass == 0.0f)
    {
        return 0.0f;
    }
    return 1.0f / invMass;
}

void PhysicsBody::SetMass(float mass)
{
    if (!std::isfinite(mass) || mass < 0.0f)
    {
        return;
    }
    m_desc.mass = mass;
    if (!ResolveAddedBodyInterface(*this, m_joltBodyID))
    {
        return;
    }

    auto* sys = ResolveJoltSystem();
    if (!sys)
    {
        return;
    }
    JPH::BodyID bodyID(m_joltBodyID);
    JPH::BodyLockWrite lock(sys->GetBodyLockInterface(), bodyID);
    if (lock.Succeeded() && lock.GetBody().IsDynamic() && mass > 0.0f)
    {
        lock.GetBody().GetMotionProperties()->SetInverseMass(1.0f / mass);
    }
}

void PhysicsBody::SetMaterial(const PhysicsMaterial& material)
{
    if (!std::isfinite(material.friction) || !std::isfinite(material.restitution) ||
        !std::isfinite(material.linearDamping) || !std::isfinite(material.angularDamping) ||
        !std::isfinite(material.density))
    {
        return;
    }
    m_desc.material = material;
    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
    {
        return;
    }

    JPH::BodyID bodyID(m_joltBodyID);
    bi->SetFriction(bodyID, material.friction);
    bi->SetRestitution(bodyID, material.restitution);

    auto* sys = ResolveJoltSystem();
    if (!sys)
    {
        return;
    }
    JPH::BodyLockWrite lock(sys->GetBodyLockInterface(), bodyID);
    if (lock.Succeeded() && lock.GetBody().IsDynamic())
    {
        lock.GetBody().GetMotionProperties()->SetLinearDamping(material.linearDamping);
        lock.GetBody().GetMotionProperties()->SetAngularDamping(material.angularDamping);
    }
}

void PhysicsBody::SetActive(bool active)
{
    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
        return;

    if (active)
    {
        bi->ActivateBody(JPH::BodyID(m_joltBodyID));
    }
    else
    {
        bi->DeactivateBody(JPH::BodyID(m_joltBodyID));
    }
}

bool PhysicsBody::IsActive() const
{
    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
        return false;
    return bi->IsActive(JPH::BodyID(m_joltBodyID));
}

void PhysicsBody::SetKinematic(bool kinematic)
{
    m_desc.isKinematic = kinematic;
    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
        return;

    if (kinematic)
    {
        bi->SetMotionType(JPH::BodyID(m_joltBodyID), JPH::EMotionType::Kinematic, JPH::EActivation::Activate);
    }
    else
    {
        bi->SetMotionType(JPH::BodyID(m_joltBodyID), JPH::EMotionType::Dynamic, JPH::EActivation::Activate);
    }
}

bool PhysicsBody::IsKinematic() const
{
    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
        return m_desc.isKinematic;
    return bi->GetMotionType(JPH::BodyID(m_joltBodyID)) == JPH::EMotionType::Kinematic;
}

void PhysicsBody::SetTrigger(bool trigger)
{
    m_desc.isTrigger = trigger;
    auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID);
    if (!bi)
        return;

    if (trigger)
    {
        bi->SetObjectLayer(JPH::BodyID(m_joltBodyID), 2); // TRIGGER layer
    }
    else
    {
        // Restore based on motion type
        JPH::EMotionType mt = bi->GetMotionType(JPH::BodyID(m_joltBodyID));
        bi->SetObjectLayer(JPH::BodyID(m_joltBodyID), mt == JPH::EMotionType::Static ? 0 : 1);
    }
}

bool PhysicsBody::IsTrigger() const
{
    if (!ResolveAddedBodyInterface(*this, m_joltBodyID))
        return m_desc.isTrigger;
    return m_desc.isTrigger;
}

void PhysicsBody::SetCollisionGroup(uint16_t group)
{
    m_collisionGroup = group;
    ApplyCollisionFilter();
}

void PhysicsBody::SetCollisionMask(uint16_t mask)
{
    m_collisionMask = mask;
    ApplyCollisionFilter();
}

void PhysicsBody::ApplyCollisionFilter()
{
    // Jolt uses ObjectLayer + GroupFilter for collision filtering.
    // The group/mask bitmask approach is stored locally and can be used
    // via a custom GroupFilter if needed. For the default setup, object
    // layers handle basic filtering.
}

std::string PhysicsBody::GetInfo() const
{
    std::stringstream ss;
    ss << "Physics Body: " << m_desc.name << "\n";
    ss << "Type: " << PhysicsBodyTypeToString(m_desc.type) << "\n";
    auto pos = GetPosition();
    ss << "Position: (" << pos.x << ", " << pos.y << ", " << pos.z << ")\n";
    ss << "Mass: " << GetMass() << "\n";
    ss << "Active: " << (IsActive() ? "Yes" : "No") << "\n";
    ss << "Kinematic: " << (IsKinematic() ? "Yes" : "No") << "\n";
    ss << "Trigger: " << (IsTrigger() ? "Yes" : "No") << "\n";
    return ss.str();
}

void PhysicsBody::Console_SetProperty(const std::string& property, float value)
{
    if (!std::isfinite(value))
    {
        return;
    }
    if (property == "mass")
    {
        SetMass(value);
    }
    else if (property == "friction")
    {
        m_desc.material.friction = value;
        if (auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID))
        {
            bi->SetFriction(JPH::BodyID(m_joltBodyID), value);
        }
    }
    else if (property == "restitution")
    {
        m_desc.material.restitution = value;
        if (auto* bi = ResolveAddedBodyInterface(*this, m_joltBodyID))
        {
            bi->SetRestitution(JPH::BodyID(m_joltBodyID), value);
        }
    }
}

void PhysicsBody::Console_ApplyForce(float x, float y, float z)
{
    ApplyForce({x, y, z});
}

// ============================================================================
// PHYSICS CONSTRAINT IMPLEMENTATION
// ============================================================================

PhysicsConstraint::PhysicsConstraint(ConstraintType type, JPH::Constraint* joltConstraint)
    : m_type(type), m_joltConstraint(joltConstraint)
{
}

PhysicsConstraint::~PhysicsConstraint()
{
    // WARNING: The constraint MUST be removed from the physics system via
    // PhysicsSystem::RemoveConstraint() BEFORE this destructor runs.
    // Jolt constraints are ref-counted so we just release our reference.
    m_joltConstraint = nullptr;
}

void PhysicsConstraint::SetEnabled(bool enabled)
{
    if (!m_joltConstraint)
        return;
    m_joltConstraint->SetEnabled(enabled);
}

bool PhysicsConstraint::IsEnabled() const
{
    if (!m_joltConstraint)
        return false;
    return m_joltConstraint->GetEnabled();
}

void PhysicsConstraint::SetBreakingThreshold(float threshold)
{
    // Store the threshold for per-frame force checking in PhysicsSystem::Update().
    // When the constraint force exceeds this value, the constraint is removed.
    m_breakingThreshold = threshold;
}

float PhysicsConstraint::GetBreakingThreshold() const
{
    return m_breakingThreshold;
}
