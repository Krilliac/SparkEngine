#include "Player.h"
#include "Core/FPSAssert.h"
#include "Core/FPSLog.h"
#include <Spark/NativeTypes.h>
#include <Spark/NativeDiagnostics.h>
#include "LootSystem.h"
#include "VehicleSystem.h"
#include "InteractiveObject.h"
#include <Spark/SparkEngineCamera.h>
#include "Projectiles/WeaponStats.h"
#include "Projectiles/ProjectilePool.h"
#include <Spark/Model.h>
#include "FPSAssetPaths.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <random>

using namespace DirectX;

// Destructor - defined here (not = default in header) so that the compiler
// can see the full definition of Model when instantiating unique_ptr<Model>'s
// destructor.  This is required because Player is exported with SPARK_GAME_API.
Player::~Player() = default;

// Constructor
Player::Player() : m_currentWeapon(GetWeaponStats(WeaponType::PISTOL)), m_collisionSphere(GetPosition(), 0.5f)
{
    FPS_LOG_INFO("Player constructed");
    FPS_CONSOLE("Player constructed.", "INFO");
    SetName("Player");
    m_currentAmmo = m_currentWeapon.MagazineSize;
    FPS_ASSERT_MSG(m_currentAmmo > 0, "Initial ammo must be positive");
}

// Initialization
HRESULT Player::Initialize(ID3D11Device* device, ID3D11DeviceContext* context, SparkEngineCamera* camera,
                           InputManager* input)
{
    FPS_CONSOLE("Player::Initialize called.", "OPERATION");
    FPS_ASSERT_MSG(camera != nullptr, "Pointer camera must not be null");
    FPS_ASSERT_MSG(input != nullptr, "Pointer input must not be null");

    m_camera = camera;
    m_input = input;
    SetVisible(false);

    // A device-less host (NullRHI / headless smoke) still needs a live player for
    // the gameplay loop; only GPU resource creation is skipped.
    if (device == nullptr || context == nullptr)
    {
        FPS_CONSOLE("Player initialized without a D3D11 device - weapon models and mesh skipped", "WARNING");
        return S_OK;
    }

    // Initialize weapon models
    m_pistolModel = std::make_unique<Model>();
    m_rifleModel = std::make_unique<Model>();
    m_shotgunModel = std::make_unique<Model>();
    m_rocketModel = std::make_unique<Model>();
    m_grenadeModel = std::make_unique<Model>();

    // Load weapon models from assets
    HRESULT hr = S_OK;
    hr = m_pistolModel->LoadObj(Spark::FPSAssets::Resolve(L"Models/pistol.obj"), device);
    if (FAILED(hr))
    {
        FPS_CONSOLE("Warning: Failed to load pistol model", "WARNING");
    }

    hr = m_rifleModel->LoadObj(Spark::FPSAssets::Resolve(L"Models/rifle.obj"), device);
    if (FAILED(hr))
    {
        FPS_CONSOLE("Warning: Failed to load rifle model", "WARNING");
    }

    const auto shotgunPath = Spark::FPSAssets::Resolve(L"Models/shotgun.obj");
    std::error_code shotgunEc;
    HRESULT shotgunHr = E_FAIL;
    // CrateProject may omit this optional mesh. Query once and reject directories as well.
    const auto shotgunStatus = std::filesystem::status(shotgunPath, shotgunEc);
    if (!shotgunEc && std::filesystem::exists(shotgunStatus) && std::filesystem::is_regular_file(shotgunStatus))
    {
        shotgunHr = m_shotgunModel->LoadObj(shotgunPath, device);
    }
    if (FAILED(shotgunHr))
    {
        hr = m_shotgunModel->LoadObj(Spark::FPSAssets::Resolve(L"Models/rifle.obj"), device);
        if (FAILED(hr))
        {
            FPS_CONSOLE("Warning: Failed to load shotgun model (using rifle fallback)", "WARNING");
        }
    }

    hr = m_rocketModel->LoadObj(Spark::FPSAssets::Resolve(L"Models/rifle.obj"), device);
    if (FAILED(hr))
    {
        FPS_CONSOLE("Warning: Failed to load rocket launcher model (using rifle fallback)", "WARNING");
    }

    hr = m_grenadeModel->LoadObj(Spark::FPSAssets::Resolve(L"Models/rifle.obj"), device);
    if (FAILED(hr))
    {
        FPS_CONSOLE("Warning: Failed to load grenade launcher model (using rifle fallback)", "WARNING");
    }

    if (!m_projectilePool)
    {
        m_ownedProjectilePool = std::make_unique<ProjectilePool>(50);
        m_projectilePool = m_ownedProjectilePool.get();
        FPS_ASSERT_MSG(m_projectilePool != nullptr, "Pointer m_projectilePool must not be null");
        hr = m_projectilePool->Initialize(device, context);
        FPS_CONSOLE("Player projectile pool initialized. HR=0x" + std::to_string(hr), "INFO");
        FPS_ASSERT_MSG(SUCCEEDED(hr), "ProjectilePool::Initialize failed");
        if (FAILED(hr))
        {
            return hr;
        }
    }
    FPS_CONSOLE("Player initialization complete with weapon models.", "INFO");
    return GameObject::Initialize(device, context);
}

// Per-frame update - **REMOVED PER-FRAME LOGGING**
void Player::Update(float dt)
{
    // **FIXED: No per-frame logging to prevent console spam**
    FPS_ASSERT_MSG(dt >= 0.0f && std::isfinite(dt), "Delta time must be non-negative and finite");
    if (!IsAlive())
    {
        return;
    }

    m_spawnProtectionTimer = std::max(0.0f, m_spawnProtectionTimer - dt);

    HandleInput(dt);
    UpdateMovement(dt);
    UpdateCombat(dt);
    UpdatePhysics(dt);
    UpdateClassMechanics(dt);
    UpdateAnimation(dt);
    UpdateCollision();
    GameObject::Update(dt);
}

// No mesh rendering for first-person
void Player::Render(const XMMATRIX& view, const XMMATRIX& proj)
{
    // **ENHANCED: Now render weapon models in first-person view**
    RenderWeapon(view, proj);
}

