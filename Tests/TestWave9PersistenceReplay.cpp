/**
 * @file TestWave9PersistenceReplay.cpp
 * @brief Wave 9 production-source regression suite for SaveSystem, SaveFileDurability,
 *        SceneManager, ReflectedSceneSerializer, AsyncDatabasePool, and ReplaySystem.
 *
 * Exercises real production headers and implementations only (zero mirrored classes).
 */

#include "TestFilesystemLinks.h"
#include "TestFramework.h"

#include "Engine/ECS/Components.h"
#include "Engine/Persistence/AsyncDatabase.h"
#include "Engine/Replay/ReplaySystem.h"
#include "Engine/SaveSystem/SaveFileCodec.h"
#include "Engine/SaveSystem/SaveSystem.h"
#include "Graphics/GraphicsEngine.h"
#include "Input/InputManager.h"
#include "SceneManager/ReflectedSceneSerializer.h"
#include "SceneManager/SceneManager.h"
#include "Utils/CRC32.h"
#include "Utils/SaveFileDurability.h"

#include <atomic>
#include <barrier>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <limits>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace Spark
{
    // Exercise the writer used by SaveToFile with invalid data that RecordEvent cannot admit.
    bool SaveReplayDataToFile(const ReplayData& data, const std::string& filePath);
} // namespace Spark

namespace
{
    namespace fs = std::filesystem;

    std::string Utf8Path(const fs::path& path)
    {
        const auto bytes = path.u8string();
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }

    class ScopedWave9TempDir
    {
      public:
        explicit ScopedWave9TempDir(const char* tag)
        {
            static std::atomic<uint64_t> s_nonce{0};
            std::error_code ec;
            const fs::path base = fs::temp_directory_path(ec);
            const auto ticks = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
            const uint64_t serial = s_nonce.fetch_add(1, std::memory_order_relaxed);
            m_dir = base / (std::string("spark_w9_persist_") + tag + "_" + std::to_string(ticks) + "_" +
                            std::to_string(serial));
            fs::remove_all(m_dir, ec);
            ec.clear();
            fs::create_directories(m_dir, ec);
            m_ready = !ec;
        }

        ~ScopedWave9TempDir()
        {
            UnlinkDirectChildren(m_dir);
            std::error_code ec;
            fs::remove_all(m_dir, ec);
        }

        ScopedWave9TempDir(const ScopedWave9TempDir&) = delete;
        ScopedWave9TempDir& operator=(const ScopedWave9TempDir&) = delete;

        bool Ready() const { return m_ready; }
        const fs::path& Path() const { return m_dir; }
        fs::path Child(const std::string& name) const { return m_dir / name; }

      private:
        static void UnlinkDirectChildren(const fs::path& root)
        {
            std::error_code ec;
            for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
            {
                const fs::path entry = it->path();
                if (SparkTestLinks::IsDirectoryLink(entry))
                {
                    SparkTestLinks::RemoveDirectoryLink(entry);
                }
                else if (fs::is_directory(fs::symlink_status(entry, ec)) && !ec)
                {
                    UnlinkDirectChildren(entry);
                }
            }
        }

        fs::path m_dir;
        bool m_ready = false;
    };

    void WriteBinaryFile(const fs::path& path, const void* data, size_t size)
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (size > 0)
        {
            out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        }
    }

    void WriteTextFile(const fs::path& path, const std::string& text)
    {
        WriteBinaryFile(path, text.data(), text.size());
    }

    std::vector<uint8_t> ReadBinaryFile(const fs::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        const std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return std::vector<uint8_t>(raw.begin(), raw.end());
    }

    size_t CountTmpFilesRecursively(const fs::path& directory)
    {
        std::error_code ec;
        size_t count = 0;
        for (fs::recursive_directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec))
        {
            const std::u8string u8Name = it->path().filename().u8string();
            const std::string name(reinterpret_cast<const char*>(u8Name.data()), u8Name.size());
            if (name.ends_with(".tmp") || name.find(".tmp.") != std::string::npos)
            {
                ++count;
            }
        }
        return count;
    }

    size_t CountAnyEntries(const fs::path& directory)
    {
        std::error_code ec;
        size_t count = 0;
        for (fs::recursive_directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec))
        {
            ++count;
        }
        return count;
    }

    EntityID FindEntityByName(::World& world, const std::string& expectedName)
    {
        auto&& storage = world.GetRegistry().storage<entt::entity>();
        for (auto&& [entity] : storage.each())
        {
            const NameComponent* comp = world.GetComponent<NameComponent>(entity);
            if (comp != nullptr && comp->name == expectedName)
            {
                return entity;
            }
        }
        return entt::null;
    }

    struct SentinelWorldHandles
    {
        EntityID root = entt::null;
        EntityID child = entt::null;
    };

    SentinelWorldHandles PopulateSentinelWorld(::World& world)
    {
        SentinelWorldHandles handles{};
        handles.root = world.CreateEntity("w9_sentinel_root");
        handles.child = world.CreateEntity("w9_sentinel_child");

        Transform& rootTf = world.AddComponent<Transform>(handles.root);
        rootTf.position = {11.0f, 22.0f, 33.0f};
        rootTf.rotation = {1.0f, 2.0f, 3.0f};
        rootTf.scale = {2.0f, 2.0f, 2.0f};

        HealthComponent& rootHp = world.AddComponent<HealthComponent>(handles.root);
        rootHp.health = 88.5f;
        rootHp.maxHealth = 120.0f;
        rootHp.isDead = false;

        Transform& childTf = world.AddComponent<Transform>(handles.child);
        childTf.position = {-4.0f, 5.0f, -6.0f};
        childTf.scale = {1.0f, 1.0f, 1.0f};

        (void)world.SetParent(handles.child, handles.root);
        return handles;
    }

    void ExpectSentinelWorldIntact(::World& world, const SentinelWorldHandles& handles)
    {
        EXPECT_EQ(world.GetEntityCount(), static_cast<size_t>(2));
        const EntityID foundRoot = FindEntityByName(world, "w9_sentinel_root");
        const EntityID foundChild = FindEntityByName(world, "w9_sentinel_child");
        EXPECT_TRUE(foundRoot == handles.root);
        EXPECT_TRUE(foundChild == handles.child);

        const Transform* rootTf = world.GetComponent<Transform>(handles.root);
        const HealthComponent* rootHp = world.GetComponent<HealthComponent>(handles.root);
        const Transform* childTf = world.GetComponent<Transform>(handles.child);
        ASSERT_TRUE(rootTf != nullptr);
        ASSERT_TRUE(rootHp != nullptr);
        ASSERT_TRUE(childTf != nullptr);

        EXPECT_NEAR(rootTf->position.x, 11.0f, 0.0001f);
        EXPECT_NEAR(rootTf->position.y, 22.0f, 0.0001f);
        EXPECT_NEAR(rootTf->position.z, 33.0f, 0.0001f);
        EXPECT_NEAR(rootHp->health, 88.5f, 0.0001f);
        EXPECT_NEAR(rootHp->maxHealth, 120.0f, 0.0001f);
        EXPECT_FALSE(rootHp->isDead);

        EXPECT_NEAR(childTf->position.x, -4.0f, 0.0001f);
        EXPECT_TRUE(childTf->parent == handles.root);
        ASSERT_EQ(rootTf->children.size(), static_cast<size_t>(1));
        EXPECT_TRUE(rootTf->children.front() == handles.child);
    }

    void AppendLE16(std::vector<uint8_t>& buf, uint16_t v)
    {
        buf.push_back(static_cast<uint8_t>(v & 0xFFu));
        buf.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    }

    void AppendLE32(std::vector<uint8_t>& buf, uint32_t v)
    {
        buf.push_back(static_cast<uint8_t>(v & 0xFFu));
        buf.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
        buf.push_back(static_cast<uint8_t>((v >> 16u) & 0xFFu));
        buf.push_back(static_cast<uint8_t>((v >> 24u) & 0xFFu));
    }

    void AppendSaveString(std::vector<uint8_t>& buf, const std::string& s)
    {
        AppendLE16(buf, static_cast<uint16_t>(s.size()));
        buf.insert(buf.end(), s.begin(), s.end());
    }

    /// Build a raw v4 `.spark_save` wire image with a valid CRC-32 trailer so on-disk
    /// Load() reaches structural/component deserialization checks directly.
    std::vector<uint8_t> BuildRawV4SaveImage(const Spark::SaveData& data)
    {
        std::vector<uint8_t> out;
        out.insert(out.end(), {'S', 'P', 'R', 'K'});
        AppendLE32(out, Spark::kCurrentSaveVersion);

        const std::string meta = "CraftedSave\nLevel01\nSoldier\n\n1700000000\n12.5\n100\n50\n0 0 0\n1\n0\n";
        AppendLE32(out, static_cast<uint32_t>(meta.size()));
        out.insert(out.end(), meta.begin(), meta.end());

        AppendLE32(out, static_cast<uint32_t>(data.entities.size()));
        for (const Spark::SerializedEntity& ent : data.entities)
        {
            AppendSaveString(out, ent.name);
            AppendLE16(out, static_cast<uint16_t>(ent.components.size()));
            for (const Spark::SerializedComponent& comp : ent.components)
            {
                AppendSaveString(out, comp.typeName);
                AppendLE16(out, static_cast<uint16_t>(comp.properties.size()));
                for (const auto& [k, v] : comp.properties)
                {
                    AppendSaveString(out, k);
                    AppendSaveString(out, v);
                }
            }
        }

        AppendLE32(out, static_cast<uint32_t>(data.customState.size()));
        for (const auto& [k, v] : data.customState)
        {
            AppendSaveString(out, k);
            AppendSaveString(out, v);
        }

        const uint32_t crc = Spark::ComputeCRC32(out.data(), out.size());
        AppendLE32(out, crc);
        return out;
    }

    Spark::SerializedComponent MakeRawTransformProps(const std::string& px, const std::string& parentIdx)
    {
        Spark::SerializedComponent comp;
        comp.typeName = "Transform";
        comp.properties["px"] = px;
        comp.properties["py"] = "0.0";
        comp.properties["pz"] = "0.0";
        comp.properties["rx"] = "0.0";
        comp.properties["ry"] = "0.0";
        comp.properties["rz"] = "0.0";
        comp.properties["sx"] = "1.0";
        comp.properties["sy"] = "1.0";
        comp.properties["sz"] = "1.0";
        comp.properties["parent"] = parentIdx;
        return comp;
    }

    template <typename T> void AppendPodBytes(std::vector<uint8_t>& buf, const T& value)
    {
        const auto* ptr = reinterpret_cast<const uint8_t*>(&value);
        buf.insert(buf.end(), ptr, ptr + sizeof(T));
    }

    void AppendReplayString(std::vector<uint8_t>& buf, const std::string& value)
    {
        const auto len = static_cast<uint32_t>(value.size());
        AppendPodBytes(buf, len);
        buf.insert(buf.end(), value.begin(), value.end());
    }

    std::vector<uint8_t> MakeReplayHeaderBytes(uint32_t magic, uint32_t version, float duration,
                                               const std::string& map = "m", const std::string& mode = "g")
    {
        std::vector<uint8_t> buf;
        AppendPodBytes(buf, magic);
        AppendPodBytes(buf, version);
        AppendReplayString(buf, map);
        AppendReplayString(buf, mode);
        AppendPodBytes(buf, duration);
        return buf;
    }

    Spark::Persistence::PreparedStatementParam MakeDbParam(Spark::Persistence::QueryValue v)
    {
        Spark::Persistence::PreparedStatementParam p;
        p.value = std::move(v);
        return p;
    }
} // namespace

