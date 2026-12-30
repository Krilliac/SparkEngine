/**
 * @file VisualScriptDemoWorld.cpp
 * @brief Fail-fast script validation, entity spawn and rollback for the visual-script demo.
 */

#include "VisualScriptDemoWorld.h"

#include "VisualScriptDemoRuntime.h"
#include "VisualScriptGraphMetrics.h"
#include "Spark/ModuleLog.h"
#include <Spark/NativeDiagnostics.h>
#include <Spark/IEngineContext.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace Spark::VisualScriptDemo
{
    namespace
    {
        struct Socket
        {
            float x, z;
        };
        constexpr Socket CoinSocket(std::size_t index)
        {
            return {-10.0f + static_cast<float>(index) * 5.0f, 8.0f + static_cast<float>(index % 2) * 4.0f};
        }

        /// 1-based line number of a byte offset inside a script source.
        size_t LineOfOffset(std::string_view source, size_t offset)
        {
            return 1 + static_cast<size_t>(std::count(source.begin(), source.begin() + offset, '\n'));
        }

        /**
         * Per-entity modules are compiled from the file source with only the
         * selfEntity declaration rewritten in place, so module line numbers map
         * 1:1 onto the file. Rewrite "<module>:<line>" locations to name the file.
         */
        std::string LocateInFile(std::string diagnostic, const std::string& moduleName, const std::string& filePath)
        {
            const std::string moduleLocation = moduleName + ":";
            const std::string fileLocation = filePath + ":";
            for (size_t at = diagnostic.find(moduleLocation); at != std::string::npos;
                 at = diagnostic.find(moduleLocation, at + fileLocation.size()))
            {
                diagnostic.replace(at, moduleLocation.size(), fileLocation);
            }
            return diagnostic;
        }
    } // namespace

    DemoWorld::DemoWorld(World& world, AngelScriptEngine& scriptEngine, Spark::IEngineContext* context)
        : m_world(world), m_scriptEngine(scriptEngine), m_context(context)
    {
    }

    DemoWorld::~DemoWorld()
    {
        DestroyEntities();
        NativeDiagnostics::BindScriptWorld(nullptr, this);
    }

    void DemoWorld::Fail(const std::string& message)
    {
        m_lastError = message;
        Spark::ModuleLog::Error(m_context, "[VisualScript] {}", message);
    }

    bool DemoWorld::LoadScripts(std::span<const std::filesystem::path> searchPaths)
    {
        m_lastError.clear();
        m_scriptSources.clear();
        m_scriptRoot.clear();
        m_graphSummaries.clear();
        m_reloadSummary.clear();

        const auto root = SelectCompleteScriptRoot(searchPaths,
                                                   [](const std::filesystem::path& path)
                                                   {
                                                       std::error_code error;
                                                       return std::filesystem::is_regular_file(path, error);
                                                   });
        if (!root)
        {
            // Name, for every searched root, the manifest files it lacks so the operator can see
            // where the engine looked and what to restore.
            std::string missing;
            for (const auto& candidate : searchPaths)
            {
                std::error_code error;
                if (!std::filesystem::is_directory(candidate, error))
                {
                    missing += (missing.empty() ? "" : "; ") + PathUtf8(candidate) + " (no such directory)";
                    continue;
                }
                for (const auto& asset : ScriptManifest)
                {
                    const auto path = candidate / std::filesystem::path(asset.fileName);
                    if (!std::filesystem::is_regular_file(path, error))
                    {
                        missing += (missing.empty() ? "" : "; ") + PathUtf8(path);
                    }
                }
            }
            Fail("Could not find a complete five-script asset set; missing: " + (missing.empty() ? "?" : missing));
            return false;
        }

        std::unordered_map<std::string, std::string> sources;
        if (!ReadAndValidateScripts(*root, sources))
        {
            return false;
        }

        m_scriptRoot = *root;
        m_scriptSources = std::move(sources);
        RefreshGraphSummaries(m_scriptRoot, m_scriptSources);
        Spark::ModuleLog::Info(m_context, "[VisualScript] Validated 5 visual scripts from {}", PathUtf8(m_scriptRoot));
        return true;
    }

    void DemoWorld::RefreshGraphSummaries(const std::filesystem::path& root,
                                          const std::unordered_map<std::string, std::string>& sources)
    {
        m_graphSummaries.clear();
        m_graphSummaries.reserve(ScriptManifest.size());
        const std::filesystem::path graphDir = (root / ".." / ".." / "Graphs").lexically_normal();

        for (const auto& asset : ScriptManifest)
        {
            ScriptGraphSummary summary;
            summary.className = std::string(asset.className);
            summary.fileName = std::string(asset.fileName);
            summary.configuredInstances = asset.instanceCount;

            if (const auto srcIt = sources.find(summary.className); srcIt != sources.end())
            {
                const std::string& code = srcIt->second;
                summary.sourceLineCount = 1u + static_cast<uint32_t>(std::count(code.begin(), code.end(), '\n'));
                summary.hasOnStart = code.find("void Start(") != std::string::npos;
                summary.hasOnUpdate = code.find("void Update(") != std::string::npos;

                std::string ops;
                const auto appendOp = [&ops](bool present, const char* label)
                {
                    if (!present)
                    {
                        return;
                    }
                    if (!ops.empty())
                    {
                        ops += ", ";
                    }
                    ops += label;
                };
                appendOp(code.find("getKey") != std::string::npos, "Input");
                appendOp(code.find("setPosition") != std::string::npos, "Transform");
                appendOp(code.find("setHealth") != std::string::npos, "Health");
                appendOp(code.find("playSound") != std::string::npos, "Audio");
                appendOp(code.find("playAnimation") != std::string::npos, "Anim");
                appendOp(code.find("print(") != std::string::npos, "Log");
                summary.keyOperations = ops.empty() ? "Passive" : ops;
            }

            const std::filesystem::path graphFile = graphDir / (summary.className + ".vscript");
            if (const auto counts = ReadGraphMetrics(graphFile, summary.className))
            {
                summary.hasTopology = true;
                summary.nodeCount = counts->nodes;
                summary.connectionCount = counts->connections;
                summary.variableCount = counts->variables;
            }

            m_graphSummaries.push_back(std::move(summary));
        }
    }

    bool DemoWorld::ReadAndValidateScripts(const std::filesystem::path& root,
                                           std::unordered_map<std::string, std::string>& sources)
    {
        for (const auto& asset : ScriptManifest)
        {
            const auto path = root / std::filesystem::path(asset.fileName);
            std::ifstream stream(path, std::ios::binary);
            std::ostringstream source;
            if (stream)
            {
                source << stream.rdbuf();
            }
            auto text = std::move(source).str();
            if (!stream || text.empty())
            {
                Fail("Failed to read: " + PathUtf8(path));
                return false;
            }

            // Use the UTF-8 path as the validation module's section name so compiler
            // errors preserve file and line. Each live entity gets a separate module.
            const std::string className(asset.className);
            std::string error;
            if (!NativeDiagnostics::CompileAndCheckScriptClass(m_scriptEngine, PathUtf8(path), text, className, error))
            {
                Fail("Failed to compile: " + PathUtf8(path) + " - " + error);
                return false;
            }

            const size_t first = text.find(SelfEntityDeclaration);
            if (first == std::string::npos)
            {
                Fail(PathUtf8(path) + ": " + className + " must declare '" + std::string(SelfEntityDeclaration) +
                     "' exactly once (found none)");
                return false;
            }
            const size_t second = text.find(SelfEntityDeclaration, first + SelfEntityDeclaration.size());
            if (second != std::string::npos)
            {
                Fail(PathUtf8(path) + ":" + std::to_string(LineOfOffset(text, second)) + ": " + className +
                     " declares '" + std::string(SelfEntityDeclaration) + "' again (first at line " +
                     std::to_string(LineOfOffset(text, first)) + ")");
                return false;
            }

            sources.emplace(className, std::move(text));
            Spark::ModuleLog::Info(m_context, "[VisualScript] Validated: {}", className);
        }
        return true;
    }

    bool DemoWorld::ReloadScripts()
    {
        m_lastError.clear();
        m_reloadSummary.clear();
        if (m_scriptRoot.empty())
        {
            Fail("No scripts to reload; LoadScripts() must succeed first");
            return false;
        }

        // All five files are re-read and validated before any live module is
        // touched: a file saved mid-edit with a compile error, a renamed class or
        // a lost selfEntity placeholder rejects the reload and changes nothing.
        std::unordered_map<std::string, std::string> sources;
        if (!ReadAndValidateScripts(m_scriptRoot, sources))
        {
            return false;
        }
        m_scriptSources = std::move(sources); // a later Spawn() (vs_restart) binds the new sources too
        RefreshGraphSummaries(m_scriptRoot, m_scriptSources);

        struct ClassTotals
        {
            size_t instances = 0;
            size_t carried = 0;
            size_t defaulted = 0;
            size_t dropped = 0;
        };
        std::unordered_map<std::string, ClassTotals> totals;
        std::vector<std::string> notes;
        std::string failures;

        for (EntityID entity : m_entities)
        {
            std::string className, moduleName;
            bool enabled = false;
            if (!Owns(entity) || !NativeDiagnostics::GetEntityScriptBinding(m_world, static_cast<uint32_t>(entity),
                                                                            className, moduleName, enabled))
            {
                continue;
            }
            const std::string diagnosticPath = PathUtf8(m_scriptRoot / (className + ".as"));

            // Validation guarantees exactly one placeholder; a failed bind means validation and
            // SelfEntityDeclaration drifted apart, so report it instead of dereferencing an empty optional.
            const auto bound = BindSelfEntity(m_scriptSources.at(className), static_cast<uint32_t>(entity));
            if (!bound)
            {
                failures += (failures.empty() ? "" : "; ") + className + " on entity " +
                            std::to_string(static_cast<uint32_t>(entity)) + " lost its selfEntity placeholder";
                continue;
            }
            NativeHotReloadStats report;
            std::string error;
            const bool reloaded =
                NativeDiagnostics::HotReloadScriptModule(m_scriptEngine, moduleName, *bound, report, error);
            auto& classTotals = totals[className];
            classTotals.instances += report.instances;
            classTotals.carried += report.carried;
            classTotals.defaulted += report.defaulted;
            classTotals.dropped += report.dropped;
            notes.insert(notes.end(), report.notes.begin(), report.notes.end()); // "<module>::<Class>.<field>: ..."
            if (!reloaded)
            {
                // Only a new constructor that faults can get here (engine rule R8): that entity is left without
                // a script and the others keep reloading.
                failures += (failures.empty() ? "" : "; ") + className + " on entity " +
                            std::to_string(static_cast<uint32_t>(entity)) + " — " +
                            LocateInFile(error, moduleName, diagnosticPath);
            }
        }

        std::ostringstream summary;
        summary << "Reloaded visual scripts from " << PathUtf8(m_scriptRoot);
        for (const auto& asset : ScriptManifest)
        {
            const auto& classTotals = totals[std::string(asset.className)];
            summary << "\n  " << asset.className << ": " << classTotals.instances << " instance(s), fields carried "
                    << classTotals.carried << ", defaulted " << classTotals.defaulted << ", dropped "
                    << classTotals.dropped;
        }
        for (const auto& note : notes)
        {
            summary << "\n  " << note;
        }
        m_reloadSummary = summary.str();

        if (!failures.empty())
        {
            Fail("Hot reload left entities without a script: " + failures);
            return false;
        }
        Spark::ModuleLog::Info(m_context, "[VisualScript] {}", m_reloadSummary);
        return true;
    }

    bool DemoWorld::Spawn()
    {
        // A restart can arrive from the HUD or console while a host swaps worlds.
        if (m_context && m_context->GetWorld() != &m_world)
        {
            Fail("Cannot restart while the demo world is detached. Reattach it or reload the module.");
            return false;
        }
        DestroyEntities();
        const auto lifetime = NativeDiagnostics::WorldCreateLifetimeToken({});
        m_sceneLifetime = lifetime;
        m_lastError.clear();
        NativeDiagnostics::BindScriptWorld(&m_world, this);

        // Returns false after rolling back everything this call created.
        const auto rollBack = [this]()
        {
            DestroyEntities();
            NativeDiagnostics::BindScriptWorld(nullptr, this);
            return false;
        };

        // Only scene setup lives here. Movement, scoring and combat stay in the five scripts.
        const auto spawn = [this, &lifetime](const std::string& name, const char* script, const char* mesh,
                                             const float (&position)[3], const float (&scale)[3],
                                             const float (&tint)[3], float health, float maxHealth,
                                             const char* const* clips, size_t clipCount, float emissive)
        {
            const uint32_t id = NativeDiagnostics::WorldCreateEntity(m_world, name);
            NativeDiagnostics::WorldAttachOwnerProbe(m_world, id, reinterpret_cast<uintptr_t>(this), lifetime);
            const float rotation[3] = {};
            if (mesh)
            {
                NativeDiagnostics::WorldSetTransform(m_world, id, position, rotation, scale);
            }
            if (maxHealth > 0.0f)
            {
                NativeDiagnostics::WorldSetHealth(m_world, id, health, maxHealth);
            }
            if (mesh)
            {
                NativeDiagnostics::WorldSetMesh(m_world, id, mesh, emissive);
                NativeDiagnostics::WorldSetMeshTint(m_world, id, tint[0], tint[1], tint[2], 1.0f);
            }
            if (clipCount)
            {
                NativeDiagnostics::WorldSetAnimationClips(m_world, id, clips, clipCount);
            }
            return AttachScript(static_cast<EntityID>(id), script);
        };
        const char* coinClips[] = {"idle", "collect_burst"};
        const char* enemyClips[] = {"idle", "walk", "attack_swing"};
        if (!spawn("VS_Player", "PlayerController", "Assets/Models/VisualScript/Copperline/courier.obj", {0, 1, 0},
                   {1, 1, 1}, {0.94f, 0.98f, 1.0f}, 100, 100, nullptr, 0, 0.35f))
        {
            return rollBack();
        }
        m_player = static_cast<uint32_t>(m_entities.back());
        for (std::size_t i = 0; i < m_contacts.size(); ++i)
        {
            const auto [x, z] = CoinSocket(i);
            if (!spawn("VS_Coin_" + std::to_string(i), "Collectible", "Assets/Models/VisualScript/Copperline/token.obj",
                       {x, 0.5f, z}, {0.5f, 0.5f, 0.5f}, {1, 0.97f, 0.87f}, 0, 0, coinClips, 2, 0.54f))
            {
                return rollBack();
            }
            m_contacts[i].coin = static_cast<uint32_t>(m_entities.back());
        }
        for (int i = 0; i < 3; ++i)
        {
            const float x = 15.0f + i * 10.0f;
            if (!spawn("VS_Enemy_" + std::to_string(i), "EnemyPatrol",
                       "Assets/Models/VisualScript/Copperline/sentry.obj", {x, 0, 5}, {1, 1, 1}, {1.0f, 0.93f, 0.91f},
                       50, 50, enemyClips, 3, 0.39f))
            {
                return rollBack();
            }
        }
        if (!spawn("VS_GameManager", "GameManager", nullptr, {0, 0, 0}, {1, 1, 1}, {1, 1, 1}, 0, 500, nullptr, 0, 0))
        {
            return rollBack();
        }
        if (!spawn("VS_HealthPack", "HealthPickup", "Assets/Models/VisualScript/Copperline/fieldkit.obj",
                   {-5, 0.3f, -5}, {0.7f, 0.7f, 0.7f}, {0.94f, 1.0f, 0.95f}, 0, 0, nullptr, 0, 0.27f))
        {
            return rollBack();
        }

        if (m_entities.size() != ExpectedEntityCount)
        {
            Fail("Spawned " + std::to_string(m_entities.size()) + " script entities; the manifest requires " +
                 std::to_string(ExpectedEntityCount));
            return rollBack();
        }

        PlaceKitProps();
        Spark::ModuleLog::Info(m_context, "[VisualScript] All game entities spawned — 11 entities, 5 script types, "
                                          "0 lines of C++ game code");
        return true;
    }

    void DemoWorld::PlaceKitProps()
    {
        if (m_context && m_context->IsHeadless())
        {
            return;
        }
        // Game-thread scene setup. Each created entity is owned here and cleaned in reverse order.
        struct KitPlacement
        {
            const char* name;
            const char* meshPath;
            float position[3];
            float yaw;
            float scale[3];
            float tint[3];
            float emission = 0.0f;
        };
        static constexpr KitPlacement controls[] = {
            {"VSKit_SpawnPlate",
             "Assets/Models/VisualScript/Kit/pressure_plate.obj",
             {0, 0, 0},
             0,
             {1, 1, 1},
             {0.22f, 0.6f, 0.85f}},
            {"VSKit_SpawnLever",
             "Assets/Models/VisualScript/Kit/lever.obj",
             {2, 0, 2.5f},
             180,
             {1, 1, 1},
             {1.0f, 0.55f, 0.12f}},
            {"VSKit_ExitDoor",
             "Assets/Models/VisualScript/Kit/sliding_door.obj",
             {0, 0, 17},
             180,
             {1, 1, 1},
             {0.48f, 0.32f, 0.9f}},
            {"VSKit_ExitLamp_0",
             "Assets/Models/VisualScript/Kit/signal_lamp.obj",
             {-1.9f, 0, 17},
             180,
             {1, 1, 1},
             {0.1f, 1.0f, 0.55f}},
            {"VSKit_ExitLamp_1",
             "Assets/Models/VisualScript/Kit/signal_lamp.obj",
             {1.9f, 0, 17},
             180,
             {1, 1, 1},
             {0.15f, 0.75f, 1.0f}},
        };
        const auto place = [this](const KitPlacement& placement)
        {
            const uint32_t prop = NativeDiagnostics::WorldCreateEntity(m_world, placement.name);
            NativeDiagnostics::WorldAttachOwnerProbe(m_world, prop, reinterpret_cast<uintptr_t>(this),
                                                     m_sceneLifetime.lock());
            m_kitProps.push_back(static_cast<EntityID>(prop));
            const float rotation[3] = {0, placement.yaw, 0};
            NativeDiagnostics::WorldSetTransform(m_world, prop, placement.position, rotation, placement.scale);
            NativeDiagnostics::WorldSetMesh(m_world, prop, placement.meshPath);
            NativeDiagnostics::WorldSetMeshTint(m_world, prop, placement.tint[0], placement.tint[1], placement.tint[2],
                                                1.0f);
            if (placement.emission > 0)
            {
                NativeDiagnostics::WorldSetMeshEmissive(m_world, prop, placement.emission);
            }
            return prop;
        };
        for (const auto& control : controls)
        {
            place(control);
        }
        // The null-context script fixture deliberately contains exactly the five controls.
        if (!m_context)
        {
            return;
        }
        constexpr auto gate = "Assets/Models/VisualScript/Kit/logic_gate.obj";
        constexpr auto relay = "Assets/Models/VisualScript/Kit/energy_node.obj";
        constexpr auto trace = "Assets/Models/Cube.obj";
        constexpr KitPlacement stage[] = {
            {"VSKit_StageFloor", "Assets/Models/Plane.obj", {12, -0.075f, 6}, 0, {60, 1, 34}, {0.055f, 0.1f, 0.2f}},
            {"VSKit_InputA", gate, {-6.6f, 0, 4.2f}, 155, {1.22f, 1.22f, 1.22f}, {0.25f, 0.82f, 1}},
            {"VSKit_InputB", gate, {6.6f, 0, 4.2f}, 205, {1.22f, 1.22f, 1.22f}, {0.29f, 1, 0.68f}},
            {"VSKit_OutputA", gate, {-4.4f, 0, 16.7f}, 165, {1.7f, 1.7f, 1.7f}, {0.38f, 0.68f, 1}},
            {"VSKit_OutputB", gate, {4.4f, 0, 16.7f}, 195, {1.7f, 1.7f, 1.7f}, {0.42f, 1, 0.58f}},
            {"VSKit_RelayLeft", relay, {-6.6f, 0, 12}, 0, {1.5f, 1.5f, 1.5f}, {0.24f, 0.84f, 1}},
            {"VSKit_RelayRight", relay, {6.6f, 0, 12}, 0, {1.5f, 1.5f, 1.5f}, {0.38f, 1, 0.59f}},
            {"VSKit_BusLeft", trace, {-6.6f, -0.035f, 8.1f}, 0, {0.16f, 0.069f, 7.8f}, {0.1f, 0.67f, 1}},
            {"VSKit_BusRight", trace, {6.6f, -0.035f, 8.1f}, 0, {0.16f, 0.069f, 7.8f}, {0.16f, 0.92f, 0.57f}},
            {"VSKit_Feed", trace, {0, -0.038f, 4.2f}, 0, {13.2f, 0.067f, 0.16f}, {0.15f, 0.53f, 0.68f}},
            {"VSKit_Trigger", trace, {0, -0.035f, 2.1f}, 0, {0.16f, 0.069f, 4.2f}, {0.91f, 0.57f, 0.19f}},
            {"VSKit_LeftOutput", trace, {-5.5f, -0.035f, 14.35f}, 25, {0.16f, 0.069f, 5.2f}, {0.1f, 0.67f, 1}},
            {"VSKit_RightOutput", trace, {5.5f, -0.035f, 14.35f}, -25, {0.16f, 0.069f, 5.2f}, {0.16f, 0.92f, 0.57f}},
            {"VSKit_ExecutionArch",
             "Assets/Models/VisualScript/Kit/vs_logic_gate_archway.obj",
             {0, 0, 16.4f},
             180,
             {1.12f, 1.12f, 1},
             {0.56f, 0.76f, 1},
             0.15f},
            {"VSKit_StateCore",
             "Assets/Models/VisualScript/Kit/vs_state_machine_core_pedestal.obj",
             {-3.2f, 0, 8.2f},
             152,
             {1, 1, 1},
             {1, 0.68f, 0.28f},
             0.22f},
            {"VSKit_StateInput", trace, {-4.9f, -0.035f, 8.2f}, 0, {3.4f, 0.069f, 0.16f}, {1, 0.63f, 0.2f}, 0.28f},
            {"VSKit_RouterFeed", trace, {5.4f, -0.035f, 8.1f}, 0, {2.4f, 0.069f, 0.16f}, {0.16f, 0.92f, 0.57f}, 0.2f},
            {"VSKit_SignalRouter",
             "Assets/Models/VisualScript/Kit/vs_rotary_signal_router.obj",
             {4.2f, 0, 8.1f},
             196,
             {1, 1, 1},
             {1, 1, 1}},
        };
        for (const auto& prop : stage)
        {
            place(prop);
        }
        place({"VSKit_Motherboard",
               "Assets/Models/VisualScript/Copperline/motherboard.obj",
               {0, 0, 0},
               0,
               {1, 1, 1},
               {1, 1, 1},
               0.13f});
        place({"VSKit_Gantries",
               "Assets/Models/VisualScript/Copperline/gantries.obj",
               {0, 0, 0},
               0,
               {1, 1, 1},
               {1, 1, 1},
               0.15f});
        place({"VSKit_Casting",
               "Assets/Models/VisualScript/Copperline/casting.obj",
               {0, 0, 0},
               0,
               {1, 1, 1},
               {1, 1, 1},
               0.12f});
        for (std::size_t i = 0; i < m_contacts.size(); ++i)
        {
            const auto [x, z] = CoinSocket(i);
            const std::string name = "VSKit_Contact_" + std::to_string(i);
            m_contacts[i].lamp = place({name.c_str(),
                                        "Assets/Models/VisualScript/Copperline/contact.obj",
                                        {x, 0, z},
                                        0,
                                        {1, 1, 1},
                                        {1, 0.67f, 0.13f},
                                        0.38f});
        }
        EnsureStageCamera();
        Spark::ModuleLog::Info(m_context, "[VisualScript] Placed {} blueprint-lab stage meshes", GetLiveKitPropCount());
    }

    std::size_t DemoWorld::GetLiveKitPropCount() const
    {
        if (m_sceneLifetime.expired() || (m_context && m_context->GetWorld() != &m_world))
        {
            return 0;
        }
        const auto owner = reinterpret_cast<uintptr_t>(this);
        std::size_t count = 0;
        for (const auto entity : m_kitProps)
        {
            const auto id = static_cast<uint32_t>(entity);
            if (id != m_stageCamera && NativeDiagnostics::WorldIsOwnedByNonce(m_world, id, owner) &&
                NativeDiagnostics::WorldHasMesh(m_world, id))
            {
                ++count;
            }
        }
        return count;
    }

    bool DemoWorld::Owns(EntityID entity) const
    {
        return !m_sceneLifetime.expired() && (!m_context || m_context->GetWorld() == &m_world) &&
               NativeDiagnostics::WorldIsOwnedByNonce(m_world, static_cast<uint32_t>(entity),
                                                      reinterpret_cast<uintptr_t>(this));
    }

    void DemoWorld::SyncContacts()
    {
        // Collectible.as parks a collected coin at y = -100. Mirror the script's state without modifying it.
        for (auto& contact : m_contacts)
        {
            if (contact.lamp == UINT32_MAX || !Owns(static_cast<EntityID>(contact.coin)) ||
                !Owns(static_cast<EntityID>(contact.lamp)))
            {
                continue;
            }
            float position[3], rotation[3], scale[3];
            if (!NativeDiagnostics::WorldGetTransform(m_world, contact.coin, position, rotation, scale) ||
                !std::isfinite(position[1]))
            {
                continue;
            }
            const bool hidden = position[1] <= -50.0f;
            if (hidden == contact.collected || !NativeDiagnostics::WorldHasMesh(m_world, contact.lamp))
            {
                continue;
            }
            contact.collected = hidden;
            if (hidden)
            {
                NativeDiagnostics::WorldSetMeshTint(m_world, contact.lamp, 0.11f, 1, 0.83f, 1);
            }
            else
            {
                NativeDiagnostics::WorldSetMeshTint(m_world, contact.lamp, 1, 0.67f, 0.13f, 1);
            }
            NativeDiagnostics::WorldSetMeshEmissive(m_world, contact.lamp, hidden ? 0.8f : 0.38f);
        }
    }

    void DemoWorld::EnsureStageCamera()
    {
        if (m_context && !m_context->IsHeadless() && m_context->GetWorld() == &m_world && !m_entities.empty() &&
            !m_sceneLifetime.expired())
        {
            const auto owner = reinterpret_cast<uintptr_t>(this);
            SyncContacts();
            const bool host = NativeDiagnostics::WorldHasForeignMainCamera(m_world, owner);
            // Keep the entire coin route still. Pan only as the player departs for the outer patrol lanes.
            float cameraPosition[3] = {-6, 25, -13};
            constexpr float cameraRotation[3] = {53.13f, 0, 0};
            float position[3], rotation[3], scale[3];
            if (!host && Owns(static_cast<EntityID>(m_player)) &&
                NativeDiagnostics::WorldGetTransform(m_world, m_player, position, rotation, scale) &&
                std::isfinite(position[0]) && std::isfinite(position[2]))
            {
                cameraPosition[0] += position[0] - std::clamp(position[0], -10.0f, 10.0f);
                cameraPosition[2] += position[2] - std::clamp(position[2], -5.0f, 12.0f);
            }
            if (m_stageCamera != UINT32_MAX)
            {
                // With no foreign main, a nonzero owner's main must be ours. A demoted camera
                // still has a Camera component, so presence alone cannot prove it drives the view.
                if (!host && NativeDiagnostics::WorldIsOwnedByNonce(m_world, m_stageCamera, owner) &&
                    NativeDiagnostics::WorldHasCamera(m_world, m_stageCamera) &&
                    NativeDiagnostics::WorldHasForeignMainCamera(m_world, 0))
                {
                    if (!NativeDiagnostics::WorldGetTransform(m_world, m_stageCamera, position, rotation, scale) ||
                        position[0] != cameraPosition[0] || position[2] != cameraPosition[2])
                    {
                        constexpr float unitScale[3] = {1, 1, 1};
                        NativeDiagnostics::WorldSetTransform(m_world, m_stageCamera, cameraPosition, cameraRotation,
                                                             unitScale);
                    }
                    return;
                }
                NativeDiagnostics::WorldDestroyOwnedByNonce(m_world, m_stageCamera, owner);
                std::erase(m_kitProps, static_cast<EntityID>(m_stageCamera));
                m_stageCamera = UINT32_MAX;
            }
            if (host)
            {
                return;
            }
            const auto previousCameras = NativeDiagnostics::WorldGetCameraEntities(m_world);
            const auto camera = NativeDiagnostics::WorldEnsureMainCamera(m_world, "VS_MainCamera", cameraPosition,
                                                                         cameraRotation, 52, 0.1f, 500);
            if (camera != 0xFFFFFFFFu &&
                std::find(previousCameras.begin(), previousCameras.end(), camera) == previousCameras.end())
            {
                NativeDiagnostics::WorldAttachOwnerProbe(m_world, camera, owner, m_sceneLifetime.lock());
                m_stageCamera = camera;
                m_kitProps.push_back(static_cast<EntityID>(camera));
            }
        }
    }

    bool DemoWorld::AttachScript(EntityID entity, const std::string& className)
    {
        // Track the entity before any fallible operation so a failed partial
        // load is rolled back by DestroyEntities().
        m_entities.push_back(entity);

        const std::filesystem::path scriptFile = m_scriptRoot / (className + ".as");
        const std::string diagnosticPath = PathUtf8(scriptFile);
        const auto source = m_scriptSources.find(className);
        if (source == m_scriptSources.end())
        {
            Fail("Missing validated source for " + className + " (" + diagnosticPath +
                 "); LoadScripts() must succeed before Spawn()");
            return false;
        }

        const uint32_t entityValue = static_cast<uint32_t>(entity);
        const auto boundSource = BindSelfEntity(source->second, entityValue);
        if (!boundSource)
        {
            Fail(diagnosticPath + ": " + className + " must declare '" + std::string(SelfEntityDeclaration) +
                 "' exactly once");
            return false;
        }

        const std::string moduleName = className + "_Entity_" + std::to_string(entityValue);
        std::string error;
        if (!NativeDiagnostics::AttachEntityScript(m_world, m_scriptEngine, entityValue, className, moduleName,
                                                   *boundSource, error))
        {
            Fail("Failed to attach " + className + " to entity " + std::to_string(entityValue) + " — " +
                 LocateInFile(error, moduleName, diagnosticPath));
            return false;
        }

        return true;
    }

    void DemoWorld::DestroyEntities()
    {
        // A world replacement can retire the registry before this module unloads.
        // Recycled IDs in a replacement scene must never receive the old script teardown.
        if (!m_sceneLifetime.expired())
        {
            const auto owner = reinterpret_cast<uintptr_t>(this);
            for (auto it = m_entities.rbegin(); it != m_entities.rend(); ++it)
            {
                const auto id = static_cast<uint32_t>(*it);
                if (NativeDiagnostics::WorldIsOwnedByNonce(m_world, id, owner))
                {
                    NativeDiagnostics::DetachEntityScript(m_world, m_scriptEngine, id);
                    NativeDiagnostics::WorldDestroyOwnedByNonce(m_world, id, owner);
                }
            }
            for (auto it = m_kitProps.rbegin(); it != m_kitProps.rend(); ++it)
            {
                NativeDiagnostics::WorldDestroyOwnedByNonce(m_world, static_cast<uint32_t>(*it), owner);
            }
        }
        m_contacts = {};
        m_player = UINT32_MAX;
        m_sceneLifetime.reset();
        m_entities.clear();
        m_kitProps.clear();
        m_stageCamera = UINT32_MAX;
    }
} // namespace Spark::VisualScriptDemo
