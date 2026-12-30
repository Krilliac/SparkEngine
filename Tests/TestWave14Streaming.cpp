#include "TestFramework.h"

#include "Core/EngineContext.h"
#include "Core/ModuleManager.h"
#include <Spark/Version.h>
#include "Engine/Streaming/AreaAssetLoader.h"
#include "Engine/Streaming/DirectStorageLoader.h"
#include "Engine/Streaming/SeamlessAreaManager.h"
#include "Utils/ScopeGuard.h"
#include <Spark/ITemplateSceneService.h>
#include <Spark/NativeDiagnostics.h>

#ifdef SPARK_TEST_HAS_IMGUI
#include "../GameModules/SparkGameMMO/Source/World/MMOWorldSetup.h"
#endif

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

namespace
{
    namespace Areas = Spark::Streaming;

    class StreamingClientContext final : public EngineContext
    {
      public:
        // Select the MMO client. A dedicated host would start a network server.
        bool IsHeadless() const override { return false; }
    };

    struct StreamingLifetime
    {
        Areas::SeamlessAreaManager& manager = Areas::SeamlessAreaManager::GetInstance();
        StreamingClientContext context;

        StreamingLifetime() { manager.Shutdown(); }
        ~StreamingLifetime() { manager.Shutdown(); }

        void StartHost()
        {
            manager.Initialize();
            context.SetAreaStreaming(&manager);
        }
    };

    constexpr float kAreaMinimum[3]{-5.0f, -5.0f, -5.0f};
    constexpr float kAreaMaximum[3]{5.0f, 5.0f, 5.0f};
} // namespace

TEST(Wave14Streaming_DeclaredManifestsSurviveStartButNotCancelledStartup)
{
    Areas::AreaAssetLoader loader;
    Areas::SceneManifest manifest;
    manifest.name = "West ridge";
    manifest.meshPaths = {"Assets/Models/Ridge.obj"};
    manifest.audioPaths = {"Assets/Audio/Wind.wav"};
    loader.SetManifest(1, manifest);
    loader.SetManifest(2, manifest);
    loader.RemoveManifest(2);
    loader.Initialize();
    const auto* retained = loader.GetManifest(1);
    ASSERT_TRUE(retained != nullptr);
    EXPECT_EQ(retained->name, manifest.name);
    EXPECT_TRUE(retained->meshPaths == manifest.meshPaths);
    EXPECT_TRUE(retained->audioPaths == manifest.audioPaths);
    EXPECT_FALSE(loader.HasManifest(2));
    loader.Shutdown();
    EXPECT_FALSE(loader.HasManifest(1));

    loader.SetManifest(3, manifest);
    loader.Shutdown();
    loader.Initialize();
    EXPECT_FALSE(loader.HasManifest(3));
    loader.Shutdown();
}

TEST(Wave14Streaming_PreInitRegistrationsParticipateInStreamingAndCleanup)
{
    int loaded = 0;
    StreamingLifetime lifetime;
    auto& manager = lifetime.manager;
    Areas::AreaDefinition def;
    def.areaId = 90;
    def.name = "Lower gate";
    def.boundsMin = {20.0f, -1.0f, -1.0f};
    def.boundsMax = {21.0f, 1.0f, 1.0f};
    manager.RegisterArea(def, Areas::SceneManifest{});
    // The latest definition replaces the provisional one without leaving duplicate work.
    def.boundsMin = {-1.0f, -1.0f, -1.0f};
    def.boundsMax = {1.0f, 1.0f, 1.0f};
    def.name = "Upper gate";
    manager.RegisterArea(def, Areas::SceneManifest{});
    auto removed = def;
    removed.areaId = 91;
    manager.RegisterArea(removed, Areas::SceneManifest{});
    manager.UnregisterArea(removed.areaId);
    manager.RegisterStateCallback(
        [&loaded](Areas::AreaID, Areas::AreaState state)
        {
            if (state == Areas::AreaState::Loaded)
            {
                ++loaded;
            }
        });
    manager.Update(1.0f);
    EXPECT_EQ(loaded, 0);
    lifetime.StartHost();
    manager.Update(1.0f);
    ASSERT_TRUE(manager.GetAssetLoader().HasManifest(def.areaId));
    EXPECT_FALSE(manager.GetAssetLoader().HasManifest(removed.areaId));
    EXPECT_EQ(manager.GetCurrentArea(), def.areaId);
    ASSERT_EQ(manager.GetLoadedAreas().size(), 1u);
    EXPECT_EQ(manager.GetLoadedAreas().front(), def.areaId);
    EXPECT_EQ(loaded, 1);
    EXPECT_TRUE(manager.Console_GetStatus().contains("[90] Upper gate"));
    manager.UnregisterArea(def.areaId);
    EXPECT_EQ(manager.GetCurrentArea(), Areas::INVALID_AREA_ID);
    EXPECT_TRUE(manager.GetLoadedAreas().empty());
    EXPECT_FALSE(manager.GetAssetLoader().HasManifest(def.areaId));
}

