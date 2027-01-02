/**
 * @file TestSDK12ServicesReal.cpp
 * @brief Verify SDK dispatch through the same registry used by the engine.
 */
#include "TestFramework.h"
#include "Core/EngineContext.h"
#include "Core/FaultIsolation.h"
#include "Graphics/GraphicsEngine.h"
#include "Graphics/WeatherSystem.h"
#include "Input/InputManager.h"
#include <Spark/NativeDiagnostics.h>
#include <Spark/NativeGraphics.h>
#include <Spark/NativeInput.h>
#include "Audio/MusicManager.h"
#include "Engine/Cinematic/Sequencer.h"
#include "Engine/Destruction/DestructionSystem.h"
#include "Engine/Dialogue/DialogueSystem.h"
#include "Engine/Replay/ReplaySystem.h"
#include "Engine/SaveSystem/SaveSystem.h"

#include <limits>
#include <memory>
#include <stdexcept>

TEST(SDK12Services_OwnerDetachReleasesModuleFunctionsBeforeUnload)
{
    Spark::DialogueSystem dialogue;
    Spark::WeatherSystem weather;
    int first = 0;
    int replacement = 0;
    auto bind = [&](int& owner)
    {
        auto lifetime = std::make_shared<int>(0);
        dialogue.RegisterCondition("condition", [lifetime](const std::string&) { return true; }, &owner);
        dialogue.RegisterEventAction("action", [lifetime](const std::string&) {}, &owner);
        weather.SetOnWeatherChanged([lifetime](Spark::WeatherType, Spark::WeatherType) {}, &owner);
        return std::weak_ptr<int>(lifetime);
    };
    auto oldCode = bind(first);
    auto newCode = bind(replacement);
    EXPECT_FALSE(oldCode.expired());
    EXPECT_FALSE(newCode.expired());
    dialogue.RemoveOwnedActions(&first);
    EXPECT_FALSE(oldCode.expired());
    weather.RemoveWeatherCallback(&first);
    EXPECT_TRUE(oldCode.expired());
    EXPECT_FALSE(newCode.expired());
    weather.RemoveWeatherCallback(&replacement);
    EXPECT_FALSE(newCode.expired());
    dialogue.RemoveOwnedActions(&replacement);
    EXPECT_TRUE(newCode.expired());
}

TEST(SDK12Services_RollbackRestoresPriorOwner)
{
    Spark::ModuleBindingSlot<std::function<int()>> slot;
    int original = 0;
    int candidate = 0;
    slot.Set(&original, [] { return 1; });
    slot.Set(&candidate, [] { return 2; });
    ASSERT_TRUE(slot.Current());
    EXPECT_EQ((*slot.Current())(), 2);
    slot.Remove(&candidate);
    ASSERT_TRUE(slot.Current());
    EXPECT_EQ((*slot.Current())(), 1);
    slot.Remove(&original);
    EXPECT_TRUE(slot.Current() == nullptr);
}

TEST(SDK12Services_NativeInputUsesTheHostSnapshot)
{
    InputManager host;
    Spark::NativeInput controls(host);
    controls.SetKeyHeld('W', true);
    const auto before = controls.GetInputFrameSequence();
    EXPECT_TRUE(controls.IsKeyDown('W'));
    host.Update();
    EXPECT_TRUE(controls.GetInputFrameSequence() > before);
    EXPECT_TRUE(controls.WasKeyPressed('W'));
    EXPECT_TRUE(controls.IsFrameKeyDown('W'));
    controls.SetKeyHeld('W', false);
    EXPECT_TRUE(controls.IsFrameKeyDown('W'));
    host.Update();
    EXPECT_TRUE(controls.WasKeyReleased('W'));
    EXPECT_FALSE(controls.IsFrameKeyDown('W'));
}

TEST(SDK12Services_BorrowGraphicsWithoutADevice)
{
    GraphicsEngine host;
    const Spark::NativeGraphics graphics(host);
    EXPECT_TRUE(graphics.GetDevice() == host.GetDevice());
    EXPECT_TRUE(graphics.GetContext() == host.GetContext());
    EXPECT_TRUE(graphics.Textures().has_value() == (host.GetTextureSystem() != nullptr));
    EXPECT_TRUE(graphics.Assets().has_value() == (host.GetAssetPipeline() != nullptr));
    EXPECT_EQ(graphics.GetWindowWidth(), host.GetWindowWidth());
    EXPECT_EQ(graphics.GetWindowHeight(), host.GetWindowHeight());
}

