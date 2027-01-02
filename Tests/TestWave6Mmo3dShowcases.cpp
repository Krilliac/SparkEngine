/**
 * @file TestWave6Mmo3dShowcases.cpp
 * @brief Wave 6 Shard 6 verification suite:
 *   - SparkGameMMO: MMOWorldSetup live 3D Shardhaven TownSquare hub props, MMO_MainCamera LH Euler alignment,
 *     exact-case on-disk .obj asset paths, distinct baseColorTints, area biome transitions, headless/MOD-350
 *     zero-entity safety, and 100% entity cleanup on ClearShowcaseHub() / Shutdown() / World replacement.
 *   - SparkGameMMOFPS: Terrafront::ResolveModuleContentRoot & ResolveContentAssetPath resolution when
 *     current_path() is a staged <build>/bin/Release or isolated temporary directory without Assets/Scenes/MMOFPS,
 *     cindral_wastes.scene & sanctuary_haven.scene resolution + terrain parameter loading, and TFOutpostShowcase
 *     3D Tactical Outpost & Sanctuary Haven vista props, TF_MainCamera alignment, headless skip, and cleanup.
 */

#include "TestFramework.h"
#include "Fixtures/TerrafrontContentRoot.h"

#include "Engine/ECS/Components.h"
#include "Engine/ECS/Components/CoreComponents.h"
#include "Graphics/ProjectAssetPath.h"
#include "Graphics/WorldBasicRenderer.h"
#include "Spark/IEngineContext.h"

#include "../GameModules/SparkGameMMOFPS/Source/Data/TFDataTablesInternal.h"
#include "../GameModules/SparkGameMMOFPS/Source/World/TFAssetPaths.h"
#include "../GameModules/SparkGameMMOFPS/Source/World/TFOutpostShowcase.h"
#include "../GameModules/SparkGameMMOFPS/Source/World/TFSanctuaryZone.h"
#ifdef SPARK_TEST_HAS_NETWORKING
#include "../GameModules/SparkGameMMOFPS/Source/World/TFTerrainModel.h"
#endif

#ifdef SPARK_TEST_HAS_IMGUI
#include "../GameModules/SparkGameMMO/Source/World/MMOWorldSetup.h"
#endif

#ifdef SendMessage
#undef SendMessage
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    fs::path Wave6RepoRoot()
    {
        return fs::path(SPARK_TEST_SOURCE_DIR);
    }

    struct ScopedWave6TempDir
    {
        fs::path path;

        explicit ScopedWave6TempDir(const char* tag)
        {
            static std::atomic<uint32_t> counter{0};
            const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
            path = fs::temp_directory_path() / ("spark_wave6_mmo3d_" + std::string(tag) + "_" + std::to_string(tick) +
                                                "_" + std::to_string(++counter));
            std::error_code ec;
            fs::remove_all(path, ec);
            fs::create_directories(path, ec);
        }

        ~ScopedWave6TempDir()
        {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    };

    struct ScopedCurrentPath
    {
        fs::path previous;

        explicit ScopedCurrentPath(const fs::path& target) : previous(fs::current_path()) { fs::current_path(target); }

        ~ScopedCurrentPath()
        {
            std::error_code ec;
            fs::current_path(previous, ec);
        }

        ScopedCurrentPath(const ScopedCurrentPath&) = delete;
        ScopedCurrentPath& operator=(const ScopedCurrentPath&) = delete;
    };

    class Wave6ShowcaseTestContext final : public Spark::IEngineContext
    {
      public:
        explicit Wave6ShowcaseTestContext(::World* world, bool headless = false)
            : currentWorld(world), isHeadless(headless)
        {
        }

        GraphicsEngine* GetGraphics() override { return nullptr; }
        const GraphicsEngine* GetGraphics() const override { return nullptr; }
        InputManager* GetInput() override { return nullptr; }
        const InputManager* GetInput() const override { return nullptr; }
        Timer* GetTimer() override { return nullptr; }
        const Timer* GetTimer() const override { return nullptr; }
        Spark::EventBus* GetEventBus() override { return nullptr; }
        const Spark::EventBus* GetEventBus() const override { return nullptr; }
        ::AudioEngine* GetAudio() override { return nullptr; }
        const ::AudioEngine* GetAudio() const override { return nullptr; }
        PhysicsSystem* GetPhysics() override { return nullptr; }
        const PhysicsSystem* GetPhysics() const override { return nullptr; }
        ::World* GetWorld() override { return currentWorld; }
        const ::World* GetWorld() const override { return currentWorld; }
        bool IsHeadless() const override { return isHeadless; }
        uint32_t GetEngineVersion() const override { return 0; }
        uint32_t GetSDKVersion() const override { return 0; }

        ::World* currentWorld = nullptr;
        bool isHeadless = false;
    };

    /// Walk directory entries to verify every path segment matches on-disk spelling with exact case.
    bool ExistsWithExactCase(const fs::path& root, const std::string& relativePath)
    {
        const fs::path relative(relativePath);
        if (relativePath.empty() || relative.is_absolute() || relativePath.find('\\') != std::string::npos)
        {
            return false;
        }

        fs::path current = root;
        for (const auto& component : relative)
        {
            const std::string name = component.string();
            if (name.empty() || name == "." || name == "..")
            {
                return false;
            }

            std::error_code ec;
            bool found = false;
            for (const auto& entry : fs::directory_iterator(current, ec))
            {
                if (entry.path().filename().string() == name)
                {
                    found = true;
                    break;
                }
            }
            if (ec || !found)
            {
                return false;
            }
            current /= component;
        }

        std::error_code ec;
        return fs::is_regular_file(current, ec) && !ec && fs::file_size(current, ec) > 0 && !ec;
    }

    float ComputeLhCameraForwardDot(const Transform& camTransform, const DirectX::XMFLOAT3& target)
    {
        const float dx = target.x - camTransform.position.x;
        const float dy = target.y - camTransform.position.y;
        const float dz = target.z - camTransform.position.z;
        const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (len <= 1.0e-5f)
        {
            return -1.0f;
        }

        using namespace DirectX;
        const XMMATRIX rot = XMMatrixRotationRollPitchYaw(XMConvertToRadians(camTransform.rotation.x),
                                                          XMConvertToRadians(camTransform.rotation.y),
                                                          XMConvertToRadians(camTransform.rotation.z));
        const XMVECTOR fwdVec = XMVector3TransformNormal(XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f), rot);
        XMFLOAT3 fwd{};
        XMStoreFloat3(&fwd, fwdVec);
        return fwd.x * (dx / len) + fwd.y * (dy / len) + fwd.z * (dz / len);
    }

    std::tuple<int, int, int> QuantizeTintRgb(const DirectX::XMFLOAT4& c)
    {
        return {static_cast<int>(std::lround(c.x * 100.0f)), static_cast<int>(std::lround(c.y * 100.0f)),
                static_cast<int>(std::lround(c.z * 100.0f))};
    }
} // namespace

// =============================================================================
// Part A — SparkGameMMOFPS Content-Root Resolution & 3D Tactical Outpost Vista
// =============================================================================

