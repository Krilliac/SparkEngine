#pragma once

#include <array>
#include <filesystem>
#include <fstream>
#include <locale>
#include <stdexcept>
#include <system_error>

namespace Tempest
{
    struct Dynamics;

    struct Controls
    {
        float sea = 1, wind = 1, buoyancy = 1;
        bool operator==(const Controls&) const = default;

        template <class Char> static Controls Read(std::basic_istream<Char>& input)
        {
            input.imbue(std::locale::classic());
            auto separator = [&] { return std::isspace(static_cast<Char>(input.peek()), std::locale::classic()); };
            Controls c;
            if (!(input >> c.sea) || !separator() || !(input >> c.wind) || !separator() || !(input >> c.buoyancy) ||
                !(input >> std::ws).eof() || input.bad() ||
                !(c.sea >= 0 && c.sea <= 1.25f && c.wind >= 0 && c.wind <= 1.25f && c.buoyancy >= 0.8f &&
                  c.buoyancy <= 1.2f))
                throw std::invalid_argument("Expected sea wind buoyancy in [0,1.25] [0,1.25] [0.8,1.2]");
            return c;
        }

        static Controls Load(const std::filesystem::path& file)
        {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(file, ec) || std::filesystem::file_size(file, ec) > 4096 || ec)
                throw std::invalid_argument("Expected a regular preset file of at most 4 KiB");
            std::ifstream input(file, std::ios::binary);
            if (!input)
                throw std::invalid_argument("Cannot open preset");
            return Read(input);
        }

        void Save(const std::filesystem::path& file) const;
    };

    inline constexpr std::array<unsigned, 8> ProofSeconds{4u, 12u, 21u, 30u, 37u, 40u, 42u, 47u};

    struct Settings
    {
        std::filesystem::path directory;
        unsigned start = 0, count = 0, fps = 60, width = 1920, height = 1080, quality = 1;
        bool benchmark = false;
        Controls controls;
        bool proof = false, trace = false;
        bool oneWay = false, mute = false, checkAudio = false, checkFluid = false;
        bool section = false, surfaceOnly = false, noSpray = false, checkWater = false;
        bool checkPreview = false, noPressure = false, checkPressure = false, pressureTrace = false;
        std::filesystem::path csv, audio, turn;
        unsigned Frame(unsigned i) const { return proof ? ProofSeconds.at(i) * fps : start + i; }
    };

    Settings Parse(int argc, wchar_t** argv);
    // Return true when the selected command completed without a graphics device.
    bool RunChecks(const Settings& options);
    bool WriteOutput(const Settings& options, const Dynamics& dynamics);
} // namespace Tempest
