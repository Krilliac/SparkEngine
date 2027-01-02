/**
 * @file TestWave2ScriptStreamPak.cpp
 * @brief Wave-2 regression tests across Scripting, VisualScript, Streaming, SparkPak,
 *        ModuleHotReload, VirtualFileSystem/ModSystem, and LoadingScreen.
 */

#include "TestFramework.h"

#include "Core/EngineContext.h"
#include "Core/SparkPak.h"
#include "Core/SparkPakWriter.h"
#include "Engine/ECS/Components.h"
#include "Engine/Events/EventSystem.h"
#include "Engine/HotReload/ModuleHotReload.h"
#include "Engine/Loading/LoadingScreen.h"
#include "Engine/Modding/ModSystem.h"
#include "Engine/Modding/VirtualFileSystem.h"
#include "Engine/Scripting/AngelScriptEngine.h"
#include "Engine/Scripting/ScriptHotReload.h"
#include "Engine/Scripting/ScriptSandbox.h"
#include "Engine/Scripting/VisualScriptCompiler.h"
#include "Engine/Streaming/AreaAssetLoader.h"
#include "Engine/Streaming/DirectStorageLoader.h"
#include "Engine/Streaming/SeamlessAreaManager.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace
{
    namespace fs = std::filesystem;

    fs::path MakeUniqueTempDir(const std::string& tag)
    {
#if defined(_WIN32)
        const auto pid = static_cast<unsigned long>(::_getpid());
#else
        const auto pid = static_cast<unsigned long>(::getpid());
#endif
        static std::atomic<uint32_t> s_counter{0};
        const uint32_t seq = ++s_counter;
        std::error_code ec;
        fs::path dir = fs::temp_directory_path(ec) /
                       ("spark_w2_ssp_" + tag + "_" + std::to_string(pid) + "_" + std::to_string(seq));
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
        return dir;
    }

    struct TempDirGuard
    {
        fs::path path;
        explicit TempDirGuard(const std::string& tag) : path(MakeUniqueTempDir(tag)) {}
        ~TempDirGuard()
        {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
        TempDirGuard(const TempDirGuard&) = delete;
        TempDirGuard& operator=(const TempDirGuard&) = delete;
    };

    struct ScopedContextState
    {
        EngineContext* context = nullptr;
        Spark::EventBus* previousBus = nullptr;
        World* previousWorld = nullptr;

        ScopedContextState(Spark::EventBus* bus, World* world)
        {
            if (!EngineContext::Get())
            {
                EngineContext::SetOwned(std::make_unique<EngineContext>());
            }
            context = EngineContext::Get();
            if (context)
            {
                previousBus = context->GetEventBus();
                previousWorld = context->GetWorld();
                context->SetEventBus(bus);
                context->SetWorld(world);
            }
        }

        ~ScopedContextState()
        {
            if (context)
            {
                context->SetEventBus(previousBus);
                context->SetWorld(previousWorld);
            }
        }

        ScopedContextState(const ScopedContextState&) = delete;
        ScopedContextState& operator=(const ScopedContextState&) = delete;
    };

    struct ScopedBoundWorld
    {
        explicit ScopedBoundWorld(World* world) { AngelScriptEngine::BindWorld(world); }
        ~ScopedBoundWorld() { AngelScriptEngine::BindWorld(nullptr); }
        ScopedBoundWorld(const ScopedBoundWorld&) = delete;
        ScopedBoundWorld& operator=(const ScopedBoundWorld&) = delete;
    };

    void WriteBinaryFile(const fs::path& filePath, const void* data, size_t size)
    {
        std::error_code ec;
        if (filePath.has_parent_path())
        {
            fs::create_directories(filePath.parent_path(), ec);
        }
        std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
        if (size > 0)
        {
            out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        }
    }

    void WriteTextFile(const fs::path& filePath, const std::string& content)
    {
        WriteBinaryFile(filePath, content.data(), content.size());
    }

    constexpr uint64_t ReferenceUnsignedFNV1a(std::string_view text)
    {
        uint64_t h = 14695981039346656037ULL;
        for (unsigned char byte : text)
        {
            h ^= static_cast<uint64_t>(byte);
            h *= 1099511628211ULL;
        }
        return h;
    }
} // namespace

// ============================================================================
// 1. [S2-CRIT-03] Re-entrant DetachScript / AttachScript inside fireEvent()
// ============================================================================

TEST(Wave2ScriptStreamPak_ReentrantDetachAndReplaceInsideFireEventNoUAF)
{
    World world;
    Spark::EventBus bus;
    ScopedContextState ctxScope(&bus, &world);
    ScopedBoundWorld boundScope(&world);

    (void)world.CreateEntity("EntityZeroPadding");
    const EntityID victim = world.CreateEntity("Victim");
    world.AddComponent<HealthComponent>(victim, HealthComponent{10.0f, 100.0f});

#ifdef SPARK_ANGELSCRIPT_SUPPORT
    AngelScriptEngine engine;
    ASSERT_TRUE(engine.Initialize());

    const char* scriptSource = "class SelfDetacher\n"
                               "{\n"
                               "    void Start()\n"
                               "    {\n"
                               "        fireEvent(\"DetachAndReplaceNow\");\n"
                               "        EntityID me = getSelf();\n"
                               "        if (me != 0)\n"
                               "        {\n"
                               "            fireEvent(\"StillAliveOnStack\");\n"
                               "        }\n"
                               "        Transform@ deadHandle = null;\n"
                               "        deadHandle.position = Vector3(1.0f, 2.0f, 3.0f);\n"
                               "    }\n"
                               "}\n"
                               "class ReplacementScript\n"
                               "{\n"
                               "    void Update(float dt)\n"
                               "    {\n"
                               "        setHealth(getSelf(), 77.0f);\n"
                               "    }\n"
                               "}\n";

    ASSERT_TRUE(engine.CompileScriptFromString(scriptSource, "W2ReentrantMod"));
    ASSERT_TRUE(engine.AttachScript(victim, "SelfDetacher", "W2ReentrantMod"));
    const uint64_t originalGen = engine.GetScriptGeneration(victim);
    EXPECT_GT(originalGen, uint64_t{0});

    bool replacedDuringCallback = false;
    bool postDetachEventHadCorrectEntity = false;
    std::vector<EntityID> extraEntities;

    auto sub = bus.Subscribe<Spark::ScriptEvent>(
        [&](const Spark::ScriptEvent& evt)
        {
            if (evt.eventName == "DetachAndReplaceNow")
            {
                EXPECT_EQ(evt.sourceEntity, static_cast<uint32_t>(victim));
                engine.DetachScript(victim);
                // Force m_entityScripts growth/rehash while the outer frame is suspended in C++.
                for (int i = 0; i < 24; ++i)
                {
                    EntityID extra = world.CreateEntity("Extra_" + std::to_string(i));
                    extraEntities.push_back(extra);
                    engine.AttachScript(extra, "ReplacementScript", "W2ReentrantMod");
                }
                replacedDuringCallback = engine.AttachScript(victim, "ReplacementScript", "W2ReentrantMod");
            }
            else if (evt.eventName == "StillAliveOnStack")
            {
                postDetachEventHadCorrectEntity = (evt.sourceEntity == static_cast<uint32_t>(victim));
            }
        });

    engine.CallStart(victim);

    EXPECT_TRUE(replacedDuringCallback);
    EXPECT_TRUE(postDetachEventHadCorrectEntity);
    EXPECT_GT(engine.GetScriptGeneration(victim), originalGen);
    // The null-handle fault belonged to the detached SelfDetacher generation, so
    // ReplacementScript must remain unfaulted and executable.
    EXPECT_FALSE(engine.IsScriptFaulted(victim));

    engine.CallUpdate(victim, 0.016f);
    EXPECT_FALSE(engine.IsScriptFaulted(victim));
    EXPECT_NEAR(ASGetHealth(victim), 77.0f, 1e-4f);

    engine.Shutdown();
#else
    AngelScriptEngine engine;
    EXPECT_TRUE(engine.Initialize());
    EXPECT_EQ(AngelScriptEngine::GetInstance(), &engine);
    EXPECT_TRUE(ASGetSelf() == static_cast<EntityID>(entt::null));
    engine.Shutdown();
    EXPECT_TRUE(AngelScriptEngine::GetInstance() == nullptr);
#endif
}

// ============================================================================
// 2. [S2-CRIT-04] Confined CScriptBuilder #include callback
// ============================================================================

TEST(Wave2ScriptStreamPak_IncludeCallbackStrictInlineAndTraversalRejectedConfinedAllowed)
{
    TempDirGuard temp("include_confinement");
    const fs::path scriptsDir = temp.path / "scripts";
    const fs::path sharedHeader = scriptsDir / "sub" / "SharedMath.as";
    const fs::path validMain = scriptsDir / "ValidIncludeMain.as";
    const fs::path escapeMain = scriptsDir / "EscapeIncludeMain.as";
    const fs::path outsideFile = temp.path / "OutsideSecret.as";

    WriteTextFile(sharedHeader, "float ComputeSharedBonus() { return 64.0f; }\n");
    WriteTextFile(outsideFile, "float OutsideLeak() { return 99.0f; }\n");
    WriteTextFile(validMain, "#include \"sub/SharedMath.as\"\n"
                             "#include \"sub/SharedMath.as\"\n"
                             "class IncludedBehaviour\n"
                             "{\n"
                             "    void Start() { setHealth(getSelf(), ComputeSharedBonus()); }\n"
                             "}\n");
    WriteTextFile(escapeMain, "#include \"../OutsideSecret.as\"\n"
                              "class EscapedBehaviour\n"
                              "{\n"
                              "    void Start() { setHealth(getSelf(), OutsideLeak()); }\n"
                              "}\n");

#ifdef SPARK_ANGELSCRIPT_SUPPORT
    // 1. Strict sandbox rejects all #include directives even for valid relative files.
    {
        AngelScriptEngine strictEngine;
        strictEngine.ConfigureSandboxSecurity(Spark::ScriptSecurityLevel::Strict, {"setHealth", "getSelf"});
        ASSERT_TRUE(strictEngine.Initialize());
        EXPECT_FALSE(strictEngine.CompileScriptFile(validMain.string()));
        EXPECT_FALSE(strictEngine.GetLastError().empty());
        strictEngine.Shutdown();
    }

    // 2. Standard sandbox rejects inline #include, hot-reload-from-source #include, and ../ traversal,
    //    while permitting confined relative #include inside the script root directory.
    {
        World world;
        ScopedBoundWorld bound(&world);
        (void)world.CreateEntity("Pad0");
        const EntityID actor = world.CreateEntity("IncludedActor");
        world.AddComponent<HealthComponent>(actor, HealthComponent{5.0f, 100.0f});

        AngelScriptEngine stdEngine;
        ASSERT_TRUE(stdEngine.Initialize());

        const std::string inlineWithInclude = "#include \"sub/SharedMath.as\"\n"
                                              "class InlineInc { void Start() {} }\n";
        EXPECT_FALSE(stdEngine.CompileScriptFromString(inlineWithInclude, "W2InlineIncludeMod"));

        EXPECT_FALSE(stdEngine.CompileScriptFile(escapeMain.string()));

        ASSERT_TRUE(stdEngine.CompileScriptFile(validMain.string()));
        ASSERT_TRUE(stdEngine.AttachScript(actor, "IncludedBehaviour", "ValidIncludeMain"));
        stdEngine.CallStart(actor);
        EXPECT_FALSE(stdEngine.IsScriptFaulted(actor));
        EXPECT_NEAR(ASGetHealth(actor), 64.0f, 1e-4f);

        // HotReloadModuleFromSource must also reject #include and preserve the live module.
        EXPECT_FALSE(stdEngine.HotReloadModuleFromSource("ValidIncludeMain", inlineWithInclude));
        EXPECT_TRUE(stdEngine.HasScriptClass("ValidIncludeMain", "IncludedBehaviour"));

        stdEngine.Shutdown();
    }
#else
    EXPECT_FALSE(Spark::IsVirtualPathSafe("../OutsideSecret.as"));
    EXPECT_TRUE(Spark::IsVirtualPathSafe("sub/SharedMath.as"));
    AngelScriptEngine stubEngine;
    EXPECT_TRUE(stubEngine.Initialize());
    EXPECT_FALSE(stubEngine.CompileScriptFile(validMain.string()));
#endif
}

// ============================================================================
// 3. [P0-4]/[S2-HIGH-07]/[S2-MED-09] Active World unity, health clamp, dirty flag, dtor
// ============================================================================

TEST(Wave2ScriptStreamPak_ActiveWorldUnityHealthClampDirtyFlagAndDestructor)
{
    World contextWorld;
    World boundWorld;
    Spark::EventBus bus;
    ScopedContextState ctxScope(&bus, &contextWorld);

    // When a World is explicitly bound via BindWorld, ASCreateEntity and all entity/component
    // helpers must resolve boundWorld rather than splitting onto EngineContext's World.
    {
        ScopedBoundWorld bound(&boundWorld);
        EXPECT_EQ(AngelScriptEngine::ResolveActiveScriptWorld(), &boundWorld);

        const EntityID spawned = ASCreateEntity("BoundEntity");
        ASSERT_TRUE(spawned != entt::null);
        EXPECT_TRUE(boundWorld.GetRegistry().valid(spawned));
        EXPECT_TRUE(ASGetEntityByName("BoundEntity") == spawned);

        auto& mesh = boundWorld.AddComponent<MeshRenderer>(spawned);
        mesh.worldMatrixDirty = false;
        ASSetPosition(spawned, {12.0f, 34.0f, 56.0f});
        EXPECT_TRUE(mesh.worldMatrixDirty);
        EXPECT_NEAR(ASGetPosition(spawned).x, 12.0f, 1e-5f);

        // Non-finite writes must be rejected without corrupting Transform or setting dirty.
        mesh.worldMatrixDirty = false;
        const float nanVal = std::numeric_limits<float>::quiet_NaN();
        ASSetPosition(spawned, {nanVal, 1.0f, 2.0f});
        EXPECT_FALSE(mesh.worldMatrixDirty);
        EXPECT_NEAR(ASGetPosition(spawned).x, 12.0f, 1e-5f);

        mesh.worldMatrixDirty = false;
        ASSetRotation(spawned, {0.25f, 0.5f, 0.75f});
        EXPECT_TRUE(mesh.worldMatrixDirty);

        ScriptTransformRef* ref = ASGetTransform(spawned);
        ASSERT_TRUE(ref != nullptr);
        mesh.worldMatrixDirty = false;
        ref->SetScale({2.0f, 3.0f, 4.0f});
        EXPECT_TRUE(mesh.worldMatrixDirty);
        mesh.worldMatrixDirty = false;
        ref->SetPosition({nanVal, 0.0f, 0.0f});
        EXPECT_FALSE(mesh.worldMatrixDirty);
        EXPECT_NEAR(ref->GetPosition().x, 12.0f, 1e-5f);
        ref->Release();

        // Health clamping, isDead transitions, and NaN rejection.
        boundWorld.AddComponent<HealthComponent>(spawned, HealthComponent{80.0f, 100.0f});
        ASSetHealth(spawned, 500.0f);
        EXPECT_NEAR(ASGetHealth(spawned), 100.0f, 1e-5f);
        EXPECT_FALSE(boundWorld.GetComponent<HealthComponent>(spawned)->isDead);

        ASSetHealth(spawned, -25.0f);
        EXPECT_NEAR(ASGetHealth(spawned), 0.0f, 1e-5f);
        EXPECT_TRUE(boundWorld.GetComponent<HealthComponent>(spawned)->isDead);

        ASSetHealth(spawned, 45.0f);
        EXPECT_NEAR(ASGetHealth(spawned), 45.0f, 1e-5f);
        EXPECT_FALSE(boundWorld.GetComponent<HealthComponent>(spawned)->isDead);

        ASSetHealth(spawned, nanVal);
        EXPECT_NEAR(ASGetHealth(spawned), 45.0f, 1e-5f);

        ASDestroyEntity(spawned);
        EXPECT_FALSE(boundWorld.GetRegistry().valid(spawned));
    }

    // When unbound, ResolveActiveScriptWorld falls back uniformly to EngineContext's World.
    EXPECT_EQ(AngelScriptEngine::ResolveActiveScriptWorld(), &contextWorld);
    const EntityID ctxEntity = ASCreateEntity("ContextFallbackEntity");
    ASSERT_TRUE(ctxEntity != entt::null);
    EXPECT_TRUE(contextWorld.GetRegistry().valid(ctxEntity));
    ASSetPosition(ctxEntity, {3.0f, 4.0f, 5.0f});
    EXPECT_NEAR(ASGetPosition(ctxEntity).y, 4.0f, 1e-5f);
    ASDestroyEntity(ctxEntity);
    EXPECT_FALSE(contextWorld.GetRegistry().valid(ctxEntity));

    // ~AngelScriptEngine() must automatically clean up and clear s_instance without explicit Shutdown().
    {
        AngelScriptEngine scopedEngine;
        EXPECT_TRUE(scopedEngine.Initialize());
        EXPECT_EQ(AngelScriptEngine::GetInstance(), &scopedEngine);
    }
    EXPECT_TRUE(AngelScriptEngine::GetInstance() == nullptr);
}

// ============================================================================
// 4. [S2-HIGH-05]/[S2-MED-09] ScriptSandbox uint64_t limits & ScriptHotReload recursive=false
// ============================================================================

TEST(Wave2ScriptStreamPak_SandboxUint64InstructionBudgetAndHotReloadNonRecursive)
{
    Spark::ScriptSandbox sandbox;
    const uint64_t largeLimit = 5'000'000'000ULL; // Exceeds UINT32_MAX (4,294,967,295)
    sandbox.SetInstructionLimit(largeLimit);
    EXPECT_EQ(sandbox.GetInstructionLimit(), largeLimit);

    TempDirGuard temp("hot_reload_non_recursive");
    const fs::path topScript = temp.path / "TopLevel.as";
    const fs::path nestedScript = temp.path / "nested" / "SubDirScript.as";
    WriteTextFile(topScript, "class TopLevel { void Start() {} }\n");
    WriteTextFile(nestedScript, "class SubDirScript { void Start() {} }\n");

    Spark::Scripting::ScriptHotReloadManager watcher;
    watcher.SetDebounceMs(0);
    watcher.AddWatchDirectory(temp.path.string(), /*recursive=*/false);
    watcher.SetRecompileCallback(
        [](const std::string& path)
        {
            Spark::Scripting::RecompileResult res;
            res.success = true;
            res.filePath = path;
            return res;
        });

    watcher.Start();
    EXPECT_EQ(watcher.GetWatchedFileCount(), 1);

    // Adding another file inside the subdirectory must still be ignored by PollChanges().
    WriteTextFile(temp.path / "nested" / "SecondNested.as", "class SecondNested {}\n");
    watcher.PollChanges();
    EXPECT_EQ(watcher.GetWatchedFileCount(), 1);
    watcher.Stop();

#ifdef SPARK_ANGELSCRIPT_SUPPORT
    AngelScriptEngine engine;
    ASSERT_TRUE(engine.Initialize());
    ASSERT_TRUE(engine.CompileScriptFile(topScript.string()));
    EXPECT_FALSE(engine.GetModuleFilePath("TopLevel").empty());

    // Replacing the module via CompileScriptFromString must erase the stale file path.
    ASSERT_TRUE(engine.CompileScriptFromString("class TopLevel { void Update(float dt) {} }\n", "TopLevel"));
    EXPECT_TRUE(engine.GetModuleFilePath("TopLevel").empty());
    engine.Shutdown();
#endif
}

// ============================================================================
// 5. [S2-HIGH-06] VisualScript 6 math helpers + GetSelf + GetDeltaTime execution
// ============================================================================

TEST(Wave2ScriptStreamPak_VisualScriptMathNodesSelfAndDeltaTimeCompileAndExecute)
{
    using namespace Spark::Scripting;

    VisualScriptGraph graph;
    graph.className = "W2VisualMathProbe";

    // Node 1: OnStart -> sets health on GetSelf using Abs(-7.5) + Dot((1,2,3),(4,-5,6)) + Distance((1,2,3),(4,6,3))
    //         = 7.5 + (4 - 10 + 18 = 12) + 5.0 = 24.5, plus GetDeltaTime() (0.0 outside Update) = 24.5.
    //         Also sets position on GetSelf to Normalize((0, 3, 4)) = (0, 0.6, 0.8).
    ScriptNode onStart{1, ScriptNodeType::OnStart, {}, {{PinKind::Execution}}};
    ScriptNode getSelf{2, ScriptNodeType::GetSelf, {}, {{PinKind::Entity}}};
    ScriptNode getDtInStart{3, ScriptNodeType::GetDeltaTime, {}, {{PinKind::Float}}};

    ScriptPin negPin{PinKind::Float, {-7.5f, 0.0f, 0.0f, 0.0f}, {}, false};
    ScriptNode absNode{4, ScriptNodeType::Abs, {negPin}, {{PinKind::Float}}};

    ScriptPin v1a{PinKind::Vector3, {1.0f, 2.0f, 3.0f, 0.0f}, {}, false};
    ScriptPin v1b{PinKind::Vector3, {4.0f, -5.0f, 6.0f, 0.0f}, {}, false};
    ScriptNode dotNode{5, ScriptNodeType::DotProduct, {v1a, v1b}, {{PinKind::Float}}};

    ScriptPin v2a{PinKind::Vector3, {1.0f, 2.0f, 3.0f, 0.0f}, {}, false};
    ScriptPin v2b{PinKind::Vector3, {4.0f, 6.0f, 3.0f, 0.0f}, {}, false};
    ScriptNode distNode{6, ScriptNodeType::Distance, {v2a, v2b}, {{PinKind::Float}}};

    ScriptNode add1{7, ScriptNodeType::Add, {{PinKind::Float}, {PinKind::Float}}, {{PinKind::Float}}};
    ScriptNode add2{8, ScriptNodeType::Add, {{PinKind::Float}, {PinKind::Float}}, {{PinKind::Float}}};
    ScriptNode add3{9, ScriptNodeType::Add, {{PinKind::Float}, {PinKind::Float}}, {{PinKind::Float}}};

    ScriptNode setHealthNode{10,
                             ScriptNodeType::SetHealth,
                             {{PinKind::Execution}, {PinKind::Entity}, {PinKind::Float}},
                             {{PinKind::Execution}}};

    ScriptPin unnormPin{PinKind::Vector3, {0.0f, 3.0f, 4.0f, 0.0f}, {}, false};
    ScriptNode normNode{11, ScriptNodeType::Normalize, {unnormPin}, {{PinKind::Vector3}}};
    ScriptNode setPosStart{12,
                           ScriptNodeType::SetPosition,
                           {{PinKind::Execution}, {PinKind::Entity}, {PinKind::Vector3}},
                           {{PinKind::Execution}}};

    // OnUpdate: Random, RandomRange(10, 20), GetDeltaTime -> stores (RandomRange + dt, Random, dt) in position
    ScriptNode onUpdate{20, ScriptNodeType::OnUpdate, {}, {{PinKind::Execution}, {PinKind::Float}}};
    ScriptNode randNode{21, ScriptNodeType::Random, {}, {{PinKind::Float}}};
    ScriptPin minPin{PinKind::Float, {10.0f, 0.0f, 0.0f, 0.0f}, {}, false};
    ScriptPin maxPin{PinKind::Float, {20.0f, 0.0f, 0.0f, 0.0f}, {}, false};
    ScriptNode randRangeNode{22, ScriptNodeType::RandomRange, {minPin, maxPin}, {{PinKind::Float}}};
    ScriptNode getDtInUpdate{23, ScriptNodeType::GetDeltaTime, {}, {{PinKind::Float}}};
    ScriptNode makeVec{
        24, ScriptNodeType::MakeVector3, {{PinKind::Float}, {PinKind::Float}, {PinKind::Float}}, {{PinKind::Vector3}}};
    ScriptNode setPosUpdate{25,
                            ScriptNodeType::SetPosition,
                            {{PinKind::Execution}, {PinKind::Entity}, {PinKind::Vector3}},
                            {{PinKind::Execution}}};

    graph.nodes = {onStart,  getSelf,  getDtInStart,  absNode,       dotNode,  distNode,
                   add1,     add2,     add3,          setHealthNode, normNode, setPosStart,
                   onUpdate, randNode, randRangeNode, getDtInUpdate, makeVec,  setPosUpdate};

    graph.connections = {
        {1, 0, 10, 0},  // OnStart -> SetHealth
        {2, 0, 10, 1},  // GetSelf -> SetHealth.entity
        {4, 0, 7, 0},   // Abs -> Add1.a
        {5, 0, 7, 1},   // Dot -> Add1.b
        {7, 0, 8, 0},   // Add1 -> Add2.a
        {6, 0, 8, 1},   // Distance -> Add2.b
        {8, 0, 9, 0},   // Add2 -> Add3.a
        {3, 0, 9, 1},   // GetDeltaTime(Start) -> Add3.b
        {9, 0, 10, 2},  // Add3 -> SetHealth.health
        {10, 0, 12, 0}, // SetHealth -> SetPosition(Start)
        {2, 0, 12, 1},  // GetSelf -> SetPosition(Start).entity
        {11, 0, 12, 2}, // Normalize -> SetPosition(Start).pos
        {20, 0, 25, 0}, // OnUpdate -> SetPosition(Update)
        {2, 0, 25, 1},  // GetSelf -> SetPosition(Update).entity
        {22, 0, 24, 0}, // RandomRange -> MakeVector3.x
        {21, 0, 24, 1}, // Random -> MakeVector3.y
        {23, 0, 24, 2}, // GetDeltaTime(Update) -> MakeVector3.z
        {24, 0, 25, 2}, // MakeVector3 -> SetPosition(Update).pos
    };

    const ScriptCompileResult compiled = VisualScriptCompiler::Compile(graph);
    ASSERT_TRUE(compiled.success);
    EXPECT_TRUE(compiled.errors.empty());
    // Outside Update(float dt), GetDeltaTime must emit getDeltaTime(); inside Update(float dt), dt.
    EXPECT_STR_CONTAINS(compiled.angelScriptSource, "getDeltaTime()");
    EXPECT_STR_CONTAINS(compiled.angelScriptSource, "= dt;");

#ifdef SPARK_ANGELSCRIPT_SUPPORT
    World world;
    ScopedBoundWorld bound(&world);
    (void)world.CreateEntity("DummyEntityZero");
    const EntityID entity = world.CreateEntity("VisualMathEntity");
    EXPECT_NE(static_cast<uint32_t>(entity), 0u);
    world.AddComponent<Transform>(entity);
    world.AddComponent<HealthComponent>(entity, HealthComponent{1.0f, 100.0f});

    AngelScriptEngine engine;
    ASSERT_TRUE(engine.Initialize());
    ASSERT_TRUE(engine.CompileScriptFromString(compiled.angelScriptSource, "W2VisualMathMod"));
    // Attach directly without post-compile string rewriting: AttachScript must populate selfEntity!
    ASSERT_TRUE(engine.AttachScript(entity, "W2VisualMathProbe", "W2VisualMathMod"));

    engine.CallStart(entity);
    EXPECT_FALSE(engine.IsScriptFaulted(entity));
    EXPECT_NEAR(ASGetHealth(entity), 24.5f, 1e-3f);
    const DirectX::XMFLOAT3 startPos = ASGetPosition(entity);
    EXPECT_NEAR(startPos.x, 0.0f, 1e-4f);
    EXPECT_NEAR(startPos.y, 0.6f, 1e-4f);
    EXPECT_NEAR(startPos.z, 0.8f, 1e-4f);

    engine.CallUpdate(entity, 0.25f);
    EXPECT_FALSE(engine.IsScriptFaulted(entity));
    const DirectX::XMFLOAT3 updatePos = ASGetPosition(entity);
    EXPECT_GE(updatePos.x, 10.0f);
    EXPECT_LE(updatePos.x, 20.0f);
    EXPECT_GE(updatePos.y, 0.0f);
    EXPECT_LE(updatePos.y, 1.0f);
    EXPECT_NEAR(updatePos.z, 0.25f, 1e-4f);

    engine.Shutdown();
#endif
}

// ============================================================================
// 6. [S2-HIGH-06] VisualScript SanitizeIdentifier escapes reserved keywords
// ============================================================================

TEST(Wave2ScriptStreamPak_VisualScriptSanitizeIdentifierEscapesKeywords)
{
    using namespace Spark::Scripting;

    VisualScriptGraph graph;
    graph.className = "class";
    graph.variables.push_back({"return", PinKind::Float, "15.0f"});
    graph.variables.push_back({"float", PinKind::Float, "5.0f"});
    graph.variables.push_back({"selfEntity", PinKind::Float, "3.0f"});
    graph.variables.push_back({"dt", PinKind::Float, "2.0f"});

    ScriptNode onUpdate{1, ScriptNodeType::OnUpdate, {}, {{PinKind::Execution}, {PinKind::Float}}};
    ScriptNode getRet{2, ScriptNodeType::GetVariable, {}, {{PinKind::Float}}, {{"name", "return"}}};
    ScriptNode getDtVar{3, ScriptNodeType::GetVariable, {}, {{PinKind::Float}}, {{"name", "dt"}}};
    ScriptNode addVars{4, ScriptNodeType::Add, {{PinKind::Float}, {PinKind::Float}}, {{PinKind::Float}}};
    ScriptNode setFloatVar{5,
                           ScriptNodeType::SetVariable,
                           {{PinKind::Execution}, {PinKind::Float}},
                           {{PinKind::Execution}},
                           {{"name", "float"}}};

    graph.nodes = {onUpdate, getRet, getDtVar, addVars, setFloatVar};
    graph.connections = {
        {1, 0, 5, 0},
        {2, 0, 4, 0},
        {3, 0, 4, 1},
        {4, 0, 5, 1},
    };

    FunctionGraph fn;
    fn.name = "while";
    fn.returnType = PinKind::Float;
    fn.parameters.push_back({"in", PinKind::Float, ""});
    ScriptNode retNode{1, ScriptNodeType::ReturnValue, {{PinKind::Execution}, {PinKind::Float, {9.0f, 0, 0, 0}}}, {}};
    fn.nodes = {retNode};
    graph.functions.push_back(std::move(fn));

    const ScriptCompileResult result = VisualScriptCompiler::Compile(graph);
    ASSERT_TRUE(result.success);
    EXPECT_STR_CONTAINS(result.angelScriptSource, "class vs_kw_class");
    EXPECT_STR_CONTAINS(result.angelScriptSource, "float vs_kw_return = 15.0f;");
    EXPECT_STR_CONTAINS(result.angelScriptSource, "float vs_kw_dt = 2.0f;");
    EXPECT_STR_CONTAINS(result.angelScriptSource, "float vs_kw_while(float vs_kw_in)");

#ifdef SPARK_ANGELSCRIPT_SUPPORT
    World world;
    ScopedBoundWorld bound(&world);
    const EntityID entity = world.CreateEntity("KeywordActor");

    AngelScriptEngine engine;
    ASSERT_TRUE(engine.Initialize());
    ASSERT_TRUE(engine.CompileScriptFromString(result.angelScriptSource, "W2KeywordMod"));
    ASSERT_TRUE(engine.AttachScript(entity, "vs_kw_class", "W2KeywordMod"));
    engine.CallUpdate(entity, 0.5f);
    EXPECT_FALSE(engine.IsScriptFaulted(entity));
    engine.Shutdown();
#endif
}

// ============================================================================
// 7. [P0-5]/[S2-HIGH-01]/[AU-HIGH-15] DirectStorage callback no-deadlock & retained data
// ============================================================================

TEST(Wave2ScriptStreamPak_DirectStorageCallbackGetLoadedDataNoDeadlockAndRetained)
{
    TempDirGuard temp("dstorage_retain");
    const std::string expected = "SparkEngine_Wave2_DirectStorage_Payload_Bytes_9876543210";
    const fs::path assetFile = temp.path / "payload.bin";
    WriteTextFile(assetFile, expected);

    auto& loader = Spark::Streaming::DirectStorageLoader::GetInstance();
    loader.Shutdown();
    ASSERT_TRUE(loader.Initialize());

    // Queue a request and cancel it BEFORE Flush(): must succeed and never run.
    std::atomic<uint32_t> cancelledCallbackFires{0};
    Spark::Streaming::LoadRequest cancelReq;
    cancelReq.filePath = assetFile.string();
    cancelReq.destination = Spark::Streaming::LoadDestination::CPUMemory;
    cancelReq.callback = [&](Spark::Streaming::LoadRequestHandle, Spark::Streaming::LoadStatus)
    { cancelledCallbackFires.fetch_add(1, std::memory_order_relaxed); };

    const auto cancelledHandle = loader.Submit(cancelReq);
    ASSERT_TRUE(cancelledHandle.IsValid());
    EXPECT_EQ(static_cast<uint8_t>(loader.GetStatus(cancelledHandle)),
              static_cast<uint8_t>(Spark::Streaming::LoadStatus::Pending));
    EXPECT_TRUE(loader.Cancel(cancelledHandle));
    EXPECT_EQ(static_cast<uint8_t>(loader.GetStatus(cancelledHandle)),
              static_cast<uint8_t>(Spark::Streaming::LoadStatus::Failed));

    // Submit a real CPUMemory load whose callback calls GetLoadedData() and GetStatus() re-entrantly.
    std::atomic<bool> callbackDone{false};
    std::string bytesInsideCallback;
    Spark::Streaming::LoadStatus statusInsideCallback = Spark::Streaming::LoadStatus::Pending;

    Spark::Streaming::LoadRequest loadReq;
    loadReq.filePath = assetFile.string();
    loadReq.destination = Spark::Streaming::LoadDestination::CPUMemory;
    loadReq.callback = [&](Spark::Streaming::LoadRequestHandle h, Spark::Streaming::LoadStatus status)
    {
        statusInsideCallback = loader.GetStatus(h);
        uint64_t sz = 0;
        const auto* ptr = static_cast<const char*>(loader.GetLoadedData(h, &sz));
        if (ptr && sz > 0 && status == Spark::Streaming::LoadStatus::Completed)
        {
            bytesInsideCallback.assign(ptr, static_cast<size_t>(sz));
        }
        callbackDone.store(true, std::memory_order_release);
    };

    const auto handle = loader.Submit(loadReq);
    ASSERT_TRUE(handle.IsValid());
    loader.Flush();

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!callbackDone.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
    {
        loader.ProcessCompletions();
        std::this_thread::yield();
    }

    ASSERT_TRUE(callbackDone.load(std::memory_order_acquire));
    EXPECT_EQ(cancelledCallbackFires.load(), 0u);
    EXPECT_EQ(static_cast<uint8_t>(statusInsideCallback),
              static_cast<uint8_t>(Spark::Streaming::LoadStatus::Completed));
    EXPECT_EQ(bytesInsideCallback, expected);

    // Loaded bytes must remain accessible AFTER ProcessCompletions() until ReleaseLoadedData().
    uint64_t retainedSize = 0;
    const auto* retainedPtr = static_cast<const char*>(loader.GetLoadedData(handle, &retainedSize));
    ASSERT_TRUE(retainedPtr != nullptr);
    EXPECT_EQ(retainedSize, static_cast<uint64_t>(expected.size()));
    EXPECT_EQ(std::string(retainedPtr, static_cast<size_t>(retainedSize)), expected);
    EXPECT_EQ(static_cast<uint8_t>(loader.GetStatus(handle)),
              static_cast<uint8_t>(Spark::Streaming::LoadStatus::Completed));

    loader.ReleaseLoadedData(handle);
    uint64_t afterReleaseSize = 99;
    EXPECT_TRUE(loader.GetLoadedData(handle, &afterReleaseSize) == nullptr);
    EXPECT_EQ(afterReleaseSize, uint64_t{0});

    loader.Shutdown();
}

// ============================================================================
// 8. [S2-HIGH-01] DirectStorage hardware flag honesty, GPU dest & bounds check
// ============================================================================

TEST(Wave2ScriptStreamPak_DirectStorageGpuDestAndOutOfBoundsFailClosed)
{
    TempDirGuard temp("dstorage_bounds");
    const fs::path smallFile = temp.path / "small.bin";
    WriteTextFile(smallFile, "0123456789");

    auto& loader = Spark::Streaming::DirectStorageLoader::GetInstance();
    loader.Shutdown();
    int dummyDevice = 1;
    ASSERT_TRUE(loader.Initialize(&dummyDevice));
    // Until an IDStorageQueue backend exists, usingDirectStorage must remain false.
    EXPECT_FALSE(loader.IsHardwareAvailable());
    EXPECT_FALSE(loader.GetStats().usingDirectStorage);

    std::atomic<uint32_t> doneCount{0};
    Spark::Streaming::LoadStatus gpuStatus = Spark::Streaming::LoadStatus::Pending;
    Spark::Streaming::LoadStatus oobStatus = Spark::Streaming::LoadStatus::Pending;

    Spark::Streaming::LoadRequest gpuReq;
    gpuReq.filePath = smallFile.string();
    gpuReq.destination = Spark::Streaming::LoadDestination::GPUTexture;
    gpuReq.callback = [&](Spark::Streaming::LoadRequestHandle, Spark::Streaming::LoadStatus st)
    {
        gpuStatus = st;
        doneCount.fetch_add(1, std::memory_order_release);
    };

    Spark::Streaming::LoadRequest oobReq;
    oobReq.filePath = smallFile.string();
    oobReq.fileOffset = 4;
    oobReq.loadSize = 32; // Exceeds 10-byte file
    oobReq.destination = Spark::Streaming::LoadDestination::CPUMemory;
    oobReq.callback = [&](Spark::Streaming::LoadRequestHandle, Spark::Streaming::LoadStatus st)
    {
        oobStatus = st;
        doneCount.fetch_add(1, std::memory_order_release);
    };

    const auto gpuHandle = loader.Submit(gpuReq);
    const auto oobHandle = loader.Submit(oobReq);
    loader.Flush();

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (doneCount.load(std::memory_order_acquire) < 2 && std::chrono::steady_clock::now() < deadline)
    {
        loader.ProcessCompletions();
        std::this_thread::yield();
    }

    EXPECT_EQ(doneCount.load(std::memory_order_acquire), 2u);
    EXPECT_EQ(static_cast<uint8_t>(gpuStatus), static_cast<uint8_t>(Spark::Streaming::LoadStatus::Failed));
    EXPECT_EQ(static_cast<uint8_t>(oobStatus), static_cast<uint8_t>(Spark::Streaming::LoadStatus::Failed));
    EXPECT_TRUE(loader.GetLoadedData(gpuHandle) == nullptr);
    EXPECT_TRUE(loader.GetLoadedData(oobHandle) == nullptr);

    loader.Shutdown();
}

// ============================================================================
// 9. [S2-HIGH-02]/[AU-HIGH-14] AreaAssetLoader re-entrant Update() & alive token
// ============================================================================

TEST(Wave2ScriptStreamPak_AreaAssetLoaderCallbackUnloadAndDestructorSafety)
{
    const fs::path relDir = fs::path("spark_w2_tmp_area_assets");
    std::error_code ec;
    fs::create_directories(relDir, ec);
    const fs::path relAssetA = relDir / "prop_a.mesh";
    const fs::path relAssetB = relDir / "prop_b.mesh";
    WriteTextFile(relAssetA, "mesh_a_bytes");
    WriteTextFile(relAssetB, "mesh_b_bytes");

    auto& ds = Spark::Streaming::DirectStorageLoader::GetInstance();
    ds.Shutdown();
    ASSERT_TRUE(ds.Initialize());

    // 1. Re-entrant BeginAreaUnload inside Update() -> onComplete must not invalidate iterators.
    {
        Spark::Streaming::AreaAssetLoader areaLoader;
        areaLoader.Initialize();

        Spark::Streaming::SceneManifest m1;
        m1.name = "AreaOne";
        m1.meshPaths = {relAssetA.generic_string()};

        Spark::Streaming::SceneManifest m2;
        m2.name = "AreaTwo";
        m2.meshPaths = {relAssetB.generic_string()};

        areaLoader.SetManifest(101, m1);
        areaLoader.SetManifest(102, m2);

        bool callbackFired = false;
        areaLoader.BeginAreaLoad(101,
                                 [&](Spark::Streaming::AreaID id)
                                 {
                                     callbackFired = true;
                                     areaLoader.BeginAreaUnload(id, {});
                                     areaLoader.BeginAreaUnload(102, {});
                                 });
        areaLoader.BeginAreaLoad(102, [](Spark::Streaming::AreaID) {});

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!callbackFired && std::chrono::steady_clock::now() < deadline)
        {
            areaLoader.Update();
            std::this_thread::yield();
        }

        EXPECT_TRUE(callbackFired);
        EXPECT_EQ(areaLoader.GetLoadedAssetCount(101), size_t{0});
        areaLoader.Shutdown();
    }

    // 2. Destroying AreaAssetLoader with in-flight loads must cancel/guard via m_aliveToken without UAF.
    {
        Spark::Streaming::AreaAssetLoader transientLoader;
        transientLoader.Initialize();

        Spark::Streaming::SceneManifest m;
        m.name = "Transient";
        m.meshPaths = {relAssetA.generic_string(), relAssetB.generic_string()};
        transientLoader.SetManifest(202, m);
        transientLoader.BeginAreaLoad(202, [](Spark::Streaming::AreaID) {});
    }
    ds.ProcessCompletions();
    ds.Shutdown();

    fs::remove_all(relDir, ec);
}

