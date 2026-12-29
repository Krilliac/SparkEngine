/**
 * @file TestWave6Sdk16VisualScriptAndSparkGame.cpp
 * @brief Production-source coverage for the SDK v16 host bridges and both migrated showcases.
 *
 * The coordinator adds this file and the module implementation sources to SparkTests at intake.
 */
#include "TestFramework.h"

#include "Core/EngineContext.h"
#include "Engine/AI/AISystem.h"
#include "Engine/UI/UISystem.h"
#include "Engine/Coroutine/CoroutineScheduler.h"
#include "Engine/ECS/Components.h"
#include "Engine/Gameplay/AbilitySystem.h"
#include "Engine/Gameplay/QuestSystem.h"
#include "Engine/Dialogue/DialogueSystem.h"
#include "Audio/MusicManager.h"
#include "Engine/Localization/LocalizationSystem.h"
#include "Engine/SaveSystem/SaveSystem.h"
#include "Engine/Streaming/SeamlessAreaManager.h"
#include "Engine/World/TimeOfDaySystem.h"
#include "Graphics/WeatherSystem.h"
#include "../GameModules/SparkGame/Source/Core/GameplayShowcase.h"
#include "../GameModules/SparkGame/Source/Core/ShowcaseLocalization.h"
#include <Spark/ITemplateSceneService.h>
#include <Spark/NativeDiagnostics.h>
#include <Spark/NativePhysics.h>

#ifdef SPARK_ANGELSCRIPT_SUPPORT
#include "Engine/Scripting/AngelScriptEngine.h"
#include "Engine/ECS/Systems/ECSystems.h"
#include "../GameModules/SparkGameVisualScript/Source/Core/VisualScriptDemoRuntime.h"
#include "../GameModules/SparkGameVisualScript/Source/Core/VisualScriptDemoWorld.h"
#endif
#ifdef SPARK_TEST_HAS_PHYSICS
#include "Physics/PhysicsBody.h"
#include "Physics/PhysicsSystem.h"
#include "Physics/VehiclePhysics.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;
    using Diagnostics = Spark::NativeDiagnostics;

    struct Wave6Directory
    {
        fs::path root;
        Wave6Directory()
        {
            static std::atomic<unsigned> sequence{0};
            root = fs::temp_directory_path() /
                   ("spark-wave6-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                    std::to_string(sequence++));
            fs::create_directories(root);
        }
        ~Wave6Directory()
        {
            std::error_code error;
            fs::remove_all(root, error);
        }
    };

    struct Wave6WorkingDirectory
    {
        fs::path previous = fs::current_path();
        explicit Wave6WorkingDirectory(const fs::path& directory) { fs::current_path(directory); }
        ~Wave6WorkingDirectory()
        {
            std::error_code error;
            fs::current_path(previous, error);
        }
    };

    // Captures the actual host-produced callback, so no validation logic is duplicated in the fixture.
    struct Wave6Rules final : Spark::IStateValidation
    {
        Spark::StateCheckFn check;
        bool AddRule(std::string_view, std::string_view, Spark::StateViolationSeverity,
                     Spark::StateCheckFn callback) override
        {
            check = std::move(callback);
            return true;
        }
        void RemoveRulesByCategory(std::string_view) override { check = {}; }
    };

    struct Wave6Context : EngineContext
    {
        Wave6Rules rules;
        Spark::IStateValidation* GetStateValidation() override { return &rules; }
    };

    struct Wave6RuleFixture
    {
        World world;
        Wave6Context context;
        EntityID entity;
        Wave6RuleFixture() : entity(world.CreateEntity("VS_Wave6"))
        {
            context.SetWorld(&world);
            world.AddComponent<HealthComponent>(entity);
        }
        std::vector<Spark::StateViolation> Check(Spark::BuiltinStateRuleKind kind)
        {
            if (!context.GetTemplateSceneService()->AddBuiltinStateRule("Wave6.Rule", "Wave6", 1, kind))
                return {};
            std::vector<Spark::StateViolation> violations;
            context.rules.check(world, violations);
            return violations;
        }
    };

    EntityID Wave6Find(World& world, std::string_view name)
    {
        for (const auto entity : world.GetEntitiesWith<NameComponent>())
            if (world.GetComponent<NameComponent>(entity)->name == name)
                return entity;
        return entt::null;
    }

    struct Wave6ShowcaseFixture
    {
        struct Context final : EngineContext
        {
            bool headless = false;
            bool IsHeadless() const override { return headless; }
        };
        Wave6WorkingDirectory cwd{SPARK_TEST_SOURCE_DIR};
        Wave6Directory directory;
        World world;
        Spark::EventBus events;
        Context context;
        Spark::CoroutineScheduler& scheduler = Spark::CoroutineScheduler::GetInstance();
        Spark::SaveSystem& saves = Spark::SaveSystem::GetInstance();
        std::string previousSaveDirectory = saves.GetSaveDirectory();
        GameplayShowcase showcase;
        Wave6ShowcaseFixture()
        {
            scheduler.StopAll();
            context.SetWorld(&world);
            context.SetEventBus(&events);
            context.SetCoroutineScheduler(&scheduler);
        }
        ~Wave6ShowcaseFixture()
        {
            showcase.Shutdown();
            scheduler.StopAll();
            saves.SetSaveDirectory(previousSaveDirectory);
        }
        void Tick(unsigned ticks)
        {
            for (unsigned i = 0; i < ticks; ++i)
                scheduler.Update(1.0f / 64.0f);
        }
    };
} // namespace

TEST(Wave6Sdk16Core_TimeScaleAndPauseRejectInvalidValuesWithoutMutation)
{
    EngineContext context;
    auto* service = context.GetTemplateSceneService();
    EXPECT_EQ(service->GetTimeOfDay(), -1.0f);
    EXPECT_FALSE(service->SetTimeOfDayScale(1.0f, false));
    auto& time = Spark::TimeOfDaySystem::GetInstance();
    const float hour = time.GetTimeOfDay();
    const float scale = time.GetTimeScale();
    const bool paused = time.IsPaused();
    struct Restore
    {
        Spark::TimeOfDaySystem& time;
        float hour, scale;
        bool paused;
        ~Restore()
        {
            time.SetTimeOfDay(hour);
            time.SetTimeScale(scale);
            time.SetPaused(paused);
        }
    } restore{time, hour, scale, paused};
    context.SetTimeOfDay(&time);
    ASSERT_TRUE(service->SetTimeOfDay(13.5f));
    EXPECT_EQ(service->GetTimeOfDay(), 13.5f);
    ASSERT_TRUE(service->SetTimeOfDayScale(120.0f, true));
    EXPECT_EQ(time.GetTimeScale(), 120.0f);
    EXPECT_TRUE(time.IsPaused());
    for (float invalid : {-1.0f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()})
        EXPECT_FALSE(service->SetTimeOfDayScale(invalid, false));
    EXPECT_EQ(time.GetTimeScale(), 120.0f);
    EXPECT_TRUE(time.IsPaused());
    ASSERT_TRUE(service->SetTimeOfDayScale(0.0f, false));
    EXPECT_EQ(time.GetTimeScale(), 0.0f);
    EXPECT_FALSE(time.IsPaused());
}

TEST(Wave6Sdk16Core_WeatherNameAndMissingAudioAreSafe)
{
    EngineContext context;
    auto* service = context.GetTemplateSceneService();
    EXPECT_EQ(std::string(service->GetCurrentWeatherName()), std::string("n/a"));
    Spark::WeatherSystem weather;
    context.SetWeather(&weather);
    EXPECT_EQ(std::string(service->GetCurrentWeatherName()),
              std::string(Spark::WeatherSystem::GetWeatherTypeName(weather.GetCurrentState().type)));
    EXPECT_FALSE(service->LoadSoundCue("wave6", "Assets/Audio/absent.wav"));
    EXPECT_FALSE(service->PlaySoundEffect("wave6", 1.0f, 1.0f));
    service->UnloadSoundCue("wave6");
    EXPECT_FALSE(Diagnostics::AudioLoadSound(nullptr, "wave6", "absent.wav"));
    Diagnostics::AudioUnloadSound(nullptr, "wave6");
}

TEST(Wave6Sdk16Core_StreamingRegistrationAndRemovalReachFallbackManager)
{
    EngineContext context;
    auto* service = context.GetTemplateSceneService();
    auto& streaming = Spark::Streaming::SeamlessAreaManager::GetInstance();
    constexpr uint32_t area = 0x76001001;
    const float minimum[3]{-10.0f, -5.0f, -10.0f};
    const float maximum[3]{10.0f, 5.0f, 10.0f};
    struct RemoveArea
    {
        Spark::ITemplateSceneService* service;
        ~RemoveArea() { service->UnregisterStreamingArea(area); }
    } cleanup{service};
    ASSERT_TRUE(service->RegisterStreamingArea(area, "Wave6BridgeArea", minimum, maximum, 3, nullptr, 0, nullptr, 0,
                                               nullptr, 0));
    EXPECT_STR_CONTAINS(streaming.Console_GetStatus(), "Wave6BridgeArea");
    service->UnregisterStreamingArea(area);
    EXPECT_TRUE(streaming.Console_GetStatus().find("Wave6BridgeArea") == std::string::npos);
}

