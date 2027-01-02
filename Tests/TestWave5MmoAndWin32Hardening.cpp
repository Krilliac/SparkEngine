/**
 * @file TestWave5MmoAndWin32Hardening.cpp
 * @brief Wave 5 Shard 6 verification suite:
 *   - S1-HIGH-12: MMOPersistenceSystem::CreateCharacter pipe-delimiter & control-char injection defense
 *   - S1-MED-04:  MMOLoginUI NetworkRole::Client fail-closed & bound-handler routing vs standalone local auth
 *   - S5-MED-02:  Win32 null-RTV lazy recreation & frame-skip guard in SparkEditor and SparkLauncher
 *   - Part B:     MeshRenderer::baseColorTint default {1,1,1,1} & host moduleProjectRoot asset resolution
 *   - Part C:     SparkGameRPG (0 entities on Initialize -> live 3D showcase -> 0 on Clear/Shutdown) and
 *                 SparkGameRacing (3D grass/asphalt/kerb ribbon, 6 team-colored cars, Racing_MainCamera forward dot > 0.999)
 */

#include "TestFramework.h"

#include "../GameModules/SparkGameMMO/Source/Account/MMOAccountSystem.h"
#include "../GameModules/SparkGameMMO/Source/Persistence/MMOCharacterRecord.h"
#include "../GameModules/SparkGameMMO/Source/Persistence/MMOPersistenceSystem.h"
#include "Engine/ECS/Components.h"
#include "Engine/ECS/Components/CoreComponents.h"
#include "Engine/Networking/NetworkManager.h"
#include "Graphics/ProjectAssetPath.h"
#include "Graphics/WorldBasicRenderer.h"
#include "Spark/IEngineContext.h"
#include "../SparkUI/Include/SparkUI/Win32D3D11RenderTarget.h"

#ifdef SPARK_TEST_HAS_IMGUI
#include "../GameModules/SparkGameMMO/Source/Character/MMOCharacterSystem.h"
#include "../GameModules/SparkGameMMO/Source/Player/MMOPlayerSystem.h"
#include "../GameModules/SparkGameMMO/Source/Session/MMOSessionGate.h"
#include "../GameModules/SparkGameMMO/Source/UI/MMOLoginUI.h"
#include "../GameModules/SparkGameRPG/Source/NPC/RPGNPCSystem.h"
#include "../GameModules/SparkGameRPG/Source/World/RPGWorldSetup.h"
#include "../GameModules/SparkGameRacing/Source/Camera/RacingCameraSystem.h"
#include "../GameModules/SparkGameRacing/Source/Track/RacingTrackSystem.h"
#endif

#if defined(SPARK_TEST_HAS_IMGUI) && defined(SPARK_TEST_HAS_PHYSICS)
#include "../GameModules/SparkGameRacing/Source/Vehicle/RacingVehicleSystem.h"
#include "RacingPhysicsTestWorld.h"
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
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    struct ScopedWave5TempPath
    {
        fs::path path;

        explicit ScopedWave5TempPath(const char* tag, const char* suffix = "")
        {
            static std::atomic<uint32_t> counter{0};
            const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
            path = fs::temp_directory_path() / ("spark_wave5_" + std::string(tag) + "_" + std::to_string(tick) + "_" +
                                                std::to_string(++counter) + std::string(suffix));
            std::error_code ec;
            fs::remove_all(path, ec);
        }

        ~ScopedWave5TempPath()
        {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    };

    fs::path Wave5RepoRoot()
    {
        return fs::path(SPARK_TEST_SOURCE_DIR);
    }

    class Wave5WorldContext final : public Spark::IEngineContext
    {
      public:
        explicit Wave5WorldContext(::World* world, Spark::Net::NetworkManager* net = nullptr,
                                   PhysicsSystem* physics = nullptr)
            : m_world(world), m_net(net), m_physics(physics)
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
        PhysicsSystem* GetPhysics() override { return m_physics; }
        const PhysicsSystem* GetPhysics() const override { return m_physics; }
        ::World* GetWorld() override { return m_world; }
        const ::World* GetWorld() const override { return m_world; }
        Spark::Net::NetworkManager* GetNetwork() override { return m_net; }
        const Spark::Net::NetworkManager* GetNetwork() const override { return m_net; }
        uint32_t GetEngineVersion() const override { return 0; }
        uint32_t GetSDKVersion() const override { return 0; }

      private:
        ::World* m_world = nullptr;
        Spark::Net::NetworkManager* m_net = nullptr;
        PhysicsSystem* m_physics = nullptr;
    };

#ifdef SPARK_TEST_HAS_IMGUI
    struct ScopedClientRoleGuard
    {
        Spark::Net::NetworkManager& nm = Spark::Net::NetworkManager::GetInstance();
        bool active = false;

        ScopedClientRoleGuard()
        {
            nm.Shutdown();
#ifdef ENABLE_NETWORKING
            (void)nm.UseDefaultSecurityConfig(Spark::Net::NetworkRole::Client);
            active = nm.Connect("127.0.0.1", 27015, "Wave5Client", Spark::Net::NetworkEndpointPolicy::Loopback());
#else
            active = nm.Connect("127.0.0.1", 27015, "Wave5Client");
#endif
        }

        ~ScopedClientRoleGuard()
        {
            nm.Disconnect();
            nm.Shutdown();
        }
    };
#endif
} // namespace

// =============================================================================
// Part A.1 — [S1-HIGH-12] MMOPersistenceSystem::CreateCharacter Pipe Injection
// =============================================================================

