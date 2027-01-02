/**
 * @file LauncherTemplates.cpp
 * @brief SparkLauncher project templates: the template.json reader.
 *
 * LauncherApp::LoadTemplates lists every template directory and reads its template.json here.
 * Keeping the reader out of LauncherApp.cpp lets the SEC-120 fuzz target
 * (FuzzerTests/FuzzLauncherTemplate.cpp) link it without ImGui or the editor's ProjectManager.
 */

#include "LauncherTemplates.h"

#include "LauncherProcess.h"
#include "Utils/JsonUtils.h"

#include <algorithm>
#include <string_view>
#include <system_error>

namespace SparkLauncher
{
    namespace
    {
        /// A top-level string member of the manifest object, or empty when absent or not a string.
        std::string TopLevelString(const Spark::Json::Value& document, const std::string& key)
        {
            const Spark::Json::Value& value = document[key];
            if (!value.IsString())
            {
                return {};
            }
            const std::string& text = value.AsString();
            return std::none_of(text.begin(), text.end(),
                                [](unsigned char character) { return character < 0x20 || character == 0x7f; })
                       ? text
                       : std::string{};
        }

        // Template identity and module names are single path components on every supported OS.
        bool SafeComponent(std::string_view name)
        {
            return !name.empty() && name != "." && name.find("..") == std::string_view::npos && name.front() != ' ' &&
                   name.back() != ' ' && name.back() != '.' &&
                   std::none_of(name.begin(), name.end(),
                                [](unsigned char character)
                                {
                                    return character < 0x20 || character == 0x7f ||
                                           std::string_view("/\\:*?\"<>|").find(static_cast<char>(character)) !=
                                               std::string_view::npos;
                                });
        }
    } // namespace

    std::optional<TemplateEntry> ReadTemplateEntry(const std::filesystem::path& templateDirectory)
    {
        if (templateDirectory.native().find(std::filesystem::path::value_type{}) !=
            std::filesystem::path::string_type::npos)
        {
            return std::nullopt;
        }
        for (const auto& component : templateDirectory)
        {
            if (component == "..")
            {
                return std::nullopt;
            }
        }
        const std::filesystem::path manifest = templateDirectory / "template.json";
        bool opened = false;
        bool missing = false;
        const auto json = ReadBoundedRegularFile(manifest, kMaxTemplateManifestBytes, &opened, &missing);
        if (!opened && missing)
        {
            return std::nullopt;
        }

        // The read is decided on the opened handle: an ifstream opened by name blocked forever
        // on a FIFO named template.json, and read any file whole. A refused file reads as
        // empty text, as an unreadable one always did, so the template is still listed.
        std::string_view text = json ? std::string_view(*json) : std::string_view();
        if (text.starts_with("\xef\xbb\xbf"))
        {
            text.remove_prefix(3);
        }

        TemplateEntry entry{};
        const auto cleaned = templateDirectory.lexically_normal();
        entry.directoryName =
            PathToUtf8(cleaned.has_filename() ? cleaned.filename() : cleaned.parent_path().filename());
        if (!SafeComponent(entry.directoryName))
        {
            return std::nullopt;
        }

        // Parse the manifest instead of scanning for the first "key": the old substring scan
        // returned a nested member ("meta": {"name": ...}) as the template's name, never
        // unescaped strings, and read keys out of malformed text. Text that is not one strict
        // JSON object reads like a refused file: the template is listed under its directory.
        Spark::Json::Value document;
        if (Spark::Json::ParseStrict(text, &document) && document.IsObject())
        {
            entry.displayName = TopLevelString(document, "name");
            entry.description = TopLevelString(document, "description");
            entry.genre = TopLevelString(document, "genre");
            entry.gameModule = TopLevelString(document, "gameModule");
            if (!entry.gameModule.empty() && !SafeComponent(entry.gameModule))
            {
                entry.gameModule.clear();
            }
        }
        if (entry.displayName.empty())
        {
            entry.displayName = entry.directoryName;
        }
        return entry;
    }
} // namespace SparkLauncher
