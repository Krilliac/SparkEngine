/**
 * @file Main.cpp
 * @brief SparkGameMMO DLL - IModule implementation and exports
 *
 * Implements the SparkGameMMOModule class and exports the CreateModule/
 * DestroyModule factory functions for the engine's ModuleManager.
 */

#include "SparkGameMMO.h"
#include "World/MMOWorldSetup.h"
#include "Player/MMOPlayerSystem.h"
#include "Chat/MMOChatSystem.h"
#include "Inventory/MMOInventorySystem.h"
#include "Crafting/MMOCraftingSystem.h"
#include "Guild/MMOGuildSystem.h"
#include "Trading/MMOTradingSystem.h"
#include "Party/MMOPartySystem.h"
#include "Achievement/MMOAchievementSystem.h"
#include "Reputation/MMOReputationSystem.h"
#include "Dungeon/MMODungeonSystem.h"
#include "WorldBoss/MMOWorldBossSystem.h"
#include "Persistence/MMOPersistenceSystem.h"
#include "Account/MMOAccountSystem.h"
#include "Character/MMOCharacterSystem.h"
#include "UI/MMOLoginUI.h"
#include "Gameplay/MMOGameplaySession.h"
#include "Session/MMOSessionGate.h"
#include "MMOEngineSystems.h"

#include <Spark/IStateValidation.h>
#include <Spark/ModuleDllMain.h>
#include <Spark/ModuleLog.h>
#include <Spark/NativeDiagnostics.h>
#include <Spark/NativeNetwork.h>
#include <Spark/SecureMemory.h>

#ifdef SPARK_HAS_IMGUI
#include <Spark/UiTheme.h>
#include <imgui.h>
#endif

#include <charconv>
#include <cmath>
#include <cstdio>
#include <algorithm>

namespace
{
    bool ParseUint(const std::string& text, uint32_t& value)
    {
        if (text.empty())
        {
            return false;
        }
        const char* begin = text.data();
        const char* end = begin + text.size();
        const auto [ptr, error] = std::from_chars(begin, end, value);
        return error == std::errc{} && ptr == end;
    }

    bool ParsePositiveInt(const std::string& text, int& value)
    {
        if (text.empty())
        {
            return false;
        }
        const char* begin = text.data();
        const char* end = begin + text.size();
        const auto [ptr, error] = std::from_chars(begin, end, value);
        return error == std::errc{} && ptr == end && value > 0;
    }

    bool ParsePositiveFloat(const std::string& text, float& value)
    {
        try
        {
            size_t parsed = 0;
            value = std::stof(text, &parsed);
            return parsed == text.size() && std::isfinite(value) && value > 0.0f;
        }
        catch (...)
        {
            return false;
        }
    }

    MMO::WorldSaveData CaptureWorld(const MMO::MMOGuildSystem& guilds)
    {
        MMO::WorldSaveData world;
        world.guilds = guilds.CaptureGuilds();
        world.nextGuildId = guilds.GetNextGuildId();
        return world;
    }
} // namespace

// =============================================================================
// Module exports
// =============================================================================

SPARK_IMPLEMENT_MODULE(SparkGameMMOModule)

// =============================================================================
// SparkGameMMOModule implementation
// =============================================================================

SparkGameMMOModule::SparkGameMMOModule() = default;

SparkGameMMOModule::~SparkGameMMOModule()
{
    OnUnload();
}

Spark::ModuleInfo SparkGameMMOModule::GetModuleInfo() const
{
    Spark::ModuleInfo info{};
    info.name = "Spark MMO - Networking Showcase";
    info.version = "1.0.0";
    info.sdkVersion = SPARK_SDK_VERSION;
    info.loadOrder = 1001; // Load after SparkGame if both present
    return info;
}

bool SparkGameMMOModule::OnLoad(Spark::IEngineContext* context)
{
    if (!context)
    {
        return false;
    }

    // A reused module instance must not retain handlers or partially initialized
    // systems from an earlier failed/hot-reload attempt.
    OnUnload();

    m_context = context;
    Spark::ModuleLog::Bind(context);

    Spark::ModuleLog::Info(m_context, "Loading SparkGameMMO module");
    Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO] Loading Spark MMO module...");

    const auto failLoad = [this](const std::string& message)
    {
        Spark::NativeDiagnostics::ConsoleLogError(m_context, message);
        ShutdownSystems();
        Spark::ModuleLog::Bind(nullptr);
        m_context = nullptr;
        return false;
    };

    // Initialize the world area setup (registers areas with streaming/area servers)
    m_worldSetup = std::make_unique<MMO::MMOWorldSetup>();
    if (!m_worldSetup->Initialize(context))
    {
        return failLoad("[MMO] Failed to initialize world setup");
    }

    // Initialize player system (spawning, replication, prediction)
    m_playerSystem = std::make_unique<MMO::MMOPlayerSystem>();
    if (!m_playerSystem->Initialize(context))
    {
        return failLoad("[MMO] Failed to initialize player system");
    }
    m_playerSystem->SetAreaResolver(
        [this](float x, float y, float z, uint32_t currentAreaId)
        { return m_worldSetup ? m_worldSetup->FindAreaId(x, y, z, currentAreaId) : currentAreaId; });

    // Initialize chat system (area, global, party, whisper channels)
    m_chatSystem = std::make_unique<MMO::MMOChatSystem>();
    if (!m_chatSystem->Initialize(context))
    {
        return failLoad("[MMO] Failed to initialize chat system");
    }

    // Initialize MMO gameplay systems
    m_inventorySystem = std::make_unique<MMO::MMOInventorySystem>();
    if (!m_inventorySystem->Initialize(context))
    {
        return failLoad("[MMO] Failed to initialize inventory system");
    }

    m_craftingSystem = std::make_unique<MMO::MMOCraftingSystem>();
    if (!m_craftingSystem->Initialize(context, m_inventorySystem.get()))
    {
        return failLoad("[MMO] Failed to initialize crafting system");
    }

    m_guildSystem = std::make_unique<MMO::MMOGuildSystem>();
    if (!m_guildSystem->Initialize(context))
    {
        return failLoad("[MMO] Failed to initialize guild system");
    }

    m_tradingSystem = std::make_unique<MMO::MMOTradingSystem>();
    if (!m_tradingSystem->Initialize(context))
    {
        return failLoad("[MMO] Failed to initialize trading system");
    }

    m_partySystem = std::make_unique<MMO::MMOPartySystem>();
    if (!m_partySystem->Initialize(context))
    {
        return failLoad("[MMO] Failed to initialize party system");
    }

    m_achievementSystem = std::make_unique<MMO::MMOAchievementSystem>();
    if (!m_achievementSystem->Initialize(context))
    {
        return failLoad("[MMO] Failed to initialize achievement system");
    }

    m_reputationSystem = std::make_unique<MMO::MMOReputationSystem>();
    if (!m_reputationSystem->Initialize(context))
    {
        return failLoad("[MMO] Failed to initialize reputation system");
    }

    m_dungeonSystem = std::make_unique<MMO::MMODungeonSystem>();
    if (!m_dungeonSystem->Initialize(context))
    {
        return failLoad("[MMO] Failed to initialize dungeon system");
    }

    m_worldBossSystem = std::make_unique<MMO::MMOWorldBossSystem>();
    if (!m_worldBossSystem->Initialize(context))
    {
        return failLoad("[MMO] Failed to initialize world boss system");
    }

    m_gameplaySession = std::make_unique<MMO::MMOGameplaySession>();
    if (!m_gameplaySession->Initialize(m_playerSystem.get(), m_worldSetup.get(), m_inventorySystem.get(),
                                       m_craftingSystem.get(), m_achievementSystem.get(), m_reputationSystem.get(),
                                       m_dungeonSystem.get(), m_worldBossSystem.get()))
    {
        return failLoad("[MMO] Failed to initialize playable gameplay session");
    }

    m_persistenceSystem = std::make_unique<MMO::MMOPersistenceSystem>();
    if (!m_persistenceSystem->Initialize(context))
    {
        Spark::NativeDiagnostics::ConsoleLogWarning(m_context, "[MMO] Persistence system unavailable (non-fatal)");
        m_persistenceSystem.reset();
    }
    else
    {
        // Guilds come back before anything can change them. A world store that
        // does not load or validate disables persistence for this run, so no
        // save overwrites records an operator still has to repair.
        MMO::WorldSaveData world;
        std::string error = "stored world records are unreadable";
        if (!m_persistenceSystem->LoadWorld(world) ||
            !m_guildSystem->RestoreGuilds(std::move(world.guilds), world.nextGuildId, &error))
        {
            Spark::NativeDiagnostics::ConsoleLogError(m_context, "[MMO] World state not restored (" + error +
                                                                     "); persistence disabled for this run");
            m_persistenceSystem->Shutdown();
            m_persistenceSystem.reset();
        }
    }

    m_accountSystem = std::make_unique<MMO::MMOAccountSystem>();
    if (!m_accountSystem->Initialize(context))
    {
        return failLoad("[MMO] Failed to initialize account system");
    }

    m_characterSystem = std::make_unique<MMO::MMOCharacterSystem>();
    if (!m_characterSystem->Initialize(context))
    {
        return failLoad("[MMO] Failed to initialize character system");
    }
    m_characterSystem->SetPersistence(m_persistenceSystem.get());

