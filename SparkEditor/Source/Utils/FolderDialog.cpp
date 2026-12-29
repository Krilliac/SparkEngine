/**
 * @file FolderDialog.cpp
 * @brief Cross-platform native folder-picker dialog implementation.
 * @author Spark Engine Team
 * @date 2025
 */

#include "FolderDialog.h"

#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#else
#include <cstdlib>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace SparkEditor::Utils
{
#ifndef _WIN32
    namespace
    {
        bool RunFolderPicker(const std::string& executable, const std::vector<std::string>& arguments,
                             std::string& result)
        {
            int pipefd[2];
            if (pipe(pipefd) != 0)
                return false;

            pid_t pid = fork();
            if (pid == -1)
            {
                close(pipefd[0]);
                close(pipefd[1]);
                return false;
            }

            if (pid == 0)
            {
                close(pipefd[0]);
                dup2(pipefd[1], STDOUT_FILENO);
                close(pipefd[1]);

                std::vector<char*> argv;
                argv.reserve(arguments.size() + 2);
                argv.push_back(const_cast<char*>(executable.c_str()));
                for (const auto& argument : arguments)
                    argv.push_back(const_cast<char*>(argument.c_str()));
                argv.push_back(nullptr);

                execvp(executable.c_str(), argv.data());
                _exit(127);
            }

            close(pipefd[1]);
            result.clear();
            char buf[1024];
            while (true)
            {
                ssize_t n = read(pipefd[0], buf, sizeof(buf) - 1);
                if (n <= 0)
                    break;
                buf[n] = '\0';
                result += buf;
            }
            close(pipefd[0]);

            int status = 0;
            waitpid(pid, &status, 0);
            return WIFEXITED(status) && WEXITSTATUS(status) == 0;
        }
    } // namespace
#endif

    bool BrowseForFolder(std::string& outPath, const char* title)
    {
#ifdef _WIN32
        const auto wideTitle = std::filesystem::u8path(title ? title : "Select Folder").wstring();
        BROWSEINFOW bi = {};
        bi.lpszTitle = wideTitle.c_str();
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;

        LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
        if (pidl)
        {
            wchar_t path[MAX_PATH]{};
            const bool valid = SHGetPathFromIDListW(pidl, path) != FALSE;
            CoTaskMemFree(pidl);
            if (valid)
            {
                // Reject malformed UTF-16 instead of silently substituting a different folder name.
                const int bytes =
                    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, nullptr, 0, nullptr, nullptr);
                if (bytes <= 1)
                    return false;
                std::string utf8(static_cast<size_t>(bytes), '\0');
                if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, utf8.data(), bytes, nullptr,
                                        nullptr) != bytes)
                    return false;
                utf8.pop_back();
                outPath.swap(utf8);
                return true;
            }
        }
        return false;
#else
        std::string result;
        std::vector<std::string> zenityArgs = {"--file-selection", "--directory", "--title",
                                               title ? title : "Select Folder"};
        bool ok = RunFolderPicker("zenity", zenityArgs, result);
        if (!ok || result.empty())
        {
            const char* home = std::getenv("HOME");
            ok = RunFolderPicker("kdialog", {"--getexistingdirectory", home ? home : "."}, result);
        }

        while (!result.empty() && (result.back() == '\n' || result.back() == '\r'))
        {
            result.pop_back();
        }
        if (ok && !result.empty() && std::filesystem::is_directory(result))
        {
            outPath = result;
            return true;
        }
        return false;
#endif
    }
} // namespace SparkEditor::Utils
