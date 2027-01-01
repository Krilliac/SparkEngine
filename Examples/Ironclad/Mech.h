#pragma once

#include "Kit.h"
#include "Thermal.h"
#include <iostream>

namespace Ironclad::MechRig
{
    using namespace Alpine;

    constexpr Surface Ochre{Enamel, 0xf6ae21}, Saffron{Enamel, 0xffcc46}, Umber{Enamel, 0xb76313},
        Coal{Enamel, 0x282e34}, Iron{Steel, 0x373d43}, Brass{Steel, 0xd68b43}, Ivory{Enamel, 0xf6efd7},
        Copper{Steel, 0xb95124}, Lens{Glass, 0x0d3842}, Ice{Lamp, 0x68f8ff}, Burnt{Steel, 0x2a211f};
    constexpr Finish Plasma = static_cast<Finish>(20);
    constexpr float Link = 3.30f;

    inline float Dot(V a, V b)
    {
        return a.x * b.x + a.y * b.y + a.z * b.z;
    }
    inline float Length(V v)
    {
        return std::sqrt(Dot(v, v));
    }
    inline Frame Offset(Frame f, V p)
    {
        f.origin = f.Map(p);
        return f;
    }
    inline Frame Pitch(Frame f, float radians)
    {
        const float c = std::cos(radians), s = std::sin(radians);
        return {f.origin, f.x, f.y * c + f.z * s, f.z * c - f.y * s};
    }
    inline Frame Yaw(Frame f, float radians)
    {
        const float c = std::cos(radians), s = std::sin(radians);
        return {f.origin, f.x * c - f.z * s, f.y, f.z * c + f.x * s};
    }
    inline Frame Roll(Frame f, float radians)
    {
        const float c = std::cos(radians), s = std::sin(radians);
        return {f.origin, f.x * c + f.y * s, f.y * c - f.x * s, f.z};
    }

    // The toe-off and landing clocks are shared by the load integrator and the IK targets.
    inline V Foot(int side, float t, bool tracks = true)
    {
        V p{side == 0 ? 1.65f : -1.65f, .95f, -12};
        for (int step = side; step < 8; step += 2)
        {
            const float hit = 10.f + 2.f * step, u = std::clamp((t - hit + 1.82f) / 1.82f, 0.f, 1.f);
            if (u <= 0)
                break;
            const float rise = Ease(u * 2.3f);
            p.z = std::lerp(p.z, -9.f + 3.f * step, Ease((u - .06f) / .9f));
            p.y = std::lerp(p.y, .95f, rise) + 1.52f * rise * (1 - std::pow(u, 3.f)) -
                  (tracks ? .25f * Ease((t - hit + .06f) * 6.f) : 0.f);
        }
        return p;
    }

    // Mass-normalized damped shocks. Integrate at 120 Hz once, then sample the same
    // solution for offline frames, interactive playback and out-of-order seeks.
    struct Shock
    {
        float displacement = 0, velocity = 0;
        void Advance(float setPoint, float stiffness, float damping, float impulse = 0)
        {
            velocity += impulse + (stiffness * (setPoint - displacement) - damping * velocity) / 120.f;
            displacement += velocity / 120.f;
        }
    };
    struct Loads
    {
        float heave, sway, arm, recoil, twist;
    };
    inline Loads Suspension(float t, bool damaged)
    {
        static const auto history = []
        {
            std::array<Loads, 48 * 120 + 1> data{};
            Shock heave, sway, arm, recoil, twist;
            for (int i = 1; i <= 48 * 120; ++i)
            {
                const float now = i / 120.f;
                const float transfer = Foot(1, now).y - Foot(0, now).y;
                const bool landing = i >= 1200 && i <= 2880 && i % 240 == 0;
                const float stride = (Foot(1, now).z - Foot(0, now).z) / 3.f;
                sway.Advance(.39f * transfer, 75, 13);
                heave.Advance(.056f * std::abs(transfer), 112, 8.8f, landing ? -3.7f : 0.f);
                arm.Advance(.38f * stride * Ease((25.f - now) / 1.4f) + .04f * sway.velocity, 31, 5.2f);
                recoil.Advance(0, 65, 5.8f, i == 26 * 120 ? -2.5f : i == 31 * 120 ? -5.7f : i == 36 * 120 ? -4.f : 0.f);
                twist.Advance(0, 42, 5, i == 26 * 120 ? 2.3f : i == 31 * 120 ? -.65f : i == 36 * 120 ? .9f : 0.f);
                data[i] = {heave.displacement, sway.displacement, arm.displacement, recoil.displacement,
                           twist.displacement};
            }
            return data;
        }();
        const float sample = std::clamp(t * 120.f, 0.f, 5760.f);
        const int i = (std::min)(5759, int(sample));
        const auto& a = history[i];
        const auto& b = history[i + 1];
        const float f = sample - float(i);
        return {std::lerp(a.heave, b.heave, f), std::lerp(a.sway, b.sway, f), std::lerp(a.arm, b.arm, f),
                damaged ? std::lerp(a.recoil, b.recoil, f) : 0.f, damaged ? std::lerp(a.twist, b.twist, f) : 0.f};
    }

    struct Skeleton
    {
        V root, pelvis, chest, hip[2], knee[2], ankle[2], shoulder[2];
        Frame body;
        float time, damage, wake, fall, swing, bob;
    };

