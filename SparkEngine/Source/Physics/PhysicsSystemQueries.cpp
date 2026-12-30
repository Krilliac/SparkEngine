#include "../Core/Platform.h"
/**
 * @file PhysicsSystemQueries.cpp
 * @brief Body lifecycle, debug rendering, materials, metrics, buoyancy, state
 *        serialization, group filters, compound shapes, and center-of-mass for PhysicsSystem
 * @author Spark Engine Team
 * @date 2025
 *
 * Constraint creation lives in PhysicsConstraints.cpp.
 * Constraint motor control lives in PhysicsMotorControl.cpp.
 * Spatial queries (raycast, overlap, sweep) live in PhysicsSpatialQueries*.cpp.
 */

#include "PhysicsSystem.h"
#include "Utils/Assert.h"
#include "../Utils/LogMacros.h"
#include "../Utils/SparkConsole.h"
#include "../Utils/Validate.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/CollisionGroup.h>
#include <Jolt/Physics/Collision/GroupFilterTable.h>
#include <Jolt/Physics/Collision/Shape/MutableCompoundShape.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Constraints/TwoBodyConstraint.h>
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>

JPH_SUPPRESS_WARNINGS
#include "JoltWarningRestore.h"

#include <algorithm>
#include <cmath>
#include <mutex>

using namespace DirectX;

namespace
{
    bool IsFiniteDescVec3(const XMFLOAT3& v) noexcept
    {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }

    XMFLOAT3 SanitizeDescVec3(const XMFLOAT3& v, const XMFLOAT3& fallback = {0.0f, 0.0f, 0.0f}) noexcept
    {
        return IsFiniteDescVec3(v) ? v : fallback;
    }

    float SanitizeDescScalar(float value, float fallback) noexcept
    {
        return std::isfinite(value) ? value : fallback;
    }
} // namespace

// Legacy global removed — PhysicsBodyImpl now uses EngineContext::Get()->GetPhysics()

// ============================================================================
// BODY CREATION / REMOVAL
// ============================================================================

