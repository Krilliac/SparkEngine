/**
 * @file RacingCameraSystem.cpp
 * @brief Multiple camera modes with smooth transitions
 */

#include <numbers>
#include "RacingCameraSystem.h"
#include <Spark/NativeDiagnostics.h>
#include <Spark/ITemplateSceneService.h>
#include <Spark/ModuleLog.h>

#include <algorithm>
#include <cmath>

#ifdef SPARK_HAS_IMGUI
#include <imgui.h>
#endif

namespace Racing
{

    bool RacingCameraSystem::Initialize(Spark::IEngineContext* context)
    {
        if (!context)
        {
            return false;
        }

        m_context = context;

        // Initialize default configs for all camera modes
        for (size_t i = 0; i < static_cast<size_t>(CameraMode::Count); ++i)
        {
            m_configs[i] = GetDefaultConfig(static_cast<CameraMode>(i));
        }

        m_activeMode = CameraMode::Chase;
        m_state = {};
        m_cinematicAngle = 0.0f;
        m_shakePhase = 0.0f;
        m_hasTarget = false;
        m_initialized = true;
        SyncWorldCameraEntity();

        Spark::ModuleLog::Info(m_context, "Racing camera system initialized (5 modes)");
        Spark::ModuleLog::Info(m_context, "[Racing Camera] Camera system initialized (5 modes)");
        return true;
    }

    void RacingCameraSystem::Update(float deltaTime)
    {
        if (!m_initialized || !std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return;
        }

        constexpr float kMaxFrameDeltaSeconds = 0.25f;
        const float clampedDelta = (std::min)(deltaTime, kMaxFrameDeltaSeconds);

        switch (m_activeMode)
        {
        case CameraMode::Chase:
            UpdateChase(clampedDelta);
            break;
        case CameraMode::Cockpit:
            UpdateCockpit(clampedDelta);
            break;
        case CameraMode::Hood:
            UpdateHood(clampedDelta);
            break;
        case CameraMode::Orbit:
            UpdateOrbit(clampedDelta);
            break;
        case CameraMode::Cinematic:
            UpdateCinematic(clampedDelta);
            break;
        default:
            break;
        }

        // Speed-dependent camera effects
        ApplySpeedShake(m_vehicleSpeed, clampedDelta);

        // Transition blending
        if (m_transitionProgress < 1.0f)
        {
            m_transitionProgress = (std::min)(1.0f, m_transitionProgress + clampedDelta * 3.0f);
        }

        SyncWorldCameraEntity();
    }

    void RacingCameraSystem::Shutdown()
    {
        DestroyWorldCameraEntity();
        m_cinematicAngle = 0.0f;
        m_shakePhase = 0.0f;
        m_hasTarget = false;
        m_context = nullptr;
        m_initialized = false;
    }

    void RacingCameraSystem::SetMode(CameraMode mode)
    {
        if (mode == m_activeMode)
        {
            return;
        }

        m_activeMode = mode;
        m_transitionProgress = 0.0f;
        m_state.fov = m_configs[static_cast<size_t>(mode)].fov;

        Spark::ModuleLog::Debug(m_context, "Racing camera mode changed to: {}", ModeToString(mode));
        Spark::ModuleLog::Info(m_context, "{}", "[Racing Camera] Mode: " + std::string(ModeToString(mode)));
    }

    void RacingCameraSystem::CycleMode()
    {
        uint8_t next = (static_cast<uint8_t>(m_activeMode) + 1) % static_cast<uint8_t>(CameraMode::Count);
        SetMode(static_cast<CameraMode>(next));
    }

    void RacingCameraSystem::SetTarget(float x, float y, float z, float heading, float speed)
    {
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(heading) ||
            !std::isfinite(speed))
        {
            return;
        }
        m_state.targetX = x;
        m_state.targetY = y;
        m_state.targetZ = z;
        m_state.targetHeading = heading;
        m_vehicleSpeed = speed;

