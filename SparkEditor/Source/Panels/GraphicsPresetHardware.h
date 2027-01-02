/**
 * @file GraphicsPresetHardware.h
 * @brief Read-only adapter inventory used on demand by the editor's graphics tab.
 *
 * Called on the UI thread on first open and on explicit refresh only. Does not
 * create devices or graphics contexts. Returned strings and capacities are owned.
 */
#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#ifdef SPARK_PLATFORM_WINDOWS
#include <windows.h>
#include <dxgi.h>
#include <wrl/client.h>
#elif defined(__linux__)
#include <filesystem>
#include <fstream>
#endif

namespace SparkEditor
{
    struct GraphicsPresetAdapter
    {
        std::string name;
        std::optional<std::uint64_t> dedicatedBytes;
    };

    /// @brief Return detected hardware candidates, highest reported capacity first.
    inline std::vector<GraphicsPresetAdapter> DetectGraphicsAdapters()
    {
        std::vector<GraphicsPresetAdapter> adapters;
#ifdef SPARK_PLATFORM_WINDOWS
        using Microsoft::WRL::ComPtr;
        ComPtr<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
            return adapters;

        for (UINT i = 0;; ++i)
        {
            ComPtr<IDXGIAdapter1> adapter;
            if (FAILED(factory->EnumAdapters1(i, &adapter)))
                break;
            DXGI_ADAPTER_DESC1 desc{};
            if (FAILED(adapter->GetDesc1(&desc)) ||
                (desc.Flags & (DXGI_ADAPTER_FLAG_SOFTWARE | DXGI_ADAPTER_FLAG_REMOTE)) ||
                (desc.VendorId == 0x1414 && desc.DeviceId == 0x008c))
                continue;

            char utf8[512]{};
            if (WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, utf8, sizeof(utf8), nullptr, nullptr) <= 1)
                continue;
            adapters.push_back({utf8, desc.DedicatedVideoMemory});
        }
#elif defined(__linux__)
        // DRM exposes exact PCI IDs even when there is no product name. Only some
        // drivers expose VRAM. Shared system RAM is never treated as dedicated.
        namespace fs = std::filesystem;
        std::error_code ec;
        for (fs::directory_iterator it("/sys/class/drm", ec), end; !ec && it != end; it.increment(ec))
        {
            const std::string card = it->path().filename().string();
            if (!card.starts_with("card") || card.size() <= 4 ||
                card.find_first_not_of("0123456789", 4) != std::string::npos)
            {
                continue;
            }
            const auto device = it->path() / "device";
            std::string vendorId;
            std::string deviceId;
            if (!(std::ifstream(device / "vendor") >> vendorId) || !(std::ifstream(device / "device") >> deviceId))
            {
                continue;
            }

            std::string name;
            std::getline(std::ifstream(device / "product_name"), name);
            if (name.empty())
            {
                name = std::string("PCI ").append(vendorId).append(":").append(deviceId);
            }
            GraphicsPresetAdapter adapter{std::string(name).append(" (").append(card).append(")"), std::nullopt};
            std::uint64_t capacity = 0;
            if (std::ifstream(device / "mem_info_vram_total") >> capacity)
            {
                adapter.dedicatedBytes = capacity;
            }
            adapters.push_back(std::move(adapter));
        }
#endif
        std::stable_sort(adapters.begin(), adapters.end(),
                         [](const auto& a, const auto& b) { return a.dedicatedBytes > b.dedicatedBytes; });
        return adapters;
    }
} // namespace SparkEditor
