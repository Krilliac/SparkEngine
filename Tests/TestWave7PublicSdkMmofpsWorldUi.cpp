/**
 * @file TestWave7PublicSdkMmofpsWorldUi.cpp
 * @brief Wave 7 Shard 4 verification suite for SparkGameMMOFPS World & UI pure public SparkSDK v17 migration:
 *   - Pure-SDK include boundary across GameModules/SparkGameMMOFPS/Source/World/** and Source/UI/** (0 private
 *     SparkEngine/Source or ThirdParty headers)
 *   - Terrafront::TFAssetPaths content-root discovery, staged <build>/bin/<Config> fallback, and fail-closed
 *     asset/filesystem confinement via Spark::NativeDiagnostics::ResolveConfinedProjectAssetPath /
 *     ResolveModuleProjectRootUtf8
 *   - Terrafront::TFOutpostShowcase pure-SDK 3D Tactical Outpost & Sanctuary Haven vista staging, LH camera Euler
 *     alignment, ambient camera pan + holo-tree emissive pulse, headless/dedicated skip, foreign main-camera
 *     preservation, world replacement, recycled EntityID nonce ownership, and destroyed-World UAF safety
 *   - Spark::NativeDiagnostics v17 custom component ("TF::TFFactionComp") and WorldOriginSystem bridges
 *   - Terrafront::TFSanctuaryZone, TFTerrainModel, TFDecorCulling, RegionDetail, TFTravelSystemWire, TFKeys
 *     (NativeInput + InputManager overloads), TFLoginLayout multi-scale geometry, and TFMinimapState invariants
 */

#include "TestFramework.h"
#include "Fixtures/TerrafrontContentRoot.h"

#include "Engine/ECS/Components.h"
#include "Input/InputManager.h"

#include <Spark/IEngineContext.h>
#include <Spark/NativeDiagnostics.h>
#include <Spark/NativeInput.h>
#include <Spark/NativeTypes.h>
#include <Spark/ScopeGuard.h>
#include <Spark/SecureMemory.h>
#include <Spark/Version.h>

#include "../GameModules/SparkGameMMOFPS/Source/Game/TFComponents.h"
#include "../GameModules/SparkGameMMOFPS/Source/UI/TFKeybinds.h"
#include "../GameModules/SparkGameMMOFPS/Source/UI/TFLoginLayout.h"
#include "../GameModules/SparkGameMMOFPS/Source/UI/TFMinimap.h"
#include "../GameModules/SparkGameMMOFPS/Source/World/TFAssetPaths.h"
#include "../GameModules/SparkGameMMOFPS/Source/World/TFDecorCulling.h"
#include "../GameModules/SparkGameMMOFPS/Source/World/TFOutpostShowcase.h"
#include "../GameModules/SparkGameMMOFPS/Source/World/TFRegionSystemInternal.h"
#include "../GameModules/SparkGameMMOFPS/Source/World/TFSanctuaryZone.h"
#include "../GameModules/SparkGameMMOFPS/Source/World/TFTerrainModel.h"
#include "../GameModules/SparkGameMMOFPS/Source/World/TFTravelSystemWire.h"

#ifdef SendMessage
#undef SendMessage
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    fs::path Wave7RepoRoot()
    {
        return fs::path(SPARK_TEST_SOURCE_DIR);
    }

    std::string ReadFileUtf8(const fs::path& path)
    {
        std::ifstream input(path, std::ios::in | std::ios::binary);
        if (!input.is_open())
        {
            return {};
        }
        return std::string{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }

    bool TryParseIncludeLine(std::string_view line, char& outOpenDelim, std::string& outTarget)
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
        outOpenDelim = line[pos];
        const char closeDelim = (outOpenDelim == '"') ? '"' : '>';
        ++pos;
        const size_t end = line.find(closeDelim, pos);
        if (end == std::string_view::npos || end <= pos)
        {
            return false;
        }
        outTarget.assign(line.substr(pos, end - pos));
        return true;
    }

    struct BoundaryScanReport
    {
        size_t fileCount = 0;
        std::vector<std::string> violations;
    };

    BoundaryScanReport AuditMmofpsSubdirPureSdkBoundary(const fs::path& repoRoot, std::string_view subdirName)
    {
        BoundaryScanReport report{};
        const fs::path modSource = repoRoot / "GameModules" / "SparkGameMMOFPS" / "Source";
        const fs::path targetDir = modSource / std::string(subdirName);
        const fs::path sdkInclude = repoRoot / "SparkSDK" / "Include";
        const fs::path engineSource = repoRoot / "SparkEngine" / "Source";
        const fs::path thirdParty = repoRoot / "ThirdParty";

        std::error_code ec;
        for (const auto& entry : fs::recursive_directory_iterator(targetDir, ec))
        {
            if (ec || !entry.is_regular_file())
            {
                continue;
            }
            const fs::path& filePath = entry.path();
            const std::string ext = filePath.extension().string();
            if (ext != ".h" && ext != ".hpp" && ext != ".cpp")
            {
                continue;
            }
            ++report.fileCount;

            std::istringstream stream(ReadFileUtf8(filePath));
            std::string line;
            size_t lineNo = 0;
            while (std::getline(stream, line))
            {
                ++lineNo;
                char delim = '\0';
                std::string inc;
                if (!TryParseIncludeLine(line, delim, inc))
                {
                    continue;
                }

                // 1. Intra-module headers under GameModules/SparkGameMMOFPS/Source/**
                std::error_code probeEc;
                if (fs::is_regular_file(filePath.parent_path() / inc, probeEc) ||
                    fs::is_regular_file(modSource / inc, probeEc))
                {
                    continue;
                }

                // 2. Public SparkSDK headers under SparkSDK/Include/**
                if (fs::is_regular_file(sdkInclude / inc, probeEc))
                {
                    continue;
                }

                // 3. Allowed ImGui header wired via spark_configure_module_imgui
                if (inc == "imgui.h" || inc == "imgui_internal.h")
                {
                    continue;
                }

                // 4. Reject any header resolving to private SparkEngine/Source or ThirdParty
                if (fs::is_regular_file(engineSource / inc, probeEc) || fs::is_regular_file(thirdParty / inc, probeEc))
                {
                    report.violations.push_back(filePath.lexically_relative(repoRoot).generic_string() + ":" +
                                                std::to_string(lineNo) + " -> " + inc);
                }
            }
        }
        return report;
    }

    struct ScopedWave7TempDir
    {
        fs::path path;

        explicit ScopedWave7TempDir(const char* tag)
        {
            static std::atomic<uint32_t> counter{0};
            const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
            path = fs::temp_directory_path() / ("spark_wave7_mmofps_" + std::string(tag) + "_" + std::to_string(tick) +
                                                "_" + std::to_string(++counter));
            std::error_code ec;
            fs::remove_all(path, ec);
            fs::create_directories(path, ec);
        }

        ~ScopedWave7TempDir()
        {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    };

    struct ScopedWave7CurrentPath
    {
        fs::path previous;

        explicit ScopedWave7CurrentPath(const fs::path& target) : previous(fs::current_path())
        {
            fs::current_path(target);
        }

        ~ScopedWave7CurrentPath()
        {
            std::error_code ec;
            fs::current_path(previous, ec);
        }

        ScopedWave7CurrentPath(const ScopedWave7CurrentPath&) = delete;
        ScopedWave7CurrentPath& operator=(const ScopedWave7CurrentPath&) = delete;
    };

    class Wave7MmofpsWorldTestContext final : public Spark::IEngineContext
    {
      public:
        explicit Wave7MmofpsWorldTestContext(::World* world, bool headless = false)
            : currentWorld(world), isHeadless(headless)
        {
        }

        GraphicsEngine* GetGraphics() override { return nullptr; }
        const GraphicsEngine* GetGraphics() const override { return nullptr; }
        InputManager* GetInput() override { return currentInput; }
        const InputManager* GetInput() const override { return currentInput; }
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
        uint32_t GetSDKVersion() const override { return SPARK_SDK_VERSION; }

        ::World* currentWorld = nullptr;
        InputManager* currentInput = nullptr;
        bool isHeadless = false;
    };

    bool ExistsWithExactCaseOnDisk(const fs::path& root, const std::string& relativePath)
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

    float ComputeLhForwardAlignment(const float camPos[3], const float camRotDeg[3], const DirectX::XMFLOAT3& target)
    {
        const float dx = target.x - camPos[0];
        const float dy = target.y - camPos[1];
        const float dz = target.z - camPos[2];
        const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (len <= 1.0e-5f)
        {
            return -1.0f;
        }

        using namespace DirectX;
        const XMMATRIX rot = XMMatrixRotationRollPitchYaw(
            XMConvertToRadians(camRotDeg[0]), XMConvertToRadians(camRotDeg[1]), XMConvertToRadians(camRotDeg[2]));
        const XMVECTOR fwdVec = XMVector3TransformNormal(XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f), rot);
        XMFLOAT3 fwd{};
        XMStoreFloat3(&fwd, fwdVec);
        return fwd.x * (dx / len) + fwd.y * (dy / len) + fwd.z * (dz / len);
    }

    std::tuple<int, int, int> QuantizeRgb100(const float rgba[4])
    {
        return {static_cast<int>(std::lround(rgba[0] * 100.0f)), static_cast<int>(std::lround(rgba[1] * 100.0f)),
                static_cast<int>(std::lround(rgba[2] * 100.0f))};
    }
} // namespace