std::shared_ptr<PhysicsBody> PhysicsSystem::CreateBody(const PhysicsBodyDesc& desc)
{
    SPARK_TRACE_ENTER(Spark::LogCategory::Physics);
    SPARK_VALIDATE_NOT_NULL_RET(Spark::LogCategory::Physics, m_joltSystem, nullptr);

    if (!IsFiniteDescVec3(desc.position) || !IsFiniteDescVec3(desc.rotation))
    {
        SPARK_LOG_WARN(Spark::LogCategory::Physics, "CreateBody('%s') rejected due to non-finite position or rotation",
                       desc.name.c_str());
        return nullptr;
    }

    PhysicsBodyDesc sanitizedDesc = desc;
    sanitizedDesc.linearVelocity = SanitizeDescVec3(desc.linearVelocity);
    sanitizedDesc.angularVelocity = SanitizeDescVec3(desc.angularVelocity);
    sanitizedDesc.mass = (std::isfinite(desc.mass) && desc.mass >= 0.0f) ? desc.mass : 0.0f;
    sanitizedDesc.material.friction = SanitizeDescScalar(desc.material.friction, 0.5f);
    sanitizedDesc.material.restitution = SanitizeDescScalar(desc.material.restitution, 0.1f);
    sanitizedDesc.material.linearDamping = SanitizeDescScalar(desc.material.linearDamping, 0.1f);
    sanitizedDesc.material.angularDamping = SanitizeDescScalar(desc.material.angularDamping, 0.1f);
    sanitizedDesc.material.density = SanitizeDescScalar(desc.material.density, 1.0f);
    sanitizedDesc.gravityFactor = SanitizeDescScalar(desc.gravityFactor, 1.0f);
    sanitizedDesc.maxLinearVelocity =
        (std::isfinite(desc.maxLinearVelocity) && desc.maxLinearVelocity > 0.0f) ? desc.maxLinearVelocity : 500.0f;
    sanitizedDesc.maxAngularVelocity = (std::isfinite(desc.maxAngularVelocity) && desc.maxAngularVelocity > 0.0f)
                                           ? desc.maxAngularVelocity
                                           : 47.12389f;

    // Create collision shape
    void* shapePtr = CreateCollisionShape(sanitizedDesc.shape);
    if (!shapePtr)
    {
        return nullptr;
    }

    auto* shapeRef = static_cast<JPH::ShapeRefC*>(shapePtr);

    // Determine motion type
    JPH::EMotionType motionType = JPH::EMotionType::Dynamic;
    if (sanitizedDesc.type == PhysicsBodyType::Static || (sanitizedDesc.mass <= 0.0f && !sanitizedDesc.isKinematic))
    {
        motionType = JPH::EMotionType::Static;
    }
    else if (sanitizedDesc.isKinematic || sanitizedDesc.type == PhysicsBodyType::Kinematic)
    {
        motionType = JPH::EMotionType::Kinematic;
    }

    // Determine object layer
    JPH::ObjectLayer objectLayer = 1; // MOVING
    if (motionType == JPH::EMotionType::Static)
    {
        objectLayer = 0; // NON_MOVING
    }
    if (sanitizedDesc.isTrigger)
    {
        objectLayer = 2; // TRIGGER
    }

    // Create body settings
    JPH::BodyCreationSettings bodySettings(
        *shapeRef, JPH::RVec3(sanitizedDesc.position.x, sanitizedDesc.position.y, sanitizedDesc.position.z),
        JPH::Quat::sEulerAngles(
            JPH::Vec3(sanitizedDesc.rotation.x, sanitizedDesc.rotation.y, sanitizedDesc.rotation.z)),
        motionType, objectLayer);

    // Set material properties
    bodySettings.mFriction = sanitizedDesc.material.friction;
    bodySettings.mRestitution = sanitizedDesc.material.restitution;
    bodySettings.mLinearDamping = sanitizedDesc.material.linearDamping;
    bodySettings.mAngularDamping = sanitizedDesc.material.angularDamping;

    // Set mass for dynamic bodies
    if (motionType == JPH::EMotionType::Dynamic && sanitizedDesc.mass > 0.0f)
    {
        bodySettings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        bodySettings.mMassPropertiesOverride.mMass = sanitizedDesc.mass;
    }

    // Set initial velocities
    if (motionType == JPH::EMotionType::Dynamic)
    {
        bodySettings.mLinearVelocity =
            JPH::Vec3(sanitizedDesc.linearVelocity.x, sanitizedDesc.linearVelocity.y, sanitizedDesc.linearVelocity.z);
        bodySettings.mAngularVelocity = JPH::Vec3(sanitizedDesc.angularVelocity.x, sanitizedDesc.angularVelocity.y,
                                                  sanitizedDesc.angularVelocity.z);
    }

    // Set trigger (sensor) flag
    if (sanitizedDesc.isTrigger)
    {
        bodySettings.mIsSensor = true;
    }

    // Set CCD / motion quality
    if (sanitizedDesc.motionQuality == MotionQuality::LinearCast)
    {
        bodySettings.mMotionQuality = JPH::EMotionQuality::LinearCast;
    }

    // Set allowed degrees of freedom
    bodySettings.mAllowedDOFs = static_cast<JPH::EAllowedDOFs>(static_cast<uint8_t>(sanitizedDesc.allowedDOFs));

    // Set gravity factor
    bodySettings.mGravityFactor = sanitizedDesc.gravityFactor;

    // Set velocity limits
    bodySettings.mMaxLinearVelocity = sanitizedDesc.maxLinearVelocity;
    bodySettings.mMaxAngularVelocity = sanitizedDesc.maxAngularVelocity;

    // Set collision group filtering (GroupFilterTable)
    if (sanitizedDesc.collisionGroupDesc.groupFilterID != 0 &&
        sanitizedDesc.collisionGroupDesc.groupFilterID <= m_groupFilterTables.size())
    {
        auto* tableRef = static_cast<JPH::Ref<JPH::GroupFilterTable>*>(
            m_groupFilterTables[sanitizedDesc.collisionGroupDesc.groupFilterID - 1]);
        bodySettings.mCollisionGroup.SetGroupFilter(tableRef->GetPtr());
        bodySettings.mCollisionGroup.SetGroupID(sanitizedDesc.collisionGroupDesc.groupID);
        bodySettings.mCollisionGroup.SetSubGroupID(sanitizedDesc.collisionGroupDesc.subGroupID);
    }

    // Create the body via Jolt
    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    JPH::BodyID bodyID = bodyInterface.CreateAndAddBody(bodySettings, JPH::EActivation::Activate);

    if (bodyID.IsInvalid())
    {
        SPARK_LOG_ERROR(Spark::LogCategory::Physics, "Failed to create Jolt body: %s", sanitizedDesc.name.c_str());
        return nullptr;
    }

    const uint32_t rawBodyID = bodyID.GetIndexAndSequenceNumber();
    PurgeBodyTracking(rawBodyID);

    // Create the PhysicsBody wrapper
    auto body = std::make_shared<PhysicsBody>(sanitizedDesc, rawBodyID);
    body->SetOwningSystem(this);
    body->SetCollisionGroup(sanitizedDesc.collisionGroup);
    body->SetCollisionMask(sanitizedDesc.collisionMask);

    // Store user data on the Jolt body for collision lookup
    bodyInterface.SetUserData(bodyID, reinterpret_cast<uint64_t>(body.get()));

    m_bodies.push_back(body);
    m_bodyIDMap[rawBodyID] = body.get();
    m_bodyInstanceIds[rawBodyID] = m_nextBodyInstanceId++;

    if (!sanitizedDesc.name.empty())
    {
        m_namedBodies[sanitizedDesc.name] = body;
    }

    Spark::SimpleConsole::GetInstance().LogInfo("Created physics body: " + sanitizedDesc.name);
    return body;
}

