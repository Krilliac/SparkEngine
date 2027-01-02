#include "../Core/Platform.h"
/**
 * @file PhysicsShapeFactory.cpp
 * @brief Collision shape creation for Jolt Physics
 * @author Spark Engine Team
 * @date 2025
 *
 * Contains all shape creation helpers and the shape hash function used by the
 * shape cache. Shapes are created as Jolt ShapeRefC (ref-counted) and stored
 * as void* in the cache for type erasure at the PhysicsSystem level.
 */

#include "PhysicsSystem.h"
#include "../Utils/Hash.h"
#include "../Utils/Validate.h"

#include <unordered_set>

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/TaperedCapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/TaperedCylinderShape.h>
#include <Jolt/Physics/Collision/Shape/PlaneShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/EmptyShape.h>
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>

JPH_SUPPRESS_WARNINGS
#include "JoltWarningRestore.h"

using namespace DirectX;

namespace
{
    // Log shape fallbacks once per unique (requested, actual) pair to avoid log spam
    void LogShapeFallback(const char* requested, const char* actual, const char* reason)
    {
        static std::unordered_set<size_t> loggedFallbacks;
        size_t key = std::hash<std::string_view>()(requested) ^ (std::hash<std::string_view>()(actual) << 16);
        if (loggedFallbacks.insert(key).second)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Physics, "Shape fallback: requested [%s] -> created [%s] (reason: %s)",
                           requested, actual, reason);
        }
    }
} // namespace

// ============================================================================
// COLLISION SHAPE CREATION
// ============================================================================

void* PhysicsSystem::CreateCollisionShape(const CollisionShapeDesc& desc)
{
    size_t hash = HashShape(desc);
    auto it = m_shapeCache.find(hash);
    if (it != m_shapeCache.end())
    {
        return it->second;
    }

    void* shape = nullptr;

    switch (desc.type)
    {
    case CollisionShapeType::Box:
        shape = CreateBoxShape(desc.dimensions);
        break;
    case CollisionShapeType::Sphere:
        shape = CreateSphereShape(desc.radius);
        break;
    case CollisionShapeType::Capsule:
        shape = CreateCapsuleShape(desc.radius, desc.height);
        break;
    case CollisionShapeType::Cylinder:
        shape = CreateCylinderShape(desc.radius, desc.height);
        break;
    case CollisionShapeType::Cone:
        shape = CreateConeShape(desc.radius, desc.height);
        break;
    case CollisionShapeType::Mesh:
        shape = CreateMeshShape(desc.vertices, desc.indices);
        break;
    case CollisionShapeType::ConvexHull:
        shape = CreateConvexHullShape(desc.vertices);
        break;
    case CollisionShapeType::Heightfield:
    {
        const size_t samples = desc.heightfieldSamples;
        if (samples < 2 || samples > 16384 || desc.heightfieldData.size() < samples * samples)
        {
            LogShapeFallback("Heightfield", "Box", "empty heightfield data or zero samples");
            shape = CreateBoxShape(desc.dimensions);
        }
        else
        {
            const float sampleCount = static_cast<float>(samples);
            JPH::HeightFieldShapeSettings hfSettings(
                desc.heightfieldData.data(), JPH::Vec3::sZero(),
                JPH::Vec3(desc.dimensions.x / sampleCount, desc.heightfieldScale, desc.dimensions.z / sampleCount),
                desc.heightfieldSamples);
            auto result = hfSettings.Create();
            if (!result.HasError())
            {
                shape = new JPH::ShapeRefC(result.Get());
            }
            else
            {
                LogShapeFallback("Heightfield", "Box", "Jolt shape creation error");
                shape = CreateBoxShape(desc.dimensions);
            }
        }
        break;
    }
    case CollisionShapeType::TaperedCapsule:
    {
        JPH::TaperedCapsuleShapeSettings tcSettings(desc.height / 2.0f, desc.radius, desc.topRadius);
        auto result = tcSettings.Create();
        if (!result.HasError())
        {
            shape = new JPH::ShapeRefC(result.Get());
        }
        else
        {
            LogShapeFallback("TaperedCapsule", "Capsule", "tapered capsule creation failed");
            shape = CreateCapsuleShape(desc.radius, desc.height);
        }
        break;
    }
    case CollisionShapeType::TaperedCylinder:
    {
        JPH::TaperedCylinderShapeSettings tcSettings(desc.height / 2.0f, desc.radius, desc.topRadius);
        auto result = tcSettings.Create();
        if (!result.HasError())
        {
            shape = new JPH::ShapeRefC(result.Get());
        }
        else
        {
            LogShapeFallback("TaperedCylinder", "Cylinder", "tapered cylinder creation failed");
            shape = CreateCylinderShape(desc.radius, desc.height);
        }
        break;
    }
    case CollisionShapeType::Plane:
    {
        JPH::PlaneShapeSettings planeSettings(
            JPH::Plane(JPH::Vec3(desc.planeNormal.x, desc.planeNormal.y, desc.planeNormal.z), desc.planeDistance));
        auto result = planeSettings.Create();
        if (!result.HasError())
        {
            shape = new JPH::ShapeRefC(result.Get());
        }
        else
        {
            LogShapeFallback("Plane", "Box (100x0.1x100)", "plane shape creation failed");
            shape = CreateBoxShape({100.0f, 0.1f, 100.0f});
        }
        break;
    }
    case CollisionShapeType::Empty:
    {
        JPH::EmptyShapeSettings emptySettings;
        auto result = emptySettings.Create();
        if (!result.HasError())
            shape = new JPH::ShapeRefC(result.Get());
        break;
    }
    case CollisionShapeType::Scaled:
    {
        // Create inner shape from the same descriptor but as a Box (most common base)
        CollisionShapeDesc innerDesc = desc;
        innerDesc.type = CollisionShapeType::Box;
        void* innerShape = CreateCollisionShape(innerDesc);
        if (innerShape)
        {
            auto* innerRef = static_cast<JPH::ShapeRefC*>(innerShape);
            JPH::ScaledShapeSettings scaledSettings(innerRef->GetPtr(),
                                                    JPH::Vec3(desc.scale.x, desc.scale.y, desc.scale.z));
            auto result = scaledSettings.Create();
            if (!result.HasError())
                shape = new JPH::ShapeRefC(result.Get());
            else
                shape = new JPH::ShapeRefC(innerRef->GetPtr());
        }
        else
        {
            shape = CreateBoxShape(desc.dimensions);
        }
        break;
    }
    case CollisionShapeType::OffsetCenterOfMass:
    {
        // Create inner shape as a Box, then wrap with offset
        CollisionShapeDesc innerDesc = desc;
        innerDesc.type = CollisionShapeType::Box;
        void* innerShape = CreateCollisionShape(innerDesc);
        if (innerShape)
        {
            auto* innerRef = static_cast<JPH::ShapeRefC*>(innerShape);
            JPH::OffsetCenterOfMassShapeSettings offsetSettings(
                JPH::Vec3(desc.localOffset.x, desc.localOffset.y, desc.localOffset.z), innerRef->GetPtr());
            auto result = offsetSettings.Create();
            if (!result.HasError())
                shape = new JPH::ShapeRefC(result.Get());
            else
                shape = new JPH::ShapeRefC(innerRef->GetPtr());
        }
        else
        {
            shape = CreateBoxShape(desc.dimensions);
        }
        break;
    }
    case CollisionShapeType::MutableCompound:
    case CollisionShapeType::Compound:
    default:
        LogShapeFallback("Unknown/Compound", "Box", "unhandled shape type");
        shape = CreateBoxShape(desc.dimensions);
        break;
    }

    if (shape)
    {
        m_shapeCache[hash] = shape;
    }

    return shape;
}