#ifdef ENABLE_NETWORKING
    if (auto* network = context->GetNetwork())
    {
        m_sessionGate = std::make_unique<MMO::MMOSessionGate>();
        if (!m_sessionGate->Initialize(*network, *m_accountSystem, *m_characterSystem, *m_playerSystem))
        {
            return failLoad("[MMO] Failed to initialize session gate");
        }
        m_playerSystem->SetSessionGate(m_sessionGate.get());
        m_worldSetup->SetSessionGateRequired(true);
        // Only an authenticated, active account's admitted world actor may relay chat.
        // Account IDs in this in-memory showcase are allocated contiguously from one.
        m_chatSystem->SetSenderAdmissionPolicy(
            [this, owners = std::unordered_map<uint32_t, uint32_t>{}](uint32_t senderId) mutable
            {
                if (!m_playerSystem || !m_characterSystem || !m_accountSystem || !m_sessionGate)
                {
                    return false;
                }
                const auto* player = m_playerSystem->GetPlayer(senderId);
                if (!player || player->characterId == 0)
                {
                    return false;
                }
                uint32_t accountId = 0;
                const auto cached = owners.find(player->characterId);
                if (cached != owners.end() && m_characterSystem->OwnsCharacter(cached->second, player->characterId))
                {
                    accountId = cached->second;
                }
                if (accountId == 0)
                {
                    const size_t accountCount = m_accountSystem->GetAccountCount();
                    for (size_t index = 1; index <= accountCount; ++index)
                    {
                        const auto candidate = static_cast<uint32_t>(index);
                        if (m_characterSystem->OwnsCharacter(candidate, player->characterId))
                        {
                            accountId = candidate;
                            break;
                        }
                    }
                    if (accountId == 0)
                    {
                        return false;
                    }
                    if (owners.size() >= MMO::MMOSessionGate::MaxSessions)
                    {
                        owners.clear();
                    }
                    owners[player->characterId] = accountId;
                }
                const auto account = m_accountSystem->GetAccount(accountId);
                const auto session = m_accountSystem->GetSessionByAccount(accountId);
                return account && account->status == MMO::AccountStatus::Active && session && session->authenticated &&
                       session->activeCharacterId == player->characterId &&
                       m_accountSystem->ValidateSession(session->sessionToken);
            });
        if (context->IsHeadless())
        {
            m_networkStartPending = true;
        }
    }
#endif

    m_loginUI = std::make_unique<MMO::MMOLoginUI>();
    if (!m_loginUI->Initialize(context, m_accountSystem.get(), m_characterSystem.get()))
    {
        return failLoad("[MMO] Failed to initialize login UI");
    }
#ifdef ENABLE_NETWORKING
    if (m_sessionGate)
    {
        m_loginUI->BindClientAuth(context->GetNetwork(), m_sessionGate.get());
    }
