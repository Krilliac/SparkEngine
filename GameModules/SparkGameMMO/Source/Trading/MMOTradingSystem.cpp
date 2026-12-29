/**
 * @file MMOTradingSystem.cpp
 * @brief Direct trading and auction house implementation
 */

#include "MMOTradingSystem.h"
#include "Engine/Security/MemoryIntegrity.h"
#include "Utils/SparkConsole.h"
#include "Utils/LogMacros.h"

#ifdef SPARK_HAS_IMGUI
#include <imgui.h>
#endif

#include <algorithm>
#include <limits>
#include <sstream>
#include <utility>

namespace MMO
{

    bool MMOTradingSystem::Initialize(Spark::IEngineContext* context)
    {
        m_context = context;
        SPARK_LOG_INFO(Spark::LogCategory::Game, "MMO trading system initialized");
        Spark::SimpleConsole::GetInstance().LogInfo("[MMO] Trading system initialized");
        return true;
    }

    void MMOTradingSystem::Update(float dt)
    {
        if (dt <= 0.0f)
        {
            return;
        }

        // Expire trade sessions
        for (auto it = m_trades.begin(); it != m_trades.end();)
        {
            auto& trade = it->second;
            if (trade.state == TradeState::Open || trade.state == TradeState::Proposed)
            {
                trade.timeout += dt;
                if (trade.timeout >= TRADE_TIMEOUT)
                {
                    trade.state = TradeState::Cancelled;
                    it = m_trades.erase(it);
                    continue;
                }
            }
            ++it;
        }

        // Expire auction listings
        for (auto& listing : m_listings)
        {
            if (!listing.sold && !listing.expired)
            {
                listing.timeRemaining -= dt;
                if (listing.timeRemaining <= 0.0f)
                {
                    listing.expired = true;
                    // If there was an escrowed bid on an escrowed item, the high bidder wins and seller receives proceeds
                    if (listing.itemEscrowed && listing.bidEscrowed && listing.currentBid > 0 &&
                        listing.highBidderId != 0)
                    {
                        listing.sold = true;
                        CreditPendingCurrency(listing.sellerId, listing.currentBid);
                        QueuePendingItem(listing.highBidderId, listing.itemDefId, listing.itemCount);
                        listing.bidEscrowed = false;
                        listing.itemEscrowed = false;
                    }
                    else
                    {
                        if (listing.bidEscrowed && listing.highBidderId != 0 && listing.currentBid > 0)
                        {
                            CreditPendingCurrency(listing.highBidderId, listing.currentBid);
                            listing.bidEscrowed = false;
                        }
                        if (listing.itemEscrowed)
                        {
                            // Unsold or unbacked-bid listing: return escrowed item stack to seller
                            QueuePendingItem(listing.sellerId, listing.itemDefId, listing.itemCount);
                            listing.itemEscrowed = false;
                        }
                    }
                }
            }
        }

        // Clean up settled (expired or sold) listings so MAX_LISTINGS never permanently wedges
        PruneSettledListings();
    }

    void MMOTradingSystem::Shutdown()
    {
        m_trades.clear();
        m_listings.clear();
        m_pendingCurrency.clear();
        m_pendingItems.clear();
    }

    // === Direct Trading ===

    uint32_t MMOTradingSystem::ProposeTrade(uint32_t initiatorId, uint32_t targetId)
    {
        if (initiatorId == 0 || targetId == 0 || initiatorId == targetId)
        {
            return 0;
        }

        TradeSession session;
        session.tradeId = m_nextTradeId++;
        session.sideA.playerId = initiatorId;
        session.sideB.playerId = targetId;
        session.state = TradeState::Proposed;
        uint32_t id = session.tradeId;
        SPARK_LOG_INFO(Spark::LogCategory::Game, "Trade proposed: ID %u (player %u -> player %u)", id, initiatorId,
                       targetId);
        m_trades[id] = std::move(session);
        return id;
    }

    bool MMOTradingSystem::AcceptTrade(uint32_t tradeId, uint32_t playerId)
    {
        auto* trade = GetTradeMut(tradeId);
        if (!trade || trade->state != TradeState::Proposed)
        {
            return false;
        }
        if (trade->sideB.playerId != playerId)
        {
            return false;
        }
        trade->state = TradeState::Open;
        return true;
    }

