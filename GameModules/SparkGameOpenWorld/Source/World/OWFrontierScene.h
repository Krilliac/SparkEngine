/**
 * @file OWFrontierScene.h
 * @brief Game-thread presentation owned by OWEngineSystems. The host owns all scene entities.
 */
#pragma once

#include "Player/OWPlayerSystem.h"
#include "OWLandmarks.h"
#include <Spark/ITemplateSceneService.h>
#include <Spark/NativeDiagnostics.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <numbers>
#include <string>
#include <string_view>

namespace OpenWorld
{
    class OWFrontierScene
    {
        using Pose = Spark::TemplateTransform;
        using Tint = Spark::TemplateColorRgba;
        using Entity = Spark::TemplateEntityId;

      public:
        OWFrontierScene() = default;
        OWFrontierScene(const OWFrontierScene&) = delete;
        OWFrontierScene& operator=(const OWFrontierScene&) = delete;
        ~OWFrontierScene() { Close(); }

        bool IsOpen() const { return m_scene != nullptr; }

        void Open(Spark::ITemplateSceneService* scene, const OWPlayerSystem& player, bool headless = false,
                  Spark::IEngineContext* context = nullptr)
        {
            Close();
            if (!scene || headless)
            {
                return;
            }

            m_session = scene->OpenLiveWorldSession("SparkGameOpenWorld");
            if (m_session == Spark::InvalidTemplateSceneSession)
            {
                return;
            }

            m_scene = scene;
            m_context = context;
            m_elapsed = 0.0f;
            const auto& state = player.GetWorldState();
            m_view = CameraPose(state);
            // A live session promotes cameras only within that session. Leave an
            // existing editor or outgoing module camera in sole control.
            const bool hostCamera = HasHostCamera();
            if (!hostCamera)
            {
                m_camera = scene->CreateMainCamera(m_session, "OpenWorld_MainCamera", m_view, OWLandmarks::CameraFov,
                                                   OWLandmarks::CameraNear, OWLandmarks::CameraFar);
            }
            m_hero = Prop("OpenWorld_Explorer", "Assets/Models/character.obj", HeroPose(state), {1, 0.45f, 0.12f, 1});
            if ((!hostCamera && m_camera == Spark::InvalidTemplateEntity) || m_hero == Spark::InvalidTemplateEntity)
            {
                Close();
                return;
            }
            BuildOutpost();
        }

        void Update(const OWPlayerSystem& player, float dt)
        {
            if (!m_scene || !std::isfinite(dt) || dt <= 0.0f)
            {
                return;
            }
            constexpr float kMaxFrameDeltaSeconds = 0.25f;
            const float clampedDt = (std::min)(dt, kMaxFrameDeltaSeconds);
            if (!m_scene->IsSessionActive(m_session) || (m_camera == Spark::InvalidTemplateEntity && !HasHostCamera()))
            {
                Open(m_scene, player, m_context && m_context->IsHeadless(), m_context);
                return;
            }

            const auto& state = player.GetWorldState();
            const Pose target = CameraPose(state);
            // Follow uses elapsed time so long frames converge. Decorative animation remains bounded.
            // Exponential damping gives the same response at different frame rates. Cut on fast travel.
            const float distance =
                std::hypot(target.posX - m_view.posX, target.posY - m_view.posY, target.posZ - m_view.posZ);
            const float blend = distance > 30 ? 1.0f : -std::expm1(-5.0f * dt);
            m_view.posX = std::lerp(m_view.posX, target.posX, blend);
            m_view.posY = std::lerp(m_view.posY, target.posY, blend);
            m_view.posZ = std::lerp(m_view.posZ, target.posZ, blend);
            if ((m_camera != Spark::InvalidTemplateEntity && !m_scene->SetTransform(m_session, m_camera, m_view)) ||
                !m_scene->SetTransform(m_session, m_hero, HeroPose(state)))
            {
                Open(m_scene, player, m_context && m_context->IsHeadless(), m_context);
                return;
            }

            m_elapsed += clampedDt;
            for (size_t i = 0; i < m_grazers.size(); ++i)
            {
                UpdateGrazer(i);
            }
        }

