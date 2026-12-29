/**
 * @file SparkConsole.h
 * @brief Thread-safe in-engine log sink and command registry
 *
 * SimpleConsole is the engine-side log sink and command registry. It does NOT
 * provide an interactive console UI — the external SparkConsole.exe process
 * handles interactive I/O via ConsoleProcessManager pipes.
 *
 * @see ConsoleVariable.h for the CVar system
 * @see ConsoleSink.h for Logger integration
 * @see ConsoleProcessManager.h for the SparkConsole.exe subprocess
 */

#pragma once
#include "../Core/Platform.h"
#include "Hash.h"
#include <string>
#include <string_view>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <functional>
#include <deque>
#include <mutex>
#include <map>
#include <chrono>
#include <cstdint>
#include <atomic>

namespace Spark
{

    // ========================================================================
    // Log Severity
    // ========================================================================

    enum class ConsoleSeverity : uint8_t
    {
        Trace,
        Debug,
        Info,
        Success,
        Warning,
        Error,
        Critical
    };

    /** @brief Convert severity enum to display string */
    const char* ConsoleSeverityToString(ConsoleSeverity severity);

    /** @brief Convert display string to severity enum (returns Info on unknown) */
    ConsoleSeverity StringToConsoleSeverity(const std::string& str);

    // ========================================================================
    // Command Permission Levels
    // ========================================================================

    enum class CommandPermission : uint8_t
    {
        Player = 0,    // Anyone
        Moderator = 1, // Can kick, mute, warn
        Admin = 2,     // Can ban, manage server
        Developer = 3  // Full access
    };

    /** @brief Convert permission level to display string */
    const char* CommandPermissionToString(CommandPermission permission);

    // ========================================================================
    // SimpleConsole — log sink and command registry
    // ========================================================================

    // Thread safety: Thread-safe. All public methods are mutex-protected.
    // Safe to call Log() from any thread.
    class SimpleConsole
    {
      public:
        using CommandHandler = std::function<std::string(const std::vector<std::string>&)>;

        struct LogEntry
        {
            std::string message;
            std::string type;
            std::string timestamp;
            ConsoleSeverity severity;
            uint64_t sequenceNumber;
        };

        struct CommandInfo
        {
            CommandHandler handler;
            std::string description;
            std::string category;
            std::string usage;
            uint64_t nameHash = 0;
            CommandPermission requiredPermission = CommandPermission::Player;
            /// Registrant token. Empty means the engine/host itself; game modules
            /// pass their module id so their commands can be removed as a set.
            std::string ownerId;
        };

        struct ConsoleStats
        {
            uint64_t totalLogsWritten = 0;
            uint64_t totalCommandsExecuted = 0;
            uint64_t totalCommandsFailed = 0;
            uint32_t registeredCommands = 0;
            uint32_t registeredAliases = 0;
        };

        static SimpleConsole& GetInstance();

        /**
         * @brief Cross-image singleton injection (Windows DLL modules).
         *
         * Game-module DLLs statically link SparkEngineLib, so without this
         * every DLL gets its OWN SimpleConsole and commands registered by a
         * module never reach the engine's console. ModuleManager injects the
         * host instance into each loaded module via the module's exported
         * SparkModuleInjectConsole(); after that, GetInstance() inside the
         * DLL returns the host console.
         */
        static void SetGlobalInstance(SimpleConsole* instance);

        /**
         * @brief Attribute implicit command registrations to one module image.
         *
         * ModuleManager uses this scope while invoking a module lifecycle
         * callback. Registrations made through the legacy overloads therefore
         * remain removable even when the module did not pass an explicit owner.
         */
        class ScopedRegistrationOwner final
        {
          public:
            ScopedRegistrationOwner(SimpleConsole& console, std::string ownerId);
            ~ScopedRegistrationOwner();

            ScopedRegistrationOwner(const ScopedRegistrationOwner&) = delete;
            ScopedRegistrationOwner& operator=(const ScopedRegistrationOwner&) = delete;

          private:
            SimpleConsole& m_console;
            std::unique_lock<std::recursive_mutex> m_lock;
            std::string m_previousOwner;
        };

        bool Initialize();
        [[nodiscard]] bool IsInitialized() const;
        void Shutdown();
        void Update();

        // Logging
        void Log(const std::string& message, const std::string& type = "INFO");
        void Log(ConsoleSeverity severity, const std::string& message);
        void LogInfo(const std::string& message);
        void LogWarning(const std::string& message);
        void LogError(const std::string& message);
        void LogSuccess(const std::string& message);
        void LogCritical(const std::string& message);
        void LogTrace(const std::string& message);
        void LogDebug(const std::string& message);

