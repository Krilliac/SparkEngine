#include "PhysicsSystem.h"
#include "../Core/Platform.h"
/**
 * @file PhysicsSystem.cpp
 * @brief Core PhysicsSystem lifecycle, simulation loop, and collision processing
 * @author Spark Engine Team
 * @date 2025
 *
 * @note MEMORY INTEGRITY GUARDS: NOT INCLUDED in this file.
 * Reason: Physics simulation runs every frame at high frequency. Adding branch
 * guards to the inner step/collision loop would add unacceptable overhead.
 * Server-authoritative physics validation (if needed) should be done at the
 * network replication layer, not inside the simulation tick.
 *
 * Body lifecycle, debug rendering, materials, serialization live in PhysicsSystemQueries.cpp.
 * Constraint creation lives in PhysicsConstraints.cpp.
 * Constraint motor control lives in PhysicsMotorControl.cpp.
 * Raycasting, overlap, and sweep queries live in PhysicsSpatialQueries*.cpp.
 * Shape creation and Jolt conversion helpers live in PhysicsShapeFactory.cpp.
 * PhysicsBody and PhysicsConstraint methods live in PhysicsBodyImpl.cpp.
 */

#include "Engine/Events/EventSystem.h"
#include "Utils/Assert.h"
#include "../Utils/Validate.h"
#include "../Utils/SparkConsole.h"

// Jolt includes
#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyActivationListener.h>
#include <Jolt/Physics/Body/BodyLockMulti.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/GroupFilterTable.h>

#include "Utils/DebugHookManager.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>
#include <mutex>

JPH_SUPPRESS_WARNINGS
#include "JoltWarningRestore.h"

using namespace DirectX;

namespace
{
    std::mutex s_factoryMutex;
    size_t s_factoryUsers = 0;
} // namespace

// ============================================================================
// JOLT OBJECT LAYERS AND BROADPHASE LAYERS
// ============================================================================

namespace SparkPhysicsLayers
{
    static constexpr JPH::ObjectLayer NON_MOVING = 0;
    static constexpr JPH::ObjectLayer MOVING = 1;
    static constexpr JPH::ObjectLayer TRIGGER = 2;
    static constexpr JPH::ObjectLayer NUM_LAYERS = 3;
} // namespace SparkPhysicsLayers

namespace SparkBroadPhaseLayers
{
    static constexpr JPH::BroadPhaseLayer NON_MOVING(0);
    static constexpr JPH::BroadPhaseLayer MOVING(1);
    static constexpr uint32_t NUM_LAYERS = 2;
} // namespace SparkBroadPhaseLayers

// BroadPhaseLayerInterface implementation
class SparkBPLayerInterface final : public JPH::BroadPhaseLayerInterface
{
  public:
    SparkBPLayerInterface()
    {
        m_objectToBroadPhase[SparkPhysicsLayers::NON_MOVING] = SparkBroadPhaseLayers::NON_MOVING;
        m_objectToBroadPhase[SparkPhysicsLayers::MOVING] = SparkBroadPhaseLayers::MOVING;
        m_objectToBroadPhase[SparkPhysicsLayers::TRIGGER] = SparkBroadPhaseLayers::MOVING;
    }

    uint32_t GetNumBroadPhaseLayers() const override { return SparkBroadPhaseLayers::NUM_LAYERS; }

    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const override
    {
        return m_objectToBroadPhase[inLayer];
    }

#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer inLayer) const override
    {
        switch (static_cast<JPH::BroadPhaseLayer::Type>(inLayer))
        {
        case static_cast<JPH::BroadPhaseLayer::Type>(SparkBroadPhaseLayers::NON_MOVING):
            return "NON_MOVING";
        case static_cast<JPH::BroadPhaseLayer::Type>(SparkBroadPhaseLayers::MOVING):
            return "MOVING";
        default:
            return "INVALID";
        }
    }
#endif

  private:
    JPH::BroadPhaseLayer m_objectToBroadPhase[SparkPhysicsLayers::NUM_LAYERS];
};

// ObjectVsBroadPhaseLayerFilter implementation
class SparkObjectVsBroadPhaseFilter final : public JPH::ObjectVsBroadPhaseLayerFilter
{
  public:
    bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::BroadPhaseLayer inLayer2) const override
    {
        switch (inLayer1)
        {
        case SparkPhysicsLayers::NON_MOVING:
            return inLayer2 == SparkBroadPhaseLayers::MOVING;
        case SparkPhysicsLayers::MOVING:
        case SparkPhysicsLayers::TRIGGER:
            return true;
        default:
            return false;
        }
    }
};

// ObjectLayerPairFilter implementation
class SparkObjectLayerPairFilter final : public JPH::ObjectLayerPairFilter
{
  public:
    bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::ObjectLayer inLayer2) const override
    {
        switch (inLayer1)
        {
        case SparkPhysicsLayers::NON_MOVING:
            return inLayer2 == SparkPhysicsLayers::MOVING || inLayer2 == SparkPhysicsLayers::TRIGGER;
        case SparkPhysicsLayers::MOVING:
        case SparkPhysicsLayers::TRIGGER:
            return true;
        default:
            return false;
        }
    }
};

// Contact listener for collision callbacks — dispatches to SparkEngine's callback system
class SparkContactListener final : public JPH::ContactListener
{
  public:
    ::PhysicsSystem* m_physicsSystem = nullptr;

    // Store pending contacts for dispatch after the simulation step
    struct PendingContact
    {
        uint32_t bodyID1;
        uint32_t bodyID2;
        XMFLOAT3 contactPoint;
        XMFLOAT3 contactNormal;
        float penetrationDepth;
        float combinedFriction;
        float combinedRestitution;
        bool isSensor;
    };
    std::vector<PendingContact> m_pendingContacts;
    std::mutex m_contactMutex;