#endif
    m_loginUI->SetEnterWorldCallback(
        [this, context](uint32_t accountId, uint32_t characterId)
        {
#ifdef ENABLE_NETWORKING
            if (context && context->GetNetwork() &&
                Spark::Net::NativeNetwork::InstanceGetRole(*context->GetNetwork()) ==
                    Spark::Net::NativeNetworkRole::Client)
            {
                // Connected clients receive their authoritative actor state from MMOSessionGate;
                // never load or mutate client-local persistence under a remote accountId.
                return;
            }
#endif
            if (!m_characterSystem || !m_gameplaySession)
                return;

            MMO::CharacterSaveData saved;
            if (m_persistenceSystem && m_persistenceSystem->LoadCharacter(characterId, saved) && !saved.name.empty())
            {
                if (saved.accountId != 0 && saved.accountId != accountId)
                {
                    Spark::NativeDiagnostics::ConsoleLogError(
                        m_context, "[MMO] Character " + std::to_string(characterId) + " belongs to another account");
                    return;
                }
                // Legacy records did not persist accountId; the authenticated
                // login flow is authoritative for ownership during migration.
                saved.accountId = accountId;
                m_gameplaySession->LoadSaveData(saved);
                return;
            }

            const auto* character = m_characterSystem->GetCharacter(characterId);
            if (!character)
                return;
            const auto* race = m_characterSystem->GetRace(character->race);
            const auto stats = m_characterSystem->ComputeStats(character->race, character->classId, character->level);
            const float x = race ? race->spawnX : 0.0f;
            const float y = race ? race->spawnY : 1.0f;
            const float z = race ? race->spawnZ : 0.0f;
            m_gameplaySession->ActivateCharacter(accountId, characterId, character->name, character->level,
                                                 stats.health, character->areaId, x, y, z);
        });

    // Wire engine subsystems (weather, abilities, dialogue, cinematic, AI, animation, events, localization)
    m_engineSystems = std::make_unique<MMO::MMOEngineSystems>();
    if (!m_engineSystems->Initialize(context))
    {
        Spark::NativeDiagnostics::ConsoleLogWarning(m_context,
                                                    "[MMO] Engine subsystem wiring partially failed (non-fatal)");
    }

    RegisterConsoleCommands();

    RegisterStateValidationRules();

    SyncShowcaseWorld();

    m_initialized = true;
    Spark::ModuleLog::Info(m_context, "SparkGameMMO module loaded: playable session ready");
    Spark::NativeDiagnostics::ConsoleLogInfo(m_context,
                                             "[MMO] Spark MMO module loaded successfully; playable session ready");
    Spark::NativeDiagnostics::ConsoleLogInfo(
        m_context, "[MMO] Controls: WASD move, Shift sprint; run mmo_help for gameplay commands");
    Spark::NativeDiagnostics::ConsoleLogInfo(m_context,
                                             "[MMO] World areas: " + std::to_string(m_worldSetup->GetAreaCount()));
    Spark::NativeDiagnostics::ConsoleLogInfo(
        m_context, "[MMO] Items: " + std::to_string(m_inventorySystem->GetItemCount()) +
                       " | Recipes: " + std::to_string(m_craftingSystem->GetRecipeCount()) +
                       " | Factions: " + std::to_string(m_reputationSystem->GetFactionCount()) +
                       " | Dungeons: " + std::to_string(m_dungeonSystem->GetDungeonCount()) +
                       " | World Bosses: " + std::to_string(m_worldBossSystem->GetBossCount()) +
                       " | Achievements: " + std::to_string(m_achievementSystem->GetAchievementCount()));
    return true;
}

void SparkGameMMOModule::RegisterStateValidationRules()
{
    Spark::IStateValidation* stateRules = m_context->GetStateValidation();
    if (stateRules)
    {
        stateRules->RemoveRulesByCategory("MMO");
    }
    const bool stateRulesRegistered =
        stateRules != nullptr &&
        stateRules->AddRule(
            "MMO.DeadWithNetwork", "MMO", Spark::StateViolationSeverity::Error,
            [](World& w, std::vector<Spark::StateViolation>& out)
            {
                for (uint32_t entity : Spark::NativeDiagnostics::WorldGetReplicatedHealthEntities(w))
                {
                    float health = 0.0f;
                    float maxHealth = 0.0f;
                    bool isDead = false;
                    uint32_t networkId = 0;
                    uint32_t ownerClientId = 0;
                    bool isLocalAuthority = false;
                    if (Spark::NativeDiagnostics::WorldGetHealth(w, entity, health, maxHealth, isDead) &&
                        Spark::NativeDiagnostics::WorldGetNetworkIdentity(w, entity, networkId, ownerClientId,
                                                                          isLocalAuthority) &&
                        isDead && isLocalAuthority)
                    {
                        out.push_back({"MMO.DeadWithNetwork", entity,
                                       "Local-authority entity dead but deathProcessed=false",
                                       Spark::StateViolationSeverity::Error});
                    }
                }
            }) &&
        stateRules->AddRule(
            "MMO.HealthOverMax", "MMO", Spark::StateViolationSeverity::Warning,
            [](World& w, std::vector<Spark::StateViolation>& out)
            {
                for (uint32_t entity : Spark::NativeDiagnostics::WorldGetHealthEntities(w))
                {
                    float health = 0.0f;
                    float maxHealth = 0.0f;
                    bool isDead = false;
                    if (Spark::NativeDiagnostics::WorldGetHealth(w, entity, health, maxHealth, isDead) && !isDead &&
                        health > maxHealth * 1.01f)
                    {
                        out.push_back(
                            {"MMO.HealthOverMax", entity,
                             "health=" + std::to_string(health) + " exceeds maxHealth=" + std::to_string(maxHealth),
                             Spark::StateViolationSeverity::Warning});
                    }
                }
            });
    if (!stateRulesRegistered)
    {
        Spark::ModuleLog::Warn(m_context, "[MMO] Host refused the MMO state-validation rules");
    }
    m_stateRulesRegistered = true;
}

void SparkGameMMOModule::SyncShowcaseWorld()
{
    if (!m_worldSetup)
    {
        return;
    }
    if (!m_context || m_context->IsHeadless() || !m_context->GetWorld())
    {
        m_worldSetup->ClearShowcaseHub();
        return;
    }

    const MMO::MMOPlayer* localPlayer = m_playerSystem ? m_playerSystem->GetLocalPlayer() : nullptr;
    const uint32_t areaId = (localPlayer && localPlayer->currentAreaId != 0) ? localPlayer->currentAreaId : 1u;
    const bool inWorldView = m_loginUI && m_loginUI->GetState() == MMO::LoginUIState::InGame;
    m_worldSetup->SyncShowcaseHub(areaId, inWorldView, localPlayer ? localPlayer->posX : 0.0f,
                                  localPlayer ? localPlayer->posY : 0.0f, localPlayer ? localPlayer->posZ : 0.0f,
                                  localPlayer != nullptr);
}

void SparkGameMMOModule::OnUnload()
{
    if (!m_context && !m_initialized && !m_consoleCommandsRegistered && !m_stateRulesRegistered)
    {
        return;
    }

    Spark::ModuleLog::Info(m_context, "Unloading SparkGameMMO module");
    Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO] Unloading Spark MMO module...");

    if (m_persistenceSystem)
    {
        if (m_gameplaySession)
        {
            const auto save = m_gameplaySession->BuildSaveData();
            if (save.accountId != 0 && save.characterId != 0)
            {
                m_persistenceSystem->SaveCharacterSync(save);
            }
        }
        if (m_guildSystem)
        {
            m_persistenceSystem->SaveWorldSync(CaptureWorld(*m_guildSystem));
        }
    }

    UnregisterConsoleCommands();
    if (Spark::IStateValidation* stateRules = m_context ? m_context->GetStateValidation() : nullptr)
    {
        stateRules->RemoveRulesByCategory("MMO");
    }
    m_stateRulesRegistered = false;
    ShutdownSystems();

    Spark::ModuleLog::Info(m_context, "SparkGameMMO module unloaded");
    Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO] Spark MMO module unloaded");
    Spark::ModuleLog::Bind(nullptr);
    m_context = nullptr;
    m_initialized = false;
    m_paused = false;
}

