/**
 * @file WaveSpawner.cpp
 * @brief Wave-based enemy spawning with escalating difficulty
 */

#include <Spark/NativeTypes.h>
#include "Core/FPSLog.h"

#include "WaveSpawner.h"
#include "Game.h"
#include "Player.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <random>
#include <sstream>

using namespace DirectX;

namespace Spark
{

    namespace
    {
        // Used only when the loaded scene carries no SpawnPoint nodes tagged
        // wave_spawn (Assets/Scenes/level1.scene authors ten); it rings the
        // arena perimeter so a scene without wave spawns can still run waves.
        std::vector<XMFLOAT3> MakeFallbackWaveSpawnPoints()
        {
            return {
                {20.0f, 1.0f, 20.0f}, {-20.0f, 1.0f, 20.0f}, {20.0f, 1.0f, -20.0f}, {-20.0f, 1.0f, -20.0f},
                {25.0f, 1.0f, 0.0f},  {-25.0f, 1.0f, 0.0f},  {0.0f, 1.0f, 25.0f},   {0.0f, 1.0f, -25.0f},
            };
        }
    } // namespace

    WaveSpawner::WaveSpawner() = default;

    void WaveSpawner::Initialize(const std::vector<XMFLOAT3>& spawnPoints)
    {
        FPS_LOG_INFO("Initializing wave spawner with {} spawn points", spawnPoints.size());
        m_spawnPoints = spawnPoints.empty() ? MakeFallbackWaveSpawnPoints() : spawnPoints;
        m_state = WaveState::Idle;
    }

    void WaveSpawner::Start()
    {
        FPS_LOG_INFO("Wave spawner started ({} total waves)", m_totalWaves);
        m_currentWave = 0;
        m_totalEnemiesKilled = 0;
        m_state = WaveState::Countdown;
        m_countdownTimer = 3.0f; // Short initial countdown
        m_waveTransitionReady = false;
        m_waveRestRemaining = 3.0f;
    }

    void WaveSpawner::Update(float dt, size_t aliveEnemies, Game* game)
    {
        if (m_paused || m_state == WaveState::Idle || m_state == WaveState::Completed || m_state == WaveState::Failed)
            return;

        // One-shot rest countdown, armed by Start, SkipToWave and wave completion: raises
        // m_waveTransitionReady once when it expires.
        if (m_waveRestRemaining.has_value() && dt >= 0.0f)
        {
            *m_waveRestRemaining -= dt;
            if (*m_waveRestRemaining <= 0.0f)
            {
                m_waveRestRemaining.reset();
                m_waveTransitionReady = true;
            }
        }

        switch (m_state)
        {
        case WaveState::Countdown:
        {
            // Update display timer for countdown tick callbacks
            m_countdownTimer = std::max(m_countdownTimer - dt, 0.0f);
            if (m_callbacks.onCountdownTick)
                m_callbacks.onCountdownTick(m_countdownTimer);

            // The rest countdown raises m_waveTransitionReady when it expires
            if (m_waveTransitionReady)
            {
                m_waveTransitionReady = false;
                m_currentWave++;
                WaveDefinition wave = GenerateWave(m_currentWave);

                if (m_callbacks.onWaveStart)
                    m_callbacks.onWaveStart(m_currentWave, wave.announcement);

                m_enemiesAliveAtWaveStart = static_cast<int>(aliveEnemies);
                m_enemiesSpawnedThisWave = 0;
                m_enemiesKilledThisWave = 0;

                SpawnWave(wave, game);
                m_state = WaveState::InProgress;
            }
            break;
        }

        case WaveState::InProgress:
        {
            // Track kills: enemies that died since wave started
            int currentAlive = static_cast<int>(aliveEnemies);
            int totalSpawnedAndExisting = m_enemiesSpawnedThisWave + m_enemiesAliveAtWaveStart;
            m_enemiesKilledThisWave = totalSpawnedAndExisting - currentAlive;

            // Wave complete when all spawned enemies are dead
            if (aliveEnemies == 0 && m_enemiesSpawnedThisWave > 0)
            {
                FPS_LOG_INFO("Wave {} complete: {} enemies killed", m_currentWave, m_enemiesKilledThisWave);
            }
            if (aliveEnemies == 0)
            {
                m_totalEnemiesKilled += m_enemiesKilledThisWave;

                if (m_callbacks.onWaveComplete)
                    m_callbacks.onWaveComplete(m_currentWave, m_enemiesKilledThisWave);

                if (m_currentWave >= m_totalWaves)
                {
                    m_state = WaveState::Completed;
                    if (m_callbacks.onAllWavesComplete)
                        m_callbacks.onAllWavesComplete(m_totalWaves);
                }
                else
                {
                    m_state = WaveState::Countdown;
                    m_countdownTimer = m_restDuration;
                    m_waveTransitionReady = false;
                    m_waveRestRemaining = std::max(m_restDuration, 0.0f);
                }
            }
            break;
        }

        default:
            break;
        }
    }

