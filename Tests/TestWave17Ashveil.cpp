// Exercise the host OBJ reader, the module's owned visuals and its actual ImGui controls.
#include "TestFramework.h"
#include "Graphics/OBJStaticMeshLoader.h"
#include "../GameModules/SparkGameARPG/Source/Dungeon/ARPGLandmarks.h"
#ifdef SPARK_TEST_HAS_IMGUI
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "../GameModules/SparkGameARPG/Source/Core/SparkGameARPG.h"
#include <Spark/IConsole.h>
#include <Spark/ISaveService.h>
#include <Spark/UiTheme.h>
#include <unordered_map>
#include <utility>
#include <vector>
#include <imgui_internal.h>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>

namespace Ashveil
{
    using Mesh = Spark::Graphics::Detail::OBJStaticMeshData;
    using Point = std::array<float, 3>;

    struct Decor
    {
        const char* entity;
        const char* model;
    };
    constexpr std::array<Decor, 6> Set{{
        {"Crypt_AshveilPavement", "pavement"},
        {"Crypt_AshveilAmbulatory", "ambulatory"},
        {"Crypt_AshveilEclipse", "eclipse"},
        {"Crypt_AshveilLanterns", "pilgrims"},
        {"Crypt_AshveilPilgrim", "pilgrim"},
        {"Crypt_AshveilWarden", "warden"},
    }};

    std::string Path(const Decor& item)
    {
        return std::string("Assets/Models/ARPG/Ashveil/") + item.model + ".obj";
    }

    Mesh Load(const Decor& item)
    {
        Mesh mesh;
        std::string error;
        ASSERT_TRUE(Spark::Graphics::Detail::LoadOBJStaticMesh(
            std::filesystem::path(SPARK_TEST_SOURCE_DIR) / Path(item), mesh, error));
        ASSERT_TRUE(!mesh.indices.empty() && mesh.indices.size() % 3 == 0);
        ASSERT_TRUE(std::all_of(mesh.indices.begin(), mesh.indices.end(),
                                [&](uint32_t i) { return i < mesh.vertices.size(); }));
        return mesh;
    }

    Point Subtract(const Point& a, const Point& b)
    {
        return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
    }
    Point Cross(const Point& a, const Point& b)
    {
        return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    }
    float Dot(const Point& a, const Point& b)
    {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    }

    // Two-sided segment intersection. The four scenery assets are staged at identity.
    bool Blocked(const Mesh& mesh, const Point& from, const Point& to)
    {
        const auto direction = Subtract(to, from);
        for (size_t i = 0; i < mesh.indices.size(); i += 3)
        {
            const auto& a = mesh.vertices[mesh.indices[i]].position;
            const auto b = Subtract(mesh.vertices[mesh.indices[i + 1]].position, a);
            const auto c = Subtract(mesh.vertices[mesh.indices[i + 2]].position, a);
            const auto p = Cross(direction, c);
            const float determinant = Dot(b, p);
            if (std::abs(determinant) < 1.e-8f)
            {
                continue;
            }
            const auto offset = Subtract(from, a);
            const float u = Dot(offset, p) / determinant;
            if (u < 0 || u > 1)
            {
                continue;
            }
            const auto q = Cross(offset, b);
            const float v = Dot(direction, q) / determinant;
            const float t = Dot(c, q) / determinant;
            if (v >= 0 && u + v <= 1 && t > 0 && t < 1)
            {
                return true;
            }
        }
        return false;
    }
} // namespace Ashveil

TEST(Wave17Ashveil_RuntimeImportsCompleteContiguousMaterialBatches)
{
    size_t triangles = 0;
    for (const auto& item : Ashveil::Set)
    {
        const auto mesh = Ashveil::Load(item);
        std::set<int> materials;
        size_t next = 0;
        for (const auto& part : mesh.submeshes)
        {
            ASSERT_TRUE(part.materialId >= 0 && materials.insert(part.materialId).second);
            ASSERT_EQ(static_cast<size_t>(part.indexStart), next);
            ASSERT_TRUE(part.indexCount > 0 && part.indexCount % 3 == 0);
            ASSERT_TRUE(std::all_of(part.diffuseColor.begin(), part.diffuseColor.end(), [](float channel)
                                    { return std::isfinite(channel) && channel >= 0 && channel <= 1; }));
            next += part.indexCount;
        }
        EXPECT_EQ(next, mesh.indices.size());
        EXPECT_TRUE(materials.size() >= 4 && materials.size() <= 32);
        triangles += next / 3;
    }
    EXPECT_LE(triangles, size_t{36000});
}

