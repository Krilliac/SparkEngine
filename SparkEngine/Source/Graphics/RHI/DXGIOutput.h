#pragma once
#if defined(_WIN32)
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <stdexcept>

namespace Spark::RHI
{
    // 0 = SDR, 1 = HDR10 PQ, 2 = linear scRGB.
    inline DXGI_FORMAT DisplayFormat(UINT mode)
    {
        if (mode > 2)
            throw std::invalid_argument("Invalid HDR mode");
        return mode == 1   ? DXGI_FORMAT_R10G10B10A2_UNORM
               : mode == 2 ? DXGI_FORMAT_R16G16B16A16_FLOAT
                           : DXGI_FORMAT_R8G8B8A8_UNORM;
    }

    inline void SetDisplayMode(IDXGISwapChain* source, UINT mode)
    {
        using Microsoft::WRL::ComPtr;
        if (!source)
            throw std::invalid_argument("Missing swap chain");
        if (!mode)
            return;
        ComPtr<IDXGISwapChain4> swap;
        DXGI_SWAP_CHAIN_DESC desc{};
        if (FAILED(source->QueryInterface(IID_PPV_ARGS(&swap))) || FAILED(source->GetDesc(&desc)))
            throw std::runtime_error("HDR needs an IDXGISwapChain4");
        if (desc.BufferDesc.Format != DisplayFormat(mode))
            throw std::runtime_error("HDR back buffer format does not match requested mode");
        // A hidden or not-yet-presented window may have no containing output.
        // Match its actual monitor against a fresh factory so a stale DXGI
        // snapshot cannot silently select a different screen.
        const auto selected = MonitorFromWindow(desc.OutputWindow, MONITOR_DEFAULTTONEAREST);
        ComPtr<IDXGIFactory1> factory;
        if (!selected || FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
            throw std::runtime_error("Cannot query the preview monitor");
        bool found = false;
        for (UINT a = 0; !found; ++a)
        {
            ComPtr<IDXGIAdapter1> adapter;
            if (FAILED(factory->EnumAdapters1(a, &adapter)))
                break;
            for (UINT i = 0;; ++i)
            {
                ComPtr<IDXGIOutput> monitor;
                if (FAILED(adapter->EnumOutputs(i, &monitor)))
                    break;
                ComPtr<IDXGIOutput6> output;
                DXGI_OUTPUT_DESC1 info{};
                if (FAILED(monitor.As(&output)) || FAILED(output->GetDesc1(&info)) || !info.AttachedToDesktop ||
                    info.Monitor != selected)
                    continue;
                if (info.ColorSpace != DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020)
                    throw std::runtime_error("Enable Windows HDR on the selected display");
                found = true;
                break;
            }
        }
        if (!found)
            throw std::runtime_error("No DXGI 1.6 output matches the preview window");
        auto space = mode == 1 ? DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 : DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
        UINT flags = 0;
        if (FAILED(swap->CheckColorSpaceSupport(space, &flags)) ||
            !(flags & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) || FAILED(swap->SetColorSpace1(space)))
            throw std::runtime_error("Display does not support the requested color space");
        // Rec.2020 primaries, D65 white, 1000-nit mastering peak.
        DXGI_HDR_METADATA_HDR10 data{{35400, 14600}, {8500, 39850}, {6550, 2300}, {15635, 16450}, 1000, 5, 0, 0};
        if (mode == 1 && FAILED(swap->SetHDRMetaData(DXGI_HDR_METADATA_TYPE_HDR10, sizeof(data), &data)))
            throw std::runtime_error("HDR10 metadata rejected");
    }
} // namespace Spark::RHI
#endif
