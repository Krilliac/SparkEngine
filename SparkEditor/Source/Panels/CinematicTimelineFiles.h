/**
 * @file CinematicTimelineFiles.h
 * @brief Versioned UTF-8 camera tracks and project-relative WAV cue references.
 *
 * Blocking, editor-thread I/O only. Writers publish a new take, never replace
 * a take. Reads validate a temporary timeline before changing the caller's data.
 */
#pragma once

#include "CinematicTimeline.h"
#include "Utils/FileUtils.h"
#include "Utils/SaveFileDurability.h"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <string_view>
#include <utility>

namespace SparkEditor::CinematicFiles
{
    namespace fs = std::filesystem;
    namespace Safety = Spark::SaveFileDurability;

    inline constexpr std::size_t MaxKeys = 8192;
    inline constexpr std::size_t MaxCues = 512;
    inline constexpr std::size_t MaxBytes = 2ULL * 1024 * 1024;

    inline bool ValidText(std::string_view text, std::size_t maxBytes)
    {
        return text.size() <= maxBytes && text.find_first_not_of(' ') != std::string_view::npos &&
               Spark::FileUtils::IsValidUtf8(text) && !Safety::HasControlOrNullChars(text);
    }

    // Disallow Windows aliases even when checking a project on a Unix host.
    inline fs::path ConfinedPath(const fs::path& root, std::string_view relative)
    {
        if (!root.is_absolute() || !ValidText(relative, 511) || relative.front() == '/' ||
            relative.find_first_of("\\:*?\"<>|") != std::string_view::npos || relative.contains("//"))
        {
            return {};
        }

        const auto path = Spark::FileUtils::PathFromUtf8(std::string(relative));
        if (path.has_root_path() || Safety::HasUnsafePathComponents(path, true))
        {
            return {};
        }

        std::error_code ec;
        if (!fs::is_directory(root, ec) || Safety::PathContainsLinkOrReparseEscape(root / path))
        {
            return {};
        }
        const auto base = fs::canonical(root, ec);
        if (ec)
        {
            return {};
        }
        auto target = fs::weakly_canonical(base / path, ec);
        if (ec || target.lexically_relative(base) != path)
        {
            return {};
        }
        return target;
    }

    /// Resolve at point of use, including replay and export. Never fall back to the working directory.
    inline std::optional<fs::path> ResolveWave(const fs::path& root, std::string_view path)
    {
        auto file = ConfinedPath(root, path);
        auto extension = file.extension().native();
        for (auto& ch : extension)
        {
            if (ch >= 'A' && ch <= 'Z')
            {
                ch = static_cast<fs::path::value_type>(ch + ('a' - 'A'));
            }
        }
        std::error_code ec;
        if (extension != fs::path(".wav").native() || !fs::is_regular_file(file, ec))
        {
            return std::nullopt;
        }
        return file;
    }

    inline fs::path SequencePath(const fs::path& root, std::string_view name)
    {
        if (!ValidText(name, 95) || name.front() == ' ' || name.back() == ' ' || name.back() == '.' ||
            name.contains('/'))
        {
            return {};
        }
        return ConfinedPath(root, std::string(name) + ".sparkseq");
    }

    inline bool Validate(const fs::path& root, const CinematicTimeline& timeline, std::string& error)
    {
        error = "Check duration, frame rate and track lengths.";
        if (!(timeline.duration >= 0.1f && timeline.duration <= 600 && timeline.fps >= 1 && timeline.fps <= 240) ||
            timeline.keys.size() > MaxKeys || timeline.cues.size() > MaxCues)
        {
            return false;
        }

        error = "Camera keys must be finite, ordered and inside the timeline.";
        float previous = -1;
        for (const auto& key : timeline.keys)
        {
            if (!(key.time >= 0 && key.time > previous && key.time <= timeline.duration) || !key.pose.IsValid())
            {
                return false;
            }
            previous = key.time;
        }
        previous = -1;
        for (const auto& cue : timeline.cues)
        {
            error = "Check the WAV cue name and time.";
            if (!ValidText(cue.name, 95) || !(cue.time >= 0 && cue.time >= previous && cue.time < timeline.duration))
            {
                return false;
            }
            if (!ResolveWave(root, cue.path))
            {
                error = "Missing or unsafe project WAV for " + cue.name;
                return false;
            }
            previous = cue.time;
        }
        error.clear();
        return true;
    }

