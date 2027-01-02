/**
 * @file main.cpp
 * @brief SparkShaderCompiler - Standalone offline shader compilation tool
 * @author Spark Engine Team
 * @date 2025
 *
 * Compiles HLSL to DXBC through D3DCompile or DXIL/SPIR-V through discovered DXC,
 * and GLSL to SPIR-V through glslangValidator. Compiler processes receive discrete
 * arguments without a command shell. Missing compilers and invalid output fail closed.
 *
 * Usage:
 *   SparkShaderCompiler <input> [options]
 *
 * Options:
 *   -o <path>        Output file path
 *   -stage <stage>   Shader stage: vertex, pixel, geometry, hull, domain, compute
 *   -backend <api>   Target backend: d3d11, d3d12, vulkan, opengl, auto (default: auto)
 *   -entry <name>    Entry point function name (default: main)
 *   -D<DEFINE>       Add preprocessor define
 *   -I<path>         Add include search path
 *   -O               Enable optimization (default)
 *   -Od              Disable optimization
 *   -Zi              Enable debug info
 *   -validate        Validate only, don't write output
 *   -reflect         Print shader reflection data
 *   -batch <dir>     Compile all shaders in directory
 *   -v               Verbose output
 *   -h, --help       Show help
 */

#include <iostream>
#include <fstream>
#include <string>
#include <vector>
#include <chrono>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#endif

namespace fs = std::filesystem;

static std::string PathUtf8(const fs::path& path)
{
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

static fs::path Utf8Path(const std::string& text)
{
    return {std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size())};
}

// Include the RHI shader compilation API
#include "../../SparkEngine/Source/Graphics/RHI/RHIFactory.h"
#include "../../SparkEngine/Source/Graphics/RHI/RHITypes.h"

#include "BatchOutputPath.h"
#include "OfflineShaderCompiler.h"

#ifndef SPARK_SHADER_COMPILER_VERSION
#error "SPARK_SHADER_COMPILER_VERSION must be supplied by the build system"
#endif

// ============================================================================
// CONFIGURATION
// ============================================================================

struct CompilerConfig
{
    std::string inputFile;
    std::string outputFile;
    std::string entryPoint = "main";
    std::string profile;
    Spark::RHI::RHIShaderStage stage = Spark::RHI::RHIShaderStage::Vertex;
    bool stageExplicit = false;
    Spark::RHI::GraphicsBackend targetBackend = Spark::RHI::GraphicsBackend::Auto;
    std::vector<std::string> defines;
    std::vector<std::string> includePaths;
    bool optimization = true;
    bool debugInfo = false;
    bool validateOnly = false;
    bool reflect = false;
    bool verbose = false;
    std::string batchDir;
};

// ============================================================================
// HELPERS
// ============================================================================

static void PrintUsage(const char* programName)
{
    std::cout << "SparkShaderCompiler " SPARK_SHADER_COMPILER_VERSION << " - Spark Engine Offline Shader Compiler\n"
              << "\n"
              << "Usage: " << programName << " <input> [options]\n"
              << "\n"
              << "Options:\n"
              << "  -o <path>        Output file path\n"
              << "  -stage <stage>   Shader stage: vertex, pixel, geometry, hull, domain, compute,\n"
              << "                   raygen, closesthit, miss, anyhit, intersection, callable\n"
              << "  -backend <api>   Target backend: d3d11, d3d12, vulkan, opengl, auto (default: auto,\n"
              << "                   inferred from the source extension)\n"
              << "  -profile <sm>    Explicit shader profile (e.g. vs_6_0 or ps_5_0)\n"
              << "  -entry <name>    Entry point (default: main)\n"
              << "  -D<DEFINE>       Add preprocessor define\n"
              << "  -I<path>         Add include search path\n"
              << "  -O               Enable optimization (default)\n"
              << "  -Od              Disable optimization\n"
              << "  -Zi              Enable debug info\n"
              << "  -validate        Run the compiler but write nothing; non-zero unless the\n"
              << "                   backend has an available compiler and the shader compiles\n"
              << "  -reflect         Print shader reflection data (SPIR-V output only)\n"
              << "  -batch <dir>     Compile all shaders in directory (not with a positional input)\n"
              << "  -v               Verbose output\n"
              << "  --version        Show the tool version\n"
              << "  -h, --help       Show this help\n"
              << "\n"
              << "Examples:\n"
              << "  " << programName << " BasicVS.hlsl -stage vertex -backend d3d11 -o BasicVS.cso\n"
              << "  " << programName << " PBR.hlsl -stage pixel -backend vulkan -o PBR.spv\n"
              << "  " << programName << " Water.glsl -stage vertex -backend vulkan -validate\n"
              << "  " << programName << " -batch Shaders/HLSL -backend vulkan\n";
}

