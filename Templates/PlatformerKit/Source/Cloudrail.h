#pragma once

#include <Spark/SparkSDK.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <numbers>
#include <string>
#include <system_error>

namespace Windpost
{
    // All measurements are in authored metres. The existing sideways controller
    // supplies the pose and the three actual collection flags, never a demo timer.
    struct Support
    {
        float x = 0, y = 0;
        bool valid = false, danger = false;
    };

    struct Run
    {
        Spark::Vec3 position, checkpoint, finish;
        float elapsed, velocityX, velocityY, aspect;
        std::array<bool, 3> collected;
        std::uint32_t jumpsUsed, lives, deaths;
        bool grounded, sprinting, checkpointActive, finished;
        Support landing;
    };

    class Cloudrail
    {
        using Scene = Spark::ITemplateSceneService;
        using Entity = Spark::TemplateEntityId;
        using Session = Spark::TemplateSceneSessionId;
        using Pose = Spark::TemplateTransform;

        enum Piece : std::size_t
        {
            Coat,
            Head,
            Brush,
            Scarf,
            PawNear,
            PawFar,
            Wings,
            Flare,
            Mill,
            Rotor,
            Station,
            Border,
            Train,
            SteamA,
            SteamB,
            SteamC,
            SteamD,
            Halo,
            ExitA,
            ExitB,
            ExitC,
            Ticket,
            MarkA,
            MarkB,
            MarkC,
            Shadow,
            Warning,
            Count
        };

        struct Asset
        {
            const char* label;
            const char* file;
        };
        static constexpr std::array<Asset, Count> kAssets{{{"Pip Mailcoat", "pip_coat"},
                                                           {"Pip Cap", "pip_mask"},
                                                           {"Pip Ringtail", "pip_brush"},
                                                           {"Pip Streamers", "pip_ribbon"},
                                                           {"Pip Near Paw", "pip_paw"},
                                                           {"Pip Far Paw", "pip_paw"},
                                                           {"Pip Glider", "wings"},
                                                           {"Windpost Starburst", "burst"},
                                                           {"Cloudrail Millhouse", "millhouse"},
                                                           {"Cloudrail Sail Wheel", "millwheel"},
                                                           {"Cloudrail Depot", "depot"},
                                                           {"Cloudrail Garden", "border"},
                                                           {"Cloudrail Mail Train", "express"},
                                                           {"Boiler Plume A", "steam"},
                                                           {"Boiler Plume B", "steam"},
                                                           {"Boiler Plume C", "steam"},
                                                           {"Boiler Plume D", "steam"},
                                                           {"Windpost Checkpoint Halo", "rosette"},
                                                           {"Gate Seal A", "stamp"},
                                                           {"Gate Seal B", "stamp"},
                                                           {"Gate Seal C", "stamp"},
                                                           {"Airmail Ticket", "ticket"},
                                                           {"Ticket Seal A", "stamp"},
                                                           {"Ticket Seal B", "stamp"},
                                                           {"Ticket Seal C", "stamp"},
                                                           {"Pip Landing Spot", "rosette"},
                                                           {"Pip Hazard Warning", "rosette"}}};
        static constexpr Entity kNone = Spark::InvalidTemplateEntity;
        static constexpr Pose kIdentity{0, 0, 0, 0, 0, 0, 1, 1, 1};

        static std::string Model(std::size_t index, bool west)
        {
            return std::string("Assets/Models/Windpost/") + kAssets[index].file + (west ? "_west.obj" : ".obj");
        }

      public:
        [[nodiscard]] bool Active() const { return m_scene != nullptr; }
        [[nodiscard]] bool FacesWest() const { return Active() && m_west; }