TEST(Wave14Streaming_FallbackAndHostedRegistrationsUnwindAcrossStartup)
{
    StreamingLifetime lifetime;
    auto* sdk = lifetime.context.GetTemplateSceneService();
    ASSERT_TRUE(sdk != nullptr);
    ASSERT_TRUE(lifetime.context.GetAreaStreaming() == nullptr);
    const char* meshes[]{"Assets/Models/Original.obj"};
    const char* textures[]{"Assets/Textures/Original.png"};
    constexpr uint32_t id = 42;
    ASSERT_TRUE(Spark::NativeDiagnostics::StreamingRegisterArea(&lifetime.context, id, "Original", kAreaMinimum,
                                                                kAreaMaximum, 8, meshes, 1, textures, 1, nullptr, 0));
    const char* replacement[]{"Assets/Audio/Candidate.wav"};
    ASSERT_TRUE(sdk->RegisterStreamingArea(id, "Candidate", kAreaMinimum, kAreaMaximum, 5, nullptr, 0, nullptr, 0,
                                           replacement, 1));
    lifetime.StartHost();
    auto& loader = lifetime.manager.GetAssetLoader();
    const auto* active = loader.GetManifest(id);
    ASSERT_TRUE(active && active->audioPaths.size() == 1u);
    EXPECT_EQ(active->name, std::string("Candidate"));
    EXPECT_EQ(active->audioPaths.front(), std::string(replacement[0]));
    EXPECT_TRUE(active->meshPaths.empty());
    sdk->UnregisterStreamingArea(id);
    const auto* restored = loader.GetManifest(id);
    ASSERT_TRUE(restored && restored->meshPaths.size() == 1u && restored->texturePaths.size() == 1u);
    EXPECT_EQ(restored->meshPaths.front(), std::string(meshes[0]));
    EXPECT_EQ(restored->texturePaths.front(), std::string(textures[0]));
    EXPECT_TRUE(restored->audioPaths.empty());
    EXPECT_TRUE(lifetime.manager.Console_GetStatus().contains("[42] Original"));
    Spark::NativeDiagnostics::StreamingUnregisterArea(&lifetime.context, id);
    EXPECT_FALSE(loader.HasManifest(id));
    EXPECT_FALSE(lifetime.manager.Console_GetStatus().contains("[42] "));
}

namespace
{
    // Use separate production managers like ReloadModule's live and staging managers.
    // Both images deliberately report the same public name and claim the same ID.
    class StreamingImage final : public Spark::IModule
    {
      public:
        StreamingImage(const char* name, const char* mesh, bool failAfterRegister = false)
            : m_name(name), m_mesh(mesh), m_failAfterRegister(failAfterRegister)
        {
        }

        static void DestroyStackInstance(Spark::IModule*) {}

        Spark::ModuleInfo GetModuleInfo() const override
        {
            Spark::ModuleInfo info{};
            info.name = "Wave14StreamingImage";
            info.version = "1.0.0";
            info.sdkVersion = SPARK_SDK_VERSION;
            info.kind = Spark::ModuleKind::Addon;
            return info;
        }

        bool OnLoad(Spark::IEngineContext* context) override
        {
            m_sdk = context->GetTemplateSceneService();
            const char* meshes[]{m_mesh};
            registered = m_sdk && m_sdk->RegisterStreamingArea(42, m_name, kAreaMinimum, kAreaMaximum, 3, meshes, 1,
                                                               nullptr, 0, nullptr, 0);
            return registered && !m_failAfterRegister;
        }

        void OnUpdate(float) override {}
        void OnUnload() override
        {
            if (registered)
            {
                m_sdk->UnregisterStreamingArea(42);
            }
            ++unloads;
        }

        bool registered = false;
        int unloads = 0;

      private:
        Spark::ITemplateSceneService* m_sdk = nullptr;
        const char* m_name;
        const char* m_mesh;
        bool m_failAfterRegister;
    };