// =============================================================================
// 1-2. Pure Public SparkSDK v17 Boundary Scans (World & UI)
// =============================================================================

TEST(Wave7PublicSdkMmofpsWorldUi_WorldSourceTreeHasZeroPrivateEngineOrThirdPartyIncludes)
{
    const fs::path repoRoot = Wave7RepoRoot();
    EXPECT_GE(static_cast<int>(SPARK_SDK_VERSION), 17);

    const BoundaryScanReport report = AuditMmofpsSubdirPureSdkBoundary(repoRoot, "World");
    EXPECT_GE(report.fileCount, static_cast<size_t>(48));
    EXPECT_EQ(report.violations.size(), static_cast<size_t>(0));

    const std::string assetPathsHeader =
        ReadFileUtf8(repoRoot / "GameModules" / "SparkGameMMOFPS" / "Source" / "World" / "TFAssetPaths.h");
    const std::string showcaseHeader =
        ReadFileUtf8(repoRoot / "GameModules" / "SparkGameMMOFPS" / "Source" / "World" / "TFOutpostShowcase.h");
    EXPECT_NE(assetPathsHeader.find("<Spark/NativeDiagnostics.h>"), std::string::npos);
    EXPECT_EQ(assetPathsHeader.find("ProjectAssetPath.h"), std::string::npos);
    EXPECT_EQ(assetPathsHeader.find("RuntimePackage.h"), std::string::npos);
    EXPECT_NE(showcaseHeader.find("<Spark/NativeDiagnostics.h>"), std::string::npos);
    EXPECT_EQ(showcaseHeader.find("Engine/ECS/Components.h"), std::string::npos);
}

TEST(Wave7PublicSdkMmofpsWorldUi_UiSourceTreeHasZeroPrivateEngineOrThirdPartyIncludes)
{
    const fs::path repoRoot = Wave7RepoRoot();
    const BoundaryScanReport report = AuditMmofpsSubdirPureSdkBoundary(repoRoot, "UI");
    EXPECT_GE(report.fileCount, static_cast<size_t>(45));
    EXPECT_EQ(report.violations.size(), static_cast<size_t>(0));

    const std::string keybindsHeader =
        ReadFileUtf8(repoRoot / "GameModules" / "SparkGameMMOFPS" / "Source" / "UI" / "TFKeybinds.h");
    const std::string loginFlowSource =
        ReadFileUtf8(repoRoot / "GameModules" / "SparkGameMMOFPS" / "Source" / "UI" / "TFLoginFlow.cpp");
    EXPECT_NE(keybindsHeader.find("<Spark/NativeInput.h>"), std::string::npos);
    EXPECT_EQ(keybindsHeader.find("Input/InputManager.h"), std::string::npos);
    EXPECT_NE(loginFlowSource.find("<Spark/ScopeGuard.h>"), std::string::npos);
    EXPECT_NE(loginFlowSource.find("<Spark/SecureMemory.h>"), std::string::npos);
}

// =============================================================================
// 3-8. Terrafront::TFAssetPaths Discovery & Fail-Closed Confinement
// =============================================================================

