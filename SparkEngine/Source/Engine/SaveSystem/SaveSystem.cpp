/**
 * @file SaveSystem.cpp
 * @brief Transactional, versioned binary save/load system implementation
 */

#include "SaveSystem.h"
#include "SaveFileCodec.h"
#include "Utils/SaveFileDurability.h"
#include "../../Core/Reflection.h"
#include "../../Utils/Assert.h"
#include "../../Utils/EventBus.h"
#include "../../Utils/FileUtils.h"
#include "../../Utils/Validate.h"
#include "Utils/LocalFileCache.h"
#include <charconv>
#include <cmath>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <algorithm>
#include <cerrno>
#include <limits>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <unordered_set>

namespace fs = std::filesystem;

namespace Spark
{

    // ============================================================================
    // Save/Load events published on the global EventBus
    // ============================================================================

    /// @brief Published on the global EventBus before serialization begins.
    struct SaveBeginEvent
    {
        std::string slotName;
    };
    /// @brief Published on the global EventBus after a successful save.
    struct SaveCompleteEvent
    {
        std::string slotName;
        bool success = false;
    };
    /// @brief Published on the global EventBus before deserialization begins.
    struct LoadBeginEvent
    {
        std::string slotName;
    };
    /// @brief Published on the global EventBus after a load attempt (success or failure).
    struct LoadCompleteEvent
    {
        std::string slotName;
        bool success = false;
    };

    namespace
    {
        /// Suffix of the retained last-good copy written next to each slot file.
        constexpr const char* kSaveBackupSuffix = ".bak";

        // Keep save paths strictly UTF-8 on Windows, with no legacy code-page fallback.
        fs::path NativeSavePath(const std::string& path)
        {
            return fs::path(std::u8string(path.begin(), path.end()));
        }

        bool IsAsciiSlotChar(char c) noexcept
        {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        }

        bool IsConfinedSaveDirectory(const std::string& saveDir) noexcept
        {
            if (saveDir.empty() || SaveFileDurability::HasControlOrNullChars(saveDir))
            {
                return false;
            }
            try
            {
                const fs::path dirPath = NativeSavePath(saveDir);
                if (SaveFileDurability::HasUnsafePathComponents(dirPath, /*rejectTraversalSegments=*/true))
                {
                    return false;
                }
                if (SaveFileDurability::PathContainsLinkOrReparseEscape(dirPath))
                {
                    return false;
                }
                return true;
            }
            catch (...)
            {
                return false;
            }
        }

        bool IsConfinedSaveFilePath(const std::string& filepath) noexcept
        {
            if (filepath.empty() || SaveFileDurability::HasControlOrNullChars(filepath))
            {
                return false;
            }
            try
            {
                const fs::path nativePath = NativeSavePath(filepath);
                if (SaveFileDurability::HasUnsafePathComponents(nativePath, /*rejectTraversalSegments=*/true))
                {
                    return false;
                }
                if (SaveFileDurability::PathContainsLinkOrReparseEscape(nativePath))
                {
                    return false;
                }
                return true;
            }
            catch (...)
            {
                return false;
            }
        }

        bool ValidateLiveWorldPersistedFloats(World& world)
        {
            auto isFinite3 = [](const XMFLOAT3& v)
            { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
            auto isFinite4 = [](const XMFLOAT4& v)
            { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w); };

            auto& registry = world.GetRegistry();
            const auto& componentFactory = Spark::ComponentFactory::Get();
            const auto& typeRegistry = Spark::TypeRegistry::Get();
            const auto& serializerRegistry = ComponentSerializerRegistry::GetInstance();
            const auto& saveSys = SaveSystem::GetInstance();

            auto&& entityStorage = registry.storage<entt::entity>();
            for (auto&& [entity] : entityStorage.each())
            {
                if (const auto* t = world.GetComponent<Transform>(entity))
                {
                    if (!isFinite3(t->position) || !isFinite3(t->rotation) || !isFinite3(t->scale))
                    {
                        return false;
                    }
                }
                if (const auto* h = world.GetComponent<HealthComponent>(entity))
                {
                    if (!std::isfinite(h->health) || !std::isfinite(h->maxHealth))
                    {
                        return false;
                    }
                }
                if (const auto* rb = world.GetComponent<RigidBodyComponent>(entity))
                {
                    if (!std::isfinite(rb->mass) || !std::isfinite(rb->friction) || !std::isfinite(rb->restitution) ||
                        !std::isfinite(rb->linearDamping) || !std::isfinite(rb->angularDamping) ||
                        !std::isfinite(rb->gravityFactor) || !isFinite3(rb->linearVelocity) ||
                        !isFinite3(rb->angularVelocity))
                    {
                        return false;
                    }
                }
                if (const auto* col = world.GetComponent<ColliderComponent>(entity))
                {
                    if (!isFinite3(col->halfExtents) || !std::isfinite(col->radius) || !std::isfinite(col->height) ||
                        !isFinite3(col->offset))
                    {
                        return false;
                    }
                }
                if (const auto* l = world.GetComponent<LightComponent>(entity))
                {
                    if (!isFinite3(l->color) || !std::isfinite(l->intensity) || !std::isfinite(l->range) ||
                        !std::isfinite(l->spotAngle) || !std::isfinite(l->spotInnerAngle))
                    {
                        return false;
                    }
                }
                if (const auto* pe = world.GetComponent<ParticleEmitterComponent>(entity))
                {
                    if (!std::isfinite(pe->emissionRate) || !std::isfinite(pe->lifetime) ||
                        !isFinite4(pe->startColor) || !std::isfinite(pe->startSize) || !std::isfinite(pe->startSpeed))
                    {
                        return false;
                    }
                }
                if (const auto* ac = world.GetComponent<AnimationController>(entity))
                {
                    if (!std::isfinite(ac->playbackSpeed) || !std::isfinite(ac->currentTime))
                    {
                        return false;
                    }
                }

                const uint32_t rawId = static_cast<uint32_t>(entity);
                for (const std::string& typeName : componentFactory.GetRegisteredNames())
                {
                    if (typeName == "NameComponent" || saveSys.IsComponentTransient(typeName) ||
                        !serializerRegistry.HasSerializer(typeName))
                    {
                        continue;
                    }
                    const Spark::ComponentOps* ops = componentFactory.GetOperations(typeName);
                    if (!ops || !ops->has || !ops->getRaw || !ops->has(&world, rawId))
                    {
                        continue;
                    }
                    const void* comp = ops->getRaw(&world, rawId);
                    const auto* ti = typeRegistry.FindTypeByName(typeName);
                    if (!comp || !ti)
                    {
                        continue;
                    }
                    for (const auto& field : ti->fields)
                    {
                        if (!field.serialized)
                        {
                            continue;
                        }
                        const auto* src = static_cast<const char*>(comp) + field.offset;
                        auto checkFloats = [src](size_t count)
                        {
                            for (size_t i = 0; i < count; ++i)
                            {
                                float val = 0.0f;
                                std::memcpy(&val, src + i * sizeof(float), sizeof(float));
                                if (!std::isfinite(val))
                                {
                                    return false;
                                }
                            }
                            return true;
                        };
                        if ((field.type == Spark::FieldType::Float && !checkFloats(1)) ||
                            (field.type == Spark::FieldType::Vector2 && !checkFloats(2)) ||
                            (field.type == Spark::FieldType::Vector3 && !checkFloats(3)) ||
                            (field.type == Spark::FieldType::Vector4 && !checkFloats(4)))
                        {
                            return false;
                        }
                        if (field.type == Spark::FieldType::Double)
                        {
                            double val = 0.0;
                            std::memcpy(&val, src, sizeof(double));
                            if (!std::isfinite(val))
                            {
                                return false;
                            }
                        }
                    }
                }
            }
            return true;
        }

        bool ReadSaveFileSnapshot(const std::string& filepath, LocalFileCache* fileCache, const char* operation,
                                  std::vector<uint8_t>& outBytes)
        {
            if (!IsConfinedSaveFilePath(filepath))
            {
                SPARK_LOG_WARN(Spark::LogCategory::Save, "%s: rejected unsafe or link-escaping save path '%s'",
                               operation, filepath.c_str());
                return false;
            }
            const fs::path nativeFilepath = NativeSavePath(filepath);
            std::error_code statusError;
            const fs::file_status fileStatus = fs::symlink_status(nativeFilepath, statusError);
            if (statusError || fileStatus.type() != fs::file_type::regular)
            {
                return false;
            }

            std::error_code sizeError;
            const uintmax_t onDiskSize = std::filesystem::file_size(nativeFilepath, sizeError);
            if (!sizeError && onDiskSize > static_cast<uintmax_t>(SaveRepresentationLimits::maxWireBytes))
            {
                SPARK_LOG_WARN(Spark::LogCategory::Core, "Save file too large: %llu bytes",
                               static_cast<unsigned long long>(onDiskSize));
                return false;
            }

            bool fromCache = false;
            if (fileCache)
            {
                // Save files are externally mutable user data. Force a fresh immutable
                // snapshot into the cache so a prior valid entry cannot hide corruption
                // or replacement that happened outside SaveSystem.
                fileCache->Invalidate(filepath);
                auto result = fileCache->ReadBinary(filepath);
                if (result.IsOk())
                {
                    outBytes = result.Value();
                    fromCache = true;
                }
            }

            if (!fromCache)
            {
                std::ifstream file(nativeFilepath, std::ios::binary);
                if (!file.is_open())
                {
                    SPARK_LOG_WARN(Spark::LogCategory::Save, "%s: failed to open save file '%s' (errno=%d)", operation,
                                   filepath.c_str(), errno);
                    return false;
                }

                file.seekg(0, std::ios::end);
                const auto size = file.tellg();
                if (size < 0)
                {
                    SPARK_LOG_WARN(Spark::LogCategory::Save, "%s: tellg() returned negative for '%s' (file unreadable)",
                                   operation, filepath.c_str());
                    return false;
                }
                file.seekg(0, std::ios::beg);

                if (!SaveRepresentationLimits::SupportsWireBytes(static_cast<size_t>(size)))
                {
                    SPARK_LOG_WARN(Spark::LogCategory::Core, "Save file too large: %lld bytes",
                                   static_cast<long long>(size));
                    return false;
                }

                outBytes.resize(static_cast<size_t>(size));
                file.read(reinterpret_cast<char*>(outBytes.data()), size);
                if (!file)
                {
                    SPARK_LOG_WARN(Spark::LogCategory::Core, "Save file read incomplete: expected %lld bytes",
                                   static_cast<long long>(size));
                    return false;
                }
            }

            if (!SaveRepresentationLimits::SupportsWireBytes(outBytes.size()))
            {
                SPARK_LOG_WARN(Spark::LogCategory::Core, "Cached save file too large: %zu bytes", outBytes.size());
                return false;
            }
            return true;
        }