        void Render() const
        {
            if (m_scene && m_camera != Spark::InvalidTemplateEntity)
            {
                m_scene->RenderSession(m_session, m_camera);
            }
        }

        void Resize(int width, int height) const
        {
            if (m_scene && width > 0 && height > 0)
            {
                m_scene->ResizeViewport(m_session, width, height);
            }
        }

        void Close()
        {
            if (!m_scene)
            {
                return;
            }
            if (m_camera != Spark::InvalidTemplateEntity)
            {
                m_scene->DestroyOwnedEntity(m_session, m_camera);
            }
            if (m_hero != Spark::InvalidTemplateEntity)
            {
                m_scene->DestroyOwnedEntity(m_session, m_hero);
            }
            // CloseSession retires the remaining scenery as a group, including a partially built outpost.
            m_scene->CloseSession(m_session);
            m_scene = nullptr;
            m_context = nullptr;
            m_session = Spark::InvalidTemplateSceneSession;
            m_camera = m_hero = Spark::InvalidTemplateEntity;
        }

      private:
        bool HasHostCamera() const
        {
            const auto* world = m_context ? m_context->GetWorld() : nullptr;
            return world && Spark::NativeDiagnostics::WorldHasForeignMainCamera(*world, 0);
        }

        static Pose CameraPose(const PlayerWorldState& state)
        {
            return {state.posX + OWLandmarks::CameraPosition[0], state.posY + OWLandmarks::CameraPosition[1],
                    state.posZ + OWLandmarks::CameraPosition[2], OWLandmarks::CameraRotation[0],
                    OWLandmarks::CameraRotation[1], OWLandmarks::CameraRotation[2], 1, 1, 1};
        }

        static Pose HeroPose(const PlayerWorldState& state)
        {
            return {state.posX, state.posY, state.posZ, 0, state.yaw, 0, 1.35f, 1.35f, 1.35f};
        }

        Entity Prop(std::string_view name, std::string_view mesh, const Pose& pose, Tint color)
        {
            const auto id = m_scene->CreateMeshProp(m_session, name, mesh, pose);
            if (id != Spark::InvalidTemplateEntity)
            {
                m_scene->SetEntityColorTint(m_session, id, color);
            }
            return id;
        }

