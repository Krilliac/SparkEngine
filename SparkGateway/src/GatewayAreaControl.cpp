#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
#include <sddl.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

#include "GatewayAreaControl.h"

#include "Utils/DaemonClient.h"
#include "Utils/DaemonFraming.h"
#include "Utils/LogMacros.h"
#include "Utils/ScopeGuard.h"
#include "Utils/SecureMemory.h"
#include "Utils/SecureRandom.h"

#include <algorithm>
#include <iterator>
#include <cctype>
#include <charconv>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <system_error>
#include <thread>

namespace Spark::Gateway
{
    namespace
    {
        constexpr uint16_t ResponseFlag = 0x100;
        constexpr auto LocalIoTimeout = std::chrono::seconds(2);
        constexpr auto AtomicReplaceTimeout = std::chrono::milliseconds(1500);

        std::string NormalizeLocalEndpoint(std::string endpoint)
        {
#ifdef _WIN32
            return endpoint;
#else
            if (endpoint.empty() || endpoint.front() == '/')
            {
                return endpoint;
            }
            for (char& character : endpoint)
            {
                if (!std::isalnum(static_cast<unsigned char>(character)) && character != '-' && character != '_')
                {
                    character = '-';
                }
            }
            return "/tmp/" + endpoint + ".sock";
#endif
        }

        bool ReceiveExactUntil(Daemon::NativeSocket socket, void* buffer, size_t length, const std::atomic<bool>& stop,
                               std::chrono::steady_clock::time_point deadline)
        {
            auto* bytes = static_cast<uint8_t*>(buffer);
            size_t received = 0;
            while (received < length && !stop.load(std::memory_order_acquire) &&
                   std::chrono::steady_clock::now() < deadline)
            {
#ifdef _WIN32
                DWORD count = 0;
                const DWORD chunk = static_cast<DWORD>(
                    (std::min)(length - received, static_cast<size_t>(std::numeric_limits<DWORD>::max())));
                const BOOL succeeded = ::ReadFile(socket, bytes + received, chunk, &count, nullptr);
                if (succeeded && count > 0)
                {
                    received += static_cast<size_t>(count);
                    continue;
                }
                if (succeeded)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    continue;
                }
                const DWORD error = ::GetLastError();
                if (error != ERROR_NO_DATA && error != ERROR_PIPE_LISTENING && error != ERROR_PIPE_BUSY)
                    return false;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
#else
                pollfd descriptor{socket, POLLIN, 0};
                const int polled = ::poll(&descriptor, 1, 50);
                if (polled < 0)
                {
                    if (errno == EINTR)
                    {
                        continue;
                    }
                    return false;
                }
                if (polled == 0)
                {
                    continue;
                }
                const ssize_t count = ::recv(socket, bytes + received, length - received, 0);
                if (count > 0)
                {
                    received += static_cast<size_t>(count);
                    continue;
                }
                if (count < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
                {
                    continue;
                }
                return false;
#endif
            }
            return received == length;
        }

        bool SendExactUntil(Daemon::NativeSocket socket, const void* buffer, size_t length,
                            const std::atomic<bool>& stop, std::chrono::steady_clock::time_point deadline)
        {
            const auto* bytes = static_cast<const uint8_t*>(buffer);
            size_t sent = 0;
            while (sent < length && !stop.load(std::memory_order_acquire) &&
                   std::chrono::steady_clock::now() < deadline)
            {
#ifdef _WIN32
                DWORD count = 0;
                const DWORD chunk = static_cast<DWORD>(
                    (std::min)(length - sent, static_cast<size_t>(std::numeric_limits<DWORD>::max())));
                const BOOL succeeded = ::WriteFile(socket, bytes + sent, chunk, &count, nullptr);
                if (succeeded && count > 0)
                {
                    sent += static_cast<size_t>(count);
                    continue;
                }
                if (succeeded)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    continue;
                }
                const DWORD error = ::GetLastError();
                if (error != ERROR_NO_DATA && error != ERROR_PIPE_BUSY && error != ERROR_PIPE_LISTENING)
                    return false;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
#else
                pollfd descriptor{socket, POLLOUT, 0};
                const int polled = ::poll(&descriptor, 1, 50);
                if (polled < 0)
                {
                    if (errno == EINTR)
                    {
                        continue;
                    }
                    return false;
                }
                if (polled == 0)
                {
                    continue;
                }
#ifdef MSG_NOSIGNAL
                constexpr int sendFlags = MSG_NOSIGNAL;
#else
                constexpr int sendFlags = 0;
#endif
                const ssize_t count = ::send(socket, bytes + sent, length - sent, sendFlags);
                if (count > 0)
                {
                    sent += static_cast<size_t>(count);
                    continue;
                }
                if (count < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
                {
                    continue;
                }
                return false;
#endif
            }
            return sent == length;
        }

        bool ReceiveFrameUntil(Daemon::NativeSocket socket, Daemon::FrameHeader& header, std::vector<uint8_t>& payload,
                               const std::atomic<bool>& stop)
        {
            constexpr auto kMaxGatewayWireFrameSize = static_cast<uint32_t>(GatewayMaximumBodySize * 2);
            const auto deadline = std::chrono::steady_clock::now() + LocalIoTimeout;
            uint8_t encoded[Daemon::kFrameHeaderSize];
            if (!ReceiveExactUntil(socket, encoded, sizeof(encoded), stop, deadline))
            {
                return false;
            }
            header = Daemon::DecodeFrameHeader(encoded);
            if (header.payloadSize > kMaxGatewayWireFrameSize)
            {
                return false;
            }
            payload.resize(header.payloadSize);
            return payload.empty() || ReceiveExactUntil(socket, payload.data(), payload.size(), stop, deadline);
        }

        bool SendFrameUntil(Daemon::NativeSocket socket, Daemon::ServiceId service, uint16_t messageType,
                            const std::vector<uint8_t>& payload, const std::atomic<bool>& stop)
        {
            if (payload.size() > GatewayMaximumBodySize)
            {
                return false;
            }
            Daemon::FrameHeader header{static_cast<uint32_t>(payload.size()), static_cast<uint16_t>(service),
                                       messageType};
            uint8_t encoded[Daemon::kFrameHeaderSize];
            Daemon::EncodeFrameHeader(header, encoded);
            const auto deadline = std::chrono::steady_clock::now() + LocalIoTimeout;
            return SendExactUntil(socket, encoded, sizeof(encoded), stop, deadline) &&
                   (payload.empty() || SendExactUntil(socket, payload.data(), payload.size(), stop, deadline));
        }

#ifdef _WIN32
        class OwnerOnlySecurity final
        {
          public:
            OwnerOnlySecurity()
            {
                constexpr wchar_t descriptor[] = L"D:P(A;;GA;;;OW)(A;;GA;;;SY)(A;;GA;;;BA)";
                if (::ConvertStringSecurityDescriptorToSecurityDescriptorW(descriptor, SDDL_REVISION_1, &m_descriptor,
                                                                           nullptr))
                {
                    m_attributes.nLength = sizeof(m_attributes);
                    m_attributes.lpSecurityDescriptor = m_descriptor;
                }
            }

            ~OwnerOnlySecurity()
            {
                if (m_descriptor)
                    ::LocalFree(m_descriptor);
            }

            OwnerOnlySecurity(const OwnerOnlySecurity&) = delete;
            OwnerOnlySecurity& operator=(const OwnerOnlySecurity&) = delete;
            bool IsValid() const noexcept { return m_descriptor != nullptr; }
            SECURITY_ATTRIBUTES* Attributes() noexcept { return &m_attributes; }

          private:
            PSECURITY_DESCRIPTOR m_descriptor = nullptr;
            SECURITY_ATTRIBUTES m_attributes{};
        };

