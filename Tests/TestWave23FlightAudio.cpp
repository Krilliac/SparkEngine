/** @file TestWave23FlightAudio.cpp @brief Flight master, sample boundaries and SDK voice lifetime. */
#include "TestFramework.h"
#include "Audio/AudioEngine.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Utils/ScopeGuard.h"
#include "../Templates/Cinematic/Source/GameModule.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <string>
#include <thread>

namespace
{
    namespace Sound = Skyrail::AudioDetail;
    namespace fs = std::filesystem;
    const fs::path filmRoot = fs::path(SPARK_TEST_SOURCE_DIR) / "Templates" / "Cinematic";
    struct FlightContext final : EngineContext
    {
        bool headless = false;
        bool IsHeadless() const override { return headless; }
    };
} // namespace

TEST(Wave23FlightAudio_MasterAndTouchdownAreOnExactCutBoundaries)
{
    static_assert(Sound::VideoFrames == static_cast<std::size_t>(Skyrail::Frames) &&
                  Sound::SamplesPerFrame * Skyrail::FramesPerSecond == 48000);
    const auto path = filmRoot / Sound::Asset;
    const auto master = Sound::Tail(path, 0.);
    ASSERT_EQ(master.size(), std::size_t{4608044});
    EXPECT_TRUE(Sound::Tail(path, -1.).empty());
    EXPECT_TRUE(Sound::Tail(path, 576.).empty());
    EXPECT_TRUE(Sound::Tail(path, std::numeric_limits<double>::quiet_NaN()).empty());
    for (const double frame : {.5, 24., 90., 299., 325., 504., 575.75})
    {
        const auto tail = Sound::Tail(path, frame);
        const auto offset = static_cast<std::size_t>(frame * 2000) * 4;
        ASSERT_EQ(tail.size(), master.size() - offset);
        const auto header = Sound::Header(master.size() - offset - 44);
        EXPECT_TRUE(std::equal(header.begin(), header.end(), tail.begin()));
        EXPECT_TRUE(
            std::equal(tail.begin() + 44, tail.end(), master.begin() + 44 + static_cast<std::ptrdiff_t>(offset)));
    }
    // A silent or duplicated mono track cannot satisfy the cut tests by size alone.
    std::size_t distinct = 0;
    for (std::size_t first = 44; first < master.size(); first += 192000)
    {
        std::uint64_t energy = 0;
        for (auto i = first; i < first + 192000; i += 4)
        {
            int l = static_cast<unsigned char>(master[i]) + 256 * static_cast<unsigned char>(master[i + 1]);
            if (l >= 32768)
            {
                l -= 65536;
            }
            energy += static_cast<std::uint64_t>(l * l);
            if (master[i] != master[i + 2] || master[i + 1] != master[i + 3])
            {
                ++distinct;
            }
        }
        EXPECT_GT(energy, std::uint64_t{48000} * 300 * 300);
    }
    EXPECT_GT(distinct, std::size_t{500000});
}

TEST(Wave23FlightAudio_ShortenedTakeHasSingleOwnerAndDoesNotPersist)
{
    fs::path file, folder;
    {
        Sound::Scratch scratch;
        const auto suffix = Sound::Tail(filmRoot / Sound::Asset, 504.);
        ASSERT_TRUE(scratch.Write(suffix));
        file = scratch.File();
        folder = file.parent_path();
        EXPECT_TRUE(fs::equivalent(folder.parent_path(), fs::temp_directory_path()));
        EXPECT_EQ(fs::file_size(file), std::uintmax_t{576044});
        EXPECT_FALSE(scratch.Write(suffix));
    }
    EXPECT_FALSE(fs::exists(file));
    EXPECT_FALSE(fs::exists(folder));
}

