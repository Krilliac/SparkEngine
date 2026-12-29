/**
 * @file RTSDemoPresentation.cpp
 * @brief Playable RTS showcase setup, controls, fog updates, and battlefield UI
 */

#include "RTSDemoPresentation.h"

#include "Building/RTSBuildingSystem.h"
#include "Command/RTSCommandSystem.h"
#include "Engine/ECS/Components.h"
#include "FogOfWar/RTSFogOfWarSystem.h"
#include "Input/InputManager.h"
#include "Match/RTSMatchSystem.h"
#include "Resource/RTSResourceSystem.h"
#include "Simulation/RTSSkirmishSimulation.h"
#include "Unit/RTSUnitSystem.h"
#include "Spark/ModuleLog.h"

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
        };

        struct KitPlacement
        {
            const char* meshPath;
            float gridX;
            float gridY;
            float yawDegrees;
        };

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
        return true;
    }

    bool RTSDemoPresentation::IsPressed(int key, bool& heldState) const
    {
        InputManager* input = m_context ? m_context->GetInput() : nullptr;
        const bool isDown = input && input->IsKeyDown(key);
        const bool pressed = isDown && !heldState;
        heldState = isDown;
        return pressed;
    }

    void RTSDemoPresentation::UpdateInput()
    {
        if (IsPressed('1', m_workerHeld))
            SelectUnitType(RTSUnitType::Worker);
        if (IsPressed('2', m_marineHeld))
            SelectUnitType(RTSUnitType::Marine);
        if (IsPressed('3', m_tankHeld))
            SelectUnitType(RTSUnitType::Tank);
        if (IsPressed('H', m_holdHeld))
            HoldSelection();
        if (IsPressed('S', m_stopHeld))
            StopSelection();
        if (IsPressed('R', m_restartHeld))
            Reset();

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
            m_commands->SelectAllOfType(type, PLAYER_FACTION);
    }

    void RTSDemoPresentation::SelectArmy()
    {
        if (!m_units || !m_commands)
            return;
        m_commands->DeselectAll();
        for (uint32_t unitId : m_units->GetUnitsByFaction(PLAYER_FACTION))
        {
            const UnitData* unit = m_units->GetUnit(unitId);
            if (unit && unit->type != RTSUnitType::Worker)
                m_commands->AddToSelection(unitId);
        }
    }

    bool RTSDemoPresentation::MoveSelection(float x, float y, bool queued)
    {
        if (!m_commands || !std::isfinite(x) || !std::isfinite(y))
            return false;
        x = std::clamp(x, 0.0f, static_cast<float>(DEMO_MAP_SIZE - 1));
        y = std::clamp(y, 0.0f, static_cast<float>(DEMO_MAP_SIZE - 1));
        const auto selection = m_commands->GetSelection();
        if (selection.empty())
            return false;
        const UnitCommand command{RTSCommandType::Move, x, y, 0};
        for (uint32_t unitId : selection)
        {
            if (queued)
                m_commands->QueueCommand(unitId, command);
            else
                m_commands->IssueCommand(unitId, command);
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
            return false;
        x = std::clamp(x, 0.0f, static_cast<float>(DEMO_MAP_SIZE - 1));
        y = std::clamp(y, 0.0f, static_cast<float>(DEMO_MAP_SIZE - 1));
        const auto selection = m_commands->GetSelection();
        if (selection.empty())
            return false;
        const UnitCommand command{RTSCommandType::Attack, x, y, 0};
        for (uint32_t unitId : selection)
        {
            if (queued)
                m_commands->QueueCommand(unitId, command);
            else
                m_commands->IssueCommand(unitId, command);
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
            return false;
        m_commands->IssueCommandToSelection({RTSCommandType::Hold, 0.0f, 0.0f, 0});
        m_lastOrderFeedback = "Hold Position issued";
        return true;
    }

    bool RTSDemoPresentation::StopSelection()
    {
        if (!m_commands || m_commands->GetSelection().empty())
            return false;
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
            return false;
        const RTSBuildingType desiredProducer =
            (unitType == RTSUnitType::Worker)
                ? RTSBuildingType::CommandCenter
                : (unitType == RTSUnitType::Tank ? RTSBuildingType::Factory : RTSBuildingType::Barracks);
        for (uint32_t buildingId : m_buildings->GetBuildingsByFaction(PLAYER_FACTION))
        {
            const BuildingData* building = m_buildings->GetBuilding(buildingId);
            if (!building || !building->constructionComplete)
                continue;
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

    void RTSDemoPresentation::SyncKitProps()
    {
        World* world = m_context ? m_context->GetWorld() : nullptr;
        if (!world || !m_units || !m_buildings || !m_resources || !m_commands)
            return;

        // The player's structures carry the Azure (faction 1) kit, every opponent the Crimson (faction 2) variants.
        std::map<std::pair<uint8_t, uint32_t>, KitPlacement> wanted;
        for (const RTSFaction faction : {RTSFaction::Human, RTSFaction::Sentinel, RTSFaction::Swarm})
        {
            const bool player = faction == PLAYER_FACTION;
            for (uint32_t buildingId : m_buildings->GetBuildingsByFaction(faction))
            {
                const BuildingData* building = m_buildings->GetBuilding(buildingId);
                if (!building)
                    continue;
                // Fronts (+Z) face the map centre: bases in the south half look north, the others south.
                const float yaw = building->posY < DEMO_MAP_SIZE / 2.0f ? 0.0f : 180.0f;
                if (building->type == RTSBuildingType::CommandCenter)
                {
                    wanted[{KIT_STRUCTURE, buildingId}] = {player ? "Assets/Models/RTS/Kit/command_center.obj"
                                                                  : "Assets/Models/RTS/Kit/command_center_crimson.obj",
                                                           building->posX, building->posY, yaw};
                }
                else if (building->type == RTSBuildingType::Barracks)
                {
                    wanted[{KIT_STRUCTURE, buildingId}] = {player ? "Assets/Models/RTS/Kit/barracks.obj"
                                                                  : "Assets/Models/RTS/Kit/barracks_crimson.obj",
                                                           building->posX, building->posY, yaw};
                    // The rally flag marks the cell where RTSBuildingSystem spawns finished units (pos + 2).
                    wanted[{KIT_RALLY_FLAG, buildingId}] = {player ? "Assets/Models/RTS/Kit/rally_flag.obj"
                                                                   : "Assets/Models/RTS/Kit/rally_flag_crimson.obj",
                                                            building->posX + 2.0f, building->posY + 2.0f, yaw};
                }
            }
        }
        for (const auto& [nodeId, node] : m_resources->GetNodes())
        {
            if (node.remaining > 0)
                wanted[{KIT_RESOURCE_NODE, nodeId}] = {"Assets/Models/RTS/Kit/resource_node.obj", node.posX, node.posY,
                                                       0.0f};
        }
        for (uint32_t unitId : m_commands->GetSelection())
        {
            if (const UnitData* unit = m_units->GetUnit(unitId))
                wanted[{KIT_SELECTION_MARKER, unitId}] = {"Assets/Models/RTS/Kit/unit_marker.obj", unit->posX,
                                                          unit->posY, 0.0f};
        }

        // Drop props whose structure, node or selection is gone, then create or move the rest.
        size_t landmarksChanged = 0; // structures, flags and nodes (selection markers churn with every click)
        for (auto it = m_kitProps.begin(); it != m_kitProps.end();)
        {
            if (wanted.contains(it->first))
            {
                ++it;
                continue;
            }
            const auto entity = static_cast<EntityID>(it->second);
            if (world->GetRegistry().valid(entity))
                world->DestroyEntity(entity);
            landmarksChanged += it->first.first != KIT_SELECTION_MARKER;
            it = m_kitProps.erase(it);
        }
        for (const auto& [key, placement] : wanted)
        {
            auto [it, inserted] = m_kitProps.try_emplace(key, 0u);
            auto entity = static_cast<EntityID>(it->second);
            if (inserted || !world->GetRegistry().valid(entity))
            {
                entity = world->CreateEntity("RTS_KitProp");
                world->AddComponent<Transform>(entity);
                world->AddComponent<MeshRenderer>(entity);
                it->second = static_cast<uint32_t>(entity);
                landmarksChanged += key.first != KIT_SELECTION_MARKER;
            }
            Transform* transform = world->GetComponent<Transform>(entity);
            MeshRenderer* renderer = world->GetComponent<MeshRenderer>(entity);
            if (!transform || !renderer)
                continue;
            const DirectX::XMFLOAT3 position{placement.gridX * METERS_PER_CELL, 0.0f,
                                             placement.gridY * METERS_PER_CELL};
            if (renderer->meshPath != placement.meshPath || transform->position.x != position.x ||
                transform->position.z != position.z || transform->rotation.y != placement.yawDegrees)
            {
                transform->position = position;
                transform->rotation = {0.0f, placement.yawDegrees, 0.0f};
                renderer->meshPath = placement.meshPath;
                renderer->worldMatrixDirty = true;
            }
        }
        if (landmarksChanged > 0)
        {
            Spark::ModuleLog::Info(m_context, "[RTS] Kit: {} props staged from Assets/Models/RTS/Kit",
                                   m_kitProps.size());
        }
    }

    void RTSDemoPresentation::RemoveKitProps()
    {
        World* world = m_context ? m_context->GetWorld() : nullptr;
        if (world)
        {
            for (const auto& [key, entityId] : m_kitProps)
            {
                const auto entity = static_cast<EntityID>(entityId);
                if (world->GetRegistry().valid(entity))
                    world->DestroyEntity(entity);
            }
        }
        m_kitProps.clear();
    }

    void RTSDemoPresentation::RenderUI()
    {
#ifdef SPARK_HAS_IMGUI
        if (!m_units || !m_buildings || !m_resources || !m_commands || !m_fog || !m_match)
            return;

        using Spark::Ui::Sdk::UiRole;
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        if (vp)
        {
            ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + RtsPx(16.0f), vp->WorkPos.y + RtsPx(16.0f)),
                                    ImGuiCond_FirstUseEver);
            const ImVec2 initSz(RtsPx(820.0f), RtsPx(590.0f));
            ImGui::SetNextWindowSize(initSz, ImGuiCond_FirstUseEver);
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
            const auto* resources = m_resources->GetPlayerResources(PLAYER_FACTION);
            if (resources)
            {
                const bool supplyBlocked = resources->FreeSupply() == 0;
                ImGui::TextColored(mineralCol, "MINERALS %d", resources->minerals);
                ImGui::SameLine();
                ImGui::TextColored(gasCol, "  |  VESPENE %d", resources->gas);
                ImGui::SameLine();
                ImGui::TextColored(supplyBlocked ? errCol : okCol, "  |  SUPPLY %d / %d%s", resources->currentSupply,
                                   resources->maxSupply, supplyBlocked ? " [CAPPED]" : "");
            }
            ImGui::SameLine();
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
            ImGui::TextDisabled("LMB Select (Shift+LMB Add) | RMB Move (Shift+RMB Queue) | 1 Workers | 2 Marines | 3 "
                                "Tanks | M Waypoint | H Hold | S Stop | R Reset");
            if (!m_lastOrderFeedback.empty())
            {
                ImGui::TextColored(warnCol, "Order > %s", m_lastOrderFeedback.c_str());
            }
            ImGui::Separator();

            if (ImGui::BeginTable("##rts_command_layout", 2, ImGuiTableFlags_SizingStretchProp))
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

        // --- Quick Control Groups ---
        ImGui::TextColored(accentCol, "CONTROL GROUPS");
        if (ImGui::SmallButton("[1] Workers"))
            SelectUnitType(RTSUnitType::Worker);
        ImGui::SameLine();
        if (ImGui::SmallButton("[2] Marines"))
            SelectUnitType(RTSUnitType::Marine);
        ImGui::SameLine();
        if (ImGui::SmallButton("[3] Tanks"))
            SelectUnitType(RTSUnitType::Tank);
        ImGui::SameLine();
        if (ImGui::SmallButton("All Army"))
            SelectArmy();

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
                    continue;
                totalHp += std::max(0.0f, u->health);
                totalMaxHp += std::max(0.0f, u->maxHealth);
                if (u->type == RTSUnitType::Worker)
                    ++workers;
                else if (u->type == RTSUnitType::Marine)
                    ++marines;
                else if (u->type == RTSUnitType::Tank)
                    ++tanks;
                else
                    ++others;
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
        const ImVec2 cmdBtnSz(RtsPx(96.0f), RtsPx(26.0f));
        if (ImGui::Button("Advance [M]", cmdBtnSz))
        {
            static constexpr std::array<std::array<float, 2>, 4> waypoints = {
                {{{42.0f, 32.0f}}, {{59.0f, 43.0f}}, {{70.0f, 60.0f}}, {{31.0f, 52.0f}}}};
            const auto& wp = waypoints[m_waypointIndex % waypoints.size()];
            MoveSelection(wp[0], wp[1]);
            ++m_waypointIndex;
        }
        ImGui::SameLine();
        if (ImGui::Button("Attack Center", cmdBtnSz))
        {
            AttackMoveSelection(DEMO_MAP_SIZE * 0.68f, DEMO_MAP_SIZE * 0.68f);
        }
        ImGui::SameLine();
        if (ImGui::Button("Hold [H]", cmdBtnSz))
        {
            HoldSelection();
        }

        if (ImGui::Button("Stop [S]", cmdBtnSz))
        {
            StopSelection();
        }
        ImGui::SameLine();
        if (ImGui::Button("+ Worker", cmdBtnSz))
        {
            TrainUnit(RTSUnitType::Worker);
        }
        ImGui::SameLine();
        if (ImGui::Button("+ Marine", cmdBtnSz))
        {
            TrainMarine();
        }

        if (ImGui::Button("+ Siege Tank", cmdBtnSz))
        {
            TrainUnit(RTSUnitType::Tank);
        }
        ImGui::SameLine();
        if (ImGui::Button("Rally Base", cmdBtnSz))
        {
            MoveSelection(18.0f, 18.0f);
        }
        ImGui::SameLine();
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
                continue;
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
        const float minExtent = RtsPx(280.0f);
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
                continue;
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
                    continue;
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
                    continue;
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
                    continue;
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
                    continue;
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
                    m_commands->AddToSelection(nearestUnit);
                else
                    m_commands->Select(nearestUnit);
            }
            else if (!ImGui::GetIO().KeyShift)
                m_commands->DeselectAll();
        }
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
        {
            const auto world = toWorld(ImGui::GetMousePos());
            if (ImGui::GetIO().KeyCtrl)
                AttackMoveSelection(world[0], world[1], ImGui::GetIO().KeyShift);
            else
                MoveSelection(world[0], world[1], ImGui::GetIO().KeyShift);
        }
        drawList->PopClipRect();
#endif
    }

} // namespace RTS
