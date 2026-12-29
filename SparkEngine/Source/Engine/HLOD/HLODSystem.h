/**
 * @file HLODSystem.h
 * @brief Hierarchical LOD and World Partition system
 * @see SeamlessAreaManager.h, WorldOriginSystem.h
 */

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <tuple>
#include <limits>

#include "HLODMesh.h"
#include "../ECS/Components.h"
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Utils/LogMacros.h"

namespace Spark::HLOD
{

    /// @brief Unique entity identifier (matches ECS convention)
    using EntityID = uint32_t;

    /// @brief Hierarchical LOD levels from full detail to billboard imposters
    enum class HLODLevel : uint8_t
    {
        LOD0 = 0, ///< Full detail — original source meshes
        LOD1 = 1, ///< Merged clusters — combined geometry, reduced draw calls
        LOD2 = 2, ///< Simplified proxy — decimated mesh
        LOD3 = 3, ///< Imposter/billboard — flat card with baked textures
        Count
    };

    static constexpr uint32_t HLOD_LEVEL_COUNT = static_cast<uint32_t>(HLODLevel::Count);

    /// @brief A group of spatially-close entities merged into a single LOD unit
    struct HLODCluster
    {
        uint32_t clusterId = 0;
        Vec3 boundsMin;                                 ///< AABB minimum corner (world space)
        Vec3 boundsMax;                                 ///< AABB maximum corner (world space)
        Vec3 center;                                    ///< Cluster centroid
        float radius = 0.0f;                            ///< Bounding sphere radius from center
        std::vector<EntityID> sourceEntities;           ///< Original entities in this cluster
        HLODLevel lodLevel = HLODLevel::LOD0;           ///< Current active LOD level
        uint32_t triangleCounts[HLOD_LEVEL_COUNT] = {}; ///< Per-LOD triangle counts
        float screenSizeThreshold = 0.05f;              ///< Screen fraction for LOD switching
        bool hasProxyGeometry = false;
        bool proxyVisible = false; ///< Persistent hysteresis state.
    };

    /// @brief Simplified mesh data representing a cluster at a specific LOD
    struct HLODProxy
    {
        uint32_t proxyId = 0;
        uint32_t sourceClusterId = 0; ///< Cluster this proxy represents
        HLODLevel lodLevel = HLODLevel::LOD1;
        uint32_t vertexCount = 0;     ///< Simplified mesh vertex count
        uint32_t indexCount = 0;      ///< Simplified mesh index count
        uint32_t imposterAtlasId = 0; ///< Texture atlas for LOD3 billboards (0 = none)
        HLODProxyMesh mesh;
    };

    /// @brief Configuration for the HLOD build process
    struct HLODBuildSettings
    {
        float clusterSize = 128.0f;
        uint32_t lod1TargetTriangles = 5000;
        uint32_t lod2TargetTriangles = 500;
        uint32_t imposterResolution = 256;
        uint32_t imposterDirections = 8;
        float screenSizeThresholdLOD1 = 0.10f;
        float screenSizeThresholdLOD2 = 0.03f;
        float screenSizeThresholdLOD3 = 0.01f;
        float targetReductionRatio = 0.5f; ///< Fraction of source triangles retained by real proxies.
        float lodDistance = 100.0f;        ///< Distance at the middle of the hysteresis band.
        float hysteresis = 0.10f;          ///< Total band width as a fraction of lodDistance.
    };

    /// @brief Build-time tool owning source snapshots, clusters, and generated CPU meshes.
    /// Single build-thread affinity. Builds allocate maps/vectors. Default vector moves are noexcept.
    /// Source entries are copied into world-space geometry and can be discarded after BuildClusters.
    class HLODBuilder
    {
      public:
        /// @brief Spatial information for a source entity
        struct EntityEntry
        {
            EntityID entityId = 0;
            Vec3 position;
            float boundingRadius = 1.0f;
            uint32_t triangleCount = 0;
            // Owned mesh input. Positions are entity-local, with rotation/scale baked by the caller.
            std::vector<HLODVertex> vertices;
            std::vector<uint32_t> indices;
        };

