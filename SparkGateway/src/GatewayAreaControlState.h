/**
 * @file GatewayAreaControlState.h
 * @brief Codec for the area-control epoch state file LocalAreaControlService persists.
 *
 * LocalAreaControlService::LoadState decodes the file named by
 * [GatewayControl] epoch_state_file with ParseAreaControlState before the service
 * accepts a handoff phase, and SaveState writes it with SerializeAreaControlState.
 * The codec is pure (no sockets, keys or threads) so the SEC-120 fuzz target
 * (FuzzerTests/FuzzGatewayAreaControlState.cpp) drives exactly the reader the
 * server runs. Thread affinity: none.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace Spark::Gateway
{
    enum class AreaControlPhase : uint8_t
    {
        Prepare = 1,
        Transfer = 2,
        Commit = 3,
        Acknowledge = 4,
        Abort = 5,
        Probe = 6
    };

    /// Longest handoff session id the fence records.
    inline constexpr size_t kMaxAreaControlSessionIdBytes = 128;
    inline constexpr size_t kMaxAreaControlStateBytes = 8 * 1024 * 1024;
    inline constexpr size_t kMaxAreaControlSessions = 16384;

    /// The last applied phase of one handoff session. Area ids are Spark::Net::AreaID values
    /// (0 is Spark::Net::INVALID_AREA and never stored).
    struct AreaControlSessionFence
    {
        uint64_t epoch = 0;
        AreaControlPhase phase = AreaControlPhase::Abort;
        uint32_t sourceArea = 0;
        uint32_t targetArea = 0;
    };

    [[nodiscard]] constexpr bool IsResolvedAreaControlPhase(AreaControlPhase phase) noexcept
    {
        return phase == AreaControlPhase::Acknowledge || phase == AreaControlPhase::Abort;
    }

    /// Pure epoch fence check. An endpoint may miss handoffs between other areas, so a newer
    /// epoch need not continue from its last observed target. The authenticated coordinator
    /// supplies the current source; local fencing requires an increased epoch and a resolved
    /// prior operation before accepting another Prepare. No ownership or thread affinity.
    [[nodiscard]] constexpr bool CanBeginAreaControlEpoch(const AreaControlSessionFence& current, uint64_t epoch,
                                                          AreaControlPhase phase) noexcept
    {
        return epoch > current.epoch && phase == AreaControlPhase::Prepare && IsResolvedAreaControlPhase(current.phase);
    }

    using AreaControlSessions = std::unordered_map<std::string, AreaControlSessionFence>;

    /// Deterministically evict the lowest-(epoch, sessionId) resolved session so long-lived
    /// servers retain bounded state without refusing new sessions after kMaxAreaControlSessions
    /// lifetime handoffs. Active in-flight phases (Prepare/Transfer/Commit) are never evicted.
    [[nodiscard]] inline std::optional<std::pair<std::string, AreaControlSessionFence>>
    EvictOldestResolvedAreaControlSession(AreaControlSessions& sessions)
    {
        auto victim = sessions.end();
        for (auto it = sessions.begin(); it != sessions.end(); ++it)
        {
            if (!IsResolvedAreaControlPhase(it->second.phase))
                continue;
            if (victim == sessions.end() || it->second.epoch < victim->second.epoch ||
                (it->second.epoch == victim->second.epoch && it->first < victim->first))
            {
                victim = it;
            }
        }
        if (victim == sessions.end())
            return std::nullopt;
        std::pair<std::string, AreaControlSessionFence> removed{victim->first, victim->second};
        sessions.erase(victim);
        return removed;
    }

    /**
     * @brief Encode @p sessions as "v2" followed by one
     *        `<std::quoted session> <epoch> <phase> <source> <target>` line per session.
     */
    [[nodiscard]] std::string SerializeAreaControlState(const AreaControlSessions& sessions);

    /**
     * @brief Decode a state file. Whitespace-only text is an empty state.
     *
     * Every session is a non-empty id of at most kMaxAreaControlSessionIdBytes, recorded once,
     * with an epoch of at least 1, a phase from Prepare to Abort and non-zero areas. Every
     * number is plain unsigned decimal digits (no sign, no trailing text) within its type.
     * @return false on anything else; @p out is replaced only on success.
     */
    [[nodiscard]] bool ParseAreaControlState(std::string_view text, AreaControlSessions& out);
} // namespace Spark::Gateway