TEST(Wave7PublicSdkMmofpsWorldUi_HasTerrafrontContentRejectsIncompleteTreesAndAcceptsCompleteTree)
{
    EXPECT_FALSE(Terrafront::HasTerrafrontContent(fs::path{}));

    ScopedWave7TempDir temp("content_probe");
    EXPECT_FALSE(Terrafront::HasTerrafrontContent(temp.path));

    // Only Assets/Models/MMOFPS -> still incomplete
    fs::create_directories(temp.path / "Assets" / "Models" / "MMOFPS");
    EXPECT_FALSE(Terrafront::HasTerrafrontContent(temp.path));

    // Models + primary scene, missing factions.json -> still incomplete
    fs::create_directories(temp.path / "Assets" / "Scenes" / "MMOFPS");
    {
        std::ofstream scene(temp.path / "Assets" / "Scenes" / "MMOFPS" / "cindral_wastes.scene");
        scene << "[Scene]\nname=Cindral Wastes\n";
    }
    EXPECT_FALSE(Terrafront::HasTerrafrontContent(temp.path));

    // Adding Assets/MMOFPS/Data/factions.json completes the TerraFront sentinel set
    fs::create_directories(temp.path / "Assets" / "MMOFPS" / "Data");
    {
        std::ofstream factions(temp.path / "Assets" / "MMOFPS" / "Data" / "factions.json");
        factions << "{\"factions\":[]}\n";
    }
    EXPECT_TRUE(Terrafront::HasTerrafrontContent(temp.path));
    EXPECT_TRUE(Terrafront::HasTerrafrontContent(Wave7RepoRoot()));
}

TEST(Wave7PublicSdkMmofpsWorldUi_ResolveModuleContentRootWalksOutOfStagedBuildBinWithPartialAssets)
{
    ScopedWave7TempDir staged("staged_build_bin");
    fs::create_directories(staged.path / "Assets" / "Models" / "MMOFPS");
    fs::create_directories(staged.path / "Assets" / "Scenes" / "MMOFPS");
    fs::create_directories(staged.path / "Assets" / "MMOFPS" / "Data");
    {
        std::ofstream scene(staged.path / "Assets" / "Scenes" / "MMOFPS" / "cindral_wastes.scene");
        scene << "[Scene]\nname=Cindral Wastes\n";
        std::ofstream factions(staged.path / "Assets" / "MMOFPS" / "Data" / "factions.json");
        factions << "{\"factions\":[]}\n";
    }

    const fs::path binRelease = staged.path / "build" / "bin" / "Release";
    fs::create_directories(binRelease / "Assets" / "Models" / "MMOFPS");
    fs::create_directories(binRelease / "Assets" / "ShaderCache");
    EXPECT_FALSE(Terrafront::HasTerrafrontContent(binRelease));

    ScopedWave7CurrentPath cwdGuard(binRelease);
    const auto resolved = Terrafront::ResolveModuleContentRoot(fs::current_path(), {});
    ASSERT_TRUE(resolved.has_value());
    EXPECT_EQ(fs::weakly_canonical(resolved->nativePath), fs::weakly_canonical(staged.path));
    EXPECT_FALSE(resolved->utf8Path.empty());
}

TEST(Wave7PublicSdkMmofpsWorldUi_EnsureContextContentRootPopulatesAndPreservesExistingContextRoot)
{
    const fs::path repoRoot = Wave7RepoRoot();
    ScopedWave7TempDir foreign("foreign_cwd_ctx");
    ScopedWave7CurrentPath cwdGuard(foreign.path);

    Terrafront::TFGameContext ctx{};
    const fs::path simulatedBinDir = repoRoot / "build" / "bin" / "Release";
    ASSERT_TRUE(Terrafront::EnsureContextContentRoot(ctx, simulatedBinDir));
    SparkTestFixtures::CheckTerrafrontRoot(repoRoot, simulatedBinDir, ctx.contentRoot, ctx.contentRootUtf8);
    EXPECT_FALSE(ctx.contentRootUtf8.empty());

    const fs::path firstNative = ctx.contentRoot;
    const std::string firstUtf8 = ctx.contentRootUtf8;
    ASSERT_TRUE(Terrafront::EnsureContextContentRoot(ctx, foreign.path));
    EXPECT_EQ(ctx.contentRoot, firstNative);
    EXPECT_EQ(ctx.contentRootUtf8, firstUtf8);
}

TEST(Wave7PublicSdkMmofpsWorldUi_ResolveContentAssetPathPopulatesNativeVirtualAndCacheKeyAndConfinesInsideRoot)
{
    const fs::path repoRoot = Wave7RepoRoot();
    const auto resolvedRoot = Terrafront::ResolveModuleContentRoot(repoRoot, {});
    ASSERT_TRUE(resolvedRoot.has_value());

    const auto relAsset =
        Terrafront::ResolveContentAssetPath(resolvedRoot->utf8Path, "Assets/Scenes/MMOFPS/cindral_wastes.scene");
    ASSERT_TRUE(relAsset.has_value());
    EXPECT_TRUE(fs::is_regular_file(relAsset->nativePath));
    EXPECT_EQ(relAsset->virtualPath, std::string("Assets/Scenes/MMOFPS/cindral_wastes.scene"));
    EXPECT_EQ(relAsset->cacheKey, relAsset->virtualPath);

    const fs::path insideAbs = repoRoot / "Assets" / "Scenes" / "MMOFPS" / "cindral_wastes.scene";
    const auto absAsset = Terrafront::ResolveContentAssetPath(resolvedRoot->utf8Path, insideAbs.generic_string());
    ASSERT_TRUE(absAsset.has_value());
    EXPECT_EQ(absAsset->virtualPath, relAsset->virtualPath);
    EXPECT_EQ(absAsset->cacheKey, relAsset->cacheKey);

    const std::wstring widePath = Terrafront::LoaderWidePathFromNative(relAsset->nativePath);
    EXPECT_FALSE(widePath.empty());
    EXPECT_TRUE(fs::is_regular_file(fs::path(widePath)));
}

