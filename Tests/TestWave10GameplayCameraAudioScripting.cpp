// Regression coverage for gameplay, audio, scripting and companion services.
#include "TestFramework.h"

#include "../SparkConsole/src/CommandParser.h"
#include "../SparkConsole/src/PipeMessageFramer.h"
#include "../SparkServer/src/ServerHealth.h"
#include "Audio/AudioEngine.h"
#include "Audio/AudioMixer.h"
#include "Audio/HRTFProcessor.h"
#include "Audio/MusicManager.h"
#include "Audio/SoundEffect.h"
#include "Camera/CameraMath.h"
#include "Camera/SparkEngineCamera.h"
#include "Engine/Cinematic/Sequencer.h"
#include "Engine/Coroutine/CoroutineScheduler.h"
#include "Engine/DataTable/DataTableSystem.h"
#include "Engine/Dialogue/DialogueSystem.h"
#include "Engine/Modding/VirtualFileSystem.h"
#include "Engine/Scripting/VisualScriptCompiler.h"
#include "Engine/Scripting/VisualScriptGraphIO.h"
#include "Engine/Tween/TweenSystem.h"
#include "Input/GamepadInput.h"
#include "Input/InputActionSystem.h"
#include "Input/InputBindings.h"
#include "Input/InputManager.h"
#include "Input/PlatformInput.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

TEST(Wave10GameplayAudioScript_CameraInvalidAspectKeepsUsableProjection)
{
    SparkEngineCamera camera;
    camera.Initialize(0.0f);
    const auto state = camera.Console_GetState();
    EXPECT_TRUE(std::isfinite(state.aspectRatio) && state.aspectRatio > 0.0f);
    camera.Initialize(1.5f);
    camera.Initialize(-1.0f);
    camera.Initialize(std::numeric_limits<float>::infinity());
    EXPECT_TRUE(camera.Console_GetState().aspectRatio == 1.5f);
}

TEST(Wave10GameplayAudioScript_CameraDegenerateClippingPlanes)
{
    SparkEngineCamera camera;
    camera.Initialize(1.0f);
    camera.Console_SetClippingPlanes(0.25f, 500.0f);
    camera.Console_SetClippingPlanes(0.0f, 500.0f);
    camera.Console_SetClippingPlanes(2.0f, 1.0f);
    camera.Console_SetClippingPlanes(0.1f, std::numeric_limits<float>::infinity());
    const auto state = camera.Console_GetState();
    EXPECT_TRUE(state.nearPlane == 0.25f && state.farPlane == 500.0f);
    float fov = 0.0f, aspect = 0.0f, nearPlane = -1.0f, farPlane = -2.0f;
    Spark::CameraMath::SanitizeProjection(fov, aspect, nearPlane, farPlane);
    EXPECT_TRUE(fov > 0.0f && fov < 3.142f && aspect > 0.0f && nearPlane > 0.0f && farPlane > nearPlane);
}

TEST(Wave10GameplayAudioScript_CameraInvalidFovAndZoom)
{
    SparkEngineCamera camera;
    camera.Initialize(1.0f);
    camera.Console_SetFOV(75.0f);
    camera.Console_SetFOV(180.0f);
    camera.Console_SetFOV(std::numeric_limits<float>::quiet_NaN());
    camera.SetZoom(true);
    EXPECT_TRUE(std::isfinite(camera.Console_GetState().currentFov));
    camera.SetZoom(false);
    EXPECT_TRUE(std::abs(camera.Console_GetState().currentFov - 75.0f) < 0.001f);
}

TEST(Wave10GameplayAudioScript_CameraNonFiniteCommandsAreAtomic)
{
    SparkEngineCamera camera;
    camera.Initialize(1.0f);
    camera.Console_SetPosition(1, 2, 3);
    camera.Console_SetRotation(10, 20, 30);
    const float bad = std::numeric_limits<float>::quiet_NaN();
    camera.Console_SetPosition(0, bad, 0);
    camera.Console_SetRotation(90, bad, 0);
    camera.Console_LookAt(bad, 1, 1);
    camera.Console_SmoothMoveTo(8, 9, 10, bad);
    camera.Pitch(bad);
    camera.Yaw(bad);
    camera.Roll(bad);
    camera.MoveForward(bad);
    camera.Update(1.0f);
    const auto state = camera.Console_GetState();
    EXPECT_TRUE(state.position.x == 1.0f && state.position.y == 2.0f && state.position.z == 3.0f);
    EXPECT_TRUE(std::abs(state.rotation.x - 10.0f) < 0.001f && std::abs(state.rotation.y - 20.0f) < 0.001f);
    EXPECT_TRUE(std::abs(state.rotation.z - 30.0f) < 0.001f);
}

TEST(Wave10GameplayAudioScript_CameraPitchStopsAtBothPoles)
{
    SparkEngineCamera camera;
    camera.Initialize(1.0f);
    const float limitDegrees = DirectX::XMConvertToDegrees(DirectX::XM_PIDIV2 - 0.01f);
    camera.Console_SetRotation(150.0f, 0.0f, 0.0f);
    EXPECT_NEAR(camera.Console_GetState().rotation.x, limitDegrees, 0.001f);
    camera.Pitch(-10000.0f);
    EXPECT_NEAR(camera.Console_GetState().rotation.x, -limitDegrees, 0.001f);
    camera.Console_SetPosition(0, 0, 0);
    camera.Console_LookAt(0, -1, 0);
    EXPECT_NEAR(camera.Console_GetState().rotation.x, limitDegrees, 0.001f);
}

TEST(Wave10GameplayAudioScript_CameraSmoothStepIsPartitionIndependent)
{
    for (const int fps : {30, 60, 144})
    {
        SparkEngineCamera camera;
        camera.Initialize(1.0f);
        camera.Console_SetPosition(0, 0, 0);
        camera.Console_SmoothMoveTo(10, 0, 0, 1.0f);
        camera.Update(std::numeric_limits<float>::quiet_NaN());
        camera.Update(-1.0f);
        EXPECT_TRUE(camera.Console_GetState().position.x == 0.0f);
        for (int i = 0; i < fps / 2; ++i)
        {
            camera.Update(1.0f / fps);
        }
        EXPECT_NEAR(camera.GetPosition().x, 5.0f, 1e-4f);
        camera.Update(0.25f);
        EXPECT_NEAR(camera.GetPosition().x, 8.4375f, 1e-4f);
        EXPECT_TRUE(camera.IsTransitioning());
        camera.Update((std::numeric_limits<float>::max)());
        EXPECT_TRUE(camera.Console_GetState().position.x == 10.0f);
        EXPECT_FALSE(camera.IsTransitioning());
    }
}

TEST(Wave10GameplayAudioScript_CameraInstantMoveCancelsPreviousTransition)
{
    SparkEngineCamera camera;
    camera.Initialize(1.0f);
    camera.Console_SmoothMoveTo(10, 0, 0, 1.0f);
    camera.Console_SmoothMoveTo(4, 5, 6, 0.0f);
    EXPECT_TRUE(camera.Console_GetState().position.x == 4.0f);
    camera.Update(2.0f);
    EXPECT_TRUE(camera.Console_GetState().position.z == 6.0f);
}

TEST(Wave10GameplayAudioScript_ParserPreservesQuotedAndEmptyArguments)
{
    std::string command;
    CommandArgs args;
    EXPECT_TRUE(CommandParser::ParseCommandLine("say\t\"two words\" \"\" end", command, args));
    EXPECT_TRUE(command == "say" && args.size() == 3 && args[0] == "two words" && args[1].empty() && args[2] == "end");
}

TEST(Wave10GameplayAudioScript_ParserRejectsInvalidLinesWithoutPublishingPartialTokens)
{
    std::string command = "old";
    CommandArgs args{"unchanged"};
    for (const auto& line : {std::string("say \"unfinished"), std::string("say a\0b", 7), std::string("say \x1b[0m"),
                             std::string("one\ntwo"), std::string(PipeMessageFramer::kMaxLineBytes + 1, 'z')})
    {
        EXPECT_TRUE(!CommandParser::ParseCommandLine(line, command, args));
        EXPECT_TRUE(command == "old" && args.size() == 1 && args.front() == "unchanged");
    }
}

TEST(Wave10GameplayAudioScript_RegistryRejectsBadArgumentsAndKeepsState)
{
    CommandRegistry registry;
    registry.RegisterCommand("count", "", "", [n = 0](const CommandArgs&) mutable { return std::to_string(++n); });
    registry.RegisterCommand("bad\nname", "", "", [](const CommandArgs&) { return "bad"; });
    EXPECT_TRUE(!registry.HasCommand("bad\nname"));
    EXPECT_TRUE(registry.ExecuteCommand("count", {}) == "1");
    registry.ExecuteCommand("count", {std::string("x\0y", 3)});
    registry.ExecuteCommand("count", {std::string(PipeMessageFramer::kMaxLineBytes, 'x')});
    EXPECT_TRUE(registry.ExecuteCommand("count", {}) == "2");
}