    bool MMOTradingSystem::CancelTrade(uint32_t tradeId, uint32_t playerId)
    {
        auto* trade = GetTradeMut(tradeId);
        if (!trade)
        {
            return false;
        }
        if (trade->sideA.playerId != playerId && trade->sideB.playerId != playerId)
        {
            return false;
        }
        SPARK_LOG_DEBUG(Spark::LogCategory::Game, "Trade cancelled: ID %u by player %u", tradeId, playerId);
        trade->state = TradeState::Cancelled;
        m_trades.erase(tradeId);
        return true;
    }

    bool MMOTradingSystem::AddTradeItem(uint32_t tradeId, uint32_t playerId, uint32_t itemDefId, int count)
    {
        if (itemDefId == 0 || count <= 0)
        {
            return false;
        }

        auto* trade = GetTradeMut(tradeId);
        if (!trade || trade->state != TradeState::Open)
        {
            return false;
        }

        TradeOffer* offer = nullptr;
        if (trade->sideA.playerId == playerId)
        {
            offer = &trade->sideA;
        }
        else if (trade->sideB.playerId == playerId)
        {
            offer = &trade->sideB;
        }
        if (!offer)
        {
            return false;
        }

        // Reset confirmation when items change
        offer->confirmed = false;
        trade->sideA.confirmed = false;
        trade->sideB.confirmed = false;

        offer->items.push_back({itemDefId, count});
        return true;
    }

    bool MMOTradingSystem::SetTradeCurrency(uint32_t tradeId, uint32_t playerId, int amount)
    {
        auto* trade = GetTradeMut(tradeId);
        if (!trade || trade->state != TradeState::Open || amount < 0)
        {
            return false;
        }

        if (trade->sideA.playerId == playerId)
        {
            trade->sideA.currency = amount;
            trade->sideA.confirmed = false;
            trade->sideB.confirmed = false;
        }
        else if (trade->sideB.playerId == playerId)
        {
            trade->sideB.currency = amount;
            trade->sideA.confirmed = false;
            trade->sideB.confirmed = false;
        }
        else
        {
            return false;
        }

        return true;
    }

    bool MMOTradingSystem::ConfirmTrade(uint32_t tradeId, uint32_t playerId)
    {
        auto* trade = GetTradeMut(tradeId);
        if (!trade || trade->state != TradeState::Open)
        {
            return false;
        }

        if (trade->sideA.playerId == playerId)
        {
            trade->sideA.confirmed = true;
        }
        else if (trade->sideB.playerId == playerId)
        {
            trade->sideB.confirmed = true;
        }
        else
        {
            return false;
        }

        if (trade->sideA.confirmed && trade->sideB.confirmed)
        {
            trade->state = TradeState::Locked;
        }

        return true;
    }

    bool MMOTradingSystem::ExecuteTrade(uint32_t tradeId, InventoryData& invA, InventoryData& invB,
                                        MMOInventorySystem& invSys)
    {
        // Memory integrity: bypassing trade state validation allows executing
        // trades that weren't confirmed, or re-executing completed trades (dupe)
        auto* trade = GetTradeMut(tradeId);
        SPARK_BRANCH_GUARD_BEGIN("mmo_trade_state_validation")
        if (!trade || trade->state != TradeState::Locked)
        {
            return false;
        }
        SPARK_BRANCH_GUARD_END("mmo_trade_state_validation")

        InventoryData nextA = invA;
        InventoryData nextB = invB;

        // Validate and remove each offered stack from its owner first. Working
        // on copies makes the whole exchange atomic if any later check fails.
        for (const auto& item : trade->sideA.items)
        {
            if (item.count <= 0 || invSys.RemoveItem(nextA, item.itemDefId, item.count) != item.count)
            {
                return false;
            }
        }

        for (const auto& item : trade->sideB.items)
        {
            if (item.count <= 0 || invSys.RemoveItem(nextB, item.itemDefId, item.count) != item.count)
            {
                return false;
            }
        }

        for (const auto& item : trade->sideA.items)
        {
            if (invSys.AddItem(nextB, item.itemDefId, item.count) != item.count)
            {
                return false;
            }
        }
        for (const auto& item : trade->sideB.items)
        {
            if (invSys.AddItem(nextA, item.itemDefId, item.count) != item.count)
            {
                return false;
            }
        }

        if (trade->sideA.currency < 0 || trade->sideB.currency < 0 || nextA.currency < trade->sideA.currency ||
            nextB.currency < trade->sideB.currency)
        {
            return false;
        }
        const int64_t currencyA = static_cast<int64_t>(nextA.currency) - trade->sideA.currency + trade->sideB.currency;
        const int64_t currencyB = static_cast<int64_t>(nextB.currency) - trade->sideB.currency + trade->sideA.currency;
        if (currencyA > std::numeric_limits<int>::max() || currencyB > std::numeric_limits<int>::max())
        {
            return false;
        }
        nextA.currency = static_cast<int>(currencyA);
        nextB.currency = static_cast<int>(currencyB);

        invA = std::move(nextA);
        invB = std::move(nextB);

        SPARK_LOG_INFO(Spark::LogCategory::Game, "Trade completed: ID %u", tradeId);
        trade->state = TradeState::Completed;
        m_trades.erase(tradeId);
        return true;
    }

