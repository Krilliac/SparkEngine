/**
 * @file TFDataTablesInternal.h
 * @brief Shared internals for the TFDataTables*.cpp split parts: the
 *        missing-key-tolerant JSON accessors, the faction-tag / one-of string
 *        helpers used by more than one parser, and the per-table parser
 *        declarations (defined in TFDataTablesParseRoster.cpp and
 *        TFDataTablesParseWorld.cpp, called from TFDataTables.cpp). Include
 *        only from the TFDataTables translation units.
 */
#pragma once

#include "Data/TFDataTables.h"
#include <Spark/JsonUtils.h>
#include "World/TFAssetPaths.h"

#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace Terrafront
{
    namespace DataTablesDetail
    {

        using Spark::Json::Value;

        constexpr std::string_view kDataDirPrefix = "Assets/MMOFPS/Data/";

        // Missing-key-tolerant accessors. Value::operator[] logs a warning on type
        // mismatch, so we pre-check HasKey to keep absent optional fields silent.
        inline float GetNum(const Value& o, const char* k, float def)
        {
            return o.HasKey(k) ? static_cast<float>(o[k].AsNumber(def)) : def;
        }
        inline int GetInt(const Value& o, const char* k, int def)
        {
            return o.HasKey(k) ? o[k].AsInt(def) : def;
        }
        inline bool GetBool(const Value& o, const char* k, bool def)
        {
            return o.HasKey(k) ? o[k].AsBool(def) : def;
        }
        inline std::string GetStr(const Value& o, const char* k, const std::string& def = {})
        {
            return o.HasKey(k) ? o[k].AsString(def) : def;
        }

        inline bool ReadDataFileText(const std::filesystem::path& resolvedPath, std::string_view displayPath,
                                     std::string& out, std::string& err)
        {
            if (resolvedPath.empty())
            {
                err = "cannot resolve confined asset '" + std::string(displayPath) + "'";
                return false;
            }
            std::ifstream f(resolvedPath, std::ios::binary);
            if (!f.is_open())
            {
                err = "cannot open '" + resolvedPath.string() + "'";
                return false;
            }
            std::ostringstream ss;
            ss << f.rdbuf();
            out = ss.str();
            if (out.empty())
            {
                err = "'" + std::string(displayPath) + "' is empty";
                return false;
            }
            return true;
        }

        /// Load + parse one JSON file from Assets/MMOFPS/Data against `contentRoot`; false (with err) on any failure.
        inline bool LoadDataJsonFile(std::string_view contentRoot, std::string_view file, Value& out, std::string& err)
        {
            const std::string declaredPath = std::string(kDataDirPrefix) + std::string(file);
            const std::filesystem::path resolvedPath = ResolveContentFilesystemPath(contentRoot, declaredPath);
            std::string text;
            if (!ReadDataFileText(resolvedPath, declaredPath, text, err))
                return false;
            out = Spark::Json::Parse(text);
            if (!out.IsObject())
            {
                err = std::string(file) + ": malformed JSON (parse returned non-object)";
                return false;
            }
            return true;
        }

        struct ContinentSelection
        {
            std::string key;
            std::string regionsFile;
            bool matchedCustom = false;
        };

        inline ContinentSelection ResolveContinentSelectionForRoot(std::string_view contentRoot,
                                                                   std::string_view requestedContinent)
        {
            if (requestedContinent == "cindral_wastes" || requestedContinent.empty())
                return {"cindral_wastes", "regions.json", false};

            Value root;
            std::string err;
            if (LoadDataJsonFile(contentRoot, "continents.json", root, err) && root["continents"].IsArray())
            {
                const Value& arr = root["continents"];
                for (size_t i = 0; i < arr.Size(); ++i)
                {
                    const Value& o = arr[i];
                    if (!o.IsObject() || GetStr(o, "key") != requestedContinent)
                        continue;
                    const std::string file = GetStr(o, "regions");
                    if (!file.empty())
                    {
                        return {std::string(requestedContinent), file, true};
                    }
                }
            }
            return {"cindral_wastes", "regions.json", false};
        }

        inline bool ParseFactionTag(const std::string& tag, FactionId& out)
        {
            if (tag == "MRA")
                out = FactionId::MRA;
            else if (tag == "AUC")
                out = FactionId::AUC;
            else if (tag == "HLX")
                out = FactionId::HLX;
            else if (tag == "ALL" || tag.empty() || tag == "None")
                out = FactionId::None;
            else
                return false;
            return true;
        }

        inline bool IsOneOf(const std::string& s, std::initializer_list<const char*> opts)
        {
            for (const char* o : opts)
                if (s == o)
                    return true;
            return false;
        }

        // Per-table parsers. Roster tables (factions/weapons/classes/vehicles)
        // are defined in TFDataTablesParseRoster.cpp; world tables
        // (regions/presentation/deployables) in TFDataTablesParseWorld.cpp.
        bool ParseFactions(const Value& root, std::vector<FactionDef>& out, std::string& err);
        bool ParseWeapons(const Value& root, std::vector<WeaponDef>& out, std::string& err);
        bool ParseClasses(const Value& root, std::vector<ClassDef>& out, std::string& err);
        bool ParseVehicles(const Value& root, std::vector<VehicleDef>& out, std::string& err);
        bool ParseRegions(const Value& root, ContinentDef& out, std::string& err);
        bool ParsePresentation(const Value& root, WorldPresentationDef& out, std::string& err);
        bool ParseDeployables(const Value& root, std::vector<DeployableVisualDef>& out, std::string& err);

    } // namespace DataTablesDetail
} // namespace Terrafront
