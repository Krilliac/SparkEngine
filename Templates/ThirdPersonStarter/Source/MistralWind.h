#pragma once

#include <Spark/SparkSDK.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <numbers>
#include <string>
#include <system_error>

namespace Mistral
{
    // Separate render pieces follow the existing Scene Player. The gameplay module
    // remains the sole source of movement, collision, camera and interaction state.
    class Wind
    {
        using Service = Spark::ITemplateSceneService;
        using Session = Spark::TemplateSceneSessionId;
        using Entity = Spark::TemplateEntityId;
        using Pose = Spark::TemplateTransform;

        static constexpr float kDeg = 180.f / std::numbers::pi_v<float>;
        static constexpr float kTurn = 2.f * std::numbers::pi_v<float>;
        static constexpr float kBone = .385f;
        static constexpr Pose kIdentity{0, 0, 0, 0, 0, 0, 1, 1, 1};

        enum Part : std::size_t
        {
            Coat,
            Helm,
            Silk,
            Needle,
            Contact,
            LeftThigh,
            LeftShin,
            LeftBoot,
            LeftSleeve,
            LeftGlove,
            RightThigh,
            RightShin,
            RightBoot,
            RightSleeve,
            RightGlove,
            NearA,
            NearB,
            NearC,
            NearD,
            FarA,
            FarB,
            FarC,
            FarD,
            FarE,
            FarF,
            Escapement,
            Sloop,
            Islets,
            Fireweed,
            North,
            NorthEast,
            East,
            SouthEast,
            South,
            SouthWest,
            West,
            NorthWest,
            Count
        };

        struct Piece
        {
            const char* label;
            const char* file;
        };
        static constexpr std::array<Piece, Count> kPieces{
            {{"Iona Coat", "coat"},           {"Iona Helm", "helm"},
             {"Iona Pennant", "silk"},        {"Iona Bearing", "needle"},
             {"Iona Contact", "contact"},     {"Iona Left Thigh", "thigh"},
             {"Iona Left Shin", "shin"},      {"Iona Left Boot", "boot"},
             {"Iona Left Sleeve", "sleeve"},  {"Iona Left Glove", "glove"},
             {"Iona Right Thigh", "thigh"},   {"Iona Right Shin", "shin"},
             {"Iona Right Boot", "boot"},     {"Iona Right Sleeve", "sleeve"},
             {"Iona Right Glove", "glove"},   {"Amber Wake A", "inlay"},
             {"Amber Wake B", "inlay"},       {"Amber Wake C", "inlay"},
             {"Amber Wake D", "inlay"},       {"Iris Wake A", "inlay"},
             {"Iris Wake B", "inlay"},        {"Iris Wake C", "inlay"},
             {"Iris Wake D", "inlay"},        {"Iris Wake E", "inlay"},
             {"Iris Wake F", "inlay"},        {"Iris Escapement", "escapement"},
             {"Kestrel Wind Sloop", "sloop"}, {"Beacon Islets", "islets"},
             {"Alpine Fireweed", "fireweed"}, {"Mistral North", "needle"},
             {"Mistral NE", "needle"},        {"Mistral East", "needle"},
             {"Mistral SE", "needle"},        {"Mistral South", "needle"},
             {"Mistral SW", "needle"},        {"Mistral West", "needle"},
             {"Mistral NW", "needle"}}};

      public:
        struct Frame
        {
            Spark::Vec3 position;
            float yaw, ground, elapsed, seconds;
            bool sprint, collected, won;
        };

        [[nodiscard]] bool Active() const { return m_service != nullptr; }