        void WaitForPeerClose(Daemon::NativeSocket pipe, const std::atomic<bool>& stop)
        {
            // FlushFileBuffers waits indefinitely for a peer to consume the reply, even on PIPE_NOWAIT.
            const auto deadline = std::chrono::steady_clock::now() + LocalIoTimeout;
            while (!stop.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
            {
                DWORD available = 0;
                if (!::PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr))
                    return;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        }

        bool QueryTokenUser(HANDLE token, std::vector<uint8_t>& storage, TOKEN_USER*& user)
        {
            DWORD required = 0;
            (void)::GetTokenInformation(token, TokenUser, nullptr, 0, &required);
            if (required == 0 || ::GetLastError() != ERROR_INSUFFICIENT_BUFFER)
                return false;
            storage.resize(required);
            if (!::GetTokenInformation(token, TokenUser, storage.data(), required, &required))
                return false;
            user = reinterpret_cast<TOKEN_USER*>(storage.data());
            return true;
        }

        bool SameUserPeer(HANDLE pipe)
        {
            ULONG processId = 0;
            if (!::GetNamedPipeClientProcessId(pipe, &processId))
                return false;
            HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
            if (!process)
                return false;
            HANDLE clientToken = nullptr;
            HANDLE serverToken = nullptr;
            const bool openedClient = ::OpenProcessToken(process, TOKEN_QUERY, &clientToken) != FALSE;
            ::CloseHandle(process);
            const bool openedServer = ::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &serverToken) != FALSE;
            if (!openedClient || !openedServer)
            {
                if (clientToken)
                    ::CloseHandle(clientToken);
                if (serverToken)
                    ::CloseHandle(serverToken);
                return false;
            }
            std::vector<uint8_t> clientStorage;
            std::vector<uint8_t> serverStorage;
            TOKEN_USER* clientUser = nullptr;
            TOKEN_USER* serverUser = nullptr;
            const bool queried = QueryTokenUser(clientToken, clientStorage, clientUser) &&
                                 QueryTokenUser(serverToken, serverStorage, serverUser);
            ::CloseHandle(clientToken);
            ::CloseHandle(serverToken);
            return queried && ::EqualSid(clientUser->User.Sid, serverUser->User.Sid) != FALSE;
        }

#else
        bool SameUserPeer(int socket)
        {
#if defined(__linux__)
            ucred credentials{};
            socklen_t length = sizeof(credentials);
            return ::getsockopt(socket, SOL_SOCKET, SO_PEERCRED, &credentials, &length) == 0 &&
                   credentials.uid == ::geteuid();
#elif defined(__APPLE__) || defined(__FreeBSD__)
            uid_t user = 0;
            gid_t group = 0;
            return ::getpeereid(socket, &user, &group) == 0 && user == ::geteuid();
#else
            return false;
#endif
        }