    JPH::ValidateResult OnContactValidate(const JPH::Body& inBody1, const JPH::Body& inBody2,
                                          JPH::RVec3Arg /*inBaseOffset*/,
                                          const JPH::CollideShapeResult& /*inCollisionResult*/) override
    {
        // Apply collision group/mask filtering from PhysicsBody wrappers
        if (m_physicsSystem)
        {
            PhysicsBody* bodyA = m_physicsSystem->FindBodyByJoltID(inBody1.GetID().GetIndexAndSequenceNumber());
            PhysicsBody* bodyB = m_physicsSystem->FindBodyByJoltID(inBody2.GetID().GetIndexAndSequenceNumber());
            if (bodyA && bodyB)
            {
                uint16_t groupA = bodyA->GetCollisionGroup();
                uint16_t maskA = bodyA->GetCollisionMask();
                uint16_t groupB = bodyB->GetCollisionGroup();
                uint16_t maskB = bodyB->GetCollisionMask();
                if ((groupA & maskB) == 0 || (groupB & maskA) == 0)
                {
                    return JPH::ValidateResult::RejectAllContactsForThisBodyPair;
                }
            }
        }

        return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
    }

    // Surface velocity lookup — set by PhysicsSystem::SetSurfaceVelocity()
    std::unordered_map<uint32_t, XMFLOAT3>* m_surfaceVelocities = nullptr;
    std::mutex* m_surfaceVelocityMutex = nullptr;

    void ApplySurfaceVelocity(const JPH::Body& inBody1, const JPH::Body& inBody2,
                              JPH::ContactSettings& ioSettings) const
    {
        if (!m_surfaceVelocities || !m_surfaceVelocityMutex)
            return;

        std::lock_guard<std::mutex> lock(*m_surfaceVelocityMutex);

        auto it1 = m_surfaceVelocities->find(inBody1.GetID().GetIndexAndSequenceNumber());
        if (it1 != m_surfaceVelocities->end())
        {
            ioSettings.mRelativeLinearSurfaceVelocity += JPH::Vec3(it1->second.x, it1->second.y, it1->second.z);
        }

        auto it2 = m_surfaceVelocities->find(inBody2.GetID().GetIndexAndSequenceNumber());
        if (it2 != m_surfaceVelocities->end())
        {
            ioSettings.mRelativeLinearSurfaceVelocity -= JPH::Vec3(it2->second.x, it2->second.y, it2->second.z);
        }
    }

    void OnContactAdded(const JPH::Body& inBody1, const JPH::Body& inBody2, const JPH::ContactManifold& inManifold,
                        JPH::ContactSettings& ioSettings) override
    {
        // Apply surface velocity (conveyor belts, moving walkways)
        ApplySurfaceVelocity(inBody1, inBody2, ioSettings);

        PendingContact contact;
        contact.bodyID1 = inBody1.GetID().GetIndexAndSequenceNumber();
        contact.bodyID2 = inBody2.GetID().GetIndexAndSequenceNumber();

        // Get the first contact point from the manifold
        JPH::RVec3 worldPoint = inManifold.GetWorldSpaceContactPointOn1(0);
        contact.contactPoint = XMFLOAT3(static_cast<float>(worldPoint.GetX()), static_cast<float>(worldPoint.GetY()),
                                        static_cast<float>(worldPoint.GetZ()));
        JPH::Vec3 normal = inManifold.mWorldSpaceNormal;
        contact.contactNormal = XMFLOAT3(normal.GetX(), normal.GetY(), normal.GetZ());
        contact.penetrationDepth = inManifold.mPenetrationDepth;
        contact.combinedFriction = ioSettings.mCombinedFriction;
        contact.combinedRestitution = ioSettings.mCombinedRestitution;
        contact.isSensor = inBody1.IsSensor() || inBody2.IsSensor();

        std::lock_guard<std::mutex> lock(m_contactMutex);
        m_pendingContacts.push_back(contact);
    }

    void OnContactPersisted(const JPH::Body& inBody1, const JPH::Body& inBody2, const JPH::ContactManifold& inManifold,
                            JPH::ContactSettings& ioSettings) override
    {
        // Apply surface velocity on persistent contacts too
        ApplySurfaceVelocity(inBody1, inBody2, ioSettings);

        // Persistent contacts for trigger tracking
        if (inBody1.IsSensor() || inBody2.IsSensor())
        {
            PendingContact contact;
            contact.bodyID1 = inBody1.GetID().GetIndexAndSequenceNumber();
            contact.bodyID2 = inBody2.GetID().GetIndexAndSequenceNumber();
            contact.isSensor = true;
            contact.penetrationDepth = inManifold.mPenetrationDepth;

            JPH::RVec3 worldPoint = inManifold.GetWorldSpaceContactPointOn1(0);
            contact.contactPoint =
                XMFLOAT3(static_cast<float>(worldPoint.GetX()), static_cast<float>(worldPoint.GetY()),
                         static_cast<float>(worldPoint.GetZ()));
            JPH::Vec3 normal = inManifold.mWorldSpaceNormal;
            contact.contactNormal = XMFLOAT3(normal.GetX(), normal.GetY(), normal.GetZ());

            std::lock_guard<std::mutex> lock(m_contactMutex);
            m_pendingContacts.push_back(contact);
        }
    }

    std::vector<PendingContact> DrainContacts()
    {
        std::lock_guard<std::mutex> lock(m_contactMutex);
        std::vector<PendingContact> result;
        result.swap(m_pendingContacts);
        return result;
    }