TEST(SDK12Services_DiagnosticsUseTheExistingFaultPolicy)
{
    using Spark::NativeDiagnostics;
    auto& faults = Spark::SubsystemFaultIsolator::GetInstance();
    constexpr auto name = "SDK12Services:Update";
    faults.ResetSubsystem(name);
    faults.SetMaxRetries(name, 1);
    const auto before = NativeDiagnostics::FaultCount();
    NativeDiagnostics::GuardedUpdate(name, [] { throw std::runtime_error("expected test fault"); });
    EXPECT_EQ(NativeDiagnostics::FaultCount(), before + 1);
    EXPECT_FALSE(faults.IsEnabled(name));
    bool ran = false;
    NativeDiagnostics::GuardedUpdate(name, [&] { ran = true; });
    EXPECT_FALSE(ran);
    faults.ResetSubsystem(name);
    NativeDiagnostics::GuardedUpdate(name, [&] { ran = true; });
    EXPECT_TRUE(ran);
    EXPECT_TRUE(NativeDiagnostics::CheckIndex("test", 0, 1));
}

TEST(SDK12Services_ResolveAndReleaseHostInstances)
{
    Spark::DialogueSystem dialogue;
    EngineContext host;
    Spark::IEngineContext& api = host;
    auto empty = [&]()
    {
        return !api.GetSaveService() && !api.GetDestructionService() && !api.GetDialogueService() &&
               !api.GetMusicService() && !api.GetSequenceService() && !api.GetReplayService();
    };
    EXPECT_TRUE(empty());

    host.SetDialogue(&dialogue);
    host.SetSaveSystem(&Spark::SaveSystem::GetInstance());
    host.SetMusic(&Spark::Audio::MusicManager::GetInstance());
    host.SetDestruction(&Spark::DestructionSystem::GetInstance());
    host.SetCinematic(&Spark::Cinematic::SequencerManager::GetInstance());
    host.SetReplay(&Spark::ReplaySystem::GetInstance());
    EXPECT_TRUE(api.GetDialogueService() == &dialogue);
    EXPECT_TRUE(api.GetSaveService() == &Spark::SaveSystem::GetInstance());
    EXPECT_TRUE(api.GetMusicService() == &Spark::Audio::MusicManager::GetInstance());
    EXPECT_TRUE(api.GetDestructionService() == &Spark::DestructionSystem::GetInstance());
    EXPECT_TRUE(api.GetSequenceService() == &Spark::Cinematic::SequencerManager::GetInstance());
    EXPECT_TRUE(api.GetReplayService() == &Spark::ReplaySystem::GetInstance());

    host.SetDialogue(nullptr);
    host.SetSaveSystem(nullptr);
    host.SetMusic(nullptr);
    host.SetDestruction(nullptr);
    host.SetCinematic(nullptr);
    host.SetReplay(nullptr);
    EXPECT_TRUE(empty());
}

TEST(SDK12Services_DialogueOwnsModuleContent)
{
    Spark::DialogueSystem dialogue;
    Spark::IDialogueService& api = dialogue;
    {
        Spark::DialogueNode node;
        node.id = "entrance";
        node.text = "Station online";
        api.RegisterDialogue("station", node.id, {node});
    }
    ASSERT_TRUE(api.StartConversation("station"));
    ASSERT_TRUE(dialogue.GetCurrentNode() != nullptr);
    EXPECT_EQ(dialogue.GetCurrentNode()->text, std::string("Station online"));
}

TEST(SDK12Services_SequenceOwnsTracksAndRejectsInvalidReplacement)
{
    using namespace Spark::Cinematic;
    auto& manager = SequencerManager::GetInstance();
    ISequenceService& api = manager;
    const std::string name = "SDK12ServicesSequence";
    ASSERT_TRUE(manager.GetSequence(name) == nullptr);
    struct Cleanup
    {
        SequencerManager& manager;
        const std::string& name;
        ~Cleanup() { manager.RemoveSequence(name); }
    } cleanup{manager, name};
    EXPECT_FALSE(api.SeekSequence(name, 1.0f));
    SequenceDefinition definition;
    definition.name = name;
    definition.eventTrack = "events";
    definition.events.push_back({3.0f, "entry", ""});
    ASSERT_TRUE(api.RegisterSequence(definition));
    definition.eventTrack.clear();
    EXPECT_FALSE(api.RegisterSequence(definition));
    definition.events.clear();
    auto* sequence = manager.GetSequence(name);
    ASSERT_TRUE(sequence != nullptr);
    EXPECT_EQ(sequence->GetTracks().size(), size_t{1});
    EXPECT_TRUE(api.SeekSequence(name, 1.0f));
    EXPECT_FALSE(api.SeekSequence(name, std::numeric_limits<float>::quiet_NaN()));
    EXPECT_EQ(sequence->GetCurrentPlaybackTime(), 1.0f);
    EXPECT_TRUE(api.SeekSequence(name, 4.0f));
    EXPECT_EQ(sequence->GetCurrentPlaybackTime(), 3.0f);
}