void PhysicsSystem::RemoveBody(std::shared_ptr<PhysicsBody> body)
{
    if (!body)
        return;

    // ID sequences restart per world. Only an owned handle may touch this world's
    // constraints, vehicles, ID maps or Jolt bodies, even if the raw ID matches.
    const auto owned = std::find(m_bodies.begin(), m_bodies.end(), body);
    if (owned == m_bodies.end())
    {
        if (!m_joltSystem && !m_warnedRemoveAfterTeardown)
        {
            m_warnedRemoveAfterTeardown = true;
            SPARK_LOG_WARN(Spark::LogCategory::Physics,
                           "RemoveBody('%s') called after the Jolt world was destroyed - no-op "
                           "(caller should release physics bodies before PhysicsSystem::Shutdown; "
                           "further occurrences suppressed)",
                           body->GetName().c_str());
        }
        return;
    }

    const JPH::BodyID removedBodyID(body->GetJoltBodyID());
    for (auto* vehicle : m_vehicles)
    {
        if (vehicle && vehicle->GetBody() == body)
            vehicle->DetachFromPhysicsSystem();
    }
    std::erase_if(m_vehicles,
                  [body](VehiclePhysics* vehicle) { return vehicle == nullptr || vehicle->GetBody() == body; });

    if (m_joltSystem && !removedBodyID.IsInvalid())
    {
        // Jolt's couplings retain their hinge/slider constraints, but those retain raw body
        // pointers. Remove dependent couplings before destroying a third (support) body.
        const auto touches = [removedBodyID](const std::shared_ptr<PhysicsConstraint>& joint)
        {
            auto* native = joint ? joint->GetJoltConstraint() : nullptr;
            if (!native || native->GetType() != JPH::EConstraintType::TwoBodyConstraint)
            {
                return false;
            }
            auto* pair = static_cast<JPH::TwoBodyConstraint*>(native);
            return pair->GetBody1()->GetID() == removedBodyID || pair->GetBody2()->GetID() == removedBodyID;
        };
        const auto detach = [this](const std::shared_ptr<PhysicsConstraint>& joint)
        {
            m_joltSystem->RemoveConstraint(joint->GetJoltConstraint());
            joint->DetachFromJolt();
        };
        for (const auto& joint : m_constraints)
        {
            if (joint && joint->GetJoltConstraint() && (touches(joint->m_driverA) || touches(joint->m_driverB)))
            {
                detach(joint);
            }
        }
        std::erase_if(m_constraints,
                      [&](const auto& joint)
                      {
                          if (touches(joint))
                          {
                              detach(joint);
                          }
                          return !joint || !joint->GetJoltConstraint();
                      });
    }

    if (m_joltSystem)
    {
        // Remove from Jolt world
        auto& bodyInterface = m_joltSystem->GetBodyInterface();
        JPH::BodyID bodyID(body->GetJoltBodyID());
        if (!bodyID.IsInvalid() && bodyInterface.IsAdded(bodyID))
        {
            bodyInterface.RemoveBody(bodyID);
            bodyInterface.DestroyBody(bodyID);
        }
    }

    // Purge ID map, active/in-flight trigger overlaps, pending listener contacts, and surface velocities.
    PurgeBodyTracking(body->GetJoltBodyID());

    // Remove from named bodies
    const std::string& name = body->GetName();
    if (!name.empty())
    {
        m_namedBodies.erase(name);
    }

    m_bodies.erase(owned);

    body->DetachFromJolt();
}

void PhysicsSystem::DetachSoftBodies()
{
    for (auto* softBody : m_softBodies)
    {
        softBody->DetachFromPhysicsSystem();
    }
    m_softBodies.clear();
}

