// Win32 preset publication and editor validation need no graphics device.
#include "CheckPreview.h"

#include <format>
#include <fstream>
#include <iomanip>
#include <locale>
#include <stdexcept>
#include <system_error>

namespace Tempest
{
    void Controls::Save(const std::filesystem::path& file) const
    {
        auto staging = file;
        staging += std::format(L".{}.{}.tmp", GetCurrentProcessId(), GetTickCount64());
        std::ofstream output;
        output.imbue(std::locale::classic());
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output.open(staging, std::ios::noreplace);
        // Only clean up after exclusive creation succeeded.
        try
        {
            output << std::setprecision(9) << sea << ' ' << wind << ' ' << buoyancy << '\n';
            output.close();
            if (!MoveFileExW(staging.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                throw std::runtime_error("Cannot replace preset");
        }
        catch (...)
        {
            output.exceptions(std::ios::goodbit);
            if (output.is_open())
                output.close();
            std::error_code ignored;
            std::filesystem::remove(staging, ignored);
            throw;
        }
    }

    void RunPreviewChecks()
    {
        CheckPreview();
    }
} // namespace Tempest
