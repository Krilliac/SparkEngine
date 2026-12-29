/**
 * @file Main.cpp
 * @brief SparkGameOpenWorld DLL - IModule implementation and exports
 *
 * Implements the SparkGameOpenWorldModule class and exports the CreateModule/
 * DestroyModule factory functions for the engine's ModuleManager.
 */

#include "SparkGameOpenWorld.h"
#include "OWEngineSystems.h"
#include "World/OWWorldSetup.h"
#include "Player/OWPlayerController.h"
#include "Player/OWPlayerSystem.h"
#include "Exploration/OWExplorationSystem.h"
#include "Wildlife/OWWildlifeSystem.h"
#include "Settlement/OWSettlementSystem.h"
#include "Gathering/OWGatheringSystem.h"
#include "Events/OWDynamicEventSystem.h"
#include <Spark/ModuleLog.h>
#include <Spark/IConsole.h>
#include "Engine/ECS/Components.h"
#include "Engine/ECS/Components/GameplayComponents.h"
#include "Engine/ECS/Components/AIComponents.h"

#include <Spark/IStateValidation.h>
#include <Spark/ModuleDllMain.h>

#ifdef SPARK_HAS_IMGUI
#include <Spark/UiTheme.h>
#include <imgui.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string_view>
#include <utility>

// =============================================================================
// Module exports
// =============================================================================

SPARK_IMPLEMENT_MODULE(SparkGameOpenWorldModule)

// =============================================================================
// SparkGameOpenWorldModule implementation
// =============================================================================

SparkGameOpenWorldModule::SparkGameOpenWorldModule() = default;

SparkGameOpenWorldModule::~SparkGameOpenWorldModule()
{
    OnUnload();
}

Spark::ModuleInfo SparkGameOpenWorldModule::GetModuleInfo() const
{
    Spark::ModuleInfo info{};
    info.name = "Spark Open World - Exploration Showcase";
    info.version = "1.0.0";
    info.sdkVersion = SPARK_SDK_VERSION;
    info.loadOrder = 1008;
    return info;
}