    inline Skeleton PoseAt(float t, unsigned flags = 0)
    {
        Skeleton pose{};
        t = pose.time = flags & 1u ? 0.f : std::clamp(t, 0.f, 48.f);
        const float damage = pose.damage = flags & 8u ? 0.f : t;
        const float wake = pose.wake = Ease((t - 1.4f) / 5.25f);
        const float fall = pose.fall = Ease((damage - 39.18f) / 2.55f);
        const Loads load = Suspension(t, (flags & 8u) == 0);
        pose.swing = load.arm;
        pose.bob = load.heave;
        const float launch = std::clamp(t - 8.f, 0.f, 2.f);
        const float brake = std::clamp(t - 23.5f, 0.f, 1.f);
        const float travel =
            .375f * launch * launch + 1.5f * std::clamp(t - 10.f, 0.f, 13.5f) + 1.5f * brake * (1 - .5f * brake);
        pose.root = {load.sway, 0, -12.f + travel};
        pose.pelvis = pose.root + Y * (4.24f + 2.41f * wake + load.heave - 4.48f * fall);
        for (int i = 0; i != 2; ++i)
        {
            const float side = i == 0 ? 1.f : -1.f;
            pose.hip[i] = pose.pelvis + X * (side * 1.3f);
            pose.ankle[i] = Foot(i, t, (flags & 4u) == 0);
            const V span = pose.ankle[i] - pose.hip[i], axis = Unit(span);
            // Intersection circle of the equal-radius links. Knees splay as the chassis falls.
            const V pole{side * (.105f + 1.4f * fall), 0, 1.f - .93f * fall};
            const V bend = Unit(pole - axis * Dot(pole, axis));
            const float radius = std::sqrt((std::max)(0.f, Link * Link - .25f * Dot(span, span)));
            pose.knee[i] = pose.hip[i] + span * .5f + bend * radius;
        }
        const float lean = .24f * (1 - wake) + load.recoil * .28f + 1.435f * fall;
        Frame spine = Pitch(Yaw({pose.pelvis}, load.twist - .24f * load.arm), lean);
        spine = Roll(spine, -.095f * load.sway + .22f * load.twist);
        pose.body = Offset(spine, {0, 3.35f + load.heave * .45f, 0});
        pose.chest = pose.body.origin;
        for (int i = 0; i != 2; ++i)
            pose.shoulder[i] = pose.body.Map({i == 0 ? 3.6f : -3.6f, .9f, 0});
        return pose;
    }

    // Chamfer the four profile corners and both rims of each cast panel.
    inline void Plate(const Model& m, V center, V size, Surface paint, float cut = .17f)
    {
        const float x = size.x * .5f, y = size.y * .5f, z = size.z * .5f;
        const float c = (std::min)(x, y) * cut;
        const float lip = (std::min)(z * .44f, c * .52f);
        const V ring[] = {{x - c, y, 0},   {-x + c, y, 0}, {-x, y - c, 0}, {-x, -y + c, 0},
                          {-x + c, -y, 0}, {x - c, -y, 0}, {x, -y + c, 0}, {x, y - c, 0}};
        const auto inset = [&](V p) { return V{p.x * (1 - lip / x), p.y * (1 - lip / y), 0}; };
        for (int i = 0; i != 8; ++i)
        {
            const V a = ring[i], b = ring[(i + 1) % 8];
            const V u = center - Z * (z - lip), v = center + Z * (z - lip);
            m.Quad(u + a, u + b, v + b, v + a, paint);
            for (float sign : {-1.f, 1.f})
            {
                const V base = sign > 0 ? v : u, top = center + Z * (sign * z);
                const V p = sign > 0 ? a : b, q = sign > 0 ? b : a;
                m.Quad(base + p, base + q, top + inset(q), top + inset(p), paint);
                m.Tri(top, top + inset(p), top + inset(q), paint);
            }
        }
    }

    inline void Ram(const Model& m, V a, V b, float r)
    {
        const V axis = Unit(b - a);
        const V end = a + axis * (std::min)(r * 8.f, .76f * Length(b - a));
        m.Tube(a, end, r, r, Iron, 12);
        m.Tube(a + axis * (.48f * r), end - axis * (.55f * r), r * 1.07f, r * 1.07f, Ochre, 12);
        m.Tube(end - axis * (.52f * r), end, r * 1.13f, r * 1.13f, Brass, 12);
        m.Tube(end, b, r * .64f, r * .64f, Chrome, 12);
        for (V p : {a, b})
            m.Tube(p - X * r * 1.21f, p + X * r * 1.21f, r * 1.23f, r * 1.23f, Gunmetal, 10);
    }

    // Sweep a continuous rubber hose. Parallel transport avoids a twist at near-vertical tangents.
    inline void Hose(const Model& m, V a, V b, V c, V d, float r, Surface skin = Black)
    {
        V ring[8]{}, u = {};
        for (int i = 0; i <= 12; ++i)
        {
            const float t = i / 12.f, w = 1 - t;
            const V p = a * (w * w * w) + b * (3 * w * w * t) + c * (3 * w * t * t) + d * (t * t * t);
            const V axis = Unit((b - a) * (w * w) + (c - b) * (2 * w * t) + (d - c) * (t * t));
            if (!i)
                u = std::abs(axis.y) < .95f ? Y : X;
            const V v = Unit(Cross(axis, u));
            u = Cross(v, axis);
            V next[8];
            for (int j = 0; j != 8; ++j)
            {
                const float angle = j * Tau / 8.f;
                next[j] = p + (u * std::cos(angle) + v * std::sin(angle)) * r;
            }
            if (i)
            {
                for (int j = 0; j != 8; ++j)
                {
                    const int k = (j + 1) % 8;
                    m.Quad(ring[j], ring[k], next[k], next[j], skin);
                }
            }
            std::copy_n(next, 8, ring);
        }
        m.Tube(a, a + Unit(b - a) * (r * 2.2f), r * 1.39f, r * 1.39f, Brass);
        m.Tube(d, d + Unit(c - d) * (r * 2.2f), r * 1.39f, r * 1.39f, Gunmetal);
    }

