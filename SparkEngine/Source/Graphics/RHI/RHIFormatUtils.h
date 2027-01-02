/**
 * @file RHIFormatUtils.h
 * @brief Shared format utility functions for all RHI backends
 * @author Spark Engine Team
 * @date 2026
 *
 * Consolidates API-agnostic format queries (byte sizes, format classification)
 * that were previously duplicated across all five RHI backends. Backend-specific
 * format conversions (PixelFormat → DXGI_FORMAT/VkFormat/GLenum/MTLPixelFormat)
 * remain in each backend since they return different types.
 */

#pragma once

#include "RHITypes.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>

namespace Spark
{
    namespace RHI
    {
        /// Extents must be nonzero and fit the active device before creating or replacing views.
        [[nodiscard]] inline constexpr bool IsValidTextureExtent(uint32_t width, uint32_t height,
                                                                 uint32_t limit) noexcept
        {
            return width != 0 && height != 0 && width <= limit && height <= limit;
        }

        /// @brief Returns the byte size per pixel for an uncompressed format.
        /// Unknown and invalid formats have no upload footprint and return zero.
        /// Compressed formats (BC1-BC7) return the block size (8 or 16 bytes per 4x4 block).
        [[nodiscard]] inline constexpr uint32_t GetFormatSize(PixelFormat format)
        {
            switch (format)
            {
            case PixelFormat::R8_UNORM:
            case PixelFormat::R8_SNORM:
            case PixelFormat::R8_UINT:
                return 1;

            case PixelFormat::R8G8_UNORM:
            case PixelFormat::R16_FLOAT:
            case PixelFormat::R16_UINT:
            case PixelFormat::D16_UNORM:
                return 2;

            case PixelFormat::R8G8B8A8_UNORM:
            case PixelFormat::R8G8B8A8_UNORM_SRGB:
            case PixelFormat::R8G8B8A8_SNORM:
            case PixelFormat::B8G8R8A8_UNORM:
            case PixelFormat::B8G8R8A8_UNORM_SRGB:
            case PixelFormat::R10G10B10A2_UNORM:
            case PixelFormat::R11G11B10_FLOAT:
            case PixelFormat::R16G16_FLOAT:
            case PixelFormat::R32_FLOAT:
            case PixelFormat::R32_UINT:
            case PixelFormat::D24_UNORM_S8_UINT:
            case PixelFormat::D32_FLOAT:
                return 4;

            case PixelFormat::R16G16B16A16_FLOAT:
            case PixelFormat::R16G16B16A16_UNORM:
            case PixelFormat::R32G32_FLOAT:
            case PixelFormat::D32_FLOAT_S8_UINT:
                return 8;

            // BC1/BC4: 8 bytes per 4x4 block
            case PixelFormat::BC1_UNORM:
            case PixelFormat::BC1_UNORM_SRGB:
            case PixelFormat::BC4_UNORM:
                return 8;

            case PixelFormat::R32G32B32_FLOAT:
                return 12;

            case PixelFormat::R32G32B32A32_FLOAT:
                return 16;

            // BC2/BC3/BC5/BC6H/BC7: 16 bytes per 4x4 block
            case PixelFormat::BC2_UNORM:
            case PixelFormat::BC3_UNORM:
            case PixelFormat::BC3_UNORM_SRGB:
            case PixelFormat::BC5_UNORM:
            case PixelFormat::BC6H_UF16:
            case PixelFormat::BC7_UNORM:
            case PixelFormat::BC7_UNORM_SRGB:
                return 16;

            default:
                return 0;
            }
        }

        /// @brief Returns the byte size for a single vertex element of the given format.
        [[nodiscard]] inline constexpr uint32_t GetVertexFormatSize(RHIVertexFormat format)
        {
            switch (format)
            {
            case RHIVertexFormat::Float1:
            case RHIVertexFormat::Int1:
            case RHIVertexFormat::UInt1:
            case RHIVertexFormat::UNorm8x4:
            case RHIVertexFormat::SNorm8x4:
                return 4;

            case RHIVertexFormat::Float2:
            case RHIVertexFormat::Int2:
            case RHIVertexFormat::UInt2:
                return 8;

            case RHIVertexFormat::Float3:
            case RHIVertexFormat::Int3:
            case RHIVertexFormat::UInt3:
                return 12;

            case RHIVertexFormat::Float4:
            case RHIVertexFormat::Int4:
            case RHIVertexFormat::UInt4:
                return 16;

            default:
                return 0;
            }
        }

