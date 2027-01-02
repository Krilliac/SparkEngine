// Exercise the standalone modules through their public SDK contracts, without a renderer or a writable project.
#include "TestFramework.h"
#include "../Templates/Blank3D/Source/GameModule.h"
#include "../Templates/EmptyProject/Source/GameModule.h"
#include "../Templates/FPSStarter/Source/GameModule.h"
#include "../Templates/MMOStarter/Source/GameModule.h"
#include "../Templates/MultiplayerArena/Source/GameModule.h"
#include "../Templates/PlatformerKit/Source/GameModule.h"
#include "../Templates/RPGStarter/Source/GameModule.h"
#include "../Templates/ThirdPersonStarter/Source/GameModule.h"
#include "../Templates/TopDownStarter/Source/GameModule.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <string_view>

namespace
{
    // A session owns every prop. Faults are counted across calls so a second creation
    // or tint can fail after the first prop has already been allocated.
    class Wave12Scene final : public Spark::ITemplateSceneService
    {
      public:
        struct Prop
        {
            std::string name;
            Spark::TemplateTransform pose;
            Spark::TemplateColorRgba tint{};
        };

        Spark::TemplateSceneSessionId active = Spark::InvalidTemplateSceneSession;
        Spark::TemplateTransform camera{2.0f, 2.5f, -6.0f, 15.0f, -15.0f, 0.0f, 1.0f, 1.0f, 1.0f};
        Spark::TemplateTransform drawnCamera{};
        std::map<Spark::TemplateEntityId, Prop> props;
        std::size_t opens = 0;
        std::size_t closes = 0;
        std::size_t loads = 0;
        std::size_t createCalls = 0;
        std::size_t tintCalls = 0;
        std::size_t renderCalls = 0;
        std::size_t failCreateAt = 0;
        std::size_t failTintAt = 0;
        std::size_t badCameraLoads = 0;
        bool useZeroScale = false;
        bool failNextCameraWrite = false;
        int pressedKey = 0;

        Spark::TemplateSceneSessionId OpenSession(std::string_view) override
        {
            active = static_cast<Spark::TemplateSceneSessionId>(++opens);
            return active;
        }
        bool LoadSceneFromCandidates(Spark::TemplateSceneSessionId session, const char* const*, std::size_t) override
        {
            ++loads;
            camera = {2.0f, 2.5f, -6.0f, 15.0f, -15.0f, 0.0f, 1.0f, 1.0f, 1.0f};
            if (loads <= badCameraLoads)
            {
                if (useZeroScale)
                {
                    camera.scaleX = 0.0f;
                }
                else
                {
                    camera.posX = std::numeric_limits<float>::quiet_NaN();
                }
            }
            return IsSessionActive(session);
        }
        void CloseSession(Spark::TemplateSceneSessionId session) override
        {
            if (IsSessionActive(session))
            {
                ++closes;
                props.clear();
                active = Spark::InvalidTemplateSceneSession;
            }
        }
        bool IsSessionActive(Spark::TemplateSceneSessionId session) const override
        {
            return session != Spark::InvalidTemplateSceneSession && session == active;
        }
        std::size_t GetOwnedEntityCount(Spark::TemplateSceneSessionId session) const override
        {
            return IsSessionActive(session) ? props.size() + 1u : 0u;
        }
        Spark::TemplateEntityId FindEntity(Spark::TemplateSceneSessionId session, std::string_view name) const override
        {
            if (IsSessionActive(session) && (name == "Main Camera" || name == "Preview Camera"))
            {
                return 1u;
            }
            return Spark::InvalidTemplateEntity;
        }
        bool HasTransform(Spark::TemplateSceneSessionId session, Spark::TemplateEntityId entity) const override
        {
            return IsSessionActive(session) && (entity == 1u || props.contains(entity));
        }
        bool HasCamera(Spark::TemplateSceneSessionId session, Spark::TemplateEntityId entity) const override
        {
            return IsSessionActive(session) && entity == 1u;
        }
        bool HasMeshRenderer(Spark::TemplateSceneSessionId session, Spark::TemplateEntityId entity) const override
        {
            return IsSessionActive(session) && props.contains(entity);
        }
        bool HasLight(Spark::TemplateSceneSessionId, Spark::TemplateEntityId) const override { return false; }
        bool GetTransform(Spark::TemplateSceneSessionId session, Spark::TemplateEntityId entity,
                          Spark::TemplateTransform& out) const override
        {
            if (!HasTransform(session, entity))
            {
                return false;
            }
            out = entity == 1u ? camera : props.at(entity).pose;
            return true;
        }
        bool SetTransform(Spark::TemplateSceneSessionId session, Spark::TemplateEntityId entity,
                          const Spark::TemplateTransform& pose) override
        {
            if (!HasTransform(session, entity))
            {
                return false;
            }
            if (entity == 1u)
            {
                if (failNextCameraWrite)
                {
                    failNextCameraWrite = false;
                    return false;
                }
                camera = pose;
            }
            else
            {
                props.at(entity).pose = pose;
            }
            return true;
        }
        Spark::TemplateEntityId CreateMeshProp(Spark::TemplateSceneSessionId session, std::string_view name,
                                               std::string_view, const Spark::TemplateTransform& pose) override
        {
            ++createCalls;
            if (!IsSessionActive(session) || createCalls == failCreateAt)
            {
                return Spark::InvalidTemplateEntity;
            }
            const auto id = static_cast<Spark::TemplateEntityId>(100u + createCalls);
            props.emplace(id, Prop{std::string(name), pose, {}});
            return id;
        }
        bool SetEntityColorTint(Spark::TemplateSceneSessionId session, Spark::TemplateEntityId entity,
                                const Spark::TemplateColorRgba& tint) override
        {
            ++tintCalls;
            if (!HasMeshRenderer(session, entity) || tintCalls == failTintAt)
            {
                return false;
            }
            props.at(entity).tint = tint;
            return true;
        }
        bool DestroyOwnedEntity(Spark::TemplateSceneSessionId session, Spark::TemplateEntityId entity) override
        {
            return IsSessionActive(session) && props.erase(entity) != 0u;
        }
        void RenderSession(Spark::TemplateSceneSessionId session, Spark::TemplateEntityId entity) override
        {
            if (HasCamera(session, entity))
            {
                ++renderCalls;
                drawnCamera = camera;
            }
        }

