#pragma once

#include "CinderPipelines.h"
#include "Fracture.h"
#include "Rays.h"
#include "Graphics/RHI/D3D12/CinderGpuTimer.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>

namespace CinderDX12
{
    using Spark::RHI::D3D12::D3D12Device;
    using Texture = Spark::RHI::IRHITexture;

    inline ID3D12Resource* Resource(Texture& texture)
    {
        return static_cast<ID3D12Resource*>(texture.GetNativeHandle());
    }

    inline D3D12_CPU_DESCRIPTOR_HANDLE Rtv(Texture& texture)
    {
        return *static_cast<D3D12_CPU_DESCRIPTOR_HANDLE*>(texture.GetRenderTargetView());
    }

    inline std::unique_ptr<Texture> Target(D3D12Device& spark, const Options& opts, bool intermediate)
    {
        using namespace Spark::RHI;
        RHITextureDesc desc;
        desc.width = opts.width;
        desc.height = opts.height;
        desc.usage = RHITextureUsage::RenderTarget;
        if (intermediate)
        {
            desc.usage = desc.usage | RHITextureUsage::ShaderResource;
            desc.format = PixelFormat::R16G16B16A16_FLOAT;
        }
        auto texture = spark.CreateTexture(desc);
        if (!texture || !texture->GetNativeHandle() || !texture->GetRenderTargetView())
            throw std::runtime_error("Spark could not allocate Cinderfall offscreen texture");
        return texture;
    }

    inline void Transition(ID3D12GraphicsCommandList* list, ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
                           D3D12_RESOURCE_STATES after)
    {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
        list->ResourceBarrier(1, &barrier);
    }

    // All image passes execute in order on the direct queue. The two descriptor
    // tables are immutable so no CPU rewrite can race a frame in flight.
    struct Images
    {
        std::unique_ptr<Texture> color, motion;
        std::array<std::unique_ptr<Texture>, 2> history;
        ComPtr<ID3D12DescriptorHeap> views;
        D3D12_GPU_DESCRIPTOR_HANDLE table[2]{};

        Images(D3D12Device& spark, const Options& opts)
            : color(Target(spark, opts, true)), motion(Target(spark, opts, true)),
              history{Target(spark, opts, true), Target(spark, opts, true)}
        {
            auto* device = spark.GetD3D12Device();
            D3D12_DESCRIPTOR_HEAP_DESC desc{};
            desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            desc.NumDescriptors = 6;
            desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            Check(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&views)), "Create temporal descriptor heap");
            auto cpu = views->GetCPUDescriptorHandleForHeapStart();
            auto gpu = views->GetGPUDescriptorHandleForHeapStart();
            const auto step = device->GetDescriptorHandleIncrementSize(desc.Type);
            for (UINT i = 0; i < 2; ++i)
            {
                table[i] = gpu;
                for (auto* texture : {color.get(), motion.get(), history[i].get()})
                {
                    device->CreateShaderResourceView(Resource(*texture), nullptr, cpu);
                    cpu.ptr += step;
                    gpu.ptr += step;
                }
            }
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

    struct ShardUpload
    {
        std::unique_ptr<Spark::RHI::IRHIBuffer> buffer;

        explicit ShardUpload(D3D12Device& spark)
        {
            Spark::RHI::RHIBufferDesc desc;
            desc.size = Fracture::SampleCount * sizeof(Shard);
            desc.stride = sizeof(Shard);
            desc.usage = Spark::RHI::RHIBufferUsage::Structured;
            desc.access = Spark::RHI::RHIBufferAccess::Dynamic;
            desc.debugName = "Cinderfall shard poses";
            buffer = spark.CreateBuffer(desc);
            if (!buffer || !buffer->GetNativeHandle() || buffer->GetSize() < desc.size)
                throw std::runtime_error("Spark could not allocate shard poses");
        }

        void Write(D3D12Device& spark, const Shard* data)
        {
            void* mapped = spark.MapBuffer(buffer.get());
            if (!mapped)
                throw std::runtime_error("Spark could not map shard poses");
            std::memcpy(mapped, data, Fracture::SampleCount * sizeof(Shard));
            spark.UnmapBuffer(buffer.get());
        }