    TradeSession* MMOTradingSystem::GetTradeMut(uint32_t tradeId)
    {
        auto it = m_trades.find(tradeId);
        return it != m_trades.end() ? &it->second : nullptr;
    }

    // === Auction House ===

    float MMOTradingSystem::GetDurationSeconds(AuctionDuration d) const
    {
        switch (d)
        {
        case AuctionDuration::Short:
            return 43200.0f; // 12 hours
        case AuctionDuration::Medium:
            return 86400.0f; // 24 hours
        case AuctionDuration::Long:
            return 172800.0f; // 48 hours
        default:
            return 86400.0f;
        }
    }

    void MMOTradingSystem::PruneSettledListings()
    {
        m_listings.erase(std::remove_if(m_listings.begin(), m_listings.end(),
                                        [](const AuctionListing& l) { return l.expired || l.sold; }),
                         m_listings.end());
    }

    void MMOTradingSystem::CreditPendingCurrency(uint32_t playerId, int amount)
    {
        if (playerId == 0 || amount <= 0)
        {
            return;
        }
        const int64_t total = static_cast<int64_t>(m_pendingCurrency[playerId]) + amount;
        m_pendingCurrency[playerId] = static_cast<int>(std::min<int64_t>(total, std::numeric_limits<int>::max()));
    }

    void MMOTradingSystem::QueuePendingItem(uint32_t playerId, uint32_t itemDefId, int count)
    {
        if (playerId == 0 || itemDefId == 0 || count <= 0)
        {
            return;
        }
        m_pendingItems[playerId].push_back({itemDefId, count});
    }

    int MMOTradingSystem::GetPendingCurrency(uint32_t playerId) const
    {
        auto it = m_pendingCurrency.find(playerId);
        return it != m_pendingCurrency.end() ? it->second : 0;
    }

    int MMOTradingSystem::ClaimPendingCurrency(uint32_t playerId, InventoryData& inv)
    {
        auto it = m_pendingCurrency.find(playerId);
        if (it == m_pendingCurrency.end() || it->second <= 0)
        {
            return 0;
        }
        const int64_t headroom = static_cast<int64_t>(std::numeric_limits<int>::max()) - inv.currency;
        const int claim = static_cast<int>(std::min<int64_t>(it->second, std::max<int64_t>(0, headroom)));
        inv.currency += claim;
        it->second -= claim;
        if (it->second <= 0)
        {
            m_pendingCurrency.erase(it);
        }
        return claim;
    }

    size_t MMOTradingSystem::GetPendingItemCount(uint32_t playerId) const
    {
        auto it = m_pendingItems.find(playerId);
        return it != m_pendingItems.end() ? it->second.size() : 0;
    }

    size_t MMOTradingSystem::ClaimPendingItems(uint32_t playerId, InventoryData& inv, MMOInventorySystem& invSys)
    {
        auto it = m_pendingItems.find(playerId);
        if (it == m_pendingItems.end())
        {
            return 0;
        }
        size_t delivered = 0;
        std::vector<ItemStack> remaining;
        for (const ItemStack& stack : it->second)
        {
            const int added = invSys.AddItem(inv, stack.itemDefId, stack.count);
            if (added >= stack.count)
            {
                ++delivered;
            }
            else
            {
                remaining.push_back({stack.itemDefId, stack.count - added});
            }
        }
        if (remaining.empty())
        {
            m_pendingItems.erase(it);
        }
        else
        {
            it->second = std::move(remaining);
        }
        return delivered;
    }

