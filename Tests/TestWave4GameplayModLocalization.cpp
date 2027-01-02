// Production gameplay actions, mod resources and integer plural forms.
#include "TestFramework.h"
#include "Core/EngineContext.h"
#include "Core/SparkPakWriter.h"
#include "Engine/Dialogue/DialogueSystem.h"
#include "Engine/ECS/Components.h"
#include "Engine/Gameplay/EventResponseSystem.h"
#include "Engine/Localization/LocalizationSystem.h"
#include "Engine/Modding/ModSystem.h"
#include "Engine/Modding/VirtualFileSystem.h"
#include "Graphics/WeatherSystem.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace
{
    namespace fs = std::filesystem;
    using Spark::LocalizationSystem;
    using Spark::PluralCategory;
    using Spark::Gameplay::ActionParam;
    using Spark::Gameplay::ActionType;
    using Spark::Gameplay::EventResponseSystem;
    using Spark::Gameplay::GameplayAction;

    struct ActionFixture
    {
        ::World world;
        EngineContext context;
        EventResponseSystem& system = EventResponseSystem::GetInstance();
        entt::entity entity = world.CreateEntity("actor");
        uint32_t id = static_cast<uint32_t>(entity);

        ActionFixture()
        {
            system.Shutdown();
            system.SetEngineContext(&context);
            system.SetWorld(&world);
            world.AddComponent<Transform>(entity);
        }
        ~ActionFixture() { system.Shutdown(); }

        void Run(ActionType type, std::vector<ActionParam> params = {})
        {
            system.ExecuteActions({{type, std::move(params)}}, id);
        }
    };

    struct TempTree
    {
        fs::path root =
            fs::temp_directory_path() /
            ("spark_w4_gameplay_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

        TempTree() { ASSERT_TRUE(fs::create_directory(root)); }
        ~TempTree()
        {
            std::error_code ec;
            fs::remove_all(root, ec);
        }

        fs::path Write(const fs::path& relative, const std::string& contents)
        {
            const auto path = root / relative;
            fs::create_directories(path.parent_path());
            std::ofstream file(path, std::ios::binary);
            file << contents;
            file.close();
            ASSERT_TRUE(file.good());
            return path;
        }

        void Mod(const std::string& id, int order = 0)
        {
            Write(id + "/mod.json", "{\"id\":\"" + id + "\",\"name\":\"Test\",\"version\":\"1.0\",\"loadOrder\":" +
                                        std::to_string(order) + "}");
        }

        void Pak(const fs::path& relative, const std::string& key, const std::string& text)
        {
            Spark::SparkPakWriter writer;
            writer.AddFile(key, std::vector<uint8_t>(text.begin(), text.end()), false);
            ASSERT_TRUE(writer.Finalize((root / relative).string()));
        }
    };

    struct ModFixture : TempTree
    {
        Spark::VirtualFileSystem& vfs = Spark::VirtualFileSystem::GetInstance();
        const uint32_t baseline = vfs.GetMountCount();
        Spark::ModSystem mods;

        ModFixture() { mods.SetVirtualFileSystem(&vfs); }
        ~ModFixture() { mods.Shutdown(); }
    };

    struct LocaleFixture
    {
        LocalizationSystem& loc = LocalizationSystem::Get();
        const std::string previous = loc.GetCurrentLanguage();
        const std::string fallback = loc.GetFallbackLanguage();
        LocaleFixture()
        {
            loc.SetPluralString(previous, "w4.restore", PluralCategory::Other, "");
            loc.SetFallbackLanguage("en-W4");
        }
        ~LocaleFixture()
        {
            loc.SetFallbackLanguage(fallback);
            loc.SetCurrentLanguage(previous);
        }
    };
} // namespace

TEST(Wave4GameplayVfsI18n_SpawnAndDestroyByName)
{
    ActionFixture f;
    f.Run(ActionType::SpawnEntity, {std::string("crate"), 1.0, -2.0, 3.0});
    ASSERT_TRUE(f.world.GetEntityCount() == 2);
    for (auto entity : f.world.GetEntitiesWith<NameComponent>())
    {
        if (entity != f.entity)
        {
            EXPECT_EQ(f.world.GetComponent<NameComponent>(entity)->name, std::string("crate"));
            const auto* transform = f.world.GetComponent<Transform>(entity);
            ASSERT_TRUE(transform);
            EXPECT_EQ(transform->position.x, 1.0f);
            EXPECT_EQ(transform->position.y, -2.0f);
            EXPECT_EQ(transform->position.z, 3.0f);
        }
    }
    f.Run(ActionType::DestroyEntity, {std::string("crate")});
    EXPECT_EQ(f.world.GetEntityCount(), size_t{1});
    f.Run(ActionType::DestroyEntity, {std::string("missing")});
    EXPECT_TRUE(f.world.GetRegistry().valid(f.entity));
    f.Run(ActionType::DestroyEntity);
    f.Run(ActionType::DestroyEntity);
    EXPECT_FALSE(f.world.GetRegistry().valid(f.entity));
}

TEST(Wave4GameplayVfsI18n_EnableAndVisibility)
{
    ActionFixture f;
    auto& mesh = f.world.AddComponent<MeshRenderer>(f.entity);
    f.Run(ActionType::EnableEntity, {false});
    auto* active = f.world.GetComponent<ActiveComponent>(f.entity);
    ASSERT_TRUE(active);
    EXPECT_FALSE(active->active);
    EXPECT_FALSE(mesh.visible);
    f.Run(ActionType::EnableEntity, {int64_t{1}});
    EXPECT_TRUE(active->active);
    EXPECT_TRUE(mesh.visible);
    f.Run(ActionType::DisableEntity, {f.id});
    EXPECT_FALSE(active->active);
    f.Run(ActionType::EnableEntity, {f.id, true});
    EXPECT_TRUE(active->active);
}

TEST(Wave4GameplayVfsI18n_ContextWorldAndSetPosition)
{
    ActionFixture f;
    f.context.SetWorld(&f.world);
    f.system.SetWorld(nullptr);
    auto& mesh = f.world.AddComponent<MeshRenderer>(f.entity);
    mesh.worldMatrixDirty = false;
    f.Run(ActionType::SetPosition, {2.0, -4.0, 6.0});
    const auto& position = f.world.GetComponent<Transform>(f.entity)->position;
    EXPECT_EQ(position.x, 2.0f);
    EXPECT_EQ(position.y, -4.0f);
    EXPECT_EQ(position.z, 6.0f);
    EXPECT_TRUE(mesh.worldMatrixDirty);
}

TEST(Wave4GameplayVfsI18n_TeleportExplicitTargetResetsMotion)
{
    ActionFixture f;
    const auto other = f.world.CreateEntity("other");
    auto& transform = f.world.AddComponent<Transform>(other);
    auto& rigid = f.world.AddComponent<RigidBodyComponent>(other);
    auto& mesh = f.world.AddComponent<MeshRenderer>(other);
    mesh.worldMatrixDirty = false;
    rigid.linearVelocity = {1, 2, 3};
    rigid.angularVelocity = {4, 5, 6};
    f.Run(ActionType::TeleportEntity, {static_cast<uint32_t>(other), 10.0, 20.0, 30.0});
    EXPECT_EQ(transform.position.z, 30.0f);
    EXPECT_EQ(f.world.GetComponent<Transform>(f.entity)->position.z, 0.0f);
    EXPECT_TRUE(mesh.worldMatrixDirty);
    EXPECT_EQ(rigid.linearVelocity.x, 0.0f);
    EXPECT_EQ(rigid.angularVelocity.z, 0.0f);
}

TEST(Wave4GameplayVfsI18n_MoveTowardClampsStep)
{
    ActionFixture f;
    auto& mesh = f.world.AddComponent<MeshRenderer>(f.entity);
    mesh.worldMatrixDirty = false;
    const auto& position = f.world.GetComponent<Transform>(f.entity)->position;
    f.Run(ActionType::MoveTowards, {3.0, 4.0, 0.0, 2.5});
    EXPECT_NEAR(position.x, 1.5f, 0.0001f);
    EXPECT_NEAR(position.y, 2.0f, 0.0001f);
    EXPECT_TRUE(mesh.worldMatrixDirty);
    f.Run(ActionType::MoveToward, {3.0, 4.0, 0.0, 100.0});
    EXPECT_EQ(position.x, 3.0f);
    EXPECT_EQ(position.y, 4.0f);
    f.Run(ActionType::MoveToward, {3.0, 4.0, 0.0, 1.0});
    EXPECT_EQ(position.x, 3.0f);
}

TEST(Wave4GameplayVfsI18n_ForceAndImpulseAccumulate)
{
    ActionFixture f;
    auto& body = f.world.AddComponent<RigidBodyComponent>(f.entity);
    body.mass = 2;
    f.Run(ActionType::ApplyForce, {2.0, 0.0, -4.0});
    EXPECT_EQ(body.linearVelocity.x, 1.0f);
    f.Run(ActionType::ApplyImpulse, {6.0, 4.0, 0.0});
    EXPECT_EQ(body.linearVelocity.x, 4.0f);
    EXPECT_EQ(body.linearVelocity.y, 2.0f);
    EXPECT_EQ(body.linearVelocity.z, -2.0f);
    body.mass = 0;
    f.Run(ActionType::ApplyImpulse, {1.0, 1.0, 1.0});
    EXPECT_EQ(body.linearVelocity.x, 4.0f);
}

TEST(Wave4GameplayVfsI18n_HealthDamageHealingAndRevival)
{
    ActionFixture f;
    auto& health = f.world.AddComponent<HealthComponent>(f.entity);
    health.maxHealth = 80;
    f.Run(ActionType::SetHealth, {100.0});
    EXPECT_EQ(health.health, 80.0f);
    f.Run(ActionType::DealDamage, {30.0});
    f.Run(ActionType::HealEntity, {10.0});
    EXPECT_EQ(health.health, 60.0f);
    f.Run(ActionType::DealDamage, {-50.0});
    f.Run(ActionType::HealEntity, {-5.0});
    EXPECT_EQ(health.health, 60.0f);
    f.Run(ActionType::SetHealth, {-1.0});
    EXPECT_TRUE(health.isDead);
    f.Run(ActionType::HealEntity, {50.0});
    EXPECT_EQ(health.health, 0.0f);
    f.Run(ActionType::SetHealth, {30.0});
    EXPECT_FALSE(health.isDead);
    f.Run(ActionType::DealDamage, {30.0});
    EXPECT_TRUE(health.isDead);
}

TEST(Wave4GameplayVfsI18n_InvalidNumbersAreAtomic)
{
    ActionFixture f;
    const auto& health = f.world.AddComponent<HealthComponent>(f.entity);
    auto& body = f.world.AddComponent<RigidBodyComponent>(f.entity);
    body.linearVelocity.x = 7;
    auto& mesh = f.world.AddComponent<MeshRenderer>(f.entity);
    mesh.worldMatrixDirty = false;
    for (double bad : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
                       (std::numeric_limits<double>::max)()})
    {
        f.Run(ActionType::SpawnEntity, {std::string("bad"), bad, 1.0, 2.0});
        f.Run(ActionType::SetPosition, {3.0, bad, 1.0});
        f.Run(ActionType::TeleportEntity, {3.0, 1.0, bad});
        f.Run(ActionType::MoveToward, {3.0, 4.0, 1.0, bad});
        f.Run(ActionType::ApplyForce, {1.0, bad, 1.0});
        f.Run(ActionType::ApplyImpulse, {bad, 1.0, 1.0});
        f.Run(ActionType::SetHealth, {bad});
        f.Run(ActionType::DealDamage, {bad});
        f.Run(ActionType::HealEntity, {bad});
    }
    EXPECT_EQ(f.world.GetEntityCount(), size_t{1});
    EXPECT_EQ(health.health, 100.0f);
    EXPECT_EQ(body.linearVelocity.x, 7.0f);
    EXPECT_FALSE(mesh.worldMatrixDirty);
    EXPECT_EQ(f.world.GetComponent<Transform>(f.entity)->position.x, 0.0f);
}