TEST(Wave7PublicSdkMmofpsWorldUi_ResolveContentAssetPathFailsClosedOnTraversalAndOutsideRoot)
{
    const fs::path repoRoot = Wave7RepoRoot();
    const auto resolvedRoot = Terrafront::ResolveModuleContentRoot(repoRoot, {});
    ASSERT_TRUE(resolvedRoot.has_value());

    ScopedWave7TempDir outside("outside_asset_probe");
    const fs::path outsideFile = outside.path / "Assets" / "escape.obj";
    fs::create_directories(outsideFile.parent_path());
    {
        std::ofstream f(outsideFile);
        f << "v 0 0 0\n";
    }

    EXPECT_FALSE(Terrafront::ResolveContentAssetPath("", "Assets/Models/Plane.obj").has_value());
    EXPECT_FALSE(Terrafront::ResolveContentAssetPath(resolvedRoot->utf8Path, "").has_value());
    EXPECT_FALSE(Terrafront::ResolveContentAssetPath(resolvedRoot->utf8Path, "Assets/../CMakeLists.txt").has_value());
    EXPECT_FALSE(Terrafront::ResolveContentAssetPath(resolvedRoot->utf8Path, "../CMakeLists.txt").has_value());
    EXPECT_FALSE(
        Terrafront::ResolveContentAssetPath(resolvedRoot->utf8Path, "GameModules/SparkGameMMOFPS/CMakeLists.txt")
            .has_value());
    EXPECT_FALSE(Terrafront::ResolveContentAssetPath(resolvedRoot->utf8Path, outsideFile.generic_string()).has_value());
}

TEST(Wave7PublicSdkMmofpsWorldUi_ResolveContentFilesystemPathFailsClosedWithAndWithoutContentRoot)
{
    const fs::path repoRoot = Wave7RepoRoot();
    const auto resolvedRoot = Terrafront::ResolveModuleContentRoot(repoRoot, {});
    ASSERT_TRUE(resolvedRoot.has_value());

    EXPECT_TRUE(Terrafront::IsConfinedRelativeAssetsPath("Assets/MMOFPS/Data/continents.json"));
    EXPECT_FALSE(Terrafront::IsConfinedRelativeAssetsPath(""));
    EXPECT_FALSE(Terrafront::IsConfinedRelativeAssetsPath("Assets"));
    EXPECT_FALSE(Terrafront::IsConfinedRelativeAssetsPath("Assets/../CMakeLists.txt"));
    EXPECT_FALSE(Terrafront::IsConfinedRelativeAssetsPath("CMakeLists.txt"));

    EXPECT_TRUE(Terrafront::ResolveContentFilesystemPath(resolvedRoot->utf8Path, "").empty());
    EXPECT_TRUE(Terrafront::ResolveContentFilesystemPath(resolvedRoot->utf8Path, "Assets/../CMakeLists.txt").empty());
    EXPECT_TRUE(
        Terrafront::ResolveContentFilesystemPath(resolvedRoot->utf8Path, "Assets/MMOFPS/Data/missing.json").empty());

    const fs::path continentsFile =
        Terrafront::ResolveContentFilesystemPath(resolvedRoot->utf8Path, "Assets/MMOFPS/Data/continents.json");
    EXPECT_TRUE(fs::is_regular_file(continentsFile));

    {
        ScopedWave7TempDir emptyForeign("empty_foreign_cwd");
        ScopedWave7CurrentPath cwdGuard(emptyForeign.path);
        EXPECT_TRUE(Terrafront::ResolveContentFilesystemPath("", "Assets/MMOFPS/Data/continents.json").empty());
        EXPECT_TRUE(Terrafront::ResolveContentFilesystemPath("", "Assets/../CMakeLists.txt").empty());
    }
}

// =============================================================================
// 9-12. Terrafront::TFOutpostShowcase Pure-SDK 3D Vista Lifecycle & Safety
// =============================================================================

TEST(Wave7PublicSdkMmofpsWorldUi_OutpostShowcaseStagesPureSdkPropsAndExactCaseMeshes)
{
    const fs::path repoRoot = Wave7RepoRoot();
    ::World ecsWorld;
    Wave7MmofpsWorldTestContext ctx(&ecsWorld, false);
    Terrafront::TFOutpostShowcase showcase;

    showcase.Sync(&ctx, true, 0.0);
    ASSERT_TRUE(showcase.IsBuilt());
    EXPECT_EQ(showcase.OwningWorld(), &ecsWorld);
    EXPECT_GE(showcase.EntityCount(), static_cast<size_t>(22));
    EXPECT_EQ(ecsWorld.GetEntityCount(), showcase.EntityCount());

    const auto meshEntities = Spark::NativeDiagnostics::WorldGetMeshEntities(ecsWorld);
    EXPECT_GE(meshEntities.size(), static_cast<size_t>(21));

    std::set<std::string> observedMeshes;
    for (const uint32_t entityId : meshEntities)
    {
        float pos[3]{};
        float rot[3]{};
        float scl[3]{};
        ASSERT_TRUE(Spark::NativeDiagnostics::WorldGetTransform(ecsWorld, entityId, pos, rot, scl));

        std::string meshPath;
        std::string matPath;
        float tint[4]{};
        float emissive = 0.0f;
        bool visible = false;
        bool castShadows = false;
        ASSERT_TRUE(Spark::NativeDiagnostics::WorldGetMeshProperties(ecsWorld, entityId, meshPath, matPath, tint,
                                                                     emissive, visible, castShadows));
        EXPECT_TRUE(visible);
        EXPECT_TRUE(ExistsWithExactCaseOnDisk(repoRoot, meshPath));
        EXPECT_TRUE(Terrafront::TFTravel_IsOnSharedPad(pos[0], pos[2]));

        for (uint32_t padIdx = 0; padIdx < Terrafront::kTFSanctuarySpawnPadCount; ++padIdx)
        {
            const float dx = pos[0] - Terrafront::kTFSanctuarySpawnPads[padIdx][0];
            const float dz = pos[2] - Terrafront::kTFSanctuarySpawnPads[padIdx][1];
            EXPECT_GT(std::hypot(dx, dz), 18.0f);
        }
        observedMeshes.insert(meshPath);
    }

    EXPECT_TRUE(observedMeshes.contains("Assets/Models/Plane.obj"));
    EXPECT_TRUE(observedMeshes.contains("Assets/Models/MMOFPS/buildings/sanc_plaza_core.obj"));
    EXPECT_TRUE(observedMeshes.contains("Assets/Models/MMOFPS/buildings/warpgate_auc.obj"));
    EXPECT_TRUE(observedMeshes.contains("Assets/Models/MMOFPS/Kit/vehicle_pad.obj"));
    EXPECT_TRUE(observedMeshes.contains("Assets/Models/MMOFPS/characters/colossus.obj"));

    showcase.Clear(&ctx);
    EXPECT_FALSE(showcase.IsBuilt());
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(0));
}