    void PurgeBodyContacts(uint32_t joltBodyID)
    {
        std::lock_guard<std::mutex> lock(m_contactMutex);
        std::erase_if(m_pendingContacts, [joltBodyID](const PendingContact& c)
                      { return c.bodyID1 == joltBodyID || c.bodyID2 == joltBodyID; });
    }

    void ClearContacts()
    {
        std::lock_guard<std::mutex> lock(m_contactMutex);
        m_pendingContacts.clear();
    }
};

// Body activation listener — tracks sleep/wake state changes
class SparkBodyActivationListener final : public JPH::BodyActivationListener
{
  public:
    void OnBodyActivated(const JPH::BodyID& /*inBodyID*/, uint64_t /*inBodyUserData*/) override
    {
        // Bodies waking up — can be used for LOD/optimization
    }

    void OnBodyDeactivated(const JPH::BodyID& /*inBodyID*/, uint64_t /*inBodyUserData*/) override
    {
        // Bodies going to sleep — can be used to stop updating transforms
    }
};

// ============================================================================
// JOLT TRACE/ASSERT CALLBACKS
// ============================================================================

static void JoltTraceImpl(const char* inFMT, ...)
{
    va_list list;
    va_start(list, inFMT);
    char buffer[1024];
    vsnprintf(buffer, sizeof(buffer), inFMT, list);
    va_end(list);

    SPARK_LOG_INFO(Spark::LogCategory::Physics, "Jolt: %s", buffer);
}

#ifdef JPH_ENABLE_ASSERTS
static bool JoltAssertFailed(const char* inExpression, const char* inMessage, const char* inFile, uint32_t inLine)
{
    SPARK_LOG_ERROR(Spark::LogCategory::Physics, "Jolt assert failed: %s : %s (%s:%u)", inExpression,
                    inMessage ? inMessage : "", inFile, inLine);
    return true; // Break into debugger
}
#endif

// ============================================================================
// PHYSICS SYSTEM IMPLEMENTATION
// ============================================================================

PhysicsSystem::PhysicsSystem() {}

PhysicsSystem::~PhysicsSystem()
{
    Shutdown();
}

void PhysicsSystem::EnsureImageRuntime()
{
    // Module DLLs statically link SparkEngineLib, so every DLL carries its OWN
    // copy of Jolt's per-image globals: the Allocate/Free function pointers,
    // Factory::sInstance, and the CollisionDispatch function tables filled in
    // by RegisterTypes(). The exe registers ITS copies in Initialize(), but a
    // non-virtual PhysicsSystem method called from module code executes the
    // MODULE image's copy of that method — which reads the module's
    // uninitialized globals (first symptom: null-call AV inside
    // JPH::...::operator new during TFWorldCollision::Build). Idempotent:
    // call from any image before that image creates shapes or runs queries.
    // Virtual dispatch on exe-created Jolt objects is unaffected (their
    // vtables point into the exe image); only per-image statics need this.
    if (JPH::Factory::sInstance == nullptr)
    {
        JPH::RegisterDefaultAllocator();
        auto factory = std::make_unique<JPH::Factory>();
        JPH::Factory::sInstance = factory.release(); // per-image; freed at process exit
        JPH::RegisterTypes();
    }
}

HRESULT PhysicsSystem::Initialize()
{
    if (m_joltSystem)
        return static_cast<HRESULT>(0);
    SPARK_TRACE_ENTER(Spark::LogCategory::Physics);
    SPARK_DEBUG_HOOK_SYSTEM(SystemPreInit, "Physics", 0.0);
    SPARK_LOG_INFO(Spark::LogCategory::Physics, "PhysicsSystem initializing (Jolt Physics)");

    // Initialize default material
    m_defaultMaterial.friction = 0.5f;
    m_defaultMaterial.restitution = 0.1f;
    m_defaultMaterial.linearDamping = 0.1f;
    m_defaultMaterial.angularDamping = 0.1f;
    m_defaultMaterial.density = 1.0f;
    m_defaultMaterial.name = "Default";

    // Initialize metrics
    m_metrics = {};

    // Re-arm the teardown-guard WARN latch (see RemoveBody) for this world's lifetime
    m_warnedRemoveAfterTeardown = false;

    // Register Jolt types and install callbacks (per-image guard — see
    // EnsureImageRuntime below for why this must also run inside module DLLs)
    {
        std::lock_guard<std::mutex> lock(s_factoryMutex);
        EnsureImageRuntime();
        ++s_factoryUsers;
        m_hasFactoryLease = true;
    }
    JPH::Trace = JoltTraceImpl;
#ifdef JPH_ENABLE_ASSERTS
    JPH::AssertFailed = JoltAssertFailed;
#endif

    // Create temp allocator (16 MB — enough for complex scenes with many contacts)
    m_tempAllocator = std::make_unique<JPH::TempAllocatorImpl>(16 * 1024 * 1024);

    // Create multi-threaded job system — use all available cores minus one (for game thread)
    // Jolt scales nearly linearly: 4.9x speedup at 8 threads, 5.7x at 16 (with SMT)
    int numThreads = static_cast<int>(std::thread::hardware_concurrency()) - 1;
    if (numThreads < 1)
        numThreads = 0; // 0 = run on calling thread only
    m_jobSystem =
        std::make_unique<JPH::JobSystemThreadPool>(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, numThreads);
    SPARK_LOG_INFO(Spark::LogCategory::Physics, "Jolt job system: %d worker threads", numThreads);

    // Create broadphase layer interface and filters
    m_broadPhaseLayerInterface = std::make_unique<SparkBPLayerInterface>();
    m_objectVsBroadphaseFilter = std::make_unique<SparkObjectVsBroadPhaseFilter>();
    m_objectLayerPairFilter = std::make_unique<SparkObjectLayerPairFilter>();

    // Create Jolt physics system
    const uint32_t cMaxBodies = 65536;
    const uint32_t cNumBodyMutexes = 0; // Auto-detect
    const uint32_t cMaxBodyPairs = 65536;
    const uint32_t cMaxContactConstraints = 10240;

    m_joltSystem = std::make_unique<JPH::PhysicsSystem>();
    m_joltSystem->Init(cMaxBodies, cNumBodyMutexes, cMaxBodyPairs, cMaxContactConstraints, *m_broadPhaseLayerInterface,
                       *m_objectVsBroadphaseFilter, *m_objectLayerPairFilter);

    // Set default gravity
    m_joltSystem->SetGravity(JPH::Vec3(0, -9.8f, 0));

    // Install contact listener
    auto contactListener = std::make_unique<SparkContactListener>();
    contactListener->m_physicsSystem = this;
    contactListener->m_surfaceVelocities = &m_surfaceVelocities;
    contactListener->m_surfaceVelocityMutex = &m_surfaceVelocityMutex;
    m_contactListener = std::move(contactListener);
    m_joltSystem->SetContactListener(static_cast<SparkContactListener*>(m_contactListener.get()));

    // Install body activation listener
    m_bodyActivationListener = std::make_unique<SparkBodyActivationListener>();
    m_joltSystem->SetBodyActivationListener(static_cast<SparkBodyActivationListener*>(m_bodyActivationListener.get()));

    Spark::SimpleConsole::GetInstance().LogSuccess("PhysicsSystem initialized successfully (Jolt Physics)");
    SPARK_DEBUG_HOOK_SYSTEM(SystemPostInit, "Physics", 0.0);
    return static_cast<HRESULT>(0);
}