TEST(Wave10GameplayAudioScript_FramerDrainsOversizeAndRecovers)
{
    PipeMessageFramer framer;
    const std::string boundary(PipeMessageFramer::kMaxLineBytes, 'x');
    EXPECT_TRUE(framer.Push(boundary + "\r").empty());
    const auto first = framer.Push("\n");
    EXPECT_TRUE(first.size() == 1 && first.front() == boundary);
    EXPECT_TRUE(framer.Push(boundary + "extra").empty());
    const auto next = framer.Push("suffix\nok\n");
    EXPECT_TRUE(next.size() == 2 && next[0] == PipeMessageFramer::kOversizedLineNotice && next[1] == "ok");
}

TEST(Wave10GameplayAudioScript_FramerRejectsEmbeddedControlsAcrossChunks)
{
    PipeMessageFramer framer;
    EXPECT_TRUE(framer.Push(std::string("abc\0", 4)).empty());
    const auto lines = framer.Push("def\nx\ry\n\x1b[2J\nvalid\r\n");
    EXPECT_TRUE(lines.size() == 4 && lines.back() == "valid");
    EXPECT_TRUE(lines.size() == 4 && lines[0] == PipeMessageFramer::kInvalidLineNotice && lines[1] == lines[0] &&
                lines[2] == lines[0]);
}

TEST(Wave10GameplayAudioScript_ServerTickRateRequiresFiniteBudget)
{
    using Spark::Server::IsValidTickRate;
    EXPECT_TRUE(!IsValidTickRate(0.0f) && !IsValidTickRate(std::numeric_limits<float>::quiet_NaN()));
    EXPECT_TRUE(!IsValidTickRate(std::numeric_limits<float>::infinity()) && !IsValidTickRate(1001.0f));
    EXPECT_TRUE(IsValidTickRate(1.0f) && IsValidTickRate(1000.0f));
}

TEST(Wave10GameplayAudioScript_VfsFiltersInvalidProviderListings)
{
    struct Provider final : Spark::IResourceProvider
    {
        bool Exists(const std::string&) const override { return false; }
        std::vector<uint8_t> ReadFile(const std::string&) const override { return {}; }
        std::string ReadTextFile(const std::string&) const override { return {}; }
        std::string GetProviderName() const override { return "wave10"; }
        std::vector<std::string> ListFiles(const std::string&, const std::string&) const override
        {
            return {"wave10/good", "wave10/good", "../invalid-wave10", std::string("bad\0name", 8)};
        }
    };
    auto& vfs = Spark::VirtualFileSystem::GetInstance();
    vfs.Mount("wave10-list", std::make_unique<Provider>(), Spark::MOD_PRIORITY);
    const auto files = vfs.ListFiles("wave10");
    vfs.Unmount("wave10-list");
    EXPECT_TRUE(std::count(files.begin(), files.end(), "wave10/good") == 1);
    EXPECT_TRUE(std::all_of(files.begin(), files.end(), Spark::IsVirtualPathSafe));
}

TEST(Wave10GameplayAudioScript_DataTableStrictUnicodeAndMissingId)
{
    Spark::Data::DataTable table("id");
    EXPECT_TRUE(table.LoadFromJSON("[{\"id\":\"good\",\"note\":\"\\uD83D\\uDE80\"}]"));
    EXPECT_TRUE(!table.LoadFromJSON("[{\"id\":\"\\uD83D\"}]"));
    EXPECT_TRUE(!table.LoadFromJSON(R"([{"other":"missing"}])"));
    EXPECT_TRUE(!table.LoadFromJSON("[{\"id\":\"dup\",\"\\u0069d\":\"dupe\"}]"));
    const auto* row = table.GetRow("good");
    EXPECT_TRUE(row && row->GetString("note") == "\xf0\x9f\x9a\x80");
}

TEST(Wave10GameplayAudioScript_DialogueChoiceWithMissingTargetTerminates)
{
    Spark::DialogueSystem dialogue;
    Spark::DialogueNode choice;
    choice.id = "choose";
    choice.type = Spark::DialogueNodeType::Choice;
    choice.choices.emplace_back().nextNodeId = "missing";
    dialogue.RegisterDialogue("choices", choice.id, {choice});
    EXPECT_TRUE(dialogue.StartConversation("choices"));
    EXPECT_TRUE(!dialogue.SelectChoice(1) && dialogue.IsConversationActive());
    EXPECT_TRUE(dialogue.SelectChoice(0) && !dialogue.IsConversationActive());
}

namespace
{
    void Wave10AudioPut16(std::vector<BYTE>& bytes, size_t offset, std::uint16_t value)
    {
        bytes[offset] = static_cast<BYTE>(value);
        bytes[offset + 1] = static_cast<BYTE>(value >> 8u);
    }

    void Wave10AudioPut32(std::vector<BYTE>& bytes, size_t offset, std::uint32_t value)
    {
        for (size_t i = 0; i < 4; ++i)
        {
            bytes[offset + i] = static_cast<BYTE>(value >> (i * 8u));
        }
    }

    std::vector<BYTE> Wave10AudioWav()
    {
        std::vector<BYTE> bytes(48, 0);
        const char riff[] = "RIFF";
        const char wave[] = "WAVEfmt ";
        std::copy_n(riff, 4, bytes.begin());
        std::copy_n(wave, 8, bytes.begin() + 8);
        Wave10AudioPut32(bytes, 4, 40);
        Wave10AudioPut32(bytes, 16, 16);
        Wave10AudioPut16(bytes, 20, 1);
        Wave10AudioPut16(bytes, 22, 1);
        Wave10AudioPut32(bytes, 24, 48000);
        Wave10AudioPut32(bytes, 28, 96000);
        Wave10AudioPut16(bytes, 32, 2);
        Wave10AudioPut16(bytes, 34, 16);
        const char data[] = "data";
        std::copy_n(data, 4, bytes.begin() + 36);
        Wave10AudioPut32(bytes, 40, 4);
        return bytes;
    }

    bool Wave10AudioFinite(const std::vector<float>& samples)
    {
        return std::all_of(samples.begin(), samples.end(), [](float sample) { return std::isfinite(sample); });
    }
} // namespace

TEST(Wave10GameplayAudioScript_MixerRejectsSelfParent)
{
    Spark::Audio::AudioMixer mixer;
    mixer.CreateBus("self", "self");
    EXPECT_TRUE(mixer.GetBusNames().empty());
    EXPECT_TRUE(mixer.GetEffectiveBusVolume("self") == 0.0f);
}

TEST(Wave10GameplayAudioScript_MixerRejectsForwardReferenceCycle)
{
    Spark::Audio::AudioMixer mixer;
    mixer.CreateBus("A", "B");
    mixer.CreateBus("B", "A");
    EXPECT_TRUE(mixer.GetBusNames().size() == 1);
    EXPECT_TRUE(mixer.GetEffectiveBusVolume("A") == 1.0f);
    EXPECT_TRUE(mixer.GetEffectiveBusVolume("B") == 0.0f);
}

TEST(Wave10GameplayAudioScript_MixerCycleRejectionPreservesExistingBuses)
{
    Spark::Audio::AudioMixer mixer;
    mixer.CreateBus("root", "");
    mixer.CreateBus("child", "root");
    mixer.SetBusVolume("root", 0.5f);
    mixer.SetBusVolume("child", 0.5f);
    mixer.CreateBus("root", "child");
    EXPECT_TRUE(std::abs(mixer.GetEffectiveBusVolume("child") - 0.25f) < 1e-6f);
    EXPECT_TRUE(mixer.GetBusVolume("root") == 0.5f);
}

TEST(Wave10GameplayAudioScript_MixerNonFiniteGainMutes)
{
    Spark::Audio::AudioMixer mixer;
    mixer.CreateBus("root", "");
    mixer.SetBusVolume("root", std::numeric_limits<float>::quiet_NaN());
    EXPECT_TRUE(mixer.GetEffectiveBusVolume("root") == 0.0f);
    mixer.SetBusVolume("root", std::numeric_limits<float>::infinity());
    EXPECT_TRUE(mixer.GetBusVolume("root") == 0.0f);
    mixer.SetBusVolume("root", 5.0f);
    EXPECT_TRUE(mixer.GetBusVolume("root") == 1.0f);
}

TEST(Wave10GameplayAudioScript_HrtfRejectsInvalidRatesAndRadius)
{
    Spark::Audio::HRTFProcessor hrtf;
    EXPECT_TRUE(!hrtf.Initialize(0));
    EXPECT_TRUE(!hrtf.Initialize(static_cast<std::uint32_t>(-1)));
    EXPECT_TRUE(!hrtf.Initialize(48000, std::numeric_limits<float>::quiet_NaN()));
    EXPECT_TRUE(hrtf.Initialize(48000));
    EXPECT_TRUE(!hrtf.Initialize(48000, -1.0f));
    EXPECT_TRUE(!hrtf.IsInitialized());
}