void SparkGameMMOModule::ShutdownSystems()
{
#ifdef ENABLE_NETWORKING
    if (m_chatSystem)
    {
        m_chatSystem->SetSenderAdmissionPolicy({});
    }
    if (m_sessionGate)
    {
        if (m_playerSystem)
        {
            m_playerSystem->SetSessionGate(nullptr);
        }
        m_sessionGate->Shutdown();
        m_sessionGate.reset();
    }
    m_networkStartPending = false;
#endif

    if (m_engineSystems)
    {
        m_engineSystems->Shutdown();
        m_engineSystems.reset();
    }

    if (m_loginUI)
    {
        m_loginUI->Shutdown();
        m_loginUI.reset();
    }

    if (m_gameplaySession)
    {
        m_gameplaySession->Shutdown();
        m_gameplaySession.reset();
    }

    if (m_characterSystem)
    {
        m_characterSystem->Shutdown();
        m_characterSystem.reset();
    }
    if (m_accountSystem)
    {
        m_accountSystem->Shutdown();
        m_accountSystem.reset();
    }

    if (m_persistenceSystem)
    {
        m_persistenceSystem->Shutdown();
        m_persistenceSystem.reset();
    }

    if (m_worldBossSystem)
    {
        m_worldBossSystem->Shutdown();
        m_worldBossSystem.reset();
    }
    if (m_dungeonSystem)
    {
        m_dungeonSystem->Shutdown();
        m_dungeonSystem.reset();
    }
    if (m_reputationSystem)
    {
        m_reputationSystem->Shutdown();
        m_reputationSystem.reset();
    }
    if (m_achievementSystem)
    {
        m_achievementSystem->Shutdown();
        m_achievementSystem.reset();
    }
    if (m_partySystem)
    {
        m_partySystem->Shutdown();
        m_partySystem.reset();
    }
    if (m_tradingSystem)
    {
        m_tradingSystem->Shutdown();
        m_tradingSystem.reset();
    }
    if (m_guildSystem)
    {
        m_guildSystem->Shutdown();
        m_guildSystem.reset();
    }
    if (m_craftingSystem)
    {
        m_craftingSystem->Shutdown();
        m_craftingSystem.reset();
    }
    if (m_inventorySystem)
    {
        m_inventorySystem->Shutdown();
        m_inventorySystem.reset();
    }

    if (m_chatSystem)
    {
        m_chatSystem->Shutdown();
        m_chatSystem.reset();
    }

    if (m_playerSystem)
    {
        m_playerSystem->Shutdown();
        m_playerSystem.reset();
    }

    if (m_worldSetup)
    {
#ifdef ENABLE_NETWORKING
        m_worldSetup->StopNetworkServer();
#endif
        m_worldSetup->Shutdown();
        m_worldSetup.reset();
    }
}

void SparkGameMMOModule::OnUpdate(float deltaTime)
{
    if (!m_initialized || m_paused || !std::isfinite(deltaTime) || deltaTime <= 0.0f)
    {
        return;
    }

    constexpr float kMaxFrameDeltaSeconds = 0.25f;
    const float clampedDelta = (std::min)(deltaTime, kMaxFrameDeltaSeconds);

    if (m_engineSystems)
    {
        m_engineSystems->Update(clampedDelta);
    }

#ifdef ENABLE_NETWORKING
    if (m_networkStartPending && m_context && m_context->GetNetwork())
    {
        if (m_worldSetup->StartNetworkServer(27015))
        {
            m_networkStartPending = false;
        }
    }
    if (m_sessionGate)
    {
        m_sessionGate->Update(clampedDelta);
    }
#endif

#ifdef ENABLE_NETWORKING
    // Drive the network server tick (processes socket I/O, bridges to WorldServer)
    m_worldSetup->ServerTick(clampedDelta);
#endif

    m_worldSetup->Update(clampedDelta);
    m_playerSystem->Update(clampedDelta);
    m_chatSystem->Update(clampedDelta);

    m_loginUI->Update(clampedDelta);
    m_gameplaySession->Update(clampedDelta);
    SyncShowcaseWorld();

    // Update gameplay systems
    m_tradingSystem->Update(clampedDelta);
    m_partySystem->Update(clampedDelta);
    m_dungeonSystem->Update(clampedDelta);
    m_worldBossSystem->Update(clampedDelta);

    m_accountSystem->Update(clampedDelta);

    if (m_persistenceSystem)
    {
        m_persistenceSystem->Update(clampedDelta);
        if (m_persistenceSystem->IsAutoSaveDue())
        {
            const auto save = m_gameplaySession->BuildSaveData();
            if (save.accountId != 0 && save.characterId != 0)
            {
                m_persistenceSystem->SaveCharacterAsync(save);
            }
            m_persistenceSystem->SaveWorldAsync(CaptureWorld(*m_guildSystem));
            m_persistenceSystem->ResetAutoSaveTimer();
        }
    }
}

void SparkGameMMOModule::OnFixedUpdate(float fixedDeltaTime)
{
    if (!m_initialized || m_paused || !std::isfinite(fixedDeltaTime) || fixedDeltaTime <= 0.0f)
    {
        return;
    }

    constexpr float kMaxFrameDeltaSeconds = 0.25f;
    const float clampedDelta = (std::min)(fixedDeltaTime, kMaxFrameDeltaSeconds);
    m_playerSystem->FixedUpdate(clampedDelta);
}

void SparkGameMMOModule::OnRender()
{
    if (!m_initialized)
    {
        return;
    }

    m_playerSystem->Render();
}

void SparkGameMMOModule::OnResize(int width, int height)
{
    if (!m_initialized || width <= 0 || height <= 0)
    {
        return;
    }
}

void SparkGameMMOModule::OnPause()
{
    m_paused = true;
}

void SparkGameMMOModule::OnResume()
{
    m_paused = false;
}

