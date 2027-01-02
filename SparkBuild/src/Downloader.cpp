#include "Downloader.h"
#include "ArchiveExtraction.h"
#include "DownloadSecurity.h"
#include "PathSecurity.h"
#include <fstream>
#include <filesystem>
#include <algorithm>
#include <cctype>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <system_error>
#include <utility>
#include <vector>

#ifdef SPARK_PLATFORM_WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>

namespace
{
    class ScopedWinHttpHandle
    {
      public:
        explicit ScopedWinHttpHandle(HINTERNET handle = nullptr) : m_handle(handle) {}
        ~ScopedWinHttpHandle()
        {
            if (m_handle)
                WinHttpCloseHandle(m_handle);
        }

        ScopedWinHttpHandle(const ScopedWinHttpHandle&) = delete;
        ScopedWinHttpHandle& operator=(const ScopedWinHttpHandle&) = delete;

        [[nodiscard]] HINTERNET Get() const { return m_handle; }
        [[nodiscard]] explicit operator bool() const { return m_handle != nullptr; }

      private:
        HINTERNET m_handle;
    };
} // namespace

#pragma comment(lib, "winhttp.lib")
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace SparkBuild
{
    namespace
    {
        std::atomic<uint64_t> g_tempDownloadSequence{0};

        uint64_t CurrentProcessId()
        {
#ifdef SPARK_PLATFORM_WINDOWS
            return static_cast<uint64_t>(GetCurrentProcessId());
#else
            return static_cast<uint64_t>(getpid());
#endif
        }

        // Removes a reserved download file or a staging directory tree. remove_all
        // never follows symlinks, so links planted by an archive are unlinked only.
        class ScopedTemporaryPath
        {
          public:
            explicit ScopedTemporaryPath(std::filesystem::path path) : m_path(std::move(path)) {}
            ~ScopedTemporaryPath()
            {
                std::error_code ignored;
                std::filesystem::remove_all(m_path, ignored);
            }

            ScopedTemporaryPath(const ScopedTemporaryPath&) = delete;
            ScopedTemporaryPath& operator=(const ScopedTemporaryPath&) = delete;

          private:
            std::filesystem::path m_path;
        };
    } // namespace

// ============================================================================
// Windows implementation
// ============================================================================
#ifdef SPARK_PLATFORM_WINDOWS

    static bool ParseUrl(const std::string& url, std::wstring& host, std::wstring& path, bool& isHttps,
                         INTERNET_PORT& port)
    {
        if (!DownloadSecurity::IsValidHttpUrl(url) ||
            url.size() > static_cast<size_t>((std::numeric_limits<int>::max)()))
            return false;
        const int length = static_cast<int>(url.size());
        const int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, url.data(), length, nullptr, 0);
        if (wlen <= 0)
            return false;
        std::wstring wurl(static_cast<size_t>(wlen), L'\0');
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, url.data(), length, wurl.data(), wlen) != wlen)
            return false;
        URL_COMPONENTS uc = {};
        uc.dwStructSize = sizeof(uc);
        uc.dwHostNameLength = static_cast<DWORD>(-1);
        uc.dwUrlPathLength = static_cast<DWORD>(-1);
        uc.dwExtraInfoLength = static_cast<DWORD>(-1);
        if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc) || uc.dwHostNameLength == 0 ||
            (uc.nScheme != INTERNET_SCHEME_HTTPS && uc.nScheme != INTERNET_SCHEME_HTTP))
            return false;
        host.assign(uc.lpszHostName, uc.dwHostNameLength);
        path = uc.dwUrlPathLength == 0 ? L"/" : std::wstring(uc.lpszUrlPath, uc.dwUrlPathLength);
        if (uc.dwExtraInfoLength != 0)
            path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
        const size_t fragment = path.find(L'#');
        if (fragment != std::wstring::npos)
            path.resize(fragment);
        isHttps = (uc.nScheme == INTERNET_SCHEME_HTTPS);
        port = uc.nPort;
        return true;
    }

    static bool DownloadFileContents(const std::string& url, const std::string& outputPath,
                                     DownloadProgressCallback progress)
    {
        std::wstring host, path;
        bool isHttps = true;
        INTERNET_PORT port = 0;
        if (!ParseUrl(url, host, path, isHttps, port) || outputPath.empty() ||
            outputPath.find('\0') != std::string::npos)
            return false;

        ScopedWinHttpHandle hSession(WinHttpOpen(L"SparkBuild/2.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
        if (!hSession)
            return false;

        ScopedWinHttpHandle hConnect(WinHttpConnect(hSession.Get(), host.c_str(), port, 0));
        if (!hConnect)
            return false;

        DWORD flags = isHttps ? WINHTTP_FLAG_SECURE : 0;
        ScopedWinHttpHandle hRequest(WinHttpOpenRequest(hConnect.Get(), L"GET", path.c_str(), nullptr,
                                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
        if (!hRequest)
            return false;

        // Make the secure redirect contract explicit instead of depending on
        // WinHTTP's default policy. Automatic handling also keeps each handle
        // single-owner, eliminating the old redirect failure double-close path.
        DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
        if (!WinHttpSetOption(hRequest.Get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy)))
            return false;
        DWORD maxRedirects = 5;
        if (!WinHttpSetOption(hRequest.Get(), WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS, &maxRedirects,
                              sizeof(maxRedirects)))
            return false;

        if (!WinHttpSendRequest(hRequest.Get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0))
            return false;
        if (!WinHttpReceiveResponse(hRequest.Get(), nullptr))
            return false;

        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        if (!WinHttpQueryHeaders(hRequest.Get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX) ||
            statusCode != 200)
            return false;

        size_t totalBytes = 0;
        bool hasLength = false;
        wchar_t contentLength[32] = {};
        DWORD contentLengthSize = sizeof(contentLength);
        if (WinHttpQueryHeaders(hRequest.Get(), WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                                contentLength, &contentLengthSize, WINHTTP_NO_HEADER_INDEX))
        {
            if (contentLength[0] == L'\0')
                return false;
            hasLength = true;
            size_t parsedLength = 0;
            for (const wchar_t character : contentLength)
            {
                if (character == L'\0')
                    break;
                if (character < L'0' || character > L'9' ||
                    parsedLength > ((std::numeric_limits<size_t>::max)() - static_cast<size_t>(character - L'0')) / 10)
                    return false;
                parsedLength = parsedLength * 10 + static_cast<size_t>(character - L'0');
            }
            totalBytes = parsedLength;
        }
        else if (GetLastError() != ERROR_WINHTTP_HEADER_NOT_FOUND)
            return false;

        std::filesystem::path outPath(outputPath);
        if (outPath.has_parent_path())
        {
            std::error_code error;
            std::filesystem::create_directories(outPath.parent_path(), error);
            if (error)
                return false;
        }

        std::ofstream outFile(outputPath, std::ios::binary | std::ios::trunc);
        if (!outFile.is_open())
            return false;

        size_t bytesDownloaded = 0;
        while (true)
        {
            DWORD bytesAvail = 0;
            if (!WinHttpQueryDataAvailable(hRequest.Get(), &bytesAvail))
                return false;
            if (bytesAvail == 0)
                break;

            std::array<char, 64 * 1024> buffer{};
            DWORD bytesRead = 0;
            const DWORD toRead = (std::min)(bytesAvail, static_cast<DWORD>(buffer.size()));
            if (!WinHttpReadData(hRequest.Get(), buffer.data(), toRead, &bytesRead) || bytesRead == 0)
                return false;
            outFile.write(buffer.data(), static_cast<std::streamsize>(bytesRead));
            if (!outFile)
                return false;
            if (bytesRead > (std::numeric_limits<size_t>::max)() - bytesDownloaded)
                return false;
            bytesDownloaded += bytesRead;
            if (progress)
                progress(bytesDownloaded, totalBytes);
        }
        outFile.close();
        return static_cast<bool>(outFile) && (!hasLength || bytesDownloaded == totalBytes);
    }

    // Extract with the in-box bsdtar (System32\tar.exe, Windows 10 1803+),
    // which reads ZIP natively, runs to completion before we look at the
    // staging tree, and reports every failure through its exit code. The Shell
    // Folder::CopyHere path it replaces could return while its copy was still
    // running and hid per-item errors behind FOF_NOERRORUI.
    static bool ExtractZipIntoStaging(const std::filesystem::path& zipPath, const std::filesystem::path& stagingDir)
    {
        wchar_t systemDirectory[MAX_PATH] = {};
        const UINT systemLength = GetSystemDirectoryW(systemDirectory, MAX_PATH);
        if (systemLength == 0 || systemLength >= MAX_PATH)
            return false;
        // The absolute System32 path keeps PATH and the working directory out of the lookup.
        const std::wstring tarExe = std::wstring(systemDirectory, systemLength) + L"\\tar.exe";

        const std::wstring archive = zipPath.wstring();
        const std::wstring staging = stagingDir.wstring();
        // Windows paths cannot contain '"'; a trailing backslash would escape the closing quote.
        const auto quotable = [](const std::wstring& path)
        { return !path.empty() && path.find(L'"') == std::wstring::npos && path.back() != L'\\'; };
        if (!quotable(archive) || !quotable(staging))
            return false;

        std::wstring commandLine = L"\"" + tarExe + L"\" -x -f \"" + archive + L"\" -C \"" + staging + L"\"";
        STARTUPINFOW startup = {};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process = {};
        if (!CreateProcessW(tarExe.c_str(), commandLine.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                            nullptr, &startup, &process))
            return false;
        CloseHandle(process.hThread);

        DWORD exitCode = 1;
        const bool finished = WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0 &&
                              GetExitCodeProcess(process.hProcess, &exitCode) != 0;
        CloseHandle(process.hProcess);
        return finished && exitCode == 0;
    }

    std::string Downloader::GetTempDir()
    {
        char buf[MAX_PATH] = {};
        GetTempPathA(MAX_PATH, buf);
        std::string path(buf);
        if (!path.empty() && path.back() == '\\')
            path.pop_back();
        return path;
    }

// ============================================================================
// Unix implementation (Linux / macOS) - uses system curl and unzip
// ============================================================================
#else

    namespace
    {
        // Upper bound for captured tool output (a tar member listing).
        constexpr size_t kMaxCapturedOutputBytes = 64u * 1024 * 1024;

        // Descriptors a child must use: the pinned archive stays readable as
        // /dev/fd/N (it is otherwise close-on-exec), and the child enters the
        // pinned staging directory by descriptor, never by a re-resolved path.
        struct ChildDescriptors
        {
            int inherit = -1;
            int workingDirectory = -1;
        };

        // Run a tool without a shell. stdin is /dev/null so an extractor can
        // never block on an interactive prompt; stdout is captured on request.
        bool RunProcess(const std::string& executable, const std::vector<std::string>& args,
                        std::string* capturedOutput = nullptr, ChildDescriptors descriptors = {})
        {
            // Resolve through absolute PATH entries only: execvp would treat an
            // empty PATH entry as the current directory.
            const std::string program =
                PathSecurity::IsBareProgramName(executable) ? PathSecurity::ResolveExecutable(executable) : executable;
            if (program.empty())
            {
                return false;
            }

            std::vector<char*> argv;
            argv.reserve(args.size() + 2);
            argv.push_back(const_cast<char*>(executable.c_str()));
            for (const auto& arg : args)
            {
                argv.push_back(const_cast<char*>(arg.c_str()));
            }
            argv.push_back(nullptr);

            int outputPipe[2] = {-1, -1};
            if (capturedOutput && pipe(outputPipe) != 0)
            {
                return false;
            }

            pid_t pid = fork();
            if (pid < 0)
            {
                if (capturedOutput)
                {
                    close(outputPipe[0]);
                    close(outputPipe[1]);
                }
                return false;
            }

            if (pid == 0)
            {
                const int devNull = open("/dev/null", O_RDONLY);
                if (devNull >= 0)
                {
                    dup2(devNull, STDIN_FILENO);
                    close(devNull);
                }
                if (capturedOutput)
                {
                    dup2(outputPipe[1], STDOUT_FILENO);
                    close(outputPipe[0]);
                    close(outputPipe[1]);
                }
                if (descriptors.inherit >= 0 && fcntl(descriptors.inherit, F_SETFD, 0) != 0)
                {
                    _exit(127);
                }
                if (descriptors.workingDirectory >= 0 && fchdir(descriptors.workingDirectory) != 0)
                {
                    _exit(127);
                }
                execv(program.c_str(), argv.data());
                _exit(127);
            }

            bool outputComplete = true;
            if (capturedOutput)
            {
                close(outputPipe[1]);
                capturedOutput->clear();
                std::array<char, 4096> buffer{};
                while (true)
                {
                    const ssize_t bytesRead = read(outputPipe[0], buffer.data(), buffer.size());
                    if (bytesRead < 0 && errno == EINTR)
                    {
                        continue;
                    }
                    if (bytesRead <= 0)
                    {
                        outputComplete = outputComplete && bytesRead == 0;
                        break;
                    }
                    // Keep draining past the cap so the child cannot block on a full pipe.
                    if (capturedOutput->size() + static_cast<size_t>(bytesRead) > kMaxCapturedOutputBytes)
                    {
                        outputComplete = false;
                    }
                    else
                    {
                        capturedOutput->append(buffer.data(), static_cast<size_t>(bytesRead));
                    }
                }
                close(outputPipe[0]);
            }

            int status = 0;
            while (waitpid(pid, &status, 0) < 0)
            {
                if (errno != EINTR)
                {
                    return false;
                }
            }
            return outputComplete && WIFEXITED(status) && WEXITSTATUS(status) == 0;
        }

        // unzip -n never overwrites; staging is fresh, so this only matters for
        // duplicate member names, which must not replace an earlier member.
        bool ExtractZipIntoStaging(const std::string& zipPath, ChildDescriptors descriptors)
        {
            return RunProcess("unzip", {"-q", "-n", zipPath, "-d", "."}, nullptr, descriptors);
        }

        bool ListTarMembers(const std::string& archivePath, int archiveDescriptor, std::vector<std::string>& names,
                            std::string& error)
        {
            std::string listing;
            if (!RunProcess("tar", {"-tzf", archivePath}, &listing, ChildDescriptors{archiveDescriptor, -1}))
            {
                error = "tar could not list the archive";
                return false;
            }
            names.clear();
            size_t start = 0;
            while (start < listing.size())
            {
                size_t end = listing.find('\n', start);
                if (end == std::string::npos)
                {
                    end = listing.size();
                }
                names.emplace_back(listing, start, end - start);
                start = end + 1;
            }
            return true;
        }

        bool ExtractTarIntoStaging(const std::string& archivePath, ChildDescriptors descriptors)
        {
            return RunProcess("tar", {"--no-same-owner", "-xzf", archivePath, "-C", "."}, nullptr, descriptors);
        }
    } // namespace

    static bool DownloadFileContents(const std::string& url, const std::string& outputPath,
                                     DownloadProgressCallback /*progress*/)
    {
        if (!DownloadSecurity::IsValidHttpUrl(url) || outputPath.empty() || outputPath.find('\0') != std::string::npos)
        {
            return false;
        }
        // Create parent directories
        auto parent = std::filesystem::path(outputPath).parent_path();
        if (!parent.empty())
        {
            std::error_code error;
            std::filesystem::create_directories(parent, error);
            if (error)
            {
                return false;
            }
        }

        return RunProcess("curl",
                          {"-fSL", "--progress-bar", "--max-redirs", "5", "--proto", "=http,https", "--proto-redir",
                           DownloadSecurity::RedirectProtocolPolicy(url), "-o", outputPath, "--url", url});
    }

    std::string Downloader::GetTempDir()
    {
        const char* tmpdir = std::getenv("TMPDIR");
        if (tmpdir && tmpdir[0] != '\0')
        {
            return tmpdir;
        }
        return "/tmp";
    }

#endif

    // Common implementation
    bool Downloader::ParseHttpEndpoint(const std::string& url, std::string& host, std::uint16_t& port, bool& isHttps)
    {
        if (!DownloadSecurity::IsValidHttpUrl(url))
        {
            return false;
        }
        std::string parsedHost;
        std::uint16_t parsedPort = 0;
        bool parsedHttps = false;
#ifdef SPARK_PLATFORM_WINDOWS
        std::wstring wideHost, path;
        INTERNET_PORT nativePort = 0;
        if (!ParseUrl(url, wideHost, path, parsedHttps, nativePort))
            return false;
        const int length = ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wideHost.data(),
                                                 static_cast<int>(wideHost.size()), nullptr, 0, nullptr, nullptr);
        if (length <= 0)
            return false;
        parsedHost.resize(static_cast<size_t>(length));
        if (::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wideHost.data(), static_cast<int>(wideHost.size()),
                                  parsedHost.data(), length, nullptr, nullptr) != length)
            return false;
        parsedPort = nativePort;
#else
        const size_t authorityStart = url.find("://") + 3;
        const size_t authorityEnd = url.find_first_of("/?#", authorityStart);
        std::string authority = url.substr(authorityStart, authorityEnd - authorityStart);
        const size_t userInfo = authority.rfind('@');
        if (userInfo != std::string::npos)
        {
            authority.erase(0, userInfo + 1);
        }
        std::string portText;
        if (!authority.empty() && authority.front() == '[')
        {
            const size_t end = authority.find(']');
            if (end == std::string::npos)
            {
                return false;
            }
            parsedHost = authority.substr(0, end + 1);
            if (end + 1 < authority.size())
            {
                if (authority[end + 1] != ':')
                {
                    return false;
                }
                portText = authority.substr(end + 2);
                if (portText.empty())
                {
                    return false;
                }
            }
        }
        else
        {
            const size_t separator = authority.find(':');
            parsedHost = authority.substr(0, separator);
            if (separator != std::string::npos)
            {
                portText = authority.substr(separator + 1);
                if (portText.empty())
                {
                    return false;
                }
            }
        }
        parsedHttps = url.size() >= 5 && std::tolower(static_cast<unsigned char>(url[4])) == 's';
        unsigned value = parsedHttps ? 443 : 80;
        if (!portText.empty())
        {
            value = 0;
            for (unsigned char digit : portText)
            {
                if (digit < '0' || digit > '9' || value > 6553)
                {
                    return false;
                }
                value = value * 10 + digit - '0';
                if (value > 65535)
                {
                    return false;
                }
            }
        }
        if (parsedHost.empty() || value == 0)
        {
            return false;
        }
        parsedPort = static_cast<std::uint16_t>(value);
#endif
        if (parsedPort == 0)
        {
            return false;
        }
        host = std::move(parsedHost);
        port = parsedPort;
        isHttps = parsedHttps;
        return true;
    }

    bool Downloader::DownloadFile(const std::string& url, const std::string& outputPath,
                                  DownloadProgressCallback progress)
    {
        std::string host;
        std::uint16_t port = 0;
        bool isHttps = false;
        if (!ParseHttpEndpoint(url, host, port, isHttps) || outputPath.empty() ||
            outputPath.find('\0') != std::string::npos)
        {
            return false;
        }
        const std::filesystem::path destination(outputPath);
        const auto parent = destination.has_parent_path() ? destination.parent_path() : std::filesystem::path(".");
        std::error_code error;
        std::filesystem::create_directories(parent, error);
        if (error || !destination.has_filename())
        {
            return false;
        }
        for (size_t attempt = 0; attempt < 128; ++attempt)
        {
            const auto sequence = g_tempDownloadSequence.fetch_add(1, std::memory_order_relaxed);
            const auto staging = parent / (".sparkbuild-download-" + std::to_string(CurrentProcessId()) + "-" +
                                           std::to_string(sequence));
            if (!std::filesystem::create_directory(staging, error))
            {
                if (error)
                {
                    return false;
                }
                continue;
            }
            const ScopedTemporaryPath cleanup(staging);
#ifndef SPARK_PLATFORM_WINDOWS
            std::filesystem::permissions(staging, std::filesystem::perms::owner_all,
                                         std::filesystem::perm_options::replace, error);
            if (error)
            {
                return false;
            }
#endif
            const auto downloaded = staging / "download";
            if (!DownloadFileContents(url, downloaded.string(), std::move(progress)))
            {
                return false;
            }
#ifdef SPARK_PLATFORM_WINDOWS
            return ::MoveFileExW(downloaded.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
#else
            std::filesystem::rename(downloaded, destination, error);
            return !error;
#endif
        }
        return false;
    }

    namespace
    {
        const char* ArchiveFormatName(ArchiveFormat format)
        {
            switch (format)
            {
            case ArchiveFormat::Zip:
                return "ZIP";
            case ArchiveFormat::GzipTar:
                return "gzip-compressed tar";
            case ArchiveFormat::Unknown:
                break;
            }
            return "unrecognised";
        }

        bool RejectArchive(const std::string& archivePath, const std::string& reason)
        {
            std::cerr << "SparkBuild: refusing archive '" << archivePath << "': " << reason << '\n';
            return false;
        }
    } // namespace

    std::string Downloader::ReserveTempDownloadPath(const std::string& archiveSuffix)
    {
        if (archiveSuffix != ".zip" && archiveSuffix != ".tar.gz")
        {
            return {};
        }
        const std::filesystem::path tempDirectory(GetTempDir());
        if (tempDirectory.empty())
        {
            return {};
        }

        std::error_code directoryError;
        std::filesystem::create_directories(tempDirectory, directoryError);
        if (directoryError)
        {
            return {};
        }

        const uint64_t processId = CurrentProcessId();
        const uint64_t tick = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());

        for (size_t attempt = 0; attempt < 128; ++attempt)
        {
            const uint64_t sequence = g_tempDownloadSequence.fetch_add(1, std::memory_order_relaxed);
            const std::filesystem::path candidate =
                tempDirectory / ("sparkbuild_download_" + std::to_string(processId) + "_" + std::to_string(tick) + "_" +
                                 std::to_string(sequence) + archiveSuffix);

#ifdef SPARK_PLATFORM_WINDOWS
            HANDLE file = CreateFileA(candidate.string().c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ,
                                      nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, nullptr);
            if (file != INVALID_HANDLE_VALUE)
            {
                CloseHandle(file);
                return candidate.string();
            }
            const DWORD error = GetLastError();
            if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS)
                return {};
#else
            int flags = O_CREAT | O_EXCL | O_WRONLY;
#ifdef O_CLOEXEC
            flags |= O_CLOEXEC;
#endif
            const int file = open(candidate.c_str(), flags, S_IRUSR | S_IWUSR);
            if (file >= 0)
            {
                close(file);
                return candidate.string();
            }
            if (errno != EEXIST)
            {
                return {};
            }
#endif
        }

        return {};
    }

    bool Downloader::ExtractVerifiedArchive(const std::string& archivePath, const std::string& destDir,
                                            const std::string& expectedSha256, ArchiveFormat expectedFormat)
    {
        if (destDir.empty() || destDir.find('\0') != std::string::npos)
        {
            return false;
        }
        std::string error;
        // Every later step reads the archive through this pin, so the bytes
        // that are hashed are the bytes that are listed and extracted. On
        // Windows the pin denies write/delete sharing, so the path cannot be
        // rewritten or swapped; on POSIX every reader (in-process and the
        // extractor child) opens the pinned descriptor via /dev/fd/N.
        PathSecurity::PathPin archivePin;
        if (!archivePin.Open(archivePath, PathSecurity::PathPin::Kind::File, error))
        {
            return RejectArchive(archivePath, error);
        }
        if (!DownloadSecurity::VerifySha256(archivePin.BoundPath(), expectedSha256, error))
        {
            return RejectArchive(archivePath, error);
        }
        if (expectedFormat == ArchiveFormat::Unknown)
        {
            return RejectArchive(archivePath, "no expected archive format was given");
        }

        // The container is chosen by content; a name or URL only states the expectation.
        const ArchiveFormat detected = DetectArchiveFormat(archivePin.BoundPath().string());
        if (detected != expectedFormat)
        {
            return RejectArchive(archivePath, std::string("content is ") + ArchiveFormatName(detected) + ", expected " +
                                                  ArchiveFormatName(expectedFormat));
        }

        std::vector<std::string> members;
        if (detected == ArchiveFormat::Zip)
        {
            if (!ArchiveExtraction::ListZipMembers(archivePin.BoundPath(), members, error) ||
                !ArchiveExtraction::ValidateMemberNames(members, ArchiveExtraction::MemberSyntax::Zip, error))
            {
                return RejectArchive(archivePath, error);
            }
        }
        else
        {
#ifdef SPARK_PLATFORM_WINDOWS
            return RejectArchive(archivePath, "gzip-compressed tar extraction is not supported on Windows");
#else
            if (!ListTarMembers(archivePin.BoundPath().string(), archivePin.Descriptor(), members, error) ||
                !ArchiveExtraction::ValidateMemberNames(members, ArchiveExtraction::MemberSyntax::Tar, error))
            {
                return RejectArchive(archivePath, error);
            }
#endif
        }

        // A destination created only for this extraction is removed again if it fails.
        std::error_code statusError;
        const bool destinationExisted =
            std::filesystem::symlink_status(destDir, statusError).type() != std::filesystem::file_type::not_found;

        bool committed = false;
        std::filesystem::path staging;
        if (ArchiveExtraction::CreateStagingDirectory(destDir, staging, error))
        {
            const ScopedTemporaryPath stagingCleanup(staging);
            // Declared after the cleanup so it is released before staging is removed.
            // The extractor writes into this exact directory: on Windows it cannot
            // be renamed or replaced by a junction while pinned; on POSIX the
            // child enters it with fchdir and extracts into ".".
            PathSecurity::PathPin stagingPin;
            if (!stagingPin.Open(staging, PathSecurity::PathPin::Kind::Directory, error))
            {
                error = "could not pin the staging directory: " + error;
            }
            else
            {
#ifdef SPARK_PLATFORM_WINDOWS
                const bool extracted = ExtractZipIntoStaging(std::filesystem::path(archivePath), staging);
#else
                const ChildDescriptors descriptors{archivePin.Descriptor(), stagingPin.Descriptor()};
                const bool extracted = detected == ArchiveFormat::Zip
                                           ? ExtractZipIntoStaging(archivePin.BoundPath().string(), descriptors)
                                           : ExtractTarIntoStaging(archivePin.BoundPath().string(), descriptors);
#endif
                // Validation and commit address staging by path, so it must still
                // name the directory the extractor wrote into.
                const auto stagingUnchanged = [&]
                {
                    if (stagingPin.StillNames(staging))
                    {
                        return true;
                    }
                    error = "the staging directory was replaced during extraction";
                    return false;
                };
                // Compare the staged set with the archive listing for both formats.
                if (!extracted)
                {
                    error = "the extractor reported a failure";
                }
                else if (stagingUnchanged() && ArchiveExtraction::ValidateStagedTree(staging, error) &&
                         ArchiveExtraction::VerifyStagedMembers(staging, members, error,
                                                                detected == ArchiveFormat::Zip
                                                                    ? ArchiveExtraction::MemberSyntax::Zip
                                                                    : ArchiveExtraction::MemberSyntax::Tar) &&
                         stagingUnchanged())
                {
                    committed = ArchiveExtraction::CommitStagedTree(staging, destDir, error);
                }
            }
        }
        if (committed)
        {
            return true;
        }

        if (!destinationExisted)
        {
            std::error_code ignored;
            std::filesystem::remove(destDir, ignored); // only succeeds while it is still empty
        }
        return RejectArchive(archivePath, error);
    }

    bool Downloader::DownloadAndExtract(const std::string& url, const std::string& destDir,
                                        const std::string& expectedSha256, DownloadProgressCallback progress)
    {
        if (destDir.empty() || destDir.find('\0') != std::string::npos || !DownloadSecurity::IsValidHttpUrl(url) ||
            expectedSha256.size() != 64 ||
            !std::all_of(expectedSha256.begin(), expectedSha256.end(),
                         [](unsigned char character) { return std::isxdigit(character) != 0; }))
        {
            return false;
        }
        const ArchiveFormat expectedFormat = ArchiveFormatFromName(url);
        if (expectedFormat == ArchiveFormat::Unknown)
        {
            return false;
        }
        const std::string tempPath = ReserveTempDownloadPath(expectedFormat == ArchiveFormat::Zip ? ".zip" : ".tar.gz");
        if (tempPath.empty())
        {
            return false;
        }
        const ScopedTemporaryPath cleanup(tempPath);

        if (!DownloadFile(url, tempPath, progress))
        {
            return false;
        }

        return ExtractVerifiedArchive(tempPath, destDir, expectedSha256, expectedFormat);
    }

} // namespace SparkBuild
