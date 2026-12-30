/// @file TestWave21Editor.cpp
/// Exercise the same hierarchy query, selection and visibility commands used by the live panels.
#include "TestFramework.h"
#include "CommandHistory.h"
#include "Core/EditorDocument.h"
#include "Panels/HierarchyQuery.h"

#ifdef SPARK_TEST_HAS_IMGUI
#include "Panels/HierarchyControls.h"
#include "Panels/InspectorPendingWorldEdit.h"
#include <imgui_internal.h>
#endif

#include <array>
#include <memory>
#include <string>

namespace
{
    namespace Tree = SparkEditor::Outliner;
    using Scope = Tree::Scope;

    /// The same two forwarding operations as EditorUI, backed by the real snapshot history.
    struct Owner
    {
        SparkEditor::EditorDocument doc;
        bool reject = false;

        Owner() { doc.NewScene(); }
        ~Owner() { doc.CloseDocument(); }
        Owner(const Owner&) = delete;
        Owner& operator=(const Owner&) = delete;

        ::World* GetWorld() const { return doc.GetWorld(); }
        ::EntityID GetSelectedEntity() const { return doc.GetSelectedEntity(); }
        void SetSelectedEntity(::EntityID id) { doc.SetSelectedEntity(id); }
        std::string CaptureDocumentSnapshot() const { return doc.Capture(); }
        bool RecordAppliedDocumentMutation(const std::string& before, const std::string& description)
        {
            return !reject && doc.RecordApplied(before, description);
        }
    };
} // namespace

TEST(Wave21Editor_FilterCombinesWordsBadgeExactIdAndHiddenState)
{
    World world;
    const auto right = world.CreateEntity("Training Rifle Display Right");
    const auto left = world.CreateEntity("Training Rifle Display");
    const auto light = world.CreateEntity("Red Lane Accent");
    world.AddComponent<MeshRenderer>(right);
    world.AddComponent<MeshRenderer>(left).visible = false;
    world.AddComponent<LightComponent>(light);
    const Tree::Filter terms{Scope::All, "  rIGht\tMeSh   rifle "};
    EXPECT_TRUE(terms.Matches(world, right));
    EXPECT_FALSE(terms.Matches(world, left));
    EXPECT_FALSE(terms.Matches(world, light));
    const Tree::Filter lamps{Scope::Light, "lane"};
    EXPECT_TRUE(lamps.Matches(world, light));
    EXPECT_FALSE(lamps.Matches(world, right));
    const Tree::Filter hidden{Scope::Hidden, "rifle"};
    EXPECT_TRUE(hidden.Matches(world, left));
    EXPECT_FALSE(hidden.Matches(world, right));
    world.AddComponent<ActiveComponent>(right).active = false;
    EXPECT_TRUE(hidden.Matches(world, right));
    const auto query = "rifle #" + std::to_string(static_cast<uint32_t>(right));
    const Tree::Filter exact{Scope::Mesh, query};
    EXPECT_TRUE(exact.Matches(world, right));
    EXPECT_FALSE(exact.Matches(world, left));
    const Tree::Filter overflow{Scope::All, "#999999999999999999999999999999"};
    EXPECT_FALSE(overflow.Matches(world, right));
    world.DestroyEntity(right);
    EXPECT_FALSE(exact.Matches(world, right));
    EXPECT_FALSE(Tree::Filter{}.Matches(world, entt::null));
}