// Render weapon model in first-person view
void Player::RenderWeapon(const XMMATRIX& view, const XMMATRIX& proj)
{
    if (!m_camera)
    {
        return;
    }

    // Get the appropriate weapon model based on current weapon
    Model* currentWeaponModel = nullptr;
    switch (m_currentWeapon.Type)
    {
    case WeaponType::PISTOL:
        currentWeaponModel = m_pistolModel.get();
        break;
    case WeaponType::RIFLE:
        currentWeaponModel = m_rifleModel.get();
        break;
    case WeaponType::SHOTGUN:
        currentWeaponModel = m_shotgunModel.get();
        break;
    case WeaponType::ROCKET_LAUNCHER:
        currentWeaponModel = m_rocketModel.get();
        break;
    case WeaponType::GRENADE_LAUNCHER:
        currentWeaponModel = m_grenadeModel.get();
        break;
    default:
        currentWeaponModel = m_pistolModel.get(); // Fallback
        break;
    }

    if (currentWeaponModel && m_context)
    {
        // Position weapon relative to camera for first-person view
        XMFLOAT3 cameraPos = m_camera->GetPosition();
        XMFLOAT3 cameraForward = m_camera->GetForward();

        // Calculate right vector from forward vector (cross product with world up)
        XMVECTOR forwardVec = XMLoadFloat3(&cameraForward);
        XMVECTOR worldUp = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
        XMVECTOR rightVec = XMVector3Normalize(XMVector3Cross(worldUp, forwardVec));
        XMFLOAT3 cameraRight;
        XMStoreFloat3(&cameraRight, rightVec);

        // Calculate weapon position (down and to the right from camera, with recoil kick, reload dip, and walk bob)
        const float bobSwayX = std::sin(m_bobTimer) * 0.008f;
        const float bobSwayY = std::abs(std::cos(m_bobTimer)) * -0.010f;
        const float reloadDip = m_isReloading ? -0.09f * std::sin(GetReloadProgress() * 3.14159265f) : 0.0f;
        const float adsSide = m_isAds ? 0.14f : 0.30f;
        const float adsDown = m_isAds ? -0.15f : -0.20f;
        const float kickBack = 0.10f + m_viewmodelKick * 0.075f;
        XMFLOAT3 weaponOffset = {cameraRight.x * (adsSide + bobSwayX) - cameraForward.x * kickBack,
                                 adsDown + bobSwayY + reloadDip + m_viewmodelKick * 0.02f,
                                 cameraRight.z * (adsSide + bobSwayX) - cameraForward.z * kickBack};

        XMFLOAT3 weaponPos = {cameraPos.x + weaponOffset.x, cameraPos.y + weaponOffset.y, cameraPos.z + weaponOffset.z};

        // Create weapon transformation matrix
        XMMATRIX weaponWorld = XMMatrixTranslation(weaponPos.x, weaponPos.y, weaponPos.z);

        // Apply weapon rotation to match camera orientation
        XMMATRIX cameraRotation = XMMatrixInverse(nullptr, view);
        weaponWorld = weaponWorld * cameraRotation;

        // Set up shaders and constant buffers, then render the weapon model
        try
        {
            currentWeaponModel->Render(m_context, m_graphics, &weaponWorld, &view, &proj);
        }
        catch (...)
        {
            // Handle any rendering errors gracefully
            static int errorCount = 0;
            if (++errorCount <= 3)
            { // Only log first few errors
                FPS_CONSOLE("Warning: Weapon model rendering error", "WARNING");
            }
        }
    }
}

// Damage & healing - enhanced with class system (shield, resistance, energy shield) and directional feedback
void Player::TakeDamage(float dmg)
{
    TakeDamageInternal(dmg, XMFLOAT3{0.0f, 0.0f, 0.0f}, false);
}

void Player::TakeDamageFrom(float dmg, const XMFLOAT3& sourcePos)
{
    TakeDamageInternal(dmg, sourcePos, true);
}

void Player::TakeDamageInternal(float dmg, const XMFLOAT3& sourcePos, bool hasSource)
{
    FPS_CONSOLE_RATE_LIMITED(2, 5, "Player::TakeDamage called. dmg=" + std::to_string(dmg), "OPERATION");
    FPS_ASSERT_MSG(dmg >= 0.0f, "Damage must be non-negative");
    if (!std::isfinite(dmg) || dmg <= 0.0f)
    {
        return;
    }

    // Check god mode from console integration
    if (m_godModeEnabled)
    {
        FPS_CONSOLE_RATE_LIMITED(2, 5, "Damage blocked by god mode", "INFO");
        return;
    }

    // Respawn grace window: ignore silently so it neither logs nor flashes as a hit
    if (m_spawnProtectionTimer > 0.0f)
    {
        return;
    }

    if (!IsAlive())
    {
        return;
    }

    // Apply class damage resistance
    float effectiveDmg = dmg * (1.0f - m_damageResistance);

    // Cloaked recon takes bonus damage (de-cloaks on hit)
    if (m_cloakActive)
    {
        m_cloakActive = false;
        m_primaryAbility.Deactivate();
        effectiveDmg *= 1.5f; // 50% bonus damage while cloaked
    }

    const float initialAttempted = effectiveDmg;

    // Energy shield absorbs damage first (Vanguard)
    if (m_energyShieldHP > 0.0f)
    {
        float shieldAbsorbed = std::min(effectiveDmg, m_energyShieldHP);
        m_energyShieldHP -= shieldAbsorbed;
        effectiveDmg -= shieldAbsorbed;
    }

    // Rechargeable shield absorbs next
    if (m_shield > 0.0f && effectiveDmg > 0.0f)
    {
        float shieldAbsorbed = std::min(effectiveDmg, m_shield);
        m_shield -= shieldAbsorbed;
        effectiveDmg -= shieldAbsorbed;
        m_shieldRechargeTimer = 0.0f; // Reset recharge delay
    }

    // Armor absorbs 50% of remaining damage
    if (effectiveDmg > 0.0f)
    {
        float armorAbsorbed = std::min(effectiveDmg * 0.5f, m_armor);
        m_armor -= armorAbsorbed;
        effectiveDmg -= armorAbsorbed;
    }

    // Remaining damage hits health
    m_health = std::max(0.0f, m_health - effectiveDmg);

    if (m_damageCallback && initialAttempted > 0.0f)
    {
        m_damageCallback(initialAttempted, sourcePos, hasSource);
    }

    // Death check — bypassing prevents player death (god mode exploit)
    static const Spark::NativeBranchGuard guard("fps_player_death_check");
    guard.Run(
        [&]
        {
            if (m_health <= 0.0f)
            {
                m_velocity = {0.0f, 0.0f, 0.0f};
                m_planarMoveVelocity = {0.0f, 0.0f, 0.0f};
                m_jumpBufferTimer = 0.0f;
                m_coyoteTimer = 0.0f;
                SetActive(false);
                if (m_deathCallback)
                {
                    m_deathCallback();
                }
            }
        });

    // Reset shield recharge timer on any damage
    m_shieldRechargeTimer = 0.0f;

    // Notify console of state change
    NotifyStateChange();

    FPS_CONSOLE_RATE_LIMITED(2, 5,
                             "Player took damage. Health=" + std::to_string(m_health) +
                                 " Shield=" + std::to_string(m_shield) + " Armor=" + std::to_string(m_armor),
                             "INFO");
}

