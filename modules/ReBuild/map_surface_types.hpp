#pragma once
// Surface types of the installed game: the entries of its surfaceproperties.rson. The engine loads that file into a
// table indexed by `id`; collision (lump 0x11 +2) stores the id, and footsteps, impacts and physics follow from it.
#include "foundation/core.hpp"
#include "foundation/map_vpk_source.hpp"
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>
namespace rsr::map
{
// Where the engine reads the table, under the game folder.
inline constexpr std::string_view surface_types_path = "platform/scripts/surfaceproperties.rson";
struct SurfaceType
{
    std::string name, base, game_material; // lower case
    std::optional<std::uint8_t> id;
};
// The types of the game in this folder. Empty when the folder lacks the file.
inline std::vector<SurfaceType> surface_types_of(const std::filesystem::path &root,
                                                 std::string_view relative = surface_types_path)
{
    std::vector<SurfaceType> out;
    std::error_code ec;
    if (root.empty() || relative.empty() || !std::filesystem::is_regular_file(root / relative, ec))
        return out;
    const auto bytes = read_file(root / relative);
    std::istringstream in(std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size()));
    std::string line;
    int depth = 0;
    const auto clean = [](std::string_view v) {
        const auto skip = " \t\r\"";
        const auto a = v.find_first_not_of(skip), b = v.find_last_not_of(skip);
        return a == v.npos ? std::string{} : rsr::lower(std::string(v.substr(a, b - a + 1)));
    };
    while (std::getline(in, line))
    {
        if (const auto at = line.find("//"); at != line.npos)
            line.resize(at);
        const auto colon = line.find(':');
        if (colon != line.npos)
        {
            const auto key = clean(std::string_view(line).substr(0, colon)),
                       value = clean(std::string_view(line).substr(colon + 1));
            if (depth == 0 && !key.empty())
                out.push_back({key, {}, {}, {}});
            else if (depth == 1 && !out.empty() && key == "base")
                out.back().base = value;
            else if (depth == 1 && !out.empty() && key == "gamematerial")
                out.back().game_material = value;
            else if (depth == 1 && !out.empty() && key == "id")
            {
                std::uint8_t id{};
                const auto read = std::from_chars(value.data(), value.data() + value.size(), id);
                if (read.ec == std::errc{} && read.ptr == value.data() + value.size())
                    out.back().id = id;
            }
        }
        depth += int(std::count(line.begin(), line.end(), '{')) - int(std::count(line.begin(), line.end(), '}'));
    }
    return out;
}
// The types of the chosen game. Empty when no game folder is set.
inline std::vector<SurfaceType> game_surface_types(std::string_view relative = surface_types_path)
{
    return surface_types_of(environment_game_folder(), relative);
}
// Id of a surface type name (any case); nothing when the game has no such type.
inline std::optional<std::uint8_t> surface_type_id(const std::vector<SurfaceType> &types, std::string_view name)
{
    const auto wanted = rsr::lower(std::string(name));
    for (const auto &t : types)
        if (t.name == wanted)
            return t.id;
    return std::nullopt;
}
// The type a name extends when the game lacks the name itself: the longest name in its table that the wanted name
// starts with, up to an underscore ("sand_red" -> "sand"). Names grow this way as later seasons add variants, so a
// surface ported from one keeps the nearest sound and impact this game has. Null when there is none.
inline const SurfaceType *surface_type_parent(const std::vector<SurfaceType> &types, std::string_view name)
{
    const auto wanted = rsr::lower(std::string(name));
    for (auto at = wanted.rfind('_'); at != wanted.npos && at; at = wanted.rfind('_', at - 1))
        for (const auto &t : types)
            if (t.id && t.name == std::string_view(wanted).substr(0, at))
                return &t;
    return nullptr;
}
}
