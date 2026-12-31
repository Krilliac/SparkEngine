// Cinderfall uses Spark's D3D12 device, presentation and texture ownership.
// The single full-screen pass needs only four root constants and no descriptor tables.
#include "Graphics/RHI/D3D12/D3D12Device.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
#include <mmsystem.h>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace
{
    using Microsoft::WRL::ComPtr;
    using Spark::RHI::D3D12::D3D12Device;
    using Clock = std::chrono::steady_clock;
    namespace fs = std::filesystem;

    void Check(HRESULT result, const char* operation)
    {
        if (FAILED(result))
            throw std::runtime_error(std::format("{} failed (HRESULT 0x{:08X})", operation, static_cast<UINT>(result)));
    }

    struct Options
    {
        fs::path directory;
        UINT start = 0;
        UINT count = 0;
        UINT fps = 30;
        UINT width = 1920;
        UINT height = 1080;
        UINT quality = 1;
    };

    UINT Number(std::wstring_view value, UINT minimum, UINT maximum)
    {
        if (value.empty() || value.size() > 9 || value.find_first_not_of(L"0123456789") != std::wstring_view::npos)
            throw std::invalid_argument("Expected unsigned integer");
        const auto result = std::stoul(std::wstring(value));
        if (result < minimum || result > maximum)
            throw std::invalid_argument(std::format("Value {} outside [{}, {}]", result, minimum, maximum));
        return result;
    }

    Options Parse(int argc, wchar_t** argv)
    {
        if (argc == 1)
            return {};
        if (argc == 3 && std::wstring_view(argv[1]) == L"--quality")
        {
            Options preview;
            preview.quality = Number(argv[2], 1, 2);
            return preview;
        }
        if (argc != 9 || std::wstring_view(argv[1]) != L"--capture")
            throw std::invalid_argument("Usage: Cinderfall [--quality 1|2] or "
                                        "Cinderfall --capture directory startFrame count fps width height quality");
        if (!fs::is_directory(argv[2]))
            throw std::invalid_argument("Capture directory must exist");
        return {argv[2], Number(argv[3], 0, 999999999), Number(argv[4], 1, 999999999),
                Number(argv[5], 1, 1000), Number(argv[6], 1, 16384), Number(argv[7], 1, 16384),
                Number(argv[8], 1, 2)};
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
                                           D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                                           &code, &diagnostics);
        if (diagnostics)
            std::cerr << static_cast<const char*>(diagnostics->GetBufferPointer()) << '\n';
        Check(hr, entry);
        return code;
    }

    struct Pass
    {
        ComPtr<ID3D12RootSignature> root;
        ComPtr<ID3D12PipelineState> pipeline;

        explicit Pass(ID3D12Device* device)
        {
            D3D12_ROOT_PARAMETER param{};
            param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            param.Constants.Num32BitValues = 4;
            param.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            D3D12_ROOT_SIGNATURE_DESC signature{};
            signature.NumParameters = 1;
            signature.pParameters = &param;
            ComPtr<ID3DBlob> blob;
            Check(D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr),
                  "Serialize root signature");
            Check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)),
                  "Create root signature");

            const auto shader = ExecutableDirectory() / L"Cinderfall.hlsl";
            const auto vs = Compile(shader, "VS", "vs_5_0");
            const auto ps = Compile(shader, "PS", "ps_5_0");

            D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
            desc.pRootSignature = root.Get();
            desc.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
            desc.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
            desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            desc.RasterizerState.DepthClipEnable = TRUE;
            desc.BlendState.RenderTarget[0] = {FALSE, FALSE, D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD,
                                              D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD,
                                              D3D12_LOGIC_OP_NOOP, D3D12_COLOR_WRITE_ENABLE_ALL};
            desc.SampleMask = UINT_MAX;
            desc.SampleDesc.Count = 1;
            desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            desc.NumRenderTargets = 1;
            desc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
            Check(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pipeline)), "Create pipeline");
        }
    };

    struct Readback
    {
        D3D12Device& spark;
        std::unique_ptr<Spark::RHI::IRHIBuffer> buffer;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
        std::vector<uint32_t> pixels;

        Readback(D3D12Device& device, ID3D12Resource* texture) : spark(device)
        {
            const auto image = texture->GetDesc();
            UINT64 size = 0;
            spark.GetD3D12Device()->GetCopyableFootprints(&image, 0, 1, 0, &layout, nullptr, nullptr, &size);
            if (!size || size == UINT64_MAX || layout.Footprint.Format != DXGI_FORMAT_R8G8B8A8_UNORM ||
                layout.Footprint.Width != image.Width || layout.Footprint.Height != image.Height ||
                layout.Footprint.RowPitch < image.Width * sizeof(uint32_t))
                throw std::runtime_error("Invalid RGBA8 readback footprint");

            Spark::RHI::RHIBufferDesc desc;
            desc.size = size;
            desc.usage = Spark::RHI::RHIBufferUsage::CopyDst;
            desc.access = Spark::RHI::RHIBufferAccess::ReadBack;
            desc.debugName = "Cinderfall frame readback";
            buffer = spark.CreateBuffer(desc);
            if (!buffer || !buffer->GetNativeHandle() || buffer->GetSize() < size)
                throw std::runtime_error("Spark could not allocate the frame readback buffer");
            // Older Spark binaries silently used a GPU-only heap for ReadBack.
            auto* resource = static_cast<ID3D12Resource*>(buffer->GetNativeHandle());
            D3D12_HEAP_PROPERTIES heap{};
            Check(resource->GetHeapProperties(&heap, nullptr), "Query Spark readback heap");
            if (heap.Type != D3D12_HEAP_TYPE_READBACK || resource->GetDesc().Width < size)
                throw std::runtime_error("Invalid Spark ReadBack heap or size. Rebuild and relink SparkEngineLib.");
            pixels.resize(image.Width * image.Height);
        }

        void Copy(ID3D12GraphicsCommandList* list, ID3D12Resource* texture) const
        {
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = texture;
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            D3D12_TEXTURE_COPY_LOCATION dest{};
            dest.pResource = static_cast<ID3D12Resource*>(buffer->GetNativeHandle());
            dest.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            dest.PlacedFootprint = layout;
            list->CopyTextureRegion(&dest, 0, 0, 0, &source, nullptr);
        }

        void Save(const fs::path& path)
        {
            // Remove GPU row padding and swizzle RGBA8 to top-down BGRA8.
            const auto& image = layout.Footprint;
            const void* mapped = spark.MapBuffer(buffer.get());
            if (!mapped)
                throw std::runtime_error("Spark MapBuffer failed for completed frame readback");
            const auto* base = static_cast<const BYTE*>(mapped) + layout.Offset;
            for (UINT y = 0; y < image.Height; ++y)
            {
                const auto* row = reinterpret_cast<const uint32_t*>(base + y * image.RowPitch);
                for (UINT x = 0; x < image.Width; ++x)
                {
                    const uint32_t pixel = row[x];
                    pixels[y * image.Width + x] =
                        0xff000000u | ((pixel & 255u) << 16) | (pixel & 0xff00u) | ((pixel >> 16) & 255u);
                }
            }
            spark.UnmapBuffer(buffer.get());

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

    // One frame in flight. Keep Spark's tracking valid by returning the image
    // to COMMON (also PRESENT) before handing it back to the engine.
    class Renderer
    {
      public:
        Renderer(D3D12Device& spark, const Options& options)
            : m_spark(spark), m_options(options), m_pass(spark.GetD3D12Device())
        {
            auto* device = spark.GetD3D12Device();
            constexpr auto type = D3D12_COMMAND_LIST_TYPE_DIRECT;
            Check(device->CreateCommandAllocator(type, IID_PPV_ARGS(&m_allocator)), "Create command allocator");
            Check(device->CreateCommandList(0, type, m_allocator.Get(), nullptr, IID_PPV_ARGS(&m_list)), "Create list");
            Check(m_list->Close(), "Close list");
            Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)), "Create fence");
        }

        void Draw(Spark::RHI::IRHITexture* target, float time, const Readback* capture = nullptr)
        {
            if (!target || !target->GetRenderTargetView() || !target->GetNativeHandle())
                throw std::runtime_error("Missing Spark render target");
            auto* texture = static_cast<ID3D12Resource*>(target->GetNativeHandle());
            auto* rtv = static_cast<D3D12_CPU_DESCRIPTOR_HANDLE*>(target->GetRenderTargetView());
            Check(m_allocator->Reset(), "Reset allocator");
            Check(m_list->Reset(m_allocator.Get(), m_pass.pipeline.Get()), "Reset list");
            Barrier(texture, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
            const auto w = static_cast<float>(m_options.width);
            const auto h = static_cast<float>(m_options.height);
            const D3D12_VIEWPORT viewport{0, 0, w, h, 0, 1};
            const D3D12_RECT rect{0, 0, static_cast<LONG>(m_options.width), static_cast<LONG>(m_options.height)};
            const float constants[] = {time, w, h, static_cast<float>(m_options.quality)};
            m_list->RSSetViewports(1, &viewport);
            m_list->RSSetScissorRects(1, &rect);
            m_list->OMSetRenderTargets(1, rtv, FALSE, nullptr);
            m_list->SetGraphicsRootSignature(m_pass.root.Get());
            m_list->SetGraphicsRoot32BitConstants(0, 4, constants, 0);
            m_list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            m_list->DrawInstanced(3, 1, 0, 0);
            if (capture)
            {
                Barrier(texture, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
                capture->Copy(m_list.Get(), texture);
                Barrier(texture, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
            }
            else
                Barrier(texture, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
            Check(m_list->Close(), "Close draw list");
            ID3D12CommandList* lists[] = {m_list.Get()};
            auto* queue = m_spark.GetDirectQueue();
            queue->ExecuteCommandLists(1, lists);
            Check(queue->Signal(m_fence.Get(), ++m_serial), "Signal GPU fence");
            // A null event asks D3D12 for a synchronous wait.
            Check(m_fence->SetEventOnCompletion(m_serial, nullptr), "Wait for GPU");
            Check(m_spark.GetD3D12Device()->GetDeviceRemovedReason(), "GPU execution");
        }

      private:
        void Barrier(ID3D12Resource* texture, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
        {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition = {texture, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
            m_list->ResourceBarrier(1, &barrier);
        }

        D3D12Device& m_spark;
        const Options& m_options;
        Pass m_pass;
        ComPtr<ID3D12CommandAllocator> m_allocator;
        ComPtr<ID3D12GraphicsCommandList> m_list;
        ComPtr<ID3D12Fence> m_fence;
        UINT64 m_serial = 0;
    };

    void Capture(D3D12Device& spark, Renderer& renderer, const Options& opts)
    {
        Spark::RHI::RHITextureDesc desc;
        desc.width = opts.width;
        desc.height = opts.height;
        desc.usage = Spark::RHI::RHITextureUsage::RenderTarget;
        auto target = spark.CreateTexture(desc);
        if (!target || !target->GetNativeHandle())
            throw std::runtime_error("Spark could not allocate offscreen texture");
        Readback readback(spark, static_cast<ID3D12Resource*>(target->GetNativeHandle()));
        const auto start = Clock::now();
        for (UINT i = 0; i < opts.count; ++i)
        {
            const UINT frame = opts.start + i;
            const float seconds = static_cast<float>(frame % (24 * opts.fps)) / static_cast<float>(opts.fps);
            renderer.Draw(target.get(), seconds, &readback);
            const auto name = std::format("frame-{:05}.bmp", frame);
            readback.Save(opts.directory / name);
            if (!i || (i + 1) % opts.fps == 0 || i + 1 == opts.count)
            {
                const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
                std::cout << std::format("{}  {}/{}  {:.3f} s  {:.2f} fps\n", name, i + 1, opts.count,
                                         elapsed, (i + 1) / elapsed) << std::flush;
            }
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

    void Preview(D3D12Device& spark, Renderer& renderer, const Options& opts)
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
        HWND window = CreateWindowExW(0, wc.lpszClassName, L"Cinderfall | SparkEngine D3D12", style,
                                      CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top,
                                      nullptr, nullptr, wc.hInstance, nullptr);
        if (!window)
            throw std::runtime_error("Window creation failed");
        auto chain = spark.CreateSwapChain({window, opts.width, opts.height});
        if (!chain)
            throw std::runtime_error("Spark could not create a swap chain");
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
            renderer.Draw(chain->GetBackBuffer(), static_cast<float>(std::fmod(elapsed, 24.0)));
            if (!chain->Present(true))
                throw std::runtime_error("Spark presentation failed");
        }
        if (playing)
            PlaySoundW(nullptr, nullptr, 0);
        chain.reset();
        DestroyWindow(window);
    }
} // namespace

int wmain(int argc, wchar_t** argv)
{
    try
    {
        const auto options = Parse(argc, argv);
        const auto start = Clock::now();
        D3D12Device spark;
        Spark::RHI::RHIDeviceDesc desc;
        desc.applicationName = "Cinderfall";
        desc.preferredBackend = Spark::RHI::GraphicsBackend::D3D12;
        if (!spark.Initialize(desc) || !spark.GetAdapter() || !spark.GetDirectQueue())
            throw std::runtime_error("Spark D3D12 initialization failed");
        DXGI_ADAPTER_DESC1 adapter{};
        Check(spark.GetAdapter()->GetDesc1(&adapter), "Read adapter details");
        std::cout << spark.GetDeviceInfo() << std::flush;
        if (spark.IsSoftwareDevice() || (adapter.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            throw std::runtime_error("Cinderfall requires hardware D3D12, software adapter rejected");
        Renderer renderer(spark, options);
        const double setup = std::chrono::duration<double>(Clock::now() - start).count();
        std::cout << std::format("{}x{} quality {}  startup {:.3f} s\n", options.width, options.height,
                                 options.quality, setup) << std::flush;
        if (options.count)
            Capture(spark, renderer, options);
        else
            Preview(spark, renderer, options);
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Cinderfall: " << error.what() << '\n';
        return 1;
    }
}