        Spark::TemplateEntityId CreateHudSprite(Spark::TemplateSceneSessionId, std::string_view, std::string_view,
                                                const Spark::TemplateSpriteUvRect&,
                                                const Spark::TemplateColorRgba&) override
        {
            return Spark::InvalidTemplateEntity;
        }
        bool PlaceHudSprite(Spark::TemplateSceneSessionId, Spark::TemplateEntityId, Spark::TemplateEntityId, float,
                            float, float, float, float) override
        {
            return false;
        }
        void ResizeViewport(Spark::TemplateSceneSessionId, int, int) override {}
        bool IsKeyDown(int) const override { return false; }
        bool HasCharacterController(Spark::TemplateSceneSessionId, Spark::TemplateEntityId) const override
        {
            return false;
        }
        bool GetCharacterMoveSpeed(Spark::TemplateSceneSessionId, Spark::TemplateEntityId, float&) const override
        {
            return false;
        }
        bool SetEntityVisible(Spark::TemplateSceneSessionId, Spark::TemplateEntityId, bool) override { return false; }
        bool SetEntityEmissive(Spark::TemplateSceneSessionId, Spark::TemplateEntityId, float) override { return false; }
        bool SetSpriteUvRect(Spark::TemplateSceneSessionId, Spark::TemplateEntityId,
                             const Spark::TemplateSpriteUvRect&) override
        {
            return false;
        }
        bool SetSpriteColor(Spark::TemplateSceneSessionId, Spark::TemplateEntityId,
                            const Spark::TemplateColorRgba&) override
        {
            return false;
        }
        bool SetSpriteMetrics(Spark::TemplateSceneSessionId, Spark::TemplateEntityId, int, int, float, int) override
        {
            return false;
        }
        std::string_view GetProjectRootUtf8(Spark::TemplateSceneSessionId) const override { return {}; }
        bool WasKeyPressed(int key) const override { return key == pressedKey; }
        bool IsMouseButtonDown(int) const override { return false; }
        bool WasMouseButtonPressed(int) const override { return false; }
        void GetMouseDelta(int& dx, int& dy) const override
        {
            dx = 0;
            dy = 0;
        }
        void SetMouseCaptured(bool) override {}
        bool IsMouseCaptured() const override { return false; }
        Spark::TemplateSceneSessionId OpenLiveWorldSession(std::string_view) override
        {
            return Spark::InvalidTemplateSceneSession;
        }
        bool SetMeshPropAsset(Spark::TemplateSceneSessionId, Spark::TemplateEntityId, std::string_view) override
        {
            return false;
        }
        Spark::TemplateEntityId CreateMainCamera(Spark::TemplateSceneSessionId, std::string_view,
                                                 const Spark::TemplateTransform&, float, float, float) override
        {
            return Spark::InvalidTemplateEntity;
        }
        bool AddBuiltinStateRule(std::string_view, std::string_view, uint8_t, Spark::BuiltinStateRuleKind) override
        {
            return false;
        }
        bool SetTimeOfDay(float) override { return false; }
        bool ConfigureSaveSystem(std::string_view, int) override { return false; }
        void StopReplayPlayback() override {}
        bool LoadLocalizationLanguage(std::string_view, std::string_view) override { return false; }
        float GetTimeOfDay() const override { return 12.0f; }
        bool SetTimeOfDayScale(float, bool) override { return false; }
        std::string_view GetCurrentWeatherName() const override { return {}; }
        bool LoadSoundCue(std::string_view, std::string_view) override { return false; }
        void UnloadSoundCue(std::string_view) override {}
        bool PlaySoundEffect(std::string_view, float, float) override { return false; }
        bool RegisterStreamingArea(uint32_t, std::string_view, const float[3], const float[3], int, const char* const*,
                                   std::size_t, const char* const*, std::size_t, const char* const*,
                                   std::size_t) override
        {
            return false;
        }
        void UnregisterStreamingArea(uint32_t) override {}
        void UpdateStreamingFocus(float, float, float, float) override {}
        void SetOriginRebasing(bool, float) override {}
    };

    class Wave12Context final : public Spark::IEngineContext
    {
      public:
        Wave12Scene scene;
        GraphicsEngine* GetGraphics() override { return nullptr; }
        const GraphicsEngine* GetGraphics() const override { return nullptr; }
        InputManager* GetInput() override { return nullptr; }
        const InputManager* GetInput() const override { return nullptr; }
        Timer* GetTimer() override { return nullptr; }
        const Timer* GetTimer() const override { return nullptr; }
        Spark::EventBus* GetEventBus() override { return nullptr; }
        const Spark::EventBus* GetEventBus() const override { return nullptr; }
        AudioEngine* GetAudio() override { return nullptr; }
        const AudioEngine* GetAudio() const override { return nullptr; }
        PhysicsSystem* GetPhysics() override { return nullptr; }
        const PhysicsSystem* GetPhysics() const override { return nullptr; }
        uint32_t GetEngineVersion() const override { return 0u; }
        uint32_t GetSDKVersion() const override { return 17u; }
        Spark::ITemplateSceneService* GetTemplateSceneService() override { return &scene; }
    };

    void Wave12ExpectPose(const Spark::TemplateTransform& actual, const Spark::TemplateTransform& expected)
    {
        const std::array a{actual.posX, actual.posY,   actual.posZ,   actual.rotX,  actual.rotY,
                           actual.rotZ, actual.scaleX, actual.scaleY, actual.scaleZ};
        const std::array b{expected.posX, expected.posY,   expected.posZ,   expected.rotX,  expected.rotY,
                           expected.rotZ, expected.scaleX, expected.scaleY, expected.scaleZ};
        for (std::size_t i = 0; i < a.size(); ++i)
        {
            EXPECT_NEAR(a[i], b[i], 0.00001f);
        }
    }
} // namespace