void PhysicsSystem::RemoveAllBodies()
{
    for (VehiclePhysics* vehicle : m_vehicles)
    {
        if (vehicle)
            vehicle->DetachFromPhysicsSystem();
    }
    m_vehicles.clear();
    if (m_joltSystem)
    {
        for (auto& constraint : m_constraints)
        {
            if (constraint && constraint->GetJoltConstraint())
            {
                m_joltSystem->RemoveConstraint(constraint->GetJoltConstraint());
                constraint->DetachFromJolt();
            }
        }
    }
    for (auto& constraint : m_constraints)
    {
        if (constraint)
            constraint->DetachFromJolt();
    }
    m_constraints.clear();
    DetachSoftBodies();
    if (m_joltSystem)
    {
        auto& bodyInterface = m_joltSystem->GetBodyInterface();
        for (auto& body : m_bodies)
        {
            if (body)
            {
                JPH::BodyID bodyID(body->GetJoltBodyID());
                if (!bodyID.IsInvalid() && bodyInterface.IsAdded(bodyID))
                {
                    bodyInterface.RemoveBody(bodyID);
                    bodyInterface.DestroyBody(bodyID);
                }
                body->DetachFromJolt();
            }
        }
    }
    else
    {
        for (auto& body : m_bodies)
        {
            if (body)
            {
                body->DetachFromJolt();
            }
        }
    }

    m_bodies.clear();
    m_namedBodies.clear();
    PurgeAllBodyTracking();
}

void PhysicsSystem::RegisterVehicle(VehiclePhysics* vehicle)
{
    m_vehicles.push_back(vehicle);
}

void PhysicsSystem::UnregisterVehicle(VehiclePhysics* vehicle)
{
    std::erase(m_vehicles, vehicle);
}

// ============================================================================
// CHARACTER CONTROLLER
// ============================================================================

std::unique_ptr<CharacterController> PhysicsSystem::CreateCharacterController(const CharacterControllerDesc& desc)
{
    return std::make_unique<CharacterController>(this, desc);
}

std::unique_ptr<VehiclePhysics> PhysicsSystem::CreateVehicle(std::shared_ptr<PhysicsBody> body, const VehicleDesc& desc)
{
    auto vehicle = std::make_unique<VehiclePhysics>(this, body, desc);
    if (!vehicle->IsValid())
    {
        return nullptr; // the constructor logged why
    }
    return vehicle;
}

std::unique_ptr<Ragdoll> PhysicsSystem::CreateRagdoll(const RagdollDesc& desc)
{
    return std::make_unique<Ragdoll>(this, desc);
}

std::unique_ptr<SoftBody> PhysicsSystem::CreateSoftBody(const SoftBodyDesc& desc)
{
    return std::make_unique<SoftBody>(this, desc);
}

void PhysicsSystem::SetSurfaceVelocity(std::shared_ptr<PhysicsBody> body, const XMFLOAT3& velocity)
{
    if (!body || !IsFiniteDescVec3(velocity))
    {
        return;
    }

    uint32_t bodyID = body->GetJoltBodyID();

    // Store surface velocity for lookup by the contact listener.
    // The SparkContactListener reads this map during OnContactAdded/OnContactPersisted
    // and applies it to ContactSettings::mRelativeLinearSurfaceVelocity.
    std::lock_guard<std::mutex> lock(m_surfaceVelocityMutex);

    if (velocity.x == 0.0f && velocity.y == 0.0f && velocity.z == 0.0f)
    {
        m_surfaceVelocities.erase(bodyID);
    }
    else
    {
        m_surfaceVelocities[bodyID] = velocity;
    }
}

// ============================================================================
// DEBUG RENDERING
// ============================================================================

void PhysicsSystem::SetDebugDrawMode(int mode)
{
    m_debugDrawEnabled = (mode != 0);
}

void PhysicsSystem::RenderDebug()
{
    if (!m_joltSystem || !m_debugDrawEnabled)
        return;

    // Iterate all bodies and collect debug visualization data.
    // The PhysicsDebugRenderer data collector (separate class) can be used by
    // the graphics engine to render wireframes, AABBs, velocity vectors, etc.
    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    for (const auto& body : m_bodies)
    {
        if (!body)
            continue;
        JPH::BodyID bodyID(body->GetJoltBodyID());
        if (!bodyInterface.IsAdded(bodyID))
            continue;

        // Get body world-space bounds via TransformedShape
        JPH::TransformedShape ts = bodyInterface.GetTransformedShape(bodyID);
        JPH::AABox aabb = ts.GetWorldSpaceBounds();
        bool isActive = bodyInterface.IsActive(bodyID);

        // Update metrics with debug info
        if (isActive)
        {
            std::lock_guard<std::mutex> lock(m_metricsMutex);
            m_metrics.activeRigidBodies++;
        }

        (void)aabb; // Consumed by the debug renderer when wired to graphics
    }
}