// ============================================================================
// 1. SaveSystem & SaveFileDurability Slot/Path Confinement & Junction Refusal
// ============================================================================

TEST(Wave9PersistenceReplay_SaveSystemRejectsTraversalControlAndDeviceSlots)
{
    ScopedWave9TempDir sandbox("slot_names");
    ASSERT_TRUE(sandbox.Ready());
    const fs::path savesDir = sandbox.Child("Saves");

    Spark::SaveSystem& ss = Spark::SaveSystem::GetInstance();
    ss.SetFileCache(nullptr);
    ASSERT_TRUE(ss.Initialize(savesDir.string()));

    ::World world;
    (void)PopulateSentinelWorld(world);
    Spark::SaveMetadata meta;
    meta.saveName = "ValidCheck";

    const std::vector<std::string> badSlots = {
        "",
        "   ",
        ".",
        "..",
        "../escape",
        "..\\escape",
        "sub/slot",
        "sub\\slot",
        "drive:slot",
        "CON",
        "con",
        "PRN",
        "AUX",
        "NUL",
        "nul",
        "COM1",
        "com9",
        "LPT1",
        "lpt9",
        "CON.txt",
        "slot.",
        "slot ",
        std::string("slot\0hidden", 11),
        std::string("slot\x01ctrl", 9),
        "slot\nnewline",
        std::string(65, 'a'),
    };

    for (const std::string& bad : badSlots)
    {
        EXPECT_FALSE(ss.Save(bad, world, meta));
        EXPECT_FALSE(ss.SaveExists(bad));
        Spark::SaveMetadata outMeta;
        EXPECT_FALSE(ss.GetSaveMetadata(bad, outMeta));
        EXPECT_FALSE(ss.Load(bad, world));
        EXPECT_FALSE(ss.DeleteSave(bad));
    }

    EXPECT_EQ(CountAnyEntries(savesDir), static_cast<size_t>(0));
    EXPECT_EQ(CountAnyEntries(sandbox.Path()), static_cast<size_t>(1)); // only empty Saves/
}

TEST(Wave9PersistenceReplay_SaveSystemRefusesJunctionSaveRootAndEscapeSubdir)
{
    ScopedWave9TempDir sandbox("save_junction");
    ASSERT_TRUE(sandbox.Ready());

    const fs::path outside = sandbox.Child("outside");
    const fs::path safeDir = sandbox.Child("safe");
    std::error_code ec;
    fs::create_directories(outside / "nested", ec);
    fs::create_directories(safeDir, ec);
    ASSERT_FALSE(static_cast<bool>(ec));

    // Seed a valid save inside outside/ so a leaky Load/SaveExists/GetSaveSlots would find it.
    Spark::SaveSystem& ss = Spark::SaveSystem::GetInstance();
    ss.SetFileCache(nullptr);
    ASSERT_TRUE(ss.Initialize(outside.string()));
    ::World seeded;
    seeded.CreateEntity("outside_entity");
    Spark::SaveMetadata meta;
    meta.saveName = "OutsideSeed";
    ASSERT_TRUE(ss.Save("planted", seeded, meta));
    const size_t outsideEntriesBefore = CountAnyEntries(outside);
    ASSERT_TRUE(outsideEntriesBefore > static_cast<size_t>(0));

    // Re-point SaveSystem to a safe directory, then create an NTFS junction SavesLink -> outside.
    ASSERT_TRUE(ss.Initialize(safeDir.string()));
    const fs::path junctionRoot = sandbox.Child("SavesLink");
    ASSERT_TRUE(SparkTestLinks::MakeDirectoryLink(outside, junctionRoot));

    EXPECT_FALSE(ss.Initialize(junctionRoot.string()));
    EXPECT_FALSE(ss.Initialize((junctionRoot / "nested").string()));

    ss.SetSaveDirectory(junctionRoot.string());
    ::World live;
    const SentinelWorldHandles sentinel = PopulateSentinelWorld(live);
    EXPECT_FALSE(ss.Save("escape_attempt", live, meta));
    EXPECT_FALSE(ss.SaveExists("planted"));
    Spark::SaveMetadata outMeta;
    EXPECT_FALSE(ss.GetSaveMetadata("planted", outMeta));
    EXPECT_TRUE(ss.GetSaveSlots().empty());
    EXPECT_FALSE(ss.Load("planted", live));
    EXPECT_FALSE(ss.DeleteSave("planted"));

    ExpectSentinelWorldIntact(live, sentinel);
    EXPECT_TRUE(fs::exists(outside / "planted.spark_save"));
    EXPECT_EQ(CountAnyEntries(outside), outsideEntriesBefore);

    ASSERT_TRUE(ss.Initialize(safeDir.string()));
}

TEST(Wave9PersistenceReplay_SaveFileDurabilityRefusesJunctionParentAndDeviceDestination)
{
    ScopedWave9TempDir sandbox("durability_confinement");
    ASSERT_TRUE(sandbox.Ready());

    const fs::path outside = sandbox.Child("outside");
    const fs::path normal = sandbox.Child("normal");
    std::error_code ec;
    fs::create_directories(outside, ec);
    fs::create_directories(normal, ec);
    ASSERT_FALSE(static_cast<bool>(ec));

    const fs::path linkedDir = sandbox.Child("linked_dir");
    ASSERT_TRUE(SparkTestLinks::MakeDirectoryLink(outside, linkedDir));

    std::error_code writeErr;
    EXPECT_FALSE(Spark::SaveFileDurability::WriteFileAtomically(linkedDir / "doc.bin", "payload", true, writeErr));
    EXPECT_FALSE(Spark::SaveFileDurability::PublishFileAtomically(linkedDir / "snap.bin", "payload", writeErr));
    EXPECT_FALSE(Spark::SaveFileDurability::WriteStagingFile(linkedDir / "stage.tmp", "payload", writeErr));
    EXPECT_EQ(CountAnyEntries(outside), static_cast<size_t>(0));

    // Reserved Windows device destinations must fail closed on every platform without touching devices.
    for (const char* devName : {"CON", "NUL.spark_save", "COM1.json", "LPT9.dat", "AUX"})
    {
        std::error_code devErr;
        EXPECT_FALSE(Spark::SaveFileDurability::WriteFileAtomically(normal / devName, "payload", false, devErr));
        EXPECT_FALSE(Spark::SaveFileDurability::PublishFileAtomically(normal / devName, "payload", devErr));
    }
    EXPECT_EQ(CountAnyEntries(normal), static_cast<size_t>(0));
}