TEST(Wave6Sdk16Core_OriginRebasingCanBeEnabledAndDisabled)
{
    World world;
    EngineContext context;
    context.SetWorld(&world);
    const auto entity = world.CreateEntity("Wave6OriginProbe");
    world.AddComponent<Transform>(entity, Transform{{250.0f, 0.0f, 0.0f}});
    auto* service = context.GetTemplateSceneService();
    service->SetOriginRebasing(false, 100.0f);
    service->UpdateStreamingFocus(250.0f, 0.0f, 0.0f, 0.0f);
    EXPECT_EQ(world.GetComponent<Transform>(entity)->position.x, 250.0f);
    service->SetOriginRebasing(true, 100.0f);
    service->UpdateStreamingFocus(250.0f, 0.0f, 0.0f, 0.0f);
    EXPECT_NEAR(world.GetComponent<Transform>(entity)->position.x, 0.0f, 0.001f);
    service->SetOriginRebasing(false, 100.0f);
    service->UpdateStreamingFocus(400.0f, 0.0f, 0.0f, 0.0f);
    EXPECT_NEAR(world.GetComponent<Transform>(entity)->position.x, 0.0f, 0.001f);
}

TEST(Wave6Sdk16Core_DeadPatrollingRuleRequiresDeadHealth)
{
    Wave6RuleFixture f;
    auto& ai = f.world.AddComponent<AIComponent>(f.entity);
    ai.state = AIComponent::State::Patrolling;
    EXPECT_TRUE(f.Check(Spark::BuiltinStateRuleKind::DeadAIStillPatrolling).empty());
    f.world.GetComponent<HealthComponent>(f.entity)->isDead = true;
    const auto violations = f.Check(Spark::BuiltinStateRuleKind::DeadAIStillPatrolling);
    ASSERT_EQ(violations.size(), size_t{1});
    EXPECT_EQ(violations.front().details, std::string("Dead NPC is still patrolling"));
    ai.state = AIComponent::State::Alert;
    EXPECT_TRUE(f.Check(Spark::BuiltinStateRuleKind::DeadAIStillPatrolling).empty());
}

TEST(Wave6Sdk16Core_DeadPatrollingOrAlertRuleCoversBothStates)
{
    Wave6RuleFixture f;
    f.world.GetComponent<HealthComponent>(f.entity)->isDead = true;
    auto& ai = f.world.AddComponent<AIComponent>(f.entity);
    for (auto state : {AIComponent::State::Patrolling, AIComponent::State::Alert})
    {
        ai.state = state;
        const auto violations = f.Check(Spark::BuiltinStateRuleKind::DeadAIStillPatrollingOrAlert);
        ASSERT_EQ(violations.size(), size_t{1});
        EXPECT_EQ(violations.front().details, std::string("Dead wildlife AI still patrolling/alert"));
    }
    ai.state = AIComponent::State::Dead;
    EXPECT_TRUE(f.Check(Spark::BuiltinStateRuleKind::DeadAIStillPatrollingOrAlert).empty());
}

TEST(Wave6Sdk16Core_DeadTargetRuleRequiresAssignedTarget)
{
    Wave6RuleFixture f;
    f.world.GetComponent<HealthComponent>(f.entity)->isDead = true;
    auto& ai = f.world.AddComponent<AIComponent>(f.entity);
    EXPECT_TRUE(f.Check(Spark::BuiltinStateRuleKind::DeadAIStillHasTarget).empty());
    ai.targetEntity = f.world.CreateEntity("Wave6Target");
    const auto violations = f.Check(Spark::BuiltinStateRuleKind::DeadAIStillHasTarget);
    ASSERT_EQ(violations.size(), size_t{1});
    EXPECT_EQ(violations.front().details, std::string("Dead monster still has a target assigned"));
}

TEST(Wave6Sdk16Core_DeadBodyHighSpeedRuleHonorsStrictSpeedAndPositiveMass)
{
    Wave6RuleFixture f;
    f.world.GetComponent<HealthComponent>(f.entity)->isDead = true;
    auto& body = f.world.AddComponent<RigidBodyComponent>(f.entity);
    body.linearVelocity = {3.0f, 4.0f, 0.0f};
    EXPECT_TRUE(f.Check(Spark::BuiltinStateRuleKind::DeadDynamicBodyHighSpeed).empty());
    body.linearVelocity.z = 1.0f;
    const auto violations = f.Check(Spark::BuiltinStateRuleKind::DeadDynamicBodyHighSpeed);
    ASSERT_EQ(violations.size(), size_t{1});
    EXPECT_EQ(violations.front().details, std::string("Dead entity moving at high speed"));
    body.mass = 0.0f;
    EXPECT_TRUE(f.Check(Spark::BuiltinStateRuleKind::DeadDynamicBodyHighSpeed).empty());
    body.mass = 1.0f;
    body.type = RigidBodyComponent::Type::Kinematic;
    EXPECT_TRUE(f.Check(Spark::BuiltinStateRuleKind::DeadDynamicBodyHighSpeed).empty());
}

TEST(Wave6Sdk16Core_MaxHealthRuleRejectsZeroAndNegative)
{
    Wave6RuleFixture f;
    auto* health = f.world.GetComponent<HealthComponent>(f.entity);
    for (float value : {0.0f, -1.0f})
    {
        health->maxHealth = value;
        const auto violations = f.Check(Spark::BuiltinStateRuleKind::MaxHealthNonPositive);
        ASSERT_EQ(violations.size(), size_t{1});
        EXPECT_EQ(violations.front().details, std::string("maxHealth is not positive"));
    }
    health->maxHealth = 1.0f;
    EXPECT_TRUE(f.Check(Spark::BuiltinStateRuleKind::MaxHealthNonPositive).empty());
}

TEST(Wave6Sdk16Core_NegativeHealthRuleAllowsZero)
{
    Wave6RuleFixture f;
    auto* health = f.world.GetComponent<HealthComponent>(f.entity);
    health->health = -0.01f;
    const auto violations = f.Check(Spark::BuiltinStateRuleKind::HealthNegative);
    ASSERT_EQ(violations.size(), size_t{1});
    EXPECT_EQ(violations.front().details, std::string("health is negative"));
    health->health = 0.0f;
    EXPECT_TRUE(f.Check(Spark::BuiltinStateRuleKind::HealthNegative).empty());
}

TEST(Wave6Sdk16Core_VisualScriptHealthRuleChecksFiniteBoundsAndNamePrefix)
{
    Wave6RuleFixture f;
    auto* health = f.world.GetComponent<HealthComponent>(f.entity);
    health->maxHealth = 100.0f;
    for (float value : {-1.0f, 101.0f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()})
    {
        health->health = value;
        const auto violations = f.Check(Spark::BuiltinStateRuleKind::VisualScriptEntityHealthBounds);
        ASSERT_EQ(violations.size(), size_t{1});
        EXPECT_EQ(violations.front().details,
                  std::string("Script entity health is non-finite or outside [0, maxHealth]"));
    }
    for (float value : {0.0f, 100.0f})
    {
        health->health = value;
        EXPECT_TRUE(f.Check(Spark::BuiltinStateRuleKind::VisualScriptEntityHealthBounds).empty());
    }
    health->health = -1.0f;
    f.world.GetComponent<NameComponent>(f.entity)->name = "OtherEntity";
    EXPECT_TRUE(f.Check(Spark::BuiltinStateRuleKind::VisualScriptEntityHealthBounds).empty());
}

TEST(Wave6Sdk16Core_StateRuleRegistrationRejectsInvalidKindAndSeverity)
{
    Wave6Context context;
    auto* service = context.GetTemplateSceneService();
    EXPECT_FALSE(service->AddBuiltinStateRule("BadKind", "Wave6", 1, static_cast<Spark::BuiltinStateRuleKind>(10)));
    EXPECT_FALSE(service->AddBuiltinStateRule("BadSeverity", "Wave6", 3, Spark::BuiltinStateRuleKind::HealthNegative));
    EXPECT_FALSE(service->AddBuiltinStateRule("", "Wave6", 1, Spark::BuiltinStateRuleKind::HealthNegative));
}

TEST(Wave6Sdk16Core_HealthRulesRejectNonFiniteHealthAndMaximum)
{
    // Direct component mutation must still be caught when it bypasses the SDK setter.
    Wave6RuleFixture f;
    auto* health = f.world.GetComponent<HealthComponent>(f.entity);
    for (float invalid : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                          -std::numeric_limits<float>::infinity()})
    {
        health->health = 50.0f;
        health->maxHealth = invalid;
        EXPECT_EQ(f.Check(Spark::BuiltinStateRuleKind::MaxHealthNonPositive).size(), size_t{1});
        EXPECT_EQ(f.Check(Spark::BuiltinStateRuleKind::VisualScriptEntityHealthBounds).size(), size_t{1});
        health->maxHealth = 100.0f;
        health->health = invalid;
        EXPECT_EQ(f.Check(Spark::BuiltinStateRuleKind::HealthNegative).size(), size_t{1});
    }
}

