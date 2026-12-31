/**
 * @file SwitchyardRelay.h
 * @brief Optional presentation for Switchyard 09. All motion samples the live starter session.
 */
#pragma once

#include "SwitchyardCourt.h"
#include <Spark/ITemplateSceneService.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <numbers>
#include <string>
#include <string_view>
#include <system_error>

namespace Switchyard
{
    // Fractions are calculated by the owner of the underlying combat rules.
    struct Readout
    {
        float pilotHull, hunterHull, dashReady, strikeReady;
        float pilotFlash, hunterFlash;
        bool charged, canCollect, canHit, covered;
    };

    class Relay
    {
        using Service = Spark::ITemplateSceneService;
        using Session = Spark::TemplateSceneSessionId;
        using Id = Spark::TemplateEntityId;
        using Pose = Spark::TemplateTransform;
        static constexpr auto kInvalid = Spark::InvalidTemplateEntity;
        static constexpr auto kAtlas = "Assets/Textures/Switchyard/relay.png";
        static constexpr auto kPath = "Assets/Models/Switchyard/Relay/";
        static constexpr float kDeg = 180.f / std::numbers::pi_v<float>;
        static constexpr Pose kIdentity{0, 0, 0, 0, 0, 0, 1, 1, 1};

        enum Part : std::size_t
        {
            Kite,
            Razor,
            Port,
            Starboard,
            Bearing,
            Pursuit,
            Lock,
            Spool,
            Halo,
            Stream,
            Trail,
            PilotPulse,
            HunterPulse,
            West,
            East,
            North,
            South,
            Local,
            Rapid,
            Freight,
            PilotCard,
            HunterCard,
            Prompt,
            PilotHull,
            HunterHull,
            DashBar,
            StrikeBar,
            Count
        };

        struct Prop
        {
            const char* name;
            const char* mesh;
            float glow;
        };
        static constexpr std::array<Prop, PilotCard> kProps{{{"Kite Airframe", "kite_shell", .035f},
                                                             {"Razor Airframe", "razor_shell", .035f},
                                                             {"Razor Port Fan", "turbine", .16f},
                                                             {"Razor Starboard Fan", "turbine", .16f},
                                                             {"Kite Heading", "bearing", .12f},
                                                             {"Razor Signature", "pursuit", .20f},
                                                             {"Razor Lock", "fix", .46f},
                                                             {"Cell Beacon", "spool", .31f},
                                                             {"Kite Boost", "halo", .48f},
                                                             {"Kite Discharge", "stream", .58f},
                                                             {"Kite Wake", "dash", .60f},
                                                             {"Kite Impact", "pulse", .42f},
                                                             {"Razor Impact", "pulse", .42f},
                                                             {"West Guards", "combs", .04f},
                                                             {"East Guards", "combs", .04f},
                                                             {"North Guards", "combs", .04f},
                                                             {"South Guards", "combs", .04f},
                                                             {"Local Transformers", "rectifier", .035f},
                                                             {"Rapid Transformers", "rectifier", .035f},
                                                             {"Freight Transformers", "rectifier", .035f}}};
        static constexpr std::array<const char*, Count - PilotCard> kCards{
            "Kite Panel", "Razor Panel", "Relay Objective", "Kite Health", "Razor Health", "Kite Dash", "Razor Strike"};
        static constexpr std::array<const char*, 4> kBarriers{"Switchyard West Baffle", "Switchyard East Baffle",
                                                              "Switchyard North Baffle", "Switchyard South Baffle"};
        static constexpr std::array<const char*, 3> kLines{"Switchyard Local", "Switchyard Rapid",
                                                           "Switchyard Freight"};

        struct Car
        {
            Id id = kInvalid;
            Pose station{};
        };

        struct Segment
        {
            Point origin{}, delta{};
            float remaining = 0.f;
        };

        static constexpr float kPanelReserve = 84.f;
        static constexpr float kPromptRow = 56.f;
        static constexpr float kSingleRow = 710.f;
        static float DesignScale(float width, float height) { return std::min(width / 444.f, height / 720.f); }

      public:
        static float Reserve(float width, float height)
        {
            const float scale = DesignScale(width, height);
            if (!(scale > 0.f))
            {
                return 0.f;
            }
            return (kPanelReserve + (width / scale < kSingleRow ? kPromptRow : 0.f)) * scale;
        }

        bool Active() const { return m_scene != nullptr; }