    uint32_t MMOTradingSystem::CreateListing(uint32_t sellerId, const std::string& sellerName, uint32_t itemDefId,
                                             int count, int startPrice, int buyoutPrice, AuctionDuration duration)
    {
        PruneSettledListings();
        if (static_cast<int>(m_listings.size()) >= MAX_LISTINGS || sellerId == 0 || sellerName.empty() ||
            itemDefId == 0 || count <= 0 || startPrice < 0 || buyoutPrice < 0 ||
            (buyoutPrice > 0 && buyoutPrice < startPrice))
        {
            return 0;
        }

        AuctionListing listing;
        listing.listingId = m_nextListingId++;
        listing.sellerId = sellerId;
        listing.sellerName = sellerName;
        listing.itemDefId = itemDefId;
        listing.itemCount = count;
        listing.startPrice = startPrice;
        listing.buyoutPrice = buyoutPrice;
        listing.currentBid = 0;
        listing.duration = duration;
        listing.timeRemaining = GetDurationSeconds(duration);

        uint32_t id = listing.listingId;
        m_listings.push_back(std::move(listing));
        return id;
    }

    uint32_t MMOTradingSystem::CreateListing(uint32_t sellerId, const std::string& sellerName, uint32_t itemDefId,
                                             int count, int startPrice, int buyoutPrice, AuctionDuration duration,
                                             InventoryData& sellerInv, MMOInventorySystem& invSys)
    {
        PruneSettledListings();
        if (static_cast<int>(m_listings.size()) >= MAX_LISTINGS || sellerId == 0 || sellerName.empty() ||
            itemDefId == 0 || count <= 0 || startPrice < 0 || buyoutPrice < 0 ||
            (buyoutPrice > 0 && buyoutPrice < startPrice))
        {
            return 0;
        }

        InventoryData nextInv = sellerInv;
        if (invSys.RemoveItem(nextInv, itemDefId, count) != count)
        {
            return 0;
        }
        sellerInv = std::move(nextInv);

        AuctionListing listing;
        listing.listingId = m_nextListingId++;
        listing.sellerId = sellerId;
        listing.sellerName = sellerName;
        listing.itemDefId = itemDefId;
        listing.itemCount = count;
        listing.startPrice = startPrice;
        listing.buyoutPrice = buyoutPrice;
        listing.currentBid = 0;
        listing.duration = duration;
        listing.timeRemaining = GetDurationSeconds(duration);
        listing.itemEscrowed = true;

        uint32_t id = listing.listingId;
        m_listings.push_back(std::move(listing));
        return id;
    }

    bool MMOTradingSystem::PlaceBid(uint32_t listingId, uint32_t bidderId, const std::string& bidderName, int amount)
    {
        for (auto& listing : m_listings)
        {
            if (listing.listingId == listingId && !listing.sold && !listing.expired)
            {
                if (amount <= listing.currentBid || amount < listing.startPrice)
                {
                    return false;
                }
                if (bidderId == 0 || listing.sellerId == bidderId)
                {
                    return false;
                }

                if (listing.bidEscrowed && listing.highBidderId != 0 && listing.currentBid > 0)
                {
                    CreditPendingCurrency(listing.highBidderId, listing.currentBid);
                }

                listing.currentBid = amount;
                listing.highBidderId = bidderId;
                listing.highBidderName = bidderName;
                listing.bidEscrowed = false;
                return true;
            }
        }
        return false;
    }

    bool MMOTradingSystem::PlaceBid(uint32_t listingId, uint32_t bidderId, const std::string& bidderName, int amount,
                                    InventoryData& bidderInv)
    {
        for (auto& listing : m_listings)
        {
            if (listing.listingId == listingId && !listing.sold && !listing.expired)
            {
                if (amount <= listing.currentBid || amount < listing.startPrice)
                {
                    return false;
                }
                if (bidderId == 0 || listing.sellerId == bidderId || bidderInv.currency < amount)
                {
                    return false;
                }

                bidderInv.currency -= amount;
                if (listing.bidEscrowed && listing.highBidderId != 0 && listing.currentBid > 0)
                {
                    CreditPendingCurrency(listing.highBidderId, listing.currentBid);
                }

                listing.currentBid = amount;
                listing.highBidderId = bidderId;
                listing.highBidderName = bidderName;
                listing.bidEscrowed = true;
                return true;
            }
        }
        return false;
    }

