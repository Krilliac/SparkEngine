#include "AssetValidator.h"

#include "Utils/FileUtils.h"
#include "Utils/JsonUtils.h"
#include "SceneManager/SceneTextFormat.h"
#include "Utils/SparkConsole.h"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <format>
#include <iomanip>
#include <sstream>
#include <string_view>
#include <fstream>
#include <cctype>
#include <optional>

#if defined(_WIN32)
#include <Windows.h>
#include <d3dcompiler.h>
#endif

namespace Spark
{
    namespace
    {
        std::string FormatOneDecimal(double value)
        {
            std::ostringstream oss;
            oss << std::fixed << std::setprecision(1) << value;
            return oss.str();
        }

        /// Report text is UTF-8. path::string() would go through the Windows ANSI code
        /// page and throw std::system_error for a name it cannot spell, which used to
        /// abort a whole ValidateDirectory() scan on the first such asset.
        std::string DisplayPath(const std::filesystem::path& path)
        {
            return FileUtils::TryPathToUtf8(path).value_or("<unrepresentable path>");
        }

        /// Characters, not bytes: a UTF-8 lead byte starts each code point.
        size_t CountCodePoints(std::string_view utf8)
        {
            return static_cast<size_t>(std::count_if(utf8.begin(), utf8.end(), [](char c)
                                                     { return (static_cast<unsigned char>(c) & 0xC0u) != 0x80u; }));
        }

        // Validation is reentrant. Content is owned locally and bounded before allocation.
        std::optional<std::string> ReadValidationSource(const std::filesystem::path& path, size_t limit)
        {
            std::ifstream input(path, std::ios::binary);
            if (!input)
            {
                return std::nullopt;
            }
            std::string source;
            char buffer[4096];
            while (input)
            {
                input.read(buffer, sizeof(buffer));
                const auto count = static_cast<size_t>(input.gcount());
                if (count > limit - source.size())
                {
                    return std::nullopt;
                }
                source.append(buffer, count);
            }
            if (!input.eof())
            {
                return std::nullopt;
            }
            if (source.starts_with("\xef\xbb\xbf"))
            {
                source.erase(0, 3);
            }
            return source;
        }

