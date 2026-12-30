#include "CharacterController.h"
#include "../Core/Platform.h"
/**
 * @file CharacterController.cpp
 * @brief Jolt CharacterVirtual wrapper implementation
 * @author Spark Engine Team
 * @date 2025
 */

#include "PhysicsSystem.h"
#include "../Utils/Validate.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/PhysicsSystem.h>

JPH_SUPPRESS_WARNINGS
#include "JoltWarningRestore.h"

#include <algorithm>
#include <cmath>
#include <limits>

using namespace DirectX;

namespace
{
    /// Maximum single-frame simulation step for CharacterController (bounds pause/resume spikes).
    constexpr float kMaxCharacterStepDt = 0.25f;

    bool IsFiniteControllerVec3(const XMFLOAT3& v) noexcept
    {
        const double lengthSq =
            static_cast<double>(v.x) * v.x + static_cast<double>(v.y) * v.y + static_cast<double>(v.z) * v.z;
        return std::isfinite(lengthSq) && lengthSq <= std::numeric_limits<float>::max() / 16.0;
    }

    bool TryNormalizeControllerVec3(const XMFLOAT3& v, JPH::Vec3& outUnit) noexcept
    {
        if (!IsFiniteControllerVec3(v))
        {
            return false;
        }
        const double lenSq =
            static_cast<double>(v.x) * v.x + static_cast<double>(v.y) * v.y + static_cast<double>(v.z) * v.z;
        if (!std::isfinite(lenSq) || lenSq <= 1.0e-12)
        {
            return false;
        }
        const float invLen = static_cast<float>(1.0 / std::sqrt(lenSq));
        outUnit = JPH::Vec3(v.x * invLen, v.y * invLen, v.z * invLen);
        return true;
    }

    bool TryNormalizeControllerQuat(const XMFLOAT4& q, JPH::Quat& outQuat) noexcept
    {
        if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z) || !std::isfinite(q.w))
        {
            return false;
        }
        const double lenSq = static_cast<double>(q.x) * q.x + static_cast<double>(q.y) * q.y +
                             static_cast<double>(q.z) * q.z + static_cast<double>(q.w) * q.w;
        if (!std::isfinite(lenSq) || lenSq <= 1.0e-12)
        {
            return false;
        }
        const float invLen = static_cast<float>(1.0 / std::sqrt(lenSq));
        outQuat = JPH::Quat(q.x * invLen, q.y * invLen, q.z * invLen, q.w * invLen).Normalized();
        return true;
    }
} // namespace

// ============================================================================
// CHARACTER CONTROLLER IMPLEMENTATION
// ============================================================================

CharacterController::CharacterController(PhysicsSystem* physicsSystem, const CharacterControllerDesc& desc)
    : m_physicsSystem(physicsSystem), m_desc(desc)
{
    if (!physicsSystem || !physicsSystem->GetJoltSystem())
    {
        SPARK_LOG_WARN(Spark::LogCategory::Physics,
                       "CharacterController: null %s — deferring initialization to first Update()",
                       !physicsSystem ? "PhysicsSystem" : "JoltSystem");
        m_pendingInit = true;
        return;
    }

    TryInitialize();
}

