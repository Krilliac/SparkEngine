#include "SoftBodyPhysics.h"
#include "../Core/Platform.h"
/**
 * @file SoftBodyPhysics.cpp
 * @brief Jolt soft body wrapper implementation
 * @author Spark Engine Team
 * @date 2025
 */

#include "PhysicsSystem.h"
#include "../Utils/ScopeGuard.h"
#include "../Utils/Validate.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/SoftBody/SoftBodyCreationSettings.h>
#include <Jolt/Physics/SoftBody/SoftBodySharedSettings.h>
#include <Jolt/Physics/SoftBody/SoftBodyMotionProperties.h>

JPH_SUPPRESS_WARNINGS
#include "JoltWarningRestore.h"
#include <algorithm>
#include <cmath>
#include <limits>
using namespace DirectX;

namespace
{
    bool ValidSoftPosition(const XMFLOAT3& p)
    {
        const double x = p.x, y = p.y, z = p.z;
        return x * x + y * y + z * z <= (std::numeric_limits<float>::max)() / 4.0;
    }

    bool ValidSoftBody(const SoftBodyDesc& desc)
    {
        if (desc.vertices.empty() || desc.vertices.size() > UINT32_MAX || desc.triangles.size() % 3 != 0 ||
            desc.numIterations == 0 || !std::isfinite(desc.pressure) || !std::isfinite(desc.gravityFactor) ||
            !std::isfinite(desc.friction) || desc.friction < 0.f || !std::isfinite(desc.restitution) ||
            desc.restitution < 0.f || !std::isfinite(desc.linearDamping) || desc.linearDamping < 0.f)
        {
            return false;
        }
        for (const auto& vertex : desc.vertices)
        {
            if (!ValidSoftPosition(vertex.position) || !std::isfinite(vertex.invMass) || vertex.invMass < 0.f ||
                (vertex.invMass > 0.f && vertex.invMass < (std::numeric_limits<float>::min)()))
            {
                return false;
            }
        }
        const auto point = [&](uint32_t i)
        {
            const auto& p = desc.vertices[i].position;
            return JPH::Vec3(p.x, p.y, p.z);
        };
        for (const auto& edge : desc.edges)
        {
            if (edge.vertex0 >= desc.vertices.size() || edge.vertex1 >= desc.vertices.size() ||
                !std::isfinite(edge.compliance) || edge.compliance < 0.f)
            {
                return false;
            }
            const float lengthSq = (point(edge.vertex0) - point(edge.vertex1)).LengthSq();
            if (!(lengthSq > 0.f) || !std::isfinite(lengthSq))
            {
                return false;
            }
        }
        for (size_t i = 0; i < desc.triangles.size(); i += 3)
        {
            const auto a = desc.triangles[i], b = desc.triangles[i + 1], c = desc.triangles[i + 2];
            if (a >= desc.vertices.size() || b >= desc.vertices.size() || c >= desc.vertices.size())
            {
                return false;
            }
            const float areaSq = (point(b) - point(a)).Cross(point(c) - point(a)).LengthSq();
            if (!(areaSq > 0.f) || !std::isfinite(areaSq))
            {
                return false;
            }
        }
        for (const auto& bind : desc.invBindMatrices)
        {
            for (const float value : bind.matrix)
            {
                if (!std::isfinite(value))
                {
                    return false;
                }
            }
        }
        for (const auto& skin : desc.skinnedConstraints)
        {
            if (skin.vertexIndex >= desc.vertices.size() || !std::isfinite(skin.maxDistance) ||
                skin.maxDistance < 0.f || !std::isfinite(skin.backStopDistance) ||
                !std::isfinite(skin.backStopRadius) || skin.backStopRadius < 0.f)
            {
                return false;
            }
            double sum = 0.0;
            for (const auto& w : skin.weights)
            {
                if (w.weight == 0.f)
                {
                    break; // First zero terminates the weight list, matching Jolt and SkinnedVertexDesc.
                }
                if (!std::isfinite(w.weight) || w.weight < 0.f ||
                    (w.weight > 0.f && w.boneIndex >= desc.invBindMatrices.size()))
                {
                    return false;
                }
                sum += w.weight;
            }
            if (sum < (std::numeric_limits<float>::min)() || sum > (std::numeric_limits<float>::max)())
            {
                return false;
            }
        }
        return true;
    }
} // namespace
// ============================================================================
// SOFT BODY IMPLEMENTATION
// ============================================================================

