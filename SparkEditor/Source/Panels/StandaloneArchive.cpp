/**
 * @file StandaloneArchive.cpp
 * @brief Publish an offline archive from the standalone export, never the project or editor tree.
 */
#include "StandaloneArchive.h"
#include "Core/StandaloneLayout.h"

#include "Utils/FileUtils.h"
#include "Utils/ScopeGuard.h"
#include "Utils/SaveFileDurability.h"

#ifdef _WIN32
#include "Utils/Process.h"
#include <shlobj.h>
#endif

#if defined(SPARK_MINIZ_AVAILABLE) && SPARK_MINIZ_AVAILABLE
#include <miniz.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

namespace SparkEditor::StandaloneArchive
{
    namespace
    {
        namespace fs = std::filesystem;

        struct Member
        {
            fs::path relative;
            std::uintmax_t size;
            bool directory;
        };

        std::string Utf8(const fs::path& path)
        {
            return Spark::FileUtils::PathToString(path, {});
        }

        bool IsRedirected(const fs::path& path)
        {
#ifdef _WIN32
            // A junction may look like an ordinary directory to std::filesystem.
            const auto attributes = GetFileAttributesW(path.c_str());
            return attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
            return fs::is_symlink(fs::symlink_status(path));
#endif
        }

        std::vector<Member> Inventory(const fs::path& root)
        {
            if (root == root.root_path() || IsRedirected(root) || !fs::is_directory(root))
            {
                throw std::runtime_error("Choose a standalone export directory, not a link or drive root.");
            }

            bool foundPlayer = false;
            bool foundMarker = false;
            bool foundLinuxPlayer = false;
            bool foundLinuxMarker = false;
#ifdef __linux__
            const auto linuxPlayer = Spark::Standalone::RuntimeFile("SparkGame");
            const auto linuxMarker = Spark::Standalone::RuntimeFile("SparkStandalone.json");
#endif
            std::vector<Member> members;
            for (const auto& entry : fs::recursive_directory_iterator(root))
            {
                const auto& path = entry.path();
                const auto name = Utf8(path.filename());
                // Keep member names relative and unambiguous to Windows and Unix extractors.
                if (IsRedirected(path) || Spark::SaveFileDurability::HasUnsafePathComponents(path.filename(), true) ||
                    !Spark::FileUtils::IsValidUtf8(name) || name.find_first_of("\\:*?\"<>|") != std::string::npos)
                {
                    throw std::runtime_error("Linked or non-portable archive entry: " + name);
                }

                const bool directory = entry.is_directory();
                if (!directory && (!entry.is_regular_file() || entry.hard_link_count() != 1))
                {
                    throw std::runtime_error("Expected an independent regular file: " + name);
                }

                const auto relative = path.lexically_relative(root);
                const auto size = directory ? 0 : entry.file_size();
                foundPlayer |= relative == "SparkGame.exe" && size != 0;
#ifndef _WIN32
                foundPlayer |= relative == "SparkGame" && size != 0;
#ifdef __linux__
                foundLinuxPlayer |= relative == linuxPlayer && size != 0;
                foundLinuxMarker |= relative == linuxMarker && size != 0;
#endif
#endif
                foundMarker |= relative == "SparkStandalone.json" && size != 0;
                members.push_back({relative, size, directory});
            }
            if (!(foundPlayer && foundMarker) && !(foundLinuxPlayer && foundLinuxMarker))
            {
                throw std::runtime_error("Export the standalone player and SparkStandalone.json before packaging.");
            }

            std::sort(members.begin(), members.end(),
                      [](const Member& a, const Member& b) { return a.relative < b.relative; });
            return members;
        }

#if defined(SPARK_MINIZ_AVAILABLE) && SPARK_MINIZ_AVAILABLE
        std::string ZipName(const Member& member)
        {
            auto name = Utf8(member.relative);
#ifdef _WIN32
            std::replace(name.begin(), name.end(), '\\', '/');
#endif
            if (member.directory)
            {
                name += '/';
            }
            return name;
        }

