/**
 * @brief Host startup only. Keep save slots separate across games and disposable export checks.
 */
#pragma once

#include "EngineSettings.h"
#include "StandaloneLaunch.h"
#include "Engine/SaveSystem/SaveSystem.h"

namespace Spark::Standalone
{
    inline bool InitializeSaves()
    {
        namespace fs = std::filesystem;
        auto& saves = SaveSystem::GetInstance();
        if (!launch.packaged)
        {
            return saves.Initialize(UserPaths::ResolveSaveDirectory());
        }

        // Never migrate shared legacy saves or fall back to the package's working directory.
        saves.SetSaveDirectory({});
        launch.savesReady = false;
        fs::path directory;
        if (!launch.receipt.empty())
        {
            // The exporter owns this fresh parent and removes it after the player exits.
            directory = launch.receipt.parent_path() / "VerificationSaves";
            std::error_code error;
            if (SaveFileDurability::PathContainsLinkOrReparseEscape(directory) ||
                !fs::create_directory(directory, error))
            {
                return false;
            }
        }
        else
        {
            const auto base = UserPaths::GetUserDataDir();
            if (!base.is_absolute() || !ValidGameId(launch.saveId))
            {
                return false;
            }
            directory = base / "Games" / launch.saveId / "Saves";
        }

        // SaveSystem's NativeSavePath decodes UTF-8 on both platforms.
        const auto utf8 = directory.generic_u8string();
        launch.savesReady = saves.Initialize({reinterpret_cast<const char*>(utf8.data()), utf8.size()});
        if (!launch.savesReady)
        {
            saves.SetSaveDirectory({});
        }
        return launch.savesReady;
    }
} // namespace Spark::Standalone
