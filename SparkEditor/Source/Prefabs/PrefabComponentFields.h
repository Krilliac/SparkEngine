/**
 * @file PrefabComponentFields.h
 * @brief Reads and writes prefab component fields through the scene serialization interfaces.
 */
#pragma once

#include "PrefabAsset.h"
#include "../SceneSystem/SceneComponentCodec.h"
#include <charconv>

namespace SparkEditor
{
    // Keep SPARKPREFAB 2 portable: wide integers use decimal strings, float2 uses a padded
    // float3, and payload names cannot collide with the component's own enabled flag.
    class PrefabComponentFields final : public SceneComponentFieldWriter, public SceneComponentFieldReader
    {
      public:
        decltype(SerializedComponent::properties) fields;

        bool HasExactly(std::span<const std::string_view> names) const override
        {
            return fields.size() == names.size() + 2 && fields.contains("enabled") && fields.contains("schema") &&
                   std::all_of(names.begin(), names.end(), [&](auto name) { return fields.contains(Key(name)); });
        }

        bool WriteBool(std::string_view name, bool value) override { return fields.emplace(Key(name), value).second; }

        bool ReadBool(std::string_view name, bool& value) const override { return Get(name, value); }

        bool WriteSigned(std::string_view name, int64_t value) override
        {
            return fields.emplace(Key(name), std::to_string(value)).second;
        }

        bool ReadSigned(std::string_view name, int64_t& value) const override { return GetInteger(name, value); }

        bool WriteUnsigned(std::string_view name, uint64_t value) override
        {
            return fields.emplace(Key(name), std::to_string(value)).second;
        }

        bool ReadUnsigned(std::string_view name, uint64_t& value) const override { return GetInteger(name, value); }

        bool WriteFloat(std::string_view name, float value) override { return fields.emplace(Key(name), value).second; }

        bool ReadFloat(std::string_view name, float& value) const override { return Get(name, value); }

        bool WriteString(std::string_view name, std::string_view value) override
        {
            return fields.emplace(Key(name), std::string(value)).second;
        }

        bool ReadString(std::string_view name, std::string& value) const override { return Get(name, value); }

        bool WriteFloat2(std::string_view name, const XMFLOAT2& value) override
        {
            return fields.emplace(Key(name), XMFLOAT3{value.x, value.y, 0.0f}).second;
        }

        bool ReadFloat2(std::string_view name, XMFLOAT2& value) const override
        {
            XMFLOAT3 stored{};
            if (!Get(name, stored) || stored.z != 0.0f)
            {
                return false;
            }
            value = XMFLOAT2{stored.x, stored.y};
            return true;
        }

        bool WriteFloat3(std::string_view name, const XMFLOAT3& value) override
        {
            return fields.emplace(Key(name), value).second;
        }

        bool ReadFloat3(std::string_view name, XMFLOAT3& value) const override { return Get(name, value); }

        bool WriteFloat4(std::string_view name, const XMFLOAT4& value) override
        {
            return fields.emplace(Key(name), value).second;
        }

        bool ReadFloat4(std::string_view name, XMFLOAT4& value) const override { return Get(name, value); }

      private:
        static std::string Key(std::string_view name) { return "payload." + std::string(name); }

        template <typename T> bool Get(std::string_view name, T& value) const
        {
            const auto it = fields.find(Key(name));
            if (it == fields.end())
            {
                return false;
            }
            const auto* field = std::get_if<T>(&it->second);
            if (!field)
            {
                return false;
            }
            value = *field;
            return true;
        }

        template <typename T> bool GetInteger(std::string_view name, T& value) const
        {
            std::string text;
            if (!Get(name, text))
            {
                return false;
            }
            const auto* end = text.data() + text.size();
            const auto result = std::from_chars(text.data(), end, value);
            return result.ec == std::errc{} && result.ptr == end;
        }
    };
} // namespace SparkEditor