bool CharacterController::TryInitialize()
{
    if (!m_physicsSystem || !m_physicsSystem->GetJoltSystem())
    {
        return false;
    }

    auto* joltSystem = m_physicsSystem->GetJoltSystem();

    const float safeRadius =
        (IsFiniteControllerVec3({m_desc.radius, 0.0f, 0.0f}) && m_desc.radius > 0.0f) ? m_desc.radius : 0.3f;
    const float safeHeight =
        (IsFiniteControllerVec3({m_desc.height, 0.0f, 0.0f}) && m_desc.height > 0.0f) ? m_desc.height : 1.75f;

    // Create a capsule shape for the character
    // Jolt's capsule is centered at origin along Y, so we offset it upward
    float capsuleHalfHeight = (safeHeight - 2.0f * safeRadius) / 2.0f;
    if (!std::isfinite(capsuleHalfHeight) || capsuleHalfHeight < 0.01f)
    {
        capsuleHalfHeight = 0.01f;
    }

    JPH::RefConst<JPH::Shape> capsuleShape = new JPH::CapsuleShape(capsuleHalfHeight, safeRadius);

    // Offset the shape so the bottom of the capsule is at the character's feet
    float shapeOffset = capsuleHalfHeight + safeRadius;
    JPH::RefConst<JPH::Shape> standingShape =
        new JPH::RotatedTranslatedShape(JPH::Vec3(0.0f, shapeOffset, 0.0f), JPH::Quat::sIdentity(), capsuleShape);

    JPH::Vec3 safeUp(0.0f, 1.0f, 0.0f);
    if (!TryNormalizeControllerVec3(m_desc.up, safeUp))
    {
        safeUp = JPH::Vec3(0.0f, 1.0f, 0.0f);
    }

    JPH::Quat safeRot = JPH::Quat::sIdentity();
    if (!TryNormalizeControllerQuat(m_desc.rotation, safeRot))
    {
        safeRot = JPH::Quat::sIdentity();
    }

    const XMFLOAT3 safePos = IsFiniteControllerVec3(m_desc.position) ? m_desc.position : XMFLOAT3(0.0f, 0.0f, 0.0f);

    // Configure the character
    JPH::CharacterVirtualSettings settings;
    settings.mShape = standingShape;
    settings.mMaxSlopeAngle = (std::isfinite(m_desc.maxSlopeAngle) && m_desc.maxSlopeAngle >= 0.0f)
                                  ? (std::min)(m_desc.maxSlopeAngle, 1.5707963f)
                                  : 0.78f;
    settings.mMass = (IsFiniteControllerVec3({m_desc.mass, 0.0f, 0.0f}) && m_desc.mass > 0.0f) ? m_desc.mass : 80.0f;
    settings.mMaxStrength = (IsFiniteControllerVec3({m_desc.maxStrength, 0.0f, 0.0f}) && m_desc.maxStrength >= 0.0f)
                                ? m_desc.maxStrength
                                : 100.0f;
    settings.mCharacterPadding =
        (IsFiniteControllerVec3({m_desc.characterPadding, 0.0f, 0.0f}) && m_desc.characterPadding >= 0.0f)
            ? m_desc.characterPadding
            : 0.02f;
    settings.mPenetrationRecoverySpeed =
        std::isfinite(m_desc.penetrationRecovery) ? std::clamp(m_desc.penetrationRecovery, 0.0f, 1.0f) : 1.0f;
    settings.mPredictiveContactDistance = (IsFiniteControllerVec3({m_desc.predictiveContactDistance, 0.0f, 0.0f}) &&
                                           m_desc.predictiveContactDistance >= 0.0f)
                                              ? m_desc.predictiveContactDistance
                                              : 0.1f;
    settings.mUp = safeUp;
    settings.mSupportingVolume = JPH::Plane(safeUp, -capsuleHalfHeight); // Inside the character

    // Create the character (RAII-owned via unique_ptr)
    m_joltCharacter = std::make_unique<JPH::CharacterVirtual>(&settings, JPH::RVec3(safePos.x, safePos.y, safePos.z),
                                                              safeRot, 0, joltSystem);

    m_pendingInit = false;
    SPARK_LOG_INFO(Spark::LogCategory::Physics, "CharacterController: deferred initialization succeeded");
    return true;
}

CharacterController::~CharacterController() = default;

