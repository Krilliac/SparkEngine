/**
 * @file Applebell.h
 * @brief A presentation layer for Ciderwake's harvest fair. The village owns every game rule.
 */
#pragma once

#include <Spark/ITemplateSceneService.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <iterator>
#include <numbers>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace Ciderwake
{
    enum class Goal
    {
        Elder,
        Relic,
        Warden,
        Return,
        Fair
    };

    struct FairState
    {
        Goal goal;
        float health, stamina, enemyHealth, retaliation;
        bool speaking, ready, hasRelic, defeatedWarden, onDisk, inMemory;
    };

    class Applebell
    {
        using Service = Spark::ITemplateSceneService;
        using Session = Spark::TemplateSceneSessionId;
        using Id = Spark::TemplateEntityId;
        using Pose = Spark::TemplateTransform;
        using Color = Spark::TemplateColorRgba;
        static constexpr auto invalid = Spark::InvalidTemplateEntity;
        static constexpr auto folder = "Assets/Models/Ciderwake/Fair/";
        static constexpr auto sheet = "Assets/Textures/Ciderwake/applebell.png";
        static constexpr float pi = std::numbers::pi_v<float>;
        static constexpr float rad = pi / 180.f;
        static constexpr Pose identity{0, 0, 0, 0, 0, 0, 1, 1, 1};

        enum Actor : std::size_t
        {
            Hero,
            Elder,
            Warden,
            Merchant,
            Relic,
            Inn,
            Bakery,
            Actors
        };

        struct Anchor
        {
            const char* name;
            float scale;
        };

        enum Part : std::size_t
        {
            Coat,
            Cap,
            Cape,
            Shadow,
            Blade,
            Buckler,
            LeftBoot,
            RightBoot,
            LeftLeg,
            RightLeg,
            Charm,
            Robe,
            Thorn,
            Greeting,
            Armour,
            Gauntlet,
            Hammer,
            Apron,
            Boater,
            Apple,
            Dais,
            Star,
            WestBell,
            WestChime,
            EastBell,
            EastChime,
            Finial,
            Bearing,
            Seal,
            Impact,
            SparkA,
            SparkB,
            SparkC,
            SparkD,
            SparkE,
            Vitals,
            Journal,
            Health,
            Stamina,
            Save,
            Title,
            Instruction,
            Boss,
            Count
        };

        struct Piece
        {
            const char* name;
            const char* asset;
        };

        static constexpr Anchor anchors[] = {
            {"Hero", 1.55f},     {"Village Elder", 1.45f}, {"Training Warden", 1.55f}, {"Village Merchant", 1.25f},
            {"Lost Relic", .9f}, {"Ciderwake Inn", 1.f},   {"Ciderwake Bakery", 1.f}};
        static constexpr Piece pieces[] = {{"Pip Doublet", "pip"},
                                           {"Pip Jay Cap", "cap"},
                                           {"Pip Mantle", "cape"},
                                           {"Pip Contact", "contact"},
                                           {"Pip Sword", "blade"},
                                           {"Pip Buckler", "buckler"},
                                           {"Pip Left Boot", "left_boot"},
                                           {"Pip Right Boot", "right_boot"},
                                           {"Pip Left Leg", "left_leg"},
                                           {"Pip Right Leg", "right_leg"},
                                           {"Pip Star", "star"},
                                           {"Thorn Robe", "elder"},
                                           {"Thorn Hat", "thorn"},
                                           {"Thorn Greeting", "greeting"},
                                           {"Warden Cuirass", "warden"},
                                           {"Warden Gauntlet", "gauntlet"},
                                           {"Warden Hammer", "mallet"},
                                           {"Trader Apron", "factor"},
                                           {"Trader Boater", "boater"},
                                           {"Trader Windfall", "windfall"},
                                           {"Star Reliquary", "cider_star"},
                                           {"Harvest Star", "star"},
                                           {"Orchard Bell", "bell"},
                                           {"Orchard Chime", "bell"},
                                           {"Spice Bell", "bell"},
                                           {"Spice Chime", "bell"},
                                           {"Applebell Pin", "finial"},
                                           {"Harvest Compass", "needle"},
                                           {"Oath Seal", "pulse"},
                                           {"Pip Impact", "pulse"},
                                           {"Harvest Spark A", "star"},
                                           {"Harvest Spark B", "star"},
                                           {"Harvest Spark C", "star"},
                                           {"Harvest Spark D", "star"},
                                           {"Harvest Spark E", "star"}};
        static constexpr const char* panels[] = {"Pip Portrait", "Fair Journal", "Pip Health",  "Pip Stamina",
                                                 "Fair Save",    "Fair Chapter", "Fair Action", "Warden Health"};
        static_assert(std::size(anchors) == Actors && std::size(pieces) == Vitals &&
                      std::size(panels) + Vitals == Count);

      public:
        bool Active() const { return m_scene != nullptr; }

        void Bind(Service& scene, Session session, Id camera, Id icon)
        {
            // The renamed hearth light opts the stock village in. Earlier projects keep their cast.
            if (Active() || !scene.HasLight(session, scene.FindEntity(session, "Applebell Hearth")) ||
                !scene.HasCamera(session, camera) || icon == invalid || !Installed(scene.GetProjectRootUtf8(session)))
            {
                return;
            }

            m_scene = &scene;
            m_session = session;
            m_camera = camera;
            m_icon = icon;
            m_parts.fill(invalid);
            for (std::size_t i = 0; i < Actors; ++i)
            {
                m_roots[i] = scene.FindEntity(session, anchors[i].name);
            }

            if (!ReadAnchors())
            {
                Retire();
                return;
            }
            for (std::size_t i = 0; i < Count; ++i)
            {
                auto& id = m_parts[i];
                if (i < Vitals)
                {
                    const auto& p = pieces[i];
                    id = scene.CreateMeshProp(session, p.name, std::string(folder) + p.asset + ".obj", identity);
                }
                else
                {
                    id = scene.CreateHudSprite(session, panels[i - Vitals], sheet, {0, 0, 1, 1}, {1, 1, 1, 1});
                }
                if (id == invalid || !scene.SetEntityVisible(session, id, false) ||
                    (i >= Vitals && !scene.SetSpriteMetrics(session, id, 1024, 1024, 2.f, i < Health ? 94 : 96)))
                {
                    Retire();
                    return;
                }
            }
            Reset(m_pose[Hero].posX, m_pose[Hero].posZ);
        }

        void Resize(float width, float height)
        {
            if (width > 0.f && height > 0.f)
            {
                const float scale = std::min(width / 300.f, height / 720.f);
                m_width = width / scale;
                m_height = height / scale;
            }
        }

        float HudInset(float height) const { return (Stacked() ? 188.f : 98.f) * height / m_height; }

        void Reset(float x, float z)
        {
            m_lastX = x;
            m_lastZ = z;
            m_phase = .25f;
            m_toss = m_time = m_stride = m_swing = m_strike = m_hit = m_reward = m_lift = m_bloom = 0.f;
        }

        void Advance(float dt, bool speaking)
        {
            // The sines use whole multiples of 0.5 radians per second. The fruit has its own two-beat cycle.
            m_time = std::fmod(m_time + dt, 12.f * pi);
            m_toss = std::fmod(m_toss + dt * 1.25f, 2.f);
            if (!speaking)
            {
                m_reward = std::max(0.f, m_reward - dt);
            }
            m_swing = std::max(0.f, m_swing - dt / .37f);
            m_strike = std::max(0.f, m_strike - dt / .42f);
            m_hit = std::max(0.f, m_hit - dt / .36f);
            m_lift = std::max(0.f, m_lift - dt / .64f);
            // The journal holds its reward line through dialogue. The celebration plays just once.
            m_bloom = std::max(0.f, m_bloom - dt / 1.35f);
        }

        void Collect()
        {
            m_launch = FloatingStar();
            m_lift = 1.f;
        }

        void Reward()
        {
            m_reward = 4.f;
            m_bloom = 1.f;
        }
        void Swing() { m_swing = 1.f; }
        void Strike() { m_strike = 1.f; }
        void Hit() { m_hit = 1.f; }

        // Return false after an interrupted installation or a lost attachment. The caller then
        // re-enables the original scene actors and their original HUD with current quest flags.
        bool Sync(const FairState& state, float dt, bool touring)
        {
            if (!Active())
            {
                return false;
            }
            m_valid = ReadAnchors();
            if (m_valid && touring)
            {
                for (std::size_t i = 0; i < Count; ++i)
                {
                    Show(i, false);
                }
            }
            else if (m_valid)
            {
                Knight(state, dt);
                Market(state);
                Combat(state);
                Sparks(state);
                Objective(state);
                Cards(state);
            }
            if (!m_valid)
            {
                Retire();
                return false;
            }
            return true;
        }

      private:
        static bool Installed(std::string_view rootName)
        {
            if (rootName.empty())
            {
                return false;
            }
            namespace fs = std::filesystem;
            const fs::path root(std::u8string(rootName.begin(), rootName.end()));
            const auto present = [](const fs::path& file)
            {
                std::error_code ec;
                return fs::is_regular_file(file, ec) && !ec && fs::file_size(file, ec) > 0 && !ec;
            };
            if (!present(root / sheet) || !present(root / "Assets/rpg_runtime_sheet.png"))
            {
                return false;
            }
            for (const auto& piece : pieces)
            {
                const auto path = root / folder / piece.asset;
                if (!present(fs::path(path).replace_extension(".obj")) ||
                    !present(fs::path(path).replace_extension(".mtl")))
                {
                    return false;
                }
            }
            return true;
        }

        bool ReadAnchors()
        {
            for (std::size_t i = 0; i < Actors; ++i)
            {
                auto& t = m_pose[i];
                const float size = anchors[i].scale;
                if (!m_scene->HasMeshRenderer(m_session, m_roots[i]) ||
                    !m_scene->GetTransform(m_session, m_roots[i], t) || std::abs(t.rotX) > .001f ||
                    std::abs(t.rotZ) > .001f || std::abs(t.scaleX - size) > .001f ||
                    std::abs(t.scaleY - size) > .001f || std::abs(t.scaleZ - size) > .001f)
                {
                    return false;
                }
                // The authoring script has already restored Blender's metre units.
                t.scaleX = t.scaleY = t.scaleZ = 1.f;
            }
            return true;
        }

        void Retire()
        {
            for (const auto id : m_parts)
            {
                if (id != invalid)
                {
                    m_scene->DestroyOwnedEntity(m_session, id);
                }
            }
            *this = Applebell{};
        }

        void Show(std::size_t part, bool visible)
        {
            if (!m_scene->SetEntityVisible(m_session, m_parts[part], visible))
            {
                m_valid = false;
            }
        }

        void Put(Part part, const Pose& pose, bool visible = true, float glow = 0.f)
        {
            if (!m_scene->SetTransform(m_session, m_parts[part], pose) ||
                !m_scene->SetEntityEmissive(m_session, m_parts[part], glow))
            {
                m_valid = false;
            }
            Show(part, visible);
        }

        void Tint(Part part, Color tint)
        {
            if (!m_scene->SetEntityColorTint(m_session, m_parts[part], tint))
            {
                m_valid = false;
            }
        }

        static Pose Socket(Pose root, float x, float y, float z, float pitch = 0.f, float yaw = 0.f, float roll = 0.f)
        {
            const float cosine = std::cos(root.rotY * rad), sine = std::sin(root.rotY * rad);
            root.posX += x * cosine + z * sine;
            root.posZ += z * cosine - x * sine;
            root.posY += y;
            root.rotX = pitch;
            root.rotY += yaw;
            root.rotZ = roll;
            return root;
        }

        static float Face(const Pose& from, const Pose& to)
        {
            return std::atan2(to.posX - from.posX, to.posZ - from.posZ) / rad;
        }

        static float LookAt(const Pose& base, const Pose& target, float limit)
        {
            return std::clamp(std::remainder(Face(base, target) - base.rotY, 360.f), -limit, limit);
        }

        void Foot(const Pose& base, float side, float bounce)
        {
            // A planted foot travels backwards exactly as far as the controller advances.
            // During recovery the sole lifts and the trouser leg spans ankle to moving hip.
            const bool left = side < 0.f;
            const float phase = std::fmod(m_phase + (left ? 0.f : .5f), 1.f);
            const float u = std::max(0.f, phase * 2.f - 1.f);
            const float travel = phase <= .5f ? .25f - phase : -.25f + .5f * u * u * (3.f - 2.f * u);
            const float z = side * .057f + travel * strideLength * m_stride;
            const float lift = .15f * std::sin(pi * u) * m_stride;
            Put(left ? LeftBoot : RightBoot, Socket(base, side * .146f, lift, z));
            const float dy = .548f + bounce - lift;
            const float dz = .015f - z;
            auto leg = Socket(base, side * .146f, .175f + lift, z, std::atan2(dz, dy) / rad);
            leg.scaleY = std::hypot(dy, dz) / std::hypot(.548f, .015f - side * .057f);
            Put(left ? LeftLeg : RightLeg, leg);
        }

        void Knight(const FairState& s, float dt)
        {
            if (s.health <= 0.f)
            {
                for (std::size_t i = Coat; i <= Charm; ++i)
                {
                    Show(i, false);
                }
                return;
            }
            auto base = m_pose[Hero];
            if (dt > 0.f)
            {
                const float moved = std::hypot(base.posX - m_lastX, base.posZ - m_lastZ);
                m_phase = std::fmod(m_phase + moved / strideLength, 1.f);
                m_stride = moved > .0001f ? 1.f : std::max(0.f, m_stride - 8.f * dt);
                m_lastX = base.posX;
                m_lastZ = base.posZ;
            }
            if (m_swing > 0.f)
            {
                base.rotY = Face(base, m_pose[Warden]);
            }
            else if (s.speaking)
            {
                base.rotY = Face(base, m_pose[Elder]);
            }
            const float wave = std::sin(2.f * pi * m_phase) * m_stride;
            // Pip follows Thorn's raised hand with a glance. The feet stay planted and control yaw is untouched.
            const float idle = s.speaking || m_swing > 0.f ? 0.f : 1.f - m_stride;
            const float glance = s.goal == Goal::Elder || s.goal == Goal::Return
                                     ? LookAt(base, m_pose[Elder], 32.f) * (.5f + .5f * std::sin(3.f * m_time))
                                     : 9.f * std::sin(2.f * m_time);
            const float breath = std::sin(3.f * m_time);
            const float bob = .044f * wave * wave + (.008f + .009f * idle) * (1.f + breath);
            const float cut = std::sin(1.95f * m_swing);
            Put(Shadow, base);
            Foot(base, -1.f, bob);
            Foot(base, 1.f, bob);
            base.posY += bob;
            Put(Coat, base, true, .58f * m_hit);
            Put(Cap, Socket(base, 0, 1.292f, 0, 3.f * wave + 5.f * cut - 5.f * idle * breath, idle * glance,
                            6.f * m_hit + .12f * idle * glance));
            const float tilt = 7.f + 24.f * m_stride + 5.f * std::sin(4.f * m_time);
            const auto cape = Socket(base, 0, 1.19f, -.12f, tilt);
            Put(Cape, cape);
            if (s.hasRelic && s.goal != Goal::Fair)
            {
                // Arc from the pedestal into the moving mount on the back of the mantle.
                const float c = std::cos(tilt * rad), q = std::sin(tilt * rad);
                auto gem = Socket(cape, 0, -.386f * c + .307f * q, -.386f * q - .307f * c, tilt);
                const float f = m_lift * m_lift * (3.f - 2.f * m_lift);
                gem.posX += f * (m_launch.posX - gem.posX);
                gem.posY += f * (m_launch.posY - gem.posY) + 4.8f * m_lift * (1.f - m_lift);
                gem.posZ += f * (m_launch.posZ - gem.posZ);
                gem.scaleX = gem.scaleY = gem.scaleZ = .28f + .72f * f;
                gem.rotY += 360.f * m_lift;
                m_charm = gem;
                Put(Charm, gem, true, .32f + .37f * m_lift);
            }
            else
            {
                Show(Charm, false);
            }
            const float guard = idle * std::sin(3.f * m_time - .6f);
            const float sweep = (48.f * m_swing - 69.f) * cut;
            Put(Blade, Socket(base, .319f, 1.099f, 0, -8.f - 11.f * wave - 88.f * cut - 5.f * guard, sweep, 8.f * cut),
                true, .38f * cut);
            Put(Buckler, Socket(base, -.319f, 1.099f, 0, -4.f + 10.f * wave - 16.f * m_hit - 9.f * guard));
        }


        void Market(const FairState& s)
        {
            const auto& hero = m_pose[Hero];
            const auto& elder = m_pose[Elder];
            const auto& trader = m_pose[Merchant];
            const float distance = std::hypot(hero.posX - elder.posX, hero.posZ - elder.posZ);
            const float turn = distance < 4.f && s.health > 0.f ? LookAt(elder, hero, 54.f) : 0.f;
            const float nod = s.speaking ? 9.f + 7.f * std::sin(9.f * m_time) : 2.f * std::sin(2.f * m_time);
            const float welcome = s.speaking ? 1.f : .5f + .5f * std::cos(3.f * m_time);
            const float wave = s.speaking ? 0.f : 15.f * welcome * std::sin(10.f * m_time);
            Put(Robe, elder);
            Put(Thorn, Socket(elder, 0, 1.046f, 0, nod, turn));
            Put(Greeting, Socket(elder, -.196f, .941f, 0, -18.f * welcome, 0, -46.f * welcome - wave));

            // One windfall thrown palm to palm. The merchant follows its ballistic arc.
            const float t = m_toss < 1.f ? m_toss : 2.f - m_toss;
            const float lift = 4.f * t * (1.f - t);
            Put(Apron, trader);
            Put(Boater, Socket(trader, 0, 1.046f, 0, 12.f - 31.f * lift, 34.f * (2.f * t - 1.f)));
            Put(Apple, Socket(trader, (2.f * t - 1.f) * .443f, .963f + .868f * lift, .217f + .21f * lift, 0, 360.f * t),
                true, .12f);

            // The sockets are local to the imported booth valances, including their owners' yaw.
            const auto bells = [&](Actor owner, float x, float z, Part first, Part second)
            {
                // A breeze crosses the market from the orchard. The downwind bell answers a beat later.
                const float phase = 3.5f * m_time + (owner == Inn ? 0.f : -1.4f);
                const float drift = 5.f * std::cos(2.f * m_time);
                const float gust = 14.f * std::sin(phase) + drift;
                const float echo = 12.f * std::sin(phase - .72f) + drift;
                Put(first, Socket(m_pose[owner], x - 1.12f, 1.682f, z, 0, 0, gust), true, .24f);
                Put(second, Socket(m_pose[owner], x + 1.12f, 1.682f, z, 0, 0, echo), true, .24f);
            };
            bells(Inn, -3.251f, -2.239f, WestBell, WestChime);
            bells(Bakery, -3.097f, 3.123f, EastBell, EastChime);

            auto foot = m_pose[Relic];
            foot.posY -= .12f;
            Put(Dais, foot, !s.hasRelic);
            Put(Star, FloatingStar(), !s.hasRelic, s.goal == Goal::Relic ? .43f : .12f);
        }

        void Combat(const FairState& s)
        {
            auto rival = m_pose[Warden];
            // Yaw the whole guard around the planted stance so the glove never leaves its socket.
            const float recoil = m_swing * std::sin(5.f * m_swing);
            rival.rotY += 19.f * recoil;
            const bool live = !s.defeatedWarden;
            const float blow = std::sin(m_strike * 1.85f);
            // The held hammer follows the glove first. Only then does the shaft rotate about the grip.
            const float windup = s.goal == Goal::Warden && s.ready && !s.speaking && s.health > 0.f
                                     ? std::clamp(1.f - s.retaliation * 3.5f, 0.f, 1.f)
                                     : 0.f;
            const float drill =
                s.goal == Goal::Elder || s.goal == Goal::Relic ? .5f + .5f * std::sin(2.5f * m_time - .8f) : 0.f;
            const float arm = -48.f * blow - 16.f * windup - 28.f * drill;
            const float dy = -.409f, dz = .296f;
            const float y = 1.197f + dy * std::cos(arm * rad) - dz * std::sin(arm * rad);
            const float z = dy * std::sin(arm * rad) + dz * std::cos(arm * rad);
            Put(Armour, rival, live, .61f * m_swing);
            Put(Gauntlet, Socket(rival, .323f, 1.197f, 0, arm), live);
            Put(Hammer, Socket(rival, .521f, y, z, 75.f * blow - 23.f * windup - 18.f * drill), live, .58f * windup);
            auto impact = m_pose[Hero];
            impact.posY += .032f;
            impact.scaleX = impact.scaleZ = 1.04f - .57f * m_hit;
            impact.rotY = 96.f * m_hit;
            Tint(Impact, {1.f, .12f, .16f, 1.f});
            Put(Impact, impact, m_hit > 0.f && s.health > 0.f, .4f * m_hit);
        }

        Pose FloatingStar() const
        {
            return Socket(m_pose[Relic], 0, .644f + .053f * std::sin(3.f * m_time), 0, 0,
                          36.f * std::sin(2.f * m_time));
        }

        void Sparks(const FairState& s)
        {
            // Five facets of the same star. Reuse their session entities for every beat of the quest.
            const bool prize = m_bloom > 0.f;
            const bool hit = !prize && m_swing > 0.f;
            const bool lifting = s.hasRelic && m_lift > 0.f && s.goal != Goal::Fair;
            if (s.health <= 0.f || (s.hasRelic && !lifting && !hit && !prize))
            {
                for (std::size_t i = SparkA; i <= SparkE; ++i)
                {
                    Show(i, false);
                }
                return;
            }

            float life = 1.f;
            Pose center{};
            if (prize)
            {
                center = m_pose[Hero];
                life = m_bloom;
            }
            else if (hit)
            {
                center = m_pose[Warden];
                life = m_swing;
            }
            else
            {
                center = lifting ? m_charm : FloatingStar();
                life = lifting ? m_lift : 1.f;
            }
            const float age = 1.f - life;
            constexpr std::size_t facets = SparkE - SparkA + 1;
            for (std::size_t i = 0; i < facets; ++i)
            {
                const auto part = static_cast<Part>(SparkA + i);
                const float phase = static_cast<float>(i) * (2.f * pi / static_cast<float>(facets));
                auto p = center;
                if (hit)
                {
                    // A struck guard sheds splinters in a short ballistic fan, even on the finishing hit.
                    const float reach = .46f + (s.defeatedWarden ? 1.12f : .72f) * age;
                    p.posX += reach * std::cos(phase);
                    p.posY += 1.15f + .18f * std::sin(phase) + age * (1.8f + .67f * std::cos(phase) - 2.4f * age);
                    p.posZ += reach * std::sin(phase) - .32f;
                }
                else if (prize)
                {
                    const float angle = phase + 6.f * age;
                    const float radius = .48f + .48f * std::sin(pi * age);
                    p.posX += radius * std::cos(angle);
                    p.posY += .67f + 2.1f * age + .2f * std::sin(phase);
                    p.posZ += radius * std::sin(angle);
                }
                else
                {
                    // An inclined orbit contracts onto the moving cloak clasp during the pickup arc.
                    const float angle = phase + 3.5f * m_time + 5.f * age;
                    p.posX += .64f * life * std::cos(angle);
                    p.posY += .37f * life * std::sin(angle);
                    p.posZ += .46f * life * std::sin(angle);
                }
                p.rotY = 0.f;
                p.rotZ = (phase + 4.f * m_time) / rad;
                p.scaleX = p.scaleY = p.scaleZ = (hit || prize ? .32f : .19f) * std::sqrt(life);
                Tint(part, prize ? Color{1.f, .69f, .08f, 1.f} : Color{.67f, 1.f, 1.f, 1.f});
                Put(part, p, true, (.54f + .19f * std::sin(phase + 6.f * m_time)) * life);
            }
        }

        void Objective(const FairState& s)
        {
            const bool combat = s.goal == Goal::Warden;
            const bool relic = s.goal == Goal::Relic;
            const auto& actor = m_pose[combat ? Warden : (relic ? Relic : Elder)];
            auto pin = actor;
            pin.posY += (combat ? 2.64f : (relic ? 1.74f : 2.54f)) + .08f * std::sin(4.f * m_time);
            pin.rotY = 11.f * std::sin(2.f * m_time);
            const bool guide = s.health > 0.f && !s.speaking && s.goal != Goal::Fair;
            Put(Finial, pin, guide, s.ready ? .48f : .11f);

            auto needle = m_pose[Hero];
            needle.rotY = Face(needle, actor);
            needle.posY += .022f;
            Put(Bearing, needle, guide && !s.ready, .28f);
            auto ring = actor;
            ring.posY += relic ? -.101f : .019f;
            ring.rotY = .5f * m_time / rad;
            ring.scaleX = ring.scaleZ = combat ? .68f + .23f * s.retaliation : (relic ? .56f : .79f);
            Tint(Seal, combat ? Color{1.f, .22f, .18f, 1.f} : Color{.16f, 1.f, .8f, 1.f});
            Put(Seal, ring, guide && s.ready, .33f);
        }

        enum class Heading
        {
            Thorn,
            Star,
            Warden,
            Home,
            Restored,
            Down,
            Bring,
            Fight,
            Thanks
        };
        enum class Action
        {
            Find,
            Talk,
            Search,
            Take,
            Reach,
            Strike,
            Claim,
            Explore,
            Close,
            Respawn,
            Reward
        };

        std::pair<Heading, Action> Prompt(const FairState& s) const
        {
            if (s.health <= 0.f)
            {
                return {Heading::Down, Action::Respawn};
            }
            if (s.speaking)
            {
                const auto line = s.goal == Goal::Relic    ? Heading::Bring
                                  : s.goal == Goal::Warden ? Heading::Fight
                                                           : Heading::Thanks;
                return {line, Action::Close};
            }
            switch (s.goal)
            {
            case Goal::Elder:
                return {Heading::Thorn, s.ready ? Action::Talk : Action::Find};
            case Goal::Relic:
                return {Heading::Star, s.ready ? Action::Take : Action::Search};
            case Goal::Warden:
                return {Heading::Warden, s.ready ? Action::Strike : Action::Reach};
            case Goal::Return:
                return {Heading::Home, s.ready ? Action::Claim : Action::Find};
            case Goal::Fair:
                return {Heading::Restored, m_reward > 0.f ? Action::Reward : Action::Explore};
            }
            return {Heading::Thorn, Action::Find};
        }

        bool Stacked() const { return m_width < 536.f; }

        void Cards(const FairState& s)
        {
            // The 55-degree lens and 1024-square sheet give a fixed design scale regardless of the
            // obstacle-safe chase boom. The bars are clipped at the right edge once, by UV width.
            constexpr float depth = .32f;
            const float unit = 2.f * depth * std::tan(27.5f * rad) / m_height;
            const auto tile = [&](Part part, float u, float v, float w, float h, float x, float y)
            {
                if (w <= 0.f)
                {
                    Show(part, false);
                    return;
                }
                const Spark::TemplateSpriteUvRect uv{u / 512.f, v / 512.f, (u + w) / 512.f, (v + h) / 512.f};
                if (!m_scene->SetSpriteUvRect(m_session, m_parts[part], uv) ||
                    !m_scene->PlaceHudSprite(m_session, m_camera, m_parts[part], (x + .5f * (w - m_width)) * unit,
                                             (.5f * (m_height - h) - y) * unit, depth, unit, unit))
                {
                    m_valid = false;
                }
                Show(part, true);
            };
            const float x = 14.f, y = 14.f;
            tile(Vitals, 6, 6, 226, 82, x, y);
            tile(Health, 8, 96, 124.f * s.health, 8, x + 81, y + 27);
            tile(Stamina, 148, 96, 124.f * s.stamina, 6, x + 81, y + 40);
            const float save = s.onDisk ? 1.f : (s.inMemory ? 2.f : 0.f);
            tile(Save, 8, 121 + 19 * save, 128, 13, x + 81, y + 52);

            const float left = m_width - 278.f, top = Stacked() ? 104.f : y;
            const auto [chapter, prompt] = Prompt(s);
            tile(Journal, 242, 6, 264, 82, left, top);
            tile(Title, 8, 189 + 24.f * static_cast<float>(chapter), 174, 17, left + 81, top + 14);
            tile(Instruction, 242, 120 + 25.f * static_cast<float>(prompt), 174, 22, left + 81, top + 40);
            tile(Boss, 284, 96, s.goal == Goal::Warden ? 162.f * s.enemyHealth : 0.f, 4, left + 81, top + 63);
            // The original objective icon has one 418-pixel cell per world unit at layer 100.
            if (!m_scene->PlaceHudSprite(m_session, m_camera, m_icon, (left + 39.f - .5f * m_width) * unit,
                                         (.5f * m_height - top - 40.f) * unit, depth, 64.f * unit, 64.f * unit))
            {
                m_valid = false;
            }
        }

        static constexpr float strideLength = 1.32f;
        Service* m_scene = nullptr;
        Session m_session = Spark::InvalidTemplateSceneSession;
        Id m_camera = invalid, m_icon = invalid;
        std::array<Id, Count> m_parts{};
        std::array<Id, Actors> m_roots{};
        std::array<Pose, Actors> m_pose{};
        float m_width = 1280.f, m_height = 720.f;
        float m_lastX = 0.f, m_lastZ = 0.f, m_stride = 0.f, m_phase = .25f;
        float m_toss = 0.f, m_time = 0.f, m_swing = 0.f, m_strike = 0.f, m_hit = 0.f, m_reward = 0.f;
        Pose m_launch{}, m_charm{};
        float m_lift = 0.f, m_bloom = 0.f;
        bool m_valid = true;
    };
} // namespace Ciderwake