        /// @brief Build clusters from entities using grid-based spatial grouping
        void BuildClusters(const std::vector<EntityEntry>& entities, const HLODBuildSettings& settings)
        {
            m_clusters.clear();
            m_proxies.clear();
            m_settings = settings;
            m_mergedMeshes.clear();

            std::map<std::tuple<int32_t, int32_t, int32_t>, std::vector<const EntityEntry*>> grid;
            for (const auto& entity : entities)
            {
                if (!Detail::IsFinite(entity.position))
                {
                    continue;
                }
                grid[{Detail::CellCoordinate(entity.position.x, settings.clusterSize),
                      Detail::CellCoordinate(entity.position.y, settings.clusterSize),
                      Detail::CellCoordinate(entity.position.z, settings.clusterSize)}]
                    .push_back(&entity);
            }

            uint32_t nextClusterId = 1;
            for (auto& [key, cellEntities] : grid)
            {
                if (cellEntities.empty())
                    continue;

                std::sort(cellEntities.begin(), cellEntities.end(),
                          [](const EntityEntry* a, const EntityEntry* b) { return a->entityId < b->entityId; });
                HLODProxyMesh merged;
                HLODCluster cluster;
                cluster.clusterId = nextClusterId++;

                Vec3 bMin = cellEntities[0]->position;
                Vec3 bMax = cellEntities[0]->position;
                uint32_t totalTris = 0;
                bool complete = true;

                for (const auto* e : cellEntities)
                {
                    cluster.sourceEntities.push_back(e->entityId);
                    bMin.x = std::min(bMin.x, e->position.x - e->boundingRadius);
                    bMin.y = std::min(bMin.y, e->position.y - e->boundingRadius);
                    bMin.z = std::min(bMin.z, e->position.z - e->boundingRadius);
                    bMax.x = std::max(bMax.x, e->position.x + e->boundingRadius);
                    bMax.y = std::max(bMax.y, e->position.y + e->boundingRadius);
                    bMax.z = std::max(bMax.z, e->position.z + e->boundingRadius);
                    totalTris += e->triangleCount;
                    if (complete)
                    {
                        complete = AppendMesh(merged, *e);
                    }
                }

                cluster.boundsMin = bMin;
                cluster.boundsMax = bMax;
                cluster.center = bMin * 0.5f + bMax * 0.5f;
                cluster.radius = (bMax * 0.5f - bMin * 0.5f).Length();
                cluster.triangleCounts[0] = totalTris;
                cluster.triangleCounts[1] = std::min(totalTris, settings.lod1TargetTriangles);
                cluster.triangleCounts[2] = std::min(totalTris, settings.lod2TargetTriangles);
                cluster.triangleCounts[3] = 2; // Billboard quad
                cluster.screenSizeThreshold = settings.screenSizeThresholdLOD1;

                // Switching hides all members. Never publish a partial mesh that would
                // make members without geometry disappear at distance.
                if (!complete)
                    merged = {};
                if (!merged.indices.empty())
                {
                    Detail::SetBounds(merged);
                    merged.sourceTriangleCount = static_cast<uint32_t>(merged.indices.size() / 3);
                    merged.triangleCount = merged.sourceTriangleCount;
                    cluster.triangleCounts[0] = merged.sourceTriangleCount;
                    cluster.boundsMin.x = std::min(cluster.boundsMin.x, merged.boundsMin.x);
                    cluster.boundsMin.y = std::min(cluster.boundsMin.y, merged.boundsMin.y);
                    cluster.boundsMin.z = std::min(cluster.boundsMin.z, merged.boundsMin.z);
                    cluster.boundsMax.x = std::max(cluster.boundsMax.x, merged.boundsMax.x);
                    cluster.boundsMax.y = std::max(cluster.boundsMax.y, merged.boundsMax.y);
                    cluster.boundsMax.z = std::max(cluster.boundsMax.z, merged.boundsMax.z);
                    cluster.center = cluster.boundsMin * 0.5f + cluster.boundsMax * 0.5f;
                    cluster.radius = (cluster.boundsMax * 0.5f - cluster.boundsMin * 0.5f).Length();
                }
                m_mergedMeshes.push_back(std::move(merged));
                m_clusters.push_back(std::move(cluster));
            }
            GenerateProxies(settings);
        }

