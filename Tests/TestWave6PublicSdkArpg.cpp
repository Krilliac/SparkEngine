/**
 * @file TestWave6PublicSdkArpg.cpp
 * @brief Wave 6 (Shard 4): verify SparkGameARPG's pure SparkPublicSDK ABI v16 migration and 3D sanctuary showcase.
 *
 * Covers:
 * - Zero private SparkEngine/Source includes across GameModules/SparkGameARPG/Source
 * - Pure SparkPublicSDK CMakeLists.txt structure and negative INCLUDE_DIRECTORIES guard
 * - Asset reference manifest completeness (including Assets/Models/Plane.obj crypt floor and kit meshes)
 * - ARPGAbilityCatalog 4 abilities / 4 auras / 1 proc idempotent registration via NativeDiagnostics
 * - ARPGEngineSystems wiring through EventBus, IDestructionService, IWeatherService, AI, Animation, Coroutines
 * - Hero animation state machine transitions, coroutine recovery, superseding actions, and headless fallback
 * - ARPGSkillSystem cooldown enforcement through Spark::NativeBranchGuard
 * - ARPGHud runtime UI panel creation, live projection updates, hot-reload duplicate safety, and teardown
 * - ARPGDungeonSystem 11-prop crypt kit placement, atmospheric tints, reload rebuild, and clean teardown
 * - ARPGActorPresentation hero/monster mirroring, rank tints/scales, latched death/revival, and teardown
 * - Isometric sanctuary ARPG_MainCamera Euler framing (dead-center on {0, 1, -6}) and ARPG_CryptFloor setup
 * - Builtin state-validation rules (ARPG.DeadMobTargeting, ARPG.StaticBodyDynamic), ConfigureSaveSystem & ResolveSaveService
 * - Headless/null-service graceful degradation without crashes
 */

#include "TestFramework.h"

#include "Core/EngineContext.h"
#include "Engine/AI/AISystem.h"
#include "Engine/Animation/AnimationSystem.h"
#include "Engine/Coroutine/CoroutineScheduler.h"
#include "Engine/Destruction/DestructionSystem.h"
#include "Engine/ECS/Components.h"
#include "Engine/ECS/Components/AIComponents.h"
#include "Engine/ECS/Components/GameplayComponents.h"
#include "Engine/ECS/Components/PhysicsComponents.h"
#include "Engine/Gameplay/AbilitySystem.h"
#include "Engine/SaveSystem/SaveSystem.h"
#include "Engine/UI/UISystem.h"
#include "Graphics/WeatherSystem.h"

#include <Spark/EventSystem.h>
#include <Spark/ISaveService.h>
#include <Spark/IStateValidation.h>
#include <Spark/ITemplateSceneService.h>
#include <Spark/NativeDiagnostics.h>
#include <Spark/Version.h>

#ifdef SPARK_TEST_HAS_IMGUI
#include "../GameModules/SparkGameARPG/Source/Combat/ARPGCombatSystem.h"
#include "../GameModules/SparkGameARPG/Source/Core/ARPGAbilityCatalog.h"
#include "../GameModules/SparkGameARPG/Source/Core/ARPGEngineSystems.h"
#include "../GameModules/SparkGameARPG/Source/Demo/ARPGActorPresentation.h"
#include "../GameModules/SparkGameARPG/Source/Demo/ARPGDemoEncounter.h"
#include "../GameModules/SparkGameARPG/Source/Dungeon/ARPGDungeonSystem.h"
#include "../GameModules/SparkGameARPG/Source/Hero/ARPGHeroSystem.h"
#include "../GameModules/SparkGameARPG/Source/Loot/ARPGLootSystem.h"
#include "../GameModules/SparkGameARPG/Source/Monster/ARPGMonsterSystem.h"
#include "../GameModules/SparkGameARPG/Source/Skill/ARPGSkillSystem.h"
#include "../GameModules/SparkGameARPG/Source/UI/ARPGHud.h"
// Exercise the actual module lifecycle in this translation unit, without DLL entry points.
#define SPARK_ARPG_TEST_LIFECYCLE
#include "../GameModules/SparkGameARPG/Source/Core/Main.cpp"
#undef SPARK_ARPG_TEST_LIFECYCLE
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    std::string ReadWholeFile(const fs::path& path)
    {
        std::ifstream input(path, std::ios::in | std::ios::binary);
        if (!input.is_open())
        {
            return {};
        }
        return std::string{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }

    bool ExtractIncludePath(std::string_view line, std::string& outHeader)
    {
        size_t pos = 0;
        while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t'))
        {
            ++pos;
        }
        if (pos >= line.size() || line[pos] != '#')
        {
            return false;
        }
        ++pos;
        while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t'))
        {
            ++pos;
        }
        constexpr std::string_view kInclude = "include";
        if (line.substr(pos, kInclude.size()) != kInclude)
        {
            return false;
        }
        pos += kInclude.size();
        while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t'))
        {
            ++pos;
        }
        if (pos >= line.size() || (line[pos] != '"' && line[pos] != '<'))
        {
            return false;
        }
        const char closeChar = (line[pos] == '"') ? '"' : '>';
        ++pos;
        const size_t end = line.find(closeChar, pos);
        if (end == std::string_view::npos || end <= pos)
        {
            return false;
        }
        outHeader.assign(line.substr(pos, end - pos));
        return true;
    }

    EntityID FindNamedEntity(World& world, std::string_view name)
    {
        for (const EntityID entity : world.GetEntitiesWith<NameComponent>())
        {
            const auto* comp = world.GetComponent<NameComponent>(entity);
            if (comp && comp->name == name)
            {
                return entity;
            }
        }
        return entt::null;
    }

    void ExpectTintNear(const MeshRenderer& mesh, float r, float g, float b, float a)
    {
        EXPECT_NEAR(mesh.baseColorTint.x, r, 0.01f);
        EXPECT_NEAR(mesh.baseColorTint.y, g, 0.01f);
        EXPECT_NEAR(mesh.baseColorTint.z, b, 0.01f);
        EXPECT_NEAR(mesh.baseColorTint.w, a, 0.01f);
    }

    struct ScopedTempWorkingDir
    {
        fs::path previous = fs::current_path();
        fs::path root;
        std::string previousSaveDir = Spark::SaveSystem::GetInstance().GetSaveDirectory();

        explicit ScopedTempWorkingDir(const char* tag)
        {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            root = fs::temp_directory_path() / (std::string("spark-w6-arpg-") + tag + "-" + std::to_string(stamp));
            fs::create_directories(root);
            fs::current_path(root);
        }

        ~ScopedTempWorkingDir()
        {
            Spark::SaveSystem::GetInstance().SetSaveDirectory(previousSaveDir);
            std::error_code ec;
            fs::current_path(previous, ec);
            fs::remove_all(root, ec);
        }

        ScopedTempWorkingDir(const ScopedTempWorkingDir&) = delete;
        ScopedTempWorkingDir& operator=(const ScopedTempWorkingDir&) = delete;
    };

    /// Captures host state-validation callbacks without mutating the process-wide detector.
    struct CapturedRuleContext final : EngineContext, Spark::IStateValidation
    {
        Spark::StateCheckFn lastCheck;
        std::string lastRuleName;
        std::string lastCategory;
        Spark::StateViolationSeverity lastSeverity = Spark::StateViolationSeverity::Warning;

        Spark::IStateValidation* GetStateValidation() override { return this; }

        bool AddRule(std::string_view name, std::string_view category, Spark::StateViolationSeverity severity,
                     Spark::StateCheckFn fn) override
        {
            lastRuleName = std::string(name);
            lastCategory = std::string(category);
            lastSeverity = severity;
            lastCheck = std::move(fn);
            return true;
        }

        void RemoveRulesByCategory(std::string_view) override { lastCheck = {}; }
    };
} // namespace