void SparkGameMMOModule::OnImGui()
{
    if (!m_initialized)
    {
        return;
    }

    // The login action can change state while drawing. Never start a second HUD in the same frame.
    if (!m_loginUI || m_loginUI->RenderPreWorldFrame())
    {
        return;
    }

#ifdef SPARK_HAS_IMGUI
    using Spark::Ui::Sdk::UiRole;

    float uiScale = 1.0f;
    if (const auto* block = Spark::Ui::Sdk::Runtime(); block != nullptr && block->scale > 0.0f)
    {
        uiScale = block->scale;
    }
    const auto px = [uiScale](float logical) { return logical * uiScale; };
    const auto roleLabel = [](MMO::PartyRole role) -> const char*
    {
        switch (role)
        {
        case MMO::PartyRole::Tank:
            return "TANK";
        case MMO::PartyRole::Healer:
            return "HEAL";
        case MMO::PartyRole::DPS:
            return "DPS";
        case MMO::PartyRole::Support:
            return "SUPP";
        default:
            return "FLEX";
        }
    };

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (vp)
    {
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + px(16.0f), vp->WorkPos.y + px(16.0f)), ImGuiCond_FirstUseEver);
        const ImVec2 available(std::max(1.0f, vp->WorkSize.x - px(32.0f)), std::max(1.0f, vp->WorkSize.y - px(32.0f)));
        ImGui::SetNextWindowSizeConstraints(ImVec2(), available);
        ImGui::SetNextWindowSize(ImVec2(std::min(px(520.0f), available.x), std::min(px(570.0f), available.y)),
                                 ImGuiCond_FirstUseEver);
    }

    if (ImGui::Begin("Spark MMO — Shard, Party & World HUD", nullptr, ImGuiWindowFlags_HorizontalScrollbar))
    {
        const ImVec4 accentCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Accent, Spark::Ui::Sdk::kFallbackWarning));
        const ImVec4 okCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess));
        const ImVec4 warnCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Warning, Spark::Ui::Sdk::kFallbackWarning));
        const ImVec4 errCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Error, Spark::Ui::Sdk::kFallbackError));

        const auto continueRow = [](float width)
        {
            const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
            if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= right)
            {
                ImGui::SameLine();
            }
        };
        const auto nextButton = [&](const char* caption)
        { continueRow(ImGui::CalcTextSize(caption).x + ImGui::GetStyle().FramePadding.x * 2.0f); };

        // --- Server Shard & Zone Header ---
        const MMO::MMOPlayer* localPlayer = m_playerSystem ? m_playerSystem->GetLocalPlayer() : nullptr;
        const MMO::MMOAreaInfo* area =
            (m_worldSetup && localPlayer) ? m_worldSetup->GetArea(localPlayer->currentAreaId) : nullptr;
        ImGui::TextColored(accentCol, "SHARD: %s", area ? area->name.c_str() : "Aethergate");
        ImGui::SameLine();
        if (area)
        {
            ImGui::TextColored(area->isPvPEnabled ? errCol : (area->isInstanced ? warnCol : okCol), " [%s]",
                               area->isPvPEnabled ? "PVP ZONE" : (area->isInstanced ? "INSTANCE" : "SANCTUARY"));
            ImGui::SameLine();
        }
        ImGui::Text(" | Players %zu | DB %s", m_playerSystem ? m_playerSystem->GetPlayerCount() : 0u,
                    m_persistenceSystem ? "ONLINE" : "LOCAL");

        // --- Local Character Vitals & Zone Travel ---
        if (localPlayer && m_gameplaySession)
        {
            ImGui::Text("%s  Lv%d  |  Pos (%.0f, %.0f, %.0f)  |  Gold %d  |  Play %.0fs", localPlayer->name.c_str(),
                        localPlayer->level, localPlayer->posX, localPlayer->posY, localPlayer->posZ,
                        m_gameplaySession->GetInventory().currency, m_gameplaySession->GetPlayTime());

            const float hpFrac = localPlayer->maxHealth > 0.0f
                                     ? std::clamp(localPlayer->health / localPlayer->maxHealth, 0.0f, 1.0f)
                                     : 0.0f;
            char hpTxt[64];
            if (localPlayer->health <= 0.0f)
            {
                std::snprintf(hpTxt, sizeof(hpTxt), "DEFEATED — Respawn in %.1fs",
                              m_gameplaySession->GetRespawnTimer());
            }
            else
            {
                std::snprintf(hpTxt, sizeof(hpTxt), "HP %.0f / %.0f", localPlayer->health, localPlayer->maxHealth);
            }
            const ImVec2 hpBarSz(px(320.0f), px(16.0f));
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, hpFrac <= 0.25f ? errCol : okCol);
            ImGui::ProgressBar(hpFrac, hpBarSz, hpTxt);
            ImGui::PopStyleColor();
            nextButton("Drink Potion");
            if (ImGui::SmallButton("Drink Potion"))
            {
                m_gameplaySession->UseItem(1);
            }

            if (!m_gameplaySession->GetLastEvent().empty())
            {
                ImGui::TextColored(warnCol, "> %s", m_gameplaySession->GetLastEvent().c_str());
            }

            if (m_worldSetup)
            {
                ImGui::TextDisabled("Waygate Travel:");
                const auto& areas = m_worldSetup->GetAreas();
                for (size_t i = 0; i < areas.size(); ++i)
                {
                    if (i > 0)
                    {
                        nextButton(areas[i].name.c_str());
                    }
                    ImGui::PushID(static_cast<int>(areas[i].areaId));
                    if (ImGui::SmallButton(areas[i].name.c_str()))
                    {
                        m_gameplaySession->Travel(areas[i].areaId);
                    }
                    ImGui::PopID();
                }
            }
        }

        ImGui::Separator();

        // --- Party Unit Frames ---
        if (m_partySystem)
        {
            const MMO::Party* activeParty = nullptr;
            uint32_t activePartyId = 0;
            for (uint32_t candidateId = 1; candidateId <= 8; ++candidateId)
            {
                if (const MMO::Party* p = m_partySystem->GetParty(candidateId))
                {
                    activeParty = p;
                    activePartyId = candidateId;
                    break;
                }
            }

            ImGui::TextColored(accentCol, "COOPERATIVE PARTY");
            if (!activeParty)
            {
                nextButton("Form Vanguard Party");
                if (ImGui::SmallButton("Form Vanguard Party"))
                {
                    const uint32_t leaderId = m_gameplaySession ? m_gameplaySession->GetCharacterId() : 1u;
                    const std::string leaderName = localPlayer ? localPlayer->name : std::string("Player");
                    const uint32_t pid = m_partySystem->CreateParty(leaderId, leaderName);
                    if (pid != 0)
                    {
                        m_partySystem->SetRole(pid, leaderId, MMO::PartyRole::Tank);
                        m_partySystem->InviteMember(pid, leaderId, leaderId + 100u, "Lyra (Cleric)");
                        m_partySystem->SetRole(pid, leaderId + 100u, MMO::PartyRole::Healer);
                        m_partySystem->InviteMember(pid, leaderId, leaderId + 101u, "Kael (Ranger)");
                        m_partySystem->SetRole(pid, leaderId + 101u, MMO::PartyRole::DPS);
                    }
                }
                ImGui::TextDisabled("Solo adventurer — form a party to display group unit frames & ready checks.");
            }
            else
            {
                if (localPlayer && m_gameplaySession)
                {
                    const float selfPct = localPlayer->maxHealth > 0.0f
                                              ? std::clamp(localPlayer->health / localPlayer->maxHealth, 0.0f, 1.0f)
                                              : 0.0f;
                    m_partySystem->UpdateMemberHealth(activePartyId, m_gameplaySession->GetCharacterId(), selfPct);
                }

                ImGui::SameLine();
                ImGui::Text("(%d / %d)  |  State: %s", activeParty->GetMemberCount(), MMO::Party::MAX_SIZE,
                            activeParty->state == MMO::PartyState::ReadyCheck ? "READY CHECK" : "ACTIVE");
                nextButton("Ready Check");
                if (ImGui::SmallButton("Ready Check"))
                {
                    m_partySystem->StartReadyCheck(activePartyId, activeParty->leaderId);
                    m_partySystem->RespondReady(activePartyId, activeParty->leaderId, true);
                }

                const ImVec2 memberBarSz(px(230.0f), px(14.0f));
                for (const auto& m : activeParty->members)
                {
                    ImGui::Text("%s[%s] %-16s Lv%d", m.isLeader ? "* " : "  ", roleLabel(m.role), m.name.c_str(),
                                m.level);
                    continueRow(memberBarSz.x);
                    char pHp[32];
                    std::snprintf(pHp, sizeof(pHp), "%.0f%%%s", m.healthPercent * 100.0f, m.isReady ? " [RDY]" : "");
                    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, m.healthPercent <= 0.3f ? errCol : okCol);
                    ImGui::ProgressBar(std::clamp(m.healthPercent, 0.0f, 1.0f), memberBarSz, pHp);
                    ImGui::PopStyleColor();
                }
            }
        }

        ImGui::Separator();

        // --- World Boss, Dungeon & Professions ---
        if (m_gameplaySession && m_worldBossSystem)
        {
            ImGui::TextColored(accentCol, "WORLD BOSS & DUNGEON FINDER");
            const auto* bossDef = m_worldBossSystem->GetBossDef(1);
            const auto* bossInst = m_worldBossSystem->GetBossInstance(1);
            if (bossDef)
            {
                const float bossPct = (bossInst && bossInst->IsAlive()) ? bossInst->GetHealthPct() : 1.0f;
                char bossTxt[80];
                if (bossInst && bossInst->IsAlive())
                {
                    std::snprintf(bossTxt, sizeof(bossTxt), "%s — %.0f%% HP", bossDef->name.c_str(), bossPct * 100.0f);
                }
                else
                {
                    std::snprintf(bossTxt, sizeof(bossTxt), "%s (Dormant — click Strike to engage)",
                                  bossDef->name.c_str());
                }
                const ImVec2 bossBarSz(px(330.0f), px(16.0f));
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, errCol);
                ImGui::ProgressBar(bossPct, bossBarSz, bossTxt);
                ImGui::PopStyleColor();
                nextButton("Strike Boss");
                if (ImGui::SmallButton("Strike Boss"))
                {
                    m_gameplaySession->AttackWorldBoss(1);
                }
            }

            const auto& dState = m_gameplaySession->GetDungeonState();
            ImGui::Text("Dungeons Cleared: %d  |  Bosses Slain: %d  |  Achievements: %d pts", dState.dungeonsCompleted,
                        dState.bossesKilled, m_gameplaySession->GetAchievementState().totalPoints);
            if (ImGui::SmallButton("Gather Herbs"))
            {
                m_gameplaySession->Gather(10, 2);
            }
            nextButton("Craft Potion");
            if (ImGui::SmallButton("Craft Potion"))
            {
                m_gameplaySession->Craft(100);
            }
            nextButton("Enter Dungeon");
            if (ImGui::SmallButton("Enter Dungeon"))
            {
                m_gameplaySession->EnterDungeon(1);
            }
            nextButton("Defeat Dungeon Boss");
            if (ImGui::SmallButton("Defeat Dungeon Boss"))
            {
                m_gameplaySession->DefeatNextDungeonBoss();
            }
        }

        // --- Compact Chat Log ---
        if (m_chatSystem)
        {
            ImGui::Separator();
            const auto& history = m_chatSystem->GetHistory();
            ImGui::TextColored(accentCol, "SHARD CHAT (%zu messages)", history.size());
            const size_t start = history.size() > 4 ? (history.size() - 4) : 0;
            for (size_t i = start; i < history.size(); ++i)
            {
                ImGui::TextWrapped("[%s] %s", history[i].senderName.c_str(), history[i].text.c_str());
            }
        }

        if (ImGui::CollapsingHeader("Subsystem Diagnostics"))
        {
            m_worldSetup->RenderDebugUI();
            m_playerSystem->RenderDebugUI();
            m_chatSystem->RenderDebugUI();
            m_inventorySystem->RenderDebugUI();
            m_craftingSystem->RenderDebugUI();
            m_guildSystem->RenderDebugUI();
            m_tradingSystem->RenderDebugUI();
            m_partySystem->RenderDebugUI();
            m_achievementSystem->RenderDebugUI();
            m_reputationSystem->RenderDebugUI();
            m_dungeonSystem->RenderDebugUI();
            m_worldBossSystem->RenderDebugUI();
            m_gameplaySession->RenderDebugUI();
            if (m_persistenceSystem)
            {
                m_persistenceSystem->RenderDebugUI();
            }
            m_accountSystem->RenderDebugUI();
            m_characterSystem->RenderDebugUI();
        }
    }
    ImGui::End();