TEST(Wave5MmoWin32_PersistenceCreateCharacterRejectsPipeAndControlInjection)
{
    ScopedWave5TempPath tempDb("mmo_pipe_inject", ".db");
    MMO::MMOPersistenceSystem persistence;

    // Uninitialized CreateCharacter must fail closed before touching any database.
    EXPECT_EQ(persistence.CreateCharacter("ValidHero", 1), 0u);

    ASSERT_TRUE(persistence.Initialize(nullptr, tempDb.path.string()));

    // Zero accountId is rejected without burning a character ID.
    EXPECT_EQ(persistence.CreateCharacter("ValidHero", 0), 0u);

    // Pipe-delimiter record injection, control characters, and SQL-quote edge collisions must all fail closed.
    const std::array<std::string, 10> hostileNames = {{
        "",
        "Hero|999|99|999999|1|0|1|0|0|9999|9999|50|50|0|999999",
        "Injected|2",
        "Bad\nName",
        "Bad\rName",
        "\x1b[31mSpoof",
        std::string("Null\0Tail", 9),
        "Del\177Char",
        "'QuotedAdmin'",
        "Double''Quote",
    }};

    for (const std::string& badName : hostileNames)
    {
        EXPECT_EQ(persistence.CreateCharacter(badName, 7), 0u);
    }

    EXPECT_TRUE(persistence.ListCharacters(7).empty());
    EXPECT_TRUE(persistence.ListAllCharacters().empty());

    // Rejecting hostile names up front must not advance or exhaust m_nextCharacterId.
    const uint32_t firstValidId = persistence.CreateCharacter("CleanPaladin", 7);
    EXPECT_EQ(firstValidId, 1u);

    persistence.Shutdown();
}

TEST(Wave5MmoWin32_PersistenceCreateCharacterCanonicalRoundTripAndInteriorApostrophe)
{
    ScopedWave5TempPath tempDb("mmo_char_roundtrip", ".db");
    MMO::MMOPersistenceSystem persistence;
    ASSERT_TRUE(persistence.Initialize(nullptr, tempDb.path.string()));

    const uint32_t id1 = persistence.CreateCharacter("O'Brien", 42);
    const uint32_t id2 = persistence.CreateCharacter("Lyra", 42);
    ASSERT_EQ(id1, 1u);
    ASSERT_EQ(id2, 2u);

    MMO::CharacterSaveData loaded1{};
    ASSERT_TRUE(persistence.LoadCharacter(id1, loaded1));
    EXPECT_EQ(loaded1.characterId, id1);
    EXPECT_EQ(loaded1.accountId, 42u);
    EXPECT_EQ(loaded1.name, std::string("O'Brien"));
    EXPECT_EQ(loaded1.level, 1);
    EXPECT_EQ(loaded1.xp, 0);
    EXPECT_NEAR(loaded1.health, 100.0f, 1.0e-4f);
    EXPECT_NEAR(loaded1.maxHealth, 100.0f, 1.0e-4f);

    const auto accountChars = persistence.ListCharacters(42);
    EXPECT_EQ(accountChars.size(), static_cast<size_t>(2));
    EXPECT_TRUE(persistence.ListCharacters(99).empty());

    loaded1.level = 12;
    loaded1.xp = 4500;
    ASSERT_TRUE(persistence.SaveCharacterSync(loaded1));

    MMO::CharacterSaveData reloaded{};
    ASSERT_TRUE(persistence.LoadCharacter(id1, reloaded));
    EXPECT_EQ(reloaded.name, std::string("O'Brien"));
    EXPECT_EQ(reloaded.accountId, 42u);
    EXPECT_EQ(reloaded.level, 12);
    EXPECT_EQ(reloaded.xp, 4500);

    persistence.Shutdown();
}

// =============================================================================
// Part B — MeshRenderer::baseColorTint & Host moduleProjectRoot Asset Fallback
// =============================================================================

TEST(Wave5MmoWin32_MeshRendererBaseColorTintDefaultAndAssetConfinement)
{
    MeshRenderer defaultRenderer{};
    EXPECT_NEAR(defaultRenderer.baseColorTint.x, 1.0f, 1.0e-6f);
    EXPECT_NEAR(defaultRenderer.baseColorTint.y, 1.0f, 1.0e-6f);
    EXPECT_NEAR(defaultRenderer.baseColorTint.z, 1.0f, 1.0e-6f);
    EXPECT_NEAR(defaultRenderer.baseColorTint.w, 1.0f, 1.0e-6f);
    EXPECT_NEAR(defaultRenderer.emissive, 0.0f, 1.0e-6f);
    EXPECT_TRUE(defaultRenderer.visible);
    EXPECT_TRUE(defaultRenderer.worldMatrixDirty);

    // Without a non-empty projectRoot, WorldMeshCache::ResolveAsset rejects module Assets/Models/... paths.
    Spark::WorldMeshCache cache;
    EXPECT_FALSE(cache.ResolveAsset("", "Assets/Models/RPG/Kit/village_well.obj").has_value());
    EXPECT_FALSE(cache.ResolveAsset("", "Assets/Models/Racing/Kit/start_gantry.obj").has_value());

    // With the resolved repository/project root, module OBJ assets resolve cleanly inside the confined Assets tree.
    const std::string repoRootUtf8 = Wave5RepoRoot().generic_string();
    const auto rpgWell = cache.ResolveAsset(repoRootUtf8, "Assets/Models/RPG/Kit/village_well.obj");
    const auto racingGantry = cache.ResolveAsset(repoRootUtf8, "Assets/Models/Racing/Kit/start_gantry.obj");
    ASSERT_TRUE(rpgWell.has_value());
    ASSERT_TRUE(racingGantry.has_value());
    EXPECT_TRUE(fs::is_regular_file(rpgWell->nativePath));
    EXPECT_TRUE(fs::is_regular_file(racingGantry->nativePath));
}

