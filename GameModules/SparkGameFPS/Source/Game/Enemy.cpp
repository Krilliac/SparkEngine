/**
 * @file Enemy.cpp
 * @brief AI-driven enemy implementation using the public behavior tree framework
 */

#include <Spark/NativeTypes.h>
#include "Core/FPSLog.h"

#include "Enemy.h"
#include "Player.h"

#include <cmath>
#include <algorithm>

using namespace DirectX;

// Helper: squared distance between two XMFLOAT3 points
static float DistanceSquared(const XMFLOAT3& a, const XMFLOAT3& b)
{
    float dx = a.x - b.x;
    float dy = a.y - b.y;
    float dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz;
}

static float Distance(const XMFLOAT3& a, const XMFLOAT3& b)
{
    return std::sqrt(DistanceSquared(a, b));
}

// =============================================================================
// Lifecycle
// =============================================================================

Enemy::Enemy() = default;

Enemy::~Enemy() = default;

HRESULT Enemy::Initialize(ID3D11Device* device, ID3D11DeviceContext* context, EnemyType type, Player* player)
{
    // A device-less host (NullRHI / headless smoke) still needs live enemies for
    // the AI and combat loop; only the GPU mesh is skipped.
    if (device != nullptr && context != nullptr)
    {
        const HRESULT hr = GameObject::Initialize(device, context);
        if (FAILED(hr))
        {
            return hr;
        }
    }

    m_type = type;
    m_player = player;

    // Configure stats based on archetype
    switch (type)
    {
    case EnemyType::Grunt:
        m_health = m_maxHealth = 100.0f;
        m_damage = 10.0f;
        m_moveSpeed = 5.0f;
        m_attackCooldown = 1.0f;
        m_aiConfig.detectionRange = 25.0f;
        m_aiConfig.attackRange = 12.0f;
        m_aiConfig.moveSpeed = 5.0f;
        m_aiConfig.accuracy = 0.6f;
        m_aiConfig.reactionTime = 0.4f;
        break;

    case EnemyType::Guard:
        m_health = m_maxHealth = 150.0f;
        m_damage = 12.0f;
        m_moveSpeed = 3.0f;
        m_attackCooldown = 1.2f;
        m_aiConfig.detectionRange = 35.0f;
        m_aiConfig.attackRange = 18.0f;
        m_aiConfig.moveSpeed = 3.0f;
        m_aiConfig.accuracy = 0.75f;
        m_aiConfig.reactionTime = 0.3f;
        break;

    case EnemyType::Scout:
        m_health = m_maxHealth = 60.0f;
        m_damage = 8.0f;
        m_moveSpeed = 8.0f;
        m_attackCooldown = 0.6f;
        m_aiConfig.detectionRange = 30.0f;
        m_aiConfig.attackRange = 10.0f;
        m_aiConfig.moveSpeed = 8.0f;
        m_aiConfig.accuracy = 0.5f;
        m_aiConfig.reactionTime = 0.2f;
        m_aiConfig.canStrafe = true;
        break;

    case EnemyType::Heavy:
        m_health = m_maxHealth = 300.0f;
        m_damage = 20.0f;
        m_moveSpeed = 2.5f;
        m_attackCooldown = 2.0f;
        m_aiConfig.detectionRange = 20.0f;
        m_aiConfig.attackRange = 8.0f;
        m_aiConfig.moveSpeed = 2.5f;
        m_aiConfig.accuracy = 0.8f;
        m_aiConfig.reactionTime = 0.5f;
        m_aiConfig.canSprint = false;
        break;

    case EnemyType::Sniper:
        m_health = m_maxHealth = 70.0f;
        m_damage = 30.0f;
        m_moveSpeed = 3.5f;
        m_attackCooldown = 2.5f;
        m_aiConfig.detectionRange = 50.0f;
        m_aiConfig.attackRange = 40.0f;
        m_aiConfig.moveSpeed = 3.5f;
        m_aiConfig.accuracy = 0.9f;
        m_aiConfig.reactionTime = 0.6f;
        m_aiConfig.canStrafe = true;
        break;

    case EnemyType::Medic:
        m_health = m_maxHealth = 120.0f;
        m_damage = 8.0f;
        m_moveSpeed = 5.5f;
        m_attackCooldown = 1.5f;
        m_aiConfig.detectionRange = 30.0f;
        m_aiConfig.attackRange = 14.0f;
        m_aiConfig.moveSpeed = 5.5f;
        m_aiConfig.accuracy = 0.55f;
        m_aiConfig.reactionTime = 0.3f;
        m_healRange = 15.0f;
        m_healAmount = 5.0f;
        m_healCooldown = 2.0f;
        break;
    }

    m_turnSpeed = m_aiConfig.turnSpeed;
    m_moveSpeed = m_aiConfig.moveSpeed;
    m_flankSign = (GetID() % 2u == 0u) ? 1.0f : -1.0f;
    m_strafePhase = static_cast<float>(GetID() % 7u) * 0.85f;
    m_reactionRemaining = 0.0f;
    m_hadTargetLastTick = false;

    FPS_LOG_INFO("Enemy spawned: type={}, HP={:.0f}, speed={:.1f}", static_cast<int>(type), m_health, m_moveSpeed);

    BuildBehaviorTree();

    SetScale({1.0f, 2.0f, 1.0f}); // Tall capsule-like shape

    return S_OK;
}

