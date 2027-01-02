/**
 * @file TFWorldSetup.cpp
 * @brief Scene/terrain load, WorldServer/AreaServer boot, origin-rebase driving.
 *
 * Terrain model: procedural heightfield — dune base + a canyon separating the
 * SW/SE quadrants + one flat plateau per region (from regions.json). Every
 * object in cindral_wastes.scene is authored at its region's plateau height,
 * so TerrainHeightAt() and the scene agree exactly at every build site.
 *
 * Split per the repo file-size rules (mirrors the TFRegionSystem/-Net split):
 * this file owns lifecycle + scene/terrain/collision; draw helpers live in
 * TFWorldSetupDraw.cpp, frame composition in TFWorldSetupRender.cpp, network
 * boot in TFWorldSetupNet.cpp, frame driving in TFWorldSetupUpdate.cpp.
 */
#include "World/TFWorldSetup.h"

#include "World/TFAssetPaths.h"
#include "World/TFWeatherFx.h"
#include "World/TFWorldCollision.h"

#include "Data/TFDataTables.h"

#include <Spark/IEngineContext.h>
#include <Spark/Mesh.h>
#include <Spark/ModuleLog.h>
#include <Spark/NativeDiagnostics.h>
#include <Spark/NativeGraphics.h>
#include <Spark/SceneManager.h>
#include <Spark/SparkEngineCamera.h>

#ifdef ENABLE_NETWORKING
#include <Spark/NativeNetwork.h>
#endif

#include <cstdint>
#include <string>

namespace Terrafront
{

    namespace
    {

        constexpr const char* kFallbackScenePath = "Assets/Scenes/MMOFPS/cindral_wastes.scene";
        // Continents lane: the additive sanctuary zone (see TFSanctuaryZone.h).
        constexpr const char* kSanctuaryScenePath = "Assets/Scenes/MMOFPS/sanctuary_haven.scene";
        constexpr float kOriginRebaseThreshold = 8192.0f; // > continent diagonal: mechanism wired but
                                                          // inert on the 4km map. TF-W2: lower once
                                                          // replication is origin-offset aware.

    } // namespace

    TFWorldSetup::TFWorldSetup() = default;
    TFWorldSetup::~TFWorldSetup()
    {
        if (m_initialized)
        {
            Shutdown();
        }
        if (m_origin)
        {
            Spark::NativeDiagnostics::WorldOriginDestroy(m_origin);
            m_origin = nullptr;
        }
#ifdef ENABLE_NETWORKING
        if (m_areaServer)
        {
            Spark::Net::NativeNetwork::DestroyAreaServer(m_areaServer);
            m_areaServer = nullptr;
        }
        if (m_worldServer)
        {
            Spark::Net::NativeNetwork::DestroyWorldServer(m_worldServer);
            m_worldServer = nullptr;
        }
#endif
    }

    bool TFWorldSetup::Initialize(TFGameContext& ctx, TFEventBus& events)
    {
        m_ctx = &ctx;
        m_events = &events;

        if (!EnsureContextContentRoot(ctx))
        {
            Spark::ModuleLog::Error("[TF] content root canonicalization failed");
            return false;
        }
        m_contentRoot = ctx.contentRoot;
        m_contentRootUtf8 = ctx.contentRootUtf8;

        if (m_origin)
        {
            Spark::NativeDiagnostics::WorldOriginDestroy(m_origin);
        }
        m_origin = Spark::NativeDiagnostics::WorldOriginCreate();
        Spark::NativeDiagnostics::WorldOriginSetThreshold(m_origin, kOriginRebaseThreshold);
        Spark::NativeDiagnostics::WorldOriginSetEnabled(m_origin, true);

        LoadSceneAndTerrain();
        LoadSanctuaryScene();
        CreateCamera();

        // Static Jolt collision from the authored scene — built on BOTH server and
        // client (deterministic: parsed straight from the same .scene file, so it
        // works on headless dedicated servers that have no SceneManager). Terrain
        // stays analytic (TerrainHeightAt); see TFWorldCollision.h for the split.
        m_collision = std::make_unique<TFWorldCollision>();
        m_collision->Build(ctx, m_scenePath);

        // Sanctuary Haven static bodies (continents lane): a second, independent
        // TFWorldCollision over the additive zone scene. Same determinism
        // contract (parsed from the same file on both roles); inactive when the
        // file is missing or Jolt is absent.
        m_sanctuaryCollision = std::make_unique<TFWorldCollision>();
        m_sanctuaryCollision->Build(ctx, kSanctuaryScenePath);

        SyncShowcaseOutpost();
        TFWeatherFx::Get().Initialize(ctx);

        m_initialized = true;
        Spark::ModuleLog::Info("[TF] TFWorldSetup initialized (scene={}, loaded={})", m_scenePath,
                               m_sceneLoaded ? "yes" : "no");
        return true;
    }