        bool HasProxySettings(const HLODBuildSettings& settings) const
        {
            return m_settings.lod1TargetTriangles == settings.lod1TargetTriangles &&
                   m_settings.lod2TargetTriangles == settings.lod2TargetTriangles &&
                   m_settings.targetReductionRatio == settings.targetReductionRatio;
        }

        /// @brief Rebuild owned real proxy geometry using the requested reduction settings.
        void GenerateProxies(const HLODBuildSettings& settings)
        {
            m_settings = settings;
            m_proxies.clear();
            for (auto& cluster : m_clusters)
            {
                cluster.hasProxyGeometry = false;
                cluster.proxyVisible = false;
                cluster.lodLevel = HLODLevel::LOD0;
                for (uint32_t level = 1; level <= 2; ++level)
                {
                    auto proxy = GenerateProxy(cluster, level == 1 ? settings.lod1TargetTriangles
                                                                   : settings.lod2TargetTriangles);
                    proxy.lodLevel = static_cast<HLODLevel>(level);
                    proxy.proxyId = cluster.clusterId * 10 + level;
                    if (!proxy.mesh.indices.empty())
                    {
                        cluster.hasProxyGeometry = true;
                        cluster.triangleCounts[level] = proxy.mesh.triangleCount;
                        m_proxies.push_back(std::move(proxy));
                    }
                    else
                    {
                        cluster.triangleCounts[level] = 0;
                    }
                }
            }
        }

        /// @brief Generate a simplified proxy mesh for a cluster at targetTriCount
        HLODProxy GenerateProxy(const HLODCluster& cluster, uint32_t targetTriCount) const
        {
            HLODProxy proxy;
            proxy.proxyId = cluster.clusterId * 10 + 1;
            proxy.sourceClusterId = cluster.clusterId;
            proxy.lodLevel = (targetTriCount <= m_settings.lod2TargetTriangles) ? HLODLevel::LOD2 : HLODLevel::LOD1;
            // Preserve the legacy metadata-only query for callers without mesh input.
            // Empty geometry is never registered as a renderable proxy by GenerateProxies.
            proxy.vertexCount = targetTriCount;
            proxy.indexCount = targetTriCount > std::numeric_limits<uint32_t>::max() / 3 ? 0 : targetTriCount * 3;
            if (cluster.clusterId > 0 && cluster.clusterId <= m_mergedMeshes.size())
            {
                const auto& source = m_mergedMeshes[cluster.clusterId - 1];
                if (!source.indices.empty())
                {
                    const float ratio = std::isfinite(m_settings.targetReductionRatio)
                                            ? std::clamp(m_settings.targetReductionRatio, 0.0f, 1.0f)
                                            : 0.5f;
                    const auto ratioTarget = static_cast<uint32_t>(
                        std::max(1.0, std::floor(static_cast<double>(source.triangleCount) * ratio)));
                    proxy.mesh = Detail::Simplify(source, std::min(targetTriCount, ratioTarget));
                    proxy.vertexCount = static_cast<uint32_t>(proxy.mesh.vertices.size());
                    proxy.indexCount = static_cast<uint32_t>(proxy.mesh.indices.size());
                }
            }
            return proxy;
        }

        /// @brief Generate an imposter billboard proxy from multiple capture directions
        HLODProxy GenerateImposter(const HLODCluster& cluster) const
        {
            HLODProxy proxy;
            proxy.proxyId = cluster.clusterId * 10 + 3;
            proxy.sourceClusterId = cluster.clusterId;
            proxy.lodLevel = HLODLevel::LOD3;
            proxy.vertexCount = 4;
            proxy.indexCount = 6;
            proxy.imposterAtlasId = cluster.clusterId;
            return proxy;
        }

        /// @brief Get all built clusters
        const std::vector<HLODCluster>& GetClusters() const { return m_clusters; }

        /// @brief Get all generated proxy meshes
        const std::vector<HLODProxy>& GetProxies() const { return m_proxies; }