    // A rotary actuator faces local +Z. The witness stripe and fasteners turn with the gear.
    inline void Gear(Mesh& out, Frame f, float radius, float angle, Surface face = Iron)
    {
        const Model m{out, Roll(f, angle)};
        m.Tube({0, 0, -.14f}, {0, 0, .06f}, radius, radius, Gunmetal, 24);
        m.Tube({0, 0, .06f}, {0, 0, .09f}, radius * .83f, radius * .83f, face, 24);
        m.Tube({0, 0, .09f}, {0, 0, .16f}, radius * .49f, radius * .42f, Chrome, 16);
        m.Tube({0, 0, .16f}, {0, 0, .19f}, radius * .27f, radius * .27f, Iron, 8);
        for (int i = 0; i < 16; ++i)
        {
            const Model tooth{out, Roll(m.frame, Tau * i / 16.f)};
            tooth.Box({0, radius, 0}, {radius * .16f, radius * .19f, .135f}, i == 0 ? Ivory : Iron);
            if (i % 2 == 0)
                tooth.Tube({0, .66f * radius, .09f}, {0, .66f * radius, .135f}, radius * .086f, radius * .078f, Brass,
                           6);
        }
    }

    inline void Boot(Mesh& out, V ankle, float side)
    {
        const Model boot{out, {ankle}};
        Plate(boot, {0, -.61f, .2f}, {2.18f, .36f, 3.15f}, Iron, .37f);
        Plate(boot, {0, -.27f, 0}, {2.08f, .40f, 2.55f}, Umber);
        Plate(boot, {0, -.13f, -.17f}, {1.91f, .61f, 1.92f}, Coal, .4f);
        for (int pad = -4; pad <= 4; ++pad)
            boot.Box({0, -.87f, .2f + pad * .347f}, {2.05f, .16f, .25f}, Black);
        for (int toe = -1; toe <= 1; ++toe)
        {
            const float x = .707f * toe;
            const Model claw{out, Pitch(Offset(boot.frame, {x, -.19f, 1.24f}), .24f)};
            Plate(claw, {}, {.655f, .55f, 1.26f}, toe ? Ochre : Saffron, .4f);
            claw.Box({0, .28f, -.19f}, {.45f, .037f, .12f}, Iron);
            claw.Box({0, 0, .649f}, {.4f, .16f, .06f}, Iron);
        }
        boot.Tube({-.92f, 0, 0}, {.92f, 0, 0}, .48f, .48f, Gunmetal, 16);
        Gear(out, Yaw(Offset(boot.frame, {side * .95f, 0, 0}), side * Tau * .25f), .40f, 0, Umber);
    }

    inline void Leg(Mesh& out, const Skeleton& p, int i)
    {
        const float s = i == 0 ? 1.f : -1.f;
        const V hip = p.hip[i], knee = p.knee[i], ankle = p.ankle[i];
        Boot(out, ankle, s);
        const auto bone = [](V upper, V lower)
        {
            const V y = Unit(upper - lower), z = Unit(Cross(X, y));
            return Frame{lower, Cross(y, z), y, z};
        };
        const Model thigh{out, bone(hip, knee)}, shin{out, bone(knee, ankle)}, world{out, {{}}};
        for (const Model& boneModel : {thigh, shin})
        {
            boneModel.Tube({}, {0, Link, 0}, .49f, .52f, Iron, 16);
            for (float sign : {-1.f, 1.f})
                boneModel.Tube({sign * .46f, .32f, -.14f}, {sign * .46f, 2.88f, -.14f}, .13f, .13f, Chrome, 10);
        }
        Plate(thigh, {0, 1.94f, 0}, {1.44f, 1.7f, 1.4f}, Coal, .35f);
        Plate(thigh, {0, 2.03f, .64f}, {1.59f, 1.36f, .47f}, Ochre, .4f);
        Plate(thigh, {0, 1.22f, .61f}, {1.35f, .31f, .38f}, Umber);
        Plate(thigh, {0, .12f, .58f}, {1.64f, 1.12f, .83f}, Iron, .49f);
        Plate(thigh, {0, .12f, .94f}, {1.35f, .87f, .27f}, Saffron, .49f);
        thigh.Box({0, .11f, 1.08f}, {.76f, .16f, .034f}, Coal);
        thigh.Tube({-.8f, 0, 0}, {.8f, 0, 0}, .68f, .68f, Gunmetal, 20);
        Gear(out, Yaw(Offset(thigh.frame, {s * .86f, 0, 0}), s * Tau * .25f), .59f,
             2.5f * std::acos(std::clamp(Dot(thigh.frame.y, shin.frame.y), -1.f, 1.f)), Umber);
        Plate(shin, {0, 1.43f, 0}, {1.4f, 1.83f, 1.37f}, Coal, .36f);
        Plate(shin, {0, 1.54f, .68f}, {1.63f, 1.87f, .61f}, Ochre, .37f);
        Plate(shin, {0, .69f, .77f}, {1.66f, .47f, .51f}, Umber, .36f);
        for (int j = 0; j < 3; ++j)
            shin.Box({0, 1.75f + .17f * j, .994f}, {.9f - .14f * j, .088f, .046f}, Iron);
        for (float side : {-1.f, 1.f})
        {
            const float x = side * .65f;
            Ram(world, thigh.frame.Map({x, 1.7f, -.55f}), shin.frame.Map({x, 1.18f, -.58f}), .152f);
            Ram(world, shin.frame.Map({side * .81f, 1.91f, .37f}), ankle + V{side * .81f, 0, .73f}, .107f);
        }
        const V tail = shin.frame.Map({s * .59f, 1.84f, -.54f});
        for (float x : {1.f, 1.23f})
            Hose(world, thigh.frame.Map({s * .57f, 2.3f, -.63f}), thigh.frame.Map({s * x, 1.36f, -1.53f}),
                 shin.frame.Map({s * x, 2.49f, -1.31f}), tail + X * (s * (x - 1)), .075f);
    }

