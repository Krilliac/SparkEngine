#pragma once

#include "RuntimePackage.h"
#include "StandaloneIdentity.h"
#include "StandaloneLayout.h"
#if defined(__linux__) && defined(SPARK_SDL2_AVAILABLE)
#include <dlfcn.h>
#endif
#include "PlayScene.h"
#include "Utils/SaveFileDurability.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace Spark::Standalone
{
    // Only a validated marker next to this application can opt into standalone launch.
    struct Launch
    {
        bool packaged = false;
        bool scripts = false;
        std::filesystem::path receipt;
        std::string saveId;
        bool savesReady = false;
    };
    inline Launch launch;

    template<class Has, class Receipt>
    bool Configure(Has has, Receipt receipt)
    {
        namespace fs = std::filesystem;
        const auto root = RuntimePackage::GetExecutableDirectory();
        const auto marker = root / "SparkStandalone.json";
        const bool verify = has("-verifyStandalone");
        std::error_code ec;
        if (root.empty())
            return !verify;
        if (fs::symlink_status(marker, ec).type() == fs::file_type::not_found)
        {
            if (verify)
                return false;
            if (fs::symlink_status(root / "Startup.sparkscene", ec).type() == fs::file_type::not_found)
                return true;
            if (ec)
                return false;

            // AssembleNativePackage also stages a startup scene, but with a separate scene preview
            // and both launchers. A standalone export missing its marker must never use shared saves.
#ifdef _WIN32
            constexpr auto gameLauncher = "LaunchGame.cmd";
            constexpr auto sceneLauncher = "LaunchScene.cmd";
#else
            constexpr auto gameLauncher = "LaunchGame.sh";
            constexpr auto sceneLauncher = "LaunchScene.sh";
#endif
            for (const auto* name : {"Startup.sparkscene", "spark.modules.json", "Scenes/Startup.sparkscene",
                                     gameLauncher, sceneLauncher, "PACKAGE_README.txt"})
            {
                const auto path = root / name;
                if (!fs::is_regular_file(path, ec) || ec || SaveFileDurability::PathContainsLinkOrReparseEscape(path))
                    return false;
            }
            return true;
        }
        if (ec)
            return false;

        if (SaveFileDurability::PathContainsLinkOrReparseEscape(marker) ||
            !fs::is_regular_file(marker, ec) || fs::file_size(marker, ec) > 256 || ec)
            return false;
        std::ifstream input(marker, std::ios::binary);
        char bytes[257]{};
        input.read(bytes, sizeof(bytes));
        if (!input.eof() || input.bad())
            return false;
        std::string text(bytes, static_cast<size_t>(input.gcount()));
        if (text.ends_with('\n'))
            text.pop_back();
        std::string saveId;
        bool scripts = false;
        if (!ParseMarker(text, saveId, scripts))
            return false;
        for (const auto* name : {"Startup.sparkscene", "spark.modules.json"})
        {
            const auto path = root / name;
            if (!fs::is_regular_file(path, ec) || ec || SaveFileDurability::PathContainsLinkOrReparseEscape(path))
                return false;
        }
#if defined(__linux__) && defined(SPARK_SDL2_AVAILABLE)
        // A developer machine may have a system SDL too. Require the library that actually
        // supplied this process's SDL API to be the regular copy inside this game.
        const auto sdl = root.parent_path() / LinuxSdl;
        Dl_info mapped{};
        const auto* symbol = ::dlsym(RTLD_DEFAULT, "SDL_GetVersion");
        if (!symbol || !::dladdr(symbol, &mapped) || !mapped.dli_fname ||
            SaveFileDurability::PathContainsLinkOrReparseEscape(sdl) || !fs::is_regular_file(sdl, ec) ||
            !fs::equivalent(sdl, mapped.dli_fname, ec) || ec)
            return false;
#endif
        for (const auto* arg : {"-scene", "-playScene", "-manifest", "-game"})
            if (has(arg))
                return false;
        if (verify)
        {
            if (!has("-headless"))
                return false;
            launch.receipt = receipt();
            if (!launch.receipt.is_absolute() || launch.receipt.parent_path() != root.parent_path() ||
                SaveFileDurability::HasUnsafePathComponents(launch.receipt, true) ||
                SaveFileDurability::PathContainsLinkOrReparseEscape(launch.receipt) ||
                fs::exists(launch.receipt, ec) || ec)
                return false;
        }
        fs::current_path(root, ec);
        if (ec)
            return false;
        launch.packaged = true;
        launch.scripts = scripts;
        launch.saveId = saveId;
        return true;
    }

    inline bool PublishReceipt()
    {
        if (!launch.savesReady)
            return false;
        constexpr char proof[] = "SPARK_STANDALONE_VERIFIED\n";
#ifdef _WIN32
        auto* file = _wfopen(launch.receipt.c_str(), L"wbx");
#else
        auto* file = std::fopen(launch.receipt.c_str(), "wbx");
#endif
        if (!file)
            return false;
        const bool success = std::fwrite(proof, 1, sizeof(proof) - 1, file) == sizeof(proof) - 1;
        return std::fclose(file) == 0 && success;
    }
} // namespace Spark::Standalone
