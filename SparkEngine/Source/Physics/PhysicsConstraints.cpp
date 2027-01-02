#include "../Core/Platform.h"
/**
 * @file PhysicsConstraints.cpp
 * @brief Constraint creation and removal for PhysicsSystem
 * @author Spark Engine Team
 * @date 2025
 *
 * Contains all constraint creation methods (hinge, slider, fixed, point-to-point,
 * cone-twist, distance, cone, 6DOF, pulley, gear, rack-and-pinion, path) and
 * constraint removal. Uses Jolt Physics API.
 */

#include "PhysicsSystem.h"
#include "../Utils/LogMacros.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/ConeConstraint.h>
#include <Jolt/Physics/Constraints/GearConstraint.h>
#include <Jolt/Physics/Constraints/RackAndPinionConstraint.h>
#include <Jolt/Physics/Constraints/PulleyConstraint.h>
#include <Jolt/Physics/Constraints/PathConstraint.h>
#include <Jolt/Physics/Constraints/PathConstraintPathHermite.h>
#include <Jolt/Physics/Constraints/SixDOFConstraint.h>

JPH_SUPPRESS_WARNINGS
#include "JoltWarningRestore.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

using namespace DirectX;

namespace
{
    bool ValidAnchor(const XMFLOAT3& p)
    {
        // Jolt computes lengths in float. Leave headroom for the difference of two anchors.
        constexpr double maxSquared = (std::numeric_limits<float>::max)() / 4.0;
        const double x = p.x, y = p.y, z = p.z;
        return x * x + y * y + z * z <= maxSquared;
    }

    bool ConstraintAxis(const XMFLOAT3& axis, JPH::Vec3& unit)
    {
        const double x = axis.x, y = axis.y, z = axis.z;
        const double length = std::sqrt(x * x + y * y + z * z);
        if (!std::isfinite(length) || length == 0.0)
        {
            return false;
        }
        unit =
            JPH::Vec3(static_cast<float>(x / length), static_cast<float>(y / length), static_cast<float>(z / length));
        return true;
    }

    bool ConstraintFrame(const XMMATRIX& frame, XMFLOAT3& position)
    {
        XMFLOAT4X4 values;
        XMStoreFloat4x4(&values, frame);
        for (const auto& row : values.m)
        {
            for (float value : row)
            {
                if (!std::isfinite(value))
                {
                    return false;
                }
            }
        }
        XMVECTOR scale, rotation, translation;
        if (!XMMatrixDecompose(&scale, &rotation, &translation, frame))
        {
            return false;
        }
        XMFLOAT3 factors;
        XMStoreFloat3(&factors, scale);
        XMStoreFloat3(&position, translation);
        return ValidAnchor(position) && ValidAnchor(factors) && factors.x != 0.f && factors.y != 0.f &&
               factors.z != 0.f;
    }

    // Jolt solves pinion angle - mRatio * rack distance == 0. Spark takes metres
    // per radian. Keep the squared ratio in the solver's float range.
    bool CouplingRatio(float ratio, float& nativeRatio)
    {
        if (!std::isfinite(ratio) || ratio == 0.f)
        {
            return false;
        }
        const double inverse = 1.0 / static_cast<double>(ratio);
        if (inverse * inverse > (std::numeric_limits<float>::max)())
        {
            return false;
        }
        nativeRatio = static_cast<float>(inverse);
        return nativeRatio != 0.f;
    }

    // Hinge angle and slider distance measure body 2 relative to body 1. Their
    // constraint frames expose the driven axis as column X in each body's local space.
    bool CouplingAxis(const JPH::TwoBodyConstraint& driver, const JPH::Body* driven, JPH::Vec3& axis)
    {
        if (!driven->IsDynamic())
        {
            return false;
        }
        if (driver.GetBody1() == driven)
        {
            axis = -driver.GetConstraintToBody1Matrix().GetAxisX();
        }
        else if (driver.GetBody2() == driven)
        {
            axis = driver.GetConstraintToBody2Matrix().GetAxisX();
        }
        else
        {
            return false;
        }
        return axis.IsNormalized(1.e-4f);
    }