TEST(Wave6PublicSdkArpg_ZeroPrivateEngineIncludesInSources)
{
    static_assert(SPARK_SDK_VERSION >= 16 && Spark::EngineContextVirtualCount == 99);

    const fs::path repoRoot(SPARK_TEST_SOURCE_DIR);
    const fs::path moduleSource = repoRoot / "GameModules" / "SparkGameARPG" / "Source";
    const fs::path engineSource = repoRoot / "SparkEngine" / "Source";
    const fs::path sdkInclude = repoRoot / "SparkSDK" / "Include";

    ASSERT_TRUE(fs::is_directory(moduleSource));
    ASSERT_TRUE(fs::is_directory(engineSource));
    ASSERT_TRUE(fs::is_directory(sdkInclude));

    size_t scannedFiles = 0;
    std::vector<std::string> privateIncludeViolations;

    for (const auto& entry : fs::recursive_directory_iterator(moduleSource))
    {
        if (!entry.is_regular_file())
        {
            continue;
        }
        const std::string ext = entry.path().extension().string();
        if (ext != ".h" && ext != ".hpp" && ext != ".cpp")
        {
            continue;
        }
        ++scannedFiles;

        std::ifstream file(entry.path());
        ASSERT_TRUE(file.is_open());

        std::string line;
        size_t lineNumber = 0;
        while (std::getline(file, line))
        {
            ++lineNumber;
            std::string header;
            if (!ExtractIncludePath(line, header))
            {
                continue;
            }

            const bool resolvesLocally =
                fs::exists(entry.path().parent_path() / header) || fs::exists(moduleSource / header);
            const bool resolvesInPublicSdk =
                fs::exists(sdkInclude / header) || fs::exists(sdkInclude / "Spark" / header);
            const bool resolvesInPrivateEngine = fs::exists(engineSource / header);

            if (resolvesInPrivateEngine && !resolvesLocally && !resolvesInPublicSdk)
            {
                privateIncludeViolations.push_back(entry.path().filename().string() + ":" + std::to_string(lineNumber) +
                                                   " -> " + header);
            }
        }
    }

    EXPECT_GE(scannedFiles, size_t{20});
    EXPECT_EQ(privateIncludeViolations.size(), size_t{0});
}

TEST(Wave6PublicSdkArpg_CMakeListsUsesPurePublicSdkAndGuard)
{
    const fs::path cmakePath = fs::path(SPARK_TEST_SOURCE_DIR) / "GameModules" / "SparkGameARPG" / "CMakeLists.txt";
    const std::string content = ReadWholeFile(cmakePath);
    ASSERT_FALSE(content.empty());

    EXPECT_STR_CONTAINS(content, "COMPONENTS GameModules");
    EXPECT_STR_CONTAINS(content, "SPARK_ENGINE_INCLUDE_DIR");
    EXPECT_STR_CONTAINS(content, "spark_add_game_module(SparkGameARPG");
    EXPECT_STR_CONTAINS(content, "INCLUDE_DIRECTORIES");
    EXPECT_STR_CONTAINS(content, "FATAL_ERROR");
    EXPECT_STR_CONTAINS(content, "SparkEngine/Source");
    EXPECT_STR_CONTAINS(content, "ThirdParty");
    EXPECT_STR_CONTAINS(content, "spark_stage_game_module_content(SparkGameARPG");

    EXPECT_EQ(content.find("ENGINE_SOURCE_DIR"), std::string::npos);
    EXPECT_EQ(content.find("SparkEngineLib"), std::string::npos);
    EXPECT_EQ(content.find("THIRDPARTY_INCLUDE_DIRS"), std::string::npos);
    EXPECT_EQ(content.find("SparkEngineInterface"), std::string::npos);
    EXPECT_EQ(content.find("Jolt"), std::string::npos);
    EXPECT_EQ(content.find("miniz"), std::string::npos);
    EXPECT_EQ(content.find("tinyobjloader"), std::string::npos);
}

