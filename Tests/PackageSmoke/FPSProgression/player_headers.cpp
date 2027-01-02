/**
 * @file player_headers.cpp
 * @brief Compile the complete FPS actor headers against the installed public SDK.
 *
 * This translation unit defines no runtime objects and performs no allocation.
 * The production Player keeps camera, input and pool references non-owning.
 */
#include "Game/Player.h"
#include "Game/HUDSystem.h"
#include "Game/InteractiveObject.h"
#include "Game/LootSystem.h"
#include "Game/VehicleSystem.h"
#include "Projectiles/ProjectilePool.h"

#include <type_traits>
#include <utility>

static_assert(std::is_base_of_v<GameObject, Player>);
static_assert(std::is_destructible_v<Player>);
static_assert(sizeof(Player) >= sizeof(GameObject));
static_assert(std::is_same_v<decltype(std::declval<const Player&>().GetProjectilePool()), ProjectilePool*>);
static_assert(std::is_same_v<decltype(std::declval<const Player&>().GetHealth()), float>);