void Player::Heal(float amt)
{
    FPS_CONSOLE_RATE_LIMITED(2, 5, "Player::Heal called. amt=" + std::to_string(amt), "OPERATION");
    FPS_ASSERT_MSG(amt >= 0.0f, "Heal amount must be non-negative");
    m_health = std::min(m_maxHealth, m_health + amt);
    FPS_CONSOLE_RATE_LIMITED(2, 5, "Player healed. Health=" + std::to_string(m_health), "INFO");
}

void Player::AddArmor(float amt)
{
    FPS_CONSOLE_RATE_LIMITED(2, 5, "Player::AddArmor called. amt=" + std::to_string(amt), "OPERATION");
    FPS_ASSERT_MSG(amt >= 0.0f, "Armor amount must be non-negative");
    m_armor = std::min(m_maxArmor, m_armor + amt);
    FPS_CONSOLE_RATE_LIMITED(2, 5, "Player armor added. Armor=" + std::to_string(m_armor), "INFO");
}

bool Player::ExecuteJumpNow()
{
    if (m_isJumping || m_stamina <= 20.0f)
    {
        return false;
    }
    m_velocity.y = m_jumpHeight;
    m_isJumping = true;
    m_isGrounded = false;
    m_coyoteTimer = 0.0f;
    m_jumpBufferTimer = 0.0f;
    m_stamina -= 20.0f;
    FPS_CONSOLE_RATE_LIMITED(2, 5, "Player jumped.", "INFO");
    return true;
}

// Actions
void Player::Jump()
{
    FPS_CONSOLE_RATE_LIMITED(2, 5, "Player::Jump called.", "OPERATION");
    if (m_isGrounded || m_coyoteTimer > 0.0f)
    {
        ExecuteJumpNow();
    }
    else
    {
        // Buffer early airborne jump press so landing triggers an immediate hop
        m_jumpBufferTimer = kJumpBufferSeconds;
    }
}

void Player::StartReload()
{
    FPS_CONSOLE_RATE_LIMITED(2, 5, "Player::StartReload called.", "OPERATION");
    if (!m_isReloading && m_currentAmmo < m_currentWeapon.MagazineSize)
    {
        m_isReloading = true;
        m_reloadTimer = m_currentWeapon.ReloadTime;
        FPS_CONSOLE_RATE_LIMITED(2, 5, "Player started reloading.", "INFO");
    }
}

void Player::Fire()
{
    // **FIXED: Rate-limited firing logs to prevent spam when holding mouse button**
    static auto lastFireLog = std::chrono::steady_clock::now();
    auto now = std::chrono::steady_clock::now();
    auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - lastFireLog).count();

    if (m_isReloading || m_fireTimer > 0.0f)
    {
        return;
    }

    const bool infiniteAmmoBuff =
        m_infiniteAmmoEnabled || (m_lootSystem && m_lootSystem->HasBuff(Spark::PowerUpType::InfiniteAmmo));

    // **ENHANCED: Check infinite ammo from console integration or active power-up**
    if (!infiniteAmmoBuff && m_currentAmmo <= 0)
    {
        StartReload();
        return;
    }

    FPS_ASSERT_MSG(m_projectilePool != nullptr, "Pointer m_projectilePool must not be null");
    if (!m_camera)
    {
        return;
    }

    XMFLOAT3 pos = m_camera->GetPosition();
    ProjectileType type = ProjectileType::BULLET;
    switch (m_currentWeapon.Type)
    {
    case WeaponType::ROCKET_LAUNCHER:
        type = ProjectileType::ROCKET;
        break;
    case WeaponType::GRENADE_LAUNCHER:
        type = ProjectileType::GRENADE;
        break;
    default:
        type = ProjectileType::BULLET;
        break;
    }

    float effectiveDamage = m_currentWeapon.Damage;
    if (m_lootSystem && m_lootSystem->HasBuff(Spark::PowerUpType::DamageBoost))
    {
        effectiveDamage *= m_lootSystem->GetBuffMagnitude(Spark::PowerUpType::DamageBoost);
    }

    if (m_currentWeapon.Type == WeaponType::SHOTGUN)
    {
        constexpr int kShotgunPellets = 6;
        const float pelletDamage = effectiveDamage * 0.28f;
        for (int pellet = 0; pellet < kShotgunPellets; ++pellet)
        {
            XMFLOAT3 dir = CalculateFireDirection();
            m_projectilePool->FireProjectile(ProjectileType::BULLET, pos, dir, m_currentWeapon.MuzzleVelocity,
                                             pelletDamage);
        }
    }
    else
    {
        XMFLOAT3 dir = CalculateFireDirection();
        m_projectilePool->FireProjectile(type, pos, dir, m_currentWeapon.MuzzleVelocity, effectiveDamage);
    }

    // Only consume ammo if infinite ammo is disabled
    if (!infiniteAmmoBuff)
    {
        --m_currentAmmo;
    }

    m_fireTimer = m_currentWeapon.GetShotInterval();
    m_isFiring = true;
    const float bloomIncrement = 0.14f + (1.0f - m_currentWeapon.Accuracy) * 0.18f;
    m_spreadBloom = std::min(1.0f, m_spreadBloom + bloomIncrement);
    m_viewmodelKick = std::min(1.0f, m_viewmodelKick + 0.65f);

    // Notify console of state change
    NotifyStateChange();

    // Only log weapon firing every 2 seconds
    if (elapsed >= 2)
    {
        FPS_CONSOLE_RATE_LIMITED(2, 5, "Player fired weapon. Ammo=" + std::to_string(m_currentAmmo), "INFO");
        lastFireLog = now;
    }
}

