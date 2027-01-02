/// @file MaterialPreviewTypes.h
/// Panel-owned CPU buffers. No rendering API handles or shared state. Geometry reuses its capacity across frames.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <numbers>
#include <string>
#include <vector>

namespace SparkEditor::MaterialPreview
{
    enum class Shape : std::uint8_t
    {
        Sphere,
        Cube,
        Plane,
        Cylinder
    };
    enum class Lighting : std::uint8_t
    {
        Studio,
        Daylight,
        Environment,
        Unlit
    };

    inline constexpr std::array<const char*, 4> kShapes{"Sphere", "Cube", "Plane", "Cylinder"};
    inline constexpr std::array<const char*, 4> kLights{"Studio", "Daylight", "Environment", "Unlit"};

    struct Vertex
    {
        float x, y;              // Projected position in preview radii, positive Y up.
        std::uint8_t r, g, b, a; // sRGB, straight alpha
    };

    struct Mesh
    {
        std::vector<Vertex> vertices;
        std::vector<std::uint16_t> indices;
    };

    struct Image
    {
        int width = 0, height = 0;
        std::vector<std::uint8_t> rgba;

        [[nodiscard]] bool Valid() const noexcept
        {
            return width > 0 && height > 0 && width <= 2048 && height <= 2048 &&
                   rgba.size() == static_cast<std::size_t>(width) * height * 4;
        }
    };

    struct AlbedoCache
    {
        std::string root, reference;
        double nextProbe = 0.0;
        std::filesystem::file_time_type stamp{};
        std::uintmax_t size = 0;
        Image image;
    };

    // Integrate velocity, so changing the speed or pausing never jumps to a different pose.
    inline float AdvanceYaw(float yaw, float deltaSeconds, float degreesPerSecond, bool rotate,
                            bool reduceMotion) noexcept
    {
        if (!std::isfinite(yaw))
        {
            yaw = 0.0f;
        }
        if (!rotate || reduceMotion || !std::isfinite(deltaSeconds) || !std::isfinite(degreesPerSecond) ||
            deltaSeconds <= 0.0f || degreesPerSecond <= 0.0f)
        {
            return yaw;
        }
        constexpr double pi = std::numbers::pi;
        const double speed = std::min(degreesPerSecond, 180.0f) * (pi / 180.0);
        return static_cast<float>(std::fmod(yaw + deltaSeconds * speed, 2.0 * pi));
    }
} // namespace SparkEditor::MaterialPreview
