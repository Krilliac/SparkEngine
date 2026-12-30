/**
 * @file LanternPost.h
 * @brief Session-owned Lumenreach visitors, capture lights and camera instruments.
 */
#pragma once

#include "LumenreachCourt.h"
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

namespace Lumenreach
{
    // Read-only presentation inputs. The playable module owns all range checks and deadlines.
    struct PostState
    {
        float health, mana, botHull, captured, returnProgress;
        bool ember, playing, alive, protectedSpawn, inReach, sealing, secured, canStrike, nearBot;
    };

    class LanternPost
    {
        using Service = Spark::ITemplateSceneService;
        using Session = Spark::TemplateSceneSessionId;
        using Id = Spark::TemplateEntityId;
        using Pose = Spark::TemplateTransform;
        using Color = Spark::TemplateColorRgba;
        static constexpr Id kInvalid = Spark::InvalidTemplateEntity;
        static constexpr auto kFolder = "Assets/Models/Lumenreach/Post/";
        static constexpr auto kAtlas = "Assets/Textures/Lumenreach/post.png";
        static constexpr float kToDegrees = 180.f / std::numbers::pi_v<float>;
        static constexpr float kLetterSeconds = 1.8f;
        static constexpr float kReserve = 86.f;
        static constexpr float kSecondRow = 78.f;
        static constexpr float kSingleRow = 670.f;
        static constexpr Color kAmber{1.f, .65f, .22f, 1.f}, kAzure{.21f, .79f, 1.f, 1.f}, kEmber{1.f, .25f, .21f, 1.f};

        // Each visitor is a body, two hinged wings and a floor stamp.
        struct Asset
        {
            const char* label;
            const char* stem;
        };
        static constexpr std::array<Asset, 20> kParts{
            {{"Oriole", "oriole"},          {"Oriole Left", "left"},       {"Oriole Right", "right"},
             {"Oriole Stamp", "stamp"},     {"Thistle", "thistle"},        {"Thistle Left", "left"},
             {"Thistle Right", "right"},    {"Thistle Stamp", "stamp"},    {"Fen", "fen"},
             {"Fen Left", "left"},          {"Fen Right", "right"},        {"Fen Stamp", "stamp"},
             {"Guild Seal", "sigil"},       {"Strike Seal", "sigil"},      {"Guild Letter", "letter"},
             {"Seal Light I", "waylight"},  {"Seal Light II", "waylight"}, {"Seal Light III", "waylight"},
             {"Seal Light IV", "waylight"}, {"Seal Light V", "waylight"}}};
        enum Part : std::size_t
        {
            Guild = 12,
            Target,
            Letter,
            LightOne,
            Faction = kParts.size(),
            Beacon,
            Rival,
            Health,
            Mana,
            Meter,
            Hull,
            Prompt,
            ActionLabel,
            Count
        };
        static constexpr std::array<const char*, Count - Faction> kFields{
            "Guild Vitals",    "Beacon Panel",    "Training Panel", "Guild Health",   "Guild Mana",
            "Beacon Progress", "Training Health", "Beacon Prompt",  "Training Prompt"};

        static float Scale(float width, float height) { return std::min(width / 444.f, height / 720.f); }

        static bool Present(std::string_view utf8)
        {
            if (utf8.empty())
            {
                return false;
            }
            std::filesystem::path root(std::u8string(utf8.begin(), utf8.end()));
            const auto readable = [](const std::filesystem::path& file)
            {
                std::error_code ec;
                return std::filesystem::is_regular_file(file, ec) && std::filesystem::file_size(file, ec) > 0 && !ec;
            };
            if (!readable(root / kAtlas))
            {
                return false;
            }
            for (const auto& part : kParts)
            {
                auto file = root / kFolder / part.stem;
                if (!readable(file.replace_extension(".obj")) || !readable(file.replace_extension(".mtl")))
                {
                    return false;
                }
            }
            return true;
        }

