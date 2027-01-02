#pragma once

#include <atomic>

namespace Spark::Net
{
    /// A diagnostic counter with atomic live reads and independent value copies.
    /// Copying several counters is not a transaction across the group.
    template <typename T> struct SnapshotAtomic : std::atomic<T>
    {
        using std::atomic<T>::atomic;
        using std::atomic<T>::operator=;
        SnapshotAtomic(const SnapshotAtomic& other) noexcept : std::atomic<T>(other.load()) {}
        SnapshotAtomic& operator=(const SnapshotAtomic& other) noexcept
        {
            this->store(other.load());
            return *this;
        }
    };
} // namespace Spark::Net