// =============================================================================
// Behavior Tree Construction
// =============================================================================

void Enemy::BuildBehaviorTree()
{
    using namespace Spark::AI;

    // Root selector: combat if enemy visible, else patrol/idle
    auto root = std::make_unique<SelectorNode>("Root");

    // Branch 1: Combat — if enemy is visible and in range, attack
    auto combatSeq = std::make_unique<SequenceNode>("CombatSequence");

    combatSeq->AddChild(std::make_unique<ConditionNode>("EnemyVisible", [](const Blackboard& bb)
                                                        { return bb.Get<bool>("enemyVisible", false); }));

    combatSeq->AddChild(std::make_unique<ActionNode>(
        "Engage",
        [this](float dt, Blackboard& bb) -> NodeStatus
        {
            float dist = bb.Get<float>("distToTarget", 999.0f);
            XMFLOAT3 targetPos = bb.Get<XMFLOAT3>("targetPos");

            FaceTarget(targetPos, dt);

            // Medic: prioritize healing injured allies and moving toward them
            if (m_type == EnemyType::Medic)
            {
                HealNearby(dt);
                if (const Enemy* injured = FindMostInjuredAlly())
                {
                    const float allyDist = Distance(GetPosition(), injured->GetPosition());
                    if (allyDist > m_healRange * 0.75f)
                    {
                        MoveToward(injured->GetPosition(), dt);
                        return NodeStatus::Running;
                    }
                }
            }

            // Sniper: retreat if player closes inside 40% of optimal range
            if (m_type == EnemyType::Sniper && dist < m_aiConfig.attackRange * 0.4f)
            {
                MoveAwayFrom(targetPos, dt);
                return NodeStatus::Running;
            }

            if (dist > m_aiConfig.attackRange)
            {
                // Scouts flank at an oblique angle instead of conga-lining
                const float flankAngle = (m_type == EnemyType::Scout && dist > 6.0f) ? (0.55f * m_flankSign) : 0.0f;
                MoveToward(targetPos, dt, flankAngle);
                return NodeStatus::Running;
            }

            // Strafe-capable archetypes weave laterally while engaging
            if (m_aiConfig.canStrafe)
            {
                const float idealRange = m_aiConfig.attackRange * 0.75f;
                const float radialBias = std::clamp((dist - idealRange) * 0.25f, -0.35f, 0.35f);
                StrafeAround(targetPos, dt, radialBias);
            }

            Attack(dt);
            return NodeStatus::Running;
        }));

    root->AddChild(std::move(combatSeq));

    // Branch 2: Patrol waypoints (if any)
    if (!m_patrolPoints.empty())
    {
        root->AddChild(std::make_unique<ActionNode>("Patrol",
                                                    [this](float dt, Blackboard&) -> NodeStatus
                                                    {
                                                        if (!FPS::PatrolTarget(m_patrolPoints, m_currentPatrolIndex))
                                                        {
                                                            return NodeStatus::Failure;
                                                        }
                                                        m_currentPatrolIndex %= m_patrolPoints.size();
                                                        const XMFLOAT3& target = m_patrolPoints[m_currentPatrolIndex];
                                                        float dist = Distance(GetPosition(), target);

                                                        if (dist < 1.5f)
                                                        {
                                                            m_currentPatrolIndex =
                                                                (m_currentPatrolIndex + 1) % m_patrolPoints.size();
                                                            return NodeStatus::Success;
                                                        }

                                                        FaceTarget(target, dt);
                                                        MoveToward(target, dt);
                                                        return NodeStatus::Running;
                                                    }));
    }
    else
    {
        // Idle — do nothing
        root->AddChild(
            std::make_unique<ActionNode>("Idle", [](float, Blackboard&) -> NodeStatus { return NodeStatus::Running; }));
    }

    m_behaviorTree = std::make_unique<BehaviorTree>("Enemy_" + std::to_string(GetID()));
    m_behaviorTree->SetRoot(std::move(root));
}

