/** @file TestWave22Cinematic.cpp @brief Frame, transform and session contracts for Skyrail Express. */
#include "TestFramework.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Input/InputManager.h"
#include "../Templates/Cinematic/Source/GameModule.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace
{
    namespace fs = std::filesystem;

    class ScopedSetting
    {
      public:
        explicit ScopedSetting(const char* key, const char* value) : m_key(key)
        {
#if defined(_MSC_VER)
            char* existing = nullptr;
            std::size_t length = 0;
            if (_dupenv_s(&existing, &length, key) != 0)
            {
                throw std::runtime_error("Could not read prior film setting");
            }
            if (existing)
            {
                m_before = existing;
                std::free(existing);
            }
#else
            if (const auto* existing = std::getenv(key))
            {
                m_before = existing;
            }
#endif
            if (!Assign(value))
            {
                throw std::runtime_error("Could not set film option");
            }
        }
        ScopedSetting(const ScopedSetting&) = delete;
        ScopedSetting& operator=(const ScopedSetting&) = delete;
        ~ScopedSetting() { Assign(m_before ? m_before->c_str() : nullptr); }

      private:
        bool Assign(const char* value)
        {
#ifdef _WIN32
            return _putenv_s(m_key, value ? value : "") == 0;
#else
            return (value ? setenv(m_key, value, 1) : unsetenv(m_key)) == 0;
#endif
        }
        const char* m_key;
        std::optional<std::string> m_before;
    };

    constexpr auto fpsKey = "SPARK_CINEMATIC_CAPTURE_FPS";
    constexpr auto prerollKey = "SPARK_CINEMATIC_CAPTURE_PREROLL";
    constexpr auto scenePath = "Scenes/Default.sparkscene";

    struct MovieHost
    {
        fs::path previous = fs::current_path();
        fs::path root =
            fs::temp_directory_path() /
            ("spark-director-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        World world;
        InputManager input;
        EngineContext context;
        CinematicModule game;
        MovieHost()
        {
            if (!fs::create_directory(root))
            {
                throw std::runtime_error("Could not create disposable film project");
            }
            fs::create_directory(root / "Scenes");
            fs::copy_file(fs::path(SPARK_TEST_SOURCE_DIR) / "Templates/Cinematic" / scenePath, root / scenePath);
            context.SetInput(&input);
            context.SetWorld(&world);
            fs::current_path(root);
        }
        MovieHost(const MovieHost&) = delete;
        MovieHost& operator=(const MovieHost&) = delete;
        ~MovieHost()
        {
            game.OnUnload();
            context.SetInput(nullptr);
            context.SetWorld(nullptr);
            std::error_code ec;
            fs::current_path(previous, ec);
            fs::remove_all(root, ec);
        }

        EntityID Find(std::string_view name)
        {
            for (const auto id : world.GetEntitiesWith<NameComponent>())
            {
                if (world.GetComponent<NameComponent>(id)->name == name)
                {
                    return id;
                }
            }
            return entt::null;
        }
        template <class T> const T& Part(std::string_view name)
        {
            const auto id = Find(name);
            if (id != entt::null)
            {
                if (const auto* value = world.GetComponent<T>(id))
                {
                    return *value;
                }
            }
            throw std::runtime_error("Missing film component on " + std::string(name));
        }
        const Transform& Pose(std::string_view name) { return Part<Transform>(name); }
        const MeshRenderer& Mesh(std::string_view name) { return Part<MeshRenderer>(name); }

        void Tick(float dt)
        {
            input.Update();
            game.OnUpdate(dt);
        }
        void Key(int key, bool down, float dt = 0.f)
        {
            input.HandleMessage(down ? WM_KEYDOWN : WM_KEYUP, key, 0);
            Tick(dt);
        }
        void Tap(int key)
        {
            Key(key, true, .02f);
            Key(key, false);
        }
    };

    void Match(const Transform& t, const Spark::TemplateTransform& sample)
    {
        EXPECT_NEAR(t.position.x, sample.posX, .0002f);
        EXPECT_NEAR(t.position.y, sample.posY, .0002f);
        EXPECT_NEAR(t.position.z, sample.posZ, .0002f);
        EXPECT_NEAR(t.rotation.x, sample.rotX, .0002f);
        EXPECT_NEAR(t.rotation.y, sample.rotY, .0002f);
        EXPECT_NEAR(t.rotation.z, sample.rotZ, .0002f);
    }
} // namespace

TEST(Wave22Cinematic_DetachedTransportAndTwelveAuthoredCuts)
{
    ScopedSetting normal(fpsKey, nullptr);
    CinematicModule film;
    ASSERT_TRUE(film.OnLoad(nullptr));
    EXPECT_EQ(std::string(film.GetModuleInfo().name), std::string("Cinematic"));
    EXPECT_EQ(film.GetModuleInfo().sdkVersion, Spark::GetSDKVersion());
    EXPECT_FALSE(film.ControlsVisible() || film.IsCapturing());
    EXPECT_TRUE(film.IsPlaying());
    film.OnUpdate(.5f);
    EXPECT_EQ(film.GetFrame(), 12);
    film.OnUpdate(std::numeric_limits<float>::quiet_NaN());
    film.OnUpdate(-1.f);
    EXPECT_EQ(film.GetFrame(), 12);
    film.OnPause();
    EXPECT_FALSE(film.IsPlaying());
    film.OnUpdate(.25f);
    EXPECT_EQ(film.GetFrame(), 12);
    film.OnResume();
    EXPECT_TRUE(film.IsPlaying());
    film.OnUpdate(23.5f);
    EXPECT_EQ(film.GetFrame(), 0);
    for (const int first : {0, 48, 78, 144, 176, 230, 268, 327, 368, 432, 480, 532})
    {
        ASSERT_TRUE(film.SeekFrame(first));
        const auto incoming = film.GetSample().shot;
        EXPECT_FALSE(film.IsPlaying());
        EXPECT_EQ(Skyrail::Shots[static_cast<std::size_t>(incoming)].begin, first);
        film.OnUpdate(24.f);
        EXPECT_EQ(film.GetFrame(), first);
        if (first > 0)
        {
            ASSERT_TRUE(film.StepFrame(-1));
            EXPECT_TRUE(film.GetSample().shot != incoming);
            ASSERT_TRUE(film.StepFrame(1));
            EXPECT_TRUE(film.GetSample().shot == incoming);
        }
    }
    film.OnPause();
    film.OnResume();
    EXPECT_FALSE(film.IsPlaying());
    EXPECT_FALSE(film.SeekFrame(576));
    EXPECT_FALSE(film.SeekFrame(-1));
    EXPECT_FALSE(film.StepFrame(2));
    EXPECT_EQ(film.GetFrame(), 532);
    ASSERT_TRUE(film.Replay());
    EXPECT_EQ(film.GetFrame(), 0);
    EXPECT_TRUE(film.IsPlaying());
    film.OnUnload();
}

TEST(Wave22Cinematic_ProductionSessionRestoresTheSamePosesAfterScrubbing)
{
    using namespace DirectX;
    ScopedSetting normal(fpsKey, nullptr);
    ScopedSetting evidence("SPARK_TEMPLATE_LIVE_SMOKE_EVIDENCE", "1");
    MovieHost h;
    const auto external = h.world.CreateEntity("Outside the film");
    ASSERT_TRUE(h.game.OnLoad(&h.context));
    const auto count = h.world.GetEntityCount();
    EXPECT_GT(count, std::size_t{48});
    const auto sprites = h.world.GetEntitiesWith<SpriteRenderer>();
    EXPECT_TRUE(sprites.begin() == sprites.end());
    std::ifstream log(h.root / ".spark-template-live-smoke.log");
    std::string line;
    ASSERT_TRUE(std::getline(log, line));
    EXPECT_STR_CONTAINS(line, "Cinematic loaded scene '");
    EXPECT_TRUE(line.ends_with("/Scenes/Default.sparkscene' with " + std::to_string(count - 1) + " owned entities"));
    log.close();
    EXPECT_NEAR(h.Part<Camera>("Main Camera").fov, 55.f, .001f);
    EXPECT_NEAR(h.Pose("Main Camera").position.x, 4.8f, .001f);
    EXPECT_NEAR(h.Pose("Main Camera").rotation.y, -141.340192f, .001f);
    EXPECT_FALSE(h.Mesh("Beacon Fire").visible);
    ASSERT_TRUE(h.game.SeekFrame(144));
    EXPECT_NEAR(h.Pose("Main Camera").position.x, 5.65f, .001f);
    EXPECT_NEAR(h.Pose("Main Camera").rotation.y, -142.070345f, .001f);
    EXPECT_FALSE(h.Mesh("Beacon Fire").visible);
    ASSERT_TRUE(h.game.SeekFrame(214));
    const auto rotor = h.Pose("Starboard Rotor").rotation;
    const auto camera = h.Pose("Main Camera").position;
    EXPECT_NEAR(h.Pose("Kestrel").position.x, -2.f, .001f);
    EXPECT_NEAR(h.Pose("Kestrel").position.z, 28.f, .001f);
    EXPECT_NEAR(h.Pose("Kestrel").rotation.z, -24.f, .001f);
    XMFLOAT3 mount{};
    XMStoreFloat3(&mount, XMVector3TransformCoord(XMVectorSet(1.67f, 0, 1.06f, 1),
                                                  h.Pose("Kestrel").GetWorldMatrix(h.world.GetRegistry())));
    const auto& rotorPose = h.Pose("Starboard Rotor");
    EXPECT_NEAR(rotorPose.position.x, mount.x, .001f);
    EXPECT_NEAR(rotorPose.position.y, mount.y, .001f);
    EXPECT_NEAR(rotorPose.position.z, mount.z, .001f);
    EXPECT_NEAR(rotorPose.rotation.z + h.Pose("Port Rotor").rotation.z, -48.f, .001f);

    ASSERT_TRUE(h.game.SeekFrame(299));
    EXPECT_NEAR(h.Pose("Kestrel").position.z, 62.f, .001f);
    EXPECT_NEAR(h.Pose("Skygate West").position.x, -3.85f, .001f);
    EXPECT_NEAR(h.Pose("Skygate East").position.x, 3.85f, .001f);
    EXPECT_GT(h.Pose("Port Exhaust").scale.z, 1.3f);
    ASSERT_TRUE(h.game.SeekFrame(325));
    EXPECT_NEAR(h.Pose("Skygate West").position.x, h.Pose("Skygate East").position.x, .001f);
    EXPECT_GT(h.Pose("Kestrel").position.z, 70.f);
    ASSERT_TRUE(h.game.SeekFrame(360));
    EXPECT_FALSE(h.Mesh("Beacon Fire").visible);
    ASSERT_TRUE(h.game.StepFrame(1));
    EXPECT_TRUE(h.Mesh("Beacon Fire").visible);
    const float glow = h.Mesh("Beacon Fire").emissive;
    ASSERT_TRUE(h.game.SeekFrame(366));
    EXPECT_GT(h.Mesh("Beacon Fire").emissive, glow + .5f);
    EXPECT_GT(h.Pose("Beacon Fire").scale.x, 1.25f);
    EXPECT_NEAR(h.Pose("Beacon Fire").scale.y, 1.f, .001f);
    EXPECT_NEAR(h.Pose("Beacon Fire").position.y, 7.f, .001f);
    ASSERT_TRUE(h.game.SeekFrame(214));
    EXPECT_FALSE(h.Mesh("Beacon Fire").visible);
    EXPECT_NEAR(h.Pose("Starboard Rotor").rotation.z, rotor.z, .001f);
    EXPECT_NEAR(h.Pose("Main Camera").position.x, camera.x, .001f);
    EXPECT_NEAR(h.Pose("Skygate West").position.x, -6.f, .001f);
    EXPECT_EQ(h.world.GetEntityCount(), count);
    h.game.OnUnload();
    EXPECT_TRUE(h.world.GetRegistry().valid(external));
    EXPECT_EQ(h.world.GetEntityCount(), std::size_t{1});
}

TEST(Wave22Cinematic_EdgesPauseStepJumpAndReplayWithoutAPlayHud)
{
    ScopedSetting normal(fpsKey, nullptr);
    MovieHost h;
    ASSERT_TRUE(h.game.OnLoad(&h.context));
    h.Tick(.5f);
    h.Key(Spark::TemplateKey::Space, true, .125f);
    h.Tick(.125f);
    EXPECT_FALSE(h.game.IsPlaying());
    EXPECT_EQ(h.game.GetFrame(), 12);
    h.Key(Spark::TemplateKey::Space, false);
    h.Key(Spark::TemplateKey::Right, true, .1f);
    h.Tick(.1f);
    EXPECT_EQ(h.game.GetFrame(), 13);
    h.Key(Spark::TemplateKey::Right, false);
    h.Tap(Spark::TemplateKey::Left);
    EXPECT_EQ(h.game.GetFrame(), 12);
    h.Tap(Spark::TemplateKey::Down);
    EXPECT_EQ(h.game.GetFrame(), 48);
    h.Tap(Spark::TemplateKey::Down);
    EXPECT_EQ(h.game.GetFrame(), 78);
    h.Tap(Spark::TemplateKey::Up);
    EXPECT_EQ(h.game.GetFrame(), 48);
    h.Tap('9');
    EXPECT_EQ(h.game.GetFrame(), 575);
    h.Tap(Spark::TemplateKey::F1);
    EXPECT_TRUE(h.game.ControlsVisible());
    h.Tap(Spark::TemplateKey::F1);
    EXPECT_FALSE(h.game.ControlsVisible());
    h.Tap('1');
    EXPECT_EQ(h.game.GetFrame(), 0);
    EXPECT_FALSE(h.game.IsPlaying());
    h.Tap(Spark::TemplateKey::Space);
    h.Tick(.25f);
    EXPECT_EQ(h.game.GetFrame(), 6);
    h.Tap('R');
    EXPECT_TRUE(h.game.IsPlaying());
    EXPECT_EQ(h.game.GetFrame(), 0);
}

TEST(Wave22Cinematic_FixedCaptureTracksHostUpdatesAndFramesTheAircraft)
{
    using namespace DirectX;
    ScopedSetting fixed(fpsKey, "24");
    ScopedSetting preroll(prerollKey, "3");
    MovieHost h;
    ASSERT_TRUE(h.game.OnLoad(&h.context));
    EXPECT_TRUE(h.game.IsCapturing());
    EXPECT_FALSE(h.game.SeekFrame(100) || h.game.Replay() || h.game.TogglePlayback());
    std::array<bool, 12> shots{};
    const auto& lens = h.Part<Camera>("Main Camera");
    const auto& registry = h.world.GetRegistry();
    for (int tick = 0; tick <= 578; ++tick)
    {
        // Host -exec command n requests presentation n+1. A queue at 2..577
        // with three preroll updates therefore captures exactly 0..575.
        if (tick == 112)
        {
            for (const auto key : {Spark::TemplateKey::Space, Spark::TemplateKey::F1, Spark::TemplateKey::Right,
                                   static_cast<int>('R'), static_cast<int>('M')})
            {
                h.input.HandleMessage(WM_KEYDOWN, key, 0);
            }
        }
        h.Tick(tick % 3 == 0 ? 0.f : (tick % 3 == 1 ? .002f : 2.5f));
        const int expected = std::max(0, tick - 3);
        EXPECT_EQ(h.game.GetFrame(), expected);
        EXPECT_FALSE(h.game.ControlsVisible());
        const auto sample = Skyrail::At(static_cast<float>(expected));
        Match(h.Pose("Main Camera"), sample.camera);
        Match(h.Pose("Kestrel"), sample.aircraft);
        EXPECT_TRUE(h.Mesh("Beacon Fire").visible == (expected >= 361));
        shots[static_cast<std::size_t>(sample.shot)] = true;
        const auto& camera = h.Pose("Main Camera");
        const auto rig = camera.GetWorldMatrix(registry);
        const auto verifyFraming = [&](const XMMATRIX& view)
        {
            for (const auto* name : {"Kestrel", "Port Lamp", "Starboard Lamp"})
            {
                XMFLOAT3 local{};
                XMStoreFloat3(&local, XMVector3TransformCoord(XMVectorSet(0, 0, 0, 1),
                                                              h.Pose(name).GetWorldMatrix(registry) * view));
                ASSERT_TRUE(local.z > lens.nearPlane && local.z < lens.farPlane);
                const float halfHeight = local.z * std::tan(lens.fov * std::numbers::pi_v<float> / 360.f);
                // Keep both wing lights comfortably inside a 4:3 safe area.
                EXPECT_LT(std::abs(local.x), halfHeight * 4.f / 3.f * .91f);
                EXPECT_LT(std::abs(local.y), halfHeight * .91f);
            }
        };
        // Live-world rendering uses the full camera orientation. File-backed template
        // playback keeps world up fixed. Both must frame the courier and wing lights.
        verifyFraming(XMMatrixInverse(nullptr, rig));
        const auto eye = XMLoadFloat3(&camera.position);
        const auto forward = XMVector3TransformNormal(XMVectorSet(0, 0, 1, 0), rig);
        verifyFraming(XMMatrixLookAtLH(eye, XMVectorAdd(eye, forward), XMVectorSet(0, 1, 0, 0)));
    }
    EXPECT_TRUE(std::all_of(shots.begin(), shots.end(), [](bool seen) { return seen; }));
    EXPECT_FALSE(h.game.IsPlaying());
    h.Tick(.42f);
    EXPECT_EQ(h.game.GetFrame(), 575);
    EXPECT_TRUE(h.Mesh("Beacon Fire").visible);
}

TEST(Wave22Cinematic_DefaultCaptureStartsAtZeroAndRejectsBadTiming)
{
    ScopedSetting noDelay(prerollKey, nullptr);
    ScopedSetting fixed(fpsKey, "24");
    CinematicModule film;
    ASSERT_TRUE(film.OnLoad(nullptr));
    film.OnPause();
    film.OnUpdate(9.f);
    EXPECT_EQ(film.GetFrame(), 0);
    film.OnUpdate(0.f);
    EXPECT_EQ(film.GetFrame(), 1);
    film.OnResume();
    film.OnFixedUpdate(.25f);
    film.OnRender();
    EXPECT_EQ(film.GetFrame(), 1);
    for (const auto* invalid : {"0", "30", "24.5", "24fps", "-24"})
    {
        ScopedSetting bad(fpsKey, invalid);
        EXPECT_FALSE(film.OnLoad(nullptr));
    }
    ScopedSetting tooLong(prerollKey, "241");
    EXPECT_FALSE(film.OnLoad(nullptr));
}

TEST(Wave22Cinematic_ApertureClearanceAndBeaconSafetyAcrossTheRoute)
{
    // Conservative radii in metres. The airframe, spinning rotors and lights stay
    // within 2.90 m of the pivot. The radial fire crown reaches 1.048 m before scaling.
    constexpr float aircraftRadius = 3.f;
    constexpr float crownRadius = 1.10f;
    constexpr float portalDepth = 1.8f;
    for (int tick = 0; tick < 4 * Skyrail::Frames; ++tick)
    {
        const auto shot = Skyrail::At(static_cast<float>(tick) * .25f);
        const auto& ship = shot.aircraft;
        for (const auto& portal : std::array<Skyrail::Point, 4>{{{0, 7, 12}, {-2, 7, 28}, {2, 7, 44}, {0, 7, 62}}})
        {
            const float opening = portal.z == 62.f ? shot.gateHalfWidth : 6.f;
            if (std::abs(ship.posZ - portal.z) <= aircraftRadius + portalDepth)
            {
                EXPECT_LT(std::abs(ship.posX - portal.x) + aircraftRadius, opening);
                EXPECT_LT(std::abs(ship.posY - portal.y) + aircraftRadius, 5.f);
            }
            // The centre ray also crosses the aperture during the dolly moves.
            const auto& c = shot.camera;
            if ((c.posZ - portal.z) * (ship.posZ - portal.z) < 0.f)
            {
                const float t = (portal.z - c.posZ) / (ship.posZ - c.posZ);
                const float x = c.posX + t * (ship.posX - c.posX);
                const float y = c.posY + t * (ship.posY - c.posY);
                EXPECT_LT(std::abs(x - portal.x), opening);
                EXPECT_LT(std::abs(y - portal.y), 5.f);
            }
        }
        if (shot.burning)
        {
            EXPECT_GT(std::hypot(ship.posX, ship.posZ - 88.f), aircraftRadius + crownRadius * shot.flameWidth);
        }
    }
}

TEST(Wave22Cinematic_LostRigRollsBackOnlyItsOwnSession)
{
    ScopedSetting normal(fpsKey, nullptr);
    MovieHost h;
    const auto saved = h.world.CreateEntity("Unrelated prop");
    ASSERT_TRUE(h.game.OnLoad(&h.context));
    const auto wing = h.Find("Starboard Lamp");
    ASSERT_TRUE(wing != entt::null);
    h.world.DestroyEntity(wing);
    const auto replacement = h.world.CreateEntity("Reused slot");
    h.Tick(.02f);
    EXPECT_FALSE(h.game.IsPlaying());
    EXPECT_EQ(h.world.GetEntityCount(), std::size_t{2});
    EXPECT_TRUE(h.world.GetRegistry().valid(saved) && h.world.GetRegistry().valid(replacement));

    std::ifstream input(scenePath, std::ios::binary);
    std::string scene{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    input.close();
    const auto i = scene.find("Port Rotor");
    ASSERT_TRUE(i != std::string::npos);
    scene.replace(i, std::string_view("Port Rotor").size(), "Rotor missing");
    std::ofstream damaged(scenePath, std::ios::binary);
    damaged << scene;
    damaged.close();
    ASSERT_TRUE(damaged.good());
    EXPECT_FALSE(h.game.OnLoad(&h.context));
    EXPECT_EQ(h.world.GetEntityCount(), std::size_t{2});
}

TEST(Wave22Cinematic_WheelsTrackBothDecksAndCoastWithoutSkidding)
{
    ScopedSetting normal(fpsKey, nullptr);
    MovieHost h;
    ASSERT_TRUE(h.game.OnLoad(&h.context));
    const auto contact = [&](int frame, float deck)
    {
        ASSERT_TRUE(h.game.SeekFrame(frame));
        const auto& ship = h.Pose("Kestrel");
        EXPECT_NEAR(ship.position.y, deck + 1.f, .0003f);
        EXPECT_NEAR(ship.rotation.x, 0.f, .001f);
        EXPECT_NEAR(ship.rotation.z, 0.f, .001f);
        EXPECT_TRUE(h.Mesh("Runway Shadow").visible);
        const auto& shadow = h.Pose("Runway Shadow").position;
        EXPECT_NEAR(shadow.y, deck + .006f, .0003f);
        EXPECT_NEAR(shadow.x, ship.position.x, .0003f);
        EXPECT_NEAR(shadow.z, ship.position.z, .0003f);
        const float distance = ship.position.z - (frame <= 90 ? -34.8f : 138.f);
        for (const auto wheel : {"Port Wheel", "Starboard Wheel", "Tail Wheel"})
        {
            const auto& axle = h.Pose(wheel);
            const bool tail = std::string_view(wheel) == "Tail Wheel";
            const float radius = tail ? .18f : .25f;
            EXPECT_NEAR(axle.position.y - radius, deck, .0003f);
            EXPECT_NEAR(axle.position.z - ship.position.z, tail ? -1.98f : .36f, .0003f);
            const float slip =
                std::remainder(axle.rotation.x / Skyrail::Degrees - distance / radius, 2.f * std::numbers::pi_v<float>);
            EXPECT_NEAR(slip, 0.f, .001f);
        }
    };
    for (int f : {0, 24, 45, 72, 89, 90})
    {
        contact(f, 1.f);
    }
    EXPECT_NEAR(h.Pose("Kestrel").position.z, -21.6f, .0003f);
    const float spin = h.Pose("Port Wheel").rotation.x;
    ASSERT_TRUE(h.game.SeekFrame(96));
    EXPECT_GT(h.Pose("Tail Wheel").position.y - .18f, 1.07f);
    EXPECT_GT(std::abs(h.Pose("Port Wheel").rotation.x - spin), 10.f);
    ASSERT_TRUE(h.game.SeekFrame(104));
    EXPECT_TRUE(h.Mesh("Runway Shadow").visible);
    EXPECT_LT(h.Pose("Runway Shadow").position.z + 1.8f * h.Pose("Runway Shadow").scale.z, -14.f);
    ASSERT_TRUE(h.game.SeekFrame(144));
    EXPECT_FALSE(h.Mesh("Runway Shadow").visible);
    EXPECT_NEAR(h.Pose("Port Wheel").rotation.x, 0.f, .001f);
    ASSERT_TRUE(h.game.SeekFrame(480));
    EXPECT_TRUE(h.Mesh("Runway Shadow").visible);
    EXPECT_GT(h.Pose("Runway Shadow").position.z - 2.33f * h.Pose("Runway Shadow").scale.z, 125.f);
    ASSERT_TRUE(h.game.SeekFrame(492));
    EXPECT_GT(h.Pose("Starboard Wheel").position.y - .25f, 9.1f);
    contact(504, 9.f);
    EXPECT_NEAR(h.Pose("Kestrel").position.z, 138.f, .0003f);
    EXPECT_NEAR(h.Pose("Kestrel").position.x, -18.f, .0003f);
    for (int f : {505, 522, 539, 552, 575})
    {
        contact(f, 9.f);
    }
    EXPECT_NEAR(h.Pose("Kestrel").position.z, 146.4f, .0003f);
    contact(90, 1.f);
    EXPECT_NEAR(h.Pose("Port Wheel").rotation.x, spin, .001f);
}

TEST(Wave22Cinematic_PropellersStartBoostBrakeAndReturnToRest)
{
    ScopedSetting normal(fpsKey, nullptr);
    MovieHost h;
    ASSERT_TRUE(h.game.OnLoad(&h.context));
    EXPECT_FALSE(h.Mesh("Port Exhaust").visible);
    EXPECT_FALSE(h.Mesh("Starboard Exhaust").visible);
    const auto phase = [&](int f)
    {
        ASSERT_TRUE(h.game.SeekFrame(f));
        const float roll = h.Pose("Kestrel").rotation.z;
        const float port = h.Pose("Port Rotor").rotation.z - roll;
        EXPECT_NEAR(h.Pose("Starboard Rotor").rotation.z - roll, -port, .001f);
        return port;
    };
    const auto advance = [&](int f)
    {
        const float start = phase(f);
        return std::remainder(phase(f + 1) - start, 360.f);
    };
    EXPECT_NEAR(phase(0), 0.f, .001f);
    EXPECT_LT(std::abs(advance(0)), .1f);
    EXPECT_GT(advance(20), 10.f);
    EXPECT_NEAR(advance(80), 42.f, .002f);
    EXPECT_TRUE(h.Mesh("Port Exhaust").visible && h.Mesh("Starboard Exhaust").visible);
    EXPECT_NEAR(advance(299), 48.f, .002f);
    EXPECT_NEAR(advance(450), 35.72f, .5f);
    EXPECT_NEAR(advance(504), 21.f, .05f);
    EXPECT_LT(advance(550), 6.f);
    EXPECT_NEAR(advance(570), 0.f, .001f);
    EXPECT_FALSE(h.Mesh("Port Exhaust").visible || h.Mesh("Starboard Exhaust").visible);
    ASSERT_TRUE(h.game.Replay());
    EXPECT_NEAR(h.Pose("Port Rotor").rotation.z, 0.f, .001f);
    EXPECT_NEAR(h.Pose("Kestrel").position.z, -34.8f, .0003f);
}
