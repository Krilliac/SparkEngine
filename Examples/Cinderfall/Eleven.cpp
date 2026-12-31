// Native SM5 passes on Spark's hardware D3D11 device. The engine owns the
// structured buffers and render textures. DXGI exposes the HDR controls.
#include "Graphics/RHI/D3D11/D3D11Device.h"
#include "Common.h"
#include "Fracture.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
#include <mmsystem.h>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace
{
    namespace fs = std::filesystem;
    namespace RHI = Spark::RHI;
    using RHI::D3D11::D3D11Device;
    using Clock = std::chrono::steady_clock;
    using Microsoft::WRL::ComPtr;

    void Check(HRESULT hr, const char* operation)
    {
        if (FAILED(hr))
            throw std::runtime_error(std::format("{} failed (HRESULT 0x{:08X})", operation, static_cast<UINT>(hr)));
    }

    fs::path ExecutableDirectory()
    {
        wchar_t exe[32768];
        const DWORD length = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
        if (!length || length >= std::size(exe))
            throw std::runtime_error("Cannot locate executable");
        return fs::path(exe).parent_path();
    }

    ComPtr<ID3DBlob> Compile(const fs::path& shader, const char* entry, const char* profile)
    {
        ComPtr<ID3DBlob> code, diagnostics;
        const auto hr = D3DCompileFromFile(shader.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, profile,
                                           D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_IEEE_STRICTNESS |
                                               D3DCOMPILE_OPTIMIZATION_LEVEL3,
                                           0, &code, &diagnostics);
        if (diagnostics)
            std::cerr << static_cast<const char*>(diagnostics->GetBufferPointer()) << '\n';
        Check(hr, entry);
        return code;
    }

    struct Structured
    {
        std::unique_ptr<RHI::IRHIBuffer> buffer;
        ID3D11ShaderResourceView* srv;
        ID3D11UnorderedAccessView* uav;

        Structured(D3D11Device& spark, const char* name, UINT count, UINT stride, bool writable)
        {
            RHI::RHIBufferDesc desc;
            desc.debugName = name;
            desc.size = uint64_t(count) * stride;
            desc.stride = stride;
            desc.usage = RHI::RHIBufferUsage::Structured;
            if (writable)
                desc.usage = desc.usage | RHI::RHIBufferUsage::Storage;
            buffer = spark.CreateBuffer(desc);
            auto* native = static_cast<RHI::D3D11::D3D11Buffer*>(buffer.get());
            if (!native || !native->GetD3D11SRV() || (writable && !native->GetD3D11UAV()))
                throw std::runtime_error(std::format("Spark D3D11 could not allocate {}", name));
            srv = native->GetD3D11SRV();
            uav = native->GetD3D11UAV();
        }
    };

    struct Target
    {
        std::unique_ptr<RHI::IRHITexture> texture;
        ID3D11RenderTargetView* rtv;
        ID3D11ShaderResourceView* srv;

        Target(D3D11Device& spark, const Options& opts, const char* name, bool output = false)
        {
            RHI::RHITextureDesc desc;
            desc.width = opts.width;
            desc.height = opts.height;
            desc.debugName = name;
            desc.usage = RHI::RHITextureUsage::RenderTarget;
            if (!output)
            {
                desc.format = RHI::PixelFormat::R16G16B16A16_FLOAT;
                desc.usage = desc.usage | RHI::RHITextureUsage::ShaderResource;
            }
            texture = spark.CreateTexture(desc);
            if (!texture || !texture->GetRenderTargetView() || (!output && !texture->GetShaderResourceView()))
                throw std::runtime_error(std::format("Spark D3D11 could not allocate {}", name));
            rtv = static_cast<ID3D11RenderTargetView*>(texture->GetRenderTargetView());
            srv = static_cast<ID3D11ShaderResourceView*>(texture->GetShaderResourceView());
        }
    };

    // A benchmark waits for each complete frame. Timestamps exclude the CPU
    // pose sample, uploads and disk I/O. Reject invalid query data explicitly.
    class Timings
    {
      public:
        explicit Timings(D3D11Device& spark) : m_context(spark.GetD3D11Context())
        {
            D3D11_QUERY_DESC desc{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
            Check(spark.GetD3D11Device()->CreateQuery(&desc, &m_interval), "Create disjoint query");
            desc.Query = D3D11_QUERY_TIMESTAMP;
            for (auto& query : m_stamps)
                Check(spark.GetD3D11Device()->CreateQuery(&desc, &query), "Create timestamp query");
        }

        void Begin()
        {
            m_context->Begin(m_interval.Get());
            Stamp(0);
        }

        void Stamp(size_t index) { m_context->End(m_stamps[index].Get()); }

        void Finish()
        {
            Stamp(5);
            m_context->End(m_interval.Get());
            m_context->Flush();
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT interval{};
            Read(m_interval.Get(), interval);
            if (interval.Disjoint || !interval.Frequency)
                throw std::runtime_error("D3D11 benchmark invalidated by disjoint GPU timestamps");

            UINT64 previous = 0;
            for (size_t i = 0; i < m_stamps.size(); ++i)
            {
                UINT64 tick = 0;
                Read(m_stamps[i].Get(), tick);
                if (i && tick < previous)
                    throw std::runtime_error("D3D11 GPU timestamps out of order");
                if (i)
                    m_ms[i - 1] += 1000.0 * double(tick - previous) / double(interval.Frequency);
                previous = tick;
            }
            ++m_frames;
        }

        void Report() const
        {
            double total = 0;
            for (double ms : m_ms)
                total += ms;
            if (!m_frames || total <= 0)
                throw std::runtime_error("No D3D11 benchmark samples");
            std::cout << std::format("D3D11 GPU mean ({}) ms  clear {:.3f}  cull {:.3f}  particles {:.3f}  "
                                     "scene {:.3f}  resolve {:.3f}  total {:.3f}\n",
                                     m_frames, m_ms[0] / m_frames, m_ms[1] / m_frames, m_ms[2] / m_frames,
                                     m_ms[3] / m_frames, m_ms[4] / m_frames, total / m_frames);
        }

      private:
        void Read(ID3D11Query* query, auto& value) const
        {
            const auto deadline = Clock::now() + std::chrono::seconds(30);
            for (;;)
            {
                const auto hr = m_context->GetData(query, &value, sizeof(value), D3D11_ASYNC_GETDATA_DONOTFLUSH);
                Check(hr, "Read GPU timestamp");
                if (hr == S_OK)
                    return;
                if (Clock::now() >= deadline)
                    throw std::runtime_error("D3D11 GPU query timed out");
                Sleep(1);
            }
        }

        ID3D11DeviceContext* m_context;
        ComPtr<ID3D11Query> m_interval;
        std::array<ComPtr<ID3D11Query>, 6> m_stamps;
        std::array<double, 5> m_ms{};
        UINT m_frames = 0;
    };

    class Renderer
    {
      public:
        Renderer(D3D11Device& spark, const Options& opts)
            : m_spark(spark), m_opts(opts), m_context(spark.GetD3D11Context()),
              m_tileWords(((opts.width + 15) / 16) * ((opts.height + 15) / 16) * (Fracture::Count / 32)),
              m_tiles(spark, "Shard tile masks", m_tileWords, sizeof(UINT), true),
              m_particles(spark, "Particle intensity", opts.width * opts.height, sizeof(UINT), true),
              m_poses{Structured(spark, "Shards A", Fracture::Count, sizeof(Shard), false),
                      Structured(spark, "Shards B", Fracture::Count, sizeof(Shard), false)},
              m_color(spark, opts, "Scene"), m_motion(spark, opts, "Motion"),
              m_history{Target(spark, opts, "History A"), Target(spark, opts, "History B")}
        {
            static_assert(Fracture::Count == 8192); // 256 words per tile in Cull.hlsl and Debris.hlsli
            auto* device = spark.GetD3D11Device();
            const auto directory = ExecutableDirectory();
            const auto scene = directory / L"Cinderfall.hlsl";
            const auto vs = Compile(scene, "VS", "vs_5_0");
            Check(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &m_vs), "VS");
            const auto ps = Compile(scene, "PS", "ps_5_0");
            Check(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &m_scene), "Scene");
            const auto resolve = Compile(directory / L"Resolve.hlsl", "PS", "ps_5_0");
            Check(device->CreatePixelShader(resolve->GetBufferPointer(), resolve->GetBufferSize(), nullptr, &m_resolve),
                  "Resolve");
            constexpr const char* entries[] = {"Clear", "Cull", "Particles"};
            for (size_t i = 0; i < std::size(entries); ++i)
            {
                const auto cs = Compile(directory / L"Cull.hlsl", entries[i], "cs_5_0");
                Check(device->CreateComputeShader(cs->GetBufferPointer(), cs->GetBufferSize(), nullptr, &m_cs[i]),
                      entries[i]);
            }

            RHI::RHIBufferDesc constants;
            constants.size = 8 * sizeof(float);
            constants.usage = RHI::RHIBufferUsage::Constant;
            constants.debugName = "Cinderfall shot";
            m_constants = spark.CreateBuffer(constants);
            if (!m_constants || !m_constants->GetNativeHandle())
                throw std::runtime_error("Spark D3D11 could not allocate shot constants");
            auto* cb = static_cast<ID3D11Buffer*>(m_constants->GetNativeHandle());
            m_context->CSSetConstantBuffers(0, 1, &cb);
            m_context->PSSetConstantBuffers(0, 1, &cb);
            m_context->VSSetShader(m_vs.Get(), nullptr, 0);
            m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            const D3D11_VIEWPORT viewport{0, 0, float(opts.width), float(opts.height), 0, 1};
            m_context->RSSetViewports(1, &viewport);
            D3D11_RASTERIZER_DESC raster{};
            raster.FillMode = D3D11_FILL_SOLID;
            raster.CullMode = D3D11_CULL_NONE;
            raster.DepthClipEnable = TRUE;
            ComPtr<ID3D11RasterizerState> state;
            Check(device->CreateRasterizerState(&raster, &state), "Create rasterizer");
            m_context->RSSetState(state.Get());
            constexpr float black[4]{};
            m_context->ClearRenderTargetView(m_history[1].rtv, black);
        }

        void Draw(ID3D11RenderTargetView* output, float time, UINT frame, Timings* timer = nullptr)
        {
            // On a seek or loop the current pose doubles as the previous one.
            // Swap GPU buffers each frame so sampling Jolt costs one upload.
            const bool valid = m_previousTime >= 0 && time >= m_previousTime;
            auto& current = m_poses[m_next];
            auto& previous = valid ? m_poses[1 - m_next] : current;
            m_fracture.Sample(time, m_shards.data());
            m_spark.UpdateBuffer(current.buffer.get(), m_shards.data(), sizeof(Shard) * Fracture::Count, 0);
            const float shot[] = {time,
                                  float(m_opts.width),
                                  float(m_opts.height),
                                  float(m_opts.quality),
                                  valid ? m_previousTime : time,
                                  float(m_opts.hdr),
                                  valid ? 1.f : 0.f,
                                  float(frame)};
            m_spark.UpdateBuffer(m_constants.get(), shot, sizeof(shot), 0);
            if (timer)
                timer->Begin();
            Compute(current, timer);

            ID3D11ShaderResourceView* objects[] = {current.srv, m_tiles.srv, previous.srv, m_particles.srv};
            DrawPass(m_scene.Get(), objects, m_color.rtv, m_motion.rtv);
            if (timer)
                timer->Stamp(4);
            ID3D11ShaderResourceView* inputs[] = {m_color.srv, m_motion.srv, m_history[1 - m_next].srv, nullptr};
            DrawPass(m_resolve.Get(), inputs, output, m_history[m_next].rtv);
            if (timer)
                timer->Finish();
            Check(m_spark.GetD3D11Device()->GetDeviceRemovedReason(), "D3D11 frame");
            m_previousTime = time;
            m_next = 1 - m_next;
        }

      private:
        void Compute(Structured& current, Timings* timer)
        {
            ID3D11UnorderedAccessView* outputs[] = {m_tiles.uav, m_particles.uav};
            m_context->CSSetUnorderedAccessViews(0, 2, outputs, nullptr);
            m_context->CSSetShaderResources(0, 1, &current.srv);
            const UINT threads[] = {std::max(m_tileWords, m_opts.width * m_opts.height), Fracture::Count, 131072};
            for (size_t i = 0; i < std::size(threads); ++i)
            {
                const UINT groups = (threads[i] + 63) / 64;
                constexpr UINT limit = D3D11_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION;
                m_context->CSSetShader(m_cs[i].Get(), nullptr, 0);
                m_context->Dispatch(std::min(limit, groups), (groups + limit - 1) / limit, 1);
                if (timer)
                    timer->Stamp(i + 1);
            }
            // A resource must be unbound from the output slots before it can
            // become a shader input. The immediate context orders these passes.
            ID3D11UnorderedAccessView* noOutputs[2]{};
            ID3D11ShaderResourceView* noInput = nullptr;
            m_context->CSSetUnorderedAccessViews(0, 2, noOutputs, nullptr);
            m_context->CSSetShaderResources(0, 1, &noInput);
        }

        void DrawPass(ID3D11PixelShader* shader, ID3D11ShaderResourceView* const (&inputs)[4],
                      ID3D11RenderTargetView* first, ID3D11RenderTargetView* second)
        {
            ID3D11RenderTargetView* targets[] = {first, second};
            m_context->OMSetRenderTargets(2, targets, nullptr);
            m_context->PSSetShader(shader, nullptr, 0);
            m_context->PSSetShaderResources(0, 4, inputs);
            m_context->Draw(3, 0);
            ID3D11ShaderResourceView* empty[4]{};
            m_context->PSSetShaderResources(0, 4, empty);
            m_context->OMSetRenderTargets(0, nullptr, nullptr);
        }

        D3D11Device& m_spark;
        const Options& m_opts;
        ID3D11DeviceContext* m_context;
        const UINT m_tileWords;
        Structured m_tiles, m_particles;
        std::array<Structured, 2> m_poses;
        Target m_color, m_motion;
        std::array<Target, 2> m_history;
        std::unique_ptr<RHI::IRHIBuffer> m_constants;
        ComPtr<ID3D11VertexShader> m_vs;
        ComPtr<ID3D11PixelShader> m_scene, m_resolve;
        std::array<ComPtr<ID3D11ComputeShader>, 3> m_cs;
        Fracture m_fracture;
        std::vector<Shard> m_shards = std::vector<Shard>(Fracture::Count);
        UINT m_next = 0;
        float m_previousTime = -1;
    };

    struct Readback
    {
        ComPtr<ID3D11Texture2D> staging;
        D3D11_TEXTURE2D_DESC image{};
        std::vector<uint32_t> pixels;

        Readback(ID3D11Device* device, const Options& opts)
        {
            image.Width = opts.width;
            image.Height = opts.height;
            image.ArraySize = image.MipLevels = image.SampleDesc.Count = 1;
            image.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            image.Usage = D3D11_USAGE_STAGING;
            image.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            Check(device->CreateTexture2D(&image, nullptr, &staging), "Create D3D11 staging texture");
            pixels.resize(image.Width * image.Height);
        }

        void Save(ID3D11DeviceContext* context, const Target& source, const fs::path& path)
        {
            context->CopyResource(staging.Get(), static_cast<ID3D11Resource*>(source.texture->GetNativeHandle()));
            D3D11_MAPPED_SUBRESOURCE mapped{};
            Check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Map D3D11 capture");
            if (!mapped.pData || mapped.RowPitch < image.Width * sizeof(uint32_t))
            {
                context->Unmap(staging.Get(), 0);
                throw std::runtime_error("Invalid D3D11 capture footprint");
            }
            const auto* base = static_cast<const BYTE*>(mapped.pData);
            for (UINT y = 0; y < image.Height; ++y)
            {
                const auto* row = reinterpret_cast<const uint32_t*>(base + y * mapped.RowPitch);
                for (UINT x = 0; x < image.Width; ++x)
                {
                    const auto p = row[x];
                    pixels[y * image.Width + x] = 0xff000000u | ((p & 255u) << 16) | (p & 0xff00u) | ((p >> 16) & 255u);
                }
            }
            context->Unmap(staging.Get(), 0);

            BITMAPINFOHEADER info{};
            info.biSize = sizeof(info);
            info.biWidth = static_cast<LONG>(image.Width);
            info.biHeight = -static_cast<LONG>(image.Height);
            info.biPlanes = 1;
            info.biBitCount = 32;
            info.biSizeImage = static_cast<DWORD>(pixels.size() * sizeof(uint32_t));
            BITMAPFILEHEADER header{};
            header.bfType = 0x4d42;
            header.bfOffBits = sizeof(header) + sizeof(info);
            header.bfSize = header.bfOffBits + info.biSizeImage;
            std::ofstream file;
            file.exceptions(std::ios::failbit | std::ios::badbit);
            file.open(path, std::ios::binary | std::ios::noreplace);
            file.write(reinterpret_cast<const char*>(&header), sizeof(header));
            file.write(reinterpret_cast<const char*>(&info), sizeof(info));
            file.write(reinterpret_cast<const char*>(pixels.data()), info.biSizeImage);
            file.close();
        }
    };

    void Offscreen(D3D11Device& spark, Renderer& renderer, const Options& opts)
    {
        Target output(spark, opts, "Cinderfall SDR output", true);
        std::unique_ptr<Readback> capture;
        std::unique_ptr<Timings> timer;
        if (opts.benchmark)
            timer = std::make_unique<Timings>(spark);
        else
            capture = std::make_unique<Readback>(spark.GetD3D11Device(), opts);

        const auto start = Clock::now();
        for (UINT i = 0; i < opts.count; ++i)
        {
            const UINT frame = opts.start + i;
            const float seconds = float(frame % (24 * opts.fps)) / float(opts.fps);
            renderer.Draw(output.rtv, seconds, frame, timer.get());
            if (capture)
            {
                const auto name = std::format("frame-{:05}.bmp", frame);
                capture->Save(spark.GetD3D11Context(), output, opts.directory / name);
                if (!i || (i + 1) % opts.fps == 0 || i + 1 == opts.count)
                {
                    const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
                    std::cout << std::format("{}  {}/{}  {:.3f} s  {:.2f} fps\n", name, i + 1, opts.count, elapsed,
                                             (i + 1) / elapsed)
                              << std::flush;
                }
            }
        }
        if (timer)
        {
            const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
            timer->Report();
            std::cout << std::format("D3D11 wall time {:.3f} s  {:.2f} fps\n", elapsed, opts.count / elapsed);
        }
    }

    LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM key, LPARAM data)
    {
        if (message == WM_CLOSE || (message == WM_KEYDOWN && key == VK_ESCAPE))
        {
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(window, message, key, data);
    }

    void Preview(D3D11Device& spark, Renderer& renderer, const Options& opts)
    {
        SetProcessDPIAware();
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"Cinderfall";
        wc.lpfnWndProc = WindowProc;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        if (!RegisterClassW(&wc))
            throw std::runtime_error("Window registration failed");
        constexpr DWORD style = WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
        RECT rect{0, 0, static_cast<LONG>(opts.width), static_cast<LONG>(opts.height)};
        AdjustWindowRect(&rect, style, FALSE);
        HWND window =
            CreateWindowExW(0, wc.lpszClassName, L"Cinderfall | SparkEngine D3D11", style, CW_USEDEFAULT, CW_USEDEFAULT,
                            rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, wc.hInstance, nullptr);
        if (!window)
            throw std::runtime_error("Window creation failed");
        std::unique_ptr<std::remove_pointer_t<HWND>, decltype(&DestroyWindow)> owner(window, DestroyWindow);
        auto* device = spark.GetD3D11Device();
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        Check(device->QueryInterface(IID_PPV_ARGS(&dxgi)), "Get DXGI device");
        Check(dxgi->GetAdapter(&adapter), "Get DXGI adapter");
        Check(adapter->GetParent(IID_PPV_ARGS(&factory)), "Get DXGI factory");
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = opts.width;
        desc.Height = opts.height;
        desc.Format = OutputFormat(opts.hdr);
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        ComPtr<IDXGISwapChain1> chain;
        Check(factory->CreateSwapChainForHwnd(device, window, &desc, nullptr, nullptr, &chain), "Create D3D11 preview");
        Check(factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER), "Set window association");
        ConfigureHDR(chain.Get(), opts.hdr);
        ComPtr<ID3D11Texture2D> backBuffer;
        ComPtr<ID3D11RenderTargetView> view;
        Check(chain->GetBuffer(0, IID_PPV_ARGS(&backBuffer)), "Get D3D11 back buffer");
        Check(device->CreateRenderTargetView(backBuffer.Get(), nullptr, &view), "Create D3D11 back buffer view");
        wchar_t probe[2]{};
        if (opts.hdr && GetEnvironmentVariableW(L"CINDER_HDR_PROBE", probe, 2) == 1 && probe[0] == L'1')
        {
            // The window stays hidden and no audio starts. Occlusion is a
            // possible Present status here, so preserve the exact HRESULT.
            D3D11_TEXTURE2D_DESC actual{};
            backBuffer->GetDesc(&actual);
            renderer.Draw(view.Get(), 16.6f, 0);
            const HRESULT result = chain->Present(1, 0);
            std::cout << std::format("D3D11 HDR probe  mode {}  DXGI format {}  Present HRESULT 0x{:08X}\n",
                                     opts.hdr == 1 ? "HDR10" : "scRGB", static_cast<UINT>(actual.Format),
                                     static_cast<UINT>(result))
                      << std::flush;
            Check(result, "Present D3D11 HDR probe");
            if (result != S_OK)
                throw std::runtime_error("HDR presentation inconclusive");
            return;
        }
        ShowWindow(window, SW_SHOW);
        const auto audio = ExecutableDirectory() / L"Cinderfall.wav";
        std::error_code error;
        const bool hasAudio = fs::is_regular_file(audio, error);
        constexpr DWORD flags = SND_FILENAME | SND_ASYNC | SND_LOOP | SND_NODEFAULT;
        const bool playing = hasAudio && PlaySoundW(audio.c_str(), nullptr, flags);
        if (hasAudio && !playing)
            std::cerr << "Could not play Cinderfall.wav. Continuing silently.\n";
        const auto start = Clock::now();
        MSG message{};
        UINT frame = 0;
        while (message.message != WM_QUIT)
        {
            if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&message);
                DispatchMessageW(&message);
                continue;
            }
            if (IsIconic(window))
            {
                WaitMessage();
                continue;
            }
            const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
            renderer.Draw(view.Get(), static_cast<float>(std::fmod(elapsed, 24.0)), frame++);
            Check(chain->Present(1, 0), "Present D3D11 frame");
        }
        if (playing)
            PlaySoundW(nullptr, nullptr, 0);
    }
} // namespace

int RunEleven(const Options& opts)
{
    const auto start = Clock::now();
    D3D11Device spark;
    RHI::RHIDeviceDesc desc;
    desc.applicationName = "Cinderfall";
    desc.preferredBackend = RHI::GraphicsBackend::D3D11;
    if (!spark.Initialize(desc) || !spark.GetD3D11Device() || !spark.GetD3D11Context())
        throw std::runtime_error("Spark D3D11 initialization failed");
    std::cout << spark.GetDeviceInfo() << std::flush;
    if (spark.IsSoftwareDevice())
        throw std::runtime_error("Cinderfall requires hardware D3D11, software adapter rejected");
    Renderer renderer(spark, opts);
    const double setup = std::chrono::duration<double>(Clock::now() - start).count();
    std::cout << std::format("{}x{} quality {}  startup {:.3f} s\n", opts.width, opts.height, opts.quality, setup)
              << std::flush;
    if (opts.count)
        Offscreen(spark, renderer, opts);
    else
        Preview(spark, renderer, opts);
    return 0;
}
