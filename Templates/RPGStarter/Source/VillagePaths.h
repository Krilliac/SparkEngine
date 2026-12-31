#pragma once

#include "VillageLandmarks.h"
#include <Spark/TemplateSceneBindings.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <string_view>
#include <vector>

namespace Ciderwake
{
    struct Point
    {
        float x, z;
        Point operator+(Point q) const { return {x + q.x, z + q.z}; }
        Point operator-(Point q) const { return {x - q.x, z - q.z}; }
        Point operator*(float s) const { return {x * s, z * s}; }
        float Dot(Point q) const { return x * q.x + z * q.z; }
    };

    struct Occupancy
    {
        bool relic, warden;
    };

    // Static scenery travels with its owner. Give the elder and warden a round footprint
    // including the staff and hammer so a glancing approach can slide along their silhouettes.
    class Village
    {
        enum class Prop
        {
            Permanent,
            Relic,
            Warden
        };
        struct Actor
        {
            Point centre;
            float radius, top;
            Prop role;

            bool Present(Occupancy live) const
            {
                return role == Prop::Permanent || (role == Prop::Relic ? live.relic : live.warden);
            }
        };
        static constexpr float miss = std::numeric_limits<float>::infinity();
        static constexpr float radians = std::numbers::pi_v<float> / 180.0f;
        static constexpr float body = .32f;
        static constexpr float shoulder = .51f;
        std::vector<Bounds> m_landmarks;
        std::vector<Actor> m_actors;

        // First contact along p+t*d for t in [0,1]. Include the entire segment even on a long frame.
        static float Entry(Bounds box, Point p, Point d, float pad)
        {
            float begin = 0.f, end = 1.f;
            const auto clip = [&](float pos, float delta, float low, float high)
            {
                low -= pad;
                high += pad;
                if (std::abs(delta) < 1.e-7f)
                {
                    return pos >= low && pos <= high;
                }
                const float a = (low - pos) / delta, b = (high - pos) / delta;
                begin = std::max(begin, std::min(a, b));
                end = std::min(end, std::max(a, b));
                return begin <= end;
            };
            return clip(p.x, d.x, box.x0, box.x1) && clip(p.z, d.z, box.z0, box.z1) ? begin : miss;
        }

        static float Entry(Actor actor, Point p, Point d, float pad)
        {
            const Point u = p - actor.centre;
            const float r = actor.radius + pad;
            const float a = d.Dot(d), b = u.Dot(d), c = u.Dot(u) - r * r;
            if (c <= 0.f)
            {
                return 0.f;
            }
            if (a < 1.e-12f || b >= 0.f)
            {
                return miss;
            }
            const float disc = b * b - a * c;
            if (disc < 0.f)
            {
                return miss;
            }
            const float hit = c / (-b + std::sqrt(disc));
            return hit <= 1.f ? hit : miss;
        }

        float First(Point p, Point d, Occupancy live, Point* normal = nullptr) const
        {
            float hit = miss;
            for (const auto& box : m_landmarks)
            {
                if (!box.overhead)
                {
                    hit = std::min(hit, Entry(box, p, d, shoulder));
                }
            }
            for (const auto& actor : m_actors)
            {
                if (actor.Present(live))
                {
                    const float t = Entry(actor, p, d, body);
                    if (t >= hit)
                    {
                        continue;
                    }
                    hit = t;
                    if (normal)
                    {
                        *normal = (p + d * t - actor.centre) * (1.f / (actor.radius + body));
                    }
                }
            }
            return hit;
        }

