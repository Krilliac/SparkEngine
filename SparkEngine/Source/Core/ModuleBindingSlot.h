/**
 * @file ModuleBindingSlot.h
 * @brief Game-thread function or pointer with overlapping owners during module reload.
 */
#pragma once

#include <algorithm>
#include <utility>
#include <vector>

namespace Spark
{
    /// The newest live binding wins. Removing the outgoing module must not
    /// erase its replacement. Removing a failed replacement restores the
    /// previous binding. Each owner must detach before its DLL is unmapped.
    template <typename Value> class ModuleBindingSlot
    {
      public:
        void Set(const void* owner, Value value)
        {
            Remove(owner);
            if (value)
            {
                m_bindings.push_back({owner, std::move(value)});
            }
        }

        void Remove(const void* owner)
        {
            std::erase_if(m_bindings, [owner](const Binding& binding) { return binding.owner == owner; });
        }

        const Value* Current() const { return m_bindings.empty() ? nullptr : &m_bindings.back().value; }

      private:
        struct Binding
        {
            const void* owner;
            Value value;
        };
        std::vector<Binding> m_bindings;
    };
} // namespace Spark
