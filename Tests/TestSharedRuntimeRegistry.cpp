/**
 * @file TestSharedRuntimeRegistry.cpp
 * @brief Exercise both directions of the Windows EXE/DLL service registry.
 */
#include "Core/EngineContext.h"
#include "Utils/Timer.h"

#include <cstdio>

namespace
{
    // Keep this a virtual call through the DLL-created context's vtable.
    __declspec(noinline) Timer* ReadFromRuntime(Spark::IEngineContext& context)
    {
        return context.GetTimer();
    }
} // namespace

int main()
{
    Timer original;
    Timer replacement;
    EngineContext context(nullptr, nullptr, &original);
    if (context.GetSystem<Timer>() != &original || ReadFromRuntime(context) != &original)
    {
        std::fputs("Host did not find the timer registered by SparkRuntime\n", stderr);
        return 1;
    }
    context.RegisterSystem(&replacement);
    if (ReadFromRuntime(context) != &replacement)
    {
        std::fputs("Runtime did not observe the host's replacement timer\n", stderr);
        return 2;
    }
    context.RegisterSystem<Timer>(nullptr);
    if (ReadFromRuntime(context) != nullptr || context.GetSystem<Timer>() != nullptr)
    {
        std::fputs("Unregistered timer remained visible across the DLL boundary\n", stderr);
        return 3;
    }
    return 0;
}
