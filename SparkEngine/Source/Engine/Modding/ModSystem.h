/**
 * @file ModSystem.h
 * @brief Plugin and modding SDK for user-created content
 * @author Spark Engine Team
 * @date 2025
 *
 * @details
 * Provides a mod loading and management system that allows user-created
 * content to be loaded at runtime. Mods can include scripts, assets,
 * entity definitions, and configuration overrides.
 *
 * ## Mod structure
 * ```
 * MyMod/
 *   ├── mod.json          (metadata: name, version, author, dependencies)
 *   ├── Scripts/          (AngelScript files)
 *   ├── Assets/           (meshes, textures, sounds)
 *   ├── Data/             (JSON config overrides)
 *   └── Preview.png       (mod preview image)
 * ```
 */

#pragma once

#include <memory>
#include <string>
#include <vector>
#include <unordered_map>
#include <functional>
#include <cstddef>
#include <cstdint>

namespace Spark
{
    class VirtualFileSystem;

    // =============================================================================
    // ModInfo
    // =============================================================================

    /**
 * @brief Metadata for a single mod.
 */
    struct ModInfo
    {
        std::string id;                        ///< Unique mod identifier
        std::string name;                      ///< Display name
        std::string author;                    ///< Mod author
        std::string version;                   ///< Semantic version string
        std::string description;               ///< Mod description
        std::string path;                      ///< Filesystem path to mod directory
        std::string previewImage;              ///< Path to preview image
        std::vector<std::string> dependencies; ///< IDs of required mods
        bool enabled = false;                  ///< Whether this mod is enabled
        bool loaded = false;                   ///< Whether this mod is currently loaded
        int loadOrder = 0;                     ///< Load priority (lower = earlier)
    };

    // =============================================================================
    // ModState
    // =============================================================================

    enum class ModState
    {
        Available, ///< Found on disk, not loaded
        Loading,   ///< Currently being loaded
        Active,    ///< Loaded and active
        Error,     ///< Failed to load
        Disabled   ///< Explicitly disabled by user
    };

    // =============================================================================
    // ModSystem
    // =============================================================================

    /**
 * @class ModSystem
 * @brief Discovers, loads, and manages game modifications.
 */
    class ModSystem
    {
      public:
        ModSystem();
        ~ModSystem() = default;

        /// @brief Bind a non-owning VFS for subsequent loads. Null restores EngineContext lookup.
        void SetVirtualFileSystem(VirtualFileSystem* vfs);

        /// @brief Release mod resources, callbacks and the VFS binding.
        void Shutdown();

        /**
     * @brief Scan a directory for available mods.
     * @details The mods directory is untrusted input. Thread affinity: game thread only
     *          (the editor's ModdingPanel calls it); ModSystem is not synchronized.
     *          Every manifest is parsed before anything is published: a mod id must be
     *          1-128 characters of [A-Za-z0-9._-] other than "." and "..", and an id that
     *          more than one directory declares is published from none of them. A rescan
     *          refreshes the manifest metadata (name, author, version, description,
     *          preview image, dependencies, path) of a known mod but never its load
     *          state: enabled, loaded, loadOrder and ModState are kept, so an Active mod
     *          stays Active and UnloadAll still unloads it. Mods absent from the
     *          directory stay registered. The mods root is held open for the whole scan
     *          and each manifest is opened relative to it without following links; the
     *          checks that decide acceptance are made on the opened handles, so a mod
     *          directory or mod.json swapped for a link after the path checks is refused
     *          rather than read through.
     * @param modsDirectory Path to scan (e.g. "Data/Mods/").
     * @return Number of mod ids this scan published.
     */
        size_t ScanForMods(const std::string& modsDirectory);

        /**
     * @brief Enable a mod by ID.
     * @param modId Mod identifier.
     * @return true if the mod was found and enabled.
     */
        bool EnableMod(const std::string& modId);

        /**
     * @brief Disable a mod by ID.
     * @param modId Mod identifier.
     */
        void DisableMod(const std::string& modId);

        /**
     * @brief Unload disabled mods, then load enabled mods in dependency order.
     * @return true if all mods loaded successfully.
     */
        bool LoadEnabledMods();

