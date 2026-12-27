/**
 * @file AdvancedConsoleCommands.cpp
 * @brief Complete console command integration for all advanced systems
 * @author Spark Engine Team
 * @date 2025
 *
 * This file provides comprehensive console integration for all the advanced
 * systems in the Spark Engine, now integrated into the main GraphicsEngine.
 */

#include "AdvancedConsoleCommands.h"
#include "Core/FPSLog.h"
#include <Spark/NativeTypes.h>
#include "FPSConsolePolicy.h"

#include <Spark/IConsole.h>
#include "Game/Game.h"
#include <Spark/NativeGraphics.h>
#include <Spark/NativePhysics.h>
#include <optional>
#include <sstream>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
    std::vector<std::string> g_advancedCommandNames;

    /// Registers through the host IConsole and remembers only the names the host accepted.
    class TrackedConsoleRegistrar
    {
      public:
        explicit TrackedConsoleRegistrar(Spark::IConsole& console) : m_console(console) {}

        void RegisterCommand(const std::string& name, Spark::IConsole::CommandHandler handler, std::string_view help,
                             std::string_view category = "General", std::string_view usage = "")
        {
            if (m_console.RegisterCommand(name, std::move(handler), help, category, usage))
            {
                g_advancedCommandNames.push_back(name);
            }
        }

      private:
        Spark::IConsole& m_console;
    };
} // namespace

namespace SparkConsole
{

    void UnregisterAdvancedCommands(Spark::IConsole& console)
    {
        for (const auto& commandName : g_advancedCommandNames)
        {
            console.UnregisterCommand(commandName);
        }
        g_advancedCommandNames.clear();
    }