static Spark::RHI::RHIShaderStage ParseStage(const std::string& str)
{
    if (str == "vertex" || str == "vert" || str == "vs")
    {
        return Spark::RHI::RHIShaderStage::Vertex;
    }
    if (str == "pixel" || str == "frag" || str == "ps")
    {
        return Spark::RHI::RHIShaderStage::Pixel;
    }
    if (str == "geometry" || str == "geom" || str == "gs")
    {
        return Spark::RHI::RHIShaderStage::Geometry;
    }
    if (str == "hull" || str == "hs")
    {
        return Spark::RHI::RHIShaderStage::Hull;
    }
    if (str == "domain" || str == "ds")
    {
        return Spark::RHI::RHIShaderStage::Domain;
    }
    if (str == "compute" || str == "cs")
    {
        return Spark::RHI::RHIShaderStage::Compute;
    }
    if (str == "raygen" || str == "rgen" || str == "raygeneration")
    {
        return Spark::RHI::RHIShaderStage::RayGeneration;
    }
    if (str == "closesthit" || str == "rchit" || str == "chs")
    {
        return Spark::RHI::RHIShaderStage::ClosestHit;
    }
    if (str == "miss" || str == "rmiss")
    {
        return Spark::RHI::RHIShaderStage::Miss;
    }
    if (str == "anyhit" || str == "rahit")
    {
        return Spark::RHI::RHIShaderStage::AnyHit;
    }
    if (str == "intersection" || str == "rint")
    {
        return Spark::RHI::RHIShaderStage::Intersection;
    }
    if (str == "callable" || str == "rcall")
    {
        return Spark::RHI::RHIShaderStage::Callable;
    }
    throw std::invalid_argument("Unknown shader stage '" + str + "'");
}

static Spark::RHI::GraphicsBackend ParseBackend(const std::string& str)
{
    if (str == "d3d11" || str == "dx11")
    {
        return Spark::RHI::GraphicsBackend::D3D11;
    }
    if (str == "d3d12" || str == "dx12")
    {
        return Spark::RHI::GraphicsBackend::D3D12;
    }
    if (str == "vulkan" || str == "vk")
    {
        return Spark::RHI::GraphicsBackend::Vulkan;
    }
    if (str == "opengl" || str == "gl")
    {
        return Spark::RHI::GraphicsBackend::OpenGL;
    }
    if (str == "auto")
    {
        return Spark::RHI::GraphicsBackend::Auto;
    }
    throw std::invalid_argument("Unknown backend '" + str + "'");
}

static const char* StageToString(Spark::RHI::RHIShaderStage stage)
{
    switch (stage)
    {
    case Spark::RHI::RHIShaderStage::Vertex:
        return "Vertex";
    case Spark::RHI::RHIShaderStage::Pixel:
        return "Pixel";
    case Spark::RHI::RHIShaderStage::Geometry:
        return "Geometry";
    case Spark::RHI::RHIShaderStage::Hull:
        return "Hull";
    case Spark::RHI::RHIShaderStage::Domain:
        return "Domain";
    case Spark::RHI::RHIShaderStage::Compute:
        return "Compute";
    case Spark::RHI::RHIShaderStage::RayGeneration:
        return "RayGeneration";
    case Spark::RHI::RHIShaderStage::ClosestHit:
        return "ClosestHit";
    case Spark::RHI::RHIShaderStage::Miss:
        return "Miss";
    case Spark::RHI::RHIShaderStage::AnyHit:
        return "AnyHit";
    case Spark::RHI::RHIShaderStage::Intersection:
        return "Intersection";
    case Spark::RHI::RHIShaderStage::Callable:
        return "Callable";
    default:
        return "Unknown";
    }
}

static std::string InferOutputPath(const std::string& inputFile, Spark::RHI::GraphicsBackend backend)
{
    fs::path output = Utf8Path(inputFile);
    const char* ext = Spark::RHI::GetShaderExtension(backend);
    if (backend == Spark::RHI::GraphicsBackend::Vulkan)
    {
        ext = ".spv";
    }
    if (backend == Spark::RHI::GraphicsBackend::D3D11 || backend == Spark::RHI::GraphicsBackend::D3D12)
    {
        ext = ".cso";
    }
    return PathUtf8(output.replace_extension(ext));
}

static std::string LowercaseExtension(const std::string& path)
{
    std::string ext = PathUtf8(Utf8Path(path).extension());
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return ext;
}