// =============================================================================
// Per-Frame Update
// =============================================================================

void Enemy::Update(float dt)
{
    if (!IsActive() || !IsAlive())
    {
        return;
    }

    UpdatePerception(dt);

    if (m_behaviorTree)
    {
        m_behaviorTree->Tick(dt);
    }

    ApplyAllySeparation(dt);

    // Decrement timers
    m_strafePhase += dt * 2.4f;
    if (m_strafePhase > XM_2PI)
    {
        m_strafePhase -= XM_2PI;
    }
    if (m_reactionRemaining > 0.0f)
    {
        m_reactionRemaining = std::max(0.0f, m_reactionRemaining - dt);
    }
    if (m_attackTimer > 0.0f)
    {
        m_attackTimer -= dt;
    }
    if (m_healTimer > 0.0f)
    {
        m_healTimer -= dt;
    }

    // Apply velocity
    XMFLOAT3 pos = GetPosition();
    pos.x += m_velocity.x * dt;
    pos.y += m_velocity.y * dt;
    pos.z += m_velocity.z * dt;
    SetPosition(pos);

    // Frame-rate-independent velocity damping (normalized to 60 Hz)
    const float damping = (dt > 0.0f) ? std::pow(0.9f, dt * 60.0f) : 1.0f;
    m_velocity.x *= damping;
    m_velocity.z *= damping;
}

void Enemy::Render(const XMMATRIX& view, const XMMATRIX& proj)
{
    if (!IsVisible() || !IsAlive())
    {
        return;
    }

    GameObject::Render(view, proj);
}

// =============================================================================
// Perception — writes into the Blackboard each frame
// =============================================================================

void Enemy::UpdatePerception(float dt)
{
    (void)dt;
    if (!m_behaviorTree || !m_player || !m_player->IsAlive())
    {
        if (m_behaviorTree)
        {
            auto& bb = m_behaviorTree->GetBlackboard();
            bb.Set("enemyVisible", false);
        }
        return;
    }

    auto& bb = m_behaviorTree->GetBlackboard();
    XMFLOAT3 playerPos = m_player->GetPosition();
    float dist = Distance(GetPosition(), playerPos);

    float effectiveDetection = m_aiConfig.detectionRange;
    if (m_player->IsCloaked() || m_player->HasInvisibilityBuff())
    {
        effectiveDetection = std::max(6.0f, effectiveDetection * 0.45f);
    }

    bool visible = dist <= effectiveDetection;
    if (visible && !m_hadTargetLastTick)
    {
        m_reactionRemaining = std::max(0.0f, m_aiConfig.reactionTime);
    }
    m_hadTargetLastTick = visible;

    bb.Set("enemyVisible", visible);
    bb.Set("targetPos", playerPos);
    bb.Set("distToTarget", dist);
}

// =============================================================================
// Movement Helpers
// =============================================================================

void Enemy::MoveToward(const XMFLOAT3& target, float dt, float flankAngleRadians)
{
    XMFLOAT3 pos = GetPosition();
    float dx = target.x - pos.x;
    float dz = target.z - pos.z;
    float len = std::sqrt(dx * dx + dz * dz);

    if (len > 0.01f)
    {
        float dirX = dx / len;
        float dirZ = dz / len;
        if (std::abs(flankAngleRadians) > 1.0e-4f)
        {
            const float c = std::cos(flankAngleRadians);
            const float s = std::sin(flankAngleRadians);
            const float rx = dirX * c - dirZ * s;
            const float rz = dirX * s + dirZ * c;
            dirX = rx;
            dirZ = rz;
        }
        m_velocity.x = dirX * m_moveSpeed;
        m_velocity.z = dirZ * m_moveSpeed;
    }

    (void)dt;
}