TEST(Wave5MmoWin32_HostModuleProjectRootFallbackWiredOnWindowsAndLinux)
{
    // Verify production Spark::ResolveModuleProjectRoot prefers populated Assets/Models over an empty
    // staged <build>/bin/<Config>/Assets directory created by spark_stage_game_module_content.
    ScopedWave5TempPath staged("module_root_tree");
    const fs::path assetsModels = staged.path / "Assets" / "Models";
    const fs::path nestedBinDir = staged.path / "build" / "bin" / "Release";
    const fs::path emptyStagedAssets = nestedBinDir / "Assets";
    fs::create_directories(assetsModels);
    fs::create_directories(emptyStagedAssets);
    {
        std::ofstream obj(assetsModels / "probe.obj");
        obj << "v 0 0 0\n";
    }

    const std::string resolvedFromNestedCwd = Spark::ResolveModuleProjectRoot(nestedBinDir, {});
    ASSERT_FALSE(resolvedFromNestedCwd.empty());
    EXPECT_EQ(fs::weakly_canonical(fs::path(resolvedFromNestedCwd)), fs::weakly_canonical(staged.path));

    const std::string resolvedFromExeFallback = Spark::ResolveModuleProjectRoot({}, nestedBinDir);
    ASSERT_FALSE(resolvedFromExeFallback.empty());
    EXPECT_EQ(fs::weakly_canonical(fs::path(resolvedFromExeFallback)), fs::weakly_canonical(staged.path));

    const auto resolvedProbe = Spark::ResolveProjectAssetPath(resolvedFromNestedCwd, "Assets/Models/probe.obj");
    ASSERT_TRUE(resolvedProbe.has_value());
    EXPECT_TRUE(fs::is_regular_file(resolvedProbe->nativePath));

    // Fallback pass still accepts a bare Assets directory when no ancestor has populated Assets/Models yet.
    ScopedWave5TempPath bareOnly("module_bare_assets");
    fs::create_directories(bareOnly.path / "Assets");
    const std::string bareRoot = Spark::ResolveModuleProjectRoot(bareOnly.path / "bin", {});
    ASSERT_FALSE(bareRoot.empty());
    EXPECT_EQ(fs::weakly_canonical(fs::path(bareRoot)), fs::weakly_canonical(bareOnly.path));
}

// =============================================================================
// Part A.3 — [S5-MED-02] Win32 Null-RTV Resize Failure Guard (Editor & Launcher)
// =============================================================================

TEST(Wave5MmoWin32_EditorWindowsNullRtvFrameGuardRecreatesOrSkipsDraw)
{
#ifdef _WIN32
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"Wave5RtvGuardTestWnd";
    (void)RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"Wave5RtvGuard", WS_OVERLAPPEDWINDOW, 0, 0, 160, 120, nullptr,
                                nullptr, wc.hInstance, nullptr);
    ASSERT_TRUE(hwnd != nullptr);

    // Null swapchain or device fails closed without crashing when RTV is null.
    ID3D11RenderTargetView* nullRtv = nullptr;
    int outW = 0;
    int outH = 0;
    EXPECT_FALSE(Spark::Ui::TryEnsureWin32D3D11RenderTarget(nullptr, nullptr, nullptr, nullRtv, &outW, &outH));
    EXPECT_FALSE(Spark::Ui::TryEnsureWin32D3D11RenderTarget(hwnd, nullptr, nullptr, nullRtv, &outW, &outH));

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Width = 64;
    sd.BufferDesc.Height = 64;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    IDXGISwapChain* swapChain = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                               &sd, &swapChain, &device, &fl, &context);
    if (SUCCEEDED(hr) && swapChain && device)
    {
        // Minimized (iconic) window must skip RTV recreation and return false so frame draw/present is skipped.
        ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
        ID3D11RenderTargetView* rtv = nullptr;
        if (IsIconic(hwnd) != FALSE)
        {
            EXPECT_FALSE(Spark::Ui::TryEnsureWin32D3D11RenderTarget(hwnd, swapChain, device, rtv, &outW, &outH));
            EXPECT_TRUE(rtv == nullptr);
        }

        // Restored non-zero window lazily recreates a valid RTV from the swapchain backbuffer.
        ShowWindow(hwnd, SW_SHOWNORMAL);
        SetWindowPos(hwnd, nullptr, 0, 0, 160, 120, SWP_NOZORDER | SWP_NOACTIVATE);
        EXPECT_TRUE(Spark::Ui::TryEnsureWin32D3D11RenderTarget(hwnd, swapChain, device, rtv, &outW, &outH));
        ASSERT_TRUE(rtv != nullptr);
        EXPECT_GT(outW, 0);
        EXPECT_GT(outH, 0);

        // Subsequent calls with an existing non-null RTV short-circuit immediately without leaking.
        ID3D11RenderTargetView* previousRtv = rtv;
        EXPECT_TRUE(Spark::Ui::TryEnsureWin32D3D11RenderTarget(hwnd, nullptr, nullptr, rtv, &outW, &outH));
        EXPECT_EQ(rtv, previousRtv);

        rtv->Release();
    }
    if (context)
        context->Release();
    if (swapChain)
        swapChain->Release();
    if (device)
        device->Release();
    DestroyWindow(hwnd);
#endif
}

