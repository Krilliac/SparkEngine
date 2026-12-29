// Production regressions for engine lifetime, generation and persistence failures.
#include "TestFramework.h"

#include "Audio/AudioEngine.h"
#include "Engine/AI/NavMesh.h"
#include "Engine/HLOD/HLODSystem.h"
#include "Engine/Persistence/AsyncDatabase.h"
#include "Engine/Procedural/ProceduralGenerator.h"
#include "Engine/Replay/ReplaySystem.h"
#include "Utils/JobSystem.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>

#ifdef _WIN32
#include <objbase.h>
#endif

namespace
{
    struct TestDirectory
    {
        const std::filesystem::path path =
            std::filesystem::temp_directory_path() /
            ("spark-crit-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

        TestDirectory() { ASSERT_TRUE(std::filesystem::create_directory(path)); }

        ~TestDirectory()
        {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    };

    // Each batch captures a copy of the callable before Submit can enqueue it.
    struct ThrowOnSecondCopy
    {
        int& copies;
        std::atomic<bool>& finished;
        std::shared_future<void> returned;

        ThrowOnSecondCopy(int& count, std::atomic<bool>& done, std::shared_future<void> signal)
            : copies(count), finished(done), returned(std::move(signal))
        {
        }

        ThrowOnSecondCopy(ThrowOnSecondCopy&&) = default;
        ThrowOnSecondCopy(const ThrowOnSecondCopy& other)
            : ThrowOnSecondCopy(other.copies, other.finished, other.returned)
        {
            if (++copies == 2)
                throw std::runtime_error("submission");
        }

        void operator()(int index) const
        {
            returned.wait_for(std::chrono::milliseconds(50));
            finished = true;
            if (index == 0)
                throw std::runtime_error("worker");
        }
    };
} // namespace

TEST(CodexCritEngine_AudioReloadUnloadAndShutdown)
{
    TestDirectory dir;
    const auto wav = dir.path / "silence.wav";
    // 256 silent 16-bit mono frames at 8 kHz. Looping keeps the buffer in use.
    constexpr char header[] = "RIFF\x24\x02\0\0WAVEfmt \x10\0\0\0\1\0\1\0"
                              "\x40\x1f\0\0\x80\x3e\0\0\2\0\x10\0data\0\2\0\0";
    static_assert(sizeof(header) - 1 == 44);
    std::ofstream file(wav, std::ios::binary);
    file.write(header, 44);
    file << std::string(512, '\0');
    file.close();
    ASSERT_TRUE(file.good());

#ifdef _WIN32
    struct AudioApartment
    {
        HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ~AudioApartment()
        {
            if (SUCCEEDED(result))
                CoUninitialize();
        }
    } apartment;
    ASSERT_TRUE(SUCCEEDED(apartment.result) || apartment.result == RPC_E_CHANGED_MODE);
#endif
    AudioEngine engine;
    if (FAILED(engine.Initialize(2)))
    {
        EXPECT_FALSE(engine.IsAvailable());
        SkipTest("XAudio2 could not open an output device");
    }
    ASSERT_TRUE(SUCCEEDED(engine.LoadSound("clip", wav.wstring())));
    auto* first = engine.PlaySound("clip", 0.0f, 1.0f, true);
    auto* second = engine.PlaySound("clip", 0.0f, 1.0f, true);
    ASSERT_TRUE(first && second && first->IsPlaying && second->IsPlaying);
    ASSERT_TRUE(SUCCEEDED(engine.LoadSound("clip", wav.wstring())));
    for (const auto* source : {first, second})
    {
        EXPECT_FALSE(source->IsPlaying);
        EXPECT_TRUE(source->Sound == nullptr);
        EXPECT_TRUE(source->Voice == nullptr);
    }
    auto* replayed = engine.PlaySound("clip", 0.0f, 1.0f, true);
    ASSERT_TRUE(replayed && replayed->Sound == engine.GetSound("clip"));
    engine.UnloadSound("clip");
    EXPECT_FALSE(replayed->IsPlaying);
    EXPECT_TRUE(replayed->Sound == nullptr && replayed->Voice == nullptr);
    EXPECT_TRUE(engine.GetSound("clip") == nullptr);
    ASSERT_TRUE(SUCCEEDED(engine.LoadSound("clip", wav.wstring())));
    ASSERT_TRUE(engine.PlaySound("clip", 0.0f, 1.0f, true) != nullptr);
    engine.Shutdown();
    EXPECT_TRUE(engine.GetSound("clip") == nullptr);
}

TEST(CodexCritEngine_ParallelForDrainsAfterWorkerFailure)
{
    auto& jobs = Spark::JobSystem::Get();
    jobs.Initialize(2);
    ASSERT_TRUE(jobs.GetWorkerCount() > 0);
    std::promise<void> returned;
    auto signal = returned.get_future().share();
    std::atomic<int> finished{0};
    std::string failure;
    try
    {
        jobs.ParallelFor(0, 3,
                         [&](int i)
                         {
                             if (i == 0)
                                 throw std::runtime_error("first");
                             signal.wait_for(std::chrono::milliseconds(50));
                             ++finished;
                             if (i == 1)
                                 throw std::runtime_error("second");
                         });
    }
    catch (const std::runtime_error& error)
    {
        failure = error.what();
    }
    const int atReturn = finished.load();
    returned.set_value();
    jobs.WaitForAll(); // Keep captures alive even when testing a broken implementation.
    EXPECT_EQ(failure, std::string("first"));
    EXPECT_EQ(atReturn, 2);
}

TEST(CodexCritEngine_ParallelForDrainsAfterSubmissionFailure)
{
    auto& jobs = Spark::JobSystem::Get();
    jobs.Initialize(2);
    ASSERT_TRUE(jobs.GetWorkerCount() > 0);
    std::promise<void> returned;
    std::atomic<bool> finished{false};
    int copies = 0;
    ThrowOnSecondCopy body(copies, finished, returned.get_future().share());
    std::string failure;
    try
    {
        jobs.ParallelFor(0, 2, body);
    }
    catch (const std::runtime_error& error)
    {
        failure = error.what();
    }
    const bool atReturn = finished.load();
    returned.set_value();
    jobs.WaitForAll();
    EXPECT_EQ(failure, std::string("submission"));
    EXPECT_TRUE(atReturn);
}

TEST(CodexCritEngine_QuerySurvivesMeshReplacementAndRemoval)
{
    auto& manager = Spark::AI::NavMeshManager::GetInstance();
    const std::string name = "CodexCritEngine_Lifetime";
    const auto build = [&](float y)
    { return manager.BuildNavMesh(name, {{0, y, 0}, {0, y, 20}, {20, y, 0}}, {0, 1, 2}, {}); };
    ASSERT_TRUE(build(0));
    auto oldQuery = manager.CreateQuery(name);
    ASSERT_TRUE(oldQuery != nullptr);
    ASSERT_TRUE(build(50));
    auto newQuery = manager.CreateQuery(name);
    manager.RemoveNavMesh(name);
    ASSERT_TRUE(newQuery != nullptr);
    EXPECT_TRUE(manager.GetNavMesh(name) == nullptr);
    EXPECT_TRUE(oldQuery->FindNearestPoint({5, 0, 5}, 2).hit);
    EXPECT_FALSE(oldQuery->FindNearestPoint({5, 50, 5}, 2).hit);
    EXPECT_TRUE(newQuery->FindNearestPoint({5, 50, 5}, 2).hit);
}

TEST(CodexCritEngine_CachedPathHonorsSurfaceRestrictions)
{
    Spark::AI::NavMeshData mesh{};
    mesh.vertices = {{{0, 0, 0}}, {{0, 0, 10}}, {{10, 0, 0}}};
    auto& triangle = mesh.triangles.emplace_back();
    triangle.indices[0] = 0;
    triangle.indices[1] = 1;
    triangle.indices[2] = 2;
    triangle.flags = 1;
    Spark::AI::NavMeshQuery query(&mesh);
    Spark::AI::PathRequest request{};
    request.start = {1, 0, 1};
    request.end = {2, 0, 2};
    ASSERT_TRUE(query.FindPathCached(request, 0).found);
    request.excludeFlags = 1;
    EXPECT_FALSE(query.FindPathCached(request, 1).found);
    request.excludeFlags = 0;
    request.includeFlags = 2;
    EXPECT_FALSE(query.FindPathCached(request, 2).found);
    EXPECT_EQ(query.GetPathCacheSize(), size_t{3});
    request.includeFlags = 0xFFFF;
    EXPECT_TRUE(query.FindPathCached(request, 3).found);
    triangle.flags = 0;
    EXPECT_FALSE(query.FindPathCached(request, 4).found);

    // A larger mesh with the same address must not reuse the previous negative result.
    triangle.flags = 1;
    triangle.neighborTriangles[0] = 1;
    mesh.vertices.push_back({{10, 0, 10}});
    auto& neighbor = mesh.triangles.emplace_back();
    neighbor.indices[0] = 1;
    neighbor.indices[1] = 2;
    neighbor.indices[2] = 3;
    neighbor.flags = 2;
    EXPECT_TRUE(query.FindPathCached(request, 4).found);
    request.end = {9, 0, 9};
    EXPECT_TRUE(query.FindPathCached(request, 4).found);
    request.excludeFlags = 2;
    EXPECT_FALSE(query.FindPathCached(request, 4).found);
}

TEST(CodexCritEngine_PartitionMigrationAndReset)
{
    Spark::HLOD::WorldPartitionGrid grid;
    const Spark::HLOD::WorldBounds bounds{{0, 0, 0}, {128, 16, 128}};
    const Spark::HLOD::Vec3 start{1, 0, 1};
    const Spark::HLOD::Vec3 end{90, 0, 1};
    grid.Initialize(bounds, 64);
    grid.AssignEntity(7, start);
    grid.AssignEntity(7, {2, 0, 1});
    const auto* oldCell = grid.GetCellAt(start);
    ASSERT_TRUE(oldCell != nullptr);
    EXPECT_EQ(oldCell->entities.size(), size_t{1});
    grid.AssignEntity(7, end);
    EXPECT_TRUE(oldCell->entities.empty());
    const auto* newCell = grid.GetCellAt(end);
    ASSERT_TRUE(newCell != nullptr);
    ASSERT_EQ(newCell->entities.size(), size_t{1});
    EXPECT_EQ(newCell->entities.front(), 7u);
    grid.UpdateStreaming(end, 100, 150);
    ASSERT_FALSE(grid.GetLoadedCells().empty());
    grid.Initialize(bounds, 32);
    EXPECT_TRUE(grid.GetLoadedCells().empty());
    EXPECT_TRUE(grid.GetCellAt(end) == nullptr);
}

TEST(CodexCritEngine_RejectedAndEmptyGridsAreSafe)
{
    using namespace Spark::Procedural;
    auto& generator = ProceduralGenerator::GetInstance();
    auto dungeon = generator.GenerateDungeon(16385, 2);
    auto wfc = generator.GenerateWFC(2, 16385, {});
    ASSERT_EQ(dungeon.width, 0);
    ASSERT_EQ(dungeon.height, 0);
    ASSERT_EQ(wfc.width, 0);
    ASSERT_EQ(wfc.height, 0);
    EXPECT_FALSE(wfc.success);
    dungeon.SetTile(0, 0, DungeonTile::Floor);
    EXPECT_TRUE(dungeon.GetTile(0, 0) == DungeonTile::Wall);
    EXPECT_EQ(wfc.GetTile(0, 0), -1);
    dungeon.width = dungeon.height = wfc.width = wfc.height = 1;
    dungeon.SetTile(0, 0, DungeonTile::Floor);
    EXPECT_TRUE(dungeon.GetTile(0, 0) == DungeonTile::Wall);
    EXPECT_EQ(wfc.GetTile(0, 0), -1);
}

TEST(CodexCritEngine_WFCPropagatesAndRejectsIncompleteGrids)
{
    using namespace Spark::Procedural;
    auto& generator = ProceduralGenerator::GetInstance();
    generator.Initialize(42);
    WFCTileRule a;
    a.tileId = 1;
    a.allowedRight = {1};
    EXPECT_FALSE(generator.GenerateWFC(2, 1, {a}).success); // Missing reciprocal left edge.
    WFCTileRule b;
    b.tileId = 2;
    a.allowedLeft = a.allowedRight = {2};
    b.allowedLeft = b.allowedRight = {1};
    EXPECT_FALSE(generator.GenerateWFC(5, 1, {a, b}, 0).success);
    auto chain = generator.GenerateWFC(5, 1, {a, b}, 1);
    EXPECT_TRUE(chain.success);
    for (int x = 1; x < chain.width; ++x)
        EXPECT_EQ(chain.GetTile(x - 1, 0) + chain.GetTile(x, 0), 3);
    a.allowedLeft = a.allowedRight = b.allowedLeft = b.allowedRight = {1, 2};
    EXPECT_FALSE(generator.GenerateWFC(5, 1, {a, b}, 1).success);
    generator.Shutdown();
}

TEST(CodexCritEngine_CloseRollsBackTransaction)
{
    TestDirectory dir;
    const auto path = (dir.path / "state.kv").string();
    Spark::Persistence::SQLiteConnection db;
    ASSERT_TRUE(db.Open(path));
    ASSERT_TRUE(db.ExecuteRaw("SET key committed").success);
    ASSERT_TRUE(db.BeginTransaction());
    ASSERT_TRUE(db.ExecuteRaw("SET key pending").success);
    ASSERT_TRUE(db.ExecuteRaw("SET extra pending").success);
    db.Close();
    ASSERT_TRUE(db.Open(path));
    const auto saved = db.ExecuteRaw("GET key");
    ASSERT_TRUE(saved.HasRows());
    EXPECT_EQ(saved.rows.front().GetString(0), std::string("committed"));
    EXPECT_FALSE(db.ExecuteRaw("GET extra").HasRows());
    EXPECT_TRUE(db.BeginTransaction());
    EXPECT_TRUE(db.RollbackTransaction());
    db.Close();
}

TEST(CodexCritEngine_FailedReplayPublishPreservesRecording)
{
    TestDirectory dir;
    const auto path = dir.path / "recording.replay";
    const auto read = [&]()
    {
        std::ifstream file(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), {});
    };
    auto& replay = Spark::ReplaySystem::GetInstance();
    replay.StartRecording();
    replay.SetMetadata("original", "test");
    replay.RecordFrame({}, 0.0f);
    replay.StopRecording();
    ASSERT_TRUE(replay.SaveToFile(path.string()));
    const auto original = read();
    ASSERT_FALSE(original.empty());

    // Block the staging file without making the existing recording unwritable.
    const auto staging = path.string() + ".tmp";
    ASSERT_TRUE(std::filesystem::create_directory(staging));
    replay.SetMetadata("replacement", "test");
    EXPECT_FALSE(replay.SaveToFile(path.string()));
    EXPECT_EQ(read(), original);
    ASSERT_TRUE(replay.LoadFromFile(path.string()));
    EXPECT_TRUE(replay.Console_GetStatus().find("original") != std::string::npos);
    std::filesystem::remove(staging);
    replay.SetMetadata("replacement", "test");
    ASSERT_TRUE(replay.SaveToFile(path.string()));
    EXPECT_NE(read(), original);
    ASSERT_TRUE(replay.LoadFromFile(path.string()));
    EXPECT_TRUE(replay.Console_GetStatus().find("replacement") != std::string::npos);
}