TEST(Wave12TemplatesPolish_ServiceSelectedPairAndLightingTint)
{
    Wave12Context context;
    Blank3DModule module;
    ASSERT_TRUE(module.OnLoad(&context));
    ASSERT_TRUE(module.SelectShowcaseView(2u));
    ASSERT_EQ(context.scene.props.size(), 2u);
    const auto& stage = Blank3DModule::GetShowcase();
    std::size_t index = 0;
    for (const auto& [id, prop] : context.scene.props)
    {
        (void)id;
        const auto& expected = stage.zones[1].props[index++];
        EXPECT_EQ(prop.name, std::string(expected.name));
        Wave12ExpectPose(prop.pose, expected.pose);
        EXPECT_NEAR(prop.tint.r, std::clamp(expected.tint.r * stage.keyColor.x * stage.keyIntensity, 0.0f, 1.0f),
                    0.00001f);
        EXPECT_NEAR(prop.tint.g, std::clamp(expected.tint.g * stage.keyColor.y * stage.keyIntensity, 0.0f, 1.0f),
                    0.00001f);
        EXPECT_NEAR(prop.tint.b, std::clamp(expected.tint.b * stage.keyColor.z * stage.keyIntensity, 0.0f, 1.0f),
                    0.00001f);
        EXPECT_EQ(prop.tint.a, expected.tint.a);
    }
    module.OnUpdate(0.125f);
    ASSERT_TRUE(module.SelectShowcaseView(2u));
    EXPECT_EQ(context.scene.createCalls, 2u);
    EXPECT_EQ(module.GetShowcaseSeconds(), 0.125f);
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_ServiceSwitchReplacesPropsAndGameplayClears)
{
    Wave12Context context;
    Blank3DModule module;
    ASSERT_TRUE(module.OnLoad(&context));
    ASSERT_TRUE(module.SelectShowcaseView(1u));
    ASSERT_EQ(context.scene.props.size(), 2u);
    const auto firstId = context.scene.props.begin()->first;
    ASSERT_TRUE(module.SelectShowcaseView(3u));
    EXPECT_EQ(context.scene.props.size(), 2u);
    EXPECT_FALSE(context.scene.props.contains(firstId));
    EXPECT_EQ(context.scene.createCalls, 4u);
    ASSERT_TRUE(module.SelectShowcaseView(0u));
    EXPECT_TRUE(context.scene.props.empty());
    EXPECT_TRUE(module.GetShowcaseView() == nullptr);
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_ServiceCreationFailurePreservesViewAndAllowsRetry)
{
    Wave12Context context;
    Blank3DModule module;
    ASSERT_TRUE(module.OnLoad(&context));
    ASSERT_TRUE(module.SelectShowcaseView(1u));
    module.OnUpdate(0.125f);
    ASSERT_EQ(context.scene.props.size(), 2u);
    const auto priorId = context.scene.props.begin()->first;
    context.scene.failCreateAt = context.scene.createCalls + 2u;
    EXPECT_FALSE(module.SelectShowcaseView(2u));
    EXPECT_TRUE(module.GetShowcaseView() == &Blank3DModule::GetShowcase().zones[0]);
    EXPECT_EQ(module.GetShowcaseSeconds(), 0.125f);
    EXPECT_EQ(context.scene.props.size(), 2u);
    EXPECT_TRUE(context.scene.props.contains(priorId));
    ASSERT_TRUE(module.SelectShowcaseView(2u));
    EXPECT_FALSE(context.scene.props.contains(priorId));
    EXPECT_EQ(context.scene.props.size(), 2u);
    EXPECT_EQ(module.GetShowcaseSeconds(), 0.0f);
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_ServiceTintFailureRollsBackBothNewProps)
{
    Wave12Context context;
    Blank3DModule module;
    ASSERT_TRUE(module.OnLoad(&context));
    ASSERT_TRUE(module.SelectShowcaseView(1u));
    module.OnUpdate(0.125f);
    ASSERT_EQ(context.scene.props.size(), 2u);
    const auto priorId = context.scene.props.begin()->first;
    context.scene.failTintAt = context.scene.tintCalls + 2u;
    EXPECT_FALSE(module.SelectShowcaseView(3u));
    EXPECT_TRUE(module.GetShowcaseView() == &Blank3DModule::GetShowcase().zones[0]);
    EXPECT_EQ(module.GetShowcaseSeconds(), 0.125f);
    EXPECT_EQ(context.scene.props.size(), 2u);
    EXPECT_TRUE(context.scene.props.contains(priorId));
    ASSERT_TRUE(module.SelectShowcaseView(3u));
    EXPECT_EQ(context.scene.props.size(), 2u);
    EXPECT_FALSE(context.scene.props.contains(priorId));
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_ServiceRenderBorrowsCameraAndRestoresEveryComponent)
{
    Wave12Context context;
    Blank3DModule module;
    ASSERT_TRUE(module.OnLoad(&context));
    ASSERT_TRUE(module.SelectShowcaseView(1u));
    module.OnUpdate(0.125f);
    const auto before = context.scene.camera;
    const auto expected = module.GetShowcaseCamera();
    ASSERT_TRUE(expected.has_value());
    const auto summary = module.FormatHudSummary();
    module.OnRender();
    EXPECT_EQ(context.scene.renderCalls, 1u);
    Wave12ExpectPose(context.scene.drawnCamera, *expected);
    Wave12ExpectPose(context.scene.camera, before);
    EXPECT_EQ(module.GetShowcaseSeconds(), 0.125f);
    EXPECT_EQ(module.FormatHudSummary(), summary);
    context.scene.failNextCameraWrite = true;
    module.OnRender();
    Wave12ExpectPose(context.scene.drawnCamera, before);
    Wave12ExpectPose(context.scene.camera, before);
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_ServiceInvalidCameraFallsBackAndClosesRejectedSession)
{
    Wave12Context context;
    context.scene.badCameraLoads = 1u;
    Blank3DModule module;
    ASSERT_TRUE(module.OnLoad(&context));
    EXPECT_EQ(context.scene.loads, 2u);
    EXPECT_EQ(context.scene.closes, 1u);
    EXPECT_TRUE(std::isfinite(module.GetCameraState().x));
    module.OnUnload();
    EXPECT_EQ(context.scene.closes, 2u);
}

TEST(Wave12TemplatesPolish_ServiceInvalidCameraFailureCanReloadCleanly)
{
    Wave12Context context;
    context.scene.badCameraLoads = 2u;
    context.scene.useZeroScale = true;
    Blank3DModule module;
    EXPECT_FALSE(module.OnLoad(&context));
    EXPECT_EQ(context.scene.closes, 2u);
    EXPECT_EQ(context.scene.active, Spark::InvalidTemplateSceneSession);
    EXPECT_TRUE(module.GetShowcaseView() == nullptr);
    ASSERT_TRUE(module.OnLoad(&context));
    ASSERT_TRUE(module.SelectShowcaseView(3u));
    EXPECT_EQ(context.scene.props.size(), 2u);
    module.OnUnload();
    EXPECT_TRUE(context.scene.props.empty());
}