TEST(Wave5MmoWin32_LauncherWindowsNullRtvFrameGuardRecreatesOrSkipsDraw)
{
#ifdef _WIN32
    // Verify zero-area client rect window skips RTV recreation cleanly in Spark::Ui::TryEnsureWin32D3D11RenderTarget.
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"Wave5ZeroAreaGuardWnd";
    (void)RegisterClassExW(&wc);

    HWND zeroHwnd =
        CreateWindowExW(0, wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
    ASSERT_TRUE(zeroHwnd != nullptr);
    ID3D11RenderTargetView* rtv = nullptr;
    EXPECT_FALSE(Spark::Ui::TryEnsureWin32D3D11RenderTarget(zeroHwnd, reinterpret_cast<IDXGISwapChain*>(1),
                                                            reinterpret_cast<ID3D11Device*>(1), rtv));
    EXPECT_TRUE(rtv == nullptr);
    DestroyWindow(zeroHwnd);
#endif
}

#ifdef SPARK_TEST_HAS_IMGUI

// =============================================================================
// Part A.2 — [S1-MED-04] MMOLoginUI NetworkRole::Client Auth Routing & Fail-Closed
// =============================================================================

TEST(Wave5MmoWin32_LoginUiStandaloneModePreservesLocalAccountAuth)
{
    MMO::MMOAccountSystem accounts;
    MMO::MMOCharacterSystem characters;
    MMO::MMOLoginUI loginUI;
    ASSERT_TRUE(accounts.Initialize(nullptr));
    ASSERT_TRUE(characters.Initialize(nullptr));
    ASSERT_TRUE(loginUI.Initialize(nullptr, &accounts, &characters));

    const MMO::AuthResult reg = loginUI.SubmitRegister("OfflineHero", "StrongPass123!", "hero@spark.local");
    EXPECT_TRUE(reg.success);
    EXPECT_EQ(accounts.GetAccountCount(), static_cast<size_t>(1));
    EXPECT_TRUE(loginUI.GetLoginError().empty());
    EXPECT_FALSE(loginUI.GetLoginSuccess().empty());

    const MMO::AuthResult badLogin = loginUI.SubmitLogin("OfflineHero", "WrongPassword!");
    EXPECT_FALSE(badLogin.success);
    EXPECT_EQ(static_cast<int>(loginUI.GetState()), static_cast<int>(MMO::LoginUIState::Login));
    EXPECT_FALSE(loginUI.GetLoginError().empty());

    const MMO::AuthResult okLogin = loginUI.SubmitLogin("OfflineHero", "StrongPass123!");
    EXPECT_TRUE(okLogin.success);
    EXPECT_EQ(static_cast<int>(loginUI.GetState()), static_cast<int>(MMO::LoginUIState::CharacterSelect));
    EXPECT_EQ(loginUI.GetLoggedInAccountId(), reg.accountId);
    EXPECT_EQ(accounts.GetOnlineCount(), static_cast<size_t>(1));

    loginUI.ReturnToLogin();
    EXPECT_EQ(static_cast<int>(loginUI.GetState()), static_cast<int>(MMO::LoginUIState::Login));
    EXPECT_EQ(accounts.GetOnlineCount(), static_cast<size_t>(0));

    loginUI.Shutdown();
    characters.Shutdown();
    accounts.Shutdown();
}

TEST(Wave5MmoWin32_LoginUiClientRoleFailsClosedWithoutMutatingLocalAccounts)
{
    ScopedClientRoleGuard clientNet;
    if (clientNet.nm.GetRole() != Spark::Net::NetworkRole::Client)
    {
        SKIP_TEST("NetworkManager stub does not transition to NetworkRole::Client without ENABLE_NETWORKING");
    }

    MMO::MMOAccountSystem localAccounts;
    MMO::MMOCharacterSystem characters;
    MMO::MMOLoginUI loginUI;
    Wave5WorldContext clientContext(nullptr, &clientNet.nm);
    ASSERT_TRUE(localAccounts.Initialize(&clientContext));
    ASSERT_TRUE(characters.Initialize(&clientContext));
    ASSERT_TRUE(loginUI.Initialize(&clientContext, &localAccounts, &characters));

    // Even before BindClientAuth is called, context->GetNetwork() has NetworkRole::Client and must fail closed!
    const MMO::AuthResult unboundReg = loginUI.SubmitRegister("RemotePlayer", "StrongPass123!", "remote@spark.local");
    EXPECT_FALSE(unboundReg.success);
    EXPECT_FALSE(loginUI.GetLoginError().empty());
    EXPECT_EQ(localAccounts.GetAccountCount(), static_cast<size_t>(0));

    const MMO::AuthResult unboundLogin = loginUI.SubmitLogin("RemotePlayer", "StrongPass123!");
    EXPECT_FALSE(unboundLogin.success);
    EXPECT_FALSE(loginUI.GetLoginError().empty());
    EXPECT_EQ(static_cast<int>(loginUI.GetState()), static_cast<int>(MMO::LoginUIState::Login));
    EXPECT_EQ(loginUI.GetLoggedInAccountId(), 0u);
    EXPECT_EQ(localAccounts.GetAccountCount(), static_cast<size_t>(0));
    EXPECT_EQ(localAccounts.GetOnlineCount(), static_cast<size_t>(0));

    loginUI.Shutdown();
    characters.Shutdown();
    localAccounts.Shutdown();
}

TEST(Wave5MmoWin32_LoginUiClientRoleCharacterActionsNeverMutateLocalSystemsAndWorldSwapIsSafe)
{
    ScopedClientRoleGuard clientNet;
    if (clientNet.nm.GetRole() != Spark::Net::NetworkRole::Client)
    {
        SKIP_TEST("NetworkManager stub does not transition to NetworkRole::Client without ENABLE_NETWORKING");
    }

    MMO::MMOAccountSystem localAccounts;
    MMO::MMOCharacterSystem localCharacters;
    MMO::MMOLoginUI loginUI;
    Wave5WorldContext clientContext(nullptr, &clientNet.nm);
    ASSERT_TRUE(localAccounts.Initialize(&clientContext));
    ASSERT_TRUE(localCharacters.Initialize(&clientContext));
    ASSERT_TRUE(loginUI.Initialize(&clientContext, &localAccounts, &localCharacters));

    // Unbound client role must reject character creation, enter-world, and deletion without touching local systems.
    MMO::CharacterCreateRequest createReq{};
    createReq.name = "RemoteKnight";
    createReq.race = MMO::RaceId::Human;
    createReq.classId = MMO::ClassId::Warrior;
    const auto createRes = loginUI.SubmitCreateCharacter(createReq);
    EXPECT_FALSE(createRes.success);
    EXPECT_TRUE(localCharacters.GetCharacters(1).empty());
    EXPECT_FALSE(loginUI.SubmitEnterWorld(1, "RemoteKnight"));
    EXPECT_FALSE(loginUI.SubmitDeleteCharacter(1));
    EXPECT_TRUE(loginUI.GetVisibleCharacters().empty());

#ifdef ENABLE_NETWORKING
    // Even with a bound MMOSessionGate while not connected to a live server, Send fails closed without local writes
    // and outRequestId stays 0.
    MMO::MMOPlayerSystem localPlayers;
    ASSERT_TRUE(localPlayers.Initialize(&clientContext));
    MMO::MMOSessionGate gate;
    ASSERT_TRUE(gate.Initialize(clientNet.nm, localAccounts, localCharacters, localPlayers));
    loginUI.BindClientAuth(&clientNet.nm, &gate);
    EXPECT_FALSE(loginUI.HasPendingGateRequest());
    const auto gateCreateRes = loginUI.SubmitCreateCharacter(createReq);
    EXPECT_FALSE(gateCreateRes.success);
    EXPECT_TRUE(localCharacters.GetCharacters(1).empty());
    gate.Shutdown();
    localPlayers.Shutdown();
#endif

    // Verify Racing & RPG showcase systems discard stale EntityIDs safely when context World* swaps.
    ::World worldA;
    ::World worldB;
    const EntityID sentinelB = worldB.CreateEntity("WorldB_Sentinel");
    worldB.AddComponent<Transform>(sentinelB, Transform{{12.0f, 34.0f, 56.0f}, {0.0f, 0.0f, 0.0f}, {1, 1, 1}});

    struct SwappableWorldContext final : public Spark::IEngineContext
    {
        ::World* currentWorld = nullptr;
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
        Spark::Net::NetworkManager* GetNetwork() override { return nullptr; }
        const Spark::Net::NetworkManager* GetNetwork() const override { return nullptr; }
        uint32_t GetEngineVersion() const override { return 0; }
        uint32_t GetSDKVersion() const override { return 0; }
    } swapCtx;

    swapCtx.currentWorld = &worldA;
    Racing::RacingCameraSystem racingCam;
    Racing::RacingTrackSystem racingTrack;
    RPG::RPGWorldSetup rpgWorld;
    ASSERT_TRUE(racingCam.Initialize(&swapCtx));
    ASSERT_TRUE(racingTrack.Initialize(&swapCtx));
    ASSERT_TRUE(rpgWorld.Initialize(&swapCtx));
    racingCam.SetTarget(0.0f, 0.0f, 0.0f, 0.0f, 10.0f);
    racingCam.Update(1.0f / 60.0f);
    rpgWorld.SyncShowcaseScene(1, false, nullptr);
    EXPECT_GT(worldA.GetEntityCount(), static_cast<size_t>(20));

    // Swap context to worldB and shut down all three systems: sentinelB in worldB must remain untouched!
    swapCtx.currentWorld = &worldB;
    racingCam.Shutdown();
    racingTrack.Shutdown();
    rpgWorld.Shutdown();
    ASSERT_TRUE(worldB.GetRegistry().valid(sentinelB));
    EXPECT_EQ(worldB.GetEntityCount(), static_cast<size_t>(1));

    loginUI.Shutdown();
    localCharacters.Shutdown();
    localAccounts.Shutdown();
}

TEST(Wave5MmoWin32_LoginUiClientRoleRoutesThroughBoundClientAuthHandler)
{
    ScopedClientRoleGuard clientNet;
    if (clientNet.nm.GetRole() != Spark::Net::NetworkRole::Client)
    {
        SKIP_TEST("NetworkManager stub does not transition to NetworkRole::Client without ENABLE_NETWORKING");
    }

    MMO::MMOAccountSystem localAccounts;
    MMO::MMOCharacterSystem characters;
    MMO::MMOLoginUI loginUI;
    ASSERT_TRUE(localAccounts.Initialize(nullptr));
    ASSERT_TRUE(characters.Initialize(nullptr));
    ASSERT_TRUE(loginUI.Initialize(nullptr, &localAccounts, &characters));

    int registerCalls = 0;
    int loginCalls = 0;
    loginUI.BindClientAuth(
        &clientNet.nm,
        [&](bool isRegister, std::string_view user, std::string_view pass, std::string_view email) -> MMO::AuthResult
        {
            if (isRegister)
            {
                ++registerCalls;
                EXPECT_EQ(user, std::string_view("NetRanger"));
                EXPECT_EQ(email, std::string_view("net@spark.local"));
                return {true, {}, 0, {}};
            }
            ++loginCalls;
            if (user == "NetRanger" && pass == "GateSecret99!")
            {
                return {true, {}, 777u, "remote_gate_token"};
            }
            return {false, "Remote session gate denied login", 0, {}};
        });

    const MMO::AuthResult regRes = loginUI.SubmitRegister("NetRanger", "GateSecret99!", "net@spark.local");
    EXPECT_TRUE(regRes.success);
    EXPECT_EQ(registerCalls, 1);
    EXPECT_EQ(localAccounts.GetAccountCount(), static_cast<size_t>(0));

    const MMO::AuthResult badRes = loginUI.SubmitLogin("NetRanger", "BadSecret");
    EXPECT_FALSE(badRes.success);
    EXPECT_EQ(loginCalls, 1);
    EXPECT_EQ(static_cast<int>(loginUI.GetState()), static_cast<int>(MMO::LoginUIState::Login));

    const MMO::AuthResult okRes = loginUI.SubmitLogin("NetRanger", "GateSecret99!");
    EXPECT_TRUE(okRes.success);
    EXPECT_EQ(loginCalls, 2);
    EXPECT_EQ(static_cast<int>(loginUI.GetState()), static_cast<int>(MMO::LoginUIState::CharacterSelect));
    EXPECT_EQ(loginUI.GetLoggedInAccountId(), 777u);
    EXPECT_EQ(localAccounts.GetAccountCount(), static_cast<size_t>(0));
    EXPECT_EQ(localAccounts.GetOnlineCount(), static_cast<size_t>(0));

    loginUI.ReturnToLogin();
    EXPECT_EQ(static_cast<int>(loginUI.GetState()), static_cast<int>(MMO::LoginUIState::Login));
    EXPECT_EQ(localAccounts.GetOnlineCount(), static_cast<size_t>(0));

    loginUI.Shutdown();
    characters.Shutdown();
    localAccounts.Shutdown();
}

// =============================================================================
// Part C.6 — SparkGameRPG Live 3D Showcase Diorama & MOD-350 Zero-Entity Rule
// =============================================================================

TEST(Wave5MmoWin32_RPGWorldSetupInitializeZeroEntitiesAndShowcaseLifecycle)
{
    ::World ecsWorld;
    Wave5WorldContext ctx(&ecsWorld);
    RPG::RPGNPCSystem npcSys;
    RPG::RPGWorldSetup worldSetup;
    ASSERT_TRUE(npcSys.Initialize(&ctx));
    ASSERT_TRUE(worldSetup.Initialize(&ctx));

    // CRITICAL MOD-350 INVARIANT: Initialize() must create ZERO ECS entities!
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(0));
    EXPECT_FALSE(worldSetup.HasShowcaseScene());

    // SyncShowcaseScene stages the camera, area-tinted ground, plaza, 5 Blender kit props, hero, NPCs, and enemy.
    worldSetup.SyncShowcaseScene(1, false, &npcSys);
    EXPECT_TRUE(worldSetup.HasShowcaseScene());
    EXPECT_GE(ecsWorld.GetEntityCount(), static_cast<size_t>(18));

    bool foundMainCamera = false;
    bool foundWell = false;
    bool foundSignpost = false;
    bool foundBarrel = false;
    bool foundSconce = false;
    bool foundChest = false;
    const MeshRenderer* groundRenderer = nullptr;
    const MeshRenderer* enemyBodyRenderer = nullptr;

    for (auto camEntity : ecsWorld.GetEntitiesWith<Transform, Camera>())
    {
        const Camera* cam = ecsWorld.GetComponent<Camera>(camEntity);
        if (cam && cam->isMainCamera)
        {
            foundMainCamera = true;
            EXPECT_NEAR(cam->fov, 55.0f, 1.0e-4f);
            EXPECT_NEAR(cam->nearPlane, 0.2f, 1.0e-4f);
            EXPECT_NEAR(cam->farPlane, 500.0f, 1.0e-4f);
        }
    }

    for (auto meshEntity : ecsWorld.GetEntitiesWith<Transform, MeshRenderer>())
    {
        const MeshRenderer* mr = ecsWorld.GetComponent<MeshRenderer>(meshEntity);
        const NameComponent* nc = ecsWorld.GetComponent<NameComponent>(meshEntity);
        ASSERT_TRUE(mr != nullptr);
        if (mr->meshPath == "Assets/Models/RPG/Kit/village_well.obj")
        {
            foundWell = true;
        }
        else if (mr->meshPath == "Assets/Models/RPG/Kit/quest_signpost.obj")
        {
            foundSignpost = true;
        }
        else if (mr->meshPath == "Assets/Models/RPG/Kit/barrel.obj")
        {
            foundBarrel = true;
        }
        else if (mr->meshPath == "Assets/Models/RPG/Kit/wall_sconce.obj")
        {
            foundSconce = true;
        }
        else if (mr->meshPath == "Assets/Models/RPG/Kit/treasure_chest.obj")
        {
            foundChest = true;
        }
        if (nc && nc->name == "RPG_Ground")
        {
            groundRenderer = mr;
        }
        if (nc && nc->name == "RPG_CombatEnemy_Body")
        {
            enemyBodyRenderer = mr;
        }
    }

    EXPECT_TRUE(foundMainCamera);
    EXPECT_TRUE(foundWell);
    EXPECT_TRUE(foundSignpost);
    EXPECT_TRUE(foundBarrel);
    EXPECT_TRUE(foundSconce);
    EXPECT_TRUE(foundChest);
    ASSERT_TRUE(groundRenderer != nullptr);
    ASSERT_TRUE(enemyBodyRenderer != nullptr);
    EXPECT_NEAR(groundRenderer->baseColorTint.y, 0.42f, 1.0e-4f); // Village emerald meadow
    EXPECT_FALSE(enemyBodyRenderer->visible);

    // Traveling to Dungeon (area 3) in combat updates ground tint to slate and reveals crimson enemy silhouette.
    const size_t countAfterFirstSync = ecsWorld.GetEntityCount();
    worldSetup.Update(0.5f);
    worldSetup.SyncShowcaseScene(3, true, &npcSys);
    EXPECT_EQ(ecsWorld.GetEntityCount(), countAfterFirstSync);
    EXPECT_NEAR(groundRenderer->baseColorTint.x, 0.20f, 1.0e-4f);
    EXPECT_NEAR(groundRenderer->baseColorTint.z, 0.26f, 1.0e-4f);
    EXPECT_TRUE(enemyBodyRenderer->visible);
    EXPECT_NEAR(enemyBodyRenderer->baseColorTint.x, 0.90f, 1.0e-4f);

    // ClearShowcaseScene removes every staged entity cleanly back to 0.
    worldSetup.ClearShowcaseScene();
    EXPECT_FALSE(worldSetup.HasShowcaseScene());
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(0));

    worldSetup.Shutdown();
    npcSys.Shutdown();
}