void Player::ChangeWeapon(WeaponType t)
{
    FPS_CONSOLE_RATE_LIMITED(2, 5, "Player::ChangeWeapon called. type=" + std::to_string(static_cast<int>(t)),
                             "OPERATION");
    if (m_isReloading)
    {
        return;
    }
    m_currentWeapon = GetWeaponStats(t);
    m_currentAmmo = m_currentWeapon.MagazineSize;
    m_fireTimer = 0.0f;
    FPS_CONSOLE_RATE_LIMITED(2, 5, "Player weapon changed. Ammo=" + std::to_string(m_currentAmmo), "INFO");
}

// Hit callbacks
void Player::OnHit(GameObject* target)
{
    FPS_CONSOLE_RATE_LIMITED(2, 5, "Player::OnHit called.", "OPERATION");
    FPS_ASSERT_MSG(target != nullptr, "Pointer target must not be null");
    // Player was hit by target - take a default collision damage, not own weapon damage
    TakeDamage(10.0f);
    FPS_CONSOLE_RATE_LIMITED(2, 5, "Player hit by target.", "INFO");
}

void Player::OnHitWorld(const XMFLOAT3& hitPoint, const XMFLOAT3& normal)
{
    FPS_CONSOLE_RATE_LIMITED(2, 5, "Player::OnHitWorld called.", "OPERATION");
    FPS_ASSERT_MSG(std::isfinite(hitPoint.x) && std::isfinite(hitPoint.y) && std::isfinite(hitPoint.z),
                   "Invalid hitPoint");
    // World collision - no damage from hitting world geometry
    FPS_CONSOLE_RATE_LIMITED(2, 5, "Player hit world.", "INFO");
}

// Input handling - enhanced with class abilities, loadout slots, vehicles, and interactions
void Player::HandleInput(float)
{
    if (!m_input)
    {
        return;
    }

    // === VEHICLE CONTROLS ===
    if (m_currentVehicle)
    {
        // E to exit vehicle
        if (NativeControls().WasKeyPressed('E'))
        {
            ExitVehicle();
            return;
        }

        // Driver/pilot controls
        int seatIdx = m_vehicleSeatIndex;
        auto& seats = m_currentVehicle->GetDefinition().seats;
        if (seatIdx >= 0 && seatIdx < (int)seats.size())
        {
            auto role = seats[seatIdx].role;
            if (role == VehicleSeatRole::DRIVER || role == VehicleSeatRole::PILOT)
            {
                float throttle = 0.0f;
                float steering = 0.0f;
                if (NativeControls().IsKeyDown('W'))
                {
                    throttle += 1.0f;
                }
                if (NativeControls().IsKeyDown('S'))
                {
                    throttle -= 1.0f;
                }
                if (NativeControls().IsKeyDown('A'))
                {
                    steering -= 1.0f;
                }
                if (NativeControls().IsKeyDown('D'))
                {
                    steering += 1.0f;
                }
                m_currentVehicle->SetThrottle(throttle);
                m_currentVehicle->SetSteering(steering);
                m_currentVehicle->SetBrake(NativeControls().IsKeyDown(VK_SPACE));

                // Aerial vertical thrust
                if (m_currentVehicle->IsAerial())
                {
                    float vThrust = 0.0f;
                    if (NativeControls().IsKeyDown(VK_SPACE))
                    {
                        vThrust += 1.0f;
                    }
                    if (NativeControls().IsKeyDown(VK_LCONTROL))
                    {
                        vThrust -= 1.0f;
                    }
                    m_currentVehicle->SetVerticalThrust(vThrust);
                }
            }
            if (role == VehicleSeatRole::GUNNER || role == VehicleSeatRole::DRIVER)
            {
                if (NativeControls().IsMouseButtonDown(0))
                {
                    m_currentVehicle->FireWeapon(seatIdx);
                }
            }
        }
        return; // Don't process normal inputs while in vehicle
    }

    // === INTERACTION (E key) ===
    if (NativeControls().WasKeyPressed('E'))
    {
        if (m_interactionSystem)
        {
            m_interactionSystem->TryInteract(this);
        }
    }

    // === NORMAL PLAYER CONTROLS ===
    if (NativeControls().WasKeyPressed('R'))
    {
        StartReload();
    }
    if (NativeControls().IsMouseButtonDown(0))
    {
        Fire();
    }
    if (NativeControls().WasKeyPressed(VK_SPACE))
    {
        Jump();
    }

    m_isRunning = NativeControls().IsKeyDown(VK_LSHIFT);
    m_isCrouching = NativeControls().IsKeyDown(VK_LCONTROL);
    m_isAds = NativeControls().IsMouseButtonDown(1);

    // Class loadout weapon slots (1-4)
    if (NativeControls().WasKeyPressed('1'))
    {
        EquipPrimary();
    }
    if (NativeControls().WasKeyPressed('2'))
    {
        EquipSecondary();
    }
    if (NativeControls().WasKeyPressed('3'))
    {
        EquipSidearm();
    }
    if (NativeControls().WasKeyPressed('4'))
    {
        EquipTool();
    }

    // Class abilities
    if (NativeControls().WasKeyPressed('F'))
    {
        if (m_playerClass == PlayerClass::RECON && m_cloakActive)
        {
            m_cloakActive = false;
            m_primaryAbility.Deactivate();
        }
        else
        {
            ActivatePrimaryAbility();
        }
    }
    if (NativeControls().WasKeyPressed('G'))
    {
        ActivateSecondaryAbility();
    }

    // Jetpack hold (Scout) - hold Space while in air
    if (m_playerClass == PlayerClass::SCOUT && m_primaryAbility.isActive)
    {
        m_jetpackActive = NativeControls().IsKeyDown(VK_SPACE) && m_jetpackFuel > 0.0f;
    }
}