TEST(Wave4GameplayVfsI18n_MissingBindingsAndStaleEntity)
{
    ActionFixture f;
    f.system.SetWorld(nullptr);
    f.Run(ActionType::SpawnEntity, {std::string("unbound")});
    f.Run(ActionType::DestroyEntity);
    EXPECT_EQ(f.world.GetEntityCount(), size_t{1});
    f.system.SetWorld(&f.world);
    f.world.DestroyEntity(f.entity);
    const auto replacement = f.world.CreateEntity("replacement");
    const auto& transform = f.world.AddComponent<Transform>(replacement);
    const auto& health = f.world.AddComponent<HealthComponent>(replacement);
    f.Run(ActionType::TeleportEntity, {7.0, 8.0, 9.0});
    f.Run(ActionType::DealDamage, {50.0});
    f.Run(ActionType::DestroyEntity);
    ASSERT_TRUE(f.world.GetRegistry().valid(replacement));
    EXPECT_EQ(transform.position.x, 0.0f);
    EXPECT_EQ(health.health, 100.0f);
}

TEST(Wave4GameplayVfsI18n_HeadlessAudioDialogueAndShutdown)
{
    ActionFixture f;
    f.Run(ActionType::PlaySound, {std::string("bell.wav")});
    f.Run(ActionType::StopSound, {std::string("bell.wav")});
    f.Run(ActionType::ShowDialogue, {std::string("intro")});
    EXPECT_EQ(f.system.GetLastPlayedSound(), std::string("bell.wav"));
    EXPECT_EQ(f.system.GetLastStoppedSound(), std::string("bell.wav"));
    EXPECT_EQ(f.system.GetActiveDialogue(), std::string("intro"));
    EXPECT_EQ(f.system.GetActionExecutionCount(ActionType::PlaySound), uint64_t{1});
    f.system.Shutdown();
    EXPECT_TRUE(f.system.GetLastPlayedSound().empty());
    EXPECT_TRUE(f.system.GetLastStoppedSound().empty());
    EXPECT_TRUE(f.system.GetActiveDialogue().empty());
    EXPECT_EQ(f.system.GetActionExecutionCount(ActionType::PlaySound), uint64_t{0});
}