TEST(Wave6Mmo3d_TfResolveModuleContentRootFromStagedBuildBinSubdirectory)
{
    ScopedWave6TempDir staged("tf_staged_root");
    const fs::path scenesDir = staged.path / "Assets" / "Scenes" / "MMOFPS";
    const fs::path modelsDir = staged.path / "Assets" / "Models" / "MMOFPS" / "buildings";
    const fs::path dataDir = staged.path / "Assets" / "MMOFPS" / "Data";
    const fs::path nestedBinRelease = staged.path / "build" / "bin" / "Release";
    const fs::path emptyStagedAssets = nestedBinRelease / "Assets";

    fs::create_directories(scenesDir);
    fs::create_directories(modelsDir);
    fs::create_directories(dataDir);
    fs::create_directories(emptyStagedAssets);
    {
        std::ofstream cindral(scenesDir / "cindral_wastes.scene");
        cindral << "[Scene]\nname=Cindral Wastes\n[Terrain]\ntfBaseHeight=8.0\n";
        std::ofstream sanctuary(scenesDir / "sanctuary_haven.scene");
        sanctuary << "[Scene]\nname=Sanctuary Haven\n";
        std::ofstream probeObj(modelsDir / "sanc_plaza_core.obj");
        probeObj << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
        std::ofstream factions(dataDir / "factions.json");
        factions << "{\"factions\":[]}\n";
    }

    ScopedCurrentPath cwdGuard(nestedBinRelease);
    const auto resolvedFromEmptyStaged = Terrafront::ResolveModuleContentRoot(fs::current_path(), {});
    ASSERT_TRUE(resolvedFromEmptyStaged.has_value());
    EXPECT_EQ(fs::weakly_canonical(resolvedFromEmptyStaged->nativePath), fs::weakly_canonical(staged.path));

    // Even when an incomplete Assets/Models/MMOFPS directory exists inside <build>/bin/Release/Assets
    // (missing cindral_wastes.scene and factions.json), HasTerrafrontContent rejects it and walks up!
    fs::create_directories(emptyStagedAssets / "ShaderCache");
    fs::create_directories(emptyStagedAssets / "Models" / "MMOFPS");
    EXPECT_FALSE(Terrafront::HasTerrafrontContent(nestedBinRelease));
    EXPECT_TRUE(Terrafront::HasTerrafrontContent(staged.path));
    const auto resolvedWithPartialAssets = Terrafront::ResolveModuleContentRoot(fs::current_path(), {});
    ASSERT_TRUE(resolvedWithPartialAssets.has_value());
    EXPECT_EQ(fs::weakly_canonical(resolvedWithPartialAssets->nativePath), fs::weakly_canonical(staged.path));

    const auto cindralAsset = Terrafront::ResolveContentAssetPath(resolvedWithPartialAssets->utf8Path,
                                                                  "Assets/Scenes/MMOFPS/cindral_wastes.scene");
    const auto sanctuaryAsset = Terrafront::ResolveContentAssetPath(resolvedWithPartialAssets->utf8Path,
                                                                    "Assets/Scenes/MMOFPS/sanctuary_haven.scene");
    ASSERT_TRUE(cindralAsset.has_value());
    ASSERT_TRUE(sanctuaryAsset.has_value());
    EXPECT_TRUE(fs::is_regular_file(cindralAsset->nativePath));
    EXPECT_TRUE(fs::is_regular_file(sanctuaryAsset->nativePath));
}

TEST(Wave6Mmo3d_TfContentRootResolvesRealCindralAndSanctuaryScenesFromForeignCwd)
{
    const fs::path repoRoot = Wave6RepoRoot();
    ScopedWave6TempDir isolatedCwd("tf_foreign_cwd");
    const fs::path simulatedBinDir = repoRoot / "build" / "bin" / "Release";

    ScopedCurrentPath cwdGuard(isolatedCwd.path);
    EXPECT_FALSE(fs::exists("Assets/Scenes/MMOFPS/cindral_wastes.scene"));
    EXPECT_FALSE(fs::exists("Assets/Scenes/MMOFPS/sanctuary_haven.scene"));

    const auto resolvedRoot = Terrafront::ResolveModuleContentRoot(fs::current_path(), simulatedBinDir);
    ASSERT_TRUE(resolvedRoot.has_value());
    SparkTestFixtures::CheckTerrafrontRoot(repoRoot, simulatedBinDir, resolvedRoot->nativePath, resolvedRoot->utf8Path);

    const fs::path cindralFile =
        Terrafront::ResolveContentFilesystemPath(resolvedRoot->utf8Path, "Assets/Scenes/MMOFPS/cindral_wastes.scene");
    const fs::path sanctuaryFile =
        Terrafront::ResolveContentFilesystemPath(resolvedRoot->utf8Path, "Assets/Scenes/MMOFPS/sanctuary_haven.scene");
    const fs::path decorFile =
        Terrafront::ResolveContentFilesystemPath(resolvedRoot->utf8Path, "Assets/MMOFPS/Data/decor.json");
    const fs::path continentsFile =
        Terrafront::ResolveContentFilesystemPath(resolvedRoot->utf8Path, "Assets/MMOFPS/Data/continents.json");

    EXPECT_TRUE(fs::is_regular_file(cindralFile));
    EXPECT_TRUE(fs::is_regular_file(sanctuaryFile));
    EXPECT_TRUE(fs::is_regular_file(decorFile));
    EXPECT_TRUE(fs::is_regular_file(continentsFile));

#ifdef SPARK_TEST_HAS_NETWORKING
    Terrafront::TFTerrainParams terrain{};
    ASSERT_TRUE(Terrafront::TFLoadTerrainParams(cindralFile.string(), terrain));
    EXPECT_NEAR(Terrafront::TFTerrainHeightAt(terrain, nullptr, Terrafront::kTFSanctuaryCenterX,
                                              Terrafront::kTFSanctuaryCenterZ),
                Terrafront::kTFSanctuaryPadY, 1.0e-4f);
#endif
}

TEST(Wave6Mmo3d_TfContentRootRejectsPathTraversalAndOutsideRoot)
{
    const fs::path repoRoot = Wave6RepoRoot();
    const auto resolvedRoot = Terrafront::ResolveModuleContentRoot(repoRoot, {});
    ASSERT_TRUE(resolvedRoot.has_value());

    EXPECT_FALSE(Terrafront::ResolveContentAssetPath("", "Assets/Models/Plane.obj").has_value());
    EXPECT_FALSE(Terrafront::ResolveContentAssetPath(resolvedRoot->utf8Path, "").has_value());
    EXPECT_FALSE(Terrafront::ResolveContentAssetPath(resolvedRoot->utf8Path, "Assets/../CMakeLists.txt").has_value());
    EXPECT_FALSE(
        Terrafront::ResolveContentAssetPath(resolvedRoot->utf8Path, "GameModules/SparkGameMMOFPS/CMakeLists.txt")
            .has_value());

    const fs::path insideAbsolute = repoRoot / "Assets" / "Models" / "MMOFPS" / "buildings" / "sanc_plaza_core.obj";
    const auto resolvedInside =
        Terrafront::ResolveContentAssetPath(resolvedRoot->utf8Path, insideAbsolute.generic_string());
    ASSERT_TRUE(resolvedInside.has_value());
    EXPECT_TRUE(fs::is_regular_file(resolvedInside->nativePath));
}

