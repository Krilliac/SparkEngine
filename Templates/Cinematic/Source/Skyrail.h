/**
 * @file Skyrail.h
 * @brief Skyrail Express shooting script, sampled at an editorial frame.
 */
#pragma once
#include <Spark/ITemplateSceneService.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <string_view>

namespace Skyrail
{
    inline constexpr int FramesPerSecond = 24;
    inline constexpr int Frames = 12 * FramesPerSecond;
    inline constexpr float Degrees = 180.f / std::numbers::pi_v<float>;

    struct Point
    {
        float x, y, z;
        constexpr Point operator+(Point q) const { return {x + q.x, y + q.y, z + q.z}; }
        constexpr Point operator-(Point q) const { return {x - q.x, y - q.y, z - q.z}; }
        constexpr Point operator*(float t) const { return {x * t, y * t, z * t}; }
    };
    constexpr Point Mix(Point a, Point b, float t)
    {
        return a + (b - a) * t;
    }
    constexpr float Ease(float t)
    {
        t = std::clamp(t, 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }

    // Metres, metres per frame, signed bank in degrees. The route crosses the three
    // arches on frames 30, 70 and 110, then the gate at 155.
    struct Waypoint
    {
        int frame;
        Point at, velocity;
        float bank;
    };
    inline constexpr std::array<Waypoint, 15> Flight{{
        {0, {0.f, 7.f, 0.f}, {0.f, 0.f, 0.4f}, 0.f},
        {30, {0.f, 7.3f, 12.f}, {-0.03f, 0.03f, 0.4f}, 12.f},
        {49, {-1.75f, 7.9f, 19.6f}, {-0.08f, 0.014f, 0.4f}, 0.f},
        {70, {-2.f, 7.15f, 28.f}, {0.075f, -0.076f, 0.4f}, -24.f},
        {90, {0.2f, 6.2f, 36.f}, {0.125f, 0.f, 0.4f}, -8.f},
        {110, {2.f, 7.12f, 44.f}, {0.025f, 0.075f, 0.4f}, 21.f},
        {128, {1.23f, 7.7f, 51.2f}, {-0.085f, -0.018f, 0.4f}, 7.f},
        {148, {0.f, 7.08f, 59.2f}, {0.f, -0.023f, 0.4f}, -8.f},
        {155, {0.f, 7.f, 62.f}, {0.f, 0.f, 0.4f}, -2.f},
        {168, {0.f, 7.25f, 67.2f}, {-0.025f, 0.045f, 0.395f}, 20.f},
        {193, {-2.85f, 8.7f, 77.1f}, {-0.137f, 0.058f, 0.392f}, 7.f},
        {220, {-5.4f, 9.f, 88.f}, {-0.08f, 0.002f, 0.4f}, 23.f},
        {237, {-7.2f, 9.76f, 94.35f}, {-0.177f, 0.093f, 0.368f}, 29.f},
        {263, {-12.3f, 13.45f, 103.05f}, {-0.19f, 0.14f, 0.32f}, 14.f},
        {288, {-16.65f, 16.9f, 110.5f}, {-0.15f, 0.1f, 0.292f}, 4.f},
    }};
    enum class Shot
    {
        Front,
        Chase,
        Side,
        Gate,
        Ignition,
        Departure
    };
    inline constexpr std::array<std::string_view, 6> Titles{"Kestrel",          "The viaduct", "Bank left",
                                                            "The closing gate", "Ignition",    "Beyond the clouds"};
    struct CameraMove
    {
        int begin, end;
        Shot shot;
        Point start, finish, lookFrom, lookTo;
        float rollFrom, rollTo;
    };
    // Front, Chase and Ignition ride with the aircraft. The other cameras use
    // world rails. Each cut owns its incoming frame, without cross-cut blending.
    inline constexpr std::array<CameraMove, 6> Shots{{
        {0,
         32,
         Shot::Front,
         {5.65f, 1.9f, 7.25f},
         {3.2f, 0.46f, 6.8f},
         {0.f, 0.f, 0.f},
         {-0.25f, 0.04f, 0.f},
         0.f,
         2.5f},
        {32,
         86,
         Shot::Chase,
         {-3.7f, 2.25f, -8.2f},
         {1.8f, 2.f, -8.35f},
         {0.f, 0.34f, 1.8f},
         {0.4f, 0.16f, 3.f},
         0.f,
         0.f},
        {86,
         124,
         Shot::Side,
         {9.6f, 4.9f, 35.2f},
         {9.8f, 8.2f, 36.4f},
         {0.f, 0.03f, 0.4f},
         {0.f, 0.03f, 0.4f},
         -0.5f,
         -4.f},
        {124,
         183,
         Shot::Gate,
         {-1.85f, 7.7f, 70.2f},
         {4.f, 6.9f, 80.1f},
         {0.f, 0.25f, 0.f},
         {0.f, 0.15f, 0.25f},
         -1.5f,
         2.f},
        {183,
         224,
         Shot::Ignition,
         {-6.f, 1.85f, -6.65f},
         {-4.4f, 1.1f, -8.9f},
         {0.f, 0.1f, 2.8f},
         {2.65f, -0.4f, 0.25f},
         1.f,
         -3.f},
        {224,
         288,
         Shot::Departure,
         {6.6f, 15.2f, 104.f},
         {3.f, 23.f, 126.f},
         {0.f, 10.f, 88.f},
         {0.f, 10.f, 88.f},
         3.f,
         0.f},
    }};
    static_assert(Flight.front().frame == 0 && Flight.back().frame == Frames);
    static_assert(Shots.front().begin == 0 && Shots.back().end == Frames);

    struct Sample
    {
        Spark::TemplateTransform aircraft{}, camera{};
        Shot shot{};
        float gateHalfWidth{}, thrust{}, rotor{}, lamp{};
        bool burning{};
        float flameWidth{}, flameGlow{};
    };

    inline Spark::TemplateTransform Face(Point p, Point direction, float roll)
    {
        const float horizontal = std::hypot(direction.x, direction.z);
        return {p.x,
                p.y,
                p.z,
                -Degrees * std::atan2(direction.y, horizontal),
                Degrees * std::atan2(direction.x, direction.z),
                roll,
                1,
                1,
                1};
    }

    // Rotate a local socket in the same roll, pitch, yaw order as a scene transform.
    inline Point Rotate(Point p, const Spark::TemplateTransform& t)
    {
        const float yaw = t.rotY / Degrees, pitch = t.rotX / Degrees, bank = t.rotZ / Degrees;
        const float x = p.x * std::cos(bank) - p.y * std::sin(bank);
        const float up = p.y * std::cos(bank) + p.x * std::sin(bank);
        const float z = p.z * std::cos(pitch) + up * std::sin(pitch);
        return {x * std::cos(yaw) + z * std::sin(yaw), up * std::cos(pitch) - p.z * std::sin(pitch),
                z * std::cos(yaw) - x * std::sin(yaw)};
    }

    [[nodiscard]] inline Sample At(float editorialFrame)
    {
        const float f =
            std::isfinite(editorialFrame) ? std::clamp(editorialFrame, 0.f, static_cast<float>(Frames)) : 0.f;
        std::size_t j = 1;
        while (j + 1 < Flight.size() && f > static_cast<float>(Flight[j].frame))
        {
            ++j;
        }
        const auto& a = Flight[j - 1];
        const auto& b = Flight[j];
        const float span = static_cast<float>(b.frame - a.frame);
        const float u = (f - static_cast<float>(a.frame)) / span;
        // Cubic Hermite interpolation with an analytic tangent. Reverse steps and
        // direct seeks do not depend on a previous frame to aim the aircraft.
        const auto p = Mix(a.at, b.at, Ease(u)) + a.velocity * (span * u * (1 - u) * (1 - u)) +
                       b.velocity * (span * u * u * (u - 1));
        const auto heading = (b.at - a.at) * (6 * u * (1 - u) / span) + a.velocity * ((1 - u) * (1 - 3 * u)) +
                             b.velocity * (u * (3 * u - 2));
        const float bank = a.bank + (b.bank - a.bank) * Ease(u);
        Sample sample{};
        sample.aircraft = Face(p, heading, bank);
        std::size_t i = 0;
        while (i + 1 < Shots.size() && f >= static_cast<float>(Shots[i].end))
        {
            ++i;
        }
        const auto& move = Shots[i];
        sample.shot = move.shot;
        const float e = Ease((f - static_cast<float>(move.begin)) / static_cast<float>(move.end - move.begin));
        auto eye = Mix(move.start, move.finish, e);
        if (move.shot == Shot::Front || move.shot == Shot::Chase || move.shot == Shot::Ignition)
        {
            eye = eye + p;
        }
        const auto aim =
            move.shot == Shot::Departure ? Mix(p, move.lookFrom, .28f) : p + Mix(move.lookFrom, move.lookTo, e);
        const float roll = move.shot == Shot::Chase ? -.18f * bank : move.rollFrom + (move.rollTo - move.rollFrom) * e;
        sample.camera = Face(eye, aim - eye, roll);

        // Drift in, hold a 7.7 m opening while the aircraft clears, then close in half a second.
        sample.gateHalfWidth = (6.f - 2.15f * Ease((f - 96.f) / 49.f)) * (1.f - Ease((f - 169.f) / 12.f));
        const float burst = Ease((f - 123.f) / 25.f) * (1.f - Ease((f - 171.f) / 13.f));
        sample.thrust = .93f + .115f * std::sin(f * .69f) + .06f * std::sin(f * 1.1f) + .62f * burst;
        sample.rotor = std::fmod(61.f * f + 18.f * std::sin(f * .12f), 360.f);
        const float blink = std::max(0.f, std::cos(f * .39f));
        sample.lamp = .12f + .53f * blink * blink * blink * blink;
        sample.burning = f >= 217.f;
        const float spark = Ease((f - 217.f) / 5.f);
        const float bloom = spark * (1.f - Ease((f - 222.f) / 15.f));
        sample.flameWidth = .23f + .77f * spark + .41f * bloom + .061f * spark * std::sin(f * .59f);
        sample.flameGlow = .13f + .37f * spark + .38f * bloom + .038f * std::sin(f * .8f);
        return sample;
    }
} // namespace Skyrail
