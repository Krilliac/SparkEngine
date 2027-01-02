/**
 * @file TransientBufferAllocator.h
 * @brief Per-frame bump allocator for transient vertex/index data
 *
 * Provides fast, linear allocation of vertex and index buffer space
 * for per-frame dynamic geometry (particles, debug lines, UI, decals).
 * The entire buffer is reset each frame with a single Map/Discard.
 *
 * Inspired by bgfx's transient buffer system.
 *
 * Usage:
 * @code
 *   allocator.BeginFrame(device);
 *   auto alloc = allocator.AllocateVertices(vertexCount, sizeof(Vertex));
 *   memcpy(alloc.data, vertices, vertexCount * sizeof(Vertex));
 *   allocator.FinalizeUploads();
 *   // ... bind alloc.buffer at alloc.offsetBytes for drawing ...
 *   allocator.EndFrame(device);
 * @endcode
 *
 * @see IRHIDevice, IRHIBuffer
 *
 * Render-thread only. The device must wait for a reused frame slot before BeginFrame.
 */

#pragma once

#include "RHIDevice.h"
#include <cstdint>
#include <array>
#include <memory>

namespace Spark::RHI
{

    /**
     * @brief Result of a transient buffer allocation.
     */
    struct TransientAllocation
    {
        IRHIBuffer* buffer = nullptr; ///< The underlying GPU buffer
        void* data = nullptr;         ///< CPU-writable pointer (valid until FinalizeUploads)
        uint32_t offsetBytes = 0;     ///< Byte offset within the buffer
        uint32_t sizeBytes = 0;       ///< Byte size of this allocation
        bool valid = false;           ///< True if allocation succeeded
        uint32_t stride = 0;
    };

    /**
     * @brief Per-frame linear allocator for transient vertex and index buffers.
     *
     * Two slots match the fenced Vulkan and D3D12 backends. The second buffer
     * pair is allocated on first use. Each slot retains its stride ranges.
     */
    class TransientBufferAllocator
    {
      public:
        /**
         * @param vertexBudget  Maximum vertex buffer bytes per frame (default 4 MB).
         * @param indexBudget   Maximum index buffer bytes per frame (default 2 MB).
         */
        explicit TransientBufferAllocator(uint32_t vertexBudget = 4 * 1024 * 1024,
                                          uint32_t indexBudget = 2 * 1024 * 1024)
            : m_vertexBudget(vertexBudget), m_indexBudget(indexBudget)
        {
        }

        ~TransientBufferAllocator() { Shutdown(nullptr); }

        /**
         * @brief Create the underlying GPU buffers. Call once at startup.
         * @return true on success.
         */
        bool Initialize(IRHIDevice* device)
        {
            Shutdown(nullptr);
            if (!device || !CreateBuffers(device, m_frames[0]))
            {
                return false;
            }
            m_device = device;
            return true;
        }

        void Shutdown(IRHIDevice*)
        {
            FinalizeUploads();
            m_frames = {};
            m_device = nullptr;
            m_frameIndex = 0;
            m_active = false;
        }

        void BeginFrame(IRHIDevice* device)
        {
            if (!device || device != m_device)
            {
                return;
            }
            if (m_active)
            {
                EndFrame(device);
            }

            auto& frame = m_frames[m_frameIndex];
            m_vertexOffset = m_indexOffset = 0;
            m_active = true;
            if (!frame.vertices && !CreateBuffers(device, frame))
            {
                return;
            }
            frame.vertexBindings.ranges.clear();
            frame.indexBindings.ranges.clear();
            m_vertexMapped = static_cast<uint8_t*>(device->MapBuffer(frame.vertices.get()));
            m_indexMapped = static_cast<uint8_t*>(device->MapBuffer(frame.indices.get()));
        }

        /// Finish CPU writes before binding. Repeated calls (including EndFrame) are harmless.
        void FinalizeUploads()
        {
            auto& frame = m_frames[m_frameIndex];
            if (m_vertexMapped)
            {
                m_device->UnmapBuffer(frame.vertices.get());
            }
            if (m_indexMapped)
            {
                m_device->UnmapBuffer(frame.indices.get());
            }
            m_vertexMapped = m_indexMapped = nullptr;
        }

        void EndFrame(IRHIDevice*)
        {
            FinalizeUploads();
            if (m_active)
            {
                m_frameIndex = (m_frameIndex + 1) % MAX_FRAMES_IN_FLIGHT;
            }
            m_active = false;
        }