TEST(Wave9PersistenceReplay_DurabilityPinsIntermediateDirectoryDuringNestedUnicodeWrites)
{
    using namespace Spark::SaveFileDurability;
    ScopedWave9TempDir sandbox("pin_chain");
    ASSERT_TRUE(sandbox.Ready());
    const auto intermediate = sandbox.Path() / u8"caf\u00e9";
    const auto leaf = intermediate / u8"\u65e5\u672c";
    ASSERT_TRUE(fs::create_directories(leaf));
    const auto document = leaf / u8"\u00e9.bin";
    const auto staging = leaf / "stage.tmp";
    const auto other = sandbox.Child("other.bin");
    std::error_code ec;
    ASSERT_TRUE(WriteFileAtomically(document, "old", false, ec));
    const auto original = ReadBinaryFile(document);
    ASSERT_EQ(original.size(), size_t{3});
    ASSERT_TRUE(WriteStagingFile(staging, "staged", ec));

#if defined(_WIN32)
    {
        // DELETE access conflicts with a no-delete-share pin in either opening order.
        // Holding it first exercises the production operations without a timing-dependent rename race.
        const HANDLE handle =
            ::CreateFileW(intermediate.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                          OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        ASSERT_TRUE(handle != INVALID_HANDLE_VALUE);
        const std::unique_ptr<void, decltype(&::CloseHandle)> deleteAccess(handle, &::CloseHandle);
        EXPECT_FALSE(WriteFileAtomically(document, "blocked", true, ec));
        EXPECT_EQ(ec.value(), static_cast<int>(ERROR_SHARING_VIOLATION));
        EXPECT_FALSE(WriteStagingFile(staging, "blocked", ec));
        EXPECT_FALSE(PublishFileAtomically(document, "blocked", ec));
        EXPECT_FALSE(CopyFileAtomically(document, other, ec));
        EXPECT_TRUE(ReplaceFileAtomically(staging, other, ec) == ReplaceOutcome::NotCommitted);
        EXPECT_FALSE(fs::exists(other));
        EXPECT_TRUE(ReadBinaryFile(document) == original);
    }
#endif
    // The outer write holds its own pins while staging, refreshing the backup and replacing.
    ASSERT_TRUE(WriteFileAtomically(document, "new", true, ec));
    EXPECT_TRUE(ReadBinaryFile(BackupPathFor(document)) == original);
    EXPECT_TRUE(ReadBinaryFile(document) == std::vector<uint8_t>({'n', 'e', 'w'}));
    ASSERT_TRUE(ReplaceFileAtomically(staging, other, ec) == ReplaceOutcome::CommittedDurable);
    ASSERT_TRUE(CopyFileAtomically(other, document, ec));
    EXPECT_EQ(fs::file_size(document), std::uintmax_t{6});
    ASSERT_TRUE(PublishFileAtomically(document, "snapshot", ec));
    EXPECT_EQ(fs::file_size(document), std::uintmax_t{8});
    EXPECT_EQ(CountTmpFilesRecursively(sandbox.Path()), size_t{0});
    fs::rename(intermediate, sandbox.Child("released"), ec);
    EXPECT_FALSE(static_cast<bool>(ec));
}

// ============================================================================
// 2. SaveSystem Atomic Overwrite & Zero Orphan .tmp Litter
// ============================================================================

TEST(Wave9PersistenceReplay_SaveSystemAtomicOverwritePreservesPreviousRevisionAndZeroTmp)
{
    ScopedWave9TempDir sandbox("atomic_overwrite");
    ASSERT_TRUE(sandbox.Ready());

    Spark::SaveSystem& ss = Spark::SaveSystem::GetInstance();
    ss.SetFileCache(nullptr);
    ASSERT_TRUE(ss.Initialize(sandbox.Path().string()));

    ::World worldV1;
    const EntityID heroV1 = worldV1.CreateEntity("hero_v1");
    Transform& tfV1 = worldV1.AddComponent<Transform>(heroV1);
    tfV1.position = {10.0f, 20.0f, 30.0f};
    HealthComponent& hpV1 = worldV1.AddComponent<HealthComponent>(heroV1);
    hpV1.health = 95.0f;
    hpV1.maxHealth = 100.0f;

    Spark::SaveMetadata metaV1;
    metaV1.saveName = "AtomicV1";
    metaV1.sceneName = "Bastion";
    ASSERT_TRUE(ss.Save("slot_atomic", worldV1, metaV1));
    EXPECT_EQ(CountTmpFilesRecursively(sandbox.Path()), static_cast<size_t>(0));

    // 1) Failing save with non-finite metadata must fail closed before writing .tmp.
    Spark::SaveMetadata nanMeta = metaV1;
    nanMeta.playTime = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(ss.Save("slot_atomic", worldV1, nanMeta));
    EXPECT_EQ(CountTmpFilesRecursively(sandbox.Path()), static_cast<size_t>(0));

    // 2) Failing save with non-finite Transform component must fail closed before truncating slot_atomic.
    ::World nanWorld;
    const EntityID broken = nanWorld.CreateEntity("broken_nan");
    nanWorld.AddComponent<Transform>(broken).position.x = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(ss.Save("slot_atomic", nanWorld, metaV1));
    EXPECT_EQ(CountTmpFilesRecursively(sandbox.Path()), static_cast<size_t>(0));

    // 3) Failing backup rotation (directory blocking .bak.tmp) must unlink primary .tmp and keep v1 intact.
    const fs::path bakTmpBlocker = sandbox.Child("slot_atomic.spark_save.bak.tmp");
    std::error_code ec;
    fs::create_directories(bakTmpBlocker / "occupant", ec);
    ASSERT_FALSE(static_cast<bool>(ec));

    ::World worldV2;
    worldV2.CreateEntity("hero_v2");
    worldV2.AddComponent<Transform>(FindEntityByName(worldV2, "hero_v2")).position = {99.0f, 88.0f, 77.0f};
    Spark::SaveMetadata metaV2;
    metaV2.saveName = "AtomicV2";
    EXPECT_FALSE(ss.Save("slot_atomic", worldV2, metaV2));

    fs::remove_all(bakTmpBlocker, ec);
    EXPECT_EQ(CountTmpFilesRecursively(sandbox.Path()), static_cast<size_t>(0));

    // slot_atomic must STILL load v1 completely intact!
    ::World reloaded;
    ASSERT_TRUE(ss.Load("slot_atomic", reloaded));
    EXPECT_EQ(reloaded.GetEntityCount(), static_cast<size_t>(1));
    const EntityID loadedHero = FindEntityByName(reloaded, "hero_v1");
    ASSERT_TRUE(loadedHero != entt::null);
    ASSERT_TRUE(reloaded.GetComponent<Transform>(loadedHero) != nullptr);
    EXPECT_NEAR(reloaded.GetComponent<Transform>(loadedHero)->position.x, 10.0f, 0.0001f);

    // Once unblocked, atomic overwrite to v2 succeeds and leaves 0 .tmp files.
    ASSERT_TRUE(ss.Save("slot_atomic", worldV2, metaV2));
    EXPECT_EQ(CountTmpFilesRecursively(sandbox.Path()), static_cast<size_t>(0));
    ::World reloadedV2;
    ASSERT_TRUE(ss.Load("slot_atomic", reloadedV2));
    EXPECT_TRUE(FindEntityByName(reloadedV2, "hero_v2") != entt::null);
}

// ============================================================================
// 3. SaveSystem::Load Fail-Closed World Rollback
// ============================================================================

TEST(Wave9PersistenceReplay_SaveSystemLoadTruncatedFailsClosedWithoutMutatingLiveWorld)
{
    ScopedWave9TempDir sandbox("load_truncated");
    ASSERT_TRUE(sandbox.Ready());

    Spark::SaveSystem& ss = Spark::SaveSystem::GetInstance();
    ss.SetFileCache(nullptr);
    ASSERT_TRUE(ss.Initialize(sandbox.Path().string()));

    ::World source;
    source.AddComponent<Transform>(source.CreateEntity("source_entity")).position = {1.0f, 2.0f, 3.0f};
    Spark::SaveMetadata meta;
    meta.saveName = "TruncSource";
    ASSERT_TRUE(ss.Save("trunc_slot", source, meta));

    const fs::path slotPath = sandbox.Child("trunc_slot.spark_save");
    const std::vector<uint8_t> fullBytes = ReadBinaryFile(slotPath);
    ASSERT_TRUE(fullBytes.size() > static_cast<size_t>(24));

    ::World live;
    const SentinelWorldHandles sentinel = PopulateSentinelWorld(live);
    std::unordered_map<std::string, std::string> customState = {{"live_key", "untouched"}};

    for (const size_t cutSize :
         {size_t{0}, size_t{3}, size_t{7}, size_t{12}, fullBytes.size() / 2u, fullBytes.size() - 5u})
    {
        WriteBinaryFile(slotPath, fullBytes.data(), cutSize);
        EXPECT_FALSE(ss.Load("trunc_slot", live, customState));
        ExpectSentinelWorldIntact(live, sentinel);
        EXPECT_EQ(customState.size(), static_cast<size_t>(1));
        EXPECT_EQ(customState.at("live_key"), std::string("untouched"));
    }
}

TEST(Wave9PersistenceReplay_SaveSystemLoadCorruptCrc32FailsClosedWithoutMutatingLiveWorld)
{
    ScopedWave9TempDir sandbox("load_crc");
    ASSERT_TRUE(sandbox.Ready());

    Spark::SaveSystem& ss = Spark::SaveSystem::GetInstance();
    ss.SetFileCache(nullptr);
    ASSERT_TRUE(ss.Initialize(sandbox.Path().string()));

    ::World source;
    source.AddComponent<Transform>(source.CreateEntity("crc_entity")).position = {4.0f, 5.0f, 6.0f};
    Spark::SaveMetadata meta;
    meta.saveName = "CrcSource";
    ASSERT_TRUE(ss.Save("crc_slot", source, meta));

    const fs::path slotPath = sandbox.Child("crc_slot.spark_save");
    const std::vector<uint8_t> clean = ReadBinaryFile(slotPath);
    ASSERT_TRUE(clean.size() > static_cast<size_t>(20));

    ::World live;
    const SentinelWorldHandles sentinel = PopulateSentinelWorld(live);
    std::unordered_map<std::string, std::string> customState = {{"sentinel", "kept"}};

    // Flip 1 bit in payload body
    std::vector<uint8_t> badPayload = clean;
    badPayload[clean.size() / 2u] ^= 0x01u;
    WriteBinaryFile(slotPath, badPayload.data(), badPayload.size());
    EXPECT_FALSE(ss.Load("crc_slot", live, customState));
    ExpectSentinelWorldIntact(live, sentinel);

    // Flip 1 bit in CRC-32 trailer
    std::vector<uint8_t> badTrailer = clean;
    badTrailer.back() ^= 0x80u;
    WriteBinaryFile(slotPath, badTrailer.data(), badTrailer.size());
    EXPECT_FALSE(ss.Load("crc_slot", live, customState));
    ExpectSentinelWorldIntact(live, sentinel);
    EXPECT_EQ(customState.at("sentinel"), std::string("kept"));
}

TEST(Wave9PersistenceReplay_SaveSystemLoadCyclicParentHierarchyFailsClosed)
{
    ScopedWave9TempDir sandbox("load_cycles");
    ASSERT_TRUE(sandbox.Ready());

    Spark::SaveSystem& ss = Spark::SaveSystem::GetInstance();
    ss.SetFileCache(nullptr);
    ASSERT_TRUE(ss.Initialize(sandbox.Path().string()));

    ::World live;
    const SentinelWorldHandles sentinel = PopulateSentinelWorld(live);

    // 1) Two-entity cycle (0 -> 1 -> 0) written as a checksum-valid v4 file on disk.
    Spark::SaveData twoCycle;
    twoCycle.metadata.version = Spark::kCurrentSaveVersion;
    Spark::SerializedEntity entA{};
    entA.name = "cycle_a";
    entA.components.push_back(MakeRawTransformProps("1.0", "1"));
    Spark::SerializedEntity entB{};
    entB.name = "cycle_b";
    entB.components.push_back(MakeRawTransformProps("2.0", "0"));
    twoCycle.entities.push_back(entA);
    twoCycle.entities.push_back(entB);

    std::string encodedShouldFail;
    EXPECT_FALSE(Spark::EncodeSaveFileBytes(twoCycle, encodedShouldFail));

    const std::vector<uint8_t> cyclicWire = BuildRawV4SaveImage(twoCycle);
    WriteBinaryFile(sandbox.Child("cyclic_two.spark_save"), cyclicWire.data(), cyclicWire.size());
    EXPECT_FALSE(ss.Load("cyclic_two", live));
    ExpectSentinelWorldIntact(live, sentinel);

    // 2) Self-parent (0 -> 0) on disk with valid CRC-32.
    Spark::SaveData selfCycle;
    selfCycle.metadata.version = Spark::kCurrentSaveVersion;
    Spark::SerializedEntity selfEnt{};
    selfEnt.name = "self_parent";
    selfEnt.components.push_back(MakeRawTransformProps("1.0", "0"));
    selfCycle.entities.push_back(selfEnt);
    const std::vector<uint8_t> selfWire = BuildRawV4SaveImage(selfCycle);
    WriteBinaryFile(sandbox.Child("cyclic_self.spark_save"), selfWire.data(), selfWire.size());
    EXPECT_FALSE(ss.Load("cyclic_self", live));
    ExpectSentinelWorldIntact(live, sentinel);

    // 3) Three-entity cycle (0 -> 1 -> 2 -> 0) via DeserializeWorld directly.
    Spark::SaveData threeCycle;
    threeCycle.metadata.version = Spark::kCurrentSaveVersion;
    for (int i = 0; i < 3; ++i)
    {
        Spark::SerializedEntity e{};
        e.name = "node_" + std::to_string(i);
        e.components.push_back(MakeRawTransformProps("0.0", std::to_string((i + 1) % 3)));
        threeCycle.entities.push_back(std::move(e));
    }
    EXPECT_FALSE(ss.DeserializeWorld(threeCycle, live));
    ExpectSentinelWorldIntact(live, sentinel);
}

TEST(Wave9PersistenceReplay_SaveSystemLoadNaNAndInfPayloadFailsClosed)
{
    ScopedWave9TempDir sandbox("load_nan");
    ASSERT_TRUE(sandbox.Ready());

    Spark::SaveSystem& ss = Spark::SaveSystem::GetInstance();
    ss.SetFileCache(nullptr);
    ASSERT_TRUE(ss.Initialize(sandbox.Path().string()));

    ::World live;
    const SentinelWorldHandles sentinel = PopulateSentinelWorld(live);
    std::unordered_map<std::string, std::string> customState = {{"guard", "alive"}};

    for (const char* badFloat : {"nan", "-nan(ind)", "inf", "-inf"})
    {
        Spark::SaveData crafted;
        crafted.metadata.version = Spark::kCurrentSaveVersion;
        Spark::SerializedEntity e{};
        e.name = "nan_actor";
        e.components.push_back(MakeRawTransformProps(badFloat, "-1"));
        crafted.entities.push_back(std::move(e));

        const std::vector<uint8_t> wire = BuildRawV4SaveImage(crafted);
        WriteBinaryFile(sandbox.Child("nan_slot.spark_save"), wire.data(), wire.size());
        EXPECT_FALSE(ss.Load("nan_slot", live, customState));
        ExpectSentinelWorldIntact(live, sentinel);
        EXPECT_EQ(customState.at("guard"), std::string("alive"));
    }

    // Also test non-finite HealthComponent vital float on disk.
    Spark::SaveData nanVital;
    nanVital.metadata.version = Spark::kCurrentSaveVersion;
    Spark::SerializedEntity vitalEnt{};
    vitalEnt.name = "nan_vital";
    vitalEnt.components.push_back(MakeRawTransformProps("1.0", "-1"));
    Spark::SerializedComponent hp;
    hp.typeName = "HealthComponent";
    hp.properties["health"] = "nan";
    hp.properties["maxHealth"] = "100.0";
    hp.properties["isDead"] = "0";
    vitalEnt.components.push_back(std::move(hp));
    nanVital.entities.push_back(std::move(vitalEnt));

    const std::vector<uint8_t> vitalWire = BuildRawV4SaveImage(nanVital);
    WriteBinaryFile(sandbox.Child("nan_vital.spark_save"), vitalWire.data(), vitalWire.size());
    EXPECT_FALSE(ss.Load("nan_vital", live, customState));
    ExpectSentinelWorldIntact(live, sentinel);
}

TEST(Wave9PersistenceReplay_SaveSystemLoadUnregisteredComponentFailsClosed)
{
    ScopedWave9TempDir sandbox("load_unregistered");
    ASSERT_TRUE(sandbox.Ready());

    Spark::SaveSystem& ss = Spark::SaveSystem::GetInstance();
    ss.SetFileCache(nullptr);
    ASSERT_TRUE(ss.Initialize(sandbox.Path().string()));

    Spark::SaveData unknownCompData;
    unknownCompData.metadata.version = Spark::kCurrentSaveVersion;
    Spark::SerializedEntity ent{};
    ent.name = "future_actor";
    ent.components.push_back(MakeRawTransformProps("3.0", "-1"));
    Spark::SerializedComponent unregistered;
    unregistered.typeName = "Wave9NonExistentQuantumComponent";
    unregistered.properties["energy"] = "42";
    ent.components.push_back(std::move(unregistered));
    unknownCompData.entities.push_back(std::move(ent));

    const std::vector<uint8_t> wire = BuildRawV4SaveImage(unknownCompData);
    WriteBinaryFile(sandbox.Child("unknown_comp.spark_save"), wire.data(), wire.size());

    ::World live;
    const SentinelWorldHandles sentinel = PopulateSentinelWorld(live);
    EXPECT_FALSE(ss.Load("unknown_comp", live));
    ExpectSentinelWorldIntact(live, sentinel);
}

// ============================================================================
// 4. SceneManager & ReflectedScene Confinement, Atomic Save & Rollback
// ============================================================================

TEST(Wave9PersistenceReplay_SceneManagerSaveAndLoadAtomicRoundTripWithoutTmpLitter)
{
    ScopedWave9TempDir sandbox("scene_atomic");
    ASSERT_TRUE(sandbox.Ready());
    const fs::path levelsDir = sandbox.Child("Levels");
    std::error_code ec;
    fs::create_directories(levelsDir, ec);
    ASSERT_FALSE(static_cast<bool>(ec));

    GraphicsEngine graphics;
    InputManager input;
    SceneManager writer(&graphics, &input);
    writer.GetMetadata().sceneName = "Wave9Arena";
    writer.GetMetadata().author = "Wave9";

    SceneNode rootNode;
    rootNode.type = "Camera";
    rootNode.name = "MainCamera";
    rootNode.position = {0.0f, 5.0f, -15.0f};
    rootNode.properties["isMain"] = "true";
    const int rootIdx = writer.AddNode(rootNode);
    ASSERT_EQ(rootIdx, 0);

    SceneNode childNode;
    childNode.type = "cube";
    childNode.name = "CoverCrate";
    childNode.position = {3.0f, 1.0f, 4.0f};
    childNode.parentIndex = rootIdx;
    const int childIdx = writer.AddNode(childNode);
    ASSERT_EQ(childIdx, 1);

    const fs::path sceneFile = levelsDir / "arena.scene";
    ASSERT_TRUE(writer.SaveScene(sceneFile.wstring()));
    // Overwrite existing file atomically via both SaveScene and SaveSceneWithinRoot.
    writer.GetNode(childIdx)->position.x = 7.5f;
    ASSERT_TRUE(writer.SaveScene(sceneFile.wstring()));
    ASSERT_TRUE(writer.SaveSceneWithinRoot(sandbox.Path(), fs::path("Levels") / "arena.scene"));
    EXPECT_EQ(CountTmpFilesRecursively(sandbox.Path()), static_cast<size_t>(0));

    SceneManager reader(&graphics, &input);
    ASSERT_TRUE(reader.LoadScene(sceneFile.wstring()));
    ASSERT_EQ(reader.GetNodeCount(), 2);
    EXPECT_EQ(reader.GetMetadata().sceneName, std::string("Wave9Arena"));
    const SceneNode* loadedChild = reader.GetNode(reader.FindNode("CoverCrate"));
    ASSERT_TRUE(loadedChild != nullptr);
    EXPECT_EQ(loadedChild->parentIndex, 0);
    EXPECT_NEAR(loadedChild->position.x, 7.5f, 0.001f);
}

TEST(Wave9PersistenceReplay_SceneManagerCorruptCyclicAndNonFiniteLoadPreservesLiveScene)
{
    ScopedWave9TempDir sandbox("scene_rollback");
    ASSERT_TRUE(sandbox.Ready());
    const fs::path outside = sandbox.Child("outside");
    std::error_code ec;
    fs::create_directories(outside, ec);
    ASSERT_FALSE(static_cast<bool>(ec));

    GraphicsEngine graphics;
    InputManager input;
    SceneManager live(&graphics, &input);
    live.GetMetadata().sceneName = "SentinelLiveScene";

    SceneNode cam;
    cam.type = "Camera";
    cam.name = "SentinelCam";
    cam.position = {1.0f, 2.0f, 3.0f};
    const int camIdx = live.AddNode(cam);
    SceneNode prop;
    prop.type = "cube";
    prop.name = "SentinelCube";
    prop.position = {4.0f, 5.0f, 6.0f};
    prop.parentIndex = camIdx;
    (void)live.AddNode(prop);
    ASSERT_EQ(live.GetNodeCount(), 2);

    auto expectLiveSceneIntact = [&]()
    {
        EXPECT_EQ(live.GetNodeCount(), 2);
        EXPECT_EQ(live.GetMetadata().sceneName, std::string("SentinelLiveScene"));
        const SceneNode* c0 = live.GetNode(live.FindNode("SentinelCam"));
        const SceneNode* c1 = live.GetNode(live.FindNode("SentinelCube"));
        ASSERT_TRUE(c0 != nullptr);
        ASSERT_TRUE(c1 != nullptr);
        EXPECT_NEAR(c0->position.x, 1.0f, 0.001f);
        EXPECT_NEAR(c1->position.z, 6.0f, 0.001f);
        EXPECT_EQ(c1->parentIndex, 0);
    };

    // 1) Cyclic parent hierarchy (0 -> 1 -> 0) in versioned scene text
    const fs::path cyclicScene = sandbox.Child("cyclic.scene");
    WriteTextFile(cyclicScene, "# SparkEngine Scene v1.0\n"
                               "# name: BrokenCycle\n"
                               "cube \"NodeA\" 0 0 0 0 0 0 1 1 1 1 \"\" \"\" 0\n"
                               "cube \"NodeB\" 1 0 0 0 0 0 1 1 1 0 \"\" \"\" 0\n");
    EXPECT_FALSE(live.LoadScene(cyclicScene.wstring()));
    expectLiveSceneIntact();

    // 2) Self-parent (0 -> 0)
    const fs::path selfScene = sandbox.Child("self_parent.scene");
    WriteTextFile(selfScene, "# SparkEngine Scene v1.0\n"
                             "cube \"SelfNode\" 0 0 0 0 0 0 1 1 1 0 \"\" \"\" 0\n");
    EXPECT_FALSE(live.LoadScene(selfScene.wstring()));
    expectLiveSceneIntact();

    // 3) Non-finite (nan / inf) node position & scale
    const fs::path nanScene = sandbox.Child("nan_node.json");
    WriteTextFile(nanScene, "# SparkEngine Scene v1.0\n"
                            "cube \"NanNode\" nan 0 0 0 0 0 1 inf 1 -1 \"\" \"\" 0\n");
    EXPECT_FALSE(live.LoadScene(nanScene.wstring()));
    expectLiveSceneIntact();

    // 4) Corrupt / truncated .sparkscene
    const fs::path corruptReflected = sandbox.Child("corrupt.sparkscene");
    WriteTextFile(corruptReflected, "{\"version\": 1, \"entities\": [{\"id\": 1");
    EXPECT_FALSE(live.LoadScene(corruptReflected.wstring()));
    expectLiveSceneIntact();

    // 5) Empty path, traversal path, reserved device name, and NTFS junction escape
    EXPECT_FALSE(live.LoadScene(L""));
    EXPECT_FALSE(live.SaveScene(L""));
    EXPECT_FALSE(live.LoadScene((sandbox.Path() / ".." / "escape.scene").wstring()));
    EXPECT_FALSE(live.SaveScene((sandbox.Path() / ".." / "escape.scene").wstring()));
    EXPECT_FALSE(live.SaveScene(sandbox.Child("CON.scene").wstring()));

    const fs::path junctionDir = sandbox.Child("LinkedScenes");
    ASSERT_TRUE(SparkTestLinks::MakeDirectoryLink(outside, junctionDir));
    WriteTextFile(outside / "planted.scene", "# SparkEngine Scene v1.0\n"
                                             "cube \"OutsideCube\" 0 0 0 0 0 0 1 1 1 -1 \"\" \"\" 0\n");
    EXPECT_FALSE(live.LoadScene((junctionDir / "planted.scene").wstring()));
    EXPECT_FALSE(live.SaveScene((junctionDir / "escaped.scene").wstring()));
    EXPECT_FALSE(fs::exists(outside / "escaped.scene"));
    EXPECT_EQ(CountTmpFilesRecursively(sandbox.Path()), static_cast<size_t>(0));
    expectLiveSceneIntact();
}

TEST(Wave9PersistenceReplay_ReflectedSceneSaveLoadRollbackAndLinkRefusal)
{
    ScopedWave9TempDir sandbox("reflected_scene");
    ASSERT_TRUE(sandbox.Ready());
    const fs::path outside = sandbox.Child("outside");
    std::error_code ec;
    fs::create_directories(outside, ec);
    ASSERT_FALSE(static_cast<bool>(ec));

    ::World live;
    const SentinelWorldHandles sentinel = PopulateSentinelWorld(live);

    // 1) JSON that creates entity #0 ("LeakedEntity") and then fails on entity #1 ("nan 0 0")
    //    must roll back entity #0 so live World keeps ONLY its 2 sentinel entities!
    const std::string partialFailJson = R"json({
        "version": 1,
        "entities": [
            {"id": 500, "name": "LeakedCandidate", "parent": -1, "components": []},
            {"id": 501, "name": "BadFloatEntity", "parent": -1,
             "components": [{"type": "Transform", "fields": {"position": "nan 0.0 0.0"}}]}
        ]
    })json";
    std::string err;
    EXPECT_FALSE(Spark::DeserializeInto(live, partialFailJson, Spark::SceneDeserializeMode::Permissive, &err));
    EXPECT_TRUE(FindEntityByName(live, "LeakedCandidate") == entt::null);
    ExpectSentinelWorldIntact(live, sentinel);

    // 2) Cyclic parent hierarchy (600 -> 601 -> 600) in reflected JSON must fail closed & roll back.
    const std::string cyclicJson = R"json({
        "version": 1,
        "entities": [
            {"id": 600, "name": "CycleA", "parent": 601, "components": [{"type": "Transform", "fields": {}}]},
            {"id": 601, "name": "CycleB", "parent": 600, "components": [{"type": "Transform", "fields": {}}]}
        ]
    })json";
    EXPECT_FALSE(Spark::DeserializeInto(live, cyclicJson, Spark::SceneDeserializeMode::Permissive, &err));
    ExpectSentinelWorldIntact(live, sentinel);

    // 3) Dangling parent id (700 -> 99999) in reflected JSON must fail closed & roll back.
    const std::string danglingJson = R"json({
        "version": 1,
        "entities": [
            {"id": 700, "name": "OrphanChild", "parent": 99999, "components": [{"type": "Transform", "fields": {}}]}
        ]
    })json";
    EXPECT_FALSE(Spark::DeserializeInto(live, danglingJson, Spark::SceneDeserializeMode::Permissive, &err));
    ExpectSentinelWorldIntact(live, sentinel);

    // 4) SaveWorld / LoadWorld atomic round-trip + refusal of NTFS junction directory.
    const fs::path validScenePath = sandbox.Child("reflected_ok.json");
    ASSERT_TRUE(Spark::SaveWorld(live, validScenePath.string(), &err));
    EXPECT_EQ(CountTmpFilesRecursively(sandbox.Path()), static_cast<size_t>(0));

    const fs::path linkedScenes = sandbox.Child("linked_reflected");
    ASSERT_TRUE(SparkTestLinks::MakeDirectoryLink(outside, linkedScenes));
    EXPECT_FALSE(Spark::SaveWorld(live, (linkedScenes / "escape.json").string(), &err));
    EXPECT_EQ(CountAnyEntries(outside), static_cast<size_t>(0));
}