        void BuildOutpost()
        {
            constexpr auto plane = "Assets/Models/Plane.obj";
            constexpr Tint road{0.48f, 0.44f, 0.38f, 1};
            constexpr Tint stone{0.68f, 0.64f, 0.53f, 1};
            // Plane.obj is a 3.5 cm slab. The bridge deck is 1.32 m above its pivot and runs along local X.
            Prop("OpenWorld_Meadow", plane, {0, -0.05f, 0, 0, 0, 0, 4000, 1, 4000}, {0.24f, 0.52f, 0.24f, 1});
            Prop("OpenWorld_River", plane, {0, -0.025f, 14, 0, 0, 0, 4000, 1, 7}, {0.12f, 0.48f, 0.64f, 1});
            Prop("OpenWorld_SouthRoad", plane, {0, -0.035f, -23, 0, 0, 0, 3.5f, 1, 54}, road);
            Prop("OpenWorld_NorthRoad", plane, {0, -0.035f, 53, 0, 0, 0, 3.5f, 1, 58}, road);
            Prop("OpenWorld_CampTrail", plane, {6, -0.021f, 2, 0, 0, 0, 12, 1, 2}, road);
            // Match the deck with two six-metre approaches, leaving the masonry above the river.
            Prop("OpenWorld_SouthRamp", plane, {0, 0.62f, 7, -12.4f, 0, 0, 3.5f, 1, 6.2f}, stone);
            Prop("OpenWorld_NorthRamp", plane, {0, 0.62f, 21, 12.4f, 0, 0, 3.5f, 1, 6.2f}, stone);
            Prop("OpenWorld_Bridge", "Assets/Models/OpenWorld/Kit/bridge_segment.obj",
                 {0, 0, 14, 0, 90, 0, 1.34f, 1, 1.65f}, {0.96f, 0.88f, 0.77f, 1});
            Prop("OpenWorld_Watchtower", "Assets/Models/OpenWorld/Kit/watchtower.obj",
                 {-10, 0, 5, 0, 151, 0, 1.65f, 1.65f, 1.65f}, {1, 0.88f, 0.71f, 1});
            Prop("OpenWorld_RuinedArch", "Assets/Models/OpenWorld/Kit/ruined_arch.obj",
                 {0, 0, 27, 0, 172, 0, 1.9f, 1.9f, 1.9f}, {0.82f, 0.93f, 0.92f, 1});
            Prop("OpenWorld_SunNeedle", "Assets/Models/OpenWorld/Kit/sun_needle.obj",
                 {9, 0, 21, 0, -162, 0, 2.2f, 2.2f, 2.2f}, {1, 0.85f, 0.6f, 1});
            Prop("OpenWorld_Waystone", "Assets/Models/ModuleKits/OpenWorld/ancient_waystone_marker.obj",
                 {-3, 0, 1, 0, 12, 0, 1.6f, 1.6f, 1.6f}, {0.38f, 0.74f, 0.69f, 1});
            Prop("OpenWorld_Tent", "Assets/Models/MMO/tent.obj", {15, 0, 7, 0, -115, 0, 1.25f, 1.25f, 1.25f},
                 {0.89f, 0.8f, 0.61f, 1});
            Prop("OpenWorld_PathfinderTent", "Assets/Models/OpenWorld/Kit/pathfinder_tent.obj",
                 {9, 0, 6, 0, -155, 0, 1.65f, 1.65f, 1.65f}, {1, 0.94f, 0.84f, 1});
            Prop("OpenWorld_Campfire", "Assets/Models/OpenWorld/Kit/campfire.obj",
                 {6, 0, -1, 0, 14, 0, 1.5f, 1.5f, 1.5f}, {1, 0.77f, 0.49f, 1});
            Prop("OpenWorld_Firepit", "Assets/Models/ModuleKits/OpenWorld/traveler_camp_firepit.obj",
                 {14, 0, 3, 0, 0, 0, 1.4f, 1.4f, 1.4f}, {1, 0.58f, 0.32f, 1});
            // Offset ridgelines leave a saddle above the road. Cool stone separates the
            // skyline from the clay roofs even under the same directional light.
            constexpr auto pass = "Assets/Models/OpenWorld/Kit/high_pass.obj";
            Prop("OpenWorld_WestRange", pass, {-36, -0.1f, 58, 0, 151, 0, 4, 3.0f, 3}, {0.53f, 0.69f, 0.81f, 1});
            Prop("OpenWorld_EastRange", pass, {39, -0.1f, 68, 0, -155, 0, 4.5f, 3.05f, 3}, {0.62f, 0.76f, 0.91f, 1});
            for (int side : {-1, 1})
            {
                Prop(side < 0 ? "OpenWorld_WestCairn" : "OpenWorld_EastCairn",
                     "Assets/Models/ModuleKits/OpenWorld/ranger_wayfinding_cairn.obj",
                     {side * 3.3f, 0, 9, 0, 0, 0, 1.2f, 1.2f, 1.2f}, stone);
            }

            struct Placement
            {
                float x, z, scale;
            };
            constexpr Placement pines[]{{-19, -6, 1.8f}, {-23, 2, 2.2f},  {-16, 9, 1.4f}, {19, -5, 1.3f},
                                        {21, 1, 2},      {17, 7, 1.6f},   {-12, 24, 2},   {-15, 40, 1.4f},
                                        {-8, 33, 2.4f},  {9, 30, 1.8f},   {14, 33, 2.3f}, {24, 26, 1.6f},
                                        {-16, -12, 2},   {15, -13, 2.1f}, {-5, 41, 2.8f}, {5, 44, 3.4f}};
            int index = 0;
            for (const auto& [x, z, s] : pines)
            {
                Prop(std::format("OpenWorld_Pine_{}", index++), "Assets/Models/MMO/tree_pine.obj",
                     {x, 0, z, 0, x * 7, 0, s, s, s}, {0.42f, 0.72f, 0.54f, 1});
            }
            constexpr Placement rocks[]{{-13, -5, 3}, {-15, -4, 1.6f}, {15, -5, 2.4f}, {5, 10, 1.8f},
                                        {-6, 18, 3},  {-9, 19, 2},     {20, 19, 4}};
            index = 0;
            for (const auto& [x, z, s] : rocks)
            {
                Prop(std::format("OpenWorld_Boulder_{}", index++), "Assets/Models/MMO/rock_large.obj",
                     {x, s * 0.24f, z, 0, x * 6, 0, s, s * 0.7f, s}, {0.42f, 0.44f, 0.47f, 1});
            }

            // Leave the western kiteport wing clear of the watchtower and nearest pines.
            for (const auto& prop : OWLandmarks::Showcase)
            {
                if (!OWLandmarks::IsValid(prop))
                {
                    continue;
                }
                const Pose pose{prop.x, prop.y, prop.z, 0, prop.yaw, 0, prop.scale, prop.scale, prop.scale};
                const auto id = Prop(prop.name, prop.path, pose, {prop.r, prop.g, prop.b, 1});
                if (id != Spark::InvalidTemplateEntity)
                {
                    m_scene->SetEntityEmissive(m_session, id, prop.emissive);
                }
            }

            Grazer(0, -8, -3);
            Grazer(1, -11, -1);
            Grazer(2, 10, -5);
        }