// ============================================================================
// 10. [S2-HIGH-02]/[AU-HIGH-13] SeamlessAreaManager UnregisterArea while Loading
// ============================================================================

TEST(Wave2ScriptStreamPak_SeamlessAreaUnregisterWhileLoadingAndFailedManifest)
{
    const fs::path relDir = fs::path("spark_w2_tmp_seamless_assets");
    std::error_code ec;
    fs::create_directories(relDir, ec);
    const fs::path realMesh = relDir / "terrain.mesh";
    WriteTextFile(realMesh, "terrain_payload_bytes");

    auto& mgr = Spark::Streaming::SeamlessAreaManager::GetInstance();
    mgr.Shutdown();
    mgr.Initialize();

    Spark::Streaming::StreamingConfig cfg;
    cfg.loadRadius = 500.0f;
    cfg.unloadRadius = 900.0f;
    cfg.updateInterval = 0.0f;
    cfg.maxConcurrentLoads = 1;
    cfg.directionalBias = 0.0f;
    mgr.SetConfig(cfg);

    // Area 1 has higher priority and an async file manifest -> enters AreaState::Loading and consumes the 1 slot.
    Spark::Streaming::AreaDefinition area1;
    area1.areaId = 1;
    area1.name = "LoadingZone";
    area1.boundsMin = {-20.0f, -20.0f, -20.0f};
    area1.boundsMax = {20.0f, 20.0f, 20.0f};
    area1.priority = 10;

    Spark::Streaming::SceneManifest asyncManifest;
    asyncManifest.name = "LoadingZone";
    asyncManifest.meshPaths = {realMesh.generic_string()};

    // Area 2 has lower priority and no manifest -> blocked behind Area 1 while maxConcurrentLoads == 1.
    Spark::Streaming::AreaDefinition area2;
    area2.areaId = 2;
    area2.name = "WaitingZone";
    area2.boundsMin = {30.0f, -20.0f, -20.0f};
    area2.boundsMax = {60.0f, 20.0f, 20.0f};
    area2.priority = 1;

    mgr.RegisterArea(area1, asyncManifest);
    mgr.RegisterArea(area2);
    mgr.SetPlayerState({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});

    mgr.Update(0.1f);
    EXPECT_EQ(static_cast<int>(mgr.GetAreaState(1)), static_cast<int>(Spark::Streaming::AreaState::Loading));
    EXPECT_EQ(static_cast<int>(mgr.GetAreaState(2)), static_cast<int>(Spark::Streaming::AreaState::Unloaded));

    // Unregistering Area 1 while Loading must decrement m_activeLoadCount so Area 2 can load on the next tick.
    mgr.UnregisterArea(1);
    mgr.Update(0.1f);
    EXPECT_EQ(static_cast<int>(mgr.GetAreaState(2)), static_cast<int>(Spark::Streaming::AreaState::Loaded));

    // Area 3 lists only missing assets -> must NOT be marked AreaState::Loaded when all assets fail.
    Spark::Streaming::AreaDefinition area3;
    area3.areaId = 3;
    area3.name = "BrokenManifestZone";
    area3.boundsMin = {-10.0f, -10.0f, -10.0f};
    area3.boundsMax = {10.0f, 10.0f, 10.0f};
    area3.priority = 5;

    Spark::Streaming::SceneManifest brokenManifest;
    brokenManifest.name = "BrokenManifestZone";
    brokenManifest.meshPaths = {"spark_w2_tmp_seamless_assets/does_not_exist_1.mesh",
                                "spark_w2_tmp_seamless_assets/does_not_exist_2.mesh"};

    mgr.RegisterArea(area3, brokenManifest);
    mgr.Update(0.1f);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (mgr.GetAreaState(3) == Spark::Streaming::AreaState::Loading && std::chrono::steady_clock::now() < deadline)
    {
        mgr.Update(0.05f);
        std::this_thread::yield();
    }

    EXPECT_EQ(static_cast<int>(mgr.GetAreaState(3)), static_cast<int>(Spark::Streaming::AreaState::Unloaded));

    mgr.Shutdown();
    fs::remove_all(relDir, ec);
}