TEST(Wave7PublicSdkMmofpsWorldUi_OutpostShowcaseCameraPanAndHoloTreeEmissivePulseViaSdkBridges)
{
    ::World ecsWorld;
    Wave7MmofpsWorldTestContext ctx(&ecsWorld, false);
    Terrafront::TFOutpostShowcase showcase;
    showcase.Sync(&ctx, true, 0.0);

    const uint32_t camId = showcase.CameraEntity();
    ASSERT_NE(camId, UINT32_MAX);
    EXPECT_TRUE(Spark::NativeDiagnostics::WorldHasCamera(ecsWorld, camId));
    EXPECT_EQ(Spark::NativeDiagnostics::WorldGetEntityName(ecsWorld, camId), std::string("TF_MainCamera"));

    float camPos0[3]{};
    float camRot0[3]{};
    float camScale0[3]{};
    ASSERT_TRUE(Spark::NativeDiagnostics::WorldGetTransform(ecsWorld, camId, camPos0, camRot0, camScale0));

    DirectX::XMFLOAT3 eye0{};
    DirectX::XMFLOAT3 target0{};
    Terrafront::TFOutpostShowcase::ComputeOverviewPose(0.0, eye0, target0);
    EXPECT_GT(ComputeLhForwardAlignment(camPos0, camRot0, target0), 0.9999f);

    // Find TF_Outpost_HoloTree_West and record its t=0 emissive before advancing timeSec.
    const auto holoTrees =
        Spark::NativeDiagnostics::WorldFindEntitiesByNamePrefix(ecsWorld, "TF_Outpost_HoloTree_West");
    ASSERT_EQ(holoTrees.size(), static_cast<size_t>(1));
    std::string meshPath;
    std::string matPath;
    float tint[4]{};
    float emissive0 = 0.0f;
    bool visible = false;
    bool castShadows = false;
    ASSERT_TRUE(Spark::NativeDiagnostics::WorldGetMeshProperties(ecsWorld, holoTrees[0], meshPath, matPath, tint,
                                                                 emissive0, visible, castShadows));

    const size_t initialCount = ecsWorld.GetEntityCount();
    showcase.Sync(&ctx, true, 0.8); // sin(1.6) ~ 0.9996 -> pulse ~ 0.85 != 0.65
    EXPECT_EQ(ecsWorld.GetEntityCount(), initialCount);

    float camPos1[3]{};
    float camRot1[3]{};
    float camScale1[3]{};
    ASSERT_TRUE(Spark::NativeDiagnostics::WorldGetTransform(ecsWorld, camId, camPos1, camRot1, camScale1));
    DirectX::XMFLOAT3 eye1{};
    DirectX::XMFLOAT3 target1{};
    Terrafront::TFOutpostShowcase::ComputeOverviewPose(0.8, eye1, target1);
    EXPECT_GT(std::fabs(camPos1[0] - camPos0[0]), 0.1f);
    EXPECT_GT(ComputeLhForwardAlignment(camPos1, camRot1, target1), 0.9999f);

    float emissive1 = 0.0f;
    ASSERT_TRUE(Spark::NativeDiagnostics::WorldGetMeshProperties(ecsWorld, holoTrees[0], meshPath, matPath, tint,
                                                                 emissive1, visible, castShadows));
    EXPECT_GT(std::fabs(emissive1 - emissive0), 0.10f);

    std::set<std::tuple<int, int, int>> distinctTints;
    for (const uint32_t entityId : Spark::NativeDiagnostics::WorldGetMeshEntities(ecsWorld))
    {
        ASSERT_TRUE(Spark::NativeDiagnostics::WorldGetMeshProperties(ecsWorld, entityId, meshPath, matPath, tint,
                                                                     emissive1, visible, castShadows));
        distinctTints.insert(QuantizeRgb100(tint));
    }
    EXPECT_GE(distinctTints.size(), static_cast<size_t>(12));

    showcase.Clear(&ctx);
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(0));
}

TEST(Wave7PublicSdkMmofpsWorldUi_OutpostShowcaseHeadlessDedicatedAndForeignMainCameraSafety)
{
    ::World headlessWorld;
    Wave7MmofpsWorldTestContext headlessCtx(&headlessWorld, true);
    Terrafront::TFOutpostShowcase showcase;
    showcase.Sync(&headlessCtx, true, 0.0);
    EXPECT_FALSE(showcase.IsBuilt());
    EXPECT_EQ(headlessWorld.GetEntityCount(), static_cast<size_t>(0));

    ::World dedicatedWorld;
    Wave7MmofpsWorldTestContext dedicatedCtx(&dedicatedWorld, false);
    showcase.Sync(&dedicatedCtx, false, 0.0);
    EXPECT_FALSE(showcase.IsBuilt());
    EXPECT_EQ(dedicatedWorld.GetEntityCount(), static_cast<size_t>(0));

    Wave7MmofpsWorldTestContext nullWorldCtx(nullptr, false);
    showcase.Sync(&nullWorldCtx, true, 0.0);
    EXPECT_FALSE(showcase.IsBuilt());

    // Pre-existing host/editor main camera suppresses duplicate TF_MainCamera and survives Clear().
    ::World editorWorld;
    const float hostPos[3] = {15.0f, 30.0f, 45.0f};
    const float hostRot[3] = {10.0f, 20.0f, 0.0f};
    const uint32_t hostCam = Spark::NativeDiagnostics::WorldCreateCameraEntity(
        editorWorld, "HostEditorMainCamera", hostPos, hostRot, 75.0f, 0.1f, 5000.0f, true);
    EXPECT_TRUE(Spark::NativeDiagnostics::WorldHasForeignMainCamera(editorWorld, 999999ULL));

    Wave7MmofpsWorldTestContext editorCtx(&editorWorld, false);
    showcase.Sync(&editorCtx, true, 0.0);
    const size_t countAfterFirstSync = editorWorld.GetEntityCount();
    showcase.Sync(&editorCtx, true, 2.5);

    EXPECT_TRUE(showcase.IsBuilt());
    EXPECT_EQ(showcase.CameraEntity(), UINT32_MAX);
    EXPECT_EQ(editorWorld.GetEntityCount(), countAfterFirstSync);
    EXPECT_EQ(Spark::NativeDiagnostics::WorldGetCameraEntities(editorWorld).size(), static_cast<size_t>(1));

    showcase.Clear(&editorCtx);
    EXPECT_EQ(editorWorld.GetEntityCount(), static_cast<size_t>(1));
    EXPECT_TRUE(Spark::NativeDiagnostics::WorldIsEntityValid(editorWorld, hostCam));
}

