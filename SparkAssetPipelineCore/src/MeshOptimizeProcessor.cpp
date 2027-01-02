#include "SparkAssetPipelineCore/AssetCooker.h"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <numeric>
#include <sstream>
#include <tuple>

// Keep the standalone cooker independent of the engine's cgltf implementation.
#define cgltf_parse SparkCook_cgltf_parse
#define cgltf_parse_file SparkCook_cgltf_parse_file
#define cgltf_load_buffers SparkCook_cgltf_load_buffers
#define cgltf_load_buffer_base64 SparkCook_cgltf_load_buffer_base64
#define cgltf_decode_string SparkCook_cgltf_decode_string
#define cgltf_decode_uri SparkCook_cgltf_decode_uri
#define cgltf_validate SparkCook_cgltf_validate
#define cgltf_free SparkCook_cgltf_free
#define cgltf_node_transform_local SparkCook_cgltf_node_transform_local
#define cgltf_node_transform_world SparkCook_cgltf_node_transform_world
#define cgltf_buffer_view_data SparkCook_cgltf_buffer_view_data
#define cgltf_find_accessor SparkCook_cgltf_find_accessor
#define cgltf_accessor_read_float SparkCook_cgltf_accessor_read_float
#define cgltf_accessor_read_uint SparkCook_cgltf_accessor_read_uint
#define cgltf_accessor_read_index SparkCook_cgltf_accessor_read_index
#define cgltf_num_components SparkCook_cgltf_num_components
#define cgltf_component_size SparkCook_cgltf_component_size
#define cgltf_calc_size SparkCook_cgltf_calc_size
#define cgltf_accessor_unpack_floats SparkCook_cgltf_accessor_unpack_floats
#define cgltf_accessor_unpack_indices SparkCook_cgltf_accessor_unpack_indices
#define cgltf_copy_extras_json SparkCook_cgltf_copy_extras_json
#define cgltf_mesh_index SparkCook_cgltf_mesh_index
#define cgltf_material_index SparkCook_cgltf_material_index
#define cgltf_accessor_index SparkCook_cgltf_accessor_index
#define cgltf_buffer_view_index SparkCook_cgltf_buffer_view_index
#define cgltf_buffer_index SparkCook_cgltf_buffer_index
#define cgltf_image_index SparkCook_cgltf_image_index
#define cgltf_texture_index SparkCook_cgltf_texture_index
#define cgltf_sampler_index SparkCook_cgltf_sampler_index
#define cgltf_skin_index SparkCook_cgltf_skin_index
#define cgltf_camera_index SparkCook_cgltf_camera_index
#define cgltf_light_index SparkCook_cgltf_light_index
#define cgltf_node_index SparkCook_cgltf_node_index
#define cgltf_scene_index SparkCook_cgltf_scene_index
#define cgltf_animation_index SparkCook_cgltf_animation_index
#define cgltf_animation_sampler_index SparkCook_cgltf_animation_sampler_index
#define cgltf_animation_channel_index SparkCook_cgltf_animation_channel_index
#define CGLTF_IMPLEMENTATION
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
#include "../../ThirdParty/Utils/cgltf/cgltf.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace Spark::AssetPipeline
{
    namespace
    {
        constexpr std::size_t MaxElements = 16ULL * 1024 * 1024;
        constexpr std::size_t MaxBufferBytes = 256ULL * 1024 * 1024;
        using Vertex = std::array<float, 8>;
        using Triangle = std::array<std::uint32_t, 3>;

        // Call-local owning buffers. No thread affinity or shared mutable state.
        struct MeshData
        {
            std::vector<Vertex> vertices;
            std::vector<Triangle> triangles;
            std::vector<std::size_t> primitiveEnds;
        };

        bool Fail(std::string& error, const char* message)
        {
            error = message;
            return false;
        }

        bool Finite(const Vertex& vertex)
        {
            return std::all_of(vertex.begin(), vertex.end(), [](float value) { return std::isfinite(value); });
        }

        bool ObjIndex(std::string_view text, std::size_t count, std::uint32_t& result)
        {
            std::int64_t index = 0;
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), index);
            if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || index == 0)
            {
                return false;
            }
            if (index < 0)
            {
                index += static_cast<std::int64_t>(count);
            }
            else
            {
                --index;
            }
            if (index < 0 || static_cast<std::uint64_t>(index) >= count)
            {
                return false;
            }
            result = static_cast<std::uint32_t>(index);
            return true;
        }

        bool ParseObj(std::span<const std::uint8_t> source, MeshData& mesh, std::string& error)
        {
            std::istringstream input(std::string(reinterpret_cast<const char*>(source.data()), source.size()));
            input.imbue(std::locale::classic());
            std::vector<std::array<float, 3>> positions, normals;
            std::vector<std::array<float, 2>> texcoords;
            using Key = std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>;
            std::map<Key, std::uint32_t> remap;
            constexpr auto Missing = std::numeric_limits<std::uint32_t>::max();
            std::string line;
            while (std::getline(input, line))
            {
                if (const auto comment = line.find('#'); comment != std::string::npos)
                {
                    line.resize(comment);
                }
                std::istringstream fields(line);
                fields.imbue(std::locale::classic());
                std::string kind;
                fields >> kind;
                if (kind == "v" || kind == "vn")
                {
                    std::array<float, 3> value{};
                    if (!(fields >> value[0] >> value[1] >> value[2]) ||
                        !std::all_of(value.begin(), value.end(), [](float v) { return std::isfinite(v); }))
                    {
                        return Fail(error, "OBJ has invalid position or normal");
                    }
                    auto& stream = kind == "v" ? positions : normals;
                    if (stream.size() >= MaxElements)
                    {
                        return Fail(error, "OBJ vertex limit exceeded");
                    }
                    stream.push_back(value);
                }
                else if (kind == "vt")
                {
                    std::array<float, 2> value{};
                    if (!(fields >> value[0] >> value[1]) || !std::isfinite(value[0]) || !std::isfinite(value[1]) ||
                        texcoords.size() >= MaxElements)
                    {
                        return Fail(error, "OBJ has invalid texture coordinates");
                    }
                    texcoords.push_back(value);
                }
                else if (kind == "f")
                {
                    Triangle triangle{};
                    for (auto& vertexIndex : triangle)
                    {
                        std::string token;
                        if (!(fields >> token))
                        {
                            return Fail(error, "OBJ face requires three vertices");
                        }
                        std::array<std::uint32_t, 3> indices{Missing, Missing, Missing};
                        std::size_t start = 0;
                        for (std::size_t component = 0; component < 3; ++component)
                        {
                            const auto end = token.find('/', start);
                            const std::string_view value(token.data() + start,
                                                         (end == std::string::npos ? token.size() : end) - start);
                            const std::size_t count = component == 0   ? positions.size()
                                                      : component == 1 ? texcoords.size()
                                                                       : normals.size();
                            if ((!value.empty() || component == 0) && !ObjIndex(value, count, indices[component]))
                            {
                                return Fail(error, "OBJ face index is out of range");
                            }
                            if (end == std::string::npos)
                            {
                                break;
                            }
                            if (component == 2)
                            {
                                return Fail(error, "OBJ face has too many index components");
                            }
                            start = end + 1;
                        }
                        const Key key{indices[0], indices[1], indices[2]};
                        auto [it, inserted] = remap.emplace(key, static_cast<std::uint32_t>(mesh.vertices.size()));
                        if (inserted)
                        {
                            if (mesh.vertices.size() >= MaxElements)
                            {
                                return Fail(error, "OBJ vertex limit exceeded");
                            }
                            Vertex vertex{};
                            std::copy(positions[indices[0]].begin(), positions[indices[0]].end(), vertex.begin());
                            if (indices[2] != Missing)
                            {
                                std::copy(normals[indices[2]].begin(), normals[indices[2]].end(), vertex.begin() + 3);
                            }
                            if (indices[1] != Missing)
                            {
                                std::copy(texcoords[indices[1]].begin(), texcoords[indices[1]].end(),
                                          vertex.begin() + 6);
                            }
                            mesh.vertices.push_back(vertex);
                        }
                        vertexIndex = it->second;
                    }
                    std::string extra;
                    if (fields >> extra)
                    {
                        return Fail(error, "OBJ cooking requires triangulated faces");
                    }
                    if (mesh.triangles.size() >= MaxElements)
                    {
                        return Fail(error, "OBJ triangle limit exceeded");
                    }
                    mesh.triangles.push_back(triangle);
                }
            }
            mesh.primitiveEnds.push_back(mesh.triangles.size());
            return !mesh.triangles.empty() || Fail(error, "OBJ contains no triangles");
        }

        bool ValidAccessor(const cgltf_accessor& accessor)
        {
            if (accessor.is_sparse || !accessor.buffer_view || accessor.count == 0 || accessor.count > MaxElements)
            {
                return false;
            }
            const auto& view = *accessor.buffer_view;
            const std::size_t elementSize = cgltf_calc_size(accessor.type, accessor.component_type);
            const std::size_t alignment = cgltf_component_size(accessor.component_type);
            if (elementSize == 0 || alignment == 0 || accessor.stride < elementSize ||
                accessor.offset % alignment != 0 || view.offset % alignment != 0 || accessor.stride % alignment != 0 ||
                accessor.offset > view.size || elementSize > view.size - accessor.offset)
            {
                return false;
            }
            return accessor.count - 1 <= (view.size - accessor.offset - elementSize) / accessor.stride;
        }

        bool ParseGltf(std::span<const std::uint8_t> source, MeshData& mesh, std::string& error)
        {
            cgltf_options options{};
            cgltf_data* parsed = nullptr;
            if (cgltf_parse(&options, source.data(), source.size(), &parsed) != cgltf_result_success)
            {
                return Fail(error, "Invalid glTF document");
            }
            const std::unique_ptr<cgltf_data, decltype(&cgltf_free)> document(parsed, cgltf_free);
            std::size_t totalBufferBytes = 0;
            for (std::size_t i = 0; i < parsed->buffers_count; ++i)
            {
                const auto& buffer = parsed->buffers[i];
                if (buffer.size > MaxBufferBytes - totalBufferBytes)
                {
                    return Fail(error, "glTF buffer limit exceeded");
                }
                totalBufferBytes += buffer.size;
                if (buffer.uri)
                {
                    const std::string_view uri(buffer.uri);
                    const auto comma = uri.find(',');
                    if (!uri.starts_with("data:") || comma == std::string_view::npos || comma < 7 ||
                        uri.substr(comma - 7, 7) != ";base64")
                    {
                        return Fail(error, "glTF cooking requires embedded buffers");
                    }
                    const auto payload = uri.substr(comma + 1);
                    if (payload.size() != ((buffer.size + 2) / 3) * 4)
                    {
                        return Fail(error, "Invalid glTF base64 buffer length");
                    }
                    for (std::size_t c = 0; c < payload.size(); ++c)
                    {
                        const char ch = payload[c];
                        const bool alphabet = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
                                              (ch >= '0' && ch <= '9') || ch == '+' || ch == '/';
                        const std::size_t padding = (3 - buffer.size % 3) % 3;
                        if (c < payload.size() - padding ? !alphabet : ch != '=')
                        {
                            return Fail(error, "Invalid glTF base64 buffer");
                        }
                    }
                }
            }
            if (cgltf_load_buffers(&options, parsed, nullptr) != cgltf_result_success)
            {
                return Fail(error, "Could not load embedded glTF buffers");
            }
            for (std::size_t i = 0; i < parsed->buffer_views_count; ++i)
            {
                const auto& view = parsed->buffer_views[i];
                if (!view.buffer || !view.buffer->data || view.offset > view.buffer->size ||
                    view.size > view.buffer->size - view.offset || view.has_meshopt_compression)
                {
                    return Fail(error, "Invalid or compressed glTF buffer view");
                }
            }
            for (std::size_t i = 0; i < parsed->accessors_count; ++i)
            {
                if (!ValidAccessor(parsed->accessors[i]))
                {
                    return Fail(error, "Invalid or unsupported glTF accessor");
                }
            }
            for (std::size_t m = 0; m < parsed->meshes_count; ++m)
            {
                const auto& sourceMesh = parsed->meshes[m];
                for (std::size_t p = 0; p < sourceMesh.primitives_count; ++p)
                {
                    const auto& primitive = sourceMesh.primitives[p];
                    if (primitive.type != cgltf_primitive_type_triangles || primitive.targets_count != 0 ||
                        primitive.has_draco_mesh_compression)
                    {
                        return Fail(error, "glTF cooking requires uncompressed static triangles");
                    }
                    const auto* positions = cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0);
                    const auto* normals = cgltf_find_accessor(&primitive, cgltf_attribute_type_normal, 0);
                    const auto* uv = cgltf_find_accessor(&primitive, cgltf_attribute_type_texcoord, 0);
                    if (!positions || positions->type != cgltf_type_vec3 ||
                        (normals && (normals->type != cgltf_type_vec3 || normals->count != positions->count)) ||
                        (uv && (uv->type != cgltf_type_vec2 || uv->count != positions->count)) ||
                        positions->count > MaxElements - mesh.vertices.size())
                    {
                        return Fail(error, "Invalid glTF vertex streams");
                    }
                    for (std::size_t a = 0; a < primitive.attributes_count; ++a)
                    {
                        const auto& attribute = primitive.attributes[a];
                        if (attribute.index != 0 || (attribute.type != cgltf_attribute_type_position &&
                                                     attribute.type != cgltf_attribute_type_normal &&
                                                     attribute.type != cgltf_attribute_type_texcoord))
                        {
                            return Fail(error, "glTF vertex attribute is unsupported by the cooked mesh layout");
                        }
                    }
                    const auto firstVertex = static_cast<std::uint32_t>(mesh.vertices.size());
                    for (std::size_t v = 0; v < positions->count; ++v)
                    {
                        Vertex vertex{};
                        if (!cgltf_accessor_read_float(positions, v, vertex.data(), 3) ||
                            (normals && !cgltf_accessor_read_float(normals, v, vertex.data() + 3, 3)) ||
                            (uv && !cgltf_accessor_read_float(uv, v, vertex.data() + 6, 2)) || !Finite(vertex))
                        {
                            return Fail(error, "Invalid glTF vertex data");
                        }
                        mesh.vertices.push_back(vertex);
                    }
                    const std::size_t count = primitive.indices ? primitive.indices->count : positions->count;
                    if (count % 3 != 0 || count / 3 > MaxElements - mesh.triangles.size() ||
                        (primitive.indices && (primitive.indices->type != cgltf_type_scalar ||
                                               (primitive.indices->component_type != cgltf_component_type_r_8u &&
                                                primitive.indices->component_type != cgltf_component_type_r_16u &&
                                                primitive.indices->component_type != cgltf_component_type_r_32u))))
                    {
                        return Fail(error, "Invalid glTF triangle index stream");
                    }
                    for (std::size_t t = 0; t < count; t += 3)
                    {
                        Triangle triangle{};
                        for (std::size_t c = 0; c < 3; ++c)
                        {
                            const auto index =
                                primitive.indices ? cgltf_accessor_read_index(primitive.indices, t + c) : t + c;
                            if (index >= positions->count)
                            {
                                return Fail(error, "glTF triangle index is out of range");
                            }
                            triangle[c] = firstVertex + static_cast<std::uint32_t>(index);
                        }
                        mesh.triangles.push_back(triangle);
                    }
                    mesh.primitiveEnds.push_back(mesh.triangles.size());
                }
            }
            return !mesh.triangles.empty() || Fail(error, "glTF contains no triangles");
        }

        bool Degenerate(const Triangle& triangle, const std::vector<Vertex>& vertices)
        {
            if (triangle[0] == triangle[1] || triangle[1] == triangle[2] || triangle[2] == triangle[0])
            {
                return true;
            }
            const auto& a = vertices[triangle[0]];
            const auto& b = vertices[triangle[1]];
            const auto& c = vertices[triangle[2]];
            const double x1 = static_cast<double>(b[0]) - a[0];
            const double y1 = static_cast<double>(b[1]) - a[1];
            const double z1 = static_cast<double>(b[2]) - a[2];
            const double x2 = static_cast<double>(c[0]) - a[0];
            const double y2 = static_cast<double>(c[1]) - a[1];
            const double z2 = static_cast<double>(c[2]) - a[2];
            return y1 * z2 - z1 * y2 == 0.0 && z1 * x2 - x1 * z2 == 0.0 && x1 * y2 - y1 * x2 == 0.0;
        }

        // Forsyth cache/valence scoring with a bounded candidate set. Each emitted triangle examines at most
        // 32*64 adjacent candidates. Swap-removal of adjacency entries keeps even high-valence meshes linear.
        // Temporary allocations are proportional to vertex/index count, with a small contiguous simulated LRU cache.
        std::vector<Triangle> Optimize(const std::vector<Triangle>& triangles, std::size_t vertexCount)
        {
            std::vector<std::vector<std::uint32_t>> adjacent(vertexCount);
            std::vector<std::array<std::size_t, 3>> slots(triangles.size());
            for (std::size_t t = 0; t < triangles.size(); ++t)
            {
                for (std::size_t c = 0; c < 3; ++c)
                {
                    auto& list = adjacent[triangles[t][c]];
                    slots[t][c] = list.size();
                    list.push_back(static_cast<std::uint32_t>(t));
                }
            }
            std::vector<Triangle> result;
            result.reserve(triangles.size());
            std::vector<bool> emitted(triangles.size(), false);
            std::vector<std::uint32_t> cache;
            cache.reserve(35);
            std::vector<double> valenceScores(vertexCount, 0.0), vertexScores(vertexCount, 0.0);
            for (std::size_t v = 0; v < vertexCount; ++v)
            {
                if (!adjacent[v].empty())
                {
                    vertexScores[v] = valenceScores[v] = 2.0 / std::sqrt(static_cast<double>(adjacent[v].size()));
                }
            }
            std::array<double, 32> cacheScores{};
            for (std::size_t rank = 0; rank < cacheScores.size(); ++rank)
            {
                cacheScores[rank] = rank < 3 ? 0.75 : std::pow(1.0 - static_cast<double>(rank - 3) / 29.0, 1.5);
            }
            std::size_t fallback = 0;
            while (result.size() != triangles.size())
            {
                std::uint32_t selected = std::numeric_limits<std::uint32_t>::max();
                double best = -1.0;
                for (const auto vertex : cache)
                {
                    const auto& candidates = adjacent[vertex];
                    const auto limit = std::min<std::size_t>(candidates.size(), 64);
                    for (std::size_t candidate = 0; candidate < limit; ++candidate)
                    {
                        const auto t = candidates[candidate];
                        double score = 0.0;
                        for (const auto v : triangles[t])
                        {
                            score += vertexScores[v];
                        }
                        if (score > best || (score == best && t < selected))
                        {
                            selected = t;
                            best = score;
                        }
                    }
                }
                if (selected == std::numeric_limits<std::uint32_t>::max())
                {
                    while (emitted[fallback])
                    {
                        ++fallback;
                    }
                    selected = static_cast<std::uint32_t>(fallback);
                }
                const auto& triangle = triangles[selected];
                result.push_back(triangle);
                emitted[selected] = true;
                for (const auto v : cache)
                {
                    vertexScores[v] = valenceScores[v];
                }
                for (std::size_t c = 0; c < 3; ++c)
                {
                    const auto v = triangle[c];
                    auto& list = adjacent[v];
                    const auto slot = slots[selected][c];
                    const auto moved = list.back();
                    list[slot] = moved;
                    list.pop_back();
                    vertexScores[v] = valenceScores[v] =
                        list.empty() ? 0.0 : 2.0 / std::sqrt(static_cast<double>(list.size()));
                    if (moved != selected)
                    {
                        const auto corner = std::find(triangles[moved].begin(), triangles[moved].end(), v);
                        slots[moved][static_cast<std::size_t>(corner - triangles[moved].begin())] = slot;
                    }
                    const auto position = std::find(cache.begin(), cache.end(), v);
                    if (position != cache.end())
                    {
                        cache.erase(position);
                    }
                    cache.insert(cache.begin(), v);
                }
                cache.resize(std::min<std::size_t>(32, cache.size()));
                for (std::size_t rank = 0; rank < cache.size(); ++rank)
                {
                    vertexScores[cache[rank]] += cacheScores[rank];
                }
            }
            return result;
        }

        void AppendU32(std::vector<std::uint8_t>& output, std::uint32_t value)
        {
            for (unsigned shift = 0; shift < 32; shift += 8)
            {
                output.push_back(static_cast<std::uint8_t>(value >> shift));
            }
        }
    } // namespace

    // Borrows source synchronously and commits the owned output only after success. Independent calls are thread-safe.
    bool MeshOptimizeProcessor::Cook(std::span<const std::uint8_t> source, std::string_view filename,
                                     std::vector<std::uint8_t>& output, std::string& error)
    {
        error.clear();
        if (source.empty() || source.size() > MaxBufferBytes)
        {
            return Fail(error, "Mesh source is empty or exceeds the size limit");
        }
        MeshData mesh;
        const auto dot = filename.find_last_of('.');
        std::string extension(dot == std::string_view::npos ? std::string_view{} : filename.substr(dot));
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c); });
        if (extension == ".obj")
        {
            if (!ParseObj(source, mesh, error))
            {
                return false;
            }
        }
        else if (extension == ".gltf" || extension == ".glb")
        {
            if (!ParseGltf(source, mesh, error))
            {
                return false;
            }
        }
        else
        {
            return Fail(error, "Unsupported mesh extension");
        }

        std::vector<Triangle> optimized;
        std::vector<std::uint32_t> primitiveCounts;
        std::size_t begin = 0;
        for (const auto end : mesh.primitiveEnds)
        {
            std::vector<Triangle> valid;
            valid.reserve(end - begin);
            std::uint32_t firstVertex = std::numeric_limits<std::uint32_t>::max();
            std::uint32_t lastVertex = 0;
            for (std::size_t t = begin; t < end; ++t)
            {
                if (!Degenerate(mesh.triangles[t], mesh.vertices))
                {
                    valid.push_back(mesh.triangles[t]);
                    for (const auto index : mesh.triangles[t])
                    {
                        firstVertex = std::min(firstVertex, index);
                        lastVertex = std::max(lastVertex, index);
                    }
                }
            }
            for (auto& triangle : valid)
            {
                for (auto& index : triangle)
                {
                    index -= firstVertex;
                }
            }
            auto reordered =
                Optimize(valid, valid.empty() ? 0 : static_cast<std::size_t>(lastVertex - firstVertex) + 1);
            for (auto& triangle : reordered)
            {
                for (auto& index : triangle)
                {
                    index += firstVertex;
                }
            }
            primitiveCounts.push_back(static_cast<std::uint32_t>(reordered.size() * 3));
            optimized.insert(optimized.end(), reordered.begin(), reordered.end());
            begin = end;
        }
        constexpr auto Unmapped = std::numeric_limits<std::uint32_t>::max();
        std::vector<std::uint32_t> remap(mesh.vertices.size(), Unmapped);
        std::vector<Vertex> vertices;
        for (auto& triangle : optimized)
        {
            for (auto& index : triangle)
            {
                if (remap[index] == Unmapped)
                {
                    remap[index] = static_cast<std::uint32_t>(vertices.size());
                    vertices.push_back(mesh.vertices[index]);
                }
                index = remap[index];
            }
        }
        std::vector<std::uint8_t> cooked{'S', 'P', 'K', 'M', 'S', 'H', 0, 0};
        AppendU32(cooked, 1);
        AppendU32(cooked, Version);
        AppendU32(cooked, static_cast<std::uint32_t>(vertices.size()));
        AppendU32(cooked, static_cast<std::uint32_t>(optimized.size() * 3));
        AppendU32(cooked, 32);
        AppendU32(cooked, static_cast<std::uint32_t>(primitiveCounts.size()));
        std::uint32_t offset = 0;
        for (const auto count : primitiveCounts)
        {
            AppendU32(cooked, offset);
            AppendU32(cooked, count);
            offset += count;
        }
        for (const auto& vertex : vertices)
        {
            for (const float value : vertex)
            {
                AppendU32(cooked, std::bit_cast<std::uint32_t>(value));
            }
        }
        for (const auto& triangle : optimized)
        {
            for (const auto index : triangle)
            {
                AppendU32(cooked, index);
            }
        }
        output = std::move(cooked);
        return true;
    }
} // namespace Spark::AssetPipeline