      public:
        bool Active() const { return m_scene != nullptr; }

        void Bind(Service& scene, Session session, Id camera, Id player, Id bot, Id beacon)
        {
            if (Active())
            {
                return;
            }
            const auto market = scene.FindEntity(session, "Lumenreach Guild Market");
            Pose pose{};
            if (market == kInvalid || !scene.HasMeshRenderer(session, market) ||
                !scene.GetTransform(session, market, pose) || !Present(scene.GetProjectRootUtf8(session)))
            {
                return;
            }
            // The market and its collision hulls support translation on the ground plane.
            if (std::abs(pose.posY) > .001f || std::abs(pose.rotX) > .001f || std::abs(pose.rotY) > .001f ||
                std::abs(pose.rotZ) > .001f || std::abs(pose.scaleX - 2.2f) > .001f ||
                std::abs(pose.scaleY - 6.f) > .001f || std::abs(pose.scaleZ - 2.2f) > .001f)
            {
                return;
            }
            m_origin = {pose.posX + 8.f, pose.posZ - 16.f};
            m_session = session;
            m_camera = camera;
            m_player = player;
            m_bot = bot;
            m_beacon = beacon;
            m_scene = &scene;
            m_ids.fill(kInvalid);
            for (std::size_t i = 0; i < kParts.size(); ++i)
            {
                const auto& part = kParts[i];
                const auto id = scene.CreateMeshProp(session, part.label, std::string(kFolder) + part.stem + ".obj",
                                                     {0, 0, 0, 0, 0, 0, 1, 1, 1});
                m_ids[i] = id;
                if (id == kInvalid || !scene.SetEntityVisible(session, id, false))
                {
                    Retire();
                    return;
                }
            }
            for (std::size_t i = Faction; i < Count; ++i)
            {
                const auto id =
                    scene.CreateHudSprite(session, kFields[i - Faction], kAtlas, {0, 0, 1, 1}, {1, 1, 1, 1});
                m_ids[i] = id;
                if (id == kInvalid || !scene.SetSpriteMetrics(session, id, 1024, 1024, 2.f, i < Health ? 110 : 111) ||
                    !scene.SetEntityVisible(session, id, false))
                {
                    Retire();
                    return;
                }
            }
        }

        void Resize(float width, float height)
        {
            const float scale = Scale(width, height);
            if (scale > 0.f)
            {
                m_width = width / scale;
                m_height = height / scale;
            }
        }

        static float BottomInset(float width, float height)
        {
            const float scale = Scale(width, height);
            if (!(scale > 0.f))
            {
                return 0.f;
            }
            return (kReserve + (width / scale < kSingleRow ? kSecondRow : 0.f)) * scale;
        }

        void Reset()
        {
            m_time = 0.f;
            m_letter = 0.f;
            m_strike = 0.f;
        }
        void Posted() { m_letter = kLetterSeconds; }
        void Struck() { m_strike = .22f; }
        void Advance(float step, float elapsed)
        {
            // All oscillators are multiples of 0.05 radians per second.
            m_time = std::fmod(m_time + step, 40.f * std::numbers::pi_v<float>);
            m_letter = std::max(0.f, m_letter - elapsed);
            m_strike = std::max(0.f, m_strike - elapsed);
        }

        // A missing prop or sprite fails the whole optional set. Do not leave a stale display.
        bool Sync(const Court& court, const PostState& state, bool hide)
        {
            if (!Active())
            {
                return false;
            }
            if (hide)
            {
                for (std::size_t i = 0; i < Count; ++i)
                {
                    Visible(i, false);
                }
            }
            else
            {
                Pose player{}, bot{}, beacon{}, camera{};
                if (!m_scene->GetTransform(m_session, m_player, player) ||
                    !m_scene->GetTransform(m_session, m_bot, bot) ||
                    !m_scene->GetTransform(m_session, m_beacon, beacon) ||
                    !m_scene->GetTransform(m_session, m_camera, camera))
                {
                    Retire();
                    return false;
                }
                Visitors(court, state, player, bot, camera);
                Signals(state, player, bot, beacon);
                Instruments(state);
            }
            if (!m_ok)
            {
                Retire();
            }
            return Active();
        }