TEST(Wave10GameplayAudioScript_HrtfCoincidentSourceFinite)
{
    Spark::Audio::HRTFProcessor hrtf;
    EXPECT_TRUE(hrtf.Initialize(48000));
    hrtf.SetSource({0.0f, 0.0f, 0.0f});
    const auto output = hrtf.Process(std::vector<float>(1024, 0.25f));
    EXPECT_TRUE(output.size() == 2048);
    EXPECT_TRUE(Wave10AudioFinite(output));
    EXPECT_TRUE(hrtf.GetLastState().distance == 0.0f);
    EXPECT_TRUE(hrtf.GetLastState().azimuth == 0.0f);
    EXPECT_TRUE(hrtf.GetLastState().itdSamples == 0);
}

TEST(Wave10GameplayAudioScript_HrtfRejectsNonFinitePoseAndSamples)
{
    Spark::Audio::HRTFProcessor hrtf;
    EXPECT_TRUE(hrtf.Initialize(48000));
    hrtf.SetListener({}, {std::numeric_limits<float>::quiet_NaN(), 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f});
    hrtf.SetSource({std::numeric_limits<float>::infinity(), 0.0f, 0.0f});
    auto output = hrtf.Process(std::vector<float>(128, std::numeric_limits<float>::quiet_NaN()));
    EXPECT_TRUE(Wave10AudioFinite(output));
    EXPECT_TRUE(std::all_of(output.begin(), output.end(), [](float sample) { return sample == 0.0f; }));
    EXPECT_TRUE(hrtf.GetLastState().distance == 1.0f);
    hrtf.SetMasterGain(std::numeric_limits<float>::quiet_NaN());
    output = hrtf.Process(std::vector<float>(128, 0.5f));
    EXPECT_TRUE(Wave10AudioFinite(output));
    EXPECT_TRUE(hrtf.GetLastState().leftGain == 0.0f);
}

TEST(Wave10GameplayAudioScript_HrtfDegenerateBasisAndExtremePositionsFinite)
{
    Spark::Audio::HRTFProcessor hrtf;
    EXPECT_TRUE(hrtf.Initialize(48000));
    const float large = (std::numeric_limits<float>::max)();
    hrtf.SetListener({-large, -large, -large}, {0.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
    hrtf.SetSource({large, large, large});
    EXPECT_TRUE(Wave10AudioFinite(hrtf.Process(std::vector<float>(128, 0.25f))));
    EXPECT_TRUE(std::isfinite(hrtf.GetLastState().distance));
    EXPECT_TRUE(std::isfinite(hrtf.GetLastState().azimuth));
    EXPECT_TRUE(std::isfinite(hrtf.GetLastState().elevation));
}

TEST(Wave10GameplayAudioScript_MusicZeroAndNanDurationCompleteImmediately)
{
    auto& music = Spark::Audio::MusicManager::GetInstance();
    music.Shutdown();
    music.Initialize();
    Spark::Audio::MusicTrack first{};
    first.name = "wave10-first";
    Spark::Audio::MusicTrack second{};
    second.name = "wave10-second";
    music.RegisterTrack(first);
    music.RegisterTrack(second);
    float receivedDuration = -1.0f;
    Spark::Audio::MusicManager::BackendCallbacks backend;
    backend.play = [&receivedDuration](const Spark::Audio::MusicTrack&, float duration)
    { receivedDuration = duration; };
    music.SetBackendCallbacks(std::move(backend));
    music.Play(first.name, 0.0f);
    music.CrossfadeTo(second.name, 0.0f);
    EXPECT_TRUE(music.GetCurrentTrackName() == second.name);
    EXPECT_TRUE(receivedDuration == 0.0f);
    music.CrossfadeTo(first.name, std::numeric_limits<float>::quiet_NaN());
    EXPECT_TRUE(music.GetCurrentTrackName() == first.name);
    EXPECT_TRUE(receivedDuration == 0.0f);
    music.CrossfadeTo(second.name, -1.0f);
    EXPECT_TRUE(music.GetCurrentTrackName() == second.name);
    EXPECT_TRUE(receivedDuration == 0.0f);
    music.Shutdown();
}

TEST(Wave10GameplayAudioScript_MusicCrossfadeRejectsNanDtAndClampsSpike)
{
    auto& music = Spark::Audio::MusicManager::GetInstance();
    music.Shutdown();
    music.Initialize();
    Spark::Audio::MusicTrack first{};
    first.name = "wave10-first";
    Spark::Audio::MusicTrack second{};
    second.name = "wave10-second";
    music.RegisterTrack(first);
    music.RegisterTrack(second);
    music.Play(first.name, 0.0f);
    music.CrossfadeTo(second.name, 2.0f);
    music.Update(std::numeric_limits<float>::quiet_NaN());
    music.Update(-1.0f);
    EXPECT_TRUE(music.GetCurrentTrackName() == first.name);
    music.Update(0.5f);
    EXPECT_TRUE(music.GetCurrentTrackName() == first.name);
    music.Update((std::numeric_limits<float>::max)());
    EXPECT_TRUE(music.GetCurrentTrackName() == second.name);
    EXPECT_TRUE(music.Console_GetStatus().find("Crossfading") == std::string::npos);
    music.Shutdown();
}

TEST(Wave10GameplayAudioScript_WavValidPcmLoads)
{
    auto bytes = Wave10AudioWav();
    SoundEffect sound;
    EXPECT_TRUE(SUCCEEDED(sound.LoadFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))));
    EXPECT_TRUE(sound.IsLoaded());
    EXPECT_TRUE(sound.GetDataSize() == 4);
    EXPECT_TRUE(sound.GetChannels() == 1);
    EXPECT_TRUE(sound.GetSampleRate() == 48000);
    EXPECT_TRUE(std::abs(sound.GetDuration() - 4.0f / 96000.0f) < 1e-8f);
}

TEST(Wave10GameplayAudioScript_WavRejectsTruncationAndNull)
{
    auto bytes = Wave10AudioWav();
    SoundEffect sound;
    EXPECT_TRUE(FAILED(sound.LoadFromMemory(nullptr, 48)));
    for (size_t size = 0; size < bytes.size(); ++size)
    {
        EXPECT_TRUE(FAILED(sound.LoadFromMemory(bytes.data(), static_cast<DWORD>(size))));
        EXPECT_TRUE(!sound.IsLoaded());
    }
}

TEST(Wave10GameplayAudioScript_WavRejectsSignaturesAndContainerExtent)
{
    SoundEffect sound;
    auto bytes = Wave10AudioWav();
    bytes[0] = 'X';
    EXPECT_TRUE(FAILED(sound.LoadFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))));
    bytes = Wave10AudioWav();
    bytes[8] = 'X';
    EXPECT_TRUE(FAILED(sound.LoadFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))));
    bytes = Wave10AudioWav();
    Wave10AudioPut32(bytes, 4, 0xffffffffu);
    EXPECT_TRUE(FAILED(sound.LoadFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))));
    Wave10AudioPut32(bytes, 4, 28);
    EXPECT_TRUE(FAILED(sound.LoadFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))));
}

TEST(Wave10GameplayAudioScript_WavRejectsChannelRateAndAlignment)
{
    SoundEffect sound;
    auto bytes = Wave10AudioWav();
    Wave10AudioPut16(bytes, 22, 0);
    EXPECT_TRUE(FAILED(sound.LoadFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))));
    bytes = Wave10AudioWav();
    Wave10AudioPut32(bytes, 24, 0);
    EXPECT_TRUE(FAILED(sound.LoadFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))));
    bytes = Wave10AudioWav();
    Wave10AudioPut16(bytes, 22, 0xffffu);
    Wave10AudioPut16(bytes, 32, 0xfffeu);
    EXPECT_TRUE(FAILED(sound.LoadFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))));
    bytes = Wave10AudioWav();
    Wave10AudioPut16(bytes, 32, 0);
    EXPECT_TRUE(FAILED(sound.LoadFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))));
}

TEST(Wave10GameplayAudioScript_WavRejectsOverflowChunkAndTrailingPartialHeader)
{
    SoundEffect sound;
    auto bytes = Wave10AudioWav();
    Wave10AudioPut32(bytes, 40, 0xffffffffu);
    EXPECT_TRUE(FAILED(sound.LoadFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))));
    bytes = Wave10AudioWav();
    Wave10AudioPut32(bytes, 16, 0xffffffffu);
    EXPECT_TRUE(FAILED(sound.LoadFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))));
    bytes = Wave10AudioWav();
    bytes.push_back('x');
    Wave10AudioPut32(bytes, 4, static_cast<std::uint32_t>(bytes.size() - 8));
    EXPECT_TRUE(FAILED(sound.LoadFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))));
    EXPECT_TRUE(!sound.IsLoaded());
}