TEST(Wave4GameplayVfsI18n_ConversationHook)
{
    Spark::DialogueSystem dialogue;
    ActionFixture f;
    Spark::DialogueNode node;
    node.id = "start";
    node.text = "Hello";
    dialogue.RegisterDialogue("intro", "start", {node});
    f.context.SetDialogue(&dialogue);
    f.Run(ActionType::ShowDialogue, {std::string("intro")});
    EXPECT_TRUE(dialogue.IsConversationActive());
    EXPECT_EQ(dialogue.GetState().currentNodeId, std::string("start"));
}

TEST(Wave4GameplayVfsI18n_WeatherServiceTransition)
{
    Spark::WeatherSystem weather;
    ActionFixture f;
    f.context.SetWeather(&weather);
    f.Run(ActionType::SetWeather, {int64_t{1}, 0.75, 0.5});
    EXPECT_TRUE(weather.IsTransitioning());
    weather.Update(0.6f);
    EXPECT_TRUE(weather.GetCurrentState().type == Spark::WeatherType::Rain);
    EXPECT_NEAR(weather.GetCurrentState().intensity, 0.75f, 0.001f);
    f.Run(ActionType::SetWeather, {int64_t{2}, 1.0, std::numeric_limits<double>::infinity()});
    EXPECT_FALSE(weather.IsTransitioning());
}