// Movement logic - enhanced with class-specific speed and ability modifiers
void Player::UpdateMovement(float dt)
{
    if (!m_camera || !m_input)
    {
        return;
    }

    // Skip player movement when in vehicle (vehicle handles position)
    if (m_currentVehicle)
    {
        m_planarMoveVelocity = {0.0f, 0.0f, 0.0f};
        return;
    }

    // Titan lockdown prevents all movement
    if (m_lockedDown)
    {
        m_planarMoveVelocity = {0.0f, 0.0f, 0.0f};
        return;
    }

    float wishForward = 0.0f;
    float wishRight = 0.0f;
    if (NativeControls().IsKeyDown('W'))
    {
        wishForward += 1.0f;
    }
    if (NativeControls().IsKeyDown('S'))
    {
        wishForward -= 1.0f;
    }
    if (NativeControls().IsKeyDown('D'))
    {
        wishRight += 1.0f;
    }
    if (NativeControls().IsKeyDown('A'))
    {
        wishRight -= 1.0f;
    }

    // Normalize diagonal wish vector so strafe+forward never moves 1.414x faster
    const float wishLength = std::sqrt(wishForward * wishForward + wishRight * wishRight);
    if (wishLength > 1.0f)
    {
        wishForward /= wishLength;
        wishRight /= wishLength;
    }

    float speed = m_speed;
    if (m_lootSystem && m_lootSystem->HasBuff(Spark::PowerUpType::SpeedBoost))
    {
        speed *= m_lootSystem->GetBuffMagnitude(Spark::PowerUpType::SpeedBoost);
    }

    if (m_isRunning && m_stamina > 0.0f && wishLength > 0.0f)
    {
        speed *= m_sprintMultiplier;
        m_stamina = std::max(0.0f, m_stamina - 30.0f * dt);
    }
    else if (m_isCrouching)
    {
        speed *= m_crouchMultiplier;
    }
    else if (m_isAds)
    {
        speed *= std::max(0.4f, m_adsSpeedMultiplier);
    }

    // Cloaked recon moves slightly slower
    if (m_cloakActive)
    {
        speed *= 0.75f;
    }

    // Vanguard energy shield active = slower
    if (m_energyShieldHP > 0.0f && m_primaryAbility.isActive && m_playerClass == PlayerClass::VANGUARD)
    {
        speed *= 0.8f;
    }

    if (!m_isRunning || wishLength <= 0.0f)
    {
        m_stamina = std::min(m_maxStamina, m_stamina + 50.0f * dt);
    }

    // Noclip keeps full 3D camera flight
    if (m_noclipEnabled)
    {
        m_planarMoveVelocity = {0.0f, 0.0f, 0.0f};
        if (wishForward != 0.0f)
        {
            m_camera->MoveForward(wishForward * speed * dt);
        }
        if (wishRight != 0.0f)
        {
            m_camera->MoveRight(wishRight * speed * dt);
        }
        SetPosition(m_camera->GetPosition());
        return;
    }

    // Quake PM_Accelerate + frame-rate-independent ground friction on horizontal XZ plane
    const auto camState = m_camera->Console_GetState();
    const float camSpeedFactor = std::max(0.25f, camState.moveSpeed * 0.25f);
    const float wishSpeed = speed * camSpeedFactor * std::min(1.0f, wishLength);

    float fwdX = camState.forward.x;
    float fwdZ = camState.forward.z;
    const float fwdHoriz = std::sqrt(fwdX * fwdX + fwdZ * fwdZ);
    if (fwdHoriz > 1.0e-4f)
    {
        fwdX /= fwdHoriz;
        fwdZ /= fwdHoriz;
    }
    else
    {
        fwdX = 0.0f;
        fwdZ = 1.0f;
    }
    // Left-handed Y-up right basis perpendicular to horizontal forward
    const float rightX = fwdZ;
    const float rightZ = -fwdX;

    // Ground friction before acceleration
    const float curPlanarSpeed =
        std::sqrt(m_planarMoveVelocity.x * m_planarMoveVelocity.x + m_planarMoveVelocity.z * m_planarMoveVelocity.z);
    if (m_isGrounded && curPlanarSpeed > 1.0e-4f)
    {
        const float control = std::max(curPlanarSpeed, 2.0f);
        const float drop = control * kGroundFriction * dt;
        const float nextSpeed = std::max(0.0f, curPlanarSpeed - drop);
        const float ratio = nextSpeed / curPlanarSpeed;
        m_planarMoveVelocity.x *= ratio;
        m_planarMoveVelocity.z *= ratio;
    }

    if (wishLength > 1.0e-4f && wishSpeed > 0.0f)
    {
        float wishDirX = fwdX * wishForward + rightX * wishRight;
        float wishDirZ = fwdZ * wishForward + rightZ * wishRight;
        const float wishDirLen = std::sqrt(wishDirX * wishDirX + wishDirZ * wishDirZ);
        if (wishDirLen > 1.0e-4f)
        {
            wishDirX /= wishDirLen;
            wishDirZ /= wishDirLen;
        }
        const float currentProj = m_planarMoveVelocity.x * wishDirX + m_planarMoveVelocity.z * wishDirZ;
        const float addSpeed = wishSpeed - currentProj;
        if (addSpeed > 0.0f)
        {
            const float accelRate = m_isGrounded ? kGroundAcceleration : kAirAcceleration;
            const float accelSpeed = std::min(addSpeed, accelRate * wishSpeed * dt);
            m_planarMoveVelocity.x += accelSpeed * wishDirX;
            m_planarMoveVelocity.z += accelSpeed * wishDirZ;
        }
    }

    XMFLOAT3 camPos = m_camera->GetPosition();
    camPos.x += m_planarMoveVelocity.x * dt;
    camPos.z += m_planarMoveVelocity.z * dt;
    m_camera->SetPosition(camPos);
    SetPosition(camPos);
}

// Combat timers - **REMOVED PER-FRAME LOGGING**
void Player::UpdateCombat(float dt)
{
    // **FIXED: No per-frame logging**
    if (m_fireTimer > 0.0f)
    {
        m_fireTimer = std::max(0.0f, m_fireTimer - dt);
    }
    else
    {
        m_isFiring = false;
    }

    // Smooth spread bloom & viewmodel recoil recovery
    const float spreadRecoveryRate = m_isAds ? 4.4f : 3.2f;
    m_spreadBloom = std::max(0.0f, m_spreadBloom - spreadRecoveryRate * dt);
    m_viewmodelKick = std::max(0.0f, m_viewmodelKick - 7.5f * dt);

    if (m_isReloading)
    {
        m_reloadTimer -= dt;
        if (m_reloadTimer <= 0.0f)
        {
            m_reloadTimer = 0.0f;
            m_currentAmmo = m_currentWeapon.MagazineSize;
            m_isReloading = false;
        }
    }
}