    /// Stage exclusively, then link the complete file. A concurrent save wins or fails without truncation.
    inline bool PublishNew(const fs::path& file, const std::string& bytes)
    {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto staging = file.parent_path() / (".sparkseq-" + std::to_string(stamp) + ".tmp");
#ifdef _WIN32
        auto* output = _wfopen(staging.c_str(), L"wbx");
#else
        auto* output = std::fopen(staging.c_str(), "wbx");
#endif
        if (!output)
        {
            return false;
        }
        const bool written = std::fwrite(bytes.data(), 1, bytes.size(), output) == bytes.size();
        const bool closed = std::fclose(output) == 0;
        std::error_code ec, ignored;
        if (written && closed)
        {
            fs::create_hard_link(staging, file, ec);
        }
        fs::remove(staging, ignored);
        return written && closed && !ec;
    }

    /// Write <name>.sparkseq at the project root. The caller supplies the bare file stem.
    inline bool SaveNew(const fs::path& root, std::string_view name, const CinematicTimeline& timeline,
                        std::string& error)
    {
        const auto file = SequencePath(root, name);
        if (file.empty())
        {
            error = "Open a project and enter a simple take name without directories.";
            return false;
        }
        if (!Validate(root, timeline, error))
        {
            return false;
        }

        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << std::setprecision(std::numeric_limits<float>::max_digits10) << "SparkSequence 1 " << timeline.duration
            << ' ' << timeline.fps << ' ' << timeline.keys.size() << ' ' << timeline.cues.size() << '\n';
        for (const auto& key : timeline.keys)
        {
            const auto& p = key.pose;
            out << "Camera " << key.time << ' ' << p.x << ' ' << p.y << ' ' << p.z << ' ' << p.yaw << ' ' << p.pitch
                << ' ' << p.fov << ' ' << key.cut << '\n';
        }
        for (const auto& cue : timeline.cues)
        {
            out << "Wav " << cue.time << ' ' << std::quoted(cue.name) << ' ' << std::quoted(cue.path) << '\n';
        }

        const auto bytes = out.str();
        if (!out || bytes.size() > MaxBytes || !PublishNew(file, bytes))
        {
            error = "Could not save. Choose an unused name in a writable project that supports hard links.";
            return false;
        }
        return true;
    }

    /// Read a bounded take. Reject truncated, extra, out-of-order or unsafe records.
    inline bool Load(const fs::path& root, std::string_view name, CinematicTimeline& output, std::string& error)
    {
        const auto file = SequencePath(root, name);
        std::error_code ec;
        error = "Check the project, take name and file size.";
        if (file.empty() || !fs::is_regular_file(file, ec))
        {
            return false;
        }
        const auto size = fs::file_size(file, ec);
        if (ec || size == 0 || size > MaxBytes)
        {
            return false;
        }
        std::ifstream input(file, std::ios::binary);
        std::string bytes(static_cast<std::size_t>(size), '\0');
        if (!input.read(bytes.data(), static_cast<std::streamsize>(size)) || input.peek() != EOF || input.bad())
        {
            return false;
        }

        error = "Invalid or incomplete SparkSequence v1 take.";
        std::istringstream in(std::move(bytes));
        in.imbue(std::locale::classic());
        CinematicTimeline timeline;
        std::string type;
        int version = 0;
        std::size_t keys = 0, cues = 0;
        if (!(in >> type >> version >> timeline.duration >> timeline.fps >> keys >> cues) || type != "SparkSequence" ||
            version != 1 || keys > MaxKeys || cues > MaxCues)
        {
            return false;
        }

        timeline.keys.resize(keys);
        for (auto& key : timeline.keys)
        {
            auto& p = key.pose;
            if (!(in >> type >> key.time >> p.x >> p.y >> p.z >> p.yaw >> p.pitch >> p.fov >> key.cut) ||
                type != "Camera")
            {
                return false;
            }
        }
        timeline.cues.resize(cues);
        for (auto& cue : timeline.cues)
        {
            if (!(in >> type >> cue.time >> std::quoted(cue.name) >> std::quoted(cue.path)) || type != "Wav")
            {
                return false;
            }
        }
        in >> std::ws;
        if (!in.eof() || !Validate(root, timeline, error))
        {
            return false;
        }
        output = std::move(timeline);
        return true;
    }
} // namespace SparkEditor::CinematicFiles