        void Bind(Service& scene, Session session, Id pilot, Id hunter, Id cell, Id camera)
        {
            if (Active() || !Installed(scene.GetProjectRootUtf8(session)))
            {
                return;
            }

            Pose pedestal{};
            if (!scene.GetTransform(session, cell, pedestal))
            {
                return;
            }
            m_trainBindings.Begin(scene, session);
            m_scene = &scene;
            m_session = session;
            m_pilot = pilot;
            m_hunter = hunter;
            m_cell = cell;
            m_camera = camera;
            m_ids.fill(kInvalid);

            for (std::size_t i = 0; i < kProps.size(); ++i)
            {
                const auto& prop = kProps[i];
                const auto id =
                    scene.CreateMeshProp(session, prop.name, std::string(kPath) + prop.mesh + ".obj", kIdentity);
                m_ids[i] = id;
                if (id == kInvalid || !scene.SetEntityEmissive(session, id, prop.glow) ||
                    !scene.SetEntityVisible(session, id, false))
                {
                    Retire();
                    return;
                }
            }
            for (std::size_t i = PilotCard; i < Count; ++i)
            {
                const auto id =
                    scene.CreateHudSprite(session, kCards[i - PilotCard], kAtlas, {0, 0, 1, 1}, {1, 1, 1, 1});
                m_ids[i] = id;
                if (id == kInvalid ||
                    !scene.SetSpriteMetrics(session, id, 1024, 1024, 2.f, i < PilotHull ? 110 : 111) ||
                    !scene.SetEntityVisible(session, id, false))
                {
                    Retire();
                    return;
                }
            }
            RefreshLayout(pedestal.posY);
            if (!Active())
            {
                return;
            }
            for (std::size_t i = 0; i < kLines.size(); ++i)
            {
                auto& car = m_cars[i];
                const auto id = scene.FindEntity(session, kLines[i]);
                if (id != kInvalid && scene.HasMeshRenderer(session, id) &&
                    m_trainBindings.Read(id, car.station))
                {
                    car.id = id;
                }
            }
        }

        void RefreshLayout(float cellHeight)
        {
            if (!Active())
            {
                return;
            }
            m_beaconHeight = cellHeight - .07f;
            // Sample the actual authored blockers, including yaw and nonuniform scale.
            for (std::size_t i = 0; i < kBarriers.size(); ++i)
            {
                const auto id = m_scene->FindEntity(m_session, kBarriers[i]);
                Pose t{};
                if (!m_scene->GetTransform(m_session, id, t) || !m_scene->SetTransform(m_session, m_ids[West + i], t))
                {
                    Retire();
                    return;
                }
            }
        }

        void Resize(float width, float height)
        {
            if (width > 0.f && height > 0.f)
            {
                const float scale = DesignScale(width, height);
                m_width = width / scale;
                m_height = height / scale;
            }
        }

        void Reset()
        {
            m_time = 0.f;
            m_shot = {};
            m_dash = {};
        }

        void Advance(float seconds)
        {
            if (!Active())
            {
                return;
            }
            if (m_trainBindings.Poll())
            {
                for (auto& car : m_cars)
                {
                    if (car.id != kInvalid && !m_trainBindings.Read(car.id, car.station))
                    {
                        car.id = kInvalid;
                    }
                }
            }
            m_time += seconds;
            m_shot.remaining = std::max(0.f, m_shot.remaining - seconds);
            m_dash.remaining = std::max(0.f, m_dash.remaining - seconds);
        }

        // Keep the original endpoints. Subsequent movement must not drag a hit through cover.
        void Hit(Point origin, Point destination) { m_shot = {origin, destination - origin, .15f}; }
        void Dash(Point origin, Point destination) { m_dash = {origin, destination - origin, .21f}; }

        // Return false on partial attachment loss so the owner restores its three sprites
        // and the original Player and Enemy on the same update.
        bool Sync(const Readout& state, bool touring)
        {
            if (!Active())
            {
                return false;
            }
            if (touring)
            {
                for (std::size_t i = 0; i < Count; ++i)
                {
                    Show(i, false);
                }
                Park();
            }
            else
            {
                Pose pilot{}, hunter{}, cell{};
                if (!m_scene->GetTransform(m_session, m_pilot, pilot) ||
                    !m_scene->GetTransform(m_session, m_hunter, hunter) ||
                    !m_scene->GetTransform(m_session, m_cell, cell))
                {
                    Retire();
                    return false;
                }
                Actors(state, pilot, hunter, cell);
                Traffic();
                Instruments(state);
            }
            if (!m_valid)
            {
                Retire();
            }
            return Active();
        }

      private:
        static bool Installed(std::string_view utf8)
        {
            if (utf8.empty())
            {
                return false;
            }
            const std::filesystem::path root(std::u8string(utf8.begin(), utf8.end()));
            const auto present = [](const std::filesystem::path& file)
            {
                std::error_code ec;
                return std::filesystem::is_regular_file(file, ec) && std::filesystem::file_size(file, ec) > 0 && !ec;
            };
            if (!present(root / kAtlas))
            {
                return false;
            }
            for (const auto& prop : kProps)
            {
                auto file = root / kPath / prop.mesh;
                if (!present(file.replace_extension(".obj")) || !present(file.replace_extension(".mtl")))
                {
                    return false;
                }
            }
            return true;
        }