    // Panels released at authored break points follow a ballistic arc, two dissipative
    // bounces, and a finite slide. The rigid basis keeps panel trim attached during flight.
    inline Frame Debris(Frame f, float age, V speed, float spin, float rest, float turn, bool landFlat = false)
    {
        if (age <= 0)
            return f;
        const float h = f.origin.y - rest;
        const float contact = (speed.y + std::sqrt(speed.y * speed.y + 19.62f * h)) / 9.81f;
        const float air = (std::min)(age, contact);
        const float slide = std::clamp(age - contact, 0.f, .95f);
        const float travel = air + .45f * slide * (1.f - .5f * slide / .95f);
        f.origin = f.origin + V{speed.x * travel, speed.y * air - 4.905f * air * air, speed.z * travel};
        if (age >= contact)
        {
            const float v = (9.81f * contact - speed.y) * .19f;
            const float bounce = age - contact;
            const float dt = bounce < 2 * v / 9.81f ? bounce : bounce - 2 * v / 9.81f;
            const float vy = bounce < 2 * v / 9.81f ? v : v * .2f;
            f.origin.y = rest + (std::max)(0.f, dt * (vy - 4.905f * dt));
        }
        // Align the broad shoulder shell before its first floor contact.
        const float settle = Ease((age - contact + (landFlat ? .77f : .29f)) / .77f);
        return Roll(Pitch(f, std::lerp(spin * air, turn, settle)), spin * .49f * travel);
    }

    // Cut vinyl unit number on the shoulder and hatch.
    inline void Unit07(Model m, float size)
    {
        m.frame.x = m.frame.x * -1.f;
        for (float y : {-.39f, .39f})
            m.Box(V{-.31f, y, 0} * size, V{.43f, .125f, .025f} * size, Ivory);
        for (float x : {-.48f, -.14f})
            m.Box(V{x, 0, 0} * size, V{.12f, .67f, .025f} * size, Ivory);
        m.Box(V{.29f, .39f, 0} * size, V{.49f, .125f, .025f} * size, Ivory);
        m.Beam(V{.22f, -.45f, 0} * size, V{.48f, .34f, 0} * size, .025f * size, .132f * size, Ivory);
    }

    inline void Hand(Mesh& out, Frame wrist, float side, float curl)
    {
        const Model palm{out, wrist};
        palm.Tube({0, .16f, 0}, {0, -.28f, 0}, .42f, .46f, Chrome, 16);
        Plate(palm, {0, -.48f, .09f}, {1.25f, .76f, .86f}, Coal, .31f);
        Plate(palm, {0, -.48f, -.31f}, {1.22f, .59f, .27f}, Ochre, .39f);
        for (int digit = -1; digit <= 2; ++digit)
        {
            const bool thumb = digit == 2;
            Frame knuckle = Offset(wrist, thumb ? V{-side * .64f, -.26f, .05f} : V{digit * .405f, -.78f, .1f});
            if (thumb)
                knuckle = Roll(Yaw(knuckle, -side * 1.35f), -side * .56f);
            for (int j = 0; j != (thumb ? 2 : 3); ++j)
            {
                knuckle = Pitch(knuckle, -(.09f + curl * (.62f + .15f * j + .063f * digit)));
                const Model phalanx{out, knuckle};
                const float l = j ? .31f : .42f;
                phalanx.Tube({-.18f, 0, 0}, {.18f, 0, 0}, .117f, .117f, Chrome, 8);
                Plate(phalanx, {0, -l * .5f, 0}, {.328f, l * .92f, .32f}, j ? Gunmetal : Iron, .32f);
                phalanx.Box({0, -l * .52f, -.17f}, {.237f, l * .59f, .055f}, j == 0 ? Saffron : Black);
                knuckle = Offset(knuckle, {0, -l, 0});
            }
        }
    }

