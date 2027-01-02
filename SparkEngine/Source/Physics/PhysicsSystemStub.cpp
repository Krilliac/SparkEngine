/**
 * @file PhysicsSystemStub.cpp
 * @brief No-op implementation of PhysicsSystem when Jolt Physics is unavailable.
 *
 * Compiled only when SPARK_JOLT_PHYSICS_AVAILABLE is NOT set.  Every public
 * method returns a safe default so the rest of the engine and game link without
 * the Jolt SDK.
 */

#if !defined(SPARK_JOLT_PHYSICS_AVAILABLE) || !SPARK_JOLT_PHYSICS_AVAILABLE

#include "Core/Platform.h"
#include "PhysicsSystem.h"
#include "Utils/LogMacros.h"
#include "Utils/Hash.h"
#include "Utils/Validate.h"
#include <algorithm>
#include <cmath>
#include <sstream>

namespace
{
    bool IsFiniteStubVec3(const DirectX::XMFLOAT3& v) noexcept
    {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }
} // namespace

// Legacy global removed — PhysicsBodyImpl now uses EngineContext::Get()->GetPhysics()

// ============================================================================
// Utility functions
// ============================================================================

std::string PhysicsBodyTypeToString(PhysicsBodyType type)
{
    switch (type)
    {
    case PhysicsBodyType::Static:
        return "Static";
    case PhysicsBodyType::Kinematic:
        return "Kinematic";
    case PhysicsBodyType::Dynamic:
        return "Dynamic";
    }
    return "Unknown";
}

PhysicsBodyType StringToPhysicsBodyType(const std::string& str)
{
    using namespace Spark::HashLiterals;
    switch (Spark::FNV1a64(str))
    {
    case "Static"_hash64:
        return PhysicsBodyType::Static;
    case "Kinematic"_hash64:
        return PhysicsBodyType::Kinematic;
    default:
        return PhysicsBodyType::Dynamic;
    }
}

std::string CollisionShapeTypeToString(CollisionShapeType type)
{
    switch (type)
    {
    case CollisionShapeType::Box:
        return "Box";
    case CollisionShapeType::Sphere:
        return "Sphere";
    case CollisionShapeType::Capsule:
        return "Capsule";
    case CollisionShapeType::Cylinder:
        return "Cylinder";
    case CollisionShapeType::Cone:
        return "Cone";
    case CollisionShapeType::Mesh:
        return "Mesh";
    case CollisionShapeType::ConvexHull:
        return "ConvexHull";
    case CollisionShapeType::Heightfield:
        return "Heightfield";
    case CollisionShapeType::Compound:
        return "Compound";
    }
    return "Unknown";
}

CollisionShapeType StringToCollisionShapeType(const std::string& str)
{
    using namespace Spark::HashLiterals;
    switch (Spark::FNV1a64(str))
    {
    case "Sphere"_hash64:
        return CollisionShapeType::Sphere;
    case "Capsule"_hash64:
        return CollisionShapeType::Capsule;
    case "Cylinder"_hash64:
        return CollisionShapeType::Cylinder;
    case "Cone"_hash64:
        return CollisionShapeType::Cone;
    case "Mesh"_hash64:
        return CollisionShapeType::Mesh;
    case "ConvexHull"_hash64:
        return CollisionShapeType::ConvexHull;
    case "Heightfield"_hash64:
        return CollisionShapeType::Heightfield;
    case "Compound"_hash64:
        return CollisionShapeType::Compound;
    default:
        return CollisionShapeType::Box;
    }
}

std::string ConstraintTypeToString(ConstraintType type)
{
    switch (type)
    {
    case ConstraintType::Point2Point:
        return "Point2Point";
    case ConstraintType::Hinge:
        return "Hinge";
    case ConstraintType::Slider:
        return "Slider";
    case ConstraintType::ConeTwist:
        return "ConeTwist";
    case ConstraintType::Generic6DOF:
        return "Generic6DOF";
    case ConstraintType::Fixed:
        return "Fixed";
    }
    return "Unknown";
}