        void CheckZip(const fs::path& output, const std::vector<Member>& members)
        {
            // miniz can treat a short source read as EOF. Check the recorded sizes against
            // the inventory before promoting the file, without decompressing a second copy.
            mz_zip_archive reader{};
            if (!mz_zip_reader_init_file(&reader, Utf8(output).c_str(), 0))
            {
                throw std::runtime_error("Cannot reopen the completed ZIP.");
            }
            auto close = Spark::MakeScopeExit([&] { mz_zip_reader_end(&reader); });
            if (mz_zip_reader_get_num_files(&reader) != members.size())
            {
                throw std::runtime_error("Incomplete ZIP inventory.");
            }

#ifndef _WIN32
            std::streamoff playerHeader = -1;
            mz_uint playerIndex = 0;
            const auto nativePlayer = Spark::Standalone::RuntimeFile("SparkGame");
#endif
            for (mz_uint i = 0; i < members.size(); ++i)
            {
                mz_zip_archive_file_stat info{};
                const auto expected = ZipName(members[i]);
                const auto length = mz_zip_reader_get_filename(&reader, i, nullptr, 0);
                std::string name(length, '\0');
                if (!mz_zip_reader_file_stat(&reader, i, &info) || info.m_uncomp_size != members[i].size ||
                    length != expected.size() + 1 ||
                    mz_zip_reader_get_filename(&reader, i, name.data(), length) != length || name.c_str() != expected)
                {
                    throw std::runtime_error("Incomplete ZIP entry: " + Utf8(members[i].relative));
                }
#ifndef _WIN32
                if (members[i].relative == "SparkGame" || members[i].relative == nativePlayer)
                {
                    playerIndex = i;
                    playerHeader = static_cast<std::streamoff>(reader.m_central_directory_file_ofs) +
                                   static_cast<std::streamoff>(info.m_central_dir_ofs);
                }
#endif
            }

#ifndef _WIN32
            // miniz has no mode parameter. ZIP APPNOTE 4.3.12 stores the host ID at
            // byte 5 and the Unix mode in the high word of external attributes (40).
            if (playerHeader < 0)
            {
                return; // A Windows game can also be archived on Unix.
            }
            close.Dismiss();
            if (!mz_zip_reader_end(&reader))
            {
                throw std::runtime_error("Cannot close the ZIP inventory.");
            }
            std::fstream zip(output, std::ios::in | std::ios::out | std::ios::binary);
            zip.seekp(playerHeader + 5).put('\x03');
            zip.seekp(playerHeader + 40).write("\xed\x81", 2); // regular file, 0755
            zip.close();
            if (!zip)
            {
                throw std::runtime_error("Cannot preserve the player's executable mode.");
            }

            mz_zip_archive checked{};
            if (!mz_zip_reader_init_file(&checked, Utf8(output).c_str(), 0))
            {
                throw std::runtime_error("Cannot inspect the saved ZIP executable mode.");
            }
            auto closeChecked = Spark::MakeScopeExit([&] { mz_zip_reader_end(&checked); });
            mz_zip_archive_file_stat executable{};
            if (!mz_zip_reader_file_stat(&checked, playerIndex, &executable) ||
                (executable.m_version_made_by >> 8) != 3 || (executable.m_external_attr >> 16) != 0100755)
            {
                throw std::runtime_error("ZIP player must be a regular Unix executable with mode 0755.");
            }
#endif
        }

