/**
 * @file Shardhaven.h
 * @brief World-space decor and follow rig for the live Shardhaven harbour.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace MMO::Shardhaven
{
    struct Scenery
    {
        const char* name;
        const char* path;
        float emissive;
        float value = 1.0f;
        const char* material = "";
        bool castShadows = true;
    };

    inline constexpr std::array<Scenery, 7> Quayside{{
        {"MMO_HarbourDawn", "Assets/Models/MMO/Shardhaven/apricot_sky.obj", 0.26f, 0.83f,
         "Assets/Materials/MMO/Shardhaven/apricot_sky.json", false},
        {"MMO_HarbourRidge", "Assets/Models/MMO/Shardhaven/coast.obj", 0.12f, 0.77f, "", false},
        {"MMO_BrokersRow", "Assets/Models/MMO/Shardhaven/brokers_row.obj", 0.06f, 0.58f},
        {"MMO_BellExchange", "Assets/Models/MMO/Shardhaven/exchange.obj", 0.08f, 0.78f},
        {"MMO_HarbourCopse", "Assets/Models/MMO/Shardhaven/copse.obj", 0.07f},
        {"MMO_CloudFinch", "Assets/Models/MMO/Shardhaven/cloud_finch.obj", 0.10f, 0.92f},
        {"MMO_Regatta", "Assets/Models/MMO/Shardhaven/regatta.obj", 0.09f},
    }};

    // The follow target stays 3.5 metres ahead. At 60 degrees this frames both boots and skyline.
    inline constexpr float FollowHeight = 5.55f;
    inline constexpr float FollowDistance = 13.0f;

    struct Rig
    {
        float height, distance;
    };

    /// Shorten the boom and rise above a roof as the hero crosses to its far side.
    /// The hero, the look target and foreign cameras are unaffected. These are sightline
    /// envelopes for the +Z camera, deliberately separate from gameplay collision.
    inline Rig Follow(float x, float z) noexcept
    {
        struct Screen
        {
            float centre, halfWidth, approach, departure;
        };
        // Broad overlapping districts avoid a separate rise and dip at every stall.
        static constexpr std::array<Screen, 6> screens{{
            {0, 20.0f, 5.0f, 36.0f},      // Fountain, guild approach and civic ward
            {-14.0f, 8.0f, -10.0f, 8.0f}, // West pavilion, vendors and cypress
            {14.0f, 8.0f, -6.0f, 8.0f},   // East market and forge
            {0, 23.0f, 16.5f, 34.0f},     // Arcades and north copse
            {35.0f, 9.0f, 29.0f, 36.0f},  // Aether gate
            {-31.0f, 4.0f, 33.0f, 36.0f}, // Mooring
        }};
        float lift = 0.0f;
        for (const auto& [centre, halfWidth, approach, departure] : screens)
        {
            const float lateral = (halfWidth - std::abs(x - centre)) / 5.8f;
            const float along = (std::min)((z - approach) / 5.0f, (departure - z) / 5.0f);
            lift = (std::max)(lift, (std::min)(along, lateral) + 1.0f);
        }
        lift = (std::min)(1.0f, lift);
        lift *= lift * (3.0f - 2.0f * lift);
        // The hall and the cypresses are taller than the rest of the market. Shorten the arm
        // over the last part of the north approach to see the lane behind them.
        float north = std::clamp((z - 20.0f) / 7.0f, 0.0f, 1.0f);
        north *= north * (3.0f - 2.0f * north);
        return {FollowHeight + 7.65f * lift, FollowDistance - (8.25f + 4.5f * north) * lift};
    }
} // namespace MMO::Shardhaven