TEST(Wave12TemplatesPolish_ServiceCycleCanExitWhenNextSetFails)
{
    Wave12Context context;
    Blank3DModule module;
    ASSERT_TRUE(module.OnLoad(&context));
    context.scene.pressedKey = 0x71; // F2
    module.OnUpdate(0.125f);
    ASSERT_TRUE(module.GetShowcaseView() == &Blank3DModule::GetShowcase().zones.front());
    EXPECT_EQ(module.GetFrameCount(), 0u);
    context.scene.failCreateAt = context.scene.createCalls + 1;
    module.OnUpdate(0.125f);
    EXPECT_TRUE(module.GetShowcaseView() == nullptr);
    EXPECT_TRUE(context.scene.props.empty());
    EXPECT_EQ(module.GetFrameCount(), 1u);
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_ServicePreviewStepAndPauseAreIndependentOfHost)
{
    Wave12Context context;
    EmptyProjectModule module;
    ASSERT_TRUE(module.OnLoad(&context));
    context.scene.pressedKey = 'P';
    module.OnUpdate(0.25f);
    EXPECT_TRUE(module.IsPaused());
    EXPECT_EQ(module.GetUpdateCount(), 0u);
    context.scene.pressedKey = 0x72; // F3
    module.OnUpdate(0.25f);
    EXPECT_EQ(module.GetUpdateCount(), 1u);
    EXPECT_NEAR(module.GetElapsedSeconds(), 1.0f / 60.0f, 0.00001f);
    module.OnPause();
    context.scene.pressedKey = 'P';
    module.OnUpdate(0.25f);
    module.OnResume();
    EXPECT_TRUE(module.IsPaused());
    module.OnUpdate(0.25f);
    EXPECT_FALSE(module.IsPaused());
    EXPECT_EQ(module.GetUpdateCount(), 2u);
    module.OnUpdate(0.25f);
    EXPECT_TRUE(module.IsPaused());
    ASSERT_TRUE(module.OnLoad(&context));
    EXPECT_FALSE(module.IsPaused());
    EXPECT_EQ(module.GetUpdateCount(), 0u);
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_ServiceRepeatedLoadRetiresSessionAndTransientState)
{
    Wave12Context context;
    Blank3DModule module;
    ASSERT_TRUE(module.OnLoad(&context));
    const auto initial = module.FormatHudSummary();
    ASSERT_TRUE(module.SelectShowcaseView(2u));
    module.OnUpdate(0.25f);
    module.ToggleControlsLegend();
    const auto session = context.scene.active;
    ASSERT_TRUE(module.OnLoad(&context));
    EXPECT_NE(context.scene.active, session);
    EXPECT_EQ(context.scene.closes, 1u);
    EXPECT_TRUE(context.scene.props.empty());
    EXPECT_TRUE(module.GetShowcaseView() == nullptr);
    EXPECT_EQ(module.GetShowcaseSeconds(), 0.0f);
    EXPECT_TRUE(module.IsControlsLegendVisible());
    EXPECT_EQ(module.FormatHudSummary(), initial);
    module.OnUnload();
    module.OnUnload();
    EXPECT_EQ(context.scene.closes, 2u);
}

namespace
{
    using FloatLimits = std::numeric_limits<float>;

    template <class Module> void CheckCameraPresets()
    {
        for (const auto& zone : Module::GetShowcase().zones)
        {
            ASSERT_TRUE(Module::IsValidShowcaseZone(zone));
            auto bad = zone;
            bad.camera.posY = FloatLimits::infinity();
            EXPECT_FALSE(Module::IsValidShowcaseZone(bad));
            bad = zone;
            bad.camera.rotZ = FloatLimits::quiet_NaN();
            EXPECT_FALSE(Module::IsValidShowcaseZone(bad));
            bad = zone;
            bad.camera.scaleX = 0.0f;
            EXPECT_FALSE(Module::IsValidShowcaseZone(bad));
            bad = zone;
            bad.camera.rotX = -91.0f;
            EXPECT_FALSE(Module::IsValidShowcaseZone(bad));
            bad = zone;
            bad.camera.rotY += 180.0f;
            EXPECT_FALSE(Module::IsValidShowcaseZone(bad));
            bad = zone;
            bad.props.front().pose = zone.camera;
            EXPECT_FALSE(Module::IsValidShowcaseZone(bad));
            // Initially centered, but the dolly to the distant subject would pass the plinth.
            bad = zone;
            bad.camera = {0, 0, 0, 0, 0, 0, 1, 1, 1};
            bad.props.front().pose = {0, 0, 1, 0, 0, 0, 1, 1, 1};
            bad.props.back().pose = {0, 0, 25, 0, 0, 0, 1, 1, 1};
            EXPECT_FALSE(Module::IsValidShowcaseZone(bad));
            bad.props.front().pose.posZ = 3.0f;
            EXPECT_TRUE(Module::IsValidShowcaseZone(bad));
            bad = zone;
            bad.props.back().pose.scaleZ = -1.0f;
            EXPECT_FALSE(Module::IsValidShowcaseZone(bad));
            bad = zone;
            bad.props.front().tint.g = FloatLimits::quiet_NaN();
            EXPECT_FALSE(Module::IsValidShowcaseZone(bad));
        }
    }

    template <class Module> void CheckLightingPresets()
    {
        const auto& original = Module::GetShowcase();
        ASSERT_TRUE(Module::IsValidShowcaseLighting(original));
        auto stage = original;
        stage.hour = 0.0f;
        stage.keyIntensity = 4.0f;
        stage.keyColor = {1.0f, 0.0f, 0.0f};
        EXPECT_TRUE(Module::IsValidShowcaseLighting(stage));
        for (float invalid : {-1.0f, 24.0f, FloatLimits::quiet_NaN(), FloatLimits::infinity()})
        {
            stage = original;
            stage.hour = invalid;
            EXPECT_FALSE(Module::IsValidShowcaseLighting(stage));
            stage = original;
            stage.keyColor.y = invalid;
            EXPECT_FALSE(Module::IsValidShowcaseLighting(stage));
            stage = original;
            stage.keyIntensity = invalid;
            EXPECT_FALSE(Module::IsValidShowcaseLighting(stage));
        }
        stage = original;
        stage.keyIntensity = 0.0f;
        EXPECT_FALSE(Module::IsValidShowcaseLighting(stage));
        stage = original;
        stage.keyColor = {0.0f, 0.0f, 0.0f};
        EXPECT_FALSE(Module::IsValidShowcaseLighting(stage));
        stage = original;
        stage.weather = static_cast<Spark::WeatherPreset>(6u);
        EXPECT_FALSE(Module::IsValidShowcaseLighting(stage));
        stage = original;
        stage.sky = {};
        EXPECT_FALSE(Module::IsValidShowcaseLighting(stage));
    }