#endif
}

void SparkGameMMOModule::RegisterConsoleCommands()
{
    if (m_consoleCommandsRegistered)
    {
        return;
    }

    const auto regCmd = [this](std::string_view name, Spark::NativeConsoleCommandFn fn, bool sensitive = false)
    { Spark::NativeDiagnostics::ConsoleRegisterCommand(m_context, name, fn, this, "", "MMO", "", sensitive, this); };

    regCmd("mmo_status",
           [](const std::vector<std::string>&, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               if (!self->m_worldSetup)
               {
                   return "MMO module not initialized";
               }

               std::string status = "=== Spark MMO Status ===\n";
               status += "Areas: " + std::to_string(self->m_worldSetup->GetAreaCount()) + "\n";
               status += "Players: " + std::to_string(self->m_playerSystem->GetPlayerCount()) + "\n";
               status += "Chat channels: " + std::to_string(self->m_chatSystem->GetChannelCount()) + "\n";
               status += "Guilds: " + std::to_string(self->m_guildSystem->GetGuildCount()) + "\n";
               status += "Dungeons: " + std::to_string(self->m_dungeonSystem->GetDungeonCount()) + "\n";
               status += "Items: " + std::to_string(self->m_inventorySystem->GetItemCount()) + "\n";
               status += "Achievements: " + std::to_string(self->m_achievementSystem->GetAchievementCount()) + "\n";
               status += "DB: " + std::string(self->m_persistenceSystem ? "Connected" : "Offline") + "\n";
               status += self->m_worldSetup->GetWorldStatusString() + "\n";
               if (self->m_gameplaySession)
               {
                   status += self->m_gameplaySession->GetStatusString();
               }
               return status;
           });

    regCmd("mmo_play",
           [](const std::vector<std::string>&, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               if (self->m_loginUI)
               {
                   self->m_loginUI->SetState(MMO::LoginUIState::InGame);
               }
               return self->m_gameplaySession ? self->m_gameplaySession->GetStatusString()
                                              : "MMO gameplay session is unavailable";
           });

    regCmd("mmo_restart",
           [](const std::vector<std::string>&, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               if (self->m_loginUI)
               {
                   self->m_loginUI->SetState(MMO::LoginUIState::InGame);
               }
               return self->m_gameplaySession ? self->m_gameplaySession->ResetDemo()
                                              : "MMO gameplay session is unavailable";
           });

    regCmd("mmo_travel",
           [](const std::vector<std::string>& args, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               uint32_t areaId = 0;
               if (args.empty() || !ParseUint(args[0], areaId))
               {
                   return "Usage: mmo_travel <area-id>";
               }
               return self->m_gameplaySession->Travel(areaId);
           });

    regCmd("mmo_gather",
           [](const std::vector<std::string>& args, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               uint32_t itemId = 0;
               int count = 1;
               if (args.empty() || !ParseUint(args[0], itemId) ||
                   (args.size() > 1 && !ParsePositiveInt(args[1], count)))
               {
                   return "Usage: mmo_gather <material-item-id> [count]";
               }
               return self->m_gameplaySession->Gather(itemId, count);
           });

    regCmd("mmo_craft",
           [](const std::vector<std::string>& args, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               uint32_t recipeId = 0;
               if (args.empty() || !ParseUint(args[0], recipeId))
               {
                   return "Usage: mmo_craft <recipe-id>";
               }
               return self->m_gameplaySession->Craft(recipeId);
           });

    regCmd("mmo_use",
           [](const std::vector<std::string>& args, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               uint32_t itemId = 0;
               if (args.empty() || !ParseUint(args[0], itemId))
               {
                   return "Usage: mmo_use <item-id>";
               }
               return self->m_gameplaySession->UseItem(itemId);
           });

    regCmd("mmo_boss_attack",
           [](const std::vector<std::string>& args, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               uint32_t bossId = 0;
               if (args.empty() || !ParseUint(args[0], bossId))
               {
                   return "Usage: mmo_boss_attack <boss-id>";
               }
               return self->m_gameplaySession->AttackWorldBoss(bossId);
           });

    regCmd("mmo_dungeon_enter",
           [](const std::vector<std::string>& args, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               uint32_t dungeonId = 0;
               if (args.empty() || !ParseUint(args[0], dungeonId))
               {
                   return "Usage: mmo_dungeon_enter <dungeon-id>";
               }
               return self->m_gameplaySession->EnterDungeon(dungeonId);
           });

    regCmd("mmo_dungeon_boss",
           [](const std::vector<std::string>&, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               return self->m_gameplaySession->DefeatNextDungeonBoss();
           });

    regCmd("mmo_damage",
           [](const std::vector<std::string>& args, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               float amount = 0.0f;
               if (args.empty() || !ParsePositiveFloat(args[0], amount))
               {
                   return "Usage: mmo_damage <positive-amount>";
               }
               return self->m_gameplaySession->TakeDamage(amount);
           });

    regCmd("mmo_respawn",
           [](const std::vector<std::string>&, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               return self->m_gameplaySession->Respawn();
           });

    regCmd("mmo_inventory",
           [](const std::vector<std::string>&, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               return self->m_gameplaySession
                          ? self->m_inventorySystem->GetInventoryString(self->m_gameplaySession->GetInventory())
                          : "MMO gameplay session is unavailable";
           });

    regCmd("mmo_chat",
           [](const std::vector<std::string>& args, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               if (args.size() < 2)
               {
                   return "Usage: mmo_chat <channel> <message>";
               }

               std::string message;
               for (size_t i = 1; i < args.size(); ++i)
               {
                   if (i > 1)
                   {
                       message += " ";
                   }
                   message += args[i];
               }
               self->m_chatSystem->SendMessage(args[0], message);
               return "";
           });

    regCmd("mmo_areas",
           [](const std::vector<std::string>&, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               return self->m_worldSetup->GetAreaListString();
           });

    regCmd("mmo_players",
           [](const std::vector<std::string>&, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               return self->m_playerSystem->GetPlayerListString();
           });

    regCmd("mmo_guilds",
           [](const std::vector<std::string>&, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               return self->m_guildSystem->GetGuildListString();
           });

    regCmd("mmo_guild_create",
           [](const std::vector<std::string>& args, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               if (args.size() < 2)
               {
                   return "Usage: mmo_guild_create <name> <tag>";
               }
               uint32_t id = self->m_guildSystem->CreateGuild(args[0], args[1], 1, "Player");
               return id ? "Guild created (ID " + std::to_string(id) + ")" : "Failed";
           });

    regCmd("mmo_auctions",
           [](const std::vector<std::string>&, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               return self->m_tradingSystem->GetAuctionListString();
           });

    regCmd("mmo_dungeons",
           [](const std::vector<std::string>&, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               return self->m_dungeonSystem->GetDungeonListString();
           });

    regCmd("mmo_bosses",
           [](const std::vector<std::string>&, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               return self->m_worldBossSystem->GetBossStatusString();
           });

    regCmd("mmo_boss_spawn",
           [](const std::vector<std::string>& args, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               uint32_t id = 0;
               if (args.empty() || !ParseUint(args[0], id))
               {
                   return "Usage: mmo_boss_spawn <boss_id>";
               }
               return self->m_worldBossSystem->SpawnBoss(id) ? "Boss spawned!" : "Spawn failed";
           });

    regCmd("mmo_recipes",
           [](const std::vector<std::string>&, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               std::string result = "Crafting Recipes:\n";
               return result + "Total recipes: " + std::to_string(self->m_craftingSystem->GetRecipeCount());
           });

    regCmd("mmo_db_status",
           [](const std::vector<std::string>&, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               if (!self->m_persistenceSystem)
               {
                   return "Persistence system not available";
               }
               return self->m_persistenceSystem->GetStatusString();
           });

    regCmd(
        "mmo_register",
        [](const std::vector<std::string>& args, void* userData) -> std::string
        {
            auto* self = static_cast<SparkGameMMOModule*>(userData);
            if (args.size() < 2)
            {
                return "Usage: mmo_register <username> <password>";
            }
#ifdef ENABLE_NETWORKING
            if (self->m_sessionGate && self->m_context && self->m_context->GetNetwork() &&
                Spark::Net::NativeNetwork::InstanceGetRole(*self->m_context->GetNetwork()) ==
                    Spark::Net::NativeNetworkRole::Client)
            {
                MMO::SessionGateWire::Packet packet;
                packet.operation = MMO::SessionGateWire::Operation::Register;
                if (args[0].size() >= packet.username.size() || args[1].size() >= packet.password.size())
                {
                    return "Username or password too long";
                }
                const auto usernameLength = (std::min)(args[0].size(), packet.username.size() - 1);
                const auto passwordLength = (std::min)(args[1].size(), packet.password.size() - 1);
                std::copy_n(args[0].data(), usernameLength, packet.username.data());
                std::copy_n(args[1].data(), passwordLength, packet.password.data());
                const bool sent = self->m_sessionGate->Send(packet);
                Spark::SecureErase(packet.password.data(), packet.password.size());
                return sent ? "Registration sent" : "Registration unavailable";
            }
#endif
            auto result = self->m_accountSystem->Register(args[0], args[1]);
            return result.success ? "Account created (ID " + std::to_string(result.accountId) + ")"
                                  : "Error: " + result.errorMessage;
        },
        true);

    regCmd(
        "mmo_login",
        [](const std::vector<std::string>& args, void* userData) -> std::string
        {
            auto* self = static_cast<SparkGameMMOModule*>(userData);
            if (args.size() < 2)
            {
                return "Usage: mmo_login <username> <password>";
            }
#ifdef ENABLE_NETWORKING
            if (self->m_sessionGate && self->m_context && self->m_context->GetNetwork() &&
                Spark::Net::NativeNetwork::InstanceGetRole(*self->m_context->GetNetwork()) ==
                    Spark::Net::NativeNetworkRole::Client)
            {
                MMO::SessionGateWire::Packet packet;
                packet.operation = MMO::SessionGateWire::Operation::Login;
                if (args[0].size() >= packet.username.size() || args[1].size() >= packet.password.size())
                {
                    return "Username or password too long";
                }
                const auto usernameLength = (std::min)(args[0].size(), packet.username.size() - 1);
                const auto passwordLength = (std::min)(args[1].size(), packet.password.size() - 1);
                std::copy_n(args[0].data(), usernameLength, packet.username.data());
                std::copy_n(args[1].data(), passwordLength, packet.password.data());
                const bool sent = self->m_sessionGate->Send(packet);
                Spark::SecureErase(packet.password.data(), packet.password.size());
                return sent ? "Login sent" : "Login unavailable";
            }
#endif
            auto result = self->m_accountSystem->Login(args[0], args[1]);
            return result.success ? "Logged in" : "Error: " + result.errorMessage;
        },
        true);

    regCmd("mmo_online",
           [](const std::vector<std::string>&, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               return self->m_accountSystem->GetOnlineListString();
           });

#ifdef ENABLE_NETWORKING
    RegisterSessionConsoleCommands();
#endif

    regCmd("mmo_abilities",
           [](const std::vector<std::string>&, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               return self->m_engineSystems ? self->m_engineSystems->GetAbilitySummary() : "Engine systems not loaded";
           });

    regCmd("mmo_weather",
           [](const std::vector<std::string>&, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               return self->m_engineSystems ? self->m_engineSystems->GetWeatherStatus() : "Engine systems not loaded";
           });

    regCmd("mmo_cinematic",
           [](const std::vector<std::string>&, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               return self->m_engineSystems ? self->m_engineSystems->GetCinematicList() : "Engine systems not loaded";
           });

    regCmd("mmo_locale",
           [](const std::vector<std::string>&, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               return self->m_engineSystems ? self->m_engineSystems->GetLocaleStatus() : "Engine systems not loaded";
           });

    regCmd("mmo_characters",
           [](const std::vector<std::string>& args, void* userData) -> std::string
           {
               auto* self = static_cast<SparkGameMMOModule*>(userData);
               uint32_t acctId = 0;
               if (args.empty() || !ParseUint(args[0], acctId))
               {
                   return "Usage: mmo_characters <account_id>";
               }
               return self->m_characterSystem->GetCharacterListString(acctId);
           });

    regCmd("mmo_help",
           [](const std::vector<std::string>&, void*) -> std::string
           {
               return "MMO playable commands:\n"
                      "  mmo_play | mmo_restart | mmo_status\n"
                      "  mmo_travel <area-id> | mmo_areas | mmo_players\n"
                      "  mmo_gather <material-id> [count] | mmo_craft <recipe-id>\n"
                      "  mmo_use <item-id> | mmo_inventory | mmo_recipes\n"
                      "  mmo_boss_attack <boss-id> | mmo_bosses\n"
                      "  mmo_dungeon_enter <dungeon-id> | mmo_dungeon_boss | mmo_dungeons\n"
                      "  mmo_damage <amount> | mmo_respawn\n"
                      "  mmo_chat <channel> <message> | mmo_guilds | mmo_auctions\n"
                      "  mmo_register <user> <password> | mmo_login <user> <password>\n"
                      "  mmo_session_create <name> <race> <class> | mmo_session_enter <character-id>\n"
                      "  mmo_session_interact <character-id> | mmo_session_status\n"
                      "  mmo_online | mmo_characters <account-id> | mmo_db_status";
           });

    m_consoleCommandsRegistered = true;
}