void PhysicsSystem::Shutdown()
{
    SPARK_TRACE_ENTER(Spark::LogCategory::Physics);
    const bool hasCallbacksOrPairs = static_cast<bool>(m_collisionCallback) || static_cast<bool>(m_triggerCallback) ||
                                     (m_eventBus != nullptr) || !m_activeTriggerPairs.empty() ||
                                     !m_bodyInstanceIds.empty();
    if (!m_joltSystem && m_bodies.empty() && m_softBodies.empty() && m_constraints.empty() && !m_hasFactoryLease &&
        !hasCallbacksOrPairs)
    {
        return;
    }

    SPARK_DEBUG_HOOK_SYSTEM(SystemPreShutdown, "Physics", 0.0);
    SPARK_LOG_INFO(Spark::LogCategory::Physics, "PhysicsSystem shutting down");

    for (VehiclePhysics* vehicle : m_vehicles)
    {
        if (vehicle)
        {
            vehicle->DetachFromPhysicsSystem();
        }
    }
    m_vehicles.clear();

    // Remove all constraints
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
        {
            constraint->DetachFromJolt();
        }
    }
    m_constraints.clear();
    DetachSoftBodies();

    // Remove all bodies from Jolt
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
    m_collisionCallback = nullptr;
    m_triggerCallback = nullptr;
    m_eventBus = nullptr;
    m_accumulator = 0.0f;
    m_interpolationAlpha = 1.0f;

    // Delete heap-allocated ShapeRefC entries before clearing the cache
    for (auto& [hash, shapePtr] : m_shapeCache)
    {
        delete static_cast<JPH::ShapeRefC*>(shapePtr);
    }
    m_shapeCache.clear();

    // Delete heap-allocated group filter table entries
    for (auto* tablePtr : m_groupFilterTables)
    {
        delete static_cast<JPH::Ref<JPH::GroupFilterTable>*>(tablePtr);
    }
    m_groupFilterTables.clear();

    // Null out contact listener pointers before destroying Jolt (prevents dangling access
    // from physics thread callbacks during shutdown)
    if (m_contactListener)
    {
        auto* cl = static_cast<SparkContactListener*>(m_contactListener.get());
        cl->ClearContacts();
        std::lock_guard<std::mutex> lock(m_surfaceVelocityMutex);
        cl->m_physicsSystem = nullptr;
        cl->m_surfaceVelocities = nullptr;
        cl->m_surfaceVelocityMutex = nullptr;
    }

    // Destroy Jolt systems in reverse order
    m_joltSystem.reset();
    m_contactListener.reset();
    m_bodyActivationListener.reset();
    m_objectLayerPairFilter.reset();
    m_objectVsBroadphaseFilter.reset();
    m_broadPhaseLayerInterface.reset();
    m_jobSystem.reset();
    m_tempAllocator.reset();

    // Cleanup Jolt factory — take ownership back from the global, then let unique_ptr delete
    {
        std::lock_guard<std::mutex> lock(s_factoryMutex);
        if (m_hasFactoryLease)
        {
            m_hasFactoryLease = false;
            if (--s_factoryUsers == 0)
            {
                JPH::UnregisterTypes();
                std::unique_ptr<JPH::Factory> factoryCleanup(JPH::Factory::sInstance);
                JPH::Factory::sInstance = nullptr;
            }
        }
    }

    Spark::SimpleConsole::GetInstance().LogInfo("PhysicsSystem shutdown complete");
    SPARK_DEBUG_HOOK_SYSTEM(SystemPostShutdown, "Physics", 0.0);
}

