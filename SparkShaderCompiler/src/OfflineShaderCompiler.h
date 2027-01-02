/** @file OfflineShaderCompiler.h @brief Shell-free offline bytecode compilation shared by cooker and CLI. */
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <span>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3dcompiler.h>
#else
#include <cerrno>
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace SparkShaderCompiler::Offline
{
    namespace fs = std::filesystem;

    inline std::string PathUtf8(const fs::path& path)
    {
        const auto text = path.generic_u8string();
        return {reinterpret_cast<const char*>(text.data()), text.size()};
    }

    inline fs::path PathFromUtf8(const std::string& text)
    {
        return fs::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
    }

    // Options own their values. Compile is synchronous and may run on any thread.
    // Compilation allocates offline buffers and starts one bounded child process.
    struct Options
    {
        fs::path sourceFile;
        std::vector<std::uint8_t> source;
        std::string filename;
        std::string stage = "vertex";
        std::string backend = "vulkan";
        std::string profile;
        std::string entryPoint = "main";
        std::vector<std::string> defines;
        std::vector<std::string> includePaths;
        bool optimization = true;
        bool debugInfo = false;
    };

    inline bool ValidateBytecode(std::span<const std::uint8_t> bytes, bool spirv)
    {
        if (spirv)
            return bytes.size() >= 20 && bytes.size() % 4 == 0 && bytes[0] == 3 && bytes[1] == 2 && bytes[2] == 0x23 &&
                   bytes[3] == 7;
        return bytes.size() >= 32 && bytes[0] == 'D' && bytes[1] == 'X' && bytes[2] == 'B' && bytes[3] == 'C';
    }

    inline std::string Environment(const char* name)
    {
#ifdef _WIN32
        const fs::path key = PathFromUtf8(name);
        const DWORD size = GetEnvironmentVariableW(key.c_str(), nullptr, 0);
        if (size == 0)
            return {};
        std::wstring value(size, L'\0');
        const DWORD copied = GetEnvironmentVariableW(key.c_str(), value.data(), size);
        if (copied == 0 || copied >= size)
            return {};
        value.resize(copied);
        return PathUtf8(fs::path(value));
#else
        const char* value = std::getenv(name);
        return value ? value : "";
#endif
    }

    // An override is authoritative. A bad override fails closed instead of silently using another executable.
    inline fs::path FindCompiler(const std::string& name, const char* overrideVariable, bool spirv = false)
    {
        const auto regular = [](const fs::path& path)
        {
            std::error_code ec;
            if (!fs::is_regular_file(path, ec) || ec)
                return false;
#ifndef _WIN32
            return access(path.c_str(), X_OK) == 0;
#else
            return true;
#endif
        };
        const auto overridePath = Environment(overrideVariable);
        if (!overridePath.empty())
        {
            std::error_code ec;
            const auto path = fs::absolute(PathFromUtf8(overridePath), ec);
            return !ec && regular(path) ? path : fs::path{};
        }
#ifdef _WIN32
        const std::string executable = name + ".exe";
#else
        const std::string executable = name;
#endif
        std::vector<fs::path> directories;
        const auto sdk = Environment("VULKAN_SDK");
        if (!sdk.empty() && PathFromUtf8(sdk).is_absolute())
        {
            directories.push_back(PathFromUtf8(sdk) / "Bin");
            directories.push_back(PathFromUtf8(sdk) / "bin");
        }
#ifdef _WIN32
        constexpr char separator = ';';
#else
        constexpr char separator = ':';
#endif
#ifdef _WIN32
        const auto sdkDirectories = directories.size();
#else
        (void)spirv;
#endif
        const auto path = Environment("PATH");
        for (std::size_t begin = 0; begin <= path.size();)
        {
            const auto end = path.find(separator, begin);
            const auto item = path.substr(begin, end == std::string::npos ? end : end - begin);
            if (!item.empty() && PathFromUtf8(item).is_absolute())
                directories.push_back(PathFromUtf8(item));
            if (end == std::string::npos)
                break;
            begin = end + 1;
        }
#ifdef _WIN32
        // vcvars prepends a DXIL-only Windows Kits compiler to PATH. For Vulkan SPIR-V,
        // never select the DXIL-only Windows Kits compiler, and prefer a DXC shipped beside
        // glslang while retaining explicit SPARK_DXC_PATH and VULKAN_SDK priority above PATH.
        if (name == "dxc")
        {
            const auto isWindowsKitsDxcDir = [](const fs::path& dir)
            {
                std::string lowered = PathUtf8(dir);
                std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                               [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
                std::replace(lowered.begin(), lowered.end(), '\\', '/');
                return lowered.find("/windows kits/") != std::string::npos;
            };
            if (spirv)
            {
                directories.erase(std::remove_if(directories.begin() + static_cast<std::ptrdiff_t>(sdkDirectories),
                                                 directories.end(), isWindowsKitsDxcDir),
                                  directories.end());
                const auto sdkBin =
                    std::find_if(directories.begin() + static_cast<std::ptrdiff_t>(sdkDirectories), directories.end(),
                                 [&](const fs::path& dir)
                                 { return regular(dir / executable) && regular(dir / "glslangValidator.exe"); });
                if (sdkBin != directories.end())
                {
                    std::rotate(directories.begin() + static_cast<std::ptrdiff_t>(sdkDirectories), sdkBin, sdkBin + 1);
                }
            }
            else
            {
                const auto programs = Environment("ProgramFiles(x86)");
                if (!programs.empty() && PathFromUtf8(programs).is_absolute())
                {
                    const auto kits = PathFromUtf8(programs) / "Windows Kits" / "10" / "bin";
                    std::error_code ec;
                    std::vector<fs::path> versions;
                    for (fs::directory_iterator it(kits, ec), end; !ec && it != end; it.increment(ec))
                    {
                        if (it->is_directory(ec) && !ec)
                        {
                            versions.push_back(it->path() / "x64");
                        }
                    }
                    std::sort(versions.rbegin(), versions.rend());
                    directories.insert(directories.end(), versions.begin(), versions.end());
                }
            }
        }
#endif
        for (const auto& directory : directories)
        {
            std::error_code ec;
            const auto candidate = fs::absolute(directory / executable, ec);
            if (!ec && regular(candidate))
                return candidate;
        }
        return {};
    }

#ifdef _WIN32
    // CommandLineToArgvW rules. Backslashes are escaped only before quotes and the closing quote.
    inline std::wstring QuoteArgument(const std::wstring& argument)
    {
        std::wstring result = L"\"";
        std::size_t backslashes = 0;
        for (const wchar_t ch : argument)
        {
            if (ch == L'\\')
            {
                ++backslashes;
                continue;
            }
            result.append(backslashes * (ch == L'"' ? 2 : 1), L'\\');
            if (ch == L'"')
                result += L'\\';
            result += ch;
            backslashes = 0;
        }
        result.append(backslashes * 2, L'\\');
        result += L'"';
        return result;
    }
#endif

    inline bool Run(const fs::path& executable, const std::vector<std::string>& arguments, std::string& error,
                    const fs::path& workingDirectory = {})
    {
#ifdef _WIN32
        std::wstring command = QuoteArgument(executable.native());
        for (const auto& argument : arguments)
            command += L" " + QuoteArgument(PathFromUtf8(argument).native());
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                            workingDirectory.empty() ? nullptr : workingDirectory.c_str(), &startup, &process))
        {
            error = "Cannot start offline compiler (Windows error " + std::to_string(GetLastError()) + ")";
            return false;
        }
        CloseHandle(process.hThread);
        const DWORD wait = WaitForSingleObject(process.hProcess, 60000);
        DWORD code = 1;
        if (wait != WAIT_OBJECT_0)
        {
            TerminateProcess(process.hProcess, 1);
            WaitForSingleObject(process.hProcess, INFINITE);
            error = "Offline compiler exceeded 60 second timeout";
        }
        else
            GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hProcess);
        if (wait == WAIT_OBJECT_0 && code == 0)
            return true;