        void Bind(Service& scene, Session session, Entity player, Spark::Vec3 start, Spark::Vec3 pickup,
                  Spark::Vec3 goal)
        {
            // Explicit opt-in. Existing projects may use all three gameplay names with unrelated artwork.
            if (!scene.HasLight(session, scene.FindEntity(session, "Mistral Wind Rose")))
            {
                return;
            }
            const auto utf8 = scene.GetProjectRootUtf8(session);
            if (utf8.empty())
            {
                return;
            }
            const std::filesystem::path root(std::u8string(utf8.begin(), utf8.end()));
            constexpr auto prefix = "Assets/Models/Mistral/Flight/";
            for (const auto& piece : kPieces)
            {
                const auto base = root / prefix / piece.file;
                for (const auto* suffix : {".obj", ".mtl"})
                {
                    auto path = base;
                    path += suffix;
                    std::error_code ec;
                    if (!std::filesystem::is_regular_file(path, ec) || std::filesystem::file_size(path, ec) == 0 || ec)
                    {
                        return;
                    }
                }
            }

            m_service = &scene;
            m_session = session;
            m_player = player;
            SetRoute(start, pickup, goal);
            m_parts.fill(Spark::InvalidTemplateEntity);
            for (std::size_t i = 0; i < Count; ++i)
            {
                const auto& piece = kPieces[i];
                m_parts[i] =
                    scene.CreateMeshProp(session, piece.label, std::string(prefix) + piece.file + ".obj", kIdentity);
                if (m_parts[i] == Spark::InvalidTemplateEntity)
                {
                    Retire();
                    return;
                }
            }
            if (!scene.SetEntityVisible(session, player, false))
            {
                Retire();
            }
        }

        void SetRoute(Spark::Vec3 start, Spark::Vec3 pickup, Spark::Vec3 goal)
        {
            m_start = start;
            m_pickup = pickup;
            m_goal = goal;
        }

        void ResetStride()
        {
            m_last = m_start;
            m_phase = 0;
            m_stride = 0;
            m_salute = 0;
            m_turn = 0;
            m_transfer = 0;
            m_bloom = 0;
            m_landing = 0;
        }

        // Tours borrow the main lens only while drawing. Keep the same pieces, animation phase and objective.
        void SetVisible(bool visible)
        {
            if (Active())
            {
                for (auto part : m_parts)
                {
                    m_service->SetEntityVisible(m_session, part, visible);
                }
            }
        }

