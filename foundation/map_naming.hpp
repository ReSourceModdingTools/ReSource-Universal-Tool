#pragma once
// Shared map-name rule. Every bound comes from foundation/profiles/map-naming.json (the
// target game's naming profile); nothing about the prefix or length lives in code.
// Profile file lookup and JSON parsing live in modules/ReBuild/map_data_profile.cpp so this
// header stays free of windows.h, rapidjson and <fstream>.
#include <array>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace rsr::map
{

struct MapNamingProfile
{
    std::string name;                                       // profile label from the JSON
    std::string prefix;                                     // required leading text ("" = none)
    std::string charset;                                    // allowed bytes; "" = portable file-stem bytes
    std::size_t max_bytes = 0;                              // 0 = no profile bound
    struct Reserved
    {
        std::string text;   // the game reads this anywhere in a map name, ignoring ASCII case
        std::string reason; // what the game then does, shown to the user
    };
    std::vector<Reserved> reserved;
    std::map<std::string, std::string, std::less<>> layout; // output path templates, {map} and {part} placeholders
    std::string ai_graph_hull;                              // navmesh hull the AI graph is baked against
    bool loaded = false;                                    // false when no profile file was found
};

namespace naming_detail
{
// <root>/profiles/map-naming.json next to <root>/build; empty when absent.
std::filesystem::path profile_file();
inline bool portable_byte(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}
inline bool allowed(const MapNamingProfile &p, unsigned char c)
{
    return p.charset.empty() ? portable_byte(c) : p.charset.find(char(c)) != std::string::npos;
}
inline bool lowercase_only(const MapNamingProfile &p)
{
    if (p.charset.empty())
        return false;
    for (unsigned char c : p.charset)
        if (c >= 'A' && c <= 'Z')
            return false;
    return true;
}
inline std::size_t find_ignoring_case(std::string_view in, std::string_view what)
{
    auto low = [](char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; };
    for (std::size_t i = 0; !what.empty() && i + what.size() <= in.size(); ++i)
    {
        std::size_t n = 0;
        while (n < what.size() && low(in[i + n]) == low(what[n]))
            ++n;
        if (n == what.size())
            return i;
    }
    return std::string_view::npos;
}
// The profile named wanted, else the "default" entry, else the first; loaded=false when none.
MapNamingProfile load(const std::string &wanted);
} // namespace naming_detail

// Active profile: the entry marked "default" (else the first). Loaded once.
inline const MapNamingProfile &map_naming_profile()
{
    static const MapNamingProfile profile = naming_detail::load({});
    return profile;
}
// A named profile from the same file (for callers that know the target game).
inline MapNamingProfile map_naming_profile(const std::string &name)
{
    return naming_detail::load(name);
}

// Empty when valid; otherwise a user-facing reason built from the profile.
inline std::string map_name_problem(std::string_view name, const MapNamingProfile &p = map_naming_profile())
{
    auto rule = [&] {
        std::string r = "Map name needs ";
        if (!p.prefix.empty())
            r += p.prefix + " then ";
        r += p.charset.empty()
                 ? "letters, digits or _"
                 : (naming_detail::lowercase_only(p) ? "lowercase letters, digits or _" : "letters, digits or _");
        if (p.max_bytes)
            r += ", at most " + std::to_string(p.max_bytes) + " characters";
        return r;
    };
    if (name.size() <= p.prefix.size() || !name.starts_with(p.prefix))
        return rule();
    if (p.max_bytes && name.size() > p.max_bytes)
        return rule();
    for (unsigned char c : name.substr(p.prefix.size()))
        if (!naming_detail::allowed(p, c))
            return rule();
    for (const auto &r : p.reserved)
        if (naming_detail::find_ignoring_case(name, r.text) != std::string_view::npos)
            return "Map name cannot contain " + r.text + ": " + r.reason;
    return {};
}
inline bool map_name_valid(std::string_view name, const MapNamingProfile &p = map_naming_profile())
{
    return map_name_problem(name, p).empty();
}
// Suggested map name for a source file stem: bytes outside the charset become _,
// case folds when the profile is lowercase-only, and the profile prefix is added.
inline std::string map_name_from_stem(std::string_view stem, const MapNamingProfile &p = map_naming_profile())
{
    std::string s(stem);
    const bool lower = naming_detail::lowercase_only(p);
    for (auto &c : s)
    {
        if (lower && c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
        if (!naming_detail::allowed(p, static_cast<unsigned char>(c)))
            c = '_';
    }
    if (s.empty())
        s = "map";
    if (!s.starts_with(p.prefix))
        s = p.prefix + s;
    // Reserved text is cut from the body; a match may start inside the prefix.
    for (bool cut = true; cut;)
    {
        cut = false;
        for (const auto &r : p.reserved)
        {
            const auto at = naming_detail::find_ignoring_case(s, r.text);
            if (at == std::string::npos || at + r.text.size() <= p.prefix.size())
                continue;
            const auto from = at > p.prefix.size() ? at : p.prefix.size();
            s.erase(from, at + r.text.size() - from);
            cut = true;
        }
    }
    if (s.size() <= p.prefix.size())
        s += "map";
    return s;
}

// Game-relative output path for a layout key of the profile ("bsp", "entityPartition",
// "navmesh", "aiGraph", "pakFolder"); {map} and {part} are substituted. Throws when the
// profile does not define the key, so no caller falls back to a built-in layout.
inline std::string map_layout_path(std::string_view key, std::string_view map, std::string_view part = {},
                                   const MapNamingProfile &p = map_naming_profile())
{
    const auto it = p.layout.find(key);
    if (it == p.layout.end())
        throw std::runtime_error("Map profile has no output layout for " + std::string(key));
    std::string out;
    const std::string &t = it->second;
    for (std::size_t i = 0; i < t.size();)
    {
        if (t.compare(i, 5, "{map}") == 0)
        {
            out += map;
            i += 5;
        }
        else if (t.compare(i, 6, "{part}") == 0)
        {
            out += part;
            i += 6;
        }
        else
            out += t[i++];
    }
    return out;
}
// Folder part (through the last '/') of a layout key, e.g. the navmesh or pak folder.
inline std::string map_layout_folder(std::string_view key, const MapNamingProfile &p = map_naming_profile())
{
    const auto it = p.layout.find(key);
    if (it == p.layout.end())
        throw std::runtime_error("Map profile has no output layout for " + std::string(key));
    const auto slash = it->second.rfind('/');
    return slash == std::string::npos ? std::string() : it->second.substr(0, slash + 1);
}
// Navmesh file the AI graph is baked against (profile aiGraphHull).
inline std::string map_ai_graph_navmesh_path(std::string_view map, const MapNamingProfile &p = map_naming_profile())
{
    if (p.ai_graph_hull.empty())
        throw std::runtime_error("Map profile has no AI graph navmesh hull");
    return map_layout_path("navmesh", map, p.ai_graph_hull, p);
}

} // namespace rsr::map
