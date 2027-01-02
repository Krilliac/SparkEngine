/// @file MaterialPreview.h
/// Pure CPU mesh generation for the editor and headless tests. Caller owns the buffers, no ImGui state required.
#pragma once

#include "MaterialPreviewShading.h"

namespace SparkEditor::MaterialPreview
{
    namespace Detail
    {
        // The primitives are convex. Emit visible surfaces only so straight alpha works without a depth buffer.
        template <typename SampleVertex> void Grid(Mesh& mesh, int columns, int rows, SampleVertex sample)
        {
            const auto first = static_cast<int>(mesh.vertices.size());
            const int stride = columns + 1;
            const auto triangle = [&](int a, int b, int c)
            {
                const auto& p = mesh.vertices[a];
                const auto& q = mesh.vertices[b];
                const auto& r = mesh.vertices[c];
                const float area = (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x);
                // Poles and the cap center collapse to one point. Emit only the nonzero half-cell.
                if (std::abs(area) <= 1e-10f)
                {
                    return;
                }
                if (area > 0.0f)
                {
                    std::swap(b, c);
                }
                mesh.indices.push_back(static_cast<std::uint16_t>(a));
                mesh.indices.push_back(static_cast<std::uint16_t>(b));
                mesh.indices.push_back(static_cast<std::uint16_t>(c));
            };
            for (int row = 0; row <= rows; ++row)
            {
                for (int column = 0; column <= columns; ++column)
                {
                    mesh.vertices.push_back(
                        sample(static_cast<float>(column) / columns, static_cast<float>(row) / rows));
                    if (column == 0 || row == 0)
                    {
                        continue;
                    }
                    const int corner = first + row * stride + column;
                    triangle(corner - stride - 1, corner - stride, corner);
                    triangle(corner - stride - 1, corner, corner - 1);
                }
            }
        }

        struct Projection
        {
            float cosine, sine;

            explicit Projection(float pitch) noexcept : cosine(std::cos(pitch)), sine(std::sin(pitch)) {}

            Vec Tilt(Vec p) const noexcept { return {p.x, cosine * p.y - sine * p.z, sine * p.y + cosine * p.z}; }
        };

        inline constexpr float kPi = std::numbers::pi_v<float>;

        inline void SphereMesh(Mesh& mesh, const Surface& surface, float yaw)
        {
            Grid(mesh, 88, 64,
                 [&](float u, float v)
                 {
                     const float latitude = (0.5f - v) * kPi;
                     const float longitude = (u - 0.5f) * kPi;
                     const float ring = std::max(0.0f, std::cos(latitude));
                     const Vec normal{ring * std::sin(longitude), std::sin(latitude), ring * std::cos(longitude)};
                     const float s = 0.5f + (longitude - yaw) / (2.0f * kPi);
                     return surface.Shade(normal, normal, s - std::floor(s), v);
                 });
        }

        inline void CylinderMesh(Mesh& mesh, const Surface& surface, float yaw)
        {
            constexpr float radius = 0.78f, halfHeight = 0.83f;
            const Projection view(0.36f);
            Grid(mesh, 64, 40,
                 [&](float u, float v)
                 {
                     const float angle = (u - 0.5f) * kPi;
                     const Vec normal{std::sin(angle), 0.0f, std::cos(angle)};
                     const Vec p{radius * normal.x, (1.0f - 2.0f * v) * halfHeight, radius * normal.z};
                     const float s = 0.5f + (angle - yaw) / (2.0f * kPi);
                     return surface.Shade(view.Tilt(p), view.Tilt(normal), s - std::floor(s), v);
                 });

            const auto up = view.Tilt({0, 1, 0});
            Grid(mesh, 128, 20,
                 [&](float u, float v)
                 {
                     const float angle = (2.0f * u - 0.5f) * kPi;
                     const Vec p{radius * v * std::sin(angle), halfHeight, radius * v * std::cos(angle)};
                     return surface.Shade(view.Tilt(p), up, 0.5f + 0.5f * v * std::sin(angle - yaw),
                                          0.5f + 0.5f * v * std::cos(angle - yaw));
                 });
        }

        inline void PlanarMesh(Mesh& mesh, const Surface& surface, float yaw, bool cube)
        {
            const Projection view(cube ? 0.41f : 0.82f);
            const float size = cube ? 0.67f : 0.9f;
            const int steps = cube ? 40 : 64;
            const float theta = yaw + 0.55f;
            const float sine = std::sin(theta), cosine = std::cos(theta);
            const auto up = view.Tilt({0, 1, 0});
            Grid(mesh, steps, steps,
                 [&](float u, float v)
                 {
                     const float x = size * (2.0f * u - 1.0f), z = size * (2.0f * v - 1.0f);
                     const Vec p{cosine * x + sine * z, cube ? size : 0.0f, cosine * z - sine * x};
                     return surface.Shade(view.Tilt(p), up, u, v);
                 });

            if (!cube)
            {
                return;
            }
            for (int side = 0; side < 4; ++side)
            {
                const float angle = theta + side * (0.5f * kPi);
                const float nx = std::sin(angle), nz = std::cos(angle);
                if (nz <= 1e-6f)
                {
                    continue;
                }
                const auto normal = view.Tilt({nx, 0, nz});
                Grid(mesh, steps, steps,
                     [&](float u, float v)
                     {
                         const float offset = 2.0f * u - 1.0f;
                         const Vec p{size * (nx + offset * nz), size * (1.0f - 2.0f * v), size * (nz - offset * nx)};
                         return surface.Shade(view.Tilt(p), normal, u, v);
                     });
            }
        }
    } // namespace Detail

    inline void BuildMesh(Mesh& out, const MaterialDefinition& material, Shape shape, Lighting lighting,
                          float yawRadians, const Image* albedo = nullptr)
    {
        out.vertices.clear();
        out.indices.clear();
        if (!std::isfinite(yawRadians))
        {
            return;
        }
        out.vertices.reserve(6000);
        out.indices.reserve(34000);
        const Detail::Surface surface(material, lighting, yawRadians, albedo);
        switch (shape)
        {
        case Shape::Sphere:
            Detail::SphereMesh(out, surface, yawRadians);
            break;
        case Shape::Cube:
        case Shape::Plane:
            Detail::PlanarMesh(out, surface, yawRadians, shape == Shape::Cube);
            break;
        case Shape::Cylinder:
            Detail::CylinderMesh(out, surface, yawRadians);
            break;
        }
    }
} // namespace SparkEditor::MaterialPreview