TEST(Wave21Editor_ParentsProvideContextWithoutBecomingKeyboardHits)
{
    World world;
    const auto root = world.CreateEntity("Village");
    const auto shop = world.CreateEntity("Ciderwake Bakery");
    const auto elder = world.CreateEntity("Village Elder");
    const auto guard = world.CreateEntity("Gate Sentinel");
    const auto hidden = world.CreateEntity("Village Hearth Light");
    world.AddComponent<MeshRenderer>(elder);
    world.AddComponent<MeshRenderer>(guard);
    ASSERT_TRUE(world.SetParent(shop, root));
    ASSERT_TRUE(world.SetParent(elder, shop));
    ASSERT_TRUE(world.SetParent(guard, shop));
    ASSERT_TRUE(world.SetParent(hidden, root));
    Tree::View view(world, {Scope::Mesh, {}});
    EXPECT_EQ(view.total, std::size_t{5});
    ASSERT_EQ(view.hits.size(), std::size_t{2});
    EXPECT_TRUE(view.Context(root) && view.Context(shop));
    EXPECT_FALSE(view.Context(guard));
    EXPECT_FALSE(view.Contains(hidden));
    EXPECT_TRUE(view.Navigate(root, 0) == elder);
    EXPECT_TRUE(view.Navigate(entt::null, -1) == guard);
    EXPECT_TRUE(view.Navigate(elder, 1) == guard);
    EXPECT_TRUE(view.Navigate(guard, 1) == elder);
    EXPECT_TRUE(view.Navigate(elder, -1) == guard);
    EXPECT_TRUE(view.Navigate(guard, 0) == guard);
    view.Reveal(world, hidden);
    EXPECT_TRUE(view.focus == entt::null);
    view.Reveal(world, guard);
    EXPECT_TRUE(view.focus == guard);
    EXPECT_EQ(view.expand.size(), std::size_t{2});
    EXPECT_TRUE(view.expand.contains(root) && view.expand.contains(shop));
    Tree::View empty(world, {Scope::Light, "sentinel"});
    EXPECT_TRUE(empty.hits.empty());
    EXPECT_TRUE(empty.Navigate(guard, 0) == entt::null);
    Tree::View unfiltered(world, {Scope::All, " \t  "});
    EXPECT_FALSE(unfiltered.filtered);
    EXPECT_TRUE(unfiltered.Contains(hidden));
    EXPECT_TRUE(unfiltered.expand.empty());
}

TEST(Wave21Editor_SelectionRejectsAliasedWorldStaleIdAndChangedPrimary)
{
    Owner owner;
    World& world = *owner.GetWorld();
    const auto root = world.CreateEntity("Portal");
    const auto child = world.CreateEntity("Gate##Lens\nRight");
    ASSERT_TRUE(world.SetParent(child, root));
    EXPECT_EQ(Tree::Label(world, child), std::string("Gate##Lens Right"));
    owner.SetSelectedEntity(child);
    const auto baseline = owner.doc.Capture();
    World other;
    other.CreateEntity("Foreign root");
    const auto alias = other.CreateEntity("Foreign child");
    ASSERT_TRUE(alias == child);
    EXPECT_FALSE(Tree::Select(&owner.doc, &other, child, root));
    EXPECT_FALSE(Tree::Select(&owner.doc, &world, root, child));
    EXPECT_TRUE(owner.GetSelectedEntity() == child);
    EXPECT_TRUE(Tree::Select(&owner.doc, &world, child, Tree::Parent(world, child)));
    EXPECT_TRUE(owner.GetSelectedEntity() == root);
    EXPECT_EQ(owner.doc.Capture(), baseline);
    EXPECT_FALSE(owner.doc.IsDirty());
    world.DestroyEntity(child);
    EXPECT_FALSE(Tree::Select(&owner.doc, &world, root, child));
    EXPECT_TRUE(owner.GetSelectedEntity() == root);
}

TEST(Wave21Editor_DropRequiresTheLiveSourceEvenIfPayloadIdsRemainValid)
{
    World world;
    const auto a = world.CreateEntity("West Gate");
    const auto b = world.CreateEntity("East Gate");
    const uint32_t payload = static_cast<uint32_t>(a);
    const int bytes = static_cast<int>(sizeof(payload));
    EXPECT_TRUE(Tree::ResolveDrop(world, a, &payload, bytes) == a);
    EXPECT_TRUE(Tree::ResolveDrop(world, entt::null, &payload, bytes) == entt::null);
    EXPECT_TRUE(Tree::ResolveDrop(world, b, &payload, bytes) == entt::null);
    EXPECT_TRUE(Tree::ResolveDrop(world, a, &payload, bytes - 1) == entt::null);
    EXPECT_TRUE(Tree::ResolveDrop(world, a, nullptr, bytes) == entt::null);
    world.DestroyEntity(a);
    EXPECT_TRUE(Tree::ResolveDrop(world, a, &payload, bytes) == entt::null);
}