    /**
 * @brief Register all advanced console commands for the unified GraphicsEngine
 */
    void RegisterAdvancedCommands(Spark::IConsole& hostConsole, Game* game, GraphicsEngine* engine)
    {
        if (engine == nullptr)
        {
            FPS_LOG_ERROR("{}: 'graphics' must not be null", __func__);
            return;
        }
        FPS_LOG_INFO("Registering advanced console commands");

        const Spark::NativeGraphics graphics(*engine);
        UnregisterAdvancedCommands(hostConsole);
        TrackedConsoleRegistrar console(hostConsole);

        // ========================================================================
        // TEXTURE SYSTEM COMMANDS (via GraphicsEngine)
        // ========================================================================

        console.RegisterCommand(
            "tex_list",
            [graphics](const std::vector<std::string>&) -> std::string
            {
                if (auto textureSystem = graphics.Textures())
                {
                    return textureSystem->List();
                }
                return "Texture system not available";
            },
            "List all loaded textures");

        console.RegisterCommand(
            "tex_info",
            [graphics](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                    return "Usage: tex_info <texture_name>";
                if (auto textureSystem = graphics.Textures())
                {
                    return textureSystem->GetInfo(args[0]);
                }
                return "Texture system not available";
            },
            "Get texture information");

        console.RegisterCommand(
            "tex_quality",
            [graphics](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                    return "Usage: tex_quality <quality>";
                if (auto textureSystem = graphics.Textures())
                {
                    textureSystem->SetQuality(args[0]);
                    return "Texture quality set to: " + args[0];
                }
                return "Texture system not available";
            },
            "Set texture quality (low/medium/high/ultra)");

        console.RegisterCommand(
            "tex_memory",
            [graphics](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                    return "Usage: tex_memory <mb>";
                if (auto textureSystem = graphics.Textures())
                {
                    // Casting a NaN, negative or out-of-range float to size_t is undefined.
                    const std::optional<float> mb = SparkFPS::ConsolePolicy::ParseFiniteFloat(args[0]);
                    constexpr float kMaxBudgetMb = 1024.0f * 1024.0f; // 1 TiB: far above any real budget.
                    if (!mb || *mb < 0.0f || *mb > kMaxBudgetMb)
                    {
                        return "Invalid number: " + args[0];
                    }
                    textureSystem->SetMemoryBudget(static_cast<size_t>(*mb));
                    return "Texture memory budget set to: " + args[0] + " MB";
                }
                return "Texture system not available";
            },
            "Set texture memory budget in MB");

        console.RegisterCommand(
            "hdr",
            [graphics](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                    return "Usage: hdr <on/off>";
                bool enabled = (args[0] == "on" || args[0] == "true" || args[0] == "1");
                graphics.SetHDR(enabled);
                return "HDR " + std::string(enabled ? "enabled" : "disabled");
            },
            "Enable/disable HDR");

        // ========================================================================
        // ASSET PIPELINE COMMANDS (via GraphicsEngine)
        // ========================================================================

        console.RegisterCommand(
            "asset_list",
            [graphics](const std::vector<std::string>&) -> std::string
            {
                if (auto assetPipeline = graphics.Assets())
                {
                    return assetPipeline->List();
                }
                return "Asset pipeline not available";
            },
            "List all loaded assets");

        console.RegisterCommand(
            "asset_load",
            [graphics](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                    return "Usage: asset_load <asset_path>";
                if (auto assetPipeline = graphics.Assets())
                {
                    bool success = assetPipeline->Load(args[0]);
                    return success ? "Asset loaded: " + args[0] : "Failed to load asset: " + args[0];
                }
                return "Asset pipeline not available";
            },
            "Load asset");

        // ========================================================================
        // PHYSICS SYSTEM COMMANDS (via GraphicsEngine)
        // ========================================================================

        console.RegisterCommand(
            "physics_list",
            [game](const std::vector<std::string>&) -> std::string
            {
                auto* context = game ? game->GetEngineContext() : nullptr;
                if (auto* physicsSystem = context ? context->GetPhysics() : nullptr)
                {
                    return Spark::NativePhysics(*physicsSystem).ListBodies();
                }
                return "Physics system not available";
            },
            "List all physics bodies");

        console.RegisterCommand(
            "gravity",
            [game](const std::vector<std::string>& args) -> std::string
            {
                if (args.size() < 3)
                    return "Usage: gravity <x> <y> <z>";
                auto* context = game ? game->GetEngineContext() : nullptr;
                if (auto* physicsSystem = context ? context->GetPhysics() : nullptr)
                {
                    const auto x = SparkFPS::ConsolePolicy::ParseFiniteFloat(args[0]);
                    const auto y = SparkFPS::ConsolePolicy::ParseFiniteFloat(args[1]);
                    const auto z = SparkFPS::ConsolePolicy::ParseFiniteFloat(args[2]);
                    if (!x || !y || !z)
                    {
                        return "Invalid number in arguments";
                    }
                    Spark::NativePhysics(*physicsSystem).SetGravity(*x, *y, *z);
                    return "Gravity set to: (" + args[0] + ", " + args[1] + ", " + args[2] + ")";
                }
                return "Physics system not available";
            },
            "Set gravity");

        // ========================================================================
        // UNIFIED GRAPHICS ENGINE COMMANDS
        // ========================================================================

        console.RegisterCommand(
            "render_stats",
            [graphics](const std::vector<std::string>&) -> std::string
            {
                auto stats = graphics.GetStatistics();
                return "FPS: " + std::to_string(stats.fps) + ", Frame Time: " + std::to_string(stats.frameTime) + "ms" +
                       ", Draw Calls: " + std::to_string(stats.drawCalls) +
                       ", Triangles: " + std::to_string(stats.triangles);
            },
            "Get rendering statistics");

        console.RegisterCommand(
            "render_quality",
            [graphics](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                    return "Usage: render_quality <low/medium/high/ultra>";
                graphics.SetQuality(args[0]);
                return "Render quality set to: " + args[0];
            },
            "Set render quality preset");

        console.RegisterCommand(
            "wireframe",
            [graphics](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                    return "Usage: wireframe <on/off>";
                bool enabled = (args[0] == "on" || args[0] == "true" || args[0] == "1");
                graphics.SetWireframe(enabled);
                return "Wireframe mode " + std::string(enabled ? "enabled" : "disabled");
            },
            "Enable/disable wireframe mode");

        console.RegisterCommand(
            "vsync",
            [graphics](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                    return "Usage: vsync <on/off>";
                bool enabled = (args[0] == "on" || args[0] == "true" || args[0] == "1");
                graphics.SetVSync(enabled);
                return "VSync " + std::string(enabled ? "enabled" : "disabled");
            },
            "Enable/disable VSync");

        console.RegisterCommand(
            "screenshot",
            [graphics](const std::vector<std::string>& args) -> std::string
            {
                std::string filename = (!args.empty()) ? args[0] : "screenshot.png";
                bool success = graphics.Screenshot(filename);
                return success ? "Screenshot saved: " + filename : "Failed to save screenshot";
            },
            "Take screenshot");

        // ========================================================================
        // SHADER SYSTEM COMMANDS
        // ========================================================================

        console.RegisterCommand(
            "shader_list",
            [graphics](const std::vector<std::string>&) -> std::string
            {
                (void)graphics;
                return "Use 'render_stats' for shader status. Shader list requires direct Shader* access.";
            },
            "List all loaded shaders");

        console.RegisterCommand(
            "shader_reload",
            [graphics](const std::vector<std::string>&) -> std::string
            {
                graphics.ReloadShaders();
                return "Shader reload triggered";
            },
            "Reload all shaders from disk");

        console.RegisterCommand(
            "shader_debug",
            [graphics](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                    return "Usage: shader_debug <on/off>";
                bool enabled = (args[0] == "on" || args[0] == "true" || args[0] == "1");
                // Toggle debug compilation through graphics engine settings
                graphics.SetDebugMode(enabled);
                return std::string("Shader debug mode ") + (enabled ? "enabled" : "disabled");
            },
            "Enable/disable shader debug compilation");

        // ========================================================================
        // COMPREHENSIVE METRICS COMMAND
        // ========================================================================

        console.RegisterCommand(
            "metrics",
            [graphics](const std::vector<std::string>&) -> std::string
            {
                std::stringstream ss;

                // Graphics metrics
                auto renderStats = graphics.GetStatistics();
                ss << "=== Unified Rendering System ===\n";
                ss << "FPS: " << renderStats.fps << "\n";
                ss << "Frame Time: " << renderStats.frameTime << "ms\n";
                ss << "Draw Calls: " << renderStats.drawCalls << "\n";
                ss << "Triangles: " << renderStats.triangles << "\n";
                ss << "Visible Objects: " << renderStats.visibleObjects << "/" << renderStats.totalObjects << "\n";

                // System information
                ss << graphics.GetSystemInfo();

                return ss.str();
            },
            "Get comprehensive system metrics");

        hostConsole.Print("Advanced console commands registered for unified GraphicsEngine", "SUCCESS");
    }

} // namespace SparkConsole