        bool IsAssetReferenceKey(std::string key)
        {
            std::transform(key.begin(), key.end(), key.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return key == "mesh" || key == "model" || key == "texture" || key == "material" || key == "asset" ||
                   key == "assets" || key == "textures" || key == "meshes" || key == "materials" || key == "audio" ||
                   key == "sound" || key == "script" || key == "prefab" || key == "file" || key == "path" ||
                   key.ends_with("path") || key.ends_with("file") || key.ends_with("texture");
        }

        void ValidateReference(const std::filesystem::path& scene, const std::string& reference,
                               ValidationReport& report)
        {
            if (reference.empty() || reference.find("://") != std::string::npos)
            {
                return; // URI-based resources are resolved by their owning asset provider.
            }
            const auto referencedPath = std::filesystem::u8path(reference);
            std::error_code ec;
            if (referencedPath.is_absolute())
            {
                if (std::filesystem::is_regular_file(referencedPath, ec))
                {
                    return;
                }
            }
            else
            {
                // Scene-local references and project-root Assets/... references are both supported.
                if (std::filesystem::is_regular_file(scene.parent_path() / referencedPath, ec))
                {
                    return;
                }
                for (auto root = scene.parent_path(); !root.empty();)
                {
                    ec.clear();
                    if (std::filesystem::is_regular_file(root / referencedPath, ec))
                    {
                        return;
                    }
                    auto parent = root.parent_path();
                    if (parent == root)
                    {
                        break;
                    }
                    root = std::move(parent);
                }
                ec.clear();
                if (std::filesystem::is_regular_file(referencedPath, ec))
                {
                    return;
                }
            }
            report.results.push_back({ValidationSeverity::Error, DisplayPath(scene),
                                      "Missing referenced asset: " + reference,
                                      "Restore the asset or update its scene reference", 2005});
        }

        void ValidateJsonReferences(const Json::Value& value, const std::filesystem::path& scene,
                                    ValidationReport& report, bool referenceField = false)
        {
            if (value.IsString())
            {
                if (referenceField)
                {
                    ValidateReference(scene, value.AsString(), report);
                }
            }
            else if (value.IsArray())
            {
                for (size_t i = 0; i < value.Size(); ++i)
                {
                    ValidateJsonReferences(value[i], scene, report, referenceField);
                }
            }
            else if (value.IsObject())
            {
                for (const auto& key : value.GetKeys())
                {
                    ValidateJsonReferences(value[key], scene, report, IsAssetReferenceKey(key));
                }
            }
        }

        struct ShaderEntry
        {
            std::string name;
            const char* profile = nullptr;
        };

        // Tokenize code only, ignoring comments and quoted include names before balancing delimiters.
        bool InspectShader(std::string_view source, bool hlsl, std::vector<ShaderEntry>& entries)
        {
            std::vector<std::string> tokens;
            std::vector<char> delimiters;
            for (size_t i = 0; i < source.size();)
            {
                const auto c = static_cast<unsigned char>(source[i]);
                if (std::isspace(c))
                {
                    ++i;
                    continue;
                }
                if (c == '/' && i + 1 < source.size() && source[i + 1] == '/')
                {
                    i = source.find('\n', i + 2);
                    if (i == std::string_view::npos)
                    {
                        break;
                    }
                    continue;
                }
                if (c == '/' && i + 1 < source.size() && source[i + 1] == '*')
                {
                    const auto end = source.find("*/", i + 2);
                    if (end == std::string_view::npos)
                    {
                        return false;
                    }
                    i = end + 2;
                    continue;
                }
                if (c == '"' || c == '\'')
                {
                    const char quote = static_cast<char>(c);
                    bool closed = false;
                    for (++i; i < source.size(); ++i)
                    {
                        if (source[i] == '\\')
                        {
                            ++i;
                        }
                        else if (source[i] == quote)
                        {
                            ++i;
                            closed = true;
                            break;
                        }
                    }
                    if (!closed)
                    {
                        return false;
                    }
                    continue;
                }
                if (std::isalpha(c) || c == '_')
                {
                    const auto begin = i++;
                    while (i < source.size() &&
                           (std::isalnum(static_cast<unsigned char>(source[i])) || source[i] == '_'))
                    {
                        ++i;
                    }
                    tokens.emplace_back(source.substr(begin, i - begin));
                    continue;
                }
                if (c == '{' || c == '(' || c == '[')
                {
                    delimiters.push_back(static_cast<char>(c));
                }
                else if (c == '}' || c == ')' || c == ']')
                {
                    const char expected = c == '}' ? '{' : c == ')' ? '(' : '[';
                    if (delimiters.empty() || delimiters.back() != expected)
                    {
                        return false;
                    }
                    delimiters.pop_back();
                }
                tokens.emplace_back(1, static_cast<char>(c));
                ++i;
            }
            if (!delimiters.empty() || tokens.empty())
            {
                return false;
            }
            for (size_t i = 1; i + 1 < tokens.size(); ++i)
            {
                if (tokens[i] != "(")
                {
                    continue;
                }
                const std::string& name = tokens[i - 1];
                const bool returnsVoid = i >= 2 && tokens[i - 2] == "void";
                size_t end = i + 1;
                int depth = 1;
                while (end < tokens.size() && depth > 0)
                {
                    if (tokens[end] == "(")
                    {
                        ++depth;
                    }
                    else if (tokens[end] == ")")
                    {
                        --depth;
                    }
                    ++end;
                }
                if (depth != 0)
                {
                    return false;
                }
                // Parameter lists cannot contain entry definitions. Skip their nested
                // parentheses so deeply nested expressions still take one linear pass.
                i = end - 1;
                const char* profile = nullptr;
                if (end + 1 < tokens.size() && tokens[end] == ":")
                {
                    const auto& semantic = tokens[end + 1];
                    if (semantic.starts_with("SV_Target") || semantic == "SV_Depth")
                    {
                        profile = "ps_5_0";
                    }
                    else if (semantic == "SV_Position" || semantic == "SV_POSITION")
                    {
                        profile = "vs_5_0";
                    }
                    end += 2;
                }
                if (end >= tokens.size() || tokens[end] != "{")
                {
                    continue;
                }
                if (!hlsl)
                {
                    if (name == "main" && returnsVoid)
                    {
                        entries.push_back({name, nullptr});
                    }
                    continue;
                }
                if (name == "VSMain" || name == "VS" || name == "VertexMain")
                {
                    profile = "vs_5_0";
                }
                else if (name == "PSMain" || name == "PS" || name == "PixelMain")
                {
                    profile = "ps_5_0";
                }
                else if (name == "CSMain" || name == "CS" || name == "ComputeMain")
                {
                    profile = "cs_5_0";
                }
                if (name == "main" || profile)
                {
                    entries.push_back({name, profile});
                }
            }
            return !entries.empty();
        }
    } // namespace

