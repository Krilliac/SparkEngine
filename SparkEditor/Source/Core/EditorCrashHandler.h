/**
 * @file EditorCrashHandler.h
 * @brief Enhanced crash handling system for Spark Engine Editor
 * @author Spark Engine Team
 * @date 2025
 */

#pragma once

#include <string>
#include <vector>
#include <functional>
#include <chrono>
#include <mutex>
#include <cstdint>

#ifdef _WIN32
#include <windows.h>
#endif

namespace SparkEditor
{

    class EditorLogger;

    /**
 * @brief Crash information structure
 */
    struct CrashInfo
    {
#ifdef _WIN32
        EXCEPTION_POINTERS* exceptionPointers = nullptr;
#else
        int signalNumber = 0;
#endif
        std::string exceptionType;
        std::string exceptionMessage;
        std::string stackTrace;
        std::string threadInfo;
        std::string systemInfo;
        std::string editorState;
        std::string lastOperations;
        std::chrono::system_clock::time_point timestamp;
        uint32_t processId = 0;
        uint32_t threadId = 0;
    };

    /**
 * @brief Crash handler callback types
 */
    using CrashCallback = std::function<void(const CrashInfo&)>;
    using AssertCallback = std::function<void(const std::string&, const std::string&, int, const std::string&)>;

    /**
 * @brief Enhanced crash handling system for Spark Engine Editor
 *
 * Provides comprehensive crash handling with:
 * - Integration with engine crash handler
 * - Editor diagnostic state preservation
 * - Detailed crash reporting
 * - Assert handling integration
 */
    class EditorCrashHandler
    {
      public:
        static EditorCrashHandler& GetInstance();

        bool Initialize(const std::string& crashDirectory = "Crashes", EditorLogger* logger = nullptr);
        void Shutdown();

        void SetCrashCallback(CrashCallback callback);
        void SetAssertCallback(AssertCallback callback);

        void HandleAssertion(const std::string& expression, const char* file, int line,
                             const std::string& message = "");

        void RecordOperation(const std::string& operation);
        void SetEditorState(const std::string& state);

        struct CrashStats
        {
            int totalCrashes = 0;
            int assertionFailures = 0;
            int accessViolations = 0;
            int stackOverflows = 0;
            int otherExceptions = 0;
            std::chrono::system_clock::time_point lastCrash;
            std::string lastCrashType;
            float averageSessionTime = 0.0f;
        };
        CrashStats GetStats() const;

        std::string GenerateCrashReport(const CrashInfo& crashInfo);

        void TestCrashHandler();
        void TestAssertionHandler();

#ifdef _WIN32
        /**
         * @brief MINIDUMP_TYPE flags every editor crash dump is written with.
         *
         * Thread and module lists only: a full-memory dump would carry the whole
         * editor heap (session tokens, project credentials, clipboard contents)
         * into a file users are asked to share. SaveCrashDump writes it through
         * Spark::CrashDump::WriteWithoutStacks, which also removes every thread's
         * stack memory (MiniDumpFilterMemory alone still copies stack bytes), as
         * the engine crash handler does.
         */
        static std::uint32_t CrashDumpType();
#endif

      private:
        EditorCrashHandler() = default;
        ~EditorCrashHandler();

        // Non-copyable
        EditorCrashHandler(const EditorCrashHandler&) = delete;
        EditorCrashHandler& operator=(const EditorCrashHandler&) = delete;

#ifdef _WIN32
        static LONG WINAPI ExceptionFilter(EXCEPTION_POINTERS* exceptionPointers);
        void HandleCrashInternal(EXCEPTION_POINTERS* exceptionPointers);
        std::string GenerateStackTrace(EXCEPTION_POINTERS* exceptionPointers);
        bool SaveCrashDump(EXCEPTION_POINTERS* exceptionPointers, const std::wstring& filePath);
#else
        static void SignalHandler(int signal);
#endif

        std::string GetSystemInfo();
        std::string GetThreadInfo();
        bool SaveCrashLog(const CrashInfo& crashInfo, const std::string& filePath);
        void UpdateStats(const CrashInfo& crashInfo);

      private:
        // State
        bool m_initialized = false;
        std::string m_crashDirectory;
        EditorLogger* m_logger = nullptr;

        // Callbacks
        CrashCallback m_crashCallback;
        AssertCallback m_assertCallback;

        // Recent operations tracking
        std::vector<std::string> m_recentOperations;
        std::string m_currentEditorState;
        size_t m_maxOperations = 50;
        mutable std::mutex m_operationsMutex;

        // Statistics
        mutable CrashStats m_stats;
        std::chrono::steady_clock::time_point m_sessionStartTime;
        mutable std::mutex m_statsMutex;

        // Exception handling
#ifdef _WIN32
        // Converted from UTF-8 during healthy initialization, before a fault can occur.
        std::wstring m_crashDirectoryWide;
        LPTOP_LEVEL_EXCEPTION_FILTER m_previousFilter = nullptr;
        bool m_filterInstalled = false; ///< True while our unhandled-exception filter is installed.
#endif
        static EditorCrashHandler* s_instance;
    };

} // namespace SparkEditor

// Integration macros for easier use
#define EDITOR_RECORD_OPERATION(op) SparkEditor::EditorCrashHandler::GetInstance().RecordOperation(op)

#define EDITOR_SET_STATE(state) SparkEditor::EditorCrashHandler::GetInstance().SetEditorState(state)

#define EDITOR_ASSERT(expr)                                                                                            \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(expr))                                                                                                   \
        {                                                                                                              \
            SparkEditor::EditorCrashHandler::GetInstance().HandleAssertion(#expr, __FILE__, __LINE__);                 \
        }                                                                                                              \
    } while (0)

#define EDITOR_ASSERT_MSG(expr, msg)                                                                                   \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(expr))                                                                                                   \
        {                                                                                                              \
            SparkEditor::EditorCrashHandler::GetInstance().HandleAssertion(#expr, __FILE__, __LINE__, msg);            \
        }                                                                                                              \
    } while (0)
