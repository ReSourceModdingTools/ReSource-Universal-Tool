#include "modules/ReWire/convar_catalog.hpp"
#include "foundation/runtime_settings.hpp"
#include "modules/ReWire/script_api.hpp"
#include <algorithm>
#include <charconv>
#include <fstream>
#include <iterator>
#include <map>
#include <rapidjson/document.h>
#include <rapidjson/error/en.h>
#include <set>
#include <stdexcept>

namespace rsr::console
{
namespace
{
namespace fs = std::filesystem;
using J = rapidjson::Value;
constexpr std::pair<const char *, unsigned> kReaders[] = {
    {"engine", reader_engine}, {"client", reader_client}, {"server", reader_server}};

std::string lower(std::string_view s)
{
    std::string out(s);
    for (char &c : out)
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    return out;
}
std::string name_text(const fs::path &path)
{
    const auto s = path.u8string();
    return {reinterpret_cast<const char *>(s.data()), s.size()};
}
std::optional<std::string> maybe(const J &o, const char *key)
{
    const auto it = o.FindMember(key);
    if (it == o.MemberEnd() || !it->value.IsString())
        return {};
    return std::string(it->value.GetString(), it->value.GetStringLength());
}
std::string text_of(const J &o, const char *key)
{
    return maybe(o, key).value_or(std::string());
}
bool flag_of(const J &o, const char *key)
{
    const auto it = o.FindMember(key);
    return it != o.MemberEnd() && it->value.IsBool() && it->value.GetBool();
}
std::vector<std::string> list_of(const J &o, const char *key)
{
    std::vector<std::string> out;
    if (const auto it = o.FindMember(key); it != o.MemberEnd() && it->value.IsArray())
        for (const auto &v : it->value.GetArray())
            if (v.IsString())
                out.emplace_back(v.GetString(), v.GetStringLength());
    return out;
}
std::string read_file(const fs::path &path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("it cannot be opened");
    return std::string(std::istreambuf_iterator<char>(in), {});
}
std::optional<double> number(std::string_view s)
{
    if (s.starts_with('+'))
        s.remove_prefix(1);
    double v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc() || r.ptr != s.data() + s.size())
        return {};
    return v;
}
bool blank(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f';
}

// KeyValues text of a mod manifest.
struct Node
{
    std::string name, value;
    std::vector<Node> children;
    const Node *find(std::string_view key) const
    {
        const auto want = lower(key);
        for (const auto &c : children)
            if (lower(c.name) == want)
                return &c;
        return nullptr;
    }
};
struct Reader_
{
    std::string_view s;
    std::size_t at = 0;
    bool quoted = false;
    std::optional<std::string> next()
    {
        for (;;)
        {
            while (at < s.size() && (blank(s[at]) || s[at] == '\n'))
                ++at;
            if (s.substr(at).starts_with("//"))
                at = std::min(s.find('\n', at), s.size());
            else
                break;
        }
        if (at >= s.size())
            return {};
        std::string out;
        quoted = s[at] == '"';
        if (quoted)
        {
            for (++at; at < s.size() && s[at] != '"'; ++at)
            {
                if (s[at] == '\\' && at + 1 < s.size() && (s[at + 1] == '"' || s[at + 1] == '\\'))
                    ++at;
                out += s[at];
            }
            if (at >= s.size())
                throw std::runtime_error("a quote is never closed");
            ++at;
            return out;
        }
        if (s[at] == '{' || s[at] == '}')
            return std::string(1, s[at++]);
        while (at < s.size() && !blank(s[at]) && s[at] != '\n' && s[at] != '{' && s[at] != '}' && s[at] != '"')
            out += s[at++];
        return out;
    }
};
std::vector<Node> parse_nodes(std::string_view text)
{
    Reader_ r{text};
    std::vector<Node> root;
    std::vector<std::vector<Node> *> stack{&root};
    std::optional<std::string> key;
    while (const auto token = r.next())
    {
        const bool open = !r.quoted && *token == "{", close = !r.quoted && *token == "}";
        if (open)
        {
            if (!key)
                throw std::runtime_error("a block has no name");
            stack.back()->push_back({*key, {}, {}});
            stack.push_back(&stack.back()->back().children);
            key.reset();
        }
        else if (close)
        {
            if (key || stack.size() < 2)
                throw std::runtime_error("a closing bracket does not match");
            stack.pop_back();
        }
        else if (key)
        {
            stack.back()->push_back({*key, *token, {}});
            key.reset();
        }
        else
            key = *token;
    }
    if (key || stack.size() != 1)
        throw std::runtime_error("it ends inside a block");
    return root;
}
}