        TransientAllocation AllocateVertices(uint32_t vertexCount, uint32_t vertexStride)
        {
            if (!HasVertexSpace(vertexCount, vertexStride))
            {
                return {};
            }
            return Allocate(m_frames[m_frameIndex].vertices.get(), m_vertexMapped, m_vertexOffset, vertexCount,
                            vertexStride);
        }

        TransientAllocation AllocateIndices(uint32_t indexCount, uint32_t indexStride = sizeof(uint32_t))
        {
            if (!HasIndexSpace(indexCount, indexStride))
            {
                return {};
            }
            return Allocate(m_frames[m_frameIndex].indices.get(), m_indexMapped, m_indexOffset, indexCount,
                            indexStride);
        }

        bool HasVertexSpace(uint32_t vertexCount, uint32_t vertexStride) const
        {
            return m_vertexMapped && Fits(m_vertexOffset, m_vertexBudget, vertexCount, vertexStride);
        }

        bool HasIndexSpace(uint32_t indexCount, uint32_t indexStride = sizeof(uint32_t)) const
        {
            return m_indexMapped && Fits(m_indexOffset, m_indexBudget, indexCount, indexStride);
        }

        /** @brief Bytes used so far this frame for vertices. */
        uint32_t GetVertexBytesUsed() const { return m_vertexOffset; }

        /** @brief Bytes used so far this frame for indices. */
        uint32_t GetIndexBytesUsed() const { return m_indexOffset; }

        /** @brief Total vertex buffer budget in bytes. */
        uint32_t GetVertexBudget() const { return m_vertexBudget; }

        /** @brief Total index buffer budget in bytes. */
        uint32_t GetIndexBudget() const { return m_indexBudget; }

      private:
        struct Frame
        {
            TransientBindings vertexBindings;
            TransientBindings indexBindings;
            std::unique_ptr<IRHIBuffer> vertices;
            std::unique_ptr<IRHIBuffer> indices;
        };

        bool CreateBuffers(IRHIDevice* device, Frame& frame)
        {
            RHIBufferDesc desc;
            desc.size = m_vertexBudget;
            desc.stride = 1; // Byte arena. Bindings use the actual stride at their offset.
            desc.usage = RHIBufferUsage::Vertex;
            desc.access = RHIBufferAccess::Dynamic;
            desc.debugName = "TransientVertexBuffer";
            auto vertices = device->CreateBuffer(desc);
            desc.size = m_indexBudget;
            desc.stride = sizeof(uint32_t);
            desc.usage = RHIBufferUsage::Index;
            desc.debugName = "TransientIndexBuffer";
            auto indices = device->CreateBuffer(desc);
            if (!vertices || !indices)
            {
                return false;
            }
            frame.vertexBindings.owner = frame.indexBindings.owner = this;
            vertices->m_bindings = &frame.vertexBindings;
            indices->m_bindings = &frame.indexBindings;
            frame.vertices = std::move(vertices);
            frame.indices = std::move(indices);
            return true;
        }

        static uint64_t Align(uint32_t offset) { return (uint64_t{offset} + 15) & ~uint64_t{15}; }

        static bool Fits(uint32_t offset, uint32_t budget, uint32_t count, uint32_t stride)
        {
            const uint64_t size = uint64_t{count} * stride;
            return size != 0 && size <= budget && Align(offset) + size <= budget;
        }

        // Fits has bounded both the aligned start and end to the 32-bit budget.
        static TransientAllocation Allocate(IRHIBuffer* buffer, uint8_t* mapped, uint32_t& offset, uint32_t count,
                                            uint32_t stride)
        {
            const auto start = static_cast<uint32_t>(Align(offset));
            const auto size = static_cast<uint32_t>(uint64_t{count} * stride);
            auto& ranges = buffer->m_bindings->ranges;
            if (ranges.empty() || ranges.back().stride != stride)
            {
                ranges.push_back({start, stride});
            }
            offset = start + size;
            return {buffer, mapped + start, start, size, true, stride};
        }

        static constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 2;
        std::array<Frame, MAX_FRAMES_IN_FLIGHT> m_frames;
        IRHIDevice* m_device = nullptr;
        uint32_t m_frameIndex = 0;
        bool m_active = false;
        uint8_t* m_vertexMapped = nullptr;
        uint8_t* m_indexMapped = nullptr;

        uint32_t m_vertexOffset = 0;
        uint32_t m_indexOffset = 0;

        uint32_t m_vertexBudget = 0;
        uint32_t m_indexBudget = 0;
    };

    inline void TransientBindings::FinalizeUploads()
    {
        owner->FinalizeUploads();
    }

} // namespace Spark::RHI
