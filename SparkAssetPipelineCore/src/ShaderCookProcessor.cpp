/** @file ShaderCookProcessor.cpp @brief Deterministic shader permutation container. */
#include "SparkAssetPipelineCore/AssetCooker.h"
#include "../../SparkShaderCompiler/src/OfflineShaderCompiler.h"

#include <algorithm>
#include <cctype>
#include <limits>

namespace Spark::AssetPipeline
{
    namespace
    {
        void Integer(std::vector<uint8_t>& output, uint64_t value, unsigned bytes)
        {
            for (unsigned i = 0; i < bytes; ++i)
            {
                output.push_back(static_cast<uint8_t>(value >> (i * 8)));
            }
        }

        void String(std::vector<uint8_t>& output, const std::string& value)
        {
            Integer(output, value.size(), 4);
            output.insert(output.end(), value.begin(), value.end());
        }

        // The byte-source API has no include resolver. Refuse preprocessor file reads,
        // including directives hidden by escaped newlines, block comments, or '// /*' tricks.
        bool HasFileDirective(std::string_view input)
        {
            std::string spliced;
            spliced.reserve(input.size());
            for (std::size_t i = 0; i < input.size(); ++i)
            {
                if (input[i] == '\\' && i + 1 < input.size() && input[i + 1] == '\n')
                {
                    ++i;
                    continue;
                }
                if (input[i] == '\\' && i + 2 < input.size() && input[i + 1] == '\r' && input[i + 2] == '\n')
                {
                    i += 2;
                    continue;
                }
                spliced.push_back(input[i]);
            }

            std::string flattened;
            flattened.reserve(spliced.size());
            for (std::size_t i = 0; i < spliced.size(); ++i)
            {
                const char ch = spliced[i];
                if (ch == '"' || ch == '\'')
                {
                    const char quote = ch;
                    flattened.push_back(' ');
                    ++i;
                    while (i < spliced.size() && spliced[i] != quote && spliced[i] != '\n' && spliced[i] != '\r')
                    {
                        if (spliced[i] == '\\' && i + 1 < spliced.size())
                        {
                            ++i;
                        }
                        ++i;
                    }
                    if (i < spliced.size() && (spliced[i] == '\n' || spliced[i] == '\r'))
                    {
                        flattened.push_back('\n');
                    }
                    continue;
                }
                if (ch == '/' && i + 1 < spliced.size() && spliced[i + 1] == '/')
                {
                    i += 2;
                    while (i < spliced.size() && spliced[i] != '\n' && spliced[i] != '\r')
                    {
                        ++i;
                    }
                    flattened.push_back('\n');
                    continue;
                }
                if (ch == '/' && i + 1 < spliced.size() && spliced[i + 1] == '*')
                {
                    i += 2;
                    while (i + 1 < spliced.size() && !(spliced[i] == '*' && spliced[i + 1] == '/'))
                    {
                        ++i;
                    }
                    if (i + 1 < spliced.size())
                    {
                        ++i;
                    }
                    flattened.push_back(' ');
                    continue;
                }
                flattened.push_back(ch);
            }

            bool atLineStart = true;
            for (std::size_t i = 0; i < flattened.size(); ++i)
            {
                const auto uch = static_cast<unsigned char>(flattened[i]);
                if (flattened[i] == '\n' || flattened[i] == '\r')
                {
                    atLineStart = true;
                    continue;
                }
                if (std::isspace(uch) != 0)
                {
                    continue;
                }
                if (!atLineStart || flattened[i] != '#')
                {
                    atLineStart = false;
                    continue;
                }
                atLineStart = false;
                ++i;
                while (i < flattened.size() && flattened[i] != '\n' && flattened[i] != '\r' &&
                       std::isspace(static_cast<unsigned char>(flattened[i])) != 0)
                {
                    ++i;
                }
                const auto begin = i;
                while (i < flattened.size() &&
                       (std::isalpha(static_cast<unsigned char>(flattened[i])) != 0 || flattened[i] == '_'))
                {
                    ++i;
                }
                const std::string_view token(flattened.data() + begin, i - begin);
                if (token == "include" || token == "include_next" || token == "import")
                {
                    return true;
                }
                if (i < flattened.size() && (flattened[i] == '\n' || flattened[i] == '\r'))
                {
                    atLineStart = true;
                }
            }
            return false;
        }

        std::string InferStage(std::string_view filename)
        {
            auto extension = SparkShaderCompiler::Offline::PathUtf8(
                SparkShaderCompiler::Offline::PathFromUtf8(std::string(filename)).extension());
            std::transform(extension.begin(), extension.end(), extension.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            if (extension == ".frag" || extension == ".ps")
            {
                return "pixel";
            }
            if (extension == ".comp" || extension == ".cs")
            {
                return "compute";
            }
            if (extension == ".geom" || extension == ".gs")
            {
                return "geometry";
            }
            if (extension == ".tesc" || extension == ".hs")
            {
                return "hull";
            }
            if (extension == ".tese" || extension == ".ds")
            {
                return "domain";
            }
            if (extension == ".rgen" || extension == ".rmiss" || extension == ".rchit" || extension == ".rahit" ||
                extension == ".rint" || extension == ".rcall")
            {
                return extension.substr(1);
            }
            return "vertex";
        }

        auto CanonicalPermutations(const ShaderCookOptions& options)
        {
            auto permutations = options.permutations;
            if (permutations.empty())
            {
                permutations.emplace_back();
            }
            for (auto& permutation : permutations)
            {
                std::sort(permutation.begin(), permutation.end());
                permutation.erase(std::unique(permutation.begin(), permutation.end()), permutation.end());
            }
            std::sort(permutations.begin(), permutations.end());
            permutations.erase(std::unique(permutations.begin(), permutations.end()), permutations.end());

            return permutations;
        }
    } // namespace