    template <class Module> void CheckTourAndReload()
    {
        Module module;
        ASSERT_TRUE(module.OnLoad(nullptr));
        EXPECT_EQ(module.GetModuleInfo().sdkVersion, 17u);
        EXPECT_FALSE(module.SupportsHotReload());
        const auto initial = module.FormatHudSummary();
        ASSERT_FALSE(initial.empty());
        EXPECT_FALSE(module.GetShowcaseCamera().has_value());
        const auto& zones = Module::GetShowcase().zones;
        for (std::size_t index : {3u, 1u, 2u})
        {
            ASSERT_TRUE(module.SelectShowcaseView(index));
            const auto& zone = zones[index - 1];
            ASSERT_TRUE(module.GetShowcaseView() == &zone);
            EXPECT_EQ(module.GetShowcaseSeconds(), 0.0f);
            const auto start = module.GetShowcaseCamera();
            ASSERT_TRUE(start.has_value());
            Wave12ExpectPose(*start, zone.camera);
            const auto hud = module.FormatHudSummary();
            EXPECT_TRUE(hud.find(zone.name) != std::string::npos);
            module.OnUpdate(FloatLimits::max());
            for (float dt : {-1.0f, 0.0f, FloatLimits::infinity(), FloatLimits::quiet_NaN()})
            {
                module.OnUpdate(dt);
            }
            EXPECT_FALSE(module.SelectShowcaseView(zones.size() + 1));
            EXPECT_FALSE(module.SelectShowcaseView(std::numeric_limits<std::size_t>::max()));
            ASSERT_TRUE(module.SelectShowcaseView(index));
            EXPECT_EQ(module.GetShowcaseSeconds(), 0.25f);
            EXPECT_TRUE(module.GetShowcaseView() == &zone);
            for (int tick = 0; tick < 3; ++tick)
            {
                module.OnUpdate(0.25f);
            }
            // At one second the ease is halfway through the eight-percent move.
            const auto halfway = module.GetShowcaseCamera();
            ASSERT_TRUE(halfway.has_value());
            const auto& target = zone.props.back().pose;
            EXPECT_NEAR(halfway->posZ, zone.camera.posZ + (target.posZ - zone.camera.posZ) * 0.04f, 0.00001f);
            for (int tick = 0; tick < 4; ++tick)
            {
                module.OnUpdate(0.25f);
            }
            const auto end = module.GetShowcaseCamera();
            ASSERT_TRUE(end.has_value());
            EXPECT_NEAR(end->posY, zone.camera.posY + (target.posY - zone.camera.posY) * 0.08f, 0.00001f);
            auto settled = zone;
            settled.camera = *end;
            EXPECT_TRUE(Module::IsValidShowcaseZone(settled));
            module.OnUpdate(0.25f);
            module.OnRender();
            const auto held = module.GetShowcaseCamera();
            ASSERT_TRUE(held.has_value());
            Wave12ExpectPose(*held, *end);
            EXPECT_EQ(module.FormatHudSummary(), hud);
            EXPECT_EQ(module.FormatHudSummary(), hud);
        }
        ASSERT_TRUE(module.SelectShowcaseView(0));
        EXPECT_EQ(module.FormatHudSummary(), initial);
        module.ToggleControlsLegend();
        module.CycleShowcaseView();
        module.OnUpdate(0.125f);
        ASSERT_TRUE(module.OnLoad(nullptr));
        EXPECT_TRUE(module.IsControlsLegendVisible());
        EXPECT_TRUE(module.GetShowcaseView() == nullptr);
        EXPECT_FALSE(module.GetShowcaseCamera().has_value());
        EXPECT_EQ(module.GetShowcaseSeconds(), 0.0f);
        EXPECT_EQ(module.FormatHudSummary(), initial);
        module.OnUnload();
        module.OnUnload();
        EXPECT_EQ(module.FormatHudSummary(), initial);
    }
} // namespace

TEST(Wave12TemplatesPolish_Blank3DCameraPresets)
{
    CheckCameraPresets<Blank3DModule>();
}

TEST(Wave12TemplatesPolish_Blank3DLightingPresets)
{
    CheckLightingPresets<Blank3DModule>();
}

TEST(Wave12TemplatesPolish_Blank3DTourAndReload)
{
    CheckTourAndReload<Blank3DModule>();
}

TEST(Wave12TemplatesPolish_EmptyProjectCameraPresets)
{
    CheckCameraPresets<EmptyProjectModule>();
}

TEST(Wave12TemplatesPolish_EmptyProjectLightingPresets)
{
    CheckLightingPresets<EmptyProjectModule>();
}

TEST(Wave12TemplatesPolish_EmptyProjectTourAndReload)
{
    CheckTourAndReload<EmptyProjectModule>();
}

TEST(Wave12TemplatesPolish_FPSStarterCameraPresets)
{
    CheckCameraPresets<FPSStarterModule>();
}

TEST(Wave12TemplatesPolish_FPSStarterLightingPresets)
{
    CheckLightingPresets<FPSStarterModule>();
}

TEST(Wave12TemplatesPolish_FPSStarterTourAndReload)
{
    CheckTourAndReload<FPSStarterModule>();
}

TEST(Wave12TemplatesPolish_MMOStarterCameraPresets)
{
    CheckCameraPresets<MMOStarterModule>();
}

TEST(Wave12TemplatesPolish_MMOStarterLightingPresets)
{
    CheckLightingPresets<MMOStarterModule>();
}

TEST(Wave12TemplatesPolish_MMOStarterTourAndReload)
{
    CheckTourAndReload<MMOStarterModule>();
}

TEST(Wave12TemplatesPolish_MultiplayerArenaCameraPresets)
{
    CheckCameraPresets<MultiplayerArenaModule>();
}

TEST(Wave12TemplatesPolish_MultiplayerArenaLightingPresets)
{
    CheckLightingPresets<MultiplayerArenaModule>();
}

TEST(Wave12TemplatesPolish_MultiplayerArenaTourAndReload)
{
    CheckTourAndReload<MultiplayerArenaModule>();
}

TEST(Wave12TemplatesPolish_PlatformerKitCameraPresets)
{
    CheckCameraPresets<PlatformerKitModule>();
}

TEST(Wave12TemplatesPolish_PlatformerKitLightingPresets)
{
    CheckLightingPresets<PlatformerKitModule>();
}

TEST(Wave12TemplatesPolish_PlatformerKitTourAndReload)
{
    CheckTourAndReload<PlatformerKitModule>();
}

TEST(Wave12TemplatesPolish_RPGStarterCameraPresets)
{
    CheckCameraPresets<RPGStarterModule>();
}

TEST(Wave12TemplatesPolish_RPGStarterLightingPresets)
{
    CheckLightingPresets<RPGStarterModule>();
}