    bool MMOTradingSystem::Buyout(uint32_t listingId, uint32_t buyerId, InventoryData& buyerInv,
                                  MMOInventorySystem& invSys)
    {
        for (auto& listing : m_listings)
        {
            if (listing.listingId == listingId && !listing.sold && !listing.expired)
            {
                if (!listing.itemEscrowed || listing.buyoutPrice <= 0 || buyerId == 0 || listing.sellerId == buyerId)
                {
                    return false;
                }
                if (buyerInv.currency < listing.buyoutPrice)
                {
                    return false;
                }

                InventoryData completedInventory = buyerInv;
                if (invSys.AddItem(completedInventory, listing.itemDefId, listing.itemCount) != listing.itemCount)
                {
                    return false;
                }
                completedInventory.currency -= listing.buyoutPrice;
                buyerInv = std::move(completedInventory);

                // Refund any previously escrowed high bidder and credit seller proceeds
                if (listing.bidEscrowed && listing.highBidderId != 0 && listing.currentBid > 0)
                {
                    CreditPendingCurrency(listing.highBidderId, listing.currentBid);
                }
                CreditPendingCurrency(listing.sellerId, listing.buyoutPrice);

                listing.sold = true;
                listing.bidEscrowed = false;
                listing.itemEscrowed = false;
                listing.highBidderId = buyerId;
                listing.currentBid = listing.buyoutPrice;
                return true;
            }
        }
        return false;
    }

    bool MMOTradingSystem::CancelListing(uint32_t listingId, uint32_t sellerId)
    {
        for (auto it = m_listings.begin(); it != m_listings.end(); ++it)
        {
            if (it->listingId == listingId && it->sellerId == sellerId && it->currentBid == 0 && !it->sold)
            {
                if (it->itemEscrowed)
                {
                    QueuePendingItem(sellerId, it->itemDefId, it->itemCount);
                }
                m_listings.erase(it);
                return true;
            }
        }
        return false;
    }

    std::vector<const AuctionListing*> MMOTradingSystem::SearchListings(const std::string& term,
                                                                        const MMOInventorySystem& invSys) const
    {
        std::vector<const AuctionListing*> results;
        for (const auto& listing : m_listings)
        {
            if (listing.sold || listing.expired)
            {
                continue;
            }
            const auto* def = invSys.GetItem(listing.itemDefId);
            if (def && def->name.find(term) != std::string::npos)
            {
                results.push_back(&listing);
            }
        }
        return results;
    }

    std::string MMOTradingSystem::GetAuctionListString() const
    {
        std::ostringstream ss;
        int active = 0;
        for (const auto& l : m_listings)
        {
            if (!l.sold && !l.expired)
            {
                ++active;
            }
        }
        ss << "Auction House (" << active << " active listings):\n";
        for (const auto& l : m_listings)
        {
            if (l.sold || l.expired)
            {
                continue;
            }
            ss << "  [" << l.listingId << "] Item#" << l.itemDefId << " x" << l.itemCount
               << " - Start: " << l.startPrice << " Buyout: " << l.buyoutPrice << " Bid: " << l.currentBid << "\n";
        }
        return ss.str();
    }

    void MMOTradingSystem::RenderDebugUI()
    {
#ifdef SPARK_HAS_IMGUI
        if (ImGui::TreeNode("MMO Trading System"))
        {
            ImGui::Text("Active Trades: %zu", m_trades.size());
            ImGui::Text("Auction Listings: %zu", m_listings.size());

            if (ImGui::TreeNode("Auction House"))
            {
                for (const auto& l : m_listings)
                {
                    if (l.sold || l.expired)
                    {
                        continue;
                    }
                    ImGui::Text("[%u] Item#%u x%d | Start:%d Buyout:%d Bid:%d by %s", l.listingId, l.itemDefId,
                                l.itemCount, l.startPrice, l.buyoutPrice, l.currentBid,
                                l.highBidderName.empty() ? "none" : l.highBidderName.c_str());
                }
                ImGui::TreePop();
            }
            ImGui::TreePop();
        }
#endif
    }

} // namespace MMO
