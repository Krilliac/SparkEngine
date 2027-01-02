/// @file AssetBrowserPreview.h
/// Selection-only CPU previews. Synchronous on the editor thread. Keep one small image or a
/// sampled wireframe per panel, with no graphics-device lifetime or GPU texture dependencies.
#pragma once

#include "AssetBrowserImport.h"
#include "Graphics/GLTFStaticMeshLoader.h"
#include "Graphics/GLTFValidation.h"
#include "Graphics/OBJStaticMeshLoader.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <memory>

#if __has_include(<SparkAssetPipelineCore/AssetCooker.h>)
#include "../../../SparkAssetPipelineCore/src/TextureImage.h"
#endif

namespace SparkEditor::AssetBrowserDetail
{
    inline void PreviewTexture(SelectionPreview& preview, const fs::path& path)
    {
#if __has_include(<SparkAssetPipelineCore/AssetCooker.h>)
        // Reuse the cooker's bounded image decoder. The bundled stb compatibility
        // header does not implement image probes, even when SPARK_HAS_STB_IMAGE is set.
        std::ifstream input(path, std::ios::binary);
        std::vector<unsigned char> data(static_cast<std::size_t>(preview.bytes));
        Spark::AssetPipeline::Detail::Image image;
        if (!input.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size())) ||
            !Spark::AssetPipeline::Detail::DecodeImage(data, PathToUtf8(path.extension()), image))
        {
            preview.description = "Preview supports PNG, BMP, TGA and HDR images";
            return;
        }
        const auto w = static_cast<int>(image.width);
        const auto h = static_cast<int>(image.height);
        preview.description = std::to_string(w) + " x " + std::to_string(h) + " px";
        constexpr int side = 40;
        preview.width = std::max(1, side * w / std::max(w, h));
        preview.height = std::max(1, side * h / std::max(w, h));
        preview.pixels.reserve(static_cast<std::size_t>(preview.width) * preview.height);
        for (int y = 0; y < preview.height; ++y)
        {
            const int row = (2 * y + 1) * h / (2 * preview.height);
            for (int x = 0; x < preview.width; ++x)
            {
                const int column = (2 * x + 1) * w / (2 * preview.width);
                preview.pixels.push_back(image.pixels[static_cast<std::size_t>(row) * w + column]);
            }
        }
#else
        (void)path;
        preview.description = "Image decoder unavailable in this build";
