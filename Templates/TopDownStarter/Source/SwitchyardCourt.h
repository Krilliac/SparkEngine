#pragma once

#include <Spark/TemplateSceneBindings.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <string_view>

namespace Switchyard
{
    struct Point
    {
        float x{}, z{};
        Point operator+(Point p) const { return {x + p.x, z + p.z}; }
        Point operator-(Point p) const { return {x - p.x, z - p.z}; }
        Point operator*(float k) const { return {x * k, z * k}; }
        float Dot(Point p) const { return x * p.x + z * p.z; }
        float Length() const { return std::sqrt(Dot(*this)); }
    };

    // The four baffles are rectangular. The central cell acts as cover until collected.
    class Court
    {
        struct Box
        {
            Point centre, extent;
        };
        static constexpr float miss = std::numeric_limits<float>::infinity();
        static constexpr float clearance = 1.055f;
        static constexpr float separation = 1.126f;
        static constexpr std::size_t numBaffles = 4;
        static constexpr std::size_t maxCorners = (numBaffles + 1) * 4;
        struct Contact
        {
            float t = miss;
            Point normal{};
        };
        bool m_active = false;
        std::array<Box, numBaffles + 1> m_boxes{};

        static Contact Trace(Box b, Point from, Point delta)
        {
            float enter = 0.f, leave = 1.f;
            Point normal{};
            const auto slab = [&](float axis, float speed, float extent, Point n)
            {
                if (std::abs(speed) < 1.e-7f)
                {
                    return std::abs(axis) <= extent;
                }
                const float a = (-extent - axis) / speed, c = (extent - axis) / speed;
                if (std::min(a, c) > enter)
                {
                    enter = std::min(a, c);
                    normal = n * (speed > 0.f ? -1.f : 1.f);
                }
                leave = std::min(leave, std::max(a, c));
                return enter <= leave;
            };
            const Point p = from - b.centre;
            if (!slab(p.x, delta.x, b.extent.x, {1, 0}) || !slab(p.z, delta.z, b.extent.z, {0, 1}))
            {
                return {};
            }
            return {enter, normal};
        }

        // Actors retain a small standoff inside the 1.2 metre enemy strike distance.
        static Contact Actor(Point from, Point delta, Point other)
        {
            const Point p = from - other;
            const float a = delta.Dot(delta), b = p.Dot(delta);
            if (b >= 0.f || a < 1.e-12f)
            {
                return {};
            }
            const float c = p.Dot(p) - separation * separation;
            const float disc = b * b - a * c;
            if (disc < 0.f)
            {
                return {};
            }
            const float t = std::max(0.f, c / (-b + std::sqrt(disc)));
            return {t, (p + delta * t) * (1.f / separation)};
        }

        static std::size_t Count(bool collected) { return numBaffles + (collected ? 0u : 1u); }

        Box Footprint(std::size_t i) const
        {
            Box box = m_boxes[i];
            if (i == numBaffles)
            {
                box.extent = {.94f, .94f};
            }
            else
            {
                box.extent = box.extent + Point{clearance, clearance};
            }
            return box;
        }

        static bool InBounds(Point p) { return std::abs(p.x) <= 9.f && std::abs(p.z) <= 9.f; }

        bool Clear(Point from, Point to, bool collected) const
        {
            for (std::size_t i = 0; i < Count(collected); ++i)
            {
                if (Trace(Footprint(i), from, to - from).t <= 1.f)
                {
                    return false;
                }
            }
            return true;
        }

        // A visibility graph has at most twenty corners, plus the two actors. Start with
        // direct views of the pilot, then relax unseen corners in increasing distance order.
        Point Waypoint(Point from, Point target, bool collected) const
        {
            if (Clear(from, target, collected))
            {
                return target;
            }
            struct Node
            {
                Point p;
                float length;
                bool seen = false;
            };
            std::array<Node, maxCorners> nodes{};
            std::size_t count = 0;
            for (std::size_t i = 0; i < Count(collected); ++i)
            {
                const auto b = Footprint(i);
                for (float x : {-1.f, 1.f})
                {
                    for (float z : {-1.f, 1.f})
                    {
                        const Point corner{b.centre.x + x * (b.extent.x + .026f),
                                           b.centre.z + z * (b.extent.z + .026f)};
                        if (InBounds(corner) && Clear(corner, corner, collected))
                        {
                            nodes[count++] = {corner,
                                              Clear(corner, target, collected) ? (corner - target).Length() : miss};
                        }
                    }
                }
            }
            Point next = from;
            float shortest = miss;
            for (std::size_t i = 0; i < count; ++i)
            {
                std::size_t best = count;
                float distance = shortest;
                for (std::size_t j = 0; j < count; ++j)
                {
                    if (!nodes[j].seen && nodes[j].length < distance)
                    {
                        best = j;
                        distance = nodes[j].length;
                    }
                }
                if (best == count)
                {
                    break;
                }
                const Point p = nodes[best].p;
                nodes[best].seen = true;
                const float route = distance + (p - from).Length();
                if (route < shortest && Clear(from, p, collected))
                {
                    next = p;
                    shortest = route;
                }
                for (std::size_t j = 0; j < count; ++j)
                {
                    if (nodes[j].seen)
                    {
                        continue;
                    }
                    const float via = distance + (p - nodes[j].p).Length();
                    if (via < nodes[j].length && Clear(p, nodes[j].p, collected))
                    {
                        nodes[j].length = via;
                    }
                }
            }
            return next;
        }