TEST(Wave6Mmo3d_TfResolveContentFilesystemPathFailsClosedWithAndWithoutContentRoot)
{
    const fs::path repoRoot = Wave6RepoRoot();
    const auto resolvedRoot = Terrafront::ResolveModuleContentRoot(repoRoot, {});
    ASSERT_TRUE(resolvedRoot.has_value());

    const std::string outsideAbs = (repoRoot / "CMakeLists.txt").generic_string();

    // Populated contentRoot: every traversal, outside-Assets, or non-existent path MUST return empty path{}.
    EXPECT_TRUE(Terrafront::ResolveContentFilesystemPath(resolvedRoot->utf8Path, "").empty());
    EXPECT_TRUE(Terrafront::ResolveContentFilesystemPath(resolvedRoot->utf8Path, "Assets/../CMakeLists.txt").empty());
    EXPECT_TRUE(Terrafront::ResolveContentFilesystemPath(resolvedRoot->utf8Path, "../CMakeLists.txt").empty());
    EXPECT_TRUE(Terrafront::ResolveContentFilesystemPath(resolvedRoot->utf8Path, "CMakeLists.txt").empty());
    EXPECT_TRUE(
        Terrafront::ResolveContentFilesystemPath(resolvedRoot->utf8Path, "GameModules/SparkGameMMOFPS/CMakeLists.txt")
            .empty());
    EXPECT_TRUE(Terrafront::ResolveContentFilesystemPath(resolvedRoot->utf8Path, outsideAbs).empty());
    EXPECT_TRUE(
        Terrafront::ResolveContentFilesystemPath(resolvedRoot->utf8Path, "Assets/MMOFPS/Data/does_not_exist.json")
            .empty());

    // Empty contentRoot: MUST ALSO fail closed on traversal, absolute paths, and non-Assets prefixes!
    {
        ScopedCurrentPath cwdRepo(repoRoot);
        EXPECT_TRUE(Terrafront::ResolveContentFilesystemPath("", "").empty());
        EXPECT_TRUE(Terrafront::ResolveContentFilesystemPath("", "Assets").empty());
        EXPECT_TRUE(Terrafront::ResolveContentFilesystemPath("", "Assets/../CMakeLists.txt").empty());
        EXPECT_TRUE(Terrafront::ResolveContentFilesystemPath("", "../CMakeLists.txt").empty());
        EXPECT_TRUE(Terrafront::ResolveContentFilesystemPath("", "CMakeLists.txt").empty());
        EXPECT_TRUE(Terrafront::ResolveContentFilesystemPath("", outsideAbs).empty());

        const fs::path validFromRepoCwd =
            Terrafront::ResolveContentFilesystemPath("", "Assets/MMOFPS/Data/weapons.json");
        EXPECT_FALSE(validFromRepoCwd.empty());
        EXPECT_TRUE(fs::is_regular_file(validFromRepoCwd));
    }

    // Empty contentRoot from a foreign CWD where Assets/MMOFPS/Data/weapons.json is absent fails closed too.
    {
        ScopedWave6TempDir emptyForeign("tf_failclosed_empty_root");
        ScopedCurrentPath cwdForeign(emptyForeign.path);
        EXPECT_TRUE(Terrafront::ResolveContentFilesystemPath("", "Assets/MMOFPS/Data/weapons.json").empty());
        EXPECT_TRUE(Terrafront::ResolveContentFilesystemPath("", "Assets/../CMakeLists.txt").empty());
    }
}

TEST(Wave6Mmo3d_TfIncompleteCwdFallsThroughAndDataTablesLoadFromForeignCwd)
{
    const fs::path repoRoot = Wave6RepoRoot();
    ScopedWave6TempDir competingCwd("tf_incomplete_competing_cwd");

    // Partial directory 1: only Assets/Models/MMOFPS exists -> must NOT qualify as TerraFront root.
    fs::create_directories(competingCwd.path / "Assets" / "Models" / "MMOFPS");
    EXPECT_FALSE(Terrafront::HasTerrafrontContent(competingCwd.path));

    // Partial directory 2: models + scene exist, but Assets/MMOFPS/Data/factions.json is missing -> still rejected.
    fs::create_directories(competingCwd.path / "Assets" / "Scenes" / "MMOFPS");
    {
        std::ofstream stubScene(competingCwd.path / "Assets" / "Scenes" / "MMOFPS" / "cindral_wastes.scene");
        stubScene << "[Scene]\nname=Incomplete Stub\n";
    }
    EXPECT_FALSE(Terrafront::HasTerrafrontContent(competingCwd.path));

    ScopedCurrentPath cwdGuard(competingCwd.path);
    EXPECT_FALSE(fs::exists("Assets/MMOFPS/Data/factions.json"));
    EXPECT_FALSE(fs::exists("Assets/MMOFPS/Data/weapons.json"));
    EXPECT_FALSE(fs::exists("Assets/MMOFPS/Data/suits.json"));

    Terrafront::TFGameContext tfCtx{};
    const fs::path simulatedBinDir = repoRoot / "build" / "bin" / "Release";
    ASSERT_TRUE(Terrafront::EnsureContextContentRoot(tfCtx, simulatedBinDir));
    SparkTestFixtures::CheckTerrafrontRoot(repoRoot, simulatedBinDir, tfCtx.contentRoot, tfCtx.contentRootUtf8);

    // Exercise the shared TFDataTables JSON loader & world parsers from the foreign incomplete CWD.
    const auto continentSel =
        Terrafront::DataTablesDetail::ResolveContinentSelectionForRoot(tfCtx.contentRootUtf8, "cindral_wastes");
    EXPECT_EQ(continentSel.key, std::string("cindral_wastes"));
    EXPECT_EQ(continentSel.regionsFile, std::string("regions.json"));

    Spark::Json::Value jFactions, jWeapons, jClasses, jVehicles, jRegions, jPresentation, jDeployables, jSuits;
    std::string err;
    ASSERT_TRUE(Terrafront::DataTablesDetail::LoadDataJsonFile(tfCtx.contentRootUtf8, "factions.json", jFactions, err));
    ASSERT_TRUE(Terrafront::DataTablesDetail::LoadDataJsonFile(tfCtx.contentRootUtf8, "weapons.json", jWeapons, err));
    ASSERT_TRUE(Terrafront::DataTablesDetail::LoadDataJsonFile(tfCtx.contentRootUtf8, "classes.json", jClasses, err));
    ASSERT_TRUE(Terrafront::DataTablesDetail::LoadDataJsonFile(tfCtx.contentRootUtf8, "vehicles.json", jVehicles, err));
    ASSERT_TRUE(
        Terrafront::DataTablesDetail::LoadDataJsonFile(tfCtx.contentRootUtf8, continentSel.regionsFile, jRegions, err));
    ASSERT_TRUE(
        Terrafront::DataTablesDetail::LoadDataJsonFile(tfCtx.contentRootUtf8, "presentation.json", jPresentation, err));
    ASSERT_TRUE(
        Terrafront::DataTablesDetail::LoadDataJsonFile(tfCtx.contentRootUtf8, "deployables.json", jDeployables, err));
    ASSERT_TRUE(Terrafront::DataTablesDetail::LoadDataJsonFile(tfCtx.contentRootUtf8, "suits.json", jSuits, err));

    EXPECT_TRUE(jFactions["factions"].IsArray());
    EXPECT_TRUE(jWeapons["weapons"].IsArray());
    EXPECT_TRUE(jSuits["suits"].IsArray());

    Terrafront::ContinentDef parsedContinent{};
    Terrafront::WorldPresentationDef parsedPresentation{};
    std::vector<Terrafront::DeployableVisualDef> parsedDeployables;
    ASSERT_TRUE(Terrafront::DataTablesDetail::ParseRegions(jRegions, parsedContinent, err));
    ASSERT_TRUE(Terrafront::DataTablesDetail::ParsePresentation(jPresentation, parsedPresentation, err));
    ASSERT_TRUE(Terrafront::DataTablesDetail::ParseDeployables(jDeployables, parsedDeployables, err));
    EXPECT_GT(parsedContinent.regions.size(), static_cast<size_t>(0));
    EXPECT_GT(parsedDeployables.size(), static_cast<size_t>(0));

    // Traversal via LoadDataJsonFile fails closed even when contentRoot is valid.
    Spark::Json::Value rejected;
    EXPECT_FALSE(Terrafront::DataTablesDetail::LoadDataJsonFile(tfCtx.contentRootUtf8, "../../../CMakeLists.txt",
                                                                rejected, err));
}