    void MaterialTextureValidator::ValidateAsset(const std::filesystem::path& path, ValidationReport& report)
    {
        if (path.extension() != ".mat")
        {
            return;
        }

        namespace fs = std::filesystem;
        std::error_code ec;
        if (!fs::exists(path, ec))
        {
            report.results.push_back({ValidationSeverity::Error, DisplayPath(path), "Material file does not exist",
                                      "Verify the asset path", 1001});
            return;
        }

        auto fileSize = fs::file_size(path, ec);
        if (fileSize == 0)
        {
            report.results.push_back({ValidationSeverity::Warning, DisplayPath(path), "Material file is empty",
                                      "Add material properties or remove file", 1002});
            return;
        }

        fs::path parentDir = path.parent_path();
        for (const auto& ext : {".png", ".jpg", ".dds", ".tga", ".bmp"})
        {
            fs::path texturePath = parentDir / path.stem();
            texturePath += "_diffuse";
            texturePath += ext;
            if (fs::exists(texturePath, ec))
            {
                return;
            }
        }

        report.results.push_back({ValidationSeverity::Info, DisplayPath(path),
                                  "No matching diffuse texture found for material",
                                  "Ensure textures follow naming convention: <material>_diffuse.<ext>", 1003});
    }

    std::string_view MaterialTextureValidator::GetRuleName() const
    {
        return "MaterialTextureValidator";
    }

    void SceneReferenceValidator::ValidateAsset(const std::filesystem::path& path, ValidationReport& report)
    {
        if (path.extension() != ".scene" && path.extension() != ".scn" && path.extension() != ".sparkscene")
        {
            return;
        }
        const auto source = ReadValidationSource(path, 64ULL * 1024u * 1024u);
        const auto fail = [&](const std::string& message)
        {
            report.results.push_back({ValidationSeverity::Error, DisplayPath(path), message,
                                      "Re-save the scene or restore its assets", 2004});
        };
        if (!source || source->find_first_not_of(" \t\r\n") == std::string::npos)
        {
            fail("Scene is empty, unreadable, or exceeds the 64 MB validation limit");
            return;
        }
        const auto first = source->find_first_not_of(" \t\r\n");
        const auto arrayValue = source->find_first_not_of(" \t\r\n", first + 1);
        const bool jsonArray =
            (*source)[first] == '[' && arrayValue != std::string::npos &&
            ((*source)[arrayValue] == '{' || (*source)[arrayValue] == '[' || (*source)[arrayValue] == ']');
        if ((*source)[first] == '{' || jsonArray)
        {
            Json::Value document;
            std::string error;
            Json::JsonLimits limits;
            limits.maxBytes = 64ULL * 1024u * 1024u;
            limits.rejectDuplicateKeys = true;
            if (!Json::ParseBounded(*source, limits, &document, &error) ||
                (!document.IsObject() && !document.IsArray()))
            {
                fail("Invalid scene JSON: " + error);
                return;
            }
            ValidateJsonReferences(document, path, report);
            return;
        }
        SceneMetadata metadata;
        std::vector<SceneNode> nodes;
        bool valid = false;
        switch (DetectSceneTextDialect(*source))
        {
        case SceneTextDialect::Ini:
            valid = ParseIniSceneText(*source, metadata, nodes);
            break;
        case SceneTextDialect::Versioned:
            valid = ParseVersionedSceneText(*source, metadata, nodes);
            break;
        case SceneTextDialect::LegacyObjects:
        {
            std::vector<LegacyObjectRow> rows;
            valid = ParseLegacyObjectLines(*source, rows);
            break;
        }
        }
        if (!valid)
        {
            fail("Invalid scene text syntax");
            return;
        }
        for (const auto& node : nodes)
        {
            ValidateReference(path, node.modelPath, report);
            ValidateReference(path, node.materialPath, report);
            for (const auto& [key, value] : node.properties)
            {
                if (IsAssetReferenceKey(key))
                {
                    ValidateReference(path, value, report);
                }
            }
        }
    }

