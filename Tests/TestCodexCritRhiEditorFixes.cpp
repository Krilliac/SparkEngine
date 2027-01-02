#include "TestFramework.h"
#include "Fixtures/ScopedUnboundedFileSize.h"

#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Engine/Scripting/VisualScriptGraphIO.h"
#ifdef SPARK_PLATFORM_WINDOWS
#include "Graphics/AssetPipeline.h"
#endif
#include "Graphics/RHI/RHIFormatUtils.h"
#include "Panels/RegionMapDataSource.h"
#include "UndoRedo/UndoRedoManager.h"
#include "../Templates/RPGStarter/Source/GameModule.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    struct TestDirectory
    {
        const fs::path previous = fs::current_path();
        const fs::path root =
            fs::temp_directory_path() /
            ("spark-crit-rhi-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

        TestDirectory() { ASSERT_TRUE(fs::create_directory(root)); }
        ~TestDirectory()
        {
            std::error_code ec;
            fs::current_path(previous, ec);
            fs::remove_all(root, ec);
        }
    };

    void WriteOversizedFile(const fs::path& path, size_t limit)
    {
        // The registry fixture exceeds the sanitizer wrapper's 16 MiB soft limit.
        const SparkTestFixtures::ScopedUnboundedFileSize fileSizeLimit;
        std::ofstream out(path, std::ios::binary);
        out.seekp(static_cast<std::streamoff>(limit));
        out.put(' ');
        out.close();
        ASSERT_TRUE(out.good());
        ASSERT_EQ(fs::file_size(path), limit + 1);
    }

    std::string ReadSlot(const fs::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }
} // namespace

TEST(CodexCritRhiEditor_BlockCompressedRows)
{
    using namespace Spark::RHI;
    RHITextureDesc desc;
    desc.width = 9;
    desc.height = 7;
    desc.mipLevels = 4;
    for (const auto format :
         {PixelFormat::BC1_UNORM, PixelFormat::BC1_UNORM_SRGB, PixelFormat::BC2_UNORM, PixelFormat::BC3_UNORM,
          PixelFormat::BC3_UNORM_SRGB, PixelFormat::BC4_UNORM, PixelFormat::BC5_UNORM, PixelFormat::BC6H_UF16,
          PixelFormat::BC7_UNORM, PixelFormat::BC7_UNORM_SRGB})
    {
        desc.format = format;
        const bool smallBlock = format == PixelFormat::BC1_UNORM || format == PixelFormat::BC1_UNORM_SRGB ||
                                format == PixelFormat::BC4_UNORM;
        const uint64_t blockBytes = smallBlock ? 8u : 16u;
        const auto base = GetTextureUploadLayout(desc, 0);
        EXPECT_EQ(base.width, 9u);
        EXPECT_EQ(base.height, 7u);
        EXPECT_EQ(base.rows, 2u);
        EXPECT_EQ(base.rowBytes, 3u * blockBytes);
        const auto tail = GetTextureUploadLayout(desc, 3);
        EXPECT_EQ(tail.width, 1u);
        EXPECT_EQ(tail.height, 1u);
        EXPECT_EQ(tail.rows, 1u);
        EXPECT_EQ(tail.rowBytes, blockBytes);
    }
}

TEST(CodexCritRhiEditor_WidePitchAndMipBounds)
{
    using namespace Spark::RHI;
    RHITextureDesc desc;
    desc.width = 130;
    desc.height = 17;
    desc.mipLevels = 2;
    desc.format = PixelFormat::R8G8B8A8_UNORM;
    const auto mip = GetTextureUploadLayout(desc, 1);
    EXPECT_EQ(mip.rowBytes, 260u);
    EXPECT_EQ(mip.rows, 8u);
    EXPECT_EQ(GetTextureUploadLayout(desc, 2).rows, 0u);

    desc.width = UINT32_MAX;
    desc.height = UINT32_MAX;
    desc.mipLevels = 33;
    EXPECT_EQ(GetTextureUploadLayout(desc, 0).rowBytes, uint64_t{4} * UINT32_MAX);
    EXPECT_EQ(GetTextureUploadLayout(desc, 31).rowBytes, 4u);
    EXPECT_EQ(GetTextureUploadLayout(desc, 32).rows, 0u);
    desc.format = PixelFormat::BC7_UNORM;
    const auto large = GetTextureUploadLayout(desc, 0);
    EXPECT_EQ(large.rowBytes, uint64_t{1} << 34);
    EXPECT_EQ(large.rows, 1u << 30);
}

#ifdef SPARK_PLATFORM_WINDOWS
TEST(CodexCritRhiEditor_WavRefusesShortChunks)
{
    TestDirectory directory;
    const auto path = directory.root / "sample.wav";
    // Mono 8-bit PCM, 8000 Hz, two samples.
    constexpr char wave[] = "RIFF\x26\0\0\0WAVEfmt \x10\0\0\0\x01\0\x01\0"
                            "\x40\x1f\0\0\x40\x1f\0\0\x01\0\x08\0data\x02\0\0\0\x7f\x80";
    const std::string valid(wave, sizeof(wave) - 1);
    std::ofstream(path, std::ios::binary) << valid;
    AudioAsset audio(path.string());
    ASSERT_TRUE(SUCCEEDED(audio.Load(nullptr)));
    EXPECT_EQ(audio.GetSampleRate(), 8000u);
    EXPECT_EQ(audio.GetAudioData().size(), size_t{2});

    // Cut through the chunk ID, size and PCM body. Each must replace prior samples with silence.
    for (const size_t length : {38u, 42u, 45u})
    {
        std::ofstream(path, std::ios::binary) << valid.substr(0, length);
        ASSERT_TRUE(SUCCEEDED(audio.Load(nullptr)));
        EXPECT_EQ(audio.GetSampleRate(), 44100u);
        ASSERT_EQ(audio.GetAudioData().size(), size_t{176400});
        EXPECT_EQ(audio.GetAudioData().front(), 0u);
    }
}
#endif