        /// @brief Whether @p filepath holds a save written by a newer SparkEngine build.
        ///
        /// A newer build's save is valid player data this build cannot interpret, not
        /// corruption. Treating it like a torn file is a silent downgrade: Load() would
        /// fall back to the older retained copy (rolling progress back) and the next
        /// Save() would replace the newer primary, destroying it. Callers use this to
        /// refuse both instead. IsNewerFormatSaveBytes decides; this only reads the file.
        ///
        /// @param outVersion  Set to the declared newer version when this returns true.
        /// @return            false when the file is absent, unreadable, or not a newer
        ///                    build's save (see IsNewerFormatSaveBytes).
        bool IsNewerFormatSaveFile(const std::string& filepath, uint32_t& outVersion) noexcept
        {
            outVersion = 0;
            try
            {
                if (!IsConfinedSaveFilePath(filepath))
                {
                    return false;
                }
                const fs::path nativeFilepath = NativeSavePath(filepath);
                std::error_code statusError;
                if (fs::symlink_status(nativeFilepath, statusError).type() != fs::file_type::regular || statusError)
                {
                    return false;
                }
                std::error_code sizeError;
                const uintmax_t size = std::filesystem::file_size(nativeFilepath, sizeError);
                if (sizeError || size < 8u || size > static_cast<uintmax_t>(SaveRepresentationLimits::maxWireBytes))
                    return false;

                std::ifstream file(nativeFilepath, std::ios::binary);
                if (!file.is_open())
                    return false;
                std::vector<uint8_t> fileData(static_cast<size_t>(size));
                file.read(reinterpret_cast<char*>(fileData.data()), static_cast<std::streamsize>(fileData.size()));
                if (!file)
                    return false;

                return IsNewerFormatSaveBytes(fileData, outVersion);
            }
            catch (...)
            {
                return false;
            }
        }
    } // namespace

    // ============================================================================
    // ComponentSerializerRegistry
    // ============================================================================

    ComponentSerializerRegistry& ComponentSerializerRegistry::GetInstance()
    {
        static ComponentSerializerRegistry instance;
        return instance;
    }

    ComponentSerializerRegistry::ScopedRegistrationOwner::ScopedRegistrationOwner(ComponentSerializerRegistry& registry,
                                                                                  std::string ownerId)
        : m_registry(registry), m_previousOwner(std::move(registry.m_registrationOwner))
    {
        registry.m_registrationOwner = std::move(ownerId);
    }

    ComponentSerializerRegistry::ScopedRegistrationOwner::~ScopedRegistrationOwner()
    {
        m_registry.m_registrationOwner = std::move(m_previousOwner);
    }

    void ComponentSerializerRegistry::Register(const std::string& typeName, SerializeFunc serialize,
                                               DeserializeFunc deserialize)
    {
        Registration registration{std::move(serialize), std::move(deserialize), m_registrationOwner};
        auto existing = m_serializers.find(typeName);
        if (existing != m_serializers.end() && !m_registrationOwner.empty() &&
            existing->second.ownerId != m_registrationOwner)
        {
            // A hot-reload replacement registers while the outgoing image is
            // still live, and a module may override an engine built-in. Keep the
            // entry underneath so the owner-scoped teardown removes exactly its
            // own callbacks and re-exposes the replacement's or the engine's.
            m_shadowedSerializers[typeName].push_back(std::move(existing->second));
            existing->second = std::move(registration);
            return;
        }
        m_serializers[typeName] = std::move(registration);
    }

    bool ComponentSerializerRegistry::Unregister(const std::string& typeName)
    {
        if (m_registrationOwner.empty())
        {
            m_shadowedSerializers.erase(typeName);
            return m_serializers.erase(typeName) != 0;
        }
        return RemoveOwnedRegistration(typeName, m_registrationOwner);
    }

    bool ComponentSerializerRegistry::RemoveOwnedRegistration(const std::string& typeName, const std::string& ownerId)
    {
        auto active = m_serializers.find(typeName);
        auto shadowed = m_shadowedSerializers.find(typeName);
        if (active != m_serializers.end() && active->second.ownerId == ownerId)
        {
            if (shadowed != m_shadowedSerializers.end() && !shadowed->second.empty())
            {
                active->second = std::move(shadowed->second.back());
                shadowed->second.pop_back();
                if (shadowed->second.empty())
                    m_shadowedSerializers.erase(shadowed);
            }
            else
            {
                m_serializers.erase(active);
            }
            return true;
        }
        if (shadowed == m_shadowedSerializers.end())
            return false;
        const size_t removed = std::erase_if(shadowed->second, [&](const Registration& registration)
                                             { return registration.ownerId == ownerId; });
        if (shadowed->second.empty())
            m_shadowedSerializers.erase(shadowed);
        return removed != 0;
    }

    size_t ComponentSerializerRegistry::UnregisterByOwner(const std::string& ownerId)
    {
        // The empty token is the engine's own; it must never sweep built-ins.
        if (ownerId.empty())
            return 0;
        std::vector<std::string> typeNames;
        for (const auto& [typeName, registration] : m_serializers)
        {
            if (registration.ownerId == ownerId)
                typeNames.push_back(typeName);
        }
        for (const auto& [typeName, stack] : m_shadowedSerializers)
        {
            for (const auto& registration : stack)
            {
                if (registration.ownerId == ownerId)
                    typeNames.push_back(typeName);
            }
        }
        size_t removed = 0;
        for (const auto& typeName : typeNames)
        {
            if (RemoveOwnedRegistration(typeName, ownerId))
                ++removed;
        }
        return removed;
    }

    std::string ComponentSerializerRegistry::GetSerializerOwner(const std::string& typeName) const
    {
        auto it = m_serializers.find(typeName);
        return it == m_serializers.end() ? std::string{} : it->second.ownerId;
    }

    ComponentSerializerRegistry::RegistrationHandle ComponentSerializerRegistry::TakeRegistration(
        const std::string& typeName)
    {
        return RegistrationHandle(m_serializers.extract(typeName));
    }

    bool ComponentSerializerRegistry::RestoreRegistration(RegistrationHandle&& registration) noexcept
    {
        if (!registration.HasValue())
            return true;
        try
        {
            // extract() preserves the allocation and erasure does not shrink the
            // bucket array, so reinserting the same node normally cannot allocate.
            // Keep the API non-throwing for scope-guard recovery regardless.
            auto result = m_serializers.insert(std::move(registration.m_node));
            if (!result.inserted)
            {
                registration.m_node = std::move(result.node);
                return false;
            }
            return true;
        }
        catch (...)
        {
            // Catastrophic allocator/hash failures must not terminate stack
            // unwinding. The handle still owns and safely destroys its callbacks.
            return false;
        }
    }

    bool ComponentSerializerRegistry::HasSerializer(const std::string& typeName) const
    {
        return m_serializers.contains(typeName);
    }

    SerializedComponent ComponentSerializerRegistry::Serialize(const std::string& typeName, const void* component) const
    {
        auto it = m_serializers.find(typeName);
        if (it != m_serializers.end())
            return it->second.serialize(component);
        return {};
    }

    void ComponentSerializerRegistry::Deserialize(const std::string& typeName, World& world, EntityID entity,
                                                  const SerializedComponent& data) const
    {
        auto it = m_serializers.find(typeName);
        if (it != m_serializers.end())
            it->second.deserialize(world, entity, data);
    }

    // ============================================================================
    // Strict deserialization helpers — a malformed required field invalidates the snapshot
    // ============================================================================

    // Must match SaveRepresentationLimits: every property string on the wire carries a
    // uint16 length prefix, so anything the shared writer validator accepts must load cleanly.
    static const std::string& RequireString(const std::unordered_map<std::string, std::string>& props,
                                            const std::string& key)
    {
        const auto it = props.find(key);
        if (it == props.end())
            throw std::runtime_error("missing required save property '" + key + "'");
        if (!SaveRepresentationLimits::SupportsStringBytes(it->second.size()))
            throw std::runtime_error("save property '" + key + "' exceeds the uint16 wire limit");
        return it->second;
    }

    static float RequireFloat(const std::unordered_map<std::string, std::string>& props, const std::string& key)
    {
        const std::string& value = RequireString(props, key);
        try
        {
            size_t consumed = 0;
            const float parsed = std::stof(value, &consumed);
            if (consumed != value.size() || !std::isfinite(parsed))
                throw std::invalid_argument("not a finite, complete float");
            return parsed;
        }
        catch (const std::exception&)
        {
            throw std::runtime_error("save property '" + key + "' is not a valid finite float");
        }
    }

    template <typename Integer>
    static Integer RequireInteger(const std::unordered_map<std::string, std::string>& props, const std::string& key)
    {
        const std::string& value = RequireString(props, key);
        Integer parsed{};
        const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
        if (error != std::errc{} || end != value.data() + value.size())
            throw std::runtime_error("save property '" + key + "' is not a valid integer");
        return parsed;
    }

    static bool RequireBool(const std::unordered_map<std::string, std::string>& props, const std::string& key)
    {
        const std::string& value = RequireString(props, key);
        if (value == "1")
            return true;
        if (value == "0")
            return false;
        throw std::runtime_error("save property '" + key + "' is not encoded as 0 or 1");
    }

    // Fields added to a hand-written serializer after saves already existed are read
    // optionally: a save that predates the key loads with the component default, while a
    // present but malformed value still invalidates the snapshot.
    static float OptionalFloat(const std::unordered_map<std::string, std::string>& props, const std::string& key,
                               float fallback)
    {
        return props.contains(key) ? RequireFloat(props, key) : fallback;
    }

    template <typename Integer>
    static Integer OptionalInteger(const std::unordered_map<std::string, std::string>& props, const std::string& key,
                                   Integer fallback)
    {
        return props.contains(key) ? RequireInteger<Integer>(props, key) : fallback;
    }