ConstraintType StringToConstraintType(const std::string& str)
{
    using namespace Spark::HashLiterals;
    switch (Spark::FNV1a64(str))
    {
    case "Hinge"_hash64:
        return ConstraintType::Hinge;
    case "Slider"_hash64:
        return ConstraintType::Slider;
    case "ConeTwist"_hash64:
        return ConstraintType::ConeTwist;
    case "Generic6DOF"_hash64:
        return ConstraintType::Generic6DOF;
    case "Fixed"_hash64:
        return ConstraintType::Fixed;
    default:
        return ConstraintType::Point2Point;
    }
}

// ============================================================================
// PhysicsBody — stub
// ============================================================================

PhysicsBody::PhysicsBody(const PhysicsBodyDesc& desc, uint32_t joltBodyID) : m_desc(desc), m_joltBodyID(joltBodyID) {}

PhysicsBody::~PhysicsBody() = default;

XMFLOAT3 PhysicsBody::GetPosition() const
{
    return m_desc.position;
}

void PhysicsBody::SetPosition(const XMFLOAT3& position)
{
    if (!IsFiniteStubVec3(position))
    {
        return;
    }
    m_desc.position = position;
}

XMFLOAT3 PhysicsBody::GetRotation() const
{
    return m_desc.rotation;
}

void PhysicsBody::SetRotation(const XMFLOAT3& rotation)
{
    if (!IsFiniteStubVec3(rotation))
    {
        return;
    }
    m_desc.rotation = rotation;
}

XMMATRIX PhysicsBody::GetTransform() const
{
    return XMMatrixTranslation(m_desc.position.x, m_desc.position.y, m_desc.position.z);
}

void PhysicsBody::SetTransform(const XMMATRIX& /*transform*/) {}

XMFLOAT3 PhysicsBody::GetLinearVelocity() const
{
    return m_desc.linearVelocity;
}

void PhysicsBody::SetLinearVelocity(const XMFLOAT3& velocity)
{
    if (!IsFiniteStubVec3(velocity))
    {
        return;
    }
    m_desc.linearVelocity = velocity;
}

XMFLOAT3 PhysicsBody::GetAngularVelocity() const
{
    return m_desc.angularVelocity;
}

void PhysicsBody::SetAngularVelocity(const XMFLOAT3& velocity)
{
    if (!IsFiniteStubVec3(velocity))
    {
        return;
    }
    m_desc.angularVelocity = velocity;
}

void PhysicsBody::ApplyForce(const XMFLOAT3& /*force*/, const XMFLOAT3& /*relativePos*/) {}

void PhysicsBody::ApplyImpulse(const XMFLOAT3& /*impulse*/, const XMFLOAT3& /*relativePos*/) {}

void PhysicsBody::ApplyTorque(const XMFLOAT3& /*torque*/) {}

void PhysicsBody::ApplyTorqueImpulse(const XMFLOAT3& /*torque*/) {}

float PhysicsBody::GetMass() const
{
    return m_desc.mass;
}

void PhysicsBody::SetMass(float mass)
{
    if (!std::isfinite(mass) || mass < 0.0f)
    {
        return;
    }
    m_desc.mass = mass;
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
}

void PhysicsBody::SetActive(bool /*active*/) {}

bool PhysicsBody::IsActive() const
{
    return false;
}

void PhysicsBody::SetKinematic(bool kinematic)
{
    m_desc.isKinematic = kinematic;
    m_desc.type = kinematic ? PhysicsBodyType::Kinematic : PhysicsBodyType::Dynamic;
}

bool PhysicsBody::IsKinematic() const
{
    return m_desc.type == PhysicsBodyType::Kinematic;
}

void PhysicsBody::SetTrigger(bool trigger)
{
    m_desc.isTrigger = trigger;
}

bool PhysicsBody::IsTrigger() const
{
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
    // Stub: no Jolt broadphase to update
}

std::string PhysicsBody::GetInfo() const
{
    std::stringstream ss;
    ss << "Body: " << m_desc.name << "\n";
    ss << "  Type: " << PhysicsBodyTypeToString(m_desc.type) << "\n";
    ss << "  Position: (" << m_desc.position.x << ", " << m_desc.position.y << ", " << m_desc.position.z << ")\n";
    ss << "  Mass: " << m_desc.mass << " kg\n";
    ss << "  [Jolt Physics not available - stub implementation]\n";
    return ss.str();
}

