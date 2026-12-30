/**
 * @file RTSDemoPresentation.h
 * @brief Playable RTS showcase setup, controls, fog updates, and battlefield UI
 *
 * With a world available it also stages the skirmish in 3D with the Blender-authored RTS kit
 * (Assets/Models/RTS/Kit): structures, rally flags, resource nodes and selection markers.
 */

#pragma once

#include "Enums/RTSEnums.h"
#include <Spark/ITemplateSceneService.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>

namespace Spark
{
    class IEngineContext;
}

namespace RTS
{
    class RTSBuildingSystem;
    class RTSCommandSystem;
    class RTSFogOfWarSystem;
    class RTSMatchSystem;
    class RTSResourceSystem;
    class RTSSkirmishSimulation;
    class RTSUnitSystem;

    /** @brief Turns the RTS systems into an immediately playable live example. */
    class RTSDemoPresentation
    {
      public:
        bool Initialize(Spark::IEngineContext* context, RTSUnitSystem* units, RTSBuildingSystem* buildings,
                        RTSResourceSystem* resources, RTSCommandSystem* commands, RTSFogOfWarSystem* fog,
                        RTSMatchSystem* match, RTSSkirmishSimulation* simulation);
        void Shutdown();
        bool Reset();
        void UpdateInput();
        void RenderBattlefield();
        void ResizeViewport(int width, int height);
        void RenderUI();
        /** @brief Place, move or remove the kit meshes so the world mirrors the simulation (call after it advances). */
        void SyncKitProps();
        /** @brief Retire transient entities before a world snapshot or replacement. */
        void RemoveKitProps();
        /// Game-thread diagnostic. Counts live session-owned meshes, excludes the camera, and allocates nothing.
        std::size_t GetLiveKitPropCount() const;

        void SelectUnitType(RTSUnitType type);
        void SelectArmy();
        bool MoveSelection(float x, float y, bool queued = false);
        bool AttackMoveSelection(float x, float y, bool queued = false);
        bool HoldSelection();
        bool StopSelection();
        bool TrainMarine();
        bool TrainUnit(RTSUnitType unitType);

      private:
        bool IsPressed(int key, bool& heldState) const;
        void DrawBattlefield();
        void DrawCommandSidebar();
        void SyncCamera(Spark::ITemplateSceneService& scene);
        void StageProp(Spark::ITemplateSceneService& scene, uint8_t kind, uint32_t id, std::string_view asset,
                       const Spark::TemplateTransform& transform, const Spark::TemplateColorRgba* tint = nullptr,
                       float emissive = 0.0f);

        Spark::IEngineContext* m_context{nullptr};
        RTSUnitSystem* m_units{nullptr};
        RTSBuildingSystem* m_buildings{nullptr};
        RTSResourceSystem* m_resources{nullptr};
        RTSCommandSystem* m_commands{nullptr};
        RTSFogOfWarSystem* m_fog{nullptr};
        RTSMatchSystem* m_match{nullptr};
        RTSSkirmishSimulation* m_simulation{nullptr};
        struct KitProp
        {
            Spark::TemplateEntityId entity = Spark::InvalidTemplateEntity;
            std::string_view asset; // Static mesh path literal.
            bool present = false;
        };
        Spark::TemplateSceneSessionId m_session = Spark::InvalidTemplateSceneSession;
        Spark::ITemplateSceneService* m_sceneService = nullptr; // Borrowed from the context that opened m_session.
        Spark::TemplateEntityId m_camera = Spark::InvalidTemplateEntity;
        std::map<std::pair<uint8_t, uint32_t>, KitProp> m_kitProps;
        uint32_t m_waypointIndex{0};
        bool m_showTacticalMap{false};
        bool m_workerHeld{false};
        bool m_marineHeld{false};
        bool m_tankHeld{false};
        bool m_moveHeld{false};
        bool m_holdHeld{false};
        bool m_stopHeld{false};
        bool m_restartHeld{false};
        std::string m_lastOrderFeedback{"Ready for orders"};
    };

} // namespace RTS