TEST(Wave6Sdk16Core_WorldSetHealthRejectsInvalidInputsWithoutCreatingOrChangingComponents)
{
    World world;
    const auto existing = world.CreateEntity("Wave6ExistingHealth");
    const auto empty = world.CreateEntity("Wave6AbsentHealth");
    Diagnostics::WorldSetHealth(world, static_cast<uint32_t>(existing), 42.0f, 100.0f);
    for (const auto values : {std::array<float, 2>{50.0f, std::numeric_limits<float>::quiet_NaN()},
                              std::array<float, 2>{50.0f, std::numeric_limits<float>::infinity()},
                              std::array<float, 2>{50.0f, -std::numeric_limits<float>::infinity()},
                              std::array<float, 2>{std::numeric_limits<float>::quiet_NaN(), 100.0f},
                              std::array<float, 2>{std::numeric_limits<float>::infinity(), 100.0f},
                              std::array<float, 2>{-std::numeric_limits<float>::infinity(), 100.0f},
                              std::array<float, 2>{50.0f, 0.0f}, std::array<float, 2>{50.0f, -1.0f}})
    {
        Diagnostics::WorldSetHealth(world, static_cast<uint32_t>(existing), values[0], values[1], true);
        Diagnostics::WorldSetHealth(world, static_cast<uint32_t>(empty), values[0], values[1], true);
        const auto* health = world.GetComponent<HealthComponent>(existing);
        ASSERT_TRUE(health != nullptr);
        EXPECT_EQ(health->health, 42.0f);
        EXPECT_EQ(health->maxHealth, 100.0f);
        EXPECT_FALSE(health->isDead);
        EXPECT_TRUE(world.GetComponent<HealthComponent>(empty) == nullptr);
    }
}

TEST(Wave6Sdk16Core_WorldBridgeRoundTripsComponentsAndDestroysEntity)
{
    World world;
    const uint32_t entity = Diagnostics::WorldCreateEntity(world, "Wave6BridgeEntity");
    ASSERT_TRUE(Diagnostics::WorldIsEntityValid(world, entity));
    const float position[3]{1.0f, 2.0f, 3.0f}, rotation[3]{4.0f, 5.0f, 6.0f}, scale[3]{2.0f, 3.0f, 4.0f};
    Diagnostics::WorldSetTransform(world, entity, position, rotation, scale);
    float actualPosition[3]{}, actualRotation[3]{}, actualScale[3]{};
    ASSERT_TRUE(Diagnostics::WorldGetTransform(world, entity, actualPosition, actualRotation, actualScale));
    EXPECT_EQ(actualPosition[2], 3.0f);
    EXPECT_EQ(actualRotation[1], 5.0f);
    EXPECT_EQ(actualScale[0], 2.0f);
    Diagnostics::WorldSetMesh(world, entity, "Assets/Models/Cube.obj", 0.5f, true);
    Diagnostics::WorldSetMeshTint(world, entity, 0.2f, 0.4f, 0.6f, 1.0f);
    EXPECT_EQ(Diagnostics::WorldGetMeshPath(world, entity), std::string("Assets/Models/Cube.obj"));
    EXPECT_TRUE(Diagnostics::WorldIsMeshVisible(world, entity));
    EXPECT_EQ(world.GetComponent<MeshRenderer>(static_cast<EntityID>(entity))->baseColorTint.y, 0.4f);
    Diagnostics::WorldSetHealth(world, entity, 42.0f, 100.0f);
    float health = 0.0f, maximum = 0.0f;
    bool dead = true;
    ASSERT_TRUE(Diagnostics::WorldGetHealth(world, entity, health, maximum, dead));
    EXPECT_EQ(health, 42.0f);
    EXPECT_EQ(maximum, 100.0f);
    EXPECT_FALSE(dead);
    Diagnostics::WorldAddTag(world, entity, "wave6");
    EXPECT_TRUE(Diagnostics::WorldHasTag(world, entity, "wave6"));
    EXPECT_EQ(Diagnostics::WorldFindEntitiesByTag(world, "wave6").size(), size_t{1});
    EXPECT_EQ(Diagnostics::WorldFindEntitiesByNamePrefix(world, "Wave6").size(), size_t{1});
    const auto unnamed = Diagnostics::WorldCreateEntity(world, "");
    EXPECT_EQ(Diagnostics::WorldFindEntitiesByNamePrefix(world, "").size(), size_t{2});
    Diagnostics::WorldDestroyEntity(world, unnamed);
    Diagnostics::WorldDestroyEntity(world, entity);
    EXPECT_FALSE(Diagnostics::WorldIsEntityValid(world, entity));
    EXPECT_TRUE(Diagnostics::WorldFindEntitiesByTag(world, "wave6").empty());
}

TEST(Wave6Sdk16Core_ServiceResolversSupportLegacyOnlyContextOverrides)
{
    struct LegacyContext final : EngineContext
    {
        Spark::ISaveService* GetSaveService() override { return nullptr; }
        Spark::Audio::IMusicService* GetMusicService() override { return nullptr; }
        Spark::IDialogueService* GetDialogueService() override { return nullptr; }
    } context;
    Spark::DialogueSystem dialogue;
    context.SetDialogue(&dialogue);
    context.SetSaveSystem(&Spark::SaveSystem::GetInstance());
    context.SetMusic(&Spark::Audio::MusicManager::GetInstance());
    EXPECT_TRUE(Diagnostics::ResolveSaveService(&context) == &Spark::SaveSystem::GetInstance());
    EXPECT_TRUE(Diagnostics::ResolveMusicService(&context) == &Spark::Audio::MusicManager::GetInstance());
    EXPECT_TRUE(Diagnostics::ResolveDialogueService(&context) == &dialogue);
    EXPECT_TRUE(Diagnostics::ResolveSaveService(nullptr) == nullptr);
    EXPECT_TRUE(Diagnostics::ResolveMusicService(nullptr) == nullptr);
    EXPECT_TRUE(Diagnostics::ResolveDialogueService(nullptr) == nullptr);
}

TEST(Wave6Sdk16Core_SaveBridgeRoundTripsWorldHealthAndTags)
{
    Wave6Directory directory;
    auto& saves = Spark::SaveSystem::GetInstance();
    const std::string previous = saves.GetSaveDirectory();
    struct Restore
    {
        Spark::SaveSystem& saves;
        std::string directory;
        ~Restore() { saves.SetSaveDirectory(directory); }
    } restore{saves, previous};
    ASSERT_TRUE(saves.Initialize(directory.root.generic_string()));
    World world;
    const auto entity = Diagnostics::WorldCreateEntity(world, "Wave6SavedEntity");
    const float zero[3]{0, 0, 0}, one[3]{1, 1, 1};
    Diagnostics::WorldSetTransform(world, entity, zero, zero, one);
    Diagnostics::WorldSetHealth(world, entity, 42, 100);
    Diagnostics::WorldAddTag(world, entity, "wave6-save");
    ASSERT_TRUE(Diagnostics::SaveSystemQuickSave(&saves, world));
    Diagnostics::WorldSetHealth(world, entity, 1, 100);
    ASSERT_TRUE(Diagnostics::SaveSystemQuickLoad(&saves, world));
    const auto restored = Diagnostics::WorldFindEntitiesByTag(world, "wave6-save");
    ASSERT_EQ(restored.size(), size_t{1});
    float health = 0, maximum = 0;
    bool dead = true;
    ASSERT_TRUE(Diagnostics::WorldGetHealth(world, restored.front(), health, maximum, dead));
    EXPECT_EQ(health, 42.0f);
    EXPECT_FALSE(dead);
    EXPECT_FALSE(Diagnostics::SaveSystemQuickSave(nullptr, world));
    EXPECT_FALSE(Diagnostics::SaveSystemQuickLoad(nullptr, world));
}

TEST(Wave6Sdk16Core_WorldCameraBridgePreservesExistingMainCamera)
{
    World world;
    const float position[3]{4.0f, 16.0f, -18.0f}, rotation[3]{34.0f, 8.0f, 0.0f};
    const auto first =
        Diagnostics::WorldEnsureMainCamera(world, "Wave6Camera", position, rotation, 60.0f, 0.1f, 500.0f);
    ASSERT_TRUE(Diagnostics::WorldIsEntityValid(world, first));
    const auto second =
        Diagnostics::WorldEnsureMainCamera(world, "Replacement", position, rotation, 90.0f, 1.0f, 100.0f);
    EXPECT_EQ(first, second);
    EXPECT_EQ(Diagnostics::WorldGetCameraEntities(world).size(), size_t{1});
    const auto* camera = world.GetComponent<Camera>(static_cast<EntityID>(first));
    ASSERT_TRUE(camera != nullptr);
    EXPECT_TRUE(camera->isMainCamera);
    EXPECT_EQ(camera->fov, 60.0f);
    EXPECT_EQ(camera->farPlane, 500.0f);
}