TEST(Wave7PublicSdkMmofpsWorldUi_OutpostShowcaseWorldReplacementRecycledIdsAndDestroyedWorldUafSafety)
{
    Terrafront::TFOutpostShowcase showcase;

    // 1. Switching context from worldA to worldB leaves worldB's foreign sentinel untouched.
    {
        ::World worldA;
        ::World worldB;
        const uint32_t sentinelB = Spark::NativeDiagnostics::WorldCreateEntity(worldB, "TF_ForeignSentinel");
        Wave7MmofpsWorldTestContext swapCtx(&worldA, false);
        showcase.Sync(&swapCtx, true, 0.0);
        EXPECT_GT(worldA.GetEntityCount(), static_cast<size_t>(20));

        swapCtx.currentWorld = &worldB;
        showcase.Sync(&swapCtx, true, 1.0);
        EXPECT_EQ(worldA.GetEntityCount(), static_cast<size_t>(0));
        EXPECT_TRUE(Spark::NativeDiagnostics::WorldIsEntityValid(worldB, sentinelB));
        EXPECT_EQ(worldB.GetEntityCount(), showcase.EntityCount() + static_cast<size_t>(1));

        showcase.Clear(&swapCtx);
        EXPECT_EQ(worldB.GetEntityCount(), static_cast<size_t>(1));
        EXPECT_TRUE(Spark::NativeDiagnostics::WorldIsEntityValid(worldB, sentinelB));
    }

    // 2. In-place registry.clear() + recycled IDs: Clear() must NOT destroy new entities lacking our owner nonce.
    {
        ::World recycledWorld;
        Wave7MmofpsWorldTestContext ctx(&recycledWorld, false);
        showcase.Sync(&ctx, true, 0.0);
        const size_t initialCount = showcase.EntityCount();
        ASSERT_TRUE(initialCount > static_cast<size_t>(20));

        recycledWorld.GetRegistry().clear();
        std::vector<uint32_t> userEntities;
        for (size_t i = 0; i < initialCount + 4; ++i)
        {
            userEntities.push_back(
                Spark::NativeDiagnostics::WorldCreateEntity(recycledWorld, "UserEntity_" + std::to_string(i)));
        }

        showcase.Clear(&ctx);
        EXPECT_EQ(recycledWorld.GetEntityCount(), userEntities.size());
        for (const uint32_t uid : userEntities)
        {
            EXPECT_TRUE(Spark::NativeDiagnostics::WorldIsEntityValid(recycledWorld, uid));
        }
    }

    // 3. Destroyed transient World before Clear() must trip WorldCreateLifetimeToken and never UAF.
    {
        ::World replacementWorld;
        const uint32_t sentinel = Spark::NativeDiagnostics::WorldCreateEntity(replacementWorld, "TF_SafeSentinel");
        auto transientWorld = std::make_unique<::World>();
        Wave7MmofpsWorldTestContext ctx(transientWorld.get(), false);
        showcase.Sync(&ctx, true, 0.0);
        ASSERT_TRUE(showcase.IsBuilt());

        ctx.currentWorld = &replacementWorld;
        transientWorld.reset();
        showcase.Clear(&ctx);
        EXPECT_FALSE(showcase.IsBuilt());
        EXPECT_EQ(replacementWorld.GetEntityCount(), static_cast<size_t>(1));
        EXPECT_TRUE(Spark::NativeDiagnostics::WorldIsEntityValid(replacementWorld, sentinel));
    }
}

// =============================================================================
// 13-18. SDK v17 World Bridges, Terrain/Sanctuary Math & UI Keybind/Layout Suites
// =============================================================================

TEST(Wave7PublicSdkMmofpsWorldUi_WorldCustomFactionComponentAndOriginRebaseSdkBridges)
{
    ::World world;
    const uint32_t pawn = Spark::NativeDiagnostics::WorldCreateEntity(world, "TF_TestPawn");
    const float pos0[3] = {9000.0f, 24.0f, 400.0f};
    const float rot0[3] = {0.0f, 0.0f, 0.0f};
    const float scl0[3] = {1.0f, 1.0f, 1.0f};
    Spark::NativeDiagnostics::WorldSetTransform(world, pawn, pos0, rot0, scl0);

    EXPECT_FALSE(
        Spark::NativeDiagnostics::WorldHasCustomComponent<Terrafront::TFFactionComp>(world, pawn, "TF::TFFactionComp"));
    auto& ensured = Spark::NativeDiagnostics::WorldEnsureCustomComponent<Terrafront::TFFactionComp>(
        world, pawn, "TF::TFFactionComp", Terrafront::TFFactionComp{Terrafront::FactionId::AUC});
    EXPECT_EQ(static_cast<uint8_t>(ensured.faction), static_cast<uint8_t>(Terrafront::FactionId::AUC));
    EXPECT_TRUE(
        Spark::NativeDiagnostics::WorldHasCustomComponent<Terrafront::TFFactionComp>(world, pawn, "TF::TFFactionComp"));

    const auto* readBack = Spark::NativeDiagnostics::WorldTryGetCustomComponent<Terrafront::TFFactionComp>(
        static_cast<const ::World&>(world), pawn, "TF::TFFactionComp");
    ASSERT_TRUE(readBack != nullptr);
    EXPECT_EQ(static_cast<uint8_t>(readBack->faction), static_cast<uint8_t>(Terrafront::FactionId::AUC));

    Spark::NativeDiagnostics::WorldRemoveCustomPod(world, pawn, "TF::TFFactionComp");
    EXPECT_FALSE(
        Spark::NativeDiagnostics::WorldHasCustomComponent<Terrafront::TFFactionComp>(world, pawn, "TF::TFFactionComp"));

    // Exercise NativeWorldOriginSystem lifecycle & stats (as used by TFWorldSetup / TFWorldSetupUpdate).
    Spark::NativeWorldOriginSystem* origin = Spark::NativeDiagnostics::WorldOriginCreate();
    ASSERT_TRUE(origin != nullptr);
    const auto freeOrigin = Spark::MakeScopeExit([&] { Spark::NativeDiagnostics::WorldOriginDestroy(origin); });

    Spark::NativeDiagnostics::WorldOriginSetThreshold(origin, 5000.0f);
    Spark::NativeDiagnostics::WorldOriginSetEnabled(origin, true);
    const bool rebased = Spark::NativeDiagnostics::WorldOriginUpdate(origin, world, pos0);
    EXPECT_TRUE(rebased);

    const Spark::NativeWorldOriginStats stats = Spark::NativeDiagnostics::WorldOriginGetStats(origin);
    EXPECT_GE(stats.totalRebases, 1u);
    EXPECT_GT(stats.maxDistanceObserved, 8000.0f);

    float shiftedPos[3]{};
    float shiftedRot[3]{};
    float shiftedScl[3]{};
    ASSERT_TRUE(Spark::NativeDiagnostics::WorldGetTransform(world, pawn, shiftedPos, shiftedRot, shiftedScl));
    EXPECT_NEAR(shiftedPos[0], 0.0f, 1.0e-3f);
    EXPECT_NEAR(shiftedPos[1], 0.0f, 1.0e-3f);
    EXPECT_NEAR(shiftedPos[2], 0.0f, 1.0e-3f);
}

