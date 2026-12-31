#pragma once
// The 2 lists through which a mod's RPAKs are loaded (engine/cmodel_bsp.cpp of the SDK), read and edited as text so that
// whatever else a file holds stays as it is.
//   paks/<platform>/preload.rson "Paks": loaded before the first map and kept, for what every map needs.
//   scripts/levels/settings/<map>.kv "PakList": loaded behind the map's own package, before the level starts, and
//   unloaded with it, for what 1 map needs. Each row has a context.
#include "foundation/core.hpp"
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
namespace rsr::map
{
enum class PakContext : int
{
    server = 0,
    client = 1, // also a game that hosts the map
    both = 2
};
struct LevelPak
{
    std::string name;
    PakContext context = PakContext::client;
};
struct PakLists
{
    static constexpr const char *preload_file = "preload.rson", *preload_key = "Paks";
    static constexpr const char *level_folder = "scripts/levels/settings/", *level_suffix = ".kv", *level_key = "PakList";
    static constexpr const char *server_platform = "Win64_server"; // where a dedicated server reads its packages
};
// Packages of a dedicated server hold the same assets as those of the game under the same names, without what only a
// client draws: the models have no geometry, and there are no materials, textures or shaders.
inline bool dedicated_server_package(const std::filesystem::path &package)
{
    return lower(path_text(package.parent_path().filename())) == lower(PakLists::server_platform);
}
// Where a level list is looked for in a mod. The SDK looks twice (engine/cmodel_bsp.cpp): Mod_LoadLevelCorePaks asks the
// whole search path for <level_folder><map>.kv, and pluginsystem/modsystem.cpp makes every mod folder part of that path;
// Mod_LoadLevelModPaks asks it for mods/<folder>/<level_folder><map>.kv of each enabled mod. A list in the shared place
// is found both times and its packages load twice. The own place answers only the second question, through the mod's
// own search path, so its packages load once, also with an SDK whose first look leaves the mods out. <folder> is the name
// of the mod's folder, which can differ from its id. A list in the shared place hides the one in the own place.
inline std::string shared_level_list(std::string_view map)
{
    return PakLists::level_folder + std::string(map) + PakLists::level_suffix;
}
inline std::string own_level_list(std::string_view mod_folder, std::string_view map)
{
    return "mods/" + std::string(mod_folder) + "/" + shared_level_list(map);
}
namespace pak_lists
{
struct Token
{
    std::string text;
    std::size_t begin{}, end{};
    bool quoted{};
    bool is(char c) const { return !quoted && text.size() == 1 && text[0] == c; }
};
// Words, quoted strings and the single characters of `marks`; both comment styles and `blanks` are skipped.
inline std::vector<Token> tokens(std::string_view text, std::string_view marks, std::string_view blanks)
{
    std::vector<Token> out;
    const auto blank = [&](char c) { return static_cast<unsigned char>(c) <= 32 || blanks.find(c) != blanks.npos; };
    const auto comment = [&](std::size_t i) {
        return text[i] == '/' && i + 1 < text.size() && (text[i + 1] == '/' || text[i + 1] == '*');
    };
    std::size_t i = text.starts_with("\xef\xbb\xbf") ? 3 : 0;
    while (i < text.size())
    {
        if (blank(text[i]))
            ++i;
        else if (comment(i))
        {
            const bool line = text[i + 1] == '/';
            const auto end = text.find(line ? "\n" : "*/", i + 2);
            i = end == text.npos ? text.size() : end + (line ? 1 : 2);
        }
        else if (text[i] == '"')
        {
            const auto end = text.find('"', i + 1);
            if (end == text.npos)
                throw Error("A quote is not closed");
            out.push_back({std::string(text.substr(i + 1, end - i - 1)), i, end + 1, true});
            i = end + 1;
        }
        else
        {
            const auto begin = i++;
            if (marks.find(text[begin]) == marks.npos)
                while (i < text.size() && !blank(text[i]) && text[i] != '"' && marks.find(text[i]) == marks.npos &&
                       !comment(i))
                    ++i;
            out.push_back({std::string(text.substr(begin, i - begin)), begin, i, false});
        }
    }
    return out;
}
struct Block
{
    std::vector<Token> rows; // of a level list: name and value in turn
    std::size_t end{};       // where its closing mark is
};
inline std::optional<Block> preload_block(std::string_view text)
{
    const auto all = tokens(text, "[]:", ",");
    for (std::size_t i = 0; i + 2 < all.size(); ++i)
        if (lower(all[i].text) == lower(PakLists::preload_key) && all[i + 1].is(':') && all[i + 2].is('['))
        {
            Block out;
            for (i += 3; i < all.size() && !all[i].is(']'); ++i)
                out.rows.push_back(all[i]);
            if (i == all.size())
                break;
            out.end = all[i].begin;
            return out;
        }
    return {};
}
struct LevelFile
{
    std::optional<Block> list;
    std::size_t end{}; // where the closing mark of the file's own block is
};
inline LevelFile level_file(std::string_view text)
{
    const auto all = tokens(text, "{}", {});
    const auto damaged = [] { return Error("The level settings are not a valid KeyValues file"); };
    if (all.size() < 3 || !all[1].is('{'))
        throw damaged();
    LevelFile out;
    std::size_t depth = 1, i = 2;
    std::string key;
    bool have_key = false, inside = false;
    for (; i < all.size() && depth; ++i)
    {
        const auto &t = all[i];
        if (t.is('}'))
        {
            if (inside && depth == 2)
            {
                if (out.list->rows.size() % 2)
                    throw damaged();
                out.list->end = t.begin;
                inside = false;
            }
            if (!--depth)
                out.end = t.begin;
            have_key = false;
        }
        else if (t.is('{'))
        {
            if (!have_key || inside)
                throw damaged();
            if (depth == 1 && !out.list && lower(key) == lower(PakLists::level_key))
                out.list.emplace(), inside = true;
            ++depth;
            have_key = false;
        }
        else if (inside)
            out.list->rows.push_back(t);
        else if (have_key)
            have_key = false;
        else
            key = t.text, have_key = true;
    }
    if (depth)
        throw damaged();
    return out;
}
// Puts rows before a closing mark that may share its line with other text.
inline std::string insert_rows(std::string text, std::size_t at, const std::string &rows)
{
    auto line = at;
    while (line && (text[line - 1] == ' ' || text[line - 1] == '\t'))
        --line;
    if (!line || text[line - 1] == '\n')
        return text.insert(line, rows);
    return text.insert(at, "\n" + rows);
}
} // namespace pak_lists
inline std::vector<std::string> preload_paks(std::string_view text)
{
    std::vector<std::string> out;
    if (const auto block = pak_lists::preload_block(text))
        for (const auto &row : block->rows)
            out.push_back(row.text);
    return out;
}
inline std::string preload_list(const std::vector<std::string> &paks)
{
    std::string out = std::string(PakLists::preload_key) + ":\n[\n";
    for (const auto &pak : paks)
        out += "    \"" + pak + "\"\n";
    return out + "]\n";
}
// The packages of preload.rson in their order, with 1 more at the end.
inline std::string preload_with(std::string text, const std::string &pak)
{
    const auto line = "    \"" + pak + "\"\n";
    if (text.empty())
        return "Paks:\n[\n" + line + "]\n";
    const auto end = text.rfind(']');
    if (end == text.npos)
        throw Error("preload.rson has no package list");
    if (text.find('"' + pak + '"') != text.npos)
        return text;
    return text.insert(end, (end && text[end - 1] != '\n' ? "\n" : "") + line);
}
// Takes packages (lower-case names) out of a preload list. Empty when nothing at all is left in the file.
inline std::string preload_without(std::string text, const std::set<std::string> &paks)
{
    const auto block = pak_lists::preload_block(text);
    if (!block)
        return text;
    for (auto row = block->rows.rbegin(); row != block->rows.rend(); ++row)
    {
        if (!paks.contains(lower(row->text)))
            continue;
        auto begin = row->begin, end = row->end;
        const auto space = [&](std::size_t i) { return text[i] == ' ' || text[i] == '\t'; };
        while (end < text.size() && (space(end) || text[end] == ','))
            ++end;
        auto first = begin;
        while (first && space(first - 1))
            --first;
        // A row alone on its line leaves with the line.
        const auto stop = end + (end + 1 < text.size() && text[end] == '\r' && text[end + 1] == '\n');
        if ((!first || text[first - 1] == '\n') && stop < text.size() && text[stop] == '\n')
            begin = first, end = stop + 1;
        text.erase(begin, end - begin);
    }
    std::string left;
    for (const char c : text)
        if (static_cast<unsigned char>(c) > 32)
            left += c;
    return left == std::string(PakLists::preload_key) + ":[]" ? std::string() : text;
}
inline std::vector<LevelPak> level_paks(std::string_view text)
{
    std::vector<LevelPak> out;
    if (const auto file = pak_lists::level_file(text); file.list)
        for (std::size_t i = 0; i < file.list->rows.size(); i += 2)
            for (const auto context : {PakContext::server, PakContext::client, PakContext::both})
                if (file.list->rows[i + 1].text == std::to_string(int(context)))
                    out.push_back({file.list->rows[i].text, context});
    return out;
}
// Adds packages to a level list; `text` is empty for a new file. Everything in the file stays, and so does the context
// of a package it already lists.
inline std::string level_list_with(std::string text, const std::vector<LevelPak> &paks)
{
    if (text.empty())
        text = "\"LevelSet\"\n{\n}\n";
    const auto file = pak_lists::level_file(text);
    std::string rows;
    for (const auto &pak : paks)
    {
        bool listed = false;
        if (file.list)
            for (std::size_t i = 0; i < file.list->rows.size(); i += 2)
                listed |= lower(file.list->rows[i].text) == lower(pak.name);
        if (!listed)
            rows += "\t\t\"" + pak.name + "\" \"" + std::to_string(int(pak.context)) + "\"\n";
    }
    if (rows.empty())
        return text;
    if (file.list)
        return pak_lists::insert_rows(std::move(text), file.list->end, rows);
    return pak_lists::insert_rows(std::move(text), file.end,
                                  "\t\"" + std::string(PakLists::level_key) + "\"\n\t{\n" + rows + "\t}\n");
}
// The file the SDK reads a mod's level list from, relative to the mod; the own place when there is none yet.
inline std::string level_list_route(const std::filesystem::path &mod, std::string_view map)
{
    const auto shared = shared_level_list(map);
    std::error_code ec;
    return std::filesystem::exists(mod / path_utf8(shared), ec) ? shared
                                                                : own_level_list(path_text(mod.filename()), map);
}
// Whether a mod that is turned on has the package loaded: on every map, or on `map` when one is given.
inline bool mod_loads_pak(const std::filesystem::path &mod, const std::filesystem::path &pak, std::string_view map)
{
    const auto text = [](const std::filesystem::path &path) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec))
            return std::string();
        const auto bytes = read_file(path);
        return std::string(bytes.begin(), bytes.end());
    };
    const auto name = lower(path_text(pak.filename()));
    // The game loads nothing from a list it cannot read either.
    try
    {
        for (const auto &row : preload_paks(text(pak.parent_path() / PakLists::preload_file)))
            if (lower(row) == name)
                return true;
        if (map.empty())
            return false;
        const auto list = text(mod / path_utf8(level_list_route(mod, map)));
        if (!list.empty())
            for (const auto &row : level_paks(list))
                if (lower(row.name) == name && row.context != PakContext::server)
                    return true;
    }
    catch (const Error &)
    {
    }
    return false;
}
} // namespace rsr::map
