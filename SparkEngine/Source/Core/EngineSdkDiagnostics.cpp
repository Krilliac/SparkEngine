/**
 * @file EngineSdkDiagnostics.cpp
 * @brief Bind native module diagnostics to the existing engine fault policy.
 */
#include <Spark/NativeDiagnostics.h>
#include "Core/FaultIsolation.h"
#include "Engine/Security/MemoryIntegrity.h"
#include "Utils/SparkError.h"

namespace Spark
{
    NativeBranchGuard::NativeBranchGuard(const char* name) : m_id(FNV1a64(name))
    {
        Security::MemoryIntegritySystem::GetInstance().RegisterBranchGuard(m_id, name);
    }

    std::uint64_t NativeBranchGuard::RecordExecution() const
    {
        return Security::MemoryIntegritySystem::GetInstance().RecordBranchExecution(m_id, 1);
    }

    void NativeBranchGuard::VerifyExecution(std::uint64_t generation) const
    {
        Security::MemoryIntegritySystem::GetInstance().VerifyBranchExecuted(m_id, generation);
    }

    void NativeDiagnostics::RunGuarded(const char* name, void (*invoke)(void*), void* argument)
    {
        SPARK_GUARDED_UPDATE(name, "Module", { invoke(argument); });
    }

    void NativeDiagnostics::ReportException(const char* category, const char* error, std::source_location site)
    {
        const int line = static_cast<int>(site.line());
        if (error)
        {
            SparkError::LogMessage(SparkError::Severity::Error, category, site.file_name(), line, site.function_name(),
                                   "EXCEPTION CAUGHT: %s", error);
        }
        else
        {
            SparkError::LogMessage(SparkError::Severity::Error, category, site.file_name(), line, site.function_name(),
                                   "UNKNOWN EXCEPTION CAUGHT");
        }
        const auto trace = StackTrace::Capture(1).ToString("    ");
        if (!trace.empty())
        {
            SparkError::LogMessage(SparkError::Severity::Error, category, site.file_name(), line, site.function_name(),
                                   "Exception Stack Trace:\n%s", trace.c_str());
        }
    }

    bool NativeDiagnostics::CheckIndex(const char* expression, std::size_t index, std::size_t size,
                                       std::source_location site)
    {
        return index < size ||
               SparkError::BoundsCheckFailed(expression, static_cast<long long>(index), static_cast<long long>(size),
                                             site.file_name(), static_cast<int>(site.line()), site.function_name());
    }

    std::uint64_t NativeDiagnostics::FaultCount()
    {
        std::uint64_t total = 0;
        for (const auto& entry : SubsystemFaultIsolator::GetInstance().GetRecordsSnapshot())
        {
            total += entry.second.faultCount;
        }
        return total;
    }
} // namespace Spark