void Enemy::StrafeAround(const XMFLOAT3& target, float dt, float radialBias)
{
    (void)dt;
    const XMFLOAT3 pos = GetPosition();
    const float dx = target.x - pos.x;
    const float dz = target.z - pos.z;
    const float len = std::sqrt(dx * dx + dz * dz);
    if (len <= 0.01f)
    {
        return;
    }

    const float radialX = dx / len;
    const float radialZ = dz / len;
    const float perpX = -radialZ;
    const float perpZ = radialX;
    const float lateral = std::sin(m_strafePhase) * m_flankSign * 0.72f;
    float moveX = perpX * lateral + radialX * radialBias;
    float moveZ = perpZ * lateral + radialZ * radialBias;
    const float moveLen = std::sqrt(moveX * moveX + moveZ * moveZ);
    if (moveLen > 1.0f)
    {
        moveX /= moveLen;
        moveZ /= moveLen;
    }
    m_velocity.x = moveX * m_moveSpeed;
    m_velocity.z = moveZ * m_moveSpeed;
}

void Enemy::ApplyAllySeparation(float dt)
{
    if (!m_allies || dt <= 0.0f)
    {
        return;
    }

    constexpr float kSeparationRadius = 2.2f;
    constexpr float kSeparationRadiusSq = kSeparationRadius * kSeparationRadius;
    constexpr float kSeparationForce = 4.5f;

    const XMFLOAT3 selfPos = GetPosition();
    float pushX = 0.0f;
    float pushZ = 0.0f;
    for (const Enemy* ally : *m_allies)
    {
        if (!ally || ally == this || !ally->IsAlive() || !ally->IsActive())
        {
            continue;
        }
        const XMFLOAT3 allyPos = ally->GetPosition();
        const float dx = selfPos.x - allyPos.x;
        const float dz = selfPos.z - allyPos.z;
        const float distSq = dx * dx + dz * dz;
        if (distSq >= kSeparationRadiusSq)
        {
            continue;
        }
        if (distSq < 1.0e-4f)
        {
            pushX += m_flankSign * 0.5f;
            continue;
        }
        const float dist = std::sqrt(distSq);
        const float weight = (kSeparationRadius - dist) / kSeparationRadius;
        pushX += (dx / dist) * weight;
        pushZ += (dz / dist) * weight;
    }

    m_velocity.x += pushX * kSeparationForce;
    m_velocity.z += pushZ * kSeparationForce;
}

Enemy* Enemy::FindMostInjuredAlly() const
{
    if (!m_allies)
    {
        return nullptr;
    }

    Enemy* best = nullptr;
    float lowestRatio = 0.75f; // Only divert toward allies below 75% HP
    const float searchRangeSq = (m_healRange * 1.6f) * (m_healRange * 1.6f);
    const XMFLOAT3 selfPos = GetPosition();
    for (Enemy* ally : *m_allies)
    {
        if (!ally || ally == this || !ally->IsAlive() || ally->m_maxHealth <= 0.0f)
        {
            continue;
        }
        if (DistanceSquared(selfPos, ally->GetPosition()) > searchRangeSq)
        {
            continue;
        }
        const float ratio = ally->m_health / ally->m_maxHealth;
        if (ratio < lowestRatio)
        {
            lowestRatio = ratio;
            best = ally;
        }
    }
    return best;
}

void Enemy::MoveAwayFrom(const XMFLOAT3& target, float dt)
{
    XMFLOAT3 pos = GetPosition();
    float dx = pos.x - target.x;
    float dz = pos.z - target.z;
    float len = std::sqrt(dx * dx + dz * dz);

    if (len > 0.01f)
    {
        float invLen = 1.0f / len;
        m_velocity.x = dx * invLen * m_moveSpeed;
        m_velocity.z = dz * invLen * m_moveSpeed;
    }
    (void)dt;
}

