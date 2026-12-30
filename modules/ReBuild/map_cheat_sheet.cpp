#include "modules/ReBuild/map_cheat_sheet.hpp"

#include "foundation/core.hpp"
#include "foundation/keybindings.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "foundation/rb_profile.hpp"
#include "formats/map_scripts.hpp"
#include "modules/ReBuild/map_surface_types.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <unordered_map>

namespace rsr::map::cheat_sheet
{
namespace
{
namespace fs = std::filesystem;
using Json = rapidjson::Value;
using rb_profile::member;
using rb_profile::strings;

std::string str(const Json &v, const char *key)
{
    return std::string(rb_profile::text(v, key));
}
bool flag(const Json &v, const char *key)
{
    const auto *found = member(&v, key);
    return found && found->IsBool() && found->GetBool();
}
std::string joined(const std::vector<std::string> &list)
{
    std::string out;
    for (const auto &item : list)
        out += (out.empty() ? "" : ", ") + item;
    return out;
}
std::string trimmed(std::string_view s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.remove_suffix(1);
    return std::string(s);
}
// The text of "name" or of the asset path $"name"; every other text as it is.
std::string unquoted(std::string s)
{
    const std::size_t open = s.starts_with('$') ? 1 : 0;
    if (s.size() < open + 2 || s[open] != '"' || s.find('"', open + 1) != s.size() - 1)
        return s;
    return s.substr(open + 1, s.size() - open - 2);
}
bool word(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}
// Game scripts hold single bytes from older code pages. The window needs UTF-8, so those read as Latin-1.
std::string utf8(const std::string &s)
{
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i)
    {
        const auto c = static_cast<unsigned char>(s[i]);
        const int more = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
        bool whole = more >= 0 && i + std::size_t(more) < s.size();
        for (int k = 1; whole && k <= more; ++k)
            whole = (static_cast<unsigned char>(s[i + std::size_t(k)]) & 0xC0) == 0x80;
        if (whole)
        {
            out.append(s, i, std::size_t(more) + 1);
            i += std::size_t(more);
        }
        else
        {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}
std::string file_text(const fs::path &path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
// Blanks comments. Quoted text and line breaks stay.
std::string without_comments(std::string s)
{
    for (std::size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '"')
        {
            for (++i; i < s.size() && s[i] != '"' && s[i] != '\n'; ++i)
                if (s[i] == '\\')
                    ++i;
        }
        else if (s[i] == '/' && i + 1 < s.size() && s[i + 1] == '/')
            for (; i < s.size() && s[i] != '\n'; ++i)
                s[i] = ' ';
        else if (s[i] == '/' && i + 1 < s.size() && s[i + 1] == '*')
        {
            const auto end = std::min(s.size(), s.find("*/", i + 2) == s.npos ? s.size() : s.find("*/", i + 2) + 2);
            for (; i < end; ++i)
                if (s[i] != '\n')
                    s[i] = ' ';
            --i;
        }
    }
    return s;
}

struct Constant
{
    std::string name, value, file;
};
struct Enum
{
    std::string name;
    std::vector<std::pair<std::string, std::string>> members;
};
struct Source
{
    std::string file, text; // text without comments
};

class Game
{
  public:
    explicit Game(fs::path folder) : root_(std::move(folder)) {}
    const fs::path &root() const { return root_; }
    // Files of a list such as "platform/scripts/weapons/*.txt" (a "**" part looks in folders below it too), by name.
    std::vector<fs::path> files(const std::vector<std::string> &patterns) const
    {
        std::vector<fs::path> out;
        if (root_.empty())
            return out;
        for (const auto &pattern : patterns)
        {
            const fs::path relative(pattern);
            const auto name = relative.filename().string();
            if (name.find('*') == name.npos)
            {
                if (std::error_code ec; fs::is_regular_file(root_ / relative, ec))
                    out.push_back(root_ / relative);
                continue;
            }
            const auto star = name.find('*');
            const auto head = name.substr(0, star), tail = name.substr(star + 1);
            const bool deep = relative.parent_path().filename() == "**";
            const auto folder = root_ / (deep ? relative.parent_path().parent_path() : relative.parent_path());
            std::vector<fs::path> found;
            const auto take = [&](const fs::directory_entry &entry) {
                const auto n = entry.path().filename().string();
                std::error_code ec;
                if (n.size() >= head.size() + tail.size() && n.starts_with(head) && n.ends_with(tail) &&
                    entry.is_regular_file(ec))
                    found.push_back(entry.path());
            };
            std::error_code ec;
            if (deep)
                for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
                    take(*it);
            else
                for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
                    take(*it);
            std::sort(found.begin(), found.end());
            out.insert(out.end(), found.begin(), found.end());
        }
        return out;
    }
    const std::vector<Source> &sources(const std::vector<std::string> &patterns)
    {
        auto &list = sources_[joined(patterns)];
        if (list.empty())
            for (const auto &path : files(patterns))
                list.push_back({path.filename().string(), without_comments(file_text(path))});
        return list;
    }
    const std::vector<Constant> &constants(const std::vector<std::string> &patterns)
    {
        const auto key = joined(patterns);
        if (const auto it = constants_.find(key); it != constants_.end())
            return it->second;
        auto &out = constants_[key];
        std::set<std::string> seen;
        for (const auto &source : sources(patterns))
            for (std::size_t at = 0, end; at < source.text.size(); at = end + 1)
            {
                end = std::min(source.text.find('\n', at), source.text.size());
                auto line = trimmed(std::string_view(source.text).substr(at, end - at));
                if (line.starts_with("global "))
                    line = trimmed(std::string_view(line).substr(7));
                if (!line.starts_with("const "))
                    continue;
                const auto equals = line.find('=');
                if (equals == line.npos)
                    continue;
                auto stop = trimmed(std::string_view(line).substr(0, equals));
                auto first = stop.size();
                while (first && word(stop[first - 1]))
                    --first;
                const auto name = stop.substr(first);
                const auto value = trimmed(std::string_view(line).substr(equals + 1));
                // A table or array that goes on over the next lines has no value to show in 1 cell.
                if (!name.empty() && !value.empty() && value != "{" && value != "[" && seen.insert(name).second)
                    out.push_back({name, unquoted(value), source.file});
            }
        return out;
    }
    const std::vector<Enum> &enums(const std::vector<std::string> &patterns)
    {
        const auto key = joined(patterns);
        if (const auto it = enums_.find(key); it != enums_.end())
            return it->second;
        auto &out = enums_[key];
        std::set<std::string> seen;
        for (const auto &source : sources(patterns))
        {
            const auto &t = source.text;
            for (auto at = t.find("enum"); at != t.npos; at = t.find("enum", at + 4))
            {
                if ((at && word(t[at - 1])) || at + 4 >= t.size() || word(t[at + 4]))
                    continue;
                auto name_at = at + 4;
                while (name_at < t.size() && std::isspace(static_cast<unsigned char>(t[name_at])))
                    ++name_at;
                auto name_end = name_at;
                while (name_end < t.size() && word(t[name_end]))
                    ++name_end;
                const auto open = t.find_first_not_of(" \t\r\n", name_end);
                if (name_end == name_at || open == t.npos || t[open] != '{')
                    continue;
                const auto close = t.find('}', open);
                if (close == t.npos)
                    break;
                Enum e{t.substr(name_at, name_end - name_at), {}};
                long long next = 0;
                std::set<std::string> names;
                for (auto i = open + 1; i < close;)
                {
                    if (!word(t[i]))
                    {
                        ++i;
                        continue;
                    }
                    auto stop = i;
                    while (word(t[stop]))
                        ++stop;
                    const auto entry = t.substr(i, stop - i);
                    auto after = t.find_first_not_of(" \t", stop);
                    std::string value;
                    if (after < close && t[after] == '=')
                    {
                        after = t.find_first_not_of(" \t", after + 1);
                        stop = std::min(close, t.find_first_of(",\t\r\n", after));
                        value = trimmed(std::string_view(t).substr(after, stop - after));
                        char *end{};
                        const auto number = std::strtoll(value.c_str(), &end, 0);
                        if (end && !*end)
                            next = number + 1;
                    }
                    else
                        value = std::to_string(next++);
                    if (names.insert(entry).second)
                        e.members.emplace_back(entry, value);
                    i = stop;
                }
                if (!e.members.empty() && seen.insert(e.name).second)
                    out.push_back(std::move(e));
                at = close - 4;
            }
        }
        return out;
    }

  private:
    fs::path root_;
    std::map<std::string, std::vector<Source>> sources_;
    std::map<std::string, std::vector<Constant>> constants_;
    std::map<std::string, std::vector<Enum>> enums_;
};

// Valve key-value text: "name" "value" or name { ... }.
struct Block
{
    std::string name, value;
    std::vector<Block> children;
    std::vector<std::string> bases; // files the root takes missing values from
    const Block *find(std::string_view key) const
    {
        // Of values with a condition, the 1st that is not for single player.
        for (const auto &c : children)
            if (rsr::lower(c.name) == rsr::lower(std::string(key)))
                return &c;
        return nullptr;
    }
};
struct Token
{
    std::string text;
    bool quoted = false;
};
std::vector<Token> tokens(const std::string &t)
{
    std::vector<Token> out;
    for (std::size_t i = 0; i < t.size();)
    {
        if (std::isspace(static_cast<unsigned char>(t[i])))
            ++i;
        else if (t[i] == '"')
        {
            const auto end = std::min(t.find('"', i + 1), t.size());
            out.push_back({t.substr(i + 1, end - i - 1), true});
            i = end + 1;
        }
        else if (t[i] == '{' || t[i] == '}')
            out.push_back({std::string(1, t[i++])});
        else
        {
            const auto end = std::min(t.find_first_of(" \t\r\n\"{}", i), t.size());
            out.push_back({t.substr(i, end - i)});
            i = end;
        }
    }
    return out;
}
void parse(const std::vector<Token> &list, std::size_t &at, Block &into)
{
    while (at < list.size())
    {
        const auto &name = list[at++];
        if (!name.quoted && name.text == "}")
            return;
        if (at >= list.size())
            return;
        if (!name.quoted && name.text == "#base")
        {
            into.bases.push_back(list[at++].text);
            continue;
        }
        const auto condition = [&] { return at < list.size() && !list[at].quoted && list[at].text.starts_with("["); };
        bool single_player = false;
        const auto skip_condition = [&] {
            if (condition())
                single_player = rsr::lower(list[at++].text) == "[$sp]";
        };
        skip_condition();
        if (at >= list.size())
            return;
        Block child{name.text, {}, {}, {}};
        if (!list[at].quoted && list[at].text == "{")
        {
            ++at;
            parse(list, at, child);
        }
        else if (!list[at].quoted && list[at].text == "}")
            continue;
        else
            child.value = list[at++].text;
        skip_condition();
        if (!single_player)
            into.children.push_back(std::move(child));
    }
}
Block key_values(const fs::path &path)
{
    Block root;
    const auto list = tokens(without_comments(file_text(path)));
    std::size_t at = 0;
    parse(list, at, root);
    return root;
}

struct Request
{
    const Json &spec;
    Game &game;
    const std::set<std::string> &claimed; // constant prefixes and enums other tables show
};
using Reader = std::vector<Table> (*)(const Request &);

Table table_of(const Json &spec)
{
    Table t;
    t.id = str(spec, "id");
    t.title = str(spec, "title");
    t.columns = strings(member(&spec, "columns"));
    return t;
}
std::vector<std::string> files_of(const Json &spec)
{
    return strings(member(&spec, "files"));
}

// ---- shortcuts ----
std::vector<Table> read_binds(const Request &r)
{
    const auto &all = keys::actions();
    const auto module = str(r.spec, "module");
    std::set<std::string> own;
    if (flag(r.spec, "other_modules"))
        for (const auto &m : strings(member(&r.spec, "except")))
            own.insert(m);
    std::vector<Table> out;
    std::vector<char> used(all.size());
    const auto row = [&](std::size_t i) {
        used[i] = 1;
        return Row{all[i].id, {all[i].label, keys::labels(all[i].id)}};
    };
    if (const auto *groups = member(&r.spec, "groups"); groups && groups->IsArray())
        for (const auto &group : groups->GetArray())
        {
            Table t = table_of(r.spec);
            t.id = str(group, "id");
            t.title = str(group, "title");
            for (const auto &prefix : strings(member(&group, "actions")))
                for (std::size_t i = 0; i < all.size(); ++i)
                    if (!used[i] && all[i].module == module &&
                        (all[i].id == prefix || (prefix.ends_with('.') && all[i].id.starts_with(prefix))))
                        t.rows.push_back(row(i));
            if (!t.rows.empty())
                out.push_back(std::move(t));
        }
    // Whatever no group names still shows, so a new shortcut never goes missing.
    for (std::size_t i = 0; i < all.size(); ++i)
    {
        const auto &m = all[i].module;
        if (used[i] || (module.empty() ? own.contains(m) : m != module))
            continue;
        const auto title = module.empty() ? m : out.empty() ? module : str(r.spec, "rest");
        auto it = std::find_if(out.begin(), out.end(), [&](const Table &t) { return t.title == title; });
        if (it == out.end())
        {
            Table t = table_of(r.spec);
            t.id += "." + rsr::lower(title);
            t.title = title;
            it = out.insert(out.end(), std::move(t));
        }
        it->rows.push_back(row(i));
    }
    return out;
}

// ---- entity classes ----
std::vector<Table> read_classes(const Request &r)
{
    Table t = table_of(r.spec);
    for (const auto &c : rb_entity_schema_s3())
        t.rows.push_back({{}, {std::string(c.classname), std::string(rb_entity_description_s3(c.classname))}});
    t.missing = rb_entity_schema_error_s3();
    return {t};
}
std::vector<Table> read_fields(const Request &r)
{
    Table t = table_of(r.spec);
    const auto role = str(r.spec, "role");
    const auto *types = member(&r.spec, "types");
    const auto *several = member(&r.spec, "several");
    struct Field
    {
        std::string name, type, value;
        std::vector<std::string> classes;
        bool same = true;
    };
    std::vector<Field> fields;
    std::map<std::string, std::size_t> index;
    for (const auto &c : rb_entity_schema_s3())
    {
        std::set<std::string_view> once;
        for (const auto &f : c.fields)
        {
            if (f.name.empty() || !(role == "key" ? f.is_key() : role == "input" ? f.is_input() : f.is_output()) ||
                !once.insert(f.name).second)
                continue;
            const auto number = std::to_string(int(f.type));
            const auto type = types ? std::string(rb_profile::text(*types, number.c_str())) : std::string{};
            const auto id = rsr::lower(std::string(f.name)) + '\n' + type;
            const auto [it, fresh] = index.emplace(id, fields.size());
            if (fresh)
                fields.push_back({std::string(f.name), type, std::string(f.default_value.value_or("")), {}, true});
            auto &field = fields[it->second];
            field.same &= field.value == f.default_value.value_or("");
            field.classes.emplace_back(c.classname);
        }
    }
    std::sort(fields.begin(), fields.end(),
              [](const Field &a, const Field &b) { return rsr::lower(a.name) < rsr::lower(b.name); });
    const std::size_t list = several && several->IsUint() ? several->GetUint() : 0;
    for (auto &f : fields)
    {
        const auto who = list && f.classes.size() > list ? std::to_string(f.classes.size()) + " classes"
                                                         : joined(f.classes);
        Row row{{}, {f.name, f.type}};
        if (role == "key")
            row.cells.push_back(f.same ? f.value : "");
        row.cells.push_back(who);
        t.rows.push_back(std::move(row));
    }
    t.missing = rb_entity_schema_error_s3();
    return {t};
}

// ---- game scripts ----
bool has_prefix(const std::set<std::string> &prefixes, const std::string &name)
{
    return std::any_of(prefixes.begin(), prefixes.end(), [&](const auto &p) { return name.starts_with(p); });
}
// 1 shifted left by n reads as its bit, for flags written as sums or shifts.
// "(1 << 3)" as its number; every other text as it is.
std::string plain_number(const std::string &value)
{
    unsigned base = 0, shift = 0;
    int end = 0;
    if (sscanf_s(value.c_str(), " ( %u << %u )%n", &base, &shift, &end) != 2 &&
        sscanf_s(value.c_str(), " %u << %u%n", &base, &shift, &end) != 2)
        return value;
    return end == static_cast<int>(value.size()) && shift < 32 ? std::to_string(std::uint64_t{base} << shift) : value;
}
std::string bit_number(const std::string &value)
{
    char *end{};
    const auto n = std::strtoull(value.c_str(), &end, 0);
    if (!end || *end || !n || (n & (n - 1)))
        return {};
    int bit = 0;
    while (!((n >> bit) & 1))
        ++bit;
    return std::to_string(bit);
}
std::vector<Table> read_constants(const Request &r)
{
    Table t = table_of(r.spec);
    const auto list = strings(member(&r.spec, "prefixes"));
    const std::set<std::string> prefixes(list.begin(), list.end());
    const bool rest = flag(r.spec, "rest"), bits = flag(r.spec, "bits"), file = flag(r.spec, "script");
    for (const auto &c : r.game.constants(files_of(r.spec)))
        if (rest ? !has_prefix(r.claimed, c.name) : has_prefix(prefixes, c.name))
        {
            Row row{{}, {c.name, utf8(plain_number(c.value))}};
            if (bits)
                row.cells.push_back(bit_number(row.cells[1]));
            if (file)
                row.cells.push_back(c.file);
            t.rows.push_back(std::move(row));
        }
    if (flag(r.spec, "by_name"))
        std::sort(t.rows.begin(), t.rows.end(),
                  [](const Row &a, const Row &b) { return a.cells.front() < b.cells.front(); });
    else
        std::stable_sort(t.rows.begin(), t.rows.end(), [](const Row &a, const Row &b) {
            return std::strtoull(a.cells[1].c_str(), nullptr, 0) < std::strtoull(b.cells[1].c_str(), nullptr, 0);
        });
    return {t};
}
std::vector<Table> read_enums(const Request &r)
{
    const auto names = strings(member(&r.spec, "names"));
    const auto &all = r.game.enums(files_of(r.spec));
    if (flag(r.spec, "rest"))
    {
        Table t = table_of(r.spec);
        for (const auto &e : all)
            if (!r.claimed.contains(e.name))
                for (const auto &[name, value] : e.members)
                    t.rows.push_back({{}, {e.name + "." + name, plain_number(value)}});
        std::stable_sort(t.rows.begin(), t.rows.end(), [](const Row &a, const Row &b) {
            const auto group = [](const Row &r) { return r.cells[0].substr(0, r.cells[0].find('.')); };
            return group(a) < group(b);
        });
        return {t};
    }
    Table t = table_of(r.spec);
    for (const auto &wanted : names)
        for (const auto &e : all)
            if (e.name == wanted)
                for (const auto &[name, value] : e.members)
                    t.rows.push_back({{}, {(names.size() > 1 ? e.name + "." : "") + name, plain_number(value)}});
    return {t};
}
// Names listed 1 per line, or 1 per row when "in_row" is set.
std::vector<Table> read_names(const Request &r)
{
    Table t = table_of(r.spec);
    for (const auto &source : r.game.sources(files_of(r.spec)))
        for (std::size_t at = 0, end; at < source.text.size(); at = end + 1)
        {
            end = std::min(source.text.find('\n', at), source.text.size());
            if (auto name = trimmed(std::string_view(source.text).substr(at, end - at)); !name.empty())
                t.rows.push_back({{}, {std::move(name)}});
        }
    return {t};
}
// The text given to a script function, such as every attachment that LookupAttachment asks for.
std::vector<Table> read_calls(const Request &r)
{
    Table t = table_of(r.spec);
    const auto functions = strings(member(&r.spec, "functions"));
    const auto *argument = member(&r.spec, "argument"), *also = member(&r.spec, "also");
    const std::size_t wanted = argument && argument->IsUint() ? argument->GetUint() : 0;
    const bool path = flag(r.spec, "member"), compared = flag(r.spec, "compared");
    std::unordered_map<std::string, std::string> values;
    for (const auto &c : r.game.constants(files_of(r.spec)))
        values.emplace(c.name, c.value);
    struct Use
    {
        std::string more;
        std::set<std::string> files;
    };
    std::map<std::string, Use> found;
    const auto text_of = [&](const std::string &a) -> std::string {
        if (auto text = unquoted(a); text != a)
            return text;
        const auto it = values.find(a);
        return it == values.end() ? std::string{} : it->second;
    };
    for (const auto &source : r.game.sources(files_of(r.spec)))
        for (const auto &function : functions)
            for (auto at = source.text.find(function); at != std::string::npos;
                 at = source.text.find(function, at + function.size()))
            {
                const auto &s = source.text;
                auto i = at + function.size();
                if (path) // a name written after the function text, as in ent.kv.name
                {
                    auto end = i;
                    while (end < s.size() && word(s[end]))
                        ++end;
                    if (end > i)
                        found[s.substr(i, end - i)].files.insert(source.file);
                    continue;
                }
                if (at && word(s[at - 1]))
                    continue;
                while (i < s.size() && (s[i] == ' ' || s[i] == '\t'))
                    ++i;
                if (i >= s.size() || s[i] != '(')
                    continue;
                if (compared) // the text a result is compared with, as in ent.GetTargetName() == "name"
                {
                    i = s.find_first_not_of(" \t", i + 1);
                    if (i == s.npos || s[i] != ')')
                        continue;
                    i = s.find_first_not_of(" \t", i + 1);
                    if (i == s.npos || (s.compare(i, 2, "==") && s.compare(i, 2, "!=")))
                        continue;
                    i = s.find_first_not_of(" \t", i + 2);
                    if (i == s.npos)
                        continue;
                    auto end = i;
                    if (s[i] == '"')
                        end = std::min(s.find_first_of("\"\n", i + 1), s.size() - 1) + 1;
                    else
                        while (end < s.size() && word(s[end]))
                            ++end;
                    if (const auto name = text_of(s.substr(i, end - i)); !name.empty())
                        found[name].files.insert(source.file);
                    continue;
                }
                std::vector<std::string> arguments(1);
                int depth = 1;
                bool quote = false;
                for (++i; i < s.size() && depth; ++i)
                {
                    const char c = s[i];
                    if (c == '"' && s[i - 1] != '\\')
                        quote = !quote;
                    if (!quote)
                    {
                        if (c == '(' || c == '<' || c == '[' || c == '{')
                            ++depth;
                        else if (c == ')' || c == '>' || c == ']' || c == '}')
                            --depth;
                        else if (c == ',' && depth == 1)
                        {
                            arguments.emplace_back();
                            continue;
                        }
                    }
                    else if (c == '\n')
                        break;
                    if (depth)
                        arguments.back() += c;
                }
                if (depth || wanted >= arguments.size())
                    continue;
                const auto name = text_of(trimmed(arguments[wanted]));
                if (name.empty())
                    continue;
                auto &use = found[name];
                use.files.insert(source.file);
                if (also && also->IsUint() && also->GetUint() < arguments.size() && use.more.empty())
                {
                    const auto a = trimmed(arguments[also->GetUint()]);
                    const auto value = text_of(a);
                    // Only a plain value says something without the code around it.
                    if (!value.empty() || a.find_first_of("(). ") == a.npos ||
                        a.find_first_not_of("0123456789.-") == a.npos)
                        use.more = value.empty() ? unquoted(a) : value;
                }
            }
    for (const auto &[name, use] : found)
    {
        Row row{{}, {utf8(name)}};
        if (also)
            row.cells.push_back(utf8(use.more));
        row.cells.push_back(use.files.size() == 1 ? *use.files.begin()
                                                  : std::to_string(use.files.size()) + " scripts");
        t.rows.push_back(std::move(row));
    }
    return {t};
}
std::vector<Table> read_bindings(const Request &r)
{
    Table t = table_of(r.spec);
    const auto catalog = r.game.root().empty() ? nullptr : map_scripts::shipped_catalog(r.game.root());
    if (!catalog)
        return {t};
    const auto kinds = strings(member(&r.spec, "kinds"));
    std::map<std::pair<std::string, std::string>, std::set<std::string>> found;
    for (const auto &b : catalog->bindings)
        if (std::find(kinds.begin(), kinds.end(), b.kind) != kinds.end())
        {
            const auto &name = b.kind == "classname" ? b.classname : b.kind == "editorclass" ? b.editorclass : b.value;
            found[{name, b.kind == "classname" ? std::string{} : b.classname}].insert(b.file);
        }
    const bool classes = flag(r.spec, "class");
    for (const auto &[key, scripts] : found)
    {
        Row row{{}, {key.first}};
        if (classes)
            row.cells.push_back(key.second.empty() ? "Any" : key.second);
        row.cells.push_back(joined({scripts.begin(), scripts.end()}));
        t.rows.push_back(std::move(row));
    }
    return {t};
}

// ---- settings files ----
std::vector<Table> read_key_values(const Request &r)
{
    Table t = table_of(r.spec);
    const auto at = strings(member(&r.spec, "at")), fields = strings(member(&r.spec, "fields"));
    std::map<std::string, Block> loaded;
    const auto load = [&](const fs::path &path) -> const Block & {
        const auto [it, fresh] = loaded.try_emplace(path.string());
        if (fresh)
            it->second = key_values(path);
        return it->second;
    };
    // A value the file leaves out comes from the files it is based on.
    const auto inherited = [&](auto &&self, const fs::path &path, const std::string &key, std::set<std::string> &seen)
        -> std::string {
        if (!seen.insert(path.string()).second)
            return {};
        const auto &root = load(path);
        for (const auto &block : root.children)
            if (const auto *found = block.find(key))
                return found->value;
        for (const auto &base : root.bases)
            if (const auto value = self(self, path.parent_path() / base, key, seen); !value.empty())
                return value;
        return {};
    };
    for (const auto &path : r.game.files(files_of(r.spec)))
    {
        const auto &root = load(path);
        if (flag(r.spec, "each_file"))
        {
            Row row{{}, {path.stem().string()}};
            bool any = false;
            for (const auto &field : fields)
            {
                std::set<std::string> seen;
                row.cells.push_back(utf8(inherited(inherited, path, field, seen)));
                any |= !row.cells.back().empty();
            }
            if (any)
                t.rows.push_back(std::move(row));
            continue;
        }
        std::vector<const Block *> level{&root};
        for (const auto &name : at)
        {
            std::vector<const Block *> next;
            for (const auto *b : level)
                for (const auto &c : b->children)
                    if (name == "*" || rsr::lower(c.name) == rsr::lower(name))
                        next.push_back(&c);
            level = std::move(next);
        }
        std::set<std::string> seen;
        for (const auto *b : level)
            for (const auto &c : b->children)
            {
                if (!seen.insert(c.name).second)
                    continue;
                Row row{{}, {utf8(c.name)}};
                for (const auto &field : fields)
                {
                    const auto *found = c.find(field);
                    row.cells.push_back(utf8(field == "=" ? c.value : found ? found->value : ""));
                }
                t.rows.push_back(std::move(row));
            }
    }
    return {t};
}
std::vector<Table> read_surfaces(const Request &r)
{
    Table t = table_of(r.spec);
    for (const auto &s : game_surface_types())
        t.rows.push_back({{}, {s.name, s.id ? std::to_string(*s.id) : "", s.base, s.game_material}});
    return {t};
}

// ---- data profiles ----
std::string shown(const Json &v)
{
    if (v.IsString())
        return v.GetString();
    if (v.IsBool())
        return v.GetBool() ? "yes" : "no";
    if (v.IsInt64())
        return std::to_string(v.GetInt64());
    if (v.IsUint64())
        return std::to_string(v.GetUint64());
    if (v.IsNumber())
    {
        auto s = std::to_string(v.GetDouble());
        s.erase(s.find_last_not_of('0') + 1);
        if (s.ends_with('.'))
            s.pop_back();
        return s;
    }
    std::vector<std::string> parts;
    if (v.IsArray())
        for (const auto &item : v.GetArray())
            parts.push_back(shown(item));
    return joined(parts);
}
// The value at "/a/b" below `at`; nullptr when a step is missing.
const Json *below(const Json *at, std::string_view path)
{
    while (at && !path.empty())
    {
        path.remove_prefix(1);
        const auto end = path.find('/');
        at = member(at, std::string(path.substr(0, end)).c_str());
        path = end == path.npos ? std::string_view{} : path.substr(end);
    }
    return at;
}
std::vector<Table> read_profile(const Request &r)
{
    Table t = table_of(r.spec);
    const auto *root = rb_profile_json(str(r.spec, "profile"));
    const auto *at = below(root, str(r.spec, "at"));
    const auto fields = strings(member(&r.spec, "fields"));
    if (!at)
        return {t};
    const auto add = [&](const std::string &key, const Json &item) {
        Row row;
        for (const auto &field : fields)
        {
            const auto *value = field == "=" ? &item : field == "#" ? nullptr
                                    : below(&item, "/" + field);
            row.cells.push_back(field == "#" ? key : value ? shown(*value) : "");
        }
        if (!row.cells.empty() && !row.cells.front().empty())
            t.rows.push_back(std::move(row));
    };
    if (at->IsArray())
        for (rapidjson::SizeType i = 0; i < at->Size(); ++i)
            add(std::to_string(i), (*at)[i]);
    else if (at->IsObject())
        for (const auto &m : at->GetObject())
            add(m.name.GetString(), m.value);
    return {t};
}

const std::map<std::string, Reader, std::less<>> &readers()
{
    static const std::map<std::string, Reader, std::less<>> all{
        {"binds", read_binds},     {"classes", read_classes},       {"fields", read_fields},
        {"constants", read_constants}, {"enums", read_enums},       {"names", read_names},
        {"calls", read_calls},     {"bindings", read_bindings},     {"keyvalues", read_key_values},
        {"surfaces", read_surfaces}, {"profile", read_profile},
    };
    return all;
}
// "{rebuild.edit.group}" in a row becomes the keys bound to that action.
std::string with_keys(std::string text)
{
    for (auto open = text.find('{'); open != text.npos; open = text.find('{', open + 1))
    {
        const auto close = text.find('}', open);
        if (close == text.npos)
            break;
        const auto id = text.substr(open + 1, close - open - 1);
        if (keys::find(id) < 0)
            continue;
        auto label = keys::labels(id);
        for (auto at = label.find(", "); at != label.npos; at = label.find(", ", at + 4))
            label.replace(at, 2, " or ");
        text.replace(open, close - open + 1, label);
        open += label.size();
        if (open >= text.size())
            break;
    }
    return text;
}
Table written(const Json &spec)
{
    Table t = table_of(spec);
    for (const auto &item : spec["rows"].GetArray())
    {
        Row row{str(item, "id"), strings(member(&item, "row"))};
        for (auto &cell : row.cells)
            cell = with_keys(std::move(cell));
        t.rows.push_back(std::move(row));
    }
    return t;
}
void collect_claims(const Json &v, std::set<std::string> &out)
{
    if (v.IsArray())
        for (const auto &item : v.GetArray())
            collect_claims(item, out);
    if (!v.IsObject())
        return;
    if (const auto read = rb_profile::text(v, "read"); read == "constants" || read == "enums")
        for (const char *key : {"prefixes", "names"})
            for (auto &name : strings(member(&v, key)))
                out.insert(std::move(name));
    for (const auto &m : v.GetObject())
        collect_claims(m.value, out);
}
std::vector<Page> build(bool shortcuts, const fs::path &folder)
{
    std::vector<Page> out;
    const auto *root = rb_profile_json(profile);
    const auto *topics = member(root, "topics");
    if (!topics || !topics->IsArray())
        return out;
    Game game(folder);
    std::set<std::string> claimed;
    if (!shortcuts)
        collect_claims(*topics, claimed);
    const auto no_game = str(*root, "no_game"), nothing = str(*root, "nothing_found");
    for (const auto &topic : topics->GetArray())
    {
        const auto *pages = member(&topic, "pages");
        if (flag(topic, "shortcuts") != shortcuts || !pages || !pages->IsArray())
            continue;
        for (const auto &spec : pages->GetArray())
        {
            Page page{str(spec, "id"), str(topic, "title"), str(spec, "title"), {}};
            const auto *tables = member(&spec, "tables");
            if (!tables || !tables->IsArray())
                continue;
            for (const auto &t : tables->GetArray())
            {
                if (const auto *rows = member(&t, "rows"); rows && rows->IsArray())
                {
                    page.tables.push_back(written(t));
                    continue;
                }
                const auto it = readers().find(rb_profile::text(t, "read"));
                if (it == readers().end())
                    continue;
                for (auto &table : it->second({t, game, claimed}))
                {
                    if (table.rows.empty() && table.missing.empty())
                        table.missing = folder.empty() ? no_game : nothing;
                    page.tables.push_back(std::move(table));
                }
            }
            out.push_back(std::move(page));
        }
    }
    return out;
}
} // namespace

std::size_t Page::rows() const
{
    std::size_t n = 0;
    for (const auto &t : tables)
        n += t.rows.size();
    return n;
}
std::vector<Page> shortcut_pages()
{
    return build(true, {});
}
std::vector<Page> reference_pages(const fs::path &game)
{
    return build(false, game);
}
bool matches(const Row &row, std::string_view find)
{
    const auto same = [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
    };
    return find.empty() || std::any_of(row.cells.begin(), row.cells.end(), [&](const std::string &cell) {
               return std::search(cell.begin(), cell.end(), find.begin(), find.end(), same) != cell.end();
           });
}
std::size_t matching(const Page &page, std::string_view find)
{
    std::size_t n = 0;
    for (const auto &t : page.tables)
        n += std::size_t(std::count_if(t.rows.begin(), t.rows.end(), [&](const Row &r) { return matches(r, find); }));
    return n;
}
std::string text(const std::vector<Page> &pages)
{
    std::string out, topic;
    const auto line = [&](const std::vector<std::string> &cells) {
        for (std::size_t i = 0; i < cells.size(); ++i)
            out += (i ? "\t" : "") + cells[i];
        out += '\n';
    };
    for (const auto &page : pages)
    {
        if (page.topic != topic)
            out += "\n==== " + (topic = page.topic) + " ====\n";
        out += "\n== " + page.title + " (" + std::to_string(page.rows()) + ")\n";
        for (const auto &t : page.tables)
        {
            if (!t.title.empty())
                out += "\n" + t.title + "\n";
            line(t.columns);
            for (const auto &row : t.rows)
                line(row.cells);
            if (t.rows.empty())
                out += t.missing + '\n';
        }
    }
    return out;
}
} // namespace rsr::map::cheat_sheet
