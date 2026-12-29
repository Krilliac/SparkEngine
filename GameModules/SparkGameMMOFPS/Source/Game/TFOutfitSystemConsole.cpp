/**
 * @file TFOutfitSystemConsole.cpp
 * @brief TFOutfitSystem console commands (tf_outfit_*): registered from
 *        Initialize (TFRegionSystem pattern — the contended
 *        Console/TFCommands.cpp is never touched). Split from
 *        TFOutfitSystem.cpp; the shared helpers live in
 *        TFOutfitSystemInternal.h.
 */
#include "Game/TFOutfitSystem.h"

#include "Game/TFOutfitSystemInternal.h"
#include <Spark/NativeDiagnostics.h>

namespace Terrafront
{

    using namespace OutfitDetail;

    // ---------------------------------------------------------------------------
    // Console commands (registered from Initialize — TFRegionSystem pattern; the
    // contended Console/TFCommands.cpp is never touched)
    // ---------------------------------------------------------------------------

    void TFOutfitSystem::RegisterConsoleCommands()
    {
        if (m_cmdsRegistered)
            return;

        static constexpr auto joinArgs = [](const std::vector<std::string>& args, size_t first,
                                            size_t lastExclusive) -> std::string
        {
            std::string out;
            for (size_t i = first; i < lastExclusive && i < args.size(); ++i)
            {
                if (!out.empty())
                    out += ' ';
                out += args[i];
            }
            return out;
        };

        static constexpr auto memberByName = [](const TFOutfitSystem& system, const std::string& name,
                                                uint64_t& outCharId) -> bool
        {
            for (const MirrorMember& m : system.m_mirror.members)
            {
                if (EqualsNoCase(m.name, name))
                {
                    outCharId = m.charId;
                    return true;
                }
            }
            return false;
        };

        Spark::NativeDiagnostics::ConsoleRegisterCommand(
            m_ctx->engine, "tf_outfit_create",
            [](const std::vector<std::string>& args, void* userData) -> std::string
            {
                auto& self = *static_cast<TFOutfitSystem*>(userData);
                if (args.size() < 2)
                    return "usage: tf_outfit_create <name...> <tag>";
                const std::string tag = args.back();
                const std::string name = joinArgs(args, 0, args.size() - 1);
                if (!ValidateOutfitName(name))
                    return std::string("[TF] ") + OutfitResultText(TFOutfitResult::NameInvalid);
                if (!ValidateOutfitTag(tag))
                    return std::string("[TF] ") + OutfitResultText(TFOutfitResult::TagInvalid);
                self.ClientRequestCreate(name, tag);
                return "[TF] outfit create requested: '" + name + "' [" + tag + "]";
            },
            this, "Create an outfit: tf_outfit_create <name...> <tag>", "TERRAFRONT",
            "tf_outfit_create <name...> <tag>", false, this);

        Spark::NativeDiagnostics::ConsoleRegisterCommand(
            m_ctx->engine, "tf_outfit_invite",
            [](const std::vector<std::string>& args, void* userData) -> std::string
            {
                auto& self = *static_cast<TFOutfitSystem*>(userData);
                if (args.empty())
                    return "usage: tf_outfit_invite <character name...>";
                const std::string target = joinArgs(args, 0, args.size());
                self.ClientRequestInvite(target);
                return "[TF] outfit invite requested for '" + target + "'";
            },
            this, "Invite an online character to your outfit (Officer+)", "TERRAFRONT",
            "tf_outfit_invite <character name...>", false, this);

        Spark::NativeDiagnostics::ConsoleRegisterCommand(
            m_ctx->engine, "tf_outfit_accept",
            [](const std::vector<std::string>&, void* userData) -> std::string
            {
                auto& self = *static_cast<TFOutfitSystem*>(userData);
                if (!self.m_mirror.hasInvite)
                    return "[TF] no pending outfit invite";
                self.ClientRequestAccept();
                return "[TF] accepting invite to '" + self.m_mirror.inviteName + "'";
            },
            this, "Accept the pending outfit invite", "TERRAFRONT", "tf_outfit_accept", false, this);

        Spark::NativeDiagnostics::ConsoleRegisterCommand(
            m_ctx->engine, "tf_outfit_decline",
            [](const std::vector<std::string>&, void* userData) -> std::string
            {
                auto& self = *static_cast<TFOutfitSystem*>(userData);
                self.ClientRequestDecline();
                return "[TF] outfit invite declined";
            },
            this, "Decline the pending outfit invite", "TERRAFRONT", "tf_outfit_decline", false, this);

        Spark::NativeDiagnostics::ConsoleRegisterCommand(
            m_ctx->engine, "tf_outfit_leave",
            [](const std::vector<std::string>&, void* userData) -> std::string
            {
                auto& self = *static_cast<TFOutfitSystem*>(userData);
                self.ClientRequestLeave();
                return "[TF] outfit leave requested";
            },
            this, "Leave your outfit (leadership auto-passes; empty outfits disband)", "TERRAFRONT", "tf_outfit_leave",
            false, this);

        Spark::NativeDiagnostics::ConsoleRegisterCommand(
            m_ctx->engine, "tf_outfit_kick",
            [](const std::vector<std::string>& args, void* userData) -> std::string
            {
                auto& self = *static_cast<TFOutfitSystem*>(userData);
                if (args.empty())
                    return "usage: tf_outfit_kick <member name...>";
                const std::string target = joinArgs(args, 0, args.size());
                uint64_t charId = 0;
                if (!memberByName(self, target, charId))
                    return "[TF] '" + target + "' is not on your roster (open the outfit panel to sync)";
                self.ClientRequestKick(charId);
                return "[TF] kick requested for '" + target + "'";
            },
            this, "Kick an outfit member by name (Leader: anyone; Officer: members)", "TERRAFRONT",
            "tf_outfit_kick <member name...>", false, this);

        Spark::NativeDiagnostics::ConsoleRegisterCommand(
            m_ctx->engine, "tf_outfit_rank",
            [](const std::vector<std::string>& args, void* userData) -> std::string
            {
                auto& self = *static_cast<TFOutfitSystem*>(userData);
                if (args.size() < 2)
                    return "usage: tf_outfit_rank <member name...> <member|officer|leader>";
                const std::string rankStr = args.back();
                const std::string target = joinArgs(args, 0, args.size() - 1);
                TFOutfitRank rank;
                if (EqualsNoCase(rankStr, "member"))
                    rank = TFOutfitRank::Member;
                else if (EqualsNoCase(rankStr, "officer"))
                    rank = TFOutfitRank::Officer;
                else if (EqualsNoCase(rankStr, "leader"))
                    rank = TFOutfitRank::Leader;
                else
                    return "usage: tf_outfit_rank <member name...> <member|officer|leader>";
                uint64_t charId = 0;
                if (!memberByName(self, target, charId))
                    return "[TF] '" + target + "' is not on your roster";
                self.ClientRequestSetRank(charId, rank);
                return "[TF] rank change requested: '" + target + "' -> " + OutfitRankName(rank);
            },
            this, "Set an outfit member's rank (Leader only; 'leader' transfers leadership)", "TERRAFRONT",
            "tf_outfit_rank <member name...> <member|officer|leader>", false, this);

        Spark::NativeDiagnostics::ConsoleRegisterCommand(
            m_ctx->engine, "tf_outfit_disband",
            [](const std::vector<std::string>&, void* userData) -> std::string
            {
                auto& self = *static_cast<TFOutfitSystem*>(userData);
                self.ClientRequestDisband();
                return "[TF] outfit disband requested";
            },
            this, "Disband your outfit (Leader only)", "TERRAFRONT", "tf_outfit_disband", false, this);

        Spark::NativeDiagnostics::ConsoleRegisterCommand(
            m_ctx->engine, "tf_outfit_status",
            [](const std::vector<std::string>&, void* userData) -> std::string
            {
                auto& self = *static_cast<TFOutfitSystem*>(userData);
                std::string out;
                if (self.m_mirror.outfitId == 0)
                    out = "[TF] not in an outfit";
                else
                {
                    out = "[TF] outfit '" + self.m_mirror.name + "' [" + self.m_mirror.tag +
                          "] members=" + std::to_string(self.m_mirror.totalMembers) +
                          " yourRank=" + OutfitRankName(self.LocalRank());
                    for (const MirrorMember& m : self.m_mirror.members)
                        out += "\n  " + m.name + " (" + OutfitRankName(m.rank) + (m.online ? ", online)" : ")");
                }
                if (self.m_mirror.hasInvite)
                    out += "\n[TF] pending invite: '" + self.m_mirror.inviteName + "' [" + self.m_mirror.inviteTag +
                           "] from " + self.m_mirror.inviteFrom + " (tf_outfit_accept / tf_outfit_decline)";
                if (self.m_mirror.hasResult)
                    out += std::string("\n[TF] last op result: ") + OutfitResultText(self.m_mirror.lastResult);
                return out;
            },
            this, "Show your outfit roster, pending invite and last op result", "TERRAFRONT", "tf_outfit_status", false,
            this);

        Spark::NativeDiagnostics::ConsoleRegisterCommand(
            m_ctx->engine, "tf_outfit_leaderboard",
            [](const std::vector<std::string>&, void* userData) -> std::string
            {
                auto& self = *static_cast<TFOutfitSystem*>(userData);
                self.ClientRequestLeaderboard(); // refresh in flight; print what we have
                if (!self.m_lb.valid)
                    return "[TF] outfit leaderboard requested (re-run to see the snapshot)";
                std::string out = "[TF] outfit leaderboard (ISO week " + std::to_string(self.m_lb.weekKey) + ", " +
                                  std::to_string(self.m_lb.totalOutfits) + " outfits):";
                for (size_t i = 0; i < self.m_lb.rows.size(); ++i)
                {
                    const LbRow& r = self.m_lb.rows[i];
                    out += "\n  #" + std::to_string(r.rank) + " [" + r.tag + "] " + r.name +
                           "  weekly=" + std::to_string(r.weekly) + "  all-time=" + std::to_string(r.allTime);
                    if (static_cast<int>(i) == self.m_lb.yourIndex)
                        out += "  <- yours";
                }
                if (self.m_lb.rows.empty())
                    out += "\n  (no outfits yet)";
                return out;
            },
            this, "Fetch + print the outfit score leaderboard (kill +1, capture +10, alert win +100)", "TERRAFRONT",
            "tf_outfit_leaderboard", false, this);

        m_cmdsRegistered = true;
    }

} // namespace Terrafront