        void WriteZip(const fs::path& root, const std::vector<Member>& members, const fs::path& output)
        {
            mz_zip_archive writer{};
            if (!mz_zip_writer_init_file(&writer, Utf8(output).c_str(), 0))
            {
                throw std::runtime_error("Cannot create a temporary ZIP.");
            }
            auto close = Spark::MakeScopeExit([&] { mz_zip_writer_end(&writer); });
            for (const auto& member : members)
            {
                const auto name = ZipName(member);
                const bool added = member.directory ? mz_zip_writer_add_mem(&writer, name.c_str(), nullptr, 0, 0)
                                                    : mz_zip_writer_add_file(&writer, name.c_str(),
                                                                             Utf8(root / member.relative).c_str(),
                                                                             nullptr, 0, MZ_BEST_SPEED);
                if (!added)
                {
                    throw std::runtime_error("Cannot add ZIP entry: " + name);
                }
            }
            if (!mz_zip_writer_finalize_archive(&writer))
            {
                throw std::runtime_error("Cannot finalize the ZIP. Check available disk space.");
            }
            close.Dismiss();
            if (!mz_zip_writer_end(&writer))
            {
                throw std::runtime_error("Cannot close the ZIP.");
            }
            CheckZip(output, members);
        }
#endif

#ifdef _WIN32
        fs::path FindCompiler()
        {
            // No PATH, environment variable, current directory or project lookup.
            for (const auto& folder : {FOLDERID_ProgramFilesX86, FOLDERID_ProgramFiles})
            {
                PWSTR location = nullptr;
                const auto status = SHGetKnownFolderPath(folder, KF_FLAG_DEFAULT, nullptr, &location);
                auto release = Spark::MakeScopeExit([&] { CoTaskMemFree(location); });
                if (FAILED(status) || !location)
                    continue;
                const auto dir = fs::path(location) / L"NSIS";
                const auto compiler = dir / L"makensis.exe";
                if (compiler.is_absolute() && !IsRedirected(dir) && !IsRedirected(compiler) &&
                    fs::is_regular_file(compiler))
                    return compiler;
            }
            throw std::runtime_error(
                "NSIS was not found in Program Files. Use ZIP or install NSIS to its default location.");
        }

        std::string ScriptPath(const fs::path& path)
        {
            // No script interpolation, preprocessor references, wildcard expansion
            // or line continuations. Every accepted value is a quoted literal.
            const auto text = Utf8(path);
            if (text.empty() || text.find_first_of("$\"*?") != std::string::npos ||
                std::any_of(text.begin(), text.end(), [](unsigned char c) { return c < 32; }))
                throw std::runtime_error("Unsupported installer path. Remove '$' or use ZIP: " + text);
            return text;
        }

        void WriteScript(const fs::path& root, const std::vector<Member>& members, const fs::path& script)
        {
            const auto name = ScriptPath(root.filename());
            std::ofstream stream(script, std::ios::binary);
            stream << "\xef\xbb\xbfUnicode true\n"
                      "RequestExecutionLevel user\n"
                      "Name \""
                   << name
                   << "\"\n"
                      "InstallDir \"$LOCALAPPDATA\\Programs\\"
                   << name
                   << "\"\n"
                      "OutFile \"package.exe\"\n"
                      "Page directory\n"
                      "Page instfiles\n"
                      "AllowSkipFiles off\n"
                      "Section\n"
                      "SetOverwrite off\n"
                      "IfFileExists \"$INSTDIR\\*.*\" occupied\n"
                      "ClearErrors\n"
                      "SetOutPath \"$INSTDIR\"\n"
                      "IfErrors failed\n";

            // makensis changes to the script's directory. Relative paths keep
            // unrelated ancestors (and their names) out of the generated source.
            fs::path current;
            for (const auto& member : members)
            {
                const auto& relative = member.relative;
                const auto parent = member.directory ? relative : relative.parent_path();
                if (parent != current)
                {
                    stream << "SetOutPath \"$INSTDIR";
                    if (!parent.empty())
                        stream << '\\' << ScriptPath(parent);
                    stream << "\"\nIfErrors failed\n";
                    current = parent;
                }
                if (!member.directory)
                {
                    if (member.size > 0x7fffffff)
                        throw std::runtime_error("NSIS requires individual files smaller than 2 GiB. Use ZIP.");
                    stream << "File \"..\\" << name << '\\' << ScriptPath(relative) << "\"\nIfErrors failed\n";
                }
            }
            stream << "Goto done\n"
                      "occupied:\n"
                      "SetErrorLevel 1\n"
                      "Abort \"Choose a new destination folder. Existing installations will not be overwritten.\"\n"
                      "failed:\n"
                      "SetErrorLevel 1\n"
                      "Abort \"Could not write the game files.\"\n"
                      "done:\n"
                      "SectionEnd\n";
            stream.close();
            if (!stream)
                throw std::runtime_error("Could not write the NSIS script.");
        }