TEST(Wave5MmoWin32_RPGWorldSetupShutdownCleansShowcaseEntities)
{
    ::World ecsWorld;
    Wave5WorldContext ctx(&ecsWorld);
    RPG::RPGWorldSetup worldSetup;
    ASSERT_TRUE(worldSetup.Initialize(&ctx));
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(0));

    worldSetup.SyncShowcaseScene(4, true, nullptr);
    EXPECT_GT(ecsWorld.GetEntityCount(), static_cast<size_t>(0));

    worldSetup.Shutdown();
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(0));
}

// =============================================================================
// Part C.7 — SparkGameRacing 3D Circuit Road, Kerbs, Vehicles & Chase Camera
// =============================================================================

TEST(Wave5MmoWin32_RacingTrackSystemStagesGrassAsphaltKerbsAndCleansUp)
{
    ::World ecsWorld;
    Wave5WorldContext ctx(&ecsWorld);
    Racing::RacingTrackSystem trackSys;
    ASSERT_TRUE(trackSys.Initialize(&ctx));

    size_t grassCount = 0;
    size_t asphaltCount = 0;
    size_t redKerbCount = 0;
    size_t whiteKerbCount = 0;
    size_t gantryCount = 0;

    for (auto entity : ecsWorld.GetEntitiesWith<Transform, MeshRenderer>())
    {
        const NameComponent* nc = ecsWorld.GetComponent<NameComponent>(entity);
        const MeshRenderer* mr = ecsWorld.GetComponent<MeshRenderer>(entity);
        ASSERT_TRUE(mr != nullptr);
        if (nc && nc->name == "Track_GrassTerrain")
        {
            ++grassCount;
            EXPECT_EQ(mr->meshPath, std::string("__spark_primitive_ground__.obj"));
        }
        else if (nc && nc->name == "Track_AsphaltSegment")
        {
            ++asphaltCount;
            EXPECT_NEAR(mr->baseColorTint.x, 0.19f, 1.0e-4f);
        }
        else if (nc && (nc->name == "Track_Kerb_Left" || nc->name == "Track_Kerb_Right"))
        {
            if (mr->baseColorTint.x > 0.90f && mr->baseColorTint.y > 0.90f)
            {
                ++whiteKerbCount;
            }
            else if (mr->baseColorTint.x > 0.80f && mr->baseColorTint.y < 0.30f)
            {
                ++redKerbCount;
            }
        }
        else if (mr->meshPath == "Assets/Models/Racing/Kit/start_gantry.obj")
        {
            ++gantryCount;
        }
    }

    // Sunset Circuit: 24 waypoints in a closed loop -> 24 asphalt segments, alternating red & white outer kerbs.
    EXPECT_EQ(grassCount, static_cast<size_t>(1));
    EXPECT_EQ(asphaltCount, static_cast<size_t>(24));
    EXPECT_GT(redKerbCount, static_cast<size_t>(0));
    EXPECT_GT(whiteKerbCount, static_cast<size_t>(0));
    EXPECT_EQ(redKerbCount, whiteKerbCount);
    EXPECT_EQ(gantryCount, static_cast<size_t>(1));

    // Switching to Point-to-Point (12 waypoints -> 11 non-wrapping road segments) replaces previous entities cleanly.
    trackSys.LoadDemoTrack(1);
    size_t p2pAsphalt = 0;
    for (auto entity : ecsWorld.GetEntitiesWith<Transform, MeshRenderer>())
    {
        const NameComponent* nc = ecsWorld.GetComponent<NameComponent>(entity);
        if (nc && nc->name == "Track_AsphaltSegment")
        {
            ++p2pAsphalt;
        }
    }
    EXPECT_EQ(p2pAsphalt, static_cast<size_t>(11));
    EXPECT_EQ(ecsWorld.GetEntityCount(), trackSys.GetKitEntityCount());

    trackSys.Shutdown();
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(0));
}

