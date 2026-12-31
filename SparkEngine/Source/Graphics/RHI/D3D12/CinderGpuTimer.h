#pragma once

#ifdef _WIN32
#include <d3d12.h>
#include <wrl/client.h>

#include <array>
#include <stdexcept>

namespace Spark::RHI::D3D12
{
    /// Render thread only. Own one per in-flight command list and queue. Mark the
    /// boundaries of adjacent passes, resolve on that list and read only after
    /// its submission fence completes. No per-frame allocations or CPU waits.
    template <UINT Passes> class CinderGpuTimer
    {
      public:
        CinderGpuTimer(ID3D12Device* device, ID3D12CommandQueue* queue)
        {
            static_assert(Passes > 0);
            const auto type = queue->GetDesc().Type;
            if ((type != D3D12_COMMAND_LIST_TYPE_DIRECT && type != D3D12_COMMAND_LIST_TYPE_COMPUTE) ||
                FAILED(queue->GetTimestampFrequency(&m_frequency)) || !m_frequency)
                throw std::runtime_error("D3D12 queue has no usable timestamp clock");

            D3D12_QUERY_HEAP_DESC queries{};
            queries.Count = Passes + 1;
            queries.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
            if (FAILED(device->CreateQueryHeap(&queries, IID_PPV_ARGS(&m_queries))))
                throw std::runtime_error("D3D12 timestamp query allocation failed");

            D3D12_HEAP_PROPERTIES readback{};
            readback.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC buffer{};
            buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            buffer.Width = sizeof(UINT64) * queries.Count;
            buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1;
            buffer.SampleDesc.Count = 1;
            buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            if (FAILED(device->CreateCommittedResource(&readback, D3D12_HEAP_FLAG_NONE, &buffer,
                                                       D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                       IID_PPV_ARGS(&m_readback))))
                throw std::runtime_error("D3D12 timestamp readback allocation failed");
        }

        void Mark(ID3D12GraphicsCommandList* list)
        {
            if (m_count > Passes || m_resolved)
                throw std::logic_error("D3D12 timestamp capacity exceeded or frame still in flight");
            list->EndQuery(m_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, m_count++);
        }

        void Resolve(ID3D12GraphicsCommandList* list)
        {
            if (m_count < 2 || m_resolved)
                throw std::logic_error("D3D12 timestamps require at least one complete pass");
            list->ResolveQueryData(m_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, m_count, m_readback.Get(), 0);
            m_resolved = true;
        }

        // Caller supplies the expected number of passes to catch missing marks.
        [[nodiscard]] std::array<double, Passes> ReadMilliseconds(UINT expected)
        {
            if (!m_resolved || expected != m_count - 1)
                throw std::logic_error("Incomplete D3D12 timestamp coverage");
            const D3D12_RANGE bytes{0, sizeof(UINT64) * m_count};
            void* data = nullptr;
            if (FAILED(m_readback->Map(0, &bytes, &data)) || !data)
                throw std::runtime_error("Cannot map D3D12 timestamps");
            const auto* ticks = static_cast<const UINT64*>(data);
            std::array<double, Passes> elapsed{};
            bool valid = true;
            for (UINT i = 0; i < expected; ++i)
            {
                valid &= ticks[i + 1] >= ticks[i];
                elapsed[i] = static_cast<double>(ticks[i + 1] - ticks[i]) * 1000.0 / static_cast<double>(m_frequency);
            }
            valid &= ticks[expected] > ticks[0];
            const D3D12_RANGE noWrites{};
            m_readback->Unmap(0, &noWrites);
            m_count = 0;
            m_resolved = false;
            if (!valid)
                throw std::runtime_error("Invalid D3D12 timestamp sequence");
            return elapsed;
        }

      private:
        Microsoft::WRL::ComPtr<ID3D12QueryHeap> m_queries;
        Microsoft::WRL::ComPtr<ID3D12Resource> m_readback;
        UINT64 m_frequency = 0;
        UINT m_count = 0;
        bool m_resolved = false;
    };
} // namespace Spark::RHI::D3D12
#endif