// Physics & gravity - Enhanced with coyote time, jump buffer, and frame-rate-independent friction
void Player::UpdatePhysics(float dt)
{
    if (m_isGrounded)
    {
        m_coyoteTimer = kCoyoteTimeSeconds;
    }
    else
    {
        m_coyoteTimer = std::max(0.0f, m_coyoteTimer - dt);
    }

    if (m_jumpBufferTimer > 0.0f)
    {
        m_jumpBufferTimer = std::max(0.0f, m_jumpBufferTimer - dt);
    }

    // **ENHANCED: Apply console-controlled physics settings**
    if (!m_isGrounded && !m_noclipEnabled)
    {
        ApplyGravity(dt);
    }

    XMFLOAT3 pos = GetPosition();
    pos.x += m_velocity.x * dt;
    pos.y += m_velocity.y * dt;
    pos.z += m_velocity.z * dt;
    SetPosition(pos);
    if (m_camera)
    {
        m_camera->SetPosition(pos);
    }

    // Skip collision in noclip mode
    if (!m_noclipEnabled)
    {
        CheckGroundCollision();
    }

    // Frame-rate-independent impulse damping (normalized to 60 Hz reference step)
    const float clampedFriction = std::clamp(m_frictionCoeff, 0.0f, 1.0f);
    const float impulseDamping = (dt > 0.0f) ? std::pow(clampedFriction, dt * 60.0f) : 1.0f;
    m_velocity.x *= impulseDamping;
    m_velocity.z *= impulseDamping;
}

// Animation (head bob & footsteps) - **REMOVED PER-FRAME LOGGING**
void Player::UpdateAnimation(float dt)
{
    // **FIXED: No per-frame logging**
    if (m_input && (NativeControls().IsKeyDown('W') || NativeControls().IsKeyDown('A') ||
                    NativeControls().IsKeyDown('S') || NativeControls().IsKeyDown('D')))
    {
        m_bobTimer += dt * 8.0f;
        HandleFootsteps(dt);
    }
}

// Collision sphere update - **REMOVED PER-FRAME LOGGING**
void Player::UpdateCollision()
{
    // **FIXED: No per-frame logging**
    m_collisionSphere.Center = GetPosition();
}

// Apply gravity - enhanced with gravity zone support
void Player::ApplyGravity(float dt)
{
    // Use gravity zone system if available
    if (m_gravitySystem)
    {
        m_gravityState = m_gravitySystem->UpdateObjectGravity(GetPosition(), m_gravityState, dt);
        XMFLOAT3 gravity = m_gravityState.currentGravity;
        m_velocity.x += gravity.x * dt;
        m_velocity.y += gravity.y * dt;
        m_velocity.z += gravity.z * dt;
    }
    else
    {
        // Fallback to console-controlled gravity force
        m_velocity.y += m_gravityForce * dt;
    }

    // Terminal velocity clamp
    float velMag = std::sqrt(m_velocity.x * m_velocity.x + m_velocity.y * m_velocity.y + m_velocity.z * m_velocity.z);
    if (velMag > 50.0f)
    {
        float scale = 50.0f / velMag;
        m_velocity.x *= scale;
        m_velocity.y *= scale;
        m_velocity.z *= scale;
    }
}

// Ground check - **REMOVED PER-FRAME LOGGING**
void Player::CheckGroundCollision()
{
    // **FIXED: No per-frame logging**
    XMFLOAT3 pos = GetPosition();
    if (pos.y <= 0.0f && m_velocity.y <= 0.0f)
    {
        pos.y = 0.0f;
        SetPosition(pos);
        m_velocity.y = 0.0f;
        m_isGrounded = true;
        m_isJumping = false;
        m_coyoteTimer = kCoyoteTimeSeconds;
        if (m_camera)
        {
            m_camera->SetPosition(pos);
        }
        // Execute buffered pre-landing jump immediately on touchdown
        if (m_jumpBufferTimer > 0.0f)
        {
            ExecuteJumpNow();
        }
    }
}

// Footsteps - **REMOVED PER-FRAME LOGGING**
void Player::HandleFootsteps(float dt)
{
    // **FIXED: No per-frame logging**
    m_footstepTimer += dt;
    float interval = m_isRunning ? 0.3f : 0.6f;
    if (m_footstepTimer >= interval)
    {
        // footstep SFX
        m_footstepTimer = 0.0f;
    }
}

// Weapon defaults lookup
WeaponStats Player::GetWeaponStats(WeaponType type)
{
    return GetDefaultWeaponStats(type);
}

XMFLOAT3 Player::GetForwardDirection() const
{
    if (!m_camera)
    {
        return XMFLOAT3(0, 0, 1);
    }
    return m_camera->GetForward();
}

float Player::GetEffectiveSpread() const
{
    const float baseSpread = std::max(0.0f, 1.0f - m_currentWeapon.Accuracy);
    const float planarSpeed =
        std::sqrt(m_planarMoveVelocity.x * m_planarMoveVelocity.x + m_planarMoveVelocity.z * m_planarMoveVelocity.z);
    const float moveSpread = std::clamp(planarSpeed / 25.0f, 0.0f, 0.35f);
    const float airSpread = m_isGrounded ? 0.0f : 0.25f;
    const float crouchFactor = m_isCrouching ? 0.72f : 1.0f;
    const float adsFactor = m_isAds ? 0.55f : 1.0f;
    return std::clamp((baseSpread * 0.65f + m_spreadBloom * 0.55f + moveSpread + airSpread) * crouchFactor * adsFactor,
                      0.0f, 1.5f);
}

bool Player::HasInvisibilityBuff() const
{
    return m_lootSystem && m_lootSystem->HasBuff(Spark::PowerUpType::Invisibility);
}

// Fire direction w/dynamic spread
XMFLOAT3 Player::CalculateFireDirection()
{
    if (!m_camera)
    {
        return XMFLOAT3(0, 0, 1);
    }
    XMFLOAT3 f = m_camera->GetForward();
    float spread = GetEffectiveSpread() * 0.085f;
    if (spread > 0.0f)
    {
        // Per-thread engine: firing runs on the game thread; headless tests may fire from others.
        thread_local std::mt19937 spreadEngine{std::random_device{}()};
        std::uniform_real_distribution<float> spreadDistribution(-spread, spread);
        f.x += spreadDistribution(spreadEngine);
        f.y += spreadDistribution(spreadEngine);
        f.z += spreadDistribution(spreadEngine) * 0.5f;
        XMVECTOR v = XMVector3Normalize(XMLoadFloat3(&f));
        XMStoreFloat3(&f, v);
    }
    return f;
}