// ============================================================================
// 5. AsyncDatabasePool Parameter, Queue, Transaction Rollback & Close Hardening
// ============================================================================

TEST(Wave9PersistenceReplay_AsyncDatabaseRejectsNonFiniteEmbeddedNullAndOversizedParams)
{
    ScopedWave9TempDir sandbox("db_params");
    ASSERT_TRUE(sandbox.Ready());
    const std::string dbPath = sandbox.Child("params.kv").string();

    constexpr Spark::Persistence::PreparedStatementID kSetHero = 1;
    constexpr Spark::Persistence::PreparedStatementID kGetHero = 2;
    constexpr Spark::Persistence::PreparedStatementID kEmptyKeySet = 3;

    Spark::Persistence::AsyncDatabasePool pool;
    pool.PrepareStatement(kSetHero, "SET hero.hp ?0");
    pool.PrepareStatement(kGetHero, "GET hero.hp");
    pool.PrepareStatement(kEmptyKeySet, "SET   ");
    ASSERT_TRUE(pool.Open(dbPath, 2));

    ASSERT_TRUE(pool.SyncQuery(kSetHero, {MakeDbParam(int64_t{100})}).success);
    EXPECT_FALSE(pool.SyncQuery(kEmptyKeySet).success);

    // Non-finite doubles (NaN, +Inf, -Inf) must fail closed without overwriting hero.hp.
    for (const double badDouble : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
                                   -std::numeric_limits<double>::infinity()})
    {
        const auto syncRes = pool.SyncQuery(kSetHero, {MakeDbParam(badDouble)});
        EXPECT_FALSE(syncRes.success);
        const auto asyncRes = pool.AsyncQuery(kSetHero, {MakeDbParam(badDouble)}).get();
        EXPECT_FALSE(asyncRes.success);
    }

    // Embedded NUL in string parameter must fail closed.
    const std::string embeddedNull("bad\0value", 9);
    EXPECT_FALSE(pool.SyncQuery(kSetHero, {MakeDbParam(embeddedNull)}).success);
    EXPECT_FALSE(pool.AsyncQuery(kSetHero, {MakeDbParam(embeddedNull)}).get().success);

    // Oversized string and blob parameters (> kMaxParameterBytes) must fail closed before formatting SQL.
    const std::string oversized(Spark::Persistence::SQLiteConnection::kMaxParameterBytes + 1u, 'X');
    EXPECT_FALSE(pool.SyncQuery(kSetHero, {MakeDbParam(oversized)}).success);
    std::vector<uint8_t> oversizedBlob(Spark::Persistence::SQLiteConnection::kMaxParameterBytes + 1u, 0xABu);
    EXPECT_FALSE(pool.SyncQuery(kSetHero, {MakeDbParam(std::move(oversizedBlob))}).success);

    // Verify pre-existing row is untouched.
    const auto check = pool.SyncQuery(kGetHero);
    ASSERT_TRUE(check.success);
    ASSERT_TRUE(check.HasRows());
    EXPECT_EQ(check.rows[0].GetString(0), std::string("100"));

    pool.Close();
}

