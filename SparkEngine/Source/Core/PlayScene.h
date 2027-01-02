/**
 * @file PlayScene.h
 * @brief Describes the scene handed from the editor to a play session.
 */
#pragma once

#include <filesystem>
#include <string>

class EngineContext;
class World;

namespace Spark
{
    /// Host-only editor play controls. All calls run on the game thread. The template
    /// service owns the binding until the owning session closes or its World detaches.
    /// Configure before module OnLoad, with the active project as working directory.
    bool ConfigurePlayScene(EngineContext& context, const std::string& pathUtf8, bool standalone = false,
                            bool runScripts = false);
    bool IsStandaloneSceneReady(EngineContext& context);
    bool IsPlaySceneActive(EngineContext& context);

    /// Poll before OnUpdate. Returns true only when a new snapshot was applied.
    /// Unchanged frames perform no file reads or scene allocations.
    bool PollPlayScene(EngineContext& context);

    namespace ReflectedSceneDetail
    {
        /// Read only the editor's current image into a disposable, isolated World.
        /// A failed or partial publication must never roll a live game back to .bak.
        bool ReadPlaySceneSnapshot(::World& staging, const std::filesystem::path& path, std::string& reason);
    } // namespace ReflectedSceneDetail
} // namespace Spark
