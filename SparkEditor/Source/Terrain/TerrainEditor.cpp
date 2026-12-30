/**
 * @file TerrainEditor.cpp
 * @brief Core terrain editor: lifecycle, load/save, undo/redo, mesh/collision rebuild
 */

#include "TerrainEditor.h"
#include "../Core/EditorDocument.h"
#include "TerrainValidation.h"
#include "Utils/LogMacros.h"
#include "Utils/Validate.h"
#include "../Core/EditorIcons.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Engine/ECS/Components/TerrainComponents.h"
#include "Engine/ECS/Components/CoreComponents.h"
#include "Graphics/TerrainAssetFormat.h"
#include "Graphics/TerrainRenderer.h"

#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <utility>

using namespace DirectX;
namespace SparkEditor
{
    // The tag is runtime-only. Replacing the registry invalidates it even when the new
    // document reuses the same World address and versioned entity number.
    struct TerrainRuntimeBinding
    {
        const ::World* runtime;
        const ::World* document;
        entt::entity entity;
        std::string asset;
    };
    struct TerrainRuntimeClaim
    {
        std::weak_ptr<const TerrainRuntimeBinding> owner;
    };

    namespace
    {
        namespace Format = Spark::Graphics::SparkTerrain;

        void WriteU8(std::ofstream& file, uint8_t value)
        {
            file.write(reinterpret_cast<const char*>(&value), sizeof(value));
        }

        void WriteU32(std::ofstream& file, uint32_t value)
        {
            file.write(reinterpret_cast<const char*>(&value), sizeof(value));
        }

        void WriteI32(std::ofstream& file, int32_t value)
        {
            file.write(reinterpret_cast<const char*>(&value), sizeof(value));
        }

        void WriteF32(std::ofstream& file, float value)
        {
            file.write(reinterpret_cast<const char*>(&value), sizeof(value));
        }

        void WriteString(std::ofstream& file, const std::string& value)
        {
            const auto length = static_cast<uint32_t>(std::min<size_t>(value.size(), Format::kMaxStringLength));
            WriteU32(file, length);
            if (length > 0)
            {
                file.write(value.data(), static_cast<std::streamsize>(length));
            }
        }
    } // namespace

    /// Validate borrowed editor data before persistence or publication. Allocation-free and safe on any
    /// thread while the caller keeps the terrain unchanged. Work is linear in samples and detail instances.
    bool IsValidTerrainData(const TerrainData& terrain)
    {
        const auto& hm = terrain.heightmap;
        size_t count = 0;
        if (!std::isfinite(terrain.size) || terrain.size <= 0.0f || !std::isfinite(terrain.position.x) ||
            !std::isfinite(terrain.position.y) || !std::isfinite(terrain.position.z) ||
            !std::isfinite(terrain.lodBias) || terrain.lodLevels < Format::kMinLodLevels ||
            terrain.lodLevels > Format::kMaxLodLevels || hm.width != hm.height ||
            hm.width < Format::kMinHeightmapResolution || hm.width > Format::kMaxHeightmapResolution ||
            !CheckedHeightmapSampleCount(hm.width, hm.height, count) || hm.heights.size() != count ||
            !std::isfinite(hm.scale) || !std::isfinite(hm.minHeight) || !std::isfinite(hm.maxHeight) ||
            hm.minHeight > hm.maxHeight)
        {
            return false;
        }

        const double maxFloat = (std::numeric_limits<float>::max)();
        for (const float sample : hm.heights)
        {
            const double scaled = static_cast<double>(sample) * hm.scale;
            if (!std::isfinite(sample) || !std::isfinite(scaled) || std::abs(scaled) > maxFloat)
            {
                return false;
            }
            // Match the rounded float product used by the mesh and collision builders before
            // checking the addition, so a product rounding upward cannot hide an overflowing sum.
            const float scaledHeight = static_cast<float>(scaled);
            const double worldHeight = static_cast<double>(scaledHeight) + terrain.position.y;
            if (!std::isfinite(worldHeight) || std::abs(worldHeight) > maxFloat)
            {
                return false;
            }
        }

        if (terrain.textureLayers.size() > Format::kMaxTextureLayers || terrain.splatmapResolution < 0 ||
            terrain.splatmapResolution > Format::kMaxSplatmapResolution ||
            terrain.detailMeshes.size() > Format::kMaxDetailMeshes)
        {
            return false;
        }
        const uint64_t splatBytes =
            static_cast<uint64_t>(terrain.splatmapResolution) * static_cast<uint64_t>(terrain.splatmapResolution) * 4u;
        if (terrain.splatmaps.size() != splatBytes)
        {
            return false;
        }
        for (const auto& layer : terrain.textureLayers)
        {
            if (!layer || !std::isfinite(layer->tiling.x) || !std::isfinite(layer->tiling.y) ||
                !std::isfinite(layer->offset.x) || !std::isfinite(layer->offset.y) || !std::isfinite(layer->opacity) ||
                !std::isfinite(layer->metallic) || !std::isfinite(layer->roughness) ||
                !std::isfinite(layer->normalStrength) || !std::isfinite(layer->minHeight) ||
                !std::isfinite(layer->maxHeight) || !std::isfinite(layer->minSlope) ||
                !std::isfinite(layer->maxSlope) || !std::isfinite(layer->placementStrength))
            {
                return false;
            }
        }
        for (const auto& mesh : terrain.detailMeshes)
        {
            if (!mesh || !std::isfinite(mesh->density) || !std::isfinite(mesh->viewDistance) ||
                !std::isfinite(mesh->scaleRange.x) || !std::isfinite(mesh->scaleRange.y) ||
                !std::isfinite(mesh->rotationRange.x) || !std::isfinite(mesh->rotationRange.y) ||
                !std::isfinite(mesh->minHeight) || !std::isfinite(mesh->maxHeight) || !std::isfinite(mesh->minSlope) ||
                !std::isfinite(mesh->maxSlope))
            {
                return false;
            }
        }
        for (const auto& instances : terrain.detailInstances)
        {
            if (instances.size() > Format::kMaxDetailInstancesPerMesh)
            {
                return false;
            }
            for (const auto& position : instances)
            {
                if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
                {
                    return false;
                }
            }
        }
        return true;
    }