    bool ValidConstraintAngle(float value)
    {
        return value >= 0.f && value <= std::numbers::pi_v<float>;
    }
} // namespace
// ============================================================================
// CONSTRAINT CREATION
// ============================================================================

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreateHingeConstraint(std::shared_ptr<PhysicsBody> bodyA,
                                                                        std::shared_ptr<PhysicsBody> bodyB,
                                                                        const XMFLOAT3& pivotA, const XMFLOAT3& pivotB,
                                                                        const XMFLOAT3& axisA, const XMFLOAT3& axisB)
{
    if (!m_joltSystem || !bodyA || !bodyB || bodyA == bodyB || !ValidAnchor(pivotA) || !ValidAnchor(pivotB))
    {
        return nullptr;
    }

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    JPH::BodyID idA(bodyA->GetJoltBodyID());
    JPH::BodyID idB(bodyB->GetJoltBodyID());

    if (!bodyInterface.IsAdded(idA) || !bodyInterface.IsAdded(idB))
        return nullptr;

    JPH::HingeConstraintSettings settings;
    settings.mPoint1 = JPH::RVec3(pivotA.x, pivotA.y, pivotA.z);
    settings.mPoint2 = JPH::RVec3(pivotB.x, pivotB.y, pivotB.z);
    if (!ConstraintAxis(axisA, settings.mHingeAxis1) || !ConstraintAxis(axisB, settings.mHingeAxis2))
    {
        return nullptr;
    }
    settings.mNormalAxis1 = settings.mHingeAxis1.GetNormalizedPerpendicular();
    settings.mNormalAxis2 = settings.mHingeAxis2.GetNormalizedPerpendicular();
    settings.mSpace = JPH::EConstraintSpace::WorldSpace;

    JPH::Body* joltBodyA = m_joltSystem->GetBodyLockInterface().TryGetBody(idA);
    JPH::Body* joltBodyB = m_joltSystem->GetBodyLockInterface().TryGetBody(idB);
    if (!joltBodyA || !joltBodyB)
        return nullptr;

    JPH::Constraint* joltConstraint = settings.Create(*joltBodyA, *joltBodyB);
    m_joltSystem->AddConstraint(joltConstraint);

    auto constraint = std::make_shared<PhysicsConstraint>(ConstraintType::Hinge, joltConstraint);
    m_constraints.push_back(constraint);

    return constraint;
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreateSliderConstraint(std::shared_ptr<PhysicsBody> bodyA,
                                                                         std::shared_ptr<PhysicsBody> bodyB,
                                                                         const XMMATRIX& frameA, const XMMATRIX& frameB)
{
    if (!m_joltSystem || !bodyA || !bodyB || bodyA == bodyB)
    {
        return nullptr;
    }

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    JPH::BodyID idA(bodyA->GetJoltBodyID());
    JPH::BodyID idB(bodyB->GetJoltBodyID());

    if (!bodyInterface.IsAdded(idA) || !bodyInterface.IsAdded(idB))
        return nullptr;

    // Extract positions and slide axis from frame matrices
    XMFLOAT3 posA, posB;
    if (!ConstraintFrame(frameA, posA) || !ConstraintFrame(frameB, posB))
    {
        return nullptr;
    }

    JPH::SliderConstraintSettings settings;
    settings.mPoint1 = JPH::RVec3(posA.x, posA.y, posA.z);
    settings.mPoint2 = JPH::RVec3(posB.x, posB.y, posB.z);
    settings.mSliderAxis1 = JPH::Vec3(1, 0, 0); // Default slide along X
    settings.mSliderAxis2 = JPH::Vec3(1, 0, 0);
    settings.mSpace = JPH::EConstraintSpace::WorldSpace;

    JPH::Body* joltBodyA = m_joltSystem->GetBodyLockInterface().TryGetBody(idA);
    JPH::Body* joltBodyB = m_joltSystem->GetBodyLockInterface().TryGetBody(idB);
    if (!joltBodyA || !joltBodyB)
        return nullptr;

    JPH::Constraint* joltConstraint = settings.Create(*joltBodyA, *joltBodyB);
    m_joltSystem->AddConstraint(joltConstraint);

    auto constraint = std::make_shared<PhysicsConstraint>(ConstraintType::Slider, joltConstraint);
    m_constraints.push_back(constraint);

    return constraint;
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreateFixedConstraint(
    std::shared_ptr<PhysicsBody> bodyA, std::shared_ptr<PhysicsBody> bodyB, const XMMATRIX& frameA,
    [[maybe_unused]] const XMMATRIX&
        frameB) // Intentional: Jolt fixed constraint uses point1==point2; frameB reserved for future axis-aligned constraints
{
    if (!m_joltSystem || !bodyA || !bodyB || bodyA == bodyB)
    {
        return nullptr;
    }

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    JPH::BodyID idA(bodyA->GetJoltBodyID());
    JPH::BodyID idB(bodyB->GetJoltBodyID());

    if (!bodyInterface.IsAdded(idA) || !bodyInterface.IsAdded(idB))
        return nullptr;

    XMFLOAT3 posA;
    if (!ConstraintFrame(frameA, posA))
    {
        return nullptr;
    }

    JPH::FixedConstraintSettings settings;
    settings.mPoint1 = JPH::RVec3(posA.x, posA.y, posA.z);
    settings.mPoint2 = settings.mPoint1;
    settings.mSpace = JPH::EConstraintSpace::WorldSpace;

    JPH::Body* joltBodyA = m_joltSystem->GetBodyLockInterface().TryGetBody(idA);
    JPH::Body* joltBodyB = m_joltSystem->GetBodyLockInterface().TryGetBody(idB);
    if (!joltBodyA || !joltBodyB)
        return nullptr;

    JPH::Constraint* joltConstraint = settings.Create(*joltBodyA, *joltBodyB);
    m_joltSystem->AddConstraint(joltConstraint);

    auto constraint = std::make_shared<PhysicsConstraint>(ConstraintType::Fixed, joltConstraint);
    m_constraints.push_back(constraint);

    return constraint;
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreatePoint2PointConstraint(std::shared_ptr<PhysicsBody> bodyA,
                                                                              std::shared_ptr<PhysicsBody> bodyB,
                                                                              const XMFLOAT3& pivotA,
                                                                              const XMFLOAT3& pivotB)
{
    if (!m_joltSystem || !bodyA || bodyA == bodyB || !ValidAnchor(pivotA) || !ValidAnchor(pivotB))
    {
        return nullptr;
    }

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    JPH::BodyID idA(bodyA->GetJoltBodyID());

    if (!bodyInterface.IsAdded(idA))
        return nullptr;

    JPH::PointConstraintSettings settings;
    settings.mPoint1 = JPH::RVec3(pivotA.x, pivotA.y, pivotA.z);
    settings.mPoint2 = JPH::RVec3(pivotB.x, pivotB.y, pivotB.z);
    settings.mSpace = JPH::EConstraintSpace::WorldSpace;

    JPH::Body* joltBodyA = m_joltSystem->GetBodyLockInterface().TryGetBody(idA);
    if (!joltBodyA)
        return nullptr;

    JPH::Constraint* joltConstraint = nullptr;
    if (bodyB)
    {
        JPH::BodyID idB(bodyB->GetJoltBodyID());
        if (!bodyInterface.IsAdded(idB))
            return nullptr;
        JPH::Body* joltBodyB = m_joltSystem->GetBodyLockInterface().TryGetBody(idB);
        if (!joltBodyB)
            return nullptr;
        joltConstraint = settings.Create(*joltBodyA, *joltBodyB);
    }
    else
    {
        joltConstraint = settings.Create(*joltBodyA, JPH::Body::sFixedToWorld);
    }

    m_joltSystem->AddConstraint(joltConstraint);

    auto constraint = std::make_shared<PhysicsConstraint>(ConstraintType::Point2Point, joltConstraint);
    m_constraints.push_back(constraint);

    return constraint;
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreateConeTwistConstraint(std::shared_ptr<PhysicsBody> bodyA,
                                                                            std::shared_ptr<PhysicsBody> bodyB,
                                                                            const XMMATRIX& frameA,
                                                                            const XMMATRIX& frameB, float swingSpan1,
                                                                            float swingSpan2, float twistSpan)
{
    if (!m_joltSystem || !bodyA || !bodyB || bodyA == bodyB || !ValidConstraintAngle(swingSpan1) ||
        !ValidConstraintAngle(swingSpan2) || !ValidConstraintAngle(twistSpan))
    {
        return nullptr;
    }

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    JPH::BodyID idA(bodyA->GetJoltBodyID());
    JPH::BodyID idB(bodyB->GetJoltBodyID());

    if (!bodyInterface.IsAdded(idA) || !bodyInterface.IsAdded(idB))
        return nullptr;

    XMFLOAT3 posA, posB;
    if (!ConstraintFrame(frameA, posA) || !ConstraintFrame(frameB, posB))
    {
        return nullptr;
    }

    JPH::SwingTwistConstraintSettings settings;
    settings.mPosition1 = JPH::RVec3(posA.x, posA.y, posA.z);
    settings.mPosition2 = JPH::RVec3(posB.x, posB.y, posB.z);
    settings.mTwistAxis1 = JPH::Vec3(0, 0, 1);
    settings.mTwistAxis2 = JPH::Vec3(0, 0, 1);
    settings.mPlaneAxis1 = JPH::Vec3(1, 0, 0);
    settings.mPlaneAxis2 = JPH::Vec3(1, 0, 0);
    settings.mNormalHalfConeAngle = swingSpan1;
    settings.mPlaneHalfConeAngle = swingSpan2;
    settings.mTwistMinAngle = -twistSpan;
    settings.mTwistMaxAngle = twistSpan;
    settings.mSpace = JPH::EConstraintSpace::WorldSpace;

    JPH::Body* joltBodyA = m_joltSystem->GetBodyLockInterface().TryGetBody(idA);
    JPH::Body* joltBodyB = m_joltSystem->GetBodyLockInterface().TryGetBody(idB);
    if (!joltBodyA || !joltBodyB)
        return nullptr;

    JPH::Constraint* joltConstraint = settings.Create(*joltBodyA, *joltBodyB);
    m_joltSystem->AddConstraint(joltConstraint);

    auto constraint = std::make_shared<PhysicsConstraint>(ConstraintType::ConeTwist, joltConstraint);
    m_constraints.push_back(constraint);

    return constraint;
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreateDistanceConstraint(std::shared_ptr<PhysicsBody> bodyA,
                                                                           std::shared_ptr<PhysicsBody> bodyB,
                                                                           const XMFLOAT3& pivotA,
                                                                           const XMFLOAT3& pivotB, float minDistance,
                                                                           float maxDistance)
{
    if (!m_joltSystem || !bodyA || !bodyB || bodyA == bodyB || !ValidAnchor(pivotA) || !ValidAnchor(pivotB) ||
        !std::isfinite(minDistance) || !std::isfinite(maxDistance) ||
        (minDistance >= 0.f && maxDistance >= 0.f && minDistance > maxDistance))
    {
        return nullptr;
    }

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    JPH::BodyID idA(bodyA->GetJoltBodyID());
    JPH::BodyID idB(bodyB->GetJoltBodyID());

    if (!bodyInterface.IsAdded(idA) || !bodyInterface.IsAdded(idB))
        return nullptr;

    JPH::DistanceConstraintSettings settings;
    settings.mPoint1 = JPH::RVec3(pivotA.x, pivotA.y, pivotA.z);
    settings.mPoint2 = JPH::RVec3(pivotB.x, pivotB.y, pivotB.z);
    settings.mSpace = JPH::EConstraintSpace::WorldSpace;
    if (minDistance >= 0.0f)
        settings.mMinDistance = minDistance;
    if (maxDistance >= 0.0f)
        settings.mMaxDistance = maxDistance;

    JPH::Body* joltBodyA = m_joltSystem->GetBodyLockInterface().TryGetBody(idA);
    JPH::Body* joltBodyB = m_joltSystem->GetBodyLockInterface().TryGetBody(idB);
    if (!joltBodyA || !joltBodyB)
        return nullptr;

    JPH::Constraint* joltConstraint = settings.Create(*joltBodyA, *joltBodyB);
    m_joltSystem->AddConstraint(joltConstraint);

    auto constraint = std::make_shared<PhysicsConstraint>(ConstraintType::Distance, joltConstraint);
    m_constraints.push_back(constraint);
    return constraint;
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreateConeConstraint(std::shared_ptr<PhysicsBody> bodyA,
                                                                       std::shared_ptr<PhysicsBody> bodyB,
                                                                       const XMFLOAT3& pivot, const XMFLOAT3& twistAxis,
                                                                       float halfConeAngle)
{
    if (!m_joltSystem || !bodyA || !bodyB || bodyA == bodyB || !ValidAnchor(pivot) ||
        !ValidConstraintAngle(halfConeAngle))
    {
        return nullptr;
    }

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    JPH::BodyID idA(bodyA->GetJoltBodyID());
    JPH::BodyID idB(bodyB->GetJoltBodyID());

    if (!bodyInterface.IsAdded(idA) || !bodyInterface.IsAdded(idB))
        return nullptr;

    JPH::ConeConstraintSettings settings;
    settings.mPoint1 = JPH::RVec3(pivot.x, pivot.y, pivot.z);
    settings.mPoint2 = settings.mPoint1;
    if (!ConstraintAxis(twistAxis, settings.mTwistAxis1))
    {
        return nullptr;
    }
    settings.mTwistAxis2 = settings.mTwistAxis1;
    settings.mHalfConeAngle = halfConeAngle;
    settings.mSpace = JPH::EConstraintSpace::WorldSpace;

    JPH::Body* joltBodyA = m_joltSystem->GetBodyLockInterface().TryGetBody(idA);
    JPH::Body* joltBodyB = m_joltSystem->GetBodyLockInterface().TryGetBody(idB);
    if (!joltBodyA || !joltBodyB)
        return nullptr;

    JPH::Constraint* joltConstraint = settings.Create(*joltBodyA, *joltBodyB);
    m_joltSystem->AddConstraint(joltConstraint);

    auto constraint = std::make_shared<PhysicsConstraint>(ConstraintType::Cone, joltConstraint);
    m_constraints.push_back(constraint);
    return constraint;
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreateSixDOFConstraint(std::shared_ptr<PhysicsBody> bodyA,
                                                                         std::shared_ptr<PhysicsBody> bodyB,
                                                                         const XMMATRIX& frameA, const XMMATRIX& frameB)
{
    if (!m_joltSystem || !bodyA || !bodyB || bodyA == bodyB)
    {
        return nullptr;
    }

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    JPH::BodyID idA(bodyA->GetJoltBodyID());
    JPH::BodyID idB(bodyB->GetJoltBodyID());

    if (!bodyInterface.IsAdded(idA) || !bodyInterface.IsAdded(idB))
        return nullptr;

    XMFLOAT3 posA, posB;
    if (!ConstraintFrame(frameA, posA) || !ConstraintFrame(frameB, posB))
    {
        return nullptr;
    }

    JPH::SixDOFConstraintSettings settings;
    settings.mPosition1 = JPH::RVec3(posA.x, posA.y, posA.z);
    settings.mPosition2 = JPH::RVec3(posB.x, posB.y, posB.z);
    settings.mAxisX1 = JPH::Vec3(1, 0, 0);
    settings.mAxisY1 = JPH::Vec3(0, 1, 0);
    settings.mAxisX2 = JPH::Vec3(1, 0, 0);
    settings.mAxisY2 = JPH::Vec3(0, 1, 0);
    settings.mSpace = JPH::EConstraintSpace::WorldSpace;

    JPH::Body* joltBodyA = m_joltSystem->GetBodyLockInterface().TryGetBody(idA);
    JPH::Body* joltBodyB = m_joltSystem->GetBodyLockInterface().TryGetBody(idB);
    if (!joltBodyA || !joltBodyB)
        return nullptr;

    JPH::Constraint* joltConstraint = settings.Create(*joltBodyA, *joltBodyB);
    m_joltSystem->AddConstraint(joltConstraint);

    auto constraint = std::make_shared<PhysicsConstraint>(ConstraintType::Generic6DOF, joltConstraint);
    m_constraints.push_back(constraint);
    return constraint;
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreatePulleyConstraint(
    std::shared_ptr<PhysicsBody> bodyA, std::shared_ptr<PhysicsBody> bodyB, const XMFLOAT3& fixedPointA,
    const XMFLOAT3& fixedPointB, const XMFLOAT3& bodyPointA, const XMFLOAT3& bodyPointB, float ratio)
{
    if (!m_joltSystem || !bodyA || !bodyB || bodyA == bodyB || !ValidAnchor(fixedPointA) || !ValidAnchor(fixedPointB) ||
        !ValidAnchor(bodyPointA) || !ValidAnchor(bodyPointB) || !std::isfinite(ratio) || ratio <= 0.f)
    {
        return nullptr;
    }

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    JPH::BodyID idA(bodyA->GetJoltBodyID());
    JPH::BodyID idB(bodyB->GetJoltBodyID());

    if (!bodyInterface.IsAdded(idA) || !bodyInterface.IsAdded(idB))
        return nullptr;

    JPH::PulleyConstraintSettings settings;
    settings.mBodyPoint1 = JPH::RVec3(bodyPointA.x, bodyPointA.y, bodyPointA.z);
    settings.mBodyPoint2 = JPH::RVec3(bodyPointB.x, bodyPointB.y, bodyPointB.z);
    settings.mFixedPoint1 = JPH::RVec3(fixedPointA.x, fixedPointA.y, fixedPointA.z);
    settings.mFixedPoint2 = JPH::RVec3(fixedPointB.x, fixedPointB.y, fixedPointB.z);
    settings.mRatio = ratio;
    settings.mSpace = JPH::EConstraintSpace::WorldSpace;

    JPH::Body* joltBodyA = m_joltSystem->GetBodyLockInterface().TryGetBody(idA);
    JPH::Body* joltBodyB = m_joltSystem->GetBodyLockInterface().TryGetBody(idB);
    if (!joltBodyA || !joltBodyB)
        return nullptr;

    JPH::Constraint* joltConstraint = settings.Create(*joltBodyA, *joltBodyB);
    m_joltSystem->AddConstraint(joltConstraint);

    auto constraint = std::make_shared<PhysicsConstraint>(ConstraintType::Pulley, joltConstraint);
    m_constraints.push_back(constraint);
    return constraint;
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreateGearConstraint(std::shared_ptr<PhysicsBody> bodyA,
                                                                       std::shared_ptr<PhysicsBody> bodyB,
                                                                       std::shared_ptr<PhysicsConstraint> hingeA,
                                                                       std::shared_ptr<PhysicsConstraint> hingeB,
                                                                       float ratio)
{
    if (!m_joltSystem || !bodyA || !bodyB || bodyA == bodyB || !hingeA || !hingeB || hingeA == hingeB ||
        hingeA->GetType() != ConstraintType::Hinge || hingeB->GetType() != ConstraintType::Hinge ||
        !std::isfinite(ratio) || ratio == 0.f || std::find(m_bodies.begin(), m_bodies.end(), bodyA) == m_bodies.end() ||
        std::find(m_bodies.begin(), m_bodies.end(), bodyB) == m_bodies.end() ||
        std::find(m_constraints.begin(), m_constraints.end(), hingeA) == m_constraints.end() ||
        std::find(m_constraints.begin(), m_constraints.end(), hingeB) == m_constraints.end())
    {
        return nullptr;
    }

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    JPH::BodyID idA(bodyA->GetJoltBodyID());
    JPH::BodyID idB(bodyB->GetJoltBodyID());
    if (!bodyInterface.IsAdded(idA) || !bodyInterface.IsAdded(idB))
        return nullptr;

    JPH::Body* joltBodyA = m_joltSystem->GetBodyLockInterface().TryGetBody(idA);
    JPH::Body* joltBodyB = m_joltSystem->GetBodyLockInterface().TryGetBody(idB);
    if (!joltBodyA || !joltBodyB)
        return nullptr;

    auto* joltHingeA = static_cast<JPH::HingeConstraint*>(hingeA->GetJoltConstraint());
    auto* joltHingeB = static_cast<JPH::HingeConstraint*>(hingeB->GetJoltConstraint());
    if (!joltHingeA || !joltHingeB)
    {
        SPARK_LOG_ERROR(Spark::LogCategory::Physics, "GearConstraint: Failed to get hinge constraints");
        return nullptr;
    }

    // Each driver must include the gear body it supplies, in either hinge endpoint.
    if ((joltHingeA->GetBody1() != joltBodyA && joltHingeA->GetBody2() != joltBodyA) ||
        (joltHingeB->GetBody1() != joltBodyB && joltHingeB->GetBody2() != joltBodyB))
    {
        return nullptr;
    }

    JPH::GearConstraintSettings settings;
    settings.mRatio = ratio;
    settings.mSpace = JPH::EConstraintSpace::WorldSpace;

    JPH::Constraint* joltConstraint = settings.Create(*joltBodyA, *joltBodyB);
    if (!joltConstraint)
    {
        SPARK_LOG_ERROR(Spark::LogCategory::Physics, "GearConstraint: Failed to create constraint");
        return nullptr;
    }
    static_cast<JPH::GearConstraint*>(joltConstraint)->SetConstraints(joltHingeA, joltHingeB);
    m_joltSystem->AddConstraint(joltConstraint);

    auto constraint = std::make_shared<PhysicsConstraint>(ConstraintType::Gear, joltConstraint);
    constraint->m_driverA = hingeA;
    constraint->m_driverB = hingeB;
    m_constraints.push_back(constraint);
    return constraint;
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreateRackAndPinionConstraint(
    std::shared_ptr<PhysicsBody> bodyA, std::shared_ptr<PhysicsBody> bodyB, std::shared_ptr<PhysicsConstraint> slider,
    std::shared_ptr<PhysicsConstraint> hinge, float ratio)
{
    if (!m_joltSystem || !bodyA || !bodyB || bodyA == bodyB || !slider || !hinge ||
        slider->GetType() != ConstraintType::Slider || hinge->GetType() != ConstraintType::Hinge ||
        std::find(m_bodies.begin(), m_bodies.end(), bodyA) == m_bodies.end() ||
        std::find(m_bodies.begin(), m_bodies.end(), bodyB) == m_bodies.end() ||
        std::find(m_constraints.begin(), m_constraints.end(), slider) == m_constraints.end() ||
        std::find(m_constraints.begin(), m_constraints.end(), hinge) == m_constraints.end())
    {
        return nullptr;
    }

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    JPH::BodyID idA(bodyA->GetJoltBodyID());
    JPH::BodyID idB(bodyB->GetJoltBodyID());
    if (!bodyInterface.IsAdded(idA) || !bodyInterface.IsAdded(idB))
        return nullptr;

    JPH::Body* joltBodyA = m_joltSystem->GetBodyLockInterface().TryGetBody(idA);
    JPH::Body* joltBodyB = m_joltSystem->GetBodyLockInterface().TryGetBody(idB);
    if (!joltBodyA || !joltBodyB)
        return nullptr;
    auto* joltSlider = static_cast<JPH::SliderConstraint*>(slider->GetJoltConstraint());
    auto* joltHinge = static_cast<JPH::HingeConstraint*>(hinge->GetJoltConstraint());
    if (!joltSlider || !joltHinge)
    {
        SPARK_LOG_ERROR(Spark::LogCategory::Physics, "RackAndPinionConstraint: Failed to get slider/hinge constraints");
        return nullptr;
    }

    // Spark takes rack first. Jolt takes pinion first, for both bodies and constraints.
    JPH::RackAndPinionConstraintSettings settings;
    settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
    if (!CouplingRatio(ratio, settings.mRatio) || !CouplingAxis(*joltHinge, joltBodyB, settings.mHingeAxis) ||
        !CouplingAxis(*joltSlider, joltBodyA, settings.mSliderAxis))
    {
        return nullptr;
    }
    JPH::Constraint* joltConstraint = settings.Create(*joltBodyB, *joltBodyA);
    if (!joltConstraint)
    {
        SPARK_LOG_ERROR(Spark::LogCategory::Physics, "RackAndPinionConstraint: Failed to create constraint");
        return nullptr;
    }
    static_cast<JPH::RackAndPinionConstraint*>(joltConstraint)->SetConstraints(joltHinge, joltSlider);
    m_joltSystem->AddConstraint(joltConstraint);

    auto constraint = std::make_shared<PhysicsConstraint>(ConstraintType::RackAndPinion, joltConstraint);
    constraint->m_driverA = slider;
    constraint->m_driverB = hinge;
    m_constraints.push_back(constraint);
    return constraint;
}

std::shared_ptr<PhysicsConstraint> PhysicsSystem::CreatePathConstraint(std::shared_ptr<PhysicsBody> body,
                                                                       const std::vector<XMFLOAT3>& pathPoints,
                                                                       const std::vector<XMFLOAT3>& pathTangents)
{
    if (!m_joltSystem || !body || pathPoints.size() < 2)
        return nullptr;
    if (pathPoints.size() != pathTangents.size())
        return nullptr;

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    JPH::BodyID bodyID(body->GetJoltBodyID());
    if (!bodyInterface.IsAdded(bodyID))
        return nullptr;

    // Build Hermite spline path
    JPH::Ref<JPH::PathConstraintPathHermite> path = new JPH::PathConstraintPathHermite;
    for (size_t i = 0; i < pathPoints.size(); ++i)
    {
        const auto& p = pathPoints[i];
        const auto& t = pathTangents[i];
        const JPH::Vec3 tangent(t.x, t.y, t.z);
        if (!ValidAnchor(p) || !ValidAnchor(t) || !(tangent.LengthSq() > 0.f))
        {
            return nullptr;
        }
        // A vertical tangent needs an independent reference to produce a nonzero binormal.
        // Preserve tangent magnitude because Hermite interpolation uses it for curvature.
        const auto reference =
            std::abs(tangent.Normalized().GetY()) > .999f ? JPH::Vec3::sAxisX() : JPH::Vec3::sAxisY();
        path->AddPoint(JPH::Vec3(p.x, p.y, p.z), tangent, reference);
    }

    JPH::PathConstraintSettings settings;
    settings.mPath = path.GetPtr();
    settings.mPathPosition = JPH::Vec3::sZero();
    settings.mPathRotation = JPH::Quat::sIdentity();

    JPH::Body* joltBody = m_joltSystem->GetBodyLockInterface().TryGetBody(bodyID);
    if (!joltBody)
        return nullptr;

    JPH::Constraint* joltConstraint = settings.Create(*joltBody, JPH::Body::sFixedToWorld);
    if (!joltConstraint)
    {
        SPARK_LOG_ERROR(Spark::LogCategory::Physics, "PathConstraint: Failed to create constraint");
        return nullptr;
    }
    m_joltSystem->AddConstraint(joltConstraint);

    auto constraint = std::make_shared<PhysicsConstraint>(ConstraintType::Path, joltConstraint);
    m_constraints.push_back(constraint);
    return constraint;
}

// ============================================================================
// CONSTRAINT REMOVAL
// ============================================================================

void PhysicsSystem::RemoveConstraint(std::shared_ptr<PhysicsConstraint> constraint)
{
    if (!constraint || std::find(m_constraints.begin(), m_constraints.end(), constraint) == m_constraints.end())
    {
        return;
    }
    std::erase_if(m_constraints,
                  [&](const auto& joint)
                  {
                      if (!joint ||
                          (joint != constraint && joint->m_driverA != constraint && joint->m_driverB != constraint))
                      {
                          return false;
                      }
                      if (m_joltSystem && joint->GetJoltConstraint())
                      {
                          m_joltSystem->RemoveConstraint(joint->GetJoltConstraint());
                      }
                      joint->DetachFromJolt();
                      return true;
                  });
}