        void Retire()
        {
            if (Active())
            {
                for (const auto id : m_ids)
                {
                    if (id != kInvalid)
                    {
                        m_scene->DestroyOwnedEntity(m_session, id);
                    }
                }
            }
            *this = LanternPost{};
        }

      private:
        void Visible(std::size_t i, bool show)
        {
            if (!m_scene->SetEntityVisible(m_session, m_ids[i], show))
            {
                m_ok = false;
            }
        }
        void Put(std::size_t i, const Pose& pose, bool show = true)
        {
            if (show && !m_scene->SetTransform(m_session, m_ids[i], pose))
            {
                m_ok = false;
            }
            Visible(i, show);
        }
        void Illuminate(std::size_t i, Color color, float glow)
        {
            if (!m_scene->SetEntityColorTint(m_session, m_ids[i], color) ||
                !m_scene->SetEntityEmissive(m_session, m_ids[i], glow))
            {
                m_ok = false;
            }
        }
        static float Clearance(Point p, float y, const Pose& actor, const Pose& camera)
        {
            // Contract the visitor as it approaches an actor or the lens-to-actor sight line.
            const Point from{camera.posX, camera.posZ};
            const Point to{actor.posX, actor.posZ};
            const Point ray = to - from;
            const Point local = p - from;
            const float dy = actor.posY + .65f - camera.posY;
            const float t = std::clamp((local.x * ray.x + local.z * ray.z + (y - camera.posY) * dy) /
                                           std::max(.001f, ray.LengthSquared() + dy * dy),
                                       0.f, 1.f);
            const float dyToRay = y - (camera.posY + t * dy);
            const float d = std::min((to - p).LengthSquared(), (local - ray * t).LengthSquared() + dyToRay * dyToRay);
            return std::clamp((std::sqrt(d) - 1.25f) * 1.4f, 0.f, 1.f);
        }

        void Visitors(const Court& court, const PostState& state, const Pose& player, const Pose& bot,
                      const Pose& camera)
        {
            struct Route
            {
                Point centre, radius;
                float height, scale, rate, phase;
            };
            // Three non-intersecting loops through the broad approach to the stalls.
            constexpr std::array<Route, 3> routes{{{{-5.8f, -2.15f}, {1.18f, 1.46f}, 1.35f, 1.04f, .55f, -.5f},
                                                   {{5.85f, -1.8f}, {1.23f, 1.65f}, 1.05f, .95f, .45f, .41f},
                                                   {{0, -3.71f}, {1.75f, .82f}, 1.03f, .78f, .65f, .26f}}};
            for (std::size_t j = 0; j < routes.size(); ++j)
            {
                const auto& route = routes[j];
                const float a = m_time * route.rate + route.phase;
                const float wave = std::sin(3.2f * m_time + 4.f * route.phase);
                const auto p =
                    m_origin + route.centre + Point{route.radius.x * std::sin(a), route.radius.z * std::sin(2.f * a)};
                const float ground = court.Surface(p);
                const float y = ground + route.height + .13f * wave +
                                .33f * std::sin(m_letter * std::numbers::pi_v<float> / kLetterSeconds);
                float size = route.scale;
                if (state.alive)
                {
                    size = std::min(size, route.scale * Clearance(p, y, player, camera));
                }
                if (state.botHull > 0.f)
                {
                    size = std::min(size, route.scale * Clearance(p, y, bot, camera));
                }
                const std::size_t body = 4 * j;
                if (size < .08f || std::abs(p.x) > Court::limit || std::abs(p.z) > Court::limit ||
                    !court.Clear(p, p, 1.2f * size))
                {
                    for (std::size_t i = 0; i < 4; ++i)
                    {
                        Visible(body + i, false);
                    }
                    continue;
                }
                const float yaw = -.49f * std::cos(a) + (j == 0 ? -.17f : .17f);
                const float degrees = yaw * kToDegrees;
                Put(body, {p.x, y, p.z, 0, degrees, 0, size, size, size});
                const float flap = 12.f + 33.f * std::sin((9.f + static_cast<float>(j)) * m_time + route.phase);
                for (std::size_t i = 0; i < 2; ++i)
                {
                    const float side = (i == 0 ? -1.f : 1.f);
                    const float hub = .39f * size * side;
                    Put(body + 1 + i, {p.x + hub * std::cos(yaw), y, p.z - hub * std::sin(yaw), 0, degrees, side * flap,
                                       size, size, size});
                }
                const float width = size * (1.f - .08f * wave);
                Put(body + 3, {p.x, ground + .03f, p.z, 0, degrees, 0, width, 1, width});
            }
        }