TEST(Wave21Editor_MixedRendererVisibilityRecordsOneRealUndoAndRedo)
{
    Owner owner;
    auto& history = Spark::Editor::CommandHistory::GetInstance();
    auto* world = owner.GetWorld();
    const auto id = world->CreateEntity("Training target");
    world->AddComponent<Transform>(id);
    world->AddComponent<MeshRenderer>(id);
    world->AddComponent<SpriteRenderer>(id);
    world->AddComponent<ActiveComponent>(id);
    owner.SetSelectedEntity(id);
    const auto before = owner.doc.Capture();
    ASSERT_TRUE(Tree::ToggleVisibility(&owner, world, id));
    EXPECT_EQ(history.UndoCount(), std::size_t{1});
    EXPECT_TRUE(owner.doc.IsDirty());
    EXPECT_TRUE(owner.GetSelectedEntity() == id);
    ASSERT_TRUE(world->GetComponent<MeshRenderer>(id) != nullptr);
    ASSERT_TRUE(world->GetComponent<SpriteRenderer>(id) != nullptr);
    ASSERT_TRUE(world->GetComponent<ActiveComponent>(id) != nullptr);
    EXPECT_FALSE(world->GetComponent<MeshRenderer>(id)->visible);
    EXPECT_FALSE(world->GetComponent<SpriteRenderer>(id)->visible);
    EXPECT_TRUE(world->GetComponent<ActiveComponent>(id)->active);
    const auto after = owner.doc.Capture();
    EXPECT_TRUE(before != after);
    ASSERT_TRUE(history.Undo());
    EXPECT_EQ(owner.doc.Capture(), before);
    EXPECT_TRUE(Tree::Visibility(*world, id).visible);
    ASSERT_TRUE(history.Redo());
    EXPECT_EQ(owner.doc.Capture(), after);
    EXPECT_FALSE(Tree::Visibility(*world, id).visible);
    ASSERT_TRUE(Tree::ToggleVisibility(&owner, world, id));
    EXPECT_EQ(owner.doc.Capture(), before);
    EXPECT_EQ(history.UndoCount(), std::size_t{2});
}

TEST(Wave21Editor_RejectedVisibilityRestoresPartialFlagsAndRefusesForeignWorld)
{
    Owner owner;
    World& world = *owner.GetWorld();
    const auto inactive = world.CreateEntity("Old relic");
    const auto plain = world.CreateEntity("Plain");
    world.AddComponent<MeshRenderer>(inactive);
    world.AddComponent<SpriteRenderer>(inactive).visible = false;
    world.AddComponent<ActiveComponent>(inactive).active = false;
    const auto before = owner.doc.Capture();
    owner.reject = true;
    EXPECT_FALSE(Tree::ToggleVisibility(&owner, &world, inactive));
    EXPECT_EQ(owner.doc.Capture(), before);
    owner.reject = false;
    World foreign;
    const auto id = foreign.CreateEntity("Different scene");
    foreign.AddComponent<MeshRenderer>(id);
    ASSERT_TRUE(id == inactive);
    EXPECT_FALSE(Tree::ToggleVisibility(&owner, &foreign, id));
    EXPECT_TRUE(Tree::Visibility(foreign, id).visible);
    EXPECT_FALSE(Tree::ToggleVisibility(&owner, &world, plain));
    EXPECT_FALSE(owner.doc.IsDirty());
    ASSERT_TRUE(Tree::ToggleVisibility(&owner, &world, inactive));
    EXPECT_TRUE(Tree::Visibility(world, inactive).visible);
    ASSERT_TRUE(Spark::Editor::CommandHistory::GetInstance().Undo());
    EXPECT_EQ(owner.doc.Capture(), before);
}

#ifdef SPARK_TEST_HAS_IMGUI
namespace
{
    namespace Ui = Spark::Ui;

