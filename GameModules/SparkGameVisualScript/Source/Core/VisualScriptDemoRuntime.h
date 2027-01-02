/**
 * @file VisualScriptDemoRuntime.h
 * @brief Deterministic manifest and source binding helpers for the visual-script demo.
 */

#pragma once

#include <Spark/NativeDiagnostics.h>
#include <algorithm>

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Spark::VisualScriptDemo
{
    /// Preserve Unicode content roots at the SDK's UTF-8 boundary.
    inline std::string PathUtf8(const std::filesystem::path& path)
    {
        const auto text = path.generic_u8string();
        return {text.begin(), text.end()};
    }

    enum class RuntimeSupport
    {
        Ready,
        MissingCompiledSupport,
        MissingWorld,
        MissingScriptEngine,
    };

#ifdef SPARK_ANGELSCRIPT_SUPPORT
    inline constexpr bool AngelScriptCompiledIn = true;
#else
    inline constexpr bool AngelScriptCompiledIn = false;
#endif

    /** Evaluate the module's runtime prerequisites in a deterministic order. */
    inline constexpr RuntimeSupport EvaluateRuntimeSupport(bool compiledIn, bool hasWorld, bool hasScriptEngine)
    {
        if (!compiledIn)
            return RuntimeSupport::MissingCompiledSupport;
        if (!hasWorld)
            return RuntimeSupport::MissingWorld;
        if (!hasScriptEngine)
            return RuntimeSupport::MissingScriptEngine;
        return RuntimeSupport::Ready;
    }

    /** User-facing load contract; unsupported builds never advertise vs_* commands. */
    inline constexpr std::string_view RuntimeSupportMessage(RuntimeSupport support)
    {
        switch (support)
        {
        case RuntimeSupport::Ready:
            return "AngelScript runtime is ready";
        case RuntimeSupport::MissingCompiledSupport:
            return "AngelScript support is not compiled into SparkEngine; configure with "
                   "-DENABLE_ANGELSCRIPT=ON and provide the vendored SDK. Module load rejected; vs_* commands "
                   "are unavailable";
        case RuntimeSupport::MissingWorld:
            return "A live World is required. Module load rejected; vs_* commands are unavailable";
        case RuntimeSupport::MissingScriptEngine:
            return "An initialized AngelScript engine is required. Module load rejected; vs_* commands are "
                   "unavailable";
        }
        return "Unknown visual-script runtime state";
    }

    struct ScriptAsset
    {
        std::string_view className;
        std::string_view fileName;
        uint32_t instanceCount;
    };

    inline constexpr std::array<ScriptAsset, 5> ScriptManifest = {
        ScriptAsset{"PlayerController", "PlayerController.as", 1}, ScriptAsset{"Collectible", "Collectible.as", 5},
        ScriptAsset{"EnemyPatrol", "EnemyPatrol.as", 3},           ScriptAsset{"GameManager", "GameManager.as", 1},
        ScriptAsset{"HealthPickup", "HealthPickup.as", 1},
    };

    inline constexpr uint32_t ExpectedEntityCount = 11;

    /// Every sound name the shipped scripts pass to playSound(); OnLoad registers each with the AudioEngine.
    inline constexpr std::array<std::string_view, 5> SoundCues = {"coin_pickup", "enemy_attack", "health_pickup",
                                                                  "pickup_respawn", "victory_fanfare"};

    /**
     * Cue audio ships in the same content root as the scripts that request it:
     * `<root>/Assets/Audio/VisualScript/<cue>.wav` beside `<root>/Assets/Scripts/Generated`.
     * @param scriptRoot The directory DemoWorld::LoadScripts() selected (GetScriptRoot()).
     */
    inline std::filesystem::path SoundCuePath(const std::filesystem::path& scriptRoot, std::string_view cue)
    {
        return (scriptRoot / ".." / ".." / "Audio" / "VisualScript" / (std::string(cue) + ".wav")).lexically_normal();
    }

    inline constexpr std::string_view SelfEntityDeclaration = "uint selfEntity = 0;";

    /**
     * Script roots OnLoad searches, in priority order. Staged or packaged content beside the executable wins, so a
     * launch from another working directory still finds it; the working directory and the module's source tree
     * under either are development fallbacks.
     * @param executableDirectory RuntimePackage::GetExecutableDirectory(), or empty when unknown
     * @param workingDirectory    std::filesystem::current_path(), or empty when unknown
     */
    inline std::vector<std::filesystem::path> ScriptSearchPaths(const std::filesystem::path& executableDirectory,
                                                                const std::filesystem::path& workingDirectory)
    {
        const auto roots = NativeDiagnostics::ResolveContentRootsUtf8(
            "Assets/Scripts/Generated", PathUtf8(executableDirectory), PathUtf8(workingDirectory));
        std::vector<std::filesystem::path> searchPaths;
        for (const auto& root : roots)
            searchPaths.push_back(std::filesystem::u8path(root));
        if (!executableDirectory.empty())
        {
            searchPaths.push_back((executableDirectory / ".." / "share" / "SparkEngine" / "samples" /
                                   "SparkGameVisualScript" / "Assets" / "Scripts" / "Generated")
                                      .lexically_normal());
        }
        for (auto& devRoot :
             NativeDiagnostics::ResolveContentRootsUtf8("GameModules/SparkGameVisualScript/Assets/Scripts/Generated",
                                                        PathUtf8(executableDirectory), PathUtf8(workingDirectory)))
        {
            searchPaths.push_back(std::filesystem::u8path(devRoot));
        }
        return searchPaths;
    }

    using IsRegularFile = std::function<bool(const std::filesystem::path&)>;

    /** Select the first root containing the complete manifest, never a partial/duplicate mix. */
    inline std::optional<std::filesystem::path> SelectCompleteScriptRoot(
        std::span<const std::filesystem::path> candidates, const IsRegularFile& isRegularFile)
    {
        for (const auto& root : candidates)
        {
            bool complete = true;
            for (const auto& asset : ScriptManifest)
            {
                if (!isRegularFile(root / std::filesystem::path(asset.fileName)))
                {
                    complete = false;
                    break;
                }
            }
            if (complete)
                return root;
        }
        return std::nullopt;
    }

    /** Bind the generated script's single selfEntity declaration to its ECS entity. */
    inline std::optional<std::string> BindSelfEntity(std::string_view source, uint32_t entityId)
    {
        const size_t declaration = source.find(SelfEntityDeclaration);
        if (declaration == std::string_view::npos ||
            source.find(SelfEntityDeclaration, declaration + SelfEntityDeclaration.size()) != std::string_view::npos)
        {
            return std::nullopt;
        }

        std::string bound(source);
        bound.replace(declaration, SelfEntityDeclaration.size(), "uint selfEntity = " + std::to_string(entityId) + ";");
        return bound;
    }

    /** Reject invalid frame deltas and bound hitches so scripts remain deterministic and responsive. */
    inline float SanitizeDeltaTime(float deltaTime)
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
            return 0.0f;
        return (std::min)(deltaTime, 0.1f);
    }
} // namespace Spark::VisualScriptDemo