    int WaveSpawner::SkipToWave(int waveNum)
    {
        // Clamp before subtracting: waveNum - 1 overflows for INT_MIN, and a wave past the configured total
        // would bypass the end-of-match check in Update.
        const int target = std::clamp(waveNum, 1, std::max(1, m_totalWaves));
        m_currentWave = target - 1;
        m_state = WaveState::Countdown;
        m_countdownTimer = 3.0f;
        m_waveTransitionReady = false;
        m_waveRestRemaining = 3.0f;
        return target;
    }

    void WaveSpawner::Reset()
    {
        m_state = WaveState::Idle;
        m_currentWave = 0;
        m_totalEnemiesKilled = 0;
        m_enemiesKilledThisWave = 0;
        m_enemiesSpawnedThisWave = 0;
        m_countdownTimer = 0.0f;
        m_paused = false;
    }

    bool WaveSpawner::IsBossWave() const
    {
        return (m_currentWave % 5 == 0) && m_currentWave > 0;
    }

    WaveDefinition WaveSpawner::GenerateWave(int waveNumber) const
    {
        // Composition, difficulty scaling and the per-wave enemy cap live in WaveComposition so they are
        // bounded for every input and testable without a Game.
        return WaveComposition::Compose(waveNumber, m_difficultyScale);
    }

    void WaveSpawner::SpawnWave(const WaveDefinition& wave, Game* game)
    {
        if (!game)
            return;

        size_t spawnCursor = static_cast<size_t>(std::max(0, wave.waveNumber));
        auto spawnGroup = [&](EnemyType type, int count)
        {
            for (int i = 0; i < count; ++i)
            {
                XMFLOAT3 pos = SelectTacticalSpawnPoint(game, spawnCursor++);
                auto* enemy = game->SpawnEnemy(type, pos.x, pos.y, pos.z);
                if (enemy)
                {
                    enemy->ApplyWaveScaling(wave.healthMultiplier, wave.damageMultiplier, wave.speedMultiplier);
                    m_enemiesSpawnedThisWave++;
                }
            }
        };

        FPS_LOG_INFO("Spawning wave {}: {} grunts, {} scouts, {} guards, {} heavies", wave.waveNumber, wave.gruntCount,
                     wave.scoutCount, wave.guardCount, wave.heavyCount);
        spawnGroup(EnemyType::Grunt, wave.gruntCount);
        spawnGroup(EnemyType::Scout, wave.scoutCount);
        spawnGroup(EnemyType::Guard, wave.guardCount);
        spawnGroup(EnemyType::Heavy, wave.heavyCount);
        spawnGroup(EnemyType::Sniper, wave.sniperCount);
        spawnGroup(EnemyType::Medic, wave.medicCount);

        std::string msg = "Wave " + std::to_string(wave.waveNumber) + ": spawned " +
                          std::to_string(m_enemiesSpawnedThisWave) + " enemies";
        FPS_CONSOLE(msg, "INFO");
    }