TEST(Wave4GameplayVfsI18n_CustomSelfRemovalAndReset)
{
    ActionFixture f;
    int calls = 0;
    f.system.RegisterCustomAction("score",
                                  [&](const GameplayAction& action, uint32_t id)
                                  {
                                      EXPECT_EQ(id, f.id);
                                      EXPECT_EQ(std::get<int64_t>(action.params.at(1)), int64_t{42});
                                      f.system.UnregisterCustomAction("score");
                                      ++calls;
                                  });
    f.Run(ActionType::Custom, {std::string("score"), int64_t{42}});
    f.Run(ActionType::Custom, {std::string("score")});
    EXPECT_EQ(calls, 1);
    f.system.RegisterCustomAction("score", [&](const GameplayAction&, uint32_t) { ++calls; });
    f.system.Shutdown();
    f.Run(ActionType::Custom, {std::string("score")});
    EXPECT_EQ(calls, 1);
}

TEST(Wave4GameplayVfsI18n_AssetsAndPakMountedBeforeCallback)
{
    ModFixture f;
    f.Mod("w4mixed");
    f.Write("w4mixed/Assets/w4/loose.txt", "loose");
    f.Pak("w4mixed/data.spk", "w4/packed.txt", "packed");
    f.Pak("w4mixed/extra.SPK", "w4/extra.txt", "extra");
    f.Pak("w4mixed/Assets/nested.spk", "w4/hidden.txt", "hidden");
    ASSERT_TRUE(f.mods.ScanForMods(f.root.string()) == 1);
    bool available = false;
    f.mods.OnModLoaded(
        [&](const std::string&) {
            available =
                f.vfs.ReadTextFile("w4/loose.txt") == "loose" && f.vfs.ReadTextFile("w4/packed.txt") == "packed";
        });
    ASSERT_TRUE(f.mods.EnableMod("w4mixed"));
    ASSERT_TRUE(f.mods.LoadEnabledMods());
    EXPECT_TRUE(available);
    EXPECT_EQ(f.vfs.GetMountCount(), f.baseline + 3);
    EXPECT_EQ(f.vfs.ResolveProvider("w4/loose.txt"), std::string("mod:w4mixed:assets"));
    EXPECT_EQ(f.vfs.ResolveProvider("w4/packed.txt"), std::string("mod:w4mixed:pak:data.spk"));
    EXPECT_EQ(f.vfs.ReadTextFile("w4/extra.txt"), std::string("extra"));
    EXPECT_FALSE(f.vfs.Exists("w4/hidden.txt"));
    ASSERT_TRUE(f.mods.LoadMod("w4mixed"));
    EXPECT_EQ(f.vfs.GetMountCount(), f.baseline + 3);
    f.mods.UnloadMod("w4mixed");
    EXPECT_EQ(f.vfs.GetMountCount(), f.baseline);
    EXPECT_FALSE(f.vfs.Exists("w4/packed.txt"));
    EXPECT_FALSE(f.vfs.Exists("w4/loose.txt"));
}