// ============================================================================
// CLASS SYSTEM IMPLEMENTATIONS
// ============================================================================

void Player::SetClass(PlayerClass classType, Spark::ClassSystem* classSystem)
{
    m_playerClass = classType;
    m_classSystem = classSystem;

    if (classSystem)
    {
        const auto& def = classSystem->GetClassDefinition(classType);
        ApplyClassStats(def);
        FPS_CONSOLE("Player class set to: " + std::string(def.name.begin(), def.name.end()), "SUCCESS");
    }
}

void Player::ApplyClassStats(const Spark::ClassDefinition& classDef)
{
    // Apply base stats
    m_maxHealth = classDef.baseHealth;
    m_health = m_maxHealth;
    m_maxArmor = classDef.baseArmor + 100.0f; // Armor is pickup-based, set cap
    m_armor = classDef.baseArmor;
    m_maxShield = classDef.baseShield;
    m_shield = m_maxShield;
    m_shieldRechargeRate = classDef.shieldRechargeRate;
    m_shieldRechargeDelay = classDef.shieldRechargeDelay;
    m_speed = classDef.baseSpeed;
    m_jumpHeight = classDef.baseJumpHeight;
    m_maxStamina = classDef.baseStamina;
    m_stamina = m_maxStamina;
    m_sprintMultiplier = classDef.sprintMultiplier;
    m_crouchMultiplier = classDef.crouchMultiplier;
    m_adsSpeedMultiplier = classDef.adsSpeedMultiplier;
    m_damageResistance = classDef.damageResistance;
    m_explosiveResistance = classDef.explosiveResistance;

    // Apply loadout
    m_loadout = classDef.loadout;
    m_allowedWeapons = classDef.allowedWeapons;

    // Equip primary weapon
    m_activeLoadoutSlot = 0;
    ChangeWeapon(m_loadout.primary.weapon);

    // Setup abilities
    m_primaryAbility = classDef.primaryAbility;
    m_primaryAbility.Reset();
    m_secondaryAbility = classDef.secondaryAbility;
    m_secondaryAbility.Reset();

    ResetClassRuntimeState();
}

void Player::ResetClassRuntimeState()
{
    m_primaryAbility.Reset();
    m_secondaryAbility.Reset();
    m_jetpackActive = false;
    m_jetpackFuel = m_jetpackMaxFuel;
    m_cloakActive = false;
    m_energyShieldHP = 0.0f;
    m_lockedDown = false;
    m_energy = m_maxEnergy;
    m_stamina = m_maxStamina;
    m_shield = m_maxShield;
    m_planarMoveVelocity = {0.0f, 0.0f, 0.0f};
    m_spreadBloom = 0.0f;
    m_viewmodelKick = 0.0f;
    m_coyoteTimer = kCoyoteTimeSeconds;
    m_jumpBufferTimer = 0.0f;
}

void Player::Respawn(float x, float y, float z)
{
    std::lock_guard<std::recursive_mutex> lock(m_stateMutex);

    m_health = m_maxHealth;

    // Same loadout values ApplyClassStats applies at class setup. Without a
    // class system there is no loadout, so armor falls back to none.
    m_armor = m_classSystem ? m_classSystem->GetClassDefinition(m_playerClass).baseArmor : 0.0f;
    ResetClassRuntimeState();
    m_shieldRechargeTimer = 0.0f;

    m_spawnProtectionTimer = kSpawnProtectionSeconds;

    Console_SetPosition(x, y, z);
    SetActive(true);
}

bool Player::ActivatePrimaryAbility()
{
    if (m_primaryAbility.Activate(m_energy))
    {
        m_energy -= m_primaryAbility.energyCost;

        // Class-specific activation logic
        switch (m_primaryAbility.type)
        {
        case ClassAbility::JETPACK:
            m_jetpackActive = true;
            m_jetpackFuel = m_jetpackMaxFuel;
            break;
        case ClassAbility::CLOAK:
            m_cloakActive = true;
            break;
        case ClassAbility::ENERGY_SHIELD:
            m_energyShieldHP = m_energyShieldMaxHP;
            break;
        case ClassAbility::LOCKDOWN:
            m_lockedDown = true;
            break;
        default:
            break;
        }

        FPS_CONSOLE_RATE_LIMITED(2, 5,
                                 "Primary ability activated: " +
                                     std::string(Spark::ClassSystem::GetAbilityName(m_primaryAbility.type),
                                                 Spark::ClassSystem::GetAbilityName(m_primaryAbility.type) +
                                                     strlen(Spark::ClassSystem::GetAbilityName(m_primaryAbility.type))),
                                 "INFO");
        if (m_abilityActivatedCallback)
        {
            m_abilityActivatedCallback(m_primaryAbility.type, true);
        }
        return true;
    }
    return false;
}

bool Player::ActivateSecondaryAbility()
{
    if (m_secondaryAbility.Activate(m_energy))
    {
        m_energy -= m_secondaryAbility.energyCost;

        // Class-specific secondary activation
        switch (m_secondaryAbility.type)
        {
        case ClassAbility::EMERGENCY_REPAIR:
            // Titan self-repair: restore 50% health
            Heal(m_maxHealth * 0.5f);
            break;
        case ClassAbility::HEAL_AURA:
            // Medic heal aura: heal self (allies would be handled by game logic)
            Heal(30.0f);
            break;
        default:
            break;
        }

        FPS_CONSOLE_RATE_LIMITED(2, 5, "Secondary ability activated", "INFO");
        if (m_abilityActivatedCallback)
        {
            m_abilityActivatedCallback(m_secondaryAbility.type, false);
        }
        return true;
    }
    return false;
}

void Player::DeactivatePrimaryAbility()
{
    if (m_primaryAbility.isActive)
    {
        m_primaryAbility.Deactivate();
        m_jetpackActive = false;
        m_cloakActive = false;
        m_lockedDown = false;
    }
}

bool Player::CanEquipWeapon(WeaponType type) const
{
    if (m_allowedWeapons.empty())
    {
        return true; // No restrictions
    }
    for (auto w : m_allowedWeapons)
    {
        if (w == type)
        {
            return true;
        }
    }
    return false;
}