void* PhysicsSystem::CreateBoxShape(const XMFLOAT3& dimensions)
{
    // Jolt BoxShape takes half-extents directly
    JPH::BoxShapeSettings settings(JPH::Vec3(dimensions.x / 2.0f, dimensions.y / 2.0f, dimensions.z / 2.0f));
    auto result = settings.Create();
    if (result.HasError())
        return nullptr;

    // Store a new ref-counted shape on the heap
    auto* shapeRef = new JPH::ShapeRefC(result.Get());
    return shapeRef;
}

void* PhysicsSystem::CreateSphereShape(float radius)
{
    JPH::SphereShapeSettings settings(radius);
    auto result = settings.Create();
    if (result.HasError())
        return nullptr;

    auto* shapeRef = new JPH::ShapeRefC(result.Get());
    return shapeRef;
}

void* PhysicsSystem::CreateCapsuleShape(float radius, float height)
{
    // Jolt CapsuleShape takes half-height of the cylindrical part
    JPH::CapsuleShapeSettings settings(height / 2.0f, radius);
    auto result = settings.Create();
    if (result.HasError())
        return nullptr;

    auto* shapeRef = new JPH::ShapeRefC(result.Get());
    return shapeRef;
}

void* PhysicsSystem::CreateCylinderShape(float radius, float height)
{
    JPH::CylinderShapeSettings settings(height / 2.0f, radius);
    auto result = settings.Create();
    if (result.HasError())
        return nullptr;

    auto* shapeRef = new JPH::ShapeRefC(result.Get());
    return shapeRef;
}