// ============================================================================
// MATERIAL MANAGEMENT
// ============================================================================

void PhysicsSystem::RegisterMaterial(const std::string& name, const PhysicsMaterial& material)
{
    m_materials[name] = material;
}

const PhysicsMaterial* PhysicsSystem::GetMaterial(const std::string& name) const
{
    auto it = m_materials.find(name);
    return (it != m_materials.end()) ? &it->second : nullptr;
}

// ============================================================================
// METRICS
// ============================================================================

PhysicsSystem::PhysicsMetrics PhysicsSystem::GetMetrics() const
{
    std::lock_guard<std::mutex> lock(m_metricsMutex);
    return m_metrics;
}

// ============================================================================
// BUOYANCY
// ============================================================================

void PhysicsSystem::ApplyBuoyancy(std::shared_ptr<PhysicsBody> body, const XMFLOAT3& waterSurface,
                                  const XMFLOAT3& waterNormal, float waterDensity, float linearDrag, float angularDrag)
{
    if (!m_joltSystem || !body || !IsFiniteDescVec3(waterSurface) || !IsFiniteDescVec3(waterNormal) ||
        !std::isfinite(waterDensity) || !std::isfinite(linearDrag) || !std::isfinite(angularDrag) ||
        !std::isfinite(m_timeStep) || m_timeStep <= 0.0f)
    {
        return;
    }
    const float normalLenSq =
        waterNormal.x * waterNormal.x + waterNormal.y * waterNormal.y + waterNormal.z * waterNormal.z;
    if (!std::isfinite(normalLenSq) || normalLenSq <= 1.0e-12f)
    {
        return;
    }

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    JPH::BodyID bodyID(body->GetJoltBodyID());
    if (!bodyInterface.IsAdded(bodyID))
        return;

    JPH::Body* joltBody = const_cast<JPH::Body*>(m_joltSystem->GetBodyLockInterface().TryGetBody(bodyID));
    if (!joltBody || !joltBody->IsDynamic())
        return;

    // Use Jolt's built-in buoyancy application
    JPH::Vec3 gravity = m_joltSystem->GetGravity();
    JPH::RVec3 surfacePos(waterSurface.x, waterSurface.y, waterSurface.z);
    JPH::Vec3 surfaceNorm(waterNormal.x, waterNormal.y, waterNormal.z);

    // ApplyBuoyancyImpulse(surfacePosition, surfaceNormal, buoyancy, linearDrag, angularDrag, fluidVelocity, gravity,
    // dt)
    joltBody->ApplyBuoyancyImpulse(surfacePos, surfaceNorm, waterDensity, linearDrag, angularDrag, JPH::Vec3::sZero(),
                                   gravity, m_timeStep);
}

// ============================================================================
// STATE SERIALIZATION
// ============================================================================

