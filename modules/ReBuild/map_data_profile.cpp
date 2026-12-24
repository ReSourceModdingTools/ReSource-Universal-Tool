// Out-of-line parts of map_data_profile.hpp and map_naming.hpp: executable-relative
// profile lookup (Win32) and JSON parsing, kept here so those headers stay light.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "foundation/runtime_settings.hpp"
#include "foundation/map_data_profile.hpp"
#include "foundation/map_naming.hpp"
#include <rapidjson/document.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace rsr::map::data_profile
{
std::filesystem::path find(const std::filesystem::path &relative)
{
    return rsr::profile_path(relative);
}
// Parses profiles/<relative>; returns false (document left as null) when the
// file is missing or is not a JSON object whose "schema" equals schema.
bool load(const std::filesystem::path &relative, std::string_view schema, rapidjson::Document &doc)
{
    const auto path = find(relative);
    if (path.empty())
        return false;
    std::ifstream file(path, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    doc.Parse(text.c_str(), text.size());
    if (doc.HasParseError() || !doc.IsObject() || !doc.HasMember("schema") || !doc["schema"].IsString() ||
        std::string_view(doc["schema"].GetString(), doc["schema"].GetStringLength()) != schema)
    {
        doc.SetNull();
        return false;
    }
    return true;
}
} // namespace rsr::map::data_profile

namespace rsr::map::naming_detail
{
std::filesystem::path profile_file()
{
    std::vector<wchar_t> module(MAX_PATH);
    for (;;)
    {
        const DWORD n = GetModuleFileNameW(nullptr, module.data(), DWORD(module.size()));
        if (n == 0)
            return {};
        if (n < module.size())
            break;
        module.resize(module.size() * 2);
    }
    // Same layout rule as foundation/profiles/research-dependencies.json: <root>/profiles next to <root>/build.
    const std::filesystem::path exe(module.data());
    for (auto dir = exe.parent_path(); !dir.empty(); dir = dir.parent_path())
    {
        auto candidate = dir / "foundation/profiles/map-naming.json";
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate, ec))
            return candidate;
        if (dir == dir.root_path())
            break;
    }
    return {};
}
MapNamingProfile load(const std::string &wanted)
{
    MapNamingProfile out;
    const auto path = profile_file();
    if (path.empty())
        return out;
    std::ifstream file(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    rapidjson::Document doc;
    doc.Parse(text.data(), text.size());
    if (doc.HasParseError() || !doc.IsObject() || !doc.HasMember("profiles") || !doc["profiles"].IsArray())
        return out;
    const rapidjson::Value *pick = nullptr;
    for (const auto &p : doc["profiles"].GetArray())
    {
        if (!p.IsObject())
            continue;
        const bool named = p.HasMember("name") && p["name"].IsString() && wanted == p["name"].GetString();
        const bool def = p.HasMember("default") && p["default"].IsBool() && p["default"].GetBool();
        if (!wanted.empty() ? named : def)
        {
            pick = &p;
            break;
        }
        if (!pick && wanted.empty())
            pick = &p;
    }
    if (!pick)
        return out;
    const auto &p = *pick;
    auto str = [&](const char *key) {
        return p.HasMember(key) && p[key].IsString() ? std::string(p[key].GetString()) : std::string();
    };
    out.name = str("name");
    out.prefix = str("prefix");
    out.charset = str("charset");
    if (p.HasMember("maxBytes") && p["maxBytes"].IsUint64())
        out.max_bytes = std::size_t(p["maxBytes"].GetUint64());
    out.ai_graph_hull = str("aiGraphHull");
    if (p.HasMember("reservedText") && p["reservedText"].IsArray())
        for (const auto &r : p["reservedText"].GetArray())
            if (r.IsObject() && r.HasMember("text") && r["text"].IsString() && r.HasMember("reason") &&
                r["reason"].IsString())
                out.reserved.push_back({r["text"].GetString(), r["reason"].GetString()});
    if (p.HasMember("layout") && p["layout"].IsObject())
        for (auto m = p["layout"].MemberBegin(); m != p["layout"].MemberEnd(); ++m)
            if (m->value.IsString())
                out.layout.emplace(m->name.GetString(), m->value.GetString());
    out.loaded = true;
    return out;
}
} // namespace rsr::map::naming_detail