    // ============================================================================
    // Domain-specific serializer registration (called from RegisterBuiltins)
    // ============================================================================

    static void RegisterCoreSerializers(ComponentSerializerRegistry& reg)
    {
        reg.Register(
            "Transform",
            [](const void* comp) -> SerializedComponent
            {
                const auto* t = static_cast<const Transform*>(comp);
                SerializedComponent sc;
                sc.typeName = "Transform";
                sc.properties["px"] = std::to_string(t->position.x);
                sc.properties["py"] = std::to_string(t->position.y);
                sc.properties["pz"] = std::to_string(t->position.z);
                sc.properties["rx"] = std::to_string(t->rotation.x);
                sc.properties["ry"] = std::to_string(t->rotation.y);
                sc.properties["rz"] = std::to_string(t->rotation.z);
                sc.properties["sx"] = std::to_string(t->scale.x);
                sc.properties["sy"] = std::to_string(t->scale.y);
                sc.properties["sz"] = std::to_string(t->scale.z);
                return sc;
            },
            [](World& world, EntityID entity, const SerializedComponent& data)
            {
                auto& t = world.AddComponent<Transform>(entity);
                auto& p = data.properties;
                t.position = {RequireFloat(p, "px"), RequireFloat(p, "py"), RequireFloat(p, "pz")};
                t.rotation = {RequireFloat(p, "rx"), RequireFloat(p, "ry"), RequireFloat(p, "rz")};
                t.scale = {RequireFloat(p, "sx"), RequireFloat(p, "sy"), RequireFloat(p, "sz")};
            });

        // MeshRenderer — handled by RegisterReflectedSerializers() (field names match)
        // Camera — handled by RegisterReflectedSerializers() (field names match)

        reg.Register(
            "Script",
            [](const void* comp) -> SerializedComponent
            {
                const auto* s = static_cast<const Script*>(comp);
                SerializedComponent sc;
                sc.typeName = "Script";
                sc.properties["scriptPath"] = s->scriptPath;
                sc.properties["className"] = s->className;
                sc.properties["moduleName"] = s->moduleName;
                sc.properties["enabled"] = s->enabled ? "1" : "0";
                sc.properties["started"] = s->started ? "1" : "0";
                return sc;
            },
            [](World& world, EntityID entity, const SerializedComponent& data)
            {
                auto& s = world.AddComponent<Script>(entity);
                auto& p = data.properties;
                s.scriptPath = RequireString(p, "scriptPath");
                s.className = RequireString(p, "className");
                s.moduleName = RequireString(p, "moduleName");
                s.enabled = RequireBool(p, "enabled");
                s.started = RequireBool(p, "started");
            });

        reg.Register(
            "TagComponent",
            [](const void* comp) -> SerializedComponent
            {
                const auto* tc = static_cast<const TagComponent*>(comp);
                SerializedComponent sc;
                sc.typeName = "TagComponent";
                std::vector<std::string> sortedTags(tc->tags.begin(), tc->tags.end());
                std::sort(sortedTags.begin(), sortedTags.end());
                std::string tagList;
                for (size_t i = 0; i < sortedTags.size(); ++i)
                {
                    if (i > 0)
                        tagList += ',';
                    for (char c : sortedTags[i])
                    {
                        if (c == '\\' || c == ',')
                            tagList += '\\';
                        tagList += c;
                    }
                }
                sc.properties["tags"] = std::move(tagList);
                return sc;
            },
            [](World& world, EntityID entity, const SerializedComponent& data)
            {
                auto& tc = world.AddComponent<TagComponent>(entity);
                const std::string& tags = RequireString(data.properties, "tags");
                if (!tags.empty())
                {
                    std::string current;
                    bool escaping = false;
                    for (char c : tags)
                    {
                        if (escaping)
                        {
                            current += c;
                            escaping = false;
                        }
                        else if (c == '\\')
                        {
                            escaping = true;
                        }
                        else if (c == ',')
                        {
                            if (!current.empty())
                                tc.tags.insert(std::move(current));
                            current.clear();
                        }
                        else
                        {
                            current += c;
                        }
                    }
                    if (escaping)
                        current += '\\';
                    if (!current.empty())
                        tc.tags.insert(std::move(current));
                }
            });

        // ActiveComponent — handled by RegisterReflectedSerializers() (field names match)
    }

    static void RegisterPhysicsSerializers(ComponentSerializerRegistry& reg)
    {
        reg.Register(
            "RigidBodyComponent",
            [](const void* comp) -> SerializedComponent
            {
                const auto* rb = static_cast<const RigidBodyComponent*>(comp);
                SerializedComponent sc;
                sc.typeName = "RigidBodyComponent";
                sc.properties["type"] = std::to_string(static_cast<int>(rb->type));
                sc.properties["mass"] = std::to_string(rb->mass);
                sc.properties["friction"] = std::to_string(rb->friction);
                sc.properties["restitution"] = std::to_string(rb->restitution);
                sc.properties["linearDamping"] = std::to_string(rb->linearDamping);
                sc.properties["angularDamping"] = std::to_string(rb->angularDamping);
                sc.properties["isTrigger"] = rb->isTrigger ? "1" : "0";
                sc.properties["gravityFactor"] = std::to_string(rb->gravityFactor);
                sc.properties["motionQuality"] = std::to_string(static_cast<int>(rb->motionQuality));
                sc.properties["lvx"] = std::to_string(rb->linearVelocity.x);
                sc.properties["lvy"] = std::to_string(rb->linearVelocity.y);
                sc.properties["lvz"] = std::to_string(rb->linearVelocity.z);
                sc.properties["avx"] = std::to_string(rb->angularVelocity.x);
                sc.properties["avy"] = std::to_string(rb->angularVelocity.y);
                sc.properties["avz"] = std::to_string(rb->angularVelocity.z);
                return sc;
            },
            [](World& world, EntityID entity, const SerializedComponent& data)
            {
                auto& rb = world.AddComponent<RigidBodyComponent>(entity);
                auto& p = data.properties;
                rb.type = static_cast<RigidBodyComponent::Type>(RequireInteger<int>(p, "type"));
                rb.mass = RequireFloat(p, "mass");
                rb.friction = RequireFloat(p, "friction");
                rb.restitution = RequireFloat(p, "restitution");
                rb.linearDamping = RequireFloat(p, "linearDamping");
                rb.angularDamping = RequireFloat(p, "angularDamping");
                rb.isTrigger = RequireBool(p, "isTrigger");
                rb.gravityFactor = OptionalFloat(p, "gravityFactor", RigidBodyComponent{}.gravityFactor);
                const int motionQuality = OptionalInteger<int>(
                    p, "motionQuality", static_cast<int>(RigidBodyComponent::MotionQuality::Discrete));
                if (motionQuality != static_cast<int>(RigidBodyComponent::MotionQuality::Discrete) &&
                    motionQuality != static_cast<int>(RigidBodyComponent::MotionQuality::LinearCast))
                    throw std::runtime_error("save property 'motionQuality' is not a known motion quality");
                rb.motionQuality = static_cast<RigidBodyComponent::MotionQuality>(motionQuality);
                rb.linearVelocity = {RequireFloat(p, "lvx"), RequireFloat(p, "lvy"), RequireFloat(p, "lvz")};
                rb.angularVelocity = {RequireFloat(p, "avx"), RequireFloat(p, "avy"), RequireFloat(p, "avz")};
                rb.physicsBodyHandle = nullptr;
            });

        reg.Register(
            "ColliderComponent",
            [](const void* comp) -> SerializedComponent
            {
                const auto* col = static_cast<const ColliderComponent*>(comp);
                SerializedComponent sc;
                sc.typeName = "ColliderComponent";
                sc.properties["shape"] = std::to_string(static_cast<int>(col->shape));
                sc.properties["hex"] = std::to_string(col->halfExtents.x);
                sc.properties["hey"] = std::to_string(col->halfExtents.y);
                sc.properties["hez"] = std::to_string(col->halfExtents.z);
                sc.properties["radius"] = std::to_string(col->radius);
                sc.properties["height"] = std::to_string(col->height);
                sc.properties["ox"] = std::to_string(col->offset.x);
                sc.properties["oy"] = std::to_string(col->offset.y);
                sc.properties["oz"] = std::to_string(col->offset.z);
                return sc;
            },
            [](World& world, EntityID entity, const SerializedComponent& data)
            {
                auto& col = world.AddComponent<ColliderComponent>(entity);
                auto& p = data.properties;
                col.shape = static_cast<ColliderComponent::Shape>(RequireInteger<int>(p, "shape"));
                col.halfExtents = {RequireFloat(p, "hex"), RequireFloat(p, "hey"), RequireFloat(p, "hez")};
                col.radius = RequireFloat(p, "radius");
                col.height = RequireFloat(p, "height");
                col.offset = {RequireFloat(p, "ox"), RequireFloat(p, "oy"), RequireFloat(p, "oz")};
            });
    }