void PhysicsBody::Console_SetProperty(const std::string& property, float value)
{
    if (property == "mass")
        m_desc.mass = value;
    else if (property == "friction")
        m_desc.material.friction = value;
    else if (property == "restitution")
        m_desc.material.restitution = value;
    else if (property == "linearDamping")
        m_desc.material.linearDamping = value;
    else if (property == "angularDamping")
        m_desc.material.angularDamping = value;
}

void PhysicsBody::Console_ApplyForce(float /*x*/, float /*y*/, float /*z*/) {}

XMFLOAT3 PhysicsBody::GetInterpolatedPosition(float /*alpha*/) const
{
    return m_desc.position;
}

XMMATRIX PhysicsBody::GetInterpolatedTransform(float /*alpha*/) const
{
    return GetTransform();
}

void PhysicsBody::StoreCurrentState() {}

void PhysicsBody::UpdateCurrentState(const JPH::Body* /*lockedBody*/) {}

JPH::PhysicsSystem* PhysicsBody::ContextJoltSystem()
{
    return nullptr;
}

JPH::PhysicsSystem* PhysicsBody::ResolveJoltSystem() const noexcept
{
    return nullptr;
}

// ============================================================================
// PhysicsConstraint — stub
// ============================================================================

PhysicsConstraint::PhysicsConstraint(ConstraintType type, JPH::Constraint* /*joltConstraint*/)
    : m_type(type), m_joltConstraint(nullptr)
{
}

PhysicsConstraint::~PhysicsConstraint() = default;

void PhysicsConstraint::SetEnabled(bool /*enabled*/) {}

bool PhysicsConstraint::IsEnabled() const
{
    return false;
}

void PhysicsConstraint::SetBreakingThreshold(float /*threshold*/) {}

float PhysicsConstraint::GetBreakingThreshold() const
{
    return 0.0f;
}

// ============================================================================
// PhysicsSystem — stub
// ============================================================================

PhysicsSystem::PhysicsSystem()
{
    m_metrics = {};
}

PhysicsSystem::~PhysicsSystem()
{
    Shutdown();
}

HRESULT PhysicsSystem::Initialize()
{
    SPARK_TRACE_ENTER(Spark::LogCategory::Physics);
    SPARK_LOG_WARN(Spark::LogCategory::Physics, "Jolt Physics not available — physics simulation disabled");
    return S_OK;
}

void PhysicsSystem::PurgeBodyTracking(uint32_t joltBodyID)
{
    m_bodyIDMap.erase(joltBodyID);
    m_bodyInstanceIds.erase(joltBodyID);
    std::erase_if(m_activeTriggerPairs, [joltBodyID](const TriggerPair& pair)
                  { return pair.bodyIdA == joltBodyID || pair.bodyIdB == joltBodyID; });
    if (m_inFlightTriggerPairs != nullptr)
    {
        std::erase_if(*m_inFlightTriggerPairs, [joltBodyID](const TriggerPair& pair)
                      { return pair.bodyIdA == joltBodyID || pair.bodyIdB == joltBodyID; });
    }
    m_surfaceVelocities.erase(joltBodyID);
}

void PhysicsSystem::PurgeAllBodyTracking()
{
    m_bodyIDMap.clear();
    m_bodyInstanceIds.clear();
    m_activeTriggerPairs.clear();
    if (m_inFlightTriggerPairs != nullptr)
    {
        m_inFlightTriggerPairs->clear();
    }
    m_surfaceVelocities.clear();
}

void PhysicsSystem::Shutdown()
{
    SPARK_TRACE_ENTER(Spark::LogCategory::Physics);
    SPARK_LOG_INFO(Spark::LogCategory::Physics, "PhysicsSystem stub shutting down");
    for (auto& body : m_bodies)
    {
        if (body)
        {
            body->DetachFromJolt();
        }
    }
    m_bodies.clear();
    m_constraints.clear();
    m_namedBodies.clear();
    PurgeAllBodyTracking();
    m_collisionCallback = nullptr;
    m_triggerCallback = nullptr;
    m_eventBus = nullptr;
    m_accumulator = 0.0f;
    m_interpolationAlpha = 1.0f;
    m_shapeCache.clear();
    m_materials.clear();
}