    inline void Arm(Mesh& out, Skeleton p, int i)
    {
        const float s = i == 0 ? 1.f : -1.f;
        const float age = i == 0 ? (std::max)(0.f, p.damage - 26.f) : 0.f;
        // Only the free-flight and damping clocks advance after separation.
        if (age > 0)
            p = PoseAt(26.f);
        const float loose = Ease(age / .73f);
        const Frame socket = Offset(p.body, {s * 3.6f, .9f, 0});
        const Frame joint = age > 0 ? Frame{{3.6f, 10.9f, 10.5f}} : socket;
        // The released arm rotates from shoulder-down onto its outer edge.
        const Frame pivot = Debris(joint, age, {3.46f, .35f, -1.8f}, -1.18f, 1.10f, -Tau * .25f);
        const float swing = s * p.swing + .25f * (1 - p.wake) + .17f * p.bob;
        // Brace outside the splaying knee before the chest tips down. Open the hand
        // and extend the wrist so the fingertips meet the deck on the final pitch.
        const float brace = Ease(p.fall * 2.f);
        const Frame upper = Pitch(Roll(pivot, s * (.135f * (1 - loose) + .895f * brace)), swing - .13f * p.fall);
        const float elbowAngle = -.51f - .31f * (1 - p.wake) + .46f * loose + .26f * p.fall +
                                 .39f * std::sin(age * 6) * std::exp(-1.6f * age) * Ease(3.f - age);
        const Frame lower = Pitch(Offset(upper, {0, -2.62f, 0}), elbowAngle);
        const Model bicep{out, upper}, forearm{out, lower}, world{out, {{}}};
        bicep.Tube({0, 0, 0}, {0, -2.61f, 0}, .64f, .49f, Iron, 16);
        Plate(bicep, {0, -1.4f, 0}, {1.39f, 1.47f, 1.51f}, Coal, .39f);
        Plate(bicep, {s * .62f, -1.46f, 0}, {.36f, 1.22f, 1.39f}, Umber, .46f);
        bicep.Tube({-.78f, -2.62f, 0}, {.78f, -2.62f, 0}, .69f, .69f, Gunmetal, 16);
        Gear(out, Yaw(Offset(upper, {s * .81f, -2.62f, 0}), s * Tau * .25f), .58f, elbowAngle * 4.f, Ochre);
        for (float x : {-.42f, .42f})
            Ram(world, upper.Map({x, -1.26f, .67f}), lower.Map({x, -1.22f, .75f}), .134f);
        for (float u : {.33f, .62f})
            Hose(world, upper.Map({s * u, -1.09f, -.56f}), upper.Map({s * u, -1.87f, std::lerp(-1.61f, -1.04f, loose)}),
                 lower.Map({s * u, -.61f, std::lerp(-1.73f, -1.04f, loose)}), lower.Map({s * u, -1.5f, -.59f}), .095f, u < .4f ? Copper : Black);

        Plate(forearm, {0, -1.46f, 0}, {1.57f, 2.1f, 1.58f}, Iron, .35f);
        Plate(forearm, {0, -1.4f, .69f}, {1.63f, 1.9f, .62f}, Ochre, .37f);
        Plate(forearm, {s * .8f, -1.51f, 0}, {.29f, 1.64f, 1.62f}, Saffron, .4f);
        for (int j = 0; j < 4; ++j)
        {
            const Model stripe{out, Roll(Offset(lower, {-.51f + .34f * j, -1.85f, 1.014f}), -.52f)};
            stripe.Box({}, {.164f, .47f, .046f}, Coal);
        }
        forearm.Tube({0, -2.41f, 0}, {0, -2.64f, 0}, .71f, .66f, Chrome, 16);
        Hand(out, Pitch(Offset(lower, {0, -2.64f, 0}), .093f * brace), s,
             (1 - brace) * (1 - loose) * (.12f + .72f * p.wake + .13f * std::sin(p.time * 2.1f) * p.wake));

        const Frame shell = Debris(joint, age, {5.4f, 4.1f, 3.4f}, 2.9f, 1.235f, Tau * .75f, true);
        const Model cap{out, shell};
        Plate(cap, {0, 0, 0}, {2.47f, 2.05f, 2.38f}, Coal, .43f);
        Plate(cap, {0, .26f, 0}, {2.58f, 1.96f, 2.47f}, Ochre, .4f);
        Plate(cap, {0, 0, 1.136f}, {2.34f, 1.69f, .34f}, Umber, .37f);
        Plate(cap, {0, .07f, 1.272f}, {2.09f, 1.39f, .16f}, Coal, .37f);
        Unit07({out, Offset(shell, {0, .08f, 1.37f})}, 1.17f);
        Gear(out, Yaw(Offset(shell, {1.32f * s, .14f, 0}), s * Tau * .25f), .81f, swing * 3.f, Umber);
        cap.Box({s * .38f, 1.258f, 0}, {.3f, .042f, 2.18f}, Ivory);
        for (float x : {-.82f, .82f})
        {
            cap.Tube({x, -.69f, 1.25f}, {x, -.69f, 1.345f}, .073f, .073f, Chrome, 6);
            cap.Box({x, .76f, 1.27f}, {.28f, .09f, .11f}, p.wake > .16f && !age && !p.fall ? Amber : Black);
        }
    }