    TerrainEditor::TerrainEditor(EditorDocument* document)
        : EditorPanel("Terrain Editor", "terrain_editor"), m_document(document)
    {
    }

    TerrainEditor::~TerrainEditor() = default;

    bool TerrainEditor::Initialize()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Initializing Terrain Editor panel");
        return true;
    }

    void TerrainEditor::Update(float deltaTime)
    {
        if (m_isApplyingTool)
        {
            m_lastToolTime += deltaTime;
        }

        // Deferred mesh/collision rebuild after tool strokes
        if (m_meshDirty)
        {
            UpdateTerrainMesh();
        }
        if (m_collisionDirty)
        {
            UpdateTerrainCollision();
        }
    }

    void TerrainEditor::Render()
    {
        if (!IsVisible())
        {
            return;
        }

        if (BeginPanel())
        {
            if (!m_currentTerrain)
            {
                RenderNoTerrainView();
            }
            else
            {
                RenderToolPalette();
                ImGui::Separator();
                RenderBrushSettings();
                ImGui::Separator();

                if (m_showHeightmapTools)
                {
                    RenderHeightmapTools();
                }
                if (m_showTexturePainting)
                {
                    RenderTexturePaintingTools();
                }
                if (m_showDetailPlacement)
                {
                    RenderDetailPlacementTools();
                }
                if (m_showGenerationTools)
                {
                    RenderGenerationTools();
                }

                ImGui::Separator();
                RenderTerrainProperties();
            }
        }
        EndPanel();
    }

    void TerrainEditor::Shutdown()
    {
        std::cout << "Shutting down Terrain Editor panel\n";
        m_runtimeBinding.reset();
        m_acquireBinding = false;
        m_currentTerrain.reset();
        ClearPaintHistory();
        m_meshVertices.clear();
        m_meshNormals.clear();
        m_meshIndices.clear();
        m_collisionHeights.clear();
    }

    bool TerrainEditor::HandleEvent(const std::string& eventType, void* /*eventData*/)
    {
        if (eventType == "terrain_create")
        {
            CreateNewTerrain();
            return true;
        }
        return false;
    }

    void TerrainEditor::CreateNewTerrain(float size, int heightmapResolution, const XMFLOAT3& position)
    {
        size_t sampleCount = 0;
        if (!CheckedHeightmapSampleCount(heightmapResolution, heightmapResolution, sampleCount) ||
            heightmapResolution < Format::kMinHeightmapResolution ||
            heightmapResolution > Format::kMaxHeightmapResolution || !std::isfinite(size) || size <= 0.0f ||
            !std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
        {
            m_terrainIoMessage = "Terrain requires finite bounds and a valid heightmap resolution.";
            return;
        }
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Creating new terrain: size=%.1f, resolution=%d", size,
                       heightmapResolution);
        m_currentTerrain = std::make_unique<TerrainData>();
        m_currentTerrain->name = "New Terrain";
        m_currentTerrain->size = size;
        m_currentTerrain->position = position;
        m_currentTerrain->heightmap.width = heightmapResolution;
        m_currentTerrain->heightmap.height = heightmapResolution;
        m_currentTerrain->heightmap.heights.resize(sampleCount, 0.0f);

        m_currentTerrain->splatmaps.resize(static_cast<size_t>(m_currentTerrain->splatmapResolution) *
                                               static_cast<size_t>(m_currentTerrain->splatmapResolution) * 4,
                                           0);
        m_currentTerrain->AddTextureLayer("Grass");

        ClearPaintHistory();
        m_selectedTextureLayer = 0;
        m_terrainFilePath.clear();
        RefreshPathBuffers();
        m_acquireBinding = true;
        UpdateTerrainMesh();
        UpdateTerrainCollision();
        SetModified(true);
    }

    bool TerrainEditor::LoadTerrain(const std::string& filePath)
    {
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Loading terrain from: %s", filePath.c_str());
        std::ifstream file(filePath, std::ios::binary);
        if (!file.is_open())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Failed to open terrain file: %s", filePath.c_str());
            return false;
        }

        Format::Reader reader(file);

        uint32_t magic = 0;
        uint32_t version = 0;
        reader.ReadU32(magic);
        reader.ReadU32(version);
        if (reader.Failed() || magic != Format::kMagic)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Not a .sparkterrain file: %s", filePath.c_str());
            return false;
        }
        if (version != Format::kVersion)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Unsupported .sparkterrain version %u (expected %u): %s",
                            version, Format::kVersion, filePath.c_str());
            return false;
        }

        auto terrain = std::make_unique<TerrainData>();

        reader.ReadString(terrain->name);
        reader.ReadF32(terrain->size);
        reader.ReadF32(terrain->position.x);
        reader.ReadF32(terrain->position.y);
        reader.ReadF32(terrain->position.z);

        int32_t lodLevels = 4;
        uint8_t generateCollider = 1;
        reader.ReadI32(lodLevels);
        reader.ReadF32(terrain->lodBias);
        reader.ReadU8(generateCollider);
        terrain->lodLevels = lodLevels;
        terrain->generateCollider = (generateCollider != 0);

        int32_t hmWidth = 0;
        int32_t hmHeight = 0;
        reader.ReadI32(hmWidth);
        reader.ReadI32(hmHeight);
        reader.ReadF32(terrain->heightmap.scale);
        reader.ReadF32(terrain->heightmap.minHeight);
        reader.ReadF32(terrain->heightmap.maxHeight);
        if (reader.Failed() || hmWidth != hmHeight || hmWidth < Format::kMinHeightmapResolution ||
            hmWidth > Format::kMaxHeightmapResolution)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Rejected terrain heightmap %dx%d in %s", hmWidth, hmHeight,
                            filePath.c_str());
            return false;
        }
        terrain->heightmap.width = hmWidth;
        terrain->heightmap.height = hmHeight;

        size_t heightCount = 0;
        if (!CheckedHeightmapSampleCount(hmWidth, hmHeight, heightCount) ||
            heightCount > reader.Remaining() / sizeof(float))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Truncated terrain heightmap in %s", filePath.c_str());
            return false;
        }
        terrain->heightmap.heights.resize(static_cast<size_t>(heightCount));
        reader.ReadBytes(terrain->heightmap.heights.data(), heightCount * sizeof(float));

        uint32_t layerCount = 0;
        reader.ReadU32(layerCount);
        if (reader.Failed() || layerCount > Format::kMaxTextureLayers)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Rejected terrain layer count %u in %s", layerCount,
                            filePath.c_str());
            return false;
        }
        for (uint32_t i = 0; i < layerCount && !reader.Failed(); ++i)
        {
            std::string layerName;
            reader.ReadString(layerName);
            TerrainTextureLayer* layer = terrain->AddTextureLayer(layerName);
            if (!layer)
            {
                return false;
            }
            reader.ReadString(layer->diffuseTexture);
            reader.ReadString(layer->normalTexture);
            reader.ReadString(layer->maskTexture);
            reader.ReadF32(layer->tiling.x);
            reader.ReadF32(layer->tiling.y);
            reader.ReadF32(layer->offset.x);
            reader.ReadF32(layer->offset.y);
            reader.ReadF32(layer->opacity);
            reader.ReadF32(layer->metallic);
            reader.ReadF32(layer->roughness);
            reader.ReadF32(layer->normalStrength);
        }

        int32_t splatRes = 0;
        reader.ReadI32(splatRes);
        if (reader.Failed() || splatRes < 0 || splatRes > Format::kMaxSplatmapResolution)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Rejected terrain splatmap resolution %d in %s", splatRes,
                            filePath.c_str());
            return false;
        }
        terrain->splatmapResolution = splatRes;
        const uint64_t splatSize = static_cast<uint64_t>(splatRes) * static_cast<uint64_t>(splatRes) * 4u;
        if (splatSize > reader.Remaining())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Truncated terrain splatmap in %s", filePath.c_str());
            return false;
        }
        terrain->splatmaps.resize(static_cast<size_t>(splatSize));
        reader.ReadBytes(terrain->splatmaps.data(), splatSize);

        uint32_t detailMeshCount = 0;
        reader.ReadU32(detailMeshCount);
        if (reader.Failed() || detailMeshCount > Format::kMaxDetailMeshes)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Rejected terrain detail mesh count %u in %s", detailMeshCount,
                            filePath.c_str());
            return false;
        }
        terrain->detailInstances.resize(detailMeshCount);
        for (uint32_t i = 0; i < detailMeshCount && !reader.Failed(); ++i)
        {
            auto mesh = std::make_unique<TerrainDetailMesh>();
            reader.ReadString(mesh->name);
            reader.ReadString(mesh->meshPath);
            reader.ReadString(mesh->materialPath);
            reader.ReadF32(mesh->density);
            reader.ReadF32(mesh->viewDistance);

            uint32_t instanceCount = 0;
            reader.ReadU32(instanceCount);
            if (reader.Failed() || instanceCount > Format::kMaxDetailInstancesPerMesh)
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Rejected terrain detail instance count %u in %s",
                                instanceCount, filePath.c_str());
                return false;
            }
            const uint64_t instanceBytes = static_cast<uint64_t>(instanceCount) * sizeof(XMFLOAT3);
            if (instanceBytes > reader.Remaining())
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Truncated terrain detail instances in %s",
                                filePath.c_str());
                return false;
            }
            auto& instances = terrain->detailInstances[i];
            instances.resize(instanceCount);
            if (instanceCount > 0)
            {
                reader.ReadBytes(instances.data(), instanceBytes);
            }

            terrain->detailMeshes.push_back(std::move(mesh));
        }

        if (reader.Failed() || !IsValidTerrainData(*terrain))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Failed to parse or validate terrain file: %s",
                            filePath.c_str());
            return false;
        }

        m_currentTerrain = std::move(terrain);
        m_terrainFilePath = filePath;
        ClearPaintHistory();
        m_selectedTextureLayer = 0;
        RefreshPathBuffers();
        m_acquireBinding = true;
        UpdateTerrainMesh();
        UpdateTerrainCollision();
        SetModified(false);
        return true;
    }

    std::string TerrainEditor::DefaultTerrainPath(const std::string& terrainName)
    {
        std::string safeName;
        safeName.reserve(terrainName.size());
        for (char c : terrainName)
        {
            safeName.push_back((c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' ||
                                c == '>' || c == '|')
                                   ? '_'
                                   : c);
        }
        if (safeName.empty())
        {
            safeName = "terrain";
        }
        return "Assets/Terrains/" + safeName + ".sparkterrain";
    }

    bool TerrainEditor::SaveTerrain(const std::string& filePath)
    {
        if (!m_currentTerrain)
        {
            return false;
        }

        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Saving terrain '%s' to: %s", m_currentTerrain->name.c_str(),
                       filePath.c_str());

        // Validate before directory creation or opening the destination, preserving an existing file
        // when any authored field cannot be consumed safely by the editor and runtime.
        if (!IsValidTerrainData(*m_currentTerrain))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Refusing to save invalid terrain data");
            return false;
        }
        const TerrainHeightmap& heightmap = m_currentTerrain->heightmap;
        const size_t expectedHeights = heightmap.heights.size();
        const size_t expectedSplatBytes = m_currentTerrain->splatmaps.size();

        const std::filesystem::path target(filePath);
        if (target.has_parent_path() && !target.parent_path().empty())
        {
            std::error_code createError;
            std::filesystem::create_directories(target.parent_path(), createError);
            if (createError)
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Failed to create terrain directory '%s': %s",
                                target.parent_path().string().c_str(), createError.message().c_str());
                return false;
            }
        }

        std::ofstream file(filePath, std::ios::binary);
        if (!file.is_open())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Failed to save terrain to: %s", filePath.c_str());
            return false;
        }

        WriteU32(file, Format::kMagic);
        WriteU32(file, Format::kVersion);

        WriteString(file, m_currentTerrain->name);
        WriteF32(file, m_currentTerrain->size);
        WriteF32(file, m_currentTerrain->position.x);
        WriteF32(file, m_currentTerrain->position.y);
        WriteF32(file, m_currentTerrain->position.z);
        WriteI32(file, m_currentTerrain->lodLevels);
        WriteF32(file, m_currentTerrain->lodBias);
        WriteU8(file, m_currentTerrain->generateCollider ? 1u : 0u);

        WriteI32(file, m_currentTerrain->heightmap.width);
        WriteI32(file, m_currentTerrain->heightmap.height);
        WriteF32(file, m_currentTerrain->heightmap.scale);
        WriteF32(file, m_currentTerrain->heightmap.minHeight);
        WriteF32(file, m_currentTerrain->heightmap.maxHeight);

        // Exactly width*height floats: validated above, so the container and the header agree.
        if (expectedHeights > 0)
        {
            file.write(reinterpret_cast<const char*>(heightmap.heights.data()),
                       static_cast<std::streamsize>(expectedHeights * sizeof(float)));
        }

        WriteU32(file, static_cast<uint32_t>(m_currentTerrain->textureLayers.size()));
        for (const auto& layer : m_currentTerrain->textureLayers)
        {
            WriteString(file, layer->name);
            WriteString(file, layer->diffuseTexture);
            WriteString(file, layer->normalTexture);
            WriteString(file, layer->maskTexture);
            WriteF32(file, layer->tiling.x);
            WriteF32(file, layer->tiling.y);
            WriteF32(file, layer->offset.x);
            WriteF32(file, layer->offset.y);
            WriteF32(file, layer->opacity);
            WriteF32(file, layer->metallic);
            WriteF32(file, layer->roughness);
            WriteF32(file, layer->normalStrength);
        }

        WriteI32(file, m_currentTerrain->splatmapResolution);
        // Exactly splatRes*splatRes*4 bytes: validated above.
        if (expectedSplatBytes > 0)
        {
            file.write(reinterpret_cast<const char*>(m_currentTerrain->splatmaps.data()),
                       static_cast<std::streamsize>(expectedSplatBytes));
        }

        WriteU32(file, static_cast<uint32_t>(m_currentTerrain->detailMeshes.size()));
        for (size_t i = 0; i < m_currentTerrain->detailMeshes.size(); ++i)
        {
            const auto& mesh = m_currentTerrain->detailMeshes[i];
            WriteString(file, mesh->name);
            WriteString(file, mesh->meshPath);
            WriteString(file, mesh->materialPath);
            WriteF32(file, mesh->density);
            WriteF32(file, mesh->viewDistance);

            const std::vector<XMFLOAT3> empty;
            const std::vector<XMFLOAT3>& instances =
                i < m_currentTerrain->detailInstances.size() ? m_currentTerrain->detailInstances[i] : empty;
            WriteU32(file, static_cast<uint32_t>(instances.size()));
            if (!instances.empty())
            {
                file.write(reinterpret_cast<const char*>(instances.data()),
                           static_cast<std::streamsize>(instances.size() * sizeof(XMFLOAT3)));
            }
        }

        file.flush();
        if (!file.good())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Terrain write failed: %s", filePath.c_str());
            return false;
        }

        // Save As must not keep publishing to the asset we just left.
        if (!m_terrainFilePath.empty() && filePath != m_terrainFilePath)
        {
            m_runtimeBinding.reset();
        }
        m_terrainFilePath = filePath;
        RefreshPathBuffers();
        SetModified(false);

        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Terrain saved to: %s (heightmap=%dx%d, layers=%zu, splatmap=%d)",
                       filePath.c_str(), m_currentTerrain->heightmap.width, m_currentTerrain->heightmap.height,
                       m_currentTerrain->textureLayers.size(), m_currentTerrain->splatmapResolution);

        return true;
    }

    void TerrainEditor::PlaceDetailMeshes(int detailIndex, const XMFLOAT4& region, float density)
    {
        if (!m_currentTerrain || detailIndex < 0 ||
            detailIndex >= static_cast<int>(m_currentTerrain->detailMeshes.size()) || !std::isfinite(region.x) ||
            !std::isfinite(region.y) || !std::isfinite(region.z) || !std::isfinite(region.w) || region.x > region.z ||
            region.y > region.w || !std::isfinite(density) || density <= 0.0f)
        {
            return;
        }

        const double step = 1.0 / std::max(static_cast<double>(density), 0.1);
        const double columns = std::floor((static_cast<double>(region.z) - region.x) / step) + 1.0;
        const double rows = std::floor((static_cast<double>(region.w) - region.y) / step) + 1.0;
        const size_t index = static_cast<size_t>(detailIndex);
        const size_t existing =
            index < m_currentTerrain->detailInstances.size() ? m_currentTerrain->detailInstances[index].size() : 0;
        if (existing >= Format::kMaxDetailInstancesPerMesh ||
            columns * rows > static_cast<double>(Format::kMaxDetailInstancesPerMesh - existing))
        {
            return;
        }
        if (m_currentTerrain->detailInstances.size() <= index)
        {
            m_currentTerrain->detailInstances.resize(index + 1);
        }
        auto& instances = m_currentTerrain->detailInstances[index];
        for (size_t column = 0; column < static_cast<size_t>(columns); ++column)
        {
            for (size_t row = 0; row < static_cast<size_t>(rows); ++row)
            {
                const float px = static_cast<float>(region.x + static_cast<double>(column) * step);
                const float pz = static_cast<float>(region.y + static_cast<double>(row) * step);
                const float height = m_currentTerrain->heightmap.GetHeightInterpolated(px, pz, m_currentTerrain->size);
                instances.push_back({px, height, pz});
            }
        }
        SetModified(true);
    }

    bool TerrainEditor::RemoveTextureLayer(int index)
    {
        auto* layer = m_currentTerrain ? m_currentTerrain->GetTextureLayer(index) : nullptr;
        if (!layer || layer->isLocked || !IsValidTerrainData(*m_currentTerrain))
        {
            return false;
        }

        m_currentTerrain->RemoveTextureLayer(index);
        ClearPaintHistory();
        if (m_selectedTextureLayer > index ||
            m_selectedTextureLayer >= static_cast<int>(m_currentTerrain->textureLayers.size()))
        {
            m_selectedTextureLayer = std::max(0, m_selectedTextureLayer - 1);
        }
        SetModified(true);
        SyncToEngine();
        return true;
    }
    // --- Tool dispatch ---

    void TerrainEditor::ApplyToolAtPosition(const XMFLOAT3& worldPosition, float strength)
    {
        size_t sampleCount = 0;
        if (!m_currentTerrain || !std::isfinite(m_brushSettings.falloff) || m_brushSettings.falloff < 0.f ||
            m_brushSettings.falloff > 1.f || m_brushSettings.strength <= 0.f || m_brushSettings.strength > 1.f ||
            strength <= 0.f ||
            !IsValidTerrainBrushStroke(m_brushSettings.radius, m_brushSettings.strength, strength, worldPosition.x,
                                       worldPosition.y, worldPosition.z) ||
            !std::isfinite(m_currentTerrain->size) || m_currentTerrain->size <= 0.0f ||
            !CheckedHeightmapSampleCount(m_currentTerrain->heightmap.width, m_currentTerrain->heightmap.height,
                                         sampleCount) ||
            m_currentTerrain->heightmap.heights.size() != sampleCount)
        {
            return;
        }

        switch (m_currentTool)
        {
        case TerrainTool::SCULPT_RAISE:
        case TerrainTool::SCULPT_LOWER:
        case TerrainTool::SCULPT_SMOOTH:
        case TerrainTool::SCULPT_FLATTEN:
            ApplySculptingTool(worldPosition, strength);
            break;
        case TerrainTool::PAINT_TEXTURE:
            ApplyTexturePaintingTool(worldPosition, strength);
            break;
        case TerrainTool::PAINT_DETAIL:
        case TerrainTool::PAINT_TREES:
            ApplyDetailPlacementTool(worldPosition, strength);
            break;
        default:
            break;
        }
    }

    // --- Undo/redo ---

    void TerrainEditor::ClearPaintHistory()
    {
        m_currentOperation.reset();
        m_undoStack.clear();
        m_redoStack.clear();
        m_paintMessage.clear();
        m_stampOffset[0] = m_stampOffset[1] = 0.f;
    }

    // A rectangular snapshot of one channel is swapped in both directions. Undo and
    // redo therefore never overwrite a different layer or allocate a second texture.
    bool TerrainEditor::ExchangePaint(TerrainOperation& op)
    {
        if (!m_currentTerrain || op.type != TerrainOperation::TEXTURE_PAINTING ||
            op.resolution != m_currentTerrain->splatmapResolution || op.channel < 0 || op.channel >= 4 ||
            op.resolution <= 0 || op.resolution > Format::kMaxSplatmapResolution ||
            m_currentTerrain->splatmaps.size() != static_cast<size_t>(op.resolution) * op.resolution * 4)
        {
            return false;
        }
        auto* layer = m_currentTerrain->GetTextureLayer(op.channel);
        if (!layer || layer->lifetime.token != op.layer.lock())
        {
            m_paintMessage = "The painted layer has been removed or replaced.";
            return false;
        }
        if (layer->isLocked || !layer->isVisible)
        {
            m_paintMessage = "Show and unlock the original layer to change paint history.";
            return false;
        }
        const auto& r = op.affectedRegion;
        const int left = static_cast<int>(r.x), top = static_cast<int>(r.y);
        const int right = static_cast<int>(r.z), bottom = static_cast<int>(r.w);
        if (left < 0 || top < 0 || right > op.resolution || bottom > op.resolution || right <= left || bottom <= top ||
            op.undoData.size() != static_cast<size_t>(right - left) * (bottom - top) ||
            op.changedMask.size() != (op.undoData.size() + 7) / 8)
        {
            return false;
        }
        size_t index = 0;
        for (int y = top; y < bottom; ++y)
        {
            for (int x = left; x < right; ++x)
            {
                if ((op.changedMask[index / 8] & (1u << (index % 8))) != 0)
                {
                    std::swap(
                        m_currentTerrain->splatmaps[(static_cast<size_t>(y) * op.resolution + x) * 4 + op.channel],
                        op.undoData[index]);
                }
                ++index;
            }
        }
        SetModified(true);
        SyncToEngine();
        return true;
    }

    void TerrainEditor::BeginTerrainOperation(TerrainOperation::Type operationType, const std::string& description)
    {
        m_currentOperation = std::make_unique<TerrainOperation>();
        m_currentOperation->type = operationType;
        m_currentOperation->description = description;
    }

    void TerrainEditor::EndTerrainOperation()
    {
        if (!m_currentOperation || m_currentOperation->undoData.empty())
        {
            m_currentOperation.reset();
            return;
        }

        m_undoStack.push_back(std::move(m_currentOperation));
        m_redoStack.clear();

        // Also bound bytes. One maximum-resolution channel and its mask fit in this budget.
        size_t bytes = 0;
        for (const auto& entry : m_undoStack)
        {
            bytes += entry->undoData.size() + entry->changedMask.size();
        }
        constexpr size_t budget = 72u * 1024u * 1024u;
        while (static_cast<int>(m_undoStack.size()) > m_maxUndoOperations || bytes > budget)
        {
            bytes -= m_undoStack.front()->undoData.size() + m_undoStack.front()->changedMask.size();
            m_undoStack.erase(m_undoStack.begin());
        }
    }

    void TerrainEditor::UndoOperation()
    {
        if (m_undoStack.empty() || !m_currentTerrain || !IsValidTerrainData(*m_currentTerrain) ||
            !ExchangePaint(*m_undoStack.back()))
        {
            return;
        }
        m_paintMessage = "Undid " + m_undoStack.back()->description;
        m_redoStack.push_back(std::move(m_undoStack.back()));
        m_undoStack.pop_back();
    }

    void TerrainEditor::RedoOperation()
    {
        if (m_redoStack.empty() || !m_currentTerrain || !IsValidTerrainData(*m_currentTerrain) ||
            !ExchangePaint(*m_redoStack.back()))
        {
            return;
        }
        m_paintMessage = "Redid " + m_redoStack.back()->description;
        m_undoStack.push_back(std::move(m_redoStack.back()));
        m_redoStack.pop_back();
    }

    // --- Mesh/collision rebuild ---

    void TerrainEditor::UpdateTerrainMesh()
    {
        m_meshDirty = false;
        if (!m_currentTerrain)
        {
            return;
        }

        const auto& hm = m_currentTerrain->heightmap;
        const int w = hm.width;
        const int h = hm.height;
        size_t vertCount = 0;
        if (w < 2 || h < 2 || !CheckedHeightmapSampleCount(w, h, vertCount) || hm.heights.size() != vertCount ||
            vertCount > m_meshVertices.max_size() || vertCount > m_meshNormals.max_size() ||
            static_cast<size_t>(w - 1) * static_cast<size_t>(h - 1) > m_meshIndices.max_size() / 6)
        {
            return;
        }

        // Publish only a complete, indexable heightmap.
        SyncToEngine();

        float terrainSize = m_currentTerrain->size;
        float cellSize = terrainSize / static_cast<float>(w - 1);
        float halfSize = terrainSize * 0.5f;

        // Build vertex positions from heightmap
        m_meshVertices.resize(vertCount);
        for (int y = 0; y < h; ++y)
        {
            for (int x = 0; x < w; ++x)
            {
                size_t idx = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
                m_meshVertices[idx] = {static_cast<float>(x) * cellSize - halfSize + m_currentTerrain->position.x,
                                       hm.GetHeight(x, y) * hm.scale + m_currentTerrain->position.y,
                                       static_cast<float>(y) * cellSize - halfSize + m_currentTerrain->position.z};
            }
        }

        // Build normals via central-difference on the heightmap
        m_meshNormals.resize(vertCount);
        for (int y = 0; y < h; ++y)
        {
            for (int x = 0; x < w; ++x)
            {
                const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
                m_meshNormals[idx] = CalculateTerrainNormal(x, y);
            }
        }

        // Build triangle indices — two triangles per heightmap quad
        m_meshIndices.clear();
        m_meshIndices.reserve(static_cast<size_t>(w - 1) * static_cast<size_t>(h - 1) * 6);
        for (int y = 0; y < h - 1; ++y)
        {
            for (int x = 0; x < w - 1; ++x)
            {
                auto tl = static_cast<uint32_t>(y * w + x);
                auto tr = static_cast<uint32_t>(y * w + x + 1);
                auto bl = static_cast<uint32_t>((y + 1) * w + x);
                auto br = static_cast<uint32_t>((y + 1) * w + x + 1);
                m_meshIndices.push_back(tl);
                m_meshIndices.push_back(bl);
                m_meshIndices.push_back(tr);
                m_meshIndices.push_back(tr);
                m_meshIndices.push_back(bl);
                m_meshIndices.push_back(br);
            }
        }
    }

    void TerrainEditor::UpdateTerrainCollision()
    {
        m_collisionDirty = false;
        if (!m_currentTerrain)
        {
            return;
        }

        auto& hm = m_currentTerrain->heightmap;
        size_t count = 0;
        if (!CheckedHeightmapSampleCount(hm.width, hm.height, count) || hm.heights.size() != count)
        {
            return;
        }

        // Build a contiguous world-space height array for physics heightfield shapes.
        // Bullet Physics uses this directly for btHeightfieldTerrainShape.
        m_collisionHeights.resize(count);
        float posY = m_currentTerrain->position.y;
        for (size_t i = 0; i < count; ++i)
        {
            m_collisionHeights[i] = hm.heights[i] * hm.scale + posY;
        }
    }

    // =========================================================================
    // Engine sync — push editor terrain data to ECS TerrainComponent
    // =========================================================================

    void TerrainEditor::SyncToEngine()
    {
        // Binding is attempted exactly once per successful New or Load. A later stamp
        // must never discover a target in a different document or a newly installed world.
        const bool acquire = std::exchange(m_acquireBinding, false);
        auto* ctx = EngineContext::Get();
        auto* world = ctx ? ctx->GetWorld() : nullptr;
        const auto* documentWorld = m_document ? m_document->GetWorld() : nullptr;
        if (!m_currentTerrain || !world || (m_document && (!documentWorld || documentWorld == world)))
        {
            m_runtimeBinding.reset();
            return;
        }
        if (!IsValidTerrainData(*m_currentTerrain))
        {
            if (acquire)
            {
                m_runtimeBinding.reset();
            }
            return;
        }

        auto& reg = world->GetRegistry();
        const auto owns = [&](const std::shared_ptr<const TerrainRuntimeBinding>& binding)
        {
            if (!binding || binding->runtime != world || binding->document != documentWorld ||
                !reg.valid(binding->entity))
            {
                return false;
            }
            const auto* claim = reg.try_get<TerrainRuntimeClaim>(binding->entity);
            const auto* component = reg.try_get<TerrainComponent>(binding->entity);
            return claim && claim->owner.lock() == binding && component &&
                   component->terrainAssetPath == binding->asset;
        };

        if (acquire)
        {
            const auto previous = std::move(m_runtimeBinding);
            entt::entity target = entt::null, only = entt::null;
            size_t count = 0;
            const auto view = reg.view<TerrainComponent>();
            for (auto candidate : view)
            {
                ++count;
                only = candidate;
                const auto& component = reg.get<TerrainComponent>(candidate);
                if (!m_terrainFilePath.empty() && component.terrainAssetPath == m_terrainFilePath)
                {
                    if (target != entt::null)
                    {
                        return; // Two instances of the same asset are ambiguous.
                    }
                    target = candidate;
                }
            }

            if (count == 0)
            {
                target = reg.create();
                reg.emplace<TerrainComponent>(target).terrainAssetPath = m_terrainFilePath;
            }
            else if (m_terrainFilePath.empty() && owns(previous) && previous->asset.empty())
            {
                target = previous->entity;
            }
            else if (m_terrainFilePath.empty() && count == 1)
            {
                // The engine may reserve a bare, unpopulated slot for the preview.
                const auto& slot = reg.get<TerrainComponent>(only);
                const TerrainComponent defaults;
                if (!reg.any_of<::Transform, ::NameComponent>(only) && slot.terrainAssetPath.empty() &&
                    slot.heightmap.empty() && slot.textureLayerPaths.empty() && slot.splatmap.empty() &&
                    slot.heightmapResolution == defaults.heightmapResolution &&
                    slot.terrainSize == defaults.terrainSize && slot.heightScale == defaults.heightScale &&
                    slot.minHeight == defaults.minHeight && slot.maxHeight == defaults.maxHeight &&
                    slot.splatmapResolution == defaults.splatmapResolution && slot.lodLevels == defaults.lodLevels &&
                    slot.lodBias == defaults.lodBias && slot.physicsMaterial.empty() && slot.generateCollider &&
                    slot.castShadows && slot.receiveShadows && slot.visible && slot.dirty && slot.selectedLOD == 0)
                {
                    target = only;
                }
            }
            if (target == entt::null)
            {
                return;
            }
            if (const auto* claim = reg.try_get<TerrainRuntimeClaim>(target))
            {
                if (auto current = claim->owner.lock(); current && current != previous)
                {
                    return;
                }
            }
            m_runtimeBinding = std::make_shared<TerrainRuntimeBinding>(
                TerrainRuntimeBinding{world, documentWorld, target, m_terrainFilePath});
            reg.emplace_or_replace<TerrainRuntimeClaim>(target, TerrainRuntimeClaim{m_runtimeBinding});
        }

        if (!owns(m_runtimeBinding))
        {
            m_runtimeBinding.reset();
            return;
        }
        const auto terrainEntity = m_runtimeBinding->entity;
        // Sync heightmap data from editor to engine component
        auto& tc = reg.get<TerrainComponent>(terrainEntity);
        auto& hm = m_currentTerrain->heightmap;

        tc.heightmapResolution = hm.width;
        tc.heightScale = hm.scale;
        tc.minHeight = hm.minHeight;
        tc.maxHeight = hm.maxHeight;
        tc.terrainSize = m_currentTerrain->size;
        tc.lodLevels = m_meshLODLevels;

        // Copy heightmap data
        tc.heightmap = hm.heights;

        // Copy splatmap data
        tc.splatmap = m_currentTerrain->splatmaps;
        tc.splatmapResolution = m_currentTerrain->splatmapResolution;

        // Copy texture layer diffuse paths. The component field is a texture path, not a display name:
        // pushing layer->name here made the runtime try to resolve textures called "Grass" or "New Layer".
        tc.textureLayerPaths.clear();
        for (const auto& layer : m_currentTerrain->textureLayers)
        {
            tc.textureLayerPaths.push_back(layer->diffuseTexture);
        }

        // Mark dirty so TerrainSystem will push to ClipmapTerrain and rebuild meshes
        tc.dirty = true;

        // Update the engine transform. This must be the runtime's ::Transform
        // (Engine/ECS/Components/CoreComponents.h): inside namespace SparkEditor
        // the unqualified name resolves to the scene-file SparkEditor::Transform
        // from TerrainData.h, which the terrain systems never read. The adopted
        // entity may have been created without one (only the TerrainComponent
        // the view matched on is guaranteed), so attach it rather than asserting
        // inside entt.
        if (auto* transform = reg.try_get<::Transform>(terrainEntity))
        {
            transform->position = m_currentTerrain->position;
        }
        else
        {
            reg.emplace<::Transform>(terrainEntity).position = m_currentTerrain->position;
        }
    }

} // namespace SparkEditor