TEST(Wave23FlightAudio_CaptureAndHeadlessStaySilentAndReplayRetiresOnlyTheOwnedSource)
{
    namespace D = Spark;
    using Host = Spark::NativeDiagnostics;
    ::AudioEngine audio;
    D::Detail::InitializeHeadlessAudioPoolForTesting(audio, 4, "outside");
    const auto cleanup = Spark::MakeScopeExit([&audio]() { audio.Shutdown(); });
    World world;
    FlightContext context;
    context.SetWorld(&world);
    context.SetAudio(&audio);
    auto* scene = context.GetTemplateSceneService();
    ASSERT_TRUE(scene != nullptr);
    const auto previous = fs::current_path();
    const auto restore = Spark::MakeScopeExit(
        [&]()
        {
            std::error_code ec;
            fs::current_path(previous, ec);
        });
    fs::current_path(filmRoot);
    const auto session = scene->OpenLiveWorldSession("SkyrailTest");
    ASSERT_TRUE(session != Spark::InvalidTemplateSceneSession);
    Skyrail::FlightAudio sound;
    const auto release = Spark::MakeScopeExit(
        [&]()
        {
            sound.Close();
            scene->CloseSession(session);
            context.SetAudio(nullptr);
            context.SetWorld(nullptr);
        });
    const std::string key = "Skyrail.Flight." + std::to_string(session);
    void* outside = Host::AudioPlaySound(&audio, "outside", .4f, 1.f, true);
    ASSERT_TRUE(outside != nullptr);
    sound.Open(&context, session, true);
    EXPECT_FALSE(sound.Available() || Host::AudioHasSound(&audio, key));
    context.headless = true;
    sound.Open(&context, session, false);
    EXPECT_FALSE(sound.Available() || Host::AudioHasSound(&audio, key));
    context.headless = false;
    sound.Open(&context, session, false);
#ifdef _WIN32
    ASSERT_TRUE(sound.Available());
    EXPECT_FALSE(sound.Playing());
    sound.Sync(0., false); // A host pause during initialization.
    sound.Sync(0., true);
    EXPECT_FALSE(sound.Playing());
    EXPECT_TRUE(Host::AudioHasSound(&audio, key));
    sound.Sync(0., true, true);
    ASSERT_TRUE(sound.Playing());
    EXPECT_EQ(D::Detail::GetBorrowedAudioHandleCountForEngine(&audio), std::size_t{2});
    sound.Sync(.4, true, true);
    ASSERT_TRUE(sound.Playing());
    EXPECT_FALSE(Host::AudioHasSound(&audio, key + ".Resume"));
    sound.ToggleMute();
    EXPECT_TRUE(sound.Muted() && sound.Playing());
    sound.Sync(124.75, false);
    EXPECT_FALSE(sound.Playing());
    EXPECT_TRUE(sound.Available());
    EXPECT_FALSE(Host::AudioHasSound(&audio, key));
    EXPECT_EQ(D::Detail::GetBorrowedAudioHandleCountForEngine(&audio), std::size_t{1});
    EXPECT_TRUE(Host::AudioIsSourcePlayingForSound(&audio, outside, "outside", true));
    sound.Sync(504., false);
    EXPECT_FALSE(Host::AudioHasSound(&audio, key + ".Resume"));
    sound.Sync(504., true);
    EXPECT_TRUE(sound.Playing() && sound.Muted());
    EXPECT_TRUE(Host::AudioHasSound(&audio, key + ".Resume"));
    EXPECT_FALSE(Host::AudioHasSound(&audio, key));
    const auto* tail = audio.GetSound(key + ".Resume");
    ASSERT_TRUE(tail != nullptr);
    EXPECT_EQ(tail->GetDataSize(), 576000u);
    sound.Sync(505., false);
    EXPECT_FALSE(Host::AudioHasSound(&audio, key + ".Resume"));
    EXPECT_EQ(D::Detail::GetBorrowedAudioHandleCountForEngine(&audio), std::size_t{1});
    sound.Sync(505., true);
    ASSERT_TRUE(sound.Playing() && Host::AudioHasSound(&audio, key + ".Resume"));
    sound.ToggleMute();
    sound.Sync(0., true);
    EXPECT_TRUE(sound.Playing() && !sound.Muted());
    EXPECT_FALSE(Host::AudioHasSound(&audio, key + ".Resume"));
    ASSERT_TRUE(Host::AudioHasSound(&audio, key));
    EXPECT_EQ(audio.GetSound(key)->GetDataSize(), Sound::DataBytes);
    EXPECT_EQ(D::Detail::GetBorrowedAudioHandleCountForEngine(&audio), std::size_t{2});

    // Another owner may have occupied the released key while paused.
    sound.Sync(1., false);
    ASSERT_FALSE(Host::AudioHasSound(&audio, key));
    ASSERT_TRUE(Host::AudioLoadSound(&audio, key, Sound::Utf8(filmRoot / Sound::Asset)));
    sound.Sync(0., true);
    EXPECT_FALSE(sound.Playing());
    sound.Close();
    EXPECT_TRUE(Host::AudioHasSound(&audio, key));
    Host::AudioUnloadSound(&audio, key);

    sound.Open(&context, session, false);
    sound.Sync(504., false); // A deliberate seek before the first live update.
    sound.Sync(504., true);
    EXPECT_FALSE(sound.Playing());
    sound.Sync(504.5, true, true);
    EXPECT_TRUE(sound.Playing() && Host::AudioHasSound(&audio, key + ".Resume"));
#else
    EXPECT_FALSE(sound.Available());
#endif
    sound.Close();
    sound.Close();
    EXPECT_FALSE(Host::AudioHasSound(&audio, key));
    EXPECT_FALSE(Host::AudioHasSound(&audio, key + ".Resume"));
    EXPECT_EQ(D::Detail::GetBorrowedAudioHandleCountForEngine(&audio), std::size_t{1});
    EXPECT_TRUE(Host::AudioIsSourcePlayingForSound(&audio, outside, "outside", true));
    Host::AudioStopSound(&audio, outside);
}