bool State::has(std::string_view flag) const
{
    return std::ranges::find(flags, flag) != flags.end();
}
State state(const Row &row, const Options &options)
{
    State s{row.flags, row.value, row.min, row.max};
    if (!options.sdk)
        return s;
    for (const auto &r : row.removed)
        if (r.unless.empty() || !(options.devsdk && r.unless == "-devsdk"))
            std::erase(s.flags, r.flag);
    for (const auto &f : row.added)
        if (!s.has(f))
            s.flags.push_back(f);
    if (options.devsdk) // the SDK then clears it on every object
        std::erase(s.flags, "DEVELOPMENTONLY");
    if (row.sdk_value)
        s.value = row.sdk_value;
    if (row.sdk_min)
        s.min = row.sdk_min;
    if (row.sdk_max)
        s.max = row.sdk_max;
    return s;
}
std::string reader_text(const Row &row)
{
    std::string out;
    for (const auto &[name, bit] : kReaders)
        if (row.readers & bit)
            out += (out.empty() ? "" : ", ") + std::string(name);
    if (!out.empty())
        return (row.command ? "Runs in: " : "Read by: ") + out;
    if (row.empty)
        return "Does nothing in this build of the game";
    if (row.by_name_only)
        return "Only looked up by name";
    if (row.origin == "mod")
        return "Declared by a mod";
    return row.command ? "" : row.origin == "game" ? "No use of it was found in the game" : "";
}