bool PhysicsSystem::SaveState(std::vector<uint8_t>& outBuffer) const
{
    if (!m_joltSystem)
        return false;

    // Serialize body positions, rotations, velocities, and activation state
    outBuffer.clear();

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    uint32_t bodyCount = static_cast<uint32_t>(m_bodies.size());

    // Reserve header + per-body data
    // Header: [bodyCount:4]
    // Per body: [joltID:4][posX:4][posY:4][posZ:4][rotX:4][rotY:4][rotZ:4][rotW:4]
    //           [linVelX:4][linVelY:4][linVelZ:4][angVelX:4][angVelY:4][angVelZ:4][active:1]
    size_t perBodySize = 4 + 3 * 4 + 4 * 4 + 3 * 4 + 3 * 4 + 1; // 57 bytes
    outBuffer.resize(4 + bodyCount * perBodySize);

    uint8_t* ptr = outBuffer.data();
    std::memcpy(ptr, &bodyCount, 4);
    ptr += 4;

    for (const auto& body : m_bodies)
    {
        if (!body)
            continue;

        uint32_t id = body->GetJoltBodyID();
        std::memcpy(ptr, &id, 4);
        ptr += 4;

        JPH::BodyID bodyID(id);
        if (bodyInterface.IsAdded(bodyID))
        {
            JPH::RVec3 pos = bodyInterface.GetPosition(bodyID);
            float px = static_cast<float>(pos.GetX()), py = static_cast<float>(pos.GetY()),
                  pz = static_cast<float>(pos.GetZ());
            std::memcpy(ptr, &px, 4);
            ptr += 4;
            std::memcpy(ptr, &py, 4);
            ptr += 4;
            std::memcpy(ptr, &pz, 4);
            ptr += 4;

            JPH::Quat rot = bodyInterface.GetRotation(bodyID);
            float rx = rot.GetX(), ry = rot.GetY(), rz = rot.GetZ(), rw = rot.GetW();
            std::memcpy(ptr, &rx, 4);
            ptr += 4;
            std::memcpy(ptr, &ry, 4);
            ptr += 4;
            std::memcpy(ptr, &rz, 4);
            ptr += 4;
            std::memcpy(ptr, &rw, 4);
            ptr += 4;

            JPH::Vec3 linVel = bodyInterface.GetLinearVelocity(bodyID);
            float lvx = linVel.GetX(), lvy = linVel.GetY(), lvz = linVel.GetZ();
            std::memcpy(ptr, &lvx, 4);
            ptr += 4;
            std::memcpy(ptr, &lvy, 4);
            ptr += 4;
            std::memcpy(ptr, &lvz, 4);
            ptr += 4;

            JPH::Vec3 angVel = bodyInterface.GetAngularVelocity(bodyID);
            float avx = angVel.GetX(), avy = angVel.GetY(), avz = angVel.GetZ();
            std::memcpy(ptr, &avx, 4);
            ptr += 4;
            std::memcpy(ptr, &avy, 4);
            ptr += 4;
            std::memcpy(ptr, &avz, 4);
            ptr += 4;

            uint8_t active = bodyInterface.IsActive(bodyID) ? 1 : 0;
            *ptr++ = active;
        }
        else
        {
            std::memset(ptr, 0, perBodySize - 4);
            ptr += perBodySize - 4;
        }
    }

    return true;
}