bool SparkGameOpenWorldModule::OnLoad(Spark::IEngineContext* context)
{
    if (!context)
        return false;

    m_context = context;

    Spark::ModuleLog::Info(m_context, "[OpenWorld] Loading Spark Open World module...");
    Spark::ModuleLog::Info(m_context, "Open World module loading - initializing 8 subsystems");

    // 1. World setup (regions, roads, streaming, origin rebasing)
    m_worldSetup = std::make_unique<OpenWorld::OWWorldSetup>();
    if (!m_worldSetup->Initialize(context))
    {
        Spark::ModuleLog::Error(m_context, "[OpenWorld] Failed to initialize world setup");
        OnUnload();
        return false;
    }

    // 2. Player system (survival, stamina, fast travel, compass)
    m_playerSystem = std::make_unique<OpenWorld::OWPlayerSystem>();
    if (!m_playerSystem->Initialize(context))
    {
        Spark::ModuleLog::Error(m_context, "[OpenWorld] Failed to initialize player system");
        OnUnload();
        return false;
    }

    // 3. Exploration system (POIs, discovery, map fog)
    m_explorationSystem = std::make_unique<OpenWorld::OWExplorationSystem>();
    if (!m_explorationSystem->Initialize(context))
    {
        Spark::ModuleLog::Error(m_context, "[OpenWorld] Failed to initialize exploration system");
        OnUnload();
        return false;
    }
    m_explorationSystem->SetDiscoveryCallback(
        [this](const OpenWorld::PointOfInterest& poi)
        {
            if (poi.type != OpenWorld::POIType::FastTravel || !m_playerSystem)
                return;
            m_playerSystem->UnlockFastTravel({poi.poiId, poi.name, poi.x, poi.y, poi.z, poi.regionId});
        });

    // 4. Wildlife system (species, herds, predator-prey, taming)
    m_wildlifeSystem = std::make_unique<OpenWorld::OWWildlifeSystem>();
    if (!m_wildlifeSystem->Initialize(context))
    {
        Spark::ModuleLog::Error(m_context, "[OpenWorld] Failed to initialize wildlife system");
        OnUnload();
        return false;
    }

    // 5. Settlement system (NPC villages, player camps)
    m_settlementSystem = std::make_unique<OpenWorld::OWSettlementSystem>();
    if (!m_settlementSystem->Initialize(context))
    {
        Spark::ModuleLog::Error(m_context, "[OpenWorld] Failed to initialize settlement system");
        OnUnload();
        return false;
    }

    // 6. Gathering system (resource nodes, harvesting, crafting)
    m_gatheringSystem = std::make_unique<OpenWorld::OWGatheringSystem>();
    if (!m_gatheringSystem->Initialize(context))
    {
        Spark::ModuleLog::Error(m_context, "[OpenWorld] Failed to initialize gathering system");
        OnUnload();
        return false;
    }

    // 7. Dynamic event system (world events, random encounters)
    m_eventSystem = std::make_unique<OpenWorld::OWDynamicEventSystem>();
    if (!m_eventSystem->Initialize(context))
    {
        Spark::ModuleLog::Error(m_context, "[OpenWorld] Failed to initialize dynamic event system");
        OnUnload();
        return false;
    }

    // 8. Engine systems integration (save, AI, cinematic, weather, music, events)
    m_engineSystems = std::make_unique<OpenWorld::OWEngineSystems>();
    m_engineSystems->BindGameState(*m_playerSystem, *m_explorationSystem, *m_gatheringSystem, *m_settlementSystem,
                                   *m_wildlifeSystem, *m_eventSystem);
    if (!m_engineSystems->Initialize(context))
    {
        Spark::ModuleLog::Warn(m_context, "[OpenWorld] Engine systems integration partially failed (non-fatal)");
    }

    // Player input drives movement across the regions and interaction with nodes, events and settlements.
    m_playerController = std::make_unique<OpenWorld::OWPlayerController>();
    m_playerController->Initialize(context, *m_playerSystem, *m_worldSetup, *m_gatheringSystem, *m_eventSystem,
                                   *m_settlementSystem);

    // Register OpenWorld-specific state validation rules
    Spark::IStateValidation* stateRules = m_context->GetStateValidation();
    const bool stateRulesRegistered =
        stateRules != nullptr &&
        stateRules->AddRule(
            "OpenWorld.DeadWildlife", "OpenWorld", Spark::StateViolationSeverity::Warning,
            [](World& w, std::vector<Spark::StateViolation>& out)
            {
                for (auto entity : w.GetEntitiesWith<HealthComponent, AIComponent>())
                {
                    auto* h = w.GetComponent<HealthComponent>(entity);
                    auto* ai = w.GetComponent<AIComponent>(entity);
                    if (h && ai && h->isDead &&
                        (ai->state == AIComponent::State::Patrolling || ai->state == AIComponent::State::Alert))
                    {
                        out.push_back({"OpenWorld.DeadWildlife", static_cast<uint32_t>(entity),
                                       "Dead wildlife AI still patrolling/alert",
                                       Spark::StateViolationSeverity::Warning});
                    }
                }
            }) &&
        stateRules->AddRule("OpenWorld.MaxHealthZero", "OpenWorld", Spark::StateViolationSeverity::Error,
                            [](World& w, std::vector<Spark::StateViolation>& out)
                            {
                                for (auto entity : w.GetEntitiesWith<HealthComponent>())
                                {
                                    auto* h = w.GetComponent<HealthComponent>(entity);
                                    if (h && h->maxHealth <= 0.0f)
                                    {
                                        out.push_back({"OpenWorld.MaxHealthZero", static_cast<uint32_t>(entity),
                                                       "maxHealth=" + std::to_string(h->maxHealth) + " is not positive",
                                                       Spark::StateViolationSeverity::Error});
                                    }
                                }
                            });
    if (!stateRulesRegistered)
    {
        Spark::ModuleLog::Warn(m_context, "[OpenWorld] Host refused the OpenWorld state-validation rules");
    }

    m_initialized = true;
    RegisterConsoleCommands();
    Spark::ModuleLog::Info(m_context, "Open World module loaded successfully - 8 subsystems active");
    Spark::ModuleLog::Info(m_context, "[OpenWorld] Module loaded successfully (8 subsystems)");
    Spark::ModuleLog::Info(m_context, "{}",
                           "[OpenWorld] Regions: " + std::to_string(m_worldSetup->GetRegionCount()) +
                               " | POIs: " + std::to_string(m_explorationSystem->GetPOICount()) +
                               " | Species: " + std::to_string(m_wildlifeSystem->GetSpeciesCount()) +
                               " | Settlements: " + std::to_string(m_settlementSystem->GetSettlementCount()) +
                               " | Nodes: " + std::to_string(m_gatheringSystem->GetNodeCount()) +
                               " | Recipes: " + std::to_string(m_gatheringSystem->GetRecipeCount()) +
                               " | Events: " + std::to_string(m_eventSystem->GetTemplateCount()));
    return true;
}