std::string Catalog::add_table(std::string_view json)
{
    rapidjson::Document d;
    d.Parse(json.data(), json.size());
    if (d.HasParseError())
        return std::string("it is not valid JSON: ") + rapidjson::GetParseError_En(d.GetParseError());
    if (!d.IsObject() || text_of(d, "format") != "resource-console-table-v1")
        return "it is not a console table";
    const auto list = d.FindMember("entries");
    if (list == d.MemberEnd() || !list->value.IsArray())
        return "it has no entries";
    const auto origin = text_of(d, "origin");
    std::vector<Row> added;
    std::vector<Change> changes;
    for (const auto &o : list->value.GetArray())
    {
        if (!o.IsObject())
            return "an entry is not an object";
        Row r;
        r.name = text_of(o, "name");
        const auto kind = text_of(o, "kind");
        if (r.name.empty() || (kind != "convar" && kind != "command" && kind != "change"))
            return "an entry has no name or an unknown kind";
        r.notes = list_of(o, "notes");
        if (kind == "change")
        {
            r.added = list_of(o, "flags_added");
            r.sdk_value = maybe(o, "default");
            r.sdk_min = maybe(o, "min");
            r.sdk_max = maybe(o, "max");
            if (const auto it = o.FindMember("flags_removed"); it != o.MemberEnd() && it->value.IsArray())
                for (const auto &v : it->value.GetArray())
                    if (v.IsObject())
                        r.removed.push_back({text_of(v, "flag"), text_of(v, "unless")});
            auto name = r.name;
            changes.push_back({std::move(name), std::move(r)});
            continue;
        }
        r.command = kind == "command";
        r.origin = origin;
        r.help = text_of(o, "help");
        r.flags = list_of(o, "flags");
        r.value = maybe(o, "default");
        r.value_note = text_of(o, "default_note");
        r.min = maybe(o, "min");
        r.max = maybe(o, "max");
        r.by_name_only = flag_of(o, "by_name_only");
        r.empty = flag_of(o, "empty");
        r.hidden = flag_of(o, "hidden_row");
        r.changed = origin == "sdk";
        for (const auto &reader : list_of(o, "readers"))
            for (const auto &[name, bit] : kReaders)
                if (reader == name)
                    r.readers |= bit;
        added.push_back(std::move(r));
    }
    game = game || origin == "game";
    std::ranges::move(added, std::back_inserter(rows));
    std::ranges::move(changes, std::back_inserter(changes_));
    return {};
}
std::string Catalog::add_mod(std::string_view text, const fs::path &path)
{
    if (text.starts_with("\xEF\xBB\xBF"))
        text.remove_prefix(3);
    try
    {
        const auto root = parse_nodes(text);
        // The block is inside the manifest's root section, or on the top level of an included file.
        std::vector<const Node *> blocks;
        for (const auto &top : root)
        {
            if (lower(top.name) == "convars")
                blocks.push_back(&top);
            if (const auto *b = top.find("ConVars"))
                blocks.push_back(b);
        }
        for (const auto *block : blocks)
            for (const auto &c : block->children)
            {
                Row r;
                r.name = c.name;
                r.origin = "mod";
                r.path = path;
                if (const auto *help = c.find("helpText"))
                    r.help = help->value;
                if (const auto *flags = c.find("flags"))
                    for (std::size_t at = 0; at <= flags->value.size();)
                    {
                        const auto end = std::min(flags->value.find('|', at), flags->value.size());
                        std::string flag;
                        for (const char ch : std::string_view(flags->value).substr(at, end - at))
                            if (!blank(ch))
                                flag += ch;
                        if (!flag.empty() && flag != "NONE")
                            r.flags.push_back(std::move(flag));
                        at = end + 1;
                    }
                r.value = "0"; // the mod system's own default
                if (const auto *values = c.find("Values"))
                {
                    if (const auto *v = values->find("default"))
                        r.value = v->value;
                    if (const auto *v = values->find("min"))
                        r.min = v->value;
                    if (const auto *v = values->find("max"))
                        r.max = v->value;
                }
                rows.push_back(std::move(r));
            }
    }
    catch (const std::exception &e)
    {
        return e.what();
    }
    return {};
}
void Catalog::finish()
{
    // The client and the server code each own an object for some names; equal ones become 1 row.
    std::vector<Row> merged;
    std::multimap<std::string, std::size_t> by_name;
    for (auto &r : rows)
    {
        const auto key = lower(r.name);
        bool done = false;
        for (auto [it, end] = by_name.equal_range(key); it != end && !done; ++it)
        {
            auto &m = merged[it->second];
            if (r.hidden || m.origin != r.origin || m.path != r.path || m.command != r.command || m.flags != r.flags ||
                m.value != r.value || m.min != r.min || m.max != r.max)
                continue;
            m.readers |= r.readers;
            m.objects += r.objects;
            m.by_name_only = m.by_name_only && r.by_name_only;
            if (m.help.empty())
                m.help = r.help;
            done = true;
        }
        if (done)
            continue;
        by_name.emplace(key, merged.size());
        merged.push_back(std::move(r));
    }
    rows = std::move(merged);
    for (const auto &c : changes_)
        for (auto [it, end] = by_name.equal_range(lower(c.name)); it != end; ++it)
        {
            auto &r = rows[it->second];
            if (r.origin != "game")
                continue;
            r.changed = true;
            r.removed = c.row.removed;
            r.added = c.row.added;
            r.notes = c.row.notes;
            r.sdk_value = c.row.sdk_value;
            r.sdk_min = c.row.sdk_min;
            r.sdk_max = c.row.sdk_max;
        }
    changes_.clear();
    std::ranges::stable_sort(rows, [](const Row &a, const Row &b) { return lower(a.name) < lower(b.name); });
    folded_.clear();
    help_.clear();
    for (const auto &r : rows)
    {
        folded_.push_back(lower(r.name));
        help_.push_back(lower(r.help));
    }
}
std::vector<std::string> Catalog::flags() const
{
    std::set<std::string> all;
    for (const auto &r : rows)
    {
        all.insert(r.flags.begin(), r.flags.end());
        all.insert(r.added.begin(), r.added.end());
    }
    return {all.begin(), all.end()};
}
std::vector<std::size_t> Catalog::named(std::string_view name) const
{
    const auto key = lower(name);
    std::vector<std::size_t> out;
    for (auto it = std::ranges::lower_bound(folded_, key); it != folded_.end() && *it == key; ++it)
        if (const auto i = std::size_t(it - folded_.begin()); !rows[i].hidden)
            out.push_back(i);
    return out;
}
std::vector<std::size_t> Catalog::search(const Filter &f) const
{
    const auto key = lower(f.text);
    std::vector<std::size_t> by_name, by_help;
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        const auto &r = rows[i];
        if (r.hidden || (f.kind == 1 && r.command) || (f.kind == 2 && !r.command) ||
            (f.readers && !(r.readers & f.readers)) || (f.changed && !r.changed) ||
            (!f.options.sdk && r.origin == "sdk") || (!f.flag.empty() && !state(r, f.options).has(f.flag)))
            continue;
        if (folded_[i].find(key) != std::string::npos)
            by_name.push_back(i);
        else if (help_[i].find(key) != std::string::npos)
            by_help.push_back(i);
    }
    by_name.insert(by_name.end(), by_help.begin(), by_help.end());
    return by_name;
}
fs::path game_table_folder()
{
    return workspace_root() / "game-tables" / "console";
}
Catalog build(const std::vector<fs::path> &files, const fs::path &game)
{
    Catalog c;
    const auto add = [&](const fs::path &path, bool mod) {
        std::string why;
        try
        {
            const auto text = read_file(path);
            why = mod ? c.add_mod(text, path) : c.add_table(text);
        }
        catch (const std::exception &e)
        {
            why = e.what();
        }
        if (!why.empty())
            c.problems.push_back(name_text(mod ? path.parent_path().filename() / path.filename() : path.filename()) +
                                 " was not used: " + why);
    };
    for (const auto &folder : {game_table_folder(), profile_path("console")})
    {
        std::vector<fs::path> tables;
        std::error_code ec;
        if (!folder.empty())
            for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
                if (lower(name_text(it->path().extension())) == ".json")
                    tables.push_back(it->path());
        std::ranges::sort(tables);
        for (const auto &path : tables)
            add(path, false);
    }
    if (!game.empty())
        if (const auto names = script_api::dll_names(game);
            std::ranges::any_of(c.rows, [&](const Row &r) { return r.origin == "sdk" && names.contains(r.name); }))
        {
            std::erase_if(c.rows, [&](const Row &r) { return r.origin == "sdk" && !names.contains(r.name); });
            // The table has the defaults of the SDK it was read from. A name as default that this game's DLLs do not
            // hold is another game's.
            const auto foreign = [&](const std::string &v) {
                return v.size() > 3 && v.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.") ==
                                           v.npos &&
                       v.find_first_not_of("0123456789.") != v.npos && !names.contains(v);
            };
            for (auto &r : c.rows)
                if (r.origin == "sdk" && r.value && foreign(*r.value))
                {
                    r.value.reset();
                    r.value_note = "The chosen game has another default";
                }
        }
    for (const auto &path : files)
        if (lower(name_text(path.filename())) == "mod.vdf")
            add(path, true);
    c.finish();
    return c;
}

