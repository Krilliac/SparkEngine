/**
 * @file OrchestrationJournal.cpp
 * @brief Atomic, bounded orchestration journal implementation.
 */

#include "OrchestrationJournal.h"
#include "ServiceFileIO.h"
#include "Utils/SaveFileDurability.h"

#include <atomic>
#include <chrono>
#include <limits>
#include <mutex>
#include <system_error>
#include <unordered_map>
#include <unordered_set>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace Spark::Daemon
{
    namespace
    {
        constexpr std::string_view kMagic = "SPORCH2";
        constexpr size_t kMaximumJournalBlob = 8 * 1024 * 1024;
        constexpr uint32_t kWalMagic = 0x4C415753;

        // A commit is snapshot + WAL, and compaction is snapshot + truncate.
        // Keep those compound operations indivisible between local callers.
        std::recursive_mutex& JournalMutex()
        {
            static std::recursive_mutex mutex;
            return mutex;
        }

        enum class WalKind : uint8_t
        {
            Intent = 1,
            Commit = 2,
        };

        uint64_t Checksum(const std::vector<uint8_t>& bytes) noexcept
        {
            uint64_t hash = 0xcbf29ce484222325ull;
            for (uint8_t byte : bytes)
            {
                hash ^= byte;
                hash *= 0x100000001b3ull;
            }
            return hash;
        }

        std::filesystem::path WalPath(const std::filesystem::path& path)
        {
            auto wal = path;
            wal += ".wal";
            return wal;
        }

        bool DurableWrite(const std::filesystem::path& path, const std::vector<uint8_t>& bytes, bool append,
                          bool exclusive = false)
        {
#if defined(_WIN32)
            HANDLE file = ::CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                        exclusive ? CREATE_NEW : OPEN_ALWAYS,
                                        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (file == INVALID_HANDLE_VALUE)
                return false;
            bool succeeded = false;
            const auto closeFile = Spark::MakeScopeExit(
                [&]
                {
                    ::CloseHandle(file);
                    if (exclusive && !succeeded)
                        (void)::DeleteFileW(path.c_str());
                });
            BY_HANDLE_FILE_INFORMATION information{};
            LARGE_INTEGER previousSize{};
            if (::GetFileType(file) != FILE_TYPE_DISK || !::GetFileInformationByHandle(file, &information) ||
                (information.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0 ||
                information.nNumberOfLinks != 1 || !::GetFileSizeEx(file, &previousSize) || previousSize.QuadPart < 0 ||
                static_cast<uint64_t>(previousSize.QuadPart) > kMaximumJournalBlob ||
                bytes.size() > kMaximumJournalBlob - (append ? static_cast<size_t>(previousSize.QuadPart) : 0))
                return false;
            LARGE_INTEGER position{};
            if (!::SetFilePointerEx(file, position, nullptr, append ? FILE_END : FILE_BEGIN) ||
                (!append && !::SetEndOfFile(file)))
                return false;
            size_t offset = 0;
            while (offset < bytes.size())
            {
                DWORD written = 0;
                if (!::WriteFile(file, bytes.data() + offset, static_cast<DWORD>(bytes.size() - offset), &written,
                                 nullptr) ||
                    written == 0)
                {
                    if (append && ::SetFilePointerEx(file, previousSize, nullptr, FILE_BEGIN))
                        (void)::SetEndOfFile(file);
                    return false;
                }
                offset += written;
            }
            succeeded = ::FlushFileBuffers(file) != FALSE;
            return succeeded;
#else
            const int file = ::open(path.c_str(),
                                    O_CREAT | O_WRONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | (append ? O_APPEND : 0) |
                                        (exclusive ? O_EXCL : 0),
                                    S_IRUSR | S_IWUSR);
            if (file < 0)
                return false;
            bool succeeded = false;
            const auto closeFile = Spark::MakeScopeExit(
                [&]
                {
                    ::close(file);
                    if (exclusive && !succeeded)
                        (void)::unlink(path.c_str());
                });
            struct stat information
            {
            };
            if (::flock(file, LOCK_EX | LOCK_NB) != 0 || ::fstat(file, &information) != 0 ||
                !S_ISREG(information.st_mode) || information.st_nlink != 1 || information.st_size < 0 ||
                static_cast<uint64_t>(information.st_size) > kMaximumJournalBlob ||
                bytes.size() > kMaximumJournalBlob - (append ? static_cast<size_t>(information.st_size) : 0) ||
                (!append && ::ftruncate(file, 0) != 0))
                return false;
            size_t position = 0;
            while (position < bytes.size())
            {
                const ssize_t written = ::write(file, bytes.data() + position, bytes.size() - position);
                if (written < 0 && errno == EINTR)
                    continue;
                if (written <= 0)
                {
                    // A failed append must not strand a torn record in front of
                    // subsequent successful records, which recovery would ignore.
                    if (append && ::ftruncate(file, information.st_size) != 0)
                    {
                    }
                    return false;
                }
                position += static_cast<size_t>(written);
            }
            succeeded = ::fsync(file) == 0;
            return succeeded;
#endif
        }

        /// OrchestrationService turns persisted Unix times into system_clock time points; a
        /// value that conversion cannot represent (or one before the epoch) is corruption.
        bool IsRepresentableUnixMilliseconds(int64_t value) noexcept
        {
            constexpr auto kMaximum =
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::duration::max())
                    .count();
            return value >= 0 && value <= kMaximum;
        }

        bool IsValidJournalState(const OrchestrationJournalState& state)
        {
            std::unordered_set<std::string> processIds;
            for (const auto& process : state.processes)
            {
                if (process.definition.id.empty() || process.definition.id != process.status.id ||
                    process.status.processId < 0 || !processIds.insert(process.definition.id).second ||
                    !IsRepresentableUnixMilliseconds(process.status.drainDeadlineUnixMilliseconds))
                {
                    return false;
                }
                for (int64_t timestamp : process.crashTimestampsUnixMilliseconds)
                {
                    if (!IsRepresentableUnixMilliseconds(timestamp))
                    {
                        return false;
                    }
                }
            }

            std::unordered_set<std::string> clients;
            for (const auto& mutation : state.mutations)
            {
                if (mutation.clientInstance.empty() || mutation.sequence == 0 ||
                    !clients.insert(mutation.clientInstance).second)
                {
                    return false;
                }
            }
            return true;
        }

        bool ReadFileBounded(const std::filesystem::path& path, std::vector<uint8_t>& bytes)
        {
            return ReadServiceFile(path, kMaximumJournalBlob, bytes, true);
        }
    } // namespace

    std::optional<OrchestrationJournalState> LoadOrchestrationJournal(const std::filesystem::path& path,
                                                                      size_t maximumProcesses, size_t maximumClients)
    {
        std::lock_guard lock(JournalMutex());
        std::vector<uint8_t> bytes;
        if (!ReadFileBounded(path, bytes))
            return std::nullopt;
        if (bytes.empty())
        {
            std::error_code error;
            // A missing snapshot is a new journal; an existing empty snapshot
            // is corruption and must not silently discard the replay ledger.
            return !std::filesystem::exists(path, error) && !error
                       ? std::optional<OrchestrationJournalState>{OrchestrationJournalState{}}
                       : std::nullopt;
        }

        Wire::Reader reader(bytes);
        std::string magic;
        uint32_t processCount = 0;
        if (!reader.ReadString(magic, kMagic.size()) || magic != kMagic || !Wire::ReadVersion(reader) ||
            !reader.Read(processCount) || processCount > maximumProcesses)
            return std::nullopt;

        OrchestrationJournalState state;
        state.processes.reserve(processCount);
        for (uint32_t index = 0; index < processCount; ++index)
        {
            std::vector<uint8_t> definitionBytes;
            std::vector<uint8_t> statusBytes;
            uint8_t desired = 0;
            uint32_t crashCount = 0;
            if (!reader.ReadBytes(definitionBytes, kMaximumJournalBlob) ||
                !reader.ReadBytes(statusBytes, kMaximumJournalBlob) || !reader.Read(desired) || desired > 1 ||
                !reader.Read(crashCount) || crashCount > 100)
                return std::nullopt;
            MutationKey ignored;
            JournalProcess process;
            std::vector<ProcessStatus> statuses;
            if (!DecodeProcessDefinition(definitionBytes, ignored, process.definition) ||
                !DecodeProcessStatuses(statusBytes, statuses, 1) || statuses.size() != 1)
            {
                return std::nullopt;
            }
            process.status = std::move(statuses.front());
            process.desiredRunning = desired != 0;
            process.crashTimestampsUnixMilliseconds.resize(crashCount);
            for (auto& timestamp : process.crashTimestampsUnixMilliseconds)
            {
                if (!reader.Read(timestamp))
                {
                    return std::nullopt;
                }
            }
            state.processes.push_back(std::move(process));
        }

        uint32_t mutationCount = 0;
        if (!reader.Read(mutationCount) || mutationCount > maximumClients)
            return std::nullopt;
        state.mutations.reserve(mutationCount);
        for (uint32_t index = 0; index < mutationCount; ++index)
        {
            JournalMutation mutation;
            if (!reader.ReadString(mutation.clientInstance, kMaximumClientInstanceLength) ||
                !reader.Read(mutation.sequence) || !reader.Read(mutation.response.messageType) ||
                !reader.ReadBytes(mutation.response.payload, kMaximumJournalBlob))
            {
                return std::nullopt;
            }
            state.mutations.push_back(std::move(mutation));
        }
        if (!reader.Finished() || !IsValidJournalState(state))
        {
            return std::nullopt;
        }
        return state;
    }

    bool WriteOrchestrationJournal(const std::filesystem::path& path, const OrchestrationJournalState& state)
    {
        std::lock_guard lock(JournalMutex());
        if (state.processes.size() > std::numeric_limits<uint32_t>::max() ||
            state.mutations.size() > std::numeric_limits<uint32_t>::max() || !IsValidJournalState(state))
        {
            return false;
        }
        Wire::Writer writer;
        if (!writer.WriteString(kMagic, kMagic.size()))
            return false;
        Wire::WriteVersion(writer);
        writer.Write<uint32_t>(static_cast<uint32_t>(state.processes.size()));
        for (const auto& process : state.processes)
        {
            if (process.crashTimestampsUnixMilliseconds.size() > 100)
                return false;
            std::vector<uint8_t> definitionBytes;
            std::vector<uint8_t> statusBytes;
            if (!EncodeProcessDefinition({"journal", 1}, process.definition, definitionBytes) ||
                !EncodeProcessStatuses({process.status}, statusBytes) ||
                !writer.WriteBytes(definitionBytes, kMaximumJournalBlob) ||
                !writer.WriteBytes(statusBytes, kMaximumJournalBlob))
                return false;
            writer.Write<uint8_t>(process.desiredRunning ? 1 : 0);
            writer.Write<uint32_t>(static_cast<uint32_t>(process.crashTimestampsUnixMilliseconds.size()));
            for (int64_t timestamp : process.crashTimestampsUnixMilliseconds)
                writer.Write(timestamp);
        }
        writer.Write<uint32_t>(static_cast<uint32_t>(state.mutations.size()));
        for (const auto& mutation : state.mutations)
        {
            if (!writer.WriteString(mutation.clientInstance, kMaximumClientInstanceLength))
                return false;
            writer.Write(mutation.sequence);
            writer.Write(mutation.response.messageType);
            if (!writer.WriteBytes(mutation.response.payload, kMaximumJournalBlob))
                return false;
        }

        // LoadOrchestrationJournal rejects a whole snapshot above this bound.
        // Enforce the same bound before creating a temporary file so an
        // unreadable snapshot can never replace the last known-good state.
        auto bytes = writer.Take();
        if (bytes.size() > kMaximumJournalBlob)
            return false;

        std::error_code error;
        if (!path.parent_path().empty())
            std::filesystem::create_directories(path.parent_path(), error);
        if (error)
            return false;
        static std::atomic<uint64_t> stagingSequence{0};
        auto temporary = path;
#if defined(_WIN32)
        const auto processId = ::GetCurrentProcessId();
#else
        const auto processId = ::getpid();
#endif
        temporary += ".tmp." + std::to_string(processId) + "." +
                     std::to_string(stagingSequence.fetch_add(1, std::memory_order_relaxed));
        if (!DurableWrite(temporary, bytes, false, true))
            return false;
        const auto cleanup = Spark::MakeScopeExit([&] { std::filesystem::remove(temporary, error); });
        return Spark::SaveFileDurability::ReplaceFileAtomically(temporary, path, error) ==
               Spark::SaveFileDurability::ReplaceOutcome::CommittedDurable;
    }

    namespace
    {
        bool AppendWalRecord(const std::filesystem::path& path, const std::vector<uint8_t>& payload)
        {
            Wire::Writer frame;
            frame.Write(kWalMagic);
            frame.Write<uint32_t>(static_cast<uint32_t>(payload.size()));
            frame.Write(Checksum(payload));
            if (!frame.WriteBytes(payload, kMaximumJournalBlob))
                return false;
            return DurableWrite(WalPath(path), frame.Take(), true);
        }

        std::string MutationIdentity(const MutationKey& key)
        {
            return key.clientInstance + "\n" + std::to_string(key.sequence);
        }
    } // namespace

    bool AppendOrchestrationIntent(const std::filesystem::path& path, const OrchestrationIntent& intent)
    {
        std::lock_guard lock(JournalMutex());
        Wire::Writer writer;
        writer.Write(WalKind::Intent);
        if (!WriteMutationKey(writer, intent.key))
            return false;
        writer.Write(intent.messageType);
        if (!writer.WriteString(intent.processId, kMaximumProcessIdLength))
            return false;
        writer.Write(intent.processIdBefore);
        writer.Write(intent.processStartTokenBefore);
        return AppendWalRecord(path, writer.Take());
    }

    bool AppendOrchestrationCommit(const std::filesystem::path& path, const MutationKey& key,
                                   const OrchestrationJournalState& state)
    {
        std::lock_guard lock(JournalMutex());
        // The atomic snapshot is the authoritative post-operation state. The
        // following small WAL record closes the preceding intent. If a crash
        // occurs between these writes, recovery recognizes the mutation in the
        // snapshot and treats the intent as committed.
        if (!WriteOrchestrationJournal(path, state))
            return false;
        Wire::Writer writer;
        writer.Write(WalKind::Commit);
        if (!WriteMutationKey(writer, key))
            return false;
        if (!AppendWalRecord(path, writer.Take()))
            return false;
        std::error_code error;
        const auto walSize = std::filesystem::file_size(WalPath(path), error);
        if (!error && walSize > 1024 * 1024)
            return DurableWrite(WalPath(path), {}, false);
        return true;
    }

    std::optional<OrchestrationJournalState> RecoverOrchestrationJournal(const std::filesystem::path& path,
                                                                         size_t maximumProcesses, size_t maximumClients)
    {
        std::lock_guard lock(JournalMutex());
        auto recovered = LoadOrchestrationJournal(path, maximumProcesses, maximumClients);
        if (!recovered)
            return std::nullopt;
        std::vector<uint8_t> wal;
        if (!ReadFileBounded(WalPath(path), wal))
            return std::nullopt;

        std::unordered_map<std::string, MutationKey> pending;
        size_t position = 0;
        while (wal.size() - position >= 20)
        {
            std::vector<uint8_t> headerBytes(wal.begin() + static_cast<std::ptrdiff_t>(position),
                                             wal.begin() + static_cast<std::ptrdiff_t>(position + 16));
            Wire::Reader header(headerBytes);
            uint32_t magic = 0;
            uint32_t payloadSize = 0;
            uint64_t checksum = 0;
            if (!header.Read(magic) || !header.Read(payloadSize) || !header.Read(checksum) || magic != kWalMagic ||
                payloadSize > kMaximumJournalBlob || payloadSize > wal.size() - position - 20)
                break; // Torn/invalid tail: preserve every prior complete record.
            const uint32_t duplicateSize =
                static_cast<uint32_t>(wal[position + 16]) | (static_cast<uint32_t>(wal[position + 17]) << 8) |
                (static_cast<uint32_t>(wal[position + 18]) << 16) | (static_cast<uint32_t>(wal[position + 19]) << 24);
            if (duplicateSize != payloadSize)
                break;
            std::vector<uint8_t> payload(wal.begin() + static_cast<std::ptrdiff_t>(position + 20),
                                         wal.begin() + static_cast<std::ptrdiff_t>(position + 20 + payloadSize));
            if (Checksum(payload) != checksum)
                break;
            position += 20 + payloadSize;

            Wire::Reader reader(payload);
            WalKind kind{};
            MutationKey key;
            if (!reader.Read(kind) || !ReadMutationKey(reader, key))
                break;
            const auto identity = MutationIdentity(key);
            if (kind == WalKind::Intent)
            {
                uint16_t messageType = 0;
                std::string processId;
                int64_t oldProcessId = 0;
                uint64_t oldStartToken = 0;
                if (!reader.Read(messageType) || !reader.ReadString(processId, kMaximumProcessIdLength) ||
                    !reader.Read(oldProcessId) || !reader.Read(oldStartToken) || !reader.Finished())
                    break;
                pending[identity] = key;
            }
            else if (kind == WalKind::Commit && reader.Finished())
            {
                pending.erase(identity);
            }
            else
            {
                break;
            }
        }

        // Snapshot publication precedes Commit. A snapshot containing the key
        // proves the operation committed even if its trailing commit tore.
        for (const auto& mutation : recovered->mutations)
            pending.erase(MutationIdentity({mutation.clientInstance, mutation.sequence}));
        for (const auto& [identity, key] : pending)
            recovered->interruptedMutations.push_back(key);
        return recovered;
    }

    bool CompactOrchestrationJournal(const std::filesystem::path& path, const OrchestrationJournalState& state)
    {
        std::lock_guard lock(JournalMutex());
        return WriteOrchestrationJournal(path, state) && DurableWrite(WalPath(path), {}, false);
    }
} // namespace Spark::Daemon
