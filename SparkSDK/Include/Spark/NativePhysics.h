/**
 * @file NativePhysics.h
 * @brief Engine-linked native physics calls. The world and returned body
 * pointers are borrowed. Consume overlaps synchronously before the next
 * world update or body removal.
 */
#pragma once

#include <Spark/NativeTypes.h>
#include <string>
#include <vector>

class PhysicsSystem;
class PhysicsBody;

namespace Spark
{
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

      private:
        ::PhysicsSystem& m_physics;
    };
} // namespace Spark