void SparkGameOpenWorldModule::OnUnload()
{
    if (!m_initialized && !m_context && !m_worldSetup && !m_playerSystem && !m_explorationSystem && !m_wildlifeSystem &&
        !m_settlementSystem && !m_gatheringSystem && !m_eventSystem && !m_engineSystems && !m_playerController)
    {
        return;
    }

    if (auto* console = m_context ? m_context->GetConsole() : nullptr)
    {
        for (const auto& command : m_registeredConsoleCommands)
        {
            console->UnregisterCommand(command);
        }
    }
    m_registeredConsoleCommands.clear();

    // Validation callbacks are std::functions implemented in this DLL. Drop
    // them before the module image is unmapped during hot unload/reload.
    if (Spark::IStateValidation* stateRules = m_context ? m_context->GetStateValidation() : nullptr)
    {
        stateRules->RemoveRulesByCategory("OpenWorld");
    }

    Spark::ModuleLog::Info(m_context, "[OpenWorld] Unloading Spark Open World module...");
    Spark::ModuleLog::Info(m_context, "Open World module shutting down");

    // Shutdown in reverse initialization order; the controller references the systems below.
    m_playerController.reset();
    if (m_engineSystems)
    {
        m_engineSystems->Shutdown();
        m_engineSystems.reset();
    }
    if (m_eventSystem)
    {
        m_eventSystem->Shutdown();
        m_eventSystem.reset();
    }
    if (m_gatheringSystem)
    {
        m_gatheringSystem->Shutdown();
        m_gatheringSystem.reset();
    }
    if (m_settlementSystem)
    {
        m_settlementSystem->Shutdown();
        m_settlementSystem.reset();
    }
    if (m_wildlifeSystem)
    {
        m_wildlifeSystem->Shutdown();
        m_wildlifeSystem.reset();
    }
    if (m_explorationSystem)
    {
        m_explorationSystem->Shutdown();
        m_explorationSystem.reset();
    }
    if (m_playerSystem)
    {
        m_playerSystem->Shutdown();
        m_playerSystem.reset();
    }
    if (m_worldSetup)
    {
        m_worldSetup->Shutdown();
        m_worldSetup.reset();
    }

    Spark::ModuleLog::Info(m_context, "Open World module unloaded");
    Spark::ModuleLog::Info(m_context, "[OpenWorld] Module unloaded");
    m_initialized = false;
    m_context = nullptr;
}

void SparkGameOpenWorldModule::OnUpdate(float deltaTime)
{
    if (!m_initialized || m_paused || !std::isfinite(deltaTime) || deltaTime <= 0.0f)
        return;

    m_playerController->Update(deltaTime);
    m_worldSetup->Update(deltaTime);
    m_playerSystem->Update(deltaTime);
    const auto& position = m_playerSystem->GetWorldState();
    const OpenWorld::BiomeRegion* region =
        m_worldSetup->GetRegionAtPosition(position.posX, position.posY, position.posZ);
    m_playerSystem->SetCurrentRegion(region ? region->regionId : 0);
    const auto& playerState = m_playerSystem->GetWorldState();
    m_explorationSystem->Update(deltaTime, playerState.posX, playerState.posY, playerState.posZ);
    m_wildlifeSystem->Update(deltaTime, playerState.posX, playerState.posZ, playerState.currentRegionId);
    m_settlementSystem->Update(deltaTime);
    m_gatheringSystem->Update(deltaTime);
    m_eventSystem->Update(deltaTime, playerState.posX, playerState.posZ, playerState.currentRegionId);
    m_engineSystems->Update(deltaTime);
}

void SparkGameOpenWorldModule::OnFixedUpdate(float fixedDeltaTime)
{
    if (!m_initialized || m_paused || !std::isfinite(fixedDeltaTime) || fixedDeltaTime <= 0.0f)
        return;

    m_playerController->FixedUpdate(fixedDeltaTime);
    m_playerSystem->FixedUpdate(fixedDeltaTime);
}

void SparkGameOpenWorldModule::OnRender()
{
    if (!m_initialized)
        return;
}

void SparkGameOpenWorldModule::OnResize(int width, int height)
{
    (void)width;
    (void)height;
}

void SparkGameOpenWorldModule::OnPause()
{
    m_paused = true;
}

void SparkGameOpenWorldModule::OnResume()
{
    m_paused = false;
}

