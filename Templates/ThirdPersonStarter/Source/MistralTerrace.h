#pragma once

#include <Spark/TemplateSceneBindings.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <string_view>
#include <vector>

namespace Mistral
{
    struct Point
    {
        float x, z;
        Point operator+(Point p) const { return {x + p.x, z + p.z}; }
        Point operator-(Point p) const { return {x - p.x, z - p.z}; }
        Point operator*(float k) const { return {x * k, z * k}; }
        float Dot(Point p) const { return x * p.x + z * p.z; }
    };

    class Terrace
    {
        static constexpr float miss = std::numeric_limits<float>::infinity();
        static constexpr float radians = std::numbers::pi_v<float> / 180.0f;
        struct Contact
        {
            float t = miss;
            Point normal{};
        };
        struct Prop
        {
            Point centre, right, forward;
            float width, depth, top;
            bool pickup;

            // Clip in the object's horizontal frame. Width and depth are half-extents.
            Contact Entry(Point p, Point delta, float margin) const
            {
                float nearT = 0.f, farT = 1.f;
                Point normal{};
                const auto clip = [&](Point axis, float extent)
                {
                    const float offset = (p - centre).Dot(axis), speed = delta.Dot(axis);
                    extent += margin;
                    if (std::abs(speed) < 1.e-7f)
                    {
                        return std::abs(offset) <= extent;
                    }
                    const float a = (-extent - offset) / speed, b = (extent - offset) / speed;
                    if (std::min(a, b) > nearT)
                    {
                        nearT = std::min(a, b);
                        normal = axis * (speed > 0.f ? -1.f : 1.f);
                    }
                    farT = std::min(farT, std::max(a, b));
                    return nearT <= farT;
                };
                if (!clip(right, width) || !clip(forward, depth))
                {
                    return {};
                }
                return {nearT, normal};
            }
        };
        std::vector<Prop> m_props;

        Contact First(Point start, Point delta, bool collected) const
        {
            Contact hit{};
            for (const auto& prop : m_props)
            {
                if (collected && prop.pickup)
                {
                    continue;
                }
                const auto contact = prop.Entry(start, delta, .46f);
                if (contact.t < hit.t)
                {
                    hit = contact;
                }
            }
            return hit;
        }

      public:
        void Bind(const Spark::ITemplateSceneService& scene, Spark::TemplateSceneSessionId session,
                  Spark::TemplateSceneBindings* bindings = nullptr)
        {
            m_props.clear();
            const auto add = [&](std::string_view name, float width, float depth, float height, bool pickup = false)
            {
                const auto id = scene.FindEntity(session, name);
                Spark::TemplateTransform t{};
                if (id == Spark::InvalidTemplateEntity || !scene.HasMeshRenderer(session, id) ||
                    !(bindings ? bindings->Read(id, t) : scene.GetTransform(session, id, t)))
                {
                    return;
                }
                const float c = std::cos(t.rotY * radians), s = std::sin(t.rotY * radians);
                m_props.push_back({{t.posX, t.posZ},
                                   {c, -s},
                                   {s, c},
                                   width * std::abs(t.scaleX),
                                   depth * std::abs(t.scaleZ),
                                   t.posY + height * std::abs(t.scaleY),
                                   pickup});
            };
            // Local bounds include the iris at maximum pulse and the rotating crystal's outer ring.
            add("Goal Beacon", .79f, .221f, 1.44f);
            add("Adventure Pickup", .41f, .41f, 1.57f, true);
            add("Trail Guide", .364f, .264f, 1.274f);
            add("Ridge Scout", .322f, .259f, 1.16f);
            for (auto name : {"West Wayfinder", "East Wayfinder", "Summit Wayfinder"})
            {
                add(name, .296f, .296f, 1.235f);
            }
            add("West Ruin Gate", 1.079f, .416f, 2.706f);
            add("East Ruin Gate", 1.f, .385f, 2.48f);
        }

        bool Open(Point p) const { return First(p, {}, false).t == miss; }

        Point Walk(Point origin, Point desired, bool collected) const
        {
            Point delta = desired - origin;
            for (int pass = 0; pass < 2; ++pass)
            {
                const float length = std::sqrt(delta.Dot(delta));
                if (length < 1.e-6f)
                {
                    break;
                }
                const auto hit = First(origin, delta, collected);
                if (hit.t > 1.f)
                {
                    return origin + delta;
                }
                const float travel = std::max(0.f, hit.t - .002f / length);
                origin = origin + delta * travel;
                // Slide only the remaining distance parallel to the contacted face.
                delta = (delta - hit.normal * delta.Dot(hit.normal)) * (1.f - travel);
            }
            return origin;
        }

        float SafeFraction(Point player, Point offset, float playerY, float eyeY, bool collected) const
        {
            float safe = 1.f;
            for (const auto& prop : m_props)
            {
                if (collected && prop.pickup)
                {
                    continue;
                }
                const auto contact = prop.Entry(player, offset, .301f);
                if (contact.t > 1.f)
                {
                    continue;
                }
                // The ray from the feet clears a low cairn sooner than a high stone pillar.
                const float lift = std::max(1.f, (eyeY - playerY) / std::max(.1f, prop.top + .21f - playerY));
                safe = std::min(safe, contact.t * lift);
            }
            return std::max(.008f, safe);
        }
    };
} // namespace Mistral