namespace
{
    /// The Jolt body IDs of @p bodies, index-aligned (a null body maps to an invalid ID). The
    /// buffer is reused across steps so the per-step read-back does not allocate.
    const std::vector<JPH::BodyID>& CollectBodyIds(const std::vector<std::shared_ptr<PhysicsBody>>& bodies)
    {
        thread_local std::vector<JPH::BodyID> ids;
        ids.clear();
        for (const auto& body : bodies)
        {
            ids.emplace_back(body ? JPH::BodyID(body->GetJoltBodyID()) : JPH::BodyID());
        }
        return ids;
    }

    /// Refresh every body's current pose after a step. All bodies are read under one
    /// multi-body read lock (each Jolt body mutex taken once) against @p joltSystem
    /// (falling back to EngineContext only when null).
    void ReadBackBodyStates(JPH::PhysicsSystem* joltSystem, const std::vector<std::shared_ptr<PhysicsBody>>& bodies)
    {
        JPH::PhysicsSystem* const jolt = joltSystem ? joltSystem : PhysicsBody::ContextJoltSystem();
        if (!jolt || bodies.empty())
        {
            return;
        }
        const std::vector<JPH::BodyID>& ids = CollectBodyIds(bodies);
        const JPH::BodyLockMultiRead lock(jolt->GetBodyLockInterface(), ids.data(), static_cast<int>(ids.size()));
        for (size_t index = 0; index < bodies.size(); ++index)
        {
            if (bodies[index])
            {
                bodies[index]->UpdateCurrentState(lock.GetBody(static_cast<int>(index)));
            }
        }
    }

    /// Bodies that PhysicsBody::IsActive() reports active, counted under one multi-body lock.
    uint32_t CountActiveBodies(JPH::PhysicsSystem* joltSystem, const std::vector<std::shared_ptr<PhysicsBody>>& bodies)
    {
        JPH::PhysicsSystem* const jolt = joltSystem ? joltSystem : PhysicsBody::ContextJoltSystem();
        if (!jolt || bodies.empty())
        {
            return 0;
        }
        const std::vector<JPH::BodyID>& ids = CollectBodyIds(bodies);
        const JPH::BodyLockMultiRead lock(jolt->GetBodyLockInterface(), ids.data(), static_cast<int>(ids.size()));
        uint32_t active = 0;
        for (size_t index = 0; index < bodies.size(); ++index)
        {
            const JPH::Body* body = lock.GetBody(static_cast<int>(index));
            if (body && body->IsInBroadPhase() && body->IsActive())
            {
                ++active;
            }
        }
        return active;
    }
} // namespace

void PhysicsSystem::Update(float deltaTime)
{
    SPARK_TRACE_ENTER(Spark::LogCategory::Physics);
    SPARK_DEBUG_HOOK_SYSTEM(SystemPreUpdate, "Physics", 0.0);
    SPARK_WARN_IF(Spark::LogCategory::Physics, !std::isfinite(deltaTime) || deltaTime < 0.0f,
                  "PhysicsSystem::Update called with non-finite or negative deltaTime");
    if (m_paused || !std::isfinite(deltaTime) || deltaTime <= 0.0f)
    {
        return;
    }

    if (!std::isfinite(m_timeStep) || m_timeStep <= 0.0f)
    {
        SPARK_LOG_WARN(Spark::LogCategory::Physics,
                       "PhysicsSystem::Update skipped due to non-positive or non-finite timeStep");
        return;
    }

    constexpr int kFallbackMaxSubsteps = 8;
    constexpr int kHardMaxSubsteps = 64;
    const int effectiveMaxSubsteps =
        std::clamp((m_maxSubsteps > 0) ? m_maxSubsteps : kFallbackMaxSubsteps, 1, kHardMaxSubsteps);

    auto startTime = std::chrono::high_resolution_clock::now();
    uint32_t executedSubsteps = 0;

    if (m_joltSystem)
    {
        if (m_interpolationEnabled)
        {
            if (!std::isfinite(m_accumulator) || m_accumulator < 0.0f)
            {
                m_accumulator = 0.0f;
            }

            // Fixed-timestep accumulator with bounded substep cap (spiral-of-death guard).
            const float maxAccumulator = m_timeStep * static_cast<float>(effectiveMaxSubsteps);
            const float clampedDelta = std::min(deltaTime, maxAccumulator);
            m_accumulator = std::min(m_accumulator + clampedDelta, maxAccumulator);

            const uint32_t maxSubsteps = static_cast<uint32_t>(effectiveMaxSubsteps);
            while (m_accumulator >= m_timeStep && executedSubsteps < maxSubsteps)
            {
                // Snapshot current state as previous before stepping
                for (auto& body : m_bodies)
                {
                    if (body)
                    {
                        body->StoreCurrentState();
                    }
                }

                // Step the Jolt simulation (1 collision step)
                m_joltSystem->Update(m_timeStep, 1, m_tempAllocator.get(), m_jobSystem.get());

                // Read back new state from Jolt
                ReadBackBodyStates(m_joltSystem.get(), m_bodies);

                m_accumulator -= m_timeStep;
                ++executedSubsteps;
            }

            if (m_accumulator >= m_timeStep || m_accumulator < 0.0f || !std::isfinite(m_accumulator))
            {
                m_accumulator = 0.0f;
            }

            m_interpolationAlpha = std::clamp(m_accumulator / m_timeStep, 0.0f, 1.0f);
        }
        else
        {
            // Clamp frame delta to the substep budget so each collision step stays <= m_timeStep
            // and ceil(clampedDelta / m_timeStep) cannot overflow int.
            const float maxFrameDelta = m_timeStep * static_cast<float>(effectiveMaxSubsteps);
            const float clampedDelta = std::min(deltaTime, maxFrameDelta);
            int numSteps = static_cast<int>(std::ceil(clampedDelta / m_timeStep));
            numSteps = std::clamp(numSteps, 1, effectiveMaxSubsteps);

            for (auto& body : m_bodies)
            {
                if (body)
                {
                    body->StoreCurrentState();
                }
            }

            m_joltSystem->Update(clampedDelta, numSteps, m_tempAllocator.get(), m_jobSystem.get());
            ReadBackBodyStates(m_joltSystem.get(), m_bodies);
            executedSubsteps = static_cast<uint32_t>(numSteps);
        }
    }

    ProcessCollisions();

    auto endTime = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::microseconds>(endTime - startTime);

    UpdateMetrics();
    {
        std::lock_guard<std::mutex> lock(m_metricsMutex);
        m_metrics.simulationTime = static_cast<float>(duration.count()) / 1000.0f;
        m_metrics.substeps = executedSubsteps;
    }

    SPARK_DEBUG_HOOK_SYSTEM(SystemPostUpdate, "Physics", static_cast<double>(duration.count()) / 1000.0);
}

