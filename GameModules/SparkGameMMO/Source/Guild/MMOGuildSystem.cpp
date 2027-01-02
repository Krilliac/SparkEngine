/**
 * @file MMOGuildSystem.cpp
 * @brief Guild creation, membership, permissions, and bank operations
 */

#include "MMOGuildSystem.h"
#include <Spark/ModuleLog.h>
#include <Spark/NativeDiagnostics.h>

#ifdef SPARK_HAS_IMGUI
#include <imgui.h>
#endif

#include <algorithm>
#include <limits>
#include <sstream>
#include <unordered_set>

namespace MMO
{

    bool MMOGuildSystem::Initialize(Spark::IEngineContext* context)
    {
        m_context = context;
        Spark::ModuleLog::Info(m_context, "MMO guild system initialized");
        Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO] Guild system initialized");
        return true;
    }

    void MMOGuildSystem::Shutdown()
    {
        m_guilds.clear();
    }

    void MMOGuildSystem::SetDefaultPermissions(Guild& guild)
    {
        guild.rankPermissions[static_cast<int>(GuildRank::Initiate)] = GuildPermission::None;
        guild.rankPermissions[static_cast<int>(GuildRank::Member)] = GuildPermission::None;
        guild.rankPermissions[static_cast<int>(GuildRank::Veteran)] = GuildPermission::OfficerChat;
        guild.rankPermissions[static_cast<int>(GuildRank::Officer)] =
            GuildPermission::Invite | GuildPermission::Kick | GuildPermission::EditMotd | GuildPermission::OfficerChat |
            GuildPermission::StartEvent;
        guild.rankPermissions[static_cast<int>(GuildRank::Leader)] = GuildPermission::All;
    }

    GuildPermission MMOGuildSystem::GetRankPerms(const Guild& guild, GuildRank rank) const
    {
        auto it = guild.rankPermissions.find(static_cast<int>(rank));
        return it != guild.rankPermissions.end() ? it->second : GuildPermission::None;
    }

    const GuildMember* MMOGuildSystem::FindMember(const Guild& guild, uint32_t playerId) const
    {
        for (const auto& m : guild.members)
        {
            if (m.playerId == playerId)
            {
                return &m;
            }
        }
        return nullptr;
    }

    Guild* MMOGuildSystem::GetGuildMut(uint32_t guildId)
    {
        auto it = m_guilds.find(guildId);
        return it != m_guilds.end() ? &it->second : nullptr;
    }

    uint32_t MMOGuildSystem::CreateGuild(const std::string& name, const std::string& tag, uint32_t founderId,
                                         const std::string& founderName)
    {
        if (name.empty() || static_cast<int>(m_guilds.size()) >= MAX_GUILDS || FindByName(name))
        {
            return 0;
        }

        Guild guild;
        guild.id = m_nextGuildId++;
        guild.name = name;
        guild.tag = tag;
        guild.leaderId = founderId;
        guild.motd = "Welcome to " + name + "!";
        SetDefaultPermissions(guild);

        GuildMember founder;
        founder.playerId = founderId;
        founder.name = founderName;
        founder.rank = GuildRank::Leader;
        founder.isOnline = true;
        guild.members.push_back(founder);
        AppendLog(guild, founderName + " founded the guild");

        uint32_t guildId = guild.id;
        Spark::ModuleLog::Info(m_context, "Guild created: {} [{}] (ID {})", name, tag, guildId);
        m_guilds[guildId] = std::move(guild);
        return guildId;
    }

    bool MMOGuildSystem::DisbandGuild(uint32_t guildId, uint32_t requesterId)
    {
        auto it = m_guilds.find(guildId);
        if (it == m_guilds.end() || it->second.leaderId != requesterId)
        {
            return false;
        }
        m_guilds.erase(it);
        return true;
    }

    bool MMOGuildSystem::InviteMember(uint32_t guildId, uint32_t inviterId, uint32_t newMemberId,
                                      const std::string& newMemberName)
    {
        auto* guild = GetGuildMut(guildId);
        if (!guild || guild->IsFull() || !HasPerm(guildId, inviterId, GuildPermission::Invite))
        {
            return false;
        }

        if (FindMember(*guild, newMemberId))
        {
            return false;
        }

        GuildMember m;
        m.playerId = newMemberId;
        m.name = newMemberName;
        m.rank = GuildRank::Initiate;
        m.isOnline = true;
        Spark::ModuleLog::Debug(m_context, "Guild member added: {} to guild {}", newMemberName, guildId);
        guild->members.push_back(m);
        AppendLog(*guild, newMemberName + " joined");
        return true;
    }

    bool MMOGuildSystem::RemoveMember(uint32_t guildId, uint32_t requesterId, uint32_t targetId)
    {
        auto* guild = GetGuildMut(guildId);
        if (!guild || targetId == guild->leaderId || !HasPerm(guildId, requesterId, GuildPermission::Kick))
        {
            return false;
        }

        auto it = std::find_if(guild->members.begin(), guild->members.end(),
                               [targetId](const GuildMember& m) { return m.playerId == targetId; });
        if (it == guild->members.end())
        {
            return false;
        }

        AppendLog(*guild, it->name + " was removed");
        guild->members.erase(it);
        return true;
    }

    bool MMOGuildSystem::PromoteMember(uint32_t guildId, uint32_t requesterId, uint32_t targetId)
    {
        auto* guild = GetGuildMut(guildId);
        if (!guild || !HasPerm(guildId, requesterId, GuildPermission::Promote))
        {
            return false;
        }

        for (auto& m : guild->members)
        {
            if (m.playerId == targetId && static_cast<int>(m.rank) < static_cast<int>(GuildRank::Officer))
            {
                m.rank = static_cast<GuildRank>(static_cast<int>(m.rank) + 1);
                AppendLog(*guild, m.name + " promoted to rank " + std::to_string(static_cast<int>(m.rank)));
                return true;
            }
        }
        return false;
    }

    bool MMOGuildSystem::DemoteMember(uint32_t guildId, uint32_t requesterId, uint32_t targetId)
    {
        auto* guild = GetGuildMut(guildId);
        if (!guild || targetId == guild->leaderId || !HasPerm(guildId, requesterId, GuildPermission::Promote))
        {
            return false;
        }

        for (auto& m : guild->members)
        {
            if (m.playerId == targetId && static_cast<int>(m.rank) > 0)
            {
                m.rank = static_cast<GuildRank>(static_cast<int>(m.rank) - 1);
                AppendLog(*guild, m.name + " demoted");
                return true;
            }
        }
        return false;
    }

    bool MMOGuildSystem::LeaveGuild(uint32_t guildId, uint32_t playerId)
    {
        auto* guild = GetGuildMut(guildId);
        if (!guild)
        {
            return false;
        }

        if (playerId == guild->leaderId && guild->members.size() > 1)
        {
            return false; // Must transfer leadership first
        }

        auto it = std::find_if(guild->members.begin(), guild->members.end(),
                               [playerId](const GuildMember& m) { return m.playerId == playerId; });
        if (it == guild->members.end())
        {
            return false;
        }

        AppendLog(*guild, it->name + " left");
        guild->members.erase(it);

        if (guild->members.empty())
        {
            m_guilds.erase(guildId);
        }

        return true;
    }

    bool MMOGuildSystem::SetMotd(uint32_t guildId, uint32_t requesterId, const std::string& motd)
    {
        auto* guild = GetGuildMut(guildId);
        if (!guild || !HasPerm(guildId, requesterId, GuildPermission::EditMotd))
        {
            return false;
        }
        guild->motd = motd;
        return true;
    }

    void MMOGuildSystem::AppendLog(Guild& guild, std::string entry)
    {
        guild.log.push_back(std::move(entry));
        if (guild.log.size() > MAX_LOG)
        {
            guild.log.erase(guild.log.begin(), guild.log.end() - MAX_LOG);
        }
    }

    bool MMOGuildSystem::DepositCurrency(uint32_t guildId, int amount)
    {
        auto* guild = GetGuildMut(guildId);
        if (!guild || amount <= 0)
        {
            return false;
        }
        guild->bankCurrency = static_cast<int>(
            std::min<int64_t>(static_cast<int64_t>(guild->bankCurrency) + amount, std::numeric_limits<int>::max()));
        return true;
    }

    bool MMOGuildSystem::WithdrawCurrency(uint32_t guildId, uint32_t requesterId, int amount)
    {
        auto* guild = GetGuildMut(guildId);
        if (!guild || amount <= 0 || !HasPerm(guildId, requesterId, GuildPermission::WithdrawBank))
        {
            return false;
        }
        if (guild->bankCurrency < amount)
        {
            return false;
        }
        guild->bankCurrency -= amount;
        return true;
    }

    const Guild* MMOGuildSystem::GetGuild(uint32_t guildId) const
    {
        auto it = m_guilds.find(guildId);
        return it != m_guilds.end() ? &it->second : nullptr;
    }

    const Guild* MMOGuildSystem::FindByName(const std::string& name) const
    {
        for (const auto& [id, g] : m_guilds)
        {
            if (g.name == name)
            {
                return &g;
            }
        }
        return nullptr;
    }

    bool MMOGuildSystem::HasPerm(uint32_t guildId, uint32_t playerId, GuildPermission perm) const
    {
        const auto* guild = GetGuild(guildId);
        if (!guild)
        {
            return false;
        }
        const auto* member = FindMember(*guild, playerId);
        if (!member)
        {
            return false;
        }
        return MMO::HasPermission(GetRankPerms(*guild, member->rank), perm);
    }

    std::vector<Guild> MMOGuildSystem::CaptureGuilds() const
    {
        std::vector<Guild> guilds;
        guilds.reserve(m_guilds.size());
        for (const auto& [id, guild] : m_guilds)
        {
            guilds.push_back(guild);
        }
        std::sort(guilds.begin(), guilds.end(), [](const Guild& a, const Guild& b) { return a.id < b.id; });
        return guilds;
    }

    bool MMOGuildSystem::RestoreGuilds(std::vector<Guild> guilds, uint32_t nextGuildId, std::string* error)
    {
        const auto fail = [this, error](const std::string& message)
        {
            if (error)
            {
                *error = message;
            }
            Spark::ModuleLog::Error(m_context, "Guild restore refused: {}", message);
            return false;
        };
        if (static_cast<int>(guilds.size()) > MAX_GUILDS)
        {
            return fail(std::to_string(guilds.size()) + " guilds exceed the limit of " + std::to_string(MAX_GUILDS));
        }

        std::unordered_map<uint32_t, Guild> restored;
        std::unordered_set<std::string> names;
        uint32_t next = std::max<uint32_t>(nextGuildId, 1);
        for (Guild& guild : guilds)
        {
            const std::string label = "guild " + std::to_string(guild.id);
            if (guild.id == 0 || guild.id == std::numeric_limits<uint32_t>::max() || restored.contains(guild.id))
            {
                return fail(label + ": invalid or duplicate ID");
            }
            if (guild.name.empty() || !names.insert(guild.name).second)
            {
                return fail(label + ": empty or duplicate name");
            }
            if (guild.members.empty() || guild.GetMemberCount() > guild.maxMembers)
            {
                return fail(label + ": no members or more than " + std::to_string(guild.maxMembers));
            }
            // Only within a guild: the running system lets one player found or
            // join several (mmo_guild_create always founds as player 1).
            std::unordered_set<uint32_t> memberIds;
            for (GuildMember& member : guild.members)
            {
                if (!memberIds.insert(member.playerId).second)
                {
                    return fail(label + ": player " + std::to_string(member.playerId) + " listed twice");
                }
                member.isOnline = false;
            }
            const GuildMember* leader = FindMember(guild, guild.leaderId);
            if (!leader || leader->rank != GuildRank::Leader)
            {
                return fail(label + ": leader " + std::to_string(guild.leaderId) + " is not its Leader-rank member");
            }
            if (guild.log.size() > MAX_LOG)
            {
                guild.log.erase(guild.log.begin(), guild.log.end() - MAX_LOG);
            }
            SetDefaultPermissions(guild);
            next = std::max(next, guild.id + 1);
            const uint32_t id = guild.id;
            restored.emplace(id, std::move(guild));
        }

        m_guilds = std::move(restored);
        m_nextGuildId = next;
        Spark::ModuleLog::Info(m_context, "Restored {} guilds (next guild ID {})", m_guilds.size(), m_nextGuildId);
        return true;
    }

    std::string MMOGuildSystem::GetGuildInfoString(uint32_t guildId) const
    {
        const auto* g = GetGuild(guildId);
        if (!g)
        {
            return "Guild not found";
        }
        std::ostringstream ss;
        ss << "Guild: " << g->name << " [" << g->tag << "]\n";
        ss << "MOTD: " << g->motd << "\n";
        ss << "Members: " << g->GetMemberCount() << "/" << g->maxMembers << "\n";
        ss << "Bank: " << g->bankCurrency << "g\n";
        for (const auto& m : g->members)
        {
            ss << "  " << m.name << " (Rank " << static_cast<int>(m.rank) << ")\n";
        }
        return ss.str();
    }

    std::string MMOGuildSystem::GetGuildListString() const
    {
        std::ostringstream ss;
        ss << "Guilds (" << m_guilds.size() << "):\n";
        for (const auto& [id, g] : m_guilds)
        {
            ss << "  [" << id << "] " << g.name << " - " << g.GetMemberCount() << " members\n";
        }
        return ss.str();
    }

    void MMOGuildSystem::RenderDebugUI()
    {
#ifdef SPARK_HAS_IMGUI
        if (ImGui::TreeNode("MMO Guild System"))
        {
            ImGui::Text("Guilds: %zu", m_guilds.size());
            for (const auto& [id, g] : m_guilds)
            {
                if (ImGui::TreeNode(g.name.c_str()))
                {
                    ImGui::Text("Tag: [%s]", g.tag.c_str());
                    ImGui::Text("Members: %d/%d", g.GetMemberCount(), g.maxMembers);
                    ImGui::Text("Bank: %d", g.bankCurrency);
                    ImGui::Text("MOTD: %s", g.motd.c_str());
                    ImGui::TreePop();
                }
            }
            ImGui::TreePop();
        }
#endif
    }

} // namespace MMO