        void Signals(const PostState& s, const Pose& player, const Pose& bot, const Pose& beacon)
        {
            if (s.playing)
            {
                const float radius = s.protectedSpawn ? .88f : .77f;
                Put(Guild, {player.posX, player.posY + .044f, player.posZ, 0, .65f * kToDegrees * m_time, 0, radius, 1,
                            radius});
                Illuminate(Guild, s.ember ? kEmber : kAzure, s.protectedSpawn ? .27f : .055f);
            }
            else
            {
                Visible(Guild, false);
            }
            if (s.botHull > 0.f && !s.secured && s.playing && (s.canStrike || m_strike > 0.f))
            {
                const float pulse = .71f + m_strike;
                Put(Target, {bot.posX, bot.posY + .058f, bot.posZ, 0, -.85f * kToDegrees * m_time, 0, pulse, 1, pulse});
                Illuminate(Target, m_strike > 0.f ? kAmber : kEmber, .13f + m_strike);
            }
            else
            {
                Visible(Target, false);
            }
            if (s.alive && m_letter > 0.f)
            {
                const float t = 1.f - m_letter / kLetterSeconds;
                const float scale = std::min(1.f, m_letter * 5.f);
                Put(Letter, {player.posX, player.posY + player.scaleY * 1.12f + .25f + t * .66f, player.posZ, 0, 0,
                             9.f * std::sin(12.f * t), scale, scale, scale});
            }
            else
            {
                Visible(Letter, false);
            }
            // Each completed second lights a lamp. A partial capture scales the next one.
            for (std::size_t i = 0; i < 5; ++i)
            {
                const float n = static_cast<float>(i);
                const float fill = std::clamp(5.f * s.captured - n, 0.f, 1.f);
                if (fill < .025f)
                {
                    Visible(LightOne + i, false);
                    continue;
                }
                const float u = n - 2.f;
                const float rise = s.secured ? .55f : 0.f;
                const float y =
                    beacon.posY + std::abs(beacon.scaleY) * 3.12f + rise + .11f * std::sin(m_time * 3.f + n);
                const float size = .44f + .56f * fill;
                const float x = beacon.posX + .163f * u * std::abs(beacon.scaleX);
                const float z = beacon.posZ - (.37f - .033f * u * u) * std::abs(beacon.scaleZ);
                Put(LightOne + i, {x, y, z, 0, .45f * kToDegrees * m_time + 72.f * n, 0, size, size, size});
                Illuminate(LightOne + i, {1, 1, 1, 1}, .07f + .17f * fill + .03f * std::sin(m_time * 4.f + n));
            }
        }