TEST(Wave12TemplatesPolish_RPGStarterTourAndReload)
{
    CheckTourAndReload<RPGStarterModule>();
}

TEST(Wave12TemplatesPolish_ThirdPersonStarterCameraPresets)
{
    CheckCameraPresets<ThirdPersonStarterModule>();
}

TEST(Wave12TemplatesPolish_ThirdPersonStarterLightingPresets)
{
    CheckLightingPresets<ThirdPersonStarterModule>();
}

TEST(Wave12TemplatesPolish_ThirdPersonStarterTourAndReload)
{
    CheckTourAndReload<ThirdPersonStarterModule>();
}

TEST(Wave12TemplatesPolish_TopDownStarterCameraPresets)
{
    CheckCameraPresets<TopDownStarterModule>();
}

TEST(Wave12TemplatesPolish_TopDownStarterLightingPresets)
{
    CheckLightingPresets<TopDownStarterModule>();
}

TEST(Wave12TemplatesPolish_TopDownStarterTourAndReload)
{
    CheckTourAndReload<TopDownStarterModule>();
}

TEST(Wave12TemplatesPolish_BlankBookmarkIsAtomic)
{
    Blank3DModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    const auto spawn = module.GetCameraState();
    const Blank3DCameraState bookmark{12.0f, 7.0f, 3.0f, 450.0f, -22.0f, 8.0f};
    ASSERT_TRUE(module.TrySetCameraState(bookmark));
    EXPECT_EQ(module.GetCameraState().yawDegrees, 90.0f);
    auto bad = bookmark;
    bad.x = -5.0f;
    bad.moveSpeed = FloatLimits::quiet_NaN();
    EXPECT_FALSE(module.TrySetCameraState(bad));
    bad.moveSpeed = 5.0f;
    bad.pitchDegrees = 90.0f;
    EXPECT_FALSE(module.TrySetCameraState(bad));
    EXPECT_EQ(module.GetCameraState().x, bookmark.x);
    EXPECT_EQ(module.GetCameraState().moveSpeed, bookmark.moveSpeed);
    module.ResetCamera();
    EXPECT_EQ(module.GetCameraState().x, spawn.x);
    EXPECT_EQ(module.GetCameraState().yawDegrees, spawn.yawDegrees);
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_BlankExtremeInputAndClockReset)
{
    Blank3DModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    const auto start = module.GetCameraState();
    module.Move(1.0f, 1.0f, FloatLimits::max(), 1.0f);
    EXPECT_EQ(module.GetCameraState().x, start.x);
    EXPECT_EQ(module.GetCameraState().y, start.y);
    module.Look(FloatLimits::max(), 0.0f);
    module.Look(FloatLimits::max(), 0.0f);
    EXPECT_TRUE(std::abs(module.GetCameraState().yawDegrees) <= 180.0f);
    module.OnUpdate(0.125f);
    EXPECT_EQ(module.GetEstimatedFps(), 8.0f);
    module.OnUnload();
    EXPECT_EQ(module.GetFrameCount(), 0u);
    EXPECT_EQ(module.GetEstimatedFps(), 0.0f);
    EXPECT_EQ(module.GetElapsedSeconds(), 0.0f);
}

TEST(Wave12TemplatesPolish_EmptySingleStepKeepsPause)
{
    EmptyProjectModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_FALSE(module.StepPreview());
    module.OnPause();
    module.OnUpdate(0.25f);
    EXPECT_EQ(module.GetUpdateCount(), 0u);
    ASSERT_TRUE(module.StepPreview());
    ASSERT_TRUE(module.StepPreview());
    EXPECT_TRUE(module.IsPaused());
    EXPECT_NEAR(module.GetEstimatedFps(), 60.0f, 0.001f);
    EXPECT_NEAR(module.GetElapsedSeconds(), 2.0f / 60.0f, 0.00001f);
    module.OnResume();
    EXPECT_FALSE(module.StepPreview());
    EXPECT_EQ(module.GetUpdateCount(), 2u);
    module.OnUnload();
    EXPECT_EQ(module.GetUpdateCount(), 0u);
    EXPECT_EQ(module.GetEstimatedFps(), 0.0f);
}