TEST(Wave17Ashveil_SlabReliefCoversAisleBelowTwoCentimetres)
{
    const auto floor = Ashveil::Load(Ashveil::Set.front());
    for (int x = -15; x <= 15; x += 2)
    {
        for (int z = -26; z <= 8; z += 2)
        {
            const auto xx = static_cast<float>(x) + .19f, zz = static_cast<float>(z) + .24f;
            EXPECT_TRUE(Ashveil::Blocked(floor, {xx, .02f, zz}, {xx, 0, zz}));
            EXPECT_FALSE(Ashveil::Blocked(floor, {xx, 1, zz}, {xx, .02f, zz}));
        }
    }
}

TEST(Wave17Ashveil_CameraSeesHeroAisleAndRaisedAltar)
{
    for (size_t i = 0; i < 4; ++i)
    {
        const auto mesh = Ashveil::Load(Ashveil::Set[i]);
        for (const auto z : {0.0f, -4.5f, -10.5f})
        {
            for (const auto x : {-.36f, 0.0f, .36f})
            {
                for (const auto height : {.1f, 1.f, 1.85f})
                {
                    const auto y = z < -9 ? .44f + 1.6f * height : height;
                    EXPECT_FALSE(Ashveil::Blocked(mesh, ARPGLandmarks::CameraPosition, {x, y, z}));
                }
            }
        }
    }
}

#ifdef SPARK_TEST_HAS_IMGUI
namespace Ashveil
{
    class Context final : public EngineContext
    {
      public:
        bool headless = false;
        bool IsHeadless() const override { return headless; }
    };

    EntityID Find(World& world, std::string_view prefix)
    {
        EntityID found = entt::null;
        for (auto entity : world.GetEntitiesWith<NameComponent>())
        {
            const auto* name = world.GetComponent<NameComponent>(entity);
            if (name && std::string_view(name->name).starts_with(prefix))
            {
                ASSERT_TRUE(found == entt::null);
                found = entity;
            }
        }
        return found;
    }

    void CheckScene(World& world)
    {
        for (size_t i = 0; i < Set.size(); ++i)
        {
            const auto id = Find(world, Set[i].entity);
            ASSERT_TRUE(id != entt::null);
            const auto* mesh = world.GetComponent<MeshRenderer>(id);
            ASSERT_TRUE(mesh && mesh->visible);
            EXPECT_EQ(mesh->meshPath, Path(Set[i]));
            const auto* pose = world.GetComponent<Transform>(id);
            ASSERT_TRUE(pose != nullptr);
            if (i < 4)
            {
                EXPECT_TRUE(pose->position.x == 0 && pose->position.y == 0 && pose->position.z == 0);
                EXPECT_TRUE(pose->rotation.x == 0 && pose->rotation.y == 0 && pose->rotation.z == 0);
                EXPECT_TRUE(pose->scale.x == 1 && pose->scale.y == 1 && pose->scale.z == 1);
            }
        }
    }

    const Transform* Match(World& world, const char* actor, const char* armor)
    {
        const auto base = Find(world, actor);
        const auto shell = Find(world, armor);
        ASSERT_TRUE(base != entt::null && shell != entt::null && base != shell);
        const auto* a = world.GetComponent<Transform>(base);
        const auto* b = world.GetComponent<Transform>(shell);
        ASSERT_TRUE(a && b);
        EXPECT_TRUE(a->position.x == b->position.x && a->position.y == b->position.y && a->position.z == b->position.z);
        EXPECT_TRUE(a->rotation.x == b->rotation.x && a->rotation.y == b->rotation.y && a->rotation.z == b->rotation.z);
        EXPECT_TRUE(a->scale.x == b->scale.x && a->scale.y == b->scale.y && a->scale.z == b->scale.z);
        return b;
    }