SoftBody::SoftBody(PhysicsSystem* physicsSystem, const SoftBodyDesc& desc) : m_desc(desc)
{
    if (!physicsSystem || !physicsSystem->GetJoltSystem())
    {
        SPARK_LOG_ERROR(Spark::LogCategory::Physics, "SoftBody creation failed: null PhysicsSystem or JoltSystem");
        return;
    }

    SPARK_LOG_INFO(Spark::LogCategory::Physics, "Creating SoftBody: %zu vertices, %zu edges, %zu triangle indices",
                   desc.vertices.size(), desc.edges.size(), desc.triangles.size());

    auto* joltSystem = physicsSystem->GetJoltSystem();
    if (!ValidSoftBody(desc))
    {
        return;
    }

    // Build shared settings (vertex positions, edges, faces)
    auto sharedSettings = new JPH::SoftBodySharedSettings; // Jolt ref-counted; body creation takes ownership

    // Add vertices
    for (const auto& v : desc.vertices)
    {
        JPH::SoftBodySharedSettings::Vertex vert;
        vert.mPosition = JPH::Float3(v.position.x, v.position.y, v.position.z);
        vert.mInvMass = v.invMass;
        sharedSettings->mVertices.push_back(vert);
    }

    // Add edge constraints
    for (const auto& edge : desc.edges)
    {
        sharedSettings->mEdgeConstraints.push_back(
            JPH::SoftBodySharedSettings::Edge(edge.vertex0, edge.vertex1, edge.compliance));
    }
    // Jolt's Edge constructor defaults every rest length to one metre.
    sharedSettings->CalculateEdgeLengths();

    // Add faces (triangles for collision)
    for (size_t i = 0; i + 2 < desc.triangles.size(); i += 3)
    {
        sharedSettings->AddFace(
            JPH::SoftBodySharedSettings::Face(desc.triangles[i], desc.triangles[i + 1], desc.triangles[i + 2]));
    }

    // Add skinned constraints (attach cloth vertices to skeleton bones)
    if (!desc.skinnedConstraints.empty() && !desc.invBindMatrices.empty())
    {
        // Add inverse bind matrices
        for (const auto& invBind : desc.invBindMatrices)
        {
            JPH::SoftBodySharedSettings::InvBind ib;
            // Convert from our column-major float[16] to Jolt's Mat44
            ib.mJointIndex = static_cast<uint32_t>(&invBind - desc.invBindMatrices.data());
            ib.mInvBind =
                JPH::Mat44(JPH::Vec4(invBind.matrix[0], invBind.matrix[1], invBind.matrix[2], invBind.matrix[3]),
                           JPH::Vec4(invBind.matrix[4], invBind.matrix[5], invBind.matrix[6], invBind.matrix[7]),
                           JPH::Vec4(invBind.matrix[8], invBind.matrix[9], invBind.matrix[10], invBind.matrix[11]),
                           JPH::Vec4(invBind.matrix[12], invBind.matrix[13], invBind.matrix[14], invBind.matrix[15]));
            sharedSettings->mInvBindMatrices.push_back(ib);
        }

        // Add skinned vertex constraints
        for (const auto& sc : desc.skinnedConstraints)
        {
            JPH::SoftBodySharedSettings::Skinned skinned(sc.vertexIndex, sc.maxDistance, sc.backStopDistance,
                                                         sc.backStopRadius);
            for (int w = 0; w < 4; w++)
            {
                if (sc.weights[w].weight <= 0.0f)
                {
                    break;
                }
                skinned.mWeights[w] =
                    JPH::SoftBodySharedSettings::SkinWeight(sc.weights[w].boneIndex, sc.weights[w].weight);
            }
            skinned.NormalizeWeights();
            sharedSettings->mSkinnedConstraints.push_back(skinned);
        }

        // Calculate normals needed for backstop constraints
        sharedSettings->CalculateSkinnedConstraintNormals();
    }

    // Optimize shared settings
    sharedSettings->Optimize();

    // Create soft body creation settings
    JPH::SoftBodyCreationSettings bodySettings(sharedSettings, JPH::RVec3::sZero(), JPH::Quat::sIdentity(),
                                               1 /* MOVING layer */);
    bodySettings.mFriction = desc.friction;
    bodySettings.mRestitution = desc.restitution;
    bodySettings.mLinearDamping = desc.linearDamping;
    bodySettings.mGravityFactor = desc.gravityFactor;
    bodySettings.mPressure = desc.pressure;
    bodySettings.mNumIterations = desc.numIterations;

    // Create the soft body
    auto& bodyInterface = joltSystem->GetBodyInterface();
    JPH::BodyID bodyID = bodyInterface.CreateAndAddSoftBody(bodySettings, JPH::EActivation::Activate);

    if (!bodyID.IsInvalid())
    {
        // Invalid wrappers never retain a world. Roll back a live body if registration fails.
        m_physicsSystem = physicsSystem;
        m_joltBodyID = bodyID.GetIndexAndSequenceNumber();
        auto rollback = Spark::MakeScopeExit([this] { DetachFromPhysicsSystem(); });
        physicsSystem->m_softBodies.push_back(this);
        rollback.Dismiss();
        SPARK_LOG_INFO(Spark::LogCategory::Physics, "SoftBody created successfully (bodyID=%u)", m_joltBodyID);
    }
    else
    {
        SPARK_LOG_ERROR(Spark::LogCategory::Physics, "SoftBody creation failed: Jolt returned invalid BodyID");
    }
}