void SparkGameOpenWorldModule::OnImGui()
{
    if (!m_initialized)
        return;

#ifdef SPARK_HAS_IMGUI
    using Spark::Ui::Sdk::UiRole;

    float uiScale = 1.0f;
    if (const auto* block = Spark::Ui::Sdk::Runtime(); block != nullptr && block->scale > 0.0f)
    {
        uiScale = block->scale;
    }
    const auto px = [uiScale](float logical) { return logical * uiScale; };
    const auto biomeName = [](OpenWorld::Biome biome) -> const char*
    {
        switch (biome)
        {
        case OpenWorld::Biome::Grasslands:
            return "Grasslands";
        case OpenWorld::Biome::Forest:
            return "Forest";
        case OpenWorld::Biome::Mountains:
            return "Mountains";
        case OpenWorld::Biome::Desert:
            return "Desert";
        case OpenWorld::Biome::Tundra:
            return "Tundra";
        case OpenWorld::Biome::Swamp:
            return "Swamp";
        case OpenWorld::Biome::Coast:
            return "Coast";
        case OpenWorld::Biome::Volcanic:
            return "Volcanic";
        default:
            return "Frontier";
        }
    };

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (vp)
    {
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + px(16.0f), vp->WorkPos.y + px(16.0f)), ImGuiCond_FirstUseEver);
        const ImVec2 initSz(px(500.0f), px(560.0f));
        ImGui::SetNextWindowSize(initSz, ImGuiCond_FirstUseEver);
    }

    if (ImGui::Begin("Open World Expedition & Compass HUD"))
    {
        const ImU32 accentU32 = Spark::Ui::Sdk::Color(UiRole::Accent, Spark::Ui::Sdk::kFallbackWarning);
        const ImU32 okU32 = Spark::Ui::Sdk::Color(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess);
        const ImU32 warnU32 = Spark::Ui::Sdk::Color(UiRole::Warning, Spark::Ui::Sdk::kFallbackWarning);
        const ImU32 errU32 = Spark::Ui::Sdk::Color(UiRole::Error, Spark::Ui::Sdk::kFallbackError);
        const ImU32 textU32 = Spark::Ui::Sdk::Color(UiRole::Text, ImGui::GetColorU32(ImGuiCol_Text));

        const ImVec4 accentCol = ImGui::ColorConvertU32ToFloat4(accentU32);
        const ImVec4 okCol = ImGui::ColorConvertU32ToFloat4(okU32);
        const ImVec4 warnCol = ImGui::ColorConvertU32ToFloat4(warnU32);
        const ImVec4 errCol = ImGui::ColorConvertU32ToFloat4(errU32);
        const ImVec4 hydrationCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Info, ImGui::GetColorU32(ImGuiCol_TextLink)));

        if (m_playerSystem && m_worldSetup)
        {
            const auto& ws = m_playerSystem->GetWorldState();
            const auto& surv = m_playerSystem->GetSurvivalState();
            const OpenWorld::BiomeRegion* region = m_worldSetup->GetRegionAtPosition(ws.posX, ws.posY, ws.posZ);

            // --- 360-Degree Horizon Bearing Compass Ribbon ---
            const float stripW = std::max(px(280.0f), ImGui::GetContentRegionAvail().x);
            const float stripH = px(32.0f);
            const ImVec2 stripPos = ImGui::GetCursorScreenPos();
            const ImVec2 stripReserve(stripW, stripH);
            ImGui::Dummy(stripReserve);

            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(stripPos, ImVec2(stripPos.x + stripW, stripPos.y + stripH),
                              Spark::Ui::Sdk::Color(UiRole::SurfaceOverlay, ImGui::GetColorU32(ImGuiCol_WindowBg)),
                              px(4.0f));
            dl->AddRect(stripPos, ImVec2(stripPos.x + stripW, stripPos.y + stripH),
                        Spark::Ui::Sdk::Color(UiRole::TextSecondary, ImGui::GetColorU32(ImGuiCol_Border)), px(4.0f));

            const float heading = m_playerSystem->GetCompassBearing();
            const float cx = stripPos.x + stripW * 0.5f;
            constexpr float kHalfSpanDeg = 75.0f;
            struct CompassTick
            {
                float deg;
                const char* label;
                bool cardinal;
            };
            static constexpr CompassTick kTicks[] = {
                {0.0f, "N", true},   {45.0f, "NE", false},  {90.0f, "E", true},  {135.0f, "SE", false},
                {180.0f, "S", true}, {225.0f, "SW", false}, {270.0f, "W", true}, {315.0f, "NW", false},
            };
            for (const auto& t : kTicks)
            {
                float delta = std::fmod(t.deg - heading + 540.0f, 360.0f) - 180.0f;
                if (std::abs(delta) > kHalfSpanDeg)
                    continue;
                const float x = cx + (delta / kHalfSpanDeg) * (stripW * 0.46f);
                const ImU32 tickCol = t.cardinal ? accentU32 : textU32;
                dl->AddLine(ImVec2(x, stripPos.y + px(3.0f)), ImVec2(x, stripPos.y + px(t.cardinal ? 11.0f : 7.0f)),
                            tickCol, px(1.5f));
                const ImVec2 sz = ImGui::CalcTextSize(t.label);
                dl->AddText(ImVec2(x - sz.x * 0.5f, stripPos.y + px(12.0f)), tickCol, t.label);
            }
            dl->AddTriangleFilled(ImVec2(cx - px(5.0f), stripPos.y + px(1.0f)),
                                  ImVec2(cx + px(5.0f), stripPos.y + px(1.0f)), ImVec2(cx, stripPos.y + px(7.0f)),
                                  okU32);

            // --- Active Biome, Region Danger & Temperature (°C / °F) ---
            const float bodyTempF = surv.temperature * 1.8f + 32.0f;
            if (region)
            {
                const float biomeTempF = region->baseTemperature * 1.8f + 32.0f;
                ImGui::TextColored(accentCol, "%s  [%s]", region->name.c_str(), biomeName(region->biome));
                ImGui::SameLine();
                ImGui::TextColored(region->dangerLevel >= 7 ? errCol : (region->dangerLevel >= 4 ? warnCol : okCol),
                                   "  Danger Lv%d/10", region->dangerLevel);
                ImGui::Text("Bearing %.0f deg (%s)  |  Pos (%.0f, %.0f, %.0f)  |  Ambient %.1f C (%.1f F)", heading,
                            m_playerSystem->GetCompassDirection().c_str(), ws.posX, ws.posY, ws.posZ,
                            region->baseTemperature, biomeTempF);
            }
            else
            {
                ImGui::TextColored(warnCol, "Uncharted Frontier  |  Bearing %.0f deg (%s)", heading,
                                   m_playerSystem->GetCompassDirection().c_str());
                ImGui::Text("Pos (%.0f, %.0f, %.0f)", ws.posX, ws.posY, ws.posZ);
            }

            // Locomotion & shelter badges
            ImGui::Text("Body Temp: %.1f C (%.1f F)  |  Speed %.1f m/s", surv.temperature, bodyTempF, ws.speed);
            if (ws.isSprinting)
            {
                ImGui::SameLine();
                ImGui::TextColored(warnCol, "[SPRINT]");
            }
            if (ws.isSwimming)
            {
                ImGui::SameLine();
                ImGui::TextColored(hydrationCol, "[SWIM]");
            }
            if (ws.isClimbing)
            {
                ImGui::SameLine();
                ImGui::TextColored(accentCol, "[CLIMB]");
            }
            if (ws.isInShelter)
            {
                ImGui::SameLine();
                ImGui::TextColored(okCol, "[SHELTER]");
            }

            ImGui::Separator();

            // --- Survival Vitals Cluster ---
            ImGui::TextColored(accentCol, "SURVIVAL VITALS");
            const ImVec2 vitalBarSz(px(225.0f), px(15.0f));
            const float hpFrac = surv.maxHealth > 0.0f ? std::clamp(surv.health / surv.maxHealth, 0.0f, 1.0f) : 0.0f;
            char hpLabel[48];
            std::snprintf(hpLabel, sizeof(hpLabel), "Health %.0f / %.0f", surv.health, surv.maxHealth);
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, hpFrac <= 0.25f ? errCol : okCol);
            ImGui::ProgressBar(hpFrac, vitalBarSz, hpLabel);
            ImGui::PopStyleColor();
            ImGui::SameLine();

            const float stFrac = surv.maxStamina > 0.0f ? std::clamp(surv.stamina / surv.maxStamina, 0.0f, 1.0f) : 0.0f;
            char stLabel[48];
            std::snprintf(stLabel, sizeof(stLabel), "Stamina %.0f / %.0f", surv.stamina, surv.maxStamina);
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, warnCol);
            ImGui::ProgressBar(stFrac, vitalBarSz, stLabel);
            ImGui::PopStyleColor();

            const float hungerFrac = std::clamp(surv.hunger / 100.0f, 0.0f, 1.0f);
            char huLabel[48];
            std::snprintf(huLabel, sizeof(huLabel), "Hunger %.0f%%", surv.hunger);
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, hungerFrac <= 0.2f ? errCol : accentCol);
            ImGui::ProgressBar(hungerFrac, vitalBarSz, huLabel);
            ImGui::PopStyleColor();
            ImGui::SameLine();

            const float thirstFrac = std::clamp(surv.thirst / 100.0f, 0.0f, 1.0f);
            char thLabel[48];
            std::snprintf(thLabel, sizeof(thLabel), "Hydration %.0f%%", surv.thirst);
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, thirstFrac <= 0.2f ? errCol : hydrationCol);
            ImGui::ProgressBar(thirstFrac, vitalBarSz, thLabel);
            ImGui::PopStyleColor();

            ImGui::TextColored(surv.hunger <= 20.0f || surv.thirst <= 20.0f ? warnCol : okCol, "Supplies: %s",
                               surv.SupplyAdvice());
            if (ImGui::SmallButton("Eat Ration (+30)"))
                m_playerSystem->Eat(30.0f);
            ImGui::SameLine();
            if (ImGui::SmallButton("Drink Canteen (+40)"))
                m_playerSystem->Drink(40.0f);
            ImGui::SameLine();
            if (m_settlementSystem && ImGui::SmallButton("Pitch Camp Here"))
                m_settlementSystem->PlaceCamp("Expedition Camp", ws.posX, ws.posY, ws.posZ, ws.currentRegionId);

            ImGui::Separator();

            // --- Exploration, Dynamic Events & Fast Travel ---
            if (m_explorationSystem)
            {
                const size_t disc = m_explorationSystem->GetDiscoveredCount();
                const size_t total = m_explorationSystem->GetPOICount();
                const float comp = std::clamp(m_explorationSystem->GetOverallCompletion() / 100.0f, 0.0f, 1.0f);
                char expTxt[64];
                std::snprintf(expTxt, sizeof(expTxt), "World Discovery: %zu / %zu POIs (%.0f%%)", disc, total,
                              comp * 100.0f);
                const ImVec2 fullBarSz(px(456.0f), px(15.0f));
                ImGui::ProgressBar(comp, fullBarSz, expTxt);
            }

            if (m_wildlifeSystem && m_settlementSystem && m_gatheringSystem && m_eventSystem)
            {
                ImGui::Text("Wildlife: %zu active (%zu tamed)  |  Camps: %zu  |  Active Events: %zu",
                            m_wildlifeSystem->GetActiveAnimalCount(), m_wildlifeSystem->GetTamedCount(),
                            m_settlementSystem->GetCampCount(), m_eventSystem->GetActiveEventCount());

                const uint32_t nearbyEvent = m_eventSystem->FindJoinableEventNear(ws.posX, ws.posZ, 120.0f);
                if (nearbyEvent != 0)
                {
                    Spark::Ui::Sdk::PushSuccessButton();
                    if (ImGui::SmallButton("Join Nearby World Event"))
                        m_eventSystem->JoinEvent(nearbyEvent);
                    Spark::Ui::Sdk::PopSuccessButton();
                    ImGui::SameLine();
                }
                if (ImGui::SmallButton("Spawn Dynamic Event"))
                {
                    m_eventSystem->TriggerEvent(1, ws.currentRegionId == 0 ? 1 : ws.currentRegionId, ws.posX, ws.posZ);
                }
                if (m_eventSystem->GetActiveEventCount() > 0)
                {
                    ImGui::TextDisabled("%s", m_eventSystem->GetActiveEventsString().c_str());
                }
            }

            const auto& ftPoints = m_playerSystem->GetFastTravelPoints();
            if (!ftPoints.empty())
            {
                ImGui::Separator();
                ImGui::TextColored(accentCol, "FAST TRAVEL BEACONS (%zu)", ftPoints.size());
                for (size_t i = 0; i < ftPoints.size(); ++i)
                {
                    if (i > 0 && (i % 3) != 0)
                        ImGui::SameLine();
                    ImGui::PushID(static_cast<int>(ftPoints[i].pointId));
                    if (ImGui::SmallButton(ftPoints[i].name.c_str()))
                    {
                        m_playerSystem->FastTravelTo(ftPoints[i].pointId);
                    }
                    ImGui::PopID();
                }
            }
        }

        if (ImGui::CollapsingHeader("Subsystem Diagnostics"))
        {
            m_worldSetup->RenderDebugUI();
            m_playerSystem->RenderDebugUI();
            m_explorationSystem->RenderDebugUI();
            m_wildlifeSystem->RenderDebugUI();
            m_settlementSystem->RenderDebugUI();
            m_gatheringSystem->RenderDebugUI();
            m_eventSystem->RenderDebugUI();
        }
    }
    ImGui::End();