TEST(Wave5MmoWin32_RacingCameraSystemMainCameraSnapsAndAlignsForwardVector)
{
    ::World ecsWorld;
    Wave5WorldContext ctx(&ecsWorld);
    Racing::RacingCameraSystem cameraSys;
    ASSERT_TRUE(cameraSys.Initialize(&ctx));
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(1));

    // First SetTarget at Sunset Circuit grid (x=200, z=0, heading=1.05 rad) must snap immediately without origin lag.
    cameraSys.SetTarget(200.0f, 0.0f, 0.0f, 1.05f, 120.0f);
    const Racing::CameraState snapped = cameraSys.GetState();
    EXPECT_GT(snapped.posX, 180.0f);

    const auto verifyForwardDot = [&]()
    {
        EntityID camEntity = entt::null;
        for (auto e : ecsWorld.GetEntitiesWith<Transform, Camera>())
        {
            const Camera* c = ecsWorld.GetComponent<Camera>(e);
            if (c && c->isMainCamera)
            {
                camEntity = e;
                break;
            }
        }
        ASSERT_TRUE(camEntity != entt::null);
        const Transform* t = ecsWorld.GetComponent<Transform>(camEntity);
        const Camera* c = ecsWorld.GetComponent<Camera>(camEntity);
        ASSERT_TRUE(t != nullptr && c != nullptr);
        EXPECT_TRUE(c->isMainCamera);
        EXPECT_NEAR(c->nearPlane, 0.3f, 1.0e-4f);
        EXPECT_NEAR(c->farPlane, 2000.0f, 1.0e-4f);

        const Racing::CameraState& st = cameraSys.GetState();
        const float dx = st.lookX - st.posX;
        const float dy = st.lookY - st.posY;
        const float dz = st.lookZ - st.posZ;
        const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
        ASSERT_TRUE(len > 1.0e-3f);

        using namespace DirectX;
        const XMMATRIX rot = XMMatrixRotationRollPitchYaw(
            XMConvertToRadians(t->rotation.x), XMConvertToRadians(t->rotation.y), XMConvertToRadians(t->rotation.z));
        const XMVECTOR fwdVec = XMVector3TransformNormal(XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f), rot);
        XMFLOAT3 fwd{};
        XMStoreFloat3(&fwd, fwdVec);

        const float dot = fwd.x * (dx / len) + fwd.y * (dy / len) + fwd.z * (dz / len);
        EXPECT_GT(dot, 0.999f);
        if (dy < -0.1f)
        {
            EXPECT_LT(fwd.y, 0.0f);
        }
    };

    cameraSys.Update(1.0f / 60.0f);
    verifyForwardDot();

    for (const Racing::CameraMode mode :
         {Racing::CameraMode::Cockpit, Racing::CameraMode::Hood, Racing::CameraMode::Orbit, Racing::CameraMode::Chase})
    {
        cameraSys.SetMode(mode);
        cameraSys.Update(1.0f / 60.0f);
        verifyForwardDot();
    }

    cameraSys.Shutdown();
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(0));
}