        void ConfigureAcceptedSocket(int socket)
        {
#if defined(__APPLE__) && defined(SO_NOSIGPIPE)
            const int enabled = 1;
            (void)::setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled));
#else
            (void)socket;
#endif
        }

        bool EndpointIsActive(const std::string& endpoint)
        {
            const int probe = ::socket(AF_UNIX, SOCK_STREAM, 0);
            if (probe < 0)
            {
                return true;
            }
            sockaddr_un address{};
            address.sun_family = AF_UNIX;
            std::memcpy(address.sun_path, endpoint.data(), endpoint.size());
            const bool connected = ::connect(probe, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0;
            const int connectError = errno;
            ::close(probe);
            return connected || (connectError != ECONNREFUSED && connectError != ENOENT);
        }

        int CreateLocalListener(const std::string& rawEndpoint)
        {
            const std::string endpoint = NormalizeLocalEndpoint(rawEndpoint);
            if (endpoint.empty() || endpoint.size() >= sizeof(sockaddr_un{}.sun_path))
            {
                errno = EINVAL;
                return -1;
            }
            struct stat existing = {};
            if (::lstat(endpoint.c_str(), &existing) == 0)
            {
                if (!S_ISSOCK(existing.st_mode) || existing.st_uid != ::geteuid())
                {
                    errno = EACCES;
                    return -1;
                }
                if (EndpointIsActive(endpoint))
                {
                    errno = EADDRINUSE;
                    return -1;
                }
                if (::unlink(endpoint.c_str()) != 0)
                {
                    return -1;
                }
            }
            else if (errno != ENOENT)
            {
                return -1;
            }
            const int listener = ::socket(AF_UNIX, SOCK_STREAM, 0);
            if (listener < 0)
            {
                return -1;
            }
            sockaddr_un address{};
            address.sun_family = AF_UNIX;
            std::memcpy(address.sun_path, endpoint.data(), endpoint.size());
            if (::bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
                ::chmod(endpoint.c_str(), S_IRUSR | S_IWUSR) != 0 || ::listen(listener, 8) != 0)
            {
                const int listenerError = errno;
                ::close(listener);
                ::unlink(endpoint.c_str());
                errno = listenerError;
                return -1;
            }
            const int flags = ::fcntl(listener, F_GETFL, 0);
            if (flags >= 0)
            {
                (void)::fcntl(listener, F_SETFL, flags | O_NONBLOCK);
            }
            return listener;
        }

        void UnlinkOwnedEndpoint(const std::string& endpoint, int listener)
        {
            struct stat pathStatus = {};
            struct stat listenerStatus = {};
            if (::lstat(endpoint.c_str(), &pathStatus) == 0 && ::fstat(listener, &listenerStatus) == 0 &&
                pathStatus.st_dev == listenerStatus.st_dev && pathStatus.st_ino == listenerStatus.st_ino)
            {
                (void)::unlink(endpoint.c_str());
            }
        }
#endif

        bool AtomicWriteText(const std::filesystem::path& target, std::string_view text)
        {
            if (target.empty())
            {
                return false;
            }
            std::error_code error;
            if (!target.parent_path().empty())
            {
                std::filesystem::create_directories(target.parent_path(), error);
                if (error)
                {
                    return false;
                }
            }
            const auto targetStatus = std::filesystem::symlink_status(target, error);
            if (error && error != std::errc::no_such_file_or_directory)
            {
                return false;
            }
            if (!error && std::filesystem::is_symlink(targetStatus))
            {
                return false;
            }
#ifdef _WIN32
            const auto isTransientReplaceContention = [&](DWORD moveError)
            {
                if (moveError == ERROR_SHARING_VIOLATION || moveError == ERROR_LOCK_VIOLATION)
                    return true;
                if (moveError != ERROR_ACCESS_DENIED)
                    return false;
                HANDLE deleteProbe = ::CreateFileW(
                    target.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
                if (deleteProbe != INVALID_HANDLE_VALUE)
                {
                    ::CloseHandle(deleteProbe);
                    return false;
                }
                const DWORD probeError = ::GetLastError();
                return probeError == ERROR_SHARING_VIOLATION || probeError == ERROR_LOCK_VIOLATION;
            };
            const DWORD targetAttributes = ::GetFileAttributesW(target.c_str());
            if (targetAttributes != INVALID_FILE_ATTRIBUTES && (targetAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
                return false;
            std::filesystem::path temporary;
            HANDLE file = INVALID_HANDLE_VALUE;
            for (int attempt = 0; attempt < 8 && file == INVALID_HANDLE_VALUE; ++attempt)
            {
                const std::string token = SecureRandom::HexToken(12);
                if (token.empty())
                    return false;
                temporary = target.string() + ".tmp." + token;
                file = ::CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                     FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH | FILE_FLAG_OPEN_REPARSE_POINT,
                                     nullptr);
                if (file == INVALID_HANDLE_VALUE && ::GetLastError() != ERROR_FILE_EXISTS)
                    return false;
            }
            if (file == INVALID_HANDLE_VALUE)
                return false;
            size_t offset = 0;
            bool wrote = true;
            while (offset < text.size())
            {
                DWORD count = 0;
                const DWORD chunk = static_cast<DWORD>(
                    (std::min)(text.size() - offset, static_cast<size_t>(std::numeric_limits<DWORD>::max())));
                if (!::WriteFile(file, text.data() + offset, chunk, &count, nullptr) || count == 0)
                {
                    wrote = false;
                    break;
                }
                offset += static_cast<size_t>(count);
            }
            if (wrote && !::FlushFileBuffers(file))
                wrote = false;
            ::CloseHandle(file);
            if (!wrote)
            {
                (void)::DeleteFileW(temporary.c_str());
                return false;
            }
            const auto replaceDeadline = std::chrono::steady_clock::now() + AtomicReplaceTimeout;
            while (
                !::MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            {
                const DWORD moveError = ::GetLastError();
                if (!isTransientReplaceContention(moveError) || std::chrono::steady_clock::now() >= replaceDeadline)
                {
                    (void)::DeleteFileW(temporary.c_str());
                    return false;
                }
                const DWORD currentAttributes = ::GetFileAttributesW(target.c_str());
                if (currentAttributes != INVALID_FILE_ATTRIBUTES)
                {
                    if ((currentAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
                    {
                        (void)::DeleteFileW(temporary.c_str());
                        return false;
                    }
                }
                else
                {
                    const DWORD attributeError = ::GetLastError();
                    if (attributeError != ERROR_FILE_NOT_FOUND && attributeError != ERROR_PATH_NOT_FOUND)
                    {
                        (void)::DeleteFileW(temporary.c_str());
                        return false;
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            return true;
#else
            std::filesystem::path temporary;
            int file = -1;
            for (int attempt = 0; attempt < 8 && file < 0; ++attempt)
            {
                const std::string token = SecureRandom::HexToken(12);
                if (token.empty())
                {
                    return false;
                }
                temporary = target.string() + ".tmp." + token;
                file =
                    ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, S_IRUSR | S_IWUSR);
                if (file < 0 && errno != EEXIST)
                {
                    return false;
                }
            }
            if (file < 0)
            {
                return false;
            }
            size_t offset = 0;
            bool wrote = true;
            while (offset < text.size())
            {
                const ssize_t count = ::write(file, text.data() + offset, text.size() - offset);
                if (count > 0)
                {
                    offset += static_cast<size_t>(count);
                    continue;
                }
                if (count < 0 && errno == EINTR)
                {
                    continue;
                }
                wrote = false;
                break;
            }
            wrote = wrote && ::fsync(file) == 0;
            if (::close(file) != 0)
            {
                wrote = false;
            }
            if (!wrote || ::rename(temporary.c_str(), target.c_str()) != 0)
            {
                (void)::unlink(temporary.c_str());
                return false;
            }
            if (!target.parent_path().empty())
            {
                const int directory = ::open(target.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
                if (directory >= 0)
                {
                    (void)::fsync(directory);
                    (void)::close(directory);
                }
            }
            return true;
#endif
        }

        int64_t NowMilliseconds()
        {
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                .count();
        }

        bool SeedNonce(std::atomic<uint64_t>& nonce)
        {
            uint64_t seed = 0;
            if (!SecureRandom::Fill(&seed, sizeof(seed)))
            {
                return false;
            }
            if (seed == 0)
            {
                seed = 1;
            }
            nonce.store(seed, std::memory_order_relaxed);
            return true;
        }

        std::string EndpointFor(const AreaEndpoint& endpoint)
        {
            return "spark-area-control-" + std::to_string(endpoint.area.interServerPort);
        }

        void AppendHex(std::string& output, std::span<const uint8_t> bytes)
        {
            static constexpr char Digits[] = "0123456789abcdef";
            const size_t begin = output.size();
            output.resize(begin + bytes.size() * 2);
            for (size_t index = 0; index < bytes.size(); ++index)
            {
                output[begin + index * 2] = Digits[bytes[index] >> 4];
                output[begin + index * 2 + 1] = Digits[bytes[index] & 0x0f];
            }
        }

        bool DecodeHex(std::string_view text, std::vector<uint8_t>& output)
        {
            Spark::SecureClear(output);
            if (text.size() != 64)
            {
                return false;
            }
            output.resize(32);
            for (size_t index = 0; index < output.size(); ++index)
            {
                unsigned int value = 0;
                const auto [end, error] =
                    std::from_chars(text.data() + index * 2, text.data() + index * 2 + 2, value, 16);
                if (error != std::errc{} || end != text.data() + index * 2 + 2)
                {
                    Spark::SecureClear(output);
                    return false;
                }
                output[index] = static_cast<uint8_t>(value);
            }
            return true;
        }

        std::string SignedBody(AreaControlPhase phase, const HandoffCommand& command, int64_t timestamp, uint64_t nonce)
        {
            return std::to_string(GatewayProtocolMajor) + "\n" + std::to_string(GatewayProtocolMinor) + "\n" +
                   std::to_string(timestamp) + "\n" + std::to_string(nonce) + "\n" +
                   std::to_string(static_cast<unsigned int>(phase)) + "\n" + std::to_string(command.epoch) + "\n" +
                   std::to_string(command.sourceArea) + "\n" + std::to_string(command.targetArea) + "\n" +
                   command.sessionId;
        }

        std::vector<uint8_t> EncodeRequest(std::span<const uint8_t> key, AreaControlPhase phase,
                                           const HandoffCommand& command, int64_t timestamp, uint64_t nonce)
        {
            std::string body = SignedBody(phase, command, timestamp, nonce);
            const auto clearBody = Spark::MakeScopeExit([&] { Spark::SecureClear(body); });
            auto mac = ComputeGatewayMac(key, body);
            const auto clearMac = Spark::MakeScopeExit([&] { Spark::SecureClear(mac); });
            body.push_back('\n');
            AppendHex(body, mac);
            if (body.size() > GatewayMaximumBodySize)
            {
                return {};
            }
            return {body.begin(), body.end()};
        }

        struct DecodedRequest
        {
            AreaControlPhase phase{};
            HandoffCommand command;
            uint64_t timestamp = 0;
            uint64_t nonce = 0;
            std::string_view signedBody;
            std::vector<uint8_t> mac;

            ~DecodedRequest() { Spark::SecureClear(mac); }
        };

        bool ParseUnsigned(std::string_view text, uint64_t& value)
        {
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            return error == std::errc{} && end == text.data() + text.size();
        }

        bool DecodeRequest(const std::vector<uint8_t>& payload, DecodedRequest& request)
        {
            Spark::SecureClear(request.mac);
            request.signedBody = {};
            if (payload.empty() || payload.size() > GatewayMaximumBodySize)
            {
                return false;
            }
            const std::string_view text(reinterpret_cast<const char*>(payload.data()), payload.size());
            std::vector<std::string_view> fields;
            size_t begin = 0;
            while (begin <= text.size())
            {
                const size_t end = text.find('\n', begin);
                fields.emplace_back(text.data() + begin, (end == std::string::npos ? text.size() : end) - begin);
                if (end == std::string::npos)
                {
                    break;
                }
                begin = end + 1;
            }
            if (fields.size() != 10 || fields[0] != std::to_string(GatewayProtocolMajor))
            {
                return false;
            }
            uint64_t minor = 0, timestamp = 0, nonce = 0, phase = 0, epoch = 0, source = 0, target = 0;
            if (!ParseUnsigned(fields[1], minor) || minor > GatewayProtocolMinor ||
                !ParseUnsigned(fields[2], timestamp) || !ParseUnsigned(fields[3], nonce) ||
                !ParseUnsigned(fields[4], phase) || phase < 1 ||
                phase > static_cast<uint64_t>(AreaControlPhase::Probe) || !ParseUnsigned(fields[5], epoch) ||
                !ParseUnsigned(fields[6], source) || source > std::numeric_limits<Net::AreaID>::max() ||
                !ParseUnsigned(fields[7], target) || target > std::numeric_limits<Net::AreaID>::max() ||
                fields[8].empty() || fields[8].size() > 128 || !DecodeHex(fields[9], request.mac))
            {
                return false;
            }
            request.phase = static_cast<AreaControlPhase>(phase);
            request.command = {std::string(fields[8]), epoch, static_cast<Net::AreaID>(source),
                               static_cast<Net::AreaID>(target)};
            request.timestamp = timestamp;
            request.nonce = nonce;
            const size_t macDelimiter = text.rfind('\n');
            request.signedBody = text.substr(0, macDelimiter);
            return true;
        }
    } // namespace

    std::string_view AreaControlAuditReasonName(AreaControlAuditReason reason)
    {
        switch (reason)
        {
        case AreaControlAuditReason::Accepted:
            return "accepted";
        case AreaControlAuditReason::Incomplete:
            return "incomplete";
        case AreaControlAuditReason::PeerMismatch:
            return "peer_mismatch";
        case AreaControlAuditReason::Oversize:
            return "oversize";
        case AreaControlAuditReason::WrongService:
            return "wrong_service";
        case AreaControlAuditReason::DecodeFailed:
            return "decode_failed";
        case AreaControlAuditReason::PhaseMismatch:
            return "phase_mismatch";
        case AreaControlAuditReason::TimestampWindow:
            return "timestamp_window";
        case AreaControlAuditReason::MacInvalid:
            return "mac_invalid";
        case AreaControlAuditReason::Replay:
            return "replay";
        case AreaControlAuditReason::LedgerFull:
            return "ledger_full";
        case AreaControlAuditReason::Count:
            break;
        }
        return "unknown";
    }

    LocalAreaControlPlane::LocalAreaControlPlane(const std::filesystem::path& keyFile)
    {
        (void)LoadPrivateGatewayKey(keyFile, m_key, m_error);
        if (!SeedNonce(m_nonce))
        {
            Spark::SecureClear(m_key);
            m_error = "Operating-system secure random source is unavailable";
        }
    }

    LocalAreaControlPlane::LocalAreaControlPlane(std::vector<uint8_t> key) : m_key(std::move(key))
    {
        if (m_key.size() < 32)
        {
            Spark::SecureClear(m_key);
        }
        if (!SeedNonce(m_nonce))
        {
            Spark::SecureClear(m_key);
        }
    }

    LocalAreaControlPlane::~LocalAreaControlPlane()
    {
        Spark::SecureClear(m_key);
    }

    bool LocalAreaControlPlane::IsReady() const
    {
        std::vector<Net::AreaID> ids;
        {
            std::lock_guard lock(m_mutex);
            if (m_key.size() < 32 || m_endpoints.empty())
            {
                return false;
            }
            ids.reserve(m_endpoints.size());
            for (const auto& [id, endpoint] : m_endpoints)
            {
                (void)endpoint;
                ids.push_back(id);
            }
        }
        return std::ranges::all_of(ids, [this](Net::AreaID id) { return IsEndpointReady(id); });
    }

    bool LocalAreaControlPlane::IsEndpointReady(Net::AreaID id) const
    {
        std::string endpoint;
        {
            std::lock_guard lock(m_mutex);
            const auto found = m_endpoints.find(id);
            if (m_key.size() < 32 || found == m_endpoints.end() || found->second.empty())
            {
                return false;
            }
            endpoint = found->second;
        }
        const HandoffCommand probe{"spark-readiness", 0, id, id};
        const auto result = SendToEndpoint(endpoint, AreaControlPhase::Probe, probe);
        return result == HandoffOperationResult::Applied || result == HandoffOperationResult::Duplicate;
    }

    HandoffOperationResult LocalAreaControlPlane::Prepare(const HandoffCommand& command)
    {
        return Send(AreaControlPhase::Prepare, command);
    }
    HandoffOperationResult LocalAreaControlPlane::Transfer(const HandoffCommand& command)
    {
        return Send(AreaControlPhase::Transfer, command);
    }
    HandoffOperationResult LocalAreaControlPlane::Commit(const HandoffCommand& command)
    {
        return Send(AreaControlPhase::Commit, command);
    }
    HandoffOperationResult LocalAreaControlPlane::Acknowledge(const HandoffCommand& command)
    {
        return Send(AreaControlPhase::Acknowledge, command);
    }
    HandoffOperationResult LocalAreaControlPlane::Abort(const HandoffCommand& command)
    {
        return Send(AreaControlPhase::Abort, command);
    }

    void LocalAreaControlPlane::RegisterEndpoint(Net::AreaID id, const AreaEndpoint& endpoint)
    {
        std::lock_guard lock(m_mutex);
        if (endpoint.host == "127.0.0.1")
        {
            m_endpoints[id] = EndpointFor(endpoint);
        }
        else
        {
            m_endpoints[id].clear();
        }
    }

    HandoffOperationResult LocalAreaControlPlane::Send(AreaControlPhase phase, const HandoffCommand& command)
    {
        std::vector<std::string> endpoints;
        {
            std::lock_guard lock(m_mutex);
            const auto source = m_endpoints.find(command.sourceArea);
            const auto target = m_endpoints.find(command.targetArea);
            if (source == m_endpoints.end() || target == m_endpoints.end())
            {
                return HandoffOperationResult::Unavailable;
            }
            endpoints.push_back(source->second);
            if (target->second != source->second)
            {
                endpoints.push_back(target->second);
            }
        }
        bool anyApplied = false;
        for (const std::string& endpoint : endpoints)
        {
            const auto result = SendToEndpoint(endpoint, phase, command);
            if (result == HandoffOperationResult::Rejected || result == HandoffOperationResult::Unavailable)
            {
                return result;
            }
            anyApplied |= result == HandoffOperationResult::Applied;
        }
        return anyApplied ? HandoffOperationResult::Applied : HandoffOperationResult::Duplicate;
    }

    HandoffOperationResult LocalAreaControlPlane::SendToEndpoint(std::string_view endpoint, AreaControlPhase phase,
                                                                 const HandoffCommand& command) const
    {
        const uint64_t nonce = m_nonce.fetch_add(1, std::memory_order_relaxed);
        auto payload = EncodeRequest(m_key, phase, command, NowMilliseconds(), nonce);
        const auto clearPayload = Spark::MakeScopeExit([&] { Spark::SecureClear(payload); });
        if (payload.empty())
        {
            return HandoffOperationResult::Rejected;
        }
        Daemon::DaemonClient client;
        if (!client.Connect(NormalizeLocalEndpoint(std::string(endpoint))))
        {
            return HandoffOperationResult::Unavailable;
        }
        auto response = client.Request(Daemon::ServiceId::Orchestration, static_cast<uint16_t>(phase), payload);
        if (!response || response->messageType != static_cast<uint16_t>(phase) + ResponseFlag ||
            response->payload.size() != 1 ||
            response->payload[0] > static_cast<uint8_t>(HandoffOperationResult::Unavailable))
        {
            return HandoffOperationResult::Unavailable;
        }
        return static_cast<HandoffOperationResult>(response->payload[0]);
    }

    LocalAreaControlService::LocalAreaControlService(std::string endpoint, std::filesystem::path keyFile,
                                                     std::filesystem::path epochStateFile)
        : m_endpoint(std::move(endpoint)), m_keyFile(std::move(keyFile)), m_epochStateFile(std::move(epochStateFile))
    {
    }

    LocalAreaControlService::LocalAreaControlService(std::string endpoint, std::vector<uint8_t> key,
                                                     std::filesystem::path epochStateFile)
        : m_endpoint(std::move(endpoint)), m_epochStateFile(std::move(epochStateFile)), m_key(std::move(key))
    {
        if (m_key.size() < 32)
        {
            Spark::SecureClear(m_key);
        }
    }

    LocalAreaControlService::~LocalAreaControlService()
    {
        Stop();
        Spark::SecureClear(m_key);
    }

    bool LocalAreaControlService::Start()
    {
        SetError({});
        if (m_thread.joinable())
        {
            SetError("Gateway area-control service is already running");
            return false;
        }
        if (m_key.empty())
        {
            std::string keyError;
            if (!LoadPrivateGatewayKey(m_keyFile, m_key, keyError))
            {
                SetError("Cannot load gateway area-control key '" + m_keyFile.string() + "': " + keyError);
                return false;
            }
        }
        if (m_key.size() < 32)
        {
            SetError("Gateway area-control key must contain at least 32 bytes");
            return false;
        }
        if (!LoadState())
        {
            SetError("Cannot load gateway area-control epoch state '" + m_epochStateFile.string() +
                     "': corrupt or unreadable");
            return false;
        }
        m_stop.store(false, std::memory_order_release);
        m_ready.store(false, std::memory_order_release);
        m_startupComplete.store(false, std::memory_order_release);
        try
        {
            m_thread = std::thread(&LocalAreaControlService::Run, this);
        }
        catch (const std::system_error& error)
        {
            SetError(std::string("Cannot create gateway area-control worker thread: ") + error.what());
            m_startupComplete.store(true, std::memory_order_release);
            return false;
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!m_startupComplete.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        if (IsReady())
        {
            return true;
        }
        if (!m_startupComplete.load(std::memory_order_acquire))
        {
            SetError("Gateway area-control listener startup timed out after 5 seconds");
        }
        Stop();
        return false;
    }

    std::string LocalAreaControlService::GetLastError() const
    {
        std::lock_guard lock(m_errorMutex);
        return m_error;
    }

    void LocalAreaControlService::SetError(std::string error)
    {
        std::lock_guard lock(m_errorMutex);
        m_error = std::move(error);
    }

    void LocalAreaControlService::Stop()
    {
        m_stop.store(true, std::memory_order_release);
#ifdef _WIN32
        const std::wstring pipe = Daemon::NormalizePipeName(NormalizeLocalEndpoint(m_endpoint));
        HANDLE wake = CreateFileW(pipe.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (wake != INVALID_HANDLE_VALUE)
            CloseHandle(wake);
#endif
        if (m_thread.joinable())
        {
            m_thread.join();
        }
        m_ready.store(false, std::memory_order_release);
    }

    void LocalAreaControlService::Run()
    {
#ifdef _WIN32
        const std::wstring pipeName = Daemon::NormalizePipeName(NormalizeLocalEndpoint(m_endpoint));
        if (pipeName.empty())
        {
            SetError("Gateway area-control endpoint is not valid UTF-8: '" + m_endpoint + "'");
            m_startupComplete.store(true, std::memory_order_release);
            return;
        }
        OwnerOnlySecurity security;
        if (!security.IsValid())
        {
            SetError("Cannot construct the gateway area-control owner-only pipe DACL");
            m_startupComplete.store(true, std::memory_order_release);
            return;
        }
        HANDLE pipe = CreateNamedPipeW(pipeName.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                       PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_NOWAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                       1, 5120, 5120, 1000, security.Attributes());
        if (pipe == INVALID_HANDLE_VALUE)
        {
            const DWORD error = ::GetLastError();
            const std::error_code systemError(static_cast<int>(error), std::system_category());
            SetError("Cannot create gateway area-control named pipe '" + m_endpoint + "': " + systemError.message() +
                     " (Windows error " + std::to_string(error) + ")");
            m_ready.store(false, std::memory_order_release);
            m_startupComplete.store(true, std::memory_order_release);
            return;
        }
        m_ready.store(true, std::memory_order_release);
        m_startupComplete.store(true, std::memory_order_release);
        while (!m_stop.load(std::memory_order_acquire))
        {
            const bool connectedCall = ConnectNamedPipe(pipe, nullptr) != 0;
            const DWORD connectError = connectedCall ? ERROR_SUCCESS : ::GetLastError();
            const bool connected = connectedCall || connectError == ERROR_PIPE_CONNECTED;
            if (!connected)
            {
                if (connectError == ERROR_NO_DATA)
                {
                    DisconnectNamedPipe(pipe);
                    continue;
                }
                if (connectError == ERROR_PIPE_LISTENING)
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                continue;
            }
            if (!m_stop.load(std::memory_order_acquire))
            {
                bool responseSent = false;
                Daemon::FrameHeader header{};
                std::vector<uint8_t> payload;
                const auto clearPayload = Spark::MakeScopeExit([&] { Spark::SecureClear(payload); });
                HandoffOperationResult result = HandoffOperationResult::Rejected;
                const bool trusted = SameUserPeer(pipe);
                const bool received = trusted && ReceiveFrameUntil(pipe, header, payload, m_stop);
                if (!trusted)
                    RecordAudit(AreaControlAuditReason::PeerMismatch, 0, 0, {}, result);
                else if (!received)
                    RecordAudit(AreaControlAuditReason::Incomplete, 0, 0, {}, result);
                else
                    result = HandleFrame(header.serviceId, header.messageType, payload);
                if (received)
                {
                    const std::vector<uint8_t> response{static_cast<uint8_t>(result)};
                    responseSent = SendFrameUntil(pipe, Daemon::ServiceId::Orchestration,
                                                  header.messageType + ResponseFlag, response, m_stop);
                }
                // Keep the reply available until the peer closes, with a deadline so an
                // unresponsive client cannot hold service shutdown in FlushFileBuffers.
                if (responseSent)
                    WaitForPeerClose(pipe, m_stop);
            }
            DisconnectNamedPipe(pipe);
        }
        CloseHandle(pipe);
#else
        const std::string endpoint = NormalizeLocalEndpoint(m_endpoint);
        const int listener = CreateLocalListener(endpoint);
        if (listener < 0)
        {
            const int error = errno;
            const std::error_code systemError(error, std::system_category());
            SetError("Cannot create gateway area-control local listener '" + endpoint + "': " + systemError.message() +
                     " (errno " + std::to_string(error) + ")");
            m_ready.store(false, std::memory_order_release);
            m_startupComplete.store(true, std::memory_order_release);
            return;
        }
        m_ready.store(true, std::memory_order_release);
        m_startupComplete.store(true, std::memory_order_release);
        while (!m_stop.load(std::memory_order_acquire))
        {
            pollfd descriptor{listener, POLLIN, 0};
            const int polled = ::poll(&descriptor, 1, 100);
            if (polled <= 0)
            {
                if (polled < 0 && errno != EINTR)
                {
                    break;
                }
                continue;
            }
            const int connection = ::accept(listener, nullptr, nullptr);
            if (connection < 0)
            {
                continue;
            }
            ConfigureAcceptedSocket(connection);
            if (!SameUserPeer(connection))
            {
                RecordAudit(AreaControlAuditReason::PeerMismatch, 0, 0, {}, HandoffOperationResult::Rejected);
                ::close(connection);
                continue;
            }
            Daemon::FrameHeader header{};
            std::vector<uint8_t> payload;
            const auto clearPayload = Spark::MakeScopeExit([&] { Spark::SecureClear(payload); });
            HandoffOperationResult result = HandoffOperationResult::Rejected;
            const bool received = ReceiveFrameUntil(connection, header, payload, m_stop);
            if (received)
            {
                result = HandleFrame(header.serviceId, header.messageType, payload);
            }
            else
            {
                RecordAudit(AreaControlAuditReason::Incomplete, 0, 0, {}, result);
            }
            if (received)
            {
                const std::vector<uint8_t> response{static_cast<uint8_t>(result)};
                (void)SendFrameUntil(connection, Daemon::ServiceId::Orchestration, header.messageType + ResponseFlag,
                                     response, m_stop);
            }
            ::close(connection);
        }
        UnlinkOwnedEndpoint(endpoint, listener);
        ::close(listener);
#endif
        m_ready.store(false, std::memory_order_release);
    }

    uint64_t LocalAreaControlService::GetAuditCount(AreaControlAuditReason reason) const
    {
        const auto index = static_cast<size_t>(reason);
        return index < m_auditCounts.size() ? m_auditCounts[index].load(std::memory_order_acquire) : 0;
    }

    HandoffOperationResult LocalAreaControlService::HandleFrame(uint16_t serviceId, uint16_t messageType,
                                                                const std::vector<uint8_t>& payload)
    {
        constexpr auto rejected = HandoffOperationResult::Rejected;
        constexpr int64_t freshnessWindowMilliseconds = 60000;
        if (payload.size() > GatewayMaximumBodySize)
        {
            RecordAudit(AreaControlAuditReason::Oversize, messageType, 0, {}, rejected);
            return rejected;
        }
        if (serviceId != static_cast<uint16_t>(Daemon::ServiceId::Orchestration))
        {
            RecordAudit(AreaControlAuditReason::WrongService, messageType, 0, {}, rejected);
            return rejected;
        }
        DecodedRequest request;
        if (!DecodeRequest(payload, request))
        {
            RecordAudit(AreaControlAuditReason::DecodeFailed, messageType, 0, {}, rejected);
            return rejected;
        }

        // Until the MAC verifies, phase/epoch/session are attacker-claimed and
        // are recorded only as sanitized, truncated forensic hints.
        const auto phase = static_cast<unsigned int>(request.phase);
        const uint64_t epoch = request.command.epoch;
        const std::string_view sessionId = request.command.sessionId;
        if (request.phase != static_cast<AreaControlPhase>(messageType))
        {
            RecordAudit(AreaControlAuditReason::PhaseMismatch, phase, epoch, sessionId, rejected);
            return rejected;
        }
        const int64_t now = NowMilliseconds();
        if (request.timestamp > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) ||
            !IsGatewayTimestampFresh(static_cast<int64_t>(request.timestamp), now,
                                     std::chrono::milliseconds(freshnessWindowMilliseconds)))
        {
            RecordAudit(AreaControlAuditReason::TimestampWindow, phase, epoch, sessionId, rejected);
            return rejected;
        }
        const auto verifiedTimestamp = static_cast<int64_t>(request.timestamp);
        if (!VerifyGatewayMac(m_key, request.signedBody, request.mac))
        {
            RecordAudit(AreaControlAuditReason::MacInvalid, phase, epoch, sessionId, rejected);
            return rejected;
        }

        AreaControlAuditReason reason = AreaControlAuditReason::Accepted;
        HandoffOperationResult result = rejected;
        {
            std::lock_guard lock(m_mutex);
            std::erase_if(m_seenNonces,
                          [&](const auto& item) { return item.second < now - freshnessWindowMilliseconds; });
            if (m_seenNonces.contains(request.nonce))
            {
                reason = AreaControlAuditReason::Replay;
            }
            else if (m_seenNonces.size() >= GatewayMaximumReplayEntries)
            {
                reason = AreaControlAuditReason::LedgerFull;
            }
            else
            {
                m_seenNonces.emplace(request.nonce, verifiedTimestamp);
                result = Apply(request.command, request.phase);
            }
        }
        RecordAudit(reason, phase, epoch, sessionId, result);
        return result;
    }

    void LocalAreaControlService::RecordAudit(AreaControlAuditReason reason, unsigned int phase, uint64_t epoch,
                                              std::string_view sessionId, HandoffOperationResult outcome)
    {
        const auto index = static_cast<size_t>(reason);
        if (index < m_auditCounts.size())
        {
            m_auditCounts[index].fetch_add(1, std::memory_order_acq_rel);
        }

        // The record never carries the key, MAC, nonce, timestamp or signed
        // body. The session identifier is reduced to a short printable prefix
        // so a hostile frame cannot inject log lines or bloat the log.
        constexpr size_t sessionPrefixLength = 16;
        std::string session;
        for (const char character : sessionId.substr(0, sessionPrefixLength))
        {
            const bool printable = std::isalnum(static_cast<unsigned char>(character)) || character == '-' ||
                                   character == '_' || character == '.';
            session.push_back(printable ? character : '?');
        }
        if (sessionId.size() > sessionPrefixLength)
        {
            session.push_back('~');
        }
        if (session.empty())
        {
            session = "-";
        }

        static constexpr const char* OutcomeNames[] = {"applied", "duplicate", "rejected", "unavailable"};
        const auto outcomeIndex = static_cast<size_t>(outcome);
        const char* outcomeName = outcomeIndex < std::size(OutcomeNames) ? OutcomeNames[outcomeIndex] : "unknown";
        const std::string reasonName(AreaControlAuditReasonName(reason));
        const auto epochValue = static_cast<unsigned long long>(epoch);
        if (reason != AreaControlAuditReason::Accepted)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Network,
                           "GatewayAreaControl: reason=%s phase=%u epoch=%llu session=%s outcome=%s",
                           reasonName.c_str(), phase, epochValue, session.c_str(), outcomeName);
        }
        else if (phase == static_cast<unsigned int>(AreaControlPhase::Probe))
        {
            // Readiness probes run on every health poll; keep them out of release logs.
            SPARK_LOG_DEBUG(Spark::LogCategory::Network,
                            "GatewayAreaControl: reason=%s phase=%u epoch=%llu session=%s outcome=%s",
                            reasonName.c_str(), phase, epochValue, session.c_str(), outcomeName);
        }
        else
        {
            SPARK_LOG_INFO(Spark::LogCategory::Network,
                           "GatewayAreaControl: reason=%s phase=%u epoch=%llu session=%s outcome=%s",
                           reasonName.c_str(), phase, epochValue, session.c_str(), outcomeName);
        }
    }

    HandoffOperationResult LocalAreaControlService::Apply(const HandoffCommand& command, AreaControlPhase phase)
    {
        if (phase == AreaControlPhase::Probe)
        {
            // Services without a gameplay dispatcher retain their existing generic control-plane contract.
            // SparkServer attaches its dispatcher for participating modules; it then requires a live participant.
            return m_dispatcher == nullptr || m_dispatcher->IsReady() ? HandoffOperationResult::Applied
                                                                      : HandoffOperationResult::Unavailable;
        }

        if (command.sessionId.empty() || command.sessionId.size() > kMaxAreaControlSessionIdBytes ||
            command.sessionId.find_first_of(std::string_view("\0\r\n", 3)) != std::string::npos ||
            command.sourceArea == Net::INVALID_AREA || command.targetArea == Net::INVALID_AREA ||
            command.sourceArea == command.targetArea)
        {
            return HandoffOperationResult::Rejected;
        }

        auto existing = m_sessions.find(command.sessionId);
        if (existing == m_sessions.end() && (phase != AreaControlPhase::Prepare || command.epoch == 0))
        {
            return HandoffOperationResult::Rejected;
        }
        if (existing == m_sessions.end() && m_sessions.size() >= kMaxAreaControlSessions)
        {
            const bool hasEvictableResolved = std::any_of(m_sessions.begin(), m_sessions.end(), [](const auto& entry)
                                                          { return IsResolvedAreaControlPhase(entry.second.phase); });
            if (!hasEvictableResolved)
            {
                return HandoffOperationResult::Unavailable;
            }
        }
        if (existing != m_sessions.end())
        {
            const SessionFence& current = existing->second;
            if (command.epoch == current.epoch &&
                (current.sourceArea != command.sourceArea || current.targetArea != command.targetArea))
            {
                return HandoffOperationResult::Rejected;
            }
            if (command.epoch < current.epoch)
            {
                return HandoffOperationResult::Rejected;
            }
            if (command.epoch > current.epoch && !CanBeginAreaControlEpoch(current, command.epoch, phase))
            {
                return HandoffOperationResult::Rejected;
            }
            if (command.epoch == current.epoch && phase != current.phase)
            {
                const bool sequential =
                    (current.phase == AreaControlPhase::Prepare && phase == AreaControlPhase::Transfer) ||
                    (current.phase == AreaControlPhase::Transfer && phase == AreaControlPhase::Commit) ||
                    (current.phase == AreaControlPhase::Commit && phase == AreaControlPhase::Acknowledge);
                const bool abort = phase == AreaControlPhase::Abort && current.phase != AreaControlPhase::Commit &&
                                   current.phase != AreaControlPhase::Acknowledge;
                if (!sequential && !abort)
                {
                    return HandoffOperationResult::Rejected;
                }
            }
        }

        if (m_dispatcher != nullptr)
        {
            Spark::Net::HandoffRequest request;
            request.sessionId = command.sessionId;
            request.epoch = command.epoch;
            request.sourceArea = command.sourceArea;
            request.targetArea = command.targetArea;
            const auto phaseValue = static_cast<unsigned int>(phase);
            if (phaseValue <= static_cast<unsigned int>(AreaControlPhase::Abort))
            {
                const auto enginePhase = static_cast<Spark::Net::HandoffPhase>(phaseValue);
                const auto dispatched = m_dispatcher->Submit(enginePhase, request);
                if (dispatched == Spark::Net::HandoffResult::Unavailable ||
                    dispatched == Spark::Net::HandoffResult::Rejected)
                {
                    return dispatched == Spark::Net::HandoffResult::Rejected ? HandoffOperationResult::Rejected
                                                                             : HandoffOperationResult::Unavailable;
                }
            }
        }

        auto found = m_sessions.find(command.sessionId);
        if (found == m_sessions.end())
        {
            if (phase != AreaControlPhase::Prepare || command.epoch == 0)
            {
                return HandoffOperationResult::Rejected;
            }
            std::optional<std::pair<std::string, SessionFence>> evicted;
            while (m_sessions.size() >= kMaxAreaControlSessions)
            {
                evicted = EvictOldestResolvedAreaControlSession(m_sessions);
                if (!evicted)
                {
                    return HandoffOperationResult::Unavailable;
                }
            }
            m_sessions.emplace(command.sessionId,
                               SessionFence{command.epoch, phase, command.sourceArea, command.targetArea});
            if (!SaveState())
            {
                m_sessions.erase(command.sessionId);
                if (evicted)
                {
                    m_sessions.emplace(std::move(evicted->first), evicted->second);
                }
                return HandoffOperationResult::Unavailable;
            }
            return HandoffOperationResult::Applied;
        }
        SessionFence& fence = found->second;
        if (command.epoch < fence.epoch)
        {
            return HandoffOperationResult::Rejected;
        }
        if (command.epoch == fence.epoch && phase == fence.phase)
        {
            return HandoffOperationResult::Duplicate;
        }
        if (command.epoch > fence.epoch)
        {
            if (!CanBeginAreaControlEpoch(fence, command.epoch, phase))
            {
                return HandoffOperationResult::Rejected;
            }
            const SessionFence previous = fence;
            fence = {command.epoch, phase, command.sourceArea, command.targetArea};
            if (!SaveState())
            {
                fence = previous;
                return HandoffOperationResult::Unavailable;
            }
            return HandoffOperationResult::Applied;
        }
        const bool sequential = (fence.phase == AreaControlPhase::Prepare && phase == AreaControlPhase::Transfer) ||
                                (fence.phase == AreaControlPhase::Transfer && phase == AreaControlPhase::Commit) ||
                                (fence.phase == AreaControlPhase::Commit && phase == AreaControlPhase::Acknowledge);
        const bool abort = phase == AreaControlPhase::Abort && fence.phase != AreaControlPhase::Commit &&
                           fence.phase != AreaControlPhase::Acknowledge;
        if (!sequential && !abort)
        {
            return HandoffOperationResult::Rejected;
        }
        const SessionFence previous = fence;
        fence.phase = phase;
        if (!SaveState())
        {
            fence = previous;
            return HandoffOperationResult::Unavailable;
        }
        return HandoffOperationResult::Applied;
    }

    bool LocalAreaControlService::LoadState()
    {
        std::string contents;
#ifdef _WIN32
        HANDLE file = ::CreateFileW(m_epochStateFile.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            const DWORD error = ::GetLastError();
            if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
                return false;
            m_sessions.clear();
            return true;
        }
        const auto closeFile = Spark::MakeScopeExit([file] { ::CloseHandle(file); });
        BY_HANDLE_FILE_INFORMATION metadata{};
        if (!::GetFileInformationByHandle(file, &metadata) ||
            (metadata.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0 ||
            metadata.nNumberOfLinks != 1 || ::GetFileType(file) != FILE_TYPE_DISK || metadata.nFileSizeHigh != 0 ||
            metadata.nFileSizeLow > kMaxAreaControlStateBytes)
            return false;
        contents.resize(static_cast<size_t>(metadata.nFileSizeLow));
        size_t offset = 0;
        while (offset < contents.size())
        {
            DWORD count = 0;
            if (!::ReadFile(file, contents.data() + offset, static_cast<DWORD>(contents.size() - offset), &count,
                            nullptr) ||
                count == 0)
                return false;
            offset += count;
        }
        char extra = 0;
        DWORD extraCount = 0;
        if (!::ReadFile(file, &extra, 1, &extraCount, nullptr) || extraCount != 0)
            return false;
#else
        const int file = ::open(m_epochStateFile.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
        if (file < 0)
        {
            if (errno != ENOENT)
            {
                return false;
            }
            m_sessions.clear();
            return true;
        }
        const auto closeFile = Spark::MakeScopeExit([file] { ::close(file); });
        struct stat metadata
        {
        };
        if (::fstat(file, &metadata) != 0 || !S_ISREG(metadata.st_mode) || metadata.st_nlink != 1 ||
            metadata.st_size < 0 || static_cast<uint64_t>(metadata.st_size) > kMaxAreaControlStateBytes)
        {
            return false;
        }
        contents.resize(static_cast<size_t>(metadata.st_size));
        size_t offset = 0;
        while (offset < contents.size())
        {
            const ssize_t count = ::read(file, contents.data() + offset, contents.size() - offset);
            if (count < 0 && errno == EINTR)
            {
                continue;
            }
            if (count <= 0)
            {
                return false;
            }
            offset += static_cast<size_t>(count);
        }
        char extra = 0;
        ssize_t count = 0;
        do
        {
            count = ::read(file, &extra, 1);
        } while (count < 0 && errno == EINTR);
        if (count != 0)
        {
            return false;
        }
#endif
        return ParseAreaControlState(contents, m_sessions);
    }

    bool LocalAreaControlService::SaveState() const
    {
        return AtomicWriteText(m_epochStateFile, SerializeAreaControlState(m_sessions));
    }

    namespace
    {
        constexpr uint16_t IngressRequest = 0x40;
        constexpr uint16_t IngressResponse = 0x140;

        class ReadOnlyAdmissionBuffer final : public std::streambuf
        {
          public:
            explicit ReadOnlyAdmissionBuffer(std::span<const uint8_t> payload)
            {
                auto* first = reinterpret_cast<char*>(const_cast<uint8_t*>(payload.data()));
                setg(first, first, first + payload.size());
            }
        };

        bool AppendAdmissionText(std::vector<uint8_t>& payload, std::string_view text)
        {
            if (payload.size() > GatewayMaximumBodySize || text.size() > GatewayMaximumBodySize - payload.size())
            {
                return false;
            }
            if (text.empty())
            {
                return true;
            }
            const auto* first = reinterpret_cast<const uint8_t*>(text.data());
            payload.insert(payload.end(), first, first + text.size());
            return true;
        }

        template <typename Value> bool AppendAdmissionValue(std::vector<uint8_t>& payload, Value value)
        {
            char encoded[64]{};
            const auto [end, error] = std::to_chars(std::begin(encoded), std::end(encoded), value);
            return error == std::errc{} && AppendAdmissionText(payload, {encoded, static_cast<size_t>(end - encoded)});
        }

        bool AppendQuotedAdmissionText(std::vector<uint8_t>& payload, std::string_view text)
        {
            if (!AppendAdmissionText(payload, "\""))
            {
                return false;
            }
            for (const char& character : text)
            {
                if ((character == '\\' || character == '"') && !AppendAdmissionText(payload, "\\"))
                {
                    return false;
                }
                if (!AppendAdmissionText(payload, {&character, 1}))
                {
                    return false;
                }
            }
            return AppendAdmissionText(payload, "\"");
        }

        std::vector<uint8_t> EncodeAdmission(const AdmissionRequest& request)
        {
            if (request.credential.size() > GatewayMaximumCredentialSize)
            {
                return {};
            }
            std::vector<uint8_t> payload;
            payload.reserve(GatewayMaximumBodySize);
            bool complete = false;
            const auto clearOnFailure = Spark::MakeScopeExit(
                [&]
                {
                    if (!complete)
                    {
                        Spark::SecureClear(payload);
                    }
                });
            if (!AppendAdmissionValue(payload, GatewayProtocolMajor) || !AppendAdmissionText(payload, " ") ||
                !AppendAdmissionValue(payload, GatewayProtocolMinor) || !AppendAdmissionText(payload, " ") ||
                !AppendAdmissionValue(payload, request.clientId) || !AppendAdmissionText(payload, " ") ||
                !AppendAdmissionValue(payload, request.spawnPosition.x) || !AppendAdmissionText(payload, " ") ||
                !AppendAdmissionValue(payload, request.spawnPosition.y) || !AppendAdmissionText(payload, " ") ||
                !AppendAdmissionValue(payload, request.spawnPosition.z) || !AppendAdmissionText(payload, " ") ||
                !AppendQuotedAdmissionText(payload, request.sessionId) || !AppendAdmissionText(payload, " ") ||
                !AppendQuotedAdmissionText(payload, request.playerName) || !AppendAdmissionText(payload, " ") ||
                !AppendQuotedAdmissionText(payload, request.credential))
            {
                return {};
            }
            complete = true;
            return payload;
        }

        bool DecodeAdmission(const std::vector<uint8_t>& payload, AdmissionRequest& request)
        {
            Spark::SecureClear(request.credential);
            bool complete = false;
            const auto clearCredentialOnFailure = Spark::MakeScopeExit(
                [&]
                {
                    if (!complete)
                    {
                        Spark::SecureClear(request.credential);
                    }
                });
            request.credential.reserve(GatewayMaximumCredentialSize);
            if (payload.empty() || payload.size() > GatewayMaximumBodySize)
            {
                return false;
            }
            ReadOnlyAdmissionBuffer buffer(payload);
            std::istream input(&buffer);
            input.imbue(std::locale::classic());
            uint16_t major = 0, minor = 0;
            if (!(input >> major >> minor >> request.clientId >> request.spawnPosition.x >> request.spawnPosition.y >>
                  request.spawnPosition.z >> std::quoted(request.sessionId) >> std::quoted(request.playerName) >>
                  std::quoted(request.credential)) ||
                major != GatewayProtocolMajor || minor > GatewayProtocolMinor ||
                request.credential.size() > GatewayMaximumCredentialSize)
            {
                return false;
            }
            input >> std::ws;
            complete = input.eof();
            return complete;
        }

        std::vector<uint8_t> EncodeRoute(const RouteResult& result)
        {
            std::ostringstream output;
            output.imbue(std::locale::classic());
            output << (result.accepted ? 1 : 0) << ' ' << static_cast<unsigned int>(result.failure) << ' '
                   << result.port << ' ' << std::quoted(result.host) << ' ' << std::quoted(result.reason) << ' '
                   << result.session.authoritativeArea;
            const std::string text = output.str();
            return {text.begin(), text.end()};
        }

        bool DecodeRoute(const std::vector<uint8_t>& payload, RouteResult& result)
        {
            if (payload.empty() || payload.size() > GatewayMaximumBodySize)
            {
                return false;
            }
            std::istringstream input(std::string(payload.begin(), payload.end()));
            input.imbue(std::locale::classic());
            unsigned int accepted = 0, failure = 0;
            if (!(input >> accepted >> failure >> result.port >> std::quoted(result.host) >>
                  std::quoted(result.reason) >> result.session.authoritativeArea) ||
                accepted > 1 || failure > static_cast<unsigned int>(RouteFailure::NoAreaAvailable))
            {
                return false;
            }
            input >> std::ws;
            if (!input.eof() || (accepted != 0 &&
                                 (failure != static_cast<unsigned int>(RouteFailure::None) || result.port == 0 ||
                                  result.host != "127.0.0.1" || result.session.authoritativeArea == Net::INVALID_AREA)))
            {
                return false;
            }
            result.accepted = accepted != 0;
            result.failure = static_cast<RouteFailure>(failure);
            return true;
        }
    } // namespace

    RouteResult LocalGatewayIngressClient::Admit(const AdmissionRequest& request) const
    {
        RouteResult result;
        auto payload = EncodeAdmission(request);
        const auto clearPayload = Spark::MakeScopeExit([&] { Spark::SecureClear(payload); });
        if (payload.empty())
        {
            result.failure = RouteFailure::InvalidRequest;
            result.reason = "Admission exceeds local ingress frame bounds";
            return result;
        }
        Daemon::DaemonClient client;
        if (auto connected = client.Connect(NormalizeLocalEndpoint(m_endpoint)); !connected)
        {
            result.failure = RouteFailure::NotReady;
            result.reason = "Local gateway ingress is unavailable";
            return result;
        }
        auto response = client.Request(Daemon::ServiceId::Orchestration, IngressRequest, payload);
        if (!response || response->messageType != IngressResponse || !DecodeRoute(response->payload, result))
        {
            result.accepted = false;
            result.failure = RouteFailure::NotReady;
            result.reason = "Malformed local gateway ingress response";
        }
        return result;
    }

    LocalGatewayIngressService::LocalGatewayIngressService(std::string endpoint, GatewayCoordinator& coordinator)
        : m_endpoint(std::move(endpoint)), m_coordinator(&coordinator)
    {
    }

    LocalGatewayIngressService::~LocalGatewayIngressService()
    {
        Stop();
    }

    bool LocalGatewayIngressService::Start()
    {
        if (m_thread.joinable() || m_endpoint.empty() || !m_coordinator)
        {
            return false;
        }
        m_stop.store(false, std::memory_order_release);
        m_thread = std::thread(&LocalGatewayIngressService::Run, this);
        for (int attempt = 0; attempt < 100 && !IsReady(); ++attempt)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        if (IsReady())
        {
            return true;
        }
        Stop();
        return false;
    }

    void LocalGatewayIngressService::Stop()
    {
        m_stop.store(true, std::memory_order_release);
#ifdef _WIN32
        const std::wstring pipe = Daemon::NormalizePipeName(NormalizeLocalEndpoint(m_endpoint));
        HANDLE wake = CreateFileW(pipe.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (wake != INVALID_HANDLE_VALUE)
            CloseHandle(wake);
#endif
        if (m_thread.joinable())
        {
            m_thread.join();
        }
        m_ready.store(false, std::memory_order_release);
    }

    void LocalGatewayIngressService::Run()
    {
#ifdef _WIN32
        const std::wstring pipeName = Daemon::NormalizePipeName(NormalizeLocalEndpoint(m_endpoint));
        OwnerOnlySecurity security;
        if (pipeName.empty() || !security.IsValid())
            return;
        HANDLE pipe = CreateNamedPipeW(pipeName.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                       PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_NOWAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                       1, 5120, 5120, 1000, security.Attributes());
        if (pipe == INVALID_HANDLE_VALUE)
        {
            m_ready.store(false, std::memory_order_release);
            return;
        }
        m_ready.store(true, std::memory_order_release);
        while (!m_stop.load(std::memory_order_acquire))
        {
            const bool connectedCall = ConnectNamedPipe(pipe, nullptr) != 0;
            const DWORD connectError = connectedCall ? ERROR_SUCCESS : GetLastError();
            const bool connected = connectedCall || connectError == ERROR_PIPE_CONNECTED;
            if (!connected)
            {
                if (connectError == ERROR_NO_DATA)
                    DisconnectNamedPipe(pipe);
                if (connectError == ERROR_PIPE_LISTENING || connectError == ERROR_NO_DATA)
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                continue;
            }
            if (!m_stop.load(std::memory_order_acquire))
            {
                bool responseSent = false;
                Daemon::FrameHeader header{};
                std::vector<uint8_t> payload;
                const auto clearPayload = Spark::MakeScopeExit([&] { Spark::SecureClear(payload); });
                RouteResult route;
                const bool trusted = SameUserPeer(pipe);
                const bool received = trusted && ReceiveFrameUntil(pipe, header, payload, m_stop);
                if (received && header.serviceId == static_cast<uint16_t>(Daemon::ServiceId::Orchestration) &&
                    header.messageType == IngressRequest)
                {
                    AdmissionRequest request;
                    const auto clearCredential = Spark::MakeScopeExit([&] { Spark::SecureClear(request.credential); });
                    if (DecodeAdmission(payload, request))
                        route = m_coordinator->Admit(request);
                    else
                    {
                        route.failure = RouteFailure::InvalidRequest;
                        route.reason = "Malformed local ingress request";
                    }
                }
                else
                {
                    route.failure = RouteFailure::InvalidRequest;
                    route.reason = "Invalid local ingress frame";
                }
                if (received)
                    responseSent = SendFrameUntil(pipe, Daemon::ServiceId::Orchestration, IngressResponse,
                                                  EncodeRoute(route), m_stop);
                if (responseSent)
                    WaitForPeerClose(pipe, m_stop);
            }
            DisconnectNamedPipe(pipe);
        }
        CloseHandle(pipe);
#else
        const std::string endpoint = NormalizeLocalEndpoint(m_endpoint);
        const int listener = CreateLocalListener(endpoint);
        if (listener < 0)
        {
            m_ready.store(false, std::memory_order_release);
            return;
        }
        m_ready.store(true, std::memory_order_release);
        while (!m_stop.load(std::memory_order_acquire))
        {
            pollfd descriptor{listener, POLLIN, 0};
            const int polled = ::poll(&descriptor, 1, 100);
            if (polled <= 0)
            {
                if (polled < 0 && errno != EINTR)
                {
                    break;
                }
                continue;
            }
            const int connection = ::accept(listener, nullptr, nullptr);
            if (connection < 0)
            {
                continue;
            }
            ConfigureAcceptedSocket(connection);
            if (!SameUserPeer(connection))
            {
                ::close(connection);
                continue;
            }
            Daemon::FrameHeader header{};
            std::vector<uint8_t> payload;
            const auto clearPayload = Spark::MakeScopeExit([&] { Spark::SecureClear(payload); });
            RouteResult route;
            const bool received = ReceiveFrameUntil(connection, header, payload, m_stop);
            if (received && header.serviceId == static_cast<uint16_t>(Daemon::ServiceId::Orchestration) &&
                header.messageType == IngressRequest)
            {
                AdmissionRequest request;
                const auto clearCredential = Spark::MakeScopeExit([&] { Spark::SecureClear(request.credential); });
                if (DecodeAdmission(payload, request))
                {
                    route = m_coordinator->Admit(request);
                }
                else
                {
                    route.failure = RouteFailure::InvalidRequest;
                    route.reason = "Malformed local ingress request";
                }
            }
            else
            {
                route.failure = RouteFailure::InvalidRequest;
                route.reason = "Invalid local ingress frame";
            }
            if (received)
            {
                (void)SendFrameUntil(connection, Daemon::ServiceId::Orchestration, IngressResponse, EncodeRoute(route),
                                     m_stop);
            }
            ::close(connection);
        }
        UnlinkOwnedEndpoint(endpoint, listener);
        ::close(listener);
#endif
        m_ready.store(false, std::memory_order_release);
    }
} // namespace Spark::Gateway