    XMFLOAT3 WaveSpawner::SelectTacticalSpawnPoint(const Game* game, size_t spawnIndex) const
    {
        if (m_spawnPoints.empty())
            return {0.0f, 1.0f, 0.0f};

        constexpr float kMinSafePlayerDistanceSq = 8.0f * 8.0f;
        const Player* player = game ? game->GetPlayer() : nullptr;
        XMFLOAT3 base = m_spawnPoints[spawnIndex % m_spawnPoints.size()];

        if (player && player->IsAlive())
        {
            const XMFLOAT3 playerPos = player->GetPosition();
            bool foundSafePoint = false;
            float furthestDistSq = -1.0f;
            XMFLOAT3 furthestPoint = base;

            for (size_t offsetIdx = 0; offsetIdx < m_spawnPoints.size(); ++offsetIdx)
            {
                const XMFLOAT3& candidate = m_spawnPoints[(spawnIndex + offsetIdx) % m_spawnPoints.size()];
                const float dx = candidate.x - playerPos.x;
                const float dz = candidate.z - playerPos.z;
                const float distSq = dx * dx + dz * dz;
                if (distSq > furthestDistSq)
                {
                    furthestDistSq = distSq;
                    furthestPoint = candidate;
                }
                if (distSq >= kMinSafePlayerDistanceSq)
                {
                    base = candidate;
                    foundSafePoint = true;
                    break;
                }
            }
            if (!foundSafePoint)
            {
                base = furthestPoint;
            }
        }

        // Deterministic golden-angle ring jitter to prevent exact stacking without popping onto the player
        const float angle = static_cast<float>(spawnIndex) * 2.3999632f;
        const float radius = 1.25f + static_cast<float>(spawnIndex % 3u) * 0.65f;
        base.x += std::cos(angle) * radius;
        base.z += std::sin(angle) * radius;
        return base;
    }

    XMFLOAT3 WaveSpawner::GetRandomSpawnPoint() const
    {
        if (m_spawnPoints.empty())
            return {0.0f, 1.0f, 0.0f};

        static std::mt19937 rng(std::random_device{}());
        std::uniform_int_distribution<size_t> dist(0, m_spawnPoints.size() - 1);

        XMFLOAT3 base = m_spawnPoints[dist(rng)];

        // Add slight random offset to avoid stacking
        std::uniform_real_distribution<float> offset(-3.0f, 3.0f);
        base.x += offset(rng);
        base.z += offset(rng);

        return base;
    }

    std::string WaveSpawner::Console_GetStatus() const
    {
        std::stringstream ss;
        ss << "=== Wave Spawner ===\n";

        const char* stateNames[] = {"Idle", "Countdown", "Spawning", "InProgress", "Completed", "Failed"};
        int stateIndex = static_cast<int>(m_state);
        constexpr int stateCount = static_cast<int>(sizeof(stateNames) / sizeof(stateNames[0]));
        const char* stateName = (stateIndex >= 0 && stateIndex < stateCount) ? stateNames[stateIndex] : "Unknown";
        ss << "State: " << stateName << "\n";
        ss << "Wave: " << m_currentWave << "/" << m_totalWaves << "\n";
        ss << "Enemies This Wave: spawned=" << m_enemiesSpawnedThisWave << " killed=" << m_enemiesKilledThisWave
           << "\n";
        ss << "Total Kills: " << m_totalEnemiesKilled << "\n";
        ss << "Difficulty Scale: " << m_difficultyScale << "\n";
        ss << "Wave Spawn Points: " << m_spawnPoints.size();
        if (!m_spawnPoints.empty())
        {
            const auto& first = m_spawnPoints.front();
            ss << "; first (" << std::fixed << std::setprecision(1) << first.x << ", " << first.y << ", " << first.z
               << ")";
        }
        ss << "\n";

        if (m_state == WaveState::Countdown)
            ss << "Next wave in: " << m_countdownTimer << "s\n";
        if (IsBossWave())
            ss << "*** BOSS WAVE ***\n";

        return ss.str();
    }

} // namespace Spark