std::vector<Command> commands(std::string_view s)
{
    std::vector<Command> out;
    Command now;
    std::size_t line = 0;
    const auto flush = [&] {
        if (!now.arguments.empty())
        {
            const auto &last = now.arguments.back();
            now.first = now.arguments.front().first - (now.arguments.front().quoted ? 1 : 0);
            now.last = last.last + (last.quoted && last.last < s.size() && s[last.last] == '"' ? 1 : 0);
            out.push_back(std::move(now));
        }
        now = {};
        now.line = line;
    };
    for (std::size_t i = 0; i < s.size();)
    {
        const char c = s[i];
        if (c == '\n')
        {
            flush();
            now.line = ++line;
            ++i;
        }
        else if (c == ';')
        {
            flush();
            ++i;
        }
        else if (blank(c))
            ++i;
        else if (c == '/' && i + 1 < s.size() && s[i + 1] == '/')
            i = std::min(s.find('\n', i), s.size());
        else if (c == '"')
        {
            const auto end = std::min(s.find_first_of("\"\n", i + 1), s.size()); // a quote never crosses a line
            now.arguments.push_back({i + 1, end, true});
            i = end < s.size() && s[end] == '"' ? end + 1 : end;
        }
        else
        {
            const auto first = i;
            while (i < s.size() && !blank(s[i]) && s[i] != '\n' && s[i] != ';' && s[i] != '"' &&
                   !(s[i] == '/' && i + 1 < s.size() && s[i + 1] == '/'))
                ++i;
            now.arguments.push_back({first, i, false});
        }
    }
    flush();
    return out;
}
std::optional<Edit> set_value(std::string_view text, const Command &c, std::string_view value)
{
    if (c.arguments.empty() || value.find_first_of("\"\r\n") != std::string_view::npos)
        return {};
    const bool quote = value.empty() || value.find_first_of(" \t\v\f;{}()':") != std::string_view::npos ||
                       value.find("//") != std::string_view::npos;
    const auto quoted = [&](bool on) { return on ? '"' + std::string(value) + '"' : std::string(value); };
    if (c.arguments.size() == 1)
        return Edit{c.last, c.last, " " + quoted(quote)};
    const auto &a = c.arguments[1];
    if (a.quoted)
    {
        const bool closed = a.last < text.size() && text[a.last] == '"';
        return Edit{a.first, a.last, std::string(value) + (closed ? "" : "\"")};
    }
    return Edit{a.first, a.last, quoted(quote)};
}
Edit add_line(std::string_view text, std::size_t offset, const Row &row, const Options &options)
{
    const auto at = std::min(text.find('\n', std::min(offset, text.size())), text.size());
    const auto first_end = text.find('\n');
    const std::string ending = first_end != std::string_view::npos && first_end && text[first_end - 1] == '\r' ? "\r\n" : "\n";
    auto line = row.name;
    if (!row.command)
        line += " \"" + state(row, options).value.value_or(std::string()) + '"';
    if (at == text.size()) // last line, with or without an ending
        return {at, at, (text.empty() || text.back() == '\n' ? "" : ending) + line + ending};
    return {at + 1, at + 1, line + ending};
}

