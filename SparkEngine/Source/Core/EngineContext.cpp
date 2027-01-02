/**
 * @file EngineContext.cpp
 * @brief Concrete IEngineContext implementation
 *
 * R1.1: Constructor now delegates to RegisterSystem<T> for each subsystem.
 */

#include "EngineContext.h"
#include "Engine/Coroutine/CoroutineScheduler.h"
#include "Spark/Version.h"
#include "Utils/JobSystem.h"

#include <memory>

// The Windows player and its modules share this owner in SparkRuntime.
std::unique_ptr<EngineContext> g_engineContext;

// Non-owning pointer to a host EngineContext injected across a DLL boundary.
// Legacy statically linked fixtures have a per-image global. When a host injects its
// live context via SetInjected(), Get() prefers it so module-side EngineContext::Get()
// resolves to the engine's real context instead of a dead per-image instance.
// It is deliberately NOT a unique_ptr — modules must never own/free the host context.
static EngineContext* g_injectedContext = nullptr;

EngineContext* EngineContext::Get()
{
    if (g_injectedContext)
    {
        return g_injectedContext;
    }
    return g_engineContext.get();
}

void EngineContext::SetInjected(EngineContext* ctx)
{
    g_injectedContext = ctx;
}

const std::unique_ptr<EngineContext>& EngineContext::GetOwned()
{
    return g_engineContext;
}

void EngineContext::SetOwned(std::unique_ptr<EngineContext> ctx)
{
    // A shared runtime can inject its own context. Drop that alias before
    // destroying the owner, but keep an independent host override intact.
    if (g_injectedContext == g_engineContext.get())
    {
        g_injectedContext = nullptr;
    }
    g_engineContext = std::move(ctx);
}

void EngineContext::ResetOwned()
{
    SetOwned(nullptr);
}

EngineContext::EngineContext(GraphicsEngine* graphics, InputManager* input, Timer* timer, Spark::EventBus* eventBus)
{
    // Delegate all storage to the generic registry (R1.1)
    if (graphics)
    {
        RegisterSystem<GraphicsEngine>(graphics);
    }
    if (input)
    {
        RegisterSystem<InputManager>(input);
    }
    if (timer)
    {
        RegisterSystem<Timer>(timer);
    }
    if (eventBus)
    {
        RegisterSystem<Spark::EventBus>(eventBus);
    }
}

uint32_t EngineContext::GetEngineVersion() const
{
    return Spark::GetEngineVersion();
}

uint32_t EngineContext::GetSDKVersion() const
{
    return Spark::GetSDKVersion();
}

#ifdef SPARK_HEADLESS_SUPPORT
// Written once during command-line parsing, before worker threads start.
// Windows keeps the data in the DLL and accesses it through the functions below.
bool g_headlessMode = false;
#ifdef SPARK_PLATFORM_WINDOWS
void SetEngineHeadlessMode(bool enabled)
{
    g_headlessMode = enabled;
}

bool IsEngineHeadlessMode()
{
    return g_headlessMode;
}
#endif
#endif

bool EngineContext::IsHeadless() const
{
#ifdef SPARK_HEADLESS_SUPPORT
    return g_headlessMode;
#else
    return false;
#endif
}

#if defined(_WIN32)
namespace Spark
{
    JobSystem& JobSystem::Get()
    {
        static JobSystem instance;
        return instance;
    }

    CoroutineScheduler& CoroutineScheduler::GetInstance()
    {
        static CoroutineScheduler instance;
        return instance;
    }
} // namespace Spark
#endif