TEST(Wave6Mmo3d_TfOutpostShowcaseStagesAllRequiredMmofpsAssetsAndExactCaseObjs)
{
    const fs::path repoRoot = Wave6RepoRoot();
    ScopedWave6TempDir isolatedCwd("tf_showcase_cwd");
    ScopedCurrentPath cwdGuard(isolatedCwd.path);

    const auto resolvedRoot =
        Terrafront::ResolveModuleContentRoot(fs::current_path(), repoRoot / "build" / "bin" / "Release");
    ASSERT_TRUE(resolvedRoot.has_value());

    ::World ecsWorld;
    Wave6ShowcaseTestContext ctx(&ecsWorld, false);
    Terrafront::TFOutpostShowcase showcase;
    showcase.Sync(&ctx, true, 0.0);

    ASSERT_TRUE(showcase.IsBuilt());
    EXPECT_EQ(ecsWorld.GetEntityCount(), showcase.EntityCount());
    EXPECT_GE(showcase.EntityCount(), static_cast<size_t>(22));

    const std::array<std::string, 19> requiredMeshes = {{
        "Assets/Models/Plane.obj",
        "Assets/Models/MMOFPS/buildings/sanc_plaza_core.obj",
        "Assets/Models/MMOFPS/buildings/sanc_holo_tree.obj",
        "Assets/Models/MMOFPS/buildings/sanc_spawn_pad.obj",
        "Assets/Models/MMOFPS/buildings/sanc_terminal.obj",
        "Assets/Models/MMOFPS/buildings/outpost_tower.obj",
        "Assets/Models/MMOFPS/buildings/cap_tower.obj",
        "Assets/Models/MMOFPS/buildings/comms_relay.obj",
        "Assets/Models/MMOFPS/buildings/barracks.obj",
        "Assets/Models/MMOFPS/buildings/landing_pad.obj",
        "Assets/Models/MMOFPS/buildings/warpgate_auc.obj",
        "Assets/Models/MMOFPS/Kit/comms_relay.obj",
        "Assets/Models/MMOFPS/Kit/deployable_barricade.obj",
        "Assets/Models/MMOFPS/Kit/supply_drop_pod.obj",
        "Assets/Models/MMOFPS/Kit/vehicle_pad.obj",
        "Assets/Models/MMOFPS/characters/soldier.obj",
        "Assets/Models/MMOFPS/characters/colossus.obj",
        "Assets/Models/MMOFPS/characters/char_striker.obj",
        "Assets/Models/MMOFPS/characters/char_bulwark.obj",
    }};

    std::set<std::string> observedMeshes;
    size_t meshEntityCount = 0;
    for (auto entity : ecsWorld.GetEntitiesWith<Transform, MeshRenderer>())
    {
        ++meshEntityCount;
        const Transform* tr = ecsWorld.GetComponent<Transform>(entity);
        const MeshRenderer* mr = ecsWorld.GetComponent<MeshRenderer>(entity);
        ASSERT_TRUE(tr != nullptr && mr != nullptr);
        EXPECT_TRUE(mr->visible);
        EXPECT_TRUE(ExistsWithExactCase(repoRoot, mr->meshPath));

        const auto resolvedAsset = Terrafront::ResolveContentAssetPath(resolvedRoot->utf8Path, mr->meshPath);
        ASSERT_TRUE(resolvedAsset.has_value());
        EXPECT_TRUE(fs::is_regular_file(resolvedAsset->nativePath));

        // Every outpost/sanctuary prop sits on the flat Sanctuary Haven plateau and stays clear of spawn pads.
        EXPECT_TRUE(Terrafront::TFTravel_IsOnSharedPad(tr->position.x, tr->position.z));
        for (uint32_t padIdx = 0; padIdx < Terrafront::kTFSanctuarySpawnPadCount; ++padIdx)
        {
            const float dx = tr->position.x - Terrafront::kTFSanctuarySpawnPads[padIdx][0];
            const float dz = tr->position.z - Terrafront::kTFSanctuarySpawnPads[padIdx][1];
            EXPECT_GT(std::hypot(dx, dz), 18.0f);
        }
        observedMeshes.insert(mr->meshPath);
    }

    EXPECT_GE(meshEntityCount, static_cast<size_t>(21));
    for (const std::string& req : requiredMeshes)
    {
        EXPECT_TRUE(observedMeshes.contains(req));
    }

    showcase.Clear(&ctx);
    EXPECT_FALSE(showcase.IsBuilt());
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(0));
}

TEST(Wave6Mmo3d_TfOutpostShowcaseMainCameraAlignmentAndDistinctTints)
{
    ::World ecsWorld;
    Wave6ShowcaseTestContext ctx(&ecsWorld, false);
    Terrafront::TFOutpostShowcase showcase;
    showcase.Sync(&ctx, true, 0.0);

    const auto camEntity = static_cast<EntityID>(showcase.CameraEntity());
    ASSERT_TRUE(ecsWorld.GetRegistry().valid(camEntity));
    const Transform* camTr = ecsWorld.GetComponent<Transform>(camEntity);
    const Camera* cam = ecsWorld.GetComponent<Camera>(camEntity);
    ASSERT_TRUE(camTr != nullptr && cam != nullptr);

    EXPECT_TRUE(cam->isMainCamera);
    EXPECT_NEAR(cam->fov, 60.0f, 1.0e-4f);
    EXPECT_NEAR(cam->nearPlane, 0.3f, 1.0e-4f);
    EXPECT_NEAR(cam->farPlane, 6000.0f, 1.0e-3f);
    EXPECT_TRUE(Terrafront::TFTravel_IsInSanctuary(camTr->position.x, camTr->position.z));

    DirectX::XMFLOAT3 eye0{};
    DirectX::XMFLOAT3 target0{};
    Terrafront::TFOutpostShowcase::ComputeOverviewPose(0.0, eye0, target0);
    EXPECT_GT(ComputeLhCameraForwardDot(*camTr, target0), 0.9999f);

    // Advance ambient camera pan and confirm entity count stays constant and camera stays locked on target.
    const size_t initialCount = ecsWorld.GetEntityCount();
    showcase.Sync(&ctx, true, 3.5);
    EXPECT_EQ(ecsWorld.GetEntityCount(), initialCount);
    DirectX::XMFLOAT3 eyeMoved{};
    DirectX::XMFLOAT3 targetMoved{};
    Terrafront::TFOutpostShowcase::ComputeOverviewPose(3.5, eyeMoved, targetMoved);
    EXPECT_GT(std::fabs(camTr->position.x - eye0.x), 0.2f);
    EXPECT_GT(ComputeLhCameraForwardDot(*camTr, targetMoved), 0.9999f);

    std::set<std::tuple<int, int, int>> distinctTints;
    for (auto entity : ecsWorld.GetEntitiesWith<Transform, MeshRenderer>())
    {
        const MeshRenderer* mr = ecsWorld.GetComponent<MeshRenderer>(entity);
        ASSERT_TRUE(mr != nullptr);
        EXPECT_TRUE(std::isfinite(mr->baseColorTint.x) && std::isfinite(mr->baseColorTint.y) &&
                    std::isfinite(mr->baseColorTint.z) && std::isfinite(mr->baseColorTint.w));
        distinctTints.insert(QuantizeTintRgb(mr->baseColorTint));
    }
    EXPECT_GE(distinctTints.size(), static_cast<size_t>(12));

    showcase.Clear(&ctx);
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(0));
}