        void Show(std::size_t i, bool visible)
        {
            if (!m_scene->SetEntityVisible(m_session, m_ids[i], visible))
            {
                m_valid = false;
            }
        }

        void Put(std::size_t i, const Pose& t, bool visible = true)
        {
            if (visible && !m_scene->SetTransform(m_session, m_ids[i], t))
            {
                m_valid = false;
            }
            Show(i, visible);
        }

        void Glow(Part i, float amount)
        {
            if (!m_scene->SetEntityEmissive(m_session, m_ids[i], amount))
            {
                m_valid = false;
            }
        }

        void Line(Part part, const Segment& event, float height, float duration)
        {
            const float length = event.delta.Length();
            if (event.remaining <= 0.f || length < .001f)
            {
                Show(part, false);
                return;
            }
            const float width = std::sqrt(event.remaining / duration);
            const float angle = kDeg * std::atan2(event.delta.x, event.delta.z);
            Put(part, {event.origin.x, height, event.origin.z, 0, angle, 0, width, width, length});
        }

        void Pulse(Part part, const Pose& actor, float flash, Spark::TemplateColorRgba tint)
        {
            if (flash <= 0.f)
            {
                Show(part, false);
                return;
            }
            if (!m_scene->SetEntityColorTint(m_session, m_ids[part], tint))
            {
                m_valid = false;
            }
            const float size = .57f + .60f * (1.f - flash);
            Glow(part, .70f * flash);
            Put(part, {actor.posX, actor.posY + .54f, actor.posZ, 0, 35.f * flash, 0, size, 1, size});
        }


        void Actors(const Readout& state, Pose pilot, Pose hunter, const Pose& cell)
        {
            const bool alive = state.pilotHull > 0.f;
            const bool pursuing = state.hunterHull > 0.f;
            const float kiteScale = pilot.scaleX / 2.5f;
            const float razorScale = hunter.scaleX / 2.4f;
            const float pilotBase = pilot.posY;
            const float bob = .06f + .055f * std::sin(4.25f * m_time);

            Put(Bearing, {pilot.posX, pilot.posY, pilot.posZ, 0, pilot.rotY, 0, 1, 1, 1}, alive);
            Put(Pursuit, {hunter.posX, hunter.posY + .004f, hunter.posZ, 0, hunter.rotY, 0, 1, 1, 1}, pursuing);
            Put(Lock, {hunter.posX, hunter.posY + .032f, hunter.posZ, 0, 73.f * m_time, 0, 1, 1, 1}, state.canHit);
            Put(Spool, {cell.posX, m_beaconHeight, cell.posZ, 0, 62.f * m_time, 0, 1, 1, 1}, !state.charged);
            Glow(Spool, state.canCollect ? .55f : .31f);

            // The original meshes use different model units. Keep the scale authored for each actor.
            pilot.scaleX = kiteScale;
            pilot.scaleY /= 2.5f;
            pilot.scaleZ /= 2.5f;
            pilot.posY += (.04f + .025f * std::sin(4.f * m_time)) * pilot.scaleY;
            Put(Kite, pilot, alive);
            Glow(Kite, .035f + .69f * state.pilotFlash);
            Put(Halo,
                {pilot.posX, pilotBase + pilot.scaleY, pilot.posZ, 0, 73.f * m_time, 0, kiteScale, 1, pilot.scaleZ},
                state.charged && alive);

            hunter.scaleX = razorScale;
            hunter.scaleY /= 2.4f;
            hunter.scaleZ /= 2.4f;
            hunter.posY += bob * hunter.scaleY;
            Put(Razor, hunter, pursuing);
            Glow(Razor, (state.canHit ? .17f : .035f) + .68f * state.hunterFlash);
            const float sine = std::sin(hunter.rotY / kDeg), cosine = std::cos(hunter.rotY / kDeg);
            for (const auto part : {Port, Starboard})
            {
                const float side = part == Port ? -1.f : 1.f;
                const float x = side * .44f * razorScale, z = .04f * hunter.scaleZ;
                const float yaw = hunter.rotY + std::fmod(520.f * side * m_time, 360.f);
                Put(part,
                    {hunter.posX + x * cosine + z * sine, hunter.posY + 1.04f * hunter.scaleY,
                     hunter.posZ + z * cosine - x * sine, 0, yaw, 0, razorScale, hunter.scaleY, hunter.scaleZ},
                    pursuing);
            }

            Line(Stream, m_shot, pilotBase + .86f, .15f);
            Line(Trail, m_dash, pilotBase + .16f, .21f);
            Pulse(PilotPulse, pilot, state.pilotFlash, {1.f, .11f, .18f, 1.f});
            Pulse(HunterPulse, hunter, state.hunterFlash, {.55f, 1.f, .95f, 1.f});
        }