SoftBody::~SoftBody()
{
    if (m_physicsSystem)
    {
        std::erase(m_physicsSystem->m_softBodies, this);
        DetachFromPhysicsSystem();
    }
}

void SoftBody::DetachFromPhysicsSystem()
{
    // Invalidate first. IDs are only unique within one lifetime of a Jolt world.
    auto* owner = m_physicsSystem;
    const JPH::BodyID id(m_joltBodyID);
    m_physicsSystem = nullptr;
    m_joltBodyID = JPH::BodyID::cInvalidBodyID;
    auto* world = owner ? owner->GetJoltSystem() : nullptr;
    if (!world || id.IsInvalid())
    {
        return;
    }

    auto* body = world->GetBodyLockInterface().TryGetBody(id);
    if (body && body->IsSoftBody())
    {
        auto& bodies = world->GetBodyInterface();
        if (bodies.IsAdded(id))
        {
            bodies.RemoveBody(id);
        }
        bodies.DestroyBody(id);
        owner->PurgeBodyTracking(id.GetIndexAndSequenceNumber());
    }
}

uint32_t SoftBody::GetVertexCount() const
{
    return static_cast<uint32_t>(m_desc.vertices.size());
}

XMFLOAT3 SoftBody::GetVertexPosition(uint32_t index) const
{
    if (index >= GetVertexCount() || !m_physicsSystem || !m_physicsSystem->GetJoltSystem())
    {
        return {0, 0, 0};
    }

    auto* joltSystem = m_physicsSystem->GetJoltSystem();
    JPH::BodyID bodyID(m_joltBodyID);
    if (bodyID.IsInvalid())
    {
        return {0, 0, 0};
    }
    JPH::BodyLockRead lock(joltSystem->GetBodyLockInterface(), bodyID);
    if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
    {
        SPARK_LOG_WARN(Spark::LogCategory::Physics, "SoftBody::GetVertexPosition: TryGetBody failed for bodyID=%u",
                       m_joltBodyID);
        return {0, 0, 0};
    }

    const JPH::SoftBodyMotionProperties* mp =
        static_cast<const JPH::SoftBodyMotionProperties*>(lock.GetBody().GetMotionProperties());
    if (!mp || index >= mp->GetVertices().size())
    {
        return {0, 0, 0};
    }

    const auto pos = lock.GetBody().GetCenterOfMassTransform() * mp->GetVertex(index).mPosition;
    return {static_cast<float>(pos.GetX()), static_cast<float>(pos.GetY()), static_cast<float>(pos.GetZ())};
}

XMFLOAT3 SoftBody::GetVertexNormal(uint32_t index) const
{
    if (index >= GetVertexCount() || m_desc.triangles.size() < 3 || !m_physicsSystem ||
        !m_physicsSystem->GetJoltSystem())
    {
        return {0, 1, 0};
    }

    // Compute smooth vertex normal by averaging face normals of all triangles containing this vertex
    XMFLOAT3 normal = {0, 0, 0};
    int faceCount = 0;

    for (size_t i = 0; i + 2 < m_desc.triangles.size(); i += 3)
    {
        if (m_desc.triangles[i] == index || m_desc.triangles[i + 1] == index || m_desc.triangles[i + 2] == index)
        {
            XMFLOAT3 v0 = GetVertexPosition(m_desc.triangles[i]);
            XMFLOAT3 v1 = GetVertexPosition(m_desc.triangles[i + 1]);
            XMFLOAT3 v2 = GetVertexPosition(m_desc.triangles[i + 2]);

            // Cross product of edges to get face normal
            float e1x = v1.x - v0.x, e1y = v1.y - v0.y, e1z = v1.z - v0.z;
            float e2x = v2.x - v0.x, e2y = v2.y - v0.y, e2z = v2.z - v0.z;
            normal.x += e1y * e2z - e1z * e2y;
            normal.y += e1z * e2x - e1x * e2z;
            normal.z += e1x * e2y - e1y * e2x;
            faceCount++;
        }
    }

    if (faceCount == 0)
    {
        return {0, 1, 0};
    }

    // Normalize
    const float len = std::hypot(normal.x, normal.y, normal.z);
    if (std::isfinite(len) && len > 1e-6f)
    {
        normal.x /= len;
        normal.y /= len;
        normal.z /= len;
    }
    else
    {
        return {0, 1, 0};
    }

    return normal;
}

