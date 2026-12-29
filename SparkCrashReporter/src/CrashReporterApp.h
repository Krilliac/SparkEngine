/**
 * @file CrashReporterApp.h
 * @brief Out-of-process crash report handler
 *
 * Standalone application launched by SparkEngine at startup. Monitors the
 * engine process and, when a crash is detected, asks for consent through a
 * native dialog (Windows) or a console prompt (elsewhere) and reviews the
 * manifest and log locally. A separate user-local opt-in may create a
 * metadata-only GitHub Issue via the user's authenticated GitHub CLI.
 * Manifest fields cannot enable network delivery.
 *
 * Communication:
 *   Engine writes a crash manifest file (JSON) to a known path, then signals
 *   the reporter via a named event (Windows) or pipe (Linux). The manifest
 *   contains paths to the process dump, log, screenshot, and zip files.
 *
 * Why out-of-process:
 *   - Survives total process corruption (heap trashed, stack overflow)
 *   - Can ask for consent before anything is published
 *   - Non-blocking: engine process can terminate immediately
 *   - Reliable crash-artifact collection after the engine exits
 */

#pragma once

#include <cstdint>
#include <functional>
#include <iosfwd>
#include <string>
#include <string_view>

namespace SparkCrashReporter
{
    struct ArtifactIdentity
    {
        std::uint64_t device = 0;
        std::uint64_t file = 0;
        bool valid = false;
    };

    /// Crash manifest written by the engine, read by the reporter
    struct CrashManifest
    {
        std::string enginePID;              ///< PID of the crashed engine process
        std::string timestamp;              ///< ISO 8601 crash timestamp
        std::string dumpFile;               ///< Path to process dump (.dmp or .core_hint)
        std::string logFile;                ///< Path to crash log (.log)
        std::string screenshotFile;         ///< Path to screenshot (.png), empty if none
        std::string zipFile;                ///< Path to compressed archive (.zip)
        std::string crashTitle;             ///< Short crash summary (e.g., "SIGSEGV")
        std::string uploadURL;              ///< Legacy input accepted then securely discarded by the reader
        std::string proxyURL;               ///< Legacy input accepted then securely discarded by the reader
        std::string githubRepo;             ///< Legacy input accepted then securely discarded by the reader
        std::string githubToken;            ///< Legacy input accepted then securely discarded by the reader
        std::string githubLabels;           ///< Legacy input accepted then securely discarded by the reader
        std::string smtpUser;               ///< Legacy input accepted then securely discarded by the reader
        std::string smtpPass;               ///< Legacy input accepted then securely discarded by the reader
        std::string emailTo;                ///< Legacy input accepted then securely discarded by the reader
        std::string emailFrom;              ///< Legacy input accepted then securely discarded by the reader
        bool requireConsent = true;         ///< Show consent dialog
        bool allowScreenshotRefusal = true; ///< Let user refuse screenshot
        bool promptUserDescription = true;  ///< Show description input
        bool fullMemoryDump = false;        ///< Dump contains full process memory (explicit engine opt-in)
        int timeoutSeconds = 5;             ///< Legacy input is validated then reset to this inert default

        // Trusted local state populated by LoadManifest. It is deliberately
        // never read from or written to manifest JSON.
        std::string artifactRoot; ///< Pinned directory that confines every artifact path
        ArtifactIdentity artifactRootIdentity;
        ArtifactIdentity logIdentity;
        ArtifactIdentity dumpIdentity;
        ArtifactIdentity screenshotIdentity;
        ArtifactIdentity zipIdentity;
    };

    /// Parse a crash manifest from a JSON file
    bool LoadManifest(const std::string& path, CrashManifest& out);

    /// Parse bounded manifest JSON without touching the filesystem or artifacts.
    /// The file/path trust boundary remains enforced by LoadManifest.
    bool ParseManifestJson(std::string_view json, CrashManifest& out);

    /// Write a crash manifest to a JSON file
    bool WriteManifest(const std::string& path, const CrashManifest& manifest);

    /// Build the privacy disclosure shown before crash-report consent.
    std::string BuildConsentMessage(const CrashManifest& manifest);

    /// Render an untrusted manifest string for a terminal. C0 controls, DEL,
    /// C1 controls and malformed UTF-8 bytes are replaced with visible
    /// \\xNN / \\u00NN escapes; well-formed printable UTF-8 is kept.
    std::string TerminalSafe(std::string_view text);

    /// Read one console consent answer. @p emptyMeansYes is the prompt's
    /// documented default for a bare Enter.
    bool ReadConsentAnswer(std::istream& input, bool emptyMeansYes);

    /// The reporter's user-facing dialogs. Called on the reporter's thread only.
    struct ReporterUi
    {
        /// Asks one yes/no question and returns true only for yes.
        /// @p publication marks a question whose yes authorizes a public post;
        /// it must default to no.
        std::function<bool(const std::string& message, const char* title, bool publication)> ask;
        /// Shows the outcome of an automatic Issue attempt.
        std::function<void(const std::string& message, bool confirmed)> notifyIssueOutcome;
    };

    /// Icon of a native dialog.
    enum class DialogIcon
    {
        Information,
        Warning,
        Shield ///< Marks a question whose yes authorizes a public post
    };

    /// One native dialog to show. Text is UTF-8.
    struct DialogRequest
    {
        std::string title;
        std::string instruction; ///< Optional main instruction shown above the content
        std::string content;
        DialogIcon icon = DialogIcon::Information;
        bool askYesNo = false;  ///< Yes/No buttons; otherwise a single OK
        bool defaultNo = false; ///< No is the default button (Yes/No dialogs only)
    };

    /// What the user did with a dialog. Failed means the dialog could not be shown.
    enum class DialogAnswer
    {
        Yes,
        No,
        Failed
    };

    /// Shows one dialog and reports the answer. Called on the reporter's thread only.
    using DialogBackend = std::function<DialogAnswer(const DialogRequest&)>;

    /// Builds the reporter dialogs on top of @p backend. A question is confirmed
    /// only by DialogAnswer::Yes: Failed, No, an empty backend or a throwing
    /// backend all decline. This is the seam for the native dialogs and for tests.
    ReporterUi MakeDialogReporterUi(DialogBackend backend);

    /// The platform dialogs: TaskDialogs (MessageBoxW fallback) on Windows;
    /// elsewhere a stdin [Y/n] / [y/N] question, and the outcome goes to
    /// stderr only. An unanswered question or a dialog that cannot be shown
    /// declines.
    ReporterUi PlatformReporterUi();

    /// Run the crash reporter UI and prepare the local report
    /// Returns 0 on success, non-zero on error
    int RunCrashReporter(const CrashManifest& manifest);

    /// Same as RunCrashReporter(manifest) with the dialogs sent to @p ui.
    /// This is the test seam for the platform dialogs.
    int RunCrashReporter(const CrashManifest& manifest, const ReporterUi& ui);

    /// Show bounded, local automatic-Issue receipts from a crash directory.
    int ShowAutoIssueStatus(const std::string& crashDirectory);

    /// Display recorded symbols/module-relative offsets and their stable grouping
    /// signature from a bounded local log or validated manifest. No network lookup.
    int SymbolicateCrashFile(const std::string& path);

    /// Watch for the engine process to crash (used in watchdog mode)
    /// Consumes sequential manifests and returns after the engine exits
    int WatchAndReport(const std::string& manifestDir, const std::string& enginePID);

} // namespace SparkCrashReporter