void Enemy::HealNearby(float dt)
{
    (void)dt;
    if (m_healTimer > 0.0f)
    {
        return;
    }

    if (m_allies)
    {
        const float healRangeSquared = m_healRange * m_healRange;
        for (Enemy* ally : *m_allies)
        {
            if (!ally || ally == this || !ally->IsAlive() || ally->m_health >= ally->m_maxHealth)
            {
                continue;
            }
            if (DistanceSquared(GetPosition(), ally->GetPosition()) > healRangeSquared)
            {
                continue;
            }

            ally->m_health = (std::min)(ally->m_maxHealth, ally->m_health + m_healAmount);
        }
    }

    m_healTimer = m_healCooldown;
}

void Enemy::FaceTarget(const XMFLOAT3& target, float dt)
{
    XMFLOAT3 pos = GetPosition();
    float dx = target.x - pos.x;
    float dz = target.z - pos.z;
    float targetYaw = std::atan2(dx, dz);

    XMFLOAT3 rot = GetRotation();
    float diff = targetYaw - rot.y;

    // Normalize to [-PI, PI]
    while (diff > XM_PI)
    {
        diff -= XM_2PI;
    }
    while (diff < -XM_PI)
    {
        diff += XM_2PI;
    }

    float maxTurn = XMConvertToRadians(m_turnSpeed) * dt;
    if (std::abs(diff) > maxTurn)
    {
        diff = (diff > 0.0f) ? maxTurn : -maxTurn;
    }

    rot.y += diff;
    SetRotation(rot);
}

// =============================================================================
// Combat
// =============================================================================

void Enemy::Attack(float dt)
{
    (void)dt;
    if (m_reactionRemaining > 0.0f || m_attackTimer > 0.0f || !m_player || !m_player->IsAlive())
    {
        return;
    }

    FPS_LOG_DEBUG("Enemy attacking player for {:.0f} damage", m_damage);
    m_player->TakeDamageFrom(m_damage, GetPosition());
    m_attackTimer = m_attackCooldown;
}

const char* Enemy::GetArchetypeName(EnemyType type)
{
    switch (type)
    {
    case EnemyType::Grunt:
        return "Grunt";
    case EnemyType::Guard:
        return "Guard";
    case EnemyType::Scout:
        return "Scout";
    case EnemyType::Heavy:
        return "Heavy";
    case EnemyType::Sniper:
        return "Sniper";
    case EnemyType::Medic:
        return "Medic";
    default:
        return "Enemy";
    }
}

void Enemy::ApplyWaveScaling(float healthMultiplier, float damageMultiplier, float speedMultiplier)
{
    const auto sanitize = [](float m, float maxCap)
    {
        if (!std::isfinite(m) || m <= 0.0f)
        {
            return 1.0f;
        }
        return std::clamp(m, 0.25f, maxCap);
    };
    const float hMult = sanitize(healthMultiplier, 25.0f);
    const float dMult = sanitize(damageMultiplier, 15.0f);
    const float sMult = sanitize(speedMultiplier, 3.0f);

    m_maxHealth *= hMult;
    m_health = m_maxHealth;
    m_damage *= dMult;
    m_moveSpeed *= sMult;
    m_aiConfig.moveSpeed = m_moveSpeed;
}

void Enemy::TakeDamage(float dmg)
{
    if (!IsAlive())
    {
        return;
    }

    m_health = std::max(0.0f, m_health - dmg);

    if (m_health <= 0.0f)
    {
        FPS_LOG_INFO("Enemy killed: type={}, ID={}", static_cast<int>(m_type), GetID());
        SetActive(false);
        SetVisible(false);
    }
}

void Enemy::OnHit(GameObject* target)
{
    (void)target;
}

void Enemy::OnHitWorld(const XMFLOAT3& hitPoint, const XMFLOAT3& normal)
{
    (void)hitPoint;
    (void)normal;
}

// =============================================================================
// Configuration
// =============================================================================

void Enemy::SetPatrolPoints(const std::vector<XMFLOAT3>& points)
{
    FPS_LOG_DEBUG("Enemy patrol route set: {} waypoints", points.size());
    m_patrolPoints = points;
    m_currentPatrolIndex = 0;
    BuildBehaviorTree(); // Rebuild to include patrol branch
}