    bool HasImageManifest(Areas::SeamlessAreaManager& manager, const char* name, const char* mesh)
    {
        const auto* active = manager.GetAssetLoader().GetManifest(42);
        return active && active->name == name && active->meshPaths.size() == 1 && active->meshPaths.front() == mesh &&
               manager.Console_GetStatus().contains(std::string("[42] ") + name);
    }
} // namespace

TEST(Wave14Streaming_ReplacementRetainsTheSurvivingImageInEitherReleaseOrder)
{
    for (const bool commit : {true, false})
    {
        StreamingLifetime lifetime;
        StreamingImage outgoing("Original", "Old.obj");
        StreamingImage replacement("Candidate", "New.obj");
        ModuleManager live;
        ModuleManager staged;
        ASSERT_TRUE(live.RegisterModuleInstance(&outgoing, &StreamingImage::DestroyStackInstance));
        ASSERT_TRUE(live.InitializeAll(&lifetime.context));
        lifetime.StartHost();
        ASSERT_TRUE(HasImageManifest(lifetime.manager, "Original", "Old.obj"));
        ASSERT_TRUE(staged.RegisterModuleInstance(&replacement, &StreamingImage::DestroyStackInstance));
        ASSERT_TRUE(staged.InitializeAll(&lifetime.context));
        ASSERT_TRUE(HasImageManifest(lifetime.manager, "Candidate", "New.obj"));

        auto& first = commit ? live : staged;
        auto& second = commit ? staged : live;
        ASSERT_TRUE(first.ShutdownAll());
        ASSERT_EQ((commit ? outgoing : replacement).unloads, 1);
        ASSERT_TRUE(
            HasImageManifest(lifetime.manager, commit ? "Candidate" : "Original", commit ? "New.obj" : "Old.obj"));
        ASSERT_TRUE(second.ShutdownAll());
        EXPECT_EQ(outgoing.unloads, 1);
        EXPECT_EQ(replacement.unloads, 1);
        EXPECT_FALSE(lifetime.manager.GetAssetLoader().HasManifest(42));
        EXPECT_FALSE(lifetime.manager.Console_GetStatus().contains("[42] "));
    }
}

TEST(Wave14Streaming_FailedInProcessLoadRollsBackWithoutAnExplicitSdkRelease)
{
    StreamingLifetime lifetime;
    StreamingImage outgoing("Original", "Old.obj");
    StreamingImage replacement("Incomplete", "Partial.obj", true);
    ModuleManager live;
    ModuleManager staged;
    ASSERT_TRUE(live.RegisterModuleInstance(&outgoing, &StreamingImage::DestroyStackInstance));
    ASSERT_TRUE(live.InitializeAll(&lifetime.context));
    lifetime.StartHost();
    ASSERT_TRUE(staged.RegisterModuleInstance(&replacement, &StreamingImage::DestroyStackInstance));
    EXPECT_FALSE(staged.InitializeAll(&lifetime.context));
    ASSERT_TRUE(replacement.registered);
    EXPECT_EQ(replacement.unloads, 0);
    ASSERT_TRUE(HasImageManifest(lifetime.manager, "Original", "Old.obj"));
    ASSERT_TRUE(live.ShutdownAll());
    EXPECT_FALSE(lifetime.manager.GetAssetLoader().HasManifest(42));
}

TEST(Wave14Streaming_PreInitSdkManifestActuallyLoadsAndReleasesItsAsset)
{
    namespace fs = std::filesystem;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path directory = "wave14_streaming_" + std::to_string(stamp);
    ASSERT_TRUE(fs::create_directory(directory));
    const auto asset = directory / "gate.obj";
    auto cleanup = Spark::MakeScopeExit(
        [&]()
        {
            std::error_code ec;
            fs::remove(asset, ec);
            fs::remove(directory, ec);
        });
    {
        std::ofstream mesh(asset, std::ios::binary);
        mesh << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
        mesh.close();
        ASSERT_TRUE(mesh.good());
    }

    StreamingLifetime lifetime;
    auto* sdk = lifetime.context.GetTemplateSceneService();
    ASSERT_TRUE(sdk != nullptr);
    const auto path = asset.generic_string();
    const char* meshes[]{path.c_str()};
    constexpr uint32_t id = 73;
    ASSERT_TRUE(
        sdk->RegisterStreamingArea(id, "Gate", kAreaMinimum, kAreaMaximum, 2, meshes, 1, nullptr, 0, nullptr, 0));
    lifetime.StartHost();
    auto& manager = lifetime.manager;
    auto& storage = Areas::DirectStorageLoader::GetInstance();
    const auto baseline = storage.GetRetainedBufferCount();
    manager.Update(1.0f);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (manager.GetAreaState(id) == Areas::AreaState::Loading && std::chrono::steady_clock::now() < deadline)
    {
        manager.Update(0.05f);
        std::this_thread::yield();
    }
    ASSERT_TRUE(manager.GetAreaState(id) == Areas::AreaState::Loaded);
    EXPECT_EQ(manager.GetAssetLoader().GetLoadedAssetCount(id), 1u);
    EXPECT_EQ(storage.GetRetainedBufferCount(), baseline + 1);
    sdk->UnregisterStreamingArea(id);
    EXPECT_EQ(storage.GetRetainedBufferCount(), baseline);
    EXPECT_FALSE(manager.GetAssetLoader().HasManifest(id));
}