TEST(Wave9PersistenceReplay_AsyncDatabasePostCloseRejectionWithoutDeadlockOrDroppedCallbacks)
{
    ScopedWave9TempDir sandbox("db_close");
    ASSERT_TRUE(sandbox.Ready());
    const std::string dbPath = sandbox.Child("close.kv").string();

    constexpr Spark::Persistence::PreparedStatementID kSet = 10;
    constexpr Spark::Persistence::PreparedStatementID kGet = 11;

    Spark::Persistence::AsyncDatabasePool pool;
    pool.PrepareStatement(kSet, "SET status active");
    pool.PrepareStatement(kGet, "GET status");
    ASSERT_TRUE(pool.Open(dbPath, 2));
    ASSERT_TRUE(pool.AsyncQuery(kSet).get().success);

    pool.Close();
    // Repeated Close() must be idempotent.
    pool.Close();
    EXPECT_FALSE(pool.IsOpen());

    // Post-Close SyncQuery, AsyncQuery, and AsyncTransaction must reject immediately without deadlocking.
    const auto syncRejected = pool.SyncQuery(kGet);
    EXPECT_FALSE(syncRejected.success);

    auto queryFuture = pool.AsyncQuery(kGet);
    ASSERT_TRUE(queryFuture.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    EXPECT_FALSE(queryFuture.get().success);

    Spark::Persistence::Transaction tx;
    tx.Append(kSet);
    auto txFuture = pool.AsyncTransaction(std::move(tx));
    ASSERT_TRUE(txFuture.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    EXPECT_FALSE(txFuture.get().success);

    // Post-Close AsyncQueryWithCallback must deliver failure via ProcessCallbacks() and drain idempotently.
    int callbackInvocations = 0;
    bool observedFailure = false;
    pool.AsyncQueryWithCallback(kGet, {},
                                [&](Spark::Persistence::QueryResult r)
                                {
                                    ++callbackInvocations;
                                    observedFailure = !r.success;
                                });
    pool.ProcessCallbacks();
    EXPECT_EQ(callbackInvocations, 1);
    EXPECT_TRUE(observedFailure);

    // Second ProcessCallbacks() drain must be a no-op.
    pool.ProcessCallbacks();
    EXPECT_EQ(callbackInvocations, 1);
}

TEST(Wave9PersistenceReplay_AsyncDatabaseSyncReadersRaceClose)
{
    ScopedWave9TempDir sandbox("db_sync_close");
    ASSERT_TRUE(sandbox.Ready());
    Spark::Persistence::AsyncDatabasePool pool;
    pool.PrepareStatement(1, "SET status active");
    pool.PrepareStatement(2, "GET status");
    ASSERT_TRUE(pool.Open(Utf8Path(sandbox.Child("race.kv")), 2));
    ASSERT_TRUE(pool.SyncQuery(1).success);

    constexpr int kReaders = 4;
    std::barrier<> phase(kReaders + 1);
    std::atomic<int> failures{0};
    const auto validRead = [](const Spark::Persistence::QueryResult& result)
    { return result.success && result.rows.size() == 1 && result.rows.front().GetString(0) == "active"; };
    const auto closed = [](const Spark::Persistence::QueryResult& result)
    { return !result.success && result.rows.empty() && result.errorMessage == "Database pool is not open"; };
    const auto read = [&]()
    {
        if (!validRead(pool.SyncQuery(2)))
            ++failures;
        phase.arrive_and_wait();
        bool sawClosed = false;
        for (int i = 0; i < 1024; ++i)
        {
            const auto result = pool.SyncQuery(2);
            if (closed(result))
                sawClosed = true;
            else if (sawClosed || !validRead(result))
                ++failures;
        }
        phase.arrive_and_wait();
        if (!closed(pool.SyncQuery(2)))
            ++failures;
    };
    {
        std::vector<std::thread> readers;
        readers.reserve(kReaders);
        try
        {
            for (int i = 0; i < kReaders; ++i)
                readers.emplace_back(read);
            phase.arrive_and_wait();
            pool.Close();
            phase.arrive_and_wait();
        }
        catch (...)
        {
            // Release the readers if thread creation or Close throws. Drop any
            // unstarted participants and the coordinator from the current phase.
            for (std::size_t i = readers.size(); i <= kReaders; ++i)
                phase.arrive_and_drop();
            for (auto& reader : readers)
                reader.join();
            throw;
        }
        for (auto& reader : readers)
            reader.join();
    }
    EXPECT_EQ(failures.load(), 0);
    EXPECT_FALSE(pool.IsOpen());
}

TEST(Wave9PersistenceReplay_AsyncDatabaseUtf8AuthorityAndStoreRoundTrip)
{
    ScopedWave9TempDir sandbox("db_utf8");
    ASSERT_TRUE(sandbox.Ready());
    const auto native = sandbox.Path() / u8"db_\u00e9_\u65e5\u672c.kv";
    const auto dbPath = Utf8Path(native);
    auto lock = native;
    lock += ".lock";
    Spark::Persistence::AsyncDatabasePool pool;
    pool.PrepareStatement(1, "SET city Tokyo");
    pool.PrepareStatement(2, "GET city");
    ASSERT_TRUE(pool.Open(dbPath, 1));
    Spark::Persistence::AsyncDatabasePool competing;
    EXPECT_FALSE(competing.Open(dbPath, 1));
    ASSERT_TRUE(pool.SyncQuery(1).success);
    EXPECT_TRUE(fs::is_regular_file(native));
    pool.Close();
    EXPECT_TRUE(fs::is_regular_file(lock));
    EXPECT_EQ(CountAnyEntries(sandbox.Path()), size_t{2});

    ASSERT_TRUE(pool.Open(dbPath, 1));
    const auto result = pool.SyncQuery(2);
    ASSERT_TRUE(result.success);
    ASSERT_EQ(result.rows.size(), size_t{1});
    EXPECT_EQ(result.rows.front().GetString(0), std::string("Tokyo"));
    pool.Close();
}

TEST(Wave9PersistenceReplay_AsyncDatabaseTransactionFailureRollsBackLeavingPreExistingRowsIntact)
{
    ScopedWave9TempDir sandbox("db_tx_rollback");
    ASSERT_TRUE(sandbox.Ready());
    const std::string dbPath = sandbox.Child("tx_rollback.kv").string();

    constexpr Spark::Persistence::PreparedStatementID kSetBalance = 1;
    constexpr Spark::Persistence::PreparedStatementID kSetTemp = 2;
    constexpr Spark::Persistence::PreparedStatementID kGetBalance = 3;
    constexpr Spark::Persistence::PreparedStatementID kGetTemp = 4;
    constexpr Spark::Persistence::PreparedStatementID kUnknownStmt = 999;

    Spark::Persistence::AsyncDatabasePool pool;
    pool.PrepareStatement(kSetBalance, "SET acct.gold ?0");
    pool.PrepareStatement(kSetTemp, "SET acct.temp ?0");
    pool.PrepareStatement(kGetBalance, "GET acct.gold");
    pool.PrepareStatement(kGetTemp, "GET acct.temp");
    ASSERT_TRUE(pool.Open(dbPath, 2));

    ASSERT_TRUE(pool.SyncQuery(kSetBalance, {MakeDbParam(int64_t{500})}).success);

    // Transaction #1: overwrites acct.gold, inserts acct.temp, then fails on unknown statement ID.
    Spark::Persistence::Transaction badTx1;
    badTx1.Append(kSetBalance, {MakeDbParam(int64_t{0})});
    badTx1.Append(kSetTemp, {MakeDbParam(std::string("leaked"))});
    badTx1.Append(kUnknownStmt);
    const auto tx1Res = pool.AsyncTransaction(std::move(badTx1)).get();
    EXPECT_FALSE(tx1Res.success);

    // Transaction #2: overwrites acct.gold, then fails on NaN double binding.
    Spark::Persistence::Transaction badTx2;
    badTx2.Append(kSetBalance, {MakeDbParam(int64_t{1})});
    badTx2.Append(kSetTemp, {MakeDbParam(std::numeric_limits<double>::quiet_NaN())});
    const auto tx2Res = pool.AsyncTransaction(std::move(badTx2)).get();
    EXPECT_FALSE(tx2Res.success);

    // Pre-transaction balance must remain 500 and acct.temp must not exist.
    const auto balAfterRollback = pool.SyncQuery(kGetBalance);
    ASSERT_TRUE(balAfterRollback.success);
    ASSERT_TRUE(balAfterRollback.HasRows());
    EXPECT_EQ(balAfterRollback.rows[0].GetString(0), std::string("500"));
    EXPECT_FALSE(pool.SyncQuery(kGetTemp).HasRows());

    // Pool connection must not be wedged: a valid subsequent transaction commits cleanly!
    Spark::Persistence::Transaction goodTx;
    goodTx.Append(kSetBalance, {MakeDbParam(int64_t{750})});
    EXPECT_TRUE(pool.AsyncTransaction(std::move(goodTx)).get().success);

    const auto balAfterCommit = pool.SyncQuery(kGetBalance);
    ASSERT_TRUE(balAfterCommit.HasRows());
    EXPECT_EQ(balAfterCommit.rows[0].GetString(0), std::string("750"));

    pool.Close();
}

TEST(Wave9PersistenceReplay_AsyncDatabaseRefusesJunctionDirectoryAndDevicePath)
{
    ScopedWave9TempDir sandbox("db_confinement");
    ASSERT_TRUE(sandbox.Ready());
    const fs::path outside = sandbox.Child("outside");
    std::error_code ec;
    fs::create_directories(outside, ec);
    ASSERT_FALSE(static_cast<bool>(ec));

    const fs::path junctionDir = sandbox.Child("linked_db");
    ASSERT_TRUE(SparkTestLinks::MakeDirectoryLink(outside, junctionDir));

    Spark::Persistence::SQLiteConnection conn;
    EXPECT_FALSE(conn.Open(""));
    EXPECT_FALSE(conn.Open(std::string("bad\0db.kv", 9)));
    EXPECT_FALSE(conn.Open(sandbox.Child("CON.kv").string()));
    EXPECT_FALSE(conn.Open((junctionDir / "escaped.kv").string()));

    Spark::Persistence::AsyncDatabasePool pool;
    EXPECT_FALSE(pool.Open((junctionDir / "pool_escaped.kv").string(), 1));
    EXPECT_EQ(CountAnyEntries(outside), static_cast<size_t>(0));
}

// ============================================================================
// 6. ReplaySystem Checked Arithmetic, Stream Bounds, Interpolation & State Machine
// ============================================================================

TEST(Wave9PersistenceReplay_ReplayLoadTruncated64ByteMaxCountsFailsFastWithoutPrealloc)
{
    ScopedWave9TempDir sandbox("replay_trunc_counts");
    ASSERT_TRUE(sandbox.Ready());

    Spark::ReplaySystem replay;
    replay.SetMetadata("SentinelMap", "CTF");
    replay.StartRecording();
    Spark::ReplayEntityState sentinelEnt;
    sentinelEnt.entityId = 77;
    sentinelEnt.position = {3.0f, 6.0f, 9.0f};
    sentinelEnt.health = 85.0f;
    replay.RecordFrame({sentinelEnt}, 0.0f);
    replay.RecordFrame({sentinelEnt}, 1.0f);
    replay.StopRecording();
    ASSERT_EQ(replay.GetFrameCount(), static_cast<size_t>(2));

    // 1) <= 64-byte file claiming kMaxFrameCount (1,000,000) frames
    {
        std::vector<uint8_t> buf = MakeReplayHeaderBytes(Spark::kReplayMagic, Spark::kReplayVersion, 10.0f);
        AppendPodBytes(buf, Spark::kMaxFrameCount);
        buf.resize(64, 0);
        const fs::path p = sandbox.Child("max_frames_64b.replay");
        WriteBinaryFile(p, buf.data(), buf.size());

        const auto t0 = std::chrono::steady_clock::now();
        EXPECT_FALSE(replay.LoadFromFile(p.string()));
        const auto elapsedMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        EXPECT_LT(elapsedMs, 100);
    }

    // 2) <= 64-byte file claiming 1 frame with kMaxEntityCount (100,000) entities
    {
        std::vector<uint8_t> buf = MakeReplayHeaderBytes(Spark::kReplayMagic, Spark::kReplayVersion, 10.0f);
        AppendPodBytes(buf, uint32_t{1});
        AppendPodBytes(buf, 0.0f);
        AppendPodBytes(buf, uint32_t{0});
        AppendPodBytes(buf, Spark::kMaxEntityCount);
        buf.resize(64, 0);
        const fs::path p = sandbox.Child("max_entities_64b.replay");
        WriteBinaryFile(p, buf.data(), buf.size());
        EXPECT_FALSE(replay.LoadFromFile(p.string()));
    }

    // 3) <= 64-byte file claiming 0 frames and kMaxEventCount (1,000,000) events
    {
        std::vector<uint8_t> buf = MakeReplayHeaderBytes(Spark::kReplayMagic, Spark::kReplayVersion, 10.0f);
        AppendPodBytes(buf, uint32_t{0});
        AppendPodBytes(buf, Spark::kMaxEventCount);
        buf.resize(64, 0);
        const fs::path p = sandbox.Child("max_events_64b.replay");
        WriteBinaryFile(p, buf.data(), buf.size());
        EXPECT_FALSE(replay.LoadFromFile(p.string()));
    }

    // 4) Truncated file claiming 4096-byte mapName string when only 20 bytes remain
    {
        std::vector<uint8_t> buf;
        AppendPodBytes(buf, Spark::kReplayMagic);
        AppendPodBytes(buf, Spark::kReplayVersion);
        AppendPodBytes(buf, Spark::kMaxStringLength);
        buf.resize(32, 'A');
        const fs::path p = sandbox.Child("trunc_string_32b.replay");
        WriteBinaryFile(p, buf.data(), buf.size());
        EXPECT_FALSE(replay.LoadFromFile(p.string()));
    }

    // Sentinel replay state must remain completely intact!
    EXPECT_EQ(replay.GetFrameCount(), static_cast<size_t>(2));
    EXPECT_NEAR(replay.GetDuration(), 1.0f, 0.0001f);
    const auto frame0 = replay.GetCurrentFrameCopy();
    ASSERT_TRUE(frame0.has_value());
    ASSERT_EQ(frame0->entities.size(), static_cast<size_t>(1));
    EXPECT_EQ(frame0->entities[0].entityId, 77u);
    EXPECT_STR_CONTAINS(replay.Console_GetStatus(), "SentinelMap");
}

TEST(Wave9PersistenceReplay_ReplayLoadCorruptMagicVersionNegativeDurationAndTrailingGarbage)
{
    ScopedWave9TempDir sandbox("replay_corrupt");
    ASSERT_TRUE(sandbox.Ready());

    Spark::ReplaySystem replay;
    replay.SetMetadata("KeepMap", "KeepMode");
    replay.StartRecording();
    Spark::ReplayEntityState ent;
    ent.entityId = 12;
    replay.RecordFrame({ent}, 0.0f);
    replay.RecordFrame({ent}, 2.0f);
    replay.StopRecording();

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    // Bad magic
    {
        std::vector<uint8_t> buf = MakeReplayHeaderBytes(0xDEADBEEFu, Spark::kReplayVersion, 1.0f);
        AppendPodBytes(buf, uint32_t{0});
        AppendPodBytes(buf, uint32_t{0});
        const fs::path p = sandbox.Child("bad_magic.replay");
        WriteBinaryFile(p, buf.data(), buf.size());
        EXPECT_FALSE(replay.LoadFromFile(p.string()));
    }

    // Unsupported version
    {
        std::vector<uint8_t> buf = MakeReplayHeaderBytes(Spark::kReplayMagic, 99u, 1.0f);
        AppendPodBytes(buf, uint32_t{0});
        AppendPodBytes(buf, uint32_t{0});
        const fs::path p = sandbox.Child("bad_ver.replay");
        WriteBinaryFile(p, buf.data(), buf.size());
        EXPECT_FALSE(replay.LoadFromFile(p.string()));
    }

    // Negative / NaN / Inf duration
    for (const float badDur : {-0.5f, nan, inf})
    {
        std::vector<uint8_t> buf = MakeReplayHeaderBytes(Spark::kReplayMagic, Spark::kReplayVersion, badDur);
        AppendPodBytes(buf, uint32_t{0});
        AppendPodBytes(buf, uint32_t{0});
        const fs::path p = sandbox.Child("bad_dur.replay");
        WriteBinaryFile(p, buf.data(), buf.size());
        EXPECT_FALSE(replay.LoadFromFile(p.string()));
    }

    // Backwards frame timestamps (1.5f -> 0.5f) and NaN frame timestamp
    for (const float secondTs : {0.5f, nan})
    {
        std::vector<uint8_t> buf = MakeReplayHeaderBytes(Spark::kReplayMagic, Spark::kReplayVersion, 2.0f);
        AppendPodBytes(buf, uint32_t{2});
        AppendPodBytes(buf, 1.5f);
        AppendPodBytes(buf, uint32_t{0});
        AppendPodBytes(buf, uint32_t{0});
        AppendPodBytes(buf, secondTs);
        AppendPodBytes(buf, uint32_t{1});
        AppendPodBytes(buf, uint32_t{0});
        AppendPodBytes(buf, uint32_t{0});
        const fs::path p = sandbox.Child("bad_ts.replay");
        WriteBinaryFile(p, buf.data(), buf.size());
        EXPECT_FALSE(replay.LoadFromFile(p.string()));
    }

    // Non-finite entity position / rotation / velocity / health on disk
    for (int fieldCase = 0; fieldCase < 4; ++fieldCase)
    {
        std::vector<uint8_t> buf = MakeReplayHeaderBytes(Spark::kReplayMagic, Spark::kReplayVersion, 1.0f);
        AppendPodBytes(buf, uint32_t{1});
        AppendPodBytes(buf, 0.25f);
        AppendPodBytes(buf, uint32_t{0});
        AppendPodBytes(buf, uint32_t{1});
        Spark::ReplayEntityState badEnt;
        badEnt.entityId = 99u;
        if (fieldCase == 0)
        {
            badEnt.position.x = nan;
        }
        else if (fieldCase == 1)
        {
            badEnt.rotation.w = inf;
        }
        else if (fieldCase == 2)
        {
            badEnt.velocity.z = -inf;
        }
        else
        {
            badEnt.health = nan;
        }
        AppendPodBytes(buf, badEnt.entityId);
        AppendPodBytes(buf, badEnt.position);
        AppendPodBytes(buf, badEnt.rotation);
        AppendPodBytes(buf, badEnt.velocity);
        AppendPodBytes(buf, badEnt.health);
        AppendPodBytes(buf, badEnt.animationState);
        AppendPodBytes(buf, badEnt.flags);
        AppendPodBytes(buf, uint32_t{0});
        const fs::path p = sandbox.Child("bad_entity_float.replay");
        WriteBinaryFile(p, buf.data(), buf.size());
        EXPECT_FALSE(replay.LoadFromFile(p.string()));
    }

    // Trailing unconsumed garbage bytes after valid 0-frame/0-event stream
    {
        std::vector<uint8_t> buf = MakeReplayHeaderBytes(Spark::kReplayMagic, Spark::kReplayVersion, 1.0f);
        AppendPodBytes(buf, uint32_t{0});
        AppendPodBytes(buf, uint32_t{0});
        buf.push_back(0xAAu);
        const fs::path p = sandbox.Child("trailing.replay");
        WriteBinaryFile(p, buf.data(), buf.size());
        EXPECT_FALSE(replay.LoadFromFile(p.string()));
    }

    EXPECT_EQ(replay.GetFrameCount(), static_cast<size_t>(2));
    EXPECT_NEAR(replay.GetDuration(), 2.0f, 0.0001f);
    EXPECT_STR_CONTAINS(replay.Console_GetStatus(), "KeepMap");
}

TEST(Wave9PersistenceReplay_ReplayInterpolationZeroOneAndCoincidentTimestamps)
{
    ScopedWave9TempDir sandbox("replay_interp");
    ASSERT_TRUE(sandbox.Ready());

    // 1) 0-frame replay
    Spark::ReplaySystem emptyReplay;
    EXPECT_FALSE(emptyReplay.GetCurrentFrameCopy().has_value());
    EXPECT_TRUE(emptyReplay.GetCurrentFrame() == nullptr);
    EXPECT_FALSE(emptyReplay.SampleInterpolatedFrame(0.0f).has_value());
    EXPECT_FALSE(emptyReplay.SampleInterpolatedFrame().has_value());

    // 2) 1-frame replay
    Spark::ReplaySystem singleReplay;
    singleReplay.StartRecording();
    Spark::ReplayEntityState singleEnt;
    singleEnt.entityId = 5;
    singleEnt.position = {4.0f, 8.0f, 12.0f};
    singleEnt.health = 77.0f;
    singleReplay.RecordFrame({singleEnt}, 0.25f);
    singleReplay.StopRecording();
    ASSERT_EQ(singleReplay.GetFrameCount(), static_cast<size_t>(1));

    for (const float queryT : {-10.0f, 0.0f, 0.25f, 100.0f})
    {
        const auto sampled = singleReplay.SampleInterpolatedFrame(queryT);
        ASSERT_TRUE(sampled.has_value());
        ASSERT_EQ(sampled->entities.size(), static_cast<size_t>(1));
        EXPECT_NEAR(sampled->entities[0].position.x, 4.0f, 0.0001f);
        EXPECT_NEAR(sampled->entities[0].health, 77.0f, 0.0001f);
    }

    // 3) Coincident-timestamp frames (t0 == t1 == 1.0f, followed by t2 == 2.0f) loaded from file
    std::vector<uint8_t> buf = MakeReplayHeaderBytes(Spark::kReplayMagic, Spark::kReplayVersion, 2.0f);
    AppendPodBytes(buf, uint32_t{3});

    auto appendOneEntityFrame = [&](float ts, uint32_t frameNum, float posX)
    {
        AppendPodBytes(buf, ts);
        AppendPodBytes(buf, frameNum);
        AppendPodBytes(buf, uint32_t{1});
        Spark::ReplayEntityState st;
        st.entityId = 9;
        st.position = {posX, 0.0f, 0.0f};
        st.rotation = {0.0f, 0.0f, 0.0f, 1.0f};
        st.velocity = {1.0f, 0.0f, 0.0f};
        st.health = 100.0f;
        AppendPodBytes(buf, st.entityId);
        AppendPodBytes(buf, st.position);
        AppendPodBytes(buf, st.rotation);
        AppendPodBytes(buf, st.velocity);
        AppendPodBytes(buf, st.health);
        AppendPodBytes(buf, st.animationState);
        AppendPodBytes(buf, st.flags);
    };
    appendOneEntityFrame(1.0f, 0u, 10.0f);
    appendOneEntityFrame(1.0f, 1u, 20.0f);
    appendOneEntityFrame(2.0f, 2u, 30.0f);
    AppendPodBytes(buf, uint32_t{0}); // events

    const fs::path coincidentPath = sandbox.Child("coincident.replay");
    WriteBinaryFile(coincidentPath, buf.data(), buf.size());

    Spark::ReplaySystem coincidentReplay;
    ASSERT_TRUE(coincidentReplay.LoadFromFile(coincidentPath.string()));
    ASSERT_EQ(coincidentReplay.GetFrameCount(), static_cast<size_t>(3));

    for (const float queryT : {0.0f, 1.0f, 1.5f, 2.0f})
    {
        const auto sampled = coincidentReplay.SampleInterpolatedFrame(queryT);
        ASSERT_TRUE(sampled.has_value());
        ASSERT_EQ(sampled->entities.size(), static_cast<size_t>(1));
        EXPECT_TRUE(std::isfinite(sampled->entities[0].position.x));
        EXPECT_TRUE(std::isfinite(sampled->entities[0].health));
    }
    const auto midAfterCoincident = coincidentReplay.SampleInterpolatedFrame(1.5f);
    ASSERT_TRUE(midAfterCoincident.has_value());
    EXPECT_NEAR(midAfterCoincident->entities[0].position.x, 25.0f, 0.01f);
}

TEST(Wave9PersistenceReplay_ReplaySeekAndPlaybackSpeedBoundsSafety)
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    // 0-frame seek & speed safety
    Spark::ReplaySystem empty;
    empty.SeekTo(-10.0f);
    EXPECT_NEAR(empty.GetPlaybackTime(), 0.0f, 0.0001f);
    empty.SeekTo(1e9f);
    EXPECT_NEAR(empty.GetPlaybackTime(), 0.0f, 0.0001f);
    empty.SeekTo(nan);
    EXPECT_NEAR(empty.GetPlaybackTime(), 0.0f, 0.0001f);
    EXPECT_TRUE(empty.GetCurrentFrame() == nullptr);

    // Multi-frame seek & speed safety
    Spark::ReplaySystem replay;
    replay.SetRecordInterval(0.05f);
    replay.StartRecording();
    Spark::ReplayEntityState ent;
    ent.entityId = 1;
    replay.RecordFrame({ent}, 0.0f);
    replay.RecordFrame({ent}, 2.5f);
    Spark::ReplayEvent ev;
    ev.timestamp = 1.0f;
    ev.type = "ping";
    replay.RecordEvent(ev);
    replay.StopRecording();

    replay.SeekTo(-10.0f);
    EXPECT_NEAR(replay.GetPlaybackTime(), 0.0f, 0.0001f);

    replay.SeekTo(1e9f);
    EXPECT_NEAR(replay.GetPlaybackTime(), 2.5f, 0.0001f);

    replay.SeekTo(1.25f);
    replay.SeekTo(nan);
    replay.SeekTo(inf);
    replay.SeekTo(-inf);
    EXPECT_NEAR(replay.GetPlaybackTime(), 1.25f, 0.0001f);

    replay.SetPlaybackSpeed(2.0f);
    replay.SetPlaybackSpeed(nan);
    replay.SetPlaybackSpeed(inf);
    replay.SetPlaybackSpeed(-inf);
    EXPECT_NEAR(replay.GetPlaybackSpeed(), 2.0f, 0.0001f);

    replay.SetPlaybackSpeed(1e9f);
    EXPECT_LE(replay.GetPlaybackSpeed(), 64.0f);
    replay.SetPlaybackSpeed(-1e9f);
    EXPECT_GE(replay.GetPlaybackSpeed(), -64.0f);
    replay.SetPlaybackSpeed(1.0f);

    EXPECT_TRUE(replay.GetEventsNearTime(nan).empty());
    EXPECT_TRUE(replay.GetEventsNearTime(-1.0f).empty());
}

TEST(Wave9PersistenceReplay_ReplayRecordFrameAndEventRejectNonFiniteAndBackwardsInputs)
{
    ScopedWave9TempDir sandbox("replay_record_guards");
    ASSERT_TRUE(sandbox.Ready());

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    Spark::ReplaySystem replay;
    replay.SetRecordInterval(0.01f);
    replay.StartRecording();

    Spark::ReplayEntityState goodEnt;
    goodEnt.entityId = 1;
    goodEnt.position = {1.0f, 2.0f, 3.0f};
    goodEnt.health = 100.0f;

    // Negative and non-finite timestamps rejected
    replay.RecordFrame({goodEnt}, -1.0f);
    replay.RecordFrame({goodEnt}, nan);
    replay.RecordFrame({goodEnt}, inf);
    EXPECT_EQ(replay.GetFrameCount(), static_cast<size_t>(0));

    // Valid frame at t = 1.0f accepted
    replay.RecordFrame({goodEnt}, 1.0f);
    EXPECT_EQ(replay.GetFrameCount(), static_cast<size_t>(1));

    // Backwards timestamp t = 0.5f and NaN entity fields rejected
    replay.RecordFrame({goodEnt}, 0.5f);
    Spark::ReplayEntityState nanEnt = goodEnt;
    nanEnt.position.y = nan;
    replay.RecordFrame({nanEnt}, 2.0f);
    Spark::ReplayEntityState infHealthEnt = goodEnt;
    infHealthEnt.health = inf;
    replay.RecordFrame({infHealthEnt}, 2.0f);
    EXPECT_EQ(replay.GetFrameCount(), static_cast<size_t>(1));

    // Invalid events rejected; valid event accepted
    Spark::ReplayEvent badEv;
    badEv.timestamp = nan;
    badEv.type = "bad";
    replay.RecordEvent(badEv);
    badEv.timestamp = -2.0f;
    replay.RecordEvent(badEv);
    badEv.timestamp = 1.0f;
    badEv.position.z = inf;
    replay.RecordEvent(badEv);

    Spark::ReplayEvent goodEv;
    goodEv.timestamp = 1.0f;
    goodEv.type = "valid_event";
    replay.RecordEvent(goodEv);

    replay.RecordFrame({goodEnt}, 2.0f);
    replay.StopRecording();
    EXPECT_EQ(replay.GetFrameCount(), static_cast<size_t>(2));

    const fs::path outPath = sandbox.Child("clean_guarded.replay");
    ASSERT_TRUE(replay.SaveToFile(outPath.string()));
    Spark::ReplaySystem loaded;
    ASSERT_TRUE(loaded.LoadFromFile(outPath.string()));
    loaded.SeekTo(1.0f);
    const auto events = loaded.GetEventsNearTime(0.1f);
    ASSERT_EQ(events.size(), static_cast<size_t>(1));
    EXPECT_EQ(events[0].type, std::string("valid_event"));
}

TEST(Wave9PersistenceReplay_ReplayTrailingEventExtendsPlaybackThroughRoundTrip)
{
    ScopedWave9TempDir sandbox("trailing_event");
    ASSERT_TRUE(sandbox.Ready());
    const auto path = Utf8Path(sandbox.Child("tail.replay"));
    Spark::ReplaySystem writer;
    writer.StartRecording();
    writer.RecordFrame({}, 0.0f);
    Spark::ReplayEvent event;
    event.type = "finish";
    event.timestamp = 3.0f;
    writer.RecordEvent(event);
    EXPECT_NEAR(writer.GetDuration(), 3.0f, 0.0001f);
    writer.RecordFrame({}, 1.0f);
    event.type = "earlier";
    event.timestamp = 2.0f;
    writer.RecordEvent(event);
    EXPECT_NEAR(writer.GetDuration(), 3.0f, 0.0001f);
    writer.StopRecording();
    EXPECT_NEAR(writer.GetDuration(), 3.0f, 0.0001f);
    ASSERT_TRUE(writer.SaveToFile(path));

    Spark::ReplaySystem reader;
    ASSERT_TRUE(reader.LoadFromFile(path));
    EXPECT_NEAR(reader.GetDuration(), 3.0f, 0.0001f);
    reader.StartPlayback();
    reader.UpdatePlayback(1.5f);
    EXPECT_TRUE(reader.GetPlaybackState() == Spark::PlaybackState::Playing);
    reader.UpdatePlayback(1.5f);
    EXPECT_TRUE(reader.GetPlaybackState() == Spark::PlaybackState::Stopped);
    EXPECT_NEAR(reader.GetPlaybackTime(), 3.0f, 0.0001f);
    const auto events = reader.GetEventsNearTime(0.0f);
    ASSERT_EQ(events.size(), size_t{1});
    EXPECT_EQ(events.front().type, std::string("finish"));

    writer.StartRecording();
    writer.RecordFrame({}, 0.0f);
    writer.RecordEvent(event);
    writer.StartPlayback();
    EXPECT_FALSE(writer.IsRecording());
    EXPECT_NEAR(writer.GetDuration(), 2.0f, 0.0001f);
}

TEST(Wave9PersistenceReplay_ReplayRejectsOutOfRangeEventOnSaveAndLoad)
{
    ScopedWave9TempDir sandbox("event_bounds");
    ASSERT_TRUE(sandbox.Ready());
    const auto good = sandbox.Child("good.replay");
    const auto bad = sandbox.Child("bad.replay");
    Spark::ReplayData data;
    data.duration = 1.0f;
    auto& event = data.events.emplace_back();
    event.timestamp = data.duration;
    event.type = "boundary";
    ASSERT_TRUE(Spark::SaveReplayDataToFile(data, Utf8Path(good)));
    const auto original = ReadBinaryFile(good);
    Spark::ReplaySystem reader;
    ASSERT_TRUE(reader.LoadFromFile(Utf8Path(good)));
    reader.SeekTo(1.0f);

    // With no frames the first event timestamp immediately follows the two counts.
    const auto offset =
        MakeReplayHeaderBytes(Spark::kReplayMagic, Spark::kReplayVersion, data.duration, data.mapName, data.gameMode)
            .size() +
        2 * sizeof(uint32_t);
    ASSERT_TRUE(original.size() >= offset + sizeof(float));
    for (float timestamp :
         {-0.25f, 1.25f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()})
    {
        event.timestamp = timestamp;
        EXPECT_FALSE(Spark::SaveReplayDataToFile(data, Utf8Path(good)));
        EXPECT_TRUE(ReadBinaryFile(good) == original);

        auto corrupt = original;
        std::memcpy(corrupt.data() + offset, &timestamp, sizeof(timestamp));
        WriteBinaryFile(bad, corrupt.data(), corrupt.size());
        ASSERT_TRUE(ReadBinaryFile(bad) == corrupt);
        EXPECT_FALSE(reader.LoadFromFile(Utf8Path(bad)));
        EXPECT_NEAR(reader.GetPlaybackTime(), 1.0f, 0.0001f);
        const auto retained = reader.GetEventsNearTime(0.0f);
        ASSERT_EQ(retained.size(), size_t{1});
        EXPECT_EQ(retained.front().type, std::string("boundary"));
    }
}

TEST(Wave9PersistenceReplay_ReplayCrossModeStateTransitionsAreIdempotent)
{
    Spark::ReplaySystem replay;
    replay.SetRecordInterval(0.05f);

    // 1) StartRecording -> RecordFrame -> RecordEvent -> StartPlayback WHILE recording
    replay.StartRecording();
    EXPECT_TRUE(replay.IsRecording());
    EXPECT_TRUE(replay.GetPlaybackState() == Spark::PlaybackState::Stopped);

    Spark::ReplayEntityState e1;
    e1.entityId = 10;
    e1.position = {5.0f, 0.0f, 0.0f};
    replay.RecordFrame({e1}, 0.0f);
    replay.RecordFrame({e1}, 1.0f);
    Spark::ReplayEvent ev1;
    ev1.timestamp = 0.5f;
    ev1.type = "first_session_event";
    replay.RecordEvent(ev1);

    // Calling StartPlayback while recording must stop recording cleanly and enter Playing.
    replay.StartPlayback();
    EXPECT_FALSE(replay.IsRecording());
    EXPECT_TRUE(replay.GetPlaybackState() == Spark::PlaybackState::Playing);
    EXPECT_NEAR(replay.GetDuration(), 1.0f, 0.0001f);

    // Pause -> Resume -> Seek while playing
    replay.PausePlayback();
    EXPECT_TRUE(replay.GetPlaybackState() == Spark::PlaybackState::Paused);
    replay.PausePlayback(); // repeated Pause is idempotent
    EXPECT_TRUE(replay.GetPlaybackState() == Spark::PlaybackState::Paused);
    replay.ResumePlayback();
    EXPECT_TRUE(replay.GetPlaybackState() == Spark::PlaybackState::Playing);
    replay.SeekTo(0.5f);
    EXPECT_NEAR(replay.GetPlaybackTime(), 0.5f, 0.0001f);

    // 2) Calling StartRecording WHILE Playing (and with killcam active) must stop playback/killcam,
    //    reset playback cursor to 0, and purge prior frames & events!
    replay.StartKillCam(0.25f, 10u);
    EXPECT_TRUE(replay.IsKillCamActive());
    EXPECT_TRUE(replay.GetPlaybackState() == Spark::PlaybackState::Playing);

    replay.StartRecording();
    EXPECT_TRUE(replay.IsRecording());
    EXPECT_FALSE(replay.IsKillCamActive());
    EXPECT_TRUE(replay.GetPlaybackState() == Spark::PlaybackState::Stopped);
    EXPECT_NEAR(replay.GetPlaybackTime(), 0.0f, 0.0001f);
    EXPECT_EQ(replay.GetFrameCount(), static_cast<size_t>(0));
    EXPECT_TRUE(replay.GetEventsNearTime(10.0f).empty());

    Spark::ReplayEntityState e2;
    e2.entityId = 20;
    replay.RecordFrame({e2}, 0.0f);
    replay.RecordFrame({e2}, 0.5f);

    // Repeated StopRecording and repeated StopPlayback must be idempotent.
    replay.StopRecording();
    EXPECT_FALSE(replay.IsRecording());
    EXPECT_NEAR(replay.GetDuration(), 0.5f, 0.0001f);
    replay.StopRecording();
    EXPECT_FALSE(replay.IsRecording());
    EXPECT_NEAR(replay.GetDuration(), 0.5f, 0.0001f);

    replay.StartPlayback();
    replay.StopPlayback();
    EXPECT_TRUE(replay.GetPlaybackState() == Spark::PlaybackState::Stopped);
    replay.StopPlayback();
    EXPECT_TRUE(replay.GetPlaybackState() == Spark::PlaybackState::Stopped);
    EXPECT_EQ(replay.GetFrameCount(), static_cast<size_t>(2));
}

TEST(Wave9PersistenceReplay_ReplayAtomicSaveLoadRoundTripAndJunctionRefusal)
{
    ScopedWave9TempDir sandbox("replay_atomic_io");
    ASSERT_TRUE(sandbox.Ready());
    const fs::path outside = sandbox.Child("outside");
    std::error_code ec;
    fs::create_directories(outside, ec);
    ASSERT_FALSE(static_cast<bool>(ec));

    Spark::ReplaySystem writer;
    writer.SetMetadata("OrbitalStation", "TeamDM");
    writer.SetRecordInterval(0.05f);
    writer.StartRecording();

    Spark::ReplayEntityState actorA;
    actorA.entityId = 101;
    actorA.position = {1.0f, 2.0f, 3.0f};
    actorA.velocity = {0.5f, 0.0f, -0.5f};
    actorA.health = 100.0f;
    actorA.flags = Spark::ReplayFlags::Alive | Spark::ReplayFlags::Visible;

    Spark::ReplayEntityState actorB = actorA;
    actorB.position = {11.0f, 12.0f, 13.0f};
    actorB.health = 40.0f;

    writer.RecordFrame({actorA}, 0.0f);
    writer.RecordFrame({actorB}, 0.5f);

    Spark::ReplayEvent frag;
    frag.timestamp = 0.25f;
    frag.type = "railgun_hit";
    frag.sourceEntity = 202;
    frag.targetEntity = 101;
    frag.position = {6.0f, 7.0f, 8.0f};
    frag.data = "60dmg";
    writer.RecordEvent(frag);
    writer.StopRecording();

    const fs::path replayFile = sandbox.Child("match.replay");
    ASSERT_TRUE(writer.SaveToFile(replayFile.string()));
    // Atomic overwrite of existing replay file leaves 0 .tmp files.
    ASSERT_TRUE(writer.SaveToFile(replayFile.string()));
    EXPECT_EQ(CountTmpFilesRecursively(sandbox.Path()), static_cast<size_t>(0));

    // Refuse NTFS junction directory escape and Windows reserved device path on SaveToFile & LoadFromFile.
    const fs::path linkedReplays = sandbox.Child("linked_replays");
    ASSERT_TRUE(SparkTestLinks::MakeDirectoryLink(outside, linkedReplays));
    EXPECT_FALSE(writer.SaveToFile((linkedReplays / "escape.replay").string()));
    EXPECT_FALSE(writer.SaveToFile(sandbox.Child("NUL.replay").string()));
    EXPECT_FALSE(writer.SaveToFile(""));
    EXPECT_EQ(CountAnyEntries(outside), static_cast<size_t>(0));

    Spark::ReplaySystem reader;
    EXPECT_FALSE(reader.LoadFromFile((linkedReplays / "escape.replay").string()));
    ASSERT_TRUE(reader.LoadFromFile(replayFile.string()));
    EXPECT_EQ(reader.GetFrameCount(), static_cast<size_t>(2));
    EXPECT_NEAR(reader.GetDuration(), 0.5f, 0.0001f);

    reader.SeekTo(0.25f);
    const auto events = reader.GetEventsNearTime(0.05f);
    ASSERT_EQ(events.size(), static_cast<size_t>(1));
    EXPECT_EQ(events[0].type, std::string("railgun_hit"));
    EXPECT_EQ(events[0].data, std::string("60dmg"));

    const auto mid = reader.SampleInterpolatedFrame(0.25f);
    ASSERT_TRUE(mid.has_value());
    ASSERT_EQ(mid->entities.size(), static_cast<size_t>(1));
    EXPECT_NEAR(mid->entities[0].position.x, 6.0f, 0.01f);
    EXPECT_NEAR(mid->entities[0].health, 70.0f, 0.01f);
}

TEST(Wave9PersistenceReplay_SaveSystemSymlinkOrDirectoryTargetRefusalPreservesCanary)
{
    ScopedWave9TempDir sandbox("save_target_guard");
    ASSERT_TRUE(sandbox.Ready());

    Spark::SaveSystem& ss = Spark::SaveSystem::GetInstance();
    ss.SetFileCache(nullptr);
    ASSERT_TRUE(ss.Initialize(sandbox.Path().string()));

    // Squatting a directory on <slot>.spark_save must fail Save, Load, SaveExists, GetSaveMetadata cleanly
    // with 0 leftover .tmp files.
    std::error_code ec;
    fs::create_directories(sandbox.Child("squatted.spark_save") / "inner", ec);
    ASSERT_FALSE(static_cast<bool>(ec));

    ::World world;
    const SentinelWorldHandles sentinel = PopulateSentinelWorld(world);
    Spark::SaveMetadata meta;
    meta.saveName = "Squatted";

    EXPECT_FALSE(ss.Save("squatted", world, meta));
    EXPECT_FALSE(ss.SaveExists("squatted"));
    Spark::SaveMetadata outMeta;
    EXPECT_FALSE(ss.GetSaveMetadata("squatted", outMeta));
    EXPECT_FALSE(ss.Load("squatted", world));
    ExpectSentinelWorldIntact(world, sentinel);
    EXPECT_EQ(CountTmpFilesRecursively(sandbox.Path()), static_cast<size_t>(0));
}
