/**
 * @file GraphicsPresets.h
 * @brief Configured quality tiers shared by the runtime and settings editor.
 *
 * No rendering or ImGui dependency. Reading a tier is pure. Apply only on the owner
 * thread of the supplied settings, and persist separately on an explicit Save.
 */
#pragma once

#include "EngineSettings.h"

#include <array>
#include <cstdint>
#include <optional>

namespace Spark::GraphicsPresets
{
    // Indices are the persisted [Rendering] QualityPreset values.
    inline constexpr int Custom = 4;
    inline constexpr std::uint64_t GiB = 1024ULL * 1024 * 1024;

    struct Preset
    {
        const char* name;
        int msaa;
        int textureSize;
        int anisotropy;
        int shadowSize;
        bool shadows;
        bool bloom;
        bool ssao;
        bool taa;
    };

    // Mirror GraphicsEngine::SetQualityPreset. These are requested values, not a
    // prediction of frame time or a guarantee that a backend implements each effect.
    inline constexpr std::array<Preset, Custom> Tiers{{
        {"Low", 1, 512, 1, 512, false, false, false, false},
        {"Medium", 2, 1024, 4, 1024, true, true, false, false},
        {"High", 4, 2048, 8, 2048, true, true, true, false},
        {"Ultra", 8, 4096, 16, 4096, true, true, true, true},
    }};

    /// @brief Estimate using reported dedicated capacity alone. Unknown is distinct from zero.
    [[nodiscard]] constexpr int RecommendPreset(std::optional<std::uint64_t> dedicatedBytes)
    {
        if (!dedicatedBytes)
        {
            return -1;
        }
        if (*dedicatedBytes >= 12 * GiB)
        {
            return 3;
        }
        if (*dedicatedBytes >= 8 * GiB)
        {
            return 2;
        }
        if (*dedicatedBytes >= 4 * GiB)
        {
            return 1;
        }
        return 0;
    }

    /// @brief Match actual values even when a hand-edited INI still names an older preset.
    [[nodiscard]] inline int DetectPreset(const EngineSettings& settings)
    {
        const auto& g = settings.Graphics();
        const auto& r = settings.Rendering();
        for (int index = 0; index < Custom; ++index)
        {
            const auto& tier = Tiers[index];
            if (g.antiAliasing == tier.msaa && g.shadowQuality == index && r.maxTextureSize == tier.textureSize &&
                r.anisotropicFiltering == (tier.anisotropy > 1) && r.anisotropyLevel == tier.anisotropy &&
                r.shadows == tier.shadows && r.shadowMapSize == tier.shadowSize && r.bloom == tier.bloom &&
                r.ssao == tier.ssao && r.taa == tier.taa && settings.PostProcess().bloomEnabled == tier.bloom &&
                settings.SSAO().enabled == tier.ssao && settings.TAA().enabled == tier.taa)
            {
                return index;
            }
        }
        return Custom;
    }

    /// @brief Only change tier-owned settings. Preserve display mode, HDR, sync, tuning and other categories.
    inline bool ApplyPreset(EngineSettings& settings, int index)
    {
        if (index < 0 || index >= Custom)
        {
            return false;
        }

        const auto& tier = Tiers[index];
        auto& g = settings.Graphics();
        auto& r = settings.Rendering();
        g.antiAliasing = tier.msaa;
        g.shadowQuality = index;
        r.qualityPreset = index;
        r.maxTextureSize = tier.textureSize;
        r.anisotropicFiltering = tier.anisotropy > 1;
        r.anisotropyLevel = tier.anisotropy;
        r.shadows = tier.shadows;
        r.shadowMapSize = tier.shadowSize;
        r.bloom = tier.bloom;
        r.ssao = tier.ssao;
        r.taa = tier.taa;
        settings.PostProcess().bloomEnabled = tier.bloom;
        settings.SSAO().enabled = tier.ssao;
        settings.TAA().enabled = tier.taa;
        return true;
    }
    // Seed resources that are sized at device creation. The normal post-init
    // SetQualityPreset call handles live subsystem notifications.
    template <class RendererSettings>
    void SeedStartupResources(const EngineSettings& settings, RendererSettings& renderer)
    {
        const int index = DetectPreset(settings);
        if (index < 0 || index >= Custom || index != settings.Rendering().qualityPreset)
        {
            return;
        }
        const auto& tier = Tiers[index];
        renderer.shadows = tier.shadows;
        renderer.shadowMapSize = tier.shadowSize;
        renderer.ssao = tier.ssao;
        renderer.bloom = tier.bloom;
        renderer.taa = tier.taa;
        renderer.maxTextureSize = tier.textureSize;
        renderer.anisotropyLevel = tier.anisotropy;
    }
} // namespace Spark::GraphicsPresets