      public:
        bool Active() const { return m_active; }
        bool Bind(const Spark::ITemplateSceneService& scene, Spark::TemplateSceneSessionId session, Point player,
                  Point enemy, Point pickup,
                  Spark::TemplateSceneBindings* bindings = nullptr)
        {
            m_active = false;
            // An explicit marquee identifies this layout. Never infer cover from the original
            // Skirmish walls, which were scenery only and used different dimensions.
            const auto sign = scene.FindEntity(session, "Switchyard 09");
            if (sign == Spark::InvalidTemplateEntity)
            {
                return true;
            }
            if (!scene.HasMeshRenderer(session, sign))
            {
                return false;
            }
            constexpr std::array<std::string_view, numBaffles> names{"Switchyard West Baffle", "Switchyard East Baffle",
                                                                     "Switchyard North Baffle",
                                                                     "Switchyard South Baffle"};
            for (std::size_t i = 0; i < names.size(); ++i)
            {
                const auto id = scene.FindEntity(session, names[i]);
                Spark::TemplateTransform t{};
                if (id == Spark::InvalidTemplateEntity || !scene.HasMeshRenderer(session, id) ||
                    !(bindings ? bindings->Read(id, t) : scene.GetTransform(session, id, t)) || !(t.scaleX > 0 && t.scaleZ > 0) ||
                    !std::isfinite(t.posX + t.posZ + t.scaleX + t.scaleZ + t.rotY) ||
                    std::abs(std::remainder(t.rotY, 90.f)) > .001f)
                {
                    return false;
                }
                Point half{t.scaleX * .5f, t.scaleZ * .5f};
                if (std::abs(std::remainder(t.rotY, 180.f)) > 45.f)
                {
                    std::swap(half.x, half.z);
                }
                m_boxes[i] = {{t.posX, t.posZ}, half};
            }
            m_boxes.back() = {pickup, {.364f, .364f}};
            if (!InBounds(player) || !InBounds(enemy) || !InBounds(pickup) || !Clear(player, player, false) ||
                !Clear(enemy, enemy, false) || !Clear(pickup, pickup, true) || (enemy - player).Length() < separation)
            {
                return false;
            }
            m_active = true;
            return true;
        }

        bool OpenShot(Point from, Point to, bool collected) const
        {
            if (!m_active)
            {
                return true;
            }
            for (std::size_t i = 0; i < Count(collected); ++i)
            {
                if (Trace(m_boxes[i], from, to - from).t <= 1.f)
                {
                    return false;
                }
            }
            return true;
        }

        Point Move(Point from, Point delta, Point other, bool collected) const
        {
            for (int slide = 0; slide < 3; ++slide)
            {
                const Point target{std::clamp(from.x + delta.x, -9.f, 9.f), std::clamp(from.z + delta.z, -9.f, 9.f)};
                delta = target - from;
                const float length = delta.Length();
                if (length < 1.e-6f)
                {
                    return from;
                }
                Contact hit = Actor(from, delta, other);
                for (std::size_t i = 0; i < Count(collected); ++i)
                {
                    const auto b = Trace(Footprint(i), from, delta);
                    if (b.t < hit.t)
                    {
                        hit = b;
                    }
                }
                if (hit.t > 1.f)
                {
                    return target;
                }
                const float travel = std::max(0.f, hit.t - .002f / length);
                from = from + delta * travel;
                delta = (delta - hit.normal * delta.Dot(hit.normal)) * (1.f - travel);
            }
            return from;
        }

        Point Pursue(Point enemy, Point player, float step, bool collected) const
        {
            const Point toward = Waypoint(enemy, player, collected) - enemy;
            const float distance = toward.Length();
            if (distance < .0001f)
            {
                return enemy;
            }
            return Move(enemy, toward * (std::min(distance, step) / distance), player, collected);
        }
    };
} // namespace Switchyard
