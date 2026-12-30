#include "rpak_only_maps_core.hpp"
#include <set>
#include "foundation/guid.hpp"
#include "foundation/plugin_mods.hpp"

namespace rpak_only_maps
{
const DiskFile *Store::find(std::string_view gameName) const
{
    const auto found = files.find(rsr::string_to_guid(gameName));
    return found == files.end() ? nullptr : &found->second;
}
std::vector<std::string> Store::list(std::string_view wildcardRequest) const
{
    std::vector<std::string> out;
    const auto pattern = modfiles::gameName(wildcardRequest);
    const auto cut = pattern.rfind('/');
    const auto folder = cut == pattern.npos ? std::string() : pattern.substr(0, cut);
    const auto file = cut == pattern.npos ? pattern : pattern.substr(cut + 1);
    std::set<std::string> seen;
    for (const auto &name : names)
        if (name.folder == folder && wildcard(file, name.file) && seen.insert(name.file).second &&
            find(folder.empty() ? name.file : folder + "/" + name.file))
            out.push_back(name.shown);
    return out;
}

Store readStore(const std::vector<fs::path> &mods, const Log &log)
{
    Store out;
    out.mods = mod_packages::readRows(mods, pluginFile, contract, "files", log, [&](const mod_packages::Row &row) {
        const auto &package = row.pak;
        const std::string pak = row.json["pak"].GetString();
        out.scoped = out.scoped || !package->always();
        ++out.paks;
        std::size_t named = 0;
        if (const auto paths = row.json.FindMember("paths"); paths != row.json.MemberEnd() && paths->value.IsArray())
            for (const auto &entry : paths->value.GetArray())
            {
                if (!entry.IsString())
                    continue;
                const std::string shown = entry.GetString();
                const auto name = modfiles::gameName(shown);
                const auto guid = name.empty() ? 0 : rsr::string_to_guid(name);
                if (name.empty() || !package->has(guid))
                {
                    log("FAIL " + modfiles::text(row.file) + " lists " + shown + " in " + pak +
                        ", but the package has no WRAP asset for that name");
                    continue;
                }
                const auto cut = name.rfind('/');
                const auto tail = shown.find_last_of("/\\");
                out.names.push_back({cut == name.npos ? std::string() : name.substr(0, cut),
                                     cut == name.npos ? name : name.substr(cut + 1),
                                     tail == shown.npos ? shown : shown.substr(tail + 1)});
                out.known.emplace(guid, name);
                ++named;
            }
        log("package " + modfiles::text(package->path()) + ": " + std::to_string(package->count()) +
            " WRAP assets, " + std::to_string(named) + " named, served " +
            (package->always() ? "always (the mod preloads it)"
                                : "while the game has " + package->scope() + " loaded"));
        for (const auto guid : package->guids())
            if (!out.files.emplace(guid, DiskFile{package, guid}).second)
                log("FAIL package " + pak + " of " + modfiles::text(row.file.parent_path()) +
                    " holds a file an earlier package already supplies; the earlier one is used");
    });
    return out;
}

const std::vector<Pattern> patterns = {
    {"read KeyValues", "48 89 5C 24 10 4C 89 4C 24 20 48 89 4C 24 08 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 E1"},
    {"mounted VPK", "85 D2 78 17 3B 91 B0 02 00 00"},
    {"find first", "48 83 EC 38 E8 ?? ?? ?? ?? 48 83 C4 38"},
    {"find next", "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 41 56 41 57 48 83 EC 30 0F B7 C2"},
    {"find is directory", "0F B7 C2 48 69 D0 18 02 00 00"},
    {"find close", "48 85 D2 0F 88 ?? ?? ?? ?? 57"},
    {"asset lookup", "8B D1 4C 8D 0D ?? ?? ?? ?? 81 E2 FF FF 03 00"},
    {"asset tracker", "41 0F B6 94 CF ?? ?? ?? ??"},
    {"pak slots", "8B C1 8B F9 25 FF 01 00 00 48 69 C8 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? 39 3C 01"},
};
}