      private:
        static bool AppendMesh(HLODProxyMesh& merged, const EntityEntry& entity)
        {
            if (entity.vertices.empty() || entity.indices.empty() || (entity.indices.size() % 3) != 0 ||
                entity.vertices.size() > std::numeric_limits<uint32_t>::max() - merged.vertices.size())
            {
                return false;
            }
            for (const auto& vertex : entity.vertices)
            {
                if (!Detail::IsFinite(vertex.position + entity.position) || !Detail::IsFinite(vertex.normal) ||
                    !std::isfinite(vertex.uv.x) || !std::isfinite(vertex.uv.y))
                {
                    return false;
                }
            }
            for (const auto index : entity.indices)
            {
                if (index >= entity.vertices.size())
                {
                    return false;
                }
            }
            const auto offset = static_cast<uint32_t>(merged.vertices.size());
            const auto previousIndices = merged.indices.size();
            for (const auto& vertex : entity.vertices)
            {
                auto transformed = vertex;
                transformed.position = vertex.position + entity.position;
                merged.vertices.push_back(transformed);
            }
            for (size_t i = 0; i + 2 < entity.indices.size(); i += 3)
            {
                const auto a = entity.indices[i];
                const auto b = entity.indices[i + 1];
                const auto c = entity.indices[i + 2];
                if (Detail::IsTriangleValid(merged.vertices[offset + a].position, merged.vertices[offset + b].position,
                                            merged.vertices[offset + c].position))
                {
                    merged.indices.insert(merged.indices.end(), {offset + a, offset + b, offset + c});
                }
            }
            return merged.indices.size() > previousIndices;
        }

        std::vector<HLODProxyMesh> m_mergedMeshes;
        std::vector<HLODCluster> m_clusters;
        std::vector<HLODProxy> m_proxies;
        HLODBuildSettings m_settings;
    };

    /// @brief Load state for a world partition cell
    enum class CellLoadState : uint8_t
    {
        Unloaded, ///< Not in memory
        Loading,  ///< Async load in progress
        Loaded,   ///< Fully loaded and active
        Unloading ///< Async unload in progress
    };

    /// @brief Axis-aligned world bounds for the partition grid
    struct WorldBounds
    {
        Vec3 min;
        Vec3 max;
    };

    /// @brief A single cell in the world partition grid
    struct WorldPartitionCell
    {
        int32_t cellX = 0;
        int32_t cellZ = 0;
        Vec3 boundsMin;
        Vec3 boundsMax;
        std::vector<EntityID> entities;
        CellLoadState loadState = CellLoadState::Unloaded;
        float priority = 0.0f; ///< Distance-based priority (lower = closer)
    };