// ============================================================================
// 11. [S2-HIGH-03]+[S4-MED-03] SparkPak Zstd/Deflate write, ListFiles boundary, UTF-8 FNV1a
// ============================================================================

TEST(Wave2ScriptStreamPak_SparkPakCompressionRoundTripListFilesBoundaryAndUtf8Hash)
{
    TempDirGuard temp("sparkpak_w2");

    // Verify UTF-8 high-bit bytes hash identically to unsigned byte-wise FNV-1a (no char sign-extension).
    const std::string utf8Path = "textures/caf\xC3\xA9_albedo.png";
    EXPECT_EQ(Spark::PakFNV1a(utf8Path), ReferenceUnsignedFNV1a(utf8Path));

    // Unsafe virtual paths must cause Finalize() to fail closed without creating an archive.
    const fs::path rejectedPak = temp.path / "rejected.spk";
    {
        Spark::SparkPakWriter badWriter;
        badWriter.AddFile("../escape.bin", {1, 2, 3}, false);
        EXPECT_FALSE(badWriter.Finalize(rejectedPak.string()));
        EXPECT_FALSE(fs::exists(rejectedPak));
    }

    // Highly compressible 32 KiB payload exercises Zstd (when available) or Deflate round-trip.
    std::vector<uint8_t> compressible(32 * 1024);
    for (size_t i = 0; i < compressible.size(); ++i)
    {
        compressible[i] = static_cast<uint8_t>(i & 3u);
    }
    const std::vector<uint8_t> hdBytes = {0xAA, 0xBB, 0xCC, 0xDD};
    const std::vector<uint8_t> utf8Bytes = {0x10, 0x20, 0x30};

    const fs::path validPak = temp.path / "assets.spk";
    Spark::SparkPakWriter writer;
    writer.AddFile("textures/brick.png", compressible, true);
    writer.AddFile("textures_hd/stone.png", hdBytes, false);
    writer.AddFile(utf8Path, utf8Bytes, false);
    ASSERT_TRUE(writer.Finalize(validPak.string()));

#if defined(SPARK_ZSTD_AVAILABLE) || defined(SPARK_MINIZ_AVAILABLE)
    std::error_code sizeEc;
    const auto archiveBytes = fs::file_size(validPak, sizeEc);
    ASSERT_FALSE(sizeEc);
    // Compressed payload must actually be written rather than raw 32 KiB uncompressed bytes.
    EXPECT_LT(archiveBytes, static_cast<uintmax_t>(compressible.size()));
#endif

    Spark::SparkPakReader reader;
    ASSERT_TRUE(reader.Open(validPak.string()));
    EXPECT_EQ(reader.GetEntryCount(), 3u);
    EXPECT_TRUE(reader.ReadFile("textures/brick.png") == compressible);
    EXPECT_TRUE(reader.ReadFile(utf8Path) == utf8Bytes);

    // ListFiles("textures", ".png") must enforce a '/' directory boundary and exclude "textures_hd/stone.png".
    const auto listedNoSlash = reader.ListFiles("textures", ".png");
    const auto listedWithSlash = reader.ListFiles("textures/", ".png");
    EXPECT_EQ(listedNoSlash.size(), size_t{2});
    EXPECT_TRUE(listedNoSlash == listedWithSlash);
    EXPECT_TRUE(std::find(listedNoSlash.begin(), listedNoSlash.end(), "textures_hd/stone.png") == listedNoSlash.end());

    reader.Close();
}

