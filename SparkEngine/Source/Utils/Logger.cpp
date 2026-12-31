/**
 * @file Logger.cpp
 * @brief Unified logging system implementation
 * @author Spark Engine Team
 * @date 2026
 *
 * Implements the Logger singleton with:
 * - Async background writer thread that drains a message queue
 * - StderrSink with OutputDebugStringA on Windows
 * - FileSink with automatic size-based file rotation
 * - Per-category and global log level filtering
 * - Formatted output: [HH:MM:SS.mmm] [TID:XXXX] [LEVEL] [Category] message  (file:line)
 */

#include <cstdarg>
#include "Logger.h"
#include "ScopeGuard.h"
#include "ScriptDiagnostic.h"
#include "StackTrace.h"
#include "DebugHookManager.h"

#include <algorithm>
#include <iostream>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iomanip>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace Spark
{
    namespace
    {
        void LocalTimeSafe(std::time_t timeVal, std::tm& outTm) noexcept
        {
#ifdef _WIN32
            localtime_s(&outTm, &timeVal);
#else
            localtime_r(&timeVal, &outTm);
#endif
        }
    } // namespace

    // ============================================================================
    // FormatLogMessage (free function)
    // ============================================================================

    std::string FormatLogMessage(const LogMessage& msg)
    {
        // Format: [HH:MM:SS.mmm] [TID:XXXX] [LEVEL] [Category] message  (file:line)
        auto timeT = std::chrono::system_clock::to_time_t(msg.timestamp);
        auto ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(msg.timestamp.time_since_epoch()).count() % 1000;

        std::tm localTm{};
        LocalTimeSafe(timeT, localTm);
        char timeBuf[32];
        std::strftime(timeBuf, sizeof(timeBuf), "%H:%M:%S", &localTm);

        // Thread ID to integer
        std::ostringstream tidStream;
        tidStream << msg.threadId;
        std::string tidStr = tidStream.str();

        // Build the formatted string
        char buf[4096];
        int offset = 0;

        auto levelStr = LogLevelToString(msg.level);
        auto catStr = LogCategoryToString(msg.category);
        // snprintf returns the would-be length, not the written length — clamp so a long
        // message can't push offset past the buffer (OOB write/read on the next steps).
        int written = snprintf(buf + offset, sizeof(buf) - offset, "[%s.%03d] [TID:%s] [%-5.*s] [%-10.*s] %s", timeBuf,
                               static_cast<int>(ms), tidStr.c_str(), static_cast<int>(levelStr.size()), levelStr.data(),
                               static_cast<int>(catStr.size()), catStr.data(), msg.message.c_str());
        offset += (written > 0) ? written : 0;
        offset = std::min(offset, static_cast<int>(sizeof(buf)) - 1);

        // Append source location if available
        if (!msg.file.empty())
        {
            // Extract just the filename from the full path
            const char* shortFile = msg.file.c_str();
            const char* slash = strrchr(shortFile, '\\');
            if (!slash)
            {
                slash = strrchr(shortFile, '/');
            }
            if (slash)
            {
                shortFile = slash + 1;
            }

            written = snprintf(buf + offset, sizeof(buf) - offset, "  (%s:%d)", shortFile, msg.line);
            offset += (written > 0) ? written : 0;
            offset = std::min(offset, static_cast<int>(sizeof(buf)) - 1);
        }

        std::string result(buf, offset);

        // Append stack trace if present
        if (!msg.stackTrace.empty())
        {
            result += "\n  Stack Trace:\n";
            result += msg.stackTrace;
        }

        return result;
    }

    // ============================================================================
    // Logger (static helper)
    // ============================================================================

    std::string Logger::FormatLogEntry(const LogMessage& msg)
    {
        return FormatLogMessage(msg);
    }

    // ============================================================================
    // Logger::Get (out-of-line to avoid ODR violations across shared libraries)
    // ============================================================================

    Logger& Logger::Get()
    {
        static Logger instance;
        return instance;
    }

    // ============================================================================
    // Logger::Initialize
    // ============================================================================

    void Logger::Initialize(bool enableAsync)
    {
        std::lock_guard<std::mutex> lifecycleLock(m_lifecycleMutex);
        if (m_initialized.load(std::memory_order_acquire))
        {
            return;
        }

        // Initialize per-category levels to Trace (accept all)
        for (size_t i = 0; i < static_cast<size_t>(LogCategory::Count); ++i)
        {
            m_categoryLevels[i].store(LogLevel::Trace, std::memory_order_relaxed);
        }

        m_asyncEnabled.store(enableAsync, std::memory_order_relaxed);
        m_stopThread.store(false, std::memory_order_relaxed);

        // Set initialized before starting the writer thread to prevent a racing
        // Initialize() call from creating a second thread.
        m_initialized.store(true, std::memory_order_release);

        if (enableAsync)
        {
            m_writerThread = std::thread(&Logger::AsyncWriterThread, this);
        }

        {
            std::lock_guard<std::mutex> lock(m_flushThreadMutex);
            m_stopFlushThread = false;
        }
        m_flushThread = std::thread(&Logger::PeriodicFlushThread, this);
    }

    // ============================================================================
    // Logger::Shutdown
    // ============================================================================

    void Logger::Shutdown()
    {
        std::lock_guard<std::mutex> lifecycleLock(m_lifecycleMutex);
        if (!m_initialized.exchange(false, std::memory_order_acq_rel))
        {
            return;
        }

        // Signal the writer thread to stop
        if (m_asyncEnabled.load(std::memory_order_relaxed))
        {
            m_stopThread.store(true, std::memory_order_release);
            m_queueCV.notify_all();

            if (m_writerThread.joinable())
            {
                m_writerThread.join();
            }
        }

        {
            std::lock_guard<std::mutex> lock(m_flushThreadMutex);
            m_stopFlushThread = true;
        }
        m_flushThreadCV.notify_all();
        if (m_flushThread.joinable())
        {
            m_flushThread.join();
        }

        // Flush all sinks
        {
            std::lock_guard<std::mutex> lock(m_sinkMutex);
            for (auto& sink : m_sinks)
            {
                sink->Flush();
            }
        }
    }

    // ============================================================================
    // Sink Management
    // ============================================================================

    void Logger::AddSink(std::unique_ptr<ILogSink> sink)
    {
        std::lock_guard<std::mutex> lock(m_sinkMutex);
        m_sinks.push_back(std::move(sink));
    }

    void Logger::ClearSinks()
    {
        std::lock_guard<std::mutex> lock(m_sinkMutex);
        m_sinks.clear();
        m_installedLogFilePath.clear();
    }

    size_t Logger::GetSinkCount() const
    {
        std::lock_guard<std::mutex> lock(m_sinkMutex);
        return m_sinks.size();
    }

    std::string Logger::GetInstalledLogFilePath() const
    {
        std::lock_guard<std::mutex> lock(m_sinkMutex);
        return m_installedLogFilePath;
    }

    std::string Logger::InstallDefaultSinks(const SinkSetup& setup, std::unique_ptr<ILogSink> consoleSink)
    {
        // Open the file before taking the sink lock: OpenFile() touches the
        // filesystem and must not block other threads' Log() calls.
        std::unique_ptr<FileSink> fileSink;
        std::string logFilePath;
        if (setup.enableFile)
        {
            fileSink = std::make_unique<FileSink>(setup.file);
            if (fileSink->IsOpen())
            {
                logFilePath = fileSink->GetCurrentFilePath();
            }
            else
            {
                fileSink.reset();
            }
        }

        const bool fileRequestedButUnavailable = setup.enableFile && logFilePath.empty();

        {
            std::lock_guard<std::mutex> lock(m_sinkMutex);
            m_sinks.clear();
            if (setup.enableStderr)
            {
                m_sinks.push_back(std::make_unique<StderrSink>());
            }
            if (fileSink)
            {
                m_sinks.push_back(std::move(fileSink));
            }
            if (consoleSink)
            {
                m_sinks.push_back(std::move(consoleSink));
            }
            m_installedLogFilePath = logFilePath;
        }

        // "Not requested" and "could not be created" both return an empty path,
        // and callers store that as the engine log path and carry on believing a
        // log file exists. Say so out loud, through the sinks just installed.
        if (fileRequestedButUnavailable)
        {
            LogFormatted(LogLevel::Warn, LogCategory::Core, __FILE__, __LINE__, __func__,
                         "Logger: file sink requested but no log file could be opened under '%s' — this run's log "
                         "lives only in stderr/console output",
                         setup.file.directory.c_str());
        }

        return logFilePath;
    }

    // ============================================================================
    // Filtering
    // ============================================================================

    void Logger::SetCategoryLevel(LogCategory cat, LogLevel level)
    {
        auto idx = static_cast<size_t>(cat);
        if (idx < static_cast<size_t>(LogCategory::Count))
        {
            m_categoryLevels[idx].store(level, std::memory_order_relaxed);
        }
    }

    LogLevel Logger::GetCategoryLevel(LogCategory cat) const
    {
        auto idx = static_cast<size_t>(cat);
        if (idx < static_cast<size_t>(LogCategory::Count))
        {
            return m_categoryLevels[idx].load(std::memory_order_relaxed);
        }
        return LogLevel::Trace;
    }

    void Logger::SetCategoryEnabled(LogCategory cat, bool enabled)
    {
        LogCategoryMask bit = LogCategoryBit(cat);
        if (enabled)
        {
            m_categoryMask.fetch_or(bit, std::memory_order_relaxed);
        }
        else
        {
            m_categoryMask.fetch_and(~bit, std::memory_order_relaxed);
        }
    }

    bool Logger::IsCategoryEnabled(LogCategory cat) const
    {
        return (m_categoryMask.load(std::memory_order_relaxed) & LogCategoryBit(cat)) != 0;
    }

    bool Logger::ShouldLog(LogLevel level, LogCategory category) const
    {
        // Check category bitmask first (fast path — entire category disabled)
        if ((m_categoryMask.load(std::memory_order_relaxed) & LogCategoryBit(category)) == 0)
        {
            return false;
        }

        // Check global level
        if (level < m_globalLevel.load(std::memory_order_relaxed))
        {
            return false;
        }

        // Check per-category level
        auto idx = static_cast<size_t>(category);
        if (idx < static_cast<size_t>(LogCategory::Count))
        {
            if (level < m_categoryLevels[idx].load(std::memory_order_relaxed))
            {
                return false;
            }
        }

        return true;
    }

    // ============================================================================
    // ApplyConfig — apply a logging configuration
    // ============================================================================

    void Logger::ApplyConfig(const Config& config)
    {
        SetGlobalLevel(config.globalLevel);
        SetStackTraceLevel(config.stackTraceLevel);
        SetCategoryMask(config.categoryMask);

        for (size_t i = 0; i < static_cast<size_t>(LogCategory::Count); ++i)
        {
            LogLevel catLevel = config.categoryLevels[i];
            // Trace means "no override — inherit global level"
            if (catLevel == LogLevel::Trace && config.globalLevel != LogLevel::Trace)
            {
                catLevel = config.globalLevel;
            }
            SetCategoryLevel(static_cast<LogCategory>(i), catLevel);
        }
    }

    // ============================================================================
    // Logging
    // ============================================================================

    namespace
    {
        constexpr size_t kFormattedMessageCapacity = 4096;
        thread_local const std::string* s_scriptDiagnostic = nullptr;
    } // namespace

    void LogScriptCompileError(const std::string& message, bool hasSourceDiagnostic, std::source_location site)
    {
        // The caller owns the string. Restore the marker even when Log filters the entry or throws.
        const auto restore = MakeScopeExit([previous = s_scriptDiagnostic] { s_scriptDiagnostic = previous; });
        s_scriptDiagnostic = hasSourceDiagnostic ? &message : nullptr;
        Logger::Get().Log(LogLevel::Error, LogCategory::Scripting, site.file_name(), static_cast<int>(site.line()),
                          site.function_name(), message);
    }

    void Logger::LogFormatted(LogLevel level, LogCategory category, const char* file, int line, const char* func,
                              SPARK_PRINTF_FORMAT_STRING const char* format, ...)
    {
        char buffer[kFormattedMessageCapacity];
        va_list arguments;
        va_start(arguments, format);
        vsnprintf(buffer, sizeof(buffer), format, arguments);
        va_end(arguments);
        Log(level, category, file, line, func, std::string(buffer));
    }

    void Logger::LogFormatted(LogLevel level, const char* category, const char* file, int line, const char* func,
                              SPARK_PRINTF_FORMAT_STRING const char* format, ...)
    {
        char buffer[kFormattedMessageCapacity];
        va_list arguments;
        va_start(arguments, format);
        vsnprintf(buffer, sizeof(buffer), format, arguments);
        va_end(arguments);
        Log(level, StringToLogCategory(category), file, line, func, std::string(buffer));
    }

    void Logger::Log(LogLevel level, LogCategory category, const char* file, int line, const char* func,
                     const std::string& message)
    {
        if (!m_initialized.load(std::memory_order_acquire))
        {
            return;
        }

        if (!ShouldLog(level, category))
        {
            return;
        }

        LogMessage msg;
        msg.level = level;
        msg.category = category;
        msg.message = message;
        msg.file = file ? file : "";
        msg.line = line;
        msg.function = func ? func : "";
        msg.timestamp = std::chrono::system_clock::now();
        msg.threadId = std::this_thread::get_id();

        // Resolving a native stack for an edit-time syntax error stalls the game thread.
        // Consume the exact marker before hooks can log again, even with the same string.
        const LogLevel stLevel = m_stackTraceLevel.load(std::memory_order_relaxed);
        if (level == LogLevel::Error && category == LogCategory::Scripting && s_scriptDiagnostic == &message)
        {
            s_scriptDiagnostic = nullptr;
        }
        else if (stLevel != LogLevel::Off && level >= stLevel)
        {
            // Skip 0 caller frames beyond Capture() itself — show the full
            // call chain from Logger::Log upward.  In optimized builds,
            // Log/Capture/CaptureRaw are often inlined into one frame, so
            // minimal skipping avoids losing meaningful callers.
            auto trace = StackTrace::Capture(0);
            msg.stackTrace = trace.ToString("    ");
        }

        // Fire debug hooks for errors and warnings so instrumentation can observe them
        if (level == LogLevel::Error || level == LogLevel::Fatal)
        {
            SPARK_DEBUG_HOOK_MESSAGE(ErrorRaised, message);
        }
        else if (level == LogLevel::Warn)
        {
            SPARK_DEBUG_HOOK_MESSAGE(WarningRaised, message);
        }

        if (m_asyncEnabled.load(std::memory_order_relaxed))
        {
            // Enqueue for background writing; drop oldest low-severity messages on overflow
            // so a runaway producer cannot exhaust memory.
            {
                std::lock_guard<std::mutex> lock(m_queueMutex);
                if (m_messageQueue.size() >= kAsyncQueueMaxSize)
                {
                    if (level >= LogLevel::Warn)
                    {
                        // Drop the oldest message so the new Warn/Error/Fatal gets through.
                        m_messageQueue.pop();
                        m_droppedMessages.fetch_add(1, std::memory_order_relaxed);
                        m_messageQueue.push(std::move(msg));
                    }
                    else
                    {
                        // Drop this Trace/Debug/Info message outright.
                        m_droppedMessages.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                else
                {
                    m_messageQueue.push(std::move(msg));
                }
            }
            m_queueCV.notify_one();
        }
        else
        {
            // Synchronous dispatch
            DispatchToSinks(msg);
        }
    }

    void Logger::FlushAll()
    {
        // If async, drain the queue first
        if (m_asyncEnabled.load(std::memory_order_relaxed))
        {
            // Drain remaining messages
            std::queue<LogMessage> pending;
            {
                std::lock_guard<std::mutex> lock(m_queueMutex);
                std::swap(pending, m_messageQueue);
            }
            while (!pending.empty())
            {
                DispatchToSinks(pending.front());
                pending.pop();
            }
        }

        std::lock_guard<std::mutex> lock(m_sinkMutex);
        for (auto& sink : m_sinks)
        {
            sink->Flush();
        }
    }

    void Logger::FlushForCrash() noexcept
    {
        // Bounded wait: the writer or flush thread releases these locks within
        // microseconds, but a lock held by the crashing thread never comes back.
        // Each lock is taken in place so this function's own scope releases it.
        constexpr int kLockAttempts = 50;
        try
        {
            // Lock order sink, then queue: the same as AsyncWriterThread.
            std::unique_lock<std::mutex> sinkLock(m_sinkMutex, std::defer_lock);
            for (int attempt = 0; attempt < kLockAttempts && !sinkLock.try_lock(); ++attempt)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            if (!sinkLock.owns_lock())
            {
                return;
            }

            std::queue<LogMessage> pending;
            if (m_asyncEnabled.load(std::memory_order_relaxed))
            {
                std::unique_lock<std::mutex> queueLock(m_queueMutex, std::defer_lock);
                for (int attempt = 0; attempt < kLockAttempts && !queueLock.try_lock(); ++attempt)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                if (queueLock.owns_lock())
                {
                    std::swap(pending, m_messageQueue);
                }
            }
            for (; !pending.empty(); pending.pop())
            {
                DispatchToSinksLocked(pending.front());
            }
            for (auto& sink : m_sinks)
            {
                sink->Flush();
            }
        }
        catch (...)
        {
            // A crash handler must keep going to write its dump, so report the lost
            // log tail on stderr (no allocation, cannot throw) instead of rethrowing.
            std::fputs("Logger::FlushForCrash: a log sink threw; the crash log tail may be incomplete\n", stderr);
        }
    }

    // ============================================================================
    // Periodic Flush Thread
    // ============================================================================

    void Logger::PeriodicFlushThread()
    {
        std::unique_lock<std::mutex> lock(m_flushThreadMutex);
        while (!m_stopFlushThread)
        {
            m_flushThreadCV.wait_for(lock, kPeriodicFlushInterval, [this] { return m_stopFlushThread; });
            if (m_stopFlushThread)
            {
                break;
            }
            // Idle processes skip the sink lock entirely.
            if (!m_sinksDirty.exchange(false, std::memory_order_acq_rel))
            {
                continue;
            }
            lock.unlock();
            {
                std::lock_guard<std::mutex> sinkLock(m_sinkMutex);
                for (auto& sink : m_sinks)
                {
                    sink->Flush();
                }
            }
            lock.lock();
        }
    }

    // ============================================================================
    // Background Writer Thread
    // ============================================================================

    void Logger::AsyncWriterThread()
    {
        // Takes each batch while holding the sink lock (lock order: sink, then
        // queue -- the same order FlushForCrash uses), so a message is always
        // either still queued or already written to the sinks, never in flight
        // where a crash-time flush could miss it. Producers only ever take the
        // queue lock, so Log() never waits on sink I/O.
        const auto writeQueuedBatch = [this]
        {
            std::lock_guard<std::mutex> sinkLock(m_sinkMutex);
            std::queue<LogMessage> batch;
            {
                std::lock_guard<std::mutex> queueLock(m_queueMutex);
                std::swap(batch, m_messageQueue);
            }
            for (; !batch.empty(); batch.pop())
            {
                DispatchToSinksLocked(batch.front());
            }
        };

        while (true)
        {
            {
                std::unique_lock<std::mutex> lock(m_queueMutex);
                m_queueCV.wait(lock, [this]
                               { return !m_messageQueue.empty() || m_stopThread.load(std::memory_order_acquire); });
            }

            writeQueuedBatch();

            if (m_stopThread.load(std::memory_order_acquire))
            {
                // Final drain: a Log() that passed its initialized check before
                // Shutdown() may have enqueued after the batch above.
                writeQueuedBatch();
                break;
            }
        }
    }

    void Logger::DispatchToSinks(const LogMessage& msg)
    {
        std::lock_guard<std::mutex> lock(m_sinkMutex);
        DispatchToSinksLocked(msg);
    }

    void Logger::DispatchToSinksLocked(const LogMessage& msg)
    {
        for (auto& sink : m_sinks)
        {
            sink->Write(msg);
        }
        m_sinksDirty.store(true, std::memory_order_release);
    }

    // ============================================================================
    // StderrSink
    // ============================================================================

    void StderrSink::Write(const LogMessage& msg)
    {
        std::string formatted = FormatLogMessage(msg);
        fprintf(stderr, "%s\n", formatted.c_str());

#ifdef _WIN32
        formatted += "\n";
        OutputDebugStringA(formatted.c_str());
#endif
    }

    void StderrSink::Flush()
    {
        fflush(stderr);
    }

    // ============================================================================
    // FileSink
    // ============================================================================

    FileSink::FileSink() : FileSink(Config{}) {}

    FileSink::FileSink(const Config& config) : m_config(config)
    {
        OpenFile();
    }

    FileSink::~FileSink()
    {
        if (m_file.is_open())
        {
            m_file.flush();
            m_file.close();
        }
    }

    bool FileSink::OpenFile()
    {
        // Create directory if it doesn't exist
        try
        {
            std::filesystem::create_directories(m_config.directory);
        }
        catch (const std::filesystem::filesystem_error& e)
        {
            fprintf(stderr, "[FileSink] Failed to create log directory '%s': %s\n", m_config.directory.c_str(),
                    e.what());
        }

        // Generate timestamped filename
        auto now = std::chrono::system_clock::now();
        std::time_t t = std::chrono::system_clock::to_time_t(now);
        std::tm localTm{};
        LocalTimeSafe(t, localTm);
        char timeBuf[64];
        std::strftime(timeBuf, sizeof(timeBuf), "%Y%m%d_%H%M%S", &localTm);

        m_currentFilePath = m_config.directory + m_config.prefix + "_" + timeBuf + ".log";
        m_file.open(m_currentFilePath, std::ios::out | std::ios::trunc);

        if (!m_file.is_open())
        {
            fprintf(stderr, "[FileSink] Failed to open log file: %s\n", m_currentFilePath.c_str());
            return false;
        }

        m_currentFileSize = 0;
        m_initialized = true;

        // Write session header
        std::string header = "===============================================\n"
                             " Spark Engine Log\n"
                             "===============================================\n"
                             " Started: " +
                             std::string(timeBuf) +
                             "\n"
                             "===============================================\n\n";

        m_file << header;
        m_currentFileSize += header.size();

        return true;
    }

    void FileSink::RotateFiles()
    {
        if (!m_file.is_open())
        {
            return;
        }

        m_file.flush();
        m_file.close();

        // Rotate existing backup files: delete oldest, shift others
        // file.4.log -> deleted
        // file.3.log -> file.4.log
        // file.2.log -> file.3.log
        // file.1.log -> file.2.log
        // file.log   -> file.1.log

        std::string basePath = m_currentFilePath;

        // Remove the oldest backup if it exists
        std::string oldestBackup = basePath + "." + std::to_string(m_config.maxBackupFiles);
        try
        {
            std::filesystem::remove(oldestBackup);
        }
        catch (...)
        {
        }

        // Shift backup files up
        for (int i = m_config.maxBackupFiles - 1; i >= 1; --i)
        {
            std::string src = basePath + "." + std::to_string(i);
            std::string dst = basePath + "." + std::to_string(i + 1);
            try
            {
                if (std::filesystem::exists(src))
                {
                    std::filesystem::rename(src, dst);
                }
            }
            catch (...)
            {
            }
        }

        // Move current file to .1
        try
        {
            std::string backup1 = basePath + ".1";
            if (std::filesystem::exists(basePath))
            {
                std::filesystem::rename(basePath, backup1);
            }
        }
        catch (...)
        {
        }

        // Open a fresh file at the same path
        m_file.open(m_currentFilePath, std::ios::out | std::ios::trunc);
        m_currentFileSize = 0;

        if (m_file.is_open())
        {
            std::string header = "--- Log rotated ---\n\n";
            m_file << header;
            m_currentFileSize += header.size();
        }
    }

    std::string FileSink::FormatLogEntry(const LogMessage& msg) const
    {
        return FormatLogMessage(msg);
    }

    void FileSink::Write(const LogMessage& msg)
    {
        if (!m_initialized || !m_file.is_open())
        {
            return;
        }

        // Check for rotation
        if (m_currentFileSize >= m_config.maxFileSizeBytes)
        {
            RotateFiles();
        }

        std::string formatted = FormatLogEntry(msg) + "\n";
        m_file << formatted;
        m_currentFileSize += formatted.size();

        // Warn and above reach the OS before Log() returns, so a crash or a
        // force-kill right after one cannot lose it. Lower levels are flushed by
        // the Logger's periodic flush thread (see the flush policy in Logger.h).
        if (msg.level >= LogLevel::Warn)
        {
            m_file.flush();
        }
    }

    void FileSink::Flush()
    {
        if (m_file.is_open())
        {
            m_file.flush();
        }
    }

} // namespace Spark