TEST(Wave6PublicSdkArpg_MainSourceWiresSdkServicesAndShowcase)
{
    const fs::path repoRoot(SPARK_TEST_SOURCE_DIR);
    const std::string mainContent =
        ReadWholeFile(repoRoot / "GameModules" / "SparkGameARPG" / "Source" / "Core" / "Main.cpp");
    ASSERT_FALSE(mainContent.empty());

    EXPECT_STR_CONTAINS(mainContent, "Spark/NativeInput.h");
    EXPECT_STR_CONTAINS(mainContent, "Spark/NativeDiagnostics.h");
    EXPECT_STR_CONTAINS(mainContent, "ResolveSaveService");
    EXPECT_STR_CONTAINS(mainContent, "ConfigureSaveSystem");
    EXPECT_STR_CONTAINS(mainContent, "AddBuiltinStateRule");
    EXPECT_STR_CONTAINS(mainContent, "DeadAIStillHasTarget");
    EXPECT_STR_CONTAINS(mainContent, "DeadDynamicBodyHighSpeed");
    EXPECT_STR_CONTAINS(mainContent, "WorldEnsureMainCamera");

    const std::string manifestContent =
        ReadWholeFile(repoRoot / "GameModules" / "SparkGameARPG" / "asset-references.json");
    EXPECT_STR_CONTAINS(manifestContent, "Assets/Models/Plane.obj");
    EXPECT_TRUE(fs::is_regular_file(repoRoot / "Assets" / "Models" / "Plane.obj"));
}

#ifdef SPARK_TEST_HAS_IMGUI

namespace
{
    using namespace ARPG;

    struct ArpgTestContext : EngineContext
    {
        bool headless = false;
        bool IsHeadless() const override { return headless; }
        Spark::ITemplateSceneService* GetTemplateSceneService() override { return nullptr; }
        Spark::IStateValidation* GetStateValidation() override { return nullptr; }
        Spark::IConsole* GetConsole() override { return nullptr; }
    };

    struct LiveArpgBundle
    {
        World world;
        ArpgTestContext context;
        ARPGHeroSystem heroes;
        ARPGCombatSystem combat;
        ARPGLootSystem loot;
        ARPGDungeonSystem dungeon;
        ARPGSkillSystem skills;
        ARPGMonsterSystem monsters;
        ARPGDemoEncounter encounter;
        ARPGActorPresentation actors;
        EntityID foreignSentinel = entt::null;

        bool Start(bool attachWorld = true)
        {
            if (attachWorld)
            {
                foreignSentinel = world.CreateEntity("Foreign_Host_Sentinel");
                context.SetWorld(&world);
            }
            const bool ok = heroes.Initialize(&context) && combat.Initialize(&context) && loot.Initialize(&context) &&
                            dungeon.Initialize(&context) && skills.Initialize(&context, &heroes) &&
                            monsters.Initialize(&context) &&
                            encounter.Initialize(&heroes, &combat, &loot, &dungeon, &skills, &monsters) &&
                            actors.Initialize(&context, &encounter, &monsters);
            return ok;
        }

        void Stop()
        {
            actors.Shutdown();
            encounter.Shutdown();
            monsters.Shutdown();
            skills.Shutdown();
            dungeon.Shutdown();
            loot.Shutdown();
            combat.Shutdown();
            heroes.Shutdown();
            context.SetWorld(nullptr);
        }

        ~LiveArpgBundle() { Stop(); }
    };
} // namespace

TEST(Wave6PublicSdkArpg_AbilityCatalogIdempotentRegistration)
{
    auto& abilities = Spark::Gameplay::AbilitySystem::GetInstance();
    abilities.Shutdown();
    abilities.Initialize(nullptr);

    // First registration populates 4 abilities, 4 auras, and 1 proc.
    ARPGAbilityCatalog::Register(abilities);
    EXPECT_EQ(abilities.GetRegisteredAbilityCount(), 4);
    EXPECT_EQ(abilities.GetRegisteredAuraCount(), 4);

    const auto* fireball = abilities.GetAbilityDef(ARPGAbilityCatalog::FIREBALL_ABILITY_ID);
    const auto* whirlwind = abilities.GetAbilityDef(ARPGAbilityCatalog::WHIRLWIND_ABILITY_ID);
    const auto* skeleton = abilities.GetAbilityDef(ARPGAbilityCatalog::RAISE_SKELETON_ABILITY_ID);
    const auto* holyLight = abilities.GetAbilityDef(ARPGAbilityCatalog::HOLY_LIGHT_ABILITY_ID);
    ASSERT_TRUE(fireball != nullptr);
    ASSERT_TRUE(whirlwind != nullptr);
    ASSERT_TRUE(skeleton != nullptr);
    ASSERT_TRUE(holyLight != nullptr);
    EXPECT_EQ(fireball->name, std::string("ARPG Fireball"));
    EXPECT_EQ(whirlwind->name, std::string("ARPG Whirlwind"));
    EXPECT_EQ(skeleton->name, std::string("ARPG Raise Skeleton"));
    EXPECT_EQ(holyLight->name, std::string("ARPG Holy Light"));

    const auto* holyShield = abilities.GetAuraDef(ARPGAbilityCatalog::HOLY_SHIELD_AURA_ID);
    const auto* boneArmor = abilities.GetAuraDef(ARPGAbilityCatalog::BONE_ARMOR_AURA_ID);
    const auto* poison = abilities.GetAuraDef(ARPGAbilityCatalog::POISON_AURA_ID);
    const auto* fireMastery = abilities.GetAuraDef(ARPGAbilityCatalog::FIRE_MASTERY_AURA_ID);
    ASSERT_TRUE(holyShield != nullptr);
    ASSERT_TRUE(boneArmor != nullptr);
    ASSERT_TRUE(poison != nullptr);
    ASSERT_TRUE(fireMastery != nullptr);
    EXPECT_TRUE(fireMastery->isPermanent);
    EXPECT_EQ(poison->maxStacks, 3);

    // Second registration must be idempotent (hot-reload sentinel prevents duplicate entries).
    ARPGAbilityCatalog::Register(abilities);
    EXPECT_EQ(abilities.GetRegisteredAbilityCount(), 4);
    EXPECT_EQ(abilities.GetRegisteredAuraCount(), 4);

    abilities.Shutdown();
}

