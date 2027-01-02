// The Cheat Sheet must be complete and true: every shortcut is on it, and every class, key and function its data names
// exists in the installed game. The game part is skipped when no game is found.
#include "foundation/keybindings.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "foundation/rb_profile.hpp"
#include "modules/ReBuild/map_cheat_sheet.hpp"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <stdexcept>

namespace rsr
{
namespace
{
namespace fs = std::filesystem;
namespace sheet = rsr::map::cheat_sheet;

void check(bool ok, const std::string &reason)
{
    if (!ok)
        throw std::runtime_error("Cheat Sheet selftest: " + reason);
}
std::string lower(std::string_view text)
{
    std::string out(text);
    for (char &c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}
bool word(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }
void add_words(std::istream &&file, std::set<std::string> &out)
{
    const std::string text{std::istreambuf_iterator<char>(file), {}};
    for (std::size_t at = 0; at < text.size();)
    {
        if (!word(text[at]))
        {
            ++at;
            continue;
        }
        std::size_t end_at = at;
        while (end_at < text.size() && word(text[end_at]))
            ++end_at;
        out.insert(lower(std::string_view(text).substr(at, end_at - at)));
        at = end_at;
    }
}
// Every word of the game's scripts and of its programs, which hold the names of the entity keys the engine reads.
std::set<std::string> game_words(const fs::path &game)
{
    std::set<std::string> out;
    std::error_code error;
    for (fs::recursive_directory_iterator it(game / "platform/scripts",
                                             fs::directory_options::skip_permission_denied, error),
         end;
         !error && it != end; it.increment(error))
    {
        const auto extension = lower(it->path().extension().string());
        if (extension == ".nut" || extension == ".gnut" || extension == ".txt")
            add_words(std::ifstream(it->path(), std::ios::binary), out);
    }
    for (fs::directory_iterator it(game, error), end; !error && it != end; it.increment(error))
        if (lower(it->path().extension().string()) == ".exe")
            add_words(std::ifstream(it->path(), std::ios::binary), out);
    // The game's map compiler used up the light keys, so only entities copied from its maps still show them.
    for (const auto *entities : {"rebuild/assemblies.json", "rebuild/reference-lighting.json"})
        add_words(std::ifstream(map::rb_profile_path(entities), std::ios::binary), out);
    return out;
}
// The names of a cell: "a, b" holds 2, and a part of several words is a sentence, not a name.
std::vector<std::string> names(std::string_view cell)
{
    std::vector<std::string> out;
    while (!cell.empty())
    {
        const auto comma = cell.find(", ");
        const auto part = cell.substr(0, comma);
        if (!part.empty() && part.find(' ') == part.npos)
            out.emplace_back(part);
        cell = comma == cell.npos ? std::string_view{} : cell.substr(comma + 2);
    }
    return out;
}
// "ent.Name( a )", "thread Name()" and "wait seconds" name Name, thread and wait.
std::string called(std::string_view call)
{
    const auto open = call.find('('), space = call.find(' ');
    auto head = call.substr(0, std::min(open, space));
    if (const auto dot = head.rfind('.'); dot != head.npos)
        head.remove_prefix(dot + 1);
    return std::string(head);
}
void every_shortcut_is_listed()
{
    std::set<std::pair<std::string, std::string>> shown;
    for (const auto &page : sheet::shortcut_pages())
        for (const auto &table : page.tables)
            for (const auto &row : table.rows)
            {
                for (const auto &cell : row.cells)
                    check(cell.find('{') == cell.npos, row.id + " names a shortcut that does not exist: " + cell);
                if (row.cells.size() >= 2)
                    shown.emplace(row.cells[0], row.cells[1]);
            }
    for (const auto &action : keys::actions())
        check(shown.contains({action.label, keys::labels(action.id)}), action.id + " is not on the page");
}
void data_is_sound(const rapidjson::Value &data, const std::set<std::string> &game)
{
    std::set<std::string> ids, classes, fields;
    for (const auto &c : map::rb_entity_schema_s3())
    {
        classes.insert(lower(c.classname));
        for (const auto &f : c.fields)
            fields.insert(lower(f.name));
    }
    const bool with_game = !game.empty() && !classes.empty();
    std::string wrong;
    const auto unique = [&](const rapidjson::Value &v)
    {
        check(v.HasMember("id") && v["id"].IsString(), "an entry has no id");
        check(ids.insert(v["id"].GetString()).second, std::string("2 entries share the id ") + v["id"].GetString());
    };
    check(data.HasMember("topics") && data["topics"].IsArray(), "the data has no topics");
    for (const auto &topic : data["topics"].GetArray())
        for (const auto &page : topic["pages"].GetArray())
        {
            for (const auto &table : page["tables"].GetArray())
            {
                if (!table.HasMember("rows"))
                {
                    check(table.HasMember("read"), std::string(table["id"].GetString()) + " has no rows and no reader");
                    continue;
                }
                const auto width = table["columns"].Size();
                for (const auto &row : table["rows"].GetArray())
                {
                    unique(row);
                    const std::string id = row["id"].GetString();
                    check(row["row"].Size() == width, id + " doesn't fit its columns");
                    check(row.HasMember("source") && row["source"].GetStringLength(), id + " has no source");
                    if (!with_game || !table.HasMember("check"))
                        continue;
                    for (rapidjson::SizeType i = 0; i < width; ++i)
                    {
                        const std::string kind = table["check"][i].GetString(), cell = row["row"][i].GetString();
                        if (kind.empty())
                            continue;
                        for (const auto &name : kind == "function" ? std::vector{called(cell)} : names(cell))
                        {
                            const auto key = lower(name);
                            const bool known = game.contains(key) || (kind == "class" && classes.contains(key)) ||
                                               (kind == "key" && fields.contains(key));
                            if (!known)
                                wrong += "\n  " + id + ": " + kind + " " + name;
                        }
                    }
                }
            }
        }
    check(wrong.empty(), "not in the installed game:" + wrong);
}
// True when this game does not have what the table lists: none of its files, or none of its names in any script.
// Games differ in both, so such a table is empty by right. With both there, an empty one is a fault of its reader.
bool game_has_none(const rapidjson::Value &data, const std::string &id, const fs::path &game,
                   const std::set<std::string> &words)
{
    for (const auto &topic : data["topics"].GetArray())
        for (const auto &page : topic["pages"].GetArray())
            for (const auto &table : page["tables"].GetArray())
            {
                if (table["id"].GetString() != id)
                    continue;
                const auto none = [&](const char *key, const auto &there)
                {
                    return table.HasMember(key) && table[key].Size() &&
                           std::none_of(table[key].Begin(), table[key].End(),
                                        [&](const auto &v) { return there(std::string(v.GetString())); });
                };
                std::error_code error;
                return none("files", [&](const std::string &file)
                            { return file.find('*') != file.npos || fs::exists(game / file, error); }) ||
                       none("names", [&](const std::string &name) { return words.contains(lower(name)); });
            }
    return false;
}
} // namespace

// `copy`: where to write all pages as text; empty writes nothing.
void test_map_cheat_sheet(const std::filesystem::path &copy = {})
{
    const auto *data = map::rb_profile_json(sheet::profile);
    check(data, "profiles/rebuild/cheat-sheet.json is missing or not valid");
    every_shortcut_is_listed();
    const auto game = map::environment_game_folder();
    const auto words = game.empty() ? std::set<std::string>{} : game_words(game);
    data_is_sound(*data, words);
    auto pages = sheet::shortcut_pages();
    for (auto &page : sheet::reference_pages(game))
        pages.push_back(std::move(page));
    if (!copy.empty())
        std::ofstream(copy, std::ios::binary) << sheet::text(pages);
    std::size_t rows = 0;
    std::string empty;
    for (const auto &page : pages)
    {
        rows += page.rows();
        for (const auto &table : page.tables)
        {
            if (!game.empty() && table.rows.empty() && !game_has_none(*data, table.id, game, words))
                empty += "\n  " + table.id + ": " + table.missing;
            for (const auto &row : table.rows)
                check(row.cells.size() == table.columns.size(), table.id + " has a row that doesn't fit its columns");
        }
    }
    check(empty.empty(), "tables with nothing in them:" + empty);
    std::cout << "PASS Cheat Sheet: " << pages.size() << " pages, " << rows << " entries"
              << (game.empty() ? ", game checks skipped" : "") << '\n';
}
} // namespace rsr
