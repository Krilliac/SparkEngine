#pragma once

#include <Spark/NativeDiagnostics.h>

#include <cstdint>
#include <memory>
#include <string_view>

namespace ARPG
{
    // Game-thread only, noncopyable and nonmovable. Borrows the World and owns its probe generation.
    // Track allocates at entity creation. Restored-copy enumeration allocates only during explicit rebuild.
    // One generation per presentation system. Only the host entities retain
    // the lifetime token, so the last probe also invalidates a destroyed World.
    class SceneOwner
    {
      public:
        SceneOwner() = default;
        SceneOwner(const SceneOwner&) = delete;
        SceneOwner& operator=(const SceneOwner&) = delete;

        ::World* WorldIfAlive() const { return m_alive && *m_alive ? m_world : nullptr; }

        void Track(::World& world, uint32_t id)
        {
            auto token = m_token.lock();
            if (!token)
            {
                m_world = &world;
                m_alive = std::make_shared<bool>(true);
                // Live allocations are distinct even in overlapping module DLLs.
                m_nonce = reinterpret_cast<uintptr_t>(m_alive.get());
                token = Spark::NativeDiagnostics::WorldCreateLifetimeToken(m_alive);
                m_token = token;
            }
            Spark::NativeDiagnostics::WorldAttachOwnerProbe(world, id, m_nonce, token);
            // Runtime-only metadata distinguishes a live generation from an unowned save-file copy.
            Spark::NativeDiagnostics::WorldEnsureCustomComponent<bool>(world, id, LiveOwnerKey, true);
        }

        bool Owns(uint32_t id) const
        {
            return WorldIfAlive() && Spark::NativeDiagnostics::WorldIsOwnedByNonce(*m_world, id, m_nonce);
        }

        bool HasForeignMainCamera() const
        {
            return WorldIfAlive() && Spark::NativeDiagnostics::WorldHasForeignMainCamera(*m_world, m_nonce);
        }

        void Destroy(uint32_t id) const
        {
            if (WorldIfAlive())
            {
                (void)Spark::NativeDiagnostics::WorldDestroyOwnedByNonce(*m_world, id, m_nonce);
            }
        }

        /// Rebuilds may retire unowned serialized copies in the same World while preserving live generations.
        void RetireRestoredCopies(::World& world, std::string_view name, bool prefix) const
        {
            // A real load replaces the registry and releases every probe in the old generation.
            if (&world != m_world || WorldIfAlive())
            {
                return;
            }
            for (const uint32_t id : Spark::NativeDiagnostics::WorldFindEntitiesByNamePrefix(world, name))
            {
                if ((prefix || Spark::NativeDiagnostics::WorldGetEntityName(world, id) == name) &&
                    !Spark::NativeDiagnostics::WorldHasCustomComponent<bool>(world, id, LiveOwnerKey))
                {
                    Spark::NativeDiagnostics::WorldDestroyEntity(world, id);
                }
            }
        }

        void Reset()
        {
            m_world = nullptr;
            m_alive.reset();
            m_token.reset();
            m_nonce = 0;
        }

      private:
        static constexpr std::string_view LiveOwnerKey = "ARPG.LiveSceneOwner";
        ::World* m_world = nullptr;
        std::shared_ptr<bool> m_alive;
        std::weak_ptr<Spark::NativeWorldLifetimeToken::element_type> m_token;
        uint64_t m_nonce = 0;
    };
} // namespace ARPG
