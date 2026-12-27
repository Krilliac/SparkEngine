/**
 * @file FPSSceneSpawns.cpp
 * @brief Convert engine scene nodes into module-owned respawn values.
 *
 * Only this adapter needs the private scene reader. The respawn timer, scoring,
 * selection and event delivery build against the public SDK.
 */
#include "GameMechanics.h"
#include <Spark/SceneManager.h>

#include <charconv>

namespace Spark
{
    std::vector<RespawnPoint> RespawnSystem::CollectAuthoredSpawnPoints(const ::SceneManager& scene)
    {
        std::vector<RespawnPoint> spawns;
        for (int i = 0; i < scene.GetNodeCount(); ++i)
        {
            const SceneNode* node = scene.GetNode(i);
            if (!node || node->type != "SpawnPoint")
            {
                continue;
            }
            const auto tag = node->properties.find("tag");
            if (tag == node->properties.end() || tag->second != "default")
            {
                continue;
            }

            int priority = 0;
            if (const auto property = node->properties.find("priority"); property != node->properties.end())
            {
                const std::string& value = property->second;
                const auto result = std::from_chars(value.data(), value.data() + value.size(), priority);
                if (result.ec != std::errc{} || result.ptr != value.data() + value.size())
                {
                    continue;
                }
            }

            RespawnPoint spawn;
            spawn.name = node->name;
            spawn.position = node->position;
            spawn.rotation = node->rotation;
            spawn.priority = priority;
            spawns.push_back(spawn);
        }
        return spawns;
    }
} // namespace Spark