TEST(Wave6Sdk16Core_LocalizationBridgeValidatesLoadsAndRestoresLanguage)
{
    auto& localization = Spark::LocalizationSystem::Get();
    const std::string previous = Diagnostics::LocalizationGetCurrentLanguage(localization);
    struct Restore
    {
        Spark::LocalizationSystem& localization;
        std::string language;
        ~Restore() { Diagnostics::LocalizationSetCurrentLanguage(localization, language); }
    } restore{localization, previous};
    const std::string path =
        (fs::path(SPARK_TEST_SOURCE_DIR) / "Assets/Localization/SparkGame/showcase_en.json").generic_string();
    const char* keys[]{"showcase.status.coroutine"};
    std::string missing;
    ASSERT_TRUE(Diagnostics::ValidateStringTableKeys(path, keys, 1, missing));
    const char* absent[]{"wave6.missing.key"};
    EXPECT_FALSE(Diagnostics::ValidateStringTableKeys(path, absent, 1, missing));
    EXPECT_EQ(missing, std::string(absent[0]));
    ASSERT_TRUE(Diagnostics::LocalizationLoadLanguage(localization, "en", path));
    ASSERT_TRUE(Diagnostics::LocalizationSetCurrentLanguage(localization, "en"));
    EXPECT_EQ(Diagnostics::LocalizationGetString(localization, keys[0]), std::string("Coroutine sequence"));
    const auto available = Diagnostics::LocalizationGetAvailableLanguages(localization);
    EXPECT_TRUE(std::find(available.begin(), available.end(), "en") != available.end());
}

TEST(Wave6Sdk16Core_DelayedCoroutineCarriesGenerationAndCancellationReleasesCallback)
{
    auto& scheduler = Spark::CoroutineScheduler::GetInstance();
    constexpr const char* name = "Wave6.DelayedGeneration";
    struct State
    {
        uint64_t generation = 0;
        unsigned calls = 0;
    } state;
    const auto callback = +[](uint64_t generation, void* user)
    {
        auto& state = *static_cast<State*>(user);
        state.generation = generation;
        ++state.calls;
    };
    struct Cancel
    {
        Spark::CoroutineScheduler* scheduler;
        ~Cancel() { Diagnostics::StopCoroutine(scheduler, "Wave6.DelayedGeneration"); }
    } cancel{&scheduler};
    ASSERT_TRUE(Diagnostics::StartDelayedGenerationCallback(&scheduler, name, 0.5f, 73, callback, &state));
    EXPECT_TRUE(Diagnostics::IsCoroutineRunning(&scheduler, name));
    scheduler.Update(0.25f);
    EXPECT_EQ(state.calls, 0u);
    scheduler.Update(0.25f);
    EXPECT_EQ(state.calls, 1u);
    EXPECT_EQ(state.generation, uint64_t{73});
    ASSERT_TRUE(Diagnostics::StartDelayedGenerationCallback(&scheduler, name, 1.0f, 74, callback, &state));
    Diagnostics::StopCoroutine(&scheduler, name);
    scheduler.Update(2.0f);
    EXPECT_EQ(state.calls, 1u);
    EXPECT_FALSE(Diagnostics::IsCoroutineRunning(nullptr, name));
    EXPECT_FALSE(Diagnostics::StartDelayedGenerationCallback(nullptr, name, 0.0f, 0, callback, &state));
}

TEST(Wave6Sdk16Core_ChainedCoroutineKeepsStepOrder)
{
    auto& scheduler = Spark::CoroutineScheduler::GetInstance();
    constexpr const char* name = "Wave6.Chained";
    std::vector<unsigned> steps;
    ASSERT_TRUE(Diagnostics::StartChainedShowcaseCoroutine(
        &scheduler, name, +[](void* data) { static_cast<std::vector<unsigned>*>(data)->push_back(0); }, 0.5f,
        +[](void* data) { static_cast<std::vector<unsigned>*>(data)->push_back(1); }, 0.5f,
        +[](void* data) { static_cast<std::vector<unsigned>*>(data)->push_back(2); }, &steps));
    for (unsigned i = 0; i < 8; ++i)
        scheduler.Update(0.25f);
    Diagnostics::StopCoroutine(&scheduler, name);
    ASSERT_EQ(steps.size(), size_t{3});
    EXPECT_EQ(steps[0], 0u);
    EXPECT_EQ(steps[1], 1u);
    EXPECT_EQ(steps[2], 2u);
}

TEST(Wave6Sdk16Core_NavMeshBridgeBuildsQueriesAndDestroysWalkablePlane)
{
    const float vertices[][3]{{-10, 0, -10}, {-10, 0, 10}, {10, 0, -10}, {10, 0, 10}};
    const uint32_t indices[]{0, 1, 2, 2, 1, 3};
    size_t triangles = 0;
    auto* mesh = Diagnostics::BuildNavMesh(vertices, 4, indices, 6, 0.3f, 0.2f, 12.0f, 6.0f, triangles);
    std::unique_ptr<Spark::NativeNavMesh, decltype(&Diagnostics::DestroyNavMesh)> owned(mesh,
                                                                                        &Diagnostics::DestroyNavMesh);
    ASSERT_TRUE(mesh != nullptr);
    EXPECT_GT(triangles, size_t{0});
    const float start[3]{-2, 1, -2}, end[3]{2, 0, 2};
    float nearest[3]{};
    ASSERT_TRUE(Diagnostics::NavMeshFindNearestPoint(mesh, start, 5.0f, nearest));
    EXPECT_NEAR(nearest[1], 0.0f, 0.5f);
    std::vector<float> waypoints;
    EXPECT_TRUE(Diagnostics::NavMeshFindPath(mesh, nearest, end, waypoints));
    EXPECT_GE(waypoints.size(), size_t{3});
    EXPECT_EQ(waypoints.size() % 3, size_t{0});
    EXPECT_FALSE(Diagnostics::NavMeshFindNearestPoint(nullptr, start, 5.0f, nearest));
}

TEST(Wave6Sdk16Core_QuestPolicyAndSnapshotRoundTripUseNativeTypes)
{
    constexpr uint32_t entity = 0x76002001, quest = 0x76002002;
    struct State
    {
        unsigned started = 0, progress = 0, completed = 0;
    } state;
    struct Cleanup
    {
        const void* owner;
        ~Cleanup()
        {
            Diagnostics::QuestSetPolicy(owner, nullptr, nullptr, nullptr, nullptr, nullptr);
            Diagnostics::QuestClearEntityState(entity);
        }
    } cleanup{&state};
    Spark::NativeQuestDefinition definition;
    definition.questId = quest;
    definition.name = "Wave6 quest";
    definition.objectives.push_back({"Wave6 objective", 5, 42, 2, 0});
    Diagnostics::QuestRegister(definition);
    Diagnostics::QuestSetPolicy(
        &state, +[](uint32_t, const Spark::NativeQuestDefinition& def, void*) { return def.questId == quest; },
        +[](uint32_t, const Spark::NativeQuestDefinition&, void* user) { ++static_cast<State*>(user)->started; },
        +[](uint32_t, uint32_t, const Spark::NativeQuestObjective&, void* user)
        { ++static_cast<State*>(user)->progress; },
        +[](uint32_t, const Spark::NativeQuestDefinition&, void* user) { ++static_cast<State*>(user)->completed; },
        &state);
    EXPECT_TRUE(Diagnostics::QuestIsPolicyOwnedBy(&state));
    ASSERT_TRUE(Diagnostics::QuestStart(entity, quest));
    EXPECT_EQ(state.started, 1u);
    Diagnostics::QuestReportProgress(entity, 5, 42, 1);
    EXPECT_GT(state.progress, 0u);
    const auto snapshot = Diagnostics::QuestCaptureEntityState(entity);
    ASSERT_EQ(snapshot.size(), size_t{1});
    ASSERT_EQ(snapshot[0].objectiveCounts.size(), size_t{1});
    EXPECT_EQ(snapshot[0].objectiveCounts[0], 1u);
    EXPECT_TRUE(Diagnostics::QuestValidateEntityState(snapshot));
    Diagnostics::QuestClearEntityState(entity);
    EXPECT_TRUE(Diagnostics::QuestGetActive(entity).empty());
    ASSERT_TRUE(Diagnostics::QuestRestoreEntityState(entity, snapshot));
    Diagnostics::QuestReportProgress(entity, 5, 42, 1);
    EXPECT_TRUE(Diagnostics::QuestIsComplete(entity, quest));
    EXPECT_TRUE(Diagnostics::QuestComplete(entity, quest));
    EXPECT_EQ(state.completed, 1u);
    const auto completed = Diagnostics::QuestGetCompleted(entity);
    EXPECT_TRUE(std::find(completed.begin(), completed.end(), quest) != completed.end());
}

TEST(Wave6Sdk16Core_ArpgRegistrationInstallsFourAbilitiesAndAurasIdempotently)
{
    auto& abilities = Spark::Gameplay::AbilitySystem::GetInstance();
    Diagnostics::RegisterArpgDefaultAbilities(abilities);
    std::array<std::string, 4> names;
    for (uint32_t i = 0; i < 4; ++i)
    {
        const auto* ability = abilities.GetAbilityDef(0xA0010001u + i);
        const auto* aura = abilities.GetAuraDef(0xA0020001u + i);
        ASSERT_TRUE(ability != nullptr);
        ASSERT_TRUE(aura != nullptr);
        EXPECT_FALSE(ability->name.empty());
        EXPECT_FALSE(aura->name.empty());
        names[i] = ability->name;
    }
    Diagnostics::RegisterArpgDefaultAbilities(abilities);
    for (uint32_t i = 0; i < 4; ++i)
        EXPECT_EQ(abilities.GetAbilityDef(0xA0010001u + i)->name, names[i]);
}