TEST(Wave10GameplayAudioScript_WavRejectsFloatNanSamples)
{
    auto bytes = Wave10AudioWav();
    Wave10AudioPut16(bytes, 20, 3);
    Wave10AudioPut16(bytes, 34, 32);
    Wave10AudioPut16(bytes, 32, 4);
    Wave10AudioPut32(bytes, 28, 192000);
    Wave10AudioPut32(bytes, 44, 0x7fc00000u);
    SoundEffect sound;
    EXPECT_TRUE(FAILED(sound.LoadFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))));
    Wave10AudioPut32(bytes, 44, 0x3f000000u);
    EXPECT_TRUE(SUCCEEDED(sound.LoadFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))));
    EXPECT_TRUE(sound.GetBitsPerSample() == 32);
}

TEST(Wave10GameplayAudioScript_RadialDeadzoneRescales)
{
    const auto stick = GamepadInput::ProcessRadialDeadZone(0.6f, 0.0f, 0.2f);
    EXPECT_TRUE(std::abs(stick.x - 0.5f) < 0.00001f);
    EXPECT_TRUE(stick.y == 0.0f);
}

TEST(Wave10GameplayAudioScript_RadialDeadzoneRejectsReversedBounds)
{
    const auto equal = GamepadInput::ProcessRadialDeadZone(1.0f, 0.0f, 1.0f, 1.0f);
    const auto reversed = GamepadInput::ProcessRadialDeadZone(1.0f, 0.0f, 0.9f, 0.2f);
    EXPECT_TRUE(equal.x == 0.0f && equal.y == 0.0f);
    EXPECT_TRUE(reversed.x == 0.0f && reversed.y == 0.0f);
}

TEST(Wave10GameplayAudioScript_RadialDeadzoneRejectsNaNAxes)
{
    const auto invalid = GamepadInput::ProcessRadialDeadZone(std::numeric_limits<float>::quiet_NaN(), 0.1f, 0.2f);
    const auto diagonal = GamepadInput::ProcessRadialDeadZone(1.0f, 1.0f, 0.2f);
    EXPECT_TRUE(invalid.x == 0.0f && invalid.y == 0.0f);
    EXPECT_TRUE(std::abs(std::hypot(diagonal.x, diagonal.y) - 1.0f) < 0.00001f);
}

TEST(Wave10GameplayAudioScript_BindingConfigRejectsWholeMalformedDocument)
{
    Spark::Input::InputActionMap map;
    map.RegisterAction("Jump", Spark::Input::PlatformKeyCode::Space);
    map.LoadFromConfig(R"({"Jump":{"primary":1,"secondary":0,"deadzone":0.2},)"
                       R"("Bad":{"primary":2garbage,"secondary":0,"deadzone":0.2}})");
    EXPECT_TRUE(map.GetAction("Jump") && map.GetAction("Jump")->primaryKey == Spark::Input::PlatformKeyCode::Space);
    EXPECT_TRUE(map.GetAction("Bad") == nullptr);
}

TEST(Wave10GameplayAudioScript_BindingConfigRejectsNonFiniteAndOverflow)
{
    Spark::Input::InputActionMap map;
    map.RegisterAction("Jump", Spark::Input::PlatformKeyCode::Space);
    map.LoadFromConfig(R"({"Jump":{"primary":65537,"secondary":0,"deadzone":0.2}})");
    EXPECT_TRUE(map.GetAction("Jump") && map.GetAction("Jump")->primaryKey == Spark::Input::PlatformKeyCode::Space);
    map.LoadFromConfig(R"({"Jump":{"primary":1,"secondary":0,"deadzone":nan}})");
    EXPECT_TRUE(map.GetAction("Jump") && map.GetAction("Jump")->primaryKey == Spark::Input::PlatformKeyCode::Space);
}

TEST(Wave10GameplayAudioScript_BindingConfigRoundTripsEscapedName)
{
    Spark::Input::InputActionMap first;
    first.RegisterAction("Jump\\\"quoted", Spark::Input::PlatformKeyCode::Space);
    Spark::Input::InputActionMap second;
    second.LoadFromConfig(first.SaveToConfig());
    const auto* action = second.GetAction("Jump\\\"quoted");
    EXPECT_TRUE(action != nullptr);
    EXPECT_TRUE(action && action->primaryKey == Spark::Input::PlatformKeyCode::Space);
}

TEST(Wave10GameplayAudioScript_InputManagerReentrantCallbackReplacement)
{
    InputManager input;
    int first = 0;
    int second = 0;
    input.Console_RegisterStateCallback(
        [&]()
        {
            ++first;
            input.Console_RegisterStateCallback([&]() { ++second; });
        });
    input.Console_SetMouseSensitivity(2.0f);
    input.Console_SetMouseSensitivity(3.0f);
    EXPECT_TRUE(first == 1 && second == 1);
}

TEST(Wave10GameplayAudioScript_InputManagerPreservesMutableCallbackState)
{
    InputManager input;
    int count = 0;
    input.Console_RegisterStateCallback([&, local = 0]() mutable { count = ++local; });
    input.Console_SetMouseSensitivity(2.0f);
    input.Console_SetMouseSensitivity(3.0f);
    EXPECT_TRUE(count == 2);
}

TEST(Wave10GameplayAudioScript_BindingListenerRegistersDuringDispatch)
{
    Spark::InputBindingManager input;
    int first = 0;
    int added = 0;
    input.OnBindingChanged(
        [&](const std::string&, const Spark::InputBinding&)
        {
            ++first;
            input.OnBindingChanged([&](const std::string&, const Spark::InputBinding&) { ++added; });
        });
    input.SetBinding("Jump", Spark::InputBinding{32});
    EXPECT_TRUE(first == 1 && added == 0);
    input.SetBinding("Jump", Spark::InputBinding{33});
    EXPECT_TRUE(first == 2 && added == 1);
}

TEST(Wave10GameplayAudioScript_InputActionProviderUnregistersDuringEvaluation)
{
    auto& input = Spark::Input::InputActionSystem::GetInstance();
    input.Initialize();
    input.RegisterAction("Jump", Spark::Input::ActionType::Button);
    input.BindKey("Jump", 32, Spark::Input::InputTrigger::Held);
    input.SetKeyStateProviders(
        [&](int)
        {
            input.UnregisterAction("Jump");
            input.RegisterAction("Created", Spark::Input::ActionType::Button);
            input.Update();
            return true;
        },
        {}, {});
    input.Update();
    EXPECT_TRUE(input.GetActionCount() == 1);
    EXPECT_TRUE(!input.IsActionActive("Created"));
    input.SetKeyStateProviders({}, {}, {});
    input.Shutdown();
}

TEST(Wave10GameplayAudioScript_CoroutineReentrantCancelAndCreate)
{
    auto& scheduler = Spark::CoroutineScheduler::GetInstance();
    scheduler.StopAll();
    int calls = 0;
    scheduler.StartCoroutine("first")
        .Do(
            [&]()
            {
                ++calls;
                scheduler.StopCoroutine("first");
                scheduler.StartCoroutine("next").Do([&]() { calls += 10; });
                scheduler.Update(0.1f);
            })
        .Do([&]() { calls += 100; });
    scheduler.Update(0.1f);
    EXPECT_TRUE(calls == 1 && scheduler.IsRunning("next"));
    scheduler.Update(0.1f);
    EXPECT_TRUE(calls == 11 && scheduler.ActiveCount() == 0);
    scheduler.StopAll();
}

TEST(Wave10GameplayAudioScript_CoroutineInvalidWaitAndDelta)
{
    Spark::WaitForSeconds nan(std::numeric_limits<float>::quiet_NaN());
    Spark::WaitForSeconds negative(-1.0f);
    Spark::WaitForSeconds positive(1.0f);
    EXPECT_TRUE(nan.IsReady(0.0f) && negative.IsReady(0.0f));
    EXPECT_TRUE(!positive.IsReady(std::numeric_limits<float>::quiet_NaN()));
    EXPECT_TRUE(!positive.IsReady(-1.0f));
    EXPECT_TRUE(positive.IsReady(1.0f));
}

TEST(Wave10GameplayAudioScript_TweenZeroDurationCompletesOnce)
{
    auto& tweens = Spark::TweenSystem::GetInstance();
    tweens.Initialize();
    float target = 1.0f;
    int completed = 0;
    const auto handle = tweens.TweenFloat(target, 1.0f, 7.0f, 0.0f);
    tweens.Get(handle)->OnComplete([&]() { ++completed; });
    tweens.Update(0.0f);
    tweens.Update(0.0f);
    EXPECT_TRUE(target == 7.0f && completed == 1);
    EXPECT_TRUE(tweens.GetActiveTweenCount() == 0);
    tweens.Shutdown();
}