    struct Dock
    {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGuiContext* local = ImGui::CreateContext();
        explicit Dock(float scale = 1.f)
        {
            ImGui::SetCurrentContext(local);
            auto& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.DisplaySize = {1500.f, 980.f};
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            io.ConfigMacOSXBehaviors = false;
            unsigned char* pixels = nullptr;
            int width = 0, height = 0;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
            Ui::Install(local, Ui::GenerateTokens(Ui::BuiltinSeed(Ui::PaletteId::Ember), Ui::Appearance::HighContrast),
                        scale, 1.f, false);
        }
        Dock(const Dock&) = delete;
        Dock& operator=(const Dock&) = delete;
        ~Dock()
        {
            ImGui::DestroyContext(local);
            ImGui::SetCurrentContext(previous);
        }

        void Begin(float width = 360.f)
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({0, 0});
            ImGui::SetNextWindowSize({width, 620.f});
            ImGui::Begin("##HierarchyTestDock", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings);
        }

        void End()
        {
            ImGui::End();
            ImGui::EndFrame();
        }
    };
} // namespace

TEST(Wave21Editor_KeyboardSearchCyclesDirectMatchesAndClearNeverSubmits)
{
    Owner owner;
    Dock dock;
    auto* world = owner.GetWorld();
    const auto root = world->CreateEntity("Arena");
    const auto left = world->CreateEntity("Left Target");
    const auto right = world->CreateEntity("Right Target");
    ASSERT_TRUE(world->SetParent(left, root));
    ASSERT_TRUE(world->SetParent(right, root));
    owner.SetSelectedEntity(root);
    auto& io = ImGui::GetIO();
    std::array<char, 128> filter{};
    const auto frame = [&]
    {
        dock.Begin();
        Ui::SearchFieldNavigation input;
        Tree::Search(filter.data(), filter.size(), input);
        Tree::View view(*world, {Scope::All, filter.data()});
        if (Tree::NavigateSearch(&owner.doc, world, input, view))
        {
            EXPECT_TRUE(view.focus == owner.GetSelectedEntity());
        }
        ImGui::Button("Next control");
        dock.End();
        return input;
    };
    const auto press = [&](ImGuiKey key)
    {
        io.AddKeyEvent(key, true);
        const auto down = frame();
        io.AddKeyEvent(key, false);
        frame();
        return down;
    };
    const auto focus = [&]
    {
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        frame();
        press(ImGuiKey_L);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame();
        return frame().active;
    };
    frame();
    ASSERT_TRUE(focus());
    io.AddInputCharactersUTF8("target");
    frame();
    ASSERT_EQ(std::string(filter.data()), std::string("target"));
    EXPECT_TRUE(owner.GetSelectedEntity() == root);
    EXPECT_TRUE(press(ImGuiKey_DownArrow).history == ImGuiKey_DownArrow);
    EXPECT_TRUE(owner.GetSelectedEntity() == left);
    press(ImGuiKey_DownArrow);
    EXPECT_TRUE(owner.GetSelectedEntity() == right);
    press(ImGuiKey_Home);
    EXPECT_TRUE(owner.GetSelectedEntity() == right);
    press(ImGuiKey_UpArrow);
    EXPECT_TRUE(owner.GetSelectedEntity() == left);
    ASSERT_TRUE(frame().active);
    press(ImGuiKey_Tab);
    ASSERT_FALSE(frame().active);
    const auto clear = press(ImGuiKey_Enter);
    EXPECT_TRUE(clear.cleared);
    EXPECT_FALSE(clear.submitted);
    EXPECT_EQ(filter.front(), '\0');
    EXPECT_TRUE(owner.GetSelectedEntity() == left);
    ASSERT_TRUE(focus());
    io.AddInputCharactersUTF8("right");
    frame();
    EXPECT_TRUE(press(ImGuiKey_Enter).submitted);
    EXPECT_TRUE(owner.GetSelectedEntity() == right);
    EXPECT_FALSE(owner.doc.IsDirty());
}

