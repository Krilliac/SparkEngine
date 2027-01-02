#pragma once
#include <filesystem>
#include <string>
#include <string_view>
#include "Graphics/RHI/DXGIOutput.h"

struct Options
{
    std::filesystem::path directory;
    UINT start = 0, count = 0, fps = 30, width = 1920, height = 1080, quality = 1;
    bool ultra = false, dx11 = false;
    UINT hdr = 0;
    bool benchmark = false, maskRays = false;
};
int RunEleven(const Options&);

inline Options ParseOptions(int argc, wchar_t** argv)
{
    Options o;
    int i = 1;
    auto token = [&]() -> std::wstring_view
    {
        if (i == argc)
            throw std::invalid_argument("Missing argument");
        return argv[i++];
    };
    auto number = [&](UINT lo, UINT hi)
    {
        auto s = token();
        if (s.empty() || s.size() > 9 || s.find_first_not_of(L"0123456789") != s.npos)
            throw std::invalid_argument("Expected unsigned integer");
        auto n = std::stoul(std::wstring(s));
        if (n < lo || n > hi)
            throw std::invalid_argument("Option outside supported range");
        return static_cast<UINT>(n);
    };
    while (i < argc)
    {
        auto arg = token();
        if (arg == L"--backend")
        {
            auto b = token();
            o.dx11 = b == L"dx11";
            o.ultra = b == L"ultra";
            if (!o.dx11 && !o.ultra && b != L"dx12")
                throw std::invalid_argument("Use dx11, dx12 or ultra");
        }
        else if (arg == L"--mask-rays")
            o.maskRays = true;
        else if (arg == L"--hdr")
        {
            auto mode = token();
            if (mode == L"hdr10")
                o.hdr = 1;
            else if (mode == L"scrgb")
                o.hdr = 2;
            else
                throw std::invalid_argument("Use hdr10 or scrgb");
        }
        else if (arg == L"--quality")
            o.quality = number(1, 2);
        else if ((arg == L"--capture" || arg == L"--benchmark") && !o.count)
        {
            o.benchmark = arg == L"--benchmark";
            if (!o.benchmark)
            {
                o.directory = token();
                if (!std::filesystem::is_directory(o.directory))
                    throw std::invalid_argument("Capture directory must exist");
            }
            o.start = number(0, 999999999);
            o.count = number(1, 999999999);
            o.fps = number(1, 1000);
            o.width = number(1, 16384);
            o.height = number(1, 16384);
            o.quality = number(1, 2);
        }
        else
            throw std::invalid_argument("Use --backend dx11|dx12|ultra --quality 1|2 [--hdr hdr10|scrgb] or --capture "
                                        "directory / --benchmark followed by start count fps width height quality");
    }
    if (o.maskRays && !o.ultra)
        throw std::invalid_argument("--mask-rays requires --backend ultra");
    if (o.hdr && o.count)
        throw std::invalid_argument("HDR requires preview on an HDR display");
    return o;
}
inline DXGI_FORMAT OutputFormat(UINT hdr)
{
    return Spark::RHI::DisplayFormat(hdr);
}
inline void ConfigureHDR(IDXGISwapChain* chain, UINT hdr)
{
    Spark::RHI::SetDisplayMode(chain, hdr);
}