TEST(Wave4GameplayVfsI18n_PriorityIndependentOfLoadSequence)
{
    ModFixture f;
    f.Mod("w4low", 1);
    f.Mod("w4high", 9);
    f.Write("w4low/Assets/w4/shared", "base");
    f.Pak("w4high/override.spk", "w4/shared", "override");
    ASSERT_TRUE(f.mods.ScanForMods(f.root.string()) == 2);
    ASSERT_TRUE(f.mods.LoadMod("w4high"));
    ASSERT_TRUE(f.mods.LoadMod("w4low"));
    EXPECT_EQ(f.vfs.ReadTextFile("w4/shared"), std::string("override"));
    f.mods.UnloadMod("w4high");
    EXPECT_EQ(f.vfs.ReadTextFile("w4/shared"), std::string("base"));
    f.mods.Shutdown();
    EXPECT_EQ(f.vfs.GetMountCount(), f.baseline);
    EXPECT_FALSE(f.vfs.Exists("w4/shared"));
}

TEST(Wave4GameplayVfsI18n_ApplyEnabledModsRemovesDisabledMounts)
{
    ModFixture f;
    f.Mod("w4toggle");
    f.Write("w4toggle/Assets/w4/toggle.txt", "loose");
    f.Pak("w4toggle/toggle.spk", "w4/toggle.bin", "packed");
    ASSERT_TRUE(f.mods.ScanForMods(f.root.string()) == 1);
    ASSERT_TRUE(f.mods.EnableMod("w4toggle"));
    ASSERT_TRUE(f.mods.LoadEnabledMods());
    ASSERT_TRUE(f.vfs.GetMountCount() == f.baseline + 2);
    f.mods.DisableMod("w4toggle");
    ASSERT_TRUE(f.mods.LoadEnabledMods());
    EXPECT_EQ(f.vfs.GetMountCount(), f.baseline);
    EXPECT_FALSE(f.vfs.Exists("w4/toggle.txt"));
    EXPECT_FALSE(f.vfs.Exists("w4/toggle.bin"));
    ASSERT_TRUE(f.mods.EnableMod("w4toggle"));
    ASSERT_TRUE(f.mods.LoadEnabledMods());
    EXPECT_EQ(f.vfs.GetMountCount(), f.baseline + 2);
    f.mods.UnloadAll();
    EXPECT_EQ(f.vfs.GetMountCount(), f.baseline);
}