void PhysicsSystem::Update(float deltaTime)
{
    if (m_paused || !std::isfinite(deltaTime) || deltaTime <= 0.0f || !std::isfinite(m_timeStep) || m_timeStep <= 0.0f)
    {
        return;
    }
    m_interpolationAlpha = std::clamp(m_interpolationAlpha, 0.0f, 1.0f);
}

uint32_t PhysicsSystem::StepFixed(uint32_t /*stepCount*/, float interpolationAlpha)
{
    if (m_paused || !std::isfinite(m_timeStep) || m_timeStep <= 0.0f)
    {
        return 0;
    }
    // Mirror the real implementation: refresh the interpolation alpha even with no
    // simulation so interpolated transform reads stay well-defined without Jolt.
    m_interpolationAlpha = std::isfinite(interpolationAlpha) ? std::clamp(interpolationAlpha, 0.0f, 1.0f) : 1.0f;
    return 0;
}

void PhysicsSystem::OptimizeBroadPhase() {}
void PhysicsSystem::EnsureImageRuntime() {}

void PhysicsSystem::SetGravity(const XMFLOAT3& /*gravity*/) {}

XMFLOAT3 PhysicsSystem::GetGravity() const
{
    return XMFLOAT3(0.0f, -9.81f, 0.0f);
}

std::shared_ptr<PhysicsBody> PhysicsSystem::CreateBody(const PhysicsBodyDesc& desc)
{
    if (!IsFiniteStubVec3(desc.position) || !IsFiniteStubVec3(desc.rotation))
    {
        return nullptr;
    }
    const uint32_t stubId = static_cast<uint32_t>(m_nextBodyInstanceId & 0x7FFFFFFFu);
    auto body = std::make_shared<PhysicsBody>(desc, stubId);
    body->SetOwningSystem(this);
    body->SetCollisionGroup(desc.collisionGroup);
    body->SetCollisionMask(desc.collisionMask);
    m_bodies.push_back(body);
    m_bodyIDMap[stubId] = body.get();
    m_bodyInstanceIds[stubId] = m_nextBodyInstanceId++;
    if (!desc.name.empty())
    {
        m_namedBodies[desc.name] = body;
    }
    return body;
}

void PhysicsSystem::RemoveBody(std::shared_ptr<PhysicsBody> body)
{
    if (!body)
    {
        return;
    }

    PurgeBodyTracking(body->GetJoltBodyID());
    if (!body->GetName().empty())
    {
        m_namedBodies.erase(body->GetName());
    }
    m_bodies.erase(std::remove(m_bodies.begin(), m_bodies.end(), body), m_bodies.end());
    body->DetachFromJolt();
}

