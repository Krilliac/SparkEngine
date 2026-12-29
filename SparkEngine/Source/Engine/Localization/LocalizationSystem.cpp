/**
 * @file LocalizationSystem.cpp
 * @brief Implementation of the localization and string table system
 */

#include "LocalizationSystem.h"
#include "../../Core/FaultIsolation.h"
#include "../../Utils/ContainerUtils.h"
#include "../../Utils/Validate.h"

#include "Utils/JsonUtils.h"
#include "Utils/FileUtils.h"

#include <array>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <algorithm>
#include <charconv>

namespace Spark
{

    namespace
    {
        // Both lookup paths try regional parents before the configured fallback.
        template <typename Lookup>
        std::optional<std::string> ResolveLanguage(const std::string& current, const std::string& fallback,
                                                   Lookup lookup)
        {
            for (const auto* locale : {&current, &fallback})
            {
                std::string candidate = *locale;
                while (!candidate.empty())
                {
                    if (auto value = lookup(candidate))
                    {
                        return value;
                    }
                    const auto sep = candidate.find_last_of("-_");
                    if (sep == std::string::npos)
                    {
                        break;
                    }
                    candidate.resize(sep);
                }
                if (current == fallback)
                {
                    break;
                }
            }
            return std::nullopt;
        }

        std::string SubstituteCount(std::string_view text, int64_t count)
        {
            const std::string number = std::to_string(count);
            std::string result;
            result.reserve(text.size());
            while (!text.empty())
            {
                const size_t open = text.find('{');
                if (open == std::string_view::npos)
                {
                    result += text;
                    break;
                }
                result += text.substr(0, open);
                text.remove_prefix(open);
                if (text.starts_with("{count}") || text.starts_with("{0}"))
                {
                    result += number;
                    text.remove_prefix(text[1] == '0' ? 3 : 7);
                }
                else
                {
                    result += '{';
                    text.remove_prefix(1);
                }
            }
            return result;
        }
    } // namespace

    // =============================================================================
    // LocalizationSystem
    // =============================================================================

    LocalizationSystem& LocalizationSystem::Get()
    {
        static LocalizationSystem instance;
        return instance;
    }