        if (!m_hasTarget)
        {
            m_hasTarget = true;
            SnapToActiveMode();
            SyncWorldCameraEntity();
        }
    }

    void RacingCameraSystem::SetOrbitAngles(float yaw, float pitch)
    {
        m_orbitYaw = yaw;
        m_orbitPitch = std::clamp(pitch, -80.0f, 80.0f);
    }

    const char* RacingCameraSystem::ModeToString(CameraMode mode)
    {
        switch (mode)
        {
        case CameraMode::Chase:
            return "Chase";
        case CameraMode::Cockpit:
            return "Cockpit";
        case CameraMode::Hood:
            return "Hood";
        case CameraMode::Orbit:
            return "Orbit";
        case CameraMode::Cinematic:
            return "Cinematic";
        default:
            return "Unknown";
        }
    }

    void RacingCameraSystem::UpdateChase(float dt)
    {
        const auto& cfg = m_configs[static_cast<size_t>(CameraMode::Chase)];

        // Position behind the vehicle
        float behindX = m_state.targetX - std::sin(m_state.targetHeading) * cfg.distance;
        float behindZ = m_state.targetZ - std::cos(m_state.targetHeading) * cfg.distance;
        float aboveY = m_state.targetY + cfg.height;

        SmoothFollow(behindX, aboveY, behindZ, cfg.smoothSpeed, dt);

        // Look at a point ahead of the vehicle
        m_state.lookX = m_state.targetX + std::sin(m_state.targetHeading) * cfg.lookAhead;
        m_state.lookY = m_state.targetY + 1.0f;
        m_state.lookZ = m_state.targetZ + std::cos(m_state.targetHeading) * cfg.lookAhead;

        // Speed-dependent FOV increase
        float speedFraction = std::clamp(m_vehicleSpeed / 300.0f, 0.0f, 1.0f);
        m_state.fov = cfg.fov + speedFraction * 15.0f;
    }

    void RacingCameraSystem::UpdateCockpit(float dt)
    {
        // Camera sits at the driver's head position inside the vehicle
        m_state.posX = m_state.targetX;
        m_state.posY = m_state.targetY + 1.2f; // Approximate head height
        m_state.posZ = m_state.targetZ;

        m_state.lookX = m_state.targetX + std::sin(m_state.targetHeading) * 20.0f;
        m_state.lookY = m_state.targetY + 1.2f;
        m_state.lookZ = m_state.targetZ + std::cos(m_state.targetHeading) * 20.0f;

        m_state.fov = m_configs[static_cast<size_t>(CameraMode::Cockpit)].fov;
        (void)dt;
    }

    void RacingCameraSystem::UpdateHood(float dt)
    {
        // Camera on the hood, looking forward
        m_state.posX = m_state.targetX + std::sin(m_state.targetHeading) * 1.5f;
        m_state.posY = m_state.targetY + 1.0f;
        m_state.posZ = m_state.targetZ + std::cos(m_state.targetHeading) * 1.5f;

        m_state.lookX = m_state.targetX + std::sin(m_state.targetHeading) * 30.0f;
        m_state.lookY = m_state.targetY + 0.8f;
        m_state.lookZ = m_state.targetZ + std::cos(m_state.targetHeading) * 30.0f;

        m_state.fov = m_configs[static_cast<size_t>(CameraMode::Hood)].fov;
        (void)dt;
    }

    void RacingCameraSystem::UpdateOrbit(float dt)
    {
        const auto& cfg = m_configs[static_cast<size_t>(CameraMode::Orbit)];
        constexpr float degToRad = std::numbers::pi_v<float> / 180.0f;

        float yawRad = m_orbitYaw * degToRad;
        float pitchRad = m_orbitPitch * degToRad;

        float orbitX = std::cos(pitchRad) * std::sin(yawRad) * cfg.distance;
        float orbitY = std::sin(pitchRad) * cfg.distance;
        float orbitZ = std::cos(pitchRad) * std::cos(yawRad) * cfg.distance;

        SmoothFollow(m_state.targetX + orbitX, m_state.targetY + orbitY + 2.0f, m_state.targetZ + orbitZ,
                     cfg.smoothSpeed, dt);

        m_state.lookX = m_state.targetX;
        m_state.lookY = m_state.targetY + 1.0f;
        m_state.lookZ = m_state.targetZ;

        m_state.fov = cfg.fov;
    }

    void RacingCameraSystem::UpdateCinematic(float dt)
    {
        // Cinematic: slow-orbiting wide-angle shot
        const auto& cfg = m_configs[static_cast<size_t>(CameraMode::Cinematic)];
        constexpr float kTwoPi = 6.28318530718f;
        m_cinematicAngle = std::fmod(m_cinematicAngle + dt * 0.3f, kTwoPi); // Slow rotation

        float dist = cfg.distance * 1.5f;
        float camX = m_state.targetX + std::sin(m_cinematicAngle) * dist;
        float camZ = m_state.targetZ + std::cos(m_cinematicAngle) * dist;

        SmoothFollow(camX, m_state.targetY + cfg.height * 2.0f, camZ, cfg.smoothSpeed * 0.5f, dt);

        m_state.lookX = m_state.targetX;
        m_state.lookY = m_state.targetY;
        m_state.lookZ = m_state.targetZ;

        m_state.fov = cfg.fov;
    }

    void RacingCameraSystem::ApplySpeedShake(float speed, float dt)
    {
        const auto& cfg = m_configs[static_cast<size_t>(m_activeMode)];
        if (cfg.shakeIntensity <= 0.0f)
        {
            return;
        }

        // Speed-proportional camera shake
        float intensity = cfg.shakeIntensity * std::clamp(speed / 250.0f, 0.0f, 1.0f);
        constexpr float kTwoPi = 6.28318530718f;
        m_shakePhase = std::fmod(m_shakePhase + dt * 30.0f, kTwoPi * 100.0f);

        m_state.posX += std::sin(m_shakePhase * 1.3f) * intensity * 0.05f;
        m_state.posY += std::cos(m_shakePhase * 1.7f) * intensity * 0.03f;
    }

    void RacingCameraSystem::SmoothFollow(float targetX, float targetY, float targetZ, float speed, float dt)
    {
        float t = std::clamp(speed * dt, 0.0f, 1.0f);
        m_state.posX += (targetX - m_state.posX) * t;
        m_state.posY += (targetY - m_state.posY) * t;
        m_state.posZ += (targetZ - m_state.posZ) * t;
    }

    void RacingCameraSystem::SnapToActiveMode()
    {
        switch (m_activeMode)
        {
        case CameraMode::Chase:
        {
            const auto& cfg = m_configs[static_cast<size_t>(CameraMode::Chase)];
            m_state.posX = m_state.targetX - std::sin(m_state.targetHeading) * cfg.distance;
            m_state.posY = m_state.targetY + cfg.height;
            m_state.posZ = m_state.targetZ - std::cos(m_state.targetHeading) * cfg.distance;
            m_state.lookX = m_state.targetX + std::sin(m_state.targetHeading) * cfg.lookAhead;
            m_state.lookY = m_state.targetY + 1.0f;
            m_state.lookZ = m_state.targetZ + std::cos(m_state.targetHeading) * cfg.lookAhead;
            const float speedFraction = std::clamp(m_vehicleSpeed / 300.0f, 0.0f, 1.0f);
            m_state.fov = cfg.fov + speedFraction * 15.0f;
            break;
        }
        case CameraMode::Cockpit:
            UpdateCockpit(0.0f);
            break;
        case CameraMode::Hood:
            UpdateHood(0.0f);
            break;
        case CameraMode::Orbit:
        {
            const auto& cfg = m_configs[static_cast<size_t>(CameraMode::Orbit)];
            constexpr float degToRad = std::numbers::pi_v<float> / 180.0f;
            const float yawRad = m_orbitYaw * degToRad;
            const float pitchRad = m_orbitPitch * degToRad;
            m_state.posX = m_state.targetX + std::cos(pitchRad) * std::sin(yawRad) * cfg.distance;
            m_state.posY = m_state.targetY + std::sin(pitchRad) * cfg.distance + 2.0f;
            m_state.posZ = m_state.targetZ + std::cos(pitchRad) * std::cos(yawRad) * cfg.distance;
            m_state.lookX = m_state.targetX;
            m_state.lookY = m_state.targetY + 1.0f;
            m_state.lookZ = m_state.targetZ;
            m_state.fov = cfg.fov;
            break;
        }
        case CameraMode::Cinematic:
        {
            const auto& cfg = m_configs[static_cast<size_t>(CameraMode::Cinematic)];
            const float dist = cfg.distance * 1.5f;
            m_state.posX = m_state.targetX;
            m_state.posY = m_state.targetY + cfg.height * 2.0f;
            m_state.posZ = m_state.targetZ + dist;
            m_state.lookX = m_state.targetX;
            m_state.lookY = m_state.targetY;
            m_state.lookZ = m_state.targetZ;
            m_state.fov = cfg.fov;
            break;
        }
        default:
            break;
        }
    }

    void RacingCameraSystem::SyncWorldCameraEntity()
    {
        auto* world = m_context ? m_context->GetWorld() : nullptr;
        const auto owner = reinterpret_cast<uintptr_t>(this);
        if (!world || m_context->IsHeadless() || Spark::NativeDiagnostics::WorldHasForeignMainCamera(*world, owner))
        {
            DestroyWorldCameraEntity();
            return;
        }
        if (!std::isfinite(m_state.fov) || !std::isfinite(m_state.posX) || !std::isfinite(m_state.posY) ||
            !std::isfinite(m_state.posZ) || !std::isfinite(m_state.lookX) || !std::isfinite(m_state.lookY) ||
            !std::isfinite(m_state.lookZ))
        {
            return;
        }
        const float dx = m_state.lookX - m_state.posX;
        const float dy = m_state.lookY - m_state.posY;
        const float dz = m_state.lookZ - m_state.posZ;
        const float horiz = std::hypot(dx, dz);
        float yawDeg = 0.0f;
        float pitchDeg = 0.0f;
        if (horiz > 1.0e-5f || std::fabs(dy) > 1.0e-5f)
        {
            yawDeg = std::atan2(dx, dz) * 57.2957795f;
            pitchDeg = -std::atan2(dy, horiz) * 57.2957795f;
        }

        const float position[3]{m_state.posX, m_state.posY, m_state.posZ};
        const float rotation[3]{pitchDeg, yawDeg, 0.0f};
        const float fov = std::clamp(m_state.fov, 10.0f, 170.0f);
        // The lens changes with speed. Reuse the live session across lens changes.
        auto* scenes = m_context->GetTemplateSceneService();
        if (m_cameraWorld &&
            (world != m_cameraWorld || !Spark::NativeDiagnostics::WorldIsOwnedByNonce(*world, m_cameraEntity, owner) ||
             !Spark::NativeDiagnostics::WorldHasCamera(*world, m_cameraEntity) ||
             // Foreign mains yielded above. A zero exclusion now tests whether our camera is still main.
             !Spark::NativeDiagnostics::WorldHasForeignMainCamera(*world, 0)))
        {
            DestroyWorldCameraEntity();
        }
        if (m_cameraWorld && fov != m_cameraFov)
        {
            if (scenes && m_cameraSession != Spark::InvalidTemplateSceneSession &&
                scenes->DestroyOwnedEntity(m_cameraSession, m_cameraEntity))
            {
                m_cameraWorld = nullptr;
                m_cameraEntity = UINT32_MAX;
            }
            else
            {
                DestroyWorldCameraEntity();
            }
        }

        if (!m_cameraWorld)
        {
            if (scenes)
            {
                if (m_cameraSession == Spark::InvalidTemplateSceneSession)
                {
                    m_cameraSession = scenes->OpenLiveWorldSession("SparkGameRacing");
                }
                if (m_cameraSession == Spark::InvalidTemplateSceneSession)
                {
                    return;
                }
                const Spark::TemplateTransform pose{position[0], position[1], position[2], pitchDeg, yawDeg,
                                                    0,           1,           1,           1};
                m_cameraEntity =
                    scenes->CreateMainCamera(m_cameraSession, "Racing_MainCamera", pose, fov, 0.3f, 2000.0f);
                if (m_cameraEntity == Spark::InvalidTemplateEntity)
                {
                    DestroyWorldCameraEntity();
                    return;
                }
            }
            else
            {
                const auto existing = Spark::NativeDiagnostics::WorldGetCameraEntities(*world);
                m_cameraEntity = Spark::NativeDiagnostics::WorldEnsureMainCamera(*world, "Racing_MainCamera", position,
                                                                                 rotation, fov, 0.3f, 2000.0f);
                if (m_cameraEntity == UINT32_MAX || std::ranges::find(existing, m_cameraEntity) != existing.end())
                {
                    m_cameraEntity = UINT32_MAX;
                    return;
                }
            }
            m_cameraAlive = std::make_shared<bool>(true);
            Spark::NativeDiagnostics::WorldAttachOwnerProbe(
                *world, m_cameraEntity, owner, Spark::NativeDiagnostics::WorldCreateLifetimeToken(m_cameraAlive));
            m_cameraWorld = world;
            m_cameraFov = fov;
        }
        constexpr float unitScale[3]{1.0f, 1.0f, 1.0f};
        Spark::NativeDiagnostics::WorldSetTransform(*world, m_cameraEntity, position, rotation, unitScale);
    }

    void RacingCameraSystem::DestroyWorldCameraEntity()
    {
        if (m_cameraSession != Spark::InvalidTemplateSceneSession)
        {
            if (auto* scenes = m_context ? m_context->GetTemplateSceneService() : nullptr)
            {
                scenes->CloseSession(m_cameraSession);
            }
            m_cameraSession = Spark::InvalidTemplateSceneSession;
        }
        if (m_cameraWorld && m_cameraAlive && *m_cameraAlive)
        {
            Spark::NativeDiagnostics::WorldDestroyOwnedByNonce(*m_cameraWorld, m_cameraEntity,
                                                               reinterpret_cast<uintptr_t>(this));
        }
        m_cameraAlive.reset();
        m_cameraWorld = nullptr;
        m_cameraEntity = UINT32_MAX;
    }

    CameraModeConfig RacingCameraSystem::GetDefaultConfig(CameraMode mode)
    {
        CameraModeConfig cfg{};
        cfg.mode = mode;

        switch (mode)
        {
        case CameraMode::Chase:
            cfg.distance = 13.0f;
            cfg.height = 5.5f;
            cfg.lookAhead = 7.0f;
            cfg.smoothSpeed = 5.0f;
            cfg.fov = 62.0f;
            cfg.shakeIntensity = 0.3f;
            break;
        case CameraMode::Cockpit:
            cfg.distance = 0.0f;
            cfg.height = 1.2f;
            cfg.lookAhead = 20.0f;
            cfg.smoothSpeed = 10.0f;
            cfg.fov = 90.0f;
            cfg.shakeIntensity = 0.5f;
            break;
        case CameraMode::Hood:
            cfg.distance = 1.5f;
            cfg.height = 1.0f;
            cfg.lookAhead = 30.0f;
            cfg.smoothSpeed = 10.0f;
            cfg.fov = 85.0f;
            cfg.shakeIntensity = 0.4f;
            break;
        case CameraMode::Orbit:
            cfg.distance = 12.0f;
            cfg.height = 4.0f;
            cfg.lookAhead = 0.0f;
            cfg.smoothSpeed = 4.0f;
            cfg.fov = 60.0f;
            cfg.shakeIntensity = 0.0f;
            break;
        case CameraMode::Cinematic:
            cfg.distance = 15.0f;
            cfg.height = 5.0f;
            cfg.lookAhead = 0.0f;
            cfg.smoothSpeed = 2.0f;
            cfg.fov = 50.0f;
            cfg.shakeIntensity = 0.0f;
            break;
        default:
            break;
        }

        return cfg;
    }

    void RacingCameraSystem::RenderDebugUI()
    {
#ifdef SPARK_HAS_IMGUI
        if (!ImGui::CollapsingHeader("Racing Camera"))
        {
            return;
        }

        ImGui::Text("Mode: %s", ModeToString(m_activeMode));
        ImGui::Text("FOV: %.1f", m_state.fov);
        ImGui::Text("Position: (%.1f, %.1f, %.1f)", m_state.posX, m_state.posY, m_state.posZ);
        ImGui::Text("Look At: (%.1f, %.1f, %.1f)", m_state.lookX, m_state.lookY, m_state.lookZ);
        ImGui::Text("Vehicle Speed: %.1f km/h", m_vehicleSpeed);

        ImGui::Separator();

        // Mode buttons
        const char* modeNames[] = {"Chase", "Cockpit", "Hood", "Orbit", "Cinematic"};
        for (int i = 0; i < 5; ++i)
        {
            if (ImGui::Button(modeNames[i]))
            {
                SetMode(static_cast<CameraMode>(i));
            }
            if (i < 4)
            {
                ImGui::SameLine();
            }
        }

        // Orbit controls
        if (m_activeMode == CameraMode::Orbit)
        {
            ImGui::SliderFloat("Orbit Yaw", &m_orbitYaw, -180.0f, 180.0f);
            ImGui::SliderFloat("Orbit Pitch", &m_orbitPitch, -80.0f, 80.0f);
        }
#endif
    }

} // namespace Racing
