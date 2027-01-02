/**
 * @file GameModuleLoader.h
 * @brief Loads game modules (DLLs/shared libraries) at runtime
 *
 * The GameModuleLoader is the engine-side mechanism for discovering and loading
 * game DLLs. It enforces canonical directory confinement, rejects traversal,
 * UNC paths, escaping symlinks/reparse points, and bare search-order names,
 * verifies .sparkabi / SparkGetModuleCompatibility ABI metadata before invoking
 * CreateGameModule, and invokes Shutdown() before DestroyGameModule on Unload().
 */

#pragma once

#include "IGameModule.h"
#include <filesystem>
#include <string>

class GameModuleLoader
{
  public:
    GameModuleLoader() = default;
    ~GameModuleLoader();

    GameModuleLoader(const GameModuleLoader&) = delete;
    GameModuleLoader& operator=(const GameModuleLoader&) = delete;

    /**
     * @brief Constrain module loads to reside strictly under @p directory.
     *
     * When set, any path (or symlink/reparse point target) resolving outside
     * the canonical form of @p directory is rejected before OS library mapping.
     */
    void SetAllowedDirectory(const std::filesystem::path& directory) { m_allowedDirectory = directory; }

    /** @brief Return the configured allowed module directory (empty = module parent dir). */
    const std::filesystem::path& GetAllowedDirectory() const { return m_allowedDirectory; }

    /**
     * @brief Require .sparkabi sidecar and SparkGetModuleCompatibility validation.
     *
     * Enabled by default (fail-closed). Even when disabled, any present .sparkabi
     * sidecar or exported SparkGetModuleCompatibility descriptor is still verified.
     */
    void SetRequireAbiVerification(bool require) { m_requireAbiVerification = require; }

    /** @brief Check whether mandatory ABI verification is active. */
    bool GetRequireAbiVerification() const { return m_requireAbiVerification; }

    /**
     * @brief Load a game module from a DLL/shared library
     * @param path Explicit path to the game module (e.g. "./SparkGame.dll" or "/abs/libSparkGame.so")
     * @return true if the module was validated, loaded, and exports were resolved
     */
    bool Load(const std::string& path);

    /**
     * @brief Attach an already-constructed in-process module instance (e.g. for unit tests).
     *
     * Unload() and Reload() drive the same Shutdown() -> DestroyGameModule lifecycle
     * (including the double-shutdown guard) as a dynamically loaded module.
     */
    bool AttachInProcessModule(IGameModule* module, DestroyGameModuleFn destroyFn, std::string modulePath = {});

    /**
     * @brief Unload the current game module and free the library
     *
     * Calls Shutdown() (at most once) and DestroyGameModule on the current
     * module instance before unmapping the shared library.
     */
    void Unload();

    /**
     * @brief Reload the game module (for hot-reload during development)
     *
     * Shuts down the current module once, unloads the DLL, reloads it, and
     * creates a new module instance. The caller must re-initialize the
     * new module after this call.
     *
     * @return true if reload succeeded
     */
    bool Reload();

    /** @brief Check if a game module is currently loaded */
    bool IsLoaded() const { return m_module != nullptr; }

    /** @brief Get the loaded game module instance */
    IGameModule* GetModule() const { return m_module; }

    /** @brief Get the path the module was loaded from */
    const std::string& GetModulePath() const { return m_modulePath; }

    /** @brief Return the diagnostic error message from the last failed Load()/Reload(). */
    const std::string& GetLastError() const { return m_lastError; }

  private:
    void* m_libraryHandle{nullptr};
    IGameModule* m_module{nullptr};
    CreateGameModuleFn m_createFn{nullptr};
    DestroyGameModuleFn m_destroyFn{nullptr};
    bool m_isShutDown{false};
    bool m_requireAbiVerification{true};
    std::filesystem::path m_allowedDirectory;
    std::string m_modulePath;
    std::string m_lastError;
};