void SoftBody::GetAllVertexPositions(std::vector<XMFLOAT3>& outPositions) const
{
    outPositions.resize(GetVertexCount());

    if (!m_physicsSystem || !m_physicsSystem->GetJoltSystem())
    {
        return;
    }

    auto* joltSystem = m_physicsSystem->GetJoltSystem();
    JPH::BodyID bodyID(m_joltBodyID);
    if (bodyID.IsInvalid())
    {
        return;
    }
    JPH::BodyLockRead lock(joltSystem->GetBodyLockInterface(), bodyID);
    if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
    {
        SPARK_LOG_WARN(Spark::LogCategory::Physics, "SoftBody::GetAllVertexPositions: TryGetBody failed for bodyID=%u",
                       m_joltBodyID);
        return;
    }

    const JPH::SoftBodyMotionProperties* mp =
        static_cast<const JPH::SoftBodyMotionProperties*>(lock.GetBody().GetMotionProperties());
    if (!mp)
    {
        return;
    }

    const auto transform = lock.GetBody().GetCenterOfMassTransform();
    const auto& verts = mp->GetVertices();
    for (size_t i = 0; i < verts.size() && i < outPositions.size(); i++)
    {
        const auto pos = transform * verts[i].mPosition;
        outPositions[i] = {static_cast<float>(pos.GetX()), static_cast<float>(pos.GetY()),
                           static_cast<float>(pos.GetZ())};
    }
}

void SoftBody::PinVertex(uint32_t index)
{
    if (!m_physicsSystem || !m_physicsSystem->GetJoltSystem())
    {
        return;
    }

    auto* joltSystem = m_physicsSystem->GetJoltSystem();
    JPH::BodyID bodyID(m_joltBodyID);
    if (bodyID.IsInvalid())
    {
        return;
    }
    JPH::BodyLockWrite lock(joltSystem->GetBodyLockInterface(), bodyID);
    if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
    {
        SPARK_LOG_WARN(Spark::LogCategory::Physics, "SoftBody::PinVertex: TryGetBody failed for bodyID=%u",
                       m_joltBodyID);
        return;
    }

    JPH::SoftBodyMotionProperties* mp =
        static_cast<JPH::SoftBodyMotionProperties*>(lock.GetBody().GetMotionProperties());
    if (mp && index < mp->GetVertices().size())
    {
        auto& vertex = mp->GetVertex(index);
        if (vertex.mInvMass != 0.f)
        {
            vertex.mInvMass = 0.f;
            mp->CalculateMassAndInertia();
        }
        vertex.mVelocity = JPH::Vec3::sZero();
        SPARK_LOG_DEBUG(Spark::LogCategory::Physics, "SoftBody: pinned vertex %u", index);
    }
}

void SoftBody::UnpinVertex(uint32_t index)
{
    if (!m_physicsSystem || !m_physicsSystem->GetJoltSystem())
    {
        return;
    }

    auto* joltSystem = m_physicsSystem->GetJoltSystem();
    JPH::BodyID bodyID(m_joltBodyID);
    if (bodyID.IsInvalid())
    {
        return;
    }
    JPH::BodyLockWrite lock(joltSystem->GetBodyLockInterface(), bodyID);
    if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
    {
        SPARK_LOG_WARN(Spark::LogCategory::Physics, "SoftBody::UnpinVertex: TryGetBody failed for bodyID=%u",
                       m_joltBodyID);
        return;
    }

    JPH::SoftBodyMotionProperties* mp =
        static_cast<JPH::SoftBodyMotionProperties*>(lock.GetBody().GetMotionProperties());
    if (mp && index < mp->GetVertices().size() && index < m_desc.vertices.size())
    {
        auto& vertex = mp->GetVertex(index);
        if (vertex.mInvMass != m_desc.vertices[index].invMass)
        {
            vertex.mInvMass = m_desc.vertices[index].invMass;
            mp->CalculateMassAndInertia();
        }
        SPARK_LOG_DEBUG(Spark::LogCategory::Physics, "SoftBody: unpinned vertex %u", index);
    }
}