TEST(Wave21Editor_FilterExpansionIsTemporaryAndExplicitRevealReopensCollapsedParent)
{
    Owner owner;
    Dock dock;
    auto& world = *owner.GetWorld();
    const auto root = world.CreateEntity("Outpost");
    const auto child = world.CreateEntity("Support");
    ASSERT_TRUE(world.SetParent(child, root));
    const auto draw = [&](const Tree::View& view, bool collapse = false)
    {
        dock.Begin();
        ImGui::PushID(static_cast<int>(root));
        if (collapse)
        {
            ImGui::SetNextItemOpen(false);
        }
        Tree::OpenBranch(view, root);
        const bool open = ImGui::TreeNodeEx("##world_node", ImGuiTreeNodeFlags_DefaultOpen, " ");
        if (open)
        {
            ImGui::TreePop();
        }
        ImGui::PopID();
        dock.End();
        return open;
    };
    Tree::View normal(world, {});
    const Tree::View filtered(world, {Scope::All, "support"});
    EXPECT_FALSE(draw(normal, true));
    EXPECT_TRUE(draw(filtered));
    EXPECT_FALSE(draw(normal));
    normal.Reveal(world, child);
    EXPECT_TRUE(draw(normal));
    EXPECT_TRUE(draw(Tree::View(world, {})));
}

TEST(Wave21Editor_ToolbarDisablesFilteredSelectionAndKeepsActionsAtHighDpi)
{
    Dock dock(1.75f);
    ImGuiID duplicate{}, reveal{}, actions{};
    bool popup = false;
    float overflow = 0.f;
    Scope scope = Scope::Camera;
    const auto draw = [&](float width, bool selected, bool matched)
    {
        dock.Begin(width);
        ASSERT_TRUE(Ui::BeginPanelToolbar("##WorldHierarchyToolbar"));
        auto* row = ImGui::GetCurrentWindow();
        ImGui::PushID("Duplicate");
        duplicate = ImGui::GetID(ICON_FA_COPY);
        ImGui::PopID();
        ImGui::PushID("Actions");
        actions = ImGui::GetID(ICON_FA_ELLIPSIS);
        ImGui::PopID();
        reveal = ImGui::GetID(Tree::kReveal);
        const auto result = Tree::Toolbar(scope, selected, matched);
        popup = ImGui::IsPopupOpen(Tree::kActions);
        Ui::EndPanelToolbar();
        overflow = row->ScrollMax.x;
        dock.End();
        return result;
    };
    draw(960.f, true, true);
    draw(960.f, true, true);
    ImGui::ActivateItemByID(duplicate);
    EXPECT_TRUE(draw(960.f, true, true) == Tree::Action::Duplicate);
    ImGui::ActivateItemByID(duplicate);
    EXPECT_TRUE(draw(960.f, true, false) == Tree::Action::NoAction);
    ImGui::ActivateItemByID(reveal);
    EXPECT_TRUE(draw(960.f, true, false) == Tree::Action::Reveal);
    ImGui::ActivateItemByID(reveal);
    EXPECT_TRUE(draw(960.f, false, false) == Tree::Action::NoAction);
    EXPECT_NEAR(overflow, 0.f, .1f);
    draw(244.f, true, false);
    draw(244.f, true, false);
    EXPECT_NEAR(overflow, 0.f, .1f);
    ImGui::ActivateItemByID(actions);
    draw(244.f, true, false);
    EXPECT_TRUE(popup);
    draw(244.f, true, false);
    EXPECT_TRUE(popup);
    EXPECT_NEAR(overflow, 0.f, .1f);
}

