/**
 * @file RTSDemoPresentation.cpp
 * @brief Playable RTS showcase setup, controls, fog updates, and battlefield UI
 */

#include "RTSDemoPresentation.h"

#include "Building/RTSBuildingSystem.h"
#include "Command/RTSCommandSystem.h"
#include "FogOfWar/RTSFogOfWarSystem.h"
#include "Match/RTSMatchSystem.h"
#include "Resource/RTSResourceSystem.h"
#include "Simulation/RTSSkirmishSimulation.h"
#include "Unit/RTSUnitSystem.h"
#include <Spark/IEngineContext.h>
#include <Spark/NativeDiagnostics.h>
#include <format>

#ifdef SPARK_HAS_IMGUI
#include <Spark/UiTheme.h>
#include <imgui.h>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace RTS
{
    namespace
    {
        constexpr RTSFaction PLAYER_FACTION = RTSFaction::Human;
        constexpr int DEMO_MAP_SIZE = RTSSkirmishSimulation::MAP_SIZE;

        // The RTS kit (tools/blender/author_rts_kit.py) is modelled in metres; a building's 4 x 4 cell footprint is the
        // command center's 10 x 10 m, so one grid cell is 2.5 m. Grid (x, y) maps to world (x, 0, y).
        constexpr float METERS_PER_CELL = 2.5f;

        enum KitPropKind : uint8_t
        {
            KIT_STRUCTURE = 0,
            KIT_RALLY_FLAG = 1,
            KIT_RESOURCE_NODE = 2,
            KIT_SELECTION_MARKER = 3,
            KIT_UNIT_BODY = 4,
            KIT_GROUND = 5,
            KIT_BASE_DECK = 6,
            KIT_LANDMARK = 7,
            KIT_BATTLEFIELD = 8,
        };

        Spark::TemplateTransform AtCell(float x, float y, float yaw = 0.0f)
        {
            return {x * METERS_PER_CELL, 0, y * METERS_PER_CELL, 0, yaw, 0, 1, 1, 1};
        }

        Spark::TemplateColorRgba FactionTint(RTSFaction faction)
        {
            if (faction == RTSFaction::Human)
            {
                return {0.22f, 0.58f, 0.96f, 1.0f};
            }
            if (faction == RTSFaction::Sentinel)
            {
                return {0.95f, 0.72f, 0.20f, 1.0f};
            }
            return {0.90f, 0.25f, 0.28f, 1.0f};
        }

        const char* UnitTypeName(RTSUnitType type)
        {
            switch (type)
            {
            case RTSUnitType::Worker:
                return "Worker";
            case RTSUnitType::Marine:
                return "Marine";
            case RTSUnitType::Tank:
                return "Tank";
            case RTSUnitType::Flyer:
                return "Flyer";
            case RTSUnitType::Scout:
                return "Scout";
            case RTSUnitType::Hero:
                return "Hero";
            case RTSUnitType::Medic:
                return "Medic";
            case RTSUnitType::Siege:
                return "Siege";
            default:
                return "Unit";
            }
        }

#ifdef SPARK_HAS_IMGUI
        constexpr ImU32 PackRtsCol(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255)
        {
            return (static_cast<ImU32>(a) << IM_COL32_A_SHIFT) | (static_cast<ImU32>(b) << IM_COL32_B_SHIFT) |
                   (static_cast<ImU32>(g) << IM_COL32_G_SHIFT) | (static_cast<ImU32>(r) << IM_COL32_R_SHIFT);
        }

        float RtsUiScale()
        {
            if (const auto* block = Spark::Ui::Sdk::Runtime(); block != nullptr && block->scale > 0.0f)
            {
                return block->scale;
            }
            const ImGuiStyle& style = ImGui::GetStyle();
            return std::max(0.5f, style.FontScaleMain * style.FontScaleDpi);
        }

        float RtsPx(float logical)
        {
            return logical * RtsUiScale();
        }

        ImU32 GetFactionColor(RTSFaction faction)
        {
            switch (faction)
            {
            case RTSFaction::Human:
                return PackRtsCol(72, 168, 255);
            case RTSFaction::Sentinel:
                return PackRtsCol(255, 190, 72);
            case RTSFaction::Swarm:
                return PackRtsCol(239, 82, 112);
            default:
                return PackRtsCol(210, 210, 210);
            }
        }

        const char* BuildingTypeName(RTSBuildingType type)
        {
            switch (type)
            {
            case RTSBuildingType::CommandCenter:
                return "Command Center";
            case RTSBuildingType::Barracks:
                return "Barracks";
            case RTSBuildingType::Factory:
                return "Factory";
            case RTSBuildingType::SupplyDepot:
                return "Supply Depot";
            case RTSBuildingType::Refinery:
                return "Refinery";
            case RTSBuildingType::Turret:
                return "Turret";
            default:
                return "Structure";
            }
        }

        const char* UnitStateLabel(RTSUnitState state)
        {
            switch (state)
            {
            case RTSUnitState::Idle:
                return "Idle";
            case RTSUnitState::Moving:
                return "Moving";
            case RTSUnitState::Attacking:
                return "Engaging";
            case RTSUnitState::Gathering:
                return "Harvesting";
            case RTSUnitState::Building:
                return "Constructing";
            case RTSUnitState::Patrolling:
                return "Patrolling";
            case RTSUnitState::Holding:
                return "Holding";
            case RTSUnitState::Dead:
                return "Down";
            default:
                return "Active";
            }
        }

        const char* MatchStateBadge(RTSMatchState state)
        {
            switch (state)
            {
            case RTSMatchState::Setup:
                return "SETUP";
            case RTSMatchState::Playing:
                return "LIVE SKIRMISH";
            case RTSMatchState::Paused:
                return "PAUSED";
            case RTSMatchState::Victory:
                return "VICTORY";
            case RTSMatchState::Defeat:
                return "DEFEAT";
            default:
                return "UNKNOWN";
            }
        }
#endif
    } // namespace

    bool RTSDemoPresentation::Initialize(Spark::IEngineContext* context, RTSUnitSystem* units,
                                         RTSBuildingSystem* buildings, RTSResourceSystem* resources,
                                         RTSCommandSystem* commands, RTSFogOfWarSystem* fog, RTSMatchSystem* match,
                                         RTSSkirmishSimulation* simulation)
    {
        RemoveKitProps();
        m_context = context;
        m_units = units;
        m_buildings = buildings;
        m_resources = resources;
        m_commands = commands;
        m_fog = fog;
        m_match = match;
        m_simulation = simulation;
        return Reset();
    }

    void RTSDemoPresentation::Shutdown()
    {
        RemoveKitProps();
        m_context = nullptr;
        m_units = nullptr;
        m_buildings = nullptr;
        m_resources = nullptr;
        m_commands = nullptr;
        m_fog = nullptr;
        m_match = nullptr;
        m_simulation = nullptr;
    }

    bool RTSDemoPresentation::Reset()
    {
        if (!m_units || !m_buildings || !m_resources || !m_commands || !m_fog || !m_match || !m_simulation ||
            !m_simulation->StartDefaultSkirmish())
        {
            return false;
        }

        SelectUnitType(RTSUnitType::Marine);
        m_waypointIndex = 0;
        SyncKitProps();
        return true;
    }

    bool RTSDemoPresentation::IsPressed(int key, bool& heldState) const
    {
        auto* input = m_context ? m_context->GetTemplateSceneService() : nullptr;
        const bool isDown = input && input->IsKeyDown(key);
        const bool pressed = isDown && !heldState;
        heldState = isDown;
        return pressed;
    }

    void RTSDemoPresentation::UpdateInput()
    {
        if (IsPressed('1', m_workerHeld))
        {
            SelectUnitType(RTSUnitType::Worker);
        }
        if (IsPressed('2', m_marineHeld))
        {
            SelectUnitType(RTSUnitType::Marine);
        }
        if (IsPressed('3', m_tankHeld))
        {
            SelectUnitType(RTSUnitType::Tank);
        }
        if (IsPressed('H', m_holdHeld))
        {
            HoldSelection();
        }
        if (IsPressed('S', m_stopHeld))
        {
            StopSelection();
        }
        if (IsPressed('R', m_restartHeld))
        {
            Reset();
        }

        if (IsPressed('M', m_moveHeld))
        {
            static constexpr std::array<std::array<float, 2>, 4> waypoints = {
                {{{42.0f, 32.0f}}, {{59.0f, 43.0f}}, {{70.0f, 60.0f}}, {{31.0f, 52.0f}}}};
            const auto& waypoint = waypoints[m_waypointIndex % waypoints.size()];
            MoveSelection(waypoint[0], waypoint[1]);
            ++m_waypointIndex;
        }
    }

    void RTSDemoPresentation::SelectUnitType(RTSUnitType type)
    {
        if (m_commands)
        {
            m_commands->SelectAllOfType(type, PLAYER_FACTION);
        }
    }

    void RTSDemoPresentation::SelectArmy()
    {
        if (!m_units || !m_commands)
        {
            return;
        }
        m_commands->DeselectAll();
        for (uint32_t unitId : m_units->GetUnitsByFaction(PLAYER_FACTION))
        {
            const UnitData* unit = m_units->GetUnit(unitId);
            if (unit && unit->type != RTSUnitType::Worker)
            {
                m_commands->AddToSelection(unitId);
            }
        }
    }

    bool RTSDemoPresentation::MoveSelection(float x, float y, bool queued)
    {
        if (!m_commands || !std::isfinite(x) || !std::isfinite(y))
        {
            return false;
        }
        x = std::clamp(x, 0.0f, static_cast<float>(DEMO_MAP_SIZE - 1));
        y = std::clamp(y, 0.0f, static_cast<float>(DEMO_MAP_SIZE - 1));
        const auto selection = m_commands->GetSelection();
        if (selection.empty())
        {
            return false;
        }
        const UnitCommand command{RTSCommandType::Move, x, y, 0};
        for (uint32_t unitId : selection)
        {
            if (queued)
            {
                m_commands->QueueCommand(unitId, command);
            }
            else
            {
                m_commands->IssueCommand(unitId, command);
            }
        }
        char msg[80];
        std::snprintf(msg, sizeof(msg), "%sMove order -> (%.0f, %.0f) [%zu units]", queued ? "Queued " : "", x, y,
                      selection.size());
        m_lastOrderFeedback = msg;
        return true;
    }

    bool RTSDemoPresentation::AttackMoveSelection(float x, float y, bool queued)
    {
        if (!m_commands || !std::isfinite(x) || !std::isfinite(y))
        {
            return false;
        }
        x = std::clamp(x, 0.0f, static_cast<float>(DEMO_MAP_SIZE - 1));
        y = std::clamp(y, 0.0f, static_cast<float>(DEMO_MAP_SIZE - 1));
        const auto selection = m_commands->GetSelection();
        if (selection.empty())
        {
            return false;
        }
        const UnitCommand command{RTSCommandType::Attack, x, y, 0};
        for (uint32_t unitId : selection)
        {
            if (queued)
            {
                m_commands->QueueCommand(unitId, command);
            }
            else
            {
                m_commands->IssueCommand(unitId, command);
            }
        }
        char msg[80];
        std::snprintf(msg, sizeof(msg), "%sAttack-Move -> (%.0f, %.0f) [%zu units]", queued ? "Queued " : "", x, y,
                      selection.size());
        m_lastOrderFeedback = msg;
        return true;
    }

    bool RTSDemoPresentation::HoldSelection()
    {
        if (!m_commands || m_commands->GetSelection().empty())
        {
            return false;
        }
        m_commands->IssueCommandToSelection({RTSCommandType::Hold, 0.0f, 0.0f, 0});
        m_lastOrderFeedback = "Hold Position issued";
        return true;
    }

    bool RTSDemoPresentation::StopSelection()
    {
        if (!m_commands || m_commands->GetSelection().empty())
        {
            return false;
        }
        m_commands->IssueCommandToSelection({RTSCommandType::Stop, 0.0f, 0.0f, 0});
        m_lastOrderFeedback = "Stop order issued";
        return true;
    }

    bool RTSDemoPresentation::TrainMarine()
    {
        return TrainUnit(RTSUnitType::Marine);
    }

    bool RTSDemoPresentation::TrainUnit(RTSUnitType unitType)
    {
        if (!m_buildings)
        {
            return false;
        }
        const RTSBuildingType desiredProducer =
            (unitType == RTSUnitType::Worker)
                ? RTSBuildingType::CommandCenter
                : (unitType == RTSUnitType::Tank ? RTSBuildingType::Factory : RTSBuildingType::Barracks);
        for (uint32_t buildingId : m_buildings->GetBuildingsByFaction(PLAYER_FACTION))
        {
            const BuildingData* building = m_buildings->GetBuilding(buildingId);
            if (!building || !building->constructionComplete)
            {
                continue;
            }
            if (building->type == desiredProducer ||
                (unitType == RTSUnitType::Tank && building->type == RTSBuildingType::Barracks))
            {
                if (m_buildings->StartProduction(buildingId, unitType))
                {
                    m_lastOrderFeedback = std::string("Queued ") + UnitTypeName(unitType) + " for production";
                    return true;
                }
            }
        }
        m_lastOrderFeedback =
            std::string("Cannot train ") + UnitTypeName(unitType) + " (insufficient resources/supply or structure)";
        return false;
    }

    void RTSDemoPresentation::SyncCamera(Spark::ITemplateSceneService& scene)
    {
        // Follow the selected squad, falling back to the midpoint of the starting base.
        float x = 0.0f;
        float z = 0.0f;
        float count = 0.0f;
        for (const auto id : m_commands->GetSelection())
        {
            const auto* unit = m_units->GetUnit(id);
            if (unit && unit->health > 0.0f && unit->state != RTSUnitState::Dead && std::isfinite(unit->posX) &&
                std::isfinite(unit->posY))
            {
                x += unit->posX;
                z += unit->posY;
                count += 1.0f;
                StageProp(scene, KIT_SELECTION_MARKER, id, "Assets/Models/RTS/Kit/unit_marker.obj",
                          AtCell(unit->posX, unit->posY));
            }
        }
        // Keep the selection markers live even when the editor supplies the view.
        auto* world = m_context->GetWorld();
        const auto owner = reinterpret_cast<uintptr_t>(this);
        if (world && Spark::NativeDiagnostics::WorldHasForeignMainCamera(*world, owner))
        {
            if (m_camera != Spark::InvalidTemplateEntity)
            {
                scene.DestroyOwnedEntity(m_session, m_camera);
                m_camera = Spark::InvalidTemplateEntity;
            }
            return;
        }
        const float focusX = (count > 0 && std::isfinite(x) ? x / count : 23.5f) * METERS_PER_CELL;
        const float focusZ = (count > 0 && std::isfinite(z) ? z / count : 18.5f) * METERS_PER_CELL;
        const Spark::TemplateTransform view{focusX - 18.0f, 46.0f, focusZ - 42.0f, 45.2f, 23.2f, 0, 1, 1, 1};
        if (!scene.HasCamera(m_session, m_camera) || !scene.SetTransform(m_session, m_camera, view))
        {
            scene.DestroyOwnedEntity(m_session, m_camera);
            m_camera = scene.CreateMainCamera(m_session, "RTS_BattlefieldCamera", view, 52.0f, 0.5f, 1200.0f);
            if (world && m_camera != Spark::InvalidTemplateEntity)
            {
                Spark::NativeDiagnostics::WorldAttachOwnerProbe(*world, m_camera, owner, {});
            }
        }
    }

    void RTSDemoPresentation::StageProp(Spark::ITemplateSceneService& scene, uint8_t kind, uint32_t id,
                                        std::string_view asset, const Spark::TemplateTransform& transform,
                                        const Spark::TemplateColorRgba* tint, float emissive)
    {
        auto& prop = m_kitProps[{kind, id}];
        prop.present = true;
        if (!scene.HasMeshRenderer(m_session, prop.entity) || !scene.SetTransform(m_session, prop.entity, transform))
        {
            scene.DestroyOwnedEntity(m_session, prop.entity);
            const auto name = kind == KIT_GROUND        ? std::string("RTS_BattlefieldGround")
                              : kind == KIT_BATTLEFIELD ? std::string("RTS_SaltwindBasin")
                              : kind == KIT_UNIT_BODY   ? std::format("RTS_Unit_{}", id)
                                                        : std::format("RTS_KitProp_{}_{}", kind, id);
            prop.entity = scene.CreateMeshProp(m_session, name, asset, transform);
        }
        else if (prop.asset != asset)
        {
            scene.SetMeshPropAsset(m_session, prop.entity, asset);
        }
        prop.asset = asset;
        if (tint)
        {
            scene.SetEntityColorTint(m_session, prop.entity, *tint);
        }
        if (emissive > 0.0f && prop.entity != Spark::InvalidTemplateEntity)
        {
            scene.SetEntityEmissive(m_session, prop.entity, emissive);
        }
    }

    void RTSDemoPresentation::SyncKitProps()
    {
        auto* scene = m_context ? m_context->GetTemplateSceneService() : nullptr;
        if (!scene || m_context->IsHeadless() || !m_units || !m_buildings || !m_resources || !m_commands)
        {
            return;
        }
        if (scene != m_sceneService || !scene->IsSessionActive(m_session))
        {
            RemoveKitProps();
            m_session = scene->OpenLiveWorldSession("SparkGameRTS");
            if (m_session == Spark::InvalidTemplateSceneSession)
            {
                return;
            }
            m_sceneService = scene;
        }

        SyncCamera(*scene);
        constexpr float span = DEMO_MAP_SIZE * METERS_PER_CELL;
        constexpr Spark::TemplateColorRgba groundTint{0.22f, 0.28f, 0.20f, 1.0f};
        StageProp(*scene, KIT_GROUND, 0, "__spark_primitive_ground__.obj",
                  {span * 0.5f, -0.05f, span * 0.5f, 0, 0, 0, span * 1.4f, 1, span * 1.4f}, &groundTint);

        // Saltwind Basin is centred on the skirmish grid. Keep the fallback plane underneath and
        // stage the whole landscape as a single session-owned mesh with no simulation footprint.
        StageProp(*scene, KIT_BATTLEFIELD, 0, "Assets/Models/RTS/Battlefield/saltwind_basin.obj",
                  AtCell(DEMO_MAP_SIZE * 0.5f, DEMO_MAP_SIZE * 0.5f));

        // Industrial perimeter around the starting squad. These are scenery, with no simulation footprint.
        constexpr Spark::TemplateColorRgba uplink{0.46f, 0.78f, 1, 1};
        constexpr Spark::TemplateColorRgba foundry{1, 0.64f, 0.34f, 1};
        constexpr Spark::TemplateColorRgba shield{0.32f, 1, 0.84f, 1};
        StageProp(*scene, KIT_LANDMARK, 0, "Assets/Models/RTS/Kit/rts_orbital_uplink_citadel.obj", AtCell(29, 36, 192),
                  &uplink, 0.12f);
        StageProp(*scene, KIT_LANDMARK, 1, "Assets/Models/RTS/Kit/rts_heavy_war_factory.obj", AtCell(17, 26, 167),
                  &foundry);
        StageProp(*scene, KIT_LANDMARK, 2, "Assets/Models/RTS/Kit/rts_shield_dome_projector.obj", AtCell(34, 24, 214),
                  &shield, 0.25f);
        StageProp(*scene, KIT_LANDMARK, 3, "Assets/Models/RTS/Kit/rts_crystal_extractor.obj", AtCell(30, 28, 172));

        for (const RTSFaction faction : {RTSFaction::Human, RTSFaction::Sentinel, RTSFaction::Swarm})
        {
            const bool player = faction == PLAYER_FACTION;
            for (const auto id : m_buildings->GetBuildingsByFaction(faction))
            {
                const auto* building = m_buildings->GetBuilding(id);
                if (!building || building->health <= 0.0f)
                {
                    continue;
                }
                const float yaw = building->posY < DEMO_MAP_SIZE / 2.0f ? 0.0f : 180.0f;
                const auto pose = AtCell(building->posX, building->posY, yaw);
                if (building->type == RTSBuildingType::CommandCenter)
                {
                    const auto structureTint = FactionTint(faction);
                    StageProp(*scene, KIT_STRUCTURE, id,
                              player ? "Assets/Models/RTS/Kit/command_center.obj"
                                     : "Assets/Models/RTS/Kit/command_center_crimson.obj",
                              pose, &structureTint);
                    auto deck = AtCell(building->posX, building->posY);
                    deck.posY = -0.015f;
                    deck.scaleX = 25.0f;
                    deck.scaleY = 0.02f;
                    deck.scaleZ = 21.0f;
                    constexpr Spark::TemplateColorRgba deckTint{0.30f, 0.34f, 0.38f, 1.0f};
                    StageProp(*scene, KIT_BASE_DECK, id, "__spark_primitive_Cube.obj", deck, &deckTint);
                }
                else if (building->type == RTSBuildingType::Barracks)
                {
                    StageProp(*scene, KIT_STRUCTURE, id,
                              player ? "Assets/Models/RTS/Kit/barracks.obj"
                                     : "Assets/Models/RTS/Kit/barracks_crimson.obj",
                              pose);
                    StageProp(*scene, KIT_RALLY_FLAG, id,
                              player ? "Assets/Models/RTS/Kit/rally_flag.obj"
                                     : "Assets/Models/RTS/Kit/rally_flag_crimson.obj",
                              AtCell(building->posX + 2.0f, building->posY + 2.0f, yaw));
                }
                else
                {
                    // Additional structures appear only when placed by the simulation.
                    const auto structureTint = FactionTint(faction);
                    StageProp(*scene, KIT_STRUCTURE, id,
                              building->type == RTSBuildingType::Turret ? "Assets/Models/RTS/Kit/defense_turret.obj"
                                                                        : "Assets/Models/RTS/Kit/refinery.obj",
                              pose, &structureTint);
                }
            }

            const auto tint = FactionTint(faction);
            for (const auto id : m_units->GetUnitsByFaction(faction))
            {
                const auto* unit = m_units->GetUnit(id);
                if (!unit || unit->state == RTSUnitState::Dead || unit->health <= 0.0f)
                {
                    continue;
                }
                const bool flyer = unit->type == RTSUnitType::Flyer;
                const bool vehicle = flyer || unit->type == RTSUnitType::Tank || unit->type == RTSUnitType::Siege;
                auto body = AtCell(unit->posX, unit->posY);
                body.posY = flyer ? 4.5f : 0.9f;
                body.scaleX = vehicle ? 2.4f : 1.2f;
                body.scaleY = flyer ? 0.9f : 1.8f;
                body.scaleZ = vehicle ? 3.0f : 1.2f;
                StageProp(*scene, KIT_UNIT_BODY, id,
                          vehicle ? "__spark_primitive_Cube.obj" : "__spark_primitive_Cylinder.obj", body, &tint);
            }
        }
        for (const auto& [id, node] : m_resources->GetNodes())
        {
            if (node.remaining > 0)
            {
                constexpr Spark::TemplateColorRgba oreTint{0.42f, 0.92f, 1.0f, 1.0f};
                StageProp(*scene, KIT_RESOURCE_NODE, id, "Assets/Models/RTS/Kit/resource_node.obj",
                          AtCell(node.posX, node.posY), &oreTint);
            }
        }

        // Reuse the map between frames. Only spawns and removals change its storage.
        for (auto it = m_kitProps.begin(); it != m_kitProps.end();)
        {
            if (it->second.present)
            {
                it->second.present = false;
                ++it;
            }
            else
            {
                scene->DestroyOwnedEntity(m_session, it->second.entity);
                it = m_kitProps.erase(it);
            }
        }
    }

    void RTSDemoPresentation::RemoveKitProps()
    {
        if (m_context && m_session != Spark::InvalidTemplateSceneSession)
        {
            if (auto* scene = m_context->GetTemplateSceneService(); scene && scene == m_sceneService)
            {
                scene->CloseSession(m_session);
            }
        }
        m_session = Spark::InvalidTemplateSceneSession;
        m_sceneService = nullptr;
        m_camera = Spark::InvalidTemplateEntity;
        m_kitProps.clear();
    }

    std::size_t RTSDemoPresentation::GetLiveKitPropCount() const
    {
        auto* scene = m_context ? m_context->GetTemplateSceneService() : nullptr;
        if (!scene || scene != m_sceneService || !scene->IsSessionActive(m_session))
        {
            return 0;
        }
        std::size_t count = 0;
        for (const auto& entry : m_kitProps)
        {
            if (scene->HasMeshRenderer(m_session, entry.second.entity))
            {
                ++count;
            }
        }
        return count;
    }

    void RTSDemoPresentation::RenderBattlefield()
    {
        // The generic host fallback may have no project root when launched without a scene file.
        // Render through this session so authored kit meshes resolve alongside procedural units.
        auto* scene = m_context ? m_context->GetTemplateSceneService() : nullptr;
        if (scene && scene == m_sceneService && scene->IsSessionActive(m_session) &&
            m_camera != Spark::InvalidTemplateEntity)
        {
            scene->RenderSession(m_session, m_camera);
        }
    }

    void RTSDemoPresentation::ResizeViewport(int width, int height)
    {
        if (width <= 0 || height <= 0)
        {
            return;
        }
        auto* scene = m_context ? m_context->GetTemplateSceneService() : nullptr;
        if (scene && scene == m_sceneService && scene->IsSessionActive(m_session))
        {
            scene->ResizeViewport(m_session, width, height);
        }
    }

    void RTSDemoPresentation::RenderUI()
    {
#ifdef SPARK_HAS_IMGUI
        if (!m_units || !m_buildings || !m_resources || !m_commands || !m_fog || !m_match)
        {
            return;
        }

        using Spark::Ui::Sdk::UiRole;
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        if (vp)
        {
            ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + RtsPx(16.0f), vp->WorkPos.y + RtsPx(16.0f)),
                                    ImGuiCond_FirstUseEver);
            // Keep the squad visible under the status strip until the player opens the command deck.
            const float width = std::max(1.0f, std::min(RtsPx(820.0f), vp->WorkSize.x - RtsPx(32.0f)));
            const float limit = std::max(1.0f, vp->WorkSize.y - RtsPx(32.0f));
            const float height = m_showTacticalMap ? std::min(RtsPx(590.0f), limit) : 0.0f;
            ImGui::SetNextWindowSizeConstraints(ImVec2(), ImVec2(width, limit));
            ImGui::SetNextWindowSize(ImVec2(width, height));
        }

        if (ImGui::Begin("RTS Tactical Command & Battlefield"))
        {
            const ImVec4 accentCol =
                ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Accent, Spark::Ui::Sdk::kFallbackWarning));
            const ImVec4 okCol = ImGui::ColorConvertU32ToFloat4(
                Spark::Ui::Sdk::Color(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess));
            const ImVec4 warnCol = ImGui::ColorConvertU32ToFloat4(
                Spark::Ui::Sdk::Color(UiRole::Warning, Spark::Ui::Sdk::kFallbackWarning));
            const ImVec4 errCol =
                ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Error, Spark::Ui::Sdk::kFallbackError));
            const ImVec4 mineralCol = ImGui::ColorConvertU32ToFloat4(
                Spark::Ui::Sdk::Color(UiRole::Info, ImGui::GetColorU32(ImGuiCol_TextLink)));
            const ImVec4 gasCol = okCol;

            // --- Tactical Top Resource & Match Bar ---
            const float availableWidth = ImGui::GetContentRegionAvail().x;
            const bool compact = availableWidth < RtsPx(740.0f);
            const auto* resources = m_resources->GetPlayerResources(PLAYER_FACTION);
            if (resources)
            {
                const bool supplyBlocked = resources->FreeSupply() == 0;
                ImGui::TextColored(mineralCol, "MINERALS %d", resources->minerals);
                ImGui::SameLine();
                ImGui::TextColored(gasCol, "  |  VESPENE %d", resources->gas);
                if (availableWidth >= RtsPx(460.0f))
                {
                    ImGui::SameLine();
                }
                ImGui::TextColored(supplyBlocked ? errCol : okCol, "  |  SUPPLY %d / %d%s", resources->currentSupply,
                                   resources->maxSupply, supplyBlocked ? " [CAPPED]" : "");
            }
            if (resources && !compact)
            {
                ImGui::SameLine();
            }
            const RTSMatchState matchState = m_match->GetMatchState();
            const ImVec4 stateCol = matchState == RTSMatchState::Victory
                                        ? okCol
                                        : (matchState == RTSMatchState::Defeat ? errCol : accentCol);
            ImGui::Text("  |  TIME %.1fs  (Tick %llu)  |", m_match->GetMatchTime(),
                        static_cast<unsigned long long>(m_simulation ? m_simulation->GetTick() : 0));
            ImGui::SameLine();
            ImGui::TextColored(stateCol, "[%s]", MatchStateBadge(matchState));

            if (resources)
            {
                ImGui::TextColored(resources->FreeSupply() == 0 ? errCol : warnCol,
                                   "Free supply: %d  |  Next harvest: %.1f s", resources->FreeSupply(),
                                   RTSResourceSystem::GATHER_INTERVAL - m_resources->GetGatherTimer());
            }
            if (ImGui::SmallButton(m_showTacticalMap ? "Close tactical map" : "Tactical map & orders"))
            {
                m_showTacticalMap = !m_showTacticalMap;
            }
            if (!compact)
            {
                ImGui::SameLine();
            }
            ImGui::PushTextWrapPos();
            ImGui::TextDisabled("1 Workers | 2 Marines | 3 Tanks | M Waypoint | H Hold | S Stop | R Reset");
            if (m_showTacticalMap)
            {
                ImGui::TextDisabled("LMB Select (Shift+LMB Add) | RMB Move (Shift+RMB Queue)");
                ImGui::TextDisabled("Live stage meshes: %zu", GetLiveKitPropCount());
            }
            if (!m_lastOrderFeedback.empty())
            {
                ImGui::TextColored(warnCol, "Order > %s", m_lastOrderFeedback.c_str());
            }
            ImGui::PopTextWrapPos();
            ImGui::Separator();

            if (m_showTacticalMap && compact)
            {
                DrawBattlefield();
                DrawCommandSidebar();
            }
            else if (m_showTacticalMap &&
                     ImGui::BeginTable("##rts_command_layout", 2, ImGuiTableFlags_SizingStretchProp))
            {
                ImGui::TableSetupColumn("Battlefield", ImGuiTableColumnFlags_WidthStretch, 1.25f);
                ImGui::TableSetupColumn("CommandDeck", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableNextRow();

                ImGui::TableNextColumn();
                DrawBattlefield();

                ImGui::TableNextColumn();
                DrawCommandSidebar();

                ImGui::EndTable();
            }

            if (ImGui::CollapsingHeader("Subsystem Diagnostics"))
            {
                m_units->RenderDebugUI();
                m_buildings->RenderDebugUI();
                m_resources->RenderDebugUI();
                m_commands->RenderDebugUI();
                m_fog->RenderDebugUI();
                m_match->RenderDebugUI();
            }
        }
        ImGui::End();