#ifdef _WIN32
TEST(Wave23FlightAudio_LiveDirectorFollowsWallTimeAcrossPauseAndLoop)
{
    using Clock = std::chrono::steady_clock;
    using Seconds = std::chrono::duration<double>;
    constexpr auto fps = "SPARK_CINEMATIC_CAPTURE_FPS";
    char* saved = nullptr;
    std::size_t length = 0;
    ASSERT_EQ(_dupenv_s(&saved, &length, fps), 0);
    const auto restoreCapture = Spark::MakeScopeExit(
        [&]()
        {
            _putenv_s(fps, saved ? saved : "");
            std::free(saved);
        });
    ASSERT_EQ(_putenv_s(fps, ""), 0);

    const auto previous = fs::current_path();
    const auto root =
        fs::temp_directory_path() / ("spark-flight-clock-" + std::to_string(Clock::now().time_since_epoch().count()));
    ASSERT_TRUE(fs::create_directory(root));
    const auto restoreProject = Spark::MakeScopeExit(
        [&]()
        {
            std::error_code ec;
            fs::current_path(previous, ec);
            fs::remove_all(root, ec);
        });
    fs::create_directories((root / Sound::Asset).parent_path());
    fs::copy_file(filmRoot / Sound::Asset, root / Sound::Asset);
    fs::copy_file(filmRoot / "Scenes/Default.sparkscene", root / "Startup.sparkscene");
    fs::current_path(root);

    ::AudioEngine audio;
    Spark::Detail::InitializeHeadlessAudioPoolForTesting(audio, 4);
    World world;
    FlightContext context;
    context.SetWorld(&world);
    context.SetAudio(&audio);
    CinematicModule film;
    const auto release = Spark::MakeScopeExit(
        [&]()
        {
            film.OnUnload();
            context.SetAudio(nullptr);
            context.SetWorld(nullptr);
            audio.Shutdown();
        });
    ASSERT_TRUE(film.OnLoad(&context));
    ASSERT_FALSE(film.IsCapturing());
    film.OnUpdate(0.f);
    film.OnUpdate(-1.f);
    film.OnUpdate(std::numeric_limits<float>::quiet_NaN());
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});

    // Bracket the director's clock reads so the bounds reflect actual scheduling delays.
    const auto beforeStart = Clock::now();
    film.OnUpdate(6.f);
    const auto afterStart = Clock::now();
    ASSERT_EQ(film.GetSeconds(), 0.);
    ASSERT_EQ(audio.GetActiveSourceCount(), std::size_t{1});
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const auto beforeTick = Clock::now();
    film.OnUpdate(9.f);
    const auto afterTick = Clock::now();
    EXPECT_GE(film.GetSeconds(), Seconds(beforeTick - afterStart).count() - 1.e-6);
    EXPECT_LE(film.GetSeconds(), Seconds(afterTick - beforeStart).count() + 1.e-6);
    EXPECT_GT(film.GetSeconds(), 0.);

    film.OnPause();
    const auto held = film.GetSeconds();
    film.OnUpdate(8.f);
    EXPECT_EQ(film.GetSeconds(), held);
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    film.OnResume();
    ASSERT_EQ(audio.GetActiveSourceCount(), std::size_t{1});
    ASSERT_TRUE(film.Replay());
    EXPECT_EQ(film.GetSeconds(), 0.);
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{1});

    // A stall crosses the cut even though the simulated tick is only a millisecond.
    ASSERT_TRUE(film.SeekFrame(Skyrail::Frames - 1));
    const auto beforeResume = Clock::now();
    ASSERT_TRUE(film.TogglePlayback());
    const auto afterResume = Clock::now();
    std::this_thread::sleep_for(std::chrono::milliseconds(125));
    const auto beforeWrap = Clock::now();
    film.OnUpdate(.001f);
    const auto afterWrap = Clock::now();
    constexpr double lastFrame = 1. / Skyrail::FramesPerSecond;
    EXPECT_GE(film.GetSeconds(), Seconds(beforeWrap - afterResume).count() - lastFrame - 1.e-6);
    EXPECT_LE(film.GetSeconds(), Seconds(afterWrap - beforeResume).count() - lastFrame + 1.e-6);
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{1});
    film.OnUnload();
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    EXPECT_EQ(Spark::Detail::GetBorrowedAudioHandleCountForEngine(&audio), std::size_t{0});
}
#endif