TEST(Wave10GameplayAudioScript_TweenRejectsNaNDelta)
{
    auto& tweens = Spark::TweenSystem::GetInstance();
    tweens.Initialize();
    float target = 0.0f;
    const auto handle = tweens.TweenFloat(target, 0.0f, 1.0f, 1.0f);
    tweens.Update(std::numeric_limits<float>::quiet_NaN());
    EXPECT_TRUE(target == 0.0f && tweens.Get(handle)->GetElapsed() == 0.0f);
    tweens.Update(0.5f);
    EXPECT_TRUE(std::abs(target - 0.5f) < 0.00001f);
    tweens.Shutdown();
}

TEST(Wave10GameplayAudioScript_TweenCompletionCreatesAndRecursivelyUpdates)
{
    auto& tweens = Spark::TweenSystem::GetInstance();
    tweens.Initialize();
    int calls = 0;
    const auto handle = tweens.Create(0.0f, {});
    tweens.Get(handle)->OnComplete(
        [&]()
        {
            ++calls;
            tweens.CancelAll();
            const auto next = tweens.Create(0.0f, {});
            tweens.Get(next)->OnComplete([&]() { calls += 10; });
            tweens.Update(1.0f);
        });
    tweens.Update(0.0f);
    EXPECT_TRUE(calls == 1 && tweens.GetActiveTweenCount() == 1);
    tweens.Update(0.0f);
    EXPECT_TRUE(calls == 11 && tweens.GetActiveTweenCount() == 0);
    tweens.Shutdown();
}

TEST(Wave10GameplayAudioScript_TweenMutableUpdatePersists)
{
    auto& tweens = Spark::TweenSystem::GetInstance();
    tweens.Initialize();
    int count = 0;
    tweens.Create(1.0f, [&, local = 0](float) mutable { count = ++local; });
    tweens.Update(0.1f);
    tweens.Update(0.1f);
    EXPECT_TRUE(count == 2);
    tweens.Shutdown();
}

namespace Spark
{
    struct TweenInstanceTestAccess
    {
        static int32_t& CurrentLoop(TweenInstance& tween) { return tween.m_currentLoop; }
    };
} // namespace Spark

TEST(Wave10GameplayAudioScript_TweenUnlimitedLoopsKeepMovingAtCounterLimit)
{
    auto& tweens = Spark::TweenSystem::GetInstance();
    tweens.Initialize();
    constexpr int32_t limit = std::numeric_limits<int32_t>::max();
    for (auto mode : {Spark::LoopMode::Loop, Spark::LoopMode::PingPong})
    {
        float value = 0.0f;
        const auto handle = tweens.TweenFloat(value, 0.0f, 1.0f, 1.0f);
        auto* tween = tweens.Get(handle);
        ASSERT_TRUE(tween != nullptr);
        tween->SetLoop(mode, -1);
        Spark::TweenInstanceTestAccess::CurrentLoop(*tween) = limit - 1;
        tweens.Update(0.0f);
        tweens.Update(1.0f);
        EXPECT_EQ(1.0f, value);
        tweens.Update(0.25f);
        EXPECT_EQ(mode == Spark::LoopMode::PingPong ? 0.75f : 0.25f, value);
        tweens.Update(0.75f);
        EXPECT_EQ(mode == Spark::LoopMode::PingPong ? 0.0f : 1.0f, value);
        tweens.Update(0.25f);
        EXPECT_EQ(0.25f, value);
        ASSERT_TRUE(tweens.Get(handle) != nullptr);
        EXPECT_EQ(limit, Spark::TweenInstanceTestAccess::CurrentLoop(*tween));
        tween->Restart();
        EXPECT_EQ(0, Spark::TweenInstanceTestAccess::CurrentLoop(*tween));
        tweens.Update(0.5f);
        EXPECT_EQ(0.5f, value);
        tweens.Cancel(handle);
    }
    tweens.Shutdown();
}

TEST(Wave10GameplayAudioScript_TweenFiniteLoopCompletesExactlyAtCounterLimit)
{
    auto& tweens = Spark::TweenSystem::GetInstance();
    tweens.Initialize();
    constexpr int32_t limit = std::numeric_limits<int32_t>::max();
    int completed = 0;
    const auto handle = tweens.Create(1.0f, {});
    auto* tween = tweens.Get(handle);
    ASSERT_TRUE(tween != nullptr);
    tween->SetLoop(Spark::LoopMode::PingPong, limit).OnComplete([&]() { ++completed; });
    Spark::TweenInstanceTestAccess::CurrentLoop(*tween) = limit - 2;
    tweens.Update(1.0f);
    EXPECT_EQ(0, completed);
    tweens.Update(1.0f);
    EXPECT_EQ(1, completed);
    EXPECT_TRUE(tweens.Get(handle) == nullptr);
    tweens.Shutdown();
}

TEST(Wave10GameplayAudioScript_SequencerCoincidentKeysSnapToLastValue)
{
    Spark::Cinematic::EntityPropertyTrack track;
    track.AddKeyframe({0.0f, 1.0f});
    track.AddKeyframe({0.0f, 9.0f});
    EXPECT_TRUE(track.GetKeyframes().size() == 1);
    EXPECT_TRUE(track.Evaluate(0.0f) == 9.0f && std::isfinite(track.Evaluate(0.0f)));
}

TEST(Wave10GameplayAudioScript_SequencerRejectsNaNDeltaAndTimelineKey)
{
    Spark::Cinematic::Sequence sequence("wave10");
    auto* track = sequence.AddEntityPropertyTrack("value", 0, "position.x");
    track->AddKeyframe({1.0f, 2.0f});
    track->AddKeyframe({std::numeric_limits<float>::quiet_NaN(), 3.0f});
    sequence.Play();
    sequence.Update(std::numeric_limits<float>::quiet_NaN());
    EXPECT_TRUE(sequence.GetCurrentPlaybackTime() == 0.0f);
    EXPECT_TRUE(sequence.GetDuration() == 1.0f);
}

TEST(Wave10GameplayAudioScript_SequencerEventCanRemoveCurrentSequence)
{
    auto& manager = Spark::Cinematic::SequencerManager::GetInstance();
    manager.ClearSequences();
    auto* sequence = manager.CreateSequence("wave10_remove");
    sequence->AddEventTrack("event")->AddCue({0.0f, "remove", ""});
    int calls = 0;
    sequence->SetEventCallback(
        [&](const std::string&, const std::string&)
        {
            ++calls;
            manager.RemoveSequence("wave10_remove");
            manager.Update(0.0f);
        });
    sequence->Play();
    manager.Update(0.0f);
    EXPECT_TRUE(calls == 1 && manager.GetSequence("wave10_remove") == nullptr);
    manager.ClearSequences();
}

TEST(Wave10GameplayAudioScript_SequencerCompletionCallbackRestarts)
{
    Spark::Cinematic::Sequence sequence("wave10_restart");
    sequence.AddEventTrack("event")->AddCue({0.0f, "restart", ""});
    int calls = 0;
    sequence.SetEventCallback(
        [&](const std::string&, const std::string&)
        {
            ++calls;
            sequence.Play();
            sequence.Update(0.0f);
        });
    sequence.Play();
    sequence.Update(0.0f);
    EXPECT_TRUE(calls == 1);
    EXPECT_TRUE(sequence.GetPlayState() == Spark::Cinematic::SequencePlayState::Playing);
    sequence.Update(0.0f);
    EXPECT_TRUE(calls == 2);
}

TEST(Wave10GameplayAudioScript_TweenReverseZeroDurationCompletesDespiteLoop)
{
    auto& tweens = Spark::TweenSystem::GetInstance();
    tweens.Initialize();
    float value = 0.0f;
    int completed = 0;
    const auto handle = tweens.TweenFloat(value, 0.0f, 5.0f, 0.0f);
    tweens.Get(handle)->SetPlayRate(-1.0f).SetLoop(Spark::LoopMode::PingPong).OnComplete([&]() { ++completed; });
    tweens.Update(0.0f);
    EXPECT_TRUE(value == 5.0f && completed == 1 && tweens.GetActiveTweenCount() == 0);
    tweens.Shutdown();
}

TEST(Wave10GameplayAudioScript_TweenThrowAfterRehashRetiresSafely)
{
    auto& tweens = Spark::TweenSystem::GetInstance();
    tweens.Initialize();
    const auto handle = tweens.Create(1.0f,
                                      [&](float)
                                      {
                                          for (int i = 0; i < 1024; ++i)
                                          {
                                              tweens.Create(10.0f, {});
                                          }
                                          throw 1;
                                      });
    tweens.Update(0.1f);
    EXPECT_TRUE(tweens.Get(handle) == nullptr);
    EXPECT_TRUE(tweens.GetActiveTweenCount() == 1024);
    tweens.Shutdown();
}

