#pragma once

#include <source_location>
#include <string>

namespace Spark
{
    /// @brief Log a compiler error or its rejection summary through the normal Scripting error path.
    /// @param message Full diagnostic, including the script section, line and column when available.
    /// @param hasSourceDiagnostic True for script diagnostics that already identify the fault in source.
    /// @param site Native call site retained in the log record.
    void LogScriptCompileError(const std::string& message, bool hasSourceDiagnostic,
                               std::source_location site = std::source_location::current());
} // namespace Spark
