/**
 * @file NativePhysics.h
 * @brief Engine-linked native physics calls. The world and returned body
 * pointers are borrowed. Consume overlaps synchronously before the next
 * world update or body removal.
 */
#pragma once

#include <Spark/NativeTypes.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class PhysicsSystem;
class PhysicsBody;
class VehiclePhysics;

namespace Spark
{
    struct NativeVehicleWheelSpec
    {
        XMFLOAT3 position{0.0f, 0.0f, 0.0f};
        float radius = 0.34f;
        float width = 0.22f;
        float suspensionMinLength = 0.15f;
        float suspensionMaxLength = 0.45f;
        float suspensionFrequency = 1.8f;
        float suspensionDamping = 0.5f;
        float maxSteerAngle = 0.0f;
        float maxBrakeTorque = 0.0f;
        float maxHandBrakeTorque = 0.0f;
    };

    struct NativeVehicleSpec
    {
        float minRPM = 1000.0f;
        float maxRPM = 7000.0f;
        float differentialRatio = 3.42f;
        float maxEngineTorque = 400.0f;
        float antiRollBarStiffness = 1000.0f;
        std::vector<float> gearRatios;
        std::vector<NativeVehicleWheelSpec> wheels;
    };

    namespace NativeCollisionLayers
    {
        inline constexpr uint16_t None = 0;
        inline constexpr uint16_t WorldStatic = 1 << 0;
        inline constexpr uint16_t Player = 1 << 1;
        inline constexpr uint16_t Vehicle = 1 << 2;
        inline constexpr uint16_t Projectile = 1 << 3;
        inline constexpr uint16_t Deployable = 1 << 4;
        inline constexpr uint16_t Trigger = 1 << 5;
        inline constexpr uint16_t Debris = 1 << 6;
        inline constexpr uint16_t All = 0xFFFF;
        inline constexpr uint16_t HitscanMask = WorldStatic | Player | Vehicle | Deployable;
        inline constexpr uint16_t MovementMask = WorldStatic | Vehicle | Deployable;
        inline constexpr uint16_t PlacementMask = WorldStatic | Vehicle | Deployable | Player;
    } // namespace NativeCollisionLayers

    struct NativeRaycastHit
    {
        bool hasHit = false;
        XMFLOAT3 point{0.0f, 0.0f, 0.0f};
        XMFLOAT3 normal{0.0f, 1.0f, 0.0f};
        float distance = 0.0f;
        ::PhysicsBody* body = nullptr;
        uint32_t entityId = 0;
    };

    class NativePhysics
    {
      public:
        explicit NativePhysics(::PhysicsSystem& physics) : m_physics(physics) {}
        void Update(float deltaTime) const;
        bool SphereOverlap(const XMFLOAT3& center, float radius, std::vector<::PhysicsBody*>& results) const;
        static XMFLOAT3 GetPosition(const ::PhysicsBody& body);
        static void ApplyImpulse(::PhysicsBody& body, const XMFLOAT3& impulse);
        std::string ListBodies() const;
        void SetGravity(float x, float y, float z) const;

        bool HasJoltBackend() const;
        void StepFixed(float fixedDeltaTime) const;
        void OptimizeBroadPhase() const;
        std::shared_ptr<::PhysicsBody> CreateStaticMeshBody(std::string_view name, const XMFLOAT3* vertices,
                                                            std::size_t vertexCount, const uint32_t* indices,
                                                            std::size_t indexCount, float friction,
                                                            float restitution = 0.0f) const;
        std::shared_ptr<::PhysicsBody> CreateStaticBoxBody(std::string_view name, const XMFLOAT3& position,
                                                           const XMFLOAT3& rotationRadians,
                                                           const XMFLOAT3& fullDimensions, float friction,
                                                           float restitution = 0.0f, bool isTrigger = false) const;
        std::shared_ptr<::PhysicsBody> CreateOffsetBoxBody(std::string_view name, uint32_t entityId, float mass,
                                                           const XMFLOAT3& position, const XMFLOAT3& rotationRadians,
                                                           const XMFLOAT3& linearVelocity,
                                                           const XMFLOAT3& fullDimensions,
                                                           const XMFLOAT3& centerOfMassOffset, float friction,
                                                           float restitution, float linearDamping,
                                                           float angularDamping) const;
        std::shared_ptr<::VehiclePhysics> CreateWheeledVehicle(const std::shared_ptr<::PhysicsBody>& chassisBody,
                                                               const NativeVehicleSpec& spec) const;
        void RemoveBody(const std::shared_ptr<::PhysicsBody>& body) const;
        using TriggerContactFn = void (*)(const ::PhysicsBody* first, const ::PhysicsBody* second, bool entered,
                                          void* userData);
        void SetTriggerCallback(TriggerContactFn callback, void* userData) const;

