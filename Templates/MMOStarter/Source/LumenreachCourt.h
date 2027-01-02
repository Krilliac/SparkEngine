#pragma once

#include <Spark/TemplateSceneBindings.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <vector>

namespace Lumenreach
{
    struct Point
    {
        float x, z;
        Point operator+(Point q) const { return {x + q.x, z + q.z}; }
        Point operator-(Point q) const { return {x - q.x, z - q.z}; }
        Point operator*(float scale) const { return {x * scale, z * scale}; }
        float LengthSquared() const { return x * x + z * z; }
    };

    // Both authored models look down local -Z. Keep their neutral pose when stationary.
    inline float Heading(Point movement, float previous)
    {
        return movement.LengthSquared() > 1.e-8f
                   ? std::atan2(-movement.x, -movement.z) * 180.f / std::numbers::pi_v<float>
                   : previous;
    }

    struct Hull
    {
        float x0, z0, x1, z1, top;
        // Segment entry in [0,1], or infinity if the segment misses.
        float Entry(Point p, Point d, float margin) const
        {
            float begin = 0.f, end = 1.f;
            const auto clip = [&](float start, float speed, float low, float high)
            {
                low -= margin;
                high += margin;
                if (std::abs(speed) < 1.e-7f)
                {
                    return start >= low && start <= high;
                }
                float a = (low - start) / speed, b = (high - start) / speed;
                begin = std::max(begin, std::min(a, b));
                end = std::min(end, std::max(a, b));
                return begin <= end;
            };
            if (clip(p.x, d.x, x0, x1) && clip(p.z, d.z, z0, z1))
            {
                return begin;
            }
            return std::numeric_limits<float>::infinity();
        }
    };

    class Court
    {
      public:
        static constexpr float limit = 22.f;
        static constexpr float clearance = .94f;

        // Legacy scenes also have a West Relay, but that mesh is a single prop.
        void Bind(const Spark::ITemplateSceneService& scene, Spark::TemplateSceneSessionId session,
                  Spark::TemplateSceneBindings* bindings = nullptr)
        {
            m_shapes.clear();
            m_pads.clear();
            m_goal = -1;
            Spark::TemplateTransform pose{};
            const auto find = [&](const char* name)
            {
                const auto id = scene.FindEntity(session, name);
                return id != Spark::InvalidTemplateEntity && scene.HasMeshRenderer(session, id) &&
                       (bindings ? bindings->Read(id, pose) : scene.GetTransform(session, id, pose));
            };
            if (!find("Lumenreach Guild Market"))
            {
                m_free.fill(true);
                return;
            }
            {
                // Measured outer limits from the Blender assembly, in authored world metres.
                // Include tree canopies to keep the camera out of the foliage.
                constexpr Hull market[] = {
                    {6.80f, 14.80f, 9.2f, 17.2f, 3.86f},  // waystone
                    {8.95f, 5.80f, 13.38f, 9.69f, 3.24f}, // vendor
                    {9.40f, .67f, 11.61f, 2.84f, 2.58f},  // notices
                    {8.89f, 3.86f, 9.61f, 4.58f, 3.93f},       {10.14f, 10.39f, 10.92f, 11.17f, 4.26f},
                    {8.46f, -3.82f, 9.11f, -3.18f, 3.48f},     {10.59f, -9.53f, 11.23f, -8.89f, 3.48f},
                    {11.02f, -17.32f, 11.66f, -16.68f, 3.48f}, {10.10f, 7.12f, 17.54f, 13.96f, 10.67f},
                    {11.67f, -.92f, 16.88f, 4.69f, 7.92f},     {4.19f, 16.24f, 9.24f, 21.09f, 6.84f},
                    {14.34f, -10.22f, 19.46f, -5.25f, 6.97f},  {9.79f, 17.06f, 18.23f, 24.36f, 14.2f},
                    {16.64f, 10.62f, 24.22f, 17.76f, 15.96f},  {19.76f, 2.02f, 28.48f, 9.84f, 13.7f},
                    {23.41f, -24.6f, 25.2f, 24.6f, 2.5f}};
                const auto batch = [&](Hull b)
                {
                    const float offsetX = pose.posX + 8.f, offsetZ = pose.posZ - 16.f;
                    m_shapes.push_back(
                        {b.x0 + offsetX, b.z0 + offsetZ, b.x1 + offsetX, b.z1 + offsetZ, b.top + pose.posY});
                };
                for (const auto& b : market)
                {
                    batch(b);
                    batch({-b.x1, b.z0, -b.x0, b.z1, b.top});
                }
                batch({-19.82f, 11.48f, -8.18f, 22.1f, 7.37f});
                batch({-25.f, -23.81f, 25.f, -23.03f, 1.79f});
            }
            const auto add = [&](float x, float z, float top)
            { m_shapes.push_back({pose.posX - x, pose.posZ - z, pose.posX + x, pose.posZ + z, pose.posY + top}); };
            if (find("Frontier Relay"))
            {
                add(1.73f * std::abs(pose.scaleX), .618f * std::abs(pose.scaleZ), 1.231f * std::abs(pose.scaleY));
            }
            if (find("Capture Point"))
            {
                add(.42f * std::abs(pose.scaleX), .42f * std::abs(pose.scaleZ), 4.35f * std::abs(pose.scaleY));
            }
            for (const auto name : {"Astra Scout", "Astra Vanguard", "Frontier Drone East", "Frontier Drone North"})
            {
                if (find(name))
                {
                    add(1.16f, .93f, 3.10f);
                }
            }
            for (const auto name :
                 {"West Transit Pad", "East Transit Pad", "West Objective Ring", "East Objective Ring"})
            {
                if (find(name))
                {
                    m_pads.push_back(pose);
                }
            }
            for (int node = 0; node < nodes; ++node)
            {
                const Point p = Position(node);
                m_free[node] = Clear(p, p, clearance);
            }
        }