        /**
     * @brief Unload all mods.
     */
        void UnloadAll();

        /**
     * @brief Load a single mod.
     * @details Mounts Assets and top-level .spk files before notifying subscribers
     *          when a VFS is available. A mod that ships script content (a Scripts/
     *          directory or any .as file) is refused with ModState::Error, because no
     *          sandboxed mod-script loader exists and mod.allowScriptMods /
     *          mod.sandboxMods are not enforced.
     * @param modId Mod identifier.
     * @return true if the mod is now Active.
     */
        bool LoadMod(const std::string& modId);

        /**
     * @brief Unload a single mod.
     * @param modId Mod identifier.
     */
        void UnloadMod(const std::string& modId);

        // --- Query ---

        /** @brief Get all discovered mods. */
        std::vector<ModInfo> GetAllMods() const;

        /** @brief Get enabled mods. */
        std::vector<ModInfo> GetEnabledMods() const;

        /** @brief Get mod info by ID. */
        const ModInfo* GetModInfo(const std::string& modId) const;

        /** @brief Get mod state. */
        ModState GetModState(const std::string& modId) const;

        /** @brief Check if a mod is loaded and active. */
        bool IsModActive(const std::string& modId) const;

        // --- Load order ---

        /**
     * @brief Set the load order for enabled mods.
     * @param orderedModIds Mod IDs in desired load order.
     */
        void SetLoadOrder(const std::vector<std::string>& orderedModIds);

        /**
     * @brief Check if all dependencies for a mod are satisfied.
     * @param modId Mod to check.
     * @return true if all dependencies are enabled and available.
     */
        bool AreDependenciesMet(const std::string& modId) const;

        // --- Persistence ---

        /**
     * @brief Save mod configuration (enabled/disabled, load order) to file.
     * @param filePath Configuration file path.
     */
        bool SaveConfig(const std::string& filePath) const;

        /**
     * @brief Load mod configuration from file.
     * @param filePath Configuration file path.
     */
        bool LoadConfig(const std::string& filePath);

        // --- Callbacks ---

        /** @brief Register callback for mod load events. */
        void OnModLoaded(std::function<void(const std::string&)> callback);

        /** @brief Register callback for mod unload events. */
        void OnModUnloaded(std::function<void(const std::string&)> callback);

        // --- Console integration ---

        /** @brief Get mod system status (console integration). */
        std::string Console_GetStatus() const;

        /** @brief List all mods (console integration). */
        std::string Console_ListMods() const;

        // --- Test seam ---

        /**
     * @brief Install a probe ScanForMods calls for each candidate mod directory after the
     *        directory and its mod.json passed the path-level checks and immediately before
     *        the manifest is opened.
     * @details The probe receives the UTF-8 path of the mod directory. It exists so a test
     *          can replay a concurrent swap of the directory or its mod.json inside the
     *          check-to-use window deterministically instead of racing a second thread.
     *          Production code never installs one. Pass an empty function to remove it.
     */
        void SetManifestOpenProbeForTesting(std::function<void(const std::string&)> probe);

        /// Upper bound on a mod manifest or mod config file. A manifest is a hand-written
        /// document; 64 KB matches DynamicPluginHost's kMaximumMetadataBytes.
        static constexpr std::size_t kMaxManifestBytes = std::size_t{64} * std::size_t{1024};

      private:
        /// Parses manifest bytes already read from the mod directory. @p path only labels
        /// log messages; nothing is reopened by it.
        bool ParseModJson(const std::string& content, const std::string& path, ModInfo& info);

        struct MountSet;
        bool MountModResources(const ModInfo& mod);
        VirtualFileSystem* m_vfs = nullptr;
        std::unordered_map<std::string, std::shared_ptr<MountSet>> m_mounts;

        std::function<void(const std::string&)> m_manifestOpenProbe;
        std::unordered_map<std::string, ModInfo> m_mods;
        std::unordered_map<std::string, ModState> m_modStates;
        std::vector<std::function<void(const std::string&)>> m_loadCallbacks;
        std::vector<std::function<void(const std::string&)>> m_unloadCallbacks;
        std::string m_modsDirectory;
    };

} // namespace Spark