TEST(CodexCritRhiEditor_UndoStopsAtTransientCheckpoint)
{
    SparkEditor::UndoRedoManager history;
    int value = 0;
    history.ExecuteCommand(
        std::make_unique<SparkEditor::LambdaEditorCommand>([&]() { value = 1; }, [&]() { value = 0; }, "Document"));
    ASSERT_TRUE(history.BeginTransientSession());
    history.ExecuteCommand(
        std::make_unique<SparkEditor::LambdaEditorCommand>([&]() { value = 2; }, [&]() { value = 1; }, "Preview"));
    ASSERT_EQ(value, 2);
    history.UndoToIndex(0);
    EXPECT_EQ(history.GetCurrentIndex(), size_t{1});
    EXPECT_EQ(value, 1);
    EXPECT_TRUE(history.CanRedo());
    ASSERT_TRUE(history.RollbackTransientSession());
    EXPECT_TRUE(history.Undo());
    EXPECT_EQ(value, 0);
}

TEST(CodexCritRhiEditor_VisualGraphRejectsOversizedFile)
{
    using Spark::Scripting::VisualScriptGraphIO;
    TestDirectory directory;
    const auto path = directory.root / "large.vscript";
    WriteOversizedFile(path, VisualScriptGraphIO::kMaxFileBytes);
    const auto graph = VisualScriptGraphIO::LoadFile(path);
    ASSERT_FALSE(graph.has_value());
    EXPECT_NE(graph.error().find("larger than"), std::string::npos);
    EXPECT_FALSE(VisualScriptGraphIO::LoadFile(directory.root).has_value());

    const auto link = directory.root / "linked.vscript";
    std::error_code ec;
    fs::create_symlink(path, link, ec);
    if (!ec) // Windows may require symlink privileges.
    {
        const auto linked = VisualScriptGraphIO::LoadFile(link);
        ASSERT_FALSE(linked.has_value());
        EXPECT_NE(linked.error().find("not a regular file"), std::string::npos);
    }
}

TEST(CodexCritRhiEditor_RegionRegistryRejectsOversizedFile)
{
    TestDirectory directory;
    WriteOversizedFile(directory.root / "continents.json", 32u * 1024u * 1024u);
    std::vector<SparkEditor::RegionMapDataSource> sources;
    std::string error;
    EXPECT_FALSE(SparkEditor::LoadRegionMapDataSources(directory.root, sources, error));
    EXPECT_TRUE(sources.empty());
    EXPECT_NE(error.find("32 MiB"), std::string::npos);
}

TEST(CodexCritRhiEditor_RPGSlotReplacementAndRejectedLoads)
{
    TestDirectory project;
    const auto scene = fs::path(SPARK_TEST_SOURCE_DIR) / "Templates/RPGStarter/Scenes/Village.sparkscene";
    ASSERT_TRUE(fs::create_directory(project.root / "Scenes"));
    ASSERT_TRUE(fs::copy_file(scene, project.root / "Scenes/Village.sparkscene"));
    fs::current_path(project.root);
    World world;
    EngineContext context;
    context.SetWorld(&world);
    RPGStarterModule game;
    ASSERT_TRUE(game.OnLoad(&context));
    const auto slot = game.GetSaveFilePath();
    ASSERT_TRUE(fs::equivalent(slot.parent_path().parent_path(), project.root));
    ASSERT_TRUE(game.SaveToSlot());
    const auto original = ReadSlot(slot);
    ASSERT_FALSE(original.empty());
    // An in-place truncation would also change the bytes visible through this link.
    const auto previous = project.root / "previous";
    fs::create_hard_link(slot, previous);
    game.TalkToElder();
    game.CloseDialogue();
    ASSERT_TRUE(game.PickUpRelic());
    ASSERT_TRUE(game.SaveToSlot());
    EXPECT_EQ(ReadSlot(previous), original);
    const auto saved = ReadSlot(slot);
    ASSERT_NE(saved, original);
    game.OnUnload();

    // Fresh module instances force the disk path instead of the in-process snapshot.
    RPGStarterModule restored;
    ASSERT_TRUE(restored.OnLoad(&context));
    ASSERT_TRUE(restored.LoadFromSlot());
    EXPECT_TRUE(restored.HasItem("Lost Relic"));
    restored.OnUnload();

    std::string malformed = saved;
    const auto gold = malformed.find("gold=0\n");
    ASSERT_NE(gold, std::string::npos);
    malformed.insert(gold + 6, "junk");
    for (const auto& invalid : {std::string("version=1\n"), malformed})
    {
        std::ofstream(slot, std::ios::binary) << invalid;
        RPGStarterModule live;
        ASSERT_TRUE(live.OnLoad(&context));
        live.Move(1.0f, 0.0f, 0.5f);
        const float x = live.GetState().x;
        ASSERT_NE(x, 0.0f);
        EXPECT_FALSE(live.LoadFromSlot());
        EXPECT_EQ(live.GetState().x, x);
        EXPECT_FALSE(live.HasItem("Lost Relic"));
        live.OnUnload();
    }

    fs::remove(slot);
    std::error_code ec;
    fs::create_symlink(previous, slot, ec);
    if (!ec)
    {
        RPGStarterModule linked;
        ASSERT_TRUE(linked.OnLoad(&context));
        EXPECT_FALSE(linked.SaveToSlot());
        EXPECT_TRUE(fs::is_symlink(slot));
        EXPECT_EQ(ReadSlot(previous), original);
        linked.OnUnload();
    }
}
