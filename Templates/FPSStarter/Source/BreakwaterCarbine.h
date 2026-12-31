/**
 * @file BreakwaterCarbine.h
 * @brief Presentation for the Gull 07. The module owns every timer and all combat state.
 */
#pragma once

#include <Spark/ITemplateSceneService.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <numbers>
#include <system_error>

namespace Breakwater
{
    struct CarbineState
    {
        float aspect;
        float ammunition; // Fractions of the magazine and the two remaining intervals.
        float cooldown;
        float reload;
        bool hit;
        bool inHand;
    };

    class Carbine
    {
        using Scene = Spark::ITemplateSceneService;
        using Session = Spark::TemplateSceneSessionId;
        using Id = Spark::TemplateEntityId;
        static constexpr Id kNone = Spark::InvalidTemplateEntity;

        enum Part : std::size_t
        {
            Frame,
            Slide,
            Pack,
            Charge,
            Count
        };

        struct Asset
        {
            const char* name;
            const char* path;
        };

        static constexpr std::array<Asset, Count> kKit{{
            {"Gull 07 Frame", "Assets/Models/Breakwater/gull_frame.obj"},
            {"Gull 07 Slide", "Assets/Models/Breakwater/gull_slide.obj"},
            {"Gull 07 Cassette", "Assets/Models/Breakwater/gull_pack.obj"},
            {"Gull 07 Charge", "Assets/Models/Breakwater/gull_charge.obj"},
        }};

      public:
        // CreateMeshProp is lazy. Check the whole project-local set, including the material
        // libraries, before allocating any entities. Never search the editor's own assets.
        void Create(Scene& scene, Session session, const std::filesystem::path& root)
        {
            if (root.empty() || m_parts[Frame] != kNone)
            {
                return;
            }
            const auto present = [](const std::filesystem::path& path)
            {
                std::error_code ec;
                return std::filesystem::is_regular_file(path, ec) && std::filesystem::file_size(path, ec) > 0 && !ec;
            };
            for (const auto& asset : kKit)
            {
                auto path = root / asset.path;
                if (!present(path) || !present(path.replace_extension(".mtl")))
                {
                    return;
                }
            }
            constexpr Spark::TemplateTransform identity{0, 0, 0, 0, 0, 0, 1, 1, 1};
            for (std::size_t i = 0; i < Count; ++i)
            {
                const auto& asset = kKit[i];
                m_parts[i] = scene.CreateMeshProp(session, asset.name, asset.path, identity);
                if (m_parts[i] == kNone || !scene.SetEntityVisible(session, m_parts[i], false) ||
                    !scene.SetEntityEmissive(session, m_parts[i], i == Charge ? 0.82f : 0.14f))
                {
                    Release(scene, session);
                    return;
                }
            }
        }

        // True only when the mesh replaces the original rifle sprite. No asset I/O during play.
        bool Update(Scene& scene, Session session, Id camera, const CarbineState& state)
        {
            if (m_parts[Frame] == kNone)
            {
                return false;
            }
            if (!state.inHand || state.aspect < 1.25f)
            {
                for (const Id id : m_parts)
                {
                    if (!scene.SetEntityVisible(session, id, false))
                    {
                        Release(scene, session);
                        break;
                    }
                }
                return false;
            }

            Spark::TemplateTransform eye{};
            if (!scene.GetTransform(session, camera, eye))
            {
                Release(scene, session);
                return false;
            }

            const float size = std::min(1.f, state.aspect / 1.67f);
            const float kick = state.cooldown * state.cooldown;
            const float wave = std::sin(std::numbers::pi_v<float> * state.reload);
            const float load = wave * wave;
            // Let the wrist start the turn before releasing the cassette. Hold it out, then
            // seat it decisively before the sights settle. Sample timers, never frame counts.
            const float release = std::clamp((.87f - state.reload) / .29f, 0.f, 1.f);
            const float seat = std::clamp((state.reload - .17f) / .23f, 0.f, 1.f);
            const float progress = std::min(release, seat);
            const float cassette = progress * progress * (3.f - 2.f * progress);
            // The breech locks open on the final round until the reload completes.
            const float travel = state.ammunition <= 0.f ? 1.f : kick;
            const float pitch = 6.f * load - 4.4f * kick;
            const float roll = 19.f * load - 1.8f * kick;
            const float pivotX = 0.112f * size + 0.030f * (1.f - size) - 0.013f * load;
            const float pivotY = -0.094f + 0.005f * kick - 0.012f * load;
            const float pivotZ = 0.221f - 0.008f * kick + 0.007f * load;

            // SDK transforms apply roll, pitch, then yaw. The gameplay camera never rolls.
            // Rotate each local hinge around the same grip before adding the camera offset.
            constexpr float rad = std::numbers::pi_v<float> / 180.f;
            const float sr = std::sin(roll * rad), cr = std::cos(roll * rad);
            const float sp = std::sin(pitch * rad), cp = std::cos(pitch * rad);
            const float sx = std::sin(eye.rotX * rad), cx = std::cos(eye.rotX * rad);
            const float sy = std::sin(eye.rotY * rad), cy = std::cos(eye.rotY * rad);
            const auto place = [&](Part part, float x, float y, float z)
            {
                const float vertical = x * sr + y * cr;
                const float right = pivotX + size * (x * cr - y * sr);
                const float up = pivotY + size * (vertical * cp - z * sp);
                const float ahead = pivotZ + size * (vertical * sp + z * cp);
                const float ground = up * sx + ahead * cx;
                const bool visible = part != Charge || state.ammunition > 0.f;
                // The strip starts at its left edge. Eight windows in the slide mask the fill.
                const float width = part == Charge && visible ? size * state.ammunition : size;
                const Spark::TemplateTransform pose{eye.posX + right * cy + ground * sy,
                                                    eye.posY + up * cx - ahead * sx,
                                                    eye.posZ - right * sy + ground * cy,
                                                    eye.rotX + pitch,
                                                    eye.rotY,
                                                    roll,
                                                    width,
                                                    size,
                                                    size};
                return scene.SetTransform(session, m_parts[part], pose) &&
                       scene.SetEntityVisible(session, m_parts[part], visible);
            };
            constexpr Spark::TemplateColorRgba cyan{0.13f, 1.f, 0.95f, 1.f};
            constexpr Spark::TemplateColorRgba amber{1.f, 0.56f, 0.075f, 1.f};
            const auto& glow = state.hit || state.reload > 0.f ? amber : cyan;
            const float dx = 0.004f * travel, dy = -0.001f * travel, dz = -0.011f * travel;
            if (!place(Frame, 0, 0, 0) || !place(Slide, dx, dy, dz) ||
                !place(Pack, -0.026f * cassette, 0.010f * cassette, -0.0095f * cassette) ||
                !place(Charge, dx - 0.002f, dy + 0.027f, dz - 0.0603f) ||
                !scene.SetEntityColorTint(session, m_parts[Charge], glow) ||
                !scene.SetEntityEmissive(session, m_parts[Slide], .14f + .62f * kick * kick))
            {
                Release(scene, session);
                return false;
            }
            return true;
        }

      private:
        void Release(Scene& scene, Session session)
        {
            for (Id& id : m_parts)
            {
                if (id != kNone)
                {
                    scene.DestroyOwnedEntity(session, id);
                    id = kNone;
                }
            }
        }

        std::array<Id, Count> m_parts{kNone, kNone, kNone, kNone};
    };
} // namespace Breakwater