    static void RegisterGameplaySerializers(ComponentSerializerRegistry& reg)
    {
        reg.Register(
            "HealthComponent",
            [](const void* comp) -> SerializedComponent
            {
                const auto* h = static_cast<const HealthComponent*>(comp);
                SerializedComponent sc;
                sc.typeName = "HealthComponent";
                sc.properties["health"] = std::to_string(h->health);
                sc.properties["maxHealth"] = std::to_string(h->maxHealth);
                sc.properties["isDead"] = h->isDead ? "1" : "0";
                return sc;
            },
            [](World& world, EntityID entity, const SerializedComponent& data)
            {
                auto& h = world.AddComponent<HealthComponent>(entity);
                auto& p = data.properties;
                h.health = RequireFloat(p, "health");
                h.maxHealth = RequireFloat(p, "maxHealth");
                h.isDead = RequireBool(p, "isDead");
            });

        reg.Register(
            "LightComponent",
            [](const void* comp) -> SerializedComponent
            {
                const auto* l = static_cast<const LightComponent*>(comp);
                SerializedComponent sc;
                sc.typeName = "LightComponent";
                sc.properties["type"] = std::to_string(static_cast<int>(l->type));
                sc.properties["cr"] = std::to_string(l->color.x);
                sc.properties["cg"] = std::to_string(l->color.y);
                sc.properties["cb"] = std::to_string(l->color.z);
                sc.properties["intensity"] = std::to_string(l->intensity);
                sc.properties["range"] = std::to_string(l->range);
                sc.properties["castShadows"] = l->castShadows ? "1" : "0";
                sc.properties["spotAngle"] = std::to_string(l->spotAngle);
                sc.properties["spotInnerAngle"] = std::to_string(l->spotInnerAngle);
                sc.properties["shadowMapResolution"] = std::to_string(l->shadowMapResolution);
                return sc;
            },
            [](World& world, EntityID entity, const SerializedComponent& data)
            {
                auto& l = world.AddComponent<LightComponent>(entity);
                auto& p = data.properties;
                l.type = static_cast<LightComponent::Type>(RequireInteger<int>(p, "type"));
                l.color = {RequireFloat(p, "cr"), RequireFloat(p, "cg"), RequireFloat(p, "cb")};
                l.intensity = RequireFloat(p, "intensity");
                l.range = RequireFloat(p, "range");
                l.castShadows = RequireBool(p, "castShadows");
                const LightComponent defaults{};
                l.spotAngle = OptionalFloat(p, "spotAngle", defaults.spotAngle);
                l.spotInnerAngle = OptionalFloat(p, "spotInnerAngle", defaults.spotInnerAngle);
                l.shadowMapResolution = OptionalInteger<int>(p, "shadowMapResolution", defaults.shadowMapResolution);
            });

        // AudioSourceComponent — handled by RegisterReflectedSerializers()
        // (reflection covers all hand-written fields plus pitch, minDistance, maxDistance)

        reg.Register(
            "ParticleEmitterComponent",
            [](const void* comp) -> SerializedComponent
            {
                const auto* pe = static_cast<const ParticleEmitterComponent*>(comp);
                SerializedComponent sc;
                sc.typeName = "ParticleEmitterComponent";
                sc.properties["effectName"] = pe->effectName;
                sc.properties["autoPlay"] = pe->autoPlay ? "1" : "0";
                sc.properties["isPlaying"] = pe->isPlaying ? "1" : "0";
                sc.properties["emissionRate"] = std::to_string(pe->emissionRate);
                sc.properties["lifetime"] = std::to_string(pe->lifetime);
                sc.properties["scr"] = std::to_string(pe->startColor.x);
                sc.properties["scg"] = std::to_string(pe->startColor.y);
                sc.properties["scb"] = std::to_string(pe->startColor.z);
                sc.properties["sca"] = std::to_string(pe->startColor.w);
                sc.properties["startSize"] = std::to_string(pe->startSize);
                sc.properties["startSpeed"] = std::to_string(pe->startSpeed);
                return sc;
            },
            [](World& world, EntityID entity, const SerializedComponent& data)
            {
                auto& pe = world.AddComponent<ParticleEmitterComponent>(entity);
                auto& p = data.properties;
                pe.effectName = RequireString(p, "effectName");
                pe.autoPlay = RequireBool(p, "autoPlay");
                pe.isPlaying = RequireBool(p, "isPlaying");
                pe.emissionRate = RequireFloat(p, "emissionRate");
                pe.lifetime = RequireFloat(p, "lifetime");
                pe.startColor = {RequireFloat(p, "scr"), RequireFloat(p, "scg"), RequireFloat(p, "scb"),
                                 RequireFloat(p, "sca")};
                pe.startSize = RequireFloat(p, "startSize");
                pe.startSpeed = RequireFloat(p, "startSpeed");
                pe.emitterHandle = nullptr;
            });

        reg.Register(
            "AnimationController",
            [](const void* comp) -> SerializedComponent
            {
                const auto* ac = static_cast<const AnimationController*>(comp);
                SerializedComponent sc;
                sc.typeName = "AnimationController";
                sc.properties["currentAnimation"] = ac->currentAnimation;
                sc.properties["defaultAnimation"] = ac->defaultAnimation;
                sc.properties["playbackSpeed"] = std::to_string(ac->playbackSpeed);
                sc.properties["currentTime"] = std::to_string(ac->currentTime);
                sc.properties["playing"] = ac->playing ? "1" : "0";
                sc.properties["loop"] = ac->loop ? "1" : "0";
                std::string animList;
                for (size_t i = 0; i < ac->availableAnimations.size(); ++i)
                {
                    if (i > 0)
                        animList += ",";
                    animList += ac->availableAnimations[i];
                }
                sc.properties["availableAnimations"] = animList;
                return sc;
            },
            [](World& world, EntityID entity, const SerializedComponent& data)
            {
                auto& ac = world.AddComponent<AnimationController>(entity);
                auto& p = data.properties;
                ac.currentAnimation = RequireString(p, "currentAnimation");
                ac.defaultAnimation = RequireString(p, "defaultAnimation");
                ac.playbackSpeed = RequireFloat(p, "playbackSpeed");
                ac.currentTime = RequireFloat(p, "currentTime");
                ac.playing = RequireBool(p, "playing");
                ac.loop = RequireBool(p, "loop");
                std::string animList = RequireString(p, "availableAnimations");
                if (!animList.empty())
                {
                    std::istringstream iss(animList);
                    std::string anim;
                    while (std::getline(iss, anim, ','))
                    {
                        if (!anim.empty())
                            ac.availableAnimations.push_back(anim);
                    }
                }
                ac.animInstanceHandle = nullptr;
            });

        reg.Register(
            "NetworkIdentity",
            [](const void* comp) -> SerializedComponent
            {
                const auto* ni = static_cast<const NetworkIdentity*>(comp);
                SerializedComponent sc;
                sc.typeName = "NetworkIdentity";
                sc.properties["networkID"] = std::to_string(ni->networkID);
                sc.properties["ownerClientID"] = std::to_string(ni->ownerClientID);
                sc.properties["isLocalAuthority"] = ni->isLocalAuthority ? "1" : "0";
                sc.properties["replicateTransform"] = ni->replicateTransform ? "1" : "0";
                sc.properties["replicateHealth"] = ni->replicateHealth ? "1" : "0";
                return sc;
            },
            [](World& world, EntityID entity, const SerializedComponent& data)
            {
                auto& ni = world.AddComponent<NetworkIdentity>(entity);
                auto& p = data.properties;
                ni.networkID = RequireInteger<uint32_t>(p, "networkID");
                ni.ownerClientID = RequireInteger<uint32_t>(p, "ownerClientID");
                ni.isLocalAuthority = RequireBool(p, "isLocalAuthority");
                ni.replicateTransform = RequireBool(p, "replicateTransform");
                ni.replicateHealth = RequireBool(p, "replicateHealth");
            });
    }

    void ComponentSerializerRegistry::RegisterBuiltins()
    {
        RegisterCoreSerializers(*this);
        RegisterPhysicsSerializers(*this);
        RegisterGameplaySerializers(*this);
        RegisterReflectedSerializers();
    }

    // ============================================================================
    // Reflection-driven auto-serialization
    // ============================================================================

    void ComponentSerializerRegistry::RegisterReflectedSerializers()
    {
        auto& typeRegistry = Spark::TypeRegistry::Get();
        auto& factory = Spark::ComponentFactory::Get();

        // Types that cannot be represented as strings are reported once instead of
        // being registered with a serializer that would fail on every load.
        std::string unrepresentableTypes;

        for (const auto& typeName : factory.GetRegisteredNames())
        {
            // Skip types that already have hand-written serializers
            if (HasSerializer(typeName))
                continue;

            const auto* typeInfo = typeRegistry.FindTypeByName(typeName);
            if (!typeInfo || typeInfo->fields.empty())
                continue;

            // GetFieldAsString/SetFieldFromString have no representation for Custom or
            // Unknown fields. Registering such a type would make SerializeWorld emit a
            // record that its own deserializer rejects, failing the whole load.
            const bool roundTrippable = std::all_of(
                typeInfo->fields.begin(), typeInfo->fields.end(), [](const Spark::FieldInfo& field)
                { return field.type != Spark::FieldType::Custom && field.type != Spark::FieldType::Unknown; });
            if (!roundTrippable)
            {
                unrepresentableTypes += unrepresentableTypes.empty() ? typeName : ", " + typeName;
                continue;
            }

            // Capture the type name and field list for the lambdas
            std::string capturedName = typeName;
            std::vector<Spark::FieldInfo> capturedFields = typeInfo->fields;

            Register(
                typeName,
                // Serialize: iterate reflected fields, call GetFieldAsString
                [capturedName, capturedFields](const void* comp) -> SerializedComponent
                {
                    SerializedComponent sc;
                    sc.typeName = capturedName;
                    for (const auto& field : capturedFields)
                    {
                        sc.properties[field.fieldName] = Spark::GetFieldAsString(comp, field);
                    }
                    return sc;
                },
                // Deserialize: add component via factory, set fields from properties
                [capturedName, capturedFields](World& world, EntityID entity, const SerializedComponent& data)
                {
                    auto& f = Spark::ComponentFactory::Get();
                    auto entityId = static_cast<uint32_t>(entity);
                    f.AddComponent(capturedName, &world, entityId);
                    void* raw = f.GetComponentRaw(capturedName, &world, entityId);
                    if (!raw)
                    {
                        throw std::runtime_error("reflected component '" + capturedName +
                                                 "' could not be retrieved after construction");
                    }
                    for (const auto& field : capturedFields)
                    {
                        const auto it = data.properties.find(field.fieldName);
                        if (it == data.properties.end())
                        {
                            // Pre-tint saves lack this property. Keep the freshly constructed renderer white.
                            if (capturedName == "MeshRenderer" && field.fieldName == "baseColorTint")
                            {
                                continue;
                            }
                            throw std::runtime_error("reflected component '" + capturedName +
                                                     "' is missing required field '" + field.fieldName + "'");
                        }
                        if (!SaveRepresentationLimits::SupportsStringBytes(it->second.size()))
                            throw std::runtime_error("reflected field '" + capturedName + "." + field.fieldName +
                                                     "' exceeds the uint16 wire limit");
                        if (!Spark::SetFieldFromString(raw, field, it->second))
                            throw std::runtime_error("reflected field '" + capturedName + "." + field.fieldName +
                                                     "' has an invalid serialized value");
                    }
                });
        }

        if (!unrepresentableTypes.empty())
        {
            SPARK_LOG_WARN(Spark::LogCategory::Save,
                           "These registered component types have fields with no string representation and are "
                           "excluded from saves: %s",
                           unrepresentableTypes.c_str());
        }
    }

