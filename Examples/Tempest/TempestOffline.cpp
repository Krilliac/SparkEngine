// Offline modes use the same simulation and spatial mixer as the real-time preview.
#include "TempestOffline.h"
#include "CheckFluid.h"
#include "CheckPressure.h"
#include "Spatial.h"
#include "WaterPlayback.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace Tempest::Audio
{
    static void WriteWave(const std::filesystem::path& file, const Dynamics& dynamics, float sea, float wind,
                          bool turn = false)
    {
        const int length = turn ? 10 * Rate : Duration;
        std::ofstream out;
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out.open(file, std::ios::binary | std::ios::noreplace);
        const auto word = [&](std::uint32_t value) { out.write(reinterpret_cast<const char*>(&value), sizeof(value)); };
        // Windows little-endian PCM, stereo frames of two signed 16-bit samples.
        out.write("RIFF", 4);
        word(36 + length * 4);
        out.write("WAVEfmt ", 8);
        word(16);
        word(1 | (2 << 16));
        word(Rate);
        word(Rate * 4);
        word(4 | (16 << 16));
        out.write("data", 4);
        word(length * 4);
        Block block;
        Stream stream;
        while (stream.next < length)
        {
            const int sample = stream.next;
            std::optional<Listener> listener;
            if (turn)
                listener = FreeListener(16, 11, -55, Tau * sample / length, 0);
            stream.Fill(block, dynamics, sea, wind, listener);
            if (turn && sample >= length - Rate / 4)
            {
                for (int i = 0; i < Frames * 2; ++i)
                {
                    const float fade = float(length - sample - i / 2 - 1) / (Rate / 4);
                    block[i] = std::int16_t(block[i] * fade);
                }
            }
            out.write(reinterpret_cast<const char*>(block.data()), sizeof(block));
        }
        out.close();
    }
} // namespace Tempest::Audio

namespace Tempest
{
    static void TurnDemo(const std::filesystem::path& output)
    {
        Audio::WriteWave(output, Dynamics{}, 1, 1, true);
    }

    static void CheckAudio()
    {
        using namespace Audio;
        // Isolate the engine on flat water in still air. Test the actual PCM.
        {
            const Dynamics calm(0, 0, 1);
            const auto measure = [&](float x, float yaw)
            {
                Stream live;
                live.Seek(3 * Rate);
                Stereo power;
                for (int i = 0; i < 12; ++i)
                {
                    Block pcm;
                    live.Fill(pcm, calm, 0, 0, FreeListener(x, 0, -55, yaw, 0));
                    for (int j = 0; j < Frames; ++j)
                    {
                        power.left += float(pcm[2 * j]) * pcm[2 * j];
                        power.right += float(pcm[2 * j + 1]) * pcm[2 * j + 1];
                    }
                }
                return power;
            };
            const auto left = measure(10, 0), right = measure(-10, 0);
            const auto reverse = measure(10, .5f * Tau), farEar = measure(600, 0);
            if (!(left.left > 50 * left.right && right.right > 50 * right.left && reverse.right > 50 * reverse.left))
                throw std::runtime_error("Engine stereo image did not reverse with listener position and yaw");
            if (!(left.left > 10 * farEar.left && farEar.left > 0))
                throw std::runtime_error("Engine distance attenuation failed");
        }
        const Dynamics storm;
        Stream offline, live;
        Block reference{}, actual{};
        for (int sample : {3 * Rate, 18 * Rate, 29 * Rate, 41 * Rate})
        {
            while (offline.next <= sample)
                offline.Fill(reference, storm, 1, 1);
            live.Seek(sample);
            live.Fill(actual, storm, 1, 1);
            if (actual != reference || std::ranges::all_of(actual, [](auto value) { return value == 0; }))
                throw std::runtime_error("Seeked live block differs from sequential non-silent export");
        }
    }