uint32_t PhysicsSystem::StepFixed(uint32_t stepCount, float interpolationAlpha)
{
    SPARK_TRACE_ENTER(Spark::LogCategory::Physics);

    if (m_paused || !m_joltSystem || !std::isfinite(m_timeStep) || m_timeStep <= 0.0f)
    {
        return 0;
    }

    // Refresh the render interpolation alpha even on zero-tick frames so
    // interpolated transforms keep advancing between fixed ticks.
    m_interpolationAlpha = std::isfinite(interpolationAlpha) ? std::clamp(interpolationAlpha, 0.0f, 1.0f) : 1.0f;

    if (stepCount == 0)
    {
        return 0;
    }

    // Safety clamp mirroring the caller-side accumulator cap (spiral-of-death guard).
    constexpr uint32_t kFallbackMaxSubsteps = 8;
    constexpr uint32_t kHardMaxSubsteps = 64;
    const uint32_t configuredMax = (m_maxSubsteps > 0) ? static_cast<uint32_t>(m_maxSubsteps) : kFallbackMaxSubsteps;
    const uint32_t maxSubsteps = std::clamp(configuredMax, uint32_t{1}, kHardMaxSubsteps);
    const uint32_t steps = std::min(stepCount, maxSubsteps);

    SPARK_DEBUG_HOOK_SYSTEM(SystemPreUpdate, "Physics", 0.0);
    auto startTime = std::chrono::high_resolution_clock::now();

    for (uint32_t i = 0; i < steps; ++i)
    {
        // Snapshot current state as previous before stepping (for interpolation)
        for (auto& body : m_bodies)
        {
            if (body)
            {
                body->StoreCurrentState();
            }
        }

        m_joltSystem->Update(m_timeStep, 1, m_tempAllocator.get(), m_jobSystem.get());

        ReadBackBodyStates(m_joltSystem.get(), m_bodies);
    }

    ProcessCollisions();

    auto endTime = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::microseconds>(endTime - startTime);

    UpdateMetrics();
    {
        std::lock_guard<std::mutex> lock(m_metricsMutex);
        m_metrics.simulationTime = static_cast<float>(duration.count()) / 1000.0f;
        m_metrics.substeps = steps;
    }

    SPARK_DEBUG_HOOK_SYSTEM(SystemPostUpdate, "Physics", static_cast<double>(duration.count()) / 1000.0);
    return steps;
}

void PhysicsSystem::OptimizeBroadPhase()
{
    if (m_joltSystem)
        m_joltSystem->OptimizeBroadPhase();
}

void PhysicsSystem::UpdateMetrics()
{
    if (!m_joltSystem)
        return;

    std::lock_guard<std::mutex> lock(m_metricsMutex);

    m_metrics.totalRigidBodies = static_cast<uint32_t>(m_bodies.size());
    m_metrics.activeConstraints = static_cast<uint32_t>(m_constraints.size());
    m_metrics.timeStep = m_timeStep;
    m_metrics.debugDrawEnabled = m_debugDrawEnabled;

    // Count active rigid bodies with PhysicsBody::IsActive() semantics (added and active).
    m_metrics.activeRigidBodies = CountActiveBodies(m_joltSystem.get(), m_bodies);

    // Jolt body stats
    m_metrics.collisionPairs = m_joltSystem->GetNumActiveBodies(JPH::EBodyType::RigidBody);
    m_metrics.broadphaseProxies = static_cast<uint32_t>(m_bodies.size());
}

namespace
{
    /// Assigns the EventBus roles of one sensor overlap: triggerId is the sensor body's entity and entityId the
    /// body that entered it, whatever order Jolt reported the pair in. Two sensors keep the reported order.
    Spark::TriggerEnterEvent MakeTriggerEnterEvent(const PhysicsBody& bodyA, const PhysicsBody& bodyB)
    {
        if (bodyA.IsTrigger() && !bodyB.IsTrigger())
        {
            return Spark::TriggerEnterEvent{bodyB.GetEntityID(), bodyA.GetEntityID()};
        }
        return Spark::TriggerEnterEvent{bodyA.GetEntityID(), bodyB.GetEntityID()};
    }
} // namespace