namespace
{
    Spark::Scripting::VisualScriptGraph Wave10ScriptStartGraph()
    {
        Spark::Scripting::VisualScriptGraph graph;
        Spark::Scripting::ScriptNode start;
        start.id = 1;
        start.type = Spark::Scripting::ScriptNodeType::OnStart;
        Spark::Scripting::ScriptPin execution;
        execution.kind = Spark::Scripting::PinKind::Execution;
        start.outputs.push_back(execution);
        graph.nodes.push_back(start);
        return graph;
    }
} // namespace

TEST(Wave10GameplayAudioScript_CompilerRejectsMissingNode)
{
    auto graph = Wave10ScriptStartGraph();
    graph.connections.push_back({1, 0, 42, 0});
    const auto result = Spark::Scripting::VisualScriptCompiler::Compile(graph);
    EXPECT_TRUE(!result.success && !result.errors.empty() && result.angelScriptSource.empty());
}

TEST(Wave10GameplayAudioScript_CompilerRejectsPinOverflow)
{
    auto graph = Wave10ScriptStartGraph();
    auto target = graph.nodes.front();
    target.id = 2;
    target.inputs = target.outputs;
    graph.nodes.push_back(target);
    graph.connections.push_back({1, 99, 2, 0});
    EXPECT_TRUE(!Spark::Scripting::VisualScriptCompiler::Compile(graph).success);
}

TEST(Wave10GameplayAudioScript_CompilerRejectsNonFiniteLiteral)
{
    auto graph = Wave10ScriptStartGraph();
    graph.nodes.front().outputs.front().defaultValue[0] = std::numeric_limits<float>::quiet_NaN();
    EXPECT_TRUE(!Spark::Scripting::VisualScriptCompiler::Compile(graph).success);
}

TEST(Wave10GameplayAudioScript_CompilerChecksDataCyclesAtPointOfUse)
{
    auto graph = Wave10ScriptStartGraph();
    Spark::Scripting::ScriptNode producer;
    producer.id = 2;
    producer.type = Spark::Scripting::ScriptNodeType::Negate;
    producer.inputs.emplace_back();
    producer.outputs.emplace_back();
    graph.nodes.push_back(producer);
    producer.id = 3;
    graph.nodes.push_back(producer);
    graph.connections = {{2, 0, 3, 0}, {3, 0, 2, 0}};

    // A draft can compile without using disconnected data. A saved graph must be acyclic.
    EXPECT_TRUE(Spark::Scripting::VisualScriptCompiler::Compile(graph).success);
    const auto parsed =
        Spark::Scripting::VisualScriptGraphIO::Parse(Spark::Scripting::VisualScriptGraphIO::Serialize(graph));
    EXPECT_TRUE(!parsed && parsed.error().find("Data cycle") != std::string::npos);

    Spark::Scripting::ScriptNode consumer;
    consumer.id = 4;
    consumer.type = Spark::Scripting::ScriptNodeType::SetVariable;
    consumer.inputs = {graph.nodes.front().outputs.front(), producer.outputs.front()};
    consumer.properties["name"] = "value";
    graph.variables.push_back({"value", Spark::Scripting::PinKind::Float, "0.0f"});
    graph.nodes.push_back(consumer);
    graph.connections.push_back({1, 0, 4, 0});
    graph.connections.push_back({2, 0, 4, 1});
    const auto result = Spark::Scripting::VisualScriptCompiler::Compile(graph);
    EXPECT_TRUE(!result.success && !result.errors.empty() &&
                result.errors.front().find("Data cycle") != std::string::npos);
}

TEST(Wave10GameplayAudioScript_CompilerRejectsOverflowVariable)
{
    auto graph = Wave10ScriptStartGraph();
    graph.variables.push_back({"value", Spark::Scripting::PinKind::Float, "1e9999f"});
    EXPECT_TRUE(!Spark::Scripting::VisualScriptCompiler::Compile(graph).success);
    graph.variables.front().defaultValue = "0.125f";
    EXPECT_TRUE(Spark::Scripting::VisualScriptCompiler::Compile(graph).success);
}

TEST(Wave10GameplayAudioScript_GraphIORejectsMalformedAndDuplicateJSON)
{
    EXPECT_TRUE(!Spark::Scripting::VisualScriptGraphIO::Parse("{\"nodes\": [").has_value());
    EXPECT_TRUE(!Spark::Scripting::VisualScriptGraphIO::Parse(
                     R"({"format":"spark.vscript","version":1,"className":"A","className":"B","nodes":[]})")
                     .has_value());
}

TEST(Wave10GameplayAudioScript_GraphIORejectsExecutionCycle)
{
    const auto graph = Spark::Scripting::VisualScriptGraphIO::Parse(
        R"({"format":"spark.vscript","version":1,"className":"Cycle","nodes":[)"
        R"({"id":1,"type":"OnStart","inputs":[{"kind":"Execution"}],"outputs":[{"kind":"Execution"}]},)"
        R"({"id":2,"type":"Sequence","inputs":[{"kind":"Execution"}],"outputs":[{"kind":"Execution"}]}],)"
        R"("connections":[{"from":[1,0],"to":[2,0]},{"from":[2,0],"to":[1,0]}]})");
    EXPECT_TRUE(!graph && graph.error().find("cycle") != std::string::npos);
}

TEST(Wave10GameplayAudioScript_DataTableCSVWidthFailurePreservesState)
{
    Spark::Data::DataTable table("id");
    EXPECT_TRUE(table.LoadFromCSV("id,value\nold,7\n"));
    EXPECT_TRUE(!table.LoadFromCSV("id,value\nnew,8,extra\n"));
    EXPECT_TRUE(table.GetRowCount() == 1 && table.GetRow("old") != nullptr);
    EXPECT_TRUE(!table.LoadFromCSV("id,value\nnew\n"));
    EXPECT_TRUE(table.GetRow("old") && table.GetRow("old")->GetInt("value") == 7);
}

TEST(Wave10GameplayAudioScript_DataTableSingleColumnWidthExceptionRequiresEmptyId)
{
    Spark::Data::DataTable table("id");
    ASSERT_TRUE(table.LoadFromCSV("id\n,x\n"));
    EXPECT_FALSE(table.LoadFromCSV("id\nnonempty,x\n"));
    EXPECT_FALSE(table.LoadFromCSV("id\n,x,y\n"));
    EXPECT_FALSE(table.LoadFromCSV("id,value\n,x,y\n"));
    EXPECT_EQ(size_t{1}, table.GetRowCount());
    EXPECT_TRUE(table.GetRow("") != nullptr);
}

TEST(Wave10GameplayAudioScript_DataTableNumericInferenceAndValidationAgree)
{
    using Spark::Data::ColumnType;
    using Spark::Data::DataTable;
    for (bool json : {false, true})
    {
        DataTable typed("id");
        ASSERT_TRUE(json ? typed.LoadFromJSON(R"([{"id":"ok","amount":-1.25e2,"count":-7}])")
                         : typed.LoadFromCSV("id,amount,count\nok,-1.25e2,-7\n"));
        ASSERT_EQ(size_t{3}, typed.GetColumnCount());
        EXPECT_TRUE(typed.GetColumns()[1].type == ColumnType::Float);
        EXPECT_TRUE(typed.GetColumns()[2].type == ColumnType::Int);
        EXPECT_TRUE(typed.Validate().empty());
        auto* row = typed.GetRow("ok");
        ASSERT_TRUE(row != nullptr);
        EXPECT_EQ(-125.0f, row->GetFloat("amount"));
        EXPECT_EQ(-7, row->GetInt("count"));

        for (const std::string token : {"nan", "NaN", "inf", "-inf", "Infinity", "1.5abc", "12tail", "1e39", "1e500"})
        {
            DataTable inferred("id");
            ASSERT_TRUE(json ? inferred.LoadFromJSON(R"([{"id":"bad","value":")" + token + R"("}])")
                             : inferred.LoadFromCSV("id,value\nbad," + token + "\n"));
            ASSERT_EQ(size_t{2}, inferred.GetColumnCount());
            EXPECT_TRUE(inferred.GetColumns()[1].type == ColumnType::String);
            const auto* bad = inferred.GetRow("bad");
            ASSERT_TRUE(bad != nullptr);
            EXPECT_EQ(token, bad->GetString("value"));
            EXPECT_EQ(0.0f, bad->GetFloat("value"));
            EXPECT_EQ(0, bad->GetInt("value"));
            row->SetValue("amount", token);
            row->SetValue("count", token);
            EXPECT_EQ(size_t{2}, typed.Validate().size());
        }
        row->SetValue("amount", "0.0");
        row->SetValue("count", "0");
        EXPECT_TRUE(typed.Validate().empty());
        row->SetValue("count", "2147483648");
        EXPECT_EQ(0, row->GetInt("count"));
        EXPECT_EQ(size_t{1}, typed.Validate().size());
    }
}