#else
        std::vector<std::string> owned{executable.string()};
        owned.insert(owned.end(), arguments.begin(), arguments.end());
        std::vector<char*> argv;
        for (auto& value : owned)
            argv.push_back(value.data());
        argv.push_back(nullptr);
        const pid_t child = fork();
        if (child == 0)
        {
            if (!workingDirectory.empty() && ::chdir(workingDirectory.c_str()) != 0)
                _exit(126);
            execv(executable.c_str(), argv.data());
            _exit(127);
        }
        if (child < 0)
        {
            error = "Cannot fork offline compiler";
            return false;
        }
        int status = 0;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        for (;;)
        {
            const auto waited = waitpid(child, &status, WNOHANG);
            if (waited == child)
            {
                if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
                    return true;
                break;
            }
            if (waited < 0 && errno != EINTR)
                break;
            if (std::chrono::steady_clock::now() >= deadline)
            {
                kill(child, SIGKILL);
                while (waitpid(child, &status, 0) < 0 && errno == EINTR)
                {
                }
                error = "Offline compiler exceeded 60 second timeout";
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
#endif
        if (error.empty())
            error = "Offline compiler returned a failing exit status: " + PathUtf8(executable);
        return false;
    }

    inline std::string StageToken(const std::string& stage, bool glsl)
    {
        if (stage == "vertex" || stage == "vert" || stage == "vs")
            return glsl ? "vert" : "vs";
        if (stage == "pixel" || stage == "frag" || stage == "ps")
            return glsl ? "frag" : "ps";
        if (stage == "geometry" || stage == "geom" || stage == "gs")
            return glsl ? "geom" : "gs";
        if (stage == "hull" || stage == "tesc" || stage == "hs")
            return glsl ? "tesc" : "hs";
        if (stage == "domain" || stage == "tese" || stage == "ds")
            return glsl ? "tese" : "ds";
        if (stage == "compute" || stage == "comp" || stage == "cs")
            return glsl ? "comp" : "cs";
        if (stage == "raygen" || stage == "raygeneration" || stage == "rgen")
            return glsl ? "rgen" : "lib";
        if (stage == "closesthit" || stage == "rchit")
            return glsl ? "rchit" : "lib";
        if (stage == "miss" || stage == "rmiss")
            return glsl ? "rmiss" : "lib";
        if (stage == "anyhit" || stage == "rahit")
            return glsl ? "rahit" : "lib";
        if (stage == "intersection" || stage == "rint")
            return glsl ? "rint" : "lib";
        if (stage == "callable" || stage == "rcall")
            return glsl ? "rcall" : "lib";
        return {};
    }

    inline bool IsGLSL(const std::string& filename)
    {
        auto extension = PathUtf8(PathFromUtf8(filename).extension());
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        return extension == ".glsl" || extension == ".vert" || extension == ".frag" || extension == ".comp" ||
               extension == ".geom" || extension == ".tesc" || extension == ".tese" || extension == ".rgen" ||
               extension == ".rmiss" || extension == ".rchit" || extension == ".rahit" || extension == ".rint" ||
               extension == ".rcall";
    }

    inline bool Compile(const Options& options, std::vector<std::uint8_t>& output, std::string& error)
    {
        output.clear();
        error.clear();
        const bool spirv = options.backend == "vulkan";
        const bool glsl = IsGLSL(options.filename);
        const auto stage = StageToken(options.stage, glsl);
        if (stage.empty() || options.entryPoint.empty() ||
            (!spirv && options.backend != "d3d11" && options.backend != "d3d12"))
        {
            error = "Unsupported shader stage/backend or empty entry point";
            return false;
        }
        if (options.sourceFile.empty() && (options.source.empty() || options.source.size() > 64u * 1024 * 1024))
        {
            error = "Shader input is empty or exceeds 64 MiB";
            return false;
        }
        const auto profile = options.profile.empty()
                                 ? StageToken(options.stage, false) + (stage == "lib" ? "_6_3" : "_6_0")
                                 : options.profile;
        const auto prefix = StageToken(options.stage, false) + "_";
        if (!options.profile.empty() &&
            (glsl || profile.size() != prefix.size() + 3 || !profile.starts_with(prefix) ||
             (profile[prefix.size()] != '5' && profile[prefix.size()] != '6') || profile[prefix.size() + 1] != '_' ||
             profile.back() < '0' || profile.back() > '9'))
        {
            error = "Shader profile must match the HLSL stage and shader model";
            return false;
        }
        if (options.backend == "d3d11" && !options.profile.empty() && profile.find("_5_") == std::string::npos)
        {
            error = "D3D11 requires an explicit Shader Model 5 profile";
            return false;
        }
        if (!options.sourceFile.empty())
        {
            std::error_code inputError;
            const auto size = fs::file_size(options.sourceFile, inputError);
            if (inputError || size == 0 || size > 64 * 1024 * 1024)
            {
                error = "Shader input is missing, empty or exceeds 64 MiB";
                return false;
            }
        }
#ifndef _WIN32
        if (options.backend == "d3d11" || profile.find("_5_") != std::string::npos)
        {
            error = "Shader Model 5 bytecode requires D3DCompile on Windows";
            return false;
        }
#endif
#ifdef _WIN32
        const bool legacy = options.backend == "d3d11" || profile.find("_5_") != std::string::npos;
        if (legacy && !spirv && !glsl)
        {
            HMODULE library = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!library)
            {
                error = "D3DCompile is unavailable";
                return false;
            }
            const auto compile = reinterpret_cast<pD3DCompile>(GetProcAddress(library, "D3DCompile"));
            std::vector<std::uint8_t> source = options.source;
            if (!options.sourceFile.empty())
            {
                std::ifstream stream(options.sourceFile, std::ios::binary);
                source.assign(std::istreambuf_iterator<char>(stream), {});
            }
            std::vector<std::string> names, values;
            names.reserve(options.defines.size());
            values.reserve(options.defines.size());
            for (const auto& define : options.defines)
            {
                const auto equal = define.find('=');
                names.push_back(define.substr(0, equal));
                values.push_back(equal == std::string::npos ? "1" : define.substr(equal + 1));
            }
            std::vector<D3D_SHADER_MACRO> macros;
            for (std::size_t i = 0; i < names.size(); ++i)
                macros.push_back({names[i].c_str(), values[i].c_str()});
            macros.push_back({nullptr, nullptr});
            ID3DBlob* code = nullptr;
            ID3DBlob* diagnostics = nullptr;
            struct IncludeResolver final : ID3DInclude
            {
                const Options& options;
                std::map<const void*, std::pair<std::vector<std::uint8_t>, fs::path>> opened;
                explicit IncludeResolver(const Options& value) : options(value) {}
                HRESULT __stdcall Open(D3D_INCLUDE_TYPE kind, LPCSTR name, LPCVOID parent, LPCVOID* data,
                                       UINT* size) override
                {
                    try
                    {
                        std::vector<fs::path> roots;
                        const auto ancestor = opened.find(parent);
                        if (kind == D3D_INCLUDE_LOCAL)
                            roots.push_back(ancestor == opened.end() ? options.sourceFile.parent_path()
                                                                     : ancestor->second.second.parent_path());
                        for (const auto& path : options.includePaths)
                            roots.push_back(PathFromUtf8(path));
                        for (const auto& root : roots)
                        {
                            const auto path = root / PathFromUtf8(name);
                            std::error_code ec;
                            const auto length = fs::file_size(path, ec);
                            if (ec || length > 64 * 1024 * 1024)
                                continue;
                            std::ifstream stream(path, std::ios::binary);
                            std::vector<std::uint8_t> contents(
                                static_cast<std::size_t>(std::max<std::uintmax_t>(length, 1)));
                            stream.read(reinterpret_cast<char*>(contents.data()), static_cast<std::streamsize>(length));
                            if (!stream)
                                continue;
                            const void* pointer = contents.data();
                            opened.emplace(pointer, std::make_pair(std::move(contents), path));
                            *data = pointer;
                            *size = static_cast<UINT>(length);
                            return S_OK;
                        }
                    }
                    catch (const std::exception&)
                    {
                    }
                    return E_FAIL;
                }
                HRESULT __stdcall Close(LPCVOID data) override { return opened.erase(data) == 1 ? S_OK : E_FAIL; }
            } includes(options);
            const auto target = options.profile.empty() ? StageToken(options.stage, false) + "_5_0" : profile;
            const UINT flags = (options.optimization ? D3DCOMPILE_OPTIMIZATION_LEVEL3 : D3DCOMPILE_SKIP_OPTIMIZATION) |
                               (options.debugInfo ? D3DCOMPILE_DEBUG : 0);
            const HRESULT result =
                compile ? compile(source.data(), source.size(), options.filename.c_str(), macros.data(),
                                  options.sourceFile.empty() ? nullptr : &includes, options.entryPoint.c_str(),
                                  target.c_str(), flags, 0, &code, &diagnostics)
                        : E_FAIL;
            if (FAILED(result) && diagnostics)
                error.assign(static_cast<const char*>(diagnostics->GetBufferPointer()), diagnostics->GetBufferSize());
            if (diagnostics)
                diagnostics->Release();
            if (SUCCEEDED(result) && code)
            {
                const auto* data = static_cast<const std::uint8_t*>(code->GetBufferPointer());
                output.assign(data, data + code->GetBufferSize());
            }
            if (code)
                code->Release();
            FreeLibrary(library);
            if (ValidateBytecode(output, false))
                return true;
            output.clear();
            if (error.empty())
                error = "D3DCompile did not produce valid DXBC";
            return false;
        }
#endif
        if (glsl && !spirv)
        {
            error = "GLSL offline bytecode requires the Vulkan backend";
            return false;
        }
        const auto executable =
            FindCompiler(glsl ? "glslangValidator" : "dxc", glsl ? "SPARK_GLSLANG_PATH" : "SPARK_DXC_PATH", spirv);
        if (executable.empty())
        {
            error = glsl ? "glslangValidator is unavailable" : "DXC is unavailable";
            return false;
        }
        std::error_code ec;
        const auto temporaryRoot = fs::temp_directory_path(ec);
        if (ec)
        {
            error = "Cannot locate temporary directory";
            return false;
        }
        static std::atomic<std::uint64_t> serial{0};
        fs::path directory;
        for (unsigned attempt = 0; attempt < 32; ++attempt)
        {
            directory = temporaryRoot / ("spark-offline-" +
                                         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                                         "-" + std::to_string(serial++));
            if (fs::create_directory(directory, ec))
                break;
            directory.clear();
        }
        if (directory.empty())
        {
            error = "Cannot reserve compiler temporary directory";
            return false;
        }
        struct Cleanup
        {
            fs::path directory;
            ~Cleanup()
            {
                std::error_code ignored;
                fs::remove_all(directory, ignored);
            }
        } cleanup{directory};
        // Some Windows glslang builds still open argv filenames through the ANSI code page.
        // Use a private working directory and ASCII leaf names for both input and output.
        // Byte-source compilation also gets a stable __FILE__ independent of the temp root.
        const bool stageInput = options.sourceFile.empty()
#ifdef _WIN32
                                || glsl
#endif
            ;
        const auto workingDirectory = stageInput ? directory : fs::path{};
        auto source = options.sourceFile;
        if (stageInput)
        {
            source = glsl ? "source.glsl" : "source.hlsl";
            std::ofstream stream(directory / source, std::ios::binary | std::ios::noreplace);
            if (!options.sourceFile.empty())
            {
                std::ifstream input(options.sourceFile, std::ios::binary | std::ios::ate);
                const auto length = input.tellg();
                if (!input || length <= 0 || length > 64 * 1024 * 1024)
                {
                    error = "Invalid GLSL file size";
                    return false;
                }
                std::vector<char> bytes(static_cast<size_t>(length));
                if (!input.seekg(0).read(bytes.data(), static_cast<std::streamsize>(bytes.size())))
                {
                    error = "Failed to read GLSL input";
                    return false;
                }
                stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            }
            else
            {
                stream.write(reinterpret_cast<const char*>(options.source.data()),
                             static_cast<std::streamsize>(options.source.size()));
            }
            stream.close();
            if (!stream)
            {
                error = "Cannot write compiler input";
                return false;
            }
        }
        const auto destination = directory / "shader.bin";
        const std::string outputArgument = stageInput ? "shader.bin" : PathUtf8(destination);
        std::vector<std::string> arguments;
        if (glsl)
            arguments = {"-V", "--target-env",     "vulkan1.2", "-S",          stage,
                         "-e", options.entryPoint, "-o",        outputArgument};
        else
        {
            arguments = {"-T", profile, "-Fo", outputArgument};
            if (StageToken(options.stage, false) != "lib")
                arguments.insert(arguments.end(), {"-E", options.entryPoint});
            if (spirv)
                arguments.insert(arguments.end(), {"-spirv", "-fspv-target-env=vulkan1.2"});
            arguments.push_back(options.optimization ? "-O3" : "-Od");
            if (options.debugInfo)
                arguments.push_back("-Zi");
        }
        for (const auto& define : options.defines)
            arguments.push_back("-D" + define);
        auto addInclude = [&](const fs::path& path)
        {
            const auto absolute = fs::absolute(path, ec);
            if (ec)
            {
                error = "Failed to resolve shader include directory";
                return false;
            }
            arguments.push_back("-I" + PathUtf8(absolute));
            return true;
        };
        if (stageInput && !options.sourceFile.empty() && !addInclude(options.sourceFile.parent_path()))
            return false;
        for (const auto& include : options.includePaths)
            if (!addInclude(PathFromUtf8(include)))
                return false;
        arguments.push_back(PathUtf8(source));
        if (!Run(executable, arguments, error, workingDirectory))
            return false;
        const auto size = fs::file_size(destination, ec);
        if (ec || size > 256 * 1024 * 1024 || size == 0)
        {
            error = "Compiler output is missing, empty or exceeds 256 MiB";
            return false;
        }
        std::ifstream stream(destination, std::ios::binary);
        output.resize(static_cast<std::size_t>(size));
        stream.read(reinterpret_cast<char*>(output.data()), static_cast<std::streamsize>(size));
        if (!stream || !ValidateBytecode(output, spirv))
        {
            output.clear();
            error = "Compiler output has invalid SPIR-V or DXBC/DXIL magic/length";
            return false;
        }
        return true;
    }
} // namespace SparkShaderCompiler::Offline