        void Traffic()
        {
            for (std::size_t i = West; i <= South; ++i)
            {
                Show(i, true);
            }
            constexpr std::array rates{.45f, -.51f, .36f};
            for (std::size_t i = 0; i < m_cars.size(); ++i)
            {
                auto& car = m_cars[i];
                if (car.id != kInvalid)
                {
                    auto pose = car.station;
                    pose.posZ += 7.f * std::sin(m_time * rates[i]);
                    if (m_trainBindings.Write(car.id, pose))
                    {
                        Put(Local + i, pose);
                        continue;
                    }
                    car.id = kInvalid;
                }
                Show(Local + i, false);
            }
        }

        void Park()
        {
            for (auto& car : m_cars)
            {
                if (car.id != kInvalid && !m_trainBindings.Write(car.id, car.station))
                {
                    car.id = kInvalid;
                }
            }
        }

        enum class PromptRow
        {
            Seek,
            Take,
            Pursue,
            Fire,
            Win,
            Retry,
            Flank
        };
        static PromptRow Objective(const Readout& s)
        {
            if (s.hunterHull <= 0.f)
            {
                return PromptRow::Win;
            }
            if (s.pilotHull <= 0.f)
            {
                return PromptRow::Retry;
            }
            if (s.canCollect)
            {
                return PromptRow::Take;
            }
            if (s.canHit)
            {
                return PromptRow::Fire;
            }
            if (s.covered)
            {
                return PromptRow::Flank;
            }
            return s.charged ? PromptRow::Pursue : PromptRow::Seek;
        }

        void Instruments(const Readout& s)
        {
            // The HUD shares the scene's vertical 58-degree lens. The source sheet has two texels
            // per design pixel. Cropping both the UV and the width in world space would square the ratio.
            constexpr float depth = .32f;
            const float unit = 2.f * depth * std::tan(29.f / kDeg) / m_height;
            const auto tile = [&](Part i, float u, float v, float w, float h, float x, float y)
            {
                if (w <= 0.f)
                {
                    Show(i, false);
                    return;
                }
                const Spark::TemplateSpriteUvRect uv{u / 512.f, v / 512.f, (u + w) / 512.f, (v + h) / 512.f};
                const float right = (x + w * .5f - m_width * .5f) * unit;
                const float up = (m_height * .5f - y - h * .5f) * unit;
                if (!m_scene->SetSpriteUvRect(m_session, m_ids[i], uv) ||
                    !m_scene->PlaceHudSprite(m_session, m_camera, m_ids[i], right, up, depth, unit, unit))
                {
                    m_valid = false;
                }
                Show(i, true);
            };
            const float left = 20.f, right = m_width - 216.f, top = m_height - kPanelReserve;
            tile(PilotCard, 8, 8, 196, 64, left, top);
            tile(HunterCard, 220, 8, 196, 64, right, top);
            tile(PilotHull, 8, 84, 170.f * s.pilotHull, 8, left + 13, top + 30);
            tile(HunterHull, 8, 102, 170.f * s.hunterHull, 8, right + 13, top + 30);
            tile(DashBar, 220, 84, 113.f * s.dashReady, 5, left + 70, top + 47);
            tile(StrikeBar, 220, 102, 113.f * s.strikeReady, 5, right + 70, top + 47);
            const float row = static_cast<float>(Objective(s));
            tile(Prompt, 8, 124.f + 52.f * row, 248, 44, (m_width - 248.f) * .5f,
                 top + (m_width >= kSingleRow ? 10.f : -kPromptRow));
        }

        void Retire()
        {
            Park();
            for (const auto id : m_ids)
            {
                if (id != kInvalid)
                {
                    m_scene->DestroyOwnedEntity(m_session, id);
                }
            }
            *this = Relay{};
        }

        Service* m_scene = nullptr;
        Session m_session = Spark::InvalidTemplateSceneSession;
        Id m_pilot = kInvalid, m_hunter = kInvalid, m_cell = kInvalid, m_camera = kInvalid;
        std::array<Id, Count> m_ids{};
        std::array<Car, 3> m_cars{};
        Spark::TemplateSceneBindings m_trainBindings;
        float m_width = 1280.f, m_height = 720.f;
        float m_time = 0.f, m_beaconHeight = 0.f;
        Segment m_shot, m_dash;
        bool m_valid = true;
    };
} // namespace Switchyard