    std::string_view SceneReferenceValidator::GetRuleName() const
    {
        return "SceneReferenceValidator";
    }

    void ShaderCompilationValidator::ValidateAsset(const std::filesystem::path& path, ValidationReport& report)
    {
        static constexpr std::string_view kShaderExts[] = {".hlsl", ".glsl", ".vert", ".frag", ".comp"};
        if (std::none_of(std::begin(kShaderExts), std::end(kShaderExts),
                         [&path](auto ext) { return path.extension() == std::filesystem::path(ext); }))
        {
            return;
        }
        const auto source = ReadValidationSource(path, 8ULL * 1024u * 1024u);
        std::vector<ShaderEntry> entries;
        if (!source || !InspectShader(*source, path.extension() == ".hlsl", entries))
        {
            report.results.push_back({ValidationSeverity::Error, DisplayPath(path),
                                      "Shader is unreadable, empty, missing an entry point, or has unbalanced syntax",
                                      "Check comments, strings, delimiters and the shader entry point", 3004});
            return;
        }
#if defined(_WIN32)
        if (path.extension() != ".hlsl")
            return;
        const HMODULE compiler = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const auto compile =
            compiler ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(compiler, "D3DCompile")) : nullptr;
        if (!compile)
        {
            if (compiler)
                FreeLibrary(compiler);
            report.results.push_back({ValidationSeverity::Warning, DisplayPath(path),
                                      "HLSL compiler unavailable, only structural validation completed",
                                      "Install the Direct3D compiler runtime", 3005});
            return;
        }
        for (auto entry : entries)
        {
            if (!entry.profile)
            {
                const auto filename = DisplayPath(path.filename());
                if (source->find("numthreads") != std::string::npos)
                    entry.profile = "cs_5_0";
                else if (filename.find(".vs.") != std::string::npos)
                    entry.profile = "vs_5_0";
                else if (filename.find(".ps.") != std::string::npos)
                    entry.profile = "ps_5_0";
                else if (source->find("SV_Target") != std::string::npos ||
                         source->find("SV_Depth") != std::string::npos)
                    entry.profile = "ps_5_0";
                else if (source->find("SV_Position") != std::string::npos ||
                         source->find("SV_POSITION") != std::string::npos)
                    entry.profile = "vs_5_0";
            }
            if (!entry.profile)
            {
                report.results.push_back(
                    {ValidationSeverity::Warning, DisplayPath(path),
                     "HLSL stage could not be identified for entry " + entry.name,
                     "Use a stage-specific entry name or shader stage semantic for compiler validation", 3007});
                continue;
            }
            ID3DBlob* code = nullptr;
            ID3DBlob* errors = nullptr;
            const auto name = DisplayPath(path);
            const HRESULT result =
                compile(source->data(), source->size(), name.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                        entry.name.c_str(), entry.profile, D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, &errors);
            if (FAILED(result))
            {
                std::string message = "HLSL compilation failed for " + entry.name;
                if (errors)
                    message += ": " + std::string(static_cast<const char*>(errors->GetBufferPointer()),
                                                  std::min<size_t>(errors->GetBufferSize(), 4096));
                report.results.push_back(
                    {ValidationSeverity::Error, name, message, "Fix the compiler diagnostics", 3006});
            }
            if (code)
                code->Release();
            if (errors)
                errors->Release();
        }
        FreeLibrary(compiler);
#endif
    }

    std::string_view ShaderCompilationValidator::GetRuleName() const
    {
        return "ShaderCompilationValidator";
    }

