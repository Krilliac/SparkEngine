/**
 * @file StandaloneExport.h
 * @brief Export a saved project with the installed player, without invoking a compiler.
 *
 * Capture the F5 module selection and the clean document path on the UI thread.
 * Export owns no editor objects and runs on a worker. Its result is published
 * only after the copied player loads that scene and completes a bounded run.
 */
#pragma once

#include <filesystem>
#include <string>

namespace SparkEditor::StandaloneExport
{
    struct Request
    {
        std::filesystem::path projectRoot;
        std::filesystem::path scene;      ///< Absolute saved .sparkscene. Never an F5 snapshot.
        std::filesystem::path engine;     ///< Native player beside the installed editor.
        std::filesystem::path module;     ///< Selected project build or installed starter.
        std::filesystem::path outputRoot; ///< Optional parent below project/Build. Defaults to Build/Exports.
        bool includeScripts = false;      ///< Single-export consent to ship and execute attached AngelScript sources.
    };

    struct Result
    {
        bool success = false;
        std::filesystem::path directory;
        std::filesystem::path executable;
        std::string error;
    };

    [[nodiscard]] Result Export(const Request& request);
    /// Launch the verified player independently of F5 and the editor's process lifetime.
    [[nodiscard]] bool Launch(const Result& result, std::string& error);
} // namespace SparkEditor::StandaloneExport