        enum class Goal
        {
            Approach,
            Hold,
            Channel,
            Won,
            Respawn,
            Start
        };
        enum class Caption
        {
            Strike,
            Range,
            BotReturn,
            Won,
            Respawn,
            Posted,
            Chat,
            Cover
        };
        static Goal Objective(const PostState& s)
        {
            if (!s.alive)
            {
                return Goal::Respawn;
            }
            if (!s.playing)
            {
                return Goal::Start;
            }
            if (s.secured)
            {
                return Goal::Won;
            }
            if (!s.inReach)
            {
                return Goal::Approach;
            }
            return s.sealing ? Goal::Channel : Goal::Hold;
        }

        Caption Message(const PostState& s) const
        {
            if (!s.alive)
            {
                return Caption::Respawn;
            }
            if (m_letter > 0.f)
            {
                return Caption::Posted;
            }
            if (s.secured)
            {
                return Caption::Won;
            }
            if (s.botHull <= 0.f)
            {
                return Caption::BotReturn;
            }
            if (s.canStrike)
            {
                return Caption::Strike;
            }
            if (s.nearBot)
            {
                return Caption::Cover;
            }
            return s.botHull < 1.f ? Caption::Range : Caption::Chat;
        }

        void Instruments(const PostState& s)
        {
            // The bundled camera is 58 degrees vertically. The sheet uses two texels per design pixel.
            constexpr float depth = .32f;
            const float unit = 2.f * depth * std::tan(29.f / kToDegrees) / m_height;
            const auto tile = [&](Part i, float u, float v, float w, float h, float x, float y)
            {
                if (w <= 0.f)
                {
                    Visible(i, false);
                    return;
                }
                const Spark::TemplateSpriteUvRect uv{u / 512.f, v / 512.f, (u + w) / 512.f, (v + h) / 512.f};
                const float right = (x + .5f * (w - m_width)) * unit;
                const float up = (.5f * (m_height - h) - y) * unit;
                if (!m_scene->SetSpriteUvRect(m_session, m_ids[i], uv) ||
                    !m_scene->PlaceHudSprite(m_session, m_camera, m_ids[i], right, up, depth, unit, unit))
                {
                    m_ok = false;
                }
                Visible(i, true);
            };
            const float left = 18.f, right = m_width - 214.f, mid = (m_width - 210.f) * .5f, top = m_height - kReserve;
            const float centerTop = top - (m_width < kSingleRow ? kSecondRow : 0.f);
            tile(Faction, s.ember ? 216.f : 8.f, 8, 196, 68, left, top);
            tile(Beacon, 8, 160, 210, 68, mid, centerTop);
            tile(Rival, 8, 84, 196, 68, right, top);
            tile(Health, 232, 240, 100.f * s.health, 7, left + 83, top + 33);
            tile(Mana, 232, 255, 100.f * s.mana, 7, left + 83, top + 47);
            tile(Meter, 232, s.ember ? 285.f : 315.f, 170.f * s.captured, 7, mid + 20, centerTop + 49);
            const bool botReturning = s.botHull <= 0.f && !s.secured;
            tile(Hull, 232, botReturning ? 300.f : 270.f, 162.f * (botReturning ? s.returnProgress : s.botHull), 7,
                 right + 17, top + 33);
            tile(Prompt, 8, 242.f + 23.f * static_cast<float>(Objective(s)), 190, 14, mid + 10, centerTop + 29);
            tile(ActionLabel, 224, 86.f + 18.f * static_cast<float>(Message(s)), 168, 11, right + 14, top + 46);
        }

        Service* m_scene = nullptr;
        Session m_session = Spark::InvalidTemplateSceneSession;
        Id m_camera = kInvalid, m_player = kInvalid, m_bot = kInvalid, m_beacon = kInvalid;
        std::array<Id, Count> m_ids{};
        Point m_origin{};
        float m_width = 1280.f, m_height = 720.f;
        float m_time = 0.f, m_letter = 0.f, m_strike = 0.f;
        bool m_ok = true;
    };
} // namespace Lumenreach