    std::string ShaderCookProcessor::VariantKey(std::string_view filename, const ShaderCookOptions& options)
    {
        std::vector<uint8_t> fields;
        String(fields, options.stage.empty() ? InferStage(filename) : options.stage);
        String(fields, options.backend == "auto" ? "vulkan" : options.backend);
        String(fields, options.entryPoint);
        fields.push_back(static_cast<uint8_t>(options.strictBytecode));
        fields.push_back(static_cast<uint8_t>(SparkShaderCompiler::Offline::IsGLSL(std::string(filename))));
        for (const auto& permutation : CanonicalPermutations(options))
        {
            Integer(fields, permutation.size(), 4);
            for (const auto& define : permutation)
            {
                String(fields, define);
            }
        }
        std::string key;
        (void)ComputeSha256(fields, key);
        return key;
    }

    // Borrows inputs for this call and replaces output only after all permutations succeed.
    // Any thread. Owns offline buffers and child compiler lifetime, with no retained state.
    bool ShaderCookProcessor::Cook(std::span<const uint8_t> source, std::string_view filename,
                                   const ShaderCookOptions& options, std::vector<uint8_t>& output, std::string& error,
                                   std::string* normalizedSourceSha256)
    {
        output.clear();
        error.clear();
        if (source.empty() || source.size() > 64ULL * 1024 * 1024 || filename.empty() || options.entryPoint.empty())
        {
            error = "Invalid or oversized shader input";
            return false;
        }
        // The compiler, source fallback and cache must all see the same bytes.
        // Keep lone CR bytes intact and leave raw passthrough to the caller.
        std::vector<uint8_t> normalized;
        if (std::find(source.begin(), source.end(), '\r') != source.end())
        {
            normalized.reserve(source.size());
            for (size_t i = 0; i < source.size(); ++i)
            {
                if (source[i] == '\r' && i + 1 < source.size() && source[i + 1] == '\n')
                {
                    continue;
                }
                normalized.push_back(source[i]);
            }
            source = normalized;
        }
        if (normalizedSourceSha256 && !ComputeSha256(source, *normalizedSourceSha256))
        {
            error = "Cannot hash shader source";
            return false;
        }
        const std::string_view text(reinterpret_cast<const char*>(source.data()), source.size());
        if (HasFileDirective(text))
        {
            error = "Shader byte-source cooking requires resolved includes";
            return false;
        }
        if (options.permutations.size() > 4096)
        {
            error = "Shader permutation count exceeds 4096";
            return false;
        }
        const auto permutations = CanonicalPermutations(options);
        std::vector<uint8_t> cooked{'S', 'P', 'K', 'S', 'H', 'D'};
        Integer(cooked, Version, 4);
        Integer(cooked, permutations.size(), 4);
        for (const auto& permutation : permutations)
        {
            SparkShaderCompiler::Offline::Options compile;
            compile.source.assign(source.begin(), source.end());
            compile.filename = std::string(filename);
            compile.stage = options.stage.empty() ? InferStage(filename) : options.stage;
            compile.backend = options.backend == "auto" ? "vulkan" : options.backend;
            compile.entryPoint = options.entryPoint;
            compile.defines = permutation;
            std::vector<uint8_t> defines;
            for (const auto& define : permutation)
            {
                String(defines, define);
            }
            std::string definesHash;
            if (!ComputeSha256(defines, definesHash))
            {
                error = "Cannot hash shader defines";
                return false;
            }
            std::vector<uint8_t> bytecode;
            const bool success = options.compiler ? options.compiler(source, compile.stage, compile.backend,
                                                                     compile.entryPoint, permutation, bytecode, error)
                                                  : SparkShaderCompiler::Offline::Compile(compile, bytecode, error);
            if (!success || !SparkShaderCompiler::Offline::ValidateBytecode(bytecode, compile.backend == "vulkan"))
            {
                if (error.empty())
                {
                    error = "shader compiler returned invalid bytecode";
                }
                if (options.strictBytecode)
                {
                    return false;
                }
                // Explicit source backend makes source-only artifacts distinguishable from bytecode.
                compile.backend = "source";
                bytecode.assign(source.begin(), source.end());
                error.clear();
            }
            if (bytecode.size() > 256ULL * 1024 * 1024 || cooked.size() > 256ULL * 1024 * 1024 - bytecode.size())
            {
                error = "shader permutations exceed 256 MiB";
                return false;
            }
            String(cooked, compile.stage);
            String(cooked, compile.backend);
            String(cooked, compile.entryPoint);
            String(cooked, definesHash);
            Integer(cooked, bytecode.size(), 8);
            cooked.insert(cooked.end(), bytecode.begin(), bytecode.end());
        }
        output = std::move(cooked);
        return true;
    }
} // namespace Spark::AssetPipeline