void CharacterController::Update(float deltaTime, const XMFLOAT3& gravity)
{
    // Attempt deferred initialization if construction was postponed
    if (m_pendingInit)
    {
        if (!TryInitialize())
        {
            // Still not ready — give up on future retries to avoid log spam
            SPARK_LOG_ERROR(Spark::LogCategory::Physics,
                            "CharacterController: deferred init failed — disabling further retries");
            m_pendingInit = false;
            return;
        }
    }

    if (!std::isfinite(deltaTime) || deltaTime <= 0.0f || !IsFiniteControllerVec3(gravity))
    {
        return;
    }

    if (!m_joltCharacter || !m_physicsSystem || !m_physicsSystem->GetJoltSystem() ||
        !m_physicsSystem->GetTempAllocator())
    {
        return;
    }

    const float clampedDt = (std::min)(deltaTime, kMaxCharacterStepDt);

    auto* character = m_joltCharacter.get();
    auto* joltSystem = m_physicsSystem->GetJoltSystem();

    const JPH::Vec3 up = character->GetUp();
    JPH::Vec3 velocity = character->GetLinearVelocity();
    const float relativeUpSpeed = (velocity - character->GetGroundVelocity()).Dot(up);
    const bool grounded = IsOnGround() && relativeUpSpeed <= 1.0e-4f;
    if (grounded)
    {
        m_jumpConsumed = false;
        m_airJumpsUsed = 0;
        m_jumpGraceRemaining = m_jumpGraceSeconds;
    }
    else
    {
        m_jumpGraceRemaining = (std::max)(0.0f, m_jumpGraceRemaining - clampedDt);
    }

    if (m_jumpPending)
    {
        const bool groundJump = !m_jumpConsumed && (grounded || m_jumpGraceRemaining > 0.0f);
        if (groundJump || m_airJumpsUsed < m_maxAirJumps)
        {
            // Replace the vertical component rather than stacking repeated jump impulses.
            velocity += up * (m_pendingJumpSpeed - velocity.Dot(up));
            character->SetLinearVelocity(velocity);
            CancelJump();
            m_jumpConsumed = true;
            m_jumpGraceRemaining = 0.0f;
            if (!groundJump)
            {
                ++m_airJumpsUsed;
            }
        }
        else
        {
            m_jumpBufferRemaining -= clampedDt;
            if (m_jumpBufferRemaining <= 0.0f)
            {
                CancelJump();
            }
        }
    }

    // Extended update handles ground detection, stairs, and sliding.
    // Jolt uses gravity for body forces only; callers continue integrating their own velocity.
    // Align floor-stick and stair-step vectors with the character's current up axis
    // so custom gravity zones (SetUp) work rather than assuming hardcoded +Y.
    JPH::CharacterVirtual::ExtendedUpdateSettings updateSettings;
    JPH::Vec3 upVec = character->GetUp();
    if (upVec.LengthSq() > 1e-6f)
    {
        upVec = upVec.Normalized();
        updateSettings.mStickToFloorStepDown = -upVec * 0.5f;
        updateSettings.mWalkStairsStepUp = upVec * 0.4f;
        if ((velocity - character->GetGroundVelocity()).Dot(upVec) > 1.0e-4f)
        {
            updateSettings.mStickToFloorStepDown = JPH::Vec3::sZero();
            updateSettings.mWalkStairsStepUp = JPH::Vec3::sZero();
        }
    }

    // Use the broadphase and object layer pair filters from the physics system
    JPH::DefaultBroadPhaseLayerFilter broadPhaseFilter(joltSystem->GetObjectVsBroadPhaseLayerFilter(),
                                                       1 /* MOVING layer */);
    JPH::DefaultObjectLayerFilter objectFilter(joltSystem->GetObjectLayerPairFilter(), 1 /* MOVING layer */);

    const JPH::Vec3 groundVelocity = character->GetGroundVelocity();
    const float inputSpeedSq = velocity.LengthSq();
    character->ExtendedUpdate(clampedDt, JPH::Vec3(gravity.x, gravity.y, gravity.z), updateSettings, broadPhaseFilter,
                              objectFilter, {}, {}, *m_physicsSystem->GetTempAllocator());

    // Static contacts cannot add kinetic energy, including at acute wall/slope creases.
    // Moving platforms retain Jolt's transfer of their velocity to the character.
    const JPH::Vec3 resolvedVelocity = character->GetLinearVelocity();
    const float resolvedSpeedSq = resolvedVelocity.LengthSq();
    if (groundVelocity.IsNearZero() && character->GetGroundVelocity().IsNearZero() && resolvedSpeedSq > inputSpeedSq &&
        resolvedSpeedSq > 0.0f)
    {
        character->SetLinearVelocity(resolvedVelocity * std::sqrt(inputSpeedSq / resolvedSpeedSq));
    }
}

void CharacterController::ConfigureJump(float graceSeconds, float bufferSeconds, uint32_t maxAirJumps)
{
    if (!std::isfinite(graceSeconds) || !std::isfinite(bufferSeconds) || graceSeconds < 0.0f || bufferSeconds < 0.0f)
    {
        return;
    }
    m_jumpGraceSeconds = (std::min)(graceSeconds, 1.0f);
    m_jumpBufferSeconds = (std::min)(bufferSeconds, 1.0f);
    m_maxAirJumps = maxAirJumps;
    m_jumpGraceRemaining = (std::min)(m_jumpGraceRemaining, m_jumpGraceSeconds);
    m_jumpBufferRemaining = (std::min)(m_jumpBufferRemaining, m_jumpBufferSeconds);
}

bool CharacterController::RequestJump(float speed)
{
    if (!std::isfinite(speed) || speed <= 0.0f || !IsFiniteControllerVec3({0.0f, speed, 0.0f}))
    {
        return false;
    }
    m_pendingJumpSpeed = speed;
    m_jumpBufferRemaining = m_jumpBufferSeconds;
    m_jumpPending = true;
    return true;
}

