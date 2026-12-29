#include "ArchiveExtraction.h"
#include "Config.h"
#include "Downloader.h"
#include "DownloadSecurity.h"
#include "PathSecurity.h"
#include "ProcessRunner.h"
#include "Terminal.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef SPARK_PLATFORM_WINDOWS
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace
{
    uint64_t CurrentProcessId()
    {
#ifdef SPARK_PLATFORM_WINDOWS
        return static_cast<uint64_t>(GetCurrentProcessId());
#else
        return static_cast<uint64_t>(getpid());
#endif
    }

    std::set<std::filesystem::path> CurrentProcessTempDownloads()
    {
        std::set<std::filesystem::path> paths;
        const std::string prefix = "sparkbuild_download_" + std::to_string(CurrentProcessId()) + "_";
        std::error_code error;
        const std::filesystem::path tempDirectory(SparkBuild::Downloader::GetTempDir());
        for (std::filesystem::directory_iterator it(tempDirectory, error), end; !error && it != end;
             it.increment(error))
        {
            const std::string filename = it->path().filename().string();
            if (filename.compare(0, prefix.size(), prefix) == 0 && it->path().extension() == ".zip")
                paths.insert(it->path());
        }
        return paths;
    }

    class ReservedPathCleanup
    {
      public:
        ~ReservedPathCleanup()
        {
            for (const auto& path : paths)
            {
                std::error_code ignored;
                std::filesystem::remove(path, ignored);
            }
        }

        std::vector<std::filesystem::path> paths;
    };

    int RunUniqueReservationTest()
    {
        constexpr size_t reservationCount = 32;
        ReservedPathCleanup cleanup;
        cleanup.paths.resize(reservationCount);
        std::vector<std::thread> workers;
        workers.reserve(reservationCount);

        for (size_t index = 0; index < reservationCount; ++index)
        {
            workers.emplace_back([index, &cleanup]
                                 { cleanup.paths[index] = SparkBuild::Downloader::ReserveTempDownloadPath(); });
        }
        for (auto& worker : workers)
            worker.join();

        int failures = 0;
        auto check = [&failures](bool condition, const std::string& message)
        {
            if (!condition)
            {
                ++failures;
                std::cerr << "FAIL: " << message << '\n';
            }
        };

        std::set<std::filesystem::path> uniquePaths;
        for (size_t index = 0; index < cleanup.paths.size(); ++index)
        {
            const auto& path = cleanup.paths[index];
            check(!path.empty(), "reservation " + std::to_string(index) + " returned an empty path");
            if (path.empty())
                continue;

            uniquePaths.insert(path);
            std::error_code error;
            check(std::filesystem::is_regular_file(path, error) && !error,
                  "reserved path is not an existing regular file: " + path.string());
            check(path.extension() == ".zip", "reserved path does not retain the .zip extension: " + path.string());
        }
        check(uniquePaths.size() == reservationCount, "concurrent reservations returned duplicate paths");

        // Each reservation is a real, independent file rather than a merely
        // predicted name. Writing one must not affect any other reservation.
        for (size_t index = 0; index < cleanup.paths.size(); ++index)
        {
            if (cleanup.paths[index].empty())
                continue;
            std::ofstream file(cleanup.paths[index], std::ios::binary | std::ios::trunc);
            file << index;
            check(file.good(), "could not write reserved path " + cleanup.paths[index].string());
        }
        for (size_t index = 0; index < cleanup.paths.size(); ++index)
        {
            if (cleanup.paths[index].empty())
                continue;
            std::ifstream file(cleanup.paths[index], std::ios::binary);
            size_t storedIndex = reservationCount;
            file >> storedIndex;
            check(storedIndex == index, "reserved files were not independent");
        }

        return failures == 0 ? 0 : 1;
    }

    int RunFailedDownloadCleanupTest()
    {
        const auto before = CurrentProcessTempDownloads();
        const std::filesystem::path unusedDestination =
            std::filesystem::path(SparkBuild::Downloader::GetTempDir()) /
            ("sparkbuild_unused_destination_" + std::to_string(CurrentProcessId()));

        // A file:// URL names a ZIP (so a download path is reserved) but is
        // refused without network I/O: curl only accepts HTTP(S) and WinHTTP
        // cannot open it. Both paths must remove the reserved archive.
        const bool result = SparkBuild::Downloader::DownloadAndExtract(
            "file:///nonexistent/sparkbuild/archive.zip", unusedDestination.string(),
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
        const auto after = CurrentProcessTempDownloads();

        std::error_code ignored;
        std::filesystem::remove_all(unusedDestination, ignored);
        if (result)
        {
            std::cerr << "FAIL: an empty download URL unexpectedly succeeded\n";
            return 1;
        }
        if (after != before)
        {
            std::cerr << "FAIL: failed download left a temporary archive behind\n";
            return 1;
        }
        return 0;
    }

    int RunSha256VerificationTest()
    {
        const std::filesystem::path archive = std::filesystem::path(SparkBuild::Downloader::GetTempDir()) /
                                              ("sparkbuild_sha256_" + std::to_string(CurrentProcessId()) + ".zip");
        const std::filesystem::path destination =
            std::filesystem::path(SparkBuild::Downloader::GetTempDir()) /
            ("sparkbuild_sha256_destination_" + std::to_string(CurrentProcessId()));
        std::error_code ignored;
        std::filesystem::remove(archive, ignored);
        std::filesystem::remove_all(destination, ignored);
        {
            std::ofstream output(archive, std::ios::binary | std::ios::trunc);
            output << "abc";
        }

        int failures = 0;
        auto check = [&failures](bool condition, const std::string& message)
        {
            if (!condition)
            {
                ++failures;
                std::cerr << "FAIL: " << message << '\n';
            }
        };
        std::string error;
        check(SparkBuild::DownloadSecurity::VerifySha256(
                  archive, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", error),
              "published SHA-256 known-answer vector was rejected: " + error);
        error.clear();
        check(!SparkBuild::DownloadSecurity::VerifySha256(
                  archive, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", error),
              "mismatched SHA-256 unexpectedly passed verification");
        check(error.find("mismatch") != std::string::npos, "checksum mismatch did not produce a useful diagnostic");
        error.clear();
        check(!SparkBuild::DownloadSecurity::VerifySha256(archive, "not-a-sha256", error),
              "malformed expected SHA-256 unexpectedly passed validation");
        check(!SparkBuild::Downloader::ExtractVerifiedArchive(
                  archive.string(), destination.string(),
                  "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", SparkBuild::ArchiveFormat::Zip),
              "mismatched archive unexpectedly reached extraction");
        check(!std::filesystem::exists(destination), "checksum mismatch created an extraction destination");
        check(SparkBuild::DownloadSecurity::RedirectProtocolPolicy("https://example.test/archive.zip") == "=https",
              "HTTPS source did not restrict redirect protocols to HTTPS");
        check(SparkBuild::DownloadSecurity::RedirectProtocolPolicy("HTTPS://example.test/archive.zip") == "=https",
              "HTTPS redirect policy was case-sensitive");
        check(SparkBuild::DownloadSecurity::RedirectProtocolPolicy("http://example.test/archive.zip") == "=http,https",
              "HTTP source redirect policy escaped the HTTP(S) protocol family");

        std::filesystem::remove(archive, ignored);
        std::filesystem::remove_all(destination, ignored);
        return failures == 0 ? 0 : 1;
    }

    int RunArchivePolicyTest()
    {
        using SparkBuild::ArchiveFormat;
        using SparkBuild::Downloader;
        using SparkBuild::ArchiveExtraction::IsSafeMemberName;
        using SparkBuild::ArchiveExtraction::MemberSyntax;
        constexpr MemberSyntax zip = MemberSyntax::Zip;
        constexpr MemberSyntax tar = MemberSyntax::Tar;

        int failures = 0;
        auto check = [&failures](bool condition, const std::string& message)
        {
            if (!condition)
            {
                ++failures;
                std::cerr << "FAIL: " << message << '\n';
            }
        };

        check(IsSafeMemberName("tool/bin/cmake", zip), "plain nested member was rejected");
        check(IsSafeMemberName("./tool/", tar), "'./' prefixed tar member was rejected");
        check(!IsSafeMemberName("", tar), "empty member name was accepted");
        check(!IsSafeMemberName("/etc/passwd", tar), "absolute POSIX member was accepted");
        check(!IsSafeMemberName("\\server\\share", tar), "UNC-style member was accepted");
        check(!IsSafeMemberName("C:evil", tar), "drive-relative member was accepted");
        check(!IsSafeMemberName("a/../../escape", tar), "'..' traversal member was accepted");
        check(!IsSafeMemberName("a\\..\\escape", tar), "backslash '..' traversal member was accepted");
        check(!IsSafeMemberName("..", tar), "bare '..' member was accepted");
        check(!IsSafeMemberName("file.txt:stream", zip), "ZIP member with a colon was accepted");
        check(!IsSafeMemberName("dir\\file.txt", zip), "ZIP member with a backslash separator was accepted");
        check(IsSafeMemberName("share/doc:notes", tar), "tar member with an interior colon was rejected");
        check(IsSafeMemberName("odd\\name", tar), "tar member with a literal backslash was rejected");
        for (const std::string name : {"pkg/NUL.txt", "con", "pkg/LpT9.bin", "pkg/CON .txt", "pkg/COM\xC2\xB9.txt",
                                       "pkg/file.", "pkg/file ", "pkg/a?b", "pkg/a*b"})
            check(!IsSafeMemberName(name, zip), "unsafe Windows ZIP member was accepted: " + name);
        check(IsSafeMemberName("pkg/COM10.txt", zip), "non-device COM10 was rejected");
        check(IsSafeMemberName("pkg/nul.txt", tar), "a POSIX tar filename was rejected as a Windows device");
        std::string memberError;
        check(!SparkBuild::ArchiveExtraction::VerifyStagedMembers({}, {"../outside"}, memberError),
              "staged member verification accepted traversal without validating names");

        using SparkBuild::DownloadSecurity::IsValidHttpUrl;
        for (const std::string url : {"https://example.test:8443/a?download=1#part", "HTTP://localhost:1/",
                                      "https://[::1]:443/path", "https://example.test/a%20b"})
            check(IsValidHttpUrl(url), "valid download URL rejected: " + url);
        for (const std::string url :
             {"file:///tmp/a.zip", "https:///a", "https://user@host/a", "https://host:0/a", "https://host:65536/a",
              "https://host:/a", "https://host:abc/a", "https://[arbitrary]/a", "https://host\\other/a",
              "https://host/a%Q1", " https://host/a", "https://host/a\r\nX:1"})
            check(!IsValidHttpUrl(url), "invalid download URL accepted: " + url);
        check(!IsValidHttpUrl(std::string("https://host/a\0suffix", 21)), "embedded NUL URL was accepted");
        check(!SparkBuild::PathSecurity::IsBareProgramName(std::string("cmake\0other", 11)),
              "embedded NUL executable was accepted");
#ifdef SPARK_PLATFORM_WINDOWS
        check(!SparkBuild::PathSecurity::IsBareProgramName("NUL.exe") &&
                  !SparkBuild::PathSecurity::IsBareProgramName("cmake.exe.") &&
                  !SparkBuild::PathSecurity::IsBareProgramName("cmake.exe "),
              "Windows executable aliases were accepted");
#endif

        check(Downloader::ArchiveFormatFromName("https://x.test/cmake-linux.tar.gz") == ArchiveFormat::GzipTar,
              ".tar.gz URL did not name a gzip tar");
        check(Downloader::ArchiveFormatFromName("https://x.test/a.TGZ?download=1") == ArchiveFormat::GzipTar,
              ".TGZ URL with a query did not name a gzip tar");
        check(Downloader::ArchiveFormatFromName("https://x.test/MinGit.zip") == ArchiveFormat::Zip,
              ".zip URL did not name a ZIP");
        check(Downloader::ArchiveFormatFromName("https://x.test/zip.tar.gz.exe") == ArchiveFormat::Unknown,
              "unrecognised suffix was not Unknown");
        return failures == 0 ? 0 : 1;
    }

    std::string ReadWholeFile(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

    int RunConfigAndDownloadFailureTest()
    {
        namespace fs = std::filesystem;
        int failures = 0;
        const auto check = [&failures](bool condition, const char* message)
        {
            if (!condition)
            {
                ++failures;
                std::cerr << "FAIL: " << message << '\n';
            }
        };
        SparkBuild::ConfigManager manager;
        manager.config.enginePath = "unchanged";
        std::istringstream failed("[Paths]\nEnginePath=changed\n");
        failed.setstate(std::ios::badbit);
        check(!manager.LoadFromStream(failed) && manager.config.enginePath == "unchanged",
              "failed config input was accepted");
        std::istringstream nulInput(std::string("[Paths]\nEnginePath=bad\0value\n", 27));
        check(!manager.LoadFromStream(nulInput) && manager.config.enginePath == "unchanged",
              "embedded NUL config value was accepted");

        const fs::path reserved = SparkBuild::Downloader::ReserveTempDownloadPath();
        if (reserved.empty())
            return 1;
        ReservedPathCleanup cleanup;
        cleanup.paths.push_back(reserved);
        {
            std::ofstream file(reserved, std::ios::binary | std::ios::trunc);
            file << "preserve";
        }
        manager.config.enginePath = "source\n[Options]\nENABLE_RECAST=OFF";
        check(!manager.Save(reserved.string()) && ReadWholeFile(reserved) == "preserve",
              "config save allowed line injection or destroyed existing content on rejection");
        check(!SparkBuild::Downloader::DownloadFile("file:///invalid", reserved.string()) &&
                  ReadWholeFile(reserved) == "preserve",
              "failed download changed an existing destination");
        manager.config.enginePath = "source";
        check(!manager.Save((reserved / "invalid.ini").string()), "config save accepted a non-directory parent");
#ifndef SPARK_PLATFORM_WINDOWS
        check(!manager.Save("/dev/full"), "config save hid a final buffered write failure");
#endif
        manager.config.parallelJobs = -1;
        bool rejected = false;
        try
        {
            (void)manager.BuildCMakeBuildCommand();
        }
        catch (const std::invalid_argument&)
        {
            rejected = true;
        }
        check(rejected, "negative jobs silently selected automatic parallelism");
        std::istringstream terminalInput("12junk\n");
        const auto originalState = std::cin.rdstate();
        auto* const originalBuffer = std::cin.rdbuf(terminalInput.rdbuf());
        std::cin.clear();
        check(SparkBuild::Term::ReadInt({}, 0, 20) == -1, "terminal integer parser accepted trailing junk");
        check(SparkBuild::Term::ReadInt({}, 0, 20) == 0, "terminal EOF did not select menu exit");
        check(!SparkBuild::Term::ReadYesNo({}, true), "terminal EOF confirmed an action");
        std::cin.rdbuf(originalBuffer);
        std::cin.clear(originalState);
        return failures == 0 ? 0 : 1;
    }

    std::set<std::string> DirectoryNames(const std::filesystem::path& directory)
    {
        std::set<std::string> names;
        std::error_code error;
        for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end; it.increment(error))
            names.insert(it->path().filename().string());
        return names;
    }

    // Stored (uncompressed) ZIP fixtures written in-process, so ZIP extraction
    // is exercised on every platform. Windows has no python3 fixture step, and
    // its production extractor (System32 tar.exe) otherwise had no coverage.
    struct ZipFixtureEntry
    {
        std::string centralName;
        std::string localName;
        std::string content;
    };

    uint32_t Crc32(const std::string& data)
    {
        uint32_t crc = 0xFFFFFFFFu;
        for (const char character : data)
        {
            crc ^= static_cast<unsigned char>(character);
            for (int bit = 0; bit < 8; ++bit)
            {
                const uint32_t mask = 0u - (crc & 1u);
                crc = (crc >> 1) ^ (0xEDB88320u & mask);
            }
        }
        return ~crc;
    }

    void AppendLittleEndian(std::string& out, uint64_t value, int byteCount)
    {
        for (int index = 0; index < byteCount; ++index)
        {
            out.push_back(static_cast<char>((value >> (8 * index)) & 0xFFu));
        }
    }

    bool WriteStoredZip(const std::filesystem::path& path, const std::vector<ZipFixtureEntry>& entries)
    {
        constexpr uint64_t kDosDate = 0x21; // 1980-01-01
        std::string data;
        std::string central;
        for (const ZipFixtureEntry& entry : entries)
        {
            const uint64_t offset = data.size();
            const uint64_t crc = Crc32(entry.content);
            const uint64_t size = entry.content.size();
            AppendLittleEndian(data, 0x04034b50u, 4); // local file header
            AppendLittleEndian(data, 20, 2);          // version needed
            AppendLittleEndian(data, 0, 2);           // flags
            AppendLittleEndian(data, 0, 2);           // method: stored
            AppendLittleEndian(data, 0, 2);           // time
            AppendLittleEndian(data, kDosDate, 2);
            AppendLittleEndian(data, crc, 4);
            AppendLittleEndian(data, size, 4);
            AppendLittleEndian(data, size, 4);
            AppendLittleEndian(data, entry.localName.size(), 2);
            AppendLittleEndian(data, 0, 2); // extra length
            data += entry.localName;
            data += entry.content;

            AppendLittleEndian(central, 0x02014b50u, 4); // central directory header
            AppendLittleEndian(central, 20, 2);          // version made by
            AppendLittleEndian(central, 20, 2);          // version needed
            AppendLittleEndian(central, 0, 2);           // flags
            AppendLittleEndian(central, 0, 2);           // method: stored
            AppendLittleEndian(central, 0, 2);           // time
            AppendLittleEndian(central, kDosDate, 2);
            AppendLittleEndian(central, crc, 4);
            AppendLittleEndian(central, size, 4);
            AppendLittleEndian(central, size, 4);
            AppendLittleEndian(central, entry.centralName.size(), 2);
            AppendLittleEndian(central, 0, 2); // extra length
            AppendLittleEndian(central, 0, 2); // comment length
            AppendLittleEndian(central, 0, 2); // disk number
            AppendLittleEndian(central, 0, 2); // internal attributes
            AppendLittleEndian(central, 0, 4); // external attributes
            AppendLittleEndian(central, offset, 4);
            central += entry.centralName;
        }
        std::string eocd;
        AppendLittleEndian(eocd, 0x06054b50u, 4);
        AppendLittleEndian(eocd, 0, 2);
        AppendLittleEndian(eocd, 0, 2);
        AppendLittleEndian(eocd, entries.size(), 2);
        AppendLittleEndian(eocd, entries.size(), 2);
        AppendLittleEndian(eocd, central.size(), 4);
        AppendLittleEndian(eocd, data.size(), 4);
        AppendLittleEndian(eocd, 0, 2); // comment length

        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << data << central << eocd;
        return output.good();
    }

    // The identity pin that binds a verified archive and the staging directory
    // to the objects that are later read and written (SEC findings 21 and 22).
    int RunPathPinTest()
    {
        namespace fs = std::filesystem;
        using SparkBuild::PathSecurity::PathPin;

        int failures = 0;
        auto check = [&failures](bool condition, const std::string& message)
        {
            if (!condition)
            {
                ++failures;
                std::cerr << "FAIL: " << message << '\n';
            }
        };

        const fs::path root =
            fs::path(SparkBuild::Downloader::GetTempDir()) / ("sparkbuild_pin_" + std::to_string(CurrentProcessId()));
        std::error_code ignored;
        fs::remove_all(root, ignored);
        fs::create_directories(root);
        const fs::path archive = root / "archive.zip";
        const fs::path substitute = root / "substitute.zip";
        std::ofstream(archive, std::ios::binary) << "verified";
        std::ofstream(substitute, std::ios::binary) << "attacker";

        {
            PathPin pin;
            std::string error;
            check(pin.Open(archive, PathPin::Kind::File, error), "could not pin a regular file: " + error);
            check(pin.StillNames(archive), "a freshly pinned file did not match its own path");
            const fs::path truncated(archive.string() + '\0' + "other");
            check(!pin.StillNames(truncated) && !PathPin().Open(truncated, PathPin::Kind::File, error),
                  "an embedded terminator aliased the pinned archive");
            check(ReadWholeFile(pin.BoundPath()) == "verified", "the pin's bound path did not read the pinned bytes");

            std::error_code swapError;
            fs::rename(substitute, archive, swapError);
#ifdef SPARK_PLATFORM_WINDOWS
            // No FILE_SHARE_DELETE / FILE_SHARE_WRITE: the name cannot be replaced or rewritten.
            check(static_cast<bool>(swapError), "a pinned archive was replaced by rename");
            {
                std::ofstream writer(archive, std::ios::binary | std::ios::trunc);
                check(!writer.is_open(), "a pinned archive was opened for writing");
            }
            check(pin.StillNames(archive), "the pinned archive's name stopped matching without a swap");
#else
            // POSIX cannot lock a name; the swap succeeds but the pin keeps the original object.
            check(!swapError, "fixture rename failed: " + swapError.message());
            check(!pin.StillNames(archive), "StillNames did not notice the archive was replaced");
#endif
            check(ReadWholeFile(pin.BoundPath()) == "verified", "a swapped path changed the pinned archive's bytes");
            check(ReadWholeFile(pin.BoundPath()) == "verified", "a second read of the pinned archive was not rewound");
        }

        const fs::path staging = root / "staging";
        const fs::path moved = root / "moved";
        fs::create_directories(staging);
        {
            PathPin pin;
            std::string error;
            check(pin.Open(staging, PathPin::Kind::Directory, error), "could not pin a directory: " + error);
            std::ofstream(staging / "inside.txt", std::ios::binary) << "x";
            check(ReadWholeFile(staging / "inside.txt") == "x", "a pinned directory refused new entries");
            check(!PathPin().Open(staging, PathPin::Kind::File, error), "a directory was pinned as a regular file");

            std::error_code renameError;
            fs::rename(staging, moved, renameError);
#ifdef SPARK_PLATFORM_WINDOWS
            check(static_cast<bool>(renameError), "a pinned staging directory was renamed away");
            check(pin.StillNames(staging), "the pinned staging directory stopped matching without a swap");
#else
            check(!renameError, "fixture directory rename failed: " + renameError.message());
            std::error_code linkError;
            fs::create_directory_symlink(moved, staging, linkError);
            check(!linkError, "fixture directory symlink failed: " + linkError.message());
            check(!pin.StillNames(staging), "StillNames accepted a symlink substituted for the staging directory");
            check(!PathPin().Open(staging, PathPin::Kind::Directory, error), "a directory symlink was pinned");
#endif
        }

#ifndef SPARK_PLATFORM_WINDOWS
        const fs::path fifo = root / "archive.fifo";
        std::string fifoError;
        check(::mkfifo(fifo.c_str(), S_IRUSR | S_IWUSR) == 0, "could not create FIFO fixture");
        check(!PathPin().Open(fifo, PathPin::Kind::File, fifoError), "a FIFO was pinned as an archive");
#endif

        fs::remove_all(root, ignored);
        return failures == 0 ? 0 : 1;
    }

    // ZIP extraction through the production extractor on every platform
    // (System32 tar.exe on Windows, unzip elsewhere). SEC finding 26: Windows
    // previously compiled every extraction test out and reported success.
    int RunPortableZipExtractionTest()
    {
        namespace fs = std::filesystem;
        using SparkBuild::ArchiveFormat;
        using SparkBuild::Downloader;

        int failures = 0;
        auto check = [&failures](bool condition, const std::string& message)
        {
            if (!condition)
            {
                ++failures;
                std::cerr << "FAIL: " << message << '\n';
            }
        };

        const fs::path root =
            fs::path(Downloader::GetTempDir()) / ("sparkbuild_portable_zip_" + std::to_string(CurrentProcessId()));
        std::error_code ignored;
        fs::remove_all(root, ignored);
        const fs::path fixtures = root / "fixtures";
        fs::create_directories(fixtures);

        const bool written =
            WriteStoredZip(fixtures / "good.zip", {{"tool/bin/run.cmd", "tool/bin/run.cmd", "echo ok\n"},
                                                   {"tool/README.txt", "tool/README.txt", "hello\n"}}) &&
            WriteStoredZip(fixtures / "dotdot.zip",
                           {{"ok.txt", "ok.txt", "ok"}, {"../escaped.txt", "../escaped.txt", "pwned"}}) &&
            WriteStoredZip(fixtures / "conflict.zip", {{"keep/file.txt", "keep/file.txt", "replacement"},
                                                       {"fresh/new.txt", "fresh/new.txt", "new"}}) &&
            WriteStoredZip(fixtures / "name_mismatch.zip", {{"safe/name.txt", "../evil.txt!", "pwned"}}) &&
            WriteStoredZip(fixtures / "backslash.zip", {{"dir\\file.txt", "dir\\file.txt", "ambiguous"}}) &&
            WriteStoredZip(fixtures / "empty_name.zip", {{"", "", ""}});
        if (!written)
        {
            std::cerr << "FAIL: could not write the stored ZIP fixtures\n";
            fs::remove_all(root, ignored);
            return 1;
        }

        auto extract = [](const fs::path& archive, const fs::path& destination, ArchiveFormat format)
        {
            std::string digest;
            std::string error;
            if (!SparkBuild::DownloadSecurity::ComputeSha256(archive, digest, error))
            {
                return false;
            }
            return Downloader::ExtractVerifiedArchive(archive.string(), destination.string(), digest, format);
        };

        const fs::path working = root / "working";
        fs::create_directories(working / "keep");
        std::ofstream(working / "keep" / "file.txt", std::ios::binary) << "original";
        auto workingIntact = [&working]
        {
            return DirectoryNames(working) == std::set<std::string>{"keep"} &&
                   DirectoryNames(working / "keep") == std::set<std::string>{"file.txt"} &&
                   ReadWholeFile(working / "keep" / "file.txt") == "original";
        };

        check(!extract(fixtures / "dotdot.zip", working, ArchiveFormat::Zip), "ZIP with a '../' member was accepted");
        check(!fs::exists(root / "escaped.txt"), "ZIP '../' member escaped the staging directory");
        check(!extract(fixtures / "name_mismatch.zip", working, ArchiveFormat::Zip),
              "ZIP whose local and central names differ was accepted");
        check(!fs::exists(root / "evil.txt!"), "ZIP local-header name escaped the staging directory");
        check(!extract(fixtures / "backslash.zip", working, ArchiveFormat::Zip),
              "ZIP with a backslash member was accepted");
        check(!extract(fixtures / "empty_name.zip", working, ArchiveFormat::Zip),
              "ZIP with an empty central-directory member name was accepted");
        check(!extract(fixtures / "conflict.zip", working, ArchiveFormat::Zip), "archive overwrote an existing entry");
        check(workingIntact(), "a refused ZIP changed the existing destination");
        const fs::path mismatch = root / "mismatch";
        check(!extract(fixtures / "good.zip", mismatch, ArchiveFormat::GzipTar) && !fs::exists(mismatch),
              "ZIP content passed as a gzip tar, or its refusal created the destination");

        // An archive path that is itself a link is refused: the reserved download
        // is always a regular file, so a link means it was substituted.
        const fs::path linkedArchive = root / "linked.zip";
        const fs::path linkedDestination = root / "linked";
        std::error_code linkError;
        fs::create_symlink(fixtures / "good.zip", linkedArchive, linkError);
        if (linkError)
        {
            std::cout << "note: symlinked-archive case skipped (cannot create symlinks here: " << linkError.message()
                      << ")\n";
        }
        else
        {
            check(!extract(linkedArchive, linkedDestination, ArchiveFormat::Zip),
                  "an archive path that is a symlink was followed and extracted");
            check(!fs::exists(linkedDestination), "a refused symlinked archive created its destination");
        }

        check(extract(fixtures / "good.zip", working, ArchiveFormat::Zip), "valid stored ZIP was rejected");
        check(ReadWholeFile(working / "tool" / "bin" / "run.cmd") == "echo ok\n", "valid ZIP content was altered");
        check(ReadWholeFile(working / "tool" / "README.txt") == "hello\n", "valid ZIP lost a member");
        check(ReadWholeFile(working / "keep" / "file.txt") == "original", "valid ZIP disturbed existing content");

        // The archive pin is released on return: the caller can still delete the download.
        std::error_code removeError;
        check(fs::remove(fixtures / "good.zip", removeError) && !removeError,
              "the verified archive was still locked after extraction returned");

        std::error_code walkError;
        bool stagingLeft = false;
        for (fs::recursive_directory_iterator it(root, walkError), end; !walkError && it != end;
             it.increment(walkError))
        {
            if (it->path().filename().string().find(".sparkbuild-staging-") != std::string::npos)
            {
                stagingLeft = true;
            }
        }
        check(!walkError && !stagingLeft, "a staging directory was left behind");

        fs::remove_all(root, ignored);
        return failures == 0 ? 0 : 1;
    }

#ifndef SPARK_PLATFORM_WINDOWS
    // Fixtures are generated at test time with python3's zipfile/tarfile so the
    // hostile archives never exist in the source tree.
    constexpr const char* kFixtureScript = R"PY(
import io, os, struct, sys, tarfile, zipfile, zlib

root = os.path.abspath(sys.argv[1])
fixtures = os.path.join(root, "fixtures")
outside = os.path.join(root, "outside")
os.makedirs(fixtures)
os.makedirs(outside)

def path(name):
    return os.path.join(fixtures, name)

def add_file(archive, name, data):
    info = tarfile.TarInfo(name)
    info.size = len(data)
    info.mode = 0o644
    archive.addfile(info, io.BytesIO(data))

def add_link(archive, name, target):
    info = tarfile.TarInfo(name)
    info.type = tarfile.SYMTYPE
    info.linkname = target
    archive.addfile(info)

with zipfile.ZipFile(path("good.zip"), "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("tool/bin/run.sh", "echo ok\n")
    z.writestr("tool/README.txt", "hello\n")

with tarfile.open(path("good.tar.gz"), "w:gz") as t:
    add_file(t, "pkg/bin/tool", b"binary")
    add_file(t, "pkg/data.txt", b"data")
    add_link(t, "pkg/lib/tool-link", "../bin/tool")

with tarfile.open(path("targz_named.zip"), "w:gz") as t:
    add_file(t, "renamed/file.txt", b"tar-content")

with tarfile.open(path("symlink_write_through.tar.gz"), "w:gz") as t:
    add_link(t, "evil", outside)
    add_file(t, "evil/pwned", b"pwned")

with tarfile.open(path("symlink_escape.tar.gz"), "w:gz") as t:
    add_file(t, "pkg/ok.txt", b"ok")
    add_link(t, "pkg/escape", outside)

with tarfile.open(path("absolute_member.tar.gz"), "w:gz") as t:
    add_file(t, "/abs/pwned", b"pwned")

with zipfile.ZipFile(path("dotdot.zip"), "w") as z:
    z.writestr("ok.txt", "ok")
    z.writestr("../escaped.txt", "pwned")

with zipfile.ZipFile(path("conflict.zip"), "w") as z:
    z.writestr("keep/file.txt", "replacement")
    z.writestr("fresh/new.txt", "new")

with open(path("garbage.zip"), "wb") as f:
    f.write(b"not an archive at all")

with zipfile.ZipFile(path("backslash.zip"), "w") as z:
    z.writestr("dir\\file.txt", "ambiguous separator")

# Hand-built stored ZIPs for the central-directory parser's own defences.
def raw_zip(name, entries, zip64_offset=False, zip64_extra=True, comment_length=0, central_name_length=None):
    data = b""
    central = b""
    for member, local_member, content in entries:
        offset = len(data)
        crc = zlib.crc32(content)
        local_name = local_member.encode()
        data += struct.pack("<IHHHHHIIIHH", 0x04034b50, 20, 0, 0, 0, 0, crc, len(content), len(content),
                            len(local_name), 0) + local_name + content
        central_name = member.encode()
        extra = b""
        stored_offset = offset
        if zip64_offset:
            stored_offset = 0xFFFFFFFF
            if zip64_extra:
                extra = struct.pack("<HHQ", 1, 8, offset)
        name_length = len(central_name) if central_name_length is None else central_name_length
        central += struct.pack("<IHHHHHHIIIHHHHHII", 0x02014b50, 20, 20, 0, 0, 0, 0, crc, len(content), len(content),
                               name_length, len(extra), 0, 0, 0, 0, stored_offset) + central_name + extra
    eocd = struct.pack("<IHHHHIIH", 0x06054b50, 0, 0, len(entries), len(entries), len(central), len(data),
                       comment_length)
    with open(path(name), "wb") as f:
        f.write(data + central + eocd)

raw_zip("raw_good.zip", [("raw/a.txt", "raw/a.txt", b"alpha"), ("raw/b.txt", "raw/b.txt", b"beta")])
raw_zip("name_mismatch.zip", [("safe/name.txt", "../evil.txt!", b"pwned")])
raw_zip("zip64_offset.zip", [("z64/a.txt", "z64/a.txt", b"alpha"), ("z64/b.txt", "z64/b.txt", b"beta")],
        zip64_offset=True)
raw_zip("zip64_missing_extra.zip", [("z64/a.txt", "z64/a.txt", b"alpha")], zip64_offset=True, zip64_extra=False)
raw_zip("bad_comment_length.zip", [("c/a.txt", "c/a.txt", b"alpha")], comment_length=5)
raw_zip("overrun_entry.zip", [("o/a.txt", "o/a.txt", b"alpha")], central_name_length=200)
)PY";

    int RunZipListingTest(const std::filesystem::path& fixtures);

    int RunStagedExtractionTest()
    {
        namespace fs = std::filesystem;
        using SparkBuild::ArchiveFormat;
        using SparkBuild::Downloader;

        const fs::path root =
            fs::path(Downloader::GetTempDir()) / ("sparkbuild_extract_" + std::to_string(CurrentProcessId()));
        std::error_code ignored;
        fs::remove_all(root, ignored);
        fs::create_directories(root);
        const fs::path script = root / "make_fixtures.py";
        {
            std::ofstream output(script, std::ios::binary | std::ios::trunc);
            output << kFixtureScript;
        }
        // The generator runs inside the scratch root with a constant argv and no
        // shell: the root derives from TMPDIR, so it never reaches a command line.
        SparkBuild::ProcessRunner generator;
        std::string generatorOutput;
        if (generator.RunSync("python3 make_fixtures.py .", root.string(), generatorOutput) != 0)
        {
            std::cerr << "FAIL: could not generate archive fixtures with python3\n" << generatorOutput;
            fs::remove_all(root, ignored);
            return 1;
        }

        int failures = 0;
        auto check = [&failures](bool condition, const std::string& message)
        {
            if (!condition)
            {
                ++failures;
                std::cerr << "FAIL: " << message << '\n';
            }
        };
        const fs::path fixtures = root / "fixtures";
        const fs::path outside = root / "outside";
        auto extract = [&fixtures](const std::string& fixture, const fs::path& destination, ArchiveFormat format)
        {
            const fs::path archive = fixtures / fixture;
            std::string digest;
            std::string error;
            if (!SparkBuild::DownloadSecurity::ComputeSha256(archive, digest, error))
                return false;
            return Downloader::ExtractVerifiedArchive(archive.string(), destination.string(), digest, format);
        };
        auto noStagingLeft = [&root]
        {
            std::error_code walkError;
            for (fs::recursive_directory_iterator it(root, walkError), end; !walkError && it != end;
                 it.increment(walkError))
            {
                if (it->path().filename().string().find(".sparkbuild-staging-") != std::string::npos)
                    return false;
            }
            return !walkError;
        };

        // A working tree that every failed extraction below must leave byte-identical.
        const fs::path working = root / "working";
        fs::create_directories(working / "keep");
        {
            std::ofstream output(working / "keep" / "file.txt", std::ios::binary | std::ios::trunc);
            output << "original";
        }
        auto workingIntact = [&working]
        {
            return DirectoryNames(working) == std::set<std::string>{"keep"} &&
                   DirectoryNames(working / "keep") == std::set<std::string>{"file.txt"} &&
                   ReadWholeFile(working / "keep" / "file.txt") == "original";
        };

        // Content, not the name, decides the container type.
        const fs::path renamed = root / "renamed";
        check(Downloader::DetectArchiveFormat((fixtures / "targz_named.zip").string()) == ArchiveFormat::GzipTar,
              "gzip tar bytes under a .zip name were not detected as gzip tar");
        check(Downloader::DetectArchiveFormat((fixtures / "good.zip").string()) == ArchiveFormat::Zip,
              "ZIP bytes were not detected as ZIP");
        check(!extract("targz_named.zip", renamed, ArchiveFormat::Zip),
              "gzip tar content was extracted when a ZIP was expected");
        check(!fs::exists(renamed), "format mismatch created the destination");
        check(extract("targz_named.zip", renamed, ArchiveFormat::GzipTar),
              "gzip tar content under a .zip name was not extracted as gzip tar");
        check(ReadWholeFile(renamed / "renamed" / "file.txt") == "tar-content", "content-detected tar lost data");
        check(!extract("garbage.zip", root / "garbage", ArchiveFormat::Zip), "unrecognised content was extracted");
        check(!extract("good.zip", root / "unknown", ArchiveFormat::Unknown), "an Unknown expected format passed");

        // Symlink attacks: nothing may land outside, and the working tree is untouched.
        check(!extract("symlink_write_through.tar.gz", working, ArchiveFormat::GzipTar),
              "tar writing through an escaping symlink was accepted");
        check(!extract("symlink_escape.tar.gz", working, ArchiveFormat::GzipTar),
              "tar with a symlink resolving outside the root was accepted");
        check(DirectoryNames(outside).empty(), "a symlink archive wrote outside the extraction root");
        check(workingIntact(), "a rejected symlink archive changed the existing destination");

        // Traversal members are refused before any extractor runs.
        check(!extract("dotdot.zip", working, ArchiveFormat::Zip), "ZIP with a '../' member was accepted");
        check(!fs::exists(root / "escaped.txt"), "ZIP '../' member escaped the staging directory");
        check(!extract("absolute_member.tar.gz", working, ArchiveFormat::GzipTar),
              "tar with an absolute member was accepted");
        check(workingIntact(), "a rejected traversal archive changed the existing destination");

        // Structurally inconsistent ZIPs are refused before any extractor runs.
        check(!extract("name_mismatch.zip", working, ArchiveFormat::Zip),
              "ZIP whose local and central names differ was accepted");
        check(!extract("backslash.zip", working, ArchiveFormat::Zip), "ZIP with a backslash member was accepted");
        check(!fs::exists(root / "evil.txt!"), "ZIP local-header name escaped the staging directory");
        check(workingIntact(), "a rejected malformed ZIP changed the existing destination");
        const fs::path unusedDestination = root / "never-created";
        check(!extract("backslash.zip", unusedDestination, ArchiveFormat::Zip) && !fs::exists(unusedDestination),
              "a refused archive left behind a destination it would have created");

        // An entry that already exists is never replaced, and nothing else is committed either.
        check(!extract("conflict.zip", working, ArchiveFormat::Zip), "archive overwrote an existing entry");
        check(workingIntact(), "a conflicting archive changed the existing destination");

        // Good archives land intact beside existing content.
        check(extract("good.zip", working, ArchiveFormat::Zip), "valid ZIP was rejected");
        check(ReadWholeFile(working / "tool" / "bin" / "run.sh") == "echo ok\n", "valid ZIP content was altered");
        check(ReadWholeFile(working / "tool" / "README.txt") == "hello\n", "valid ZIP lost a member");
        check(ReadWholeFile(working / "keep" / "file.txt") == "original", "valid ZIP disturbed existing content");
        const fs::path package = root / "package";
        check(extract("good.tar.gz", package, ArchiveFormat::GzipTar), "valid gzip tar was rejected");
        check(fs::is_symlink(package / "pkg" / "lib" / "tool-link"), "contained tar symlink was not preserved");
        check(ReadWholeFile(package / "pkg" / "lib" / "tool-link") == "binary", "contained tar symlink is broken");
        check(ReadWholeFile(package / "pkg" / "data.txt") == "data", "valid gzip tar content was altered");

        const fs::path raw = root / "raw";
        check(extract("raw_good.zip", raw, ArchiveFormat::Zip), "hand-built stored ZIP was rejected");
        check(ReadWholeFile(raw / "raw" / "b.txt") == "beta", "hand-built stored ZIP content was altered");
        const fs::path zip64 = root / "zip64";
        check(extract("zip64_offset.zip", zip64, ArchiveFormat::Zip), "ZIP with ZIP64 local offsets was rejected");
        check(ReadWholeFile(zip64 / "z64" / "b.txt") == "beta", "ZIP64-offset member content was altered");

        // A destination that is a symlink to another directory (possibly another
        // filesystem) still commits: staging lives inside the resolved target.
        const fs::path sharedMemory = "/dev/shm";
        if (fs::is_directory(sharedMemory))
        {
            const fs::path redirectedTarget =
                sharedMemory / ("sparkbuild_redirect_" + std::to_string(CurrentProcessId()));
            fs::remove_all(redirectedTarget, ignored);
            fs::create_directories(redirectedTarget);
            const fs::path redirected = root / "redirected";
            fs::create_directory_symlink(redirectedTarget, redirected);
            check(extract("good.tar.gz", redirected, ArchiveFormat::GzipTar),
                  "extraction into a symlinked (cross-filesystem) destination failed");
            check(ReadWholeFile(redirectedTarget / "pkg" / "data.txt") == "data",
                  "symlinked destination did not receive the extracted content");
            check(DirectoryNames(redirectedTarget) == std::set<std::string>{"pkg"},
                  "symlinked destination kept a staging directory");
            fs::remove_all(redirectedTarget, ignored);
        }

        failures += RunZipListingTest(fixtures);
        check(noStagingLeft(), "a staging directory was left behind");
        fs::remove_all(root, ignored);
        return failures == 0 ? 0 : 1;
    }

    // Parser defences exercised on the in-process ZIP listing directly.
    int RunZipListingTest(const std::filesystem::path& fixtures)
    {
        using SparkBuild::ArchiveExtraction::ListZipMembers;
        int failures = 0;
        auto check = [&failures](bool condition, const std::string& message)
        {
            if (!condition)
            {
                ++failures;
                std::cerr << "FAIL: " << message << '\n';
            }
        };
        std::vector<std::string> names;
        std::string error;
        check(ListZipMembers(fixtures / "raw_good.zip", names, error) &&
                  names == std::vector<std::string>{"raw/a.txt", "raw/b.txt"},
              "hand-built ZIP listing was wrong: " + error);
        check(ListZipMembers(fixtures / "zip64_offset.zip", names, error) &&
                  names == std::vector<std::string>{"z64/a.txt", "z64/b.txt"},
              "ZIP64 extra-field local offsets were not resolved: " + error);

        const std::vector<std::pair<std::string, std::string>> refused = {
            {"name_mismatch.zip", "does not match the central directory"},
            {"zip64_missing_extra.zip", "ZIP64 local header offset is missing"},
            {"bad_comment_length.zip", "end-of-central-directory record not found"},
            {"overrun_entry.zip", "overruns the directory"},
            {"garbage.zip", "too small to be a ZIP file"},
        };
        for (const auto& [fixture, diagnostic] : refused)
        {
            error.clear();
            check(!ListZipMembers(fixtures / fixture, names, error), fixture + " was listed as a valid ZIP");
            check(error.find(diagnostic) != std::string::npos,
                  fixture + " was refused with an unexpected diagnostic: " + error);
        }
        return failures == 0 ? 0 : 1;
    }

    // The containment and completeness walks tested on hand-built staging trees,
    // independent of how any particular extractor behaves.
    int RunStagedTreeValidationTest()
    {
        namespace fs = std::filesystem;
        using SparkBuild::ArchiveExtraction::ValidateStagedTree;
        using SparkBuild::ArchiveExtraction::VerifyStagedMembers;

        int failures = 0;
        auto check = [&failures](bool condition, const std::string& message)
        {
            if (!condition)
            {
                ++failures;
                std::cerr << "FAIL: " << message << '\n';
            }
        };

        const fs::path root = fs::path(SparkBuild::Downloader::GetTempDir()) /
                              ("sparkbuild_staged_tree_" + std::to_string(CurrentProcessId()));
        std::error_code ignored;
        fs::remove_all(root, ignored);
        const fs::path destination = root / "dest";
        const fs::path staging = destination / ".sparkbuild-staging-test";
        const fs::path outside = root / "outside";
        fs::create_directories(outside);

        // Build a fresh staging tree holding pkg/a plus one extra link.
        auto stage = [&](const fs::path& linkName, const fs::path& linkTarget)
        {
            fs::remove_all(staging, ignored);
            fs::create_directories(staging / "pkg" / "sub");
            std::ofstream(staging / "pkg" / "a", std::ios::binary) << "a";
            if (!linkName.empty())
                fs::create_symlink(linkTarget, staging / linkName);
        };
        std::string error;
        auto accepted = [&]
        {
            error.clear();
            return ValidateStagedTree(staging, error);
        };

        stage({}, {});
        check(accepted(), "plain staged tree was rejected: " + error);
        stage("pkg/sub/up", "../a");
        check(accepted(), "contained relative link was rejected: " + error);
        stage("pkg/sub/dot", "./../../pkg/./a");
        check(accepted(), "contained link with '.' components was rejected: " + error);

        stage("pkg/viaStaging", "../../.sparkbuild-staging-test/pkg/a");
        check(!accepted(), "link re-entering through the staging directory's own name was accepted");
        stage("pkg/absoluteInside", fs::canonical(staging) / "pkg" / "a");
        check(!accepted(), "absolute link into the staging tree was accepted");
        stage("pkg/absoluteOutside", outside);
        check(!accepted(), "absolute link outside the tree was accepted");
        stage("pkg/climb", "../../outside");
        check(!accepted(), "relative link climbing out of the tree was accepted");
        stage("pkg/zigzag", "sub/../../pkg/a");
        check(!accepted(), "link with '..' after a plain component was accepted");
        stage("pkg/dangling", "missing");
        check(!accepted(), "dangling link was accepted");
        stage("pkg/loop", "loop");
        check(!accepted(), "self-referencing link was accepted");
        stage({}, {});
        fs::remove_all(staging / "pkg");
        check(!accepted(), "empty staged tree was accepted");

        // Completeness: the staged set must equal the listed members and their ancestors.
        stage({}, {});
        const std::vector<std::string> exact = {"pkg/", "pkg/a", "pkg/sub/"};
        error.clear();
        check(VerifyStagedMembers(staging, exact, error), "exact staged member set was rejected: " + error);
        error.clear();
        check(VerifyStagedMembers(staging, {"pkg/a", "pkg/sub/"}, error),
              "implied ancestor directory was treated as unlisted: " + error);
        error.clear();
        check(!VerifyStagedMembers(staging, {"pkg/a", "pkg/sub/", "pkg/b"}, error) &&
                  error.find("missing") != std::string::npos,
              "a partial extraction (missing member) was accepted");
        error.clear();
        check(!VerifyStagedMembers(staging, {"pkg/a"}, error) && error.find("does not list") != std::string::npos,
              "an unlisted staged entry was accepted");

        fs::remove_all(root, ignored);
        return failures == 0 ? 0 : 1;
    }
#endif
} // namespace

int main()
{
    const int reservationResult = RunUniqueReservationTest();
    const int cleanupResult = RunFailedDownloadCleanupTest();
    const int sha256Result = RunSha256VerificationTest();
    const int policyResult = RunArchivePolicyTest();
    const int configResult = RunConfigAndDownloadFailureTest();
    const int pinResult = RunPathPinTest();
    int extractionResult = RunPortableZipExtractionTest();
#ifndef SPARK_PLATFORM_WINDOWS
    extractionResult |= RunStagedExtractionTest() | RunStagedTreeValidationTest();
#else
    // The python3-generated hostile fixtures (gzip tar, tar symlinks, ZIP64,
    // parser edge cases) run on Linux/macOS only; say so instead of passing silently.
    std::cout << "note: python3 and tar-symlink fixture tests are not run on Windows; "
                 "stored-ZIP extraction through tar.exe is\n";
#endif
    return reservationResult == 0 && cleanupResult == 0 && sha256Result == 0 && policyResult == 0 &&
                   configResult == 0 && pinResult == 0 && extractionResult == 0
               ? 0
               : 1;
}
