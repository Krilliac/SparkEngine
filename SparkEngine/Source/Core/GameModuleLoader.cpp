/**
 * @file GameModuleLoader.cpp
 * @brief Platform-specific implementation of hardened dynamic game module loading
 */

#include "GameModuleLoader.h"
#include "Core/ModuleSidecar.h"
#include "Spark/ModuleABI.h"
#include "Utils/FileUtils.h"
#include "Utils/SparkConsole.h"
#include "Utils/Validate.h"

#include <cctype>
#include <filesystem>
#include <format>
#include <string_view>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace
{
    namespace fs = std::filesystem;

    bool IsUncOrDevicePath(std::string_view raw)
    {
        if (raw.size() >= 2 && ((raw[0] == '\\' && raw[1] == '\\') || (raw[0] == '/' && raw[1] == '/')))
        {
            return true;
        }
        return false;
    }

    bool IsDriveRelativeWindowsPath(std::string_view raw)
    {
        if (raw.size() >= 2 && std::isalpha(static_cast<unsigned char>(raw[0])) && raw[1] == ':')
        {
            return raw.size() == 2 || (raw[2] != '\\' && raw[2] != '/');
        }
        return false;
    }

    bool HasBareFilenameOnly(std::string_view raw)
    {
        return raw.find('/') == std::string_view::npos && raw.find('\\') == std::string_view::npos;
    }

    bool ContainsParentTraversal(std::string_view raw, const fs::path& parsed)
    {
        if (raw.find("..") != std::string_view::npos)
        {
            return true;
        }
        for (const auto& part : parsed)
        {
            if (part == "..")
            {
                return true;
            }
        }
        return false;
    }

    bool IsStrictlyInsideDirectory(const fs::path& canonicalFile, const fs::path& canonicalDir)
    {
        std::error_code ec;
        fs::path current = canonicalFile.parent_path();
        while (!current.empty())
        {
            if (fs::equivalent(current, canonicalDir, ec) && !ec)
            {
                return true;
            }
            ec.clear();
            const fs::path parent = current.parent_path();
            if (parent == current)
            {
                break;
            }
            current = parent;
        }
        return false;
    }

#ifdef _WIN32
    class ScopedPinnedFile
    {
      public:
        ~ScopedPinnedFile() { Close(); }
        ScopedPinnedFile() = default;
        ScopedPinnedFile(const ScopedPinnedFile&) = delete;
        ScopedPinnedFile& operator=(const ScopedPinnedFile&) = delete;

        bool Open(const fs::path& path, std::string& error)
        {
            m_handle = ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                     FILE_ATTRIBUTE_NORMAL, nullptr);
            if (m_handle == INVALID_HANDLE_VALUE)
            {
                error = "failed to pin module file (error " + std::to_string(::GetLastError()) + ")";
                return false;
            }
            BY_HANDLE_FILE_INFORMATION info{};
            if (!::GetFileInformationByHandle(m_handle, &info))
            {
                error = "failed to inspect pinned module file (error " + std::to_string(::GetLastError()) + ")";
                Close();
                return false;
            }
            if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
            {
                error = "module binary must not be a reparse point";
                Close();
                return false;
            }
            return true;
        }

        void Close()
        {
            if (m_handle != INVALID_HANDLE_VALUE)
            {
                ::CloseHandle(m_handle);
                m_handle = INVALID_HANDLE_VALUE;
            }
        }

      private:
        HANDLE m_handle = INVALID_HANDLE_VALUE;
    };
#endif

} // namespace

GameModuleLoader::~GameModuleLoader()
{
    Unload();
}

bool GameModuleLoader::AttachInProcessModule(IGameModule* module, DestroyGameModuleFn destroyFn, std::string modulePath)
{
    if (!module || !destroyFn)
    {
        m_lastError = "AttachInProcessModule requires non-null module and destroy function";
        return false;
    }
    if (m_libraryHandle || m_module)
    {
        m_lastError = "Game module already loaded. Unload first.";
        return false;
    }

    m_lastError.clear();
    m_module = module;
    m_destroyFn = destroyFn;
    m_createFn = nullptr;
    m_libraryHandle = nullptr;
    m_isShutDown = false;
    m_modulePath = std::move(modulePath);
    return true;
}