      public:
        void Bind(const Spark::ITemplateSceneService& scene, Spark::TemplateSceneSessionId session,
                  Spark::TemplateSceneBindings* bindings = nullptr)
        {
            m_landmarks.clear();
            m_actors.clear();
            Spark::TemplateTransform pose{};
            const auto find = [&](std::string_view name)
            {
                const auto id = scene.FindEntity(session, name);
                return id != Spark::InvalidTemplateEntity && scene.HasMeshRenderer(session, id) &&
                       (bindings ? bindings->Read(id, pose) : scene.GetTransform(session, id, pose));
            };
            const auto assembly = [&](std::string_view name, const auto& group)
            {
                if (!find(name))
                {
                    return;
                }
                const float c = std::cos(pose.rotY * radians), s = std::sin(pose.rotY * radians);
                for (const auto& b : group)
                {
                    const float x = (b.x0 + b.x1) * .5f * pose.scaleX, z = (b.z0 + b.z1) * .5f * pose.scaleZ;
                    const float rx = (b.x1 - b.x0) * .5f * std::abs(pose.scaleX),
                                rz = (b.z1 - b.z0) * .5f * std::abs(pose.scaleZ);
                    const float cx = pose.posX + c * x + s * z, cz = pose.posZ + c * z - s * x;
                    const float dx = std::abs(c) * rx + std::abs(s) * rz, dz = std::abs(c) * rz + std::abs(s) * rx;
                    m_landmarks.push_back(
                        {cx - dx, cz - dz, cx + dx, cz + dz, pose.posY + b.top * pose.scaleY, b.overhead});
                }
            };
            // Only these named assemblies use the exported Ciderwake pivots. Legacy houses
            // are single meshes with very different local scales and rotations.
            assembly(kOrchardOwner, kOrchard);
            assembly(kBakeryOwner, kBakery);
            assembly(kInnOwner, kInn);
            if (!HasLandmarks())
            {
                return;
            }
            const auto actor = [&](std::string_view name, float radius, float height, Prop role = Prop::Permanent)
            {
                if (find(name))
                {
                    m_actors.push_back({{pose.posX, pose.posZ},
                                        radius * std::max(std::abs(pose.scaleX), std::abs(pose.scaleZ)),
                                        pose.posY + height * pose.scaleY,
                                        role});
                }
            };
            actor("Village Elder", .46f, 1.36f);
            actor("Village Merchant", .32f, 1.24f);
            actor("Gate Sentinel", .4f, 1.65f);
            actor("Training Warden", .55f, 1.35f, Prop::Warden);
            actor("Lost Relic", .52f, 1.29f, Prop::Relic);
        }

        bool HasLandmarks() const { return !m_landmarks.empty(); }

        bool Open(Point p, Occupancy live) const { return First(p, {}, live) == miss; }
        bool Clear(Point from, Point to) const
        {
            for (const auto& box : m_landmarks)
            {
                if (!box.overhead && Entry(box, from, to - from, 0.f) <= 1.f)
                {
                    return false;
                }
            }
            return true;
        }

        Point Walk(Point p, Point end, Occupancy live, float limit) const
        {
            const Point total = end - p;
            const float distance = std::sqrt(total.Dot(total));
            if (distance < 1.e-6f)
            {
                return p;
            }
            const auto stop = [&](Point start, Point d, Point* normal = nullptr)
            {
                if (d.Dot(d) < 1.e-12f)
                {
                    return start;
                }
                const float t = First(start, d, live, normal);
                if (t > 1.f)
                {
                    return start + d;
                }
                return start + d * std::max(0.f, t - .002f / std::sqrt(d.Dot(d)));
            };
            // Short sweeps restore the requested heading after glancing past a round footprint.
            // Endpoints are clamped to the village before this call, bounding the sweep count.
            const int steps = static_cast<int>(std::ceil(distance / .25f));
            const Point step = total * (1.f / static_cast<float>(steps));
            for (int i = 0; i < steps; ++i)
            {
                const Point target{std::clamp(p.x + step.x, -limit, limit), std::clamp(p.z + step.z, -limit, limit)};
                Point normal{};
                p = stop(p, target - p, &normal);
                const Point residual = target - p;
                if (residual.Dot(residual) < 1.e-12f)
                {
                    p = target;
                    continue;
                }
                if (normal.Dot(normal) > .5f)
                {
                    p = stop(p, residual - normal * residual.Dot(normal));
                    p.x = std::clamp(p.x, -limit, limit);
                    p.z = std::clamp(p.z, -limit, limit);
                }
                else
                {
                    p = stop(p, {residual.x, 0.f});
                    p = stop(p, {0.f, residual.z});
                }
            }
            return p;
        }

        float Boom(Point p, Point offset, float eyeY, float floorY, Occupancy live) const
        {
            // A ray from the feet passes lower than one from the head. Lift above short props
            // where possible, otherwise pull in before the first wall. Keep the full eye height.
            float scale = 1.f;
            const auto limit = [&](float entry, float top)
            {
                if (entry <= 1.f)
                {
                    scale =
                        std::min(scale, entry * std::max(1.f, (eyeY - floorY) / std::max(.1f, top + .28f - floorY)));
                }
            };
            for (const auto& b : m_landmarks)
            {
                limit(Entry(b, p, offset, .32f), b.top);
            }
            for (const auto& actor : m_actors)
            {
                if (actor.Present(live))
                {
                    limit(Entry(actor, p, offset, .22f), actor.top);
                }
            }
            return std::clamp(scale, .012f, 1.f);
        }
        static float Pitch(float authored, float scale)
        {
            return scale >= 1.f
                       ? authored
                       : std::atan2(std::sin(authored * radians), scale * std::cos(authored * radians)) / radians;
        }
    };
} // namespace Ciderwake
