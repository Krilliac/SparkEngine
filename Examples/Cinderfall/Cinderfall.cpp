// Cinderfall uses Spark's D3D12 device, presentation and texture ownership.
// One full-screen pass, four root constants and two structured root SRVs.
#include "Graphics/RHI/D3D12/D3D12Device.h"
#include "Fracture.h"

#include <DirectXMath.h>
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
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
            D3D12_ROOT_PARAMETER params[3]{};
            params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            params[0].Constants.Num32BitValues = 4;
            params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            for (UINT i = 0; i < 2; ++i)
            {
                params[i + 1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
                params[i + 1].Descriptor.ShaderRegister = i;
                params[i + 1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            }
            D3D12_ROOT_SIGNATURE_DESC signature{};
            signature.NumParameters = static_cast<UINT>(std::size(params));
            signature.pParameters = params;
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

    // Match film() in Cinderfall.hlsl, including the two distinct camera shakes.
    struct Camera
    {
        DirectX::XMMATRIX view;
        float lens;

        explicit Camera(float t)
        {
            using namespace DirectX;
            const auto smooth = [](float a, float b, float value)
            {
                const float x = std::clamp((value - a) / (b - a), 0.f, 1.f);
                return x * x * (3.f - 2.f * x);
            };
            const float approach = smooth(0, 8.8f, t);
            const float escape = smooth(10, 17.8f, t);
            const float drift = smooth(17, 24, t);
            const float radius = 16.7f - 10.55f * approach + 7.25f * escape + 2.1f * drift;
            const float angle = -.26f + .92f * smooth(0, 9.3f, t) - .82f * smooth(9.3f, 18.6f, t) - .24f * drift;
            const float y = 1.84f + 3.96f * approach - 2.42f * escape + 2.6f * drift;
            const auto eye = XMVectorSet(radius * std::sin(angle), y, -radius * std::cos(angle), 1);
            const float impact = t - 16.f - std::hypot(radius, y - 5.f) / 24.f;
            const float shake = .024f * std::exp(-std::abs(t - 16.12f) * 6.f) +
                                .13f * smooth(-.07f, .04f, impact) * std::exp(-std::max(0.f, impact) * 2.85f);
            const float aimX = shake * (.74f * std::sin(36 * t + .23f) + .26f * std::sin(23 * t));
            const float aimY = 3.35f + 1.67f * smooth(0, 6.8f, t) - .24f * escape - 1.1f * drift +
                               shake * (std::cos(31 * t) + .25f * std::sin(47 * t));
            view = XMMatrixLookAtLH(eye, XMVectorSet(aimX, aimY, 0, 1), XMVectorSet(0, 1, 0, 0));
            lens = 1.45f + .36f * approach - .35f * escape;
        }
    };

    struct TileRect
    {
        static constexpr UINT Side = 16;
        UINT left = UINT_MAX, top = UINT_MAX, right = 0, bottom = 0;

        void Include(const Camera& camera, const Shard& shard, float radius, const Options& opts)
        {
            using namespace DirectX;
            const auto& c = shard.center;
            XMFLOAT3 pos;
            XMStoreFloat3(&pos, XMVector3TransformCoord(XMVectorSet(c[0], c[1], c[2], 1), camera.view));
            if (pos.z + radius <= 0)
                return;

            // Enclose the sphere with a view-space box. Project both depth extremes
            // to handle either sign of x/y. At the eye plane extend to the screen edge.
            const float focal = .5f * opts.height * camera.lens;
            const float farScale = focal / (pos.z + radius);
            const float nearScale = pos.z > radius ? focal / (pos.z - radius) : farScale;
            const auto includeAxis = [&](float axis, UINT extent, UINT& first, UINT& last)
            {
                const float lo = axis - radius, hi = axis + radius;
                const float mid = .5f * extent;
                // One pixel covers subpixel sample jitter and projection roundoff.
                const float limit = static_cast<float>(extent);
                const float a = pos.z <= radius && lo <= 0 ? 0.f : mid + lo * (lo < 0 ? nearScale : farScale) - 1.f;
                const float b = pos.z <= radius && hi >= 0 ? limit : mid + hi * (hi > 0 ? nearScale : farScale) + 1.f;
                first = std::min(first, static_cast<UINT>(std::clamp(a, 0.f, limit) / Side));
                last = std::max(last, static_cast<UINT>(std::ceil(std::clamp(b, 0.f, limit) / Side)));
            };
            includeAxis(pos.x, opts.width, left, right);
            includeAxis(-pos.y, opts.height, top, bottom);
        }

        void Visit(UINT columns, auto visit) const
        {
            for (UINT y = top; y < bottom; ++y)
                for (UINT x = left; x < right; ++x)
                    visit(y * columns + x);
        }
    };

    struct Upload
    {
        std::unique_ptr<Spark::RHI::IRHIBuffer> buffer;

        template <typename T>
        D3D12_GPU_VIRTUAL_ADDRESS Write(D3D12Device& spark, const std::vector<T>& data, const char* name)
        {
            const size_t bytes = data.size() * sizeof(T);
            if (!buffer || buffer->GetSize() < bytes)
            {
                Spark::RHI::RHIBufferDesc desc;
                // Grow geometrically as the blast fills the frame. Keep a whole
                // number of structured elements even when the stride is 48 bytes.
                desc.size = std::bit_ceil(data.size()) * sizeof(T);
                desc.stride = sizeof(T);
                desc.usage = Spark::RHI::RHIBufferUsage::Structured;
                desc.access = Spark::RHI::RHIBufferAccess::Dynamic;
                desc.debugName = name;
                buffer = spark.CreateBuffer(desc);
                if (!buffer || !buffer->GetNativeHandle() || buffer->GetSize() < bytes)
                    throw std::runtime_error(std::format("Spark could not allocate {} ({} bytes)", name, bytes));
            }
            void* mapped = spark.MapBuffer(buffer.get());
            if (!mapped)
                throw std::runtime_error(std::format("Spark could not map {}", name));
            std::memcpy(mapped, data.data(), bytes);
            spark.UnmapBuffer(buffer.get());
            return static_cast<ID3D12Resource*>(buffer->GetNativeHandle())->GetGPUVirtualAddress();
        }
    };

    class ShardPass
    {
      public:
        void Bind(D3D12Device& spark, ID3D12GraphicsCommandList* list, float time, const Options& opts)
        {
            constexpr UINT side = TileRect::Side;
            const UINT columns = (opts.width + side - 1) / side;
            const UINT rows = (opts.height + side - 1) / side;
            const UINT header = columns * rows + 1;
            m_tiles.assign(header, 0);
            if (time >= 16.f)
            {
                m_fracture.Sample(time, m_shards.data());
                const UINT samples = opts.quality == 2 ? 4 : 1;
                std::fill(m_rects.begin(), m_rects.end(), TileRect{});
                for (UINT s = 0; s < samples; ++s)
                {
                    const Camera camera(time + (samples == 1 ? 0.f : (s - 1.5f) / 480.f));
                    for (UINT i = 0; i < Fracture::Count; ++i)
                    {
                        const auto& shard = m_shards[i];
                        if (shard.halfLength <= 0)
                            continue;
                        const float r = std::hypot(shard.halfLength, shard.halfWidth, shard.halfDepth);
                        m_rects[i].Include(camera, shard, r + .0001f, opts);
                    }
                }
                for (const auto& rect : m_rects)
                    rect.Visit(columns, [&](UINT tile) { ++m_tiles[tile]; });
            }

            // First store absolute end offsets. Filling backwards turns each end
            // into its start, leaving the final sentinel untouched, even for empty tiles.
            size_t end = header;
            for (UINT& entry : m_tiles)
            {
                end += entry;
                if (end > UINT_MAX / sizeof(UINT))
                    throw std::overflow_error("Cinderfall tile list exceeds 32-bit shader byte addressing");
                entry = static_cast<UINT>(end);
            }
            m_tiles.resize(end);
            if (end > header)
            {
                for (UINT i = Fracture::Count; i != 0; --i)
                    m_rects[i - 1].Visit(columns, [&](UINT tile) { m_tiles[--m_tiles[tile]] = i - 1; });
            }

            const auto shards = m_shardUpload.Write(spark, m_shards, "Cinderfall shards");
            const auto tiles = m_tileUpload.Write(spark, m_tiles, "Cinderfall tile lists");
            list->SetGraphicsRootShaderResourceView(1, shards);
            list->SetGraphicsRootShaderResourceView(2, tiles);
        }

      private:
        Fracture m_fracture;
        std::vector<Shard> m_shards = std::vector<Shard>(Fracture::Count);
        std::vector<TileRect> m_rects = std::vector<TileRect>(Fracture::Count);
        std::vector<UINT> m_tiles;
        Upload m_shardUpload, m_tileUpload;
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
            // Draw waits on the previous frame's fence before either upload is reused.
            m_shardPass.Bind(m_spark, m_list.Get(), time, m_options);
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
        ShardPass m_shardPass;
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
