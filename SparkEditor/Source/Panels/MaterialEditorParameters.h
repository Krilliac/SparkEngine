/**
 * @file MaterialEditorParameters.h
 * @brief Deterministic PBR authoring rules, independent of ImGui and filesystem access.
 * Value types own their data and have default noexcept moves. Helpers borrow inputs, allocate
 * nothing and may run on any thread with exclusively owned material data. UI callers use the UI thread.
 */
#pragma once

#include "MaterialEditorPanel.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace SparkEditor
{
    struct PbrParameters
    {
        float roughness = 0.5f;
        float metallic = 0.0f;
        float ambientOcclusion = 1.0f;
        float emissiveIntensity = 0.0f;
        float normalScale = 1.0f;
    };

    inline bool ClampPbrParameters(const PbrParameters& input, PbrParameters& output) noexcept
    {
        if (!std::isfinite(input.roughness) || !std::isfinite(input.metallic) ||
            !std::isfinite(input.ambientOcclusion) || !std::isfinite(input.emissiveIntensity) ||
            !std::isfinite(input.normalScale))
        {
            return false;
        }
        output = {std::clamp(input.roughness, 0.0f, 1.0f), std::clamp(input.metallic, 0.0f, 1.0f),
                  std::clamp(input.ambientOcclusion, 0.0f, 1.0f), std::max(input.emissiveIntensity, 0.0f),
                  std::clamp(input.normalScale, 0.0f, 2.0f)};
        return true;
    }

    inline bool ValidatePbrParameters(const PbrParameters& value) noexcept
    {
        PbrParameters clamped;
        return ClampPbrParameters(value, clamped) && clamped.roughness == value.roughness &&
               clamped.metallic == value.metallic && clamped.ambientOcclusion == value.ambientOcclusion &&
               clamped.emissiveIntensity == value.emissiveIntensity && clamped.normalScale == value.normalScale;
    }

    enum class MaterialPreset : std::uint8_t
    {
        Dielectric,
        PolishedMetal,
        Emissive
    };

    inline PbrParameters PbrPreset(MaterialPreset preset) noexcept
    {
        switch (preset)
        {
        case MaterialPreset::PolishedMetal:
            return {0.15f, 1.0f, 1.0f, 0.0f, 1.0f};
        case MaterialPreset::Emissive:
            return {0.5f, 0.0f, 1.0f, 5.0f, 1.0f};
        case MaterialPreset::Dielectric:
        default:
            return {};
        }
    }

    /// One mapping for schema validation, extraction and transactional inspector writes.
    struct PbrChannel
    {
        std::string_view name;
        float PbrParameters::*member;
    };

    inline constexpr std::array<PbrChannel, 5> kPbrChannels{{
        {"roughness", &PbrParameters::roughness},
        {"metallic", &PbrParameters::metallic},
        {"aoStrength", &PbrParameters::ambientOcclusion},
        {"emissionIntensity", &PbrParameters::emissiveIntensity},
        {"normalStrength", &PbrParameters::normalScale},
    }};

    inline PbrParameters ExtractPbrParameters(const MaterialDefinition& material) noexcept
    {
        PbrParameters value;
        for (const auto& parameter : material.parameters)
        {
            for (const auto& channel : kPbrChannels)
            {
                if (parameter.name == channel.name)
                {
                    value.*channel.member = parameter.floatValues[0];
                    break;
                }
            }
        }
        return value;
    }

    /// Require a complete unambiguous scalar schema before updating any values.
    inline bool ApplyPbrParameters(MaterialDefinition& material, const PbrParameters& input) noexcept
    {
        PbrParameters value;
        if (material.isBuiltIn || !ClampPbrParameters(input, value))
        {
            return false;
        }
        std::array<float*, kPbrChannels.size()> targets{};
        bool changed = false;
        for (std::size_t i = 0; i < targets.size(); ++i)
        {
            const auto& channel = kPbrChannels[i];
            for (auto& parameter : material.parameters)
            {
                if (parameter.name == channel.name)
                {
                    if (targets[i] != nullptr || parameter.type != ShaderParamType::Float)
                    {
                        return false;
                    }
                    targets[i] = &parameter.floatValues[0];
                }
            }
            if (!targets[i])
            {
                return false;
            }
            changed |= *targets[i] != value.*channel.member;
        }
        if (changed)
        {
            for (std::size_t i = 0; i < targets.size(); ++i)
            {
                *targets[i] = value.*kPbrChannels[i].member;
            }
            material.isModified = true;
        }
        return changed;
    }

    enum class MaterialTextureHealth : std::uint8_t
    {
        Unassigned,
        Ready,
        Missing,
        Empty,
        UnsafePath
    };

    /// Lexical guard for portable asset-relative paths. The filesystem caller also supplies confinement.
    inline bool IsMaterialTexturePathSafe(std::string_view path) noexcept
    {
        if (path.empty() || path.front() == '/' || path.front() == '\\')
        {
            return false;
        }
        for (const char character : path)
        {
            if (static_cast<unsigned char>(character) < 32u || character == 127 || character == ':')
            {
                return false;
            }
        }
        while (!path.empty())
        {
            const auto separator = path.find_first_of("/\\");
            const auto segment = separator == std::string_view::npos ? path : std::string_view(path.data(), separator);
            if (segment.empty() || segment.back() == '.' || segment.back() == ' ')
            {
                return false;
            }
            if (separator == std::string_view::npos)
            {
                return true;
            }
            path.remove_prefix(separator + 1);
        }
        return false;
    }

    inline MaterialTextureHealth ClassifyMaterialTexture(std::string_view path, bool exists, std::uintmax_t bytes,
                                                         bool confined = true) noexcept
    {
        if (path.empty())
        {
            return MaterialTextureHealth::Unassigned;
        }
        if (!confined || !IsMaterialTexturePathSafe(path))
        {
            return MaterialTextureHealth::UnsafePath;
        }
        if (!exists)
        {
            return MaterialTextureHealth::Missing;
        }
        return bytes == 0 ? MaterialTextureHealth::Empty : MaterialTextureHealth::Ready;
    }

    inline const char* MaterialTextureHealthLabel(MaterialTextureHealth health) noexcept
    {
        switch (health)
        {
        case MaterialTextureHealth::Unassigned:
            return "Unassigned";
        case MaterialTextureHealth::Ready:
            return "Ready";
        case MaterialTextureHealth::Missing:
            return "Missing texture";
        case MaterialTextureHealth::Empty:
            return "Empty texture";
        case MaterialTextureHealth::UnsafePath:
        default:
            return "Unsafe texture path";
        }
    }

    struct MaterialChannelSummary
    {
        std::size_t assignedTextures = 0;
        bool validParameters = true;
        bool emissive = false;
        bool metallic = false;
    };

    inline MaterialChannelSummary SummarizeMaterialChannels(const MaterialDefinition& material) noexcept
    {
        const auto values = ExtractPbrParameters(material);
        MaterialChannelSummary summary;
        summary.validParameters = ValidatePbrParameters(values);
        summary.emissive = values.emissiveIntensity > 0.0f;
        summary.metallic = values.metallic >= 0.5f;
        for (const auto& slot : material.textureSlots)
        {
            if (!slot.texturePath.empty())
            {
                ++summary.assignedTextures;
            }
        }
        return summary;
    }
} // namespace SparkEditor