    Settings Parse(int argc, wchar_t** argv)
    {
        Settings o;
        bool configured = false;
        std::vector<std::wstring_view> args;
        for (int i = 1; i < argc; ++i)
        {
            const std::wstring_view token = argv[i];
            if (token == L"--one-way")
                o.oneWay = true;
            else if (token == L"--no-pressure")
                o.noPressure = true;
            else if (token == L"--section")
                o.section = true;
            else if (token == L"--surface-only")
                o.surfaceOnly = true;
            else if (token == L"--no-spray")
                o.noSpray = true;
            else if (token == L"--mute")
                o.mute = true;
            else if (token == L"--preset" || token == L"--controls")
            {
                if (configured)
                    throw std::invalid_argument("Specify one control source");
                configured = true;
                if (token == L"--preset" && i + 1 < argc)
                    o.controls = Controls::Load(argv[++i]);
                else if (token == L"--controls" && i + 3 < argc)
                {
                    std::wistringstream input(std::wstring(argv[i + 1]) + L" " + argv[i + 2] + L" " + argv[i + 3]);
                    o.controls = Controls::Read(input);
                    i += 3;
                }
                else
                    throw std::invalid_argument("Expected --preset FILE or --controls SEA WIND BUOYANCY");
            }
            else
                args.push_back(token);
        }
        if (o.section && o.surfaceOnly)
            throw std::invalid_argument("Section view needs the 3D solver");
        if (args.empty())
            return o;
        const auto mode = args[0];
        if ((mode == L"--check-audio" || mode == L"--check-fluid" || mode == L"--check-water" ||
             mode == L"--check-pressure" || mode == L"--check-preview") &&
            args.size() == 1)
        {
            if (configured || o.noPressure || o.oneWay || o.mute || o.surfaceOnly || o.noSpray || o.section)
                throw std::invalid_argument("Run each check without scene overrides");
            o.checkPreview = mode == L"--check-preview";
            o.checkPressure = mode == L"--check-pressure";
            o.checkWater = mode == L"--check-water";
            o.checkAudio = mode == L"--check-audio";
            o.checkFluid = mode == L"--check-fluid";
            return o;
        }
        if (mode == L"--turn" && args.size() == 2 && !args[1].empty())
        {
            if (configured || o.noPressure || o.oneWay || o.mute || o.surfaceOnly || o.noSpray || o.section)
                throw std::invalid_argument("Run the listener demo without scene overrides");
            o.turn = args[1];
            return o;
        }
        if (mode == L"--audio" && args.size() == 2 && !args[1].empty())
        {
            o.audio = args[1];
            return o;
        }
        if ((mode == L"--events" || mode == L"--trace" || mode == L"--pressure-trace") && args.size() == 2)
        {
            if (args[1].empty())
                throw std::invalid_argument("Missing CSV filename");
            o.csv = args[1];
            o.pressureTrace = mode == L"--pressure-trace";
            o.trace = mode == L"--trace";
            return o;
        }
        auto read = [&](std::size_t i, unsigned low, unsigned high)
        {
            const auto s = args.at(i);
            if (s.empty() || s.size() > 9 || s.find_first_not_of(L"0123456789") != s.npos)
                throw std::invalid_argument("Expected an unsigned integer");
            const auto n = std::stoul(std::wstring(s));
            if (n < low || n > high)
                throw std::invalid_argument("Argument out of range");
            return static_cast<unsigned>(n);
        };
        o.benchmark = mode == L"--benchmark";
        const std::size_t offset = o.benchmark ? 1 : 2;
        if (mode == L"--proof" && (args.size() == 2 || args.size() == 3))
        {
            o.proof = true;
            o.width = 960;
            o.height = 540;
            o.count = static_cast<unsigned>(ProofSeconds.size());
            if (args.size() == 3)
                o.quality = read(2, 1, 4);
        }
        else if ((mode == L"--capture" || o.benchmark) && (args.size() == offset + 5 || args.size() == offset + 6))
        {
            o.fps = read(offset + 2, 1, 240);
            o.start = read(offset, 0, 50 * o.fps - 1);
            o.count = read(offset + 1, 1, 50 * o.fps - o.start);
            o.width = read(offset + 3, 1, 8192);
            o.height = read(offset + 4, 1, 8192);
            if (args.size() == offset + 6)
                o.quality = read(offset + 5, 1, 4);
        }
        else
            throw std::invalid_argument("Tempest [--no-pressure] [--one-way] [--mute] [--surface-only | --section] "
                                        "[--no-spray] [--controls SEA WIND BUOYANCY | --preset FILE] "
                                        "[--check-preview | --check-pressure | --check-water | --check-audio | "
                                        "--check-fluid | --turn WAV | --audio WAV | "
                                        "--pressure-trace CSV | --events CSV | --trace CSV | --proof DIR [QUALITY] | "
                                        "(--capture DIR | --benchmark) START COUNT FPS WIDTH HEIGHT [QUALITY]]");
        if (!o.benchmark)
        {
            o.directory = args[1];
            if (!std::filesystem::is_directory(o.directory))
                throw std::invalid_argument("Capture directory must exist");
        }
        return o;
    }

