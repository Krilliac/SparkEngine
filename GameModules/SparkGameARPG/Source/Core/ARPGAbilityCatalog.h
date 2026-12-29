/**
 * @file ARPGAbilityCatalog.h
 * @brief Engine-native ability, aura, and proc definitions for SparkGameARPG.
 */

#pragma once

#include <Spark/NativeDiagnostics.h>

#include <cstdint>

namespace Spark::Gameplay
{
    class AbilitySystem;
}

namespace ARPG
{
    /** @brief Stable IDs and registration routine for the ARPG engine ability bridge. */
    struct ARPGAbilityCatalog
    {
        static constexpr uint32_t FIREBALL_ABILITY_ID = 0xA0010001u;
        static constexpr uint32_t WHIRLWIND_ABILITY_ID = 0xA0010002u;
        static constexpr uint32_t RAISE_SKELETON_ABILITY_ID = 0xA0010003u;
        static constexpr uint32_t HOLY_LIGHT_ABILITY_ID = 0xA0010004u;
        static constexpr uint32_t HOLY_SHIELD_AURA_ID = 0xA0020001u;
        static constexpr uint32_t BONE_ARMOR_AURA_ID = 0xA0020002u;
        static constexpr uint32_t POISON_AURA_ID = 0xA0020003u;
        static constexpr uint32_t FIRE_MASTERY_AURA_ID = 0xA0020004u;

        /**
         * @brief Register or refresh the complete ARPG catalog via the public SDK bridge.
         *
         * Ability and aura definitions overwrite by stable ID. The proc registry is
         * append-only, so the reserved Fire Mastery aura doubles as a hot-reload sentinel.
         */
        static void Register(Spark::Gameplay::AbilitySystem& abilities)
        {
            Spark::NativeDiagnostics::RegisterArpgDefaultAbilities(abilities);
        }
    };
} // namespace ARPG