        void Grazer(size_t index, float x, float z)
        {
            constexpr auto sphere = "Assets/Models/Sphere.obj";
            constexpr Tint coat{0.56f, 0.28f, 0.12f, 1};
            const auto prefix = std::format("OpenWorld_Deer_{}_", index);
            Prop(prefix + "Body", sphere, {x, 0.65f, z, 0, 0, 0, 1.8f, 0.86f, 0.68f}, coat);
            for (int i = 0; i < 4; ++i)
            {
                Prop(prefix + std::to_string(i), "Assets/Models/Cube.obj",
                     {x + (i < 2 ? -0.5f : 0.5f), 0, z + (i % 2 ? 0.21f : -0.21f), 0, 0, 0, 0.13f, 0.9f, 0.13f},
                     {0.28f, 0.16f, 0.09f, 1});
            }
            auto& deer = m_grazers[index];
            deer.shoulder = {x + 0.55f, 1.15f, z, 0, 0, -90, 0.42f, 1.05f, 0.43f};
            deer.neck = Prop(prefix + "Neck", sphere, deer.shoulder, coat);
            deer.head = Prop(prefix + "Head", sphere, deer.shoulder, coat);
            UpdateGrazer(index);
        }

        void UpdateGrazer(size_t index)
        {
            auto& deer = m_grazers[index];
            const float phase = m_elapsed * 1.4f + 2.0f * static_cast<float>(index);
            // Pivot the neck at the shoulder. The head follows the far end of the Y-up, base-pivoted sphere.
            deer.shoulder.rotZ = -110 + 40 * std::sin(phase);
            const float angle = deer.shoulder.rotZ * std::numbers::pi_v<float> / 180;
            const float x = deer.shoulder.posX - std::sin(angle) * deer.shoulder.scaleY;
            const float y = deer.shoulder.posY + std::cos(angle) * deer.shoulder.scaleY;
            if (deer.neck != Spark::InvalidTemplateEntity)
            {
                m_scene->SetTransform(m_session, deer.neck, deer.shoulder);
            }
            if (deer.head != Spark::InvalidTemplateEntity)
            {
                m_scene->SetTransform(m_session, deer.head,
                                      {x + 0.12f, y - 0.21f, deer.shoulder.posZ, 0, 0, -14, 0.68f, 0.44f, 0.41f});
            }
        }

        struct GrazerPose
        {
            Entity neck = Spark::InvalidTemplateEntity;
            Entity head = Spark::InvalidTemplateEntity;
            Pose shoulder{};
        };
        std::array<GrazerPose, 3> m_grazers{};
        float m_elapsed = 0;
        Spark::IEngineContext* m_context = nullptr;
        Spark::ITemplateSceneService* m_scene = nullptr;
        Spark::TemplateSceneSessionId m_session = Spark::InvalidTemplateSceneSession;
        Entity m_camera = Spark::InvalidTemplateEntity;
        Entity m_hero = Spark::InvalidTemplateEntity;
        Pose m_view{};
    };
} // namespace OpenWorld
