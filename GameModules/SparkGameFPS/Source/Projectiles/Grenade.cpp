#include "Grenade.h"
#include "Core/FPSLog.h"
#include <Spark/NativeTypes.h>
#include <algorithm>
#include "Core/FPSAssert.h"
#include <Spark/NativePhysics.h>

using DirectX::XMFLOAT3;
using DirectX::XMMATRIX;


Grenade::Grenade() : m_fuseTime(3.0f), m_explosionRadius(8.0f), m_hasExploded(false)
{
    // Validate parameters
    FPS_REQUIRE_MSG(m_fuseTime > 0.0f, "Grenade fuse time must be positive");
    FPS_REQUIRE_MSG(m_explosionRadius > 0.0f, "Grenade explosion radius must be positive");

    m_damage = 100.0f;
    m_speed = 15.0f;
    m_maxLifeTime = 5.0f;

    // Enable gravity and realistic lob drag
    SetGravity(true, 1.15f);
    SetDragFactor(0.988f);

    // Scale grenade
    XMFLOAT3 scale{0.3f, 0.3f, 0.3f};
    FPS_REQUIRE_MSG(scale.x > 0.0f && scale.y > 0.0f && scale.z > 0.0f, "Grenade scale must be positive");
    SetScale(scale);
}

HRESULT Grenade::Initialize(ID3D11Device* device, ID3D11DeviceContext* context)
{
    FPS_REQUIRE_NOT_NULL(device);
    FPS_REQUIRE_NOT_NULL(context);

    HRESULT hr = Projectile::Initialize(device, context);
    FPS_REQUIRE_MSG(SUCCEEDED(hr), "Projectile::Initialize failed in Grenade");
    return hr;
}

void Grenade::Update(float deltaTime)
{
    FPS_REQUIRE_MSG(deltaTime >= 0.0f && std::isfinite(deltaTime), "Invalid deltaTime in Grenade::Update");

    if (!m_active)
        return;

    // Use base physics/lifetime/collision (this also increments m_lifeTime)
    Projectile::Update(deltaTime);

    // Check fuse after base update (m_lifeTime is already incremented by Projectile::Update)
    if (m_lifeTime >= m_fuseTime && !m_hasExploded)
    {
        Explode();
        return;
    }
}

void Grenade::Render(const XMMATRIX& view, const XMMATRIX& projection)
{
    if (!m_active)
        return;
    if (m_mesh == nullptr)
    {
        FPS_LOG_ERROR("{}: 'm_mesh' must not be null", __func__);
        return;
    }
    Projectile::Render(view, projection);
}

void Grenade::Fire(const XMFLOAT3& startPosition, const XMFLOAT3& direction, float speed)
{
    FPS_LOG_DEBUG("Grenade thrown: fuse={:.1f}s, radius={:.1f}", m_fuseTime, m_explosionRadius);
    m_hasExploded = false;
    m_bounceCount = 0;
    Projectile::Fire(startPosition, direction, speed);
}

void Grenade::OnHit(GameObject* target)
{
    FPS_REQUIRE_NOT_NULL(target);
    Explode();
}

void Grenade::OnHitWorld(const XMFLOAT3& hitPoint, const XMFLOAT3& normal)
{
    if (m_bounceCount < m_maxBounces && m_lifeTime < m_fuseTime)
    {
        ++m_bounceCount;
        // Reflect velocity across surface normal with restitution damping (Quake/Titanfall pipe bounce)
        const float nx = std::isfinite(normal.x) ? normal.x : 0.0f;
        const float ny = std::isfinite(normal.y) ? normal.y : 1.0f;
        const float nz = std::isfinite(normal.z) ? normal.z : 0.0f;
        const float vDotN = m_velocity.x * nx + m_velocity.y * ny + m_velocity.z * nz;
        if (vDotN < 0.0f)
        {
            constexpr float kRestitution = 0.48f;
            constexpr float kTangentialRetention = 0.72f;
            const float rx = m_velocity.x - 2.0f * vDotN * nx;
            const float ry = m_velocity.y - 2.0f * vDotN * ny;
            const float rz = m_velocity.z - 2.0f * vDotN * nz;
            m_velocity.x = rx * kTangentialRetention;
            m_velocity.y = ry * kRestitution;
            m_velocity.z = rz * kTangentialRetention;
        }
        XMFLOAT3 corrected = std::isfinite(hitPoint.y) ? hitPoint : GetPosition();
        corrected.y = std::max(0.05f, corrected.y);
        SetPosition(corrected);
        return;
    }
    Explode();
}

void Grenade::Explode()
{
    if (m_hasExploded)
        return;
    m_hasExploded = true;

    XMFLOAT3 position = GetPosition();
    FPS_LOG_INFO("Grenade detonated at ({:.1f}, {:.1f}, {:.1f})", position.x, position.y, position.z);
    RecordDetonation(position, m_explosionRadius, /*quadraticFalloff*/ true);

    // Apply area damage to all physics bodies within explosion radius
    if (m_physicsSystem)
    {
        std::vector<PhysicsBody*> hitBodies;
        if (Spark::NativePhysics(*m_physicsSystem).SphereOverlap(position, m_explosionRadius, hitBodies))
        {
            for (PhysicsBody* body : hitBodies)
            {
                if (!body)
                    continue;

                // Calculate distance-based damage falloff (grenades have larger radius, higher damage)
                XMFLOAT3 bodyPos = Spark::NativePhysics::GetPosition(*body);
                float dx = bodyPos.x - position.x;
                float dy = bodyPos.y - position.y;
                float dz = bodyPos.z - position.z;
                float distance = sqrtf(dx * dx + dy * dy + dz * dz);
                float falloff = 1.0f - std::clamp(distance / m_explosionRadius, 0.0f, 1.0f);

                // Grenade uses quadratic falloff for more concentrated center damage
                falloff = falloff * falloff;
                float appliedDamage = m_damage * falloff;

                // Apply explosive impulse pushing bodies away from center
                if (distance > 0.001f)
                {
                    float impulseStrength = appliedDamage * 3.0f * falloff;
                    XMFLOAT3 impulseDir = {(dx / distance) * impulseStrength,
                                           (dy / distance + 0.7f) * impulseStrength, // Higher upward bias than rocket
                                           (dz / distance) * impulseStrength};
                    Spark::NativePhysics::ApplyImpulse(*body, impulseDir);
                }
            }
        }
    }

    Deactivate();
}
