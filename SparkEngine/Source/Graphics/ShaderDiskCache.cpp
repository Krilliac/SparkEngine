/**
 * @file ShaderDiskCache.cpp
 * @brief Persistent shader disk cache implementation
 */

#include "ShaderDiskCache.h"
#include "../Core/Platform.h"

#include "../Utils/LogMacros.h"
#include "../Utils/ShaderServiceClient.h"
#include "ShaderDaemonBridge.h"

#include <cstring>
#include <exception>
#include <fstream>
#include <iomanip>
#include <sstream>
#ifdef SPARK_PLATFORM_WINDOWS
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace Spark::Graphics
{
    namespace
    {
        // Local on-disk format. Headerless or incompatible blobs are cache misses.
        struct CacheHeader
        {
            uint32_t magic = 0x434B5053; // SPKC
            uint32_t version = 1;
            uint64_t length = 0;
            uint64_t digest = 0;
        };
        static_assert(sizeof(CacheHeader) == 24);

        uint64_t BytecodeDigest(const std::vector<uint8_t>& bytecode)
        {
            uint64_t hash = 14695981039346656037ULL;
            for (uint8_t byte : bytecode)
            {
                hash ^= byte;
                hash *= 1099511628211ULL;
            }
            return hash;
        }

        std::string PathForLog(const std::filesystem::path& path)
        {
            constexpr size_t MaxPathLength = 512;
            try
            {
                const auto utf8 = path.u8string();
                std::string result(reinterpret_cast<const char*>(utf8.data()), utf8.size());
                if (result.size() > MaxPathLength)
                {
                    size_t end = MaxPathLength - 3;
                    while (end > 0 && (static_cast<unsigned char>(result[end]) & 0xC0) == 0x80)
                        --end;
                    result.resize(end);
                    result += "...";
                }
                return result;
            }
            catch (const std::exception&)
            {
                return "<unrepresentable path>";
            }
        }
    } // namespace

    void ShaderDiskCache::Initialize(const std::filesystem::path& cacheDir)
    {
        std::lock_guard lock(m_mutex);
        m_initialized.store(false, std::memory_order_release);
        m_cacheDir = cacheDir;

        std::error_code ec;
        std::filesystem::create_directories(m_cacheDir, ec);
        if (ec)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics, "ShaderDiskCache: failed to create '%s': %s",
                           PathForLog(m_cacheDir).c_str(), ec.message().c_str());
            return;
        }

        m_initialized.store(true, std::memory_order_release);
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "ShaderDiskCache: initialized at '%s' (%zu entries)",
                       PathForLog(m_cacheDir).c_str(), GetEntryCountLocked());
    }

    void ShaderDiskCache::Shutdown()
    {
        std::lock_guard lock(m_mutex);
        m_initialized.store(false, std::memory_order_release);
    }

    std::optional<CompiledShaderBlob> ShaderDiskCache::Lookup(const ShaderSource& source, ShaderTarget target) const
    {
        if (!m_initialized.load(std::memory_order_acquire))
            return std::nullopt;

        uint64_t hash = HashSourceForDisk(source, target);

        // Consult the daemon first if wired. On hit we return the full blob
        // (metadata + bytecode) — the daemon carries the complete
        // CompiledShaderBlob, unlike the local cache which is bytecode-only.
        //
        // The daemon client pointer is snapshotted under the lock and then
        // used unlocked: ShaderServiceClient serialises its own RPCs via the
        // underlying DaemonClient mutex, and the alternative (holding our
        // own mutex across a network round-trip) would serialise all local
        // disk operations behind the slowest daemon call.
        Spark::Daemon::ShaderServiceClient* daemon = nullptr;
        {
            std::lock_guard lock(m_mutex);
            daemon = m_daemonClient;
        }

        if (daemon)
        {
            auto response =
                daemon->GetCacheEntry(hash, static_cast<uint8_t>(target), static_cast<uint8_t>(source.stage));
            if (response && response->found)
            {
                CompiledShaderBlob decoded;
                if (DecodeCompiledShaderBlob(response->blob, decoded))
                {
                    m_daemonHits.fetch_add(1, std::memory_order_relaxed);
                    return decoded;
                }
            }
            // Miss, decode failure, or transport error all count as a miss —
            // fall through to local disk.
            m_daemonMisses.fetch_add(1, std::memory_order_relaxed);
        }

        std::lock_guard lock(m_mutex);
        auto path = GetBlobPath(hash, target, source.stage);

        std::error_code existsError;
        if (!std::filesystem::exists(path, existsError))
            return std::nullopt;

        std::ifstream ifs(path, std::ios::binary);
        if (!ifs)
        {
            // File existed at the preceding check but we can't open it — likely a race
            // (concurrent cache clear) or permission problem. Log rate-limited
            // so a broken cache doesn't spam the log.
            SPARK_LOG_ONCE(Spark::LogLevel::Warn, Spark::LogCategory::Graphics,
                           "ShaderDiskCache: cached blob existed but failed to open '%s'", PathForLog(path).c_str());
            return std::nullopt;
        }

        // The cache directory is writable by anything running as this user, so
        // the file length is untrusted: an oversized (or planted sparse) file
        // must not size the allocation below. The daemon path enforces the same
        // cap on its decoded bytecode.
        // Measure the open file itself. Another process can atomically replace the path during lookup.
        CacheHeader header;
        if (!ifs.read(reinterpret_cast<char*>(&header), sizeof(header)) || header.magic != CacheHeader{}.magic ||
            header.version != CacheHeader{}.version || header.length == 0 ||
            header.length > kMaxShaderDaemonBytecodeBytes)
        {
            return std::nullopt;
        }
        ifs.seekg(0, std::ios::end);
        if (ifs.tellg() != static_cast<std::streamoff>(sizeof(header)) + static_cast<std::streamoff>(header.length))
        {
            return std::nullopt;
        }
        ifs.seekg(sizeof(header), std::ios::beg);
        CompiledShaderBlob blob;
        blob.bytecode.resize(static_cast<size_t>(header.length));
        if (!ifs.read(reinterpret_cast<char*>(blob.bytecode.data()), static_cast<std::streamsize>(header.length)) ||
            BytecodeDigest(blob.bytecode) != header.digest)
        {
            return std::nullopt;
        }

        blob.target = target;
        blob.stage = source.stage;
        blob.entryPoint = source.entryPoint;
        blob.success = true;

        return blob;
    }

    void ShaderDiskCache::Store(const ShaderSource& source, ShaderTarget target, const CompiledShaderBlob& blob)
    {
        if (!m_initialized.load(std::memory_order_acquire) || !blob.success || blob.bytecode.empty() ||
            blob.bytecode.size() > kMaxShaderDaemonBytecodeBytes)
            return;

        uint64_t hash = HashSourceForDisk(source, target);

        Spark::Daemon::ShaderServiceClient* daemon = nullptr;
        {
            std::lock_guard lock(m_mutex);
            daemon = m_daemonClient;
            auto path = GetBlobPath(hash, target, source.stage);

            static std::atomic<uint64_t> nextTemporaryId{0};
#ifdef SPARK_PLATFORM_WINDOWS
            const auto processId = GetCurrentProcessId();
#else
            const auto processId = getpid();
#endif
            auto temporaryPath = path;
            temporaryPath += ".tmp." + std::to_string(processId) + "." +
                             std::to_string(nextTemporaryId.fetch_add(1, std::memory_order_relaxed));
            std::ofstream ofs(temporaryPath, std::ios::binary | std::ios::trunc);
            if (ofs)
            {
                CacheHeader header;
                header.length = blob.bytecode.size();
                header.digest = BytecodeDigest(blob.bytecode);
                ofs.write(reinterpret_cast<const char*>(&header), sizeof(header));
                ofs.write(reinterpret_cast<const char*>(blob.bytecode.data()),
                          static_cast<std::streamsize>(blob.bytecode.size()));
                ofs.close();
                bool published = false;
                if (ofs.good())
                {
#ifdef SPARK_PLATFORM_WINDOWS
                    published = MoveFileExW(temporaryPath.c_str(), path.c_str(),
                                            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
                    std::error_code renameError;
                    std::filesystem::rename(temporaryPath, path, renameError);
                    published = !renameError;
#endif
                }
                if (!published)
                {
                    std::error_code removeError;
                    std::filesystem::remove(temporaryPath, removeError);
                    SPARK_LOG_ONCE(Spark::LogLevel::Warn, Spark::LogCategory::Graphics,
                                   "ShaderDiskCache: failed to publish '%s' (%zu bytes), previous entry retained",
                                   PathForLog(path).c_str(), blob.bytecode.size());
                }
            }
            else
            {
                SPARK_LOG_ONCE(Spark::LogLevel::Warn, Spark::LogCategory::Graphics,
                               "ShaderDiskCache: failed to open '%s' for writing — disk full or read-only?",
                               PathForLog(path).c_str());
            }
        }

        if (daemon)
        {
            // Best-effort push to the daemon. Transport errors are swallowed —
            // the local disk cache already holds the authoritative copy.
            (void)daemon->PutCacheEntry(hash, static_cast<uint8_t>(target), static_cast<uint8_t>(source.stage),
                                        EncodeCompiledShaderBlob(blob));
        }
    }

    void ShaderDiskCache::SetDaemonClient(Spark::Daemon::ShaderServiceClient* client)
    {
        std::lock_guard lock(m_mutex);
        m_daemonClient = client;
    }

    void ShaderDiskCache::Clear()
    {
        std::lock_guard lock(m_mutex);
        if (!m_initialized.load(std::memory_order_relaxed))
            return;

        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(m_cacheDir, ec))
        {
            if (entry.path().extension() == ".blob")
                std::filesystem::remove(entry.path(), ec);
        }
    }

    size_t ShaderDiskCache::GetEntryCountLocked() const
    {
        if (!m_initialized.load(std::memory_order_relaxed))
        {
            return 0;
        }

        size_t count = 0;
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(m_cacheDir, ec))
        {
            if (entry.path().extension() == ".blob")
            {
                ++count;
            }
        }
        return count;
    }

    size_t ShaderDiskCache::GetEntryCount() const
    {
        std::lock_guard lock(m_mutex);
        if (!m_initialized.load(std::memory_order_relaxed))
            return 0;

        size_t count = 0;
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(m_cacheDir, ec))
        {
            if (entry.path().extension() == ".blob")
                ++count;
        }
        return count;
    }

    size_t ShaderDiskCache::GetDiskUsage() const
    {
        std::lock_guard lock(m_mutex);
        if (!m_initialized.load(std::memory_order_relaxed))
            return 0;

        size_t totalBytes = 0;
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(m_cacheDir, ec))
        {
            if (entry.path().extension() == ".blob")
            {
                // Preserve the bytecode-usage metric across disk format versions.
                const auto bytes = entry.file_size(ec);
                if (!ec && bytes > sizeof(CacheHeader))
                    totalBytes += static_cast<size_t>(bytes - sizeof(CacheHeader));
            }
        }
        return totalBytes;
    }

    std::filesystem::path ShaderDiskCache::GetBlobPath(uint64_t hash, ShaderTarget target, ShaderStage stage) const
    {
        std::ostringstream filename;
        filename << std::hex << std::setfill('0') << std::setw(16) << hash << "_" << TargetName(target) << "_"
                 << StageName(stage) << ".blob";
        return m_cacheDir / filename.str();
    }

    uint64_t ShaderDiskCache::HashSourceForDisk(const ShaderSource& source, ShaderTarget target)
    {
        // Lengths delimit source, define count, every define, model and entry point.
        // Target and stage occupy one byte each. Old undelimited keys expire.
        uint64_t hash = 14695981039346656037ULL;
        constexpr uint64_t prime = 1099511628211ULL;

        const auto appendLength = [&hash](uint64_t length)
        {
            for (unsigned int byte = 0; byte < 8; ++byte)
            {
                hash ^= static_cast<uint8_t>(length >> (byte * 8));
                hash *= prime;
            }
        };
        const auto appendString = [&hash, &appendLength](const std::string& value)
        {
            appendLength(value.size());
            for (unsigned char c : value)
            {
                hash ^= c;
                hash *= prime;
            }
        };
        appendString(source.hlslCode);
        appendLength(source.defines.size());
        for (const auto& d : source.defines)
        {
            appendString(d);
        }
        hash ^= static_cast<uint8_t>(target);
        hash *= prime;
        hash ^= static_cast<uint8_t>(source.stage);
        hash *= prime;
        appendString(source.shaderModel);
        appendString(source.entryPoint);

        return hash;
    }

    std::string ShaderDiskCache::TargetName(ShaderTarget target)
    {
        switch (target)
        {
        case ShaderTarget::DXIL:
            return "dxil";
        case ShaderTarget::DXBC:
            return "dxbc";
        case ShaderTarget::SPIRV:
            return "spirv";
        case ShaderTarget::GLSL:
            return "glsl";
        case ShaderTarget::GLSL_ES:
            return "glsl_es";
        case ShaderTarget::MSL:
            return "msl";
        case ShaderTarget::WGSL:
            return "wgsl";
        default:
            return "unknown";
        }
    }

    std::string ShaderDiskCache::StageName(ShaderStage stage)
    {
        switch (stage)
        {
        case ShaderStage::Vertex:
            return "vs";
        case ShaderStage::Pixel:
            return "ps";
        case ShaderStage::Geometry:
            return "gs";
        case ShaderStage::Hull:
            return "hs";
        case ShaderStage::Domain:
            return "ds";
        case ShaderStage::Compute:
            return "cs";
        case ShaderStage::Mesh:
            return "ms";
        case ShaderStage::Amplification:
            return "as";
        default:
            return "unk";
        }
    }

} // namespace Spark::Graphics
