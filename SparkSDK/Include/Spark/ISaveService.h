/**
 * @file ISaveService.h
 * @brief Transactional saves for a host world and module profile.
 *
 * Game-thread contract. The host owns the service, which a module borrows for
 * one call. No arguments or callbacks are retained by reference. Content and
 * file operations can allocate and are intended for setup or explicit actions.
 */
#pragma once

#include <Spark/NativeTypes.h>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

class World;

namespace Spark
{
    /// Save format emitted by every writer in this build (N).
    /// v4 retains the v3 semantic payload and appends a standard CRC-32 trailer
    /// over every preceding byte for accidental-corruption detection.
    inline constexpr uint32_t kCurrentSaveVersion = 4;

    /// Oldest save format this build migrates and loads: exactly N-1 (owner decision
    /// OD-03). Older and newer files fail closed with a versioned diagnostic.
    inline constexpr uint32_t kOldestSupportedSaveVersion = kCurrentSaveVersion - 1;

    /// Lightweight metadata header attached to every save file.
    /// Written in the versioned binary save header and returned by slot-enumeration APIs.
    struct SaveMetadata
    {
        /// Human-readable name shown in the save-slot UI (e.g. "Before Boss Fight").
        std::string saveName;

        /// Internal scene/level identifier for reloading (e.g. "Level03").
        std::string sceneName;

        /// Player's class name at save time, for UI display only.
        std::string playerClass;

        /// Save format version. Writers replace with kCurrentSaveVersion; loaders accept
        /// kOldestSupportedSaveVersion..kCurrentSaveVersion and migrate in memory.
        uint32_t version = kCurrentSaveVersion;

        /// Unix timestamp (seconds since epoch) when the save was created.
        uint64_t timestamp = 0;

        /// Total accumulated play time in seconds at save time.
        float playTime = 0.0f;

        /// Path to a PNG/JPG screenshot for the slot thumbnail. Empty = placeholder.
        std::string screenshotPath;

        /// Player's health value at save time. Range: [0, maxHealth].
        float playerHealth = 0.0f;

        /// Player's armor/shield value at save time. Range: [0, maxArmor].
        float playerArmor = 0.0f;

        /// Player's world-space position at save time.
        DirectX::XMFLOAT3 playerPosition{0, 0, 0};

        /// Total enemy kills accumulated up to this save point.
        int playerKills = 0;

        /// Total player deaths accumulated up to this save point.
        int playerDeaths = 0;

        /// Slot identifier this metadata was read from (e.g. "slot1"). Never written to
        /// disk: slot-enumeration APIs populate it so a listed entry can be passed back
        /// to Load()/DeleteSave(). Empty for metadata that a caller built by hand.
        std::string slotName;
    };

    /// Load validates synchronously before replacing either the world or the output map.
    class ISaveService
    {
      public:
        virtual ~ISaveService() = default;
        using CustomStateValidator =
            std::function<bool(const std::unordered_map<std::string, std::string>& customState)>;
        virtual bool Save(const std::string& slotName, ::World& world, const SaveMetadata& metadata,
                          const std::unordered_map<std::string, std::string>& customState) = 0;
        virtual bool Load(const std::string& slotName, ::World& world,
                          std::unordered_map<std::string, std::string>& outCustomState,
                          const CustomStateValidator& customStateValidator) = 0;
        virtual std::vector<SaveMetadata> GetSaveSlots() const = 0;
        virtual bool SaveExists(const std::string& slotName) const = 0;
        virtual const std::string& GetSaveDirectory() const noexcept = 0;
    };
} // namespace Spark
