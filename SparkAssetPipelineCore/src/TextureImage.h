#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace Spark::AssetPipeline::Detail
{
    using Pixel = std::array<uint8_t, 4>;
    struct Image
    {
        uint32_t width = 0, height = 0;
        std::vector<Pixel> pixels;
    };

    bool DecodeImage(std::span<const uint8_t> data, std::string_view filename, Image& image);
} // namespace Spark::AssetPipeline::Detail