/// Turn `auto` into the backend implied by the source language, so the output
/// extension and the compiler selection agree. Returns Auto when nothing can be
/// inferred; the caller reports that as an error rather than guessing.
static Spark::RHI::GraphicsBackend ResolveBackend(Spark::RHI::GraphicsBackend requested, const std::string& inputFile)
{
    if (requested != Spark::RHI::GraphicsBackend::Auto)
    {
        return requested;
    }

    const std::string ext = LowercaseExtension(inputFile);
    if (ext == ".hlsl" || ext == ".fx" || ext == ".vs" || ext == ".ps" || ext == ".gs" || ext == ".cs" ||
        ext == ".hs" || ext == ".ds")
    {
#ifdef _WIN32
        return Spark::RHI::GraphicsBackend::D3D11;
#else
        return Spark::RHI::GraphicsBackend::Vulkan;
#endif
    }
    if (ext == ".glsl" || ext == ".vert" || ext == ".frag" || ext == ".geom" || ext == ".comp" || ext == ".tesc" ||
        ext == ".tese")
    {
        return Spark::RHI::GraphicsBackend::Vulkan;
    }
    if (ext == ".rgen" || ext == ".rmiss" || ext == ".rchit" || ext == ".rahit" || ext == ".rint" || ext == ".rcall")
    {
        return Spark::RHI::GraphicsBackend::Vulkan;
    }

    return Spark::RHI::GraphicsBackend::Auto;
}

/// One planned batch compile: a discovered source and the artifact it writes.
struct BatchOutput
{
    std::string input;
    std::string output;
};

// Directory junctions are reparse points, but need not be reported as symlinks.
static bool IsRedirect(const fs::path& path, const fs::file_status& status)
{
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
        return true;
#else
    (void)path;
#endif
    return fs::is_symlink(status);
}

// Check from the chosen output root down before making any directories. A
// missing prefix is fine. Dangling links and metadata errors are not.
static bool CheckDestination(const fs::path& root, const fs::path& artifact)
{
    fs::path current = root;
    const auto check = [&current](bool directory)
    {
        std::error_code ec;
        const auto status = fs::symlink_status(current, ec);
        if (status.type() == fs::file_type::not_found && (!ec || ec == std::errc::no_such_file_or_directory))
        {
            return true;
        }
        return !ec && !IsRedirect(current, status) &&
               (directory ? fs::is_directory(status) : fs::is_regular_file(status));
    };
    if (!check(true))
    {
        return false;
    }
    for (const auto& part : artifact.parent_path())
    {
        current /= part;
        if (!check(true))
        {
            return false;
        }
    }
    current /= artifact.filename();
    return check(false);
}

/// Map every batch input to its output path into @p plan. Without -o the artifact sits
/// beside its source; with -o it keeps the source's path relative to the batch root, so
/// files that share a name in different subdirectories no longer flatten onto one
/// artifact. That relative path is computed lexically (SafeBatchRelativePath) and must
/// stay under -o: a source whose relative path is rooted or climbs with `..` fails the
/// whole plan (returns false) before anything is created or compiled.
static bool PlanBatchOutputs(const std::vector<std::string>& shaderFiles, const std::string& batchDir,
                             const std::string& outputDir, Spark::RHI::GraphicsBackend requestedBackend,
                             std::vector<BatchOutput>& plan)
{
    plan.clear();
    plan.reserve(shaderFiles.size());
    for (const std::string& shaderPath : shaderFiles)
    {
        const Spark::RHI::GraphicsBackend fileBackend = ResolveBackend(requestedBackend, shaderPath);
        BatchOutput item;
        item.input = shaderPath;
        const fs::path root = Utf8Path(outputDir.empty() ? batchDir : outputDir);
        const auto relative = SparkShaderCompiler::SafeBatchRelativePath(Utf8Path(shaderPath), Utf8Path(batchDir));
        if (!relative)
        {
            std::cerr << "Error: invalid relative shader path '" << shaderPath << "' under '" << batchDir << "'\n";
            return false;
        }
        const fs::path artifact = Utf8Path(InferOutputPath(PathUtf8(*relative), fileBackend));
        if (!CheckDestination(root, artifact))
        {
            std::cerr << "Error: redirected or invalid batch destination '" << PathUtf8(root / artifact) << "'\n";
            return false;
        }
        item.output = PathUtf8(root / artifact);
        plan.push_back(std::move(item));
    }
    return true;
}