        float Surface(Point p) const
        {
            float floor = 0.f;
            for (const auto& pad : m_pads)
            {
                const float radius = .413f * std::abs(pad.scaleX);
                const Point diff = p - Point{pad.posX, pad.posZ};
                // The leading foot reaches the raised rim before the actor origin does.
                // Reach pad height at the edge to clear the four crystal studs.
                constexpr float stride = .30f;
                const float ramp = std::clamp((radius + stride - std::sqrt(diff.LengthSquared())) / stride, 0.f, 1.f);
                floor = std::max(floor, ramp * (pad.posY + .325f * pad.scaleY));
            }
            return floor;
        }

        bool Clear(Point from, Point to, float margin = 0.f) const
        {
            for (const auto& box : m_shapes)
            {
                if (box.Entry(from, to - from, margin) <= 1.f)
                {
                    return false;
                }
            }
            return true;
        }

        // A sweep starting inside a hull reports entry at time zero in every direction.
        // Recover only overlapped actors. The existing navigation grid handles intersecting
        // hulls and outer walls without pushing an actor repeatedly between two obstacles.
        bool Recover(Point& p) const
        {
            if (!std::isfinite(p.x) || !std::isfinite(p.z))
            {
                return false;
            }
            p.x = std::clamp(p.x, -limit, limit);
            p.z = std::clamp(p.z, -limit, limit);
            if (Clear(p, p, clearance))
            {
                return true;
            }

            float best = std::numeric_limits<float>::infinity();
            int nearest = -1;
            for (int i = 0; i < nodes; ++i)
            {
                if (!m_free[i])
                {
                    continue;
                }
                const float distance = (p - Position(i)).LengthSquared();
                if (distance < best)
                {
                    best = distance;
                    nearest = i;
                }
            }
            if (nearest < 0)
            {
                return false;
            }
            p = Position(nearest);
            return true;
        }

        // Slide the remaining displacement along the free axis at the first obstacle.
        Point Walk(Point start, Point delta) const
        {
            if (!Recover(start))
            {
                return start;
            }
            const auto stop = [&](Point p, Point d)
            {
                if (d.LengthSquared() < 1.e-12f)
                {
                    return p;
                }
                float t = std::numeric_limits<float>::infinity();
                for (const auto& box : m_shapes)
                {
                    t = std::min(t, box.Entry(p, d, clearance));
                }
                if (t > 1.f)
                {
                    return p + d;
                }
                return p + d * std::max(0.f, t - .001f / std::sqrt(d.LengthSquared()));
            };
            Point end = start + delta;
            end.x = std::clamp(end.x, -limit, limit);
            end.z = std::clamp(end.z, -limit, limit);
            auto p = stop(start, end - start);
            p = stop(p, {end.x - p.x, 0.f});
            return stop(p, {0.f, end.z - p.z});
        }

