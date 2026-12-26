/**
 * @file gameplay.cpp
 * @brief Exercise FPS loadouts, gravity and scoring using only the public SDK.
 */
#include "Game/ClassSystem.h"
#include "Game/GameMechanics.h"
#include "Game/GameMode.h"
#include "Game/GravitySystem.h"
#include <Spark/BoundingSphere.h>
#include <Spark/EventSystem.h>

#include <iostream>

int main()
{
    const BoundingSphere unit;
    const BoundingSphere projectile({1, 2, 3}, 0.1f);
    if (unit.Center.x != 0 || unit.Radius != 1 || projectile.Center.z != 3 || projectile.Radius != 0.1f)
    {
        std::cerr << "Public sphere bounds differ from the projectile contract\n";
        return 1;
    }
    Spark::ClassSystem classes;
    if (!classes.Initialize() || classes.GetAllClasses().size() != 6)
    {
        std::cerr << "Expected the six FPS class definitions\n";
        return 1;
    }
    const auto beacon = Spark::Deployable::Type::SpawnBeacon;
    if (classes.PlaceDeployable(beacon, {1, 2, 3}, 7) != 0 || classes.GetDeployables().size() != 1 ||
        classes.GetDeployables().front().position.z != 3.0f)
    {
        std::cerr << "Spawn beacon placement failed\n";
        return 1;
    }
    classes.RemoveDeployables(7);
    if (!classes.GetDeployables().empty())
    {
        std::cerr << "Owner cleanup left a deployable\n";
        return 1;
    }

    Spark::GravitySystem gravity;
    if (!gravity.Initialize({0, -10, 0}) || gravity.CreateZeroGravityZone("Pad", {0, 0, 0}, {1, 1, 1}) < 0 ||
        gravity.GetGravityAt({0, 0, 0}).y != 0.0f || gravity.GetGravityAt({5, 0, 0}).y != -10.0f)
    {
        std::cerr << "Gravity zone did not override world gravity locally\n";
        return 1;
    }

    Spark::GameMode match;
    Spark::GameModeRules rules;
    rules.type = Spark::GameModeType::Deathmatch;
    rules.killPoints = 13;
    if (!match.Initialize(rules))
    {
        std::cerr << "Deathmatch initialization failed\n";
        return 1;
    }
    match.AddPlayer("A");
    match.AddPlayer("B");
    match.StartMatch();
    match.RecordKill("A", "B");
    const auto* killer = match.GetPlayerScore("A");
    const auto* victim = match.GetPlayerScore("B");
    if (!killer || !victim || killer->kills != 1 || killer->totalScore != rules.killPoints || victim->deaths != 1)
    {
        std::cerr << "Kill did not update both players' scores\n";
        return 1;
    }
    Spark::EventBus bus;
    Spark::RespawnSystem respawn;
    Spark::RespawnPoint point;
    point.position = {5, 3, 2};
    point.rotation.y = 90;
    if (!respawn.Initialize() || respawn.BindSpawnPoints({point}) != 1)
        return 1;
    respawn.SetEventBus(&bus);
    int events = 0;
    auto subscription = bus.Subscribe<Spark::PlayerRespawnEvent>(
        [&](const Spark::PlayerRespawnEvent& event)
        {
            if (event.spawnX == 5 && event.spawnY == 3 && event.spawnZ == 2)
                ++events;
        });
    respawn.OnPlayerDeath("A", "Rifle", false);
    respawn.Update(respawn.GetRespawnDelay() * 0.5f);
    if (events != 0 || !respawn.IsWaitingForRespawn())
        return 1;
    respawn.Update(respawn.GetRespawnDelay());
    if (events != 1 || respawn.IsWaitingForRespawn() || !respawn.HasLastRespawnPoint() ||
        respawn.GetLastRespawnPoint().rotation.y != 90)
    {
        std::cerr << "Delayed respawn did not publish the bound point\n";
        return 1;
    }
    return 0;
}