        void Update(const Frame& f, const Pose& portal)
        {
            if (!Active())
            {
                return;
            }

            // Integrate the swept distance, never the requested speed. Pressing forward
            // against a closed iris lets both feet settle. Sprint has a shorter stance.
            const float distance = std::hypot(f.position.x - m_last.x, f.position.z - m_last.z);
            // Compress the knees once at contact. The two-link solve keeps the soles planted.
            if (f.position.y > f.ground)
            {
                m_landing = 0.f;
            }
            else if (m_last.y > f.ground)
            {
                m_landing = 1.f;
            }
            else
            {
                m_landing = std::max(0.f, m_landing - 4.5f * f.seconds);
            }
            m_last = f.position;
            const float stance = f.sprint ? .265f : .382f;
            const float reach = f.sprint ? .341f : .312f;
            const float target = distance > .0001f ? 1.f : 0.f;
            m_stride = std::lerp(m_stride, target, std::min(1.f, f.seconds * 11.f));
            m_phase = std::fmod(m_phase + distance * stance / (2.f * reach), 1.f);
            m_salute = std::min(1.f, m_salute + (f.won ? 4.f * f.seconds : 0.f));

            const float t = f.elapsed;
            const float air = std::clamp((f.position.y - f.ground) * 3.f, 0.f, 1.f);
            const float beat = std::cos(kTurn * (m_phase - stance * .5f));
            const float crouch = m_landing * m_landing;
            const float gust = std::sin(t * 2.1f) + .38f * std::sin(t * 5.3f);
            const float hip = std::lerp(.857f + .008f * std::sin(t * 2.f), .836f - .031f * beat * beat, m_stride) -
                              .057f * air - .112f * crouch;
            const float sine = std::sin(f.yaw / kDeg), cosine = std::cos(f.yaw / kDeg);
            const auto local = [&](float x, float y, float z, float pitch = 0.f, float turn = 0.f, float roll = 0.f)
            {
                return Pose{f.position.x + cosine * x + sine * z,
                            f.position.y + y,
                            f.position.z + cosine * z - sine * x,
                            pitch,
                            f.yaw + turn,
                            roll,
                            1,
                            1,
                            1};
            };
            Put(Coat, local(0, hip, 0));
            const float nod = .95f * std::sin(2.f * t) - 9.f * m_salute + 11.f * crouch - 6.f * air;
            Put(Helm, local(0, hip + .55f, 0, nod, 6.f * std::sin(1.54f * t), -2.f * gust));
            Put(Silk, local(-.195f, hip + .53f, -.231f, 8.f * std::sin(4.7f * t), -35.f * m_stride - 9.f * gust,
                            -13.f * gust - 11.f * air + 10.f * crouch));
            const auto& destination = f.collected ? m_goal : m_pickup;
            const float bearing = kDeg * std::atan2(destination.x - f.position.x, destination.z - f.position.z);
            Put(Needle, local(0, hip + .253f, -.627f, 0, 0, f.yaw - bearing));
            Pose shadow = local(0, 0, 0);
            shadow.posY = f.ground;
            shadow.scaleX = shadow.scaleZ = 1.f - .42f * air;
            Put(Contact, shadow);

            for (int i = 0; i < 2; ++i)
            {
                const float side = i ? 1.f : -1.f;
                const std::size_t leg = i ? RightThigh : LeftThigh;
                const float phase = std::fmod(m_phase + (i ? .5f : 0.f), 1.f);
                const float swing = std::max(0.f, (phase - stance) / (1.f - stance));
                const float travel =
                    phase < stance ? 1.f - 2.f * phase / stance : 2.f * swing * swing * (3.f - 2.f * swing) - 1.f;
                const float lift = std::sin(swing * std::numbers::pi_v<float>);
                const float z = std::lerp(std::lerp(side * .064f, reach * travel, m_stride), side * .243f, air);
                const float ankle =
                    .15f + std::lerp(m_stride * lift * lift * (f.sprint ? .25f : .169f), i ? .204f : .096f, air);

                // Equal-length two-link solve. Hold the shoe horizontal and plant it
                // exactly at ground + sole depth throughout the support interval.
                const float down = hip - ankle;
                const float axis = std::atan2(z, down);
                const float bend = std::acos(std::clamp(std::hypot(down, z) / (2.f * kBone), 0.f, 1.f));
                const float x = side * .151f;
                Put(leg, local(x, hip, 0, -(axis + bend) * kDeg));
                Put(leg + 1, local(x, hip - kBone * std::cos(axis + bend), kBone * std::sin(axis + bend),
                                   -(axis - bend) * kDeg));
                Put(leg + 2, local(x, ankle, z));

                const float raise = i ? m_salute : 0.f;
                const float pitch = std::lerp(8.f * side, (f.sprint ? 44.f : 33.f) * travel, m_stride) * (1.f - raise);
                const float roll = side * (5.f + 46.f * air + 123.f * raise + 19.f * crouch);
                const float elbow = .24f * std::cos(roll / kDeg);
                Put(leg + 3, local(.389f * side, hip + .388f, 0, pitch, 0, roll));
                Put(leg + 4, local(.389f * side + .24f * std::sin(roll / kDeg),
                                   hip + .388f - elbow * std::cos(pitch / kDeg), -elbow * std::sin(pitch / kDeg),
                                   pitch - 22.f - 26.f * m_stride, 0, roll + side * 18.f * raise));
            }

            Waylights(NearA, FarA, m_start, m_pickup, !f.collected, f);
            Waylights(FarA, Escapement, m_pickup, m_goal, f.collected, f);
            const float size = portal.scaleY * .25f;
            m_turn = std::fmod(m_turn + f.seconds * (f.won ? 72.f : (f.collected ? 32.f : 0.f)), 360.f);
            Put(Escapement, {portal.posX, portal.posY + 2.28f * size, portal.posZ, 0, portal.rotY,
                             std::fmod(t * 12.f + m_turn, 360.f), size, size, size});
            m_service->SetEntityEmissive(m_session, m_parts[Escapement], f.won ? .65f : (f.collected ? .25f : .03f));
            FlyRose(f, portal, size);
            // The Kestrel banks through a shallow ellipse above the pass.
            const float tack = t * .24f;
            Put(Sloop,
                {10.8f - 4.4f * std::sin(tack), 8.35f + .34f * std::sin(t * .733f), 35.2f + 2.3f * std::cos(tack),
                 2.f * std::sin(t * .61f), 10.f + 13.f * std::sin(tack), 4.5f * std::sin(t * .834f) + gust, 1, 1, 1});
            if (m_lost)
            {
                Retire();
            }
        }