TEST(Wave10GameplayAudioScript_DataTableRejectsInvalidBareJsonNumbersAtomically)
{
    Spark::Data::DataTable table("id");
    ASSERT_TRUE(table.LoadFromJSON(R"([{"id":"keep","value":1.5}])"));
    for (const std::string token : {"nan", "NaN", "inf", "-inf", "Infinity", "1.5abc", "1e500"})
    {
        EXPECT_FALSE(table.LoadFromJSON(R"([{"id":"bad","value":)" + token + "}]"));
        EXPECT_TRUE(table.GetRow("keep") != nullptr);
    }
}

TEST(Wave10GameplayAudioScript_DataTableRejectsDuplicatePrimaryKeys)
{
    Spark::Data::DataTable table("id");
    EXPECT_TRUE(table.LoadFromCSV("id,value\nold,7\n"));
    EXPECT_TRUE(!table.LoadFromCSV("id,value\nsame,1\nsame,2\n"));
    EXPECT_TRUE(!table.LoadFromJSON(R"([{"id":"same"},{"id":"same"}])"));
    EXPECT_TRUE(table.GetRowCount() == 1 && table.GetRow("old") != nullptr);
    Spark::Data::DataRow duplicate;
    duplicate.SetValue("id", "old");
    EXPECT_TRUE(table.AddRow(duplicate) == nullptr && table.GetRowCount() == 1);
}

TEST(Wave10GameplayAudioScript_DataTableRejectsMalformedCSVQuotesAndHeaders)
{
    Spark::Data::DataTable table("id");
    EXPECT_TRUE(!table.LoadFromCSV("id,id\na,b\n"));
    EXPECT_TRUE(!table.LoadFromCSV("id,value\na,\"unterminated\n"));
    EXPECT_TRUE(!table.LoadFromCSV("id,value\na,\"closed\"tail\n"));
    EXPECT_TRUE(table.LoadFromCSV("id,value\na,\"a,b\"\n"));
    EXPECT_TRUE(table.GetRow("a") && table.GetRow("a")->GetString("value") == "a,b");
}

TEST(Wave10GameplayAudioScript_DataTableRejectsMalformedJSONRows)
{
    Spark::Data::DataTable table("id");
    EXPECT_TRUE(table.LoadFromJSON(R"([{"id":"keep","value":3}])"));
    for (const std::string bad :
         {R"([,{"id":"a"}])", R"([{"id":"a"},])", R"([{"id":"a"} {"id":"b"}])", R"([{"id":"a","id":"b"}])",
          R"([{"id":"a","value":{}}])", R"([{"id":"a","value":1e9999}])"})
    {
        EXPECT_TRUE(!table.LoadFromJSON(bad));
        EXPECT_TRUE(table.GetRowCount() == 1 && table.GetRow("keep") != nullptr);
    }
}

TEST(Wave10GameplayAudioScript_DataRowRejectsNonFiniteAndTrailingScalars)
{
    Spark::Data::DataRow row;
    row.SetValue("value", "nan");
    EXPECT_TRUE(row.GetFloat("value") == 0.0f);
    row.SetValue("value", "inf");
    EXPECT_TRUE(row.GetFloat("value") == 0.0f);
    row.SetValue("value", "12tail");
    EXPECT_TRUE(row.GetInt("value") == 0 && row.GetFloat("value") == 0.0f);
    row.SetValue("value", "12.5");
    EXPECT_TRUE(row.GetFloat("value") == 12.5f);
}

TEST(Wave10GameplayAudioScript_DialogueMissingBranchTargetEnds)
{
    Spark::DialogueSystem dialogue;
    Spark::DialogueNode branch;
    branch.id = "branch";
    branch.type = Spark::DialogueNodeType::Branch;
    branch.trueNodeId = "missing";
    dialogue.RegisterDialogue("tree", "branch", {branch});
    EXPECT_TRUE(dialogue.StartConversation("tree"));
    EXPECT_TRUE(!dialogue.IsConversationActive());
}

TEST(Wave10GameplayAudioScript_DialogueInstantCycleIsBounded)
{
    Spark::DialogueSystem dialogue;
    Spark::DialogueNode event;
    event.id = "loop";
    event.type = Spark::DialogueNodeType::Event;
    event.nextNodeId = "loop";
    dialogue.RegisterDialogue("cycle", "loop", {event});
    int ended = 0;
    dialogue.OnConversationEnded([&](const std::string&) { ++ended; });
    EXPECT_TRUE(dialogue.StartConversation("cycle"));
    EXPECT_TRUE(!dialogue.IsConversationActive() && ended == 1);
    EXPECT_TRUE(dialogue.StartConversation("cycle"));
    EXPECT_TRUE(!dialogue.IsConversationActive() && ended == 2);
}

TEST(Wave10GameplayAudioScript_DialogueCallbackMayReplaceConversation)
{
    Spark::DialogueSystem dialogue;
    Spark::DialogueNode event;
    event.id = "event";
    event.type = Spark::DialogueNodeType::Event;
    event.nextNodeId = "missing";
    Spark::DialogueNode text;
    text.id = "text";
    text.type = Spark::DialogueNodeType::Text;
    dialogue.RegisterDialogue("first", "event", {event});
    dialogue.RegisterDialogue("second", "text", {text});
    dialogue.OnDialogueEvent(
        [&](const std::string&, const std::string&)
        {
            dialogue.UnregisterTree("first");
            dialogue.StartConversation("second");
        });
    EXPECT_TRUE(dialogue.StartConversation("first"));
    EXPECT_TRUE(dialogue.IsConversationActive() && dialogue.GetState().treeId == "second");
    EXPECT_TRUE(dialogue.GetCurrentNode() != nullptr && dialogue.GetCurrentNode()->id == "text");
}

TEST(Wave10GameplayAudioScript_DialogueRejectsInvalidStartAndDelta)
{
    Spark::DialogueSystem dialogue;
    Spark::DialogueNode text;
    text.id = "text";
    text.type = Spark::DialogueNodeType::Text;
    text.displayDuration = 2.0f;
    dialogue.RegisterDialogue("valid", "text", {text});
    dialogue.RegisterDialogue("invalid", "missing", {text});
    EXPECT_TRUE(dialogue.StartConversation("valid"));
    EXPECT_TRUE(!dialogue.StartConversation("invalid"));
    dialogue.Update(std::numeric_limits<float>::quiet_NaN());
    dialogue.Update(-1.0f);
    EXPECT_TRUE(dialogue.IsConversationActive() && dialogue.GetState().nodeTimer == 0.0f);
    dialogue.Update(1.0f);
    EXPECT_TRUE(dialogue.GetState().nodeTimer == 1.0f);
}

TEST(Wave10GameplayAudioScript_EngineVolumeAndListenerStayFinite)
{
    AudioEngine audio;
    const float invalid = std::numeric_limits<float>::quiet_NaN();
    audio.SetMasterVolume(invalid);
    audio.SetSFXVolume(invalid);
    audio.SetMusicVolume(invalid);
    EXPECT_TRUE(audio.GetMasterVolume() == 0.0f && audio.GetSFXVolume() == 0.0f && audio.GetMusicVolume() == 0.0f);
    audio.Console_SetListenerPosition(2, 3, 4);
    audio.SetListenerFromCamera({5, 6, 7}, {invalid, 0, 1}, {0, 1, 0}, 0.1f);
    const auto settings = audio.Console_GetSettings();
    EXPECT_TRUE(settings.listenerPosition.x == 2.0f && settings.listenerForward.z == 1.0f);
}

TEST(Wave10GameplayAudioScript_AudioSnapshotRejectsInvalidScalesAtomically)
{
    AudioEngine audio;
    audio.Console_SetDistanceScale(3.0f);
    audio.Console_SetDopplerScale(0.5f);
    audio.SetMasterVolume(0.75f);
    const auto original = audio.Console_GetSettings();
    for (const auto& [distance, doppler] :
         {std::pair{-1.0f, 1.0f}, std::pair{0.09f, 1.0f}, std::pair{10.1f, 1.0f}, std::pair{1.0f, -0.1f},
          std::pair{1.0f, 2.1f}, std::pair{std::numeric_limits<float>::quiet_NaN(), 1.0f},
          std::pair{1.0f, std::numeric_limits<float>::infinity()}})
    {
        auto invalid = original;
        invalid.distanceScale = distance;
        invalid.dopplerScale = doppler;
        invalid.masterVolume = 0.0f;
        audio.Console_ApplySettings(invalid);
        const auto actual = audio.Console_GetSettings();
        EXPECT_EQ(original.distanceScale, actual.distanceScale);
        EXPECT_EQ(original.dopplerScale, actual.dopplerScale);
        EXPECT_EQ(original.masterVolume, actual.masterVolume);
        EXPECT_EQ(original.masterVolume, audio.GetMasterVolume());
    }
}

