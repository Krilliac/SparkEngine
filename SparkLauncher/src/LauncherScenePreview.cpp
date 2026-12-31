/**
 * @file LauncherScenePreview.cpp
 * @brief Inspect real template scene data without starting the engine, rendering or copying files.
 */
#include "LauncherScenePreview.h"

#include "Core/ProjectDocument.h"
#include "LauncherProcess.h"
#include "Utils/JsonUtils.h"
#include "Utils/SaveFileDurability.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>

namespace SparkLauncher
{
    namespace
    {
        namespace fs = std::filesystem;
        namespace Files = Spark::SaveFileDurability;

        constexpr std::size_t kPreviewByteLimit = 512u * 1024u;
        constexpr std::size_t kMaxPreviewEntities = 256;

        // Resolve one package-local regular file, refusing links in the relative path.
        bool PackageFile(const fs::path& package, const fs::path& relative)
        {
            if (relative.has_root_path() || Files::HasUnsafePathComponents(relative, true))
            {
                return false;
            }
            auto current = package;
            for (const auto& part : relative)
            {
                current /= part;
                if (Files::IsLinkOrReparsePoint(current))
                {
                    return false;
                }
            }
            std::error_code ec;
            return fs::is_regular_file(current, ec) && !ec;
        }

        // Outside the built-in registry (e.g. MultiplayerArena), ProjectManager keeps the
        // package document's scene. A template.json description alone has no such authority.
        std::string DocumentScene(const fs::path& package)
        {
            auto document = package.filename();
            document += ".sparkproject";
            if (!PackageFile(package, document))
            {
                document = "spark.project.json";
                if (!PackageFile(package, document))
                {
                    return {};
                }
            }
            const auto bytes = ReadBoundedRegularFile(package / document, kPreviewByteLimit);
            SparkEditor::ProjectDocumentFields fields;
            std::string reason;
            if (!bytes || SparkEditor::CheckProjectDocument(*bytes, reason) != SparkEditor::ProjectDocumentStatus::Ok ||
                !SparkEditor::ReadProjectDocumentFields(*bytes, fields, reason))
            {
                return {};
            }

            const auto& scene = fields.defaultScene;
            if (scene.size() > 512 || scene.find_first_of("\\:*?\"<>|") != std::string::npos)
            {
                return {};
            }
            const auto path = PathFromUtf8(scene);
            if (!path || path->has_root_path() || path->extension() != ".sparkscene" ||
                Files::HasUnsafePathComponents(*path, true))
            {
                return {};
            }
            return scene;
        }

        bool ReadPosition(std::string_view text, std::array<float, 3>& position)
        {
            for (std::size_t i = 0; i < position.size(); ++i)
            {
                while (text.starts_with(' '))
                {
                    text.remove_prefix(1);
                }
                if (text.empty())
                {
                    return false;
                }
                const auto parsed = std::from_chars(text.data(), text.data() + text.size(), position[i]);
                if (parsed.ec != std::errc{} || !std::isfinite(position[i]))
                {
                    return false;
                }
                text.remove_prefix(static_cast<std::size_t>(parsed.ptr - text.data()));
                while (text.starts_with(' '))
                {
                    text.remove_prefix(1);
                }
                if (i + 1 < position.size())
                {
                    if (!text.starts_with(','))
                    {
                        return false;
                    }
                    text.remove_prefix(1);
                }
            }
            return text.empty();
        }