TEST(Wave4GameplayVfsI18n_InvalidPakDoesNotPublishLooseFiles)
{
    ModFixture f;
    f.Mod("w4invalid");
    f.Write("w4invalid/Assets/w4/partial", "partial");
    f.Write("w4invalid/bad.spk", "broken");
    ASSERT_TRUE(f.mods.ScanForMods(f.root.string()) == 1);
    EXPECT_FALSE(f.mods.LoadMod("w4invalid"));
    EXPECT_FALSE(f.vfs.Exists("w4/partial"));
    EXPECT_TRUE(f.mods.GetModState("w4invalid") == Spark::ModState::Error);
    EXPECT_EQ(f.vfs.GetMountCount(), f.baseline);
}

TEST(Wave4GameplayVfsI18n_PackedScriptsRejected)
{
    ModFixture f;
    f.Mod("w4scripts");
    f.Pak("w4scripts/script.spk", "levels/code.AS", "script");
    ASSERT_TRUE(f.mods.ScanForMods(f.root.string()) == 1);
    EXPECT_FALSE(f.mods.LoadMod("w4scripts"));
    EXPECT_EQ(f.vfs.GetMountCount(), f.baseline);
}

TEST(Wave4GameplayVfsI18n_RejectsLinkedAssetsAfterDiscovery)
{
    ModFixture f;
    f.Mod("w4linked");
    f.Write("outside/w4/escape.txt", "outside");
    ASSERT_TRUE(f.mods.ScanForMods(f.root.string()) == 1);
    std::error_code ec;
    fs::create_directory_symlink(f.root / "outside", f.root / "w4linked/Assets", ec);
    if (ec)
    {
        SKIP_TEST("Directory symlinks unavailable on this host");
    }
    EXPECT_FALSE(f.mods.LoadMod("w4linked"));
    EXPECT_FALSE(f.vfs.Exists("w4/escape.txt"));
    EXPECT_EQ(f.vfs.GetMountCount(), f.baseline);
}