    /// @brief Uniform grid that partitions the world into streamable cells
    class WorldPartitionGrid
    {
      public:
        /// @brief Create the grid over the given world bounds with given cell size
        void Initialize(const WorldBounds& bounds, float cellSize)
        {
            if (!std::isfinite(cellSize) || cellSize <= 0.0f)
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Scene,
                                "WorldPartitionGrid::Initialize: cellSize must be > 0 (got %f), defaulting to 256",
                                cellSize);
                cellSize = 256.0f;
            }
            Vec3 worldExtent = bounds.max - bounds.min;
            if (worldExtent.x <= 0.0f || worldExtent.y <= 0.0f || worldExtent.z <= 0.0f)
            {
                SPARK_LOG_WARN(Spark::LogCategory::Scene,
                               "WorldPartitionGrid::Initialize: degenerate world bounds (extent %f,%f,%f)",
                               worldExtent.x, worldExtent.y, worldExtent.z);
            }
            m_bounds = bounds;
            m_cellSize = cellSize;
            m_loadedCells.clear();
            m_cells.clear();
            m_entityToCell.clear();
        }

        /// @brief Place an entity into the cell containing the given position
        void AssignEntity(EntityID entityId, const Vec3& position)
        {
            auto [cx, cz] = PositionToCell(position);
            uint64_t key = CellKey(cx, cz);

            if (auto previous = m_entityToCell.find(entityId); previous != m_entityToCell.end())
            {
                if (previous->second == key)
                    return;
                RemoveEntity(entityId);
            }

            auto it = m_cells.find(key);
            if (it == m_cells.end())
            {
                WorldPartitionCell cell;
                cell.cellX = cx;
                cell.cellZ = cz;
                cell.boundsMin = {m_bounds.min.x + cx * m_cellSize, m_bounds.min.y, m_bounds.min.z + cz * m_cellSize};
                cell.boundsMax = {cell.boundsMin.x + m_cellSize, m_bounds.max.y, cell.boundsMin.z + m_cellSize};
                it = m_cells.emplace(key, std::move(cell)).first;
            }

            it->second.entities.push_back(entityId);
            m_entityToCell[entityId] = key;
        }

        /// @brief Remove an entity from its current cell
        void RemoveEntity(EntityID entityId)
        {
            auto it = m_entityToCell.find(entityId);
            if (it == m_entityToCell.end())
            {
                return;
            }

            uint64_t key = it->second;
            m_entityToCell.erase(it);

            auto cellIt = m_cells.find(key);
            if (cellIt != m_cells.end())
            {
                auto& ents = cellIt->second.entities;
                ents.erase(std::remove(ents.begin(), ents.end(), entityId), ents.end());
            }
        }

        /// @brief Update streaming: load nearby cells, unload distant ones
        void UpdateStreaming(const Vec3& viewerPosition, float loadRadius, float unloadRadius)
        {
            m_loadedCells.clear();

            for (auto& [key, cell] : m_cells)
            {
                Vec3 cellCenter = (cell.boundsMin + cell.boundsMax) * 0.5f;
                Vec3 diff = cellCenter - viewerPosition;
                float distXZ = std::sqrt(diff.x * diff.x + diff.z * diff.z);
                cell.priority = distXZ;

                if (distXZ <= loadRadius && cell.loadState == CellLoadState::Unloaded)
                {
                    cell.loadState = CellLoadState::Loaded;
                    SPARK_LOG_DEBUG(Spark::LogCategory::Scene, "WorldPartitionGrid: loaded cell (%d,%d)", cell.cellX,
                                    cell.cellZ);
                }
                else if (distXZ > unloadRadius && cell.loadState == CellLoadState::Loaded)
                {
                    cell.loadState = CellLoadState::Unloaded;
                    SPARK_LOG_DEBUG(Spark::LogCategory::Scene, "WorldPartitionGrid: unloaded cell (%d,%d)", cell.cellX,
                                    cell.cellZ);
                }

                if (cell.loadState == CellLoadState::Loaded)
                {
                    m_loadedCells.push_back(&cell);
                }
            }
        }

        /// @brief Get all currently loaded cells
        const std::vector<const WorldPartitionCell*>& GetLoadedCells() const { return m_loadedCells; }

        /// @brief Get the cell at a world-space position (or nullptr if none exists)
        const WorldPartitionCell* GetCellAt(const Vec3& position) const
        {
            auto [cx, cz] = PositionToCell(position);
            auto it = m_cells.find(CellKey(cx, cz));
            return (it != m_cells.end()) ? &it->second : nullptr;
        }

        /// @brief Change the grid cell size (clears all cells)
        void SetCellSize(float cellSize)
        {
            m_cellSize = std::isfinite(cellSize) && cellSize > 0.0f ? cellSize : 256.0f;
            m_cells.clear();
            m_entityToCell.clear();
            m_loadedCells.clear();
        }

        /// @brief Get the current cell size
        float GetCellSize() const { return m_cellSize; }

      private:
        std::pair<int32_t, int32_t> PositionToCell(const Vec3& pos) const
        {
            int32_t cx = Detail::CellCoordinate(static_cast<double>(pos.x) - m_bounds.min.x, m_cellSize);
            int32_t cz = Detail::CellCoordinate(static_cast<double>(pos.z) - m_bounds.min.z, m_cellSize);
            return {cx, cz};
        }

        static uint64_t CellKey(int32_t cx, int32_t cz)
        {
            return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) |
                   static_cast<uint64_t>(static_cast<uint32_t>(cz));
        }

        WorldBounds m_bounds{};
        float m_cellSize = 256.0f;
        std::unordered_map<uint64_t, WorldPartitionCell> m_cells;
        std::unordered_map<EntityID, uint64_t> m_entityToCell;
        std::vector<const WorldPartitionCell*> m_loadedCells;
    };

    /// @brief Game-thread singleton owning cluster/proxy data and non-owning ECS entity bindings.
    /// BuildHLOD copies geometry and allocates. UpdateVisibility performs linear scans without allocations.
    /// Renderer upload and entity lifetimes remain owned by the caller.
    class HLODSystem
    {
      public:
        static HLODSystem& GetInstance()
        {
            static HLODSystem instance;
            return instance;
        }

        /// @brief Initialize the HLOD system with default settings
        void Initialize()
        {
            m_loadRadius = 1000.0f;
            m_unloadRadius = 1500.0f;
            m_viewDistance = 2000.0f;
            m_initialized = true;
            SPARK_LOG_INFO(Spark::LogCategory::Scene, "HLODSystem initialized");
        }

        /// @brief Per-frame update — advances streaming and LOD selection
        void Update(const Vec3& viewerPosition)
        {
            if (!m_initialized)
            {
                return;
            }
            m_lastViewerPosition = viewerPosition;
            m_grid.UpdateStreaming(viewerPosition, m_loadRadius, m_unloadRadius);
            UpdateVisibility(viewerPosition);
        }

        /// @brief Shut down and release all HLOD and partition data
        void Shutdown()
        {
            m_clusters.clear();
            m_proxies.clear();
            m_proxyEntities.clear();
            m_hlodHiddenEntities.clear();
            m_builder = HLODBuilder{};
            m_grid = WorldPartitionGrid{};
            m_initialized = false;
        }

        /// @brief Trigger HLOD cluster generation from the builder's entity data
        void BuildHLOD(const HLODBuildSettings& settings)
        {
            m_buildSettings = settings;
            if (!m_builder.HasProxySettings(settings))
            {
                m_builder.GenerateProxies(settings);
            }
            m_clusters = m_builder.GetClusters();
            m_proxies = m_builder.GetProxies();
            m_proxyEntities.clear();
            m_hlodHiddenEntities.clear();
            size_t totalSourceEntities = 0;
            for (const auto& cluster : m_clusters)
            {
                totalSourceEntities += cluster.sourceEntities.size();
            }
            m_hlodHiddenEntities.reserve(totalSourceEntities);
            SPARK_LOG_INFO(Spark::LogCategory::Scene, "HLODSystem: built HLOD with %zu clusters", m_clusters.size());
        }

        /// @brief Bind a caller-owned render entity after uploading a generated proxy mesh.
        /// Game-thread only. Binding can allocate. The full EnTT entity value preserves its generation.
        bool BindProxyEntity(uint32_t clusterId, EntityID entity)
        {
            if (std::none_of(m_clusters.begin(), m_clusters.end(),
                             [clusterId](const auto& c) { return c.clusterId == clusterId; }))
            {
                return false;
            }
            m_proxyEntities[clusterId] = entity;
            return true;
        }

        bool BindProxyEntity(uint32_t clusterId, entt::entity entity)
        {
            return BindProxyEntity(clusterId, entt::to_integral(entity));
        }

        /// @brief Allocation-free game-thread visibility update with a symmetric distance band.
        /// Only clusters with generated geometry can enter proxy mode.
        void UpdateVisibility(const Vec3& viewerPosition)
        {
            if (!Detail::IsFinite(viewerPosition))
            {
                return;
            }
            const float distance =
                std::isfinite(m_buildSettings.lodDistance) ? std::max(0.0f, m_buildSettings.lodDistance) : 100.0f;
            const float halfBand = std::isfinite(m_buildSettings.hysteresis)
                                       ? std::clamp(m_buildSettings.hysteresis, 0.0f, 1.0f) * 0.5f
                                       : 0.05f;
            for (auto& cluster : m_clusters)
            {
                const float threshold = distance * (cluster.proxyVisible ? 1.0f - halfBand : 1.0f + halfBand);
                const double x = static_cast<double>(viewerPosition.x) - cluster.center.x;
                const double y = static_cast<double>(viewerPosition.y) - cluster.center.y;
                const double z = static_cast<double>(viewerPosition.z) - cluster.center.z;
                cluster.proxyVisible =
                    cluster.hasProxyGeometry && x * x + y * y + z * z > static_cast<double>(threshold) * threshold;
                cluster.lodLevel = cluster.proxyVisible ? HLODLevel::LOD1 : HLODLevel::LOD0;
            }
        }

        /// @brief Apply visibility to live ECS renderers. Caller owns mesh upload and proxy lifetime.
        /// Game-thread only, no allocation. Missing or destroyed proxies keep source renderers visible.
        void UpdateVisibility(::World& world, const Vec3& viewerPosition)
        {
            UpdateVisibility(viewerPosition);
            auto& registry = world.GetRegistry();
            for (auto& cluster : m_clusters)
            {
                MeshRenderer* proxyRenderer = nullptr;
                const auto bound = m_proxyEntities.find(cluster.clusterId);
                if (bound != m_proxyEntities.end())
                {
                    const auto entity = static_cast<entt::entity>(bound->second);
                    if (registry.valid(entity))
                    {
                        proxyRenderer = registry.try_get<MeshRenderer>(entity);
                    }
                }
                const bool useProxy = cluster.proxyVisible && proxyRenderer != nullptr;
                if (proxyRenderer)
                {
                    proxyRenderer->visible = useProxy;
                }
                for (const auto id : cluster.sourceEntities)
                {
                    const auto entity = static_cast<entt::entity>(id);
                    if (!registry.valid(entity))
                    {
                        m_hlodHiddenEntities.erase(id);
                        continue;
                    }
                    auto* renderer = registry.try_get<MeshRenderer>(entity);
                    if (!renderer)
                    {
                        m_hlodHiddenEntities.erase(id);
                        continue;
                    }
                    if (useProxy)
                    {
                        if (renderer->visible)
                        {
                            renderer->visible = false;
                            m_hlodHiddenEntities.insert(id);
                        }
                    }
                    else if (m_hlodHiddenEntities.erase(id) > 0)
                    {
                        renderer->visible = true;
                    }
                }
            }
        }

        const std::vector<HLODCluster>& GetClusters() const { return m_clusters; }
        const std::vector<HLODProxy>& GetProxies() const { return m_proxies; }

        /// @brief Get clusters visible from a position within a view distance
        std::vector<const HLODCluster*> GetVisibleClusters(const Vec3& viewerPos, float viewDistance) const
        {
            std::vector<const HLODCluster*> result;
            float viewDistSq = viewDistance * viewDistance;

            for (const auto& cluster : m_clusters)
            {
                Vec3 diff = cluster.center - viewerPos;
                if (diff.LengthSquared() <= viewDistSq)
                {
                    result.push_back(&cluster);
                }
            }
            return result;
        }

        /// @brief Get the HLOD builder for populating entities and triggering builds
        HLODBuilder& GetBuilder() { return m_builder; }
        const HLODBuilder& GetBuilder() const { return m_builder; }

        /// @brief Get the world partition grid for cell management
        WorldPartitionGrid& GetGrid() { return m_grid; }
        const WorldPartitionGrid& GetGrid() const { return m_grid; }

        void SetLoadRadius(float radius) { m_loadRadius = radius; }
        void SetUnloadRadius(float radius) { m_unloadRadius = radius; }
        void SetViewDistance(float distance) { m_viewDistance = distance; }
        float GetLoadRadius() const { return m_loadRadius; }
        float GetUnloadRadius() const { return m_unloadRadius; }
        float GetViewDistance() const { return m_viewDistance; }

        /// @brief Console status string for debugging
        std::string Console_GetStatus() const
        {
            std::string status = "=== HLODSystem Status ===\n";
            status += "Initialized: " + std::string(m_initialized ? "yes" : "no") + "\n";
            status += "Clusters: " + std::to_string(m_clusters.size()) + "\n";
            status += "Grid cell size: " + std::to_string(m_grid.GetCellSize()) + "\n";
            status += "Loaded cells: " + std::to_string(m_grid.GetLoadedCells().size()) + "\n";
            status += "Load radius: " + std::to_string(m_loadRadius) + "\n";
            status += "Unload radius: " + std::to_string(m_unloadRadius) + "\n";
            status += "View distance: " + std::to_string(m_viewDistance) + "\n";
            return status;
        }

      private:
        HLODSystem() = default;

        HLODBuilder m_builder;
        WorldPartitionGrid m_grid;
        std::vector<HLODCluster> m_clusters;
        std::vector<HLODProxy> m_proxies;
        std::unordered_map<uint32_t, EntityID> m_proxyEntities;
        std::unordered_set<EntityID> m_hlodHiddenEntities;
        HLODBuildSettings m_buildSettings;
        Vec3 m_lastViewerPosition;
        float m_loadRadius = 1000.0f;
        float m_unloadRadius = 1500.0f;
        float m_viewDistance = 2000.0f;
        bool m_initialized = false;
    };

} // namespace Spark::HLOD