        std::optional<ScenePoint> ReadPoint(const Spark::Json::Value& entity, bool sideView)
        {
            const auto& components = entity["components"];
            const auto& parent = entity["parent"];
            if (!components.IsArray() || (entity.HasKey("parent") && (!parent.IsNumber() || parent.AsNumber() != -1)))
            {
                return std::nullopt;
            }
            std::array<float, 3> position{};
            bool found = false;
            SceneMarker marker = SceneMarker::Other;
            for (std::size_t i = 0; i < components.Size(); ++i)
            {
                const auto& component = components[i];
                const auto& type = component["type"].AsString();
                if (type == "Transform")
                {
                    if (found || !ReadPosition(component["fields"]["position"].AsString(), position))
                    {
                        return std::nullopt;
                    }
                    found = true;
                }
                else if (type == "Camera")
                {
                    marker = SceneMarker::Camera;
                }
                else if (type == "LightComponent" && marker != SceneMarker::Camera)
                {
                    marker = SceneMarker::Light;
                }
                else if (type == "MeshRenderer" && marker == SceneMarker::Other)
                {
                    marker = SceneMarker::Mesh;
                }
            }
            if (!found)
            {
                return std::nullopt;
            }
            const auto& name = entity["name"].AsString();
            const bool usable =
                !name.empty() && name.size() <= 128 &&
                std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127; });
            return ScenePoint{usable ? name : "Entity", marker, position[0], position[sideView ? 1 : 2]};
        }
    } // namespace

    static fs::path ResolveTemplateScene(const fs::path& package, TemplateScenePreview& preview)
    {
        std::error_code ec;
        if (package.empty() || Files::IsLinkOrReparsePoint(package) || !fs::is_directory(package, ec) || ec)
        {
            preview.blockingError = "Restore the template folder or select another starter.";
            return {};
        }

        const auto* descriptor =
            SparkEditor::ProjectManager::FindProjectTemplateDescriptor(PathToUtf8(package.filename()));
        if (descriptor)
        {
            preview.scene = descriptor->defaultScene;
            preview.sideView = descriptor->type == SparkEditor::ProjectTemplate::Platformer;
        }
        else
        {
            preview.scene = DocumentScene(package);
            if (preview.scene.empty())
            {
                preview.warning = "No preview available. Check the default scene in the template project document.";
                return {};
            }
        }

        const auto relative = PathFromUtf8(preview.scene);
        if (!relative || !PackageFile(package, *relative))
        {
            if (descriptor)
            {
                preview.blockingError =
                    "Restore " + preview.scene + " as a regular file in this template or choose another starter.";
            }
            else
            {
                preview.warning = "Preview unavailable. Check the file at " + preview.scene + " in this template.";
            }
            return {};
        }
        return package / *relative;
    }

    static TemplateScenePreview ReadLayout(const fs::path& scene, TemplateScenePreview preview)
    {
        const auto bytes = ReadBoundedRegularFile(scene, kPreviewByteLimit);
        if (!bytes)
        {
            preview.warning = "Preview unavailable. The scene " + bytes.error() + ".";
            return preview;
        }
        std::string_view text(*bytes);
        if (text.starts_with("\xef\xbb\xbf"))
        {
            text.remove_prefix(3);
        }
        Spark::Json::Value document;
        const Spark::Json::JsonLimits limits{kPreviewByteLimit, 32, 32768, true};
        if (!Spark::Json::ParseBounded(text, limits, &document) || !document.IsObject())
        {
            preview.warning = "Cannot preview this scene. Check its JSON or open it in the editor.";
            return preview;
        }
        const auto& entities = std::as_const(document)["entities"];
        if (!entities.IsArray() || entities.Size() > kMaxPreviewEntities)
        {
            preview.warning =
                "Preview needs an entities array of at most " + std::to_string(kMaxPreviewEntities) + " entries.";
            return preview;
        }
        preview.hasLayout = true;
        preview.entityCount = entities.Size();
        for (std::size_t i = 0; i < entities.Size(); ++i)
        {
            if (auto point = ReadPoint(entities[i], preview.sideView))
            {
                preview.roots.push_back(std::move(*point));
            }
        }
        if (preview.entityCount != preview.roots.size())
        {
            preview.warning = "Only root entities with readable positions appear on this map.";
        }
        return preview;
    }

    TemplateScenePreview InspectTemplateScene(const fs::path& package)
    {
        TemplateScenePreview preview;
        const auto scene = ResolveTemplateScene(package, preview);
        return scene.empty() ? std::move(preview) : ReadLayout(scene, std::move(preview));
    }

    TemplateScenePreview TemplatePreviewCache::Get(const fs::path& package)
    {
        TemplateScenePreview preview;
        const auto scene = ResolveTemplateScene(package, preview);
        std::error_code ec;
        const auto modified = scene.empty() ? fs::file_time_type{} : fs::last_write_time(scene, ec);
        const auto bytes = scene.empty() || ec ? 0 : fs::file_size(scene, ec);
        const auto found = std::find_if(m_entries.begin(), m_entries.end(),
                                        [&](const Entry& entry) { return entry.package == package; });
        if (found != m_entries.end())
        {
            if (!scene.empty() && !ec && found->preview.scene == preview.scene && found->modified == modified &&
                found->bytes == bytes)
            {
                return found->preview;
            }
            m_entries.erase(found);
        }
        if (scene.empty())
        {
            return preview;
        }

        preview = ReadLayout(scene, std::move(preview));
        // Never retain a partial read, a missing file, or a layout that changed while being parsed.
        if (!ec && preview.hasLayout && fs::last_write_time(scene, ec) == modified && !ec &&
            fs::file_size(scene, ec) == bytes && !ec)
        {
            constexpr std::size_t kMaxEntries = 16;
            if (m_entries.size() == kMaxEntries)
            {
                m_entries.erase(m_entries.begin());
            }
            m_entries.push_back({package, modified, bytes, preview});
        }
        return preview;
    }
} // namespace SparkLauncher