bool GameModuleLoader::Load(const std::string& path)
{
    SPARK_TRACE_ENTER(Spark::LogCategory::Core);
    m_lastError.clear();

    const auto failLoad = [this](std::string message) -> bool
    {
        m_lastError = std::move(message);
        Spark::SimpleConsole::GetInstance().LogError(m_lastError);
        return false;
    };

    if (path.empty())
    {
        return failLoad("Game module path must not be empty");
    }
    if (path.find('\0') != std::string::npos)
    {
        return failLoad("Game module path rejected — contains embedded NUL byte");
    }

    SPARK_LOG_INFO(Spark::LogCategory::Core, "Loading game module: %s", path.c_str());

    if (m_libraryHandle || m_module)
    {
        Spark::SimpleConsole::GetInstance().LogWarning("Game module already loaded. Unload first.");
        m_lastError = "Game module already loaded. Unload first.";
        return false;
    }

    // Security: reject UNC/device paths, drive-relative paths, bare search-order filenames, and '..' traversal.
    if (IsUncOrDevicePath(path))
    {
        return failLoad("Game module path rejected — UNC or device path is not permitted: " + path);
    }
    if (IsDriveRelativeWindowsPath(path))
    {
        return failLoad("Game module path rejected — drive-relative path is not permitted: " + path);
    }
    if (HasBareFilenameOnly(path))
    {
        return failLoad("Game module path rejected — bare search-order filename is not permitted: " + path);
    }

    const fs::path inputPath = Spark::FileUtils::PathFromUtf8(path);
    if (inputPath.empty())
    {
        return failLoad("Game module path could not be decoded: " + path);
    }
    if (ContainsParentTraversal(path, inputPath))
    {
        return failLoad("Game module path rejected — contains '..' traversal: " + path);
    }

    std::error_code ec;
    const fs::path absoluteInput = fs::absolute(inputPath, ec);
    if (ec)
    {
        return failLoad(std::format("Failed to resolve module path '{}': {}", path, ec.message()));
    }

    // Resolve confinement directory (explicitly configured root, or the module's stated parent directory).
    const fs::path confinementBase = m_allowedDirectory.empty() ? absoluteInput.parent_path() : m_allowedDirectory;
    const fs::path canonicalAllowedDir = fs::canonical(confinementBase, ec);
    if (ec || !fs::is_directory(canonicalAllowedDir, ec))
    {
        return failLoad(std::format("Allowed module directory is invalid for '{}': {}", path, ec.message()));
    }

    // Inspect symlink/reparse status before canonicalization, then verify canonical target stays inside allowed dir.
    const fs::file_status symStatus = fs::symlink_status(absoluteInput, ec);
    if (ec || !fs::exists(symStatus))
    {
        return failLoad(std::format("Game module file not found: '{}'", path));
    }

    const fs::path canonicalTarget = fs::canonical(absoluteInput, ec);
    if (ec || !fs::is_regular_file(canonicalTarget, ec))
    {
        return failLoad(std::format("Game module path is not a regular file: '{}'", path));
    }

    if (!IsStrictlyInsideDirectory(canonicalTarget, canonicalAllowedDir))
    {
        return failLoad("Game module path rejected — resolved path escapes allowed module directory: " + path);
    }

    if (fs::is_symlink(symStatus))
    {
        return failLoad("Game module path rejected — symlinks/reparse points are not permitted: " + path);
    }

#ifdef _WIN32
    const DWORD attrs = ::GetFileAttributesW(canonicalTarget.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
    {
        return failLoad("Game module path rejected — reparse point or inaccessible file: " + path);
    }

    ScopedPinnedFile pinnedFile;
    std::string pinError;
    if (!pinnedFile.Open(canonicalTarget, pinError))
        return failLoad(std::format("Game module '{}' rejected before OS load: {}", path, pinError));
#endif

    // Verify .sparkabi sidecar before invoking the OS loader (never execute DllMain/constructors on invalid binaries).
    const fs::path sidecarPath = Spark::ModuleSidecar::SidecarPath(canonicalTarget);
    const bool sidecarPresent = fs::exists(sidecarPath, ec);
    ec.clear();
    if (sidecarPresent || m_requireAbiVerification)
    {
        std::string sidecarError;
        if (!Spark::ModuleSidecar::ValidateModuleSidecar(canonicalTarget, sidecarError))
        {
            return failLoad(std::format("Game module '{}' rejected by ABI sidecar gate: {}", path, sidecarError));
        }
    }

    const std::string canonicalUtf8 = Spark::FileUtils::TryPathToUtf8(canonicalTarget).value_or(path);
    m_modulePath = canonicalUtf8;

    // Load the shared library with restricted search order on Windows (UTF-16 LoadLibraryExW).
#ifdef _WIN32
    m_libraryHandle = ::LoadLibraryExW(canonicalTarget.c_str(), nullptr,
                                       LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    pinnedFile.Close();
    if (!m_libraryHandle)
    {
        const DWORD err = ::GetLastError();
        m_modulePath.clear();
        return failLoad("Failed to load game module '" + canonicalUtf8 + "' (error " + std::to_string(err) + ")");
    }

    auto compatFn = reinterpret_cast<SparkGetModuleCompatibilityFn>(
        ::GetProcAddress(static_cast<HMODULE>(m_libraryHandle), SPARK_MODULE_COMPATIBILITY_EXPORT_NAME));
    m_createFn = reinterpret_cast<CreateGameModuleFn>(
        ::GetProcAddress(static_cast<HMODULE>(m_libraryHandle), "CreateGameModule"));
    m_destroyFn = reinterpret_cast<DestroyGameModuleFn>(
        ::GetProcAddress(static_cast<HMODULE>(m_libraryHandle), "DestroyGameModule"));
#else
    m_libraryHandle = dlopen(canonicalUtf8.c_str(), RTLD_NOW);
    if (!m_libraryHandle)
    {
        const char* err = dlerror();
        m_modulePath.clear();
        return failLoad(std::format("Failed to load game module '{}': {}", canonicalUtf8, err ? err : "unknown error"));
    }

    auto compatFn =
        reinterpret_cast<SparkGetModuleCompatibilityFn>(dlsym(m_libraryHandle, SPARK_MODULE_COMPATIBILITY_EXPORT_NAME));
    m_createFn = reinterpret_cast<CreateGameModuleFn>(dlsym(m_libraryHandle, "CreateGameModule"));
    m_destroyFn = reinterpret_cast<DestroyGameModuleFn>(dlsym(m_libraryHandle, "DestroyGameModule"));
#endif

    // Verify in-image ABI compatibility before invoking CreateGameModule.
    if (compatFn)
    {
        const std::string rejection = DescribeModuleCompatibilityRejection(compatFn());
        if (!rejection.empty())
        {
            Unload();
            return failLoad(std::format("Game module '{}' rejected by ABI descriptor: {}", canonicalUtf8, rejection));
        }
    }
    else if (m_requireAbiVerification)
    {
        Unload();
        return failLoad(std::format("Game module '{}' missing mandatory {} export", canonicalUtf8,
                                    SPARK_MODULE_COMPATIBILITY_EXPORT_NAME));
    }

    if (!m_createFn || !m_destroyFn)
    {
        Unload();
        return failLoad(std::format("Game module '{}' missing required exports (CreateGameModule/DestroyGameModule)",
                                    canonicalUtf8));
    }

    // Create the game module instance
    m_module = m_createFn();
    if (!m_module)
    {
        Unload();
        return failLoad("CreateGameModule() returned null");
    }

    m_isShutDown = false;
    Spark::SimpleConsole::GetInstance().LogSuccess(
        std::format("Loaded game module: {} v{}", m_module->GetGameName(), m_module->GetGameVersion()));

    return true;
}

void GameModuleLoader::Unload()
{
    SPARK_TRACE_ENTER(Spark::LogCategory::Core);
    SPARK_LOG_INFO(Spark::LogCategory::Core, "Unloading game module");

    if (m_module)
    {
        if (!m_isShutDown)
        {
            m_module->Shutdown();
            m_isShutDown = true;
        }
        if (m_destroyFn)
        {
            m_destroyFn(m_module);
        }
    }
    m_module = nullptr;
    m_createFn = nullptr;
    m_destroyFn = nullptr;
    m_isShutDown = false;

    if (m_libraryHandle)
    {
#ifdef _WIN32
        ::FreeLibrary(static_cast<HMODULE>(m_libraryHandle));
#else
        dlclose(m_libraryHandle);
#endif
        m_libraryHandle = nullptr;
    }

    m_modulePath.clear();
}

bool GameModuleLoader::Reload()
{
    SPARK_TRACE_ENTER(Spark::LogCategory::Core);
    m_lastError.clear();

    if (m_modulePath.empty())
    {
        m_lastError = "No module path to reload from";
        Spark::SimpleConsole::GetInstance().LogError(m_lastError);
        return false;
    }

    const std::string savedPath = m_modulePath;

    // Shut down once and destroy existing module (Unload will not double-call Shutdown()).
    if (m_module && !m_isShutDown)
    {
        m_module->Shutdown();
        m_isShutDown = true;
    }
    Unload();

    Spark::SimpleConsole::GetInstance().LogInfo("Reloading game module: " + savedPath);

    return Load(savedPath);
}