TEST(Wave6PublicSdkArpg_EngineSystemsWireEventDestructionAiAndWeather)
{
    LiveArpgBundle bundle;
    ASSERT_TRUE(bundle.Start(false));

    Spark::EventBus eventBus;
    Spark::AI::AISystem aiSystem;
    Spark::WeatherSystem weather;
    auto& destruction = Spark::DestructionSystem::GetInstance();
    auto& abilities = Spark::Gameplay::AbilitySystem::GetInstance();
    auto& animMgr = Spark::Animation::AnimationManager::GetInstance();
    auto& coroutines = Spark::CoroutineScheduler::GetInstance();

    destruction.Shutdown();
    destruction.Initialize();
    abilities.Shutdown();
    abilities.Initialize(&eventBus);

    bundle.context.SetEventBus(&eventBus);
    bundle.context.SetAI(&aiSystem);
    bundle.context.SetWeather(&weather);
    bundle.context.SetDestruction(&destruction);
    bundle.context.SetAbilities(&abilities);
    bundle.context.SetAnimation(&animMgr);
    bundle.context.SetCoroutineScheduler(&coroutines);

    ARPGEngineSystems engineSystems;
    ASSERT_TRUE(
        engineSystems.Initialize(&bundle.context, &bundle.heroes, &bundle.combat, &bundle.loot, &bundle.dungeon));

    // Destruction fracture patterns registered via IDestructionService
    EXPECT_TRUE(destruction.GetPattern("arpg_barrel") != nullptr);
    EXPECT_TRUE(destruction.GetPattern("arpg_urn") != nullptr);
    EXPECT_TRUE(destruction.GetPattern("arpg_wall") != nullptr);

    // Weather configured to Fog via IWeatherService
    EXPECT_TRUE(weather.GetTargetState().type == Spark::WeatherType::Fog);
    EXPECT_NEAR(weather.GetTargetState().intensity, 0.4f, 0.05f);

    // Combat behavior trees registered via NativeDiagnostics::RegisterCombatBehaviorTree
    EXPECT_EQ(aiSystem.GetRegisteredBehaviorCount(), size_t{3});

    // EventBus EntityKilledEvent awards hero XP and rolls a loot drop
    const uint32_t heroId = bundle.encounter.GetState().heroId;
    const uint32_t xpBefore = bundle.heroes.GetHero(heroId)->experience;
    const size_t dropsBefore = bundle.loot.GetGeneratedItemCount();
    eventBus.Publish(Spark::EntityKilledEvent{9001u, heroId, "Sword"});
    EXPECT_GT(bundle.heroes.GetHero(heroId)->experience, xpBefore);
    EXPECT_EQ(bundle.loot.GetGeneratedItemCount(), dropsBefore + 1u);

    // Shutdown cleanly unsubscribes EventBus handlers
    engineSystems.Shutdown();
    EXPECT_EQ(aiSystem.GetRegisteredBehaviorCount(), size_t{0});
    EXPECT_FALSE(aiSystem.UnregisterBehavior("arpg_melee_chase"));
    EXPECT_FALSE(aiSystem.UnregisterBehavior("arpg_ranged_kite"));
    EXPECT_FALSE(aiSystem.UnregisterBehavior("arpg_boss_phases"));
    const size_t dropsAfterShutdown = bundle.loot.GetGeneratedItemCount();
    eventBus.Publish(Spark::EntityKilledEvent{9002u, heroId, "Sword"});
    EXPECT_EQ(bundle.loot.GetGeneratedItemCount(), dropsAfterShutdown);

    destruction.Shutdown();
    abilities.Shutdown();
}

TEST(Wave6PublicSdkArpg_HeroAnimStateMachineAndCoroutineRecovery)
{
    auto& scheduler = Spark::CoroutineScheduler::GetInstance();
    scheduler.StopAll();
    scheduler.Update(0.0f);

    LiveArpgBundle bundle;
    ASSERT_TRUE(bundle.Start(false));
    auto& animMgr = Spark::Animation::AnimationManager::GetInstance();
    bundle.context.SetAnimation(&animMgr);
    bundle.context.SetCoroutineScheduler(&scheduler);

    ARPGEngineSystems engineSystems;
    ASSERT_TRUE(
        engineSystems.Initialize(&bundle.context, &bundle.heroes, &bundle.combat, &bundle.loot, &bundle.dungeon));

    EXPECT_TRUE(engineSystems.HasEngineAnimationBridge());
    EXPECT_EQ(engineSystems.GetHeroAnimationState(), std::string("Idle"));
    EXPECT_FALSE(engineSystems.IsHeroActionActive());

    // Attack transitions to Attack, then Cast supersedes Attack and delays recovery to Cast's duration.
    engineSystems.PlayHeroAction(ARPGHeroAction::BasicAttack);
    EXPECT_EQ(engineSystems.GetHeroAnimationState(), std::string("Attack"));
    EXPECT_TRUE(engineSystems.IsHeroActionActive());
    engineSystems.Update(0.10f);
    scheduler.Update(0.20f);

    engineSystems.PlayHeroAction(ARPGHeroAction::Cast);
    EXPECT_EQ(engineSystems.GetHeroAnimationState(), std::string("Cast"));
    scheduler.Update(0.44f);
    EXPECT_EQ(engineSystems.GetHeroAnimationState(), std::string("Cast"));
    scheduler.Update(0.25f);
    EXPECT_EQ(engineSystems.GetHeroAnimationState(), std::string("Idle"));
    EXPECT_FALSE(engineSystems.IsHeroActionActive());

    engineSystems.Shutdown();
    EXPECT_EQ(engineSystems.GetHeroAnimationState(), std::string(""));

    // Without a coroutine scheduler, deterministic local recovery returns to Idle via Update().
    bundle.context.SetCoroutineScheduler(nullptr);
    ASSERT_TRUE(
        engineSystems.Initialize(&bundle.context, &bundle.heroes, &bundle.combat, &bundle.loot, &bundle.dungeon));
    engineSystems.PlayHeroAction(ARPGHeroAction::BasicAttack);
    EXPECT_EQ(engineSystems.GetHeroAnimationState(), std::string("Attack"));
    engineSystems.Update(0.40f);
    EXPECT_EQ(engineSystems.GetHeroAnimationState(), std::string("Attack"));
    engineSystems.Update(0.10f);
    EXPECT_EQ(engineSystems.GetHeroAnimationState(), std::string("Idle"));
    engineSystems.Shutdown();
}