#endif
    }

    template <typename Mesh> inline void ProjectMesh(SelectionPreview& preview, const Mesh& mesh)
    {
        // Use double through projection and fitting so even very large finite coordinates stay finite.
        const auto project = [](const auto& point)
        {
            return std::array<double, 2>{0.866 * point[0] - 0.5 * point[2],
                                         0.25 * point[0] - 0.866 * point[1] + 0.433 * point[2]};
        };
        auto low = project(mesh.vertices.front().position);
        auto high = low;
        for (const auto& vertex : mesh.vertices)
        {
            const auto point = project(vertex.position);
            for (int axis = 0; axis < 2; ++axis)
            {
                low[axis] = std::min(low[axis], point[axis]);
                high[axis] = std::max(high[axis], point[axis]);
            }
        }
        const auto extent = std::max(high[0] - low[0], high[1] - low[1]);
        const auto triangles = mesh.indices.size() / 3;
        preview.description =
            std::to_string(mesh.vertices.size()) + " vertices, " + std::to_string(triangles) + " triangles";
        if (!(extent > 0) || !std::isfinite(extent))
        {
            return;
        }
        constexpr std::size_t maxTriangles = 256;
        const auto step = (triangles + maxTriangles - 1) / maxTriangles;
        for (std::size_t face = 0; face < triangles; face += step)
        {
            for (std::size_t corner = 0; corner < 3; ++corner)
            {
                const auto p = project(mesh.vertices[mesh.indices[face * 3 + corner]].position);
                preview.projected.push_back({static_cast<float>(0.5 + (p[0] - (low[0] + high[0]) * 0.5) / extent),
                                             static_cast<float>(0.5 + (p[1] - (low[1] + high[1]) * 0.5) / extent)});
            }
        }
    }

    inline void PreviewGLTF(SelectionPreview& preview, const fs::path& path)
    {
#if SPARK_HAS_CGLTF
        namespace Gltf = Spark::Graphics::Detail::GLTF;
        Gltf::Document document;
        auto& error = preview.description;
        if (!Gltf::ParseDocument(path, document, error))
        {
            return;
        }
        const auto& data = *document.data;
        if (data.skins_count || data.animations_count)
        {
            error = "Only static meshes can be previewed";
            return;
        }

        // A tiny JSON file can reference a very large .bin, or reuse one accessor in thousands
        // of primitives. Count the expanded geometry before touching any external buffer.
        std::size_t remainingBytes = 16ULL * 1024 * 1024;
        for (std::size_t i = 0; i < data.buffers_count; ++i)
        {
            if (data.buffers[i].size > remainingBytes)
            {
                error = "glTF buffers exceed the 16 MiB preview budget";
                return;
            }
            remainingBytes -= data.buffers[i].size;
        }
        if (!Gltf::ValidateDocumentStructure(data, error))
        {
            return;
        }
        constexpr std::size_t maxVertices = 262144;
        constexpr std::size_t maxIndices = 3 * maxVertices;
        std::size_t vertices = 0;
        std::size_t indices = 0;
        struct WireframePart
        {
            const cgltf_accessor* positions;
            const cgltf_accessor* indices;
        };
        std::vector<WireframePart> parts;
        for (std::size_t i = 0; i < data.meshes_count; ++i)
        {
            const auto& mesh = data.meshes[i];
            for (std::size_t j = 0; j < mesh.primitives_count; ++j)
            {
                const auto& primitive = mesh.primitives[j];
                const auto* pos = cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0);
                const auto* idx = primitive.indices;
                if (!pos || pos->type != cgltf_type_vec3 || pos->component_type != cgltf_component_type_r_32f ||
                    pos->normalized ||
                    (idx && (idx->type != cgltf_type_scalar || idx->normalized ||
                             (idx->component_type != cgltf_component_type_r_8u &&
                              idx->component_type != cgltf_component_type_r_16u &&
                              idx->component_type != cgltf_component_type_r_32u))))
                {
                    error = "Unsupported glTF positions or triangle indices";
                    return;
                }
                const auto corners = idx ? idx->count : pos->count;
                if (pos->count > maxVertices - vertices || corners > maxIndices - indices || parts.size() >= 4096)
                {
                    error = "Expanded glTF geometry exceeds the preview budget";
                    return;
                }
                if (corners % 3 != 0)
                {
                    error = "Incomplete glTF triangle";
                    return;
                }
                vertices += pos->count;
                indices += corners;
                parts.push_back({pos, idx});
            }
        }
        if (parts.empty())
        {
            error = "No static triangles to preview";
            return;
        }
        // Use the checked document itself. Reopening the model by name could read a different
        // manifest and would apply the engine's much larger runtime budgets to that second read.
        if (!Gltf::LoadAndValidateBuffers(document, error))
        {
            return;
        }
        Spark::Graphics::Detail::GLTFStaticMeshData mesh;
        mesh.vertices.reserve(vertices);
        mesh.indices.reserve(indices);
        std::vector<float> positions;
        for (const auto& part : parts)
        {
            if (!Gltf::UnpackFloats(*part.positions, 3, positions, error))
            {
                return;
            }
            const auto base = mesh.vertices.size();
            for (std::size_t i = 0; i < positions.size(); i += 3)
            {
                mesh.vertices.emplace_back().position = {positions[i], positions[i + 1], positions[i + 2]};
            }
            const auto count = part.indices ? part.indices->count : part.positions->count;
            for (std::size_t i = 0; i < count; ++i)
            {
                const auto index = part.indices ? cgltf_accessor_read_index(part.indices, i) : i;
                if (index >= part.positions->count)
                {
                    error = "Invalid glTF triangle index";
                    return;
                }
                mesh.indices.push_back(static_cast<std::uint32_t>(base + index));
            }
        }
        ProjectMesh(preview, mesh);
#else
        (void)path;
        preview.description = "glTF preview unavailable in this build";
#endif
    }

    [[nodiscard]] inline SelectionPreview LoadSelectionPreview(const fs::path& root, const std::string& selected,
                                                               const std::vector<std::string>& files)
    {
        SelectionPreview preview;
        preview.path = selected;
        const auto path = PathFromUtf8(selected);
        std::error_code ec;
        if (!IsConfinedAssetPath(root, path) || !fs::is_regular_file(fs::symlink_status(path, ec)) || ec)
        {
            preview.description = "File unavailable. Refresh the folder.";
            return preview;
        }

        const auto bytes = fs::file_size(path, ec);
        if (ec || bytes == 0)
        {
            preview.description = "File is empty or unreadable";
            return preview;
        }
        preview.bytes = bytes;
        const auto extension = PathToUtf8(path.extension());
        const auto kind = ClassifyAssetKind(extension);
        preview.description = AssetKindLabel(kind);
        if (kind != AssetKind::Mesh && kind != AssetKind::Texture)
        {
            return preview;
        }
        preview.material = MatchMaterial(root, path, files);
        if (bytes > 16ULL * 1024 * 1024)
        {
            preview.description += " (preview limit 16 MiB)";
            return preview;
        }
        if (kind == AssetKind::Texture)
        {
            PreviewTexture(preview, path);
        }
        else if (EqualAssetWord(extension, ".obj"))
        {
            Spark::Graphics::Detail::OBJStaticMeshData mesh;
            if (Spark::Graphics::Detail::LoadOBJStaticMesh(path, mesh, preview.description))
            {
                ProjectMesh(preview, mesh);
            }
        }
        else if (EqualAssetWord(extension, ".glb") || EqualAssetWord(extension, ".gltf"))
        {
            PreviewGLTF(preview, path);
        }
        else
        {
            preview.description = "Static preview supports OBJ, glTF and GLB";
        }
        return preview;
    }
} // namespace SparkEditor::AssetBrowserDetail