    void AssetMetadataValidator::ValidateAsset(const std::filesystem::path& path, ValidationReport& report)
    {
        namespace fs = std::filesystem;
        std::error_code ec;

        if (!fs::exists(path, ec))
        {
            report.results.push_back({ValidationSeverity::Error, DisplayPath(path), "Asset file does not exist",
                                      "Remove stale reference", 4001});
            return;
        }

        const size_t filenameLength = CountCodePoints(DisplayPath(path.filename()));
        if (filenameLength > 200)
        {
            report.results.push_back(
                {ValidationSeverity::Warning, DisplayPath(path),
                 "Filename is " + std::to_string(filenameLength) + " characters (max recommended: 200)",
                 "Shorten the filename for cross-platform compatibility", 4002});
        }

        const std::string fullPath = DisplayPath(path);
        for (char c : fullPath)
        {
            if (c == '#' || c == '%' || c == '&' || c == '{' || c == '}')
            {
                report.results.push_back({ValidationSeverity::Warning, DisplayPath(path),
                                          std::string("Path contains problematic character '") + c + "'",
                                          "Rename to use only alphanumeric, dash, underscore, and dot", 4003});
                break;
            }
        }

        auto fileSize = fs::file_size(path, ec);
        if (!ec && fileSize == 0)
        {
            report.results.push_back({ValidationSeverity::Warning, DisplayPath(path), "File is empty (0 bytes)",
                                      "Populate or remove empty asset", 4004});
        }
    }

    std::string_view AssetMetadataValidator::GetRuleName() const
    {
        return "AssetMetadataValidator";
    }

    AssetValidator& AssetValidator::GetInstance()
    {
        static AssetValidator instance;
        return instance;
    }

    void AssetValidator::Initialize()
    {
        m_initialized = true;
        m_rules.clear();
        m_lastReport = {};

        m_rules.push_back(std::make_unique<MaterialTextureValidator>());
        m_rules.push_back(std::make_unique<SceneReferenceValidator>());
        m_rules.push_back(std::make_unique<ShaderCompilationValidator>());
        m_rules.push_back(std::make_unique<AssetMetadataValidator>());
    }

    void AssetValidator::Shutdown()
    {
        m_initialized = false;
        m_rules.clear();
        m_lastReport = {};
    }

    void AssetValidator::RegisterRule(std::unique_ptr<IAssetValidationRule> rule)
    {
        if (rule)
        {
            m_rules.push_back(std::move(rule));
        }
    }

    ValidationReport AssetValidator::ValidateAll()
    {
        return ValidateDirectory("Assets");
    }

    ValidationReport AssetValidator::ValidateFile(const std::filesystem::path& path)
    {
        auto startTime = std::chrono::steady_clock::now();

        ValidationReport report;
        report.timestamp = GetTimestamp();
        report.totalAssets = 1;

        bool hasError = false;
        bool hasWarning = false;

        for (const auto& rule : m_rules)
        {
            size_t beforeCount = report.results.size();
            rule->ValidateAsset(path, report);

            for (size_t i = beforeCount; i < report.results.size(); ++i)
            {
                if (report.results[i].severity >= ValidationSeverity::Error)
                {
                    hasError = true;
                }
                else if (report.results[i].severity == ValidationSeverity::Warning)
                {
                    hasWarning = true;
                }
            }
        }

        if (hasError)
        {
            report.failCount = 1;
        }
        else if (hasWarning)
        {
            report.warningCount = 1;
        }
        else
        {
            report.passCount = 1;
        }

        auto endTime = std::chrono::steady_clock::now();
        report.durationMs = std::chrono::duration<float, std::milli>(endTime - startTime).count();

        m_lastReport = report;
        return report;
    }

