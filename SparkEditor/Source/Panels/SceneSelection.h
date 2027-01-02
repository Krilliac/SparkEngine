/// @file SceneSelection.h
/// Geometry used by both the Scene View selection brackets and the frame command.
#pragma once

#include "../AssetPipeline/ObjMeshLoader.h"
#include "Engine/ECS/Components.h"
#include "Graphics/ProjectAssetPath.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace SparkEditor::SceneSelection
{
    // A document swap can reuse the exact same numeric entity ID in another World.
    template <typename Document> [[nodiscard]] ::EntityID Active(const Document* document, const ::World* world)
    {
        if (!document || !world || document->GetWorld() != world)
        {
            return entt::null;
        }
        const ::EntityID selected = document->GetSelectedEntity();
        if (!world->GetRegistry().valid(selected))
        {
            return entt::null;
        }
        return selected;
    }

    template <typename Document> void Clear(Document* document, const ::World* world, ::EntityID expected)
    {
        if (expected != entt::null && Active(document, world) == expected)
        {
            document->SetSelectedEntity(entt::null);
        }
    }

    struct Bounds
    {
        DirectX::XMFLOAT3 low{-0.5f, -0.5f, -0.5f};
        DirectX::XMFLOAT3 high{0.5f, 0.5f, 0.5f};
    };

    /// Only read a small, project-local mesh after the renderer has accepted it.
    /// The editor's geometry-only reader ignores materials and other external references.
    [[nodiscard]] inline std::optional<Bounds> ReadBounds(std::string_view root, std::string_view path)
    {
        constexpr std::uintmax_t maxBytes = 1024ULL * 1024;
        const auto asset = Spark::ResolveProjectAssetPath(root, path);
        if (!asset || (asset->nativePath.extension() != ".obj" && asset->nativePath.extension() != ".OBJ"))
        {
            return std::nullopt;
        }

        std::error_code error;
        if (!std::filesystem::is_regular_file(asset->nativePath, error))
        {
            return std::nullopt;
        }
        const auto size = std::filesystem::file_size(asset->nativePath, error);
        if (error || size == 0 || size > maxBytes)
        {
            return std::nullopt;
        }

        std::ifstream file(asset->nativePath, std::ios::binary);
        std::string bytes(static_cast<std::size_t>(size), '\0');
        if (!file.read(bytes.data(), static_cast<std::streamsize>(size)) ||
            file.peek() != std::char_traits<char>::eof() || file.bad())
        {
            return std::nullopt;
        }

        std::istringstream source(std::move(bytes));
        std::vector<float> positions;
        std::vector<uint32_t> indices;
        if (!LoadOBJMeshForLOD(source, positions, indices) || indices.empty())
        {
            return std::nullopt;
        }

        // Unreferenced authoring points must not pull the camera away from the visible object.
        const auto point = [&](uint32_t i)
        {
            const auto offset = static_cast<std::size_t>(i) * 3;
            return DirectX::XMFLOAT3{positions[offset], positions[offset + 1], positions[offset + 2]};
        };
        Bounds bounds{point(indices.front()), point(indices.front())};
        for (const auto i : indices)
        {
            const auto p = point(i);
            bounds.low = {std::min(bounds.low.x, p.x), std::min(bounds.low.y, p.y), std::min(bounds.low.z, p.z)};
            bounds.high = {std::max(bounds.high.x, p.x), std::max(bounds.high.y, p.y), std::max(bounds.high.z, p.z)};
        }
        return bounds;
    }

    /// Keep only the selected mesh's local dimensions. Never stat or reopen a stable
    /// selection each frame, including when the small mesh reader declined a file.
    class MeshBounds
    {
      public:
        void Observe(std::string_view root, std::string_view path)
        {
            if (m_root == root && m_path == path)
            {
                return;
            }
            m_root = root;
            m_path = path;
            m_bounds = path.starts_with("__spark_primitive_") ? Bounds{} : ReadBounds(root, path).value_or(Bounds{});
        }

        [[nodiscard]] Bounds Lookup(std::string_view root, std::string_view path) const
        {
            return m_root == root && m_path == path ? m_bounds : Bounds{};
        }

      private:
        std::string m_root;
        std::string m_path;
        Bounds m_bounds;
    };

    using Corners = std::array<DirectX::XMFLOAT3, 8>;
    [[nodiscard]] inline std::optional<Corners> WorldCorners(const Bounds& box, const DirectX::XMMATRIX& matrix)
    {
        const auto& a = box.low;
        const auto& b = box.high;
        Corners points{{a,
                        {b.x, a.y, a.z},
                        {b.x, b.y, a.z},
                        {a.x, b.y, a.z},
                        {a.x, a.y, b.z},
                        {b.x, a.y, b.z},
                        b,
                        {a.x, b.y, b.z}}};
        for (auto& p : points)
        {
            using DirectX::XMLoadFloat3;
            using DirectX::XMStoreFloat3;
            using DirectX::XMVector3TransformCoord;
            XMStoreFloat3(&p, XMVector3TransformCoord(XMLoadFloat3(&p), matrix));
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
            {
                return std::nullopt;
            }
        }
        return points;
    }

    struct Framing
    {
        DirectX::XMFLOAT3 target;
        float distance;
    };

    inline constexpr float kVerticalFovDegrees = 60.0f;

    /// Solve both perspective inequalities for each corner along the current orbit.
    /// Reserve a margin for the gizmo and HUD and retain Scene View's existing zoom limits.
    [[nodiscard]] inline std::optional<Framing> Fit(const Corners& points, float yaw, float pitch, float aspect)
    {
        if (!std::isfinite(aspect) || aspect <= 0 || !std::isfinite(yaw) || !std::isfinite(pitch))
        {
            return std::nullopt;
        }

        const auto& a = points[0];
        const auto& b = points[6];
        const DirectX::XMFLOAT3 target{a.x * .5f + b.x * .5f, a.y * .5f + b.y * .5f, a.z * .5f + b.z * .5f};
        const float sinY = std::sin(yaw), cosY = std::cos(yaw);
        const float sinP = std::sin(pitch), cosP = std::cos(pitch);
        const float vertical = 0.78f * std::tan(DirectX::XMConvertToRadians(kVerticalFovDegrees * .5f));
        float distance = 2.0f;
        for (const auto& p : points)
        {
            const float x = p.x - target.x, y = p.y - target.y, z = p.z - target.z;
            const float right = x * cosY - z * sinY;
            const float horizontal = x * sinY + z * cosY;
            const float up = y * cosP + horizontal * sinP;
            const float depth = horizontal * cosP - y * sinP;
            const float fitX = std::abs(right) / (vertical * aspect);
            const float fitY = std::abs(up) / vertical;
            if (!std::isfinite(fitX) || !std::isfinite(fitY) || !std::isfinite(depth))
            {
                return std::nullopt;
            }
            distance = std::max(distance, std::max({fitX, fitY, 0.2f}) - depth);
        }
        if (!std::isfinite(distance))
        {
            return std::nullopt;
        }
        return Framing{target, std::min(distance, 50.0f)};
    }
} // namespace SparkEditor::SceneSelection
