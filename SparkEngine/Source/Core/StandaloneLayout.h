/**
 * @brief Paths relative to an exported game. Linux retains the installed $ORIGIN/../lib layout.
 */
#pragma once

#include <filesystem>

namespace Spark::Standalone
{
    inline std::filesystem::path RuntimeFile(const std::filesystem::path& relative)
    {
#ifdef __linux__
        return "bin" / relative;
#else
        return relative;
#endif
    }

#if defined(__linux__) && defined(SPARK_SDL2_AVAILABLE)
    // Vendored SDL2 installs a regular SONAME copy, including the Debug postfix.
#ifdef SPARK_BUILD_DEBUG
    inline constexpr auto LinuxSdl = "lib/libSDL2-2.0d.so.0";
#else
    inline constexpr auto LinuxSdl = "lib/libSDL2-2.0.so.0";
#endif
#endif
} // namespace Spark::Standalone