TEST(Wave7PublicSdkMmofpsWorldUi_SanctuaryZoneBoundsPadGeometryAndPositionalMapId)
{
    EXPECT_TRUE(Terrafront::TFTravel_IsInSanctuary(Terrafront::kTFSanctuaryCenterX, Terrafront::kTFSanctuaryCenterZ));
    EXPECT_TRUE(Terrafront::TFTravel_IsOnSharedPad(Terrafront::kTFSanctuaryCenterX, Terrafront::kTFSanctuaryCenterZ));
    EXPECT_TRUE(
        Terrafront::TFTravel_IsOnSharedPad(Terrafront::kTFSanctuaryTerminalX, Terrafront::kTFSanctuaryTerminalZ));
    EXPECT_EQ(Terrafront::TFTravel_MapIdAt(Terrafront::kTFSanctuaryCenterX, Terrafront::kTFSanctuaryCenterZ),
              Terrafront::kTFMapSanctuary);
    EXPECT_EQ(std::string(Terrafront::TFTravel_MapName(Terrafront::kTFMapSanctuary)), std::string("Sanctuary Haven"));

    for (uint32_t i = 0; i < Terrafront::kTFSanctuarySpawnPadCount; ++i)
    {
        const float px = Terrafront::kTFSanctuarySpawnPads[i][0];
        const float pz = Terrafront::kTFSanctuarySpawnPads[i][1];
        EXPECT_TRUE(Terrafront::TFTravel_IsInSanctuary(px, pz));
        EXPECT_TRUE(Terrafront::TFTravel_IsOnSharedPad(px, pz));
    }

    // Center of Cindral Wastes (2048, 2048) is outside Sanctuary Haven.
    EXPECT_FALSE(Terrafront::TFTravel_IsInSanctuary(2048.0f, 2048.0f));
    EXPECT_FALSE(Terrafront::TFTravel_IsOnSharedPad(2048.0f, 2048.0f));
    EXPECT_EQ(Terrafront::TFTravel_MapIdAt(2048.0f, 2048.0f), Terrafront::kTFMapCindralWastes);
    EXPECT_EQ(std::string(Terrafront::TFTravel_MapName(Terrafront::kTFMapCindralWastes)),
              std::string("Cindral Wastes"));
}

TEST(Wave7PublicSdkMmofpsWorldUi_TerrainBackstopAndCindralWastesHeightfieldDeterminism)
{
    // Below-ground falling pawn clamps Y to groundHeight and zeros downward velocity.
    float pos[3] = {320.0f, 18.5f, 3776.0f};
    float vel[3] = {3.0f, -9.8f, -1.5f};
    Terrafront::TFApplyTerrainBackstop(24.0f, pos, vel);
    EXPECT_NEAR(pos[1], 24.0f, 1.0e-5f);
    EXPECT_NEAR(vel[1], 0.0f, 1.0e-5f);
    EXPECT_NEAR(vel[0], 3.0f, 1.0e-5f);

    // Rising pawn below ground clamps Y to groundHeight without killing positive jump velocity.
    float jumpPos[3] = {320.0f, 23.9f, 3776.0f};
    float jumpVel[3] = {0.0f, 6.2f, 0.0f};
    Terrafront::TFApplyTerrainBackstop(24.0f, jumpPos, jumpVel);
    EXPECT_NEAR(jumpPos[1], 24.0f, 1.0e-5f);
    EXPECT_NEAR(jumpVel[1], 6.2f, 1.0e-5f);

#ifdef SPARK_TEST_HAS_NETWORKING
    const fs::path cindralScene = Wave7RepoRoot() / "Assets" / "Scenes" / "MMOFPS" / "cindral_wastes.scene";
    Terrafront::TFTerrainParams params{};
    ASSERT_TRUE(Terrafront::TFLoadTerrainParams(cindralScene.string(), params));

    // Missing file must return false without mutating loaded params.
    const float savedBase = params.baseHeight;
    params.baseHeight = 42.5f;
    EXPECT_FALSE(Terrafront::TFLoadTerrainParams((Wave7RepoRoot() / "Assets" / "no_such.scene").string(), params));
    EXPECT_NEAR(params.baseHeight, 42.5f, 1.0e-5f);
    params.baseHeight = savedBase;

    // Flat Sanctuary Haven plateau evaluates deterministically to kTFSanctuaryPadY (24.0 m).
    EXPECT_NEAR(Terrafront::TFTerrainHeightAt(params, nullptr, Terrafront::kTFSanctuaryCenterX,
                                              Terrafront::kTFSanctuaryCenterZ),
                Terrafront::kTFSanctuaryPadY, 1.0e-4f);

    // Canyon floor along X=2048, Z=900 sits strictly lower than the flanking dune rim outside canyonHalfW.
    const float canyonFloor = Terrafront::TFTerrainHeightAt(params, nullptr, params.canyonX, 900.0f);
    const float canyonRim =
        Terrafront::TFTerrainHeightAt(params, nullptr, params.canyonX + params.canyonHalfW + 120.0f, 900.0f);
    EXPECT_LT(canyonFloor, canyonRim - 8.0f);
#endif
}