    struct Hud
    {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGuiContext* local = ImGui::CreateContext();
        Spark::Ui::Sdk::SparkUiRuntimeBlock runtime{};

        Hud(ImVec2 size, float scale)
        {
            ImGui::SetCurrentContext(local);
            runtime.size = sizeof(runtime);
            runtime.scale = scale;
            auto& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.LogFilename = nullptr;
            io.DisplaySize = size;
            io.UserData = &runtime;
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            ImFontConfig font;
            font.SizePixels = 13.0f * scale;
            io.Fonts->AddFontDefault(&font);
            unsigned char* pixels = nullptr;
            int width = 0, height = 0;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        }
        Hud(const Hud&) = delete;
        Hud& operator=(const Hud&) = delete;
        ~Hud()
        {
            ImGui::DestroyContext(local);
            ImGui::SetCurrentContext(previous);
        }

        ImGuiWindow* Draw(SparkGameARPGModule& module)
        {
            ImGui::NewFrame();
            module.OnImGui();
            ImGui::EndFrame();
            auto* panel = ImGui::FindWindowByName("Spark ARPG - Action Combat & Loot HUD");
            ASSERT_TRUE(panel && panel->Active);
            return panel;
        }
    };
} // namespace Ashveil

TEST(Wave17Ashveil_LiveSceneRecoversMissingPropsAndReleasesOldWorld)
{
    World first, second;
    const auto sentinel = first.CreateEntity("Crypt_Host");
    Ashveil::Context context;
    context.SetWorld(&first);
    SparkGameARPGModule module;
    ASSERT_TRUE(module.OnLoad(&context));
    Ashveil::CheckScene(first);
    const auto count = first.GetEntityCount();
    Ashveil::Match(first, "ARPG_Actor_Hero", "Crypt_AshveilPilgrim");
    Ashveil::Match(first, "ARPG_Actor_Monster_", "Crypt_AshveilWarden");
    first.DestroyEntity(Ashveil::Find(first, "Crypt_AshveilPilgrim"));
    first.DestroyEntity(Ashveil::Find(first, "Crypt_AshveilAmbulatory"));
    module.OnUpdate(.016f);
    Ashveil::CheckScene(first);
    EXPECT_EQ(first.GetEntityCount(), count);
    context.SetWorld(&second);
    module.OnUpdate(.016f);
    EXPECT_EQ(first.GetEntityCount(), size_t{1});
    EXPECT_TRUE(first.GetRegistry().valid(sentinel));
    Ashveil::CheckScene(second);
    context.headless = true;
    module.OnUpdate(.016f);
    EXPECT_EQ(second.GetEntityCount(), size_t{0});
    context.headless = false;
    module.OnUpdate(.016f);
    Ashveil::CheckScene(second);
    module.OnUnload();
    EXPECT_EQ(second.GetEntityCount(), size_t{0});
}