        D3D12_GPU_VIRTUAL_ADDRESS Address() const
        {
            return static_cast<ID3D12Resource*>(buffer->GetNativeHandle())->GetGPUVirtualAddress();
        }
    };

    // Spark's structured buffers do not request ALLOW_UNORDERED_ACCESS.
    inline ComPtr<ID3D12Resource> WritableBuffer(ID3D12Device* device, UINT words)
    {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width = sizeof(UINT) * words;
        buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1;
        buffer.SampleDesc.Count = 1;
        buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        buffer.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        ComPtr<ID3D12Resource> result;
        Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COMMON,
                                              nullptr, IID_PPV_ARGS(&result)),
              "Allocate compute output buffer");
        return result;
    }

    template <UINT Passes> class Commands
    {
      public:
        Spark::RHI::D3D12::CinderGpuTimer<Passes> timer;

        Commands(ID3D12Device* device, ID3D12CommandQueue* queue) : timer(device, queue), m_queue(queue)
        {
            const auto type = queue->GetDesc().Type;
            Check(device->CreateCommandAllocator(type, IID_PPV_ARGS(&m_allocator)), "Create command allocator");
            Check(device->CreateCommandList(0, type, m_allocator.Get(), nullptr, IID_PPV_ARGS(&m_list)), "Create list");
            Check(m_list->Close(), "Close list");
            Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)), "Create fence");
        }

        ~Commands()
        {
            // Also protect resources during unwinding after e.g. a failed disk write.
            if (m_fence->GetCompletedValue() < m_serial)
                m_fence->SetEventOnCompletion(m_serial, nullptr);
        }

        ID3D12GraphicsCommandList* Begin()
        {
            Check(m_allocator->Reset(), "Reset allocator");
            Check(m_list->Reset(m_allocator.Get(), nullptr), "Reset list");
            timer.Mark(m_list.Get());
            return m_list.Get();
        }

        void Submit()
        {
            timer.Resolve(m_list.Get());
            Check(m_list->Close(), "Close submission");
            ID3D12CommandList* lists[] = {m_list.Get()};
            m_queue->ExecuteCommandLists(1, lists);
            Check(m_queue->Signal(m_fence.Get(), m_serial + 1), "Signal GPU fence");
            ++m_serial;
        }

        void MakeConsumerWait(ID3D12CommandQueue* consumer) const
        {
            Check(consumer->Wait(m_fence.Get(), m_serial), "Wait for compute on direct queue");
        }

        void Complete() const
        {
            if (m_fence->GetCompletedValue() < m_serial)
                Check(m_fence->SetEventOnCompletion(m_serial, nullptr), "Wait for in-flight frame");
            if (m_fence->GetCompletedValue() != m_serial)
                throw std::runtime_error("Frame fence incomplete or device removed");
        }

      private:
        ID3D12CommandQueue* m_queue;
        ComPtr<ID3D12CommandAllocator> m_allocator;
        ComPtr<ID3D12GraphicsCommandList> m_list;
        ComPtr<ID3D12Fence> m_fence;
        UINT64 m_serial = 0;
    };

    inline UINT TileWords(const Options& o)
    {
        return ((o.width + 15) / 16) * ((o.height + 15) / 16) * Fracture::WordsPerTile;
    }

    struct Frame
    {
        UINT number = 0;
        ShardUpload current, previous;
        ComPtr<ID3D12Resource> tiles, particles;
        std::unique_ptr<Readback> capture;
        Rays rays;
        // Destroy commands first so their fences guard all the resources above.
        Commands<3> compute;
        Commands<4> direct;

        Frame(D3D12Device& spark, const Options& opts, Texture* output)
            : current(spark), previous(spark),
              tiles(WritableBuffer(spark.GetD3D12Device(), TileWords(opts) + Fracture::HitCapacity)),
              particles(WritableBuffer(spark.GetD3D12Device(), opts.width * opts.height)),
              compute(spark.GetD3D12Device(), spark.GetComputeQueue()),
              direct(spark.GetD3D12Device(), spark.GetDirectQueue())
        {
            if (output && !opts.benchmark)
                capture = std::make_unique<Readback>(spark, Resource(*output));
        }
    };
} // namespace CinderDX12