#endif
    }

    void RTSDemoPresentation::DrawCommandSidebar()
    {
#ifdef SPARK_HAS_IMGUI
        using Spark::Ui::Sdk::UiRole;
        const ImVec4 accentCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Accent, Spark::Ui::Sdk::kFallbackWarning));
        const ImVec4 okCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess));
        const ImVec4 warnCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Warning, Spark::Ui::Sdk::kFallbackWarning));

        const auto continueRow = [](float width)
        {
            const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
            if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= right)
            {
                ImGui::SameLine();
            }
        };

        // --- Quick Control Groups ---
        ImGui::TextColored(accentCol, "CONTROL GROUPS");
        if (ImGui::SmallButton("[1] Workers"))
        {
            SelectUnitType(RTSUnitType::Worker);
        }
        continueRow(ImGui::CalcTextSize("[2] Marines").x + ImGui::GetStyle().FramePadding.x * 2.0f);
        if (ImGui::SmallButton("[2] Marines"))
        {
            SelectUnitType(RTSUnitType::Marine);
        }
        continueRow(ImGui::CalcTextSize("[3] Tanks").x + ImGui::GetStyle().FramePadding.x * 2.0f);
        if (ImGui::SmallButton("[3] Tanks"))
        {
            SelectUnitType(RTSUnitType::Tank);
        }
        continueRow(ImGui::CalcTextSize("All Army").x + ImGui::GetStyle().FramePadding.x * 2.0f);
        if (ImGui::SmallButton("All Army"))
        {
            SelectArmy();
        }

        ImGui::Separator();

        // --- Unit Selection Card ---
        const auto& selection = m_commands->GetSelection();
        ImGui::TextColored(accentCol, "UNIT SELECTION (%zu)", selection.size());
        if (selection.empty())
        {
            ImGui::TextDisabled("No units selected — click a friendly unit or group button.");
        }
        else if (selection.size() == 1)
        {
            if (const UnitData* u = m_units->GetUnit(selection.front()))
            {
                const float hpFrac = u->maxHealth > 0.0f ? std::clamp(u->health / u->maxHealth, 0.0f, 1.0f) : 0.0f;
                ImGui::Text("%s #%u  [%s]", UnitTypeName(u->type), u->unitId, UnitStateLabel(u->state));
                ImGui::TextDisabled("DMG %.0f  |  SPD %.1f  |  POS (%.0f, %.0f)", u->damage, u->moveSpeed, u->posX,
                                    u->posY);
                char hpBuf[40];
                std::snprintf(hpBuf, sizeof(hpBuf), "HP %.0f / %.0f", u->health, u->maxHealth);
                const ImVec2 hpBarSz(RtsPx(220.0f), RtsPx(15.0f));
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, okCol);
                ImGui::ProgressBar(hpFrac, hpBarSz, hpBuf);
                ImGui::PopStyleColor();
            }
        }
        else
        {
            uint32_t workers = 0, marines = 0, tanks = 0, others = 0;
            float totalHp = 0.0f, totalMaxHp = 0.0f;
            for (uint32_t id : selection)
            {
                const UnitData* u = m_units->GetUnit(id);
                if (!u)
                {
                    continue;
                }
                totalHp += std::max(0.0f, u->health);
                totalMaxHp += std::max(0.0f, u->maxHealth);
                if (u->type == RTSUnitType::Worker)
                {
                    ++workers;
                }
                else if (u->type == RTSUnitType::Marine)
                {
                    ++marines;
                }
                else if (u->type == RTSUnitType::Tank)
                {
                    ++tanks;
                }
                else
                {
                    ++others;
                }
            }
            ImGui::Text("Marines: %u  |  Tanks: %u  |  Workers: %u", marines, tanks, workers);
            if (others > 0)
            {
                ImGui::SameLine();
                ImGui::Text(" | Support: %u", others);
            }
            const float groupFrac = totalMaxHp > 0.0f ? std::clamp(totalHp / totalMaxHp, 0.0f, 1.0f) : 0.0f;
            char grpHp[48];
            std::snprintf(grpHp, sizeof(grpHp), "Squadron HP %.0f / %.0f", totalHp, totalMaxHp);
            const ImVec2 hpBarSz(RtsPx(220.0f), RtsPx(15.0f));
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, okCol);
            ImGui::ProgressBar(groupFrac, hpBarSz, grpHp);
            ImGui::PopStyleColor();
        }

        ImGui::Separator();

        // --- 3x3 Tactical Command Card ---
        ImGui::TextColored(accentCol, "COMMAND CARD");
        const float labelWidth = ImGui::CalcTextSize("Attack Center").x + ImGui::GetStyle().FramePadding.x * 2.0f;
        const ImVec2 cmdBtnSz(std::max(RtsPx(96.0f), labelWidth), std::max(RtsPx(26.0f), ImGui::GetFrameHeight()));
        if (ImGui::Button("Advance [M]", cmdBtnSz))
        {
            static constexpr std::array<std::array<float, 2>, 4> waypoints = {
                {{{42.0f, 32.0f}}, {{59.0f, 43.0f}}, {{70.0f, 60.0f}}, {{31.0f, 52.0f}}}};
            const auto& wp = waypoints[m_waypointIndex % waypoints.size()];
            MoveSelection(wp[0], wp[1]);
            ++m_waypointIndex;
        }
        continueRow(cmdBtnSz.x);
        if (ImGui::Button("Attack Center", cmdBtnSz))
        {
            AttackMoveSelection(DEMO_MAP_SIZE * 0.68f, DEMO_MAP_SIZE * 0.68f);
        }
        continueRow(cmdBtnSz.x);
        if (ImGui::Button("Hold [H]", cmdBtnSz))
        {
            HoldSelection();
        }

        if (ImGui::Button("Stop [S]", cmdBtnSz))
        {
            StopSelection();
        }
        continueRow(cmdBtnSz.x);
        if (ImGui::Button("+ Worker", cmdBtnSz))
        {
            TrainUnit(RTSUnitType::Worker);
        }
        continueRow(cmdBtnSz.x);
        if (ImGui::Button("+ Marine", cmdBtnSz))
        {
            TrainMarine();
        }

        if (ImGui::Button("+ Siege Tank", cmdBtnSz))
        {
            TrainUnit(RTSUnitType::Tank);
        }
        continueRow(cmdBtnSz.x);
        if (ImGui::Button("Rally Base", cmdBtnSz))
        {
            MoveSelection(18.0f, 18.0f);
        }
        continueRow(cmdBtnSz.x);
        if (ImGui::Button("Restart [R]", cmdBtnSz))
        {
            Reset();
            m_lastOrderFeedback = "Skirmish reset to opening positions";
        }

        ImGui::Separator();

        // --- Structure & Production Queue Feedback ---
        ImGui::TextColored(accentCol, "STRUCTURES & PRODUCTION");
        const auto playerBuildings = m_buildings->GetBuildingsByFaction(PLAYER_FACTION);
        for (uint32_t bId : playerBuildings)
        {
            const BuildingData* b = m_buildings->GetBuilding(bId);
            if (!b)
            {
                continue;
            }
            ImGui::PushID(static_cast<int>(bId));
            ImGui::Text("%s #%u (HP %.0f/%.0f)", BuildingTypeName(b->type), b->buildingId, b->health, b->maxHealth);
            const ImVec2 prodBarSz(RtsPx(230.0f), RtsPx(14.0f));
            if (!b->constructionComplete)
            {
                char buildTxt[48];
                std::snprintf(buildTxt, sizeof(buildTxt), "Constructing %d%%",
                              static_cast<int>(b->constructionProgress * 100.0f));
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, warnCol);
                ImGui::ProgressBar(std::clamp(b->constructionProgress, 0.0f, 1.0f), prodBarSz, buildTxt);
                ImGui::PopStyleColor();
            }
            else if (!b->productionQueue.empty())
            {
                const ProductionEntry& front = b->productionQueue.front();
                const float frac = front.totalTime > 0.0f
                                       ? std::clamp(1.0f - front.timeRemaining / front.totalTime, 0.0f, 1.0f)
                                       : 1.0f;
                char prodTxt[64];
                std::snprintf(prodTxt, sizeof(prodTxt), "%s %.1fs (Queue %zu)", UnitTypeName(front.unitType),
                              std::max(0.0f, front.timeRemaining), b->productionQueue.size());
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, okCol);
                ImGui::ProgressBar(frac, prodBarSz, prodTxt);
                ImGui::PopStyleColor();
            }
            else
            {
                ImGui::TextDisabled("  Production idle");
            }
            ImGui::PopID();
        }