    // ============================================================================
    // SaveSystem
    // ============================================================================

    SaveSystem& SaveSystem::GetInstance()
    {
        static SaveSystem instance;
        return instance;
    }

    bool SaveSystem::Initialize(const std::string& saveDirectory)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Save);
        if (!IsConfinedSaveDirectory(saveDirectory))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Save,
                           "SaveSystem::Initialize — rejected unsafe or link-escaping save directory '%s'",
                           saveDirectory.c_str());
            return false;
        }
        SPARK_LOG_INFO(Spark::LogCategory::Save, "SaveSystem initializing with directory '%s'", saveDirectory.c_str());
        m_saveDirectory = saveDirectory;
        try
        {
            const fs::path dirPath = NativeSavePath(m_saveDirectory);
            fs::create_directories(dirPath);
            if (!fs::is_directory(fs::symlink_status(dirPath)) || !IsConfinedSaveDirectory(m_saveDirectory))
            {
                return false;
            }
            ComponentSerializerRegistry::GetInstance().RegisterBuiltins();
            return true;
        }
        catch (const std::exception& e)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core, "Save system initialization error: %s", e.what());
            return false;
        }
        catch (...)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core, "Save system: unknown exception during initialization");
            return false;
        }
    }

    bool SaveSystem::Save(const std::string& slotName, World& world, const SaveMetadata& metadata)
    {
        return Save(slotName, world, metadata, {});
    }

    bool SaveSystem::Save(const std::string& slotName, World& world, const SaveMetadata& metadata,
                          const std::unordered_map<std::string, std::string>& customState)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Save);
        if (!IsValidSlotName(slotName) || !IsConfinedSaveDirectory(m_saveDirectory))
        {
            return false;
        }
        if (!ValidateLiveWorldPersistedFloats(world))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Save,
                           "SaveSystem::Save — refusing to save slot '%s' containing non-finite component floats",
                           slotName.c_str());
            return false;
        }
        EventBus::Global().Publish<SaveBeginEvent>({slotName});
        SaveData data = SerializeWorld(world, metadata);
        data.customState = customState;
        bool ok = WriteToFile(GetSavePath(slotName), data);
        EventBus::Global().Publish<SaveCompleteEvent>({slotName, ok});
        return ok;
    }

    bool SaveSystem::Load(const std::string& slotName, World& world)
    {
        std::unordered_map<std::string, std::string> ignoredCustomState;
        return Load(slotName, world, ignoredCustomState);
    }

    bool SaveSystem::Load(const std::string& slotName, World& world,
                          std::unordered_map<std::string, std::string>& outCustomState)
    {
        return Load(slotName, world, outCustomState, {});
    }

    bool SaveSystem::Load(const std::string& slotName, World& world,
                          std::unordered_map<std::string, std::string>& outCustomState,
                          const CustomStateValidator& customStateValidator)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Save);
        if (!IsValidSlotName(slotName) || !IsConfinedSaveDirectory(m_saveDirectory))
        {
            return false;
        }
        EventBus::Global().Publish<LoadBeginEvent>({slotName});
        SaveData data;
        const std::string savePath = GetSavePath(slotName);
        if (!ReadFromFile(savePath, data))
        {
            // A primary written by a newer build is not corruption. Falling back to the
            // older retained copy here would silently roll the player's progress back,
            // and the next Save() would then overwrite the newer primary for good.
            uint32_t newerVersion = 0;
            if (IsNewerFormatSaveFile(savePath, newerVersion))
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Save,
                                "Load: slot '%s' was written by a newer SparkEngine build (save format v%u; this build "
                                "reads v%u..v%u). Refusing to load its older retained copy, which would silently roll "
                                "progress back; open the slot with a build that supports v%u, or delete the slot to "
                                "discard it",
                                slotName.c_str(), newerVersion, kOldestSupportedSaveVersion, kCurrentSaveVersion,
                                newerVersion);
                EventBus::Global().Publish<LoadCompleteEvent>({slotName, false});
                return false;
            }

            // A corrupt or interrupted write must not cost the player the slot: fall
            // back to the copy retained by the previous successful Save.
            const std::string backupPath = savePath + kSaveBackupSuffix;
            if (!IsConfinedSaveFilePath(backupPath) || !ReadFromFile(backupPath, data))
            {
                EventBus::Global().Publish<LoadCompleteEvent>({slotName, false});
                return false;
            }
            SPARK_LOG_WARN(Spark::LogCategory::Save,
                           "Load: slot '%s' was unreadable; recovered the retained last-good copy", slotName.c_str());
        }
        if (customStateValidator && !customStateValidator(data.customState))
        {
            EventBus::Global().Publish<LoadCompleteEvent>({slotName, false});
            return false;
        }
        std::unordered_map<std::string, std::string> stagedCustomState;
        try
        {
            // Complete every potentially-throwing caller-state allocation before
            // DeserializeWorld can enter its irreversible lifecycle commit.
            stagedCustomState = data.customState;
        }
        catch (const std::exception& error)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Save,
                           "Load: failed while staging transactional state: %s; caller custom state was not changed",
                           error.what());
            EventBus::Global().Publish<LoadCompleteEvent>({slotName, false});
            return false;
        }
        catch (...)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Save,
                           "Load: unknown failure while staging transactional state; caller custom state was not "
                           "changed");
            EventBus::Global().Publish<LoadCompleteEvent>({slotName, false});
            return false;
        }

        // Validation/deserialization failures are converted to false internally.
        // Live-storage preparation and lifecycle-observer exceptions deliberately
        // propagate: once topology or retirement can change, reporting an ordinary
        // false would overstate the rollback guarantee.
        const bool restored = DeserializeWorld(data, world);
        if (restored)
        {
            static_assert(noexcept(outCustomState.swap(stagedCustomState)));
            outCustomState.swap(stagedCustomState);
        }
        EventBus::Global().Publish<LoadCompleteEvent>({slotName, restored});
        return restored;
    }

    bool SaveSystem::QuickSave(World& world, const SaveMetadata& metadata)
    {
        SaveMetadata meta = metadata;
        if (meta.saveName.empty())
            meta.saveName = "Quick Save";
        return Save(m_quickSaveSlot, world, meta);
    }

    bool SaveSystem::QuickLoad(World& world)
    {
        return Load(m_quickSaveSlot, world);
    }

    bool SaveSystem::AutoSave(World& world, const SaveMetadata& metadata)
    {
        std::string slotName = "__autosave_" + std::to_string(m_currentAutoSaveIndex);
        m_currentAutoSaveIndex = (m_currentAutoSaveIndex + 1) % m_maxAutoSaves;
        return Save(slotName, world, metadata);
    }

    bool SaveSystem::DeleteSave(const std::string& slotName)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Save);
        if (!IsValidSlotName(slotName) || !IsConfinedSaveDirectory(m_saveDirectory))
        {
            return false;
        }
        try
        {
            std::string path = GetSavePath(slotName);
            if (path.empty())
            {
                return false;
            }
            const std::string backupPath = path + kSaveBackupSuffix;
            if (!IsConfinedSaveFilePath(path) || !IsConfinedSaveFilePath(backupPath))
            {
                return false;
            }

            // Remove the primary file first. Removing the retained last-good copy first
            // would destroy the only recoverable revision even when the primary remove
            // fails (locked file, permission denied) and DeleteSave reports "nothing was
            // deleted".
            const fs::path nativePath = NativeSavePath(path);
            const fs::path nativeBackupPath = NativeSavePath(backupPath);
            if (fs::exists(fs::symlink_status(nativePath)) && !fs::remove(nativePath))
            {
                return false;
            }

            // The primary is gone, so the retained copy must go too: Load() would
            // otherwise recover a slot the player just deleted. If it survives, the slot
            // is still listed and loadable, so the delete did not happen and must not be
            // reported as one.
            std::error_code backupError;
            fs::remove(nativeBackupPath, backupError);
            // libstdc++ reports ENOENT through the error code as well as not_found, so only
            // the file type decides whether the copy is gone.
            std::error_code backupStatusError;
            const bool backupGone =
                fs::symlink_status(nativeBackupPath, backupStatusError).type() == fs::file_type::not_found;
            if (backupError || !backupGone)
            {
                const std::string reason = backupError         ? backupError.message()
                                           : backupStatusError ? backupStatusError.message()
                                                               : std::string("it is still present");
                SPARK_LOG_WARN(Spark::LogCategory::Save,
                               "DeleteSave: slot '%s' primary removed but the retained copy '%s' could not be "
                               "removed (%s); the slot is still recoverable",
                               slotName.c_str(), backupPath.c_str(), reason.c_str());
                if (m_fileCache)
                {
                    m_fileCache->Invalidate(path);
                    m_fileCache->Invalidate(backupPath);
                }
                return false;
            }

            // A writer killed mid-save can leave full-size staging copies of the slot
            // (`<slot>.spark_save.tmp`, `<slot>.spark_save.bak.tmp`). Nothing reads them,
            // but only the next save to this slot would replace them, so a deleted slot
            // would otherwise keep them forever. Best effort, like the retained copy.
            std::error_code stagingError;
            fs::remove(path + ".tmp", stagingError);
            fs::remove(path + kSaveBackupSuffix + ".tmp", stagingError);
            if (m_fileCache)
            {
                // DeleteSave bypasses LocalFileCache for the filesystem operation;
                // evict both keys so a later Load cannot resurrect deleted bytes.
                m_fileCache->Invalidate(path);
                m_fileCache->Invalidate(path + kSaveBackupSuffix);
            }
            return true;
        }
        catch (const std::exception& e)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core, "Save system error (DeleteSave): %s", e.what());
            return false;
        }
        catch (...)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core, "Save system: unknown exception in DeleteSave");
            return false;
        }
    }

    std::vector<SaveMetadata> SaveSystem::GetSaveSlots() const
    {
        std::vector<SaveMetadata> slots;
        if (!IsConfinedSaveDirectory(m_saveDirectory))
        {
            return slots;
        }
        try
        {
            // A listed slot must be one Load()/DeleteSave()/GetSaveMetadata() accept, so
            // the slot name is taken from the file stem only when it passes the same
            // IsValidSlotName() gate, and the file is reopened through GetSavePath().
            // Reading the stem through TryPathToUtf8() matters: path::string() throws on
            // Windows for a name the ANSI code page cannot spell, and one such stray
            // file used to abort the whole listing and hide every real slot.
            const auto slotNameOf = [](const fs::path& stem) -> std::optional<std::string>
            {
                std::optional<std::string> name = FileUtils::TryPathToUtf8(stem);
                if (!name || !IsValidSlotName(*name))
                    return std::nullopt;
                return name;
            };

            std::vector<std::string> retainedSlots;
            for (const auto& entry : fs::directory_iterator(NativeSavePath(m_saveDirectory)))
            {
                const fs::path& entryPath = entry.path();
                if (SaveFileDurability::IsLinkOrReparsePoint(entryPath))
                {
                    continue;
                }
                if (entryPath.extension() == ".spark_save")
                {
                    const std::optional<std::string> slotName = slotNameOf(entryPath.stem());
                    if (!slotName)
                        continue;

                    // Metadata-only read: parse just the header + metadata block and stop
                    // before the (potentially large) entity data. Enumerating N save slots
                    // must not cost O(total bytes of all saves).
                    SaveMetadata meta;
                    if (ReadMetadataOnly(GetSavePath(*slotName), meta))
                    {
                        // Carry the slot identifier so a listed entry can be passed
                        // straight back to Load()/DeleteSave()/GetSaveMetadata().
                        meta.slotName = *slotName;
                        slots.push_back(std::move(meta));
                    }
                }
                else if (entryPath.extension() == kSaveBackupSuffix && entryPath.stem().extension() == ".spark_save")
                {
                    if (std::optional<std::string> slotName = slotNameOf(entryPath.stem().stem()))
                        retainedSlots.push_back(std::move(*slotName));
                }
            }

            // A slot whose primary file is missing or unreadable is still loadable from
            // its retained last-good copy: Load() and SaveExists() both recover it. Not
            // listing it here is what makes a recoverable slot disappear from the save UI.
            for (std::string& slotName : retainedSlots)
            {
                const bool alreadyListed =
                    std::any_of(slots.begin(), slots.end(),
                                [&slotName](const SaveMetadata& listed) { return listed.slotName == slotName; });
                if (alreadyListed)
                    continue;

                // Load() refuses the retained copy of a slot whose primary was written by
                // a newer build; listing that older copy would advertise a rollback.
                const std::string primary = GetSavePath(slotName);
                if (uint32_t newerVersion = 0; IsNewerFormatSaveFile(primary, newerVersion))
                    continue;

                SaveMetadata meta;
                if (ReadMetadataOnly(primary + kSaveBackupSuffix, meta))
                {
                    meta.slotName = std::move(slotName);
                    slots.push_back(std::move(meta));
                }
            }
        }
        catch (const std::exception& e)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core, "Save system error (GetSaveSlots): %s", e.what());
        }
        catch (...)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core, "Save system: unknown exception in GetSaveSlots");
        }

        // Sort by timestamp (newest first)
        std::sort(slots.begin(), slots.end(),
                  [](const SaveMetadata& a, const SaveMetadata& b) { return a.timestamp > b.timestamp; });
        return slots;
    }

    bool SaveSystem::GetSaveMetadata(const std::string& slotName, SaveMetadata& outMetadata) const
    {
        if (!IsValidSlotName(slotName) || !IsConfinedSaveDirectory(m_saveDirectory))
        {
            return false;
        }
        // Fast path: read only the metadata header, not the full entity payload.
        if (!ReadMetadataOnly(GetSavePath(slotName), outMetadata))
            return false;
        outMetadata.slotName = slotName;
        return true;
    }

    void SaveSystem::MarkComponentTransient(const std::string& typeName)
    {
        SPARK_REQUIRE_MSG(Spark::LogCategory::Save, !typeName.empty(),
                          "SaveSystem::MarkComponentTransient — typeName must not be empty");
        if (typeName.empty() || IsComponentTransient(typeName))
            return;
        m_transientComponentTypes.push_back(typeName);
    }

    bool SaveSystem::IsComponentTransient(const std::string& typeName) const
    {
        return std::find(m_transientComponentTypes.begin(), m_transientComponentTypes.end(), typeName) !=
               m_transientComponentTypes.end();
    }

    bool SaveSystem::SaveExists(const std::string& slotName) const
    {
        if (!IsValidSlotName(slotName) || !IsConfinedSaveDirectory(m_saveDirectory))
        {
            return false;
        }
        const std::string path = GetSavePath(slotName);
        if (path.empty() || !IsConfinedSaveFilePath(path))
        {
            return false;
        }
        std::error_code statusError;
        if (fs::symlink_status(NativeSavePath(path), statusError).type() == fs::file_type::regular && !statusError)
        {
            return true;
        }

        // A slot whose primary file was lost but whose retained last-good copy is
        // still present is loadable: Load() recovers from the .bak file. Reporting
        // it as missing here would hide a recoverable slot from the save UI and from
        // every SaveExists()-gated quickload.
        const std::string backupPath = path + kSaveBackupSuffix;
        if (!IsConfinedSaveFilePath(backupPath))
        {
            return false;
        }
        std::error_code backupError;
        return fs::symlink_status(NativeSavePath(backupPath), backupError).type() == fs::file_type::regular &&
               !backupError;
    }

    SaveData SaveSystem::SerializeWorld(World& world, const SaveMetadata& metadata) const
    {
        SaveData data;
        data.metadata = metadata;
        data.metadata.version = kCurrentSaveVersion;
        data.metadata.timestamp = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
                .count());

        auto& registry = world.GetRegistry();
        const auto& serializerRegistry = ComponentSerializerRegistry::GetInstance();
        const auto& componentFactory = Spark::ComponentFactory::Get();

        // Drive the snapshot from the component registry instead of a hard-coded type
        // list: every type that owns both factory operations and a serializer is saved,
        // including the ones a game module registers at runtime. Sorting the names keeps
        // the emitted component order stable between runs of the same build.
        std::vector<std::string> componentTypes = componentFactory.GetRegisteredNames();
        std::sort(componentTypes.begin(), componentTypes.end());

        std::unordered_map<uint32_t, size_t> entityIndices;
        auto&& entityStorage = registry.storage<entt::entity>();
        for (auto&& [entity] : entityStorage.each())
        {
            SerializedEntity se;
            se.entityID = static_cast<uint32_t>(entity);

            auto* name = world.GetComponent<NameComponent>(entity);
            se.name = name ? name->name : "";

            for (const std::string& typeName : componentTypes)
            {
                // NameComponent has exactly one wire representation: SerializedEntity::name.
                if (typeName == "NameComponent" || !serializerRegistry.HasSerializer(typeName))
                    continue;

                // Runtime-only components are rebuilt by their owning system; persisting
                // them would widen every save with per-frame state.
                if (IsComponentTransient(typeName))
                    continue;

                const Spark::ComponentOps* operations = componentFactory.GetOperations(typeName);
                if (!operations || !operations->has || !operations->getRaw || !operations->has(&world, se.entityID))
                    continue;

                if (const void* component = operations->getRaw(&world, se.entityID))
                    se.components.push_back(serializerRegistry.Serialize(typeName, component));
            }

            // Named entities are kept even without a serializable component: they remain
            // addressable on reload and can still anchor a saved hierarchy edge.
            if (!se.components.empty() || !se.name.empty())
            {
                entityIndices.emplace(se.entityID, data.entities.size());
                data.entities.push_back(std::move(se));
            }
        }

        // Encode each hierarchy edge as the parent's index in data.entities. An edge
        // whose parent was not serialized degrades to a root instead of a dangling
        // reference, so the snapshot is always self-consistent.
        for (SerializedEntity& serializedEntity : data.entities)
        {
            const auto transform =
                std::find_if(serializedEntity.components.begin(), serializedEntity.components.end(),
                             [](const SerializedComponent& component) { return component.typeName == "Transform"; });
            if (transform == serializedEntity.components.end())
                continue;

            std::string encodedParent = kTransformParentNone;
            const auto* live = world.GetComponent<Transform>(static_cast<EntityID>(serializedEntity.entityID));
            if (live && live->parent != entt::null)
            {
                const auto parentIndex = entityIndices.find(static_cast<uint32_t>(live->parent));
                if (parentIndex != entityIndices.end())
                    encodedParent = std::to_string(parentIndex->second);
            }
            transform->properties[kTransformParentProperty] = std::move(encodedParent);
        }

        return data;
    }

    bool SaveSystem::MigrateToCurrentVersion(SaveData& data)
    {
        return MigrateSaveDataToCurrentVersion(data);
    }

    bool SaveSystem::DeserializeWorld(const SaveData& data, World& world) const
    {
        if (!IsSupportedSaveVersion(data.metadata.version))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Save,
                           "DeserializeWorld: save version %u is unsupported; supported versions are %u..%u",
                           data.metadata.version, kOldestSupportedSaveVersion, kCurrentSaveVersion);
            return false;
        }

        const auto& serializerRegistry = ComponentSerializerRegistry::GetInstance();
        const auto& componentFactory = Spark::ComponentFactory::Get();
        SaveData migratedData;
        World candidateWorld{World::EntityEventCleanupMode::Suppressed};
        World canonicalEntityWorld;
        struct StagedStorage
        {
            std::string typeName;
            Spark::ComponentOps::HasFn has = nullptr;
            Spark::ComponentOps::PrepareStorageFn prepare = nullptr;
            Spark::ComponentOps::SwapStorageContentsFn swap = nullptr;
        };
        struct ReboundNotification
        {
            Spark::ComponentOps::NotifyReboundFn notify = nullptr;
            EntityID entity = entt::null;
        };
        std::vector<StagedStorage> stagedStorages;
        std::vector<ReboundNotification> reboundNotifications;
        std::vector<World::EntityRetirementPlan> liveRetirementPlans;
        std::vector<EntityID> incomingEntities;
        std::vector<EntityID> canonicalEntities;
        try
        {
            if (!ValidateSaveDataShape(data, "DeserializeWorld"))
                return false;

            migratedData = data;
            if (!MigrateToCurrentVersion(migratedData))
                return false;

            // Freeze every incoming entity identifier before invoking extension
            // deserializers. A callback must not be able to create/destroy an
            // entity and influence the identifier assigned to a later record.
            incomingEntities.reserve(migratedData.entities.size());
            canonicalEntities.reserve(migratedData.entities.size());
            for (const auto& serializedEntity : migratedData.entities)
            {
                incomingEntities.push_back(candidateWorld.CreateEntity(serializedEntity.name));
                canonicalEntities.push_back(canonicalEntityWorld.CreateEntity());
            }

            if (incomingEntities != canonicalEntities)
                throw std::runtime_error("candidate entity identifiers do not match the pristine allocation plan");

            for (size_t entityIndex = 0; entityIndex < migratedData.entities.size(); ++entityIndex)
            {
                const auto& serializedEntity = migratedData.entities[entityIndex];
                const EntityID entity = incomingEntities[entityIndex];
                for (const auto& component : serializedEntity.components)
                {
                    if (!serializerRegistry.HasSerializer(component.typeName))
                    {
                        SPARK_LOG_WARN(Spark::LogCategory::Save,
                                       "DeserializeWorld: no deserializer is registered for component '%s'; "
                                       "the live world was not changed",
                                       component.typeName.c_str());
                        return false;
                    }

                    serializerRegistry.Deserialize(component.typeName, candidateWorld, entity, component);
                }
            }

            // Rebuild hierarchy edges inside the candidate now that every Transform has
            // been materialized. Candidate identifiers are exactly the identifiers the
            // live world adopts after the payload swap, so the restored parent/children
            // links are already correct at commit time. SetParent only rewrites existing
            // Transform values, so candidate storage topology is unchanged. A rejected
            // edge (cycle or self-parent) fails the whole restore.
            for (size_t entityIndex = 0; entityIndex < migratedData.entities.size(); ++entityIndex)
            {
                const SerializedComponent* transform = FindTransformRecord(migratedData.entities[entityIndex]);
                if (!transform)
                    continue;

                long long parentIndex = -1;
                if (!ParseTransformParentIndex(*transform, parentIndex))
                    throw std::runtime_error("serialized Transform carries a malformed parent index");
                if (parentIndex < 0)
                    continue;

                if (static_cast<size_t>(parentIndex) >= incomingEntities.size() ||
                    !candidateWorld.SetParent(incomingEntities[entityIndex],
                                              incomingEntities[static_cast<size_t>(parentIndex)]))
                {
                    throw std::runtime_error("serialized hierarchy edge could not be restored");
                }
            }

            // Resolve every operation and prove each declared component was
            // materialized in the candidate before touching the live registry.
            std::unordered_set<std::string> stagedTypes;
            auto stageComponentType = [&](const std::string& typeName)
            {
                if (!stagedTypes.insert(typeName).second)
                    return;

                const Spark::ComponentOps* operations = componentFactory.GetOperations(typeName);
                if (!operations || !operations->add || !operations->has || !operations->remove || !operations->getRaw ||
                    !operations->prepareStorage || !operations->swapStorageContents || !operations->notifyRebound)
                {
                    throw std::runtime_error("component '" + typeName +
                                             "' has incomplete transactional component operations");
                }

                stagedStorages.push_back(
                    {typeName, operations->has, operations->prepareStorage, operations->swapStorageContents});
            };

            std::unordered_map<std::string, std::unordered_set<uint32_t>> declaredComponentEntities;
            for (size_t entityIndex = 0; entityIndex < migratedData.entities.size(); ++entityIndex)
            {
                const auto& serializedEntity = migratedData.entities[entityIndex];
                const uint32_t entity = static_cast<uint32_t>(incomingEntities[entityIndex]);
                if (!serializedEntity.name.empty())
                {
                    stageComponentType("NameComponent");
                    declaredComponentEntities["NameComponent"].insert(entity);
                }
                for (const auto& component : serializedEntity.components)
                {
                    stageComponentType(component.typeName);
                    declaredComponentEntities[component.typeName].insert(entity);
                }
            }

            auto&& candidateEntityStorage = candidateWorld.GetRegistry().storage<entt::entity>();
            if (candidateEntityStorage.size() != incomingEntities.size() ||
                candidateEntityStorage.free_list() != incomingEntities.size())
            {
                throw std::runtime_error("candidate entity storage contains transient allocation residue");
            }
            if (candidateWorld.GetEntityCount() != incomingEntities.size())
                throw std::runtime_error("candidate entity count does not match the serialized snapshot");

            std::vector<EntityID> candidateEntities;
            candidateEntities.reserve(candidateWorld.GetEntityCount());
            for (auto&& [entity] : candidateEntityStorage.each())
                candidateEntities.push_back(entity);

            auto expectedEntities = incomingEntities;
            const auto entityLess = [](EntityID left, EntityID right)
            { return static_cast<uint32_t>(left) < static_cast<uint32_t>(right); };
            std::sort(candidateEntities.begin(), candidateEntities.end(), entityLess);
            std::sort(expectedEntities.begin(), expectedEntities.end(), entityLess);
            if (candidateEntities != expectedEntities)
                throw std::runtime_error("candidate entity identifiers do not match the serialized snapshot");

            size_t candidateStorageCount = 0;
            for ([[maybe_unused]] auto&& storage : candidateWorld.GetRegistry().storage())
                ++candidateStorageCount;
            if (candidateStorageCount != stagedStorages.size())
                throw std::runtime_error("candidate world contains an undeclared component storage");

            for (const StagedStorage& storage : stagedStorages)
            {
                const auto declared = declaredComponentEntities.find(storage.typeName);
                if (declared == declaredComponentEntities.end())
                    throw std::runtime_error("candidate component type '" + storage.typeName + "' was not declared");
                for (const EntityID entity : incomingEntities)
                {
                    const uint32_t rawEntity = static_cast<uint32_t>(entity);
                    const bool expected = declared->second.contains(rawEntity);
                    const bool actual = storage.has(&candidateWorld, rawEntity);
                    if (actual != expected)
                    {
                        throw std::runtime_error("candidate component topology for '" + storage.typeName +
                                                 "' does not match the serialized snapshot");
                    }
                }
            }

            size_t notificationCount = 0;
            for (const auto& serializedEntity : migratedData.entities)
            {
                const size_t entityNotifications =
                    serializedEntity.components.size() + (serializedEntity.name.empty() ? 0u : 1u);
                if (entityNotifications > std::numeric_limits<size_t>::max() - notificationCount)
                    throw std::runtime_error("reactive notification count overflow");
                notificationCount += entityNotifications;
            }
            reboundNotifications.reserve(notificationCount);

            for (size_t entityIndex = 0; entityIndex < migratedData.entities.size(); ++entityIndex)
            {
                const auto& serializedEntity = migratedData.entities[entityIndex];
                const EntityID entity = incomingEntities[entityIndex];
                auto stageNotification = [&](const std::string& typeName)
                {
                    const Spark::ComponentOps* operations = componentFactory.GetOperations(typeName);
                    if (!operations || !operations->has || !operations->notifyRebound)
                        throw std::runtime_error("component '" + typeName + "' lost its reactive rebind operation");
                    if (!operations->has(&candidateWorld, static_cast<uint32_t>(entity)))
                        throw std::runtime_error("component '" + typeName +
                                                 "' was not materialized by its deserializer");
                    reboundNotifications.push_back({operations->notifyRebound, entity});
                };

                if (!serializedEntity.name.empty())
                    stageNotification("NameComponent");
                for (const auto& component : serializedEntity.components)
                    stageNotification(component.typeName);
            }

            // Snapshot every hierarchy edge while allocation failures can still
            // return false without touching live registry topology or lifecycle.
            auto&& currentStorage = world.GetRegistry().storage<entt::entity>();
            liveRetirementPlans.reserve(world.GetEntityCount());
            for (auto&& [entity] : currentStorage.each())
                liveRetirementPlans.push_back(world.PrepareEntityRetirement(entity));
        }
        catch (const std::exception& error)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Save,
                           "DeserializeWorld: pre-commit validation or candidate restore failed: %s; "
                           "the live world was not changed",
                           error.what());
            return false;
        }
        catch (...)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Save,
                           "DeserializeWorld: pre-commit validation or candidate restore failed unexpectedly; "
                           "the live world was not changed");
            return false;
        }

        // This is the explicit live-registry boundary. All recoverable data,
        // operation, allocation, and candidate-presence checks are complete.
        // Preparing a previously absent pool may change registry topology before
        // retirement; any exception from this point propagates and must not be
        // reported as an ordinary unchanged-world false.
        for (const StagedStorage& storage : stagedStorages)
            storage.prepare(&world);

        // Use the World's lifecycle path so hierarchy links, EnTT destroy
        // observers, and per-entity event subscriptions are retired before
        // incoming identifiers can be reused. Observer exceptions are programmer
        // faults and deliberately propagate; catching here cannot roll back their
        // side effects and must not masquerade as an ordinary unchanged-world false.
        for (const World::EntityRetirementPlan& plan : liveRetirementPlans)
            world.DestroyEntity(plan);
        for (const EntityID entity : incomingEntities)
            Spark::EntityEventBus::Global().RemoveEntity(static_cast<Spark::EventEntityID>(entity));

        // All allocations and type lookups are complete. These exchanges are
        // noexcept and intentionally avoid registry move-assignment, which would
        // transplant signal objects away from live observers.
        for (const StagedStorage& storage : stagedStorages)
            storage.swap(&world, &candidateWorld);

        using EntityPayloadStorage = entt::basic_storage<entt::entity>;
        auto& destinationEntities = world.GetRegistry().storage<entt::entity>();
        // The candidate is intentionally not the source of allocator metadata:
        // even a callback that mutates start_from() without changing active IDs
        // must not influence future live-world entity allocation.
        auto& sourceEntities = canonicalEntityWorld.GetRegistry().storage<entt::entity>();
        static_cast<EntityPayloadStorage&>(destinationEntities)
            .swap(static_cast<EntityPayloadStorage&>(sourceEntities));

        // Payload exchange bypasses live on_construct signals. Every production
        // EnTT lifecycle subscriber is ReactiveSystem, which consumes on_update
        // with the same rebuild path as construction. Re-publish that explicit
        // rebind signal for every incoming component, including canonical names.
        for (const ReboundNotification& notification : reboundNotifications)
            notification.notify(&world, static_cast<uint32_t>(notification.entity));
        return true;
    }

    bool SaveSystem::WriteToFile(const std::string& filepath, const SaveData& data) const
    {
        try
        {
            std::string encoded;
            if (!EncodeSaveFileBytes(data, encoded))
                return false;

            if (!IsConfinedSaveFilePath(filepath) || !IsConfinedSaveFilePath(filepath + kSaveBackupSuffix))
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Save,
                                "WriteToFile: refusing unsafe or link-escaping destination '%s'", filepath.c_str());
                return false;
            }

            // SetSaveDirectory() promises the directory is created on the next Save.
            // Without this the temp-file open failed and every Save returned false with
            // a misleading "cannot open temp file" error.
            const std::filesystem::path outputPath = NativeSavePath(filepath);
            if (outputPath.has_parent_path())
            {
                if (SaveFileDurability::PathContainsLinkOrReparseEscape(outputPath.parent_path()))
                {
                    return false;
                }
                std::error_code directoryError;
                std::filesystem::create_directories(outputPath.parent_path(), directoryError);
                if (!std::filesystem::is_directory(std::filesystem::symlink_status(outputPath.parent_path())) ||
                    SaveFileDurability::PathContainsLinkOrReparseEscape(outputPath.parent_path()))
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Save, "WriteToFile: cannot create save directory '%s': %s",
                                    outputPath.parent_path().string().c_str(), directoryError.message().c_str());
                    return false;
                }
            }

            // Stage the encoded revision in a sibling temp file and rename it over the slot
            // (prevents corruption on crash). The staging file is created exclusively and
            // never through a link planted at its predictable name.
            const std::string tmpPath = filepath + ".tmp";
            const std::filesystem::path nativeTmpPath = NativeSavePath(tmpPath);
            const std::filesystem::path nativeBackupPath = NativeSavePath(filepath + kSaveBackupSuffix);

            // WriteStagingFile removes the staging file it created when it fails.
            std::error_code ec;
            if (!SaveFileDurability::WriteStagingFile(nativeTmpPath, encoded, ec))
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Save, "WriteToFile: cannot write temp file '%s': %s",
                                tmpPath.c_str(), ec.message().c_str());
                return false;
            }

            // Retain the previous revision as the last-good copy before the destination
            // is overwritten, so an interrupted or corrupted write never leaves the slot
            // without usable data. Load() falls back to this file.
            //
            // The retention is a copy, never a rename: renaming the live slot away first
            // opens a window in which the slot file does not exist at all. A failing
            // replace below - or a crash in that window - would then delete the slot from
            // SaveExists()/GetSaveSlots() even though the data survived in the .bak file.
            // Copying leaves a valid slot file on disk at every step of the write.
            std::error_code backupError;
            const auto existingStatus = std::filesystem::symlink_status(outputPath, backupError);
            const bool destinationMissing = existingStatus.type() == std::filesystem::file_type::not_found;
            if (!destinationMissing && backupError)
            {
                SPARK_LOG_WARN(Spark::LogCategory::Save,
                               "WriteToFile: could not inspect the existing save '%s': %s; aborting replace",
                               filepath.c_str(), backupError.message().c_str());
                std::error_code removeError;
                std::filesystem::remove(nativeTmpPath, removeError);
                return false;
            }
            const bool destinationExists = !destinationMissing;
            if (destinationExists && existingStatus.type() != std::filesystem::file_type::regular)
            {
                std::error_code removeError;
                std::filesystem::remove(nativeTmpPath, removeError);
                return false;
            }
            if (destinationExists)
            {
                SaveData previousRevision;
                if (ReadFromFile(filepath, previousRevision))
                {
                    // Staged and renamed, never copied in place: an in-place copy truncates
                    // the retained file first, so a process killed mid-copy destroyed the
                    // last-good copy (found by the AtomicWrite_ SIGKILL rehearsal).
                    std::error_code rotateError;
                    if (!SaveFileDurability::CopyFileAtomically(outputPath, nativeBackupPath, rotateError))
                    {
                        SPARK_LOG_WARN(Spark::LogCategory::Save,
                                       "WriteToFile: could not retain the last-good copy of '%s': %s; aborting replace",
                                       filepath.c_str(), rotateError.message().c_str());
                        std::error_code removeError;
                        std::filesystem::remove(nativeTmpPath, removeError);
                        return false;
                    }
                }
                else if (uint32_t newerVersion = 0; IsNewerFormatSaveFile(filepath, newerVersion))
                {
                    // A newer build's save is unreadable here only because this build is
                    // older. Replacing it would be a destructive downgrade of data that is
                    // still valid, so the write is refused and both files stay untouched.
                    SPARK_LOG_ERROR(Spark::LogCategory::Save,
                                    "WriteToFile: refusing to overwrite '%s': it was written by a newer SparkEngine "
                                    "build (save format v%u; this build writes v%u). Save to a different slot, or "
                                    "delete this slot explicitly to discard the newer data",
                                    filepath.c_str(), newerVersion, kCurrentSaveVersion);
                    std::error_code removeError;
                    std::filesystem::remove(nativeTmpPath, removeError);
                    return false;
                }
                else
                {
                    // Never overwrite a valid retained copy with bytes that failed
                    // structural/integrity validation. The new temp file can still
                    // replace the unreadable primary atomically.
                    SPARK_LOG_WARN(Spark::LogCategory::Save,
                                   "WriteToFile: existing save '%s' is unreadable; preserving any retained copy",
                                   filepath.c_str());
                }
            }

            // Replace the destination atomically. std::filesystem::rename does not
            // replace an existing file on Windows, which broke every second save to
            // the same slot (including QuickSave).
            const SaveFileDurability::ReplaceOutcome replaced =
                SaveFileDurability::ReplaceFileAtomically(nativeTmpPath, outputPath, ec);
            if (replaced == SaveFileDurability::ReplaceOutcome::NotCommitted)
            {
                SPARK_LOG_WARN(Spark::LogCategory::Core, "Save system: atomic replace failed %s -> %s: %s",
                               tmpPath.c_str(), filepath.c_str(), ec.message().c_str());
                std::error_code removeError;
                std::filesystem::remove(nativeTmpPath, removeError);
                return false;
            }
            if (replaced == SaveFileDurability::ReplaceOutcome::CommittedNotDurable)
            {
                // The slot already names the new revision, so this save succeeded; only the
                // directory sync that makes the rename survive a power loss failed.
                SPARK_LOG_WARN(Spark::LogCategory::Save,
                               "WriteToFile: '%s' was replaced but the directory sync failed (%s); the new "
                               "revision may not survive a power loss",
                               filepath.c_str(), ec.message().c_str());
            }

            // Invalidate any cached copy so future reads see the new data. The retained
            // last-good copy was rewritten too, so its cache entry is stale as well.
            if (m_fileCache)
            {
                m_fileCache->Invalidate(filepath);
                m_fileCache->Invalidate(filepath + kSaveBackupSuffix);
            }

            return true;
        }
        catch (const std::exception& e)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core, "Save system error (WriteToFile): %s", e.what());
            // Clean up temp file on failure
            std::error_code ec;
            std::filesystem::remove(NativeSavePath(filepath + ".tmp"), ec);
            return false;
        }
        catch (...)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core, "Save system: unknown exception in WriteToFile");
            std::error_code ec;
            std::filesystem::remove(NativeSavePath(filepath + ".tmp"), ec);
            return false;
        }
    }

    bool SaveSystem::ReadFromFile(const std::string& filepath, SaveData& outData) const
    {
        try
        {
            std::vector<uint8_t> fileData;
            if (!ReadSaveFileSnapshot(filepath, m_fileCache, "ReadFromFile", fileData))
                return false;
            return DecodeSaveFileBytes(fileData, filepath, outData);
        }
        catch (const std::exception& e)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core, "Save system error (ReadFromFile): %s", e.what());
            return false;
        }
        catch (...)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core, "Save system: unknown exception in ReadFromFile");
            return false;
        }
    }

    bool SaveSystem::ReadMetadataOnly(const std::string& filepath, SaveMetadata& outMetadata) const
    {
        try
        {
            std::vector<uint8_t> fileData;
            if (!ReadSaveFileSnapshot(filepath, m_fileCache, "ReadMetadataOnly", fileData))
                return false;
            return DecodeSaveMetadataBytes(fileData, filepath, outMetadata);
        }
        catch (const std::exception& e)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core, "Save system error (ReadMetadataOnly): %s", e.what());
            return false;
        }
        catch (...)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core, "Save system: unknown exception in ReadMetadataOnly");
            return false;
        }
    }

    bool SaveSystem::IsValidSlotName(const std::string& slotName)
    {
        if (slotName.empty() || slotName.size() > 64)
        {
            return false;
        }
        if (SaveFileDurability::HasControlOrNullChars(slotName) ||
            SaveFileDurability::IsWindowsReservedDeviceName(slotName))
        {
            return false;
        }
        for (char c : slotName)
        {
            if (!IsAsciiSlotChar(c))
            {
                return false;
            }
        }
        return true;
    }

    std::string SaveSystem::GetSavePath(const std::string& slotName) const
    {
        if (!IsValidSlotName(slotName))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Core, "SaveSystem: Invalid slot name '%s' — rejected",
                            slotName.c_str());
            return {};
        }
        return m_saveDirectory + "/" + slotName + ".spark_save";
    }

    std::string SaveSystem::Console_ListSaves() const
    {
        auto slots = GetSaveSlots();
        std::ostringstream ss;
        ss << "=== Save Slots (" << slots.size() << ") ===\n";
        for (const auto& slot : slots)
        {
            ss << "  " << slot.slotName << " — " << slot.saveName << " [" << slot.sceneName
               << ", HP:" << slot.playerHealth << ", Time:" << slot.playTime << "s]\n";
        }
        return ss.str();
    }

    std::string SaveSystem::Console_GetSaveInfo(const std::string& slotName) const
    {
        SaveMetadata meta;
        if (!GetSaveMetadata(slotName, meta))
            return "Save '" + slotName + "' not found\n";

        std::ostringstream ss;
        ss << "=== Save: " << meta.saveName << " ===\n";
        ss << "Scene: " << meta.sceneName << "\n";
        ss << "Class: " << meta.playerClass << "\n";
        ss << "Play Time: " << meta.playTime << "s\n";
        ss << "Health: " << meta.playerHealth << "\n";
        ss << "Armor: " << meta.playerArmor << "\n";
        ss << "K/D: " << meta.playerKills << "/" << meta.playerDeaths << "\n";
        ss << "Position: (" << meta.playerPosition.x << ", " << meta.playerPosition.y << ", " << meta.playerPosition.z
           << ")\n";
        return ss.str();
    }

} // namespace Spark