// ============================================================================
// 12. [P1-6]/[S2-HIGH-04] ModuleHotReload multi-generation shadow paths & failed retry
// ============================================================================

TEST(Wave2ScriptStreamPak_ModuleHotReloadMultiGenerationAndFailedRetry)
{
    TempDirGuard temp("module_hotreload_gen");
    const fs::path dllPath = temp.path / "SparkGameTestMod.dll";
    const fs::path sidecarPath = fs::path(dllPath.string() + ".sparkabi");

    WriteTextFile(dllPath, "dll_v0");
    WriteTextFile(sidecarPath, "abi_v0");

    auto& hr = Spark::HotReload::ModuleHotReload::GetInstance();
    hr.Shutdown();
    hr.Initialize(0.1f);
    hr.SetReloadCooldown(0.5f);

    ASSERT_TRUE(hr.RegisterModule("SparkGameTestMod", dllPath));

    // Keep the active shadow file open via an ifstream (simulating an OS-mapped DLL image)
    // until m_onUnload retires the previous generation.
    std::unique_ptr<std::ifstream> mappedHandle;
    std::unique_ptr<std::ifstream> stagedHandle;
    std::vector<fs::path> observedShadows;
    bool allowReload = true;

    hr.SetCallbacks([&](const std::string&) { mappedHandle = std::move(stagedHandle); },
                    [&](const std::string&, const fs::path& shadowDll) -> bool
                    {
                        if (!allowReload)
                        {
                            return false;
                        }
                        auto stream = std::make_unique<std::ifstream>(shadowDll, std::ios::binary);
                        if (!stream->is_open())
                        {
                            return false;
                        }
                        observedShadows.push_back(shadowDll);
                        stagedHandle = std::move(stream);
                        return true;
                    });

    // Reload #1 -> #2 -> #3 consecutively while prior generation remains open during staging.
    WriteTextFile(dllPath, "dll_v1");
    EXPECT_TRUE(hr.ForceReload("SparkGameTestMod") == Spark::HotReload::ReloadResult::Success);

    WriteTextFile(dllPath, "dll_v2");
    EXPECT_TRUE(hr.ForceReload("SparkGameTestMod") == Spark::HotReload::ReloadResult::Success);

    WriteTextFile(dllPath, "dll_v3");
    EXPECT_TRUE(hr.ForceReload("SparkGameTestMod") == Spark::HotReload::ReloadResult::Success);

    ASSERT_EQ(observedShadows.size(), size_t{3});
    EXPECT_NE(observedShadows[0], observedShadows[1]);
    EXPECT_NE(observedShadows[1], observedShadows[2]);
    EXPECT_NE(observedShadows[0], observedShadows[2]);
    EXPECT_EQ(hr.GetTotalReloadCount(), 3u);

    // Failed reload in Update() must NOT latch lastWriteTime, so the next Update() after cooldown retries.
    std::error_code ec;
    const auto bumpedTime = fs::last_write_time(dllPath, ec) + std::chrono::seconds(10);
    fs::last_write_time(dllPath, bumpedTime, ec);

    std::this_thread::sleep_for(std::chrono::milliseconds(550));
    allowReload = false;
    hr.Update(0.2f); // Fails with LoadFailed
    EXPECT_EQ(hr.GetTotalReloadCount(), 3u);

    allowReload = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(550));
    hr.Update(0.2f); // Must retry same bumpedTime and succeed!
    EXPECT_EQ(hr.GetTotalReloadCount(), 4u);

    mappedHandle.reset();
    stagedHandle.reset();
    hr.Shutdown();
}

