/** @file TestWave9AssetDaemonLauncher.cpp @brief Production cooker, local IPC and launcher regressions. */
#include "TestFramework.h"
#include "TestFilesystemLinks.h"
#include "../SparkAssetPipelineCore/include/SparkAssetPipelineCore/AssetCooker.h"
#include "../SparkAssetPipelineCore/include/SparkAssetPipelineCore/CookArguments.h"
#include "../SparkDaemon/src/BoundedWireCodec.h"
#include "../SparkDaemon/src/ControlService.h"
#include "../SparkDaemon/src/DaemonServer.h"
#include "../SparkDaemon/src/ServiceValidation.h"
#include "../SparkLauncher/src/LauncherApp.h"
#include "../SparkLauncher/src/LauncherPaths.h"
#include "../SparkLauncher/src/LauncherProcess.h"
#include "../SparkLauncher/src/LauncherTemplates.h"
#include "Utils/DaemonFraming.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace
{
    namespace fs = std::filesystem;
    namespace Cook = Spark::AssetPipeline;
    namespace IPC = Spark::Daemon;
    namespace Wire = Spark::Daemon::Wire;
    namespace Launcher = SparkLauncher;
    using Bytes = std::vector<uint8_t>;
    using namespace std::chrono_literals;

    struct Fixture
    {
        const fs::path root = fs::canonical(fs::temp_directory_path()) /
                              ("spk9-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        Cook::CookRequest request{root / "src", root / "out", root / "out/meta/cook.json"};

        Fixture()
        {
            if (!fs::create_directory(root))
            {
                throw std::runtime_error("Test directory already exists");
            }
            fs::create_directory(request.sourceRoot);
        }
        ~Fixture()
        {
            std::error_code ignored{};
            fs::remove_all(root, ignored);
        }
        bool Clean() const
        {
            for (const auto& entry : fs::recursive_directory_iterator(root))
            {
                if (entry.path().extension() == ".tmp" || entry.path().filename().string().contains(".spark-stage-"))
                {
                    return false;
                }
            }
            return true;
        }
        auto Template(std::string_view json) const;
    };

    void Write(const fs::path& path, std::string_view bytes)
    {
        std::ofstream file(path, std::ios::binary);
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        file.close();
        ASSERT_TRUE(file.good());
    }

    std::string Read(const fs::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

    auto Fixture::Template(std::string_view json) const
    {
        Write(request.sourceRoot / "template.json", json);
        return Launcher::ReadTemplateEntry(request.sourceRoot);
    }

    Cook::ShaderCookOptions SourceFallback()
    {
        Cook::ShaderCookOptions options{};
        options.strictBytecode = false;
        options.compiler = [](auto, auto, auto, auto, const auto&, auto&, auto&) { return false; };
        return options;
    }
} // namespace

TEST(Wave9AssetDaemonLauncher_PublishesCompleteGeneration)
{
    Fixture f{};
    auto& request = f.request;
    request.options.packSpkArchive = true;
    Write(request.sourceRoot / "a.bin", "first");
    ASSERT_TRUE(Cook::CookAssets(request).Succeeded());
    Write(request.sourceRoot / "a.bin", "second");
    const auto result = Cook::CookAssets(request);
    ASSERT_TRUE(result.Succeeded());
    ASSERT_EQ(result.records.size(), 1u);
    EXPECT_EQ(Read(request.outputRoot / "a.bin"), "second");
    EXPECT_TRUE(Read(request.manifestPath).contains(result.records[0].sha256));
    EXPECT_TRUE(Read(request.outputRoot / "assets.spk").starts_with("SPK1"));
    EXPECT_TRUE(Read(request.outputRoot / "asset_registry.json").contains(result.records[0].cacheKey));
    EXPECT_TRUE(f.Clean());
}

TEST(Wave9AssetDaemonLauncher_UncanonicalizedTempKeepsCheckingDescendants)
{
    Fixture f{};
    // Use the host spelling, including any OS alias above the temporary directory.
    const auto root = fs::temp_directory_path() / f.root.filename();
    Cook::CookRequest request{root / "src", root / "out", root / "out/meta/cook.json"};
    Write(request.sourceRoot / "asset.bin", "payload");
    EXPECT_TRUE(Cook::IsSafeCookPath(request.sourceRoot, Cook::CookPathKind::FileOrSource));
    EXPECT_TRUE(Cook::IsSafeCookPath(request.outputRoot, Cook::CookPathKind::OutputRoot));
    EXPECT_TRUE(Cook::IsSafeCookPath(request.manifestPath, Cook::CookPathKind::Manifest));
    ASSERT_TRUE(Cook::CookAssets(request).Succeeded());
    EXPECT_EQ(Read(request.outputRoot / "asset.bin"), "payload");
    EXPECT_TRUE(fs::is_regular_file(request.manifestPath));

    const auto outside = f.root / "external";
    fs::create_directory(outside);
    Write(outside / "secret.bin", "outside-secret");
    const auto sourceLink = request.sourceRoot / "redirect";
    ASSERT_TRUE(SparkTestLinks::MakeDirectoryLink(outside, sourceLink));
    EXPECT_FALSE(Cook::IsSafeCookPath(sourceLink, Cook::CookPathKind::FileOrSource));
    EXPECT_FALSE(Cook::IsSafeCookPath(sourceLink / "secret.bin"));
    const auto skippedChildLink = Cook::CookAssets(request);
    EXPECT_TRUE(skippedChildLink.Succeeded());
    EXPECT_FALSE(fs::exists(request.outputRoot / "redirect"));
    EXPECT_FALSE(fs::exists(request.outputRoot / "redirect/secret.bin"));
    auto redirected = request;
    redirected.sourceRoot = sourceLink;
    EXPECT_FALSE(Cook::CookAssets(redirected).Succeeded());
    EXPECT_TRUE(SparkTestLinks::RemoveDirectoryLink(sourceLink));
    fs::remove(outside / "secret.bin");

    const auto outputLink = request.outputRoot / "redirect";
    ASSERT_TRUE(SparkTestLinks::MakeDirectoryLink(outside, outputLink));
    EXPECT_FALSE(Cook::IsSafeCookPath(outputLink / "", Cook::CookPathKind::OutputRoot));
    redirected = request;
    redirected.manifestPath = outputLink / "cook.json";
    EXPECT_FALSE(Cook::IsSafeCookPath(redirected.manifestPath, Cook::CookPathKind::Manifest));
    EXPECT_FALSE(Cook::CookAssets(redirected).Succeeded());
    redirected.outputRoot = outputLink;
    EXPECT_FALSE(Cook::CookAssets(redirected).Succeeded());
    EXPECT_TRUE(SparkTestLinks::RemoveDirectoryLink(outputLink));
    EXPECT_TRUE(fs::is_empty(outside));
    EXPECT_TRUE(f.Clean());
}

TEST(Wave9AssetDaemonLauncher_PinsParentThroughGenerationReplacement)
{
    Fixture f{};
    auto& request = f.request;
    const auto parent = f.root / "build" / "cooked";
    request.outputRoot = parent / "out";
    request.manifestPath = request.outputRoot / "cook.json";
    Write(request.sourceRoot / "a.bin", "first");
    Write(request.sourceRoot / "b.bin", "unchanged");
    ASSERT_TRUE(Cook::CookAssets(request).Succeeded());
    Write(request.sourceRoot / "a.bin", "replacement");
    const auto moved = parent.parent_path() / "moved";
    std::size_t callbacks = 0;
    request.onProgress = [&](const Cook::CookRecord&, std::size_t, std::size_t)
    {
        ++callbacks;
#if defined(_WIN32)
        std::error_code ec;
        fs::rename(parent, moved, ec);
        EXPECT_TRUE(ec.value() == ERROR_SHARING_VIOLATION || ec == std::errc::permission_denied);
        if (!ec)
        {
            fs::rename(moved, parent);
        }
#endif
    };
    const auto result = Cook::CookAssets(request);
    ASSERT_TRUE(result.Succeeded());
    EXPECT_EQ(callbacks, 2u);
    EXPECT_EQ(Read(request.outputRoot / "a.bin"), "replacement");
    EXPECT_EQ(Read(request.outputRoot / "b.bin"), "unchanged");
    EXPECT_TRUE(fs::is_regular_file(request.manifestPath));
    // After publication and cleanup the same parent must be movable again.
    std::error_code ec;
    fs::rename(parent, moved, ec);
    EXPECT_FALSE(ec);
    EXPECT_EQ(Read(moved / "out/a.bin"), "replacement");
    EXPECT_TRUE(f.Clean());
}

TEST(Wave9AssetDaemonLauncher_LongAssetBasenameFitsStaging)
{
    Fixture f{};
    // POSIX filesystems commonly permit 255 bytes per component. On Windows
    // also leave room for the generation directory under legacy MAX_PATH.
    size_t length = 255;
#if defined(_WIN32)
    const size_t reserved = f.request.outputRoot.native().size() + 48;
    ASSERT_TRUE(reserved < 255);
    length -= reserved;
#endif
    const std::string filename(length, 'a');
    Write(f.request.sourceRoot / filename, "long");
    ASSERT_TRUE(Cook::CookAssets(f.request).Succeeded());
    EXPECT_EQ(Read(f.request.outputRoot / filename), "long");
    EXPECT_TRUE(f.Clean());
}

TEST(Wave9AssetDaemonLauncher_FailedTexturePreservesPublishedBatch)
{
    Fixture f{};
    auto& request = f.request;
    request.options.packSpkArchive = true;
    request.options.profile = Cook::CookProfile::Shipping;
    Write(request.sourceRoot / "a.bin", "old");
    ASSERT_TRUE(Cook::CookAssets(request).Succeeded());
    const auto manifest = Read(request.manifestPath);
    const auto archive = Read(request.outputRoot / "assets.spk");
    Write(request.sourceRoot / "a.bin", "new");
    Write(request.sourceRoot / "z.rgba", "bad");
    const auto result = Cook::CookAssets(request);
    ASSERT_FALSE(result.Succeeded());
    EXPECT_EQ(result.records.size(), 1u);
    EXPECT_EQ(Read(request.outputRoot / "a.bin"), "old");
    EXPECT_EQ(Read(request.manifestPath), manifest);
    EXPECT_EQ(Read(request.outputRoot / "assets.spk"), archive);
    EXPECT_TRUE(f.Clean());
}

TEST(Wave9AssetDaemonLauncher_FailedShaderPublishesNothing)
{
    Fixture f{};
    auto& request = f.request;
    request.options.profile = Cook::CookProfile::Development;
    request.options.shader = SourceFallback();
    request.options.shader.strictBytecode = true;
    Write(request.sourceRoot / "a.bin", "first");
    Write(request.sourceRoot / "b.vert", "broken");
    const auto result = Cook::CookAssets(request);
    EXPECT_FALSE(result.Succeeded());
    EXPECT_EQ(result.records.size(), 1u);
    EXPECT_FALSE(fs::exists(request.outputRoot));
    EXPECT_TRUE(f.Clean());
}

TEST(Wave9AssetDaemonLauncher_RefusesSameRootAndInPlaceFile)
{
    Fixture f{};
    const auto file = f.request.sourceRoot / "x";
    Write(file, "original");
    bool updated = true;
    std::string error{};
    EXPECT_FALSE(Cook::CookFile(file, file, {}, false, updated, error));
    f.request.outputRoot = f.request.sourceRoot;
    f.request.manifestPath.clear();
    EXPECT_FALSE(Cook::CookAssets(f.request).Succeeded());
    EXPECT_EQ(Read(file), "original");
}

TEST(Wave9AssetDaemonLauncher_RejectsParentEscapes)
{
    Fixture f{};
    auto request = f.request;
    request.sourceRoot = f.root / "src/../src";
    EXPECT_FALSE(Cook::CookAssets(request).Succeeded());
    request = f.request;
    request.outputRoot = f.root / "src/../out";
    EXPECT_FALSE(Cook::CookAssets(request).Succeeded());
    request = f.request;
    request.manifestPath = request.outputRoot / "../escaped.json";
    EXPECT_FALSE(Cook::CookAssets(request).Succeeded());
    EXPECT_FALSE(fs::exists(f.root / "escaped.json"));
    EXPECT_FALSE(Cook::IsSafeCookPath("../src"));
}

TEST(Wave9AssetDaemonLauncher_RejectsEmbeddedNulBeforeFilesystemCalls)
{
    Fixture f{};
    for (auto member :
         {&Cook::CookRequest::sourceRoot, &Cook::CookRequest::outputRoot, &Cook::CookRequest::manifestPath})
    {
        auto request = f.request;
        (request.*member) += std::string("\0hidden", 7);
        EXPECT_FALSE(Cook::CookAssets(request).Succeeded());
    }
    EXPECT_FALSE(fs::exists(f.request.outputRoot));
}

TEST(Wave9AssetDaemonLauncher_RejectsRedirectedRoots)
{
    Fixture f{};
    const auto link = f.root / "redirect";
    const auto target = f.root / "external";
    fs::create_directories(target / "src");
    ASSERT_TRUE(SparkTestLinks::MakeDirectoryLink(target, link));
    auto request = f.request;
    request.sourceRoot = link / "src";
    EXPECT_FALSE(Cook::CookAssets(request).Succeeded());
    request = f.request;
    request.outputRoot = link / "out";
    request.manifestPath.clear();
    EXPECT_FALSE(Cook::CookAssets(request).Succeeded());
    EXPECT_TRUE(SparkTestLinks::RemoveDirectoryLink(link));
    EXPECT_FALSE(fs::exists(target / "out"));
}

TEST(Wave9AssetDaemonLauncher_RejectsLinkedArtifactsAndManifest)
{
    Fixture f{};
    fs::create_directory(f.request.outputRoot);
    const auto outside = f.root / "outside";
    Write(outside, "unchanged");
    Write(f.request.sourceRoot / "a.bin", "replacement");
    std::error_code ec{};
    fs::create_hard_link(outside, f.request.outputRoot / "a.bin", ec);
    ASSERT_FALSE(ec);
    EXPECT_FALSE(Cook::CookAssets(f.request).Succeeded());
    fs::remove(f.request.outputRoot / "a.bin");
    const auto link = f.request.outputRoot / "meta";
    const auto external = f.root / "external";
    fs::create_directory(external);
    ASSERT_TRUE(SparkTestLinks::MakeDirectoryLink(external, link));
    EXPECT_FALSE(Cook::CookAssets(f.request).Succeeded());
    EXPECT_TRUE(SparkTestLinks::RemoveDirectoryLink(link));
    EXPECT_EQ(Read(outside), "unchanged");
    EXPECT_FALSE(fs::exists(external / "cook.json"));
    EXPECT_TRUE(f.Clean());
}

TEST(Wave9AssetDaemonLauncher_ShaderCompilerAndFallbackUseLF)
{
    auto options = SourceFallback();
    const auto key = Cook::ShaderCookProcessor::VariantKey("a.vert", options);
    std::string seen{};
    options.compiler = [&](auto source, auto, auto, auto, const auto&, auto&, auto&)
    {
        seen.assign(source.begin(), source.end());
        return false;
    };
    Bytes first{}, second{};
    std::string error{};
    ASSERT_TRUE(Cook::ShaderCookProcessor::Cook(Bytes{'a', '\r', '\n', 'b', '\r'}, "a.vert", options, first, error));
    EXPECT_EQ(seen, "a\nb\r");
    ASSERT_TRUE(Cook::ShaderCookProcessor::Cook(Bytes{'a', '\n', 'b', '\r'}, "a.vert", options, second, error));
    EXPECT_TRUE(first == second);
    EXPECT_EQ(key, Cook::ShaderCookProcessor::VariantKey("a.vert", options));
}

TEST(Wave9AssetDaemonLauncher_ShaderCacheAndRegistryIgnoreCRLF)
{
    Fixture f{};
    f.request.options.profile = Cook::CookProfile::Development;
    f.request.options.shader = SourceFallback();
    Write(f.request.sourceRoot / "a.vert", "a\r\nb\r\n");
    const auto first = Cook::CookAssets(f.request);
    ASSERT_TRUE(first.Succeeded());
    const auto registry = Read(f.request.outputRoot / "asset_registry.json");
    Write(f.request.sourceRoot / "a.vert", "a\nb\n");
    const auto second = Cook::CookAssets(f.request);
    ASSERT_TRUE(second.Succeeded());
    ASSERT_EQ(first.records.size(), 1u);
    ASSERT_EQ(second.records.size(), 1u);
    EXPECT_EQ(first.records[0].sourceSha256, second.records[0].sourceSha256);
    EXPECT_EQ(first.records[0].cacheKey, second.records[0].cacheKey);
    EXPECT_EQ(first.manifestSha256, second.manifestSha256);
    EXPECT_EQ(Read(f.request.outputRoot / "asset_registry.json"), registry);
    EXPECT_EQ(second.unchangedCount, 1u);
}

TEST(Wave9AssetDaemonLauncher_BinaryAndRawShaderStayByteExact)
{
    Fixture f{};
    const std::string bytes("\0\r\n\xff", 4);
    Write(f.request.sourceRoot / "a.bin", bytes);
    Write(f.request.sourceRoot / "b.vert", bytes);
    ASSERT_TRUE(Cook::CookAssets(f.request).Succeeded());
    EXPECT_EQ(Read(f.request.outputRoot / "a.bin"), bytes);
    EXPECT_EQ(Read(f.request.outputRoot / "b.vert"), bytes);
}

TEST(Wave9AssetDaemonLauncher_WireBoundsStringsAndBlobs)
{
    Wire::Writer writer{};
    EXPECT_FALSE(writer.WriteString("abc", 2));
    EXPECT_FALSE(writer.WriteBytes({1, 2, 3}, 2));
    ASSERT_TRUE(writer.WriteString("abc", 3));
    const auto bytes = writer.Take();
    Wire::Reader text(bytes), blob(bytes);
    std::string value = "old";
    Bytes output{9};
    EXPECT_FALSE(text.ReadString(value, 2));
    EXPECT_FALSE(blob.ReadBytes(output, 2));
    EXPECT_EQ(value, "old");
    EXPECT_TRUE(output == Bytes{9});
}

TEST(Wave9AssetDaemonLauncher_WireTruncationIsSticky)
{
    const Bytes truncated{1, 0, 0, 0};
    Wire::Reader reader(truncated);
    Bytes value{};
    EXPECT_FALSE(reader.ReadBytes(value, 1));
    EXPECT_FALSE(reader.Finished());
    EXPECT_FALSE(reader.CanHold(0, 1));
    const Bytes partial{42};
    Wire::Reader integer(partial);
    uint64_t wide = 0;
    uint8_t narrow = 0;
    EXPECT_FALSE(integer.Read(wide));
    EXPECT_FALSE(integer.Read(narrow));
    EXPECT_EQ(narrow, 0u);
}

TEST(Wave9AssetDaemonLauncher_WireCountsCannotWrap)
{
    const Bytes data{255, 255, 255, 255, 1};
    Wire::Reader reader(data);
    EXPECT_FALSE(reader.CanHold(UINT32_MAX, SIZE_MAX));
    EXPECT_FALSE(reader.CanHold(1, 0));
    std::string result{};
    EXPECT_FALSE(reader.ReadString(result, SIZE_MAX));
    EXPECT_TRUE(result.empty());
    uint64_t size = 10;
    EXPECT_FALSE(IPC::ParseScaledUnsigned("18446744073709551615", 2, size));
    EXPECT_EQ(size, 10u);
}

TEST(Wave9AssetDaemonLauncher_TrailingBytesAreNotACompleteRecord)
{
    Wire::Writer writer{};
    Wire::WriteVersion(writer);
    writer.Write<uint8_t>(0);
    const auto data = writer.Take();
    Wire::Reader reader(data);
    EXPECT_TRUE(Wire::ReadVersion(reader));
    EXPECT_FALSE(reader.Finished());
    EXPECT_EQ(reader.Remaining(), 1u);
    std::atomic<bool> stop{false};
    IPC::ControlService service(stop);
    const auto response = service.HandleMessage(static_cast<uint16_t>(IPC::ControlMessage::ShutdownRequest), {0});
    ASSERT_TRUE(response.has_value());
    EXPECT_EQ(response->messageType, static_cast<uint16_t>(IPC::ControlMessage::ErrorResponse));
    EXPECT_FALSE(stop.load());
}

namespace
{
    bool WaitUntil(auto condition)
    {
        const auto deadline = std::chrono::steady_clock::now() + 3s;
        while (!condition())
        {
            if (std::chrono::steady_clock::now() >= deadline)
            {
                return false;
            }
            std::this_thread::sleep_for(5ms);
        }
        return true;
    }

    struct RunningServer
    {
        Fixture files{};
        const std::string endpoint = Launcher::PathToUtf8(files.root / "ipc");
        IPC::DaemonServer server{4};
        bool cleanExit = false;
        std::thread worker{};

        RunningServer()
        {
            server.AddService(std::make_unique<IPC::ControlService>(server.GetShouldStopFlag()));
            worker = std::thread(
                [this]
                {
                    const auto result = server.Run(endpoint);
                    cleanExit = result.has_value();
                    if (!result)
                    {
                        std::cerr << result.error() << '\n';
                    }
                });
        }
        void Stop()
        {
            if (worker.joinable())
            {
                server.Stop();
                worker.join();
            }
        }
        ~RunningServer() { Stop(); }
    };

    // Raw clients deliberately send incomplete frames, which DaemonClient does not expose.
    class Peer
    {
      public:
        explicit Peer(const RunningServer& host)
        {
            const bool connected = WaitUntil([&] { return Connect(host.endpoint); });
#if defined(_WIN32)
            if (!connected)
            {
                std::cerr << "Pipe connection failed with Windows error " << ::GetLastError() << '\n';
            }
#endif
            ASSERT_TRUE(connected);
        }
        Peer(const Peer&) = delete;
        Peer& operator=(const Peer&) = delete;
        ~Peer() { IPC::CloseSocket(m_socket); }

        bool Send(std::span<const uint8_t> data) const
        {
#if defined(_WIN32)
            DWORD written = 0;
            return ::WriteFile(m_socket, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) &&
                   written == data.size();
#else
#ifdef MSG_NOSIGNAL
            constexpr int flags = MSG_NOSIGNAL;
#else
            constexpr int flags = 0;
#endif
            return ::send(m_socket, data.data(), data.size(), flags) == static_cast<ssize_t>(data.size());
#endif
        }

        bool Response(IPC::ControlMessage expected) const
        {
            const std::atomic<bool> cancelled{false};
            IPC::FrameHeader header{};
            Bytes payload{};
            return IPC::RecvFrame(m_socket, header, payload, cancelled) &&
                   header.serviceId == static_cast<uint16_t>(IPC::ServiceId::Control) &&
                   header.messageType == static_cast<uint16_t>(expected);
        }

        bool Disconnected() const
        {
#if defined(_WIN32)
            return !::PeekNamedPipe(m_socket, nullptr, 0, nullptr, nullptr, nullptr);
#else
            char byte = 0;
            return ::recv(m_socket, &byte, 1, MSG_PEEK | MSG_DONTWAIT) == 0;
#endif
        }

      private:
        IPC::NativeSocket m_socket = IPC::kInvalidSocket;
        bool Connect(const std::string& endpoint)
        {
#if defined(_WIN32)
            m_socket = ::CreateFileW(IPC::NormalizePipeName(endpoint).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                     OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
            DWORD mode = PIPE_READMODE_BYTE | PIPE_NOWAIT;
            if (m_socket != INVALID_HANDLE_VALUE && ::SetNamedPipeHandleState(m_socket, &mode, nullptr, nullptr))
            {
                return true;
            }
#else
            sockaddr_un address{};
            if (endpoint.size() >= sizeof(address.sun_path))
            {
                return false;
            }
            address.sun_family = AF_UNIX;
            std::memcpy(address.sun_path, endpoint.data(), endpoint.size());
            m_socket = ::socket(AF_UNIX, SOCK_STREAM, 0);
            if (m_socket >= 0 && ::connect(m_socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 &&
                ::fcntl(m_socket, F_SETFL, O_NONBLOCK) == 0)
            {
#ifdef SO_NOSIGPIPE
                const int enabled = 1;
                if (::setsockopt(m_socket, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) == 0)
                {
                    return true;
                }
#else
                return true;
#endif
            }
#endif
            if (m_socket != IPC::kInvalidSocket)
            {
                IPC::CloseSocket(m_socket);
                m_socket = IPC::kInvalidSocket;
            }
            return false;
        }
    };

    Bytes ControlHeader(uint32_t size, IPC::ControlMessage message = IPC::ControlMessage::PingRequest)
    {
        IPC::FrameHeader header{};
        header.payloadSize = size;
        header.serviceId = static_cast<uint16_t>(IPC::ServiceId::Control);
        header.messageType = static_cast<uint16_t>(message);
        uint8_t bytes[IPC::kFrameHeaderSize]{};
        IPC::EncodeFrameHeader(header, bytes);
        return {std::begin(bytes), std::end(bytes)};
    }
} // namespace

TEST(Wave9AssetDaemonLauncher_FramingRejectsInvalidLengthsWithoutLargeAllocations)
{
    for (const uint32_t length : {static_cast<uint32_t>(IPC::kMaxPayloadSize), UINT32_MAX})
    {
        auto frame = ControlHeader(length);
        frame.push_back(1);
        IPC::NativeSocket input = IPC::kInvalidSocket;
#if defined(_WIN32)
        HANDLE output = INVALID_HANDLE_VALUE;
        ASSERT_TRUE(::CreatePipe(&input, &output, nullptr, 0));
        DWORD written = 0;
        const bool sent = ::WriteFile(output, frame.data(), static_cast<DWORD>(frame.size()), &written, nullptr) &&
                          written == frame.size();
        ::CloseHandle(output);
#else
        int sockets[2]{-1, -1};
        ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
        input = sockets[0];
        const bool sent = ::write(sockets[1], frame.data(), frame.size()) == static_cast<ssize_t>(frame.size());
        ::close(sockets[1]);
#endif
        const std::atomic<bool> stop{false};
        IPC::FrameHeader header{};
        Bytes payload{};
        const bool received = IPC::RecvFrame(input, header, payload, stop);
        IPC::CloseSocket(input);
        ASSERT_TRUE(sent);
        EXPECT_FALSE(received);
        EXPECT_TRUE(payload.capacity() <= IPC::kRecvFrameGrowthStep);
    }
}

TEST(Wave9AssetDaemonLauncher_OversizedFrameClosedBeforeBody)
{
    RunningServer host{};
    Peer peer(host);
    ASSERT_TRUE(peer.Send(ControlHeader(IPC::kMaxPayloadSize + 1)));
    EXPECT_TRUE(WaitUntil([&] { return peer.Disconnected(); }));
    Peer next(host);
    ASSERT_TRUE(next.Send(ControlHeader(0)));
    EXPECT_TRUE(next.Response(IPC::ControlMessage::PingResponse));
}

TEST(Wave9AssetDaemonLauncher_UnknownServiceAndOpcodeFailClosed)
{
    RunningServer host{};
    Peer peer(host);
    auto invalidService = ControlHeader(0);
    invalidService[4] = 0xff;
    invalidService[5] = 0xff;
    ASSERT_TRUE(peer.Send(invalidService));
    EXPECT_TRUE(peer.Response(IPC::ControlMessage::ErrorResponse));
    ASSERT_TRUE(peer.Send(IPC::EncodeFrame(IPC::ServiceId::Control, 65535, {})));
    EXPECT_TRUE(peer.Response(IPC::ControlMessage::ErrorResponse));
    ASSERT_TRUE(peer.Send(ControlHeader(0)));
    EXPECT_TRUE(peer.Response(IPC::ControlMessage::PingResponse));
}

TEST(Wave9AssetDaemonLauncher_ReapsAbruptDisconnectsWhileListening)
{
    RunningServer host{};
    for (int i = 0; i < 20; ++i)
    {
        Peer peer(host);
        ASSERT_TRUE(peer.Send(ControlHeader(0)));
        ASSERT_TRUE(peer.Response(IPC::ControlMessage::PingResponse));
        auto partial = ControlHeader(8, IPC::ControlMessage::ShutdownRequest);
        partial.resize(i % 2 == 0 ? 3 : IPC::kFrameHeaderSize + 1);
        ASSERT_TRUE(peer.Send(partial));
        EXPECT_TRUE(host.server.GetClientWorkerCount() <= 4);
    }
    EXPECT_TRUE(WaitUntil([&] { return host.server.GetClientWorkerCount() == 0; }));
    Peer finalPeer(host);
    ASSERT_TRUE(finalPeer.Send(ControlHeader(0)));
    EXPECT_TRUE(finalPeer.Response(IPC::ControlMessage::PingResponse));
}

TEST(Wave9AssetDaemonLauncher_StopJoinsStalledClients)
{
    RunningServer host{};
    Peer first(host), second(host);
    ASSERT_TRUE(first.Send(Bytes{1, 2}));
    ASSERT_TRUE(second.Send(ControlHeader(17)));
    ASSERT_TRUE(WaitUntil([&] { return host.server.GetClientWorkerCount() == 2; }));
    const auto start = std::chrono::steady_clock::now();
    host.Stop();
    EXPECT_TRUE(std::chrono::steady_clock::now() - start < 3s);
    EXPECT_TRUE(host.cleanExit);
    EXPECT_EQ(host.server.GetClientWorkerCount(), 0u);
}

TEST(Wave9AssetDaemonLauncher_TemplateBomAndEscapedQuote)
{
    Fixture f{};
    const auto entry = f.Template("\xef\xbb\xbf"
                                  R"({"name":"Kit \"One\"","gameModule":"Demo"})");
    ASSERT_TRUE(entry.has_value());
    EXPECT_EQ(entry->displayName, "Kit \"One\"");
    EXPECT_EQ(entry->gameModule, "Demo");
}

TEST(Wave9AssetDaemonLauncher_TemplateAcceptsTrailingSeparator)
{
    Fixture f{};
    const auto plain = f.Template(R"({"name":"Starter","gameModule":"Demo"})");
    const auto trailing = Launcher::ReadTemplateEntry(f.request.sourceRoot / "");
    ASSERT_TRUE(plain.has_value());
    ASSERT_TRUE(trailing.has_value());
    EXPECT_EQ(trailing->directoryName, "src");
    EXPECT_EQ(trailing->displayName, plain->displayName);
    EXPECT_EQ(trailing->gameModule, plain->gameModule);
}

TEST(Wave9AssetDaemonLauncher_TruncatedTemplateFallsBack)
{
    Fixture f{};
    const auto entry = f.Template(R"({"gameModule":"Demo","name":"oops)");
    ASSERT_TRUE(entry.has_value());
    EXPECT_EQ(entry->displayName, "src");
    EXPECT_TRUE(entry->gameModule.empty());
}

TEST(Wave9AssetDaemonLauncher_ControlAndNulTemplateFields)
{
    Fixture f{};
    const auto entry = f.Template(R"({"name":"bad\u0001","gameModule":"bad\u0000name"})");
    ASSERT_TRUE(entry.has_value());
    EXPECT_EQ(entry->displayName, "src");
    EXPECT_TRUE(entry->gameModule.empty());
    const auto trailing = f.Template(std::string(R"({"gameModule":"Demo"})") + '\0' + "garbage");
    ASSERT_TRUE(trailing.has_value());
    EXPECT_TRUE(trailing->gameModule.empty());
}

TEST(Wave9AssetDaemonLauncher_RefusesOversizeTemplate)
{
    Fixture f{};
    std::string json = R"({"gameModule":"Demo"})";
    json.resize(Launcher::kMaxTemplateManifestBytes + 1, ' ');
    const auto entry = f.Template(json);
    ASSERT_TRUE(entry.has_value());
    EXPECT_TRUE(entry->gameModule.empty());
}

TEST(Wave9AssetDaemonLauncher_ModuleIsASingleComponent)
{
    Fixture f{};
    for (const auto* module : {"..", "../bad", "a/b", R"(a\\b)", R"(a\u002fb)", "a:b"})
    {
        const auto entry = f.Template(std::string(R"({"gameModule":")") + module + R"("})");
        ASSERT_TRUE(entry.has_value());
        EXPECT_TRUE(entry->gameModule.empty());
    }
    EXPECT_FALSE(Launcher::ReadTemplateEntry(f.request.sourceRoot / "../src").has_value());
}

TEST(Wave9AssetDaemonLauncher_RecentSkipsCorruptEntries)
{
    Fixture f{};
    const auto path = f.root / "recent.json";
    Write(path, R"({"recentProjects":[null,{"name":4},
        {"name":"Bad","path":"a\u0000.sparkproject","engineVersion":"1","lastOpened":2},
        {"name":"Bad","path":"a.sparkproject","engineVersion":"1","lastOpened":-1},
        {"name":"Good","path":"good.sparkproject","engineVersion":"1","lastOpened":23}]})");
    const auto entries = Launcher::ReadLauncherRecentProjects(path);
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries[0].name, "Good");
    EXPECT_EQ(entries[0].lastOpened, 23u);
}

TEST(Wave9AssetDaemonLauncher_RecentTruncatedAndOversized)
{
    Fixture f{};
    const auto path = f.root / "recent.json";
    Write(path, R"({"recentProjects":[{"name":"truncated)");
    EXPECT_TRUE(Launcher::ReadLauncherRecentProjects(path).empty());
    Write(path, std::string(Launcher::kMaxLauncherRecentProjectsBytes + 1, 'x'));
    EXPECT_TRUE(Launcher::ReadLauncherRecentProjects(path).empty());
}

TEST(Wave9AssetDaemonLauncher_RecentAtomicRoundTrip)
{
    Fixture f{};
    const auto path = f.root / "recent.json";
    std::vector<SparkEditor::RecentProject> entries(1);
    entries[0].name = "A \"project\"";
    entries[0].path = Launcher::PathToUtf8(f.root / "a.sparkproject");
    entries[0].engineVersion = "1";
    entries[0].lastOpened = 123;
    Write(path, "old");
    ASSERT_TRUE(Launcher::WriteLauncherRecentProjects(path, entries));
    const auto loaded = Launcher::ReadLauncherRecentProjects(path);
    ASSERT_EQ(loaded.size(), 1u);
    EXPECT_EQ(loaded[0].name, entries[0].name);
    EXPECT_EQ(loaded[0].path, entries[0].path);
    EXPECT_FALSE(Launcher::WriteLauncherRecentProjects(f.request.sourceRoot, entries));
    const auto original = Read(path);
    entries[0].path.push_back('\0');
    EXPECT_FALSE(Launcher::WriteLauncherRecentProjects(path, entries));
    EXPECT_EQ(Read(path), original);
    EXPECT_TRUE(f.Clean());
}

TEST(Wave9AssetDaemonLauncher_RecentBomAndAtomicEditorLauncherMerge)
{
    Fixture f{};
    const auto history = f.root / "RecentProjects.json";
    const auto project = f.request.sourceRoot / "14.sparkproject";
    Write(project, R"({"name":"Opened","engineVersion":"3.2.1"})");
    Launcher::RecentHistory::List entries;
    for (std::size_t i = 0; i < 15; ++i)
    {
        const auto name = std::to_string(i);
        const auto path = f.request.sourceRoot / (name + ".sparkproject");
        entries.push_back({name, Launcher::PathToUtf8(path), "1", 100 + i, false});
    }
    ASSERT_TRUE(Launcher::WriteLauncherRecentProjects(history, entries));
    Write(history, "\xef\xbb\xbf" + Read(history));
    SparkEditor::ProjectManager manager(Launcher::PathToUtf8(f.root));
    ASSERT_TRUE(manager.Initialize());
    const auto cached = manager.GetRecentProjects();
    ASSERT_EQ(cached.size(), 15u);
    EXPECT_EQ(cached.front().name, "0");
    EXPECT_EQ(cached.back().name, "14");

    // A second window changes the tail after the editor has loaded its own list.
    entries[12].name = "Other window";
    entries[12].path = Launcher::PathToUtf8(f.root / "other.sparkproject");
    ASSERT_TRUE(Launcher::WriteLauncherRecentProjects(history, entries));
    const auto before = "\xef\xbb\xbf" + Read(history);
    Write(history, before);
    auto snapshot = Launcher::RecentHistory::Snapshot(history, cached);
    ASSERT_EQ(snapshot.size(), 15u);
    EXPECT_EQ(snapshot[12].name, "Other window");

    // A truncating save would also change the old document through this second name.
    const auto oldEditorFile = f.root / "before-editor.json";
    fs::create_hard_link(history, oldEditorFile);
    ASSERT_TRUE(manager.OpenProject(Launcher::PathToUtf8(project)));
    Launcher::RecentHistory::RecordOpen(snapshot, manager);
    manager.CloseProject();
    EXPECT_EQ(Read(oldEditorFile), before);
    const auto editorSave = Read(history);
    EXPECT_NE(editorSave, before);
    ASSERT_EQ(Launcher::ReadLauncherRecentProjects(history).size(), 15u);
    EXPECT_TRUE(f.Clean());

    const auto oldLauncherFile = f.root / "before-launcher.json";
    fs::create_hard_link(history, oldLauncherFile);
    ASSERT_TRUE(Launcher::WriteLauncherRecentProjects(history, snapshot));
    EXPECT_EQ(Read(oldLauncherFile), editorSave);
    const auto opened = Launcher::ReadLauncherRecentProjects(history);
    ASSERT_EQ(opened.size(), 15u);
    EXPECT_EQ(opened.front().name, "Opened");
    EXPECT_EQ(opened.front().path, Launcher::PathToUtf8(fs::canonical(project)));
    EXPECT_EQ(opened.front().engineVersion, "3.2.1");
    EXPECT_TRUE(opened.front().lastOpened > 114);
    EXPECT_TRUE(opened.front().valid);
    for (std::size_t i = 0; i < 14; ++i)
    {
        EXPECT_EQ(opened[i + 1].path, entries[i].path);
        EXPECT_EQ(opened[i + 1].name, entries[i].name);
    }

    snapshot = Launcher::RecentHistory::Snapshot(history, cached);
    manager.RemoveRecentProject(entries[0].path);
    Launcher::RecentHistory::Erase(snapshot, entries[0].path);
    ASSERT_TRUE(Launcher::WriteLauncherRecentProjects(history, snapshot));
    const auto removed = Launcher::ReadLauncherRecentProjects(history);
    ASSERT_EQ(removed.size(), 14u);
    EXPECT_EQ(removed[1].name, "1");
    EXPECT_EQ(removed[12].name, "Other window");
    EXPECT_FALSE(fs::exists(f.root / "RecentProjects.json.bak"));
    EXPECT_TRUE(f.Clean());
}

TEST(Wave9AssetDaemonLauncher_ProjectDiscoverySkipsTruncatedAndAmbiguous)
{
    Fixture f{};
    const auto path = f.root / "a.sparkproject";
    Write(path, R"({"name":"unfinished)");
    EXPECT_TRUE(Launcher::FindLauncherProjectFile(f.root).empty());
    Write(path, R"({"name":"Demo","nested":["invalid\u0000name"]})");
    EXPECT_TRUE(Launcher::FindLauncherProjectFile(f.root).empty());
    Write(path, R"({"name":"Demo"})");
    EXPECT_TRUE(Launcher::FindLauncherProjectFile(f.root) == path);
    Write(f.root / "b.sparkproject", R"({"name":"Other"})");
    EXPECT_TRUE(Launcher::FindLauncherProjectFile(f.root).empty());
}

TEST(Wave9AssetDaemonLauncher_IconicExtentsAndInvalidScale)
{
    EXPECT_FALSE(Launcher::IsLauncherExtentUsable(0, 0));
    EXPECT_FALSE(Launcher::IsLauncherExtentUsable(800, 0));
    EXPECT_FALSE(Launcher::IsLauncherExtentUsable(-1, 700));
    EXPECT_FALSE(Launcher::IsLauncherExtentUsable(std::numeric_limits<float>::infinity(), 720));
    EXPECT_TRUE(Launcher::IsLauncherExtentUsable(1280, 720));
    EXPECT_EQ(Launcher::SanitizeLauncherScale(0), 1.0f);
    EXPECT_EQ(Launcher::SanitizeLauncherScale(std::numeric_limits<float>::quiet_NaN()), 1.0f);
    EXPECT_EQ(Launcher::SanitizeLauncherScale(9), 3.0f);
}
