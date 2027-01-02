/**
 * @file SparkRuntime.cpp
 * @brief Windows native runtime identity. The DLL owns the player host's
 * engine services and serves the same implementations to loaded game modules.
 */
#include <Spark/Version.h>
#include <cstdint>

extern "C" __declspec(dllexport) std::uint32_t SparkRuntimeSDKVersion() noexcept
{
    return SPARK_SDK_VERSION;
}