void CharacterController::CancelJump()
{
    m_jumpPending = false;
    m_jumpBufferRemaining = 0.0f;
}

XMFLOAT3 CharacterController::GetPosition() const
{
    if (!m_joltCharacter)
    {
        return m_desc.position;
    }

    auto* character = m_joltCharacter.get();
    JPH::RVec3 pos = character->GetPosition();
    return XMFLOAT3(static_cast<float>(pos.GetX()), static_cast<float>(pos.GetY()), static_cast<float>(pos.GetZ()));
}

void CharacterController::SetPosition(const XMFLOAT3& position)
{
    if (!IsFiniteControllerVec3(position) || !m_joltCharacter)
    {
        return;
    }

    auto* character = m_joltCharacter.get();
    character->SetPosition(JPH::RVec3(position.x, position.y, position.z));
}

XMFLOAT4 CharacterController::GetRotation() const
{
    if (!m_joltCharacter)
    {
        return m_desc.rotation;
    }

    auto* character = m_joltCharacter.get();
    JPH::Quat rot = character->GetRotation();
    return XMFLOAT4(rot.GetX(), rot.GetY(), rot.GetZ(), rot.GetW());
}

void CharacterController::SetRotation(const XMFLOAT4& rotation)
{
    JPH::Quat safeRot = JPH::Quat::sIdentity();
    if (!TryNormalizeControllerQuat(rotation, safeRot) || !m_joltCharacter)
    {
        return;
    }

    auto* character = m_joltCharacter.get();
    character->SetRotation(safeRot);
}

XMFLOAT3 CharacterController::GetLinearVelocity() const
{
    if (!m_joltCharacter)
    {
        return {0.0f, 0.0f, 0.0f};
    }

    auto* character = m_joltCharacter.get();
    JPH::Vec3 vel = character->GetLinearVelocity();
    return XMFLOAT3(vel.GetX(), vel.GetY(), vel.GetZ());
}

void CharacterController::SetLinearVelocity(const XMFLOAT3& velocity)
{
    if (!IsFiniteControllerVec3(velocity) || !m_joltCharacter)
    {
        return;
    }

    auto* character = m_joltCharacter.get();
    character->SetLinearVelocity(JPH::Vec3(velocity.x, velocity.y, velocity.z));
}

CharacterGroundState CharacterController::GetGroundState() const
{
    if (!m_joltCharacter)
    {
        return CharacterGroundState::InAir;
    }

    auto* character = m_joltCharacter.get();
    switch (character->GetGroundState())
    {
    case JPH::CharacterVirtual::EGroundState::OnGround:
        return CharacterGroundState::OnGround;
    case JPH::CharacterVirtual::EGroundState::OnSteepGround:
        return CharacterGroundState::OnSteepGround;
    case JPH::CharacterVirtual::EGroundState::NotSupported:
        return CharacterGroundState::NotSupported;
    case JPH::CharacterVirtual::EGroundState::InAir:
    default:
        return CharacterGroundState::InAir;
    }
}

bool CharacterController::IsOnGround() const
{
    return GetGroundState() == CharacterGroundState::OnGround;
}

XMFLOAT3 CharacterController::GetGroundNormal() const
{
    if (!m_joltCharacter)
    {
        return {0.0f, 1.0f, 0.0f};
    }

    auto* character = m_joltCharacter.get();
    JPH::Vec3 normal = character->GetGroundNormal();
    return XMFLOAT3(normal.GetX(), normal.GetY(), normal.GetZ());
}

XMFLOAT3 CharacterController::GetGroundVelocity() const
{
    if (!m_joltCharacter)
    {
        return {0.0f, 0.0f, 0.0f};
    }

    auto* character = m_joltCharacter.get();
    JPH::Vec3 vel = character->GetGroundVelocity();
    return XMFLOAT3(vel.GetX(), vel.GetY(), vel.GetZ());
}

XMFLOAT3 CharacterController::GetUp() const
{
    if (!m_joltCharacter)
    {
        return m_desc.up;
    }

    auto* character = m_joltCharacter.get();
    JPH::Vec3 up = character->GetUp();
    return XMFLOAT3(up.GetX(), up.GetY(), up.GetZ());
}

void CharacterController::SetUp(const XMFLOAT3& up)
{
    JPH::Vec3 safeUp = JPH::Vec3::sZero();
    if (!TryNormalizeControllerVec3(up, safeUp) || !m_joltCharacter)
    {
        return;
    }

    auto* character = m_joltCharacter.get();
    character->SetUp(safeUp);
}
