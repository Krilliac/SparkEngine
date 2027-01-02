/**
 * @brief Shared standalone marker format. Only the opaque game ID is a path component.
 */
#pragma once

#include <string>
#include <string_view>

namespace Spark::Standalone
{
    inline constexpr std::string_view MarkerPrefix =
        R"({"version":1,"scene":"Startup.sparkscene","manifest":"spark.modules.json","saveId":")";

    inline bool ValidGameId(std::string_view id)
    {
        return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == std::string_view::npos;
    }

    inline std::string Marker(const std::string& id, bool scripts)
    {
        return std::string(MarkerPrefix) + id + (scripts ? R"(","scripts":true})" : R"(","scripts":false})");
    }

    inline bool ParseMarker(std::string_view text, std::string& id, bool& scripts)
    {
        if (!text.starts_with(MarkerPrefix))
        {
            return false;
        }
        id = text.substr(MarkerPrefix.size(), 32);
        scripts = text.ends_with("true}");
        return ValidGameId(id) && text == Marker(id, scripts);
    }
} // namespace Spark::Standalone