TEST(Wave6Mmo3d_TfOutpostShowcaseHeadlessSkipAndWorldReplacementCleanup)
{
    ::World headlessWorld;
    Wave6ShowcaseTestContext headlessCtx(&headlessWorld, true);
    Terrafront::TFOutpostShowcase showcase;

    // Headless context and DedicatedServer (!hasLocalPlayer) must create ZERO showcase entities.
    showcase.Sync(&headlessCtx, true, 0.0);
    EXPECT_FALSE(showcase.IsBuilt());
    EXPECT_EQ(headlessWorld.GetEntityCount(), static_cast<size_t>(0));

    ::World dedicatedWorld;
    Wave6ShowcaseTestContext dedicatedCtx(&dedicatedWorld, false);
    showcase.Sync(&dedicatedCtx, false, 0.0);
    EXPECT_FALSE(showcase.IsBuilt());
    EXPECT_EQ(dedicatedWorld.GetEntityCount(), static_cast<size_t>(0));

    // Populate worldA, then replace context's World with worldB holding sentinelB.
    ::World worldA;
    ::World worldB;
    const EntityID sentinelB = worldB.CreateEntity("TF_ForeignWorldSentinel");
    Wave6ShowcaseTestContext swapCtx(&worldA, false);
    showcase.Sync(&swapCtx, true, 0.0);
    EXPECT_GT(worldA.GetEntityCount(), static_cast<size_t>(20));

    swapCtx.currentWorld = &worldB;
    showcase.Clear(&swapCtx);
    EXPECT_EQ(worldA.GetEntityCount(), static_cast<size_t>(0));
    EXPECT_TRUE(worldB.GetRegistry().valid(sentinelB));
    EXPECT_EQ(worldB.GetEntityCount(), static_cast<size_t>(1));

    // Re-syncing on worldB builds cleanly alongside sentinelB and Clear removes only owned showcase entities.
    showcase.Sync(&swapCtx, true, 1.0);
    EXPECT_EQ(worldB.GetEntityCount(), showcase.EntityCount() + static_cast<size_t>(1));
    showcase.Clear(&swapCtx);
    EXPECT_TRUE(worldB.GetRegistry().valid(sentinelB));
    EXPECT_EQ(worldB.GetEntityCount(), static_cast<size_t>(1));
}

// =============================================================================
// Part B — SparkGameMMO TownSquare 3D Showcase Hub & MMO_MainCamera
// =============================================================================

#ifdef SPARK_TEST_HAS_IMGUI

TEST(Wave6Mmo3d_MmoWorldSetupInitializeZeroEntitiesAndHeadlessSkipsShowcase)
{
    ::World ecsWorld;
    Wave6ShowcaseTestContext ctx(&ecsWorld, false);
    MMO::MMOWorldSetup worldSetup;

    ASSERT_TRUE(worldSetup.Initialize(&ctx));
    EXPECT_EQ(worldSetup.GetAreaCount(), static_cast<size_t>(4));
    // MOD-350 invariant: Initialize() must create ZERO ECS entities.
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(0));
    EXPECT_FALSE(worldSetup.HasShowcaseHub());

    // Headless context must never stage 3D showcase entities even if SyncShowcaseHub is called.
    ::World headlessWorld;
    Wave6ShowcaseTestContext headlessCtx(&headlessWorld, true);
    MMO::MMOWorldSetup headlessSetup;
    ASSERT_TRUE(headlessSetup.Initialize(&headlessCtx));
    headlessSetup.SyncShowcaseHub(1, false);
    EXPECT_FALSE(headlessSetup.HasShowcaseHub());
    EXPECT_EQ(headlessWorld.GetEntityCount(), static_cast<size_t>(0));

    headlessSetup.Shutdown();
    worldSetup.Shutdown();
}

TEST(Wave6Mmo3d_MmoWorldSetupTownSquareHubStagesAllRequiredPropsAndExactCaseObjs)
{
    const fs::path repoRoot = Wave6RepoRoot();
    const std::string repoRootUtf8 = repoRoot.generic_string();
    Spark::WorldMeshCache meshCache;

    ::World ecsWorld;
    Wave6ShowcaseTestContext ctx(&ecsWorld, false);
    MMO::MMOWorldSetup worldSetup;
    ASSERT_TRUE(worldSetup.Initialize(&ctx));

    worldSetup.SyncShowcaseHub(1, false);
    ASSERT_TRUE(worldSetup.HasShowcaseHub());
    EXPECT_EQ(ecsWorld.GetEntityCount(), worldSetup.GetShowcaseEntityCount());
    EXPECT_GE(worldSetup.GetShowcaseEntityCount(), static_cast<size_t>(30));

    const std::array<std::string, 18> requiredMmoMeshes = {{
        "Assets/Models/Plane.obj",
        "Assets/Models/MMO/fountain.obj",
        "Assets/Models/MMO/guild_hall.obj",
        "Assets/Models/MMO/banner.obj",
        "Assets/Models/MMO/pillar.obj",
        "Assets/Models/MMO/Kit/portal_ring.obj",
        "Assets/Models/MMO/gate.obj",
        "Assets/Models/MMO/forge.obj",
        "Assets/Models/MMO/anvil.obj",
        "Assets/Models/MMO/alchemy_shop.obj",
        "Assets/Models/MMO/cauldron.obj",
        "Assets/Models/MMO/Kit/vendor_stall.obj",
        "Assets/Models/MMO/market_stall.obj",
        "Assets/Models/MMO/Kit/quest_board.obj",
        "Assets/Models/MMO/torch.obj",
        "Assets/Models/MMO/tree_pine.obj",
        "Assets/Models/MMO/rock_large.obj",
        "Assets/Models/character.obj",
    }};

    std::set<std::string> observedMeshes;
    size_t characterCount = 0;
    for (auto entity : ecsWorld.GetEntitiesWith<Transform, MeshRenderer>())
    {
        const MeshRenderer* mr = ecsWorld.GetComponent<MeshRenderer>(entity);
        ASSERT_TRUE(mr != nullptr);
        EXPECT_TRUE(mr->visible);
        EXPECT_TRUE(ExistsWithExactCase(repoRoot, mr->meshPath));

        const auto resolved = meshCache.ResolveAsset(repoRootUtf8, mr->meshPath);
        ASSERT_TRUE(resolved.has_value());
        EXPECT_TRUE(fs::is_regular_file(resolved->nativePath));

        if (mr->meshPath == "Assets/Models/character.obj")
        {
            ++characterCount;
        }
        observedMeshes.insert(mr->meshPath);
    }

    EXPECT_GE(characterCount, static_cast<size_t>(8));
    for (const std::string& req : requiredMmoMeshes)
    {
        EXPECT_TRUE(observedMeshes.contains(req));
    }

    worldSetup.Shutdown();
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(0));
}