        void Bind(Scene& scene, Session session, Entity player, Entity camera, Entity hud)
        {
            // Do not infer a rig from ordinary Player or boot names in an existing project.
            Pose runner{};
            if (!scene.GetTransform(session, player, runner) || std::abs(runner.scaleX - .8f) > .001f ||
                std::abs(runner.scaleY - 1.6f) > .001f || std::abs(runner.scaleZ - .8f) > .001f || runner.rotX != 0 ||
                runner.rotY != 0 || runner.rotZ != 0)
            {
                return;
            }
            const auto mill = scene.FindEntity(session, "Windpost Mill");
            const auto root = scene.GetProjectRootUtf8(session);
            if (hud == kNone || root.empty() ||
                !scene.HasLight(session, scene.FindEntity(session, "Cloudrail Signal")) ||
                !scene.HasMeshRenderer(session, mill) || !scene.GetTransform(session, mill, m_tower))
            {
                return;
            }

            const std::filesystem::path project(std::u8string(root.begin(), root.end()));
            for (std::size_t i = 0; i < Count; ++i)
            {
                const auto ready = [&](bool west)
                {
                    auto obj = project / Model(i, west);
                    const auto present = [](const std::filesystem::path& path)
                    {
                        std::error_code ec;
                        return std::filesystem::is_regular_file(path, ec) && std::filesystem::file_size(path, ec) > 0 &&
                               !ec;
                    };
                    return present(obj) && present(obj.replace_extension(".mtl"));
                };
                if (!ready(false) || (i <= PawFar && !ready(true)))
                {
                    return;
                }
            }

            m_scene = &scene;
            m_session = session;
            m_mill = mill;
            m_player = player;
            m_camera = camera;
            m_hud = hud;
            m_parts.fill(kNone);
            for (std::size_t i = 0; i < Count; ++i)
            {
                m_parts[i] = scene.CreateMeshProp(session, kAssets[i].label, Model(i, false), kIdentity);
                if (m_parts[i] == kNone)
                {
                    Retire(true);
                    return;
                }
            }
            if (!scene.SetEntityVisible(session, mill, false) || !scene.SetEntityVisible(session, player, false))
            {
                Retire(true);
                return;
            }
            m_scene->SetEntityColorTint(session, m_parts[Shadow], {.075f, .21f, .23f, 1.f});
            m_scene->SetEntityColorTint(session, m_parts[Warning], {1.f, .08f, .05f, 1.f});
            Put(Mill, m_tower);
            Put(Border, kIdentity);
            Put(Station, {1.64f, 4.208f, 5.37f, 0, 0, 0, 1, 1, 1});
        }

        void Restart()
        {
            m_previous = {};
            m_flashStart = -1.f;
            m_restoreDirection = true;
        }

        // Tours borrow the camera. Preserve each part's previous visibility,
        // including uncollected ticket stamps and the folded glider.
        void SetTour(bool touring)
        {
            if (!Active())
            {
                return;
            }
            m_scene->SetEntityVisible(m_session, m_mill, touring);
            for (std::size_t i = 0; i < Count; ++i)
            {
                m_scene->SetEntityVisible(m_session, m_parts[i], !touring && m_visible[i]);
            }
        }