#endif
}

void SparkGameOpenWorldModule::RegisterConsoleCommands()
{
    auto* console = m_context ? m_context->GetConsole() : nullptr;
    if (!console)
    {
        return;
    }
    const auto registerCommand = [this, console](std::string_view name, Spark::IConsole::CommandHandler handler,
                                                 std::string_view help = {}, std::string_view category = "General",
                                                 std::string_view usage = {})
    {
        if (console->RegisterCommand(name, std::move(handler), help, category, usage))
        {
            m_registeredConsoleCommands.emplace_back(name);
        }
    };

    // --- Status ---
    registerCommand(
        "ow_status",
        [this](const std::vector<std::string>&) -> std::string
        {
            std::string s = "=== Spark Open World Status ===\n";
            s += "Regions: " + std::to_string(m_worldSetup->GetRegionCount()) + "\n";
            s += "POIs: " + std::to_string(m_explorationSystem->GetDiscoveredCount()) + "/" +
                 std::to_string(m_explorationSystem->GetPOICount()) + "\n";
            s += "Wildlife: " + std::to_string(m_wildlifeSystem->GetActiveAnimalCount()) + " active, " +
                 std::to_string(m_wildlifeSystem->GetTamedCount()) + " tamed\n";
            s += "Settlements: " + std::to_string(m_settlementSystem->GetSettlementCount()) +
                 " | Camps: " + std::to_string(m_settlementSystem->GetCampCount()) + "\n";
            s += "Nodes: " + std::to_string(m_gatheringSystem->GetNodeCount()) +
                 " | Recipes: " + std::to_string(m_gatheringSystem->GetRecipeCount()) + "\n";
            s += "Active Events: " + std::to_string(m_eventSystem->GetActiveEventCount()) + "\n";
            s += m_playerSystem->GetStatusString() + "\n";
            s += m_worldSetup->GetWorldStatusString() + "\n";
            return s;
        },
        "Show open world module status", "OpenWorld");

    // --- World ---
    registerCommand(
        "ow_regions", [this](const std::vector<std::string>&) -> std::string
        { return m_worldSetup->GetRegionListString(); }, "List world regions", "OpenWorld");

    // --- Player ---
    registerCommand(
        "ow_player", [this](const std::vector<std::string>&) -> std::string
        { return m_playerSystem->GetStatusString(); }, "Show player status", "OpenWorld");

    registerCommand(
        "ow_eat",
        [this](const std::vector<std::string>&) -> std::string
        {
            m_playerSystem->Eat(30.0f);
            return "Ate food (+30 hunger)";
        },
        "Eat food", "OpenWorld");

    registerCommand(
        "ow_drink",
        [this](const std::vector<std::string>&) -> std::string
        {
            m_playerSystem->Drink(40.0f);
            return "Drank water (+40 thirst)";
        },
        "Drink water", "OpenWorld");

    registerCommand(
        "ow_teleport",
        [this](const std::vector<std::string>& args) -> std::string
        {
            if (args.size() < 3)
                return "Usage: ow_teleport <x> <y> <z>";
            try
            {
                float x = std::stof(args[0]);
                float y = std::stof(args[1]);
                float z = std::stof(args[2]);
                m_playerSystem->SetPosition(x, y, z);
                return "Teleported to (" + args[0] + ", " + args[1] + ", " + args[2] + ")";
            }
            catch (...)
            {
                return "Invalid coordinates";
            }
        },
        "Teleport player", "OpenWorld", "ow_teleport <x> <y> <z>");

    registerCommand(
        "ow_fast_travel",
        [this](const std::vector<std::string>& args) -> std::string
        {
            if (args.empty())
            {
                std::string s = "Fast Travel Points:\n";
                for (const auto& pt : m_playerSystem->GetFastTravelPoints())
                    s += "  [" + std::to_string(pt.pointId) + "] " + pt.name + "\n";
                return s + "Usage: ow_fast_travel <point_id>";
            }
            try
            {
                uint32_t id = static_cast<uint32_t>(std::stoi(args[0]));
                return m_playerSystem->FastTravelTo(id) ? "Fast traveled!" : "Invalid point";
            }
            catch (...)
            {
                return "Invalid point ID";
            }
        },
        "Fast travel to a discovered point", "OpenWorld");

    // --- Exploration ---
    registerCommand(
        "ow_explore", [this](const std::vector<std::string>&) -> std::string
        { return m_explorationSystem->GetExplorationString(); }, "Show exploration progress", "OpenWorld");

    registerCommand(
        "ow_pois", [this](const std::vector<std::string>&) -> std::string
        { return m_explorationSystem->GetPOIListString(); }, "List all points of interest", "OpenWorld");

    // --- Wildlife ---
    registerCommand(
        "ow_wildlife", [this](const std::vector<std::string>&) -> std::string
        { return m_wildlifeSystem->GetWildlifeString(); }, "Show wildlife summary", "OpenWorld");

    registerCommand(
        "ow_species", [this](const std::vector<std::string>&) -> std::string
        { return m_wildlifeSystem->GetSpeciesListString(); }, "List animal species", "OpenWorld");

    registerCommand(
        "ow_tame",
        [this](const std::vector<std::string>& args) -> std::string
        {
            if (args.empty())
                return "Usage: ow_tame <animal_id>";
            try
            {
                uint32_t id = static_cast<uint32_t>(std::stoi(args[0]));
                return m_wildlifeSystem->TameAnimal(id) ? "Animal tamed!"
                                                        : "Cannot tame (invalid, dead, or untameable)";
            }
            catch (...)
            {
                return "Invalid animal ID";
            }
        },
        "Tame a wildlife animal", "OpenWorld");

    // --- Settlements ---
    registerCommand(
        "ow_settlements", [this](const std::vector<std::string>&) -> std::string
        { return m_settlementSystem->GetSettlementListString(); }, "List settlements", "OpenWorld");

    registerCommand(
        "ow_camps", [this](const std::vector<std::string>&) -> std::string
        { return m_settlementSystem->GetCampListString(); }, "List player camps", "OpenWorld");

    registerCommand(
        "ow_place_camp",
        [this](const std::vector<std::string>& args) -> std::string
        {
            std::string name = args.empty() ? "Camp" : args[0];
            const auto& ps = m_playerSystem->GetWorldState();
            uint32_t id = m_settlementSystem->PlaceCamp(name, ps.posX, ps.posY, ps.posZ, ps.currentRegionId);
            return "Camp '" + name + "' placed (id=" + std::to_string(id) + ")";
        },
        "Place a camp at current position", "OpenWorld");

    registerCommand(
        "ow_upgrade_camp",
        [this](const std::vector<std::string>& args) -> std::string
        {
            if (args.empty())
                return "Usage: ow_upgrade_camp <camp_id>";
            try
            {
                uint32_t id = static_cast<uint32_t>(std::stoi(args[0]));
                return m_settlementSystem->UpgradeCamp(id) ? "Camp upgraded!" : "Cannot upgrade (max tier or invalid)";
            }
            catch (...)
            {
                return "Invalid camp ID";
            }
        },
        "Upgrade a player camp", "OpenWorld");

    // --- Gathering / Crafting ---
    registerCommand(
        "ow_nodes", [this](const std::vector<std::string>&) -> std::string
        { return m_gatheringSystem->GetNodeListString(); }, "List resource nodes", "OpenWorld");

    registerCommand(
        "ow_inventory", [this](const std::vector<std::string>&) -> std::string
        { return m_gatheringSystem->GetInventoryString(); }, "Show resource inventory", "OpenWorld");

    registerCommand(
        "ow_recipes", [this](const std::vector<std::string>&) -> std::string
        { return m_gatheringSystem->GetRecipeListString(); }, "List crafting recipes", "OpenWorld");

    registerCommand(
        "ow_harvest",
        [this](const std::vector<std::string>& args) -> std::string
        {
            if (args.empty())
                return "Usage: ow_harvest <node_id>";
            try
            {
                uint32_t id = static_cast<uint32_t>(std::stoi(args[0]));
                uint32_t amount = m_gatheringSystem->HarvestNode(id);
                return amount > 0 ? "Harvested " + std::to_string(amount) + " resources" : "Node depleted or invalid";
            }
            catch (...)
            {
                return "Invalid node ID";
            }
        },
        "Harvest a resource node", "OpenWorld");

    registerCommand(
        "ow_craft",
        [this](const std::vector<std::string>& args) -> std::string
        {
            if (args.empty())
                return "Usage: ow_craft <recipe_id>";
            try
            {
                uint32_t id = static_cast<uint32_t>(std::stoi(args[0]));
                return m_gatheringSystem->Craft(id) ? "Crafted!" : "Cannot craft (missing resources or invalid)";
            }
            catch (...)
            {
                return "Invalid recipe ID";
            }
        },
        "Craft an item", "OpenWorld");

    // --- Events ---
    registerCommand(
        "ow_events", [this](const std::vector<std::string>&) -> std::string
        { return m_eventSystem->GetActiveEventsString(); }, "Show active world events", "OpenWorld");

    registerCommand(
        "ow_event_types", [this](const std::vector<std::string>&) -> std::string
        { return m_eventSystem->GetEventListString(); }, "List event types", "OpenWorld");

    registerCommand(
        "ow_trigger_event",
        [this](const std::vector<std::string>& args) -> std::string
        {
            if (args.empty())
                return "Usage: ow_trigger_event <template_id>";
            try
            {
                uint32_t tmplId = static_cast<uint32_t>(std::stoi(args[0]));
                const auto& ps = m_playerSystem->GetWorldState();
                uint32_t evtId = m_eventSystem->TriggerEvent(tmplId, ps.currentRegionId, ps.posX, ps.posZ);
                return evtId > 0 ? "Event triggered (id=" + std::to_string(evtId) + ")" : "Failed to trigger";
            }
            catch (...)
            {
                return "Invalid template ID";
            }
        },
        "Trigger a world event", "OpenWorld");

    // --- Engine integration ---
    registerCommand(
        "ow_save",
        [this](const std::vector<std::string>& args) -> std::string
        {
            std::string slot = args.empty() ? "slot1" : args[0];
            return m_engineSystems->SaveGame(slot);
        },
        "Save game", "OpenWorld");

    registerCommand(
        "ow_load",
        [this](const std::vector<std::string>& args) -> std::string
        {
            std::string slot = args.empty() ? "slot1" : args[0];
            return m_engineSystems->LoadGame(slot);
        },
        "Load game", "OpenWorld");

    registerCommand(
        "ow_weather",
        [this](const std::vector<std::string>& args) -> std::string
        {
            if (args.empty())
                return "Usage: ow_weather <clear|cloudy|rain|snow|fog|storm>";
            return m_engineSystems->SetWeather(args[0]);
        },
        "Set weather", "OpenWorld");

    registerCommand(
        "ow_time",
        [this](const std::vector<std::string>& args) -> std::string
        {
            if (args.empty())
                return "Usage: ow_time <hour> (0-24)";
            try
            {
                float hour = std::stof(args[0]);
                return m_engineSystems->SetTime(hour);
            }
            catch (...)
            {
                return "Invalid hour";
            }
        },
        "Set time of day", "OpenWorld");
}
