/**
 * @file EventResponseSystem.cpp
 * @brief Implementation of the data-driven event response rule engine
 */

#include "EventResponseSystem.h"
#include "Audio/AudioEngine.h"
#include "Core/EngineContext.h"
#include "Engine/Dialogue/DialogueSystem.h"
#include "Engine/ECS/Components.h"
#include "Graphics/WeatherSystem.h"
#include "Physics/PhysicsSystem.h"
#include "Utils/JsonUtils.h"
#include "Utils/LogMacros.h"
#include "Utils/SparkConsole.h"
#include "Utils/Validate.h"
#include "Utils/ScopeGuard.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <entt/entt.hpp>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#ifdef _WIN32
#include <Windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace Spark::Gameplay
{
    namespace
    {
        constexpr uint32_t kNullEntityId = static_cast<uint32_t>(entt::null);

        bool FitsFloat(double value)
        {
            return std::isfinite(value) && std::abs(value) <= (std::numeric_limits<float>::max)();
        }

        std::optional<float> Number(const GameplayAction& action, size_t index)
        {
            if (index >= action.params.size())
            {
                return std::nullopt;
            }
            const auto& param = action.params[index];
            if (std::holds_alternative<std::monostate>(param) || std::holds_alternative<std::string>(param) ||
                std::holds_alternative<bool>(param))
            {
                return std::nullopt;
            }
            const double value = ActionParamToDouble(param);
            if (!FitsFloat(value))
            {
                return std::nullopt;
            }
            return static_cast<float>(value);
        }

        std::optional<DirectX::XMFLOAT3> VectorParam(const GameplayAction& action, size_t offset = 0)
        {
            const auto x = Number(action, offset);
            const auto y = Number(action, offset + 1);
            const auto z = Number(action, offset + 2);
            if (!x || !y || !z)
            {
                return std::nullopt;
            }
            return DirectX::XMFLOAT3{*x, *y, *z};
        }

        entt::entity Target(::World& world, uint32_t contextEntity, const ActionParam* param)
        {
            if (!param || std::holds_alternative<std::monostate>(*param))
            {
                return static_cast<entt::entity>(contextEntity);
            }
            if (const auto* name = std::get_if<std::string>(param))
            {
                for (auto entity : world.GetEntitiesWith<NameComponent>())
                {
                    if (world.GetComponent<NameComponent>(entity)->name == *name)
                    {
                        return entity;
                    }
                }
                return entt::null;
            }
            const double id = ActionParamToDouble(*param);
            if (std::holds_alternative<bool>(*param) || !std::isfinite(id) || id < 0 || id > UINT32_MAX ||
                id != std::trunc(id))
            {
                return entt::null;
            }
            return static_cast<entt::entity>(id == 0 || id == kNullEntityId ? contextEntity
                                                                            : static_cast<uint32_t>(id));
        }

        PhysicsBody* LiveBody(IEngineContext* context, const RigidBodyComponent& rigid)
        {
            // As in PhysicsUpdateSystem, check membership before dereferencing an opaque handle.
            auto* body = rigid.physicsBodyHandle.As<PhysicsBody>();
            auto* physics = context && body ? context->GetPhysics() : nullptr;
            if (physics &&
                std::ranges::any_of(physics->GetBodies(), [body](const auto& p) { return p.get() == body; }) &&
                body->GetOwningSystem() == physics && body->GetJoltBodyID() != UINT32_MAX)
            {
                return body;
            }
            return nullptr;
        }

        void ApplyPhysicsAction(IEngineContext* context, RigidBodyComponent& rigid, ActionType type,
                                const DirectX::XMFLOAT3& vector)
        {
            if (rigid.type != RigidBodyComponent::Type::Dynamic)
            {
                return;
            }
            if (auto* body = LiveBody(context, rigid))
            {
                if (type == ActionType::ApplyForce)
                {
                    body->ApplyForce(vector);
                }
                else
                {
                    body->ApplyImpulse(vector);
                }
                return;
            }
            // Without a simulation clock, integrate a force over one unit of time.
            const double mass = rigid.mass;
            if (!std::isfinite(mass) || mass <= 0)
            {
                return;
            }
            auto& v = rigid.linearVelocity;
            const double x = v.x + vector.x / mass;
            const double y = v.y + vector.y / mass;
            const double z = v.z + vector.z / mass;
            if (FitsFloat(x) && FitsFloat(y) && FitsFloat(z))
            {
                v = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
            }
        }

        void SetWeatherAction(IEngineContext& context, const GameplayAction& action)
        {
            // The SDK omits Cloudy, so its preset values differ from the renderer's enum.
            constexpr std::array types = {WeatherType::Clear, WeatherType::Rain, WeatherType::Snow, WeatherType::Fog,
                                          WeatherType::Storm};
            const auto preset = Number(action, 0);
            const auto intensity = action.params.size() > 1 ? Number(action, 1) : std::optional{-1.0f};
            const auto duration = action.params.size() > 2 ? Number(action, 2) : std::optional{3.0f};
            if (!preset || *preset < 0 || *preset >= static_cast<float>(types.size()) ||
                *preset != std::trunc(*preset) || !intensity || !duration || *duration < 0)
            {
                return;
            }
            const auto index = static_cast<uint32_t>(*preset);
            if (auto* service = context.GetWeatherService())
            {
                service->SetWeather(static_cast<WeatherPreset>(index), *intensity, *duration);
            }
            else if (auto* weather = context.GetWeather())
            {
                weather->SetWeather(types[index], *intensity, *duration);
            }
        }

        std::optional<std::string> ReadRulesFile(const std::string& path, size_t maxBytes)
        {
#ifdef _WIN32
            const HANDLE handle =
                ::CreateFileW(std::filesystem::path(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (handle == nullptr || handle == INVALID_HANDLE_VALUE)
            {
                return std::nullopt;
            }
            const auto closeHandle = Spark::MakeScopeExit([handle]() noexcept { ::CloseHandle(handle); });

            BY_HANDLE_FILE_INFORMATION info{};
            LARGE_INTEGER size{};
            if (::GetFileType(handle) != FILE_TYPE_DISK || !::GetFileInformationByHandle(handle, &info) ||
                (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0 ||
                !::GetFileSizeEx(handle, &size) || size.QuadPart < 0 ||
                static_cast<unsigned long long>(size.QuadPart) > maxBytes)
            {
                return std::nullopt;
            }

            std::string text(static_cast<size_t>(size.QuadPart), '\0');
            size_t offset = 0;
            while (offset < text.size())
            {
                const DWORD request = static_cast<DWORD>(std::min<size_t>(text.size() - offset, 64 * 1024));
                DWORD read = 0;
                if (!::ReadFile(handle, text.data() + offset, request, &read, nullptr) || read == 0)
                {
                    return std::nullopt;
                }
                offset += read;
            }

            char extra = 0;
            DWORD extraRead = 0;
            if (!::ReadFile(handle, &extra, 1, &extraRead, nullptr))
            {
                if (::GetLastError() != ERROR_HANDLE_EOF)
                {
                    return std::nullopt;
                }
            }
            else if (extraRead != 0)
            {
                return std::nullopt;
            }

            BY_HANDLE_FILE_INFORMATION after{};
            if (!::GetFileInformationByHandle(handle, &after) ||
                after.dwVolumeSerialNumber != info.dwVolumeSerialNumber ||
                after.nFileIndexHigh != info.nFileIndexHigh || after.nFileIndexLow != info.nFileIndexLow ||
                after.nFileSizeHigh != info.nFileSizeHigh || after.nFileSizeLow != info.nFileSizeLow ||
                ::CompareFileTime(&after.ftLastWriteTime, &info.ftLastWriteTime) != 0)
            {
                return std::nullopt;
            }
            return text;
#else
            const int handle = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
            if (handle < 0)
            {
                return std::nullopt;
            }
            const auto closeHandle = Spark::MakeScopeExit([handle]() noexcept { ::close(handle); });

            struct stat info
            {
            };
            if (::fstat(handle, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size < 0 ||
                static_cast<unsigned long long>(info.st_size) > maxBytes)
            {
                return std::nullopt;
            }

            std::string text(static_cast<size_t>(info.st_size), '\0');
            size_t offset = 0;
            while (offset < text.size())
            {
                const ssize_t read = ::read(handle, text.data() + offset, text.size() - offset);
                if (read < 0 && errno == EINTR)
                {
                    continue;
                }
                if (read <= 0)
                {
                    return std::nullopt;
                }
                offset += static_cast<size_t>(read);
            }

            char extra = 0;
            for (;;)
            {
                const ssize_t read = ::read(handle, &extra, 1);
                if (read < 0 && errno == EINTR)
                {
                    continue;
                }
                if (read > 0)
                {
                    return std::nullopt;
                }
                if (read < 0)
                {
                    return std::nullopt;
                }
                break;
            }

            struct stat after
            {
            };
            if (::fstat(handle, &after) != 0 || after.st_dev != info.st_dev || after.st_ino != info.st_ino ||
                after.st_size != info.st_size ||
#if defined(__APPLE__)
                after.st_mtimespec.tv_sec != info.st_mtimespec.tv_sec ||
                after.st_mtimespec.tv_nsec != info.st_mtimespec.tv_nsec
#else
                after.st_mtim.tv_sec != info.st_mtim.tv_sec || after.st_mtim.tv_nsec != info.st_mtim.tv_nsec
#endif
            )
            {
                return std::nullopt;
            }
            return text;
#endif
        }
    } // namespace

    EventResponseSystem& EventResponseSystem::GetInstance()
    {
        static EventResponseSystem instance;
        return instance;
    }

    IEngineContext* EventResponseSystem::Context() const
    {
        return m_context ? m_context : EngineContext::Get();
    }

    ::World* EventResponseSystem::BoundWorld() const
    {
        if (m_world)
        {
            return m_world;
        }
        auto* context = Context();
        return context ? context->GetWorld() : nullptr;
    }

    void EventResponseSystem::SetEngineContext(IEngineContext* context)
    {
        m_playbacks.clear();
        m_context = context;
    }

    void EventResponseSystem::RegisterCustomAction(const std::string& actionName, CustomActionCallback callback)
    {
        if (!actionName.empty() && callback)
        {
            m_customActions.insert_or_assign(actionName, std::move(callback));
        }
    }

    void EventResponseSystem::UnregisterCustomAction(const std::string& actionName)
    {
        m_customActions.erase(actionName);
    }

    void EventResponseSystem::Initialize()
    {
        if (m_initialized)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Game,
                           "EventResponseSystem::Initialize called while already initialized");
            return;
        }

        SPARK_LOG_INFO(Spark::LogCategory::Game, "EventResponseSystem::Initialize — subscribing to events");
        SubscribeToEvents();
        m_initialized = true;

        auto& console = SimpleConsole::GetInstance();
        console.LogInfo("[EventResponseSystem] Initialized");
    }

    void EventResponseSystem::Shutdown()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Game,
                       "EventResponseSystem::Shutdown — %zu rules, %zu pending delayed actions", m_rules.size(),
                       m_delayedActions.size());
        UnsubscribeFromEvents();
        m_rules.clear();
        m_delayedActions.clear();
        m_timers.clear();
        m_totalFired = 0;
        m_world = nullptr;
        SetEngineContext(nullptr);
        m_customActions.clear();
        m_actionCounts.fill(0);
        m_lastPlayedSound.clear();
        m_lastStoppedSound.clear();
        m_activeDialogue.clear();
        m_initialized = false;
    }

    void EventResponseSystem::Update(float deltaTime)
    {
        // Collect triggered timer rule names first so rule actions that add/remove rules
        // cannot invalidate m_timers iterators (S4-HIGH-01).
        std::vector<std::string> firedTimers;
        for (auto& [ruleName, timer] : m_timers)
        {
            timer.elapsed += deltaTime;
            if (timer.elapsed >= timer.interval)
            {
                timer.elapsed -= timer.interval;
                firedTimers.push_back(ruleName);
            }
        }
        for (const auto& ruleName : firedTimers)
        {
            EvaluateRules(EventTriggerType::OnTimer, ruleName, kNullEntityId);
        }

        // Extract due delayed action batches before executing so nested Delay actions
        // pushing onto m_delayedActions never invalidate iterators (S4-HIGH-01).
        std::vector<DelayedActionBatch> dueBatches;
        for (auto it = m_delayedActions.begin(); it != m_delayedActions.end();)
        {
            it->remainingSeconds -= deltaTime;
            if (it->remainingSeconds <= 0.0f)
            {
                dueBatches.push_back(std::move(*it));
                it = m_delayedActions.erase(it);
            }
            else
            {
                ++it;
            }
        }
        for (const auto& batch : dueBatches)
        {
            ExecuteActions(batch.actions, batch.contextEntity);
        }
    }

    // ========================================================================
    // Rule Management
    // ========================================================================

    void EventResponseSystem::AddRule(EventResponseRule rule)
    {
        SPARK_LOG_DEBUG(Spark::LogCategory::Game, "EventResponseSystem::AddRule '%s' trigger=%d", rule.name.c_str(),
                        static_cast<int>(rule.trigger));
        SPARK_WARN_IF(Spark::LogCategory::Game, rule.name.empty(), "Adding rule with empty name");

        // Set up timer state for OnTimer rules
        if (rule.trigger == EventTriggerType::OnTimer)
        {
            float interval = 1.0f;
            try
            {
                interval = std::stof(rule.triggerParam);
            }
            catch (const std::exception& e)
            {
                SPARK_LOG_WARN(Spark::LogCategory::Game,
                               "EventResponseSystem: invalid timer interval '%s' for rule '%s': %s",
                               rule.triggerParam.c_str(), rule.name.c_str(), e.what());
                interval = 1.0f;
            }
            m_timers[rule.name] = TimerState{interval, 0.0f};
        }

        // Fire OnStart rules immediately
        if (rule.trigger == EventTriggerType::OnStart && rule.enabled)
        {
            ExecuteActions(rule.actions, rule.sourceEntityId);
            ++m_totalFired;
            if (rule.oneShot)
            {
                return; // Don't store one-shot OnStart rules after firing
            }
        }

        m_rules.push_back(std::move(rule));
    }

    void EventResponseSystem::RemoveRule(const std::string& name)
    {
        std::erase_if(m_rules, [&name](const EventResponseRule& r) { return r.name == name; });
        m_timers.erase(name);
    }

    void EventResponseSystem::SetRuleEnabled(const std::string& name, bool enabled)
    {
        for (auto& rule : m_rules)
        {
            if (rule.name == name)
            {
                rule.enabled = enabled;
                break;
            }
        }
    }

    void EventResponseSystem::ClearRules()
    {
        m_rules.clear();
        m_timers.clear();
        m_delayedActions.clear();
    }

    // ========================================================================
    // Event Subscription
    // ========================================================================

    void EventResponseSystem::SubscribeToEvents()
    {
        auto& bus = EventBus::Global();

        m_subscriptions.push_back(bus.Subscribe<TriggerEnterEvent>(
            [this](const TriggerEnterEvent& e)
            { EvaluateRules(EventTriggerType::OnTriggerEnter, std::to_string(e.triggerId), e.entityId); }));

        m_subscriptions.push_back(bus.Subscribe<TriggerExitEvent>(
            [this](const TriggerExitEvent& e)
            { EvaluateRules(EventTriggerType::OnTriggerExit, std::to_string(e.triggerId), e.entityId); }));

        m_subscriptions.push_back(bus.Subscribe<EntityDamagedEvent>(
            [this](const EntityDamagedEvent& e)
            { EvaluateRules(EventTriggerType::OnDamaged, e.damageSource, e.entityId); }));

        m_subscriptions.push_back(bus.Subscribe<EntityKilledEvent>(
            [this](const EntityKilledEvent& e) { EvaluateRules(EventTriggerType::OnKilled, e.cause, e.entityId); }));

        m_subscriptions.push_back(bus.Subscribe<ItemPickedUpEvent>(
            [this](const ItemPickedUpEvent& e)
            { EvaluateRules(EventTriggerType::OnItemPickup, std::to_string(e.itemDefId), e.entityId); }));

        m_subscriptions.push_back(bus.Subscribe<InputActionEvent>(
            [this](const InputActionEvent& e)
            {
                auto triggerType = e.pressed ? EventTriggerType::OnKeyPress : EventTriggerType::OnKeyRelease;
                EvaluateRules(triggerType, e.actionName, kNullEntityId);
            }));

        m_subscriptions.push_back(bus.Subscribe<CollisionEvent>(
            [this](const CollisionEvent& e)
            { EvaluateRules(EventTriggerType::OnCollision, std::to_string(e.entityB), e.entityA); }));

        m_subscriptions.push_back(bus.Subscribe<QuestCompletedEvent>(
            [this](const QuestCompletedEvent& e)
            { EvaluateRules(EventTriggerType::OnQuestComplete, e.questName, e.entityId); }));

        m_subscriptions.push_back(bus.Subscribe<WeatherChangedEvent>(
            [this](const WeatherChangedEvent& e)
            { EvaluateRules(EventTriggerType::OnWeatherChange, std::to_string(e.newType), kNullEntityId); }));

        m_subscriptions.push_back(bus.Subscribe<TimeOfDayChangedEvent>(
            [this](const TimeOfDayChangedEvent& e) {
                EvaluateRules(EventTriggerType::OnTimeOfDay, std::to_string(static_cast<int>(e.currentHour)),
                              kNullEntityId);
            }));

        m_subscriptions.push_back(bus.Subscribe<EntityCreatedEvent>(
            [this](const EntityCreatedEvent& e) { EvaluateRules(EventTriggerType::OnEntityCreated, "", e.entityId); }));

        m_subscriptions.push_back(bus.Subscribe<EntityDestroyedEvent>(
            [this](const EntityDestroyedEvent& e)
            { EvaluateRules(EventTriggerType::OnEntityDestroyed, "", e.entityId); }));
    }

    void EventResponseSystem::UnsubscribeFromEvents()
    {
        m_subscriptions.clear(); // RAII handles release via SubscriptionHandle
    }

    // ========================================================================
    // Rule Evaluation
    // ========================================================================

    void EventResponseSystem::EvaluateRules(EventTriggerType trigger, const std::string& triggerParam,
                                            uint32_t contextEntity)
    {
        // Snapshot rules before executing actions so re-entrant AddRule/RemoveRule/ClearRules
        // cannot invalidate m_rules references (S4-HIGH-01).
        const auto rulesSnapshot = m_rules;
        std::vector<std::string> toDisable;

        for (const auto& rule : rulesSnapshot)
        {
            if (!rule.enabled || rule.trigger != trigger)
            {
                continue;
            }

            // For entity-specific rules, check the source entity matches.
            // Both 0 (legacy JSON default) and entt::null indicate a global rule (S4-MED-05).
            if (rule.sourceEntityId != 0 && rule.sourceEntityId != kNullEntityId &&
                rule.sourceEntityId != contextEntity)
            {
                continue;
            }

            // For OnTimer, match by rule name (triggerParam == rule name from timer map)
            if (trigger == EventTriggerType::OnTimer && rule.name != triggerParam)
            {
                continue;
            }

            // For keyed triggers, match the trigger parameter
            if (trigger == EventTriggerType::OnKeyPress || trigger == EventTriggerType::OnKeyRelease ||
                trigger == EventTriggerType::OnCustom)
            {
                if (!rule.triggerParam.empty() && rule.triggerParam != triggerParam)
                {
                    continue;
                }
            }

            // Evaluate conditions (skip if no conditions defined)
            if (!rule.conditions.IsEmpty())
            {
                auto* world = BoundWorld();
                if (world)
                {
                    bool conditionsPassed =
                        ConditionSystem::GetInstance().Evaluate(rule.conditions, contextEntity, *world);
                    if (!conditionsPassed)
                    {
                        continue;
                    }
                }
                // If no World available, skip condition check (fire unconditionally)
            }

            // All checks passed — fire the rule
            ExecuteActions(rule.actions, contextEntity);
            ++m_totalFired;

            if (rule.oneShot)
            {
                toDisable.push_back(rule.name);
            }
        }

        for (const auto& name : toDisable)
        {
            SetRuleEnabled(name, false);
        }
    }

    // ========================================================================
    // Action Execution
    // ========================================================================

    void EventResponseSystem::ExecuteActions(const std::vector<GameplayAction>& actions, uint32_t contextEntity)
    {
        for (size_t i = 0; i < actions.size(); ++i)
        {
            if (!ExecuteSingleAction(actions[i], contextEntity, actions, i))
            {
                break; // Delay action defers remaining actions
            }
        }
    }

    bool EventResponseSystem::ExecuteSingleAction(const GameplayAction& action, uint32_t contextEntity,
                                                  const std::vector<GameplayAction>& allActions, size_t actionIndex)
    {
        auto& console = SimpleConsole::GetInstance();
        // The parameter readers live with the rule file format (EventResponseRules.cpp). They
        // read uint32 parameters (the documented entity-id kind; the old lambdas returned 0
        // for them) and give 0 for a double outside int64 instead of an undefined conversion.
        const auto getStr = &ActionParamToString;
        const auto getDbl = &ActionParamToDouble;
        const auto getInt = [](const ActionParam& param) -> int64_t
        {
            if (const auto* flag = std::get_if<bool>(&param))
            {
                return *flag ? 1 : 0;
            }
            return ActionParamToInt64(param);
        };

        if (action.type >= ActionType::Count)
        {
            return true;
        }
        ++m_actionCounts[static_cast<size_t>(action.type)];
        const auto& params = action.params;
        auto* context = Context();

        switch (action.type)
        {
        case ActionType::ShowMessage:
        {
            std::string msg = action.params.empty() ? "(empty)" : getStr(action.params[0]);
            console.LogInfo("[EventResponse] Message: " + msg);
            break;
        }
        case ActionType::PlaySound:
        case ActionType::StopSound:
        {
            const auto name = params.empty() ? "" : getStr(params.front());
            if (name.empty())
            {
                break;
            }
            auto* audio = context ? context->GetAudio() : nullptr;
            if (action.type == ActionType::PlaySound)
            {
                m_lastPlayedSound = name;
                if (audio)
                {
                    if (auto* source = audio->PlaySound(name))
                    {
                        m_playbacks[name] = {source, source->Generation};
                    }
                }
            }
            else
            {
                m_lastStoppedSound = name;
                if (auto it = m_playbacks.find(name); it != m_playbacks.end())
                {
                    const auto playback = it->second;
                    m_playbacks.erase(it);
                    if (audio && audio->IsSourceLive(playback.source, playback.generation))
                    {
                        audio->StopSound(playback.source);
                    }
                }
            }
            break;
        }
        case ActionType::PlayAnimation:
        {
            std::string anim = action.params.empty() ? "" : getStr(action.params[0]);
            console.LogInfo("[EventResponse] PlayAnimation: " + anim);
            break;
        }
        case ActionType::SpawnEntity:
        {
            auto* world = BoundWorld();
            const auto position =
                params.size() > 1 ? VectorParam(action, 1) : std::optional{DirectX::XMFLOAT3{0, 0, 0}};
            if (world && position)
            {
                const auto name = params.empty() ? "" : getStr(params.front());
                const auto entity = world->CreateEntity(name.empty() ? "Entity" : name);
                world->AddComponent<Transform>(entity).position = *position;
            }
            break;
        }
        case ActionType::DestroyEntity:
        case ActionType::EnableEntity:
        case ActionType::DisableEntity:
        {
            auto* world = BoundWorld();
            if (!world)
            {
                break;
            }
            // Preserve the typed uint32 entity-id form. A lone bool or integer toggles the context entity.
            const bool flagOnly =
                action.type == ActionType::EnableEntity && params.size() == 1 &&
                (std::holds_alternative<bool>(params.front()) || std::holds_alternative<int64_t>(params.front()) ||
                 (std::holds_alternative<double>(params.front()) &&
                  (getDbl(params.front()) == 0 || getDbl(params.front()) == 1)));
            const auto target = Target(*world, contextEntity, params.empty() || flagOnly ? nullptr : &params.front());
            if (!world->GetRegistry().valid(target))
            {
                break;
            }
            if (action.type == ActionType::DestroyEntity)
            {
                world->DestroyEntity(target);
                break;
            }
            bool active = action.type == ActionType::EnableEntity;
            if (active && (flagOnly || params.size() >= 2))
            {
                const size_t index = flagOnly ? 0 : 1;
                if (const auto* flag = std::get_if<bool>(&params[index]))
                {
                    active = *flag;
                }
                else if (auto value = Number(action, index))
                {
                    active = *value != 0;
                }
                else
                {
                    break;
                }
            }
            world->GetRegistry().get_or_emplace<ActiveComponent>(target).active = active;
            if (auto* mesh = world->GetComponent<MeshRenderer>(target))
            {
                mesh->visible = active;
            }
            break;
        }
        case ActionType::SetPosition:
        case ActionType::MoveToward:
        case ActionType::TeleportEntity:
        case ActionType::RotateEntity:
        {
            auto* world = BoundWorld();
            const bool explicitTarget = action.type == ActionType::TeleportEntity && params.size() == 4;
            const auto vector = VectorParam(action, explicitTarget ? 1 : 0);
            if (!world || !vector)
            {
                break;
            }
            const auto entity = Target(*world, contextEntity, explicitTarget ? &params.front() : nullptr);
            auto* transform = world->GetRegistry().try_get<Transform>(entity);
            if (!transform)
            {
                break;
            }
            auto& position = transform->position;
            if (action.type == ActionType::MoveToward)
            {
                const auto step = Number(action, 3);
                const double dx = static_cast<double>(vector->x) - position.x;
                const double dy = static_cast<double>(vector->y) - position.y;
                const double dz = static_cast<double>(vector->z) - position.z;
                const double distance = std::hypot(dx, dy, dz);
                if (!step || *step <= 0 || !std::isfinite(distance) || distance == 0)
                {
                    break;
                }
                const double fraction = (std::min)(1.0, *step / distance);
                const auto interpolate = [fraction](double start, double end)
                { return static_cast<float>(std::lerp(start, end, fraction)); };
                position = {interpolate(position.x, vector->x), interpolate(position.y, vector->y),
                            interpolate(position.z, vector->z)};
            }
            else if (action.type == ActionType::RotateEntity)
            {
                transform->rotation = *vector;
            }
            else
            {
                position = *vector;
            }
            if (auto* mesh = world->GetComponent<MeshRenderer>(entity))
            {
                mesh->worldMatrixDirty = true;
            }
            if (action.type == ActionType::TeleportEntity)
            {
                if (auto* rigid = world->GetComponent<RigidBodyComponent>(entity))
                {
                    rigid->linearVelocity = {0, 0, 0};
                    rigid->angularVelocity = {0, 0, 0};
                    if (auto* body = LiveBody(context, *rigid))
                    {
                        body->SetTransform(transform->GetLocalMatrix());
                        body->SetLinearVelocity({0, 0, 0});
                        body->SetAngularVelocity({0, 0, 0});
                    }
                }
            }
            break;
        }
        case ActionType::ApplyForce:
        case ActionType::ApplyImpulse:
        {
            auto* world = BoundWorld();
            const auto vector = VectorParam(action);
            if (world && vector)
            {
                if (auto* rigid =
                        world->GetRegistry().try_get<RigidBodyComponent>(static_cast<entt::entity>(contextEntity)))
                {
                    ApplyPhysicsAction(context, *rigid, action.type, *vector);
                }
            }
            break;
        }
        case ActionType::SetHealth:
        case ActionType::DealDamage:
        case ActionType::HealEntity:
        {
            auto* world = BoundWorld();
            const auto amount = Number(action, 0);
            if (!world || !amount)
            {
                break;
            }
            auto* health = world->GetRegistry().try_get<HealthComponent>(static_cast<entt::entity>(contextEntity));
            if (!health || !std::isfinite(health->maxHealth) || health->maxHealth < 0)
            {
                break;
            }
            if (action.type == ActionType::SetHealth)
            {
                health->SetHealth(std::clamp(*amount, 0.0f, health->maxHealth));
            }
            else if (*amount > 0 && action.type == ActionType::DealDamage)
            {
                health->TakeDamage(*amount);
            }
            else if (*amount > 0)
            {
                health->Heal(*amount);
            }
            break;
        }
        case ActionType::ShowDialogue:
        {
            const auto name = params.empty() ? "" : getStr(params.front());
            if (!name.empty())
            {
                auto* dialogue = context ? context->GetDialogue() : nullptr;
                if (!dialogue || dialogue->StartConversation(name))
                {
                    m_activeDialogue = name;
                }
            }
            break;
        }
        case ActionType::SetWeather:
        {
            if (context)
            {
                SetWeatherAction(*context, action);
            }
            break;
        }
        case ActionType::Custom:
        {
            const auto name = params.empty() ? "" : getStr(params.front());
            if (auto it = m_customActions.find(name); it != m_customActions.end())
            {
                // A callback can unregister or replace itself.
                auto callback = it->second;
                callback(action, contextEntity);
            }
            break;
        }
        case ActionType::SetTimeOfDay:
        {
            double hour = action.params.empty() ? 12.0 : getDbl(action.params[0]);
            console.LogInfo("[EventResponse] SetTimeOfDay: " + std::to_string(hour));
            break;
        }
        case ActionType::SetWorldVariable:
        {
            std::string varName = action.params.size() > 0 ? getStr(action.params[0]) : "";
            int64_t value = action.params.size() > 1 ? getInt(action.params[1]) : 0;
            ConditionSystem::GetInstance().SetVariable(varName, value);
            console.LogInfo("[EventResponse] SetWorldVariable: " + varName + " = " + std::to_string(value));
            break;
        }
        case ActionType::SetWorldFlag:
        {
            std::string flagName = action.params.size() > 0 ? getStr(action.params[0]) : "";
            bool value = action.params.size() > 1 ? (getInt(action.params[1]) != 0) : true;
            ConditionSystem::GetInstance().SetFlag(flagName, value);
            console.LogInfo("[EventResponse] SetWorldFlag: " + flagName + " = " + (value ? "true" : "false"));
            break;
        }
        case ActionType::Delay:
        {
            double seconds = action.params.empty() ? 1.0 : getDbl(action.params[0]);
            // Defer remaining actions
            if (actionIndex + 1 < allActions.size())
            {
                DelayedActionBatch batch;
                batch.remainingSeconds = static_cast<float>(seconds);
                batch.contextEntity = contextEntity;
                batch.actions.assign(allActions.begin() + static_cast<ptrdiff_t>(actionIndex) + 1, allActions.end());
                m_delayedActions.push_back(std::move(batch));
            }
            return false; // Stop processing further actions in this batch
        }
        case ActionType::FireCustomEvent:
        {
            std::string evtName = action.params.empty() ? "" : getStr(action.params[0]);
            FireCustomEvent(evtName, contextEntity);
            break;
        }
        default:
            break;
        }

        return true; // Continue to next action
    }

    void EventResponseSystem::FireCustomEvent(const std::string& eventName, uint32_t sourceEntity)
    {
        // A rule action can fire a custom event that fires the same rule again; a rules file
        // that closes that loop recursed until the stack overflowed.
        if (m_customEventDepth >= kMaxCustomEventDepth)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Game,
                           "EventResponseSystem: dropped custom event '%s' nested %u events deep", eventName.c_str(),
                           m_customEventDepth);
            return;
        }

        struct DepthScope
        {
            uint32_t& depth;
            explicit DepthScope(uint32_t& counter) : depth(counter) { ++depth; }
            ~DepthScope() { --depth; }
            DepthScope(const DepthScope&) = delete;
            DepthScope& operator=(const DepthScope&) = delete;
        };
        const DepthScope scope(m_customEventDepth);
        EvaluateRules(EventTriggerType::OnCustom, eventName, sourceEntity);
    }

    // ========================================================================
    // JSON Serialization (the format lives in EventResponseRules.cpp)
    // ========================================================================

    bool EventResponseSystem::SaveToJson(const std::string& path) const
    {
        SPARK_LOG_INFO(Spark::LogCategory::Game, "EventResponseSystem::SaveToJson — saving %zu rules to '%s'",
                       m_rules.size(), path.c_str());
        std::ofstream file(path);
        if (!file.is_open())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Game, "SaveToJson: failed to open file '%s'", path.c_str());
            return false;
        }

        WriteEventResponseRules(file, m_rules);
        return true;
    }

    bool EventResponseSystem::LoadFromJson(const std::string& path)
    {
        const size_t maxBytes = Spark::Json::JsonLimits{}.maxBytes;
        const auto text = ReadRulesFile(path, maxBytes);
        if (!text)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Game, "LoadFromJson: failed to open or read regular file '%s'",
                            path.c_str());
            return false;
        }

        std::vector<EventResponseRule> rules;
        if (!ParseEventResponseRules(*text, rules, path))
        {
            return false;
        }

        m_rules.clear();
        m_timers.clear();
        m_delayedActions.clear();
        for (auto& rule : rules)
        {
            AddRule(std::move(rule));
        }

        SPARK_LOG_INFO(Spark::LogCategory::Game, "EventResponseSystem::LoadFromJson — loaded %zu rules from '%s'",
                       m_rules.size(), path.c_str());
        return true;
    }

} // namespace Spark::Gameplay
