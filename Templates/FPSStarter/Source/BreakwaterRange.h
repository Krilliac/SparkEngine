#pragma once

#include <Spark/TemplateSceneBindings.h>
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <numbers>
#include <optional>
#include <string_view>
#include <vector>

// Template-local kinematic queries. The installed SDK supplies entity transforms,
// and the authored hulls below stay in each model's unscaled object coordinates.
namespace Breakwater
{
    struct Point
    {
        float x, z;

        Point operator+(Point q) const { return {x + q.x, z + q.z}; }
        Point operator-(Point q) const { return {x - q.x, z - q.z}; }
        Point operator*(float t) const { return {x * t, z * t}; }
        float Dot(Point q) const { return x * q.x + z * q.z; }
    };

    struct Vertex
    {
        float x, y, z;
    };

    struct Box
    {
        Point center, half;
        float bottom, top;
        float c, s;

        Point Local(Point v) const { return {v.x * c - v.z * s, v.x * s + v.z * c}; }
        Point World(Point v) const { return {v.x * c + v.z * s, -v.x * s + v.z * c}; }
        Point Nearest(Point p) const { return {std::clamp(p.x, -half.x, half.x), std::clamp(p.z, -half.z, half.z)}; }

        static Box Place(const Spark::TemplateTransform& pose, Vertex a, Vertex b)
        {
            const float yaw = pose.rotY * std::numbers::pi_v<float> / 180.0f;
            const float lo = a.y * pose.scaleY;
            const float hi = b.y * pose.scaleY;
            Box box{{pose.posX, pose.posZ},
                    {std::abs((b.x - a.x) * pose.scaleX) * .5f, std::abs((b.z - a.z) * pose.scaleZ) * .5f},
                    pose.posY + std::min(lo, hi),
                    pose.posY + std::max(lo, hi),
                    std::cos(yaw),
                    std::sin(yaw)};
            box.center = box.center + box.World({(a.x + b.x) * pose.scaleX * .5f, (a.z + b.z) * pose.scaleZ * .5f});
            return box;
        }

        static Box Target(const Spark::TemplateTransform& pose)
        {
            // The template damage volume grows upwards from a ground pivot and is axis aligned.
            return {{pose.posX, pose.posZ},
                    {std::max(.05f, std::abs(pose.scaleX) * .5f), std::max(.05f, std::abs(pose.scaleZ) * .5f)},
                    pose.posY,
                    pose.posY + std::max(.05f, std::abs(pose.scaleY)),
                    1.f,
                    0.f};
        }

        std::optional<float> Entry(Vertex origin, Vertex direction) const
        {
            const Point p = Local(Point{origin.x, origin.z} - center);
            const Point d = Local({direction.x, direction.z});
            float nearT = 0.f, farT = std::numeric_limits<float>::max();
            const auto slab = [&](float pos, float step, float minimum, float maximum)
            {
                if (std::abs(step) < 1.e-6f)
                {
                    return pos >= minimum && pos <= maximum;
                }
                const float a = (minimum - pos) / step, b = (maximum - pos) / step;
                nearT = std::max(nearT, std::min(a, b));
                farT = std::min(farT, std::max(a, b));
                return nearT <= farT;
            };
            if (slab(p.x, d.x, -half.x, half.x) && slab(p.z, d.z, -half.z, half.z) &&
                slab(origin.y, direction.y, bottom, top))
            {
                return nearT;
            }
            return std::nullopt;
        }
    };

    struct Contact
    {
        float time = 1.f;
        Point normal{};
        void Consider(float t, Point n)
        {
            if (t >= 0.f && t <= time)
            {
                time = t;
                normal = n;
            }
        }
    };

    // A 30 cm player radius plus the authored controller's 8 cm skin.
    inline constexpr float clearance = .38f;
    inline constexpr float epsilon = .0001f;

    // Against the Minkowski sum of a local rectangle and a disk. Face strips and
    // corner arcs are disjoint, so motion grazes a corner without an invisible square lip.
    inline void Sweep(const Box& box, Point start, Point delta, Contact& hit)
    {
        const Point p = box.Local(start - box.center), d = box.Local(delta);
        const Point h = box.half;
        const float speed2 = d.Dot(d);
        if (speed2 < 1.e-12f)
        {
            return;
        }
        for (float sign : {-1.f, 1.f})
        {
            if (d.x * sign < 0.f)
            {
                const float t = (sign * (h.x + clearance) - p.x) / d.x;
                if (std::abs(p.z + t * d.z) <= h.z)
                {
                    hit.Consider(t, box.World({sign, 0.f}));
                }
            }
            if (d.z * sign < 0.f)
            {
                const float t = (sign * (h.z + clearance) - p.z) / d.z;
                if (std::abs(p.x + t * d.x) <= h.x)
                {
                    hit.Consider(t, box.World({0.f, sign}));
                }
            }
            for (float other : {-1.f, 1.f})
            {
                const Point diff = p - Point{sign * h.x, other * h.z};
                const float dot = diff.Dot(d);
                const float disc = dot * dot - speed2 * (diff.Dot(diff) - clearance * clearance);
                if (dot >= 0.f || disc <= 0.f)
                {
                    continue;
                }
                const float t = (-dot - std::sqrt(disc)) / speed2;
                const Point normal = diff + d * t;
                if (normal.x * sign >= 0.f && normal.z * other >= 0.f)
                {
                    hit.Consider(t, box.World(normal * (1.f / clearance)));
                }
            }
        }
    }

