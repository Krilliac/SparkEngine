/**
 * @file ShowcaseLocalization.cpp
 * @brief Validated loading and lookup of the SparkGame showcase string tables
 */

#include "ShowcaseLocalization.h"

#include <Spark/NativeDiagnostics.h>
#include <array>

#include <utility>

namespace ShowcaseLocalization
{
    namespace
    {
        std::string PathUtf8(const std::filesystem::path& path)
        {
            const auto text = path.generic_u8string();
            return {text.begin(), text.end()};
        }
    } // namespace

    bool LoadShowcaseStrings(Spark::LocalizationSystem& localization, const std::filesystem::path& root,
                             std::string* error)
    {
        auto fail = [error](std::string message)
        {
            if (error)
            {
                *error = std::move(message);
            }
            return false;
        };

        std::array<const char*, std::size(kShowcaseStrings)> keys{};
        for (size_t i = 0; i < keys.size(); ++i)
        {
            keys[i] = kShowcaseStrings[i].key;
        }
        for (const auto& language : kShowcaseLanguageFiles)
        {
            const std::string path = PathUtf8(root / language[1]);
            std::string missingKey;
            if (!Spark::NativeDiagnostics::ValidateStringTableKeys(path, keys.data(), keys.size(), missingKey))
            {
                if (missingKey.empty())
                {
                    return fail(std::string("cannot load showcase strings from ") + language[1]);
                }
                return fail(std::string(language[1]) + " is missing key " + missingKey);
            }
        }

        for (const auto& language : kShowcaseLanguageFiles)
        {
            if (!Spark::NativeDiagnostics::LocalizationLoadLanguage(localization, language[0],
                                                                    PathUtf8(root / language[1])))
            {
                return fail(std::string("localization system rejected ") + language[1]);
            }
        }
        return true;
    }

    std::string ShowcaseText(const Spark::LocalizationSystem* localization, std::string_view key)
    {
        std::string keyString(key); // not const: the fallback return moves it
        if (localization)
        {
            std::string text = Spark::NativeDiagnostics::LocalizationGetString(*localization, keyString);
            if (text != keyString)
            {
                return text;
            }
        }
        for (const ShowcaseString& entry : kShowcaseStrings)
        {
            if (key == entry.key)
            {
                return entry.english;
            }
        }
        return keyString;
    }

} // namespace ShowcaseLocalization
