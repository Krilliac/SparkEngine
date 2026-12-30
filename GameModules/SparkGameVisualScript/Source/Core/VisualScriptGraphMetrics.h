/**
 * @file VisualScriptGraphMetrics.h
 * @brief Optional v1 graph metadata for the runtime inspector, independent of script execution.
 */
#pragma once

#include <Spark/JsonUtils.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Spark::VisualScriptDemo
{
    struct GraphMetrics
    {
        uint32_t nodes;
        uint32_t connections;
        uint32_t variables;
    };

    // The demo's largest authored graph is under 64 KiB. Leave room for workshop edits.
    inline constexpr std::size_t GraphMetadataByteLimit = 1024u * 1024u;

    /// Read topology only. Compilation and the execution entry points come from the generated .as file.
    [[nodiscard]] inline std::optional<GraphMetrics> DecodeGraphMetrics(std::string_view text,
                                                                        std::string_view expectedClass)
    {
        Spark::Json::JsonLimits limits;
        limits.maxBytes = GraphMetadataByteLimit;
        limits.maxDepth = 32;
        limits.maxNodes = 65536;
        limits.rejectDuplicateKeys = true;
        Spark::Json::Value parsed;
        if (!Spark::Json::ParseBounded(text, limits, &parsed))
        {
            return std::nullopt;
        }

        const auto& root = parsed;
        const auto& nodes = root["nodes"];
        const auto& variables = root["variables"];
        const auto& wires = root["connections"];
        if (root["format"].AsString() != "spark.vscript" || root["version"].AsNumber() != 1 || expectedClass.empty() ||
            root["className"].AsString() != expectedClass || !nodes.IsArray() || !variables.IsArray() ||
            !wires.IsArray())
        {
            return std::nullopt;
        }

        const auto index = [](const Spark::Json::Value& item) -> std::optional<uint32_t>
        {
            const double value = item.AsNumber(-1);
            if (!std::isfinite(value) || value < 0 || value > UINT32_MAX || std::floor(value) != value)
            {
                return std::nullopt;
            }
            return static_cast<uint32_t>(value);
        };
        std::unordered_map<uint32_t, const Spark::Json::Value*> byId;
        byId.reserve(nodes.Size());
        for (std::size_t i = 0; i < nodes.Size(); ++i)
        {
            const auto& node = nodes[i];
            const auto id = index(node["id"]);
            if (!id || node["type"].AsString().empty() || !byId.emplace(*id, &node).second)
            {
                return std::nullopt;
            }
            if ((node.HasKey("inputs") && !node["inputs"].IsArray()) ||
                (node.HasKey("outputs") && !node["outputs"].IsArray()))
            {
                return std::nullopt;
            }
        }
        const auto endpoint = [&](const Spark::Json::Value& pair, const char* direction)
        {
            if (!pair.IsArray() || pair.Size() != 2)
            {
                return false;
            }
            const auto id = index(pair[std::size_t{0}]);
            const auto pin = index(pair[std::size_t{1}]);
            if (!id || !pin)
            {
                return false;
            }
            const auto found = byId.find(*id);
            if (found == byId.end())
            {
                return false;
            }
            const auto& pins = (*found->second)[direction];
            return *pin < pins.Size() && !pins[*pin]["kind"].AsString().empty();
        };
        for (std::size_t i = 0; i < wires.Size(); ++i)
        {
            if (!endpoint(wires[i]["from"], "outputs") || !endpoint(wires[i]["to"], "inputs"))
            {
                return std::nullopt;
            }
        }
        for (std::size_t i = 0; i < variables.Size(); ++i)
        {
            if (variables[i]["name"].AsString().empty() || variables[i]["type"].AsString().empty())
            {
                return std::nullopt;
            }
        }
        return GraphMetrics{static_cast<uint32_t>(nodes.Size()), static_cast<uint32_t>(wires.Size()),
                            static_cast<uint32_t>(variables.Size())};
    }

    [[nodiscard]] inline std::optional<GraphMetrics> ReadGraphMetrics(const std::filesystem::path& path,
                                                                      std::string_view expectedClass)
    {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec))
        {
            return std::nullopt;
        }
        const auto size = std::filesystem::file_size(path, ec);
        if (ec || size == 0 || size > GraphMetadataByteLimit)
        {
            return std::nullopt;
        }
        std::ifstream input(path, std::ios::binary);
        std::string text(static_cast<std::size_t>(size), '\0');
        // Reject both truncation and growth during a graph save. Never stream past the original bound.
        if (!input.read(text.data(), static_cast<std::streamsize>(size)) ||
            input.peek() != std::char_traits<char>::eof() || input.bad())
        {
            return std::nullopt;
        }
        return DecodeGraphMetrics(text, expectedClass);
    }
} // namespace Spark::VisualScriptDemo