        void WriteInstaller(const fs::path& root, const std::vector<Member>& members, const fs::path& script)
        {
            const auto compiler = FindCompiler();
            WriteScript(root, members, script);
            auto process = Spark::Process::Builder(Utf8(compiler))
                               .WorkingDirectory(Utf8(compiler.parent_path()))
                               .Arg("/NOCONFIG")
                               .Arg("/V1")
                               .Arg(Utf8(script))
                               .NoWindow()
                               .Launch();
            if (!process)
                throw std::runtime_error("Could not launch NSIS: " + process.error());
            if (!process->WaitForExit(std::chrono::minutes(10)))
                throw std::runtime_error("NSIS timed out after 10 minutes. Use ZIP for large exports.");
            const int status = process->GetExitCode().value_or(-1);
            if (status != 0)
                throw std::runtime_error("NSIS failed with exit code " + std::to_string(status) + ". Try ZIP.");
        }
#endif
    } // namespace

    bool Create(const fs::path& directory, bool installer, fs::path& artifact, std::string& error)
    {
        artifact.clear();
        error.clear();
        try
        {
            if (Spark::SaveFileDurability::HasUnsafePathComponents(directory, true) ||
                Utf8(directory.relative_path()).find(':') != std::string::npos ||
                Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(directory))
            {
                throw std::runtime_error("Choose an exported game directory without traversal or links.");
            }
            auto root = fs::absolute(directory).lexically_normal();
            if (root != root.root_path() && !root.has_filename())
            {
                root = root.parent_path();
            }

            auto destination = root;
            destination += installer ? "-Setup.exe" : ".zip";
            if (fs::exists(fs::symlink_status(destination)))
            {
                throw std::runtime_error("An artifact already exists: " + Utf8(destination));
            }
            const auto members = Inventory(root);
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            const auto staging = root.parent_path() / (".spark-archive-" + std::to_string(stamp));
            const auto package = staging / (installer ? "package.exe" : "package.zip");
            const auto script = staging / "package.nsi";
            if (!fs::create_directory(staging))
            {
                throw std::runtime_error("Cannot reserve a new archive staging directory.");
            }
            auto cleanup = Spark::MakeScopeExit(
                [&]
                {
                    std::error_code ignored;
                    fs::remove(package, ignored);
                    fs::remove(script, ignored);
                    fs::remove(staging, ignored);
                });

            if (installer)
            {
#ifdef _WIN32
                WriteInstaller(root, members, script);
#else
                throw std::runtime_error("Windows installers require Windows and NSIS.");
#endif
            }
            else
            {
#if defined(SPARK_MINIZ_AVAILABLE) && SPARK_MINIZ_AVAILABLE
                WriteZip(root, members, package);
#else
                throw std::runtime_error("ZIP export requires an editor built with miniz.");
#endif
            }
            if (IsRedirected(package) || !fs::is_regular_file(package) || fs::file_size(package) == 0)
            {
                throw std::runtime_error("No complete archive was produced.");
            }

            // Recheck absence atomically at publication. POSIX rename would overwrite.
#ifdef _WIN32
            if (!MoveFileW(package.c_str(), destination.c_str()))
            {
                const auto code = static_cast<int>(GetLastError());
                throw std::system_error(code, std::system_category(), "Cannot publish archive");
            }
#else
            fs::create_hard_link(package, destination);
#endif
            artifact = std::move(destination);
            return true;
        }
        catch (const std::exception& failure)
        {
            error = failure.what();
            return false;
        }
    }
} // namespace SparkEditor::StandaloneArchive