TEST(Wave10GameplayAudioScript_AudioSnapshotAcceptsScaleEndpointsAndClampsGains)
{
    AudioEngine audio;
    auto settings = audio.Console_GetSettings();
    settings.distanceScale = 0.1f;
    settings.dopplerScale = 0.0f;
    settings.masterVolume = -1.0f;
    settings.sfxVolume = 1.5f;
    settings.musicVolume = std::numeric_limits<float>::quiet_NaN();
    audio.Console_ApplySettings(settings);
    const auto low = audio.Console_GetSettings();
    EXPECT_EQ(0.1f, low.distanceScale);
    EXPECT_EQ(0.0f, low.dopplerScale);
    EXPECT_EQ(0.0f, low.masterVolume);
    EXPECT_EQ(1.0f, low.sfxVolume);
    EXPECT_EQ(0.0f, low.musicVolume);
    EXPECT_EQ(low.masterVolume, audio.GetMasterVolume());
    EXPECT_EQ(low.sfxVolume, audio.GetSFXVolume());
    EXPECT_EQ(low.musicVolume, audio.GetMusicVolume());

    settings.distanceScale = 10.0f;
    settings.dopplerScale = 2.0f;
    settings.masterVolume = 1.25f;
    settings.sfxVolume = -1.0f;
    settings.musicVolume = 3.0f;
    audio.Console_ApplySettings(settings);
    const auto high = audio.Console_GetSettings();
    EXPECT_EQ(10.0f, high.distanceScale);
    EXPECT_EQ(2.0f, high.dopplerScale);
    EXPECT_EQ(1.0f, audio.GetMasterVolume());
    EXPECT_EQ(0.0f, audio.GetSFXVolume());
    EXPECT_EQ(1.0f, audio.GetMusicVolume());
}

TEST(Wave10GameplayAudioScript_HrtfCoincidenceClearsFarEarHistory)
{
    Spark::Audio::HRTFProcessor hrtf;
    EXPECT_TRUE(hrtf.Initialize(48000));
    hrtf.SetSource({1, 0, 0});
    hrtf.Process(std::vector<float>(512, 1.0f));
    hrtf.SetSource({});
    const auto result = hrtf.Process(std::vector<float>(64, 0.0f));
    EXPECT_TRUE(result.size() == 128 && std::all_of(result.begin(), result.end(), [](float x) { return x == 0; }));
}

TEST(Wave10GameplayAudioScript_ProviderMutationPreservesUnrelatedActions)
{
    auto& input = Spark::Input::InputActionSystem::GetInstance();
    input.Initialize();
    input.RegisterAction("hold", Spark::Input::ActionType::Button);
    input.BindKey("hold", 12, Spark::Input::InputTrigger::Held);
    input.SetKeyStateProviders(
        [&](int key)
        {
            if (input.GetActionCount() == 1)
            {
                input.RegisterAction("new", Spark::Input::ActionType::Button);
            }
            return key == 12;
        },
        {}, {});
    input.Update();
    const bool held = input.IsActionActive("hold");
    input.SetKeyStateProviders({}, {}, {});
    input.Shutdown();
    EXPECT_TRUE(held);
}

TEST(Wave10GameplayAudioScript_BindingLegacyDefaultAndUnassignedKey)
{
    Spark::Input::InputActionMap map;
    map.LoadFromConfig(R"({"one":{"primary":1,"secondary":0}})");
    const auto* one = map.GetAction("one");
    EXPECT_TRUE(one && one->primaryKey == Spark::Input::PlatformKeyCode::A && one->deadzone == 0.15f);
    map.LoadFromConfig(R"({"one":{"primary":27,"secondary":0,"deadzone":0.5}})");
    one = map.GetAction("one");
    EXPECT_TRUE(one && one->primaryKey == Spark::Input::PlatformKeyCode::A);
}

TEST(Wave10GameplayAudioScript_DialogueChoiceConditionCannotReenterSelection)
{
    Spark::DialogueSystem dialogue;
    Spark::DialogueNode choice;
    choice.id = "ask";
    choice.type = Spark::DialogueNodeType::Choice;
    auto& option = choice.choices.emplace_back();
    option.nextNodeId = choice.id;
    option.condition = "check";
    int evaluations = 0;
    bool nestedSelection = false;
    dialogue.RegisterCondition("check",
                               [&](const std::string&)
                               {
                                   if (++evaluations == 1)
                                   {
                                       nestedSelection = dialogue.SelectChoice(0);
                                   }
                                   return true;
                               });
    dialogue.RegisterDialogue("tree", choice.id, {choice});
    EXPECT_TRUE(dialogue.StartConversation("tree"));
    EXPECT_TRUE(dialogue.SelectChoice(0));
    EXPECT_TRUE(evaluations == 1 && !nestedSelection && dialogue.IsConversationActive());
}

TEST(Wave10GameplayAudioScript_DialogueCycleDoesNotRepeatEventSideEffects)
{
    Spark::DialogueSystem dialogue;
    Spark::DialogueNode event;
    event.id = "event";
    event.nextNodeId = "branch";
    event.type = Spark::DialogueNodeType::Event;
    Spark::DialogueNode branch;
    branch.id = "branch";
    branch.trueNodeId = "event";
    branch.type = Spark::DialogueNodeType::Branch;
    int events = 0;
    dialogue.OnDialogueEvent([&](const std::string&, const std::string&) { ++events; });
    dialogue.RegisterDialogue("tree", event.id, {event, branch});
    EXPECT_TRUE(dialogue.StartConversation("tree"));
    EXPECT_TRUE(events == 1 && !dialogue.IsConversationActive());
}

TEST(Wave10GameplayAudioScript_GraphIORejectsOverflowFloatDefault)
{
    const auto graph = Spark::Scripting::VisualScriptGraphIO::Parse(
        R"({"format":"spark.vscript","version":1,"className":"C","nodes":[],)"
        R"("variables":[{"name":"x","type":"Float","default":"1e9999f"}]})");
    EXPECT_TRUE(!graph && graph.error().find("finite float") != std::string::npos);
}

TEST(Wave10GameplayAudioScript_InputSettingsRejectMalformedSnapshot)
{
    InputManager input;
    EXPECT_TRUE(input.Console_BindKey("jump", "SPACE"));
    auto bad = input.Console_GetSettings();
    bad.keyBindings.clear();
    bad.keyBindings["bad"] = -1;
    input.Console_ApplySettings(bad);
    EXPECT_TRUE(input.Console_GetSettings().keyBindings.contains("jump"));
    bad.keyBindings.clear();
    bad.mouseSensitivity = std::numeric_limits<float>::infinity();
    input.Console_ApplySettings(bad);
    EXPECT_TRUE(input.Console_GetSettings().keyBindings.contains("jump"));
}

TEST(Wave10GameplayAudioScript_InputCallbackMayUnregisterItself)
{
    InputManager input;
    int calls = 0;
    input.Console_RegisterStateCallback(
        [&]()
        {
            ++calls;
            input.Console_RegisterStateCallback({});
        });
    input.Console_SetMouseSensitivity(2.0f);
    input.Console_SetMouseSensitivity(3.0f);
    EXPECT_TRUE(calls == 1);
}

TEST(Wave10GameplayAudioScript_CompilerRejectsLegacyBranchCycle)
{
    auto graph = Wave10ScriptStartGraph();
    graph.nodes.front().outputs.clear();
    Spark::Scripting::ScriptNode branch;
    branch.id = 2;
    branch.type = Spark::Scripting::ScriptNodeType::Sequence;
    graph.nodes.push_back(branch);
    branch.id = 3;
    graph.nodes.push_back(branch);
    graph.connections = {{2, 1, 3, 0}, {3, 0, 2, 0}};
    const auto result = Spark::Scripting::VisualScriptCompiler::Compile(graph);
    EXPECT_TRUE(!result.success && !result.errors.empty() &&
                result.errors.front().find("Execution cycle") != std::string::npos);
}

TEST(Wave10GameplayAudioScript_TweenOppositeExtremesSnapExactly)
{
    auto& tweens = Spark::TweenSystem::GetInstance();
    tweens.Initialize();
    const auto limit = (std::numeric_limits<float>::max)();
    float target = -limit;
    tweens.TweenFloat(target, -limit, limit, 0.0f);
    tweens.Update(0.0f);
    tweens.Shutdown();
    EXPECT_TRUE(target == limit);
}

TEST(Wave10GameplayAudioScript_MusicRestartsStoppedTrack)
{
    auto& music = Spark::Audio::MusicManager::GetInstance();
    music.Shutdown();
    music.Initialize();
    Spark::Audio::MusicTrack track{};
    track.name = "wave10-restart";
    music.RegisterTrack(track);
    music.Play(track.name, 0.0f);
    music.Stop(0.0f);
    music.CrossfadeTo(track.name, 0.0f);
    const bool restarted = music.IsPlaying() && music.GetCurrentTrackName() == track.name;
    music.Shutdown();
    EXPECT_TRUE(restarted);
}