TEST(Wave6Sdk16Core_HeroAnimationAndHudHandlesDriveRealWidgets)
{
    const std::unique_ptr<Spark::NativeAnimStateMachine, decltype(&Diagnostics::DestroyHeroAnimStateMachine)> hero(
        Diagnostics::CreateHeroAnimStateMachine(nullptr, 0.4f, 0.6f), Diagnostics::DestroyHeroAnimStateMachine);
    ASSERT_TRUE(hero != nullptr);
    EXPECT_EQ(Diagnostics::GetHeroAnimCurrentState(hero.get()), std::string("Idle"));
    Diagnostics::ForceHeroAnimState(hero.get(), "Cast");
    Diagnostics::UpdateHeroAnimStateMachine(hero.get(), 0.1f);
    EXPECT_EQ(Diagnostics::GetHeroAnimCurrentState(hero.get()), std::string("Cast"));

    Spark::UI::UISystem ui;
    ui.Initialize(1280, 720);
    const char* labels[] = {"Wave6Name"};
    const char* bars[] = {"Wave6Health"};
    auto* hud = Diagnostics::CreateHudPanel(&ui, "Wave6Panel", 0, 0, 300, 120, labels, 1, bars, 1);
    ASSERT_TRUE(hud != nullptr);
    const std::string name = "Wave6";
    const float fraction = 0.75f;
    Diagnostics::UpdateHudPanel(hud, &name, 1, &fraction, 1);
    auto* label = dynamic_cast<Spark::UI::UILabel*>(ui.GetCanvas().FindWidget(labels[0]));
    auto* bar = dynamic_cast<Spark::UI::UIProgressBar*>(ui.GetCanvas().FindWidget(bars[0]));
    EXPECT_TRUE(label && label->GetText() == name);
    EXPECT_TRUE(bar && bar->GetValue() == fraction);
    Diagnostics::DestroyHudPanel(&ui, hud);
    EXPECT_TRUE(ui.GetCanvas().FindWidget(labels[0]) == nullptr);
}

TEST(Wave6Sdk16Core_BehaviorTreesRegisterRealTemplatesAndRejectMissingWaypoints)
{
    Spark::AI::AISystem ai;
    const auto before = ai.GetRegisteredBehaviorCount();
    const float points[][3] = {{0, 0, 0}, {1, 0, 2}};
    EXPECT_FALSE(Diagnostics::RegisterPatrolBehaviorTree(&ai, "Missing", nullptr, 1));
    EXPECT_TRUE(Diagnostics::RegisterPatrolBehaviorTree(&ai, "Patrol", points, 2));
    EXPECT_TRUE(Diagnostics::RegisterCombatBehaviorTree(&ai, "Combat", {}));
    EXPECT_TRUE(Diagnostics::RegisterGuardBehaviorTree(&ai, "Guard", points[0], 5));
    EXPECT_TRUE(Diagnostics::RegisterFleeBehaviorTree(&ai, "Flee", 20));
    EXPECT_EQ(ai.GetRegisteredBehaviorCount(), before + 4);
    EXPECT_TRUE(ai.CreateBehaviorInstance("Patrol") != nullptr);
    for (const auto* name : {"Patrol", "Combat", "Guard", "Flee"})
        Diagnostics::UnregisterBehaviorTree(&ai, name);
    EXPECT_EQ(ai.GetRegisteredBehaviorCount(), before);
}

TEST(Wave6Sdk16Core_QuestPolicyRemovalRestoresPreviousModuleOwner)
{
    int firstOwner = 0, replacementOwner = 0;
    struct Cleanup
    {
        const void* first;
        const void* replacement;
        ~Cleanup()
        {
            Diagnostics::QuestSetPolicy(replacement, nullptr, nullptr, nullptr, nullptr, nullptr);
            Diagnostics::QuestSetPolicy(first, nullptr, nullptr, nullptr, nullptr, nullptr);
        }
    } cleanup{&firstOwner, &replacementOwner};
    const auto accept = +[](uint32_t, const Spark::NativeQuestDefinition&, void*) { return true; };
    Diagnostics::QuestSetPolicy(&firstOwner, accept, nullptr, nullptr, nullptr, nullptr);
    EXPECT_TRUE(Diagnostics::QuestIsPolicyOwnedBy(&firstOwner));
    Diagnostics::QuestSetPolicy(&replacementOwner, accept, nullptr, nullptr, nullptr, nullptr);
    EXPECT_TRUE(Diagnostics::QuestIsPolicyOwnedBy(&replacementOwner));
    Diagnostics::QuestSetPolicy(&replacementOwner, nullptr, nullptr, nullptr, nullptr, nullptr);
    EXPECT_TRUE(Diagnostics::QuestIsPolicyOwnedBy(&firstOwner));
}