TEST(Wave7PublicSdkMmofpsWorldUi_DecorCullingHysteresisAndRegionCaptureRadiusPredicates)
{
    constexpr float r = Terrafront::kDecorCullRangePropM; // 250 m (hide boundary = 275 m)
    EXPECT_TRUE(Terrafront::DecorShouldBeVisible(200.0f * 200.0f, r, false));
    EXPECT_FALSE(Terrafront::DecorShouldBeVisible(260.0f * 260.0f, r, false)); // hidden stays hidden in deadband
    EXPECT_TRUE(Terrafront::DecorShouldBeVisible(260.0f * 260.0f, r, true));   // shown stays shown in deadband
    EXPECT_FALSE(Terrafront::DecorShouldBeVisible(280.0f * 280.0f, r, true));  // beyond 1.10x hides

    EXPECT_FALSE(Terrafront::RegionDetail::IsPlayableFaction(Terrafront::FactionId::None));
    EXPECT_TRUE(Terrafront::RegionDetail::IsPlayableFaction(Terrafront::FactionId::MRA));
    EXPECT_TRUE(Terrafront::RegionDetail::IsPlayableFaction(Terrafront::FactionId::AUC));
    EXPECT_TRUE(Terrafront::RegionDetail::IsPlayableFaction(Terrafront::FactionId::HLX));

    Terrafront::RegionDef region{};
    region.capturePoints.push_back({1000.0f, 2000.0f});
    const float insidePos[3] = {1006.0f, 20.0f, 2007.0f};  // hypot(6, 7) = 9.22 m <= 10 m
    const float outsidePos[3] = {1008.0f, 20.0f, 2008.0f}; // hypot(8, 8) = 11.31 m > 10 m
    EXPECT_TRUE(Terrafront::RegionDetail::InCaptureRadius(region, insidePos));
    EXPECT_FALSE(Terrafront::RegionDetail::InCaptureRadius(region, outsidePos));
}

TEST(Wave7PublicSdkMmofpsWorldUi_KeybindsNativeInputAndInputManagerOverloadsWithScopeGuardRestore)
{
    using Terrafront::TFKeys::Action;
    const int originalMapKey = Terrafront::TFKeys::KeyFor(Action::OpenMap);
    const auto restoreBind =
        Spark::MakeScopeExit([originalMapKey] { Terrafront::TFKeys::BindKey(Action::OpenMap, originalMapKey); });

    Terrafront::TFKeys::BindKey(Action::OpenMap, 'K');
    EXPECT_EQ(Terrafront::TFKeys::KeyFor(Action::OpenMap), static_cast<int>('K'));
    EXPECT_EQ(Terrafront::TFKeys::KeyFor(Action::COUNT), 0);

    ::InputManager rawInput;
    const Spark::NativeInput nativeInput(rawInput);

    EXPECT_FALSE(Terrafront::TFKeys::WasActionPressed(nativeInput, Action::OpenMap));
    EXPECT_FALSE(Terrafront::TFKeys::IsActionDown(rawInput, Action::OpenMap));

    nativeInput.SetKeyHeld('K', true);
    rawInput.Update();
    EXPECT_TRUE(Terrafront::TFKeys::WasActionPressed(nativeInput, Action::OpenMap));
    EXPECT_TRUE(Terrafront::TFKeys::WasActionPressed(rawInput, Action::OpenMap));
    EXPECT_TRUE(Terrafront::TFKeys::IsActionDown(nativeInput, Action::OpenMap));
    EXPECT_TRUE(Terrafront::TFKeys::IsActionDown(rawInput, Action::OpenMap));

    // Next frame while held: IsActionDown remains true, edge-triggered WasActionPressed clears.
    rawInput.Update();
    EXPECT_FALSE(Terrafront::TFKeys::WasActionPressed(nativeInput, Action::OpenMap));
    EXPECT_TRUE(Terrafront::TFKeys::IsActionDown(nativeInput, Action::OpenMap));

    nativeInput.SetKeyHeld('K', false);
    rawInput.Update();
    EXPECT_FALSE(Terrafront::TFKeys::IsActionDown(nativeInput, Action::OpenMap));

    // Exercise <Spark/SecureMemory.h> clearing primitives used by TFLoginFlow.cpp.
    char secretBuf[16] = "hunter2";
    Spark::SecureErase(secretBuf, sizeof(secretBuf));
    for (char c : secretBuf)
    {
        EXPECT_EQ(c, '\0');
    }
    std::string secretStr(64, 'x');
    Spark::SecureClear(secretStr);
    EXPECT_TRUE(secretStr.empty());
}

TEST(Wave7PublicSdkMmofpsWorldUi_LoginLayoutMultiScaleGeometryAndMinimapStateInvariants)
{
    for (const float scale : {1.0f, 1.5f, 2.0f})
    {
        const auto panel = Terrafront::TFLoginLayout::ComputePanel(0.0f, 0.0f, 1920.0f, 1080.0f, scale);
        EXPECT_GT(panel.w, 0.0f);
        EXPECT_GT(panel.h, 0.0f);

        const auto form = Terrafront::TFLoginLayout::ComputeSignInForm(panel, scale, 28.0f * scale);
        EXPECT_LT(form.titleCenterY, form.subtitleCenterY);
        EXPECT_LT(form.subtitleCenterY, form.callsignLabelY);
        EXPECT_LT(form.callsignLabelY, form.callsignInputY);
        EXPECT_LT(form.callsignInputY, form.passphraseLabelY);
        EXPECT_LT(form.passphraseLabelY, form.passphraseInputY);
        EXPECT_LT(form.passphraseInputY, form.errorCenterY);
        EXPECT_LT(form.errorCenterY, form.buttonY);
        EXPECT_GT(form.buttonW, 0.0f);
    }

    // Compact viewport at 2.0x scale suppresses LAN server list rather than overlapping footer buttons.
    const auto tinyPanel = Terrafront::TFLoginLayout::ComputePanel(0.0f, 0.0f, 320.0f, 240.0f, 2.0f);
    const auto tinyForm = Terrafront::TFLoginLayout::ComputeSignInForm(tinyPanel, 2.0f, 48.0f);
    EXPECT_FALSE(tinyForm.showLan);
    EXPECT_NEAR(tinyForm.lanListH, 0.0f, 1.0e-5f);

    // Minimap zoom & Travel wire layout invariants
    Terrafront::TFMinimapState minimap{};
    EXPECT_EQ(minimap.zoomIdx, 1);
    EXPECT_LT(Terrafront::kTFMinimapZoomSpanM[0], Terrafront::kTFMinimapZoomSpanM[1]);
    EXPECT_LT(Terrafront::kTFMinimapZoomSpanM[1], Terrafront::kTFMinimapZoomSpanM[2]);
    EXPECT_EQ(sizeof(Terrafront::TF_TravelRequest), static_cast<size_t>(4));
    EXPECT_EQ(sizeof(Terrafront::TF_TravelReply), static_cast<size_t>(16));
    EXPECT_EQ(sizeof(Terrafront::TF_ContinentInfo), static_cast<size_t>(18));
}