// ============================================================================
// 13. [S2-MED-07] VFS regular-file shadowing, null provider guard, ModSystem cycle check
// ============================================================================

TEST(Wave2ScriptStreamPak_VfsDirectoryShadowNullMountAndModCycleDetection)
{
    TempDirGuard temp("vfs_mod_w2");
    const fs::path engineRoot = temp.path / "engine";
    const fs::path modRoot = temp.path / "mod";
    fs::create_directories(engineRoot);
    fs::create_directories(modRoot / "config.cfg"); // Directory with same name as engine regular file!
    WriteTextFile(engineRoot / "config.cfg", "fov=90");

    auto& vfs = Spark::VirtualFileSystem::GetInstance();
    vfs.Shutdown();
    ASSERT_TRUE(vfs.Initialize());

    vfs.Mount("null_provider", nullptr, Spark::MOD_PRIORITY);
    EXPECT_EQ(vfs.GetMountCount(), 0u);

    vfs.Mount("engine", std::make_unique<Spark::LocalFileProvider>(engineRoot.string()), Spark::ENGINE_PRIORITY);
    vfs.Mount("mod", std::make_unique<Spark::LocalFileProvider>(modRoot.string()), Spark::MOD_PRIORITY);
    EXPECT_EQ(vfs.GetMountCount(), 2u);

    // Mod's directory named "config.cfg" must NOT shadow engine's regular file "config.cfg".
    EXPECT_TRUE(vfs.Exists("config.cfg"));
    EXPECT_EQ(vfs.ResolveProvider("config.cfg"), std::string("engine"));
    EXPECT_EQ(vfs.ReadTextFile("config.cfg"), std::string("fov=90"));

    // Unsafe directory arguments to ListFiles must fail closed.
    EXPECT_TRUE(vfs.ListFiles("../").empty());
    EXPECT_TRUE(vfs.ListFiles("C:/Windows").empty());
    vfs.Shutdown();

    // ModSystem cyclic dependencies A <-> B must be rejected by both AreDependenciesMet and LoadEnabledMods.
    const fs::path modsRoot = temp.path / "mods";
    WriteTextFile(modsRoot / "ModA" / "mod.json",
                  "{\"id\":\"mod_a\",\"name\":\"Mod A\",\"version\":\"1.0.0\",\"dependencies\":[\"mod_b\"]}");
    WriteTextFile(modsRoot / "ModB" / "mod.json",
                  "{\"id\":\"mod_b\",\"name\":\"Mod B\",\"version\":\"1.0.0\",\"dependencies\":[\"mod_a\"]}");

    Spark::ModSystem modSystem;
    EXPECT_EQ(modSystem.ScanForMods(modsRoot.string()), size_t{2});
    EXPECT_TRUE(modSystem.EnableMod("mod_a"));
    EXPECT_TRUE(modSystem.EnableMod("mod_b"));
    EXPECT_FALSE(modSystem.AreDependenciesMet("mod_a"));
    EXPECT_FALSE(modSystem.AreDependenciesMet("mod_b"));
    EXPECT_FALSE(modSystem.LoadEnabledMods());
}