TEST(Wave4GameplayVfsI18n_RejectsLinkedPakAfterDiscovery)
{
    ModFixture f;
    f.Mod("w4linkedpak");
    f.Pak("outside.spk", "w4/escape.dat", "outside");
    ASSERT_TRUE(f.mods.ScanForMods(f.root.string()) == 1);
    std::error_code ec;
    fs::create_symlink(f.root / "outside.spk", f.root / "w4linkedpak/data.spk", ec);
    if (ec)
    {
        SKIP_TEST("File symlinks unavailable on this host");
    }
    EXPECT_FALSE(f.mods.LoadMod("w4linkedpak"));
    EXPECT_FALSE(f.vfs.Exists("w4/escape.dat"));
    EXPECT_EQ(f.vfs.GetMountCount(), f.baseline);
}

TEST(Wave4GameplayVfsI18n_CardinalOneAndInvariantLanguages)
{
    using enum PluralCategory;
    for (const auto* code : {"en", "de", "es-MX", "it"})
    {
        EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory(code, -1) == One);
        EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory(code, 0) == Other);
        EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory(code, 11) == Other);
    }
    for (const auto* code : {"fr-CA", "PT_br"})
    {
        EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory(code, 0) == One);
        EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory(code, 1) == One);
        EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory(code, -2) == Other);
    }
    for (const auto* code : {"zh-Hant", "ja", "ko"})
    {
        EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory(code, 1) == Other);
    }
}

TEST(Wave4GameplayVfsI18n_SlavicBoundaries)
{
    using enum PluralCategory;
    for (const auto* code : {"ru", "uk", "pl"})
    {
        EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory(code, 1) == One);
        EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory(code, -24) == Few);
        EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory(code, 102) == Few);
        for (int count : {0, 5, 11, 12, 13, 14, 115})
        {
            EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory(code, count) == Many);
        }
        EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory(code, (std::numeric_limits<int64_t>::min)()) == Many);
    }
    EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory("ru", -21) == One);
    EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory("uk", 1000000000001LL) == One);
    EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory("pl", 21) == Many);
}

TEST(Wave4GameplayVfsI18n_ArabicBoundaries)
{
    using enum PluralCategory;
    const auto category = [](int64_t n) { return LocalizationSystem::EvaluatePluralCategory("ar", n); };
    EXPECT_TRUE(category(0) == Zero);
    EXPECT_TRUE(category(-1) == One);
    EXPECT_TRUE(category(2) == Two);
    EXPECT_TRUE(category(103) == Few);
    EXPECT_TRUE(category(10) == Few);
    EXPECT_TRUE(category(11) == Many);
    EXPECT_TRUE(category(-199) == Many);
    EXPECT_TRUE(category(100) == Other);
    EXPECT_TRUE(category(102) == Other);
}

TEST(Wave4GameplayVfsI18n_FormFallbackReevaluatesLanguage)
{
    LocaleFixture f;
    f.loc.SetPluralString("en-W4", "w4.gems", PluralCategory::One, "{count} gem");
    f.loc.SetPluralString("en-W4", "w4.gems", PluralCategory::Other, "{count} gems / {0} / {count}");
    f.loc.SetPluralString("ru-W4", "w4.gems", PluralCategory::Few, "few {count}");
    f.loc.SetPluralString("ru-W4-X", "w4.other", PluralCategory::Other, "region {0}");
    ASSERT_TRUE(f.loc.SetCurrentLanguage("ru-W4-X"));
    EXPECT_EQ(f.loc.GetPluralString("w4.gems", -3), std::string("few -3"));
    EXPECT_EQ(f.loc.GetPluralString("w4.gems", 21), std::string("21 gems / 21 / 21"));
    EXPECT_EQ(f.loc.GetPluralString("w4.gems", -1), std::string("-1 gem"));
    EXPECT_EQ(f.loc.GetPluralString("w4.other", 1), std::string("region 1"));
    EXPECT_EQ(f.loc.GetPluralString("w4.missing", 2), std::string("[w4.missing]"));
    f.loc.SetPluralString("ru-W4", "w4.gems", PluralCategory::Other, "local");
    EXPECT_EQ(f.loc.GetPluralString("w4.gems", 21), std::string("local"));
}