    void TFWorldSetup::LoadSceneAndTerrain()
    {
        if (m_ctx->data && m_ctx->data->IsLoaded() && !m_ctx->data->GetContinent().scene.empty())
        {
            m_scenePath = "Assets/" + m_ctx->data->GetContinent().scene;
        }
        else
        {
            m_scenePath = kFallbackScenePath;
        }

        const std::filesystem::path resolvedSceneFile = ResolveContentFilesystemPath(m_contentRootUtf8, m_scenePath);
        if (resolvedSceneFile.empty())
        {
            m_terrainLoaded = false;
            m_sceneLoaded = false;
            Spark::ModuleLog::Warn("[TF] Rejected or missing scene path '{}' under content root; refusing load",
                                   m_scenePath);
            return;
        }
        const std::string resolvedSceneUtf8 = resolvedSceneFile.string();

        // Heightfield params live in the scene's [Terrain] section (tf* keys) so
        // authored geometry and the runtime height function share one source.
        m_terrainLoaded = TFLoadTerrainParams(resolvedSceneUtf8, m_terrain);
        if (!m_terrainLoaded)
        {
            Spark::ModuleLog::Warn(
                "[TF] Cannot read {} for terrain params; using defaults (continent handoffs refused)",
                resolvedSceneUtf8);
        }

        // The engine registers NO SceneManager in module mode (the FPS module
        // builds its own too — see SparkGameFPS Game::Initialize). Reuse the
        // engine's if one ever appears; otherwise own one, exactly like the FPS
        // module does. Requires graphics (skipped headless).
        SceneManager* sm = m_ctx->engine ? m_ctx->engine->GetSceneManager() : nullptr;
        if (!sm && m_ctx->engine && m_ctx->engine->GetGraphics())
        {
            m_ownScene = std::make_unique<SceneManager>(m_ctx->engine->GetGraphics(), m_ctx->engine->GetInput());
            sm = m_ownScene.get();
        }
        m_scene = sm;
        if (sm)
        {
            const std::wstring wpath = LoaderWidePathFromNative(resolvedSceneFile);
            m_sceneLoaded = sm->LoadScene(wpath);
            Spark::NativeDiagnostics::ConsoleLogInfo(m_ctx ? m_ctx->engine : nullptr,
                                                     std::string("[TF] scene ") + m_scenePath +
                                                         (m_sceneLoaded ? " loaded (" : " FAILED (") +
                                                         std::to_string(sm->GetObjects().size()) + " objects)");
            if (!m_sceneLoaded)
            {
                Spark::ModuleLog::Warn("[TF] Scene load failed: {} (headless or missing file?)", resolvedSceneUtf8);
            }
        }
        else
        {
            Spark::ModuleLog::Info("[TF] No SceneManager (headless server) - skipping visual scene load");
        }
        // TF-W2: feed the heightfield into ClipmapTerrain/TerrainRenderer so the
        // visual terrain matches TerrainHeightAt instead of the flat ground plane.
    }