// ============================================================================
// 14. [S2-MED-06] LoadingScreen Cancel OnComplete(false) & NaN weight sanitization
// ============================================================================

TEST(Wave2ScriptStreamPak_LoadingScreenCancelCallbackAndNaNWeightSanitization)
{
    // 1. Cancel() inside a running task transitions to Cancelled and fires OnComplete(false) once.
    {
        Spark::LoadingScreen ls;
        ls.BeginLoading("MidTaskCancel");

        int completeCount = 0;
        bool lastResult = true;
        ls.OnComplete(
            [&](bool ok)
            {
                ++completeCount;
                lastResult = ok;
            });

        int secondTaskRuns = 0;
        ls.AddTask("cancel_here", 1.0f,
                   [&]()
                   {
                       ls.Cancel();
                       return true;
                   });
        ls.AddTask("never_runs", 1.0f,
                   [&]()
                   {
                       ++secondTaskRuns;
                       return true;
                   });

        ls.Execute();
        EXPECT_EQ(static_cast<int>(ls.GetState()), static_cast<int>(Spark::LoadingState::Cancelled));
        EXPECT_EQ(secondTaskRuns, 0);
        EXPECT_EQ(completeCount, 1);
        EXPECT_FALSE(lastResult);
    }

    // 2. Cancel() before Execute() fires OnComplete(false) once and does not double-fire on Execute().
    {
        Spark::LoadingScreen ls;
        ls.BeginLoading("PreExecCancel");

        int completeCount = 0;
        bool lastResult = true;
        ls.OnComplete(
            [&](bool ok)
            {
                ++completeCount;
                lastResult = ok;
            });

        ls.AddTask("skipped", 1.0f, []() { return true; });
        ls.Cancel();
        EXPECT_EQ(static_cast<int>(ls.GetState()), static_cast<int>(Spark::LoadingState::Cancelled));
        EXPECT_EQ(completeCount, 1);
        EXPECT_FALSE(lastResult);

        ls.Execute();
        EXPECT_EQ(completeCount, 1);
        EXPECT_EQ(static_cast<int>(ls.GetState()), static_cast<int>(Spark::LoadingState::Cancelled));
    }

    // 3. NaN / negative weights must not poison progress or Console_GetStatus().
    {
        Spark::LoadingScreen ls;
        ls.BeginLoading("SanitizedWeights");
        const float nanVal = std::numeric_limits<float>::quiet_NaN();
        ls.AddTask("nan_weight", nanVal, []() { return true; });
        ls.AddTask("neg_weight", -5.0f, []() { return true; });
        ls.AddTask("valid_weight", 2.0f, []() { return true; });
        ls.Execute();

        EXPECT_EQ(static_cast<int>(ls.GetState()), static_cast<int>(Spark::LoadingState::Completed));
        EXPECT_TRUE(std::isfinite(ls.GetProgress()));
        EXPECT_NEAR(ls.GetProgress(), 1.0f, 1e-4f);
        EXPECT_STR_CONTAINS(ls.Console_GetStatus(), "Progress: 100%");
    }

    // 4. [REV-W2-02] Re-entrant BeginLoading() inside a task callback must terminate old Execute() cleanly without OOB.
    {
        Spark::LoadingScreen ls;
        ls.BeginLoading("OuterSession");
        int staleSecondTaskRuns = 0;
        ls.AddTask("reset_mid_flight", 1.0f,
                   [&]()
                   {
                       ls.BeginLoading("InnerSession");
                       return true;
                   });
        ls.AddTask("must_not_index_cleared_vector", 1.0f,
                   [&]()
                   {
                       ++staleSecondTaskRuns;
                       return true;
                   });
        ls.Execute();
        EXPECT_EQ(staleSecondTaskRuns, 0);
        EXPECT_EQ(static_cast<int>(ls.GetState()), static_cast<int>(Spark::LoadingState::Idle));
    }
}