TEST(Wave14Streaming_ShutdownDropsModuleHistoryBeforeIdReuse)
{
    StreamingLifetime lifetime;
    auto* sdk = lifetime.context.GetTemplateSceneService();
    ASSERT_TRUE(sdk != nullptr);
    auto add = [&](uint32_t id, const char* name)
    { return sdk->RegisterStreamingArea(id, name, kAreaMinimum, kAreaMaximum, 1, nullptr, 0, nullptr, 0, nullptr, 0); };
    EXPECT_FALSE(add(Areas::INVALID_AREA_ID, "Invalid"));
    for (bool started : {false, true})
    {
        lifetime.context.SetAreaStreaming(nullptr);
        ASSERT_TRUE(add(7, "Prior run"));
        ASSERT_TRUE(add(7, "Prior candidate"));
        if (started)
        {
            lifetime.StartHost();
        }
        lifetime.manager.Shutdown();
        EXPECT_FALSE(lifetime.manager.GetAssetLoader().HasManifest(7));
        lifetime.StartHost();
        ASSERT_TRUE(add(7, "New run"));
        sdk->UnregisterStreamingArea(7);
        EXPECT_FALSE(lifetime.manager.GetAssetLoader().HasManifest(7));
        EXPECT_FALSE(lifetime.manager.Console_GetStatus().contains("[7] "));
        lifetime.manager.Shutdown();
    }
}

#ifdef SPARK_TEST_HAS_IMGUI
TEST(Wave14Streaming_MmoWorldLoadsBeforeHostedStreamingAndUnloadsFirst)
{
    StreamingLifetime lifetime;
    auto* sdk = lifetime.context.GetTemplateSceneService();
    ASSERT_TRUE(sdk != nullptr);
    MMO::MMOWorldSetup module;
    ASSERT_TRUE(module.Initialize(&lifetime.context));
    auto& manager = lifetime.manager;
    ASSERT_TRUE(manager.GetAssetLoader().HasManifest(1));
    ASSERT_TRUE(manager.GetAssetLoader().HasManifest(2));
    lifetime.StartHost();
    const auto* town = manager.GetAssetLoader().GetManifest(1);
    const auto* wilderness = manager.GetAssetLoader().GetManifest(2);
    ASSERT_TRUE(town && wilderness);
    EXPECT_EQ(town->name, std::string("TownSquare"));
    EXPECT_EQ(wilderness->name, std::string("Wilderness"));
    EXPECT_FALSE(manager.GetAssetLoader().HasManifest(3));
    EXPECT_FALSE(manager.GetAssetLoader().HasManifest(4));

    sdk->UpdateStreamingFocus(0.0f, 0.0f, 0.0f, 1.0f);
    manager.Update(1.0f);
    EXPECT_EQ(manager.GetCurrentArea(), 1u);
    EXPECT_TRUE(manager.GetAreaState(1) == Areas::AreaState::Loaded);
    sdk->UpdateStreamingFocus(1200.0f, 0.0f, 0.0f, 1.0f);
    manager.Update(1.0f);
    EXPECT_EQ(manager.GetCurrentArea(), 2u);
    EXPECT_TRUE(manager.GetAreaState(2) == Areas::AreaState::Loaded);

    module.Shutdown();
    EXPECT_TRUE(manager.GetLoadedAreas().empty());
    EXPECT_EQ(manager.GetCurrentArea(), Areas::INVALID_AREA_ID);
    EXPECT_FALSE(manager.GetAssetLoader().HasManifest(1));
    EXPECT_FALSE(manager.GetAssetLoader().HasManifest(2));
    EXPECT_FALSE(manager.Console_GetStatus().contains("[1] "));
    EXPECT_FALSE(manager.Console_GetStatus().contains("[2] "));
}
#endif
