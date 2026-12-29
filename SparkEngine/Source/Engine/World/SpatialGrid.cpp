/**
 * @file SpatialGrid.cpp
 * @brief Implementation of cell-based spatial partitioning
 */

#include "SpatialGrid.h"
#include "../ECS/Components.h"
#include "../../Utils/Validate.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Spark::World
{

    namespace
    {
        int32_t CellAxis(double coordinate, double cellSize) noexcept
        {
            if (!std::isfinite(coordinate))
            {
                return 0;
            }
            const double scaled = std::floor(coordinate / cellSize);
            constexpr double kMinCell = static_cast<double>(std::numeric_limits<int32_t>::min() + 1);
            constexpr double kMaxCell = static_cast<double>(std::numeric_limits<int32_t>::max() - 1);
            return static_cast<int32_t>(std::clamp(scaled, kMinCell, kMaxCell));
        }
    } // namespace

    // ============================================================================
    // Construction
    // ============================================================================

    SpatialGrid::SpatialGrid(float cellSize, float unloadDelay)
        : m_cellSize(std::isfinite(cellSize) && cellSize > 0.0f ? cellSize : 64.0f),
          m_unloadDelay(std::isfinite(unloadDelay) && unloadDelay > 0.0f ? unloadDelay : 300.0f)
    {
    }

    // ============================================================================
    // Entity Management
    // ============================================================================

    void SpatialGrid::AddEntity(entt::entity entity, float x, float z)
    {
        if (!std::isfinite(x) || !std::isfinite(z))
        {
            return;
        }
        // Remove first if already tracked (idempotent add)
        RemoveEntity(entity);

        CellCoord coord = WorldToCell(x, z);
        Cell& cell = GetOrCreateCell(coord);
        cell.entities.insert(entity);
        m_entityCells[entity] = coord;

        SPARK_LOG_DEBUG(Spark::LogCategory::Scene, "SpatialGrid::AddEntity entity=%u to cell (%d, %d)",
                        static_cast<uint32_t>(entity), coord.x, coord.z);
    }

    void SpatialGrid::RemoveEntity(entt::entity entity)
    {
        auto it = m_entityCells.find(entity);
        if (it == m_entityCells.end())
        {
            return;
        }

        CellCoord coord = it->second;
        SPARK_LOG_DEBUG(Spark::LogCategory::Scene, "SpatialGrid::RemoveEntity entity=%u from cell (%d, %d)",
                        static_cast<uint32_t>(entity), coord.x, coord.z);
        m_entityCells.erase(it);

        auto cellIt = m_cells.find(coord);
        if (cellIt != m_cells.end())
        {
            cellIt->second.entities.erase(entity);
        }
    }

    void SpatialGrid::MoveEntity(entt::entity entity, float newX, float newZ)
    {
        if (!std::isfinite(newX) || !std::isfinite(newZ))
        {
            return;
        }
        CellCoord newCoord = WorldToCell(newX, newZ);

        auto it = m_entityCells.find(entity);
        if (it == m_entityCells.end())
        {
            // Entity not tracked yet — add it
            AddEntity(entity, newX, newZ);
            return;
        }

        // Same cell — no work needed
        if (it->second == newCoord)
        {
            return;
        }

        // Remove from old cell
        CellCoord oldCoord = it->second;
        auto oldCellIt = m_cells.find(oldCoord);
        if (oldCellIt != m_cells.end())
        {
            oldCellIt->second.entities.erase(entity);
        }

        // Add to new cell
        Cell& newCell = GetOrCreateCell(newCoord);
        newCell.entities.insert(entity);
        it->second = newCoord;
    }

    // ============================================================================
    // Queries
    // ============================================================================

    CellCoord SpatialGrid::WorldToCell(float x, float z) const
    {
        return CellCoord{CellAxis(x, m_cellSize), CellAxis(z, m_cellSize)};
    }

    Cell* SpatialGrid::GetCell(const CellCoord& coord)
    {
        auto it = m_cells.find(coord);
        return (it != m_cells.end()) ? &it->second : nullptr;
    }

    const Cell* SpatialGrid::GetCell(const CellCoord& coord) const
    {
        auto it = m_cells.find(coord);
        return (it != m_cells.end()) ? &it->second : nullptr;
    }

    void SpatialGrid::VisitNearby(float centerX, float centerZ, float radius, const EntityVisitor& visitor) const
    {
        if (!visitor || !std::isfinite(centerX) || !std::isfinite(centerZ) || !std::isfinite(radius) || radius < 0.0f)
        {
            return;
        }

        // Promote before arithmetic so even FLT_MAX center/radius combinations stay finite.
        const CellCoord minCell{CellAxis(static_cast<double>(centerX) - radius, m_cellSize),
                                CellAxis(static_cast<double>(centerZ) - radius, m_cellSize)};
        const CellCoord maxCell{CellAxis(static_cast<double>(centerX) + radius, m_cellSize),
                                CellAxis(static_cast<double>(centerZ) + radius, m_cellSize)};
        const auto snapshot = SnapshotEntitiesInCells(minCell, maxCell);
        for (entt::entity entity : snapshot)
        {
            visitor(entity);
        }
    }

    void SpatialGrid::VisitCellNeighborhood(const CellCoord& center, int range, const EntityVisitor& visitor) const
    {
        if (!visitor || range < 0)
        {
            return;
        }

        const auto limitCell = [](int64_t value)
        {
            return static_cast<int32_t>(std::clamp(value, int64_t{std::numeric_limits<int32_t>::min()},
                                                   int64_t{std::numeric_limits<int32_t>::max()}));
        };
        const CellCoord minCell{limitCell(static_cast<int64_t>(center.x) - range),
                                limitCell(static_cast<int64_t>(center.z) - range)};
        const CellCoord maxCell{limitCell(static_cast<int64_t>(center.x) + range),
                                limitCell(static_cast<int64_t>(center.z) + range)};
        const auto snapshot = SnapshotEntitiesInCells(minCell, maxCell);
        for (entt::entity entity : snapshot)
        {
            visitor(entity);
        }
    }

    std::vector<entt::entity> SpatialGrid::GetEntitiesInRadius(float centerX, float centerZ, float radius) const
    {
        std::vector<entt::entity> result;
        VisitNearby(centerX, centerZ, radius, [&result](entt::entity entity) { result.push_back(entity); });
        return result;
    }

    const Cell* SpatialGrid::GetEntityCell(entt::entity entity) const
    {
        auto it = m_entityCells.find(entity);
        if (it == m_entityCells.end())
        {
            return nullptr;
        }
        return GetCell(it->second);
    }

    // ============================================================================
    // Grid State Management
    // ============================================================================

    void SpatialGrid::UpdateCellStates(const std::vector<std::pair<float, float>>& playerPositions,
                                       float activationRange, float deltaTime)
    {
        // Convert player positions to cell coordinates with the activation range
        // expressed in cell units for faster distance checks
        if (!std::isfinite(activationRange) || activationRange < 0.0f || !std::isfinite(deltaTime) || deltaTime < 0.0f)
        {
            return;
        }
        const double cellActivationRange = static_cast<double>(activationRange) / m_cellSize;
        const double cellActivationRangeSq = cellActivationRange * cellActivationRange;

        // Precompute player cell coordinates
        std::vector<CellCoord> playerCells;
        playerCells.reserve(playerPositions.size());
        for (const auto& [px, pz] : playerPositions)
        {
            if (!std::isfinite(px) || !std::isfinite(pz))
            {
                return; // An incomplete player snapshot cannot safely deactivate cells.
            }
            playerCells.push_back(WorldToCell(px, pz));
        }

        for (auto& [coord, cell] : m_cells)
        {
            // Check if any player is within activation range (in cell-space)
            bool nearPlayer = false;
            for (const auto& pc : playerCells)
            {
                const double dx = static_cast<double>(coord.x) - pc.x;
                const double dz = static_cast<double>(coord.z) - pc.z;
                if (dx * dx + dz * dz <= cellActivationRangeSq)
                {
                    nearPlayer = true;
                    break;
                }
            }

            if (nearPlayer)
            {
                cell.state = CellState::Active;
                cell.timeSincePlayerNearby = 0.0f;
            }
            else
            {
                cell.timeSincePlayerNearby = std::min(m_unloadDelay, cell.timeSincePlayerNearby + deltaTime);

                if (cell.timeSincePlayerNearby >= m_unloadDelay)
                {
                    cell.state = CellState::Unloaded;
                }
                else if (cell.state == CellState::Active)
                {
                    // Transition from Active to Idle when players leave
                    cell.state = CellState::Idle;
                }
            }
        }
    }

    void SpatialGrid::SyncFromECS(::World& world)
    {
        auto view = world.GetEntitiesWith<Transform>();
        for (auto entity : view)
        {
            const auto* transform = world.GetComponent<Transform>(entity);
            if (transform != nullptr)
            {
                MoveEntity(entity, transform->position.x, transform->position.z);
            }
        }
    }

    // ============================================================================
    // Stats & Maintenance
    // ============================================================================

    int SpatialGrid::GetActiveCellCount() const
    {
        int count = 0;
        for (const auto& [coord, cell] : m_cells)
        {
            if (cell.state == CellState::Active)
            {
                ++count;
            }
        }
        return count;
    }

    void SpatialGrid::PruneEmptyCells()
    {
        size_t before = m_cells.size();
        std::erase_if(m_cells,
                      [](const auto& pair)
                      {
                          const Cell& cell = pair.second;
                          return cell.state == CellState::Unloaded && cell.IsEmpty();
                      });
        size_t pruned = before - m_cells.size();
        if (pruned > 0)
        {
            SPARK_LOG_INFO(Spark::LogCategory::Scene, "SpatialGrid::PruneEmptyCells removed %zu empty cells", pruned);
        }
    }

    void SpatialGrid::Clear()
    {
        m_cells.clear();
        m_entityCells.clear();
    }

    // ============================================================================
    // Private helpers
    // ============================================================================

    std::vector<entt::entity> SpatialGrid::SnapshotEntitiesInCells(const CellCoord& minCell,
                                                                   const CellCoord& maxCell) const
    {
        std::vector<entt::entity> snapshot;
        if (m_cells.empty())
        {
            return snapshot;
        }

        const uint64_t width = static_cast<uint64_t>(static_cast<int64_t>(maxCell.x) - minCell.x + 1);
        const uint64_t depth = static_cast<uint64_t>(static_cast<int64_t>(maxCell.z) - minCell.z + 1);
        // Compare without multiplying: the full int32 coordinate rectangle can contain 2^64 cells.
        if (width > m_cells.size() || depth > m_cells.size() / width)
        {
            for (const auto& [coord, cell] : m_cells)
            {
                if (coord.x >= minCell.x && coord.x <= maxCell.x && coord.z >= minCell.z && coord.z <= maxCell.z)
                {
                    snapshot.insert(snapshot.end(), cell.entities.begin(), cell.entities.end());
                }
            }
        }
        else
        {
            for (int64_t cx = minCell.x; cx <= maxCell.x; ++cx)
            {
                for (int64_t cz = minCell.z; cz <= maxCell.z; ++cz)
                {
                    const auto* cell = GetCell({static_cast<int32_t>(cx), static_cast<int32_t>(cz)});
                    if (cell != nullptr)
                    {
                        snapshot.insert(snapshot.end(), cell->entities.begin(), cell->entities.end());
                    }
                }
            }
        }
        return snapshot;
    }

    Cell& SpatialGrid::GetOrCreateCell(const CellCoord& coord)
    {
        auto [it, inserted] = m_cells.try_emplace(coord);
        if (inserted)
        {
            it->second.coord = coord;
            it->second.state = CellState::Active;
        }
        return it->second;
    }

} // namespace Spark::World