    ValidationReport AssetValidator::ValidateDirectory(const std::filesystem::path& dir)
    {
        namespace fs = std::filesystem;
        auto startTime = std::chrono::steady_clock::now();

        ValidationReport report;
        report.timestamp = GetTimestamp();

        std::error_code ec;
        if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec))
        {
            report.results.push_back({ValidationSeverity::Error, DisplayPath(dir),
                                      "Directory does not exist or is not a directory", "Verify the path and try again",
                                      9001});
            report.failCount = 1;
            m_lastReport = report;
            return report;
        }

        for (const auto& entry : fs::recursive_directory_iterator(dir, ec))
        {
            if (!entry.is_regular_file())
            {
                continue;
            }

            ++report.totalAssets;

            bool fileHasError = false;
            bool fileHasWarning = false;

            for (const auto& rule : m_rules)
            {
                size_t beforeCount = report.results.size();
                rule->ValidateAsset(entry.path(), report);

                for (size_t i = beforeCount; i < report.results.size(); ++i)
                {
                    if (report.results[i].severity >= ValidationSeverity::Error)
                    {
                        fileHasError = true;
                    }
                    else if (report.results[i].severity == ValidationSeverity::Warning)
                    {
                        fileHasWarning = true;
                    }
                }
            }

            if (fileHasError)
            {
                ++report.failCount;
            }
            else if (fileHasWarning)
            {
                ++report.warningCount;
            }
            else
            {
                ++report.passCount;
            }
        }

        auto endTime = std::chrono::steady_clock::now();
        report.durationMs = std::chrono::duration<float, std::milli>(endTime - startTime).count();

        m_lastReport = report;
        return report;
    }

    std::vector<std::string_view> AssetValidator::GetRegisteredRules() const
    {
        std::vector<std::string_view> names;
        names.reserve(m_rules.size());
        for (const auto& rule : m_rules)
        {
            names.push_back(rule->GetRuleName());
        }
        return names;
    }

    std::string AssetValidator::Console_GetStatus() const
    {
        if (!m_initialized)
        {
            return "AssetValidator: not initialized";
        }

        std::ostringstream status;
        status << "AssetValidator: initialized, " << m_rules.size() << " rule(s) registered";

        if (m_lastReport.totalAssets > 0)
        {
            status << "\n  Last run: " << m_lastReport.totalAssets << " asset(s) scanned in "
                   << FormatOneDecimal(m_lastReport.durationMs) << " ms";
            status << "\n  Pass: " << m_lastReport.passCount << ", Fail: " << m_lastReport.failCount
                   << ", Warnings: " << m_lastReport.warningCount;
        }

        return status.str();
    }

    std::string AssetValidator::Console_GetLastReport() const
    {
        if (m_lastReport.totalAssets == 0)
        {
            return "No validation report available (run ValidateAll first)";
        }

        std::ostringstream output;
        output << "=== Validation Report (" << m_lastReport.timestamp << ") ===\n";
        output << "Assets scanned: " << m_lastReport.totalAssets << "  |  Pass: " << m_lastReport.passCount
               << "  |  Fail: " << m_lastReport.failCount << "  |  Warnings: " << m_lastReport.warningCount << "\n";
        output << "Duration: " << FormatOneDecimal(m_lastReport.durationMs) << " ms\n\n";

        for (const auto& r : m_lastReport.results)
        {
            std::string_view severityStr;
            switch (r.severity)
            {
            case ValidationSeverity::Info:
                severityStr = "INFO";
                break;
            case ValidationSeverity::Warning:
                severityStr = "WARN";
                break;
            case ValidationSeverity::Error:
                severityStr = "ERROR";
                break;
            case ValidationSeverity::Critical:
                severityStr = "CRIT";
                break;
            }

            output << "[" << severityStr << "] " << r.assetPath << " (E" << r.errorCode << ")\n  " << r.message << "\n";
            if (!r.suggestion.empty())
            {
                output << "  Suggestion: " << r.suggestion << "\n";
            }
        }

        return output.str();
    }

    void AssetValidator::RegisterConsoleCommands()
    {
        auto& console = SimpleConsole::GetInstance();

        console.RegisterCommand(
            "assetvalidate.status", [](const std::vector<std::string>&) -> std::string
            { return AssetValidator::GetInstance().Console_GetStatus(); },
            "Show asset validator status and last-run summary", "AssetValidator");

        console.RegisterCommand(
            "assetvalidate.report", [](const std::vector<std::string>&) -> std::string
            { return AssetValidator::GetInstance().Console_GetLastReport(); },
            "Show the full findings of the last asset validation run", "AssetValidator");

        console.RegisterCommand(
            "assetvalidate.dir",
            [](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    return "Usage: assetvalidate.dir <directory>";
                }
                const ValidationReport report = AssetValidator::GetInstance().ValidateDirectory(args[0]);
                return std::format("Validated {} asset(s) in {:.1f} ms: {} pass, {} fail, {} warning(s). "
                                   "Use assetvalidate.report for details.",
                                   report.totalAssets, report.durationMs, report.passCount, report.failCount,
                                   report.warningCount);
            },
            "Validate every asset under a directory (assetvalidate.dir <path>)", "AssetValidator");
    }

    std::string AssetValidator::GetTimestamp()
    {
        auto now = std::chrono::system_clock::now();
        auto timeT = std::chrono::system_clock::to_time_t(now);
        std::tm tm{};
#if defined(_WIN32)
        gmtime_s(&tm, &timeT);
#else
        gmtime_r(&timeT, &tm);
#endif
        char buf[32];
        std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
        return std::string(buf);
    }

} // namespace Spark