#endif // SPARK_TEST_HAS_IMGUI

#if defined(SPARK_TEST_HAS_IMGUI) && defined(SPARK_TEST_HAS_PHYSICS)

TEST(Wave5MmoWin32_RacingVehicleSystemStagesSixTeamColoredCarsSyncsAndTearsDown)
{
    RacingPhysicsTestWorld physicsWorld;
    ASSERT_TRUE(physicsWorld.ready);

    ::World ecsWorld;
    Wave5WorldContext ctx(&ecsWorld, nullptr, physicsWorld.physics.get());
    Racing::RacingVehicleSystem vehicles;
    ASSERT_TRUE(vehicles.Initialize(&ctx));

    constexpr std::array<Racing::VehicleType, 6> kTypes = {{
        Racing::VehicleType::SportsCar,
        Racing::VehicleType::Formula,
        Racing::VehicleType::SuperCar,
        Racing::VehicleType::SportsCar,
        Racing::VehicleType::MuscleCar,
        Racing::VehicleType::OffRoad,
    }};

    uint32_t playerId = 0;
    for (size_t i = 0; i < 6; ++i)
    {
        const Racing::VehiclePose pose{static_cast<float>(i) * 4.0f, 0.0f, 0.0f, 0.5f};
        const uint32_t id = vehicles.CreateVehicle("Car_" + std::to_string(i), kTypes[i], i == 0, pose);
        ASSERT_NE(id, 0u);
        if (i == 0)
        {
            playerId = id;
        }
    }

    // 6 vehicles x (body + cabin) = 12 visual MeshRenderer entities, with 6 distinct team body liveries.
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(12));

    std::set<std::tuple<int, int, int>> distinctBodyColors;
    const Transform* playerBodyTransform = nullptr;
    for (auto entity : ecsWorld.GetEntitiesWith<Transform, MeshRenderer>())
    {
        const NameComponent* nc = ecsWorld.GetComponent<NameComponent>(entity);
        const MeshRenderer* mr = ecsWorld.GetComponent<MeshRenderer>(entity);
        ASSERT_TRUE(nc != nullptr && mr != nullptr);
        if (nc->name.rfind("Racing_VehicleBody_", 0) == 0)
        {
            distinctBodyColors.emplace(static_cast<int>(std::lround(mr->baseColorTint.x * 100.0f)),
                                       static_cast<int>(std::lround(mr->baseColorTint.y * 100.0f)),
                                       static_cast<int>(std::lround(mr->baseColorTint.z * 100.0f)));
            if (nc->name == "Racing_VehicleBody_Car_0")
            {
                playerBodyTransform = ecsWorld.GetComponent<Transform>(entity);
            }
        }
    }
    EXPECT_EQ(distinctBodyColors.size(), static_cast<size_t>(6));
    ASSERT_TRUE(playerBodyTransform != nullptr);

    // Reposition player vehicle and tick Update: entity count stays constant and Transform tracks pose & heading.
    ASSERT_TRUE(vehicles.SetVehiclePose(playerId, {42.0f, 1.5f, -18.0f, 1.25f}));
    vehicles.Update(1.0f / 60.0f);
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(12));
    EXPECT_NEAR(playerBodyTransform->position.x, 42.0f, 1.0e-3f);
    EXPECT_NEAR(playerBodyTransform->position.z, -18.0f, 1.0e-3f);
    EXPECT_NEAR(playerBodyTransform->rotation.y, 1.25f * 57.2957795f, 1.0e-2f);

    // Neutralizing a finished vehicle keeps World::GetEntityCount() constant until ClearVehicles/Shutdown.
    vehicles.NeutralizeVehicle(playerId);
    vehicles.Update(1.0f / 60.0f);
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(12));

    vehicles.Shutdown();
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(0));
}

#endif // SPARK_TEST_HAS_IMGUI && SPARK_TEST_HAS_PHYSICS