        void Update(const Run& state)
        {
            if (!Active())
            {
                return;
            }
            const bool live = state.lives > 0;
            if (!m_scene->HasTransform(m_session, m_player) || !m_scene->GetTransform(m_session, m_mill, m_tower))
            {
                Retire(live);
                return;
            }
            const bool respawned = state.deaths != m_previous.deaths;
            const bool west =
                std::abs(state.velocityX) > .01f ? state.velocityX < 0 : m_west && !respawned && !m_restoreDirection;
            m_restoreDirection = false;
            if (west != m_west)
            {
                for (std::size_t i = Coat; i <= PawFar; ++i)
                {
                    if (!m_scene->SetMeshPropAsset(m_session, m_parts[i], Model(i, west)))
                    {
                        m_missing = true;
                    }
                }
                m_west = west;
            }
            const auto& p = state.position;
            const float t = state.elapsed;
            const float facing = west ? -1.f : 1.f;
            const float rate = state.sprinting ? 19.f : 14.f;
            const float speed = std::clamp(std::abs(state.velocityX) / 11.5f, 0.f, 1.f);
            const float swing = std::sin(t * rate) * speed;
            const float bob = state.grounded ? .016f * std::sin(t * 3.17f) + .041f * std::abs(swing) : .016f;
            const float look = state.grounded ? 2.f * std::sin(2.61f * t) - 5.f * speed : state.velocityY * .966f;
            const auto attach = [&](float x, float y, float z, float roll)
            { return Pose{p.x + x * facing, p.y + y + bob, p.z + z, 0, 0, roll * facing, 1, 1, 1}; };
            Put(Coat, attach(0, 0, 0, -3.f * speed), live);
            Put(Head, attach(0, .07f, 0, look), live);
            Put(Brush,
                attach(-.13f, -.28f, .12f, -7.f + 9.f * std::sin(t * 4.8f) + 11.f * speed + 1.31f * state.velocityY),
                live);
            Put(Scarf, attach(-.105f, .056f, -.07f, 5.f * std::sin(t * 8.f) - 5.f * speed + .64f * state.velocityY),
                live);
            const float reach = state.finished ? 137.f : (state.grounded ? 17.f - 53.f * swing : 78.f);
            Put(PawNear, attach(0, -.02f, -.275f, reach), live);
            Put(PawFar, attach(0, -.02f, .275f, -reach), live);
            const bool glide = live && !state.finished && !state.grounded && state.jumpsUsed == 2;
            Pose wings = attach(-.125f, .12f, .277f, 0);
            wings.scaleY = 1.f + .17f * std::sin(18.f * t);
            Put(Wings, wings, glide);
            if (respawned || state.collected != m_previous.collected || (glide && m_previous.jumpsUsed != 2) ||
                (state.checkpointActive && !m_previous.checkpointActive) || (state.finished && !m_previous.finished))
            {
                m_flashStart = t;
                m_origin = {p.x, p.y - (glide ? .59f : 0.f), p.z - .414f};
            }
            const float age = t - m_flashStart;
            const float radial = .558f + std::clamp(age, 0.f, .34f) * 2.12f;
            Put(Flare, {m_origin.x, m_origin.y + .38f * age, m_origin.z, 0, 0, age * 83.f, radial, radial, radial},
                live && (state.finished || age < .34f));
            const auto& check = state.checkpoint;
            Put(Halo, {check.x, check.y + .56f, check.z + .38f, 0, 0, std::fmod(53.f * t, 360.f), 1, 1, 1},
                state.checkpointActive);
            for (std::size_t i = 0; i < 3; ++i)
            {
                const float offset = (static_cast<float>(i) - 1.f) * .393f;
                Put(ExitA + i,
                    {state.finish.x + offset, state.finish.y + .69f, state.finish.z + .193f, 0, 0, 0, 1, 1, 1});
                const auto tint = state.collected[i] ? Spark::TemplateColorRgba{1.f, .96f, .73f, 1.f}
                                                     : Spark::TemplateColorRgba{.28f, .34f, .48f, 1.f};
                m_scene->SetEntityColorTint(m_session, m_parts[ExitA + i], tint);
                m_scene->SetEntityEmissive(m_session, m_parts[ExitA + i], state.collected[i] ? .27f : 0.f);
            }
            const auto& contact = state.landing;
            const float radius = std::clamp(1.19f - (p.y - contact.y) * .21f, .66f, 1.f);
            const bool show = live && !state.finished && contact.valid;
            Put(Shadow, {contact.x, contact.y + .012f, p.z, 90, 0, 0, .59f * radius, .59f * radius, .1f},
                show && !contact.danger);
            Put(Warning, {p.x, contact.y + .28f, p.z - .21f, 0, 0, std::fmod(168.f * t, 360.f), .41f, .41f, .41f},
                show && contact.danger);
            Scenery(t);
            Status(state);
            m_previous = state;
            if (m_missing)
            {
                Retire(live);
            }
        }

      private:
        void Put(std::size_t index, const Pose& pose, bool visible = true)
        {
            m_visible[index] = visible;
            if (!m_scene->SetTransform(m_session, m_parts[index], pose) ||
                !m_scene->SetEntityVisible(m_session, m_parts[index], visible))
            {
                m_missing = true;
            }
        }