TEST(Wave12TemplatesPolish_EmptyStepOnlyAdvancesSelectedShot)
{
    EmptyProjectModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    module.OnUpdate(0.125f);
    ASSERT_TRUE(module.SelectShowcaseView(2));
    module.OnPause();
    ASSERT_TRUE(module.StepPreview());
    module.OnUpdate(0.25f);
    EXPECT_NEAR(module.GetShowcaseSeconds(), 1.0f / 60.0f, 0.00001f);
    EXPECT_EQ(module.GetUpdateCount(), 1u);
    EXPECT_EQ(module.GetElapsedSeconds(), 0.125f);
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_FALSE(module.IsPaused());
    EXPECT_EQ(module.GetShowcaseSeconds(), 0.0f);
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_FpsReadinessTracksCooldownAndReload)
{
    FPSStarterModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_TRUE(module.CanFire());
    EXPECT_FALSE(module.CanReload());
    ASSERT_TRUE(module.TryFire(false));
    EXPECT_FALSE(module.CanFire());
    EXPECT_TRUE(module.CanReload());
    module.OnUpdate(0.25f);
    EXPECT_TRUE(module.CanFire());
    ASSERT_TRUE(module.BeginReload());
    EXPECT_FALSE(module.CanFire());
    EXPECT_FALSE(module.CanReload());
    module.OnUpdate(1.0f);
    EXPECT_TRUE(module.CanFire());
    EXPECT_FALSE(module.CanReload());
    EXPECT_EQ(module.GetWeaponState().reserve, 23u);
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_FpsTourFreezesReloadAndDeathResets)
{
    FPSStarterModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    ASSERT_TRUE(module.TryFire());
    ASSERT_TRUE(module.BeginReload());
    const float remaining = module.GetReloadRemaining();
    ASSERT_TRUE(module.SelectShowcaseView(3));
    module.OnUpdate(5.0f);
    EXPECT_EQ(module.GetReloadRemaining(), remaining);
    EXPECT_EQ(module.GetWeaponState().magazine, 7u);
    ASSERT_TRUE(module.SelectShowcaseView(0));
    module.DamagePlayer(100.0f);
    EXPECT_FALSE(module.CanFire());
    EXPECT_FALSE(module.CanReload());
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_TRUE(module.CanFire());
    EXPECT_EQ(module.GetReloadRemaining(), 0.0f);
    EXPECT_EQ(module.GetRespawnRemaining(), 0.0f);
    EXPECT_EQ(module.GetWeaponState().magazine, 8u);
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_MmoCaptureSaturatesAtDeadline)
{
    MMOStarterModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_FALSE(module.AdvanceCapture(1.0f));
    ASSERT_TRUE(module.StartLocalSession());
    ASSERT_TRUE(module.CreateCharacter("Kia"));
    ASSERT_TRUE(module.SelectFaction(MMOStarterFaction::Azure));
    EXPECT_EQ(module.GetCaptureSecondsRemaining(), 5.0f);
    ASSERT_TRUE(module.AdvanceCapture(1.25f));
    EXPECT_EQ(module.GetCaptureSecondsRemaining(), 3.75f);
    EXPECT_FALSE(module.AdvanceCapture(FloatLimits::infinity()));
    EXPECT_EQ(module.GetState().captureProgress, 25.0f);
    EXPECT_FALSE(module.GetState().objectiveCaptured);
    ASSERT_TRUE(module.AdvanceCapture(FloatLimits::max()));
    EXPECT_EQ(module.GetState().captureProgress, 100.0f);
    EXPECT_TRUE(module.GetState().objectiveCaptured);
    EXPECT_EQ(module.GetCaptureSecondsRemaining(), 0.0f);
    EXPECT_FALSE(module.AdvanceCapture(0.1f));
    module.ResetSession();
    EXPECT_EQ(module.GetCaptureSecondsRemaining(), 5.0f);
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_MmoBoundedChatAndExtremeScroll)
{
    MMOStarterModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    ASSERT_TRUE(module.StartLocalSession());
    ASSERT_TRUE(module.CreateCharacter("Kia"));
    for (int i = 0; i < 10; ++i)
    {
        ASSERT_TRUE(module.SubmitChat(std::to_string(i)));
    }
    ASSERT_EQ(module.GetVisibleChat().size(), 4u);
    EXPECT_EQ(module.GetVisibleChat().front(), std::string("Kia: 6"));
    module.ScrollChat(2);
    module.ScrollChat(std::numeric_limits<int>::max());
    ASSERT_EQ(module.GetVisibleChat().size(), 4u);
    EXPECT_EQ(module.GetVisibleChat().front(), std::string("Kia: 2"));
    module.ScrollChat(std::numeric_limits<int>::min());
    ASSERT_EQ(module.GetVisibleChat().size(), 4u);
    EXPECT_EQ(module.GetVisibleChat().back(), std::string("Kia: 9"));
    module.ScrollChat(3);
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_TRUE(module.GetVisibleChat().empty());
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_ArenaRequiresBothTeamsAndAllReady)
{
    MultiplayerArenaModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    ASSERT_TRUE(module.AddPlayer(1u, "A", static_cast<uint8_t>(ArenaTeam::Cyan)));
    ASSERT_TRUE(module.AddPlayer(2u, "B", static_cast<uint8_t>(ArenaTeam::Cyan)));
    ASSERT_TRUE(module.SetReady(1u, true));
    ASSERT_TRUE(module.SetReady(2u, true));
    EXPECT_FALSE(module.IsLobbyReady());
    ASSERT_TRUE(module.AddPlayer(3u, "C", static_cast<uint8_t>(ArenaTeam::Magenta)));
    EXPECT_FALSE(module.IsLobbyReady());
    ASSERT_TRUE(module.SetReady(3u, true));
    EXPECT_TRUE(module.IsLobbyReady());
    module.OnUpdate(0.1f);
    EXPECT_FALSE(module.IsLobbyReady());
    EXPECT_TRUE(module.GetMatchState().phase == MatchPhase::Countdown);
    module.RestartMatch();
    EXPECT_FALSE(module.IsLobbyReady());
    EXPECT_EQ(module.GetPlayers().size(), 3u);
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_ArenaTourPreservesCountdownAndMatchClock)
{
    MultiplayerArenaModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    ASSERT_TRUE(module.AddPlayer(1u, "A", static_cast<uint8_t>(ArenaTeam::Cyan)));
    ASSERT_TRUE(module.AddPlayer(2u, "B", static_cast<uint8_t>(ArenaTeam::Magenta)));
    ASSERT_TRUE(module.SetReady(1u, true));
    ASSERT_TRUE(module.SetReady(2u, true));
    module.OnUpdate(0.1f);
    module.OnUpdate(2.0f);
    EXPECT_EQ(module.GetPhaseSecondsRemaining(), 3.0f);
    ASSERT_TRUE(module.SelectShowcaseView(1));
    module.OnUpdate(10.0f);
    EXPECT_EQ(module.GetPhaseSecondsRemaining(), 3.0f);
    ASSERT_TRUE(module.SelectShowcaseView(0));
    module.OnUpdate(3.0f);
    EXPECT_TRUE(module.GetMatchState().phase == MatchPhase::InProgress);
    module.OnUpdate(2.5f);
    EXPECT_EQ(module.GetPhaseSecondsRemaining(), 297.5f);
    ASSERT_TRUE(module.RecordElimination(1u, 2u));
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_EQ(module.GetMatchState().teamCyanScore, 0u);
    EXPECT_TRUE(module.GetPlayers().empty());
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_PlatformerJumpBudgetAndCheckpoint)
{
    PlatformerKitModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_EQ(module.GetJumpsRemaining(), 2u);
    ASSERT_TRUE(module.Jump());
    EXPECT_EQ(module.GetJumpsRemaining(), 1u);
    ASSERT_TRUE(module.Jump());
    EXPECT_EQ(module.GetJumpsRemaining(), 0u);
    EXPECT_FALSE(module.Jump());
    module.ActivateCheckpoint(5.0f, 1.0f);
    module.HitHazard();
    EXPECT_EQ(module.GetState().x, 5.0f);
    EXPECT_EQ(module.GetJumpsRemaining(), 2u);
    module.HitHazard();
    module.HitHazard();
    EXPECT_EQ(module.GetJumpsRemaining(), 0u);
    EXPECT_FALSE(module.Jump());
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_EQ(module.GetJumpsRemaining(), 2u);
    EXPECT_FALSE(module.GetState().checkpointActive);
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_PlatformerCoinGateAndRestart)
{
    PlatformerKitModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_EQ(module.GetCoinsRemaining(), 3u);
    ASSERT_TRUE(module.CollectCoin(2));
    EXPECT_FALSE(module.CollectCoin(2));
    EXPECT_FALSE(module.CollectCoin(3));
    EXPECT_EQ(module.GetCoinsRemaining(), 2u);
    EXPECT_FALSE(module.ReachFinish());
    ASSERT_TRUE(module.CollectCoin(1));
    ASSERT_TRUE(module.CollectCoin(0));
    EXPECT_EQ(module.GetCoinsRemaining(), 0u);
    ASSERT_TRUE(module.ReachFinish());
    EXPECT_EQ(module.GetJumpsRemaining(), 0u);
    module.RestartLevel();
    EXPECT_EQ(module.GetCoinsRemaining(), 3u);
    EXPECT_EQ(module.GetJumpsRemaining(), 2u);
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_RpgQuestActionsSurviveRespawn)
{
    RPGStarterModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_FALSE(module.CanPickUpRelic());
    module.TalkToElder();
    module.CloseDialogue();
    EXPECT_TRUE(module.CanPickUpRelic());
    ASSERT_TRUE(module.PickUpRelic());
    EXPECT_FALSE(module.CanPickUpRelic());
    EXPECT_TRUE(module.CanAttackWarden());
    module.DamageHero(100.0f);
    EXPECT_FALSE(module.CanAttackWarden());
    ASSERT_TRUE(module.RespawnHero());
    EXPECT_TRUE(module.CanAttackWarden());
    for (int i = 0; i < 3; ++i)
    {
        ASSERT_TRUE(module.AttackWarden());
    }
    EXPECT_FALSE(module.CanAttackWarden());
    EXPECT_FALSE(module.CanClaimReward());
    module.TalkToElder();
    EXPECT_TRUE(module.CanClaimReward());
    ASSERT_TRUE(module.ClaimReward());
    EXPECT_FALSE(module.CanClaimReward());
    EXPECT_FALSE(module.ClaimReward());
    EXPECT_EQ(module.GetState().gold, 50u);
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_RpgMemorySlotRestoresActionsAndExpiresOnReload)
{
    RPGStarterModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    module.TalkToElder();
    module.CloseDialogue();
    EXPECT_FALSE(module.SaveToSlot());
    EXPECT_TRUE(module.HasSave());
    EXPECT_FALSE(module.HasDiskSave());
    ASSERT_TRUE(module.PickUpRelic());
    ASSERT_TRUE(module.LoadFromSlot());
    EXPECT_TRUE(module.CanPickUpRelic());
    EXPECT_FALSE(module.CanAttackWarden());
    EXPECT_TRUE(module.GetInventory().empty());
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_FALSE(module.HasSave());
    EXPECT_FALSE(module.LoadFromSlot());
    EXPECT_FALSE(module.CanPickUpRelic());
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_ThirdPersonDistanceTracksTheCurrentObjective)
{
    ThirdPersonStarterModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_NEAR(module.GetObjectiveDistance(), std::sqrt(13.0f), 0.0001f);
    EXPECT_FALSE(module.IsObjectiveInReach());
    module.Move(0.6f, 0.4f, 1.0f);
    EXPECT_TRUE(module.IsObjectiveInReach());
    ASSERT_TRUE(module.TryCollectPickup());
    EXPECT_NEAR(module.GetObjectiveDistance(), 5.0f, 0.0001f);
    EXPECT_FALSE(module.IsObjectiveInReach());
    module.Move(0.8f, 0.6f, 1.0f);
    EXPECT_TRUE(module.IsObjectiveInReach());
    ASSERT_TRUE(module.TryReachGoal());
    EXPECT_FALSE(module.IsObjectiveInReach());
    EXPECT_EQ(module.GetObjectiveDistance(), 0.0f);
    module.ResetAdventure();
    EXPECT_NEAR(module.GetObjectiveDistance(), std::sqrt(13.0f), 0.0001f);
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_ThirdPersonOrbitWrapAndJumpSuspend)
{
    ThirdPersonStarterModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    module.Orbit(810.0f, 100.0f, -100.0f);
    EXPECT_EQ(module.GetState().orbitYawDegrees, 90.0f);
    EXPECT_EQ(module.GetState().orbitPitchDegrees, 75.0f);
    EXPECT_EQ(module.GetState().orbitDistance, 3.0f);
    ASSERT_TRUE(module.Jump());
    const float velocity = module.GetState().verticalVelocity;
    ASSERT_TRUE(module.SelectShowcaseView(2));
    module.OnUpdate(0.25f);
    EXPECT_EQ(module.GetState().verticalVelocity, velocity);
    ASSERT_TRUE(module.SelectShowcaseView(0));
    module.OnUpdate(0.25f);
    EXPECT_TRUE(module.GetState().verticalVelocity < velocity);
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_EQ(module.GetState().orbitYawDegrees, 0.0f);
    EXPECT_TRUE(module.GetState().grounded);
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_TopDownAccuracyCountsMissesAndHits)
{
    TopDownStarterModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_EQ(module.GetAccuracyPercent(), 0.0f);
    EXPECT_FALSE(module.CanHitEnemy());
    EXPECT_FALSE(module.AttackEnemy());
    module.Move(1.0f, 0.0f, 1.0f);
    module.Move(0.0f, 1.0f, 0.5f);
    EXPECT_TRUE(module.CanHitEnemy());
    ASSERT_TRUE(module.AttackEnemy());
    EXPECT_NEAR(module.GetAccuracyPercent(), 50.0f, 0.0001f);
    const auto hud = module.FormatHudSummary();
    EXPECT_TRUE(hud.find("50%") != std::string::npos);
    EXPECT_EQ(module.FormatHudSummary(), hud);
    module.Restart();
    EXPECT_EQ(module.GetAccuracyPercent(), 0.0f);
    EXPECT_EQ(module.GetShotsFired(), 0u);
    module.OnUnload();
}

TEST(Wave12TemplatesPolish_TopDownDashCooldownFreezesOnTour)
{
    TopDownStarterModule module;
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_TRUE(module.CanDash());
    ASSERT_TRUE(module.TryDash());
    EXPECT_FALSE(module.CanDash());
    const auto remaining = module.GetDashCooldown();
    ASSERT_TRUE(module.SelectShowcaseView(1));
    module.OnUpdate(2.0f);
    EXPECT_EQ(module.GetDashCooldown(), remaining);
    ASSERT_TRUE(module.SelectShowcaseView(0));
    module.OnUpdate(0.25f);
    EXPECT_NEAR(module.GetDashCooldown(), remaining - 0.25f, 0.00001f);
    ASSERT_TRUE(module.OnLoad(nullptr));
    EXPECT_TRUE(module.CanDash());
    EXPECT_EQ(module.GetDashCooldown(), 0.0f);
    module.OnUnload();
}