#endif
    }

    void RTSDemoPresentation::DrawBattlefield()
    {
#ifdef SPARK_HAS_IMGUI
        const ImVec2 available = ImGui::GetContentRegionAvail();
        const float minExtent = std::min(RtsPx(280.0f), std::max(1.0f, available.x));
        const float maxExtent = RtsPx(540.0f);
        const float extent = std::clamp(std::min(available.x, available.y), minExtent, maxExtent);
        const ImVec2 canvasSize(extent, extent);
        const ImVec2 canvasPos = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##rts_battlefield", canvasSize,
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const ImVec2 canvasEnd(canvasPos.x + extent, canvasPos.y + extent);
        drawList->AddRectFilled(canvasPos, canvasEnd, PackRtsCol(17, 25, 31), RtsPx(5.0f));
        drawList->PushClipRect(canvasPos, canvasEnd, true);

        const auto toScreen = [&](float x, float y)
        {
            return ImVec2(canvasPos.x + x / static_cast<float>(DEMO_MAP_SIZE) * extent,
                          canvasPos.y + (1.0f - y / static_cast<float>(DEMO_MAP_SIZE)) * extent);
        };
        const auto toWorld = [&](const ImVec2& point)
        {
            return std::array<float, 2>{std::clamp((point.x - canvasPos.x) / extent * DEMO_MAP_SIZE, 0.0f,
                                                   static_cast<float>(DEMO_MAP_SIZE - 1)),
                                        std::clamp((1.0f - (point.y - canvasPos.y) / extent) * DEMO_MAP_SIZE, 0.0f,
                                                   static_cast<float>(DEMO_MAP_SIZE - 1))};
        };
        for (int grid = 0; grid <= DEMO_MAP_SIZE; grid += 8)
        {
            const ImVec2 vertical = toScreen(static_cast<float>(grid), 0.0f);
            const ImVec2 horizontal = toScreen(0.0f, static_cast<float>(grid));
            drawList->AddLine(ImVec2(vertical.x, canvasPos.y), ImVec2(vertical.x, canvasEnd.y),
                              PackRtsCol(70, 91, 100, 65));
            drawList->AddLine(canvasPos.x == vertical.x ? canvasPos : ImVec2(canvasPos.x, horizontal.y),
                              ImVec2(canvasEnd.x, horizontal.y), PackRtsCol(70, 91, 100, 65));
        }
        for (const auto& [nodeId, node] : m_resources->GetNodes())
        {
            (void)nodeId;
            if (!m_fog->IsExplored(PLAYER_FACTION, node.posX, node.posY))
            {
                continue;
            }
            const ImVec2 center = toScreen(node.posX, node.posY);
            const ImU32 color =
                node.type == RTSResourceType::Minerals ? PackRtsCol(79, 218, 255) : PackRtsCol(87, 235, 143);
            const float d = RtsPx(6.0f);
            drawList->AddQuadFilled(ImVec2(center.x, center.y - d), ImVec2(center.x + d, center.y),
                                    ImVec2(center.x, center.y + d), ImVec2(center.x - d, center.y), color);
        }

        const auto& selection = m_commands->GetSelection();
        for (int factionIndex = 0; factionIndex < static_cast<int>(RTSFaction::Count); ++factionIndex)
        {
            const auto faction = static_cast<RTSFaction>(factionIndex);
            for (uint32_t buildingId : m_buildings->GetBuildingsByFaction(faction))
            {
                const BuildingData* building = m_buildings->GetBuilding(buildingId);
                if (!building ||
                    (faction != PLAYER_FACTION && !m_fog->IsVisible(PLAYER_FACTION, building->posX, building->posY)))
                {
                    continue;
                }
                const ImVec2 center = toScreen(building->posX, building->posY);
                const float half = RtsPx(8.0f);
                drawList->AddRectFilled(ImVec2(center.x - half, center.y - half),
                                        ImVec2(center.x + half, center.y + half), GetFactionColor(faction),
                                        RtsPx(2.0f));
                drawList->AddRect(ImVec2(center.x - half - 1.0f, center.y - half - 1.0f),
                                  ImVec2(center.x + half + 1.0f, center.y + half + 1.0f),
                                  PackRtsCol(230, 240, 245, 210), RtsPx(2.0f));

                // Structure HP / production pip above building
                const float hpFrac =
                    building->maxHealth > 0.0f ? std::clamp(building->health / building->maxHealth, 0.0f, 1.0f) : 0.0f;
                drawList->AddRectFilled(ImVec2(center.x - half, center.y - half - RtsPx(5.0f)),
                                        ImVec2(center.x - half + (2.0f * half) * hpFrac, center.y - half - RtsPx(2.0f)),
                                        PackRtsCol(95, 235, 130));
            }
            for (uint32_t unitId : m_units->GetUnitsByFaction(faction))
            {
                const UnitData* unit = m_units->GetUnit(unitId);
                if (!unit || (faction != PLAYER_FACTION && !m_fog->IsVisible(PLAYER_FACTION, unit->posX, unit->posY)))
                {
                    continue;
                }
                const ImVec2 center = toScreen(unit->posX, unit->posY);
                const float radius = RtsPx(unit->type == RTSUnitType::Tank ? 6.0f : 4.5f);
                const bool isSelected = std::ranges::find(selection, unitId) != selection.end();

                if (isSelected && faction == PLAYER_FACTION)
                {
                    if (const UnitCommand* cmd = m_commands->GetCurrentCommand(unitId))
                    {
                        if (cmd->type == RTSCommandType::Move || cmd->type == RTSCommandType::Attack ||
                            cmd->type == RTSCommandType::Patrol)
                        {
                            const ImVec2 dst = toScreen(cmd->targetX, cmd->targetY);
                            const ImU32 lineCol = cmd->type == RTSCommandType::Attack ? PackRtsCol(255, 110, 95, 175)
                                                                                      : PackRtsCol(120, 235, 160, 165);
                            drawList->AddLine(center, dst, lineCol, RtsPx(1.5f));
                            drawList->AddCircle(dst, RtsPx(3.5f), lineCol, 10);
                        }
                    }
                }

                drawList->AddCircleFilled(center, radius, GetFactionColor(faction), 12);
                if (isSelected)
                {
                    drawList->AddCircle(center, radius + RtsPx(3.0f), PackRtsCol(255, 244, 126), 16, RtsPx(2.0f));
                }
            }
        }
        constexpr int fogStep = 8;
        for (int y = 0; y < DEMO_MAP_SIZE; y += fogStep)
        {
            for (int x = 0; x < DEMO_MAP_SIZE; x += fogStep)
            {
                const RTSVisibility visibility =
                    m_fog->GetVisibilityAtPosition(PLAYER_FACTION, x + fogStep * 0.5f, y + fogStep * 0.5f);
                if (visibility == RTSVisibility::Visible)
                {
                    continue;
                }
                const ImVec2 topLeft = toScreen(static_cast<float>(x), static_cast<float>(y + fogStep));
                const ImVec2 bottomRight = toScreen(static_cast<float>(x + fogStep), static_cast<float>(y));
                drawList->AddRectFilled(topLeft, bottomRight,
                                        visibility == RTSVisibility::Fog ? PackRtsCol(6, 9, 12, 125)
                                                                         : PackRtsCol(2, 4, 7, 225));
            }
        }
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            const auto world = toWorld(ImGui::GetMousePos());
            uint32_t nearestUnit = 0;
            float nearestDistance = 3.5f;
            for (uint32_t unitId : m_units->GetUnitsByFaction(PLAYER_FACTION))
            {
                const UnitData* unit = m_units->GetUnit(unitId);
                if (!unit)
                {
                    continue;
                }
                const float distance = std::hypot(unit->posX - world[0], unit->posY - world[1]);
                if (distance < nearestDistance)
                {
                    nearestDistance = distance;
                    nearestUnit = unitId;
                }
            }
            if (nearestUnit != 0)
            {
                if (ImGui::GetIO().KeyShift)
                {
                    m_commands->AddToSelection(nearestUnit);
                }
                else
                {
                    m_commands->Select(nearestUnit);
                }
            }
            else if (!ImGui::GetIO().KeyShift)
            {
                m_commands->DeselectAll();
            }
        }
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
        {
            const auto world = toWorld(ImGui::GetMousePos());
            if (ImGui::GetIO().KeyCtrl)
            {
                AttackMoveSelection(world[0], world[1], ImGui::GetIO().KeyShift);
            }
            else
            {
                MoveSelection(world[0], world[1], ImGui::GetIO().KeyShift);
            }
        }
        drawList->PopClipRect();
#endif
    }

} // namespace RTS