TEST(Wave21Editor_EyeWaitsForReleaseSoAnInspectorGestureUndoesSeparately)
{
    Owner owner;
    Dock dock;
    auto* world = owner.GetWorld();
    const auto id = world->CreateEntity("Relic");
    world->AddComponent<Transform>(id);
    world->AddComponent<MeshRenderer>(id);
    owner.SetSelectedEntity(id);
    const auto baseline = owner.doc.Capture();
    auto& io = ImGui::GetIO();
    auto& history = Spark::Editor::CommandHistory::GetInstance();
    SparkEditor::InspectorPendingWorldEdit pending;
    ::EntityID pressed = entt::null;
    const auto frame = [&]
    {
        dock.Begin();
        const bool hover = ImGui::IsMouseHoveringRect({25.f, 25.f}, {75.f, 75.f});
        if (Tree::EyeButton(pressed, id, hover))
        {
            EXPECT_TRUE(Tree::ToggleVisibility(&owner, world, id));
        }
        pending.Settle(world, id, 0, history.GetEditSequence(), [&](const std::string& before, const std::string& label)
                       { return owner.doc.RecordApplied(before, label); });
        dock.End();
    };
    io.AddMousePosEvent(44.f, 44.f);
    frame();
    world->GetComponent<Transform>(id)->position.y = 9.f;
    const auto edited = owner.doc.Capture();
    pending.NoteChange(world, id, baseline, "Edit Transform", 123, history.GetEditSequence());
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    frame();
    EXPECT_TRUE(pressed == id);
    EXPECT_TRUE(Tree::Visibility(*world, id).visible);
    EXPECT_EQ(history.UndoCount(), std::size_t{1});
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    frame();
    EXPECT_FALSE(Tree::Visibility(*world, id).visible);
    EXPECT_EQ(history.UndoCount(), std::size_t{2});
    ASSERT_TRUE(history.Undo());
    EXPECT_EQ(owner.doc.Capture(), edited);
    ASSERT_TRUE(history.Undo());
    EXPECT_EQ(owner.doc.Capture(), baseline);

    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    frame();
    io.AddMousePosEvent(155.f, 100.f);
    frame();
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    frame();
    EXPECT_TRUE(Tree::Visibility(*world, id).visible);
    EXPECT_EQ(history.UndoCount(), std::size_t{0});
}

TEST(Wave21Editor_InspectorActionsAreScopedAndRejectLateSelectionChanges)
{
    Owner owner;
    Dock dock(1.5f);
    auto* world = owner.GetWorld();
    const auto root = world->CreateEntity("Mistral" + std::string(140, 'X'));
    const auto child = world->CreateEntity("Gate##Body\nEast" + std::string(140, 'Y'));
    world->AddComponent<MeshRenderer>(child);
    ASSERT_TRUE(world->SetParent(child, root));
    owner.SetSelectedEntity(child);
    ImGuiID eye{}, parent{};
    float overflow = 0.f;
    const auto draw = [&](float width)
    {
        dock.Begin(width);
        ImGui::PushID(world);
        ImGui::PushID(static_cast<int>(child));
        eye = ImGui::GetID(Tree::kHide);
        EXPECT_EQ(eye, ImGui::GetID(Tree::kShow));
        parent = ImGui::GetID("###Parent");
        const auto action = Tree::Identity(*world, child, 3);
        ImGui::PopID();
        ImGui::PopID();
        overflow = ImGui::GetCurrentWindow()->ScrollMax.x;
        dock.End();
        return action;
    };
    draw(236.f);
    draw(236.f);
    EXPECT_NEAR(overflow, 0.f, .1f);
    draw(860.f);
    draw(860.f);
    EXPECT_NEAR(overflow, 0.f, .1f);
    ImGui::ActivateItemByID(eye);
    const auto toggle = draw(860.f);
    ASSERT_TRUE(toggle == Tree::Action::ToggleEye);
    ASSERT_TRUE(Tree::ApplyIdentity(&owner, world, child, toggle));
    EXPECT_FALSE(Tree::Visibility(*world, child).visible);
    ImGui::ActivateItemByID(parent);
    const auto goUp = draw(860.f);
    ASSERT_TRUE(goUp == Tree::Action::SelectParent);
    ASSERT_TRUE(Tree::ApplyIdentity(&owner, world, child, goUp));
    EXPECT_TRUE(owner.GetSelectedEntity() == root);
    EXPECT_FALSE(Tree::ApplyIdentity(&owner, world, child, toggle));
    EXPECT_FALSE(Tree::Visibility(*world, child).visible);
    EXPECT_EQ(Spark::Editor::CommandHistory::GetInstance().UndoCount(), std::size_t{1});
}
#endif
