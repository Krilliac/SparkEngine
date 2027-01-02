/**
 * @file SceneEditTools.h
 * @brief Undoable scene-manipulation helpers for the editor viewport (W9)
 * @author Spark Engine Team
 * @date 2026
 *
 * Quality-of-life editing operations on the live ECS World document:
 * - DuplicateEntity: deep-clone an entity (every copy-constructible engine
 *   component; children recursively), offset +1m on X.
 * - AlignEntityToGround: snap an entity down onto the highest AABB surface
 *   below it, or the y=0 ground plane when nothing is underneath.
 * - CommitEntityReparent / CommitSceneImport: the Hierarchy drag-drop
 *   reparent and the Scene Import panel's import, as single history entries.
 *
 * Every mutation executes through Spark::Editor::CommandHistory — the single
 * W6-converged undo surface — and captures entity IDs, never component
 * pointers (EnTT invalidates component pointers on storage growth).
 *
 * Honesty notes on ground alignment: the editor has NO physics world (Jolt
 * only runs in the game runtime) and no CPU-side mesh bounds are available
 * from WorldMeshCache, so alignment approximates every visible
 * Transform+MeshRenderer entity as a unit cube scaled by |Transform.scale|,
 * centred on its world position (axis-aligned; rotation is ignored).
 */

#pragma once

#include "Engine/ECS/Components.h"

#include <string>
#include <vector>

namespace SparkEditor::SceneEditTools
{

    /// @brief One importable [Object] parsed out of a game INI .scene file.
    struct SceneObjectRecord
    {
        std::string type;                          ///< "cube" or "model" (lower/upper accepted)
        std::string name;                          ///< name= key, or "<type>_<index>" fallback
        std::string model;                         ///< model= path; empty for cubes
        std::string material;                      ///< material= path (may be empty)
        float position[3] = {0.0f, 0.0f, 0.0f};    ///< world-space meters
        float rotationDeg[3] = {0.0f, 0.0f, 0.0f}; ///< Euler degrees (editor Transform convention)
        float scale[3] = {1.0f, 1.0f, 1.0f};       ///< non-uniform scale
    };

    /**
     * @brief Deep-duplicate an entity through CommandHistory.
     *
     * Clones every copy-constructible engine component via EnTT's type-erased
     * storage API, recursively clones parented children, re-wires the
     * duplicate's Transform parent/children links (the raw copy would alias
     * the source's children), offsets the duplicate root +1m on X, and
     * appends " (Copy)" to its NameComponent.
     *
     * Undo destroys the created entities; redo recreates them with the SAME
     * entity identifiers (registry create-with-hint), so later commands that
     * captured those ids keep resolving across undo/redo cycles.
     *
     * @param world  The live document World.
     * @param source Entity to duplicate.
     * @return The duplicated root entity, or entt::null on failure.
     */
    ::EntityID DuplicateEntity(::World& world, ::EntityID source);

    /**
     * @brief Snap an entity down to the surface below it, undoably.
     *
     * Searches other visible Transform+MeshRenderer entities whose scaled
     * unit-cube AABB overlaps this entity's XZ footprint and whose top face
     * lies at or below this entity's bottom face; rests the entity on the
     * highest such surface. Falls back to the y=0 ground plane (which also
     * lifts an entity that has sunk below it). Descendants of the entity are
     * ignored as support candidates (they would move with it).
     *
     * @param world  The live document World.
     * @param entity Entity to align.
     * @return true if the entity moved (a command was executed).
     */
    bool AlignEntityToGround(::World& world, ::EntityID entity);

    /**
     * @brief Execute an undoable local-position change. Used by the viewport
     * translate gizmo to turn a whole drag into a single history entry.
     *
     * @return true when a command was executed (values differ and the entity has a Transform).
     */
    bool CommitEntityPosition(::World& world, ::EntityID entity, const DirectX::XMFLOAT3& oldPosition,
                              const DirectX::XMFLOAT3& newPosition, uint64_t coalesceSessionId = 0);

    /**
     * @brief Execute an undoable local-rotation change (Euler degrees).
     *
     * Applies newRotation and records a command that restores oldRotation on
     * undo. Used by the viewport rotate gizmo to turn a whole drag into a
     * single history entry. Entity ids are captured, never component pointers.
     *
     * @return true when a command was executed (values differ and the entity has a Transform).
     */
    bool CommitEntityRotation(::World& world, ::EntityID entity, const DirectX::XMFLOAT3& oldRotation,
                              const DirectX::XMFLOAT3& newRotation, uint64_t coalesceSessionId = 0);

    /**
     * @brief Execute an undoable local-scale change. Mirrors CommitEntityRotation.
     */
    bool CommitEntityScale(::World& world, ::EntityID entity, const DirectX::XMFLOAT3& oldScale,
                           const DirectX::XMFLOAT3& newScale, uint64_t coalesceSessionId = 0);

    /**
     * @brief Execute an undoable rename of an entity's NameComponent.
     *
     * Adds the component when missing. Used by the World-backed Hierarchy so
     * renames land on the same undo surface as create/delete/reparent.
     *
     * @return true when a command was executed (name actually changes).
     */
    bool CommitEntityRename(::World& world, ::EntityID entity, const std::string& newName);

    /**
     * @brief Execute an undoable reparent (newParent == entt::null unparents).
     *
     * Refuses invalid entities, a no-op, and any newParent that is child itself
     * or one of its descendants. Undo restores the child's exact prior parent
     * link, its position in the old parent's children list, and removes any
     * Transform the redo had to add. Captures ids only.
     *
     * @return true when a command was executed.
     */
    bool CommitEntityReparent(::World& world, ::EntityID child, ::EntityID newParent);

    /**
     * @brief Create one entity per record (Name + Transform + MeshRenderer) as a
     * single undoable step.
     *
     * Cube records use the reserved unit-cube primitive mesh. Undo destroys the
     * created entities; redo recreates them with the SAME identifiers
     * (registry create-with-hint), so later commands that captured them keep
     * resolving.
     *
     * @return The created entity ids in record order (empty when nothing was recorded).
     */
    std::vector<::EntityID> CommitSceneImport(::World& world, std::vector<SceneObjectRecord> records,
                                              const std::string& description);

    /**
     * @brief Convert a world-space translation delta into the local space of
     * the transform's parent (identity when unparented).
     *
     * Shared by AlignEntityToGround and the SceneViewPanel translate-gizmo
     * drag so world-space manipulation stays correct under parented (and
     * rotated/scaled-parent) entities.
     */
    DirectX::XMFLOAT3 WorldDeltaToParentLocal(const entt::registry& registry, const ::Transform& transform,
                                              const DirectX::XMFLOAT3& worldDelta);

} // namespace SparkEditor::SceneEditTools
