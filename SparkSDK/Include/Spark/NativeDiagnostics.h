/**
 * @file NativeDiagnostics.h
 * @brief Synchronous, engine-linked diagnostics for native modules.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <exception>
#include <source_location>

namespace Spark
{
    /// One static instance per protected call site. Registration, execution and
    /// generation verification are performed by the engine's integrity system.
    class NativeBranchGuard
    {
      public:
        explicit NativeBranchGuard(const char* name);

        template <class Action> void Run(Action action) const
        {
            const auto generation = RecordExecution();
            action();
            VerifyExecution(generation);
        }

      private:
        std::uint64_t RecordExecution() const;
        void VerifyExecution(std::uint64_t generation) const;
        const std::uint64_t m_id;
    };

    class NativeDiagnostics
    {
      public:
        /// The engine's fault policy decides whether to execute this update.
        /// The callable is borrowed only during the call and is never allocated.
        template <class Action> static void GuardedUpdate(const char* name, Action action)
        {
            RunGuarded(name, [](void* arg) { (*static_cast<Action*>(arg))(); }, &action);
        }

        /// Report an exception with the module call site and a stack trace.
        /// Unlike GuardedUpdate this does not change the retry counter.
        template <class Action>
        static void CatchAll(const char* category, Action action,
                             std::source_location site = std::source_location::current())
        {
            try
            {
                action();
            }
            catch (const std::exception& error)
            {
                ReportException(category, error.what(), site);
            }
            catch (...)
            {
                ReportException(category, nullptr, site);
            }
        }

        static bool CheckIndex(const char* expression, std::size_t index, std::size_t size,
                               std::source_location site = std::source_location::current());
        static std::uint64_t FaultCount();

      private:
        static void RunGuarded(const char* name, void (*invoke)(void*), void* argument);
        static void ReportException(const char* category, const char* error, std::source_location site);
    };
} // namespace Spark