      private:
        // The compass points leave the amber in sequence, tracing the route to the moving iris.
        // Sample both ends every frame so a reset or a paused tour cannot accumulate pose drift.
        void FlyRose(const Frame& f, const Pose& portal, float size)
        {
            if (f.collected)
            {
                m_transfer = std::min(1.2f, m_transfer + f.seconds);
            }
            if (f.won)
            {
                m_bloom = std::min(1.f, m_bloom + f.seconds * 1.6f);
            }
            const float flare = 4.f * m_bloom * (1.f - m_bloom);
            const float yaw = portal.rotY / kDeg;
            const float rightX = std::cos(yaw), rightZ = -std::sin(yaw);
            const float centre = m_pickup.y + 1.50f + .10f * std::sin(f.elapsed * 2.2f);
            const float radius = size * (1.16f + .65f * flare);
            const float spin = std::fmod(1.32f * f.elapsed, kTurn);
            constexpr float points = static_cast<float>(NorthWest - North + 1);
            for (std::size_t i = North; i <= NorthWest; ++i)
            {
                const float index = static_cast<float>(i - North);
                const float u = std::clamp((m_transfer - index * .045f) / .85f, 0.f, 1.f);
                const float travel = u * u * (3.f - 2.f * u);
                const float arch = 4.f * travel * (1.f - travel);
                const float angle = spin + kTurn * (.25f - index / points + travel * .5f);
                const float c = std::cos(angle), s = std::sin(angle);
                const float x = portal.posX + radius * c * rightX + .56f * size * rightZ;
                const float z = portal.posZ + radius * c * rightZ - .56f * size * rightX;
                const float y = portal.posY + 2.28f * size + radius * s;
                const float length = (i - North) % 2 == 0 ? 1.20f : .78f;
                const float scale = length * (1.f + .55f * arch + .46f * flare);
                Put(i, {std::lerp(m_pickup.x + .98f * c, x, travel),
                        std::lerp(centre + .72f * s, y, travel) + 1.65f * arch,
                        std::lerp(m_pickup.z + .48f * s, z, travel), 0, portal.rotY * travel,
                        std::remainder(angle * kDeg - 90.f, 360.f), scale, scale, scale});
                m_service->SetEntityEmissive(m_session, m_parts[i], .15f + .29f * arch + .42f * flare);
            }
        }

        void Waylights(std::size_t first, std::size_t end, Spark::Vec3 from, Spark::Vec3 to, bool lit, const Frame& f)
        {
            const float yaw = kDeg * std::atan2(to.x - from.x, to.z - from.z);
            const float count = static_cast<float>(end - first);
            for (std::size_t i = first; i < end; ++i)
            {
                const float u = (static_cast<float>(i - first) + .5f) / count;
                const float flash = std::max(0.f, std::cos(kTurn * (1.12f * f.elapsed - u)));
                const auto tint = first == NearA ? Spark::TemplateColorRgba{1.f, .79f, .39f, 1.f}
                                                 : Spark::TemplateColorRgba{.49f, .98f, 1.f, 1.f};
                m_service->SetEntityColorTint(m_session, m_parts[i],
                                              lit ? tint : Spark::TemplateColorRgba{.33f, .52f, .56f, 1.f});
                m_service->SetEntityEmissive(m_session, m_parts[i], lit ? .16f + .66f * flash * flash : 0.f);
                Put(i, {std::lerp(from.x, to.x, u), f.ground, std::lerp(from.z, to.z, u), 0, yaw, 0, 1, 1, 1});
            }
        }

        void Put(std::size_t index, const Pose& pose)
        {
            if (!m_service->SetTransform(m_session, m_parts[index], pose))
            {
                m_lost = true;
            }
        }

      public:
        // Revert to the authored single mesh if a host removes a joint or cannot
        // allocate the whole ensemble. Normal unload is owned by CloseSession.
        void Retire()
        {
            if (!Active())
            {
                return;
            }
            for (auto id : m_parts)
            {
                if (id != Spark::InvalidTemplateEntity)
                {
                    m_service->DestroyOwnedEntity(m_session, id);
                }
            }
            m_service->SetEntityVisible(m_session, m_player, true);
            *this = Wind{};
        }

      private:
        Service* m_service = nullptr;
        Session m_session = Spark::InvalidTemplateSceneSession;
        Entity m_player = Spark::InvalidTemplateEntity;
        std::array<Entity, Count> m_parts{};
        Spark::Vec3 m_start{}, m_pickup{}, m_goal{}, m_last{};
        float m_phase = 0.f, m_stride = 0.f, m_salute = 0.f, m_turn = 0.f;
        float m_transfer = 0.f, m_bloom = 0.f, m_landing = 0.f;
        bool m_lost = false;
    };
} // namespace Mistral