        void Scenery(float t)
        {
            Put(Mill, m_tower);
            Pose rotor = m_tower;
            const float yaw = m_tower.rotY * std::numbers::pi_v<float> / 180.f;
            rotor.posY += 4.114f * m_tower.scaleY;
            rotor.posX -= 2.03f * m_tower.scaleZ * std::sin(yaw);
            rotor.posZ -= 2.03f * m_tower.scaleZ * std::cos(yaw);
            rotor.rotZ += std::fmod(14.f - 25.f * t, 360.f);
            Put(Rotor, rotor);
            // The train runs along the rear viaduct at a physically separate
            // depth. The two end points are outside the playable section.
            const float x = std::fmod(55.751f + 4.67f * t, 103.f) - 45.f;
            Put(Train, {x, 2.8265f, 12.334f, 0, 0, 0, 1, 1, 1});
            for (std::size_t i = 0; i < 4; ++i)
            {
                const float life = std::fmod(t * .875f + .25f * static_cast<float>(i), 1.f);
                const float scale = (.51f + life * 1.51f) * std::min(1.f, (1.f - life) * 4.f);
                Put(SteamA + i,
                    {x + .864f - life * 3.5f, 4.928f + 1.253f * life, 12.33f, 0, 0, life * 53.f, scale, scale, scale});
            }
        }

        void Status(const Run& state)
        {
            Pose eye{};
            if (!m_scene->GetTransform(m_session, m_camera, eye))
            {
                m_missing = true;
                return;
            }
            // Lay out the ticket at the stock 44-degree vertical lens. Design
            // units are 1/720 of screen height, reduced on a narrow viewport.
            constexpr float rad = std::numbers::pi_v<float> / 180.f;
            const float pitch = eye.rotX * rad, yaw = eye.rotY * rad;
            const float unit = std::tan(22.f * rad) / 360.f;
            const float tile = std::min(58.f, 144.f * state.aspect);
            const float left = 360.f * state.aspect - 2.26f * tile;
            const float top = 360.f - .91f * tile;
            const auto panel = [&](float x, float y, float depth, float scale)
            {
                const float up = depth * unit * (top + y * tile);
                const float right = depth * unit * (left + x * tile);
                const float ahead = up * std::sin(pitch) + depth * std::cos(pitch);
                const float size = depth * unit * tile * scale;
                return Pose{eye.posX + right * std::cos(yaw) + ahead * std::sin(yaw),
                            eye.posY + up * std::cos(pitch) - depth * std::sin(pitch),
                            eye.posZ - right * std::sin(yaw) + ahead * std::cos(yaw),
                            eye.rotX,
                            eye.rotY,
                            0,
                            size,
                            size,
                            size};
            };
            Put(Ticket, panel(0, 0, .32f, 1));
            for (std::size_t i = 0; i < 3; ++i)
            {
                Put(MarkA + i, panel(-.437f + static_cast<float>(i) * .675f, .05f, .309f, 1.39f), state.collected[i]);
            }

            constexpr float depth = .294f;
            // The flag and portal fill about 60% of a sheet cell, the coin
            // and respawn badges about 35%. Fit their painted silhouettes.
            const bool tall =
                state.lives && (state.checkpointActive ||
                                std::all_of(state.collected.begin(), state.collected.end(), [](bool b) { return b; }));
            const float width = tile * unit * depth * (tall ? 1.23f : 2.01f);
            if (!m_scene->PlaceHudSprite(m_session, m_camera, m_hud, (left - 1.201f * tile) * unit * depth,
                                         top * unit * depth, depth, width, width))
            {
                m_missing = true;
            }
        }

        void Retire(bool live)
        {
            for (auto id : m_parts)
            {
                if (id != kNone)
                {
                    m_scene->DestroyOwnedEntity(m_session, id);
                }
            }
            m_scene->SetEntityVisible(m_session, m_player, live);
            m_scene->SetEntityVisible(m_session, m_mill, true);
            *this = Cloudrail{};
        }

        Scene* m_scene = nullptr;
        Session m_session = Spark::InvalidTemplateSceneSession;
        Entity m_mill = kNone, m_player = kNone, m_camera = kNone, m_hud = kNone;
        Pose m_tower{};
        Run m_previous{};
        std::array<Entity, Count> m_parts{};
        std::array<bool, Count> m_visible{};
        Spark::Vec3 m_origin{};
        float m_flashStart = -1.f;
        bool m_west = false, m_missing = false, m_restoreDirection = false;
    };
} // namespace Windpost