    // A steel stator sits behind a twisted vane rotor. The first breach tears a sector
    // free, the second expels the hub and remaining vanes through the empty hatch.
    inline void Turbine(Mesh& out, const Skeleton& p)
    {
        const Model m{out, p.body};
        const float age = (std::max)(0.f, p.damage - 39.f);
        const auto state = Reactor(p.damage, 0);
        const bool breached = p.damage >= 36.f;
        const Surface glow = age > 0         ? Burnt
                             : p.wake < .15f ? Black
                                             : Surface{Plasma, breached ? 0xff4110u : 0x69efffu};
        const Frame center{{0, 10.f, 10.5f}};
        m.Tube({0, 0, 1.11f}, {0, 0, 1.33f}, 1.48f, 1.43f, Iron, 48);
        m.Tube({0, 0, 1.33f}, {0, 0, 1.4f}, 1.33f, 1.24f, Black, 48);
        m.Tube({0, 0, 1.4f}, {0, 0, 1.43f}, 1.08f, 1.08f, glow, 48);
        m.Tube({0, 0, 1.43f}, {0, 0, 1.45f}, .72f, .75f, Iron, 32);
        const Frame hub =
            Debris(Offset(age > 0 ? center : p.body, {0, 0, 1.7f}), age, {-3.f, 5.2f, 7.3f}, 3.9f, .43f, .42f);
        const Model axle{out, hub};
        axle.Tube({0, 0, -.26f}, {0, 0, .08f}, .49f, .41f, Gunmetal, 24);
        axle.Tube({0, 0, .08f}, {0, 0, .14f}, .38f, .35f, Brass, 24);
        axle.Tube({0, 0, .14f}, {0, 0, .2f}, .29f, .22f, glow, 24);

        for (int i = 0; i < 24; ++i)
        {
            const float angle = i * Tau / 24.f;
            // Heat-softened stator mounts creep under gravity. Their permanent
            // displacement remains after the exposed metal resolidifies.
            const float flow = Reactor(std::min(39.f, p.damage), 0).melt;
            auto mount = Roll(p.body, angle);
            mount.origin = mount.origin - Y * (flow * (.22f + .64f * Sample(i+410)));
            const Model rim{out, mount};
            rim.Box({0, 1.24f, 1.62f}, {.31f, .245f, .49f}, i % 3 ? Gunmetal : Brass);
            rim.Tube({0, 1.24f, 1.86f}, {0, 1.24f, 1.918f}, .061f, .057f, i % 3 ? Chrome : Coal, 6);
            rim.Box({0, 1.065f, 1.63f}, {.235f, .067f, .364f}, i % 2 ? Copper : glow);

            const float release = i % 3 == 1 ? 36.f : 39.f;
            const float bladeAge = (std::max)(0.f, p.damage - release);
            const float clock = p.time - bladeAge;
            const float phase = angle + p.wake * (clock * 3.84f + .91f * std::sin(clock * 1.6f)) +
                                (p.damage > 36.f ? 4.7f * (clock - 36.f) : 0.f);
            const auto metal = Reactor(std::min(p.damage, release), 0);
            const Frame axis = Roll(bladeAge > 0 ? center : p.body, phase);
            const float warp = metal.melt * (.24f + .92f * Sample(i+701));
            const V speed = axis.y * (3.f + 2.f * Sample(i + 25)) + V{0, 2.f, 3.5f + 5.f * Sample(i + 98)};
            const Model vane{out, Debris(Offset(axis, {0, .73f, 1.67f + warp*.3f}), bladeAge, speed, 3.6f, .13f, Tau * .25f)};
            vane.Prism({-.073f, -.31f, -.065f}, {.042f, -.31f, -.056f}, {.246f - warp*.6f, .272f - warp*.38f, .09f + warp*.37f}, {.036f, .289f, .084f},
                       {0, 0, .057f}, i % 3 ? Chrome : Brass);
            vane.Box({.02f, -.19f, .084f}, {.06f, .092f, .05f},
                     state.melt > .04f ? Surface{static_cast<Finish>(21), 0xff7e20} : glow);
        }
    }

    inline void Breastplate(Mesh& out, const Skeleton& p)
    {
        const float age = (std::max)(0.f, p.damage - 31.f);
        const Frame base = age > 0 ? Frame{{0, 10, 10.5f}} : p.body;
        for (float s : {-1.f, 1.f})
        {
            for (float h : {-1.f, 1.f})
            {
                const V velocity{s * (3.87f + h * 1.68f), 2.9f + h * 3.55f, 4.2f + s * 1.42f + h * 1.53f};
                const Frame mount = Offset(base, {s * .784f, h * .739f, 2.153f});
                const Model panel{out, Debris(mount, age, velocity, s * h * 2.4f, .214f, s * h * Tau * .25f)};
                Plate(panel, {}, {1.53f, 1.43f, .38f}, h > 0 ? Ochre : Umber, .31f);
                // The four pieces of the hazard diamond remain on the torn panels.
                const Model stripe{out, Roll(Offset(panel.frame, {-s * .16f, -h * .12f, .197f}), -s * h * Tau * .125f)};
                stripe.Box({}, {1.44f, .34f, .029f}, Coal);
                stripe.Box({0, h * .039f, .023f}, {1.37f, .116f, .023f}, Ivory);
                for (float u : {-.38f, .38f})
                    panel.Tube({s * .594f, u, .18f}, {s * .594f, u, .225f}, .065f, .06f, Gunmetal, 6);
            }
            const Model cheek{out, Yaw(Offset(p.body, {s * 1.98f, .05f, 1.28f}), s * .37f)};
            Plate(cheek, {}, {.99f, 2.92f, .92f}, Ochre, .6f);
            Plate(cheek, {0, .25f, .46f}, {.76f, 1.9f, .17f}, Iron, .4f);
            for (int j = 0; j < 7; ++j)
            {
                const Model vent{out, Pitch(Offset(cheek.frame, {0, -.39f + .19f * j, .567f}), .33f)};
                vent.Box({}, {.593f, .083f, .193f}, Gunmetal);
            }
            cheek.Box({0, .992f, .564f}, {.42f, .109f, .063f}, p.wake > .26f && !p.fall ? White : Black);
            cheek.Box({0, -.923f, .469f}, {.52f, .115f, .029f}, Ivory);
        }
    }

