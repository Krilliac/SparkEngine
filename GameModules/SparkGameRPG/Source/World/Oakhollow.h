/**
 * @file Oakhollow.h
 * @brief Presentation choices for the five existing RPG areas and their encounter IDs.
 * Immutable. All strings point at static storage. No allocation or engine access.
 */
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace RPG::Oakhollow
{
    inline constexpr uint32_t Village = 1, Forest = 2, Crypt = 4, Castle = 8, Swamp = 16;
    inline constexpr uint32_t Outdoors = Village | Forest | Castle | Swamp;

    constexpr uint32_t AreaBit(uint32_t id)
    {
        return id >= 1 && id <= 5 ? (1u << (id - 1)) : Village;
    }

    struct Scenery
    {
        const char* name;
        const char* mesh;
        uint32_t areas;
        float emissive;
        const char* material = "";
        bool shadows = true;
    };

    inline constexpr std::array<Scenery, 10> Places{
        {{"RPG_HoneySky", "Assets/Models/RPG/Oakhollow/honey_sky.obj", Outdoors, 0.40f,
          "Assets/Materials/RPG/Oakhollow/honey_sky.json", false},
         {"RPG_LongClouds", "Assets/Models/RPG/Oakhollow/clouds.obj", Village | Forest, 0.34f, "", false},
         {"RPG_Valley", "Assets/Models/RPG/Oakhollow/valley.obj", Outdoors, 0.16f, "", false},
         {"RPG_HighAbbey", "Assets/Models/RPG/Oakhollow/abbey.obj", Village, 0.10f},
         {"RPG_AcornRoost", "Assets/Models/RPG/Oakhollow/acorn_roost.obj", Village, 0.08f},
         {"RPG_LanternLane", "Assets/Models/RPG/Oakhollow/lanes.obj", Village, 0.07f},
         {"RPG_Thornwood", "Assets/Models/RPG/Oakhollow/thornwood.obj", Forest, 0.09f},
         {"RPG_ShadowCrypt", "Assets/Models/RPG/Oakhollow/crypt.obj", Crypt, 0.12f},
         {"RPG_Thornwall", "Assets/Models/RPG/Oakhollow/thornwall.obj", Castle, 0.07f},
         {"RPG_Mirefen", "Assets/Models/RPG/Oakhollow/mirefen.obj", Swamp, 0.09f}}};

    struct Enemy
    {
        const char* body;
        const char* head;
    };

    // Families are keyed by the same numeric IDs as encounter selection, quest progress and saved combat.
    constexpr Enemy Appearance(uint32_t id)
    {
        switch (id)
        {
        case 100:
            return {"Assets/Models/RPG/Oakhollow/beast.obj", "Assets/Models/RPG/Oakhollow/wolf_head.obj"};
        case 103:
            return {"Assets/Models/RPG/Oakhollow/beast.obj", "Assets/Models/RPG/Oakhollow/boar_head.obj"};
        case 101:
        case 202:
            return {"Assets/Models/RPG/Oakhollow/crawler.obj", "Assets/Models/RPG/Oakhollow/crawler_head.obj"};
        case 104:
        case 203:
        case 302:
        case 401:
            return {"Assets/Models/RPG/Oakhollow/golem.obj", "Assets/Models/RPG/Oakhollow/golem_head.obj"};
        case 201:
        case 301:
        case 403:
            return {"Assets/Models/RPG/Oakhollow/wraith.obj", "Assets/Models/RPG/Oakhollow/wraith_head.obj"};
        case 400:
        case 402:
            return {"Assets/Models/RPG/Oakhollow/serpent.obj", "Assets/Models/RPG/Oakhollow/serpent_head.obj"};
        default:
            return {"Assets/Models/RPG/Oakhollow/guard.obj", "Assets/Models/RPG/Oakhollow/guard_head.obj"};
        }
    }

    constexpr const char* MainHand(uint32_t item)
    {
        return item == 12   ? "Assets/Models/RPG/Oakhollow/staff.obj"
               : item == 13 ? "Assets/Models/RPG/Oakhollow/bow.obj"
                            : "Assets/Models/RPG/Oakhollow/sword.obj";
    }

    inline float HealthFraction(float current, float maximum)
    {
        return std::isfinite(current) && std::isfinite(maximum) && maximum > 0
                   ? std::clamp(current / maximum, 0.0f, 1.0f)
                   : 0.0f;
    }
} // namespace RPG::Oakhollow