TEST(Wave6Mmo3d_MmoMainCameraEulerAlignmentAndClipPlanes)
{
    ::World ecsWorld;
    Wave6ShowcaseTestContext ctx(&ecsWorld, false);
    MMO::MMOWorldSetup worldSetup;
    ASSERT_TRUE(worldSetup.Initialize(&ctx));
    worldSetup.SyncShowcaseHub(1, false);

    const auto camEntity = static_cast<EntityID>(worldSetup.GetShowcaseCameraEntity());
    ASSERT_TRUE(ecsWorld.GetRegistry().valid(camEntity));
    const NameComponent* camName = ecsWorld.GetComponent<NameComponent>(camEntity);
    const Transform* camTr = ecsWorld.GetComponent<Transform>(camEntity);
    const Camera* cam = ecsWorld.GetComponent<Camera>(camEntity);
    ASSERT_TRUE(camName != nullptr && camTr != nullptr && cam != nullptr);

    EXPECT_EQ(camName->name, std::string("MMO_MainCamera"));
    EXPECT_TRUE(cam->isMainCamera);
    EXPECT_NEAR(cam->fov, 60.0f, 1.0e-4f);
    EXPECT_NEAR(cam->nearPlane, 0.2f, 1.0e-4f);
    EXPECT_NEAR(cam->farPlane, 800.0f, 1.0e-4f);
    EXPECT_NEAR(camTr->position.x, 0.0f, 1.0e-4f);
    EXPECT_NEAR(camTr->position.y, 15.0f, 1.0e-4f);
    EXPECT_NEAR(camTr->position.z, -28.0f, 1.0e-4f);
    EXPECT_GT(camTr->rotation.x, 0.0f); // Positive LH pitch looks downward toward the plaza
    EXPECT_GT(ComputeLhCameraForwardDot(*camTr, {0.0f, 2.5f, 4.0f}), 0.9999f);

    // Ambient login orbit keeps camera locked onto the TownSquare focal point.
    worldSetup.Update(2.5f);
    worldSetup.SyncShowcaseHub(1, false);
    // Update clamps long stalls to a quarter second. Verify the clamp, then
    // advance the remaining nine quarter-second ticks to sample 2.5 s of orbit.
    EXPECT_NEAR(camTr->position.x, 1.4f * std::sin(0.36f * 0.25f), 1.0e-4f);
    for (int tick = 1; tick < 10; ++tick)
    {
        worldSetup.Update(0.25f);
    }
    worldSetup.SyncShowcaseHub(1, false);
    EXPECT_NEAR(camTr->position.x, 1.4f * std::sin(0.36f * 2.5f), 1.0e-4f);
    EXPECT_GT(std::fabs(camTr->position.x), 0.5f);
    EXPECT_GT(ComputeLhCameraForwardDot(*camTr, {0.0f, 2.5f, 4.0f}), 0.9999f);

    // Entering the world switches MMO_MainCamera to follow the active local hero smoothly.
    worldSetup.SyncShowcaseHub(1, true, 12.0f, 1.0f, -6.0f, true);
    EXPECT_NEAR(camTr->position.x, 12.0f, 1.0e-3f);
    EXPECT_GT(ComputeLhCameraForwardDot(*camTr, {12.0f, 2.02f, -2.5f}), 0.9999f);

    worldSetup.Shutdown();
}

TEST(Wave6Mmo3d_MmoTownSquareDistinctBaseColorTintsAndAreaBiomeTransitions)
{
    ::World ecsWorld;
    Wave6ShowcaseTestContext ctx(&ecsWorld, false);
    MMO::MMOWorldSetup worldSetup;
    ASSERT_TRUE(worldSetup.Initialize(&ctx));
    worldSetup.SyncShowcaseHub(1, false);

    std::set<std::tuple<int, int, int>> distinctAllTints;
    std::set<std::tuple<int, int, int>> distinctCharacterTints;
    const MeshRenderer* meadowRenderer = nullptr;
    const MeshRenderer* plazaRenderer = nullptr;
    const MeshRenderer* fountainRenderer = nullptr;
    const MeshRenderer* guildHallRenderer = nullptr;
    const MeshRenderer* portalRenderer = nullptr;
    const MeshRenderer* forgeRenderer = nullptr;

    for (auto entity : ecsWorld.GetEntitiesWith<Transform, MeshRenderer>())
    {
        const NameComponent* nc = ecsWorld.GetComponent<NameComponent>(entity);
        const MeshRenderer* mr = ecsWorld.GetComponent<MeshRenderer>(entity);
        ASSERT_TRUE(nc != nullptr && mr != nullptr);

        distinctAllTints.insert(QuantizeTintRgb(mr->baseColorTint));
        if (mr->meshPath == "Assets/Models/character.obj")
        {
            distinctCharacterTints.insert(QuantizeTintRgb(mr->baseColorTint));
        }
        if (nc->name == "MMO_CourtyardMeadow")
            meadowRenderer = mr;
        else if (nc->name == "MMO_TownSquarePlaza")
            plazaRenderer = mr;
        else if (nc->name == "MMO_CentralFountain")
            fountainRenderer = mr;
        else if (nc->name == "MMO_GrandGuildHall")
            guildHallRenderer = mr;
        else if (nc->name == "MMO_ArcanePortalRing")
            portalRenderer = mr;
        else if (nc->name == "MMO_BlacksmithForge")
            forgeRenderer = mr;
    }

    ASSERT_TRUE(meadowRenderer && plazaRenderer && fountainRenderer && guildHallRenderer && portalRenderer &&
                forgeRenderer);
    EXPECT_GE(distinctAllTints.size(), static_cast<size_t>(16));
    EXPECT_GE(distinctCharacterTints.size(), static_cast<size_t>(7));

    EXPECT_NEAR(plazaRenderer->baseColorTint.x, 0.42f, 1.0e-4f);
    EXPECT_NEAR(meadowRenderer->baseColorTint.y, 0.48f, 1.0e-4f);
    EXPECT_NEAR(fountainRenderer->baseColorTint.z, 0.92f, 1.0e-4f);
    EXPECT_NEAR(guildHallRenderer->baseColorTint.x, 0.82f, 1.0e-4f);
    EXPECT_NEAR(portalRenderer->baseColorTint.z, 1.00f, 1.0e-4f);
    EXPECT_NEAR(forgeRenderer->baseColorTint.x, 0.92f, 1.0e-4f);

    // Traveling across areas updates biome ground/plaza tints without leaking entities.
    const size_t expectedCount = ecsWorld.GetEntityCount();
    worldSetup.SyncShowcaseHub(3, true, 0.0f, 1.0f, 0.0f, true); // ShadowCrypt
    EXPECT_EQ(ecsWorld.GetEntityCount(), expectedCount);
    EXPECT_NEAR(meadowRenderer->baseColorTint.x, 0.18f, 1.0e-4f);
    EXPECT_NEAR(plazaRenderer->baseColorTint.z, 0.35f, 1.0e-4f);

    worldSetup.SyncShowcaseHub(4, true, 0.0f, 1.0f, 0.0f, true); // Battleground
    EXPECT_EQ(ecsWorld.GetEntityCount(), expectedCount);
    EXPECT_NEAR(meadowRenderer->baseColorTint.x, 0.46f, 1.0e-4f);

    worldSetup.SyncShowcaseHub(1, true, 0.0f, 1.0f, 0.0f, true); // Back to TownSquare
    EXPECT_EQ(ecsWorld.GetEntityCount(), expectedCount);
    EXPECT_NEAR(meadowRenderer->baseColorTint.y, 0.48f, 1.0e-4f);

    worldSetup.Shutdown();
}