TEST(Wave6PublicSdkArpg_SkillCooldownBranchGuardsEnforceAndRecover)
{
    ARPGHeroSystem heroes;
    ARPGSkillSystem skills;
    ASSERT_TRUE(heroes.Initialize(nullptr));
    ASSERT_TRUE(skills.Initialize(nullptr, &heroes));

    const uint32_t heroId = heroes.CreateHero("SorceressGuard", ARPGHeroClass::Sorceress);
    ASSERT_TRUE(heroId > 0u);
    const auto available = skills.GetAvailableSkills(ARPGHeroClass::Sorceress, 1);
    ASSERT_FALSE(available.empty());
    const SkillData* fireball = available.front();
    ASSERT_TRUE(fireball->cooldown > 0.0f);

    ASSERT_TRUE(skills.LearnSkill(heroId, fireball->skillId));
    EXPECT_TRUE(skills.UseSkill(heroId, fireball->skillId));
    // Immediate reuse blocked by cooldown guard
    EXPECT_FALSE(skills.UseSkill(heroId, fireball->skillId));

    // Partial cooldown tick still blocks reuse
    skills.Update(fireball->cooldown * 0.5f);
    EXPECT_FALSE(skills.UseSkill(heroId, fireball->skillId));

    // Full cooldown expiry allows reuse again
    skills.Update(fireball->cooldown * 0.6f);
    EXPECT_TRUE(skills.UseSkill(heroId, fireball->skillId));

    skills.Shutdown();
    heroes.Shutdown();
}

TEST(Wave6PublicSdkArpg_HudPanelProjectsUpdatesAndCleansUp)
{
    LiveArpgBundle bundle;
    ASSERT_TRUE(bundle.Start(false));

    Spark::UI::UISystem ui;
    ui.Initialize(1280, 720);

    ARPGHud hud;
    EXPECT_FALSE(hud.Initialize(nullptr));
    ASSERT_TRUE(hud.Initialize(&ui));

    const ARPGHudModel initial = BuildHudModel(bundle.encounter, bundle.dungeon, bundle.skills);
    hud.Apply(initial);

    const auto* floorLabel = dynamic_cast<const Spark::UI::UILabel*>(ui.GetCanvas().FindWidget(ARPGHud::LabelNames[0]));
    const auto* heroLabel = dynamic_cast<const Spark::UI::UILabel*>(ui.GetCanvas().FindWidget(ARPGHud::LabelNames[1]));
    const auto* targetLabel =
        dynamic_cast<const Spark::UI::UILabel*>(ui.GetCanvas().FindWidget(ARPGHud::LabelNames[4]));
    const auto* hpBar = dynamic_cast<const Spark::UI::UIProgressBar*>(ui.GetCanvas().FindWidget(ARPGHud::BarNames[0]));
    const auto* targetBar =
        dynamic_cast<const Spark::UI::UIProgressBar*>(ui.GetCanvas().FindWidget(ARPGHud::BarNames[2]));
    ASSERT_TRUE(floorLabel != nullptr);
    ASSERT_TRUE(heroLabel != nullptr);
    ASSERT_TRUE(targetLabel != nullptr);
    ASSERT_TRUE(hpBar != nullptr);
    ASSERT_TRUE(targetBar != nullptr);

    EXPECT_STR_CONTAINS(floorLabel->GetText(), "Floor 1");
    EXPECT_STR_CONTAINS(heroLabel->GetText(), initial.heroName);
    EXPECT_STR_CONTAINS(targetLabel->GetText(), initial.targetName);
    EXPECT_NEAR(hpBar->GetValue(), 1.0f, 0.01f);
    EXPECT_NEAR(targetBar->GetValue(), 1.0f, 0.01f);

    // Damage the target and re-project: target bar drops below 1.0
    ASSERT_TRUE(bundle.encounter.BasicAttack());
    hud.Apply(BuildHudModel(bundle.encounter, bundle.dungeon, bundle.skills));
    EXPECT_LT(targetBar->GetValue(), 1.0f);

    // Shutdown removes all panel widgets cleanly
    hud.Shutdown();
    EXPECT_TRUE(ui.GetCanvas().FindWidget(ARPGHud::PanelName) == nullptr);
    EXPECT_TRUE(ui.GetCanvas().FindWidget(ARPGHud::LabelNames[0]) == nullptr);
}

