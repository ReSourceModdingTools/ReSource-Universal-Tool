#pragma once
// Locates and parses the JSON data profiles under <root>/profiles that map
// authoring code reads instead of keeping class or layout tables in code.
// Same lookup rule as map_naming.hpp: walk up from the executable until a
// "profiles" folder holds the requested file.
// find/load live in modules/ReBuild/map_data_profile.cpp so this header stays free of
// windows.h and <fstream>.
#include <rapidjson/document.h>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace rsr::map::data_profile
{
// profiles/<relative>, found by walking up from the executable; empty when absent.
std::filesystem::path find(const std::filesystem::path &relative);
// Parses profiles/<relative>; returns false (document left as null) when the
// file is missing or is not a JSON object whose "schema" equals schema.
bool load(const std::filesystem::path &relative, std::string_view schema, rapidjson::Document &doc);
inline std::vector<std::string> strings(const rapidjson::Value &object, const char *key)
{
    std::vector<std::string> out;
    if (!object.IsObject() || !object.HasMember(key) || !object[key].IsArray())
        return out;
    for (const auto &v : object[key].GetArray())
        if (v.IsString())
            out.emplace_back(v.GetString(), v.GetStringLength());
    return out;
}
// One class match: exact names and name prefixes.
struct ClassMatch
{
    std::vector<std::string> exact, prefix;
    bool operator()(std::string_view name) const
    {
        for (const auto &e : exact)
            if (name == e)
                return true;
        for (const auto &p : prefix)
            if (name.starts_with(p))
                return true;
        return false;
    }
};
inline ClassMatch class_match(const rapidjson::Value &object)
{
    return {strings(object, "exact"), strings(object, "prefix")};
}
}