    inline Point PushOut(const Box& box, Point pos)
    {
        const Point p = box.Local(pos - box.center);
        const Point d = p - box.Nearest(p);
        const float dist2 = d.Dot(d);
        if (dist2 >= clearance * clearance)
        {
            return pos;
        }
        if (dist2 > 1.e-12f)
        {
            return pos + box.World(d * ((clearance + epsilon) / std::sqrt(dist2) - 1.f));
        }
        // Centers inside a hull have no radial normal. Use the shortest face exit.
        Point q = p;
        if (box.half.x - std::abs(p.x) < box.half.z - std::abs(p.z))
        {
            q.x = std::copysign(box.half.x + clearance + epsilon, p.x);
        }
        else
        {
            q.z = std::copysign(box.half.z + clearance + epsilon, p.z);
        }
        return box.center + box.World(q);
    }

    class Range
    {
      public:
        bool Bind(const Spark::ITemplateSceneService& scene, Spark::TemplateSceneSessionId session,
                  Spark::TemplateSceneBindings* bindings = nullptr)
        {
            *this = {};
            // Older arenas use the same prop names for different meshes.
            const auto marker = scene.FindEntity(session, "Breakwater 07");
            if (marker == Spark::InvalidTemplateEntity || !scene.HasMeshRenderer(session, marker) ||
                !scene.HasTransform(session, marker))
            {
                return false;
            }
            for (const auto name : {"Left Lane Cover", "Right Lane Cover", "Left Midfield Cover",
                                    "Right Midfield Cover", "Left Spawn Cover", "Right Spawn Cover", "Command Cover",
                                    "Training Rifle Display", "Training Rifle Display Right", "Left Lane Target",
                                    "Right Lane Target", "Left Distance Target", "Right Distance Target",
                                    "Close Reflex Target", "Telemetry Console", "Dispatch Bunker", "Supply Gantry"})
            {
                const auto id = scene.FindEntity(session, name);
                Spark::TemplateTransform pose{};
                if (id != Spark::InvalidTemplateEntity && scene.HasMeshRenderer(session, id) &&
                    (bindings ? bindings->Read(id, pose) : scene.GetTransform(session, id, pose)))
                {
                    Add(name, pose);
                }
            }
            return true;
        }