TEST(Wave6Mmo3d_MmoWorldSetupShutdownAndClearCleanup100Percent)
{
    ::World ecsWorld;
    Wave6ShowcaseTestContext ctx(&ecsWorld, false);
    MMO::MMOWorldSetup worldSetup;
    ASSERT_TRUE(worldSetup.Initialize(&ctx));

    worldSetup.SyncShowcaseHub(1, false);
    const size_t populatedCount = ecsWorld.GetEntityCount();
    EXPECT_GT(populatedCount, static_cast<size_t>(30));

    worldSetup.ClearShowcaseHub();
    EXPECT_FALSE(worldSetup.HasShowcaseHub());
    EXPECT_EQ(worldSetup.GetShowcaseEntityCount(), static_cast<size_t>(0));
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(0));

    // Re-staging after ClearShowcaseHub restores the full hub and Shutdown removes 100% again.
    worldSetup.SyncShowcaseHub(2, true, 8.0f, 1.0f, 4.0f, true);
    EXPECT_EQ(ecsWorld.GetEntityCount(), populatedCount);

    worldSetup.Shutdown();
    EXPECT_FALSE(worldSetup.HasShowcaseHub());
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(0));
}

TEST(Wave6Mmo3d_MmoWorldSetupWorldReplacementLeavesForeignWorldUntouched)
{
    ::World worldA;
    ::World worldB;
    const EntityID sentinelB = worldB.CreateEntity("MMO_ForeignWorldSentinel");

    // Case 1: Context switches from worldA to worldB before Shutdown -> sentinelB in worldB is untouched.
    {
        Wave6ShowcaseTestContext swapCtx(&worldA, false);
        MMO::MMOWorldSetup setup;
        ASSERT_TRUE(setup.Initialize(&swapCtx));
        setup.SyncShowcaseHub(1, false);
        EXPECT_GT(worldA.GetEntityCount(), static_cast<size_t>(30));

        swapCtx.currentWorld = &worldB;
        setup.Shutdown();
        EXPECT_EQ(worldA.GetEntityCount(), static_cast<size_t>(0));
        EXPECT_TRUE(worldB.GetRegistry().valid(sentinelB));
        EXPECT_EQ(worldB.GetEntityCount(), static_cast<size_t>(1));
    }

    // Case 2: Context switches to worldB and SyncShowcaseHub retires worldC first, then builds in worldB.
    {
        ::World worldC;
        Wave6ShowcaseTestContext swapCtx(&worldC, false);
        MMO::MMOWorldSetup setup;
        ASSERT_TRUE(setup.Initialize(&swapCtx));
        setup.SyncShowcaseHub(1, false);
        const size_t hubCount = setup.GetShowcaseEntityCount();
        EXPECT_EQ(worldC.GetEntityCount(), hubCount);

        swapCtx.currentWorld = &worldB;
        setup.SyncShowcaseHub(1, false);
        EXPECT_EQ(worldC.GetEntityCount(), static_cast<size_t>(0));
        EXPECT_TRUE(worldB.GetRegistry().valid(sentinelB));
        EXPECT_EQ(worldB.GetEntityCount(), hubCount + static_cast<size_t>(1));

        setup.Shutdown();
        EXPECT_TRUE(worldB.GetRegistry().valid(sentinelB));
        EXPECT_EQ(worldB.GetEntityCount(), static_cast<size_t>(1));
    }
}

#endif // SPARK_TEST_HAS_IMGUI

TEST(Wave6Mmo3d_ShowcaseInPlaceRegistryClearRecycledIdsAndDestroyedWorldSafety)
{
    // 1. TFOutpostShowcase: in-place registry.clear() + recycled EntityIDs must leave 100% of new entities intact.
    {
        ::World ecsWorld;
        Wave6ShowcaseTestContext ctx(&ecsWorld, false);
        Terrafront::TFOutpostShowcase showcase;
        showcase.Sync(&ctx, true, 0.0);
        const size_t initialShowcaseCount = showcase.EntityCount();
        ASSERT_TRUE(initialShowcaseCount > static_cast<size_t>(20));

        // Simulate in-place world reload wiping the registry and spawning new unrelated entities with recycled IDs.
        ecsWorld.GetRegistry().clear();
        std::vector<EntityID> reloadedEntities;
        const size_t reloadedCount = initialShowcaseCount + 6;
        reloadedEntities.reserve(reloadedCount);
        for (size_t i = 0; i < reloadedCount; ++i)
        {
            const EntityID e = ecsWorld.CreateEntity("ReloadedUserEntity_" + std::to_string(i));
            ecsWorld.AddComponent<Transform>(e, Transform{{static_cast<float>(i), 1.0f, 2.0f}, {}, {1.0f, 1.0f, 1.0f}});
            reloadedEntities.push_back(e);
        }

        showcase.Clear(&ctx);
        EXPECT_EQ(ecsWorld.GetEntityCount(), reloadedCount);
        for (const EntityID e : reloadedEntities)
        {
            EXPECT_TRUE(ecsWorld.GetRegistry().valid(e));
        }

        // Destroyed owning World before Clear() must not dereference dangling m_showcaseWorld.
        ::World worldB;
        const EntityID sentinelB = worldB.CreateEntity("TF_DestroyedWorldSentinel");
        auto transientWorld = std::make_unique<::World>();
        Wave6ShowcaseTestContext transientCtx(transientWorld.get(), false);
        showcase.Sync(&transientCtx, true, 0.0);
        ASSERT_TRUE(showcase.IsBuilt());
        transientCtx.currentWorld = &worldB;
        transientWorld.reset();
        showcase.Clear(&transientCtx);
        EXPECT_FALSE(showcase.IsBuilt());
        EXPECT_TRUE(worldB.GetRegistry().valid(sentinelB));
        EXPECT_EQ(worldB.GetEntityCount(), static_cast<size_t>(1));
    }

#ifdef SPARK_TEST_HAS_IMGUI
    // 2. MMOWorldSetup: in-place registry.clear() + recycled EntityIDs + destroyed owning World safety.
    {
        ::World mmoWorld;
        Wave6ShowcaseTestContext ctx(&mmoWorld, false);
        MMO::MMOWorldSetup setup;
        ASSERT_TRUE(setup.Initialize(&ctx));
        setup.SyncShowcaseHub(1, false);
        const size_t initialHubCount = setup.GetShowcaseEntityCount();
        ASSERT_TRUE(initialHubCount > static_cast<size_t>(30));

        mmoWorld.GetRegistry().clear();
        std::vector<EntityID> reloadedEntities;
        const size_t reloadedCount = initialHubCount + 6;
        reloadedEntities.reserve(reloadedCount);
        for (size_t i = 0; i < reloadedCount; ++i)
        {
            const EntityID e = mmoWorld.CreateEntity("MMOReloadedUserEntity_" + std::to_string(i));
            mmoWorld.AddComponent<Transform>(e, Transform{{static_cast<float>(i), 2.0f, 3.0f}, {}, {1.0f, 1.0f, 1.0f}});
            reloadedEntities.push_back(e);
        }

        setup.ClearShowcaseHub();
        EXPECT_EQ(mmoWorld.GetEntityCount(), reloadedCount);
        for (const EntityID e : reloadedEntities)
        {
            EXPECT_TRUE(mmoWorld.GetRegistry().valid(e));
        }
        setup.Shutdown();
        EXPECT_EQ(mmoWorld.GetEntityCount(), reloadedCount);

        // Destroyed owning World before Shutdown() must not dereference dangling m_showcaseWorld.
        ::World worldB;
        const EntityID sentinelB = worldB.CreateEntity("MMO_DestroyedWorldSentinel");
        auto transientWorld = std::make_unique<::World>();
        Wave6ShowcaseTestContext transientCtx(transientWorld.get(), false);
        MMO::MMOWorldSetup transientSetup;
        ASSERT_TRUE(transientSetup.Initialize(&transientCtx));
        transientSetup.SyncShowcaseHub(1, false);
        ASSERT_TRUE(transientSetup.HasShowcaseHub());
        transientCtx.currentWorld = &worldB;
        transientWorld.reset();
        transientSetup.Shutdown();
        EXPECT_FALSE(transientSetup.HasShowcaseHub());
        EXPECT_TRUE(worldB.GetRegistry().valid(sentinelB));
        EXPECT_EQ(worldB.GetEntityCount(), static_cast<size_t>(1));
    }
#endif // SPARK_TEST_HAS_IMGUI
}