/// Print every pair of inputs that would write the same artifact. Returns true when
/// the plan is collision-free, including artifacts needed as directories.
static bool ReportBatchCollisions(const std::vector<BatchOutput>& plan)
{
    std::map<std::u8string, const BatchOutput*> seen;
    bool clean = true;
    for (const BatchOutput& item : plan)
    {
        const auto key = SparkShaderCompiler::BatchOutputKey(Utf8Path(item.output));
        const auto [it, inserted] = seen.emplace(key, &item);
        if (!inserted)
        {
            std::cerr << "Error: '" << it->second->input << "' and '" << item.input << "' both compile to '"
                      << item.output << "'\n";
            clean = false;
        }
    }
    for (const auto& [key, item] : seen)
    {
        const auto child = seen.lower_bound(key + u8"/");
        if (child != seen.end() && child->first.starts_with(key + u8"/"))
        {
            std::cerr << "Error: '" << item->output << "' must also be a directory for '" << child->second->input
                      << "'\n";
            clean = false;
        }
    }
    if (!clean)
    {
        std::cerr << "Error: batch output collision - rename a source or compile it separately; nothing was "
                     "compiled\n";
    }
    return clean;
}

static Spark::RHI::RHIShaderStage InferStageFromFilename(const std::string& filename)
{
    const auto ext = LowercaseExtension(filename);
    if (ext == ".vs" || ext == ".ps" || ext == ".gs" || ext == ".cs" || ext == ".hs" || ext == ".ds")
    {
        return ParseStage(ext.substr(1));
    }
    const std::map<std::string, Spark::RHI::RHIShaderStage> extensionStages = {
        {".vert", Spark::RHI::RHIShaderStage::Vertex},        {".frag", Spark::RHI::RHIShaderStage::Pixel},
        {".geom", Spark::RHI::RHIShaderStage::Geometry},      {".comp", Spark::RHI::RHIShaderStage::Compute},
        {".tesc", Spark::RHI::RHIShaderStage::Hull},          {".tese", Spark::RHI::RHIShaderStage::Domain},
        {".rgen", Spark::RHI::RHIShaderStage::RayGeneration}, {".rmiss", Spark::RHI::RHIShaderStage::Miss},
        {".rchit", Spark::RHI::RHIShaderStage::ClosestHit},   {".rahit", Spark::RHI::RHIShaderStage::AnyHit},
        {".rint", Spark::RHI::RHIShaderStage::Intersection},  {".rcall", Spark::RHI::RHIShaderStage::Callable}};
    const auto extensionStage = extensionStages.find(ext);
    if (extensionStage != extensionStages.end())
    {
        return extensionStage->second;
    }

    // Reduce to the bare stem (no directory, no extension) so unrelated path
    // characters cannot influence inference.
    std::string stem = filename;
    size_t slash = stem.find_last_of("/\\");
    if (slash != std::string::npos)
    {
        stem = stem.substr(slash + 1);
    }
    size_t dot = stem.find_last_of('.');
    if (dot != std::string::npos)
    {
        stem = stem.substr(0, dot);
    }

    std::string lower = stem;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });

    // Final underscore/dash-delimited token (for `blur_vs`-style names).
    std::string lastToken = lower;
    size_t sep = lower.find_last_of("_-");
    if (sep != std::string::npos)
    {
        lastToken = lower.substr(sep + 1);
    }

    // Two-letter stage codes (vs/ps/gs/hs/ds/cs) collide with ordinary words
    // as substrings ("Physics" contains "cs"). Accept them ONLY as an explicit
    // suffix: an uppercase code in the original name (BasicPS) or a whole
    // delimited token (blur_cs).
    auto hasShortCode = [&](const char* lowerCode, const char* upperCode)
    {
        if (lastToken == lowerCode)
        {
            return true;
        }
        std::string upper = upperCode;
        return stem.size() >= upper.size() && stem.compare(stem.size() - upper.size(), upper.size(), upper) == 0;
    };

    // Distinctive full words are safe to match anywhere in the stem.
    if (lower.contains("vert") || hasShortCode("vs", "VS"))
    {
        return Spark::RHI::RHIShaderStage::Vertex;
    }
    if (lower.contains("frag") || lower.contains("pixel") || hasShortCode("ps", "PS"))
    {
        return Spark::RHI::RHIShaderStage::Pixel;
    }
    if (lower.contains("geom") || hasShortCode("gs", "GS"))
    {
        return Spark::RHI::RHIShaderStage::Geometry;
    }
    if (lower.contains("hull") || hasShortCode("hs", "HS"))
    {
        return Spark::RHI::RHIShaderStage::Hull;
    }
    if (lower.contains("domain") || hasShortCode("ds", "DS"))
    {
        return Spark::RHI::RHIShaderStage::Domain;
    }
    if (lower.contains("compute") || hasShortCode("cs", "CS"))
    {
        return Spark::RHI::RHIShaderStage::Compute;
    }
    if (lower.contains("raygen") || lower.contains("rgen"))
    {
        return Spark::RHI::RHIShaderStage::RayGeneration;
    }
    if (lower.contains("closesthit") || lower.contains("rchit"))
    {
        return Spark::RHI::RHIShaderStage::ClosestHit;
    }
    if (lower.contains("miss") || lower.contains("rmiss"))
    {
        return Spark::RHI::RHIShaderStage::Miss;
    }
    if (lower.contains("anyhit") || lower.contains("rahit"))
    {
        return Spark::RHI::RHIShaderStage::AnyHit;
    }
    if (lower.contains("intersection") || lower.contains("rint"))
    {
        return Spark::RHI::RHIShaderStage::Intersection;
    }
    if (lower.contains("callable") || lower.contains("rcall"))
    {
        return Spark::RHI::RHIShaderStage::Callable;
    }

    // Default
    return Spark::RHI::RHIShaderStage::Vertex;
}

