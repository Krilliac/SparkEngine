/**
 * @file UDPTransport.h
 * @brief UDP socket transport implementation of ITransport
 * @author Spark Engine Team
 * @date 2025
 *
 * Provides a concrete ITransport backed by platform BSD/Winsock UDP sockets.
 * This is the default transport used by NetworkManager.
 *
 * All networking code is guarded by ENABLE_NETWORKING.
 */

#pragma once
#include "ITransport.h"
#include "NetworkBindPolicy.h"
#include "NetworkWireLimits.h"
#include "../../Utils/LogMacros.h"

#ifdef ENABLE_NETWORKING

// Platform socket headers
#ifdef SPARK_PLATFORM_WINDOWS
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#ifndef SPARK_HAS_CLOSESOCKET_SHIM
#define SPARK_HAS_CLOSESOCKET_SHIM 1
using SOCKET = int;
inline constexpr SOCKET INVALID_SOCKET = -1;
inline constexpr int SOCKET_ERROR = -1;
inline int closesocket(SOCKET s)
{
    return ::close(s);
} // Winsock name -> POSIX close
#endif
#endif // SPARK_PLATFORM_WINDOWS

#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <cstring>
#include <memory>
#include <mutex>

namespace Spark::Net
{

#ifdef SPARK_PLATFORM_WINDOWS
    /// @brief Reference-counted Winsock initializer.
    ///
    /// Windows requires `WSAStartup()` to be called before any socket API.
    /// `NetworkManager::Initialize()` used to be the only call site, which
    /// meant standalone transports (e.g. in unit tests that bypass
    /// NetworkManager) would fail `::socket()` with WSANOTINITIALISED.
    /// This RAII scope keeps a thread-safe counter so any call path that
    /// needs sockets can safely bring Winsock up on demand.
    class WinsockScope
    {
      public:
        WinsockScope()
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            if (s_refCount == 0)
            {
                WSADATA data{};
                const int rc = ::WSAStartup(MAKEWORD(2, 2), &data);
                s_lastError = rc;
                s_initialized = (rc == 0);
            }
            if (s_initialized)
            {
                ++s_refCount;
                m_acquired = true;
            }
        }
        ~WinsockScope()
        {
            if (!m_acquired)
                return;
            std::lock_guard<std::mutex> lock(s_mutex);
            if (s_refCount > 0 && --s_refCount == 0 && s_initialized)
            {
                ::WSACleanup();
                s_initialized = false;
            }
        }
        WinsockScope(const WinsockScope&) = delete;
        WinsockScope& operator=(const WinsockScope&) = delete;

        bool Ok() const { return m_acquired; }

      private:
        bool m_acquired = false;
        inline static std::mutex s_mutex;
        inline static int s_refCount = 0;
        inline static int s_lastError = 0;
        inline static bool s_initialized = false;
    };
#endif

    /// @brief UDP socket-based transport (default transport for NetworkManager).
    ///
    /// Wraps platform-specific BSD/Winsock UDP socket calls behind the
    /// ITransport interface.  Creates a non-blocking socket with enlarged
    /// send/receive buffers suitable for game traffic.
    class UDPTransport final : public ITransport
    {
      public:
        UDPTransport() : m_endpointPolicy(CaptureNetworkEndpointPolicy()) {}
        explicit UDPTransport(NetworkEndpointPolicy endpointPolicy) : m_endpointPolicy(endpointPolicy) {}
        ~UDPTransport() override { Shutdown(); }

        // Non-copyable
        UDPTransport(const UDPTransport&) = delete;
        UDPTransport& operator=(const UDPTransport&) = delete;

        bool Initialize(uint16_t port) override
        {
            if (m_socket != INVALID_SOCKET)
            {
                return true; // Already initialised
            }
            if (!m_endpointPolicy.IsValid())
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Network, "UDPTransport startup rejected: %s",
                                NetworkEndpointPolicyErrorText(m_endpointPolicy.Error()).data());
                return false;
            }

#ifdef SPARK_PLATFORM_WINDOWS
            // Ensure Winsock is up before we touch any socket API. Standalone
            // transports (created outside NetworkManager, e.g. unit tests
            // that build a bare NetworkStack) would otherwise fail socket()
            // with WSANOTINITIALISED.
            if (!m_winsock)
                m_winsock = std::make_unique<WinsockScope>();
            if (!m_winsock->Ok())
            {
                m_winsock.reset();
                return false;
            }
#endif

            m_socket = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (m_socket == INVALID_SOCKET)
            {
                Shutdown();
                return false;
            }

            // Set non-blocking mode
#ifdef SPARK_PLATFORM_WINDOWS
            u_long nonBlocking = 1;
            if (ioctlsocket(m_socket, FIONBIO, &nonBlocking) == SOCKET_ERROR)
            {
                Shutdown();
                return false;
            }
            const BOOL exclusiveAddr = TRUE;
            if (setsockopt(m_socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusiveAddr),
                           sizeof(exclusiveAddr)) == SOCKET_ERROR)
            {
                SPARK_LOG_WARN(Spark::LogCategory::Network, "UDPTransport: failed to set SO_EXCLUSIVEADDRUSE");
            }