TEST(Wave6Mmo3d_PreExistingMainCameraPreventsDuplicatePrimaryCamera)
{
    auto countMainCameras = [](::World& world) -> size_t
    {
        size_t count = 0;
        auto view = world.GetRegistry().view<Camera>();
        for (const auto entity : view)
        {
            if (view.get<Camera>(entity).isMainCamera)
            {
                ++count;
            }
        }
        return count;
    };

    // 1. TFOutpostShowcase respects pre-existing host/editor isMainCamera == true.
    {
        ::World ecsWorld;
        const EntityID hostCam = ecsWorld.CreateEntity("HostEditorPrimaryCamera");
        ecsWorld.AddComponent<Transform>(hostCam,
                                         Transform{{11.0f, 22.0f, 33.0f}, {7.0f, 19.0f, 0.0f}, {1.0f, 1.0f, 1.0f}});
        Camera& cam = ecsWorld.AddComponent<Camera>(hostCam);
        cam.fov = 75.0f;
        cam.isMainCamera = true;

        Wave6ShowcaseTestContext ctx(&ecsWorld, false);
        Terrafront::TFOutpostShowcase showcase;
        showcase.Sync(&ctx, true, 0.0);
        const size_t countAfterFirstSync = ecsWorld.GetEntityCount();
        showcase.Sync(&ctx, true, 3.0); // Must NOT rebuild every frame when camera creation was suppressed!

        EXPECT_TRUE(showcase.IsBuilt());
        EXPECT_EQ(showcase.CameraEntity(), UINT32_MAX);
        EXPECT_EQ(ecsWorld.GetEntityCount(), countAfterFirstSync);
        EXPECT_GE(showcase.EntityCount(), static_cast<size_t>(21));
        EXPECT_EQ(countMainCameras(ecsWorld), static_cast<size_t>(1));

        const Transform* hostTr = ecsWorld.GetComponent<Transform>(hostCam);
        const Camera* hostCamComp = ecsWorld.GetComponent<Camera>(hostCam);
        ASSERT_TRUE(hostTr != nullptr && hostCamComp != nullptr);
        EXPECT_NEAR(hostTr->position.x, 11.0f, 1.0e-4f);
        EXPECT_NEAR(hostCamComp->fov, 75.0f, 1.0e-4f);

        showcase.Clear(&ctx);
        EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(1));
        EXPECT_TRUE(ecsWorld.GetRegistry().valid(hostCam));
        EXPECT_EQ(countMainCameras(ecsWorld), static_cast<size_t>(1));
    }

#ifdef SPARK_TEST_HAS_IMGUI
    // 2. MMOWorldSetup respects pre-existing host/editor isMainCamera == true.
    {
        ::World mmoWorld;
        const EntityID hostCam = mmoWorld.CreateEntity("MMOHostEditorPrimaryCamera");
        mmoWorld.AddComponent<Transform>(hostCam,
                                         Transform{{-9.0f, 18.0f, -14.0f}, {12.0f, -25.0f, 0.0f}, {1.0f, 1.0f, 1.0f}});
        Camera& cam = mmoWorld.AddComponent<Camera>(hostCam);
        cam.fov = 72.0f;
        cam.isMainCamera = true;

        Wave6ShowcaseTestContext ctx(&mmoWorld, false);
        MMO::MMOWorldSetup setup;
        ASSERT_TRUE(setup.Initialize(&ctx));
        setup.SyncShowcaseHub(1, false);
        const size_t countAfterFirstSync = mmoWorld.GetEntityCount();
        setup.SyncShowcaseHub(2, true, 6.0f, 1.0f, 4.0f, true);

        EXPECT_TRUE(setup.HasShowcaseHub());
        EXPECT_EQ(setup.GetShowcaseCameraEntity(), UINT32_MAX);
        EXPECT_EQ(mmoWorld.GetEntityCount(), countAfterFirstSync);
        EXPECT_GE(setup.GetShowcaseEntityCount(), static_cast<size_t>(35));
        EXPECT_EQ(countMainCameras(mmoWorld), static_cast<size_t>(1));

        const Transform* hostTr = mmoWorld.GetComponent<Transform>(hostCam);
        const Camera* hostCamComp = mmoWorld.GetComponent<Camera>(hostCam);
        ASSERT_TRUE(hostTr != nullptr && hostCamComp != nullptr);
        EXPECT_NEAR(hostTr->position.x, -9.0f, 1.0e-4f);
        EXPECT_NEAR(hostCamComp->fov, 72.0f, 1.0e-4f);

        setup.Shutdown();
        EXPECT_EQ(mmoWorld.GetEntityCount(), static_cast<size_t>(1));
        EXPECT_TRUE(mmoWorld.GetRegistry().valid(hostCam));
        EXPECT_EQ(countMainCameras(mmoWorld), static_cast<size_t>(1));
    }
#endif // SPARK_TEST_HAS_IMGUI
}