void PhysicsSystem::PurgeBodyTracking(uint32_t joltBodyID)
{
    uint64_t removedInstanceId = 0;
    const auto instIt = m_bodyInstanceIds.find(joltBodyID);
    if (instIt != m_bodyInstanceIds.end())
    {
        removedInstanceId = instIt->second;
        m_bodyInstanceIds.erase(instIt);
    }

    m_bodyIDMap.erase(joltBodyID);

    auto matchesRemoved = [joltBodyID, removedInstanceId](const TriggerPair& pair)
    {
        if (pair.bodyIdA == joltBodyID || pair.bodyIdB == joltBodyID)
        {
            return true;
        }
        if (removedInstanceId != 0 && (pair.instanceA == removedInstanceId || pair.instanceB == removedInstanceId))
        {
            return true;
        }
        return false;
    };

    std::erase_if(m_activeTriggerPairs, matchesRemoved);
    if (m_inFlightTriggerPairs != nullptr)
    {
        std::erase_if(*m_inFlightTriggerPairs, matchesRemoved);
    }

    if (m_contactListener)
    {
        static_cast<SparkContactListener*>(m_contactListener.get())->PurgeBodyContacts(joltBodyID);
    }

    {
        std::lock_guard<std::mutex> lock(m_surfaceVelocityMutex);
        m_surfaceVelocities.erase(joltBodyID);
    }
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
    if (m_contactListener)
    {
        static_cast<SparkContactListener*>(m_contactListener.get())->ClearContacts();
    }
    {
        std::lock_guard<std::mutex> lock(m_surfaceVelocityMutex);
        m_surfaceVelocities.clear();
    }
}

void PhysicsSystem::ProcessCollisions()
{
    if (!m_joltSystem)
    {
        return;
    }

    auto hasLivePairInstances = [this](const TriggerPair& pair)
    {
        if (!m_bodyIDMap.contains(pair.bodyIdA) || !m_bodyIDMap.contains(pair.bodyIdB))
        {
            return false;
        }
        const auto instA = m_bodyInstanceIds.find(pair.bodyIdA);
        const auto instB = m_bodyInstanceIds.find(pair.bodyIdB);
        return instA != m_bodyInstanceIds.end() && instB != m_bodyInstanceIds.end() &&
               instA->second == pair.instanceA && instB->second == pair.instanceB;
    };

    std::vector<TriggerPair> currentTriggerPairs;
    currentTriggerPairs.reserve(m_activeTriggerPairs.size());

    struct ScopedInFlightTriggerPairs
    {
        std::vector<TriggerPair>*& slot;
        std::vector<TriggerPair>* previous = nullptr;
        ScopedInFlightTriggerPairs(std::vector<TriggerPair>*& targetSlot, std::vector<TriggerPair>* current)
            : slot(targetSlot), previous(targetSlot)
        {
            slot = current;
        }
        ~ScopedInFlightTriggerPairs() { slot = previous; }
    };
    const ScopedInFlightTriggerPairs inFlightGuard(m_inFlightTriggerPairs, &currentTriggerPairs);

    DispatchCollisionCallbacks(currentTriggerPairs);

    // Jolt stops reporting contacts for a body that goes to sleep, so an overlap whose bodies are all asleep (or
    // static, like most sensors) has no report this step although nothing moved. Keep such a pair active instead of
    // exiting it: the exit fires once a woken body is no longer reported inside, and waking inside the sensor
    // re-reports the overlap as the already-active pair, so no second enter fires either.
    const auto previousPairs = m_activeTriggerPairs;
    for (const auto& prev : previousPairs)
    {
        if (std::find(currentTriggerPairs.begin(), currentTriggerPairs.end(), prev) == currentTriggerPairs.end() &&
            hasLivePairInstances(prev) && !m_bodyIDMap.at(prev.bodyIdA)->IsActive() &&
            !m_bodyIDMap.at(prev.bodyIdB)->IsActive())
        {
            currentTriggerPairs.push_back(prev);
        }
    }

    UpdateTriggerExitEvents(currentTriggerPairs);
    std::erase_if(currentTriggerPairs,
                  [&hasLivePairInstances](const TriggerPair& pair) { return !hasLivePairInstances(pair); });
    m_activeTriggerPairs = std::move(currentTriggerPairs);
}