std::vector<Hint> hints(std::string_view text, const Catalog &catalog, const Options &options)
{
    std::vector<Hint> out;
    std::map<std::string, std::size_t> set; // name to line
    for (const auto &c : commands(text))
    {
        const auto &n = c.arguments.front();
        const std::string name(text.substr(n.first, n.last - n.first));
        const auto say = [&](const Argument &where, Severity severity, std::string message) {
            out.push_back({where.first, where.last, c.line, severity, std::move(message)});
        };
        std::vector<const Row *> rows;
        for (const auto i : catalog.named(name))
            if (options.sdk || catalog.rows[i].origin != "sdk")
                rows.push_back(&catalog.rows[i]);
        if (rows.empty())
        {
            if (catalog.game) // without the game table every name would be unknown
                say(n, Severity::Note, name + " is not in the game, the SDK or a mod of this folder. "
                                              "A plugin may add it");
            continue;
        }
        const auto every = [&](std::string_view flag) {
            return std::ranges::all_of(rows, [&](const Row *r) { return state(*r, options).has(flag); });
        };
        if (every("DEVELOPMENTONLY"))
            say(n, Severity::Warning,
                "The game ignores " + name + " in a cfg, because it is marked DEVELOPMENTONLY. " +
                    (options.sdk ? "Start with -devsdk" : "The SDK with -devsdk allows it") +
                    (rows.front()->command ? "" : ", or set it from a script"));
        else if (every("HIDDEN"))
            say(n, Severity::Warning, "The game ignores " + name + " in a cfg, because it is marked HIDDEN");
        if (every("CHEAT"))
            say(n, Severity::Note, name + " works only while sv_cheats is 1");
        if (rows.front()->command)
        {
            if (rows.front()->empty)
                say(n, Severity::Note, name + " does nothing in this build of the game");
            continue;
        }
        if (c.arguments.size() < 2) // only prints the value
            continue;
        const auto &v = c.arguments[1];
        if (const auto value = number(text.substr(v.first, v.last - v.first)))
            for (const auto *r : rows)
            {
                const auto s = state(*r, options);
                const auto low = s.min ? number(*s.min) : std::nullopt, high = s.max ? number(*s.max) : std::nullopt;
                if ((low && *value < *low) || (high && *value > *high))
                {
                    say(v, Severity::Warning,
                        name + " accepts " +
                            (low && high ? *s.min + " to " + *s.max : low ? *s.min + " or more" : *s.max + " or less"));
                    break;
                }
            }
        const auto [before, fresh] = set.emplace(lower(name), c.line);
        if (!fresh)
        {
            say(n, Severity::Note, name + " is already set on line " + std::to_string(before->second + 1) + "; this line wins");
            before->second = c.line;
        }
    }
    return out;
}
}