// ============================================================================
// COMPILATION
// ============================================================================

// Preserve the RHI's bytecode validation and publish only a complete artifact.
// A private sibling directory reserves the temporary name without opening an
// existing file, including when two tool processes target the same output.
static bool PublishShader(const fs::path& output, const std::vector<uint8_t>& bytecode)
{
    if (bytecode.empty() || !output.has_filename())
    {
        return false;
    }
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path staging = output.parent_path() / (".spark-shader-" + std::to_string(stamp));
    const fs::path temporary = staging / output.filename();
    std::error_code ec;
    if (!fs::create_directory(staging, ec))
    {
        return false;
    }
    struct Cleanup
    {
        const fs::path& file;
        const fs::path& directory;
        ~Cleanup()
        {
            std::error_code ignored;
            fs::remove(file, ignored);
            fs::remove(directory, ignored);
        }
    } cleanup{temporary, staging};
    std::ofstream stream(temporary, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(bytecode.data()), static_cast<std::streamsize>(bytecode.size()));
    stream.close();
    if (!stream || fs::file_size(temporary, ec) != bytecode.size() || ec)
    {
        return false;
    }
#ifdef _WIN32
    return MoveFileExW(temporary.c_str(), output.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
#else
    fs::rename(temporary, output, ec);
    return !ec;
#endif
}

static int CompileSingleShader(const CompilerConfig& config)
{
    const Spark::RHI::GraphicsBackend backend = ResolveBackend(config.targetBackend, config.inputFile);
    if (backend == Spark::RHI::GraphicsBackend::Auto)
    {
        std::cerr << "ERROR: Cannot infer a target backend for " << config.inputFile
                  << ": pass -backend d3d11|d3d12|vulkan|opengl\n";
        return 1;
    }

    if (config.verbose)
    {
        std::cout << "Compiling: " << config.inputFile << "\n"
                  << "  Stage:   " << StageToString(config.stage) << "\n"
                  << "  Backend: " << Spark::RHI::GetBackendName(backend) << "\n"
                  << "  Entry:   " << config.entryPoint << "\n"
                  << "  Opt:     " << (config.optimization ? "on" : "off") << "\n"
                  << "  Debug:   " << (config.debugInfo ? "on" : "off") << "\n";
    }

    auto startTime = std::chrono::high_resolution_clock::now();

    SparkShaderCompiler::Offline::Options offline;
    std::error_code sourceError;
    offline.sourceFile = fs::absolute(Utf8Path(config.inputFile), sourceError);
    if (sourceError)
    {
        std::cerr << "ERROR: Cannot resolve input path\n";
        return 1;
    }
    offline.filename = config.inputFile;
    offline.stage = StageToString(config.stage);
    std::transform(offline.stage.begin(), offline.stage.end(), offline.stage.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    offline.backend = backend == Spark::RHI::GraphicsBackend::Vulkan  ? "vulkan"
                      : backend == Spark::RHI::GraphicsBackend::D3D12 ? "d3d12"
                      : backend == Spark::RHI::GraphicsBackend::D3D11 ? "d3d11"
                                                                      : "opengl";
    offline.profile = config.profile;
    offline.entryPoint = config.entryPoint;
    offline.defines = config.defines;
    offline.includePaths = config.includePaths;
    offline.optimization = config.optimization;
    offline.debugInfo = config.debugInfo;
    Spark::RHI::ShaderCompileResult result;
    result.success = SparkShaderCompiler::Offline::Compile(offline, result.bytecode, result.errorMessage);

    auto endTime = std::chrono::high_resolution_clock::now();
    float elapsed = std::chrono::duration<float, std::milli>(endTime - startTime).count();

    if (!result.success || result.bytecode.empty())
    {
        std::cerr << "ERROR: Compilation failed for " << config.inputFile << "\n";
        if (!result.errorMessage.empty())
        {
            std::cerr << "  " << result.errorMessage << "\n";
        }
        return 1;
    }

    if (!result.warningMessage.empty())
    {
        std::cerr << "WARNING: " << result.warningMessage << "\n";
    }

    if (config.verbose)
    {
        std::cout << "  Compiled in " << elapsed << " ms" << " (" << result.bytecode.size() << " bytes)\n";
    }

    // Reflection. ReflectSPIRV only understands SPIR-V; printing its empty result
    // for a DXBC blob would read as "this shader has no bindings".
    const bool isSpirv = result.bytecode.size() >= 4 && result.bytecode[0] == 0x03 && result.bytecode[1] == 0x02 &&
                         result.bytecode[2] == 0x23 && result.bytecode[3] == 0x07;
    if (config.reflect && !isSpirv)
    {
        std::cout << "\nReflection unavailable for " << Spark::RHI::GetBackendName(backend)
                  << " output (SPIR-V only; SPIRV-Reflect is not integrated)\n";
    }
    else if (config.reflect)
    {
        auto reflection = Spark::RHI::ReflectSPIRV(result.bytecode);
        std::cout << "\nShader Reflection:\n";
        std::cout << "  Inputs: " << reflection.inputs.size() << "\n";
        for (const auto& input : reflection.inputs)
        {
            std::cout << "    location=" << input.location << " " << input.semanticName << "\n";
        }
        std::cout << "  Resources: " << reflection.resources.size() << "\n";
        for (const auto& res : reflection.resources)
        {
            std::cout << "    set=" << res.set << " binding=" << res.binding << " " << res.name << " (size=" << res.size
                      << ")\n";
        }
    }

    // Write output
    if (!config.validateOnly)
    {
        std::string outputPath = config.outputFile;
        if (outputPath.empty())
        {
            outputPath = InferOutputPath(config.inputFile, backend);
        }

        std::error_code pathEc;
        if (std::filesystem::equivalent(Utf8Path(outputPath), Utf8Path(config.inputFile), pathEc))
        {
            std::cerr << "ERROR: Output would overwrite the input file (" << outputPath
                      << "); pass -o to name a distinct output\n";
            return 1;
        }

        if (!PublishShader(Utf8Path(outputPath), result.bytecode))
        {
            std::cerr << "ERROR: Failed to write output file: " << outputPath << "\n";
            return 1;
        }

        std::cout << config.inputFile << " -> " << outputPath << " (" << result.bytecode.size() << " bytes, " << elapsed
                  << " ms)\n";
    }
    else
    {
        std::cout << config.inputFile << " - OK" << " (" << elapsed << " ms)\n";
    }

    return 0;
}

// ============================================================================
// ARGUMENT PARSING
// ============================================================================

enum class ParseResult
{
    Success,
    Help,
    Error,
};

static ParseResult ParseArgs(int argc, char* argv[], CompilerConfig& config)
{
    if (argc < 2)
    {
        PrintUsage(argc > 0 ? argv[0] : "SparkShaderCompiler");
        return ParseResult::Error;
    }

    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        const bool needsValue = arg == "-o" || arg == "-stage" || arg == "-backend" || arg == "-entry" ||
                                arg == "-batch" || arg == "-profile" || arg == "-T";
        if (needsValue && (i + 1 >= argc || argv[i + 1][0] == '\0' || argv[i + 1][0] == '-'))
        {
            std::cerr << "Error: missing value for " << arg << "\n";
            return ParseResult::Error;
        }
        if (arg.empty() || arg == "-D" || arg == "-I")
        {
            std::cerr << "Error: empty argument or missing inline value for '" << arg << "'\n";
            return ParseResult::Error;
        }

        if (arg == "-h" || arg == "--help")
        {
            PrintUsage(argv[0]);
            return ParseResult::Help;
        }
        else if (arg == "-o")
        {
            if (!config.outputFile.empty())
            {
                throw std::invalid_argument("Duplicate -o");
            }
            config.outputFile = argv[++i];
        }
        else if (arg == "-stage")
        {
            config.stage = ParseStage(argv[++i]);
            config.stageExplicit = true;
        }
        else if (arg == "-backend")
        {
            config.targetBackend = ParseBackend(argv[++i]);
        }
        else if (arg == "-profile" || arg == "-T")
        {
            config.profile = argv[++i];
        }
        else if (arg == "-entry")
        {
            config.entryPoint = argv[++i];
        }
        else if (arg.substr(0, 2) == "-D")
        {
            config.defines.push_back(arg.substr(2));
        }
        else if (arg.substr(0, 2) == "-I")
        {
            config.includePaths.push_back(arg.substr(2));
        }
        else if (arg == "-O")
        {
            config.optimization = true;
        }
        else if (arg == "-Od")
        {
            config.optimization = false;
        }
        else if (arg == "-Zi")
        {
            config.debugInfo = true;
        }
        else if (arg == "-validate")
        {
            config.validateOnly = true;
        }
        else if (arg == "-reflect")
        {
            config.reflect = true;
        }
        else if (arg == "-batch")
        {
            if (!config.batchDir.empty())
            {
                throw std::invalid_argument("Duplicate -batch");
            }
            config.batchDir = argv[++i];
        }
        else if (arg == "-v")
        {
            config.verbose = true;
        }
        else if (arg[0] != '-')
        {
            if (!config.inputFile.empty())
            {
                throw std::invalid_argument("Multiple input files require -batch");
            }
            config.inputFile = arg;
        }
        else
        {
            std::cerr << "Unknown option: " << arg << "\n";
            return ParseResult::Error;
        }
    }

    // Infer stage from filename if not explicit
    if (!config.stageExplicit && !config.inputFile.empty())
    {
        config.stage = InferStageFromFilename(config.inputFile);
    }

    if (config.inputFile.empty() && config.batchDir.empty())
    {
        std::cerr << "Error: No input file specified.\n";
        PrintUsage(argv[0]);
        return ParseResult::Error;
    }

    if (!config.inputFile.empty() && !config.batchDir.empty())
    {
        std::cerr << "Error: -batch cannot be combined with a positional input file\n";
        return ParseResult::Error;
    }

    return ParseResult::Success;
}

// ============================================================================
// MAIN
// ============================================================================

static int RunCompiler(int argc, char* argv[])
try
{
    if (argc == 2 && (std::string(argv[1]) == "--version" || std::string(argv[1]) == "-version"))
    {
        std::cout << "SparkShaderCompiler " SPARK_SHADER_COMPILER_VERSION "\n";
        return 0;
    }

    CompilerConfig config;

    const ParseResult parseResult = ParseArgs(argc, argv, config);
    if (parseResult == ParseResult::Help)
    {
        return 0;
    }
    if (parseResult == ParseResult::Error)
    {
        return 1;
    }

    // Single file compilation
    if (!config.inputFile.empty())
    {
        return CompileSingleShader(config);
    }

    // Batch compilation
    if (!config.batchDir.empty())
    {
        config.batchDir = PathUtf8(SparkShaderCompiler::PortablePath(Utf8Path(config.batchDir)));
        config.outputFile = PathUtf8(SparkShaderCompiler::PortablePath(Utf8Path(config.outputFile)));
        std::error_code scanError;
        if (!fs::is_directory(Utf8Path(config.batchDir), scanError) || scanError)
        {
            std::cerr << "Error: Batch directory not found: " << config.batchDir << "\n";
            return 1;
        }

        // Supported shader file extensions
        const std::vector<std::string> shaderExts = {".hlsl",  ".fx",    ".glsl",  ".vert", ".frag",  ".comp", ".geom",
                                                     ".tesc",  ".tese",  ".vs",    ".ps",   ".gs",    ".cs",   ".rgen",
                                                     ".rmiss", ".rchit", ".rahit", ".rint", ".rcall", ".hs",   ".ds"};

        auto isShaderFile = [&](const fs::path& path)
        {
            std::string ext = PathUtf8(path.extension());
            std::transform(ext.begin(), ext.end(), ext.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            return std::find(shaderExts.begin(), shaderExts.end(), ext) != shaderExts.end();
        };

        std::vector<std::string> shaderFiles;
        for (fs::recursive_directory_iterator it(Utf8Path(config.batchDir), scanError), end; !scanError && it != end;
             it.increment(scanError))
        {
            const auto& entry = *it;
            const auto status = entry.symlink_status(scanError);
            if (scanError)
            {
                break;
            }
            if (IsRedirect(entry.path(), status))
            {
                it.disable_recursion_pending();
                if (isShaderFile(entry.path()))
                {
                    std::cerr << "Error: Refusing redirected shader file: " << PathUtf8(entry.path()) << "\n";
                    return 1;
                }
                continue;
            }
            if (fs::is_regular_file(status) && isShaderFile(entry.path()))
            {
                if (SparkShaderCompiler::PortablePath(entry.path()) != entry.path())
                {
                    throw std::invalid_argument("Ambiguous separator in shader filename: " + PathUtf8(entry.path()));
                }
                shaderFiles.push_back(PathUtf8(entry.path()));
            }
            else if (isShaderFile(entry.path()) && !fs::is_directory(status))
            {
                throw std::invalid_argument("Not a readable shader file: " + PathUtf8(entry.path()));
            }
        }
        if (scanError)
        {
            std::cerr << "Error: Cannot scan batch directory: " << scanError.message() << "\n";
            return 1;
        }

        if (shaderFiles.empty())
        {
            std::cerr << "No shader files found in: " << config.batchDir << "\n";
            return 1;
        }
        // Directory iteration order is unspecified; compile (and report) in a stable order.
        std::sort(shaderFiles.begin(), shaderFiles.end());

        std::cout << "Batch compiling " << shaderFiles.size() << " shader(s) from " << config.batchDir << "\n";

        // Plan every destination before creating or compiling anything. The output name
        // drops the source extension, so a/common.hlsl + b/common.hlsl (flattened under
        // -o) or X.vs + X.ps (same directory) used to land on one file: the later compile
        // silently replaced the earlier artifact and both still counted as successes.
        std::vector<BatchOutput> plan;
        if (config.validateOnly)
        {
            for (const auto& input : shaderFiles)
            {
                plan.push_back({input, {}});
            }
        }
        else if (!PlanBatchOutputs(shaderFiles, config.batchDir, config.outputFile, config.targetBackend, plan) ||
                 !ReportBatchCollisions(plan))
        {
            return 1;
        }

        auto batchStart = std::chrono::high_resolution_clock::now();
        size_t successCount = 0;
        size_t failCount = 0;

        for (const BatchOutput& item : plan)
        {
            const std::string& shaderPath = item.input;
            CompilerConfig fileConfig = config;
            fileConfig.inputFile = shaderPath;
            fileConfig.batchDir.clear(); // prevent recursion
            if (!config.stageExplicit)
            {
                fileConfig.stage = InferStageFromFilename(shaderPath);
            }
            fileConfig.outputFile = item.output;

            // -o preserves the source tree's layout, so nested output directories may be new.
            std::error_code dirError;
            const fs::path outputParent = Utf8Path(item.output).parent_path();
            if (!config.validateOnly && !outputParent.empty())
            {
                fs::create_directories(outputParent, dirError);
            }
            if (dirError)
            {
                std::cerr << "Error: Could not create output directory '" << PathUtf8(outputParent)
                          << "': " << dirError.message() << "\n";
                failCount++;
                continue;
            }

            try
            {
                if (CompileSingleShader(fileConfig) == 0)
                {
                    ++successCount;
                }
                else
                {
                    ++failCount;
                }
            }
            catch (const std::exception& error)
            {
                std::cerr << "Error compiling '" << shaderPath << "': " << error.what() << "\n";
                ++failCount;
            }
        }

        auto batchEnd = std::chrono::high_resolution_clock::now();
        float totalMs = std::chrono::duration<float, std::milli>(batchEnd - batchStart).count();

        std::cout << "\n=== Batch Compilation Summary ===\n"
                  << "  Total:   " << shaderFiles.size() << "\n"
                  << "  Success: " << successCount << "\n"
                  << "  Failed:  " << failCount << "\n"
                  << "  Time:    " << totalMs << " ms\n";

        return failCount > 0 ? 1 : 0;
    }

    return 0;
}
catch (const std::exception& error)
{
    std::cerr << "Error: " << error.what() << "\n";
    return 1;
}

#ifdef _WIN32
static std::string WideArgumentToUtf8(const wchar_t* text)
{
    if (text == nullptr || *text == L'\0')
    {
        return {};
    }
    const int length = static_cast<int>(std::wcslen(text));
    const int needed = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, length, nullptr, 0, nullptr, nullptr);
    if (needed <= 0)
    {
        throw std::runtime_error("Invalid UTF-16 command-line argument");
    }
    std::string utf8(static_cast<std::size_t>(needed), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, length, utf8.data(), needed, nullptr, nullptr) !=
        needed)
    {
        throw std::runtime_error("Failed to convert UTF-16 command-line argument");
    }
    return utf8;
}

int wmain(int argc, wchar_t* argv[])
try
{
    std::vector<std::string> arguments;
    arguments.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i)
    {
        arguments.push_back(WideArgumentToUtf8(argv[i]));
    }
    std::vector<char*> utf8Arguments;
    utf8Arguments.reserve(arguments.size());
    for (auto& argument : arguments)
    {
        utf8Arguments.push_back(argument.data());
    }
    return RunCompiler(argc, utf8Arguments.data());
}
catch (const std::exception& error)
{
    std::cerr << "Error: " << error.what() << "\n";
    return 1;
}
#else
int main(int argc, char* argv[])
{
    return RunCompiler(argc, argv);
}
#endif
