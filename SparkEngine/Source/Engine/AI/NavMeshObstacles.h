/**
 * @file NavMeshObstacles.h
 * @brief Dynamic obstacle management for runtime NavMesh carving
 * @author Spark Engine Team
 * @date 2026
 *
 * @details
 * Convex XZ footprint subtraction for oriented boxes and upright cylinders.
 * An active overlay replaces intersected faces and conforms shared edges. Replaying
 * from the original mesh makes overlapping edits reversible without cumulative drift.
 *
 * ## Integration
 * The NavMeshObstacleManager operates on `NavMeshData` directly. It should be updated
 * each frame (or when obstacles change) before any pathfinding queries are issued.
 *
 * ## Usage
 * @code
 *   auto& obsMgr = NavMeshObstacleManager::GetInstance();
 *   obsMgr.SetNavMesh(&navMeshData);
 *
 *   // Add a box obstacle (e.g. a crate)
 *   ObstacleDesc desc;
 *   desc.shape    = ObstacleShape::Box;
 *   desc.position = {10.0f, 0.0f, 5.0f};
 *   desc.halfExtents = {1.0f, 1.0f, 1.0f};
 *   ObstacleHandle handle = obsMgr.AddObstacle(desc);
 *
 *   // Move the crate
 *   desc.position = {12.0f, 0.0f, 5.0f};
 *   obsMgr.UpdateObstacle(handle, desc);
 *
 *   // Remove it
 *   obsMgr.RemoveObstacle(handle);
 * @endcode
 *
 * @note **Intentional demand-driven registry** — `NavMeshObstacleManager`
 *       is a passive singleton with no `Initialize()` / `Update()` /
 *       `Shutdown()` lifecycle. Gameplay code calls `SetNavMesh()` at level
 *       load, `AddObstacle()` / `UpdateObstacle()` / `RemoveObstacle()` as
 *       obstacles spawn and move, and `ApplyDirtyObstacles()` once per frame
 *       if it batches updates via `MarkObstacleDirty()`. It intentionally
 *       has no wiring in `GameplayLifecycleShared.cpp` for the same reason
 *       `NavMeshManager` does not — both are consumed on demand by AI and
 *       level-streaming code. Exercised by `Tests/TestNavMeshObstacles.cpp`.
 */

#pragma once
#include "NavMesh.h"

#include <cstdint>
#include <map>
#include <optional>
#include <unordered_set>
#include <vector>


namespace Spark::AI
{

    // =========================================================================
    // Obstacle types
    // =========================================================================

    /**
     * @brief Shape type for a dynamic NavMesh obstacle.
     */
    enum class ObstacleShape : uint8_t
    {
        Box,     ///< Yaw-oriented box defined by half-extents.
        Cylinder ///< Upright cylinder defined by radius and height.
    };

    /**
     * @brief Opaque handle identifying a tracked obstacle.
     *
     * Returned by `AddObstacle()` and used to reference the obstacle in
     * `UpdateObstacle()` and `RemoveObstacle()`.
     */
    using ObstacleHandle = uint32_t;

    /** @brief Sentinel value indicating an invalid obstacle handle. */
    static constexpr ObstacleHandle InvalidObstacleHandle = 0;

    /**
     * @brief Descriptor for a dynamic obstacle that carves into the NavMesh.
     *
     * Describes the shape, position, and dimensions of an obstacle. Pass to
     * `AddObstacle()` or `UpdateObstacle()` to modify the NavMesh.
     */
    struct ObstacleDesc
    {
        /** @brief Shape of the obstacle volume. */
        ObstacleShape shape = ObstacleShape::Box;

        /** @brief World-space center position of the obstacle. */
        XMFLOAT3 position{0.0f, 0.0f, 0.0f};

        /**
         * @brief Half-extents for Box obstacles (X, Y, Z).
         *
         * Ignored for Cylinder shapes. Extents are in the local box frame.
         */
        XMFLOAT3 halfExtents{1.0f, 1.0f, 1.0f};

        /**
         * @brief Radius for Cylinder obstacles (metres).
         *
         * Ignored for Box shapes. The cylinder is centered at `position`
         * and extends vertically by `height / 2` above and below.
         */
        float radius = 1.0f;

        /**
         * @brief Height for Cylinder obstacles (metres).
         *
         * Ignored for Box shapes. Full vertical extent is
         * [position.y - height/2, position.y + height/2].
         */
        float height = 2.0f;

        /**
         * @brief Additional margin around the obstacle (metres).
         *
         * Expands the effective obstacle volume by this amount in all directions
         * to account for agent radius and provide a safety buffer.
         */
        float margin = 0.0f;

        float yawRadians = 0.0f; ///< Box rotation from +X toward +Z.
        bool enabled = true;     ///< Disabled obstacles retain their handle without carving.
    };

    // =========================================================================
    // Internal obstacle record
    // =========================================================================

    /**
     * @brief Internal record tracking a live obstacle and the triangles it affects.
     */
    struct ObstacleRecord
    {
        /** @brief Current descriptor for this obstacle. */
        ObstacleDesc desc;

        /** @brief Set of NavMesh triangle indices affected (carved) by this obstacle. */
        std::unordered_set<uint32_t> affectedTriangles;

        /** @brief Deferred descriptor, committed by ApplyDirtyObstacles. */
        std::optional<ObstacleDesc> pending;
    };

    // =========================================================================
    // NavMeshObstacleManager
    // =========================================================================