void SoftBody::SetPinnedVertexPosition(uint32_t index, const XMFLOAT3& position)
{
    if (!m_physicsSystem || !m_physicsSystem->GetJoltSystem() || !ValidSoftPosition(position))
    {
        return;
    }

    auto* joltSystem = m_physicsSystem->GetJoltSystem();
    JPH::BodyID bodyID(m_joltBodyID);
    if (bodyID.IsInvalid())
    {
        return;
    }
    JPH::BodyLockWrite lock(joltSystem->GetBodyLockInterface(), bodyID);
    if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
    {
        return;
    }

    JPH::SoftBodyMotionProperties* mp =
        static_cast<JPH::SoftBodyMotionProperties*>(lock.GetBody().GetMotionProperties());
    if (mp && index < mp->GetVertices().size() && mp->GetVertex(index).mInvMass == 0.f)
    {
        const auto world = JPH::RVec3(position.x, position.y, position.z);
        auto& vertex = mp->GetVertex(index);
        vertex.mPosition = JPH::Vec3(lock.GetBody().GetInverseCenterOfMassTransform() * world);
        vertex.mPreviousPosition = vertex.mPosition;
        vertex.mVelocity = JPH::Vec3::sZero();
    }
}

void SoftBody::UpdateSkeletonMatrices(const float* matrices, uint32_t count)
{
    if (!m_physicsSystem || !m_physicsSystem->GetJoltSystem() || !matrices || count == 0 ||
        count != m_desc.invBindMatrices.size())
    {
        return;
    }

    auto* joltSystem = m_physicsSystem->GetJoltSystem();
    JPH::BodyID bodyID(m_joltBodyID);
    if (bodyID.IsInvalid())
    {
        return;
    }
    JPH::BodyLockWrite lock(joltSystem->GetBodyLockInterface(), bodyID);
    if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
    {
        return;
    }

    JPH::SoftBodyMotionProperties* mp =
        static_cast<JPH::SoftBodyMotionProperties*>(lock.GetBody().GetMotionProperties());
    if (!mp)
    {
        return;
    }

    // Build array of Jolt RMat44 from flat float arrays (each 16 floats, column-major)
    JPH::Array<JPH::RMat44> joltMatrices;
    joltMatrices.reserve(count);
    for (uint32_t i = 0; i < count; i++)
    {
        const float* m = matrices + static_cast<size_t>(i) * 16;
        for (size_t component = 0; component < 16; ++component)
        {
            if (!std::isfinite(m[component]))
            {
                return;
            }
        }
        joltMatrices.push_back(JPH::RMat44(JPH::Vec4(m[0], m[1], m[2], m[3]), JPH::Vec4(m[4], m[5], m[6], m[7]),
                                           JPH::Vec4(m[8], m[9], m[10], m[11]), JPH::Vec3(m[12], m[13], m[14])));
    }

    JPH::RMat44 comTransform = lock.GetBody().GetCenterOfMassTransform();
    mp->SkinVertices(comTransform, joltMatrices.data(), static_cast<uint32_t>(joltMatrices.size()), true,
                     *m_physicsSystem->GetTempAllocator());
}

void SoftBody::ApplyWindForce(const XMFLOAT3& windDirection, float windStrength)
{
    if (!m_physicsSystem || !m_physicsSystem->GetJoltSystem())
    {
        return;
    }

    auto* joltSystem = m_physicsSystem->GetJoltSystem();
    JPH::BodyID bodyID(m_joltBodyID);
    if (bodyID.IsInvalid())
    {
        return;
    }
    JPH::BodyLockWrite lock(joltSystem->GetBodyLockInterface(), bodyID);
    if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
    {
        return;
    }

    JPH::SoftBodyMotionProperties* mp =
        static_cast<JPH::SoftBodyMotionProperties*>(lock.GetBody().GetMotionProperties());
    if (!mp)
    {
        return;
    }

    const double wx = static_cast<double>(windDirection.x) * windStrength;
    const double wy = static_cast<double>(windDirection.y) * windStrength;
    const double wz = static_cast<double>(windDirection.z) * windStrength;
    constexpr double limit = (std::numeric_limits<float>::max)();
    for (auto& vertex : mp->GetVertices())
    {
        if (vertex.mInvMass > 0.0f)
        {
            const double x = vertex.mVelocity.GetX() + wx * vertex.mInvMass;
            const double y = vertex.mVelocity.GetY() + wy * vertex.mInvMass;
            const double z = vertex.mVelocity.GetZ() + wz * vertex.mInvMass;
            if (std::abs(x) <= limit && std::abs(y) <= limit && std::abs(z) <= limit)
            {
                vertex.mVelocity = JPH::Vec3(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z));
            }
        }
    }
}