#else
            int flags = fcntl(m_socket, F_GETFL, 0);
            if (flags == -1 || fcntl(m_socket, F_SETFL, flags | O_NONBLOCK) == -1)
            {
                Shutdown();
                return false;
            }
#endif // SPARK_PLATFORM_WINDOWS

            // Enlarge OS socket buffers for game traffic (sized in NetworkWireLimits.h)
            const int sendBufSize = static_cast<int>(NETWORK_SOCKET_SEND_BUFFER_SIZE);
            const int recvBufSize = static_cast<int>(NETWORK_SOCKET_RECEIVE_BUFFER_SIZE);
            if (setsockopt(m_socket, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&sendBufSize),
                           sizeof(sendBufSize)) == SOCKET_ERROR)
            {
                SPARK_LOG_WARN(Spark::LogCategory::Network, "UDPTransport: failed to set SO_SNDBUF");
            }
            if (setsockopt(m_socket, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&recvBufSize),
                           sizeof(recvBufSize)) == SOCKET_ERROR)
            {
                SPARK_LOG_WARN(Spark::LogCategory::Network, "UDPTransport: failed to set SO_RCVBUF");
            }

            // Bind to the requested port (0 = OS-assigned ephemeral port)
            sockaddr_in localAddr{};
            localAddr.sin_family = AF_INET;
            localAddr.sin_addr.s_addr = htonl(m_endpointPolicy.BindAddress());
            localAddr.sin_port = htons(port);

            if (::bind(m_socket, reinterpret_cast<const sockaddr*>(&localAddr), sizeof(localAddr)) == SOCKET_ERROR)
            {
                Shutdown();
                return false;
            }

            return true;
        }

        void Shutdown() override
        {
            if (m_socket != INVALID_SOCKET)
            {
#ifdef SPARK_PLATFORM_WINDOWS
                closesocket(m_socket);
#else
                close(m_socket);
#endif
                m_socket = INVALID_SOCKET;
            }
#ifdef SPARK_PLATFORM_WINDOWS
            // Drop Winsock reference; if we were the last user WSACleanup runs.
            m_winsock.reset();
#endif
        }

        bool Send(const uint8_t* data, size_t size, const std::string& address, uint16_t port) override
        {
            if (m_socket == INVALID_SOCKET || data == nullptr || size == 0 || size > static_cast<size_t>(INT_MAX))
            {
                return false;
            }

            sockaddr_in dest{};
            dest.sin_family = AF_INET;
            dest.sin_port = htons(port);

            if (inet_pton(AF_INET, address.c_str(), &dest.sin_addr) != 1)
            {
                return false;
            }
            if (!m_endpointPolicy.AllowsPeerAddress(ntohl(dest.sin_addr.s_addr)))
            {
                return false;
            }

            int sent = sendto(m_socket, reinterpret_cast<const char*>(data), static_cast<int>(size), 0,
                              reinterpret_cast<const sockaddr*>(&dest), sizeof(dest));

            return sent != SOCKET_ERROR;
        }

        int Receive(uint8_t* buffer, size_t bufferSize, std::string& fromAddress, uint16_t& fromPort) override
        {
            if (m_socket == INVALID_SOCKET || buffer == nullptr || bufferSize == 0 ||
                bufferSize > static_cast<size_t>(INT_MAX))
            {
                return -1;
            }

            sockaddr_in senderAddr{};
            socklen_t senderLen = sizeof(senderAddr);

            int received = recvfrom(m_socket, reinterpret_cast<char*>(buffer), static_cast<int>(bufferSize), 0,
                                    reinterpret_cast<sockaddr*>(&senderAddr), &senderLen);

            if (received <= 0)
            {
                return received;
            }
            if (senderAddr.sin_family != AF_INET ||
                !m_endpointPolicy.AllowsPeerAddress(ntohl(senderAddr.sin_addr.s_addr)))
            {
                std::fill_n(buffer, static_cast<size_t>(received), uint8_t{0});
                return 0;
            }

            // Convert sender address to string
            std::array<char, INET_ADDRSTRLEN> addrBuf{};
            inet_ntop(AF_INET, &senderAddr.sin_addr, addrBuf.data(), static_cast<socklen_t>(addrBuf.size()));
            fromAddress = addrBuf.data();
            fromPort = ntohs(senderAddr.sin_port);

            return received;
        }

        bool IsReady() const override { return m_socket != INVALID_SOCKET; }

        std::string GetTransportName() const override { return "UDP"; }

      private:
        const NetworkEndpointPolicy m_endpointPolicy;
        SOCKET m_socket = INVALID_SOCKET;
#ifdef SPARK_PLATFORM_WINDOWS
        std::unique_ptr<WinsockScope> m_winsock;
#endif
    };

} // namespace Spark::Net

#endif // ENABLE_NETWORKING
