/**
 * @file StandaloneArchive.h
 * @brief Offline distribution of an already prepared standalone game.
 */
#pragma once

#include <filesystem>
#include <string>

namespace SparkEditor::StandaloneArchive
{
    /**
     * @brief Create a ZIP or per-user NSIS installer on a worker thread.
     * The caller owns the export and must keep it unchanged until this returns.
     * Only the list of package entries and compressor buffers are held in memory.
     * @param directory Clean standalone export with a player and SparkStandalone.json.
     * @param installer Select the Windows installer instead of the portable ZIP.
     * @param artifact New sibling .zip or -Setup.exe on success. Empty on failure.
     * @param error Failure reason, cleared on success.
     * @return True only after publishing the complete file without replacing another export.
     */
    [[nodiscard]] bool Create(const std::filesystem::path& directory, bool installer, std::filesystem::path& artifact,
                              std::string& error);
} // namespace SparkEditor::StandaloneArchive
