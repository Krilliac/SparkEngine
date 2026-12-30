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
    inline constexpr int Frames = 24 * FramesPerSecond;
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
    // arches on frames 174, 214 and 254, then the gate at 299.
    struct Waypoint
    {
        int frame;
        Point at, velocity;
        float bank;
    };
    inline constexpr std::array<Waypoint, 23> Flight{{
        {0, {0.f, 2.f, -34.8f}, {0.f, 0.f, 0.f}, 0.f},
        {24, {0.f, 2.f, -34.8f}, {0.f, 0.f, 0.f}, 0.f},
        {90, {0.f, 2.f, -21.6f}, {0.f, 0.f, 0.4f}, 0.f},
        {144, {0.f, 7.f, 0.f}, {0.f, 0.f, 0.4f}, 0.f},
        {174, {0.f, 7.3f, 12.f}, {-0.03f, 0.03f, 0.4f}, 12.f},
        {193, {-1.75f, 7.9f, 19.6f}, {-0.08f, 0.014f, 0.4f}, 0.f},
        {214, {-2.f, 7.15f, 28.f}, {0.075f, -0.076f, 0.4f}, -24.f},
        {234, {0.2f, 6.2f, 36.f}, {0.125f, 0.f, 0.4f}, -8.f},
        {254, {2.f, 7.12f, 44.f}, {0.025f, 0.075f, 0.4f}, 21.f},
        {272, {1.23f, 7.7f, 51.2f}, {-0.085f, -0.018f, 0.4f}, 7.f},
        {292, {0.f, 7.08f, 59.2f}, {0.f, -0.023f, 0.4f}, -8.f},
        {299, {0.f, 7.f, 62.f}, {0.f, 0.f, 0.4f}, -2.f},
        {312, {0.f, 7.25f, 67.2f}, {-0.025f, 0.045f, 0.395f}, 20.f},
        {337, {-2.85f, 8.7f, 77.1f}, {-0.137f, 0.058f, 0.392f}, 7.f},
        {364, {-5.4f, 9.f, 88.f}, {-0.08f, 0.002f, 0.4f}, 23.f},
        {381, {-7.2f, 9.76f, 94.35f}, {-0.177f, 0.093f, 0.368f}, 29.f},
        {407, {-12.3f, 12.94f, 103.05f}, {-0.19f, 0.086f, 0.337f}, 9.f},
        {432, {-16.1f, 13.7f, 111.8f}, {-0.1f, -0.036f, 0.357f}, -12.f},
        {456, {-17.8f, 12.33f, 120.74f}, {-0.031f, -0.066f, 0.37f}, -7.f},
        {480, {-18.f, 10.86f, 129.6f}, {0.f, -0.057f, 0.35f}, 0.f},
        {504, {-18.f, 10.f, 138.f}, {0.f, 0.f, 0.35f}, 0.f},
        {552, {-18.f, 10.f, 146.4f}, {0.f, 0.f, 0.f}, 0.f},
        {576, {-18.f, 10.f, 146.4f}, {0.f, 0.f, 0.f}, 0.f},
    }};
    enum class Shot
    {
        Start,
        Run,
        Lift,
        Front,
        Chase,
        Side,
        Gate,
        Ignition,
        Departure,
        Approach,
        Flare,
        Stop
    };
    inline constexpr std::array<std::string_view, 12> Titles{
        "First light",      "Clear to roll", "Wheels up",         "Kestrel",        "The viaduct", "Bank left",
        "The closing gate", "Ignition",      "Beyond the clouds", "Final approach", "Touchdown",   "At rest"};
    struct CameraMove
    {
        int begin, end;
        Shot shot;
        Point start, finish, lookFrom, lookTo;
        float rollFrom, rollTo;
    };
    // Side, Gate and Departure use fixed world rails. The other cameras ride
    // with the aircraft. Every cut owns its first frame.
    inline constexpr std::array<CameraMove, Titles.size()> Shots{{
        {0, 48, Shot::Start, {4.8f, 0.85f, 6.f}, {0.68f, 0.19f, 6.55f}, {0.f, 0.f, 0.f}, {0.f, 0.f, 0.f}, 0.f, 0.f},
        {48,
         78,
         Shot::Run,
         {-4.6f, 1.3f, -5.25f},
         {-2.1f, 0.4f, -5.6f},
         {0.f, 0.f, 0.5f},
         {0.f, 0.19f, 1.2f},
         0.f,
         0.f},
        {78,
         144,
         Shot::Lift,
         {5.8f, 0.12f, 3.6f},
         {6.7f, -1.94f, -6.15f},
         {0.f, -0.05f, 0.f},
         {0.f, 0.f, 1.4f},
         0.f,
         1.f},
        {144,
         176,
         Shot::Front,
         {5.65f, 1.9f, 7.25f},
         {3.2f, 0.46f, 6.8f},
         {0.f, 0.f, 0.f},
         {-0.25f, 0.04f, 0.f},
         0.f,
         2.5f},
        {176,
         230,
         Shot::Chase,
         {-3.7f, 2.25f, -8.2f},
         {1.8f, 2.f, -8.35f},
         {0.f, 0.34f, 1.8f},
         {0.4f, 0.16f, 3.f},
         0.f,
         0.f},
        {230,
         268,
         Shot::Side,
         {9.6f, 4.9f, 35.2f},
         {9.8f, 8.2f, 36.4f},
         {0.f, 0.03f, 0.4f},
         {0.f, 0.03f, 0.4f},
         -0.5f,
         -4.f},
        {268,
         327,
         Shot::Gate,
         {-1.85f, 7.7f, 70.2f},
         {4.f, 6.9f, 80.1f},
         {0.f, 0.25f, 0.f},
         {0.f, 0.15f, 0.25f},
         -1.5f,
         2.f},
        {327,
         368,
         Shot::Ignition,
         {-6.f, 1.85f, -6.65f},
         {-4.4f, 1.1f, -8.9f},
         {0.f, 0.1f, 2.8f},
         {2.65f, -0.4f, 0.25f},
         1.f,
         -3.f},
        {368,
         432,
         Shot::Departure,
         {6.6f, 15.2f, 104.f},
         {3.f, 23.f, 126.f},
         {0.f, 10.f, 88.f},
         {0.f, 10.f, 88.f},
         3.f,
         0.f},
        {432,
         480,
         Shot::Approach,
         {3.6f, 2.2f, -8.f},
         {1.2f, 1.05f, -7.55f},
         {0.f, 0.25f, 1.9f},
         {0.f, 0.13f, 1.f},
         0.f,
         1.f},
        {480,
         532,
         Shot::Flare,
         {5.9f, 0.02f, 3.4f},
         {5.8f, 0.06f, -1.9f},
         {0.f, -0.16f, 0.6f},
         {0.f, -0.1f, 0.25f},
         0.f,
         0.f},
        {532,
         576,
         Shot::Stop,
         {1.5f, 0.42f, 7.36f},
         {4.7f, 0.85f, 6.3f},
         {0.f, -0.24f, 0.f},
         {0.08f, -0.1f, 0.f},
         0.f,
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
        float mainSpin{}, tailSpin{}, shadowY{}, shadowScale{};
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

    // Area under a smoothstep rate ramp, including the steady interval after it.
    // Differencing adjacent samples gives the actual angular travel. There is
    // no previous pose or accumulator for a backwards seek to invalidate.
    inline double TurnIntegral(double f, double begin, double end)
    {
        const double span = end - begin;
        const double t = std::clamp((f - begin) / span, 0., 1.);
        return span * t * t * t * (1. - t * .5) + std::max(0., f - end);
    }

    inline float PropellerPhase(float frame)
    {
        // Three blades repeat at 120 degrees. Even in the boost the frame-to-frame
        // motion stays below a half blade interval, so the props never alias backwards.
        const double f = std::clamp(static_cast<double>(frame), 0., 570.);
        const double spool =
            TurnIntegral(f, 0., 54.) - .5 * TurnIntegral(f, 420., 504.) - .5 * TurnIntegral(f, 504., 570.);
        const double boost = TurnIntegral(f, 267., 292.) - TurnIntegral(f, 315., 328.);
        return static_cast<float>(std::fmod(42. * spool + 6. * boost, 360.));
    }

    inline float WheelPhase(float f, float z, bool tail)
    {
        const float radius = tail ? .18f : .25f;
        float travel = 0.f;
        if (f <= 90.f)
        {
            travel = z + 34.8f;
        }
        else if (f < 504.f)
        {
            // Coast from the takeoff speed until a complete revolution. The last
            // turn ends before banking, so spin and body pitch share the axle.
            const float fullTurns = tail ? 16.f : 12.f;
            const float coast = (fullTurns * 2.f * std::numbers::pi_v<float> * radius - 13.2f) / .2f;
            const float t = f - 90.f;
            if (t >= coast)
            {
                return 0.f;
            }
            travel = 13.2f + .4f * t * (1.f - .5f * t / coast);
        }
        else
        {
            travel = z - 138.f;
        }
        return std::fmod(travel * Degrees / radius, 360.f);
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
        sample.aircraft = Face(p, f <= 24.f || f >= 552.f ? Point{0, 0, 1} : heading, bank);
        // A level three-point stance keeps every wheel on the deck. Delay the
        // rotation until the tail clears, then ease out of the descent for touchdown.
        if (f < 144.f)
        {
            sample.aircraft.rotX *= Ease((p.y - 2.03f) / 1.65f);
        }
        if (f > 432.f)
        {
            sample.aircraft.rotX *= (.7f + .3f * Ease((472.f - f) / 40.f)) * Ease((p.y - 10.09f) / .87f);
        }
        sample.mainSpin = WheelPhase(f, p.z, false);
        sample.tailSpin = WheelPhase(f, p.z, true);
        if (f < 144.f)
        {
            sample.shadowY = 1.006f;
            // Keep the contact patch on the runway even as the camera clears the lip.
            sample.shadowScale = std::min(Ease((-14.f - p.z) / 3.f), 1.f - Ease((p.y - 2.f) / 1.6f));
        }
        else if (f >= 432.f)
        {
            sample.shadowY = 9.006f;
            sample.shadowScale = std::min(Ease((p.z - 125.f) / 3.f), 1.f - Ease((p.y - 10.f) / 1.6f));
        }
        std::size_t i = 0;
        while (i + 1 < Shots.size() && f >= static_cast<float>(Shots[i].end))
        {
            ++i;
        }
        const auto& move = Shots[i];
        sample.shot = move.shot;
        const float e = Ease((f - static_cast<float>(move.begin)) / static_cast<float>(move.end - move.begin));
        auto eye = Mix(move.start, move.finish, e);
        if (move.shot != Shot::Side && move.shot != Shot::Gate && move.shot != Shot::Departure)
        {
            eye = eye + p;
        }
        const auto aim =
            move.shot == Shot::Departure ? Mix(p, move.lookFrom, .28f) : p + Mix(move.lookFrom, move.lookTo, e);
        const float roll = move.shot == Shot::Chase ? -.18f * bank : move.rollFrom + (move.rollTo - move.rollFrom) * e;
        sample.camera = Face(eye, aim - eye, roll);

        const float chase = f - 144.f;
        // Drift in, hold a 7.7 m opening while the aircraft clears, then close in half a second.
        sample.gateHalfWidth = (6.f - 2.15f * Ease((chase - 96.f) / 49.f)) * (1.f - Ease((chase - 169.f) / 12.f));
        const float burst = Ease((chase - 123.f) / 25.f) * (1.f - Ease((chase - 171.f) / 13.f));
        sample.thrust = .93f + .115f * std::sin(chase * .69f) + .06f * std::sin(chase * 1.1f) + .62f * burst;
        const float ignition = Ease((f - 13.f) / 41.f);
        sample.thrust *= ignition * (1.f - .55f * Ease((f - 420.f) / 84.f) - .45f * Ease((f - 504.f) / 66.f));
        sample.rotor = PropellerPhase(f);
        const float blink = std::max(0.f, std::cos(chase * .39f));
        sample.lamp = .12f + .53f * blink * blink * blink * blink;
        sample.burning = chase >= 217.f;
        const float spark = Ease((chase - 217.f) / 5.f);
        const float bloom = spark * (1.f - Ease((chase - 222.f) / 15.f));
        sample.flameWidth = .23f + .77f * spark + .41f * bloom + .061f * spark * std::sin(chase * .59f);
        sample.flameGlow = .13f + .37f * spark + .38f * bloom + .038f * std::sin(chase * .8f);
        return sample;
    }
} // namespace Skyrail