void SparkGameMMOModule::UnregisterConsoleCommands()
{
    if (!m_consoleCommandsRegistered)
    {
        return;
    }

    constexpr const char* commandNames[]{
        "mmo_status",         "mmo_play",       "mmo_restart",        "mmo_travel",        "mmo_gather",
        "mmo_craft",          "mmo_use",        "mmo_boss_attack",    "mmo_dungeon_enter", "mmo_dungeon_boss",
        "mmo_damage",         "mmo_respawn",    "mmo_inventory",      "mmo_chat",          "mmo_areas",
        "mmo_players",        "mmo_guilds",     "mmo_guild_create",   "mmo_auctions",      "mmo_dungeons",
        "mmo_bosses",         "mmo_boss_spawn", "mmo_recipes",        "mmo_db_status",     "mmo_register",
        "mmo_login",          "mmo_online",     "mmo_session_create", "mmo_session_enter", "mmo_session_interact",
        "mmo_session_status", "mmo_abilities",  "mmo_weather",        "mmo_cinematic",     "mmo_locale",
        "mmo_characters",     "mmo_help",
    };
    for (const char* commandName : commandNames)
    {
        Spark::NativeDiagnostics::ConsoleUnregisterCommand(m_context, commandName, this);
    }
    m_consoleCommandsRegistered = false;
}