TEST(Wave4GameplayVfsI18n_NestedJsonAcrossLanguages)
{
    LocaleFixture f;
    TempTree temp;
    const auto path = temp.Write("forms.json", R"({
        "w4.title":"Inventory", "items_count":{"zero":"zero", "one":"one {0}", "two":"two",
        "few":"few {count}", "many":"many", "other":"other {count}"}, "coins":{"other":"coins"}
    })");
    struct Example
    {
        const char* language;
        int64_t count;
        const char* expected;
    };
    const Example cases[] = {{"en-W4", -1, "one -1"}, {"fr-W4", 0, "one 0"}, {"ru-W4", 22, "few 22"},
                             {"pl-W4", 21, "many"},   {"ar-W4", 0, "zero"},  {"ar-W4", 2, "two"},
                             {"ja-W4", 1, "other 1"}};
    for (const auto& example : cases)
    {
        ASSERT_TRUE(f.loc.LoadLanguage(example.language, path.string()));
        ASSERT_TRUE(f.loc.SetCurrentLanguage(example.language));
        EXPECT_EQ(f.loc.GetPluralString("items_count", example.count), std::string(example.expected));
        EXPECT_EQ(f.loc.GetPluralString("coins", 1), std::string("coins"));
        EXPECT_EQ(f.loc.GetString("w4.title"), std::string("Inventory"));
        EXPECT_EQ(f.loc.GetString("few"), std::string("few"));
    }
}

TEST(Wave4GameplayVfsI18n_PluralReloadIsTransactional)
{
    LocaleFixture f;
    TempTree temp;
    const auto path = temp.Write("forms.json", R"({"w4.items":{"other":"{0} pieces"}})");
    ASSERT_TRUE(f.loc.LoadLanguage("en-W4-reload", path.string()));
    ASSERT_TRUE(f.loc.SetCurrentLanguage("en-W4-reload"));
    temp.Write("forms.json", R"({"w4.items":{"one":"bad"})");
    EXPECT_FALSE(f.loc.LoadLanguage("en-W4-reload", path.string()));
    EXPECT_EQ(f.loc.GetPluralString("w4.items", 2), std::string("2 pieces"));
    temp.Write("forms.json", R"({"w4.title":"plain"})");
    ASSERT_TRUE(f.loc.LoadLanguage("en-W4-reload", path.string()));
    EXPECT_EQ(f.loc.GetPluralString("w4.items", 2), std::string("[w4.items]"));
}

TEST(Wave4GameplayVfsI18n_DisableModUnmountsImmediatelyAndCldrPtPtFrenchMany)
{
    ModFixture f;
    f.Mod("w4disable");
    f.Write("w4disable/Assets/w4/live.txt", "modded");
    ASSERT_EQ(f.mods.ScanForMods(f.root.string()), size_t{1});
    f.mods.EnableMod("w4disable");
    ASSERT_TRUE(f.mods.LoadEnabledMods());
    EXPECT_TRUE(f.vfs.Exists("w4/live.txt"));

    f.mods.DisableMod("w4disable");
    EXPECT_FALSE(f.mods.IsModActive("w4disable"));
    EXPECT_FALSE(f.vfs.Exists("w4/live.txt"));
    EXPECT_EQ(f.vfs.GetMountCount(), f.baseline);

    using enum PluralCategory;
    EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory("pt-PT", 0) == Other);
    EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory("pt-PT", 1) == One);
    EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory("pt-BR", 0) == One);
    EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory("fr", 0) == One);
    EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory("fr", 1) == One);
    EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory("fr-FR", 1'000'000) == Many);
    EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory("fr", 2'000'000) == Many);
    EXPECT_TRUE(LocalizationSystem::EvaluatePluralCategory("fr", 1'000'001) == Other);
}