void PhysicsSystem::RemoveAllBodies()
{
    for (auto& body : m_bodies)
    {
        if (body)
        {
            body->DetachFromJolt();
        }
    }
    m_bodies.clear();
    m_namedBodies.clear();
    PurgeAllBodyTracking();
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreateHingeConstraint(
    std::shared_ptr<PhysicsBody> /*bodyA*/, std::shared_ptr<PhysicsBody> /*bodyB*/, const XMFLOAT3& /*pivotA*/,
    const XMFLOAT3& /*pivotB*/, const XMFLOAT3& /*axisA*/, const XMFLOAT3& /*axisB*/)
{
    auto constraint = std::make_shared<PhysicsConstraint>(ConstraintType::Hinge, nullptr);
    m_constraints.push_back(constraint);
    return constraint;
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreateSliderConstraint(std::shared_ptr<PhysicsBody> /*bodyA*/,
                                                                         std::shared_ptr<PhysicsBody> /*bodyB*/,
                                                                         const XMMATRIX& /*frameA*/,
                                                                         const XMMATRIX& /*frameB*/)
{
    auto constraint = std::make_shared<PhysicsConstraint>(ConstraintType::Slider, nullptr);
    m_constraints.push_back(constraint);
    return constraint;
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreatePoint2PointConstraint(std::shared_ptr<PhysicsBody> /*bodyA*/,
                                                                              std::shared_ptr<PhysicsBody> /*bodyB*/,
                                                                              const XMFLOAT3& /*pivotA*/,
                                                                              const XMFLOAT3& /*pivotB*/)
{
    auto constraint = std::make_shared<PhysicsConstraint>(ConstraintType::Point2Point, nullptr);
    m_constraints.push_back(constraint);
    return constraint;
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreateConeTwistConstraint(
    std::shared_ptr<PhysicsBody> /*bodyA*/, std::shared_ptr<PhysicsBody> /*bodyB*/, const XMMATRIX& /*frameA*/,
    const XMMATRIX& /*frameB*/, float /*swingSpan1*/, float /*swingSpan2*/, float /*twistSpan*/)
{
    auto constraint = std::make_shared<PhysicsConstraint>(ConstraintType::ConeTwist, nullptr);
    m_constraints.push_back(constraint);
    return constraint;
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreateFixedConstraint(std::shared_ptr<PhysicsBody> /*bodyA*/,
                                                                        std::shared_ptr<PhysicsBody> /*bodyB*/,
                                                                        const XMMATRIX& /*frameA*/,
                                                                        const XMMATRIX& /*frameB*/)
{
    auto constraint = std::make_shared<PhysicsConstraint>(ConstraintType::Fixed, nullptr);
    m_constraints.push_back(constraint);
    return constraint;
}

void PhysicsSystem::RemoveConstraint(std::shared_ptr<PhysicsConstraint> constraint)
{
    m_constraints.erase(std::remove(m_constraints.begin(), m_constraints.end(), constraint), m_constraints.end());
}

RaycastHit PhysicsSystem::Raycast(const XMFLOAT3& /*origin*/, const XMFLOAT3& /*direction*/, float /*maxDistance*/)
{
    return RaycastHit{};
}

std::vector<RaycastHit> PhysicsSystem::RaycastAll(const XMFLOAT3& /*origin*/, const XMFLOAT3& /*direction*/,
                                                  float /*maxDistance*/)
{
    return {};
}

bool PhysicsSystem::SphereOverlap(const XMFLOAT3& /*center*/, float /*radius*/, std::vector<PhysicsBody*>& results)
{
    results.clear();
    return false;
}

bool PhysicsSystem::BoxOverlap(const XMFLOAT3& /*center*/, const XMFLOAT3& /*halfExtents*/,
                               std::vector<PhysicsBody*>& results)
{
    results.clear();
    return false;
}

RaycastHit PhysicsSystem::SphereCast(float /*radius*/, const XMFLOAT3& /*from*/, const XMFLOAT3& /*to*/)
{
    return RaycastHit{};
}

RaycastHit PhysicsSystem::BoxCast(const XMFLOAT3& /*halfExtents*/, const XMFLOAT3& /*from*/, const XMFLOAT3& /*to*/)
{
    return RaycastHit{};
}

RaycastHit PhysicsSystem::CapsuleCast(float /*radius*/, float /*height*/, const XMFLOAT3& /*from*/,
                                      const XMFLOAT3& /*to*/)
{
    return RaycastHit{};
}

// Filtered spatial query stubs
RaycastHit PhysicsSystem::RaycastFiltered(const XMFLOAT3& /*origin*/, const XMFLOAT3& /*direction*/,
                                          float /*maxDistance*/, uint16_t /*layerMask*/,
                                          const PhysicsBody* /*ignoreBody*/)
{
    return RaycastHit{};
}

std::vector<RaycastHit> PhysicsSystem::RaycastAllFiltered(const XMFLOAT3& /*origin*/, const XMFLOAT3& /*direction*/,
                                                          float /*maxDistance*/, uint16_t /*layerMask*/,
                                                          const PhysicsBody* /*ignoreBody*/)
{
    return {};
}

RaycastHit PhysicsSystem::SphereCastFiltered(float /*radius*/, const XMFLOAT3& /*from*/, const XMFLOAT3& /*to*/,
                                             uint16_t /*layerMask*/, const PhysicsBody* /*ignoreBody*/)
{
    return RaycastHit{};
}

RaycastHit PhysicsSystem::BoxCastFiltered(const XMFLOAT3& /*halfExtents*/, const XMFLOAT3& /*from*/,
                                          const XMFLOAT3& /*to*/, uint16_t /*layerMask*/,
                                          const PhysicsBody* /*ignoreBody*/)
{
    return RaycastHit{};
}

RaycastHit PhysicsSystem::CapsuleCastFiltered(float /*radius*/, float /*height*/, const XMFLOAT3& /*from*/,
                                              const XMFLOAT3& /*to*/, uint16_t /*layerMask*/,
                                              const PhysicsBody* /*ignoreBody*/)
{
    return RaycastHit{};
}

bool PhysicsSystem::SphereOverlapFiltered(const XMFLOAT3& /*center*/, float /*radius*/, uint16_t /*layerMask*/,
                                          std::vector<PhysicsBody*>& results, const PhysicsBody* /*ignoreBody*/)
{
    results.clear();
    return false;
}

bool PhysicsSystem::BoxOverlapFiltered(const XMFLOAT3& /*center*/, const XMFLOAT3& /*halfExtents*/,
                                       uint16_t /*layerMask*/, std::vector<PhysicsBody*>& results,
                                       const PhysicsBody* /*ignoreBody*/)
{
    results.clear();
    return false;
}

// New constraint stubs
std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreateGearConstraint(std::shared_ptr<PhysicsBody>,
                                                                       std::shared_ptr<PhysicsBody>,
                                                                       std::shared_ptr<PhysicsConstraint>,
                                                                       std::shared_ptr<PhysicsConstraint>, float)
{
    return std::make_shared<PhysicsConstraint>(ConstraintType::Gear, nullptr);
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreateRackAndPinionConstraint(std::shared_ptr<PhysicsBody>,
                                                                                std::shared_ptr<PhysicsBody>,
                                                                                std::shared_ptr<PhysicsConstraint>,
                                                                                std::shared_ptr<PhysicsConstraint>,
                                                                                float)
{
    return std::make_shared<PhysicsConstraint>(ConstraintType::RackAndPinion, nullptr);
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreatePathConstraint(std::shared_ptr<PhysicsBody>,
                                                                       const std::vector<XMFLOAT3>&,
                                                                       const std::vector<XMFLOAT3>&)
{
    return std::make_shared<PhysicsConstraint>(ConstraintType::Path, nullptr);
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreateDistanceConstraint(std::shared_ptr<PhysicsBody>,
                                                                           std::shared_ptr<PhysicsBody>,
                                                                           const XMFLOAT3&, const XMFLOAT3&, float,
                                                                           float)
{
    return std::make_shared<PhysicsConstraint>(ConstraintType::Distance, nullptr);
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreateConeConstraint(std::shared_ptr<PhysicsBody>,
                                                                       std::shared_ptr<PhysicsBody>, const XMFLOAT3&,
                                                                       const XMFLOAT3&, float)
{
    return std::make_shared<PhysicsConstraint>(ConstraintType::Cone, nullptr);
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreateSixDOFConstraint(std::shared_ptr<PhysicsBody>,
                                                                         std::shared_ptr<PhysicsBody>, const XMMATRIX&,
                                                                         const XMMATRIX&)
{
    return std::make_shared<PhysicsConstraint>(ConstraintType::Generic6DOF, nullptr);
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreatePulleyConstraint(std::shared_ptr<PhysicsBody>,
                                                                         std::shared_ptr<PhysicsBody>, const XMFLOAT3&,
                                                                         const XMFLOAT3&, const XMFLOAT3&,
                                                                         const XMFLOAT3&, float)
{
    return std::make_shared<PhysicsConstraint>(ConstraintType::Pulley, nullptr);
}

// Motor stubs
void PhysicsSystem::SetHingeMotorVelocity(std::shared_ptr<PhysicsConstraint>, float, float) {}
void PhysicsSystem::SetHingeMotorPosition(std::shared_ptr<PhysicsConstraint>, float, float) {}
void PhysicsSystem::SetSliderMotorVelocity(std::shared_ptr<PhysicsConstraint>, float, float) {}
void PhysicsSystem::SetSliderMotorPosition(std::shared_ptr<PhysicsConstraint>, float, float) {}
void PhysicsSystem::DisableConstraintMotor(std::shared_ptr<PhysicsConstraint>) {}

// Character/Vehicle/Ragdoll/SoftBody factory stubs
std::unique_ptr<CharacterController> PhysicsSystem::CreateCharacterController(const CharacterControllerDesc&)
{
    return nullptr;
}
std::unique_ptr<VehiclePhysics> PhysicsSystem::CreateVehicle(std::shared_ptr<PhysicsBody>, const VehicleDesc&)
{
    return nullptr;
}
std::unique_ptr<Ragdoll> PhysicsSystem::CreateRagdoll(const RagdollDesc&)
{
    return nullptr;
}
std::unique_ptr<SoftBody> PhysicsSystem::CreateSoftBody(const SoftBodyDesc&)
{
    return nullptr;
}

// Surface velocity stub
void PhysicsSystem::SetSurfaceVelocity(std::shared_ptr<PhysicsBody>, const XMFLOAT3&) {}

// Buoyancy stub
void PhysicsSystem::ApplyBuoyancy(std::shared_ptr<PhysicsBody>, const XMFLOAT3&, const XMFLOAT3&, float, float, float)
{
}

// State serialization stubs
bool PhysicsSystem::SaveState(std::vector<uint8_t>&) const
{
    return false;
}
bool PhysicsSystem::LoadState(const std::vector<uint8_t>&)
{
    return false;
}

// Group filter table stubs
uint32_t PhysicsSystem::CreateGroupFilterTable(uint32_t)
{
    return 0;
}
void PhysicsSystem::DisableGroupCollision(uint32_t, uint32_t, uint32_t) {}
void PhysicsSystem::EnableGroupCollision(uint32_t, uint32_t, uint32_t) {}

// Mutable compound shape stubs
std::shared_ptr<PhysicsBody> PhysicsSystem::CreateMutableCompoundBody(const PhysicsBodyDesc&,
                                                                      const std::vector<MutableSubShapeDesc>&)
{
    return nullptr;
}
uint32_t PhysicsSystem::AddSubShape(std::shared_ptr<PhysicsBody>, const MutableSubShapeDesc&)
{
    return UINT32_MAX;
}
void PhysicsSystem::RemoveSubShape(std::shared_ptr<PhysicsBody>, uint32_t) {}

// Deterministic simulation stub
void PhysicsSystem::SetDeterministicSimulation(bool enabled)
{
    m_deterministicMode = enabled;
}

// Offset center of mass stub
void PhysicsSystem::SetCenterOfMassOffset(std::shared_ptr<PhysicsBody>, const XMFLOAT3&) {}

void PhysicsSystem::SetDebugDrawMode(int /*mode*/) {}

void PhysicsSystem::RenderDebug() {}

void PhysicsSystem::RegisterMaterial(const std::string& name, const PhysicsMaterial& material)
{
    m_materials[name] = material;
}

const PhysicsMaterial* PhysicsSystem::GetMaterial(const std::string& name) const
{
    auto it = m_materials.find(name);
    return (it != m_materials.end()) ? &it->second : nullptr;
}

PhysicsSystem::PhysicsMetrics PhysicsSystem::GetMetrics() const
{
    std::lock_guard<std::mutex> lock(m_metricsMutex);
    return m_metrics;
}

PhysicsSystem::PhysicsMetrics PhysicsSystem::Console_GetMetrics() const
{
    return GetMetrics();
}

std::string PhysicsSystem::Console_ListBodies() const
{
    std::stringstream ss;
    ss << "=== Physics Bodies (" << m_bodies.size() << ") ===\n";
    for (const auto& body : m_bodies)
    {
        if (body)
        {
            ss << body->GetName() << " - " << PhysicsBodyTypeToString(body->GetType());
            auto pos = body->GetPosition();
            ss << " at (" << pos.x << ", " << pos.y << ", " << pos.z << ")\n";
        }
    }
    return ss.str();
}

std::string PhysicsSystem::Console_GetBodyInfo(const std::string& name) const
{
    auto it = m_namedBodies.find(name);
    if (it != m_namedBodies.end() && it->second)
    {
        return it->second->GetInfo();
    }
    return "Body '" + name + "' not found";
}

bool PhysicsSystem::Console_CreateBody(const std::string& name, const std::string& type, float x, float y, float z)
{
    PhysicsBodyDesc desc;
    desc.name = name;
    desc.type = StringToPhysicsBodyType(type);
    desc.position = XMFLOAT3(x, y, z);
    auto body = CreateBody(desc);
    return body != nullptr;
}

bool PhysicsSystem::Console_RemoveBody(const std::string& name)
{
    auto it = m_namedBodies.find(name);
    if (it != m_namedBodies.end())
    {
        RemoveBody(it->second);
        return true;
    }
    return false;
}

void PhysicsSystem::Console_SetGravity(float x, float y, float z)
{
    SetGravity(XMFLOAT3(x, y, z));
}

void PhysicsSystem::Console_SetBodyProperty(const std::string& name, const std::string& property, float value)
{
    auto it = m_namedBodies.find(name);
    if (it != m_namedBodies.end() && it->second)
    {
        it->second->Console_SetProperty(property, value);
    }
}

void PhysicsSystem::Console_ApplyForce(const std::string& name, float x, float y, float z)
{
    auto it = m_namedBodies.find(name);
    if (it != m_namedBodies.end() && it->second)
    {
        it->second->Console_ApplyForce(x, y, z);
    }
}

void PhysicsSystem::Console_ApplyImpulse(const std::string& name, float x, float y, float z)
{
    auto it = m_namedBodies.find(name);
    if (it != m_namedBodies.end() && it->second)
    {
        it->second->ApplyImpulse(XMFLOAT3(x, y, z));
    }
}

void PhysicsSystem::Console_EnableDebugDraw(bool enabled)
{
    m_debugDrawEnabled = enabled;
}

void PhysicsSystem::Console_PausePhysics(bool paused)
{
    m_paused = paused;
}

void PhysicsSystem::Console_SetTimeStep(float timeStep)
{
    if (timeStep > 0.0f)
    {
        m_timeStep = timeStep;
    }
}

std::string PhysicsSystem::Console_Raycast(float originX, float originY, float originZ, float dirX, float dirY,
                                           float dirZ, float maxDistance)
{
    auto hit = Raycast(XMFLOAT3(originX, originY, originZ), XMFLOAT3(dirX, dirY, dirZ), maxDistance);
    if (hit.hasHit)
    {
        std::stringstream ss;
        ss << "Hit: (" << hit.point.x << ", " << hit.point.y << ", " << hit.point.z << ") dist=" << hit.distance;
        if (hit.body)
            ss << " body=" << hit.body->GetName();
        return ss.str();
    }
    return "No hit";
}

void PhysicsSystem::Console_Reset()
{
    RemoveAllBodies();
    m_constraints.clear();
    m_materials.clear();
    m_paused = false;
    m_debugDrawEnabled = false;
    m_timeStep = 1.0f / 60.0f;
    m_maxSubsteps = 10;
}

void PhysicsSystem::UpdateMetrics()
{
    std::lock_guard<std::mutex> lock(m_metricsMutex);
    m_metrics.totalRigidBodies = static_cast<uint32_t>(m_bodies.size());
    m_metrics.activeRigidBodies = 0;
    m_metrics.activeConstraints = static_cast<uint32_t>(m_constraints.size());
    m_metrics.collisionPairs = 0;
    m_metrics.broadphaseProxies = 0;
    m_metrics.debugDrawEnabled = m_debugDrawEnabled;
    m_metrics.timeStep = m_timeStep;
}

void PhysicsSystem::ProcessCollisions() {}

void PhysicsSystem::DispatchCollisionCallbacks(std::vector<TriggerPair>&) {}

void PhysicsSystem::UpdateTriggerExitEvents(const std::vector<TriggerPair>&) {}

void PhysicsSystem::RegisterVehicle(VehiclePhysics* vehicle)
{
    m_vehicles.push_back(vehicle);
}

void PhysicsSystem::UnregisterVehicle(VehiclePhysics* vehicle)
{
    std::erase(m_vehicles, vehicle);
}

PhysicsBody* PhysicsSystem::FindBodyByJoltID(uint32_t /*joltBodyID*/) const
{
    return nullptr;
}

size_t PhysicsSystem::HashShape(const CollisionShapeDesc& desc) const
{
    size_t hash = std::hash<int>{}(static_cast<int>(desc.type));
    Spark::CombineHash(hash, std::hash<float>{}(desc.dimensions.x));
    Spark::CombineHash(hash, std::hash<float>{}(desc.dimensions.y));
    Spark::CombineHash(hash, std::hash<float>{}(desc.dimensions.z));
    Spark::CombineHash(hash, std::hash<float>{}(desc.radius));
    Spark::CombineHash(hash, std::hash<float>{}(desc.height));
    return hash;
}

#endif // !defined(SPARK_JOLT_PHYSICS_AVAILABLE) || !SPARK_JOLT_PHYSICS_AVAILABLE