void PhysicsSystem::DispatchCollisionCallbacks(std::vector<TriggerPair>& outTriggerPairs)
{
    // Drain contacts collected by SparkContactListener during the simulation step
    auto* listener = static_cast<SparkContactListener*>(m_contactListener.get());
    if (!listener)
    {
        return;
    }

    auto contacts = listener->DrainContacts();

    // Snapshot the whole batch before user code can recycle a Jolt ID (including its sequence byte).
    // The drained vector owns the contact data and stays unchanged throughout dispatch.
    struct ResolvedContact
    {
        const SparkContactListener::PendingContact& contact;
        TriggerPair pair;
    };
    std::vector<ResolvedContact> batch;
    batch.reserve(contacts.size());
    for (const auto& contact : contacts)
    {
        const auto [firstId, secondId] = std::minmax(contact.bodyID1, contact.bodyID2);
        const auto instItA = m_bodyInstanceIds.find(firstId);
        const auto instItB = m_bodyInstanceIds.find(secondId);
        if (!m_bodyIDMap.contains(firstId) || !m_bodyIDMap.contains(secondId) || instItA == m_bodyInstanceIds.end() ||
            instItB == m_bodyInstanceIds.end())
        {
            continue;
        }
        batch.push_back({contact, {firstId, secondId, instItA->second, instItB->second}});
    }

    const auto isLive = [this](const TriggerPair& pair)
    {
        const auto a = m_bodyInstanceIds.find(pair.bodyIdA);
        const auto b = m_bodyInstanceIds.find(pair.bodyIdB);
        return m_bodyIDMap.contains(pair.bodyIdA) && m_bodyIDMap.contains(pair.bodyIdB) &&
               a != m_bodyInstanceIds.end() && b != m_bodyInstanceIds.end() && a->second == pair.instanceA &&
               b->second == pair.instanceB;
    };
    for (const auto& [contact, pair] : batch)
    {
        if (!isLive(pair))
        {
            continue;
        }
        PhysicsBody* bodyA = FindBodyByJoltID(contact.bodyID1);
        PhysicsBody* bodyB = FindBodyByJoltID(contact.bodyID2);
        if (!bodyA || !bodyB)
        {
            continue;
        }

        // Handle trigger (sensor) contacts
        if (contact.isSensor)
        {
            // A multi-tick StepFixed() drains both the add and the persist report of one overlap (and a compound
            // shape reports one manifold per sub-shape): record each pair once so it enters and exits once.
            if (std::find(outTriggerPairs.begin(), outTriggerPairs.end(), pair) != outTriggerPairs.end())
            {
                continue;
            }
            outTriggerPairs.push_back(pair);

            const bool wasActive =
                std::find(m_activeTriggerPairs.begin(), m_activeTriggerPairs.end(), pair) != m_activeTriggerPairs.end();
            if (!wasActive)
            {
                if (m_triggerCallback)
                {
                    m_triggerCallback(bodyA, bodyB, true);
                }

                // Re-verify both original body instances are still live after user callback before publishing EventBus.
                if (!isLive(pair))
                {
                    continue;
                }

                // Published whether or not a trigger callback is installed: the EventBus is how engine-owned
                // consumers (script OnTriggerEnter/OnTriggerExit dispatch) observe sensor overlaps.
                if (m_eventBus)
                {
                    m_eventBus->Publish(MakeTriggerEnterEvent(*bodyA, *bodyB));
                }
            }
            continue;
        }

        // Fire collision callback for non-trigger contacts
        if (m_collisionCallback)
        {
            ContactInfo info{};
            info.bodyA = bodyA;
            info.bodyB = bodyB;
            info.contactPoint = contact.contactPoint;
            info.contactNormal = contact.contactNormal;
            info.penetrationDepth = contact.penetrationDepth;
            info.appliedImpulse = 0.0f; // Jolt doesn't expose applied impulse in contact listener
            info.entityIdA = bodyA->GetEntityID();
            info.entityIdB = bodyB->GetEntityID();

            m_collisionCallback(info);
        }

        if (m_eventBus && isLive(pair))
        {
            m_eventBus->Publish(Spark::CollisionEvent{bodyA->GetEntityID(), bodyB->GetEntityID(), 0.0f});
        }
    }
}

void PhysicsSystem::UpdateTriggerExitEvents(const std::vector<TriggerPair>& currentTriggerPairs)
{
    if (!m_triggerCallback && !m_eventBus)
    {
        return;
    }

    const auto previousPairs = m_activeTriggerPairs;
    for (const auto& prev : previousPairs)
    {
        bool stillActive = false;
        for (const auto& curr : currentTriggerPairs)
        {
            if (curr == prev)
            {
                stillActive = true;
                break;
            }
        }
        if (!stillActive)
        {
            const auto instA = m_bodyInstanceIds.find(prev.bodyIdA);
            const auto instB = m_bodyInstanceIds.find(prev.bodyIdB);
            if (instA == m_bodyInstanceIds.end() || instB == m_bodyInstanceIds.end() ||
                instA->second != prev.instanceA || instB->second != prev.instanceB)
            {
                continue;
            }

            PhysicsBody* first = FindBodyByJoltID(prev.bodyIdA);
            PhysicsBody* second = FindBodyByJoltID(prev.bodyIdB);
            if (!first || !second)
            {
                continue;
            }
            if (m_triggerCallback)
            {
                m_triggerCallback(first, second, false);
            }

            const auto postA = m_bodyInstanceIds.find(prev.bodyIdA);
            const auto postB = m_bodyInstanceIds.find(prev.bodyIdB);
            if (m_eventBus && m_bodyIDMap.contains(prev.bodyIdA) && m_bodyIDMap.contains(prev.bodyIdB) &&
                postA != m_bodyInstanceIds.end() && postB != m_bodyInstanceIds.end() &&
                postA->second == prev.instanceA && postB->second == prev.instanceB)
            {
                const Spark::TriggerEnterEvent roles = MakeTriggerEnterEvent(*first, *second);
                m_eventBus->Publish(Spark::TriggerExitEvent{roles.entityId, roles.triggerId});
            }
        }
    }
}

void PhysicsSystem::SetGravity(const XMFLOAT3& gravity)
{
    if (!m_joltSystem || !std::isfinite(gravity.x) || !std::isfinite(gravity.y) || !std::isfinite(gravity.z))
    {
        return;
    }
    m_joltSystem->SetGravity(JPH::Vec3(gravity.x, gravity.y, gravity.z));
}

XMFLOAT3 PhysicsSystem::GetGravity() const
{
    if (!m_joltSystem)
        return {0.0f, -9.8f, 0.0f};
    JPH::Vec3 g = m_joltSystem->GetGravity();
    return XMFLOAT3(g.GetX(), g.GetY(), g.GetZ());
}

void PhysicsSystem::SetDeterministicSimulation(bool enabled)
{
    m_deterministicMode = enabled;
    if (m_joltSystem)
    {
        JPH::PhysicsSettings settings = m_joltSystem->GetPhysicsSettings();
        settings.mDeterministicSimulation = enabled;
        m_joltSystem->SetPhysicsSettings(settings);
    }
}

PhysicsBody* PhysicsSystem::FindBodyByJoltID(uint32_t joltBodyID) const
{
    auto it = m_bodyIDMap.find(joltBodyID);
    return (it != m_bodyIDMap.end()) ? it->second : nullptr;
}