    bool LocalizationSystem::LoadLanguage(const std::string& languageCode, const std::string& filePath)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Core);
        SPARK_LOG_INFO(Spark::LogCategory::Core, "Loading language '%s' from '%s'", languageCode.c_str(),
                       filePath.c_str());
        // Read and parse without holding m_mutex; lookups from other threads only wait
        // for the final insert.
        // Parse a single bounded snapshot so nested categories never become ordinary keys.
        std::error_code ec;
        const auto path = FileUtils::PathFromUtf8(filePath);
        const auto size = std::filesystem::file_size(path, ec);
        if (ec || size > StringTable::kMaxFileBytes)
        {
            return false;
        }
        std::ifstream file(path, std::ios::binary);
        std::string bytes(static_cast<size_t>(size) + 1, '\0');
        file.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (file.bad() || file.gcount() != static_cast<std::streamsize>(size))
        {
            return false;
        }
        std::string_view json(bytes.data(), static_cast<size_t>(size));
        if (json.starts_with("\xEF\xBB\xBF"))
        {
            json.remove_prefix(3);
        }
        Json::Value root;
        if (!Json::ParseStrict(json, &root) || !root.IsObject())
        {
            return false;
        }

        LanguageTable table;
        constexpr std::array categories = {"zero", "one", "two", "few", "many", "other"};
        for (const auto& key : root.GetKeys())
        {
            const auto& value = root[key];
            if (value.IsString())
            {
                table.strings.SetEntry(key, value.AsString());
            }
            else if (value.IsObject())
            {
                for (size_t i = 0; i < categories.size(); ++i)
                {
                    const auto& form = value[categories[i]];
                    if (form.IsString())
                    {
                        table.plurals[key][static_cast<PluralCategory>(i)] = form.AsString();
                    }
                }
            }
        }
        if (table.strings.GetEntryCount() == 0 && table.plurals.empty())
        {
            return false;
        }

        std::lock_guard<std::mutex> lock(m_mutex);
        m_languages[languageCode] = std::move(table);
        return true;
    }

    PluralCategory LocalizationSystem::EvaluatePluralCategory(std::string_view languageCode, int64_t count)
    {
        using enum PluralCategory;
        const auto sep = languageCode.find_first_of("-_");
        const auto base = languageCode.substr(0, sep);
        if (base.size() != 2)
        {
            return Other;
        }
        auto lower = [](char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c); };
        const char code[] = {lower(base[0]), lower(base[1])};
        const std::string_view lang(code, 2);
        std::string region;
        if (sep != std::string_view::npos && sep + 1 < languageCode.size())
        {
            const auto tail = languageCode.substr(sep + 1);
            const auto subEnd = tail.find_first_of("-_");
            const auto sub = tail.substr(0, subEnd);
            region.reserve(sub.size());
            for (char c : sub)
            {
                region.push_back(lower(c));
            }
        }
        // Unsigned subtraction also handles INT64_MIN.
        const uint64_t n = count < 0 ? uint64_t{0} - static_cast<uint64_t>(count) : static_cast<uint64_t>(count);
        const auto last = n % 10;
        const auto pair = n % 100;
        if (lang == "fr")
        {
            if (n <= 1)
            {
                return One;
            }
            return (n % 1'000'000 == 0) ? Many : Other;
        }
        if (lang == "pt")
        {
            // CLDR: European Portuguese (pt-PT) maps 0 -> Other, 1 -> One; Brazilian/default pt maps 0..1 -> One.
            if (region == "pt")
            {
                return n == 1 ? One : Other;
            }
            return n <= 1 ? One : Other;
        }
        if (lang == "ru" || lang == "uk" || lang == "pl")
        {
            if (lang == "pl" ? n == 1 : last == 1 && pair != 11)
            {
                return One;
            }
            return last >= 2 && last <= 4 && (pair < 12 || pair > 14) ? Few : Many;
        }
        if (lang == "ar")
        {
            if (n <= 2)
            {
                return n == 0 ? Zero : (n == 1 ? One : Two);
            }
            if (pair >= 3 && pair <= 10)
            {
                return Few;
            }
            return pair >= 11 ? Many : Other;
        }
        if (lang == "en" || lang == "de" || lang == "es" || lang == "it")
        {
            return n == 1 ? One : Other;
        }
        return Other; // CJK and languages without a registered rule.
    }

    void LocalizationSystem::SetPluralString(const std::string& language, const std::string& key,
                                             PluralCategory category, const std::string& text)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_languages[language].plurals[key][category] = text;
    }

    std::string LocalizationSystem::GetPluralString(const std::string& key, int64_t count) const
    {
        std::optional<std::string> text;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto lookup = [&](const std::string& lang) -> std::optional<std::string>
            {
                const auto table = m_languages.find(lang);
                if (table == m_languages.end())
                {
                    return std::nullopt;
                }
                const auto& plurals = table->second.plurals;
                const auto entry = plurals.find(key);
                if (entry == plurals.end())
                {
                    return std::nullopt;
                }
                const auto& forms = entry->second;
                auto form = forms.find(EvaluatePluralCategory(lang, count));
                if (form == forms.end())
                {
                    form = forms.find(PluralCategory::Other);
                }
                if (form == forms.end())
                {
                    return std::nullopt;
                }
                return form->second;
            };
            text = ResolveLanguage(m_currentLanguage, m_fallbackLanguage, lookup);
        }
        return text ? SubstituteCount(*text, count) : "[" + key + "]";
    }

    bool LocalizationSystem::SetCurrentLanguage(const std::string& languageCode)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Core);
        SPARK_LOG_INFO(Spark::LogCategory::Core, "Setting current language to '%s'", languageCode.c_str());
        // Copy callbacks under the lock, then invoke outside to prevent deadlocks
        // if callbacks call back into LocalizationSystem.
        std::vector<std::function<void(const std::string&)>> callbacks;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!Spark::ContainerUtils::Contains(m_languages, languageCode))
            {
                SPARK_LOG_WARN(Spark::LogCategory::Core,
                               "LocalizationSystem: requested language '%s' not loaded (%zu available)",
                               languageCode.c_str(), m_languages.size());
                return false;
            }
            m_currentLanguage = languageCode;
            callbacks = m_languageChangedCallbacks;
        }

        for (const auto& callback : callbacks)
        {
            SPARK_GUARDED_UPDATE("Localization:LanguageChanged", "Core", { callback(languageCode); });
        }
        return true;
    }

    std::vector<std::string> LocalizationSystem::GetAvailableLanguages() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::vector<std::string> languages;
        languages.reserve(m_languages.size());
        for (const auto& [code, table] : m_languages)
        {
            languages.push_back(code);
        }
        std::sort(languages.begin(), languages.end());
        return languages;
    }

    std::string LocalizationSystem::GetString(const std::string& key) const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto lookup = [&](const std::string& lang) -> std::optional<std::string>
        {
            const auto it = m_languages.find(lang);
            if (it != m_languages.end() && it->second.strings.HasEntry(key))
            {
                return it->second.strings.GetEntry(key);
            }
            return std::nullopt;
        };
        return ResolveLanguage(m_currentLanguage, m_fallbackLanguage, lookup).value_or(key);
    }

    std::string LocalizationSystem::FormatImpl(const std::string& tmpl, const std::vector<std::string>& args) const
    {
        // Single left-to-right scan of the original template. Substituted argument
        // text is never re-scanned, so an argument containing "{N}" (e.g. a
        // user-supplied name) stays literal instead of being treated as a directive.
        std::string result;
        result.reserve(tmpl.length());
        size_t pos = 0;
        while (pos < tmpl.length())
        {
            size_t open = tmpl.find('{', pos);
            if (open == std::string::npos)
            {
                result.append(tmpl, pos, std::string::npos);
                break;
            }
            result.append(tmpl, pos, open - pos);

            size_t digitEnd = open + 1;
            while (digitEnd < tmpl.length() && tmpl[digitEnd] >= '0' && tmpl[digitEnd] <= '9')
            {
                ++digitEnd;
            }

            size_t index = 0;
            auto [parseEnd, parseErr] = std::from_chars(tmpl.data() + open + 1, tmpl.data() + digitEnd, index);
            bool isPlaceholder = digitEnd > open + 1 && digitEnd < tmpl.length() && tmpl[digitEnd] == '}' &&
                                 parseErr == std::errc{} && parseEnd == tmpl.data() + digitEnd && index < args.size();
            if (isPlaceholder)
            {
                result += args[index];
                pos = digitEnd + 1;
            }
            else
            {
                // Not a substitutable placeholder — emit the brace literally.
                result += '{';
                pos = open + 1;
            }
        }
        return result;
    }

    void LocalizationSystem::OnLanguageChanged(std::function<void(const std::string&)> callback)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_languageChangedCallbacks.push_back(std::move(callback));
    }

    std::string LocalizationSystem::Console_GetStatus() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::ostringstream oss;
        oss << "=== Localization System Status ===\n";
        oss << "Current language: " << m_currentLanguage << "\n";
        oss << "Fallback language: " << m_fallbackLanguage << "\n";
        oss << "Loaded languages: " << m_languages.size() << "\n";
        for (const auto& [code, table] : m_languages)
        {
            oss << "  " << code << ": " << (table.strings.GetEntryCount() + table.plurals.size()) << " entries";
            if (code == m_currentLanguage)
            {
                oss << " (active)";
            }
            oss << "\n";
        }
        return oss.str();
    }

    std::string LocalizationSystem::Console_ListKeys() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_languages.find(m_currentLanguage);
        if (it == m_languages.end())
        {
            return "No language loaded.\n";
        }
        std::ostringstream oss;
        auto keys = it->second.strings.GetAllKeys();
        for (const auto& [key, forms] : it->second.plurals)
        {
            if (!it->second.strings.HasEntry(key))
            {
                keys.push_back(key);
            }
        }
        std::sort(keys.begin(), keys.end());
        oss << "Keys for '" << m_currentLanguage << "' (" << keys.size() << " entries):\n";
        for (const auto& key : keys)
        {
            if (auto forms = it->second.plurals.find(key); forms != it->second.plurals.end())
            {
                oss << "  " << key << " (" << forms->second.size() << " plural forms)\n";
                continue;
            }
            oss << "  " << key << " = \"" << it->second.strings.GetEntry(key) << "\"\n";
        }
        return oss.str();
    }

} // namespace Spark