TEST(Wave6Sdk16Core_ShowcasePlacesTintedExhibitAndMainCameraAndCleansUp)
{
    Wave6ShowcaseFixture f;
    ASSERT_TRUE(f.showcase.Initialize(&f.context));
    const auto outcome = f.showcase.GetOutcome();
    EXPECT_GE(outcome.exhibitPlaced, 4u);
    EXPECT_EQ(outcome.exhibitResolved, outcome.exhibitPlaced);
    const auto cameraEntity = Wave6Find(f.world, "Showcase_MainCamera");
    ASSERT_TRUE(cameraEntity != entt::null);
    const auto* camera = f.world.GetComponent<Camera>(cameraEntity);
    ASSERT_TRUE(camera != nullptr);
    EXPECT_TRUE(camera->isMainCamera);
    EXPECT_EQ(camera->fov, 60.0f);
    EXPECT_NEAR(f.world.GetComponent<Transform>(cameraEntity)->position.y, 9.5f, 0.001f);
    unsigned tinted = 0;
    for (const auto entity : f.world.GetEntitiesWith<MeshRenderer>())
    {
        const auto& tint = f.world.GetComponent<MeshRenderer>(entity)->baseColorTint;
        if (tint.x != 1.0f || tint.y != 1.0f || tint.z != 1.0f)
            ++tinted;
    }
    EXPECT_GE(tinted, 6u);
    f.showcase.Shutdown();
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(Wave6Sdk16Core_ShowcaseReplacementRecreatesOutgoingCameraOnFirstFrame)
{
    Wave6ShowcaseFixture f;
    ASSERT_TRUE(f.showcase.Initialize(&f.context));
    GameplayShowcase replacement;
    ASSERT_TRUE(replacement.Initialize(&f.context));
    EXPECT_EQ(Diagnostics::WorldGetCameraEntities(f.world).size(), size_t{1});
    f.showcase.Shutdown();
    replacement.Update(1.0f / 60.0f);
    EXPECT_EQ(Diagnostics::WorldGetCameraEntities(f.world).size(), size_t{1});
    EXPECT_TRUE(Wave6Find(f.world, "Showcase_MainCamera") != entt::null);
    replacement.Shutdown();
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(Wave6Sdk16Core_ShowcasePreservesHostMainCamera)
{
    Wave6ShowcaseFixture f;
    const float position[3]{0, 5, -10}, rotation[3]{};
    const auto hostCamera =
        Diagnostics::WorldEnsureMainCamera(f.world, "HostMainCamera", position, rotation, 60, 0.1f, 500);
    ASSERT_TRUE(hostCamera != 0xFFFFFFFFu);
    ASSERT_TRUE(f.showcase.Initialize(&f.context));
    f.showcase.Update(1.0f / 60.0f);
    f.showcase.Shutdown();
    EXPECT_TRUE(Diagnostics::WorldIsEntityValid(f.world, hostCamera));
    EXPECT_EQ(f.world.GetEntityCount(), size_t{1});
}

TEST(Wave6Sdk16Core_ShowcaseWorldSwapLeavesReplacementEntitiesUntouched)
{
    Wave6ShowcaseFixture f;
    ASSERT_TRUE(f.showcase.Initialize(&f.context));
    const size_t ownedCount = f.world.GetEntityCount();
    World replacement;
    // Both fresh worlds reuse the same entity numbers. Ownership must include the World pointer.
    for (size_t i = 0; i < ownedCount; ++i)
    {
        const auto entity = replacement.CreateEntity("ReplacementSentinel");
        replacement.AddComponent<HealthComponent>(entity).health = 73.0f;
    }
    f.context.SetWorld(&replacement);
    f.showcase.Update(1.0f / 60.0f);
    f.Tick(400);
    f.showcase.Shutdown();
    EXPECT_EQ(replacement.GetEntityCount(), ownedCount);
    EXPECT_EQ(f.world.GetEntityCount(), ownedCount);
    for (auto entity : replacement.GetEntitiesWith<HealthComponent>())
        EXPECT_EQ(replacement.GetComponent<HealthComponent>(entity)->health, 73.0f);
    f.context.SetWorld(&f.world);
}

TEST(Wave6Sdk16Core_ShowcaseHeadlessKeepsGameplayActorsWithoutDecorations)
{
    Wave6ShowcaseFixture f;
    f.context.headless = true;
    ASSERT_TRUE(f.showcase.Initialize(&f.context));
    EXPECT_EQ(f.world.GetEntityCount(), size_t{3});
    EXPECT_TRUE(Wave6Find(f.world, "Player") != entt::null);
    EXPECT_TRUE(Wave6Find(f.world, "Enemy_Alpha") != entt::null);
    EXPECT_TRUE(Wave6Find(f.world, "Enemy_Bravo") != entt::null);
    EXPECT_TRUE(Diagnostics::WorldGetCameraEntities(f.world).empty());
    EXPECT_EQ(f.showcase.GetOutcome().exhibitPlaced, 0u);
    f.showcase.Update(1.0f / 60.0f);
    EXPECT_EQ(f.world.GetEntityCount(), size_t{3});
    f.showcase.Shutdown();
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(Wave6Sdk16Core_ShowcaseCoroutineDamagesHealsAndCancelsOnShutdown)
{
    Wave6ShowcaseFixture f;
    ASSERT_TRUE(f.showcase.Initialize(&f.context));
    f.Tick(1);
    EXPECT_EQ(f.showcase.GetOutcome().coroutineTargetHealth, 100);
    f.Tick(191);
    EXPECT_EQ(f.showcase.GetOutcome().coroutineTargetHealth, 75);
    EXPECT_EQ(f.showcase.GetOutcome().totalDamageEvents, 1u);
    f.Tick(127);
    EXPECT_EQ(f.showcase.GetOutcome().coroutineTargetHealth, 100);
    EXPECT_EQ(f.showcase.GetOutcome().coroutineStage, std::string("complete"));
    f.showcase.RestartCoroutineDemo();
    const std::string name = f.showcase.m_coroutineName;
    EXPECT_TRUE(Diagnostics::IsCoroutineRunning(&f.scheduler, name));
    f.showcase.Shutdown();
    EXPECT_FALSE(Diagnostics::IsCoroutineRunning(&f.scheduler, name));
    f.Tick(400);
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(Wave6Sdk16Core_ShowcaseQuickloadRestoresTaggedEntitiesAndStopsLifecycle)
{
    Wave6ShowcaseFixture f;
    ASSERT_TRUE(f.saves.Initialize(f.directory.root.generic_string()));
    f.context.SetSaveSystem(&f.saves);
    const auto foreign = Diagnostics::WorldCreateEntity(f.world, "Showcase_Unrelated");
    const float origin[3]{};
    Diagnostics::WorldSetTransform(f.world, foreign, origin, nullptr, nullptr);
    ASSERT_TRUE(f.showcase.Initialize(&f.context));
    f.Tick(1);
    const auto count = f.showcase.GetOutcome().spawnedCount;
    EXPECT_STR_CONTAINS(f.showcase.DoQuickSave(), "QuickSave");
    ASSERT_TRUE(f.saves.SaveExists("__quicksave"));
    f.showcase.SpawnEntity("Wave6AfterSave");
    EXPECT_EQ(f.showcase.GetOutcome().spawnedCount, count + 1);
    EXPECT_STR_CONTAINS(f.showcase.DoQuickLoad(), "QuickLoad");
    EXPECT_EQ(f.showcase.GetOutcome().spawnedCount, count);
    EXPECT_EQ(f.showcase.GetOutcome().coroutineStage, std::string("stopped by quickload"));
    EXPECT_TRUE(Wave6Find(f.world, "Wave6AfterSave") == entt::null);
    EXPECT_FALSE(Diagnostics::IsCoroutineRunning(&f.scheduler, f.showcase.m_coroutineName));
    EXPECT_EQ(f.showcase.GetOutcome().exhibitPlaced, 4u);
    f.showcase.Shutdown();
    EXPECT_TRUE(Wave6Find(f.world, "Showcase_Unrelated") != entt::null);
    EXPECT_EQ(f.world.GetEntityCount(), size_t{1});
}

TEST(Wave6Sdk16Core_ShowcaseOutcomeTracksHostWeatherAndClock)
{
    Wave6ShowcaseFixture f;
    Spark::WeatherSystem weather;
    weather.SetEventBus(&f.events);
    auto& time = Spark::TimeOfDaySystem::GetInstance();
    const auto hour = time.GetTimeOfDay();
    const auto scale = time.GetTimeScale();
    const auto paused = time.IsPaused();
    f.context.SetWeather(&weather);
    f.context.SetTimeOfDay(&time);
    EXPECT_TRUE(f.showcase.Initialize(&f.context));
    constexpr float step = 1.0f / 64;
    for (int i = 0; i < 40 * 64; ++i)
    {
        f.showcase.Update(step);
        f.scheduler.Update(step);
        weather.Update(step);
        time.Update(step);
    }
    EXPECT_EQ(GameplayShowcase::FormatOutcome(f.showcase.GetOutcome()),
              std::string("SPARK_SHOWCASE_OUTCOME stage=complete target_hp=100 damage_events=1 kill_events=0 "
                          "weather_changes=1 weather=Rain hour=8.67 exhibit=4/4 spawned=4"));
    f.showcase.Shutdown();
    time.SetTimeOfDay(hour);
    time.SetTimeScale(scale);
    time.SetPaused(paused);
}

TEST(Wave6Sdk16Core_ShowcaseLocalizationCompatibilityAndOutcomeFormatting)
{
    auto& localization = Spark::LocalizationSystem::Get();
    const std::string previous = localization.GetCurrentLanguage();
    struct Restore
    {
        Spark::LocalizationSystem& localization;
        std::string language;
        ~Restore() { localization.SetCurrentLanguage(language); }
    } restore{localization, previous};
    ASSERT_TRUE(ShowcaseLocalization::LoadShowcaseStrings(localization, SPARK_TEST_SOURCE_DIR));
    ASSERT_TRUE(localization.SetCurrentLanguage("fr"));
    EXPECT_NE(ShowcaseLocalization::ShowcaseText(&localization, "showcase.status.coroutine"),
              ShowcaseLocalization::ShowcaseText(nullptr, "showcase.status.coroutine"));
    ShowcaseOutcome outcome;
    outcome.coroutineStage = "damaged target";
    outcome.coroutineTargetHealth = 75;
    outcome.hourHundredths = 1350;
    outcome.exhibitPlaced = 6;
    outcome.exhibitResolved = 6;
    EXPECT_EQ(GameplayShowcase::FormatOutcome(outcome),
              std::string("SPARK_SHOWCASE_OUTCOME stage=damaged_target target_hp=75 damage_events=0 kill_events=0 "
                          "weather_changes=0 weather=n/a hour=13.50 exhibit=6/6 spawned=0"));
    outcome.hourHundredths = -1;
    outcome.coroutineTargetHealth = -1;
    const auto line = GameplayShowcase::FormatOutcome(outcome);
    EXPECT_STR_CONTAINS(line, "target_hp=n/a");
    EXPECT_STR_CONTAINS(line, "hour=n/a");
}

#ifdef SPARK_ANGELSCRIPT_SUPPORT
namespace
{
    struct Wave6VisualScriptFixture
    {
        Wave6Directory directory;
        World world;
        struct Context final : EngineContext
        {
            bool headless = false;
            bool IsHeadless() const override { return headless; }
        };
        Context context;
        AngelScriptEngine engine;
        std::optional<Spark::VisualScriptDemo::DemoWorld> demo;
        bool ready = false;
        explicit Wave6VisualScriptFixture(bool headless = false)
        {
            context.headless = headless;
            context.SetWorld(&world);
            for (const auto& asset : Spark::VisualScriptDemo::ScriptManifest)
                fs::copy_file(fs::path(SPARK_TEST_SOURCE_DIR) /
                                  "GameModules/SparkGameVisualScript/Assets/Scripts/Generated" / asset.fileName,
                              directory.root / asset.fileName);
            ready = engine.Initialize();
            demo.emplace(world, engine, &context);
        }
        ~Wave6VisualScriptFixture()
        {
            demo.reset();
            // ScriptRuntimeSystem binds the host independently of DemoWorld's owner.
            if (AngelScriptEngine::GetBoundWorld() == &world)
                Diagnostics::BindScriptWorld(nullptr, nullptr);
            engine.Shutdown();
        }
        bool Load()
        {
            const std::array<fs::path, 1> roots{directory.root};
            return demo->LoadScripts(roots);
        }
    };
} // namespace

TEST(Wave6Sdk16Core_VisualScriptPureSdkWorldCreatesElevenActorsTintedStageAndCamera)
{
    Wave6VisualScriptFixture f;
    ASSERT_TRUE(f.ready);
    ASSERT_TRUE(f.Load());
    ASSERT_TRUE(f.demo->Spawn());
    EXPECT_EQ(f.demo->GetEntities().size(), size_t{11});
    EXPECT_GE(f.demo->GetKitProps().size(), size_t{6});
    const auto camera = Wave6Find(f.world, "VS_MainCamera");
    ASSERT_TRUE(camera != entt::null);
    EXPECT_TRUE(f.world.GetComponent<Camera>(camera)->isMainCamera);
    EXPECT_EQ(f.world.GetComponent<Camera>(camera)->farPlane, 500.0f);
    unsigned tinted = 0;
    for (const auto entity : f.world.GetEntitiesWith<MeshRenderer>())
    {
        const auto* mesh = f.world.GetComponent<MeshRenderer>(entity);
        if (mesh->baseColorTint.x != 1.0f || mesh->baseColorTint.y != 1.0f || mesh->baseColorTint.z != 1.0f)
            ++tinted;
    }
    EXPECT_GE(tinted, 10u);
    f.demo->DestroyEntities();
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
    EXPECT_TRUE(f.demo->GetKitProps().empty());
    f.demo.reset();
    EXPECT_TRUE(AngelScriptEngine::GetBoundWorld() != &f.world);
}

TEST(Wave6Sdk16Core_HeadlessVisualScriptKeepsElevenScriptedActors)
{
    Wave6VisualScriptFixture f(true);
    ASSERT_TRUE(f.ready);
    ASSERT_TRUE(f.Load());
    ASSERT_TRUE(f.demo->Spawn());
    ASSERT_EQ(f.demo->GetEntities().size(), size_t{11});
    Spark::ECS::ScriptRuntimeSystem runtime{&f.engine};
    runtime.Update(f.world, 0.0f);
    for (const auto entity : f.demo->GetEntities())
    {
        std::string className, moduleName;
        bool enabled = false;
        ASSERT_TRUE(Diagnostics::GetEntityScriptBinding(f.world, static_cast<uint32_t>(entity), className, moduleName,
                                                        enabled));
        EXPECT_TRUE(enabled);
        EXPECT_FALSE(f.engine.IsScriptFaulted(entity));
    }
}

TEST(Wave6Sdk16Core_VisualScriptReplacementReclaimsStageAfterOutgoingCameraRelease)
{
    Wave6VisualScriptFixture f;
    ASSERT_TRUE(f.ready);
    ASSERT_TRUE(f.Load());
    ASSERT_TRUE(f.demo->Spawn());
    Spark::VisualScriptDemo::DemoWorld replacement(f.world, f.engine, &f.context);
    const std::array<fs::path, 1> roots{f.directory.root};
    ASSERT_TRUE(replacement.LoadScripts(roots));
    ASSERT_TRUE(replacement.Spawn());
    EXPECT_EQ(Diagnostics::WorldGetCameraEntities(f.world).size(), size_t{1});
    f.demo.reset();
    replacement.EnsureStageCamera();
    EXPECT_EQ(Diagnostics::WorldGetCameraEntities(f.world).size(), size_t{1});
    EXPECT_TRUE(Wave6Find(f.world, "VS_MainCamera") != entt::null);
    replacement.DestroyEntities();
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(Wave6Sdk16Core_VisualScriptReloadKeepsBindingsAndEntityIdentity)
{
    Wave6VisualScriptFixture f;
    ASSERT_TRUE(f.ready);
    ASSERT_TRUE(f.Load());
    ASSERT_TRUE(f.demo->Spawn());
    Spark::ECS::ScriptRuntimeSystem runtime{&f.engine};
    runtime.Update(f.world, 0.0f);
    const auto entities = f.demo->GetEntities();
    ASSERT_TRUE(f.demo->ReloadScripts());
    EXPECT_TRUE(f.demo->GetEntities() == entities);
    for (const auto entity : entities)
    {
        std::string className, moduleName;
        bool enabled = false;
        ASSERT_TRUE(Diagnostics::GetEntityScriptBinding(f.world, static_cast<uint32_t>(entity), className, moduleName,
                                                        enabled));
        EXPECT_FALSE(className.empty());
        EXPECT_FALSE(moduleName.empty());
        EXPECT_TRUE(enabled);
        EXPECT_FALSE(f.engine.IsScriptFaulted(entity));
    }
}

TEST(Wave6Sdk16Core_VisualScriptCompileFailureLeavesNoEntitiesOrBinding)
{
    Wave6VisualScriptFixture f;
    ASSERT_TRUE(f.ready);
    std::ofstream(f.directory.root / "PlayerController.as", std::ios::app) << "\nthis is invalid AngelScript;\n";
    EXPECT_FALSE(f.Load());
    EXPECT_STR_CONTAINS(f.demo->GetLastError(), "PlayerController.as");
    EXPECT_TRUE(f.demo->GetEntities().empty());
    EXPECT_TRUE(f.demo->GetKitProps().empty());
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
    EXPECT_TRUE(AngelScriptEngine::GetBoundWorld() != &f.world);
}

TEST(Wave6Sdk16Core_AngelScriptBridgeChecksClassAttachesDisablesAndDetaches)
{
    Wave6VisualScriptFixture f;
    ASSERT_TRUE(f.ready);
    constexpr const char* source =
        "class Wave6Script { uint selfEntity = 0; void Start() {} void Update(float dt) {} }";
    std::string error;
    ASSERT_TRUE(Diagnostics::CompileAndCheckScriptClass(f.engine, "Wave6Compile", source, "Wave6Script", error));
    EXPECT_FALSE(Diagnostics::CompileAndCheckScriptClass(f.engine, "Wave6Missing", source, "MissingClass", error));
    const auto entity = Diagnostics::WorldCreateEntity(f.world, "Wave6ScriptEntity");
    ASSERT_TRUE(Diagnostics::AttachEntityScript(f.world, f.engine, entity, "Wave6Script", "Wave6Live", source, error));
    EXPECT_FALSE(
        Diagnostics::AttachEntityScript(f.world, f.engine, entity, "Wave6Script", "Wave6Duplicate", source, error));
    ASSERT_TRUE(Diagnostics::SetEntityScriptEnabled(f.world, entity, false));
    std::string className, moduleName;
    bool enabled = true;
    ASSERT_TRUE(Diagnostics::GetEntityScriptBinding(f.world, entity, className, moduleName, enabled));
    EXPECT_EQ(className, std::string("Wave6Script"));
    EXPECT_EQ(moduleName, std::string("Wave6Live"));
    EXPECT_FALSE(enabled);
    Diagnostics::DetachEntityScript(f.world, f.engine, entity);
    EXPECT_FALSE(Diagnostics::GetEntityScriptBinding(f.world, entity, className, moduleName, enabled));
    Diagnostics::WorldDestroyEntity(f.world, entity);
}

TEST(Wave6Sdk16Core_VisualScriptConstructorFailureRollsBackPartialSpawn)
{
    Wave6VisualScriptFixture f;
    ASSERT_TRUE(f.ready);
    const auto path = f.directory.root / "HealthPickup.as";
    std::ifstream input(path, std::ios::binary);
    std::string source{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    input.close();
    const std::string original = "float healAmount = 30.0f;";
    const auto at = source.find(original);
    ASSERT_TRUE(at != std::string::npos);
    source.replace(at, original.size(), "int divisor = 0; float healAmount = 30.0f + float(1 / divisor);");
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << source;
    }
    ASSERT_TRUE(f.Load());
    EXPECT_FALSE(f.demo->Spawn());
    EXPECT_STR_CONTAINS(f.demo->GetLastError(), "HealthPickup");
    EXPECT_TRUE(f.demo->GetEntities().empty());
    EXPECT_TRUE(f.demo->GetKitProps().empty());
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
    EXPECT_TRUE(AngelScriptEngine::GetBoundWorld() != &f.world);
}
#endif

#ifdef SPARK_TEST_HAS_PHYSICS
namespace
{
    struct Wave6PhysicsFixture
    {
        PhysicsSystem physics;
        Spark::NativePhysics sdk{physics};
        EngineContext context;
        EngineContext* previous = EngineContext::Get();
        bool ready = false;
        Wave6PhysicsFixture()
        {
            context.SetPhysics(&physics);
            EngineContext::SetInjected(&context);
            ready = SUCCEEDED(physics.Initialize());
            if (ready)
                sdk.SetGravity(0.0f, 0.0f, 0.0f);
        }
        ~Wave6PhysicsFixture()
        {
            sdk.SetTriggerCallback(nullptr, nullptr);
            physics.Shutdown();
            EngineContext::SetInjected(previous);
        }
    };
} // namespace

TEST(Wave6Sdk16Core_NativePhysicsCreatesMeshBoxAndOffsetBodyWithRoundTripAccessors)
{
    Wave6PhysicsFixture f;
    ASSERT_TRUE(f.ready);
    EXPECT_TRUE(f.sdk.HasJoltBackend());
    const XMFLOAT3 vertices[]{{-10, 0, -10}, {-10, 0, 10}, {10, 0, -10}, {10, 0, 10}};
    const uint32_t indices[]{0, 1, 2, 2, 1, 3};
    auto mesh = f.sdk.CreateStaticMeshBody("Wave6Mesh", vertices, 4, indices, 6, 0.8f);
    ASSERT_TRUE(mesh != nullptr);
    auto box = f.sdk.CreateStaticBoxBody("Wave6Box", {20, 0, 0}, {0, 0, 0}, {2, 2, 2}, 0.5f);
    ASSERT_TRUE(box != nullptr);
    auto body = f.sdk.CreateOffsetBoxBody("Wave6Offset", 7601, 10.0f, {0, 5, 0}, {0, 0, 0}, {1, 0, 0}, {2, 2, 2},
                                          {0, -0.4f, 0}, 0.5f, 0.0f, 0.0f, 0.0f);
    ASSERT_TRUE(body != nullptr);
    EXPECT_EQ(Spark::NativePhysics::GetEntityId(*body), 7601u);
    EXPECT_NEAR(Spark::NativePhysics::GetMass(*body), 10.0f, 0.001f);
    Spark::NativePhysics::SetPosition(*body, {0, 8, 0});
    Spark::NativePhysics::SetLinearVelocity(*body, {2, 0, 0});
    f.sdk.StepFixed(1.0f / 60.0f);
    EXPECT_GT(Spark::NativePhysics::GetPosition(*body).x, 0.0f);
    EXPECT_NEAR(Spark::NativePhysics::GetLinearVelocity(*body).x, 2.0f, 0.1f);
    f.sdk.OptimizeBroadPhase();
    f.sdk.RemoveBody(body);
    f.sdk.RemoveBody(box);
    f.sdk.RemoveBody(mesh);
}

TEST(Wave6Sdk16Core_NativePhysicsRejectsNonFiniteMotionAndForces)
{
    Wave6PhysicsFixture f;
    ASSERT_TRUE(f.ready);
    auto body = f.sdk.CreateOffsetBoxBody("Wave6FiniteMotion", 7604, 10.0f, {1, 8, 3}, {0, 0, 0}, {0, 0, 0}, {1, 1, 1},
                                          {0, 0, 0}, 0, 0, 0, 0);
    ASSERT_TRUE(body != nullptr);
    const auto expectVector = [](const XMFLOAT3& actual, const XMFLOAT3& expected)
    {
        EXPECT_NEAR(actual.x, expected.x, 0.0001f);
        EXPECT_NEAR(actual.y, expected.y, 0.0001f);
        EXPECT_NEAR(actual.z, expected.z, 0.0001f);
    };
    for (float invalid : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                          -std::numeric_limits<float>::infinity()})
    {
        for (unsigned component = 0; component < 3; ++component)
        {
            XMFLOAT3 input{4, 5, 6};
            if (component == 0)
                input.x = invalid;
            else if (component == 1)
                input.y = invalid;
            else
                input.z = invalid;
            Spark::NativePhysics::SetPosition(*body, {1, 8, 3});
            Spark::NativePhysics::SetPosition(*body, input);
            expectVector(Spark::NativePhysics::GetPosition(*body), {1, 8, 3});
            Spark::NativePhysics::SetRotation(*body, {0, 0, 0});
            Spark::NativePhysics::SetRotation(*body, input);
            expectVector(Spark::NativePhysics::GetRotation(*body), {0, 0, 0});
            Spark::NativePhysics::SetLinearVelocity(*body, {1, 2, 3});
            Spark::NativePhysics::SetLinearVelocity(*body, input);
            expectVector(Spark::NativePhysics::GetLinearVelocity(*body), {1, 2, 3});
            Spark::NativePhysics::SetAngularVelocity(*body, {0.1f, 0.2f, 0.3f});
            Spark::NativePhysics::SetAngularVelocity(*body, input);
            expectVector(body->GetAngularVelocity(), {0.1f, 0.2f, 0.3f});

            Spark::NativePhysics::SetLinearVelocity(*body, {0, 0, 0});
            Spark::NativePhysics::SetAngularVelocity(*body, {0, 0, 0});
            Spark::NativePhysics::ApplyImpulse(*body, input);
            expectVector(Spark::NativePhysics::GetLinearVelocity(*body), {0, 0, 0});
            Spark::NativePhysics::ApplyForce(*body, input);
            // Forces accumulate until simulation advances, so observe the next step as well.
            f.sdk.StepFixed(1.0f / 60.0f);
            expectVector(Spark::NativePhysics::GetLinearVelocity(*body), {0, 0, 0});
        }
    }
    f.sdk.RemoveBody(body);
}

TEST(Wave6Sdk16Core_NativePhysicsTriggerReportsEnterAndExit)
{
    Wave6PhysicsFixture f;
    ASSERT_TRUE(f.ready);
    auto trigger = f.sdk.CreateStaticBoxBody("Wave6Trigger", {0, 0, 0}, {0, 0, 0}, {10, 10, 10}, 0.0f, 0.0f, true);
    auto body = f.sdk.CreateOffsetBoxBody("Wave6TriggerBody", 7602, 1.0f, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {1, 1, 1},
                                          {0, 0, 0}, 0.0f, 0.0f, 0.0f, 0.0f);
    ASSERT_TRUE(trigger != nullptr);
    ASSERT_TRUE(body != nullptr);
    struct Contacts
    {
        std::atomic<unsigned> enter{0}, exit{0};
    } contacts;
    f.sdk.SetTriggerCallback(
        +[](const PhysicsBody*, const PhysicsBody*, bool entered, void* data)
        {
            auto& contacts = *static_cast<Contacts*>(data);
            if (entered)
                ++contacts.enter;
            else
                ++contacts.exit;
        },
        &contacts);
    for (unsigned i = 0; i < 4; ++i)
        f.sdk.StepFixed(1.0f / 60.0f);
    EXPECT_GT(contacts.enter.load(), 0u);
    Spark::NativePhysics::SetPosition(*body, {100, 0, 0});
    for (unsigned i = 0; i < 4; ++i)
        f.sdk.StepFixed(1.0f / 60.0f);
    EXPECT_GT(contacts.exit.load(), 0u);
    f.sdk.SetTriggerCallback(nullptr, nullptr);
    f.sdk.RemoveBody(body);
    f.sdk.RemoveBody(trigger);
}

TEST(Wave6Sdk16Core_NativePhysicsWheeledVehicleUsesPublicSpecification)
{
    Wave6PhysicsFixture f;
    ASSERT_TRUE(f.ready);
    auto chassis = f.sdk.CreateOffsetBoxBody("Wave6Car", 7603, 1500.0f, {0, 3, 0}, {0, 0, 0}, {0, 0, 0},
                                             {1.8f, 0.4f, 4.0f}, {0, -0.2f, 0}, 0.5f, 0.0f, 0.1f, 0.1f);
    ASSERT_TRUE(chassis != nullptr);
    Spark::NativeVehicleSpec spec;
    for (float z : {1.4f, -1.4f})
        for (float x : {-0.9f, 0.9f})
        {
            Spark::NativeVehicleWheelSpec wheel;
            wheel.position = {x, -0.18f, z};
            wheel.maxSteerAngle = z > 0.0f ? 0.5f : 0.0f;
            wheel.maxBrakeTorque = 4000.0f;
            spec.wheels.push_back(wheel);
        }
    auto vehicle = f.sdk.CreateWheeledVehicle(chassis, spec);
    ASSERT_TRUE(vehicle != nullptr);
    for (float invalid : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                          -std::numeric_limits<float>::infinity()})
    {
        for (unsigned channel = 0; channel < 4; ++channel)
        {
            Spark::NativePhysics::SetVehicleInput(*vehicle, 0, 0, 0, 0);
            chassis->SetActive(false);
            ASSERT_FALSE(chassis->IsActive());
            std::array<float, 4> input{0.5f, 0.2f, 0.1f, 0.3f};
            input[channel] = invalid;
            Spark::NativePhysics::SetVehicleInput(*vehicle, input[0], input[1], input[2], input[3]);
            // Forwarding any part of this rejected input would wake the parked chassis.
            EXPECT_FALSE(chassis->IsActive());
        }
    }
    Spark::NativePhysics::SetVehicleInput(*vehicle, 0.5f, 0.0f, 0.1f, 0.0f);
    EXPECT_TRUE(chassis->IsActive());
    for (unsigned i = 0; i < 10; ++i)
        f.sdk.StepFixed(1.0f / 60.0f);
    EXPECT_TRUE(std::isfinite(Spark::NativePhysics::GetVehicleEngineRPM(*vehicle)));
    EXPECT_GE(Spark::NativePhysics::GetVehicleEngineRPM(*vehicle), spec.minRPM);
    vehicle.reset();
    f.sdk.RemoveBody(chassis);
}
#endif

TEST(Wave6Sdk16Core_FileBackedSessionDestroysRuntimeCreatedPropsAndSpritesOnClose)
{
    Wave6WorkingDirectory cwd(fs::path(SPARK_TEST_SOURCE_DIR) / "Templates" / "EmptyProject");
    World world;
    const EntityID foreign = world.CreateEntity("Wave6ForeignSentinel");
    EngineContext context;
    context.SetWorld(&world);
    auto* scene = context.GetTemplateSceneService();
    ASSERT_TRUE(scene != nullptr);

    const auto session = scene->OpenSession("Wave6FileBacked");
    ASSERT_TRUE(session != Spark::InvalidTemplateSceneSession);
    EXPECT_FALSE(scene->IsSessionActive(session));
    constexpr const char* candidates[] = {"Scenes/RuntimePreview.sparkscene", "Startup.sparkscene"};
    ASSERT_TRUE(scene->LoadSceneFromCandidates(session, candidates, 2));
    ASSERT_TRUE(scene->IsSessionActive(session));
    const size_t afterLoad = world.GetEntityCount();
    EXPECT_GT(afterLoad, size_t{1});

    Spark::TemplateTransform pose{};
    const auto prop = scene->CreateMeshProp(session, "Wave6RuntimeProp", "Assets/Models/Cube.obj", pose);
    const auto sprite = scene->CreateHudSprite(session, "Wave6RuntimeSprite", "Assets/Textures/white.png",
                                               Spark::TemplateSpriteUvRect{}, Spark::TemplateColorRgba{});
    EXPECT_TRUE(prop != Spark::InvalidTemplateEntity);
    EXPECT_TRUE(sprite != Spark::InvalidTemplateEntity);
    EXPECT_EQ(world.GetEntityCount(), afterLoad + size_t{2});

    scene->CloseSession(session);
    EXPECT_EQ(world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(world.GetRegistry().valid(foreign));
}