        // Pull the boom inward horizontally, maintaining height and the original centerline.
        // The ray from the player's feet is a conservative lower bound for all body heights.
        float Boom(Point player, Point offset, float height) const
        {
            float scale = 1.f;
            for (const auto& b : m_shapes)
            {
                const float entry = b.Entry(player, offset, .38f);
                if (entry > 1.f)
                {
                    continue;
                }
                const float lift = std::max(1.f, height / std::max(.1f, b.top + .35f));
                scale = std::min(scale, entry * lift);
            }
            return std::clamp(scale, .025f, 1.f);
        }

        static float Pitch(float authored, float scale)
        {
            constexpr float rad = std::numbers::pi_v<float> / 180.f;
            return scale >= 1.f ? authored
                                : std::atan2(std::sin(authored * rad), scale * std::cos(authored * rad)) / rad;
        }

        // A direct route is free in open space. Only rebuild the short, bounded
        // flood field when a blocked pursuit needs a different half-metre goal.
        Point Pursue(Point from, Point target, float budget)
        {
            Point waypoint = target;
            if (!Clear(from, target, clearance))
            {
                const int first = Nearest(from), goal = Nearest(target);
                if (first < 0 || goal < 0)
                {
                    return from;
                }
                if (goal != m_goal)
                {
                    Rebuild(goal);
                }
                if (m_next[first] < 0)
                {
                    return from;
                }
                waypoint = Position(first);
                for (int node = first; node != goal;)
                {
                    node = m_next[node];
                    const Point q = Position(node);
                    if (!Clear(from, q, clearance))
                    {
                        break;
                    }
                    waypoint = q;
                }
            }
            const auto d = waypoint - from;
            const float length = std::sqrt(d.LengthSquared());
            if (length < 1.e-5f)
            {
                return from;
            }
            return Walk(from, d * std::min(1.f, budget / length));
        }

      private:
        static constexpr int side = 89;
        static constexpr int nodes = side * side;

        static Point Position(int index)
        {
            return {static_cast<float>(index % side) * .5f - limit, static_cast<float>(index / side) * .5f - limit};
        }
        int Nearest(Point p) const
        {
            const int x = static_cast<int>(std::lround((p.x + limit) * 2.f));
            const int z = static_cast<int>(std::lround((p.z + limit) * 2.f));
            int best = -1;
            float cost = std::numeric_limits<float>::infinity();
            for (int j = std::max(0, z - 2); j <= std::min(side - 1, z + 2); ++j)
            {
                for (int i = std::max(0, x - 2); i <= std::min(side - 1, x + 2); ++i)
                {
                    const int candidate = i + side * j;
                    const auto q = Position(candidate);
                    const float d = (p - q).LengthSquared();
                    if (m_free[candidate] && d < cost && Clear(p, q, clearance))
                    {
                        cost = d;
                        best = candidate;
                    }
                }
            }
            return best;
        }
        void Rebuild(int goal)
        {
            m_goal = goal;
            m_next.fill(-1);
            m_next[goal] = goal;
            std::array<int, nodes> queue{};
            int read = 0, write = 0;
            queue[write++] = goal;
            while (read < write)
            {
                const int current = queue[read++];
                const auto add = [&](int n)
                {
                    if (n >= 0 && n < nodes && m_free[n] && m_next[n] < 0)
                    {
                        m_next[n] = current;
                        queue[write++] = n;
                    }
                };
                if (current % side > 0)
                {
                    add(current - 1);
                }
                if (current % side < side - 1)
                {
                    add(current + 1);
                }
                add(current - side);
                add(current + side);
            }
        }

        std::vector<Hull> m_shapes;
        std::vector<Spark::TemplateTransform> m_pads;
        std::array<bool, nodes> m_free{};
        std::array<int, nodes> m_next{};
        int m_goal = -1;
    };
} // namespace Lumenreach
