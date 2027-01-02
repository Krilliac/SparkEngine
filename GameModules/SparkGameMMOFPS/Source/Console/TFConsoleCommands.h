/**
 * @file TFConsoleCommands.h
 * @brief Module-owned host command callbacks. Register on load and clear before subsystem teardown.
 */
#pragma once

#include <deque>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Spark
{
    class IEngineContext;
}

namespace Terrafront
{
    class TFConsoleCommands
    {
      public:
        using Handler = std::function<std::string(const std::vector<std::string>&)>;

        void RegisterCommand(std::string_view name, Handler handler, std::string_view description,
                             std::string_view category, std::string_view usage, bool sensitive = false);
        void Bind(Spark::IEngineContext* context, const void* owner)
        {
            m_context = context;
            m_owner = owner;
        }
        bool Empty() const { return m_commands.empty(); }
        void Clear();

      private:
        struct Command
        {
            std::string name;
            Handler handler;
        };
        // push_back keeps addresses stable while the host holds the callback user data.
        std::deque<Command> m_commands;
        Spark::IEngineContext* m_context = nullptr;
        const void* m_owner = nullptr;
    };
} // namespace Terrafront