void* PhysicsSystem::CreateConeShape(float radius, float height)
{
    // Jolt doesn't have a native cone shape — approximate with a convex hull
    // Generate cone vertices: apex + base circle
    JPH::Array<JPH::Vec3> points;
    points.push_back(JPH::Vec3(0, height, 0)); // Apex

    constexpr int segments = 16;
    for (int i = 0; i < segments; ++i)
    {
        float angle = (2.0f * 3.14159265f * static_cast<float>(i)) / static_cast<float>(segments);
        points.push_back(JPH::Vec3(radius * std::cos(angle), 0, radius * std::sin(angle)));
    }

    JPH::ConvexHullShapeSettings settings(points);
    auto result = settings.Create();
    if (result.HasError())
        return CreateBoxShape({radius * 2, height, radius * 2}); // Fallback

    auto* shapeRef = new JPH::ShapeRefC(result.Get());
    return shapeRef;
}

void* PhysicsSystem::CreateMeshShape(const std::vector<XMFLOAT3>& vertices, const std::vector<uint32_t>& indices)
{
    if (vertices.empty() || indices.empty() || indices.size() % 3 != 0)
    {
        return CreateBoxShape({1.0f, 1.0f, 1.0f});
    }

    JPH::TriangleList triangles;
    const auto vertexCount = static_cast<uint32_t>(vertices.size());

    for (size_t i = 0; i + 2 < indices.size(); i += 3)
    {
        if (indices[i] >= vertexCount || indices[i + 1] >= vertexCount || indices[i + 2] >= vertexCount)
            continue;

        const XMFLOAT3& v0 = vertices[indices[i]];
        const XMFLOAT3& v1 = vertices[indices[i + 1]];
        const XMFLOAT3& v2 = vertices[indices[i + 2]];

        triangles.push_back(
            JPH::Triangle(JPH::Float3(v0.x, v0.y, v0.z), JPH::Float3(v1.x, v1.y, v1.z), JPH::Float3(v2.x, v2.y, v2.z)));
    }

    JPH::MeshShapeSettings settings(triangles);
    auto result = settings.Create();
    if (result.HasError())
        return CreateBoxShape({1.0f, 1.0f, 1.0f});

    auto* shapeRef = new JPH::ShapeRefC(result.Get());
    return shapeRef;
}

void* PhysicsSystem::CreateConvexHullShape(const std::vector<XMFLOAT3>& vertices)
{
    if (vertices.empty())
    {
        return CreateBoxShape({1.0f, 1.0f, 1.0f});
    }

    JPH::Array<JPH::Vec3> points;
    points.reserve(vertices.size());
    for (const auto& v : vertices)
    {
        points.push_back(JPH::Vec3(v.x, v.y, v.z));
    }

    JPH::ConvexHullShapeSettings settings(points);
    auto result = settings.Create();
    if (result.HasError())
        return CreateBoxShape({1.0f, 1.0f, 1.0f});

    auto* shapeRef = new JPH::ShapeRefC(result.Get());
    return shapeRef;
}

size_t PhysicsSystem::HashShape(const CollisionShapeDesc& desc) const
{
    // The cache returns the stored shape on a key match, so every field that changes the built geometry must feed
    // the key. Inline mesh, hull and heightfield data are hashed by content: two meshes with equal vertex/index
    // counts but different positions (e.g. two procedurally built road surfaces) must not share one shape.
    size_t hash = std::hash<int>()(static_cast<int>(desc.type));
    const auto combineFloat = [&hash](float value) { Spark::CombineHash(hash, std::hash<float>()(value)); };
    const auto combineFloat3 = [&combineFloat](const XMFLOAT3& value)
    {
        combineFloat(value.x);
        combineFloat(value.y);
        combineFloat(value.z);
    };

    combineFloat3(desc.dimensions);
    combineFloat(desc.radius);
    combineFloat(desc.height);
    combineFloat(desc.topRadius);
    combineFloat3(desc.localOffset);
    combineFloat3(desc.localRotation);
    combineFloat3(desc.scale);
    combineFloat3(desc.planeNormal);
    combineFloat(desc.planeDistance);
    combineFloat(desc.heightfieldScale);
    Spark::CombineHash(hash, std::hash<uint32_t>()(desc.heightfieldSamples));
    Spark::CombineHash(hash, std::hash<std::string>()(desc.meshPath));
    Spark::CombineHash(hash, std::hash<size_t>()(desc.vertices.size()));
    Spark::CombineHash(hash, std::hash<size_t>()(desc.indices.size()));
    Spark::CombineHash(hash, std::hash<size_t>()(desc.heightfieldData.size()));
    Spark::CombineHash(
        hash, static_cast<size_t>(Spark::FNV1a64(desc.vertices.data(), desc.vertices.size() * sizeof(XMFLOAT3))));
    Spark::CombineHash(
        hash, static_cast<size_t>(Spark::FNV1a64(desc.indices.data(), desc.indices.size() * sizeof(uint32_t))));
    Spark::CombineHash(hash, static_cast<size_t>(Spark::FNV1a64(desc.heightfieldData.data(),
                                                                desc.heightfieldData.size() * sizeof(float))));

    return hash;
}