void Player::EquipPrimary()
{
    m_activeLoadoutSlot = 0;
    ChangeWeapon(m_loadout.primary.weapon);
    if (m_weaponSwitchCallback)
    {
        m_weaponSwitchCallback(m_currentWeapon.Type, m_activeLoadoutSlot);
    }
}

void Player::EquipSecondary()
{
    m_activeLoadoutSlot = 1;
    ChangeWeapon(m_loadout.secondary.weapon);
    if (m_weaponSwitchCallback)
    {
        m_weaponSwitchCallback(m_currentWeapon.Type, m_activeLoadoutSlot);
    }
}

void Player::EquipSidearm()
{
    m_activeLoadoutSlot = 2;
    ChangeWeapon(m_loadout.sidearm.weapon);
    if (m_weaponSwitchCallback)
    {
        m_weaponSwitchCallback(m_currentWeapon.Type, m_activeLoadoutSlot);
    }
}

void Player::EquipTool()
{
    if (m_loadout.tool.weapon != WeaponType::PISTOL || m_activeLoadoutSlot == 3)
    {
        m_activeLoadoutSlot = 3;
        ChangeWeapon(m_loadout.tool.weapon);
        if (m_weaponSwitchCallback)
        {
            m_weaponSwitchCallback(m_currentWeapon.Type, m_activeLoadoutSlot);
        }
    }
}

void Player::UpdateClassMechanics(float dt)
{
    // Shield recharge (delayed regeneration, boosted by ShieldRegen power-up)
    m_shieldRechargeTimer += dt;
    const bool rapidShieldBuff = m_lootSystem && m_lootSystem->HasBuff(Spark::PowerUpType::ShieldRegen);
    const float effectiveDelay = rapidShieldBuff ? (m_shieldRechargeDelay * 0.4f) : m_shieldRechargeDelay;
    const float effectiveRate =
        m_shieldRechargeRate *
        (rapidShieldBuff ? m_lootSystem->GetBuffMagnitude(Spark::PowerUpType::ShieldRegen) : 1.0f);
    if (m_shieldRechargeTimer >= effectiveDelay && m_shield < m_maxShield)
    {
        m_shield = std::min(m_maxShield, m_shield + effectiveRate * dt);
    }

    // Energy regeneration
    m_energy = std::min(m_maxEnergy, m_energy + m_energyRegenRate * dt);

    // Update ability cooldowns
    m_primaryAbility.Update(dt);
    m_secondaryAbility.Update(dt);

    // Class-specific passive: Medic health regen
    if (m_playerClass == PlayerClass::MEDIC && m_health < m_maxHealth)
    {
        m_health = std::min(m_maxHealth, m_health + 2.0f * dt);
    }

    // Class-specific updates
    switch (m_playerClass)
    {
    case PlayerClass::SCOUT:
        UpdateJetpack(dt);
        break;
    case PlayerClass::RECON:
        UpdateCloak(dt);
        break;
    case PlayerClass::VANGUARD:
        UpdateEnergyShield(dt);
        break;
    case PlayerClass::TITAN:
        // Lockdown: deactivate when ability ends
        if (m_lockedDown && !m_primaryAbility.isActive)
        {
            m_lockedDown = false;
        }
        break;
    default:
        break;
    }
}

void Player::UpdateJetpack(float dt)
{
    if (m_jetpackActive && m_jetpackFuel > 0.0f)
    {
        // Apply upward thrust
        m_velocity.y = m_jetpackThrust;
        m_isGrounded = false;
        m_jetpackFuel -= 25.0f * dt; // Fuel consumption
        if (m_jetpackFuel <= 0.0f)
        {
            m_jetpackFuel = 0.0f;
            m_jetpackActive = false;
        }
    }
    else if (!m_jetpackActive)
    {
        // Recharge fuel when not using jetpack
        m_jetpackFuel = std::min(m_jetpackMaxFuel, m_jetpackFuel + 15.0f * dt);
    }
}

void Player::UpdateCloak(float dt)
{
    // Firing decloaks the recon
    if (m_cloakActive && m_isFiring)
    {
        m_cloakActive = false;
        m_primaryAbility.Deactivate();
    }

    // Cloak deactivates when ability duration runs out
    if (!m_primaryAbility.isActive && m_cloakActive)
    {
        m_cloakActive = false;
    }
}

void Player::UpdateEnergyShield(float dt)
{
    // Energy shield decays slowly
    if (m_energyShieldHP > 0.0f && m_primaryAbility.isActive)
    {
        m_energyShieldHP -= 5.0f * dt; // Slow decay
        if (m_energyShieldHP <= 0.0f)
        {
            m_energyShieldHP = 0.0f;
        }
    }

    // Energy shield disappears when ability ends
    if (!m_primaryAbility.isActive)
    {
        m_energyShieldHP = 0.0f;
    }
}

// ============================================================================
// VEHICLE SYSTEM IMPLEMENTATIONS
// ============================================================================

bool Player::EnterVehicle(Spark::Vehicle* vehicle, int seatIndex)
{
    if (!vehicle || m_currentVehicle)
    {
        return false; // Already in a vehicle
    }

    if (vehicle->EnterSeat(this, seatIndex))
    {
        m_currentVehicle = vehicle;
        m_vehicleSeatIndex = vehicle->GetPlayerSeatIndex(this);
        FPS_CONSOLE("Player entered vehicle: " +
                        std::string(vehicle->GetVehicleName().begin(), vehicle->GetVehicleName().end()),
                    "SUCCESS");
        return true;
    }
    return false;
}

bool Player::ExitVehicle()
{
    if (!m_currentVehicle)
    {
        return false;
    }

    XMFLOAT3 exitPos = m_currentVehicle->GetExitPosition(m_vehicleSeatIndex);

    if (m_currentVehicle->ExitSeat(this))
    {
        SetPosition(exitPos);
        if (m_camera)
        {
            m_camera->SetPosition(exitPos);
        }
        m_velocity = {0, 0, 0};
        m_planarMoveVelocity = {0, 0, 0};

        FPS_CONSOLE("Player exited vehicle", "SUCCESS");
        m_currentVehicle = nullptr;
        m_vehicleSeatIndex = -1;
        return true;
    }
    return false;
}