    /**
     * @class NavMeshObstacleManager
     * @brief Manages dynamic obstacles that carve into a NavMesh at runtime.
     *
     * The obstacle manager is a singleton that operates on a single NavMeshData
     * instance. It maintains a registry of active obstacles and tracks which
     * NavMesh triangles each obstacle affects. When obstacles are added, moved,
     * or removed, the active overlay is rebuilt.
     *
     * ### Thread safety
     * All methods must be called from the main thread. The manager modifies
     * NavMeshData geometry in place, so pathfinding queries should not
     * be executing concurrently with carve operations.
     *
     * ### Performance
     * The active overlay owns a full baseline snapshot. Each rebuild scans
     * the source faces per obstacle and rewelds the resulting mesh. Batch
     * edits with ApplyDirtyObstacles() on large meshes. While carved, cellSize
     * is zero to disable the query's centroid fallback across holes.
     */
    class NavMeshObstacleManager
    {
      public:
        /**
         * @brief Access the global singleton instance.
         * @return Reference to the NavMeshObstacleManager.
         */
        static NavMeshObstacleManager& GetInstance();

        /**
         * @brief Set the NavMesh that obstacles will carve into.
         *
         * Obstacles added before attachment are deferred. The manager stores
         * a non-owning pointer. The NavMeshData must outlive the manager
         * or be reset via another `SetNavMesh()` call.
         *
         * Replacing an attached mesh clears its obstacles and restores it exactly.
         *
         * @param navMesh  Pointer to the NavMeshData to operate on, or nullptr to detach.
         */
        void SetNavMesh(NavMeshData* navMesh);

        /**
         * @brief Get the currently attached NavMesh.
         * @return Non-owning pointer to the active NavMeshData, or nullptr.
         */
        NavMeshData* GetNavMesh() const;

        /// @brief Borrow a query whose path cache is invalidated on each overlay edit.
        /// Valid until the next SetNavMesh. Independently created queries must compare
        /// GetRevision() before reusing their own caches.
        NavMeshQuery* GetQuery() { return m_query ? &*m_query : nullptr; }

        // =====================================================================
        // Obstacle CRUD
        // =====================================================================

        /**
         * @brief Add a new dynamic obstacle and carve it into the NavMesh.
         *
         * Carves immediately, or queues the obstacle until a mesh is attached.
         *
         * @param desc  Descriptor defining the obstacle's shape, position, and size.
         * @return      New handle, or InvalidObstacleHandle for invalid dimensions or pose.
         */
        ObstacleHandle AddObstacle(const ObstacleDesc& desc);

        /**
         * @brief Update an existing obstacle's descriptor and re-carve.
         *
         * The previously affected triangles are restored (unless still covered
         * by other obstacles), and the obstacle is re-carved at its new position.
         *
         * @param handle  Handle returned by `AddObstacle()`.
         * @param desc    New descriptor for the obstacle.
         * @return        `true` if the obstacle was found and updated; `false` if
         *                the handle is invalid.
         */
        bool UpdateObstacle(ObstacleHandle handle, const ObstacleDesc& desc);

        /**
         * @brief Remove a dynamic obstacle and restore affected NavMesh triangles.
         *
         * Triangles that were carved by this obstacle are restored to walkable
         * unless another active obstacle still overlaps them.
         *
         * @param handle  Handle returned by `AddObstacle()`.
         * @return        `true` if the obstacle was found and removed; `false` if
         *                the handle is invalid.
         */
        bool RemoveObstacle(ObstacleHandle handle);

        /**
         * @brief Mark an obstacle as dirty without immediately re-carving.
         *
         * Use this for obstacles that move every frame to batch carve updates.
         * Call `ApplyDirtyObstacles()` once per frame after all moves are complete.
         *
         * @param handle  Handle returned by `AddObstacle()`.
         * @param desc    New descriptor for the obstacle.
         * @return        `true` if the handle is valid.
         */
        bool MarkObstacleDirty(ObstacleHandle handle, const ObstacleDesc& desc);

        /**
         * @brief Re-carve all obstacles marked dirty since the last apply.
         *
         * More efficient than calling `UpdateObstacle()` individually for
         * many obstacles that move each frame because triangle restoration
         * and re-carving can be batched.
         */
        void ApplyDirtyObstacles();

        // =====================================================================
        // Query
        // =====================================================================

        /**
         * @brief Check whether a specific triangle is currently carved by any obstacle.
         *
         * @param triangleIndex  Triangle index in the original uncarved mesh.
         * @return               `true` if any part of the original triangle was carved.
         */
        bool IsTriangleCarved(uint32_t triangleIndex) const;

        /**
         * @brief Get the number of active obstacles.
         * @return  Count of tracked obstacles.
         */
        size_t GetObstacleCount() const;

        /**
         * @brief Get the descriptor for an active obstacle.
         *
         * @param handle  Handle returned by `AddObstacle()`.
         * @param outDesc Output descriptor. Only written if the handle is valid.
         * @return        `true` if the handle is valid.
         */
        bool GetObstacleDesc(ObstacleHandle handle, ObstacleDesc& outDesc) const;

        /**
         * @brief Remove all obstacles and restore all carved triangles.
         */
        void Clear();

        // =====================================================================
        // Console integration
        // =====================================================================

        /**
         * @brief List all active obstacles (console integration).
         * @return Multi-line string describing each obstacle.
         */
        std::string Console_ListObstacles() const;

        /// @brief Increases on attachment or overlay replacement. Clear retained query
        /// caches when this changes, even if the new mesh has the same triangle count.
        uint64_t GetRevision() const { return m_revision; }

      private:
        NavMeshObstacleManager() = default;
        void RebuildOverlay();

        NavMeshData* m_navMesh = nullptr; ///< Borrowed until detached.
        std::optional<NavMeshData> m_original;
        std::optional<NavMeshQuery> m_query;
        std::map<ObstacleHandle, ObstacleRecord> m_obstacles; ///< Stable clipping order.
        ObstacleHandle m_nextHandle = 1;
        uint64_t m_revision = 0;
    };

} // namespace Spark::AI