    void TFWorldSetup::LoadSanctuaryScene()
    {
        // Continents lane: sanctuary_haven.scene is an ADDITIVE zone of the same
        // world. SceneManager::LoadScene clears its node set, so the zone gets
        // its OWN manager; RenderWorld draws both through DrawSceneObjects.
        // Requires graphics (dedicated servers skip visuals; their collision
        // comes from m_sanctuaryCollision, parsed straight from the file).
        GraphicsEngine* gfx = (m_ctx && m_ctx->engine) ? m_ctx->engine->GetGraphics() : nullptr;
        if (!gfx)
        {
            return;
        }
        const std::string path = kSanctuaryScenePath;
        const std::filesystem::path resolvedSanctuaryFile = ResolveContentFilesystemPath(m_contentRootUtf8, path);
        if (resolvedSanctuaryFile.empty())
        {
            m_sanctuaryLoaded = false;
            m_sanctuaryScene.reset();
            Spark::ModuleLog::Warn("[TF] Sanctuary scene path rejected or missing: {}", path);
            return;
        }
        m_sanctuaryScene = std::make_unique<SceneManager>(gfx, m_ctx->engine->GetInput());
        m_sanctuaryLoaded = m_sanctuaryScene->LoadScene(LoaderWidePathFromNative(resolvedSanctuaryFile));
        Spark::NativeDiagnostics::ConsoleLogInfo(
            m_ctx ? m_ctx->engine : nullptr, std::string("[TF] scene ") + path +
                                                 (m_sanctuaryLoaded ? " loaded (" : " FAILED (") +
                                                 std::to_string(m_sanctuaryScene->GetObjects().size()) + " objects)");
        if (!m_sanctuaryLoaded)
        {
            Spark::ModuleLog::Warn("[TF] Sanctuary scene load failed: {}", resolvedSanctuaryFile.string());
            m_sanctuaryScene.reset();
        }
    }

    void TFWorldSetup::SyncShowcaseOutpost()
    {
        if (!m_ctx)
        {
            return;
        }
        const auto* previousWorld = m_outpostShowcase.OwningWorld();
        const auto previousCamera = m_outpostShowcase.CameraEntity();
        const auto previousCount = m_outpostShowcase.EntityCount();
        m_outpostShowcase.Sync(m_ctx->engine, m_ctx->HasLocalPlayer(), m_fxClock, !m_ctx->InWorld());
        // Only walk the ownership probes on a stage transition, never on a steady-state frame.
        if (previousWorld != m_outpostShowcase.OwningWorld() || previousCamera != m_outpostShowcase.CameraEntity() ||
            previousCount != m_outpostShowcase.EntityCount())
        {
            Spark::ModuleLog::Info("[TF] Outpost stage live={}/{} camera={}", m_outpostShowcase.OwnedEntityCount(),
                                   m_outpostShowcase.EntityCount(), m_outpostShowcase.CameraEntity() != UINT32_MAX);
        }
    }

    void TFWorldSetup::ClearShowcaseOutpost()
    {
        m_outpostShowcase.Clear(m_ctx ? m_ctx->engine : nullptr);
    }

    const WorldPresentationDef& TFWorldSetup::Pres() const
    {
        static const WorldPresentationDef kDefault{};
        return (m_ctx && m_ctx->data && m_ctx->data->IsLoaded()) ? m_ctx->data->GetPresentation() : kDefault;
    }

    float TFWorldSetup::TerrainHeightAt(float x, float z) const
    {
        const bool haveRegions = m_ctx && m_ctx->data && m_ctx->data->IsLoaded();
        return TFTerrainHeightAt(m_terrain, haveRegions ? &m_ctx->data->GetContinent().regions : nullptr, x, z);
    }

    void TFWorldSetup::ResolveMoveCollision(const float prevPos[3], float pos[3], float vel[3], bool* grounded) const
    {
        // 1) Capsule-sweep + slide against the static scene bodies (no-op when
        //    Jolt is absent or the scene produced no bodies). The sanctuary zone
        //    bodies are a second independent set (continents lane) — the sets are
        //    ~1.7 km apart, so resolving them sequentially never double-slides.
        if (m_collision)
        {
            m_collision->ResolveMove(prevPos, pos, vel, grounded);
        }
        if (m_sanctuaryCollision)
        {
            m_sanctuaryCollision->ResolveMove(prevPos, pos, vel, grounded);
        }

        // 2) Terrain backstop at the RESOLVED column: the slide can change the
        //    final XZ after TFMoveStep's own step-7 clamp ran, and this also keeps
        //    "never below terrain" true even with physics unavailable. Identical
        //    math on server and predicting client (determinism contract).
        TFApplyTerrainBackstop(TerrainHeightAt(pos[0], pos[2]), pos, vel);
    }

} // namespace Terrafront