        /// Reject malformed pipeline inputs before deriving strides, indexing slot arrays or creating native state.
        /// Backend attachment clamping and supported sample counts remain device-specific.
        [[nodiscard]] inline bool IsValidPipelineInput(const RHIPipelineStateDesc& desc, uint32_t maxAttributes,
                                                       uint32_t maxSlots, bool allowAppendOffset = false) noexcept
        {
            if (!std::has_single_bit(desc.sampleCount) || desc.sampleCount > 64 ||
                desc.inputLayout.elements.size() > maxAttributes || !std::isfinite(desc.rasterizer.depthBiasClamp) ||
                !std::isfinite(desc.rasterizer.slopeScaledDepthBias))
            {
                return false;
            }
            for (const auto& element : desc.inputLayout.elements)
            {
                const uint32_t size = GetVertexFormatSize(element.format);
                const bool append = allowAppendOffset && element.byteOffset == UINT32_MAX;
                if (!size || element.inputSlot >= maxSlots || (!append && element.byteOffset > UINT32_MAX - size))
                {
                    return false;
                }
            }
            return true;
        }

        /// @brief Returns true if the format uses block compression (BC1-BC7).
        [[nodiscard]] inline constexpr bool IsCompressedFormat(PixelFormat format)
        {
            switch (format)
            {
            case PixelFormat::BC1_UNORM:
            case PixelFormat::BC1_UNORM_SRGB:
            case PixelFormat::BC2_UNORM:
            case PixelFormat::BC3_UNORM:
            case PixelFormat::BC3_UNORM_SRGB:
            case PixelFormat::BC4_UNORM:
            case PixelFormat::BC5_UNORM:
            case PixelFormat::BC6H_UF16:
            case PixelFormat::BC7_UNORM:
            case PixelFormat::BC7_UNORM_SRGB:
                return true;
            default:
                return false;
            }
        }

        struct TextureUploadLayout
        {
            uint32_t width;
            uint32_t height;
            uint32_t rows;
            uint64_t rowBytes;

            /// Size of tightly packed planes. Zero denotes an empty or unrepresentable upload.
            [[nodiscard]] constexpr uint64_t ByteSize(uint32_t planes = 1) const noexcept
            {
                const uint64_t totalRows = uint64_t{rows} * planes;
                if (!totalRows || rowBytes > UINT64_MAX / totalRows)
                {
                    return 0;
                }
                return rowBytes * totalRows;
            }
        };

        /// Tight source rows count blocks for BC textures. The copy footprint still uses texel dimensions.
        [[nodiscard]] inline constexpr TextureUploadLayout GetTextureUploadLayout(const RHITextureDesc& desc,
                                                                                  uint32_t mipLevel)
        {
            if (desc.width == 0 || desc.height == 0 || GetFormatSize(desc.format) == 0 || mipLevel >= desc.mipLevels ||
                mipLevel >= 32)
            {
                return {};
            }

            const uint32_t width = std::max(1u, desc.width >> mipLevel);
            const uint32_t height = std::max(1u, desc.height >> mipLevel);
            const bool compressed = IsCompressedFormat(desc.format);
            // Round up without overflowing even for UINT32_MAX dimensions.
            const uint32_t columns = compressed ? 1u + (width - 1u) / 4u : width;
            const uint32_t rows = compressed ? 1u + (height - 1u) / 4u : height;
            return {width, height, rows, static_cast<uint64_t>(columns) * GetFormatSize(desc.format)};
        }

        /// @brief Returns true if the format is a depth or depth-stencil format.
        [[nodiscard]] inline constexpr bool IsDepthStencilFormat(PixelFormat format)
        {
            switch (format)
            {
            case PixelFormat::D16_UNORM:
            case PixelFormat::D24_UNORM_S8_UINT:
            case PixelFormat::D32_FLOAT:
            case PixelFormat::D32_FLOAT_S8_UINT:
                return true;
            default:
                return false;
            }
        }

        /// @brief Returns true if the format includes a stencil component.
        [[nodiscard]] inline constexpr bool HasStencilComponent(PixelFormat format)
        {
            return format == PixelFormat::D24_UNORM_S8_UINT || format == PixelFormat::D32_FLOAT_S8_UINT;
        }

        /// @brief Returns true if the format uses sRGB color space.
        [[nodiscard]] inline constexpr bool IsSRGBFormat(PixelFormat format)
        {
            switch (format)
            {
            case PixelFormat::R8G8B8A8_UNORM_SRGB:
            case PixelFormat::B8G8R8A8_UNORM_SRGB:
            case PixelFormat::BC1_UNORM_SRGB:
            case PixelFormat::BC3_UNORM_SRGB:
            case PixelFormat::BC7_UNORM_SRGB:
                return true;
            default:
                return false;
            }
        }

    } // namespace RHI
} // namespace Spark
