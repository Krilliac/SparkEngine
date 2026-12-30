/**
 * @file ClothSimulation.cpp
 * @brief Implementation of the position-based cloth and soft body simulation
 */

#include "ClothSimulation.h"
#include "../Utils/Validate.h"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <limits>

namespace Spark::Physics
{

    namespace
    {
        // Pure validation on caller-owned values, with no allocation or shared state.
        bool IsFiniteClothVector(const DirectX::XMFLOAT3& value) noexcept
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        bool FitsParticleVector(double x, double y, double z) noexcept
        {
            constexpr double limit = (std::numeric_limits<float>::max)();
            return std::abs(x) <= limit && std::abs(y) <= limit && std::abs(z) <= limit;
        }
    } // namespace

    const std::vector<ClothParticle> ClothSimulation::s_emptyParticles;

    ClothSimulation::ClothSimulation() = default;

    uint32_t ClothSimulation::CreateCloth(const ClothDescriptor& desc)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Physics);
        SPARK_WARN_IF(Spark::LogCategory::Physics, desc.width <= 0 || desc.height <= 0,
                      "ClothDescriptor has non-positive dimensions");
        SPARK_WARN_IF(Spark::LogCategory::Physics, desc.mass <= 0.0f, "ClothDescriptor has non-positive mass");
        if (desc.width <= 0 || desc.height <= 0 || desc.width > 2048 || desc.height > 2048)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Physics, "ClothDescriptor has zero-size dimensions (%d x %d)",
                            desc.width, desc.height);
            return 0;
        }
        if (!IsFiniteClothVector(desc.origin) || !std::isfinite(desc.spacing) || desc.spacing <= 0.0f ||
            !std::isfinite(desc.mass) || desc.mass <= 0.0f || !std::isfinite(desc.damping) ||
            desc.damping < 0.0f || desc.damping > 1.0f || !std::isfinite(desc.stiffness) ||
            desc.stiffness < 0.0f || desc.stiffness > 1.0f || !std::isfinite(desc.bendStiffness) ||
            desc.bendStiffness < 0.0f || desc.bendStiffness > 1.0f || desc.solverIterations < 0 ||
            desc.solverIterations > 128 || m_nextId == 0)
        {
            return 0;
        }
        const size_t particleCount = static_cast<size_t>(desc.width) * static_cast<size_t>(desc.height);
        const float particleMass = desc.mass / static_cast<float>(particleCount);
        const double endX = static_cast<double>(desc.origin.x) + static_cast<double>(desc.width - 1) * desc.spacing;
        const double endZ = static_cast<double>(desc.origin.z) + static_cast<double>(desc.height - 1) * desc.spacing;
        constexpr double maxFloat = (std::numeric_limits<float>::max)();
        const bool hasBends = desc.width > 2 || desc.height > 2;
        const bool hasShear = desc.width > 1 && desc.height > 1;
        if (particleMass <= 0.0f || 1.0 / particleMass > maxFloat || std::abs(endX) > maxFloat ||
            std::abs(endZ) > maxFloat || (hasBends && static_cast<double>(desc.spacing) * 2.0 > maxFloat) ||
            (hasShear && static_cast<double>(desc.spacing) * 1.414f > maxFloat))
        {
            return 0;
        }
        uint32_t id = m_nextId++;
        ClothInstance cloth;
        cloth.id = id;
        cloth.width = desc.width;
        cloth.height = desc.height;
        cloth.damping = desc.damping;
        cloth.solverIterations = desc.solverIterations;

        // Create particles in a grid
        cloth.particles.resize(particleCount);
        for (int y = 0; y < desc.height; ++y)
        {
            for (int x = 0; x < desc.width; ++x)
            {
                size_t idx = static_cast<size_t>(y * desc.width + x);
                auto& p = cloth.particles[idx];
                p.position.x = static_cast<float>(static_cast<double>(desc.origin.x) +
                                                  static_cast<double>(x) * desc.spacing);
                p.position.y = desc.origin.y;
                p.position.z = static_cast<float>(static_cast<double>(desc.origin.z) +
                                                  static_cast<double>(y) * desc.spacing);
                p.prevPosition = p.position;
                p.inverseMass = 1.0f / particleMass;
            }
        }

        // Create structural constraints (horizontal + vertical)
        for (int y = 0; y < desc.height; ++y)
        {
            for (int x = 0; x < desc.width; ++x)
            {
                uint32_t idx = static_cast<uint32_t>(y * desc.width + x);

                // Horizontal
                if (x < desc.width - 1)
                {
                    ClothConstraint c;
                    c.particleA = idx;
                    c.particleB = idx + 1;
                    c.restLength = desc.spacing;
                    c.stiffness = desc.stiffness;
                    cloth.constraints.push_back(c);
                }

                // Vertical
                if (y < desc.height - 1)
                {
                    ClothConstraint c;
                    c.particleA = idx;
                    c.particleB = idx + static_cast<uint32_t>(desc.width);
                    c.restLength = desc.spacing;
                    c.stiffness = desc.stiffness;
                    cloth.constraints.push_back(c);
                }

                // Shear diagonal
                if (x < desc.width - 1 && y < desc.height - 1)
                {
                    ClothConstraint c;
                    c.particleA = idx;
                    c.particleB = idx + static_cast<uint32_t>(desc.width) + 1;
                    c.restLength = desc.spacing * 1.414f;
                    c.stiffness = desc.stiffness * 0.8f;
                    cloth.constraints.push_back(c);
                }

                // Bending (skip one)
                if (x < desc.width - 2)
                {
                    ClothConstraint c;
                    c.particleA = idx;
                    c.particleB = idx + 2;
                    c.restLength = desc.spacing * 2.0f;
                    c.stiffness = desc.bendStiffness;
                    cloth.constraints.push_back(c);
                }
                if (y < desc.height - 2)
                {
                    ClothConstraint c;
                    c.particleA = idx;
                    c.particleB = idx + static_cast<uint32_t>(desc.width * 2);
                    c.restLength = desc.spacing * 2.0f;
                    c.stiffness = desc.bendStiffness;
                    cloth.constraints.push_back(c);
                }
            }
        }

        m_clothInstances[id] = std::move(cloth);
        return id;
    }

    void ClothSimulation::DestroyCloth(uint32_t clothId)
    {
        m_clothInstances.erase(clothId);
    }

    void ClothSimulation::PinParticle(uint32_t clothId, uint32_t particleIndex, const DirectX::XMFLOAT3& position)
    {
        auto it = m_clothInstances.find(clothId);
        if (!IsFiniteClothVector(position) || it == m_clothInstances.end() ||
            particleIndex >= it->second.particles.size())
        {
            return;
        }
        auto& p = it->second.particles[particleIndex];
        p.pinned = true;
        p.inverseMass = 0.0f;
        p.position = position;
        p.prevPosition = position;
    }

    void ClothSimulation::UnpinParticle(uint32_t clothId, uint32_t particleIndex)
    {
        auto it = m_clothInstances.find(clothId);
        if (it == m_clothInstances.end() || particleIndex >= it->second.particles.size())
        {
            return;
        }
        auto& p = it->second.particles[particleIndex];
        p.pinned = false;
        p.inverseMass = 1.0f;
    }

    void ClothSimulation::SetWind(uint32_t clothId, const DirectX::XMFLOAT3& wind)
    {
        auto it = m_clothInstances.find(clothId);
        if (it != m_clothInstances.end() && IsFiniteClothVector(wind))
        {
            it->second.wind = wind;
        }
    }

    void ClothSimulation::AddCollider(uint32_t clothId, const ClothCollider& collider)
    {
        auto it = m_clothInstances.find(clothId);
        if (it == m_clothInstances.end() || !IsFiniteClothVector(collider.position) ||
            !IsFiniteClothVector(collider.normal) || !std::isfinite(collider.radius) || collider.radius < 0.0f ||
            !std::isfinite(collider.height) || collider.height < 0.0f)
        {
            return;
        }
        ClothCollider validated = collider;
        if (collider.type == ClothCollider::Type::Plane || collider.type == ClothCollider::Type::Capsule)
        {
            const double length = std::hypot(static_cast<double>(collider.normal.x),
                                             static_cast<double>(collider.normal.y),
                                             static_cast<double>(collider.normal.z));
            if (length <= 1.0e-6)
            {
                return;
            }
            validated.normal = {static_cast<float>(collider.normal.x / length),
                                static_cast<float>(collider.normal.y / length),
                                static_cast<float>(collider.normal.z / length)};
        }
        it->second.colliders.push_back(validated);
    }

    void ClothSimulation::Update(float deltaTime)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Physics);
        SPARK_WARN_IF(Spark::LogCategory::Physics, deltaTime < 0.0f,
                      "ClothSimulation::Update called with negative deltaTime");
        if (!std::isfinite(deltaTime) || deltaTime <= 1.0e-8f)
        {
            return;
        }
        // Bound catch-up during frame stalls before squaring the timestep.
        deltaTime = std::min(deltaTime, 0.1f);
        for (auto& [id, cloth] : m_clothInstances)
        {
            if (cloth.enabled)
            {
                SimulateCloth(cloth, deltaTime);
            }
        }
    }

    const std::vector<ClothParticle>& ClothSimulation::GetParticles(uint32_t clothId) const
    {
        auto it = m_clothInstances.find(clothId);
        if (it != m_clothInstances.end())
        {
            return it->second.particles;
        }
        return s_emptyParticles;
    }

    std::pair<int, int> ClothSimulation::GetClothDimensions(uint32_t clothId) const
    {
        auto it = m_clothInstances.find(clothId);
        if (it != m_clothInstances.end())
        {
            return {it->second.width, it->second.height};
        }
        return {0, 0};
    }

    void ClothSimulation::SimulateCloth(ClothInstance& cloth, float deltaTime)
    {
        SPARK_WARN_IF(Spark::LogCategory::Physics, deltaTime <= 0.0f,
                      "ClothSimulation::SimulateCloth called with non-positive deltaTime");
        IntegratePositions(cloth, deltaTime);

        for (int i = 0; i < cloth.solverIterations; ++i)
        {
            SolveConstraints(cloth);
        }

        HandleCollisions(cloth);
    }

    void ClothSimulation::IntegratePositions(ClothInstance& cloth, float deltaTime)
    {
        const float dt2 = deltaTime * deltaTime;
        const float dampFactor = 1.0f - cloth.damping;
        const DirectX::XMFLOAT3 acceleration{cloth.gravity.x + cloth.wind.x, cloth.gravity.y + cloth.wind.y,
                                             cloth.gravity.z + cloth.wind.z};

        for (auto& p : cloth.particles)
        {
            if (p.pinned)
            {
                continue;
            }

            // Verlet integration derives velocity from displacement. Applying a
            // separate velocity increment first can overflow before it is overwritten.
            p.acceleration = acceleration;
            const double x = static_cast<double>(p.position.x) +
                             (static_cast<double>(p.position.x) - p.prevPosition.x) * dampFactor +
                             p.acceleration.x * static_cast<double>(dt2);
            const double y = static_cast<double>(p.position.y) +
                             (static_cast<double>(p.position.y) - p.prevPosition.y) * dampFactor +
                             p.acceleration.y * static_cast<double>(dt2);
            const double z = static_cast<double>(p.position.z) +
                             (static_cast<double>(p.position.z) - p.prevPosition.z) * dampFactor +
                             p.acceleration.z * static_cast<double>(dt2);
            const double vx = (x - p.position.x) / deltaTime;
            const double vy = (y - p.position.y) / deltaTime;
            const double vz = (z - p.position.z) / deltaTime;
            if (!FitsParticleVector(x, y, z) || !FitsParticleVector(vx, vy, vz))
            {
                p.prevPosition = p.position;
                p.velocity = {0, 0, 0};
                continue;
            }
            p.prevPosition = p.position;
            p.position = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
            p.velocity = {static_cast<float>(vx), static_cast<float>(vy), static_cast<float>(vz)};
        }
    }

    void ClothSimulation::SolveConstraints(ClothInstance& cloth)
    {
        for (const auto& c : cloth.constraints)
        {
            auto& pA = cloth.particles[c.particleA];
            auto& pB = cloth.particles[c.particleB];

            const double dx = static_cast<double>(pB.position.x) - pA.position.x;
            const double dy = static_cast<double>(pB.position.y) - pA.position.y;
            const double dz = static_cast<double>(pB.position.z) - pA.position.z;
            const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            const double totalInvMass = static_cast<double>(pA.inverseMass) + pB.inverseMass;
            if (dist < 1e-6 || totalInvMass < 1e-6)
            {
                continue;
            }

            // A nearly collapsed span can need a correction larger than float
            // even though both final positions fit. Apply a constraint as a pair.
            const double correction = (dist - c.restLength) / dist * c.stiffness;
            const double scaleA = correction * (pA.inverseMass / totalInvMass);
            const double scaleB = correction * (pB.inverseMass / totalInvMass);
            const double ax = pA.position.x + dx * scaleA;
            const double ay = pA.position.y + dy * scaleA;
            const double az = pA.position.z + dz * scaleA;
            const double bx = pB.position.x - dx * scaleB;
            const double by = pB.position.y - dy * scaleB;
            const double bz = pB.position.z - dz * scaleB;
            if (FitsParticleVector(ax, ay, az) && FitsParticleVector(bx, by, bz))
            {
                pA.position = {static_cast<float>(ax), static_cast<float>(ay), static_cast<float>(az)};
                pB.position = {static_cast<float>(bx), static_cast<float>(by), static_cast<float>(bz)};
            }
        }
    }

    void ClothSimulation::HandleCollisions(ClothInstance& cloth)
    {
        for (const auto& collider : cloth.colliders)
        {
            for (auto& p : cloth.particles)
            {
                if (p.pinned)
                {
                    continue;
                }

                if (collider.type == ClothCollider::Type::Sphere)
                {
                    const double dx = static_cast<double>(p.position.x) - collider.position.x;
                    const double dy = static_cast<double>(p.position.y) - collider.position.y;
                    const double dz = static_cast<double>(p.position.z) - collider.position.z;
                    const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                    if (dist < collider.radius && dist > 1e-6)
                    {
                        const double scale = collider.radius / dist;
                        const double x = collider.position.x + dx * scale;
                        const double y = collider.position.y + dy * scale;
                        const double z = collider.position.z + dz * scale;
                        if (FitsParticleVector(x, y, z))
                        {
                            p.position = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
                        }
                    }
                }
                else if (collider.type == ClothCollider::Type::Plane)
                {
                    const double dot = (static_cast<double>(p.position.x) - collider.position.x) * collider.normal.x +
                                       (static_cast<double>(p.position.y) - collider.position.y) * collider.normal.y +
                                       (static_cast<double>(p.position.z) - collider.position.z) * collider.normal.z;
                    if (dot < 0.0)
                    {
                        const double x = p.position.x - collider.normal.x * dot;
                        const double y = p.position.y - collider.normal.y * dot;
                        const double z = p.position.z - collider.normal.z * dot;
                        if (FitsParticleVector(x, y, z))
                        {
                            p.position = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
                        }
                    }
                }
            }
        }
    }

    std::string ClothSimulation::Console_GetStatus() const
    {
        std::ostringstream oss;
        oss << "=== Cloth Simulation ===\n";
        oss << "Instances: " << m_clothInstances.size() << "\n";
        for (const auto& [id, cloth] : m_clothInstances)
        {
            oss << "  Cloth " << id << ": " << cloth.particles.size() << " particles, " << cloth.constraints.size()
                << " constraints, " << cloth.colliders.size() << " colliders" << (cloth.enabled ? "" : " [DISABLED]")
                << "\n";
        }
        return oss.str();
    }

} // namespace Spark::Physics