bool PhysicsSystem::LoadState(const std::vector<uint8_t>& buffer)
{
    if (!m_joltSystem || buffer.size() < 4)
        return false;

    const uint8_t* ptr = buffer.data();
    uint32_t bodyCount = 0;
    std::memcpy(&bodyCount, ptr, 4);
    ptr += 4;

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    size_t perBodySize = 4 + 3 * 4 + 4 * 4 + 3 * 4 + 3 * 4 + 1;

    for (uint32_t i = 0; i < bodyCount; i++)
    {
        if (static_cast<size_t>(ptr - buffer.data()) + perBodySize > buffer.size())
            break;

        uint32_t id;
        std::memcpy(&id, ptr, 4);
        ptr += 4;

        float px, py, pz;
        std::memcpy(&px, ptr, 4);
        ptr += 4;
        std::memcpy(&py, ptr, 4);
        ptr += 4;
        std::memcpy(&pz, ptr, 4);
        ptr += 4;

        float rx, ry, rz, rw;
        std::memcpy(&rx, ptr, 4);
        ptr += 4;
        std::memcpy(&ry, ptr, 4);
        ptr += 4;
        std::memcpy(&rz, ptr, 4);
        ptr += 4;
        std::memcpy(&rw, ptr, 4);
        ptr += 4;

        float lvx, lvy, lvz;
        std::memcpy(&lvx, ptr, 4);
        ptr += 4;
        std::memcpy(&lvy, ptr, 4);
        ptr += 4;
        std::memcpy(&lvz, ptr, 4);
        ptr += 4;

        float avx, avy, avz;
        std::memcpy(&avx, ptr, 4);
        ptr += 4;
        std::memcpy(&avy, ptr, 4);
        ptr += 4;
        std::memcpy(&avz, ptr, 4);
        ptr += 4;

        uint8_t active = *ptr++;

        // Find matching body and restore state
        JPH::BodyID bodyID(id);
        if (bodyInterface.IsAdded(bodyID))
        {
            bodyInterface.SetPositionAndRotation(bodyID, JPH::RVec3(px, py, pz), JPH::Quat(rx, ry, rz, rw),
                                                 active ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
            bodyInterface.SetLinearVelocity(bodyID, JPH::Vec3(lvx, lvy, lvz));
            bodyInterface.SetAngularVelocity(bodyID, JPH::Vec3(avx, avy, avz));
        }
    }

    return true;
}

// ============================================================================
// GROUP FILTER TABLE
// ============================================================================

uint32_t PhysicsSystem::CreateGroupFilterTable(uint32_t numSubGroups)
{
    auto* tableRef =
        new JPH::Ref<JPH::GroupFilterTable>(new JPH::GroupFilterTable(numSubGroups)); // Cleaned up in Shutdown()
    m_groupFilterTables.push_back(tableRef);
    return static_cast<uint32_t>(m_groupFilterTables.size()); // 1-based ID
}

void PhysicsSystem::DisableGroupCollision(uint32_t filterID, uint32_t subGroup1, uint32_t subGroup2)
{
    if (filterID == 0 || filterID > m_groupFilterTables.size())
        return;
    auto* tableRef = static_cast<JPH::Ref<JPH::GroupFilterTable>*>(m_groupFilterTables[filterID - 1]);
    (*tableRef)->DisableCollision(subGroup1, subGroup2);
}

void PhysicsSystem::EnableGroupCollision(uint32_t filterID, uint32_t subGroup1, uint32_t subGroup2)
{
    if (filterID == 0 || filterID > m_groupFilterTables.size())
        return;
    auto* tableRef = static_cast<JPH::Ref<JPH::GroupFilterTable>*>(m_groupFilterTables[filterID - 1]);
    (*tableRef)->EnableCollision(subGroup1, subGroup2);
}

// ============================================================================
// MUTABLE COMPOUND SHAPE
// ============================================================================

std::shared_ptr<PhysicsBody> PhysicsSystem::CreateMutableCompoundBody(const PhysicsBodyDesc& desc,
                                                                      const std::vector<MutableSubShapeDesc>& subShapes)
{
    if (!m_joltSystem)
        return nullptr;

    // Build the MutableCompoundShape from sub-shapes
    JPH::MutableCompoundShapeSettings compoundSettings;
    for (const auto& sub : subShapes)
    {
        void* shapePtr = CreateCollisionShape(sub.shape);
        if (!shapePtr)
            continue;
        auto* shapeRef = static_cast<JPH::ShapeRefC*>(shapePtr);

        float pitch = sub.rotation.x * (3.14159265f / 180.0f);
        float yaw = sub.rotation.y * (3.14159265f / 180.0f);
        float roll = sub.rotation.z * (3.14159265f / 180.0f);
        JPH::Quat rot = JPH::Quat::sEulerAngles(JPH::Vec3(pitch, yaw, roll));

        compoundSettings.AddShape(JPH::Vec3(sub.position.x, sub.position.y, sub.position.z), rot, shapeRef->GetPtr());
    }

    auto compoundResult = compoundSettings.Create();
    if (compoundResult.HasError())
        return nullptr;

    // Determine body layer and motion type
    JPH::EMotionType motionType = JPH::EMotionType::Dynamic;
    JPH::ObjectLayer layer = 1; // MOVING
    if (desc.type == PhysicsBodyType::Static)
    {
        motionType = JPH::EMotionType::Static;
        layer = 0; // NON_MOVING
    }
    else if (desc.type == PhysicsBodyType::Kinematic || desc.isKinematic)
    {
        motionType = JPH::EMotionType::Kinematic;
    }

    float pitch = desc.rotation.x * (3.14159265f / 180.0f);
    float yaw = desc.rotation.y * (3.14159265f / 180.0f);
    float roll = desc.rotation.z * (3.14159265f / 180.0f);

    JPH::BodyCreationSettings bodySettings(compoundResult.Get(),
                                           JPH::RVec3(desc.position.x, desc.position.y, desc.position.z),
                                           JPH::Quat::sEulerAngles(JPH::Vec3(pitch, yaw, roll)), motionType, layer);
    if (motionType == JPH::EMotionType::Dynamic)
    {
        bodySettings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        bodySettings.mMassPropertiesOverride.mMass = desc.mass;
    }

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    JPH::BodyID bodyID = bodyInterface.CreateAndAddBody(bodySettings, JPH::EActivation::Activate);
    if (bodyID.IsInvalid())
    {
        SPARK_LOG_ERROR(Spark::LogCategory::Physics, "Failed to create compound Jolt body: %s", desc.name.c_str());
        return nullptr;
    }

    const uint32_t rawBodyID = bodyID.GetIndexAndSequenceNumber();
    PurgeBodyTracking(rawBodyID);

    auto body = std::make_shared<PhysicsBody>(desc, rawBodyID);
    body->SetOwningSystem(this);

    // Mirror CreateBody(): seed the wrapper's layer bits and register the wrapper as
    // Jolt user data so filtered queries and collision callbacks can classify this body.
    body->SetCollisionGroup(desc.collisionGroup);
    body->SetCollisionMask(desc.collisionMask);
    bodyInterface.SetUserData(bodyID, reinterpret_cast<uint64_t>(body.get()));

    m_bodies.push_back(body);
    m_bodyIDMap[rawBodyID] = body.get();
    m_bodyInstanceIds[rawBodyID] = m_nextBodyInstanceId++;
    if (!desc.name.empty())
    {
        m_namedBodies[desc.name] = body;
    }

    return body;
}

uint32_t PhysicsSystem::AddSubShape(std::shared_ptr<PhysicsBody> body, const MutableSubShapeDesc& subShape)
{
    if (!m_joltSystem || !body)
        return UINT32_MAX;

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    JPH::BodyID bodyID(body->GetJoltBodyID());
    if (!bodyInterface.IsAdded(bodyID))
        return UINT32_MAX;

    JPH::BodyLockWrite lock(m_joltSystem->GetBodyLockInterface(), bodyID);
    if (!lock.Succeeded() || lock.GetBody().GetShape()->GetSubType() != JPH::EShapeSubType::MutableCompound)
        return UINT32_MAX;

    auto* compound = const_cast<JPH::MutableCompoundShape*>(
        static_cast<const JPH::MutableCompoundShape*>(lock.GetBody().GetShape()));
    if (!compound)
        return UINT32_MAX;

    void* shapePtr = CreateCollisionShape(subShape.shape);
    if (!shapePtr)
        return UINT32_MAX;

    auto* shapeRef = static_cast<JPH::ShapeRefC*>(shapePtr);

    float pitch = subShape.rotation.x * (3.14159265f / 180.0f);
    float yaw = subShape.rotation.y * (3.14159265f / 180.0f);
    float roll = subShape.rotation.z * (3.14159265f / 180.0f);
    JPH::Quat rot = JPH::Quat::sEulerAngles(JPH::Vec3(pitch, yaw, roll));

    uint32_t index = compound->AddShape(JPH::Vec3(subShape.position.x, subShape.position.y, subShape.position.z), rot,
                                        shapeRef->GetPtr(), subShape.userData);

    compound->AdjustCenterOfMass();
    lock.ReleaseLock();
    bodyInterface.NotifyShapeChanged(bodyID, JPH::Vec3::sZero(), true, JPH::EActivation::Activate);

    return index;
}

void PhysicsSystem::RemoveSubShape(std::shared_ptr<PhysicsBody> body, uint32_t index)
{
    if (!m_joltSystem || !body)
        return;

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    JPH::BodyID bodyID(body->GetJoltBodyID());
    if (!bodyInterface.IsAdded(bodyID))
        return;

    JPH::BodyLockWrite lock(m_joltSystem->GetBodyLockInterface(), bodyID);
    if (!lock.Succeeded() || lock.GetBody().GetShape()->GetSubType() != JPH::EShapeSubType::MutableCompound)
        return;

    auto* compound = const_cast<JPH::MutableCompoundShape*>(
        static_cast<const JPH::MutableCompoundShape*>(lock.GetBody().GetShape()));
    if (!compound || index >= compound->GetNumSubShapes())
        return;

    compound->RemoveShape(index);
    compound->AdjustCenterOfMass();
    lock.ReleaseLock();
    bodyInterface.NotifyShapeChanged(bodyID, JPH::Vec3::sZero(), true, JPH::EActivation::Activate);
}

// ============================================================================
// OFFSET CENTER OF MASS
// ============================================================================

void PhysicsSystem::SetCenterOfMassOffset(std::shared_ptr<PhysicsBody> body, const XMFLOAT3& offset)
{
    if (!m_joltSystem || !body || !IsFiniteDescVec3(offset))
    {
        return;
    }

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    JPH::BodyID bodyID(body->GetJoltBodyID());
    if (!bodyInterface.IsAdded(bodyID))
        return;

    // Get current shape and wrap it with OffsetCenterOfMassShape
    JPH::RefConst<JPH::Shape> currentShape = bodyInterface.GetShape(bodyID);

    JPH::OffsetCenterOfMassShapeSettings settings(JPH::Vec3(offset.x, offset.y, offset.z), currentShape.GetPtr());
    auto result = settings.Create();
    if (result.HasError())
        return;

    bodyInterface.SetShape(bodyID, result.Get(), true, JPH::EActivation::Activate);
}
