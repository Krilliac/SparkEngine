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

      private:
        ::PhysicsSystem& m_physics;
    };
} // namespace Spark