TEST(Wave17Ashveil_LateHostCameraTakesPriorityAndCanReleaseIt)
{
    World world;
    Ashveil::Context context;
    context.SetWorld(&world);
    SparkGameARPGModule module;
    ASSERT_TRUE(module.OnLoad(&context));
    const auto original = Ashveil::Find(world, "ARPG_MainCamera");
    ASSERT_TRUE(original != entt::null);
    const auto* pose = world.GetComponent<Transform>(original);
    const auto* camera = world.GetComponent<Camera>(original);
    ASSERT_TRUE(camera && pose && camera->isMainCamera);
    EXPECT_NEAR(camera->fov, ARPGLandmarks::CameraFov, .0001f);
    EXPECT_NEAR(pose->position.x, ARPGLandmarks::CameraPosition[0], .0001f);
    const auto host = world.CreateEntity("Late camera");
    world.AddComponent<Camera>(host).isMainCamera = true;
    world.AddComponent<Transform>(host).position.x = 97;
    module.OnUpdate(.016f);
    ASSERT_TRUE(module.GetMainCameraEntity().has_value());
    EXPECT_TRUE(static_cast<EntityID>(*module.GetMainCameraEntity()) == host);
    EXPECT_FALSE(world.GetRegistry().valid(original));
    EXPECT_NEAR(world.GetComponent<Transform>(host)->position.x, 97.f, .0001f);
    world.GetComponent<Camera>(host)->isMainCamera = false;
    module.OnUpdate(.016f);
    ASSERT_TRUE(module.GetMainCameraEntity().has_value());
    const auto restored = Ashveil::Find(world, "ARPG_MainCamera");
    ASSERT_TRUE(restored != entt::null && restored == static_cast<EntityID>(*module.GetMainCameraEntity()));
    EXPECT_TRUE(world.GetComponent<Camera>(restored)->isMainCamera);
    module.OnUnload();
    EXPECT_EQ(world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(world.GetRegistry().valid(host));
    EXPECT_FALSE(world.GetComponent<Camera>(host)->isMainCamera);
}

TEST(Wave17Ashveil_HudExposesCombatThroughBossDeathAndRestart)
{
    World world;
    Ashveil::Context context;
    context.SetWorld(&world);
    SparkGameARPGModule module;
    ASSERT_TRUE(module.OnLoad(&context));
    Ashveil::Hud ui({1280, 720}, 1.0f);
    ui.Draw(module);
    auto* panel = ui.Draw(module);
    EXPECT_LT(panel->Pos.x + panel->Size.x, 345.0f);
    bool sawBoss = false;
    for (int step = 0; step < 256 && Ashveil::Find(world, "ARPG_Actor_Monster_") != entt::null; ++step)
    {
        const auto* pose = Ashveil::Match(world, "ARPG_Actor_Monster_", "Crypt_AshveilWarden");
        if (pose->position.z < -9)
        {
            EXPECT_NEAR(pose->position.y, .44f, .0001f);
            EXPECT_NEAR(pose->scale.x, 1.6f, .0001f);
            sawBoss = true;
        }
        ImGui::ActivateItemByID(panel->GetID("[Space] Basic Strike"));
        ui.Draw(module);
        module.OnUpdate(.016f);
        ui.Draw(module);
    }
    ASSERT_TRUE(sawBoss);
    EXPECT_TRUE(Ashveil::Find(world, "ARPG_Actor_Monster_") == entt::null);
    EXPECT_TRUE(Ashveil::Find(world, "Crypt_AshveilWarden") == entt::null);
    ImGui::ActivateItemByID(panel->GetID("[R] New Crypt Run"));
    ui.Draw(module);
    module.OnUpdate(.016f);
    Ashveil::CheckScene(world);
    const auto* pose = Ashveil::Match(world, "ARPG_Actor_Monster_", "Crypt_AshveilWarden");
    EXPECT_NEAR(pose->position.z, -4.5f, .0001f);
    module.OnUnload();
}

TEST(Wave17Ashveil_NarrowScaledHudKeepsVerticalScrolling)
{
    World world;
    Ashveil::Context context;
    context.SetWorld(&world);
    SparkGameARPGModule module;
    ASSERT_TRUE(module.OnLoad(&context));
    Ashveil::Hud ui({640, 420}, 1.5f);
    ui.Draw(module);
    ui.Draw(module);
    auto* panel = ui.Draw(module);
    EXPECT_LE(panel->Pos.x + panel->Size.x, 640.f);
    EXPECT_LE(panel->Pos.y + panel->Size.y, 420.f);
    EXPECT_GT(panel->ScrollMax.y, 0.f);
    EXPECT_LE(panel->ScrollMax.x, 1.f);
    ImGui::SetScrollY(panel, panel->ScrollMax.y);
    ui.Draw(module);
    EXPECT_GT(panel->Scroll.y, 0.f);
    module.OnUnload();
}

namespace Ashveil
{
    // Bind the production arpg_save / arpg_load commands to a camera-only in-memory
    // snapshot. Like a real world load it drops all live probes and restores the Camera.
    struct CameraHost final : EngineContext, Spark::IConsole, Spark::ISaveService
    {
        using State = std::unordered_map<std::string, std::string>;
        std::unordered_map<std::string, CommandHandler> commands;
        State snapshot;
        std::string slot;
        Transform transform{};
        Camera camera{};

        bool IsHeadless() const override { return false; }
        Spark::IConsole* GetConsole() override { return this; }
        Spark::ISaveService* GetSaveService() override { return this; }
        bool RegisterCommand(std::string_view name, CommandHandler handler, std::string_view, std::string_view,
                             std::string_view) override
        {
            return commands.emplace(std::string(name), std::move(handler)).second;
        }
        void UnregisterCommand(std::string_view name) override { commands.erase(std::string(name)); }
        void Print(std::string_view, std::string_view) override {}

        bool Save(const std::string& key, World& world, const Spark::SaveMetadata&, const State& data) override
        {
            const auto id = Find(world, "ARPG_MainCamera");
            if (id == entt::null)
            {
                return false;
            }
            const auto* c = world.GetComponent<Camera>(id);
            const auto* t = world.GetComponent<Transform>(id);
            if (!c || !t || !c->isMainCamera)
            {
                return false;
            }
            camera = *c;
            transform = *t;
            slot = key;
            snapshot = data;
            return true;
        }
        bool Load(const std::string& key, World& world, State& data, const CustomStateValidator& validate) override
        {
            if (!SaveExists(key) || !validate(snapshot))
            {
                return false;
            }
            world.GetRegistry().clear();
            const auto id = world.CreateEntity("ARPG_MainCamera");
            world.AddComponent<Camera>(id) = camera;
            world.AddComponent<Transform>(id) = transform;
            data = snapshot;
            return true;
        }
        bool SaveExists(const std::string& key) const override { return !slot.empty() && key == slot; }
        std::vector<Spark::SaveMetadata> GetSaveSlots() const override { return {}; }
        const std::string& GetSaveDirectory() const noexcept override { return slot; }
    };
} // namespace Ashveil

TEST(Wave17Ashveil_RestoreUsesSavedCameraOwnershipAcrossHostHandoff)
{
    World world;
    Ashveil::CameraHost context;
    context.SetWorld(&world);
    SparkGameARPGModule module;
    const auto hostCamera = [&]
    {
        const auto id = world.CreateEntity("ARPG_MainCamera");
        world.AddComponent<Camera>(id).isMainCamera = true;
        world.AddComponent<Transform>(id).position.x = 97;
        return id;
    };
    ASSERT_TRUE(module.OnLoad(&context));
    auto& save = context.commands.at("arpg_save");
    auto& load = context.commands.at("arpg_load");
    ASSERT_TRUE(save({"owned"}).starts_with("ARPG state saved"));
    hostCamera();
    module.OnUpdate(.016f);
    ASSERT_TRUE(load({"owned"}).starts_with("ARPG state loaded"));
    Ashveil::CheckScene(world);
    module.OnUnload();
    ASSERT_EQ(world.GetEntityCount(), size_t{0});

    const auto host = hostCamera();
    ASSERT_TRUE(module.OnLoad(&context));
    ASSERT_TRUE(context.commands.at("arpg_save")({"borrowed"}).starts_with("ARPG state saved"));
    world.DestroyEntity(host);
    module.OnUpdate(.016f);
    ASSERT_TRUE(context.commands.at("arpg_load")({"borrowed"}).starts_with("ARPG state loaded"));
    module.OnUnload();
    ASSERT_EQ(world.GetEntityCount(), size_t{1});
    const auto restored = Ashveil::Find(world, "ARPG_MainCamera");
    ASSERT_TRUE(restored != entt::null);
    const auto* pose = world.GetComponent<Transform>(restored);
    ASSERT_TRUE(pose != nullptr);
    EXPECT_NEAR(pose->position.x, 97.f, .0001f);
}
#endif