    inline void Helmet(Mesh& out, const Skeleton& p)
    {
        const float scan = p.wake * (1 - p.fall) * (.28f * std::sin(p.time * .91f) + .12f * std::sin(p.time * 1.78f));
        const Frame head = Pitch(Yaw(Offset(p.body, {0, 2.61f, .54f}), scan),
                                 .51f * (1 - p.wake) + .08f * std::cos(p.time * 1.64f) + .18f * p.fall);
        const Model m{out, head};
        const bool powered = p.time >= 1.36f && p.damage < 39.f;
        const Surface optic = !powered ? Black : p.damage >= 36 ? Tail : Ice;
        m.Tube({0, -1.25f, -.09f}, {0, -.4f, -.09f}, .77f, .61f, Chrome, 16);
        Plate(m, {0, .01f, 0}, {2.15f, 1.57f, 1.69f}, Coal, .49f);
        Plate(m, {0, .372f, -.02f}, {2.38f, 1.06f, 1.96f}, Ochre, .61f);
        Plate(m, {0, -.117f, .851f}, {2.11f, .681f, .52f}, Iron, .66f);
        Plate(m, {0, -.085f, 1.108f}, {1.88f, .433f, .116f}, Lens, .65f);
        Plate(m, {0, .208f, 1.004f}, {2.23f, .238f, .46f}, Saffron, .58f);
        m.Box({0, -.075f, 1.172f}, {1.647f, .087f, .026f}, optic);
        m.Box({-.28f + scan, -.075f, 1.211f}, {.346f, .206f, .07f}, optic);
        m.Box({0, .919f, 0}, {.216f, .046f, 1.612f}, Ivory);
        Plate(m, {0, -.61f, .676f}, {1.17f, .545f, .659f}, Umber, .44f);
        for (int j = -2; j <= 2; ++j)
            m.Box({.16f * j, -.63f, 1.016f}, {.082f, .299f, .058f}, Black);
        for (float s : {-1.f, 1.f})
        {
            Gear(out, Yaw(Offset(head, {s * 1.128f, -.19f, 0}), s * Tau * .25f), .422f, .3f + scan, Coal);
            Hose(m, {s * .49f, -.61f, .76f}, {s * 1.023f, -.76f, 1.029f}, {s * 1.28f, -.78f, .216f},
                 {s * 1.091f, -.46f, .041f}, .096f);
            m.Tube({s * 1.012f, .25f, -.44f}, {s * 1.21f, .918f, -.58f}, .13f, .103f, Iron);
            m.Tube({s * 1.21f, .918f, -.58f}, {s * 1.26f, 1.21f - s * .16f, -.683f}, .055f, .034f, Chrome);
        }
    }

    inline void Torso(Mesh& out, const Skeleton& p)
    {
        const Model m{out, p.body}, pelvis{out, {p.pelvis}};
        Plate(pelvis, {}, {3.41f, 1.48f, 2.05f}, Iron, .42f);
        Plate(pelvis, {0, -.09f, .971f}, {2.53f, 1.3f, .517f}, Ochre, .57f);
        Plate(pelvis, {0, -.12f, 1.211f}, {1.52f, .99f, .19f}, Coal, .52f);
        Unit07({out, Offset(pelvis.frame, {0, -.115f, 1.328f})}, .81f);
        m.Tube({0, -3.44f, 0}, {0, -1.41f, 0}, 1.06f, 1.31f, Iron, 24);
        for (int i = 0; i < 4; ++i)
        {
            const float y = -2.613f + .24f * i;
            m.Tube({0, y, 0}, {0, y + .139f, 0}, 1.28f, 1.28f, i % 2 ? Black : Gunmetal, 24);
        }
        Plate(m, {0, 0, -.31f}, {4.88f, 3.54f, 2.93f}, Coal, .33f);
        Plate(m, {0, 1.54f, -.04f}, {4.34f, .59f, 2.984f}, Umber, .48f);
        Plate(m, {0, -1.54f, 1.17f}, {3.74f, .41f, .91f}, Gunmetal, .44f);
        Plate(m, {0, .25f, -1.85f}, {3.93f, 3.29f, 1.28f}, Iron, .37f);
        for (int j = -5; j <= 5; ++j)
            m.Box({0, .24f + .213f * j, -2.529f}, {1.642f, .109f, .146f}, Gunmetal);

        for (float s : {-1.f, 1.f})
        {
            const bool lost = s > 0 && p.damage > 26.f;
            Ram({out, {{}}}, p.pelvis + V{s * 1.13f, .24f, .879f}, p.body.Map({s * 1.71f, -1.12f, .83f}), .171f);
            m.Tube({s * 2.12f, .9f, 0}, {s * 2.82f, .9f, 0}, .86f, .74f, Gunmetal, 16);
            Gear(out, Yaw(Offset(p.body, {s * 2.87f, .9f, 0}), s * Tau * .25f), .68f, -p.swing, lost ? Burnt : Coal);
            for (int j = 0; j < 3; ++j)
            {
                const float v = j * .226f;
                const float decay = lost ? (1 - std::exp(-3 * (p.damage - 26))) : 0.f;
                const float flap = lost ? std::sin((p.damage - 26) * 11) * (1 - decay) : 0.f;
                Hose(m, {s * 1.33f, 1.61f, -.32f - v}, {s * 1.797f, 2.59f, -.48f - v},
                     {s * 2.98f, 2.53f - 2.43f * decay, -.218f - v},
                     {s * (3.36f + .34f * flap), 1.56f - decay * (2.5f + v), -.23f - v}, .091f,
                     j == 1 ? Copper : Black);
            }
            for (float x : {1.33f, 1.76f})
                Hose(m, {s * x, -1.31f, -.53f}, {s * (x + .87f), -1.89f, -1.37f}, {s * 1.87f, -3.03f, -.32f},
                     {s * .96f, -2.65f, x - 1.3f}, .139f, x > 1.5f ? Copper : Black);
            const V pipe{s * 1.48f, 0, -2.06f};
            m.Tube(pipe - Y * 1.38f, pipe + Y * 2.69f, .388f, .388f, Gunmetal, 16);
            m.Tube(pipe + Y * 2.69f, pipe + Y * 2.798f, .431f, .419f, Brass, 16);
            m.Tube(pipe + Y * 2.798f, pipe + Y * 2.815f, .35f, .35f, Black, 16);
            for (int j = 0; j < 5; ++j)
            {
                const float y = .92f + j * .25f;
                m.Tube(pipe + Y * y, pipe + Y * (y + .139f), .42f, .42f, j % 2 ? Umber : Iron, 16);
            }
        }
        Helmet(out, p);
        Turbine(out, p);
        Breastplate(out, p);
    }
} // namespace Ironclad::MechRig

