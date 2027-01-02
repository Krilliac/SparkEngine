/**
 * @file LockFreeRingAllocator.h
 * @brief Lock-free ring buffer allocator for producer-consumer patterns
 *
 * Optimized for single-writer/multi-reader
 * patterns using relaxed atomics. Allocations include a size prefix for
 * O(1) deallocation. Ideal for per-frame render command data.
 */

#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <string>

namespace Spark
{

    /**
     * @brief Fixed-size ring buffer allocator with lock-free operation.
     *
     * Designed for producer-consumer threading: one thread allocates/writes,
     * other threads read. Uses memory_order_relaxed for minimal overhead.
     *
     * @tparam CapacityBytes Total ring buffer size in bytes (must be power of 2).
     */
    template <size_t CapacityBytes = (1 << 20)> // 1MB default
    class LockFreeRingAllocator
    {
      public:
        static_assert((CapacityBytes & (CapacityBytes - 1)) == 0, "Capacity must be power of 2");
        static constexpr size_t CAPACITY = CapacityBytes;
        static constexpr size_t MASK = CAPACITY - 1;
        static constexpr size_t HEADER_SIZE = sizeof(uint32_t); // Size prefix
        static constexpr uint32_t kWrapSkipSentinel = UINT32_MAX;
        static_assert(CAPACITY >= HEADER_SIZE + 16);

        LockFreeRingAllocator() : m_buffer(std::make_unique<uint8_t[]>(CAPACITY)) {}

        ~LockFreeRingAllocator() = default;

        LockFreeRingAllocator(const LockFreeRingAllocator&) = delete;
        LockFreeRingAllocator& operator=(const LockFreeRingAllocator&) = delete;

        /**
         * @brief Allocate a block of memory from the ring.
         *
         * @param size Requested allocation size in bytes.
         * @return Pointer to allocated memory, or nullptr if ring is full.
         */
        void* Allocate(size_t size)
        {
            if (size == 0 || size > CAPACITY - HEADER_SIZE - 8 || size >= kWrapSkipSentinel)
                return nullptr;
            size_t totalSize = size + HEADER_SIZE;
            size_t aligned = (totalSize + 7) & ~7; // 8-byte alignment

            size_t writePos = m_writePos.load(std::memory_order_relaxed);
            size_t readPos = m_readPos.load(std::memory_order_acquire);

            if (writePos < readPos)
                return nullptr;
            size_t used = writePos - readPos;
            if (used > CAPACITY || aligned > CAPACITY - used)
                return nullptr;

            size_t offset = writePos & MASK;

            // Handle wrap-around: if allocation would split, skip to start
            if (offset + aligned > CAPACITY)
            {
                size_t wastedSpace = CAPACITY - offset;
                if (wastedSpace > CAPACITY - used || aligned > CAPACITY - used - wastedSpace)
                    return nullptr;
                if (writePos > std::numeric_limits<size_t>::max() - wastedSpace)
                    return nullptr;
                if (aligned > std::numeric_limits<size_t>::max() - (writePos + wastedSpace))
                    return nullptr;
                // Mark padding separately from a real allocation.
                auto* skipHeader = reinterpret_cast<uint32_t*>(m_buffer.get() + offset);
                *skipHeader = kWrapSkipSentinel;
                writePos += wastedSpace;
                offset = 0;
            }

            // Write size prefix
            if (writePos > std::numeric_limits<size_t>::max() - aligned)
                return nullptr;
            auto* header = reinterpret_cast<uint32_t*>(m_buffer.get() + offset);
            *header = static_cast<uint32_t>(size);

            m_writePos.store(writePos + aligned, std::memory_order_release);
            m_totalAllocations.fetch_add(1, std::memory_order_relaxed);
            m_totalBytesAllocated.fetch_add(size, std::memory_order_relaxed);

            return m_buffer.get() + offset + HEADER_SIZE;
        }

        /**
         * @brief Advance the read position past one allocation.
         *
         * Must be called in allocation order (FIFO).
         */
        void Free()
        {
            size_t readPos = m_readPos.load(std::memory_order_acquire);
            for (;;)
            {
                const size_t writePos = m_writePos.load(std::memory_order_acquire);
                if (readPos >= writePos)
                    return;

                const size_t offset = readPos & MASK;
                const auto* header = reinterpret_cast<const uint32_t*>(m_buffer.get() + offset);
                const uint32_t size = *header;
                if (size == kWrapSkipSentinel)
                {
                    if (readPos > std::numeric_limits<size_t>::max() - (CAPACITY - offset))
                        return;
                    m_readPos.compare_exchange_weak(readPos, readPos + CAPACITY - offset, std::memory_order_acq_rel,
                                                    std::memory_order_acquire);
                    readPos = m_readPos.load(std::memory_order_acquire);
                    continue;
                }

                const size_t aligned = (static_cast<size_t>(size) + HEADER_SIZE + 7) & ~size_t(7);
                if (size == 0 || aligned > writePos - readPos)
                    return;
                if (readPos > std::numeric_limits<size_t>::max() - aligned)
                    return;
                if (m_readPos.compare_exchange_weak(readPos, readPos + aligned, std::memory_order_acq_rel,
                                                    std::memory_order_acquire))
                {
                    m_totalFrees.fetch_add(1, std::memory_order_relaxed);
                    return;
                }
            }
        }

        /**
         * @brief Reset the ring buffer (not thread-safe — call when idle).
         */
        void Reset()
        {
            m_writePos.store(0, std::memory_order_relaxed);
            m_readPos.store(0, std::memory_order_relaxed);
        }

        size_t GetUsedBytes() const
        {
            const size_t readPos = m_readPos.load(std::memory_order_acquire);
            const size_t writePos = m_writePos.load(std::memory_order_acquire);
            return writePos >= readPos ? (std::min)(writePos - readPos, CAPACITY) : 0;
        }

        size_t GetFreeBytes() const { return CAPACITY - GetUsedBytes(); }
        bool IsEmpty() const { return GetUsedBytes() == 0; }

        struct Metrics
        {
            uint64_t totalAllocations = 0;
            uint64_t totalFrees = 0;
            uint64_t totalBytesAllocated = 0;
            size_t currentUsed = 0;
        };

        Metrics GetMetrics() const
        {
            return {m_totalAllocations.load(), m_totalFrees.load(), m_totalBytesAllocated.load(), GetUsedBytes()};
        }

      private:
        std::unique_ptr<uint8_t[]> m_buffer;
        alignas(64) std::atomic<size_t> m_writePos{0};
        alignas(64) std::atomic<size_t> m_readPos{0};
        std::atomic<uint64_t> m_totalAllocations{0};
        std::atomic<uint64_t> m_totalFrees{0};
        std::atomic<uint64_t> m_totalBytesAllocated{0};
    };

} // namespace Spark