    static void Export(const Settings& o, const Dynamics& dynamics)
    {
        std::ofstream csv;
        csv.exceptions(std::ios::failbit | std::ios::badbit);
        csv.open(o.csv, std::ios::noreplace);
        csv << std::setprecision(9);
        if (o.pressureTrace)
        {
            csv << "t,heave_mps2,pitch_radps2,roll_radps2,cargo_x_mps2,cargo_y_mps2,cargo_z_mps2,spin_radps2\n";
            for (int i = 0; i < 50 * Fluid::Hz; ++i)
            {
                const float t = float(i) / Fluid::Hz;
                const auto a = dynamics.Applied(t);
                csv << t << ',' << a.heave << ',' << a.pitch << ',' << a.roll << ',' << a.cargoX << ',' << a.cargoY
                    << ',' << a.cargoZ << ',' << a.spin << '\n';
            }
            csv.close();
            return;
        }
        if (o.trace)
            csv << "t,heave_m,pitch_rad,roll_rad,wash_depth_m,cargo_x_m,cargo_y_m,cargo_z_m,cargo_angle_z_rad,"
                   "impact_time_s,impact_x_m,impact_z_m,impact_speed_mps,break_time_s,damage_01,bow_wash_01,stern_wash_"
                   "01,cargo_pitch_rad,impact_surface_m\n";
        auto validate = [](const auto& s)
        {
            for (auto value : s)
                if (!std::isfinite(value))
                    throw std::runtime_error("Nonfinite dynamics sample");
            if ((s[8] != -1 && (s[8] < 0 || s[8] > 50 || s[11] < 0 || s[12] < 0 || s[12] > s[8])) ||
                (s[12] != -1 && (s[12] < 0 || s[12] > 50)))
                throw std::runtime_error("Invalid cargo event sequence");
        };
        for (unsigned i = 0; i < 3000; ++i)
        {
            const float time = float(i) / 60;
            const auto s = dynamics.Sample(time);
            validate(s);
            const float pitch = dynamics.CargoPitch(time);
            const float surface = s[8] < 0 ? 0.f : dynamics.ImpactSurface();
            if (!std::isfinite(surface))
                throw std::runtime_error("Invalid impact surface height");
            if (!std::isfinite(pitch))
                throw std::runtime_error("Invalid cargo pitch");
            if (o.trace)
            {
                csv << time;
                for (float value : s)
                    csv << ',' << value;
                csv << ',' << pitch << ',' << surface << '\n';
            }
        }
        const auto final = dynamics.Sample(49.99f);
        validate(final);
        if (!o.trace)
        {
            csv << "sea,wind,buoyancy,impact_time,impact_x,impact_z,impact_speed,break_time,samples,valid\n";
            csv << o.controls.sea << ',' << o.controls.wind << ',' << o.controls.buoyancy;
            for (int i = 8; i <= 12; ++i)
                csv << ',' << final[i];
            csv << ",3000,1\n";
        }
        csv.close();
    }

    bool RunChecks(const Settings& options)
    {
        if (options.checkAudio)
        {
            CheckAudio();
            return true;
        }
        if (options.checkPressure)
        {
            CheckPressureFaces();
            CheckPressure();
            return true;
        }
        if (options.checkWater)
        {
            CheckTopside();
            CheckVolume();
            CheckSpray();
            CheckPlayback();
            return true;
        }
        if (options.checkFluid)
        {
            CheckFluid();
            return true;
        }
        if (!options.turn.empty())
        {
            if (std::filesystem::exists(options.turn))
                throw std::invalid_argument("Demo file already exists");
            TurnDemo(options.turn);
            return true;
        }
        return false;
    }

    bool WriteOutput(const Settings& options, const Dynamics& dynamics)
    {
        if (!options.audio.empty())
        {
            if (std::filesystem::exists(options.audio))
                throw std::invalid_argument("Audio file already exists");
            Audio::WriteWave(options.audio, dynamics, options.controls.sea, options.controls.wind);
            return true;
        }
        if (!options.csv.empty())
        {
            Export(options, dynamics);
            return true;
        }
        return false;
    }
} // namespace Tempest