namespace Ironclad
{
    // Pure append. The caller owns upload storage and rebuilds the DXR acceleration structure.
    inline void BuildMech(Mesh& out, float t, unsigned flags)
    {
        const auto pose = MechRig::PoseAt(t, flags);
        MechRig::Torso(out, pose);
        for (int i = 0; i != 2; ++i)
        {
            MechRig::Leg(out, pose, i);
            MechRig::Arm(out, pose, i);
        }
    }

    inline void CheckMech()
    {
        using namespace MechRig;
        float maxError = 0;
        for (int frame = 0; frame <= 48 * 120; ++frame)
        {
            const Skeleton p = PoseAt(frame / 120.f);
            for (int i = 0; i < 2; ++i)
            {
                const float a = std::abs(Length(p.hip[i] - p.knee[i]) - Link);
                const float b = std::abs(Length(p.knee[i] - p.ankle[i]) - Link);
                if (!(a < .001f && b < .001f))
                    throw std::runtime_error(std::format("Leg {} IK at sample {}: {}, {} m", i, frame, a, b));
                maxError = (std::max)({maxError, a, b});
            }
        }
        for (int step = 0; step < 8; ++step)
        {
            const int side = step % 2;
            const float t = 10.f + step * 2.f;
            const V planted{side ? -1.65f : 1.65f, .70f, -9.f + 3.f * step};
            if (!(PoseAt(t - .8f).ankle[side].y > 2.f && Length(PoseAt(t + .2f).ankle[side] - planted) < .001f &&
                  Length(PoseAt(t + 2.f).ankle[side] - planted) < .001f &&
                  Length(PoseAt(t + .2f, 4).ankle[side] - (planted + Y * .25f)) < .001f))
                throw std::runtime_error("Lift or loaded foot lock failed");
        }

        const Skeleton rest = PoseAt(26), down = PoseAt(48), intact = PoseAt(48, 8);
        if (!(Length(rest.root - V{0, 0, 10.5f}) < .01f && rest.chest.y > 9.95f && down.chest.y < 3 &&
              intact.chest.y > 9.95f && PoseAt(48, 1).chest.y < 8 && PoseAt(10.16f).bob < -.08f))
            throw std::runtime_error("Suspension, travel, collapse or override failed");

        // Compare actual rendered vertices, including the detached shoulder trim.
        Mesh mesh, settled;
        Arm(settled, PoseAt(32), 0);
        Arm(mesh, down, 0);
        if (settled.empty() || mesh.size() != settled.size())
            throw std::runtime_error("Detached arm topology");
        bool numberUp = false;
        for (size_t i = 0; i < mesh.size(); ++i)
        {
            const V v = mesh[i].p;
            if (!(Length(v - settled[i].p) < .0001f) || v.y < -.001f)
                throw std::runtime_error(std::format("Detached arm moved or sank at {}, {}, {}", v.x, v.y, v.z));
            if (v.x > 11 && mesh[i].tint == Ivory.tint && v.y > 2.55f)
                numberUp = true;
        }
        for (int i = 0; i <= 60; ++i)
        {
            mesh.clear();
            Arm(mesh, PoseAt(27.5f + i / 60.f), 0);
            for (const auto& v : mesh)
                if (v.p.x > 11 && v.p.y < -.001f)
                    throw std::runtime_error("Shoulder crossed deck during bounce");
        }
        if (!numberUp)
            throw std::runtime_error("Shoulder unit number buried");
        for (int sample = 0; sample <= 12; ++sample)
        {
            const Skeleton p = PoseAt(39.f + sample * .25f);
            mesh.clear();
            Arm(mesh, p, 1);
            float lowest = 20.f;
            for (const auto& v : mesh)
            {
                lowest = (std::min)(lowest, v.p.y);
                if (Length(v.p - p.knee[1]) < 1.16f)
                    throw std::runtime_error("Arm crossed splayed knee");
            }
            if (!(lowest >= -.001f && (p.fall < 1 || lowest < .08f)))
                throw std::runtime_error(std::format("Bracing hand deck clearance {} m at {} s", lowest, p.time));
        }
        size_t count = 0;
        for (float t : {0.f, 7.f, 10.3f, 26.6f, 31.55f, 36.4f, 39.4f, 42.f, 48.f})
        {
            mesh.clear();
            BuildMech(mesh, t, 0);
            if (mesh.empty() || mesh.size() >= 800000 || mesh.size() % 3 || (count && mesh.size() != count))
                throw std::runtime_error("Mech topology or vertex budget");
            count = mesh.size();
            for (const auto& vertex : mesh)
                if (!(std::abs(Dot(vertex.n, vertex.n) - 1.f) < .001f &&
                      std::isfinite(vertex.p.x + vertex.p.y + vertex.p.z)))
                    throw std::runtime_error(std::format("Mech position or normal at {} s", t));
        }
        std::cout << std::format("Ironclad {} triangles, max IK length drift {:.6f} m, final chest {:.2f} m\n",
                                 count / 3, maxError, down.chest.y);
    }
} // namespace Ironclad
