/**
 * @file BreakwaterPatrol.h
 * @brief Non-colliding range spotter. The game thread owns the pose clock, the session owns the meshes.
 */
#pragma once

#include <Spark/ITemplateSceneService.h>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace Breakwater
{
    class Patrol
    {
        using Scene = Spark::ITemplateSceneService;
        using Session = Spark::TemplateSceneSessionId;
        using Id = Spark::TemplateEntityId;
        using Color = Spark::TemplateColorRgba;
        static constexpr Id kNone = Spark::InvalidTemplateEntity;
        static constexpr auto kCylinder = "__spark_primitive_Cylinder.obj";
        static constexpr auto kBox = "__spark_primitive_Cube.obj";
        static constexpr auto kBall = "__spark_primitive_Sphere.obj";
        static constexpr Color kCarbon{0.065f, 0.12f, 0.17f, 1.f};
        static constexpr Color kRescue{1.f, 0.32f, 0.045f, 1.f};
        static constexpr Color kPorcelain{0.94f, 0.91f, 0.78f, 1.f};
        static constexpr Color kScan{0.12f, 0.94f, 1.f, 1.f};
        static constexpr Color kConfirm{1.f, 0.52f, 0.06f, 1.f};
        static constexpr float kCircuit = 9.6f;

        struct Part
        {
            const char* name;
            const char* mesh;
            Color tint;
            float x, y, z;
            float width, height, depth;
            float glow;
        };

        // Body space, with the visor facing -Z. The two orange ducts share a carbon spar.
        static constexpr std::array kParts{
            Part{"Spotter Spar", kBox, kCarbon, 0, 0, 0, 1.68f, .11f, .19f, .20f},
            Part{"Spotter Hull", kBall, kPorcelain, 0, 0, 0, .91f, .51f, .72f, .20f},
            Part{"Spotter Crown", kBox, kRescue, 0, .20f, 0, .42f, .13f, .36f, .20f},
            Part{"Spotter Port", kCylinder, kRescue, -.82f, .04f, 0, .72f, .17f, .72f, .20f},
            Part{"Spotter Starboard", kCylinder, kRescue, .82f, .04f, 0, .72f, .17f, .72f, .20f},
            Part{"Spotter Port Fan", kCylinder, kCarbon, -.82f, .04f, 0, .60f, .23f, .60f, .20f},
            Part{"Spotter Starboard Fan", kCylinder, kCarbon, .82f, .04f, 0, .60f, .23f, .60f, .20f},
            Part{"Spotter Port Hub", kCylinder, kScan, -.82f, -.09f, 0, .19f, .07f, .19f, .85f},
            Part{"Spotter Starboard Hub", kCylinder, kScan, .82f, -.09f, 0, .19f, .07f, .19f, .85f},
            Part{"Spotter Visor", kBall, kCarbon, 0, -.04f, -.24f, .70f, .35f, .38f, .20f},
            Part{"Spotter Eye", kBall, kScan, 0, -.05f, -.42f, .21f, .15f, .08f, .85f},
        };

      public:
        Patrol() { m_ids.fill(kNone); }

        void Create(Scene& scene, Session session)
        {
            m_enabled = true;
            constexpr Spark::TemplateTransform identity{0, 0, 0, 0, 0, 0, 1, 1, 1};
            for (std::size_t i = 0; i < kParts.size(); ++i)
            {
                const auto& part = kParts[i];
                const Id id = scene.CreateMeshProp(session, part.name, part.mesh, identity);
                m_ids[i] = id;
                if (id == kNone || !scene.SetEntityColorTint(session, id, part.tint) ||
                    !scene.SetEntityEmissive(session, id, part.glow))
                {
                    Retire(scene, session);
                    return;
                }
            }
        }

        void Advance(float dt) { m_seconds = std::fmod(m_seconds + dt, kCircuit); }
        void Rewind() { m_seconds = 0.f; }

        void Pose(Scene& scene, Session session, Id target, float hit, bool won)
        {
            if (m_enabled)
            {
                // The Breakwater scoring case has zero authored emission. Never move its damage volume.
                scene.SetEntityEmissive(session, target, .85f * hit * hit);
            }
            if (m_ids.front() == kNone)
            {
                return;
            }
            // Sweep across the gantry, banking into each reversal. Trim altitude twice per pass.
            constexpr float rad = std::numbers::pi_v<float> / 180.f;
            const float phase = m_seconds * (2.f * std::numbers::pi_v<float> / kCircuit) - .49f;
            const float lateral = std::sin(phase);
            const float x = 4.9f * lateral;
            const float y = 5.85f + .28f * std::sin(phase * 4.f) + .065f * std::sin(phase * 9.f);
            const float z = 9.6f + 1.2f * std::cos(phase);
            const float bank = 12.f * lateral;
            const float yaw = 24.f * lateral;
            const float sr = std::sin(bank * rad), cr = std::cos(bank * rad);
            const float sy = std::sin(yaw * rad), cy = std::cos(yaw * rad);
            for (std::size_t i = 0; i < kParts.size(); ++i)
            {
                const auto& p = kParts[i];
                const float right = p.x * cr - p.y * sr;
                const float up = p.x * sr + p.y * cr;
                const Spark::TemplateTransform pose{x + right * cy + p.z * sy,
                                                    y + up,
                                                    z - right * sy + p.z * cy,
                                                    0,
                                                    yaw,
                                                    bank,
                                                    p.width,
                                                    p.height,
                                                    p.depth};
                if (!scene.SetTransform(session, m_ids[i], pose))
                {
                    Retire(scene, session);
                    return;
                }
            }
            // Keep the lock light on after the winning shot, even once the case has disappeared.
            const Id eye = m_ids.back();
            scene.SetEntityColorTint(session, eye, won || hit > 0.f ? kConfirm : kScan);
            scene.SetEntityEmissive(session, eye, .85f + 1.8f * hit);
        }

      private:
        void Retire(Scene& scene, Session session)
        {
            for (Id& id : m_ids)
            {
                if (id != kNone)
                {
                    scene.DestroyOwnedEntity(session, id);
                    id = kNone;
                }
            }
        }

        std::array<Id, kParts.size()> m_ids;
        float m_seconds = 0.f;
        bool m_enabled = false;
    };
} // namespace Breakwater