TEST(Wave6PublicSdkArpg_DungeonCryptKitTintsAndTeardownPreserveForeign)
{
    LiveArpgBundle bundle;
    ASSERT_TRUE(bundle.Start(true));

    const auto& kit = bundle.dungeon.GetCryptKitEntities();
    ASSERT_EQ(kit.size(), size_t{11});

    const EntityID portal = FindNamedEntity(bundle.world, "Crypt_PortalGate");
    const EntityID lootPile = FindNamedEntity(bundle.world, "Crypt_LootPile");
    const EntityID urnWest = FindNamedEntity(bundle.world, "Crypt_Urn_West");
    ASSERT_TRUE(portal != entt::null);
    ASSERT_TRUE(lootPile != entt::null);
    ASSERT_TRUE(urnWest != entt::null);

    const auto* portalMesh = bundle.world.GetComponent<MeshRenderer>(portal);
    const auto* lootMesh = bundle.world.GetComponent<MeshRenderer>(lootPile);
    const auto* urnMesh = bundle.world.GetComponent<MeshRenderer>(urnWest);
    ASSERT_TRUE(portalMesh != nullptr && lootMesh != nullptr && urnMesh != nullptr);

    EXPECT_EQ(portalMesh->meshPath, std::string("Assets/Models/ARPG/Kit/portal_gate.obj"));
    EXPECT_GT(portalMesh->emissive, 0.5f);
    ExpectTintNear(*portalMesh, 0.35f, 0.78f, 1.0f, 1.0f);
    ExpectTintNear(*lootMesh, 0.98f, 0.78f, 0.22f, 1.0f);
    ExpectTintNear(*urnMesh, 0.76f, 0.44f, 0.28f, 1.0f);

    // Teardown removes ARPG props & actors while leaving foreign host entities untouched
    bundle.actors.Shutdown();
    bundle.dungeon.Shutdown();
    EXPECT_EQ(bundle.world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(bundle.world.GetRegistry().valid(bundle.foreignSentinel));
}

TEST(Wave6PublicSdkArpg_ActorPresentationTintsScalesAndLatchedDeaths)
{
    LiveArpgBundle bundle;
    ASSERT_TRUE(bundle.Start(true));

    const auto heroEntity = bundle.actors.GetHeroEntity();
    ASSERT_TRUE(heroEntity.has_value());
    const auto* heroMesh = bundle.world.GetComponent<MeshRenderer>(static_cast<EntityID>(*heroEntity));
    ASSERT_TRUE(heroMesh != nullptr);
    ExpectTintNear(*heroMesh, 0.28f, 0.68f, 0.98f, 1.0f);

    const uint32_t targetId = bundle.encounter.GetState().targetMonsterId;
    const auto monsterEntity = bundle.actors.GetMonsterEntity(targetId);
    ASSERT_TRUE(monsterEntity.has_value());
    const auto* monsterMesh = bundle.world.GetComponent<MeshRenderer>(static_cast<EntityID>(*monsterEntity));
    ASSERT_TRUE(monsterMesh != nullptr);
    ExpectTintNear(*monsterMesh, 0.88f, 0.22f, 0.24f, 1.0f);

    // Spawn a boss monster and verify violet tint and larger scale in the boss arena
    const uint32_t bossId = bundle.monsters.SpawnBoss(5).monsterId;
    ASSERT_TRUE(bossId > 0u);
    bundle.actors.SyncActors();
    const auto bossEntity = bundle.actors.GetMonsterEntity(bossId);
    ASSERT_TRUE(bossEntity.has_value());
    const auto* bossMesh = bundle.world.GetComponent<MeshRenderer>(static_cast<EntityID>(*bossEntity));
    const auto* bossTransform = bundle.world.GetComponent<Transform>(static_cast<EntityID>(*bossEntity));
    ASSERT_TRUE(bossMesh != nullptr && bossTransform != nullptr);
    ExpectTintNear(*bossMesh, 0.62f, 0.24f, 0.98f, 1.0f);
    EXPECT_NEAR(bossTransform->position.z, -10.5f, 0.01f);
    EXPECT_GT(bossTransform->scale.y, 1.5f);

    // Latched death sets both isDead and deathProcessed; revival clears both
    HeroData* hero = bundle.heroes.GetHero(bundle.encounter.GetState().heroId);
    ASSERT_TRUE(hero != nullptr);
    hero->health = 0.0f;
    bundle.actors.SyncActors();
    const auto* heroHealth = bundle.world.GetComponent<HealthComponent>(static_cast<EntityID>(*heroEntity));
    ASSERT_TRUE(heroHealth != nullptr);
    EXPECT_TRUE(heroHealth->isDead);
    EXPECT_TRUE(heroHealth->deathProcessed);

    hero->health = hero->maxHealth;
    bundle.actors.SyncActors();
    EXPECT_FALSE(heroHealth->isDead);
    EXPECT_FALSE(heroHealth->deathProcessed);
}

TEST(Wave6PublicSdkArpg_IsometricMainCameraAndCryptFloorFramingAndTeardown)
{
    World world;
    const EntityID foreign = world.CreateEntity("Foreign_Sentinel");

    // Stage the dark-slate crypt floor and three-quarter isometric sanctuary camera using the exact
    // NativeDiagnostics bridge calls used by SparkGameARPGModule::EnsureDungeonShowcase.
    const uint32_t floorId = Spark::NativeDiagnostics::WorldCreateEntity(world, "ARPG_CryptFloor");
    const float floorPos[3] = {0.0f, -0.035f, -7.0f};
    const float floorRot[3] = {0.0f, 0.0f, 0.0f};
    const float floorScale[3] = {24.0f, 1.0f, 26.0f};
    Spark::NativeDiagnostics::WorldSetTransform(world, floorId, floorPos, floorRot, floorScale);
    Spark::NativeDiagnostics::WorldSetMesh(world, floorId, "Assets/Models/Plane.obj", 0.0f, true);
    Spark::NativeDiagnostics::WorldSetMeshTint(world, floorId, 0.18f, 0.20f, 0.26f, 1.0f);

    constexpr float kRadToDeg = 57.29577951308232f;
    constexpr float kDegToRad = 0.017453292519943295f;
    constexpr float camPos[3] = {7.5f, 13.5f, 6.5f};
    constexpr float targetPos[3] = {0.0f, 1.0f, -6.0f};
    const float dx = targetPos[0] - camPos[0];
    const float dy = targetPos[1] - camPos[1];
    const float dz = targetPos[2] - camPos[2];
    const float horiz = std::hypot(dx, dz);
    const float pitchDeg = std::atan2(-dy, horiz) * kRadToDeg;
    const float yawDeg = std::atan2(dx, dz) * kRadToDeg;
    const float camRot[3] = {pitchDeg, yawDeg, 0.0f};

    const uint32_t camId =
        Spark::NativeDiagnostics::WorldEnsureMainCamera(world, "ARPG_MainCamera", camPos, camRot, 52.0f, 0.2f, 400.0f);
    ASSERT_TRUE(Spark::NativeDiagnostics::WorldIsEntityValid(world, camId));

    const auto* cam = world.GetComponent<Camera>(static_cast<EntityID>(camId));
    const auto* camTr = world.GetComponent<Transform>(static_cast<EntityID>(camId));
    const auto* floorMesh = world.GetComponent<MeshRenderer>(static_cast<EntityID>(floorId));
    ASSERT_TRUE(cam != nullptr && camTr != nullptr && floorMesh != nullptr);

    EXPECT_TRUE(cam->isMainCamera);
    EXPECT_NEAR(cam->fov, 52.0f, 0.01f);
    EXPECT_NEAR(cam->nearPlane, 0.2f, 0.01f);
    EXPECT_NEAR(cam->farPlane, 400.0f, 0.01f);
    EXPECT_EQ(floorMesh->meshPath, std::string("Assets/Models/Plane.obj"));
    ExpectTintNear(*floorMesh, 0.18f, 0.20f, 0.26f, 1.0f);

    // Verify LH Euler forward vector points dead-center from camPos toward targetPos {0, 1, -6}.
    const float p = camTr->rotation.x * kDegToRad;
    const float y = camTr->rotation.y * kDegToRad;
    const float fwdX = std::cos(p) * std::sin(y);
    const float fwdY = -std::sin(p);
    const float fwdZ = std::cos(p) * std::cos(y);
    const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
    EXPECT_NEAR(fwdX, dx / len, 0.002f);
    EXPECT_NEAR(fwdY, dy / len, 0.002f);
    EXPECT_NEAR(fwdZ, dz / len, 0.002f);

    const auto cameras = Spark::NativeDiagnostics::WorldGetCameraEntities(world);
    EXPECT_EQ(cameras.size(), size_t{1});
    EXPECT_EQ(cameras.front(), camId);

    // Clean teardown removes floor + camera while leaving foreign entities intact
    Spark::NativeDiagnostics::WorldDestroyEntity(world, camId);
    Spark::NativeDiagnostics::WorldDestroyEntity(world, floorId);
    EXPECT_EQ(world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(world.GetRegistry().valid(foreign));
}

TEST(Wave6PublicSdkArpg_BuiltinStateRulesAndSaveServiceResolution)
{
    ScopedTempWorkingDir tempDir("rules_saves");

    CapturedRuleContext context;
    auto* scene = context.GetTemplateSceneService();
    ASSERT_TRUE(scene != nullptr);

    World world;
    const EntityID hero = world.CreateEntity("ARPG_Hero");
    const EntityID deadMob = world.CreateEntity("ARPG_DeadMob");
    world.AddComponent<HealthComponent>(deadMob).isDead = true;
    world.AddComponent<AIComponent>(deadMob).targetEntity = hero;

    const EntityID deadFast = world.CreateEntity("ARPG_DeadFast");
    world.AddComponent<HealthComponent>(deadFast).isDead = true;
    auto& rb = world.AddComponent<RigidBodyComponent>(deadFast);
    rb.type = RigidBodyComponent::Type::Dynamic;
    rb.mass = 2.0f;
    rb.linearVelocity = {10.0f, 0.0f, 0.0f};

    ASSERT_TRUE(scene->AddBuiltinStateRule("ARPG.DeadMobTargeting", "ARPG",
                                           static_cast<uint8_t>(Spark::StateViolationSeverity::Error),
                                           Spark::BuiltinStateRuleKind::DeadAIStillHasTarget));
    ASSERT_TRUE(static_cast<bool>(context.lastCheck));
    {
        std::vector<Spark::StateViolation> violations;
        context.lastCheck(world, violations);
        ASSERT_EQ(violations.size(), size_t{1});
        EXPECT_EQ(violations[0].ruleName, std::string("ARPG.DeadMobTargeting"));
        EXPECT_EQ(violations[0].entityId, static_cast<uint32_t>(deadMob));
    }

    ASSERT_TRUE(scene->AddBuiltinStateRule("ARPG.StaticBodyDynamic", "ARPG",
                                           static_cast<uint8_t>(Spark::StateViolationSeverity::Warning),
                                           Spark::BuiltinStateRuleKind::DeadDynamicBodyHighSpeed));
    ASSERT_TRUE(static_cast<bool>(context.lastCheck));
    {
        std::vector<Spark::StateViolation> violations;
        context.lastCheck(world, violations);
        ASSERT_EQ(violations.size(), size_t{1});
        EXPECT_EQ(violations[0].ruleName, std::string("ARPG.StaticBodyDynamic"));
        EXPECT_EQ(violations[0].entityId, static_cast<uint32_t>(deadFast));
    }

    // ConfigureSaveSystem + NativeDiagnostics::ResolveSaveService
    auto& saveSystem = Spark::SaveSystem::GetInstance();
    saveSystem.SetFileCache(nullptr);
    context.SetSaveSystem(&saveSystem);
    ASSERT_TRUE(scene->ConfigureSaveSystem("Saves/ARPG", 5));
    EXPECT_TRUE(fs::is_directory("Saves/ARPG"));

    Spark::ISaveService* resolvedSave = Spark::NativeDiagnostics::ResolveSaveService(&context);
    ASSERT_TRUE(resolvedSave != nullptr);
    EXPECT_EQ(resolvedSave->GetSaveDirectory(), std::string("Saves/ARPG"));
}

TEST(Wave6PublicSdkArpg_HeadlessNullServicesDegradeGracefully)
{
    EngineContext bareContext;
    ARPGHeroSystem heroes;
    ARPGCombatSystem combat;
    ARPGLootSystem loot;
    ARPGDungeonSystem dungeon;
    ARPGSkillSystem skills;
    ARPGMonsterSystem monsters;
    ARPGEngineSystems engineSystems;
    ARPGDemoEncounter encounter;
    ARPGActorPresentation actors;

    ASSERT_TRUE(heroes.Initialize(&bareContext));
    ASSERT_TRUE(combat.Initialize(&bareContext));
    ASSERT_TRUE(loot.Initialize(&bareContext));
    ASSERT_TRUE(dungeon.Initialize(&bareContext));
    ASSERT_TRUE(skills.Initialize(&bareContext, &heroes));
    ASSERT_TRUE(monsters.Initialize(&bareContext));
    ASSERT_TRUE(engineSystems.Initialize(&bareContext, &heroes, &combat, &loot, &dungeon));
    ASSERT_TRUE(encounter.Initialize(&heroes, &combat, &loot, &dungeon, &skills, &monsters));
    ASSERT_TRUE(actors.Initialize(&bareContext, &encounter, &monsters));

    EXPECT_FALSE(engineSystems.HasEngineAbilityBridge());
    EXPECT_FALSE(engineSystems.HasEngineAnimationBridge());
    EXPECT_TRUE(dungeon.GetCryptKitEntities().empty());
    EXPECT_FALSE(actors.GetHeroEntity().has_value());

    engineSystems.PlayHeroAction(ARPGHeroAction::BasicAttack);
    engineSystems.Update(0.5f);
    EXPECT_EQ(engineSystems.GetHeroAnimationState(), std::string("Idle"));

    EXPECT_TRUE(encounter.BasicAttack());
    actors.SyncActors();
    EXPECT_FALSE(actors.GetHeroEntity().has_value());

    actors.Shutdown();
    encounter.Shutdown();
    engineSystems.Shutdown();
    monsters.Shutdown();
    skills.Shutdown();
    dungeon.Shutdown();
    loot.Shutdown();
    combat.Shutdown();
    heroes.Shutdown();
}


TEST(Wave6PublicSdkArpg_OverlappingBehaviorTreesAndUrnLootRestoreOwners)
{
    LiveArpgBundle outgoing;
    LiveArpgBundle replacement;
    ASSERT_TRUE(outgoing.Start(false));
    ASSERT_TRUE(replacement.Start(false));
    World world;
    Spark::AI::AISystem ai;
    auto& destruction = Spark::DestructionSystem::GetInstance();
    destruction.Shutdown();
    destruction.Initialize();
    destruction.SetWorld(&world);
    outgoing.context.SetAI(&ai);
    replacement.context.SetAI(&ai);
    outgoing.context.SetDestruction(&destruction);
    replacement.context.SetDestruction(&destruction);
    ARPGEngineSystems first;
    ARPGEngineSystems second;
    ASSERT_TRUE(
        first.Initialize(&outgoing.context, &outgoing.heroes, &outgoing.combat, &outgoing.loot, &outgoing.dungeon));
    const auto destroyUrn = [&world, &destruction]()
    {
        const auto entity = world.CreateEntity("Test_Urn");
        world.AddComponent<Spark::DestructibleComponent>(entity).patternName = "arpg_urn";
        destruction.ForceDestroy(static_cast<uint32_t>(entity));
    };
    const size_t initial = outgoing.loot.GetGeneratedItemCount();
    destroyUrn();
    EXPECT_EQ(outgoing.loot.GetGeneratedItemCount(), initial + 1u);

    ASSERT_TRUE(second.Initialize(&replacement.context, &replacement.heroes, &replacement.combat, &replacement.loot,
                                  &replacement.dungeon));
    EXPECT_EQ(ai.GetRegisteredBehaviorCount(), size_t{3});
    const size_t replacementBefore = replacement.loot.GetGeneratedItemCount();
    destroyUrn();
    EXPECT_EQ(replacement.loot.GetGeneratedItemCount(), replacementBefore + 1u);
    EXPECT_EQ(outgoing.loot.GetGeneratedItemCount(), initial + 1u);

    // Failed staged candidate rolls back to the outgoing callbacks and behavior registrations.
    second.Shutdown();
    EXPECT_EQ(ai.GetRegisteredBehaviorCount(), size_t{3});
    destroyUrn();
    EXPECT_EQ(outgoing.loot.GetGeneratedItemCount(), initial + 2u);
    ASSERT_TRUE(second.Initialize(&replacement.context, &replacement.heroes, &replacement.combat, &replacement.loot,
                                  &replacement.dungeon));
    first.Shutdown();
    EXPECT_EQ(ai.GetRegisteredBehaviorCount(), size_t{3});
    destroyUrn();
    EXPECT_EQ(replacement.loot.GetGeneratedItemCount(), replacementBefore + 2u);
    second.Shutdown();
    EXPECT_EQ(ai.GetRegisteredBehaviorCount(), size_t{0});
    destroyUrn();
    EXPECT_EQ(outgoing.loot.GetGeneratedItemCount(), initial + 2u);
    EXPECT_EQ(replacement.loot.GetGeneratedItemCount(), replacementBefore + 2u);
    destruction.SetWorld(nullptr);
    destruction.Shutdown();
}

TEST(Wave6PublicSdkArpg_ModulePreservesHostCameraAndRecoversAfterOutgoingUnload)
{
    ArpgTestContext context;
    World world;
    context.SetWorld(&world);
    const auto host = world.CreateEntity("Host_MainCamera");
    world.AddComponent<Camera>(host).isMainCamera = true;
    SparkGameARPGModule module;
    ASSERT_TRUE(module.OnLoad(&context));
    EXPECT_TRUE(module.GetMainCameraEntity() == std::optional<uint32_t>{static_cast<uint32_t>(host)});
    module.OnUnload();
    EXPECT_TRUE(world.GetRegistry().valid(host));

    world.DestroyEntity(host);
    SparkGameARPGModule outgoing;
    SparkGameARPGModule replacement;
    ASSERT_TRUE(outgoing.OnLoad(&context));
    ASSERT_TRUE(replacement.OnLoad(&context));
    const auto oldCamera = outgoing.GetMainCameraEntity();
    ASSERT_TRUE(oldCamera.has_value());
    outgoing.OnUnload();
    EXPECT_FALSE(Spark::NativeDiagnostics::WorldIsEntityValid(world, *oldCamera));
    replacement.OnUpdate(0.016f);
    const auto newCamera = replacement.GetMainCameraEntity();
    ASSERT_TRUE(newCamera.has_value());
    EXPECT_TRUE(Spark::NativeDiagnostics::WorldIsEntityValid(world, *newCamera));
    EXPECT_NE(*newCamera, *oldCamera);
    replacement.OnUnload();
    EXPECT_TRUE(Spark::NativeDiagnostics::WorldGetCameraEntities(world).empty());
}

TEST(Wave6PublicSdkArpg_WorldSwapTeardownNeverDestroysReplacementEntities)
{
    ArpgTestContext context;
    World original;
    World replacement;
    context.SetWorld(&original);
    SparkGameARPGModule module;
    ASSERT_TRUE(module.OnLoad(&context));
    // A fresh World deliberately reuses numeric entity identifiers cached by every visual subsystem.
    const size_t entityCount = original.GetEntityCount();
    std::vector<EntityID> sentinels;
    for (size_t index = 0; index < entityCount; ++index)
    {
        sentinels.push_back(replacement.CreateEntity("Replacement_Sentinel"));
    }
    context.SetWorld(&replacement);
    module.OnUnload();
    EXPECT_EQ(replacement.GetEntityCount(), entityCount);
    for (const EntityID sentinel : sentinels)
    {
        EXPECT_TRUE(replacement.GetRegistry().valid(sentinel));
    }
}

TEST(Wave6PublicSdkArpg_HeadlessWorldKeepsGameplayWithoutVisualEntities)
{
    ArpgTestContext context;
    context.headless = true;
    World world;
    const EntityID sentinel = world.CreateEntity("Host_Sentinel");
    context.SetWorld(&world);
    SparkGameARPGModule module;
    ASSERT_TRUE(module.OnLoad(&context));
    module.OnUpdate(0.016f);
    EXPECT_FALSE(module.GetMainCameraEntity().has_value());
    EXPECT_FALSE(module.GetCryptFloorEntity().has_value());
    EXPECT_EQ(world.GetEntityCount(), size_t{1});
    module.OnUnload();
    EXPECT_TRUE(world.GetRegistry().valid(sentinel));
}

#endif // SPARK_TEST_HAS_IMGUI