        void Add(std::string_view name, const Spark::TemplateTransform& pose)
        {
            if (!std::isfinite(pose.posX) || !std::isfinite(pose.posY) || !std::isfinite(pose.posZ) ||
                !std::isfinite(pose.rotY) || !std::isfinite(pose.scaleX) || !std::isfinite(pose.scaleY) ||
                !std::isfinite(pose.scaleZ) || pose.scaleX == 0.f || pose.scaleY == 0.f || pose.scaleZ == 0.f)
            {
                return;
            }
            const auto wall = [&](Vertex a, Vertex b) { m_walls.push_back(Box::Place(pose, a, b)); };
            const auto sight = [&](Vertex a, Vertex b) { m_sight.push_back(Box::Place(pose, a, b)); };
            if (name.ends_with(" Cover"))
            {
                wall({-.473f, 0.f, -.214f}, {.473f, .6795f, .204f});
                sight({-.473f, 0.f, -.204f}, {.473f, .115f, .204f});
                sight({-.444f, .112f, -.15f}, {.444f, .634f, .162f});
                sight({-.413f, .5865f, -.1365f}, {.413f, .6795f, .1585f});
            }
            else if (name.starts_with("Training Rifle Display"))
            {
                wall({-.8f, 0.f, -.245f}, {.8f, 1.2f, .3695f});
                sight({-.8f, 0.f, -.245f}, {.8f, .14f, .245f});
                sight({-.8f, .14f, -.095f}, {.8f, 1.2f, .15f});
            }
            else if (name.ends_with(" Target") && name != "Damageable Target")
            {
                // A lane marker's stem is narrow. Keep the gaps below its placard open to shots.
                wall({-.338f, 0.f, -.338f}, {.338f, 1.0015f, .338f});
                sight({-.338f, 0.f, -.338f}, {.338f, .135f, .338f});
                sight({-.059f, .135f, -.06f}, {.059f, .46f, .06f});
                sight({-.2935f, .43f, -.085f}, {.2935f, .916f, .083f});
            }
            else if (name == "Telemetry Console")
            {
                wall({-.7f, 0.f, -.45f}, {.7f, 2.1085f, .45f});
                sight({-.7f, 0.f, -.45f}, {.7f, 1.15f, .45f});
                sight({-.54f, 1.33f, -.33f}, {.54f, 2.02f, .33f});
            }
            else if (name == "Dispatch Bunker")
            {
                wall({-3.6f, 0.f, -2.85f}, {3.6f, 5.59f, 2.85f});
                sight({-3.6f, 0.f, -2.7f}, {3.6f, .3f, 2.7f});
                sight({-3.24f, .3f, -2.3f}, {3.24f, 2.65f, 2.3f});
                sight({-3.6f, 2.65f, -2.7f}, {3.6f, 3.04f, 2.7f});
            }
            else if (name == "Supply Gantry")
            {
                m_landing = Box::Place(pose, {-3.6f, 0.f, -1.8f}, {3.6f, .16f, 1.8f});
                m_sight.push_back(*m_landing);
                for (float x : {-3.f, 3.f})
                {
                    // The post feet reach 40 cm, above the 35 cm walking step.
                    wall({x - .4f, .16f, -.6f}, {x + .4f, 4.8f, .6f});
                    sight({x - .4f, .16f, -.6f}, {x + .4f, .4f, .6f});
                    sight({x - .19f, .4f, -.54f}, {x + .19f, 4.8f, .54f});
                }
                // Offset shelving. The center passage is open below the hanging ring.
                wall({-2.205f, .175f, -1.175f}, {-.75f, 2.725f, -.325f});
                for (float y : {.4f, 1.2f, 2.f})
                {
                    sight({-2.205f, y, -1.175f}, {-.755f, y + .1f, -.325f});
                    sight({-2.f, y + .1f, -1.05f}, {-.85f, y + .455f, -.45f});
                }
                for (float x : {-2.15f, -.8f})
                {
                    sight({x - .05f, .175f, -1.15f}, {x + .05f, 2.725f, -.4f});
                }
            }
        }

        float Floor(Point pos) const
        {
            if (m_landing)
            {
                const Point p = m_landing->Local(pos - m_landing->center);
                if (std::abs(p.x) <= m_landing->half.x && std::abs(p.z) <= m_landing->half.z)
                {
                    return m_landing->top;
                }
            }
            return 0.f;
        }

        bool SeesTarget(Vertex origin, Vertex direction, const Spark::TemplateTransform& target) const
        {
            const auto t = Box::Target(target).Entry(origin, direction);
            if (!t)
            {
                return false;
            }
            for (const auto& box : m_sight)
            {
                if (const auto hit = box.Entry(origin, direction); hit && *hit < *t)
                {
                    return false;
                }
            }
            return true;
        }

        // The lowest authored barrier is 1.087 m. A ground jump peaks at 0.845 m,
        // so the player cannot clear any of these bases. The 16 cm gantry landing
        // is separately walkable. No overhead assembly can reach the jumping head.
        Point Move(Point pos, Point& velocity, float dt, const Spark::TemplateTransform* liveTarget) const
        {
            const auto visit = [&](auto&& fn)
            {
                for (const auto& wall : m_walls)
                {
                    fn(wall);
                }
                if (liveTarget)
                {
                    fn(Box::Target(*liveTarget));
                }
            };
            for (int pass = 0; pass < 4; ++pass)
            {
                const Point previous = pos;
                visit([&](const Box& b) { pos = PushOut(b, pos); });
                if (pos.x == previous.x && pos.z == previous.z)
                {
                    break;
                }
            }
            for (int pass = 0; pass < 4 && dt > 0.f; ++pass)
            {
                const Point delta = velocity * dt;
                Contact hit{};
                visit([&](const Box& b) { Sweep(b, pos, delta, hit); });
                pos = pos + delta * hit.time;
                if (hit.normal.Dot(hit.normal) < .5f)
                {
                    break;
                }
                pos = pos + hit.normal * epsilon;
                velocity = velocity - hit.normal * std::min(0.f, velocity.Dot(hit.normal));
                dt *= 1.f - hit.time;
            }
            const auto limit = [](float& coord, float& speed)
            {
                coord = std::clamp(coord, -24.f, 24.f);
                if (std::abs(coord) == 24.f && coord * speed > 0.f)
                {
                    speed = 0.f;
                }
            };
            limit(pos.x, velocity.x);
            limit(pos.z, velocity.z);
            return pos;
        }

      private:
        std::vector<Box> m_walls;
        std::vector<Box> m_sight;
        std::optional<Box> m_landing;
    };
} // namespace Breakwater