        // Commands
        //
        // Registration is not a silent overwrite: a name already registered by a
        // different owner is refused, and a re-registration by the same owner can
        // never lower the permission the command already requires. Every overload
        // returns true only when the handler in the registry is the one passed in.
        bool RegisterCommand(const std::string& name, CommandHandler handler, const std::string& description = "",
                             const std::string& category = "General", const std::string& usage = "");
        bool RegisterCommand(const std::string& name, CommandHandler handler, const std::string& description,
                             const std::string& category, const std::string& usage, CommandPermission permission);
        /**
         * @brief Register a command owned by a specific registrant.
         *
         * Game-module DLLs share the host console (see SetGlobalInstance), so a
         * module passes its module id here and ModuleManager removes the whole
         * set with UnregisterCommandsByOwner(moduleId) on unload and before a
         * hot-reload swap. That pairing is what keeps an unloaded module's
         * handlers — std::functions living in the module image — from outliving
         * the image, without erasing an identically named host command.
         *
         * @param ownerId Registrant token. Callers that are the host itself pass
         *        nothing (the empty token); every module MUST pass its own module
         *        id, because UnregisterCommandsByOwner() refuses the empty token
         *        rather than sweeping the host registry.
         */
        bool RegisterCommand(const std::string& name, CommandHandler handler, const std::string& description,
                             const std::string& category, const std::string& usage, CommandPermission permission,
                             const std::string& ownerId);
        /** Register a command whose arguments are redacted and scrubbed after dispatch.
         * Defaults to Admin permission; the existing player account entry points retain Player access.
         */
        bool RegisterSensitiveCommand(const std::string& name, CommandHandler handler,
                                      const std::string& description = "", const std::string& category = "General",
                                      const std::string& usage = "",
                                      CommandPermission permission = CommandPermission::Admin);
        bool UnregisterCommand(const std::string& name);
        /**
         * @brief Remove every command registered with this owner token.
         *
         * Called by the module host on unload and before a hot-reload swap. An
         * empty @p ownerId is refused (it is the engine's own token, so honouring
         * it would erase the whole host registry).
         *
         * @return Number of commands removed; 0 for an empty or unknown token.
         */
        size_t UnregisterCommandsByOwner(const std::string& ownerId);
        /** @brief Owner token of a registered command; empty for host commands and for unknown names. */
        std::string GetCommandOwner(const std::string& name) const;
        bool HasCommand(const std::string& name) const;
        bool ExecuteCommand(const std::string& commandLine);
        /**
         * @brief Form of @p commandLine that is safe to log or persist.
         *
         * Aliases are resolved first, so a line whose effective command is
         * sensitive (registered with RegisterSensitiveCommand) comes back as its
         * first typed token followed by `<arguments-redacted>`, the same form the
         * command history records. A line whose effective command is neither a
         * registered command nor a CVar is redacted the same way when it carries
         * arguments (fail closed: its credential command may not be loaded yet).
         * Any other line is returned unchanged.
         */
        std::string RedactSensitiveArguments(const std::string& commandLine) const;

        // Permission management
        void SetCurrentPermissionLevel(CommandPermission level);
        CommandPermission GetCurrentPermissionLevel() const;

        // Visibility (no-op stubs — external console handles its own window)
        void Show();
        void Hide();
        void Toggle();
        bool IsVisible() const { return m_visible.load(std::memory_order_relaxed); }
        void Clear();

        // Accessors
        std::vector<LogEntry> GetLogHistory() const;
        std::vector<std::string> GetCommandHistory() const;
        ConsoleStats GetStats() const;

        // Aliases
        void SetAlias(const std::string& alias, const std::string& command);
        void RemoveAlias(const std::string& alias);

      private:
        SimpleConsole() = default;
        ~SimpleConsole() = default;
        SimpleConsole(const SimpleConsole&) = delete;
        SimpleConsole& operator=(const SimpleConsole&) = delete;

        std::vector<std::string> ParseCommand(const std::string& commandLine) const;

        /// @brief Shared registration path for every RegisterCommand overload.
        bool RegisterCommandInternal(const std::string& name, CommandHandler handler, const std::string& description,
                                     const std::string& category, const std::string& usage,
                                     CommandPermission permission, const std::string& ownerId, bool sensitive);

        /// @brief Resolve aliases, tokenize the command line, and record in history.
        bool ParseCommandLine(const std::string& commandLine, std::string& outCommand,
                              std::vector<std::string>& outArgs);

        /// @brief Look up and execute a parsed command (CVar or registered handler).
        bool DispatchCommand(const std::string& command, const std::vector<std::string>& args);
        /// True when the command's arguments must never be retained (history, logs).
        bool IsSensitiveCommand(const std::string& command) const;
        /// Appends one entry to the recall history, evicting the oldest past MaxCommandHistory.
        void RecordCommandHistory(std::string entry);

        std::string GetTimestamp() const;
        std::string FindClosestCommand(const std::string& input) const;
        std::string ResolveAliases(const std::string& commandLine) const;

        std::unordered_map<std::string, CommandInfo> m_commands;
        // During transactional module reload, a replacement may register the
        // same command name before the outgoing image is unloaded. Keep the
        // previous image's handler here so a failed replacement can roll back
        // without allowing the outgoing OnUnload to remove the replacement.
        std::unordered_map<std::string, std::vector<CommandInfo>> m_shadowedCommands;
        // Retained across module unregister/reload windows so a known
        // credential command can never fall back to raw history recording.
        std::unordered_set<std::string> m_sensitiveCommandNames;
        std::deque<LogEntry> m_logHistory;
        std::deque<std::string> m_commandHistory;

        std::atomic<bool> m_initialized{false};
        std::atomic<bool> m_visible{true};

        mutable std::mutex m_logMutex;
        mutable std::mutex m_commandMutex;
        mutable std::mutex m_historyMutex;
        // Recursive because Initialize registers built-ins and handlers may
        // register/unregister commands while holding the lifecycle lease.
        mutable std::recursive_mutex m_lifecycleMutex;
        std::string m_registrationOwner;

        std::unordered_map<std::string, std::string> m_aliases;
#ifdef SPARK_SHIPPING
        std::atomic<CommandPermission> m_currentPermission{CommandPermission::Player};
#else
        std::atomic<CommandPermission> m_currentPermission{CommandPermission::Developer};
#endif

        std::atomic<uint64_t> m_logSequence{0};
        std::atomic<uint64_t> m_totalLogsWritten{0};
        std::atomic<uint64_t> m_totalCommandsExecuted{0};
        std::atomic<uint64_t> m_totalCommandsFailed{0};
        std::atomic<uint32_t> m_registeredCommands{0};
        std::atomic<uint32_t> m_registeredAliases{0};

        static constexpr size_t MaxLogHistory = 2000;
        static constexpr size_t MaxCommandHistory = 500;
    };

} // namespace Spark