        static uint32_t GetEntityId(const ::PhysicsBody& body);
        static float GetMass(const ::PhysicsBody& body);
        static XMFLOAT3 GetRotation(const ::PhysicsBody& body);
        static XMFLOAT3 GetLinearVelocity(const ::PhysicsBody& body);
        static void SetPosition(::PhysicsBody& body, const XMFLOAT3& position);
        static void SetRotation(::PhysicsBody& body, const XMFLOAT3& rotationRadians);
        static void SetLinearVelocity(::PhysicsBody& body, const XMFLOAT3& velocity);
        static void SetAngularVelocity(::PhysicsBody& body, const XMFLOAT3& angularVelocity);
        static void ApplyForce(::PhysicsBody& body, const XMFLOAT3& force);
        static void SetVehicleInput(::VehiclePhysics& vehicle, float throttle, float brake, float steerRadians,
                                    float handBrake);
        static float GetVehicleEngineRPM(const ::VehiclePhysics& vehicle);

        NativeRaycastHit RaycastFiltered(const XMFLOAT3& origin, const XMFLOAT3& direction, float maxDistance,
                                         uint16_t layerMask, const ::PhysicsBody* ignoreBody = nullptr) const;
        NativeRaycastHit CapsuleCastFiltered(float radius, float height, const XMFLOAT3& from, const XMFLOAT3& to,
                                             uint16_t layerMask, const ::PhysicsBody* ignoreBody = nullptr) const;
        bool SphereOverlapFiltered(const XMFLOAT3& center, float radius, uint16_t layerMask,
                                   std::vector<::PhysicsBody*>& results,
                                   const ::PhysicsBody* ignoreBody = nullptr) const;
        std::shared_ptr<::PhysicsBody> CreateDynamicBoxBody(
            std::string_view name, uint32_t entityId, float mass, const XMFLOAT3& position,
            const XMFLOAT3& rotationRadians, const XMFLOAT3& fullDimensions, float friction, float restitution,
            float linearDamping, float angularDamping, uint16_t collisionGroup = NativeCollisionLayers::WorldStatic,
            uint16_t collisionMask = NativeCollisionLayers::All) const;
        std::shared_ptr<::PhysicsBody> CreateStaticLayerBoxBody(
            std::string_view name, uint32_t entityId, const XMFLOAT3& position, const XMFLOAT3& rotationRadians,
            const XMFLOAT3& fullDimensions, float friction, float restitution, uint16_t collisionGroup,
            uint16_t collisionMask = NativeCollisionLayers::All, bool isTrigger = false) const;
        std::shared_ptr<::PhysicsBody> CreateStaticLayerMeshBody(
            std::string_view name, uint32_t entityId, const XMFLOAT3* vertices, std::size_t vertexCount,
            const uint32_t* indices, std::size_t indexCount, float friction, float restitution, uint16_t collisionGroup,
            uint16_t collisionMask = NativeCollisionLayers::All) const;
        static XMFLOAT3 GetAngularVelocity(const ::PhysicsBody& body);
        static void SetCollisionGroup(::PhysicsBody& body, uint16_t group);
        static void SetCollisionMask(::PhysicsBody& body, uint16_t mask);
        static void SetKinematic(::PhysicsBody& body, bool kinematic);
        static void ApplyTorque(::PhysicsBody& body, const XMFLOAT3& torque);

      private:
        ::PhysicsSystem& m_physics;
    };
} // namespace Spark
